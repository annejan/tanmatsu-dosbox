// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The core's picture to the panel. DOSBox Pure only gives XRGB8888 (pitch
// width*4); tpk_display takes RGB565 pictures. So each drawn frame is
// converted on the CPU into one of three pictures, which the present task
// then scales with the PPA while the next frame runs. The core reuses its
// buffer, so the conversion is done before video_cb returns. This runs on
// core 1 while the emulation thread runs the next frame on core 0.
//
// A picture larger than the panel (SVGA 1024x768) is shrunk by a whole
// factor first: tpk_display only scales up.

#include <math.h>
#include <string.h>

#include "dbp_frontend.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "tpk_display.h"

static const char TAG[] = "dbp_video";

#define PANEL_W  800
#define PANEL_H  480
#define PICTURES 3

static uint16_t* pictures[PICTURES];
static int       picture_now = 0;
static bool      video_ok    = false;
static bool      want_draw   = true;
static bool      drew_last   = false;

// What tpk_display is set up for
static unsigned shown_w   = 0;  // converted size
static unsigned shown_h   = 0;
static unsigned source_w  = 0;  // the core's size it came from
static unsigned source_h  = 0;
static bool     size_bad  = false;  // tpk_display refused the size: do not draw

static dbp_video_stats_t stats;

static inline uint32_t to565(uint32_t p) {
    return ((p >> 8) & 0xF800) | ((p >> 5) & 0x07E0) | ((p >> 3) & 0x001F);
}

// The average of four XRGB8888 pixels: red and blue add up in one word
// (each sum fits in 10 bits, 16 apart), green in another.
static inline uint32_t average4(uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
    const uint32_t rb = (a & 0xFF00FF) + (b & 0xFF00FF) + (c & 0xFF00FF) + (d & 0xFF00FF);
    const uint32_t g  = (a & 0x00FF00) + (b & 0x00FF00) + (c & 0x00FF00) + (d & 0x00FF00);
    return ((rb >> 2) & 0xFF00FF) | ((g >> 2) & 0x00FF00);
}

bool dbp_video_init(void) {
    for (int i = 0; i < PICTURES; i++) {
        pictures[i] = tpk_display_alloc_buffer(PANEL_W, PANEL_H);
        if (pictures[i] == NULL) {
            ESP_LOGE(TAG, "No memory for picture %d", i);
            return false;
        }
    }
    // Until the first frame says otherwise: mode 13h, 320x200 with pixels
    // 1.2 times as tall as wide (640x475 on the panel).
    tpk_display_set_pixel_aspect(1.2f);
    if (tpk_display_init(320, 200) != ESP_OK) {
        ESP_LOGE(TAG, "The display did not start");
        return false;
    }
    shown_w  = 320;
    shown_h  = 200;
    source_w = 320;
    source_h = 200;
    video_ok = true;
    return true;
}

void dbp_video_want_draw(bool draw) {
    want_draw = draw;
    drew_last = false;
}

bool dbp_video_drew_last(void) {
    return drew_last;
}

void dbp_video_get_stats(dbp_video_stats_t* out) {
    *out = stats;
}

// A picture the display does not read or wait for. False when none is free
// (cannot happen with three: at most one is read and one waits).
static uint16_t* pick_picture(void) {
    for (int k = 0; k < PICTURES; k++) {
        const int i = (picture_now + 1 + k) % PICTURES;
        if (!tpk_display_picture_busy(pictures[i])) {
            picture_now = i;
            return pictures[i];
        }
    }
    return NULL;
}

// Tell tpk_display about a new size. The pixel shape comes from the core's
// size, as on a 4:3 monitor: (w/h)*0.75 (320x200: 1.2; 40-column text,
// 360x400: 0.675, pixels wider than tall; at least 0.5 against odd sizes). It is
// also kept low enough that the picture fits the panel's height at a scale
// of 1, or the PPA would be asked to draw past the panel (720x400: 1.35
// would give 540 lines; 1.2 gives 475).
static void set_size(unsigned out_w, unsigned out_h, unsigned w, unsigned h) {
    tpk_display_present_wait();
    float aspect = (float)w / (float)h * 0.75f;
    if (aspect > (float)PANEL_H / (float)out_h) {
        aspect = (float)PANEL_H / (float)out_h;
    }
    if (aspect < 0.5f) {
        aspect = 0.5f;
    }
    tpk_display_set_pixel_aspect(aspect);
    size_bad = tpk_display_set_picture_size(out_w, out_h) != ESP_OK;
    shown_w  = out_w;
    shown_h  = out_h;
    source_w = w;
    source_h = h;
    ESP_LOGI(TAG, "DOS picture %ux%u, shown as %ux%u with pixels %.3f tall%s", w, h, out_w, out_h, (double)aspect,
             size_bad ? " (refused)" : "");
}

// One line, two pixels per 32-bit write when the line starts on 4 bytes.
static void convert_line(const uint32_t* src, uint16_t* dst, unsigned w) {
    unsigned x = 0;
    if (((uintptr_t)dst & 3) == 0) {
        uint32_t* dst32 = (uint32_t*)dst;
        for (; x + 2 <= w; x += 2) {
            const uint32_t a = src[x];
            const uint32_t b = src[x + 1];
            *dst32++         = to565(a) | (to565(b) << 16);
        }
    }
    for (; x < w; x++) {
        dst[x] = (uint16_t)to565(src[x]);
    }
}

static void convert(const uint8_t* data, size_t pitch, unsigned w, unsigned h, unsigned factor, uint16_t* out,
                    unsigned out_w, unsigned out_h) {
    if (factor == 1) {
        for (unsigned y = 0; y < h; y++) {
            convert_line((const uint32_t*)(data + y * pitch), out + y * out_w, w);
        }
    } else if (factor == 2) {
        // Halved by averaging 2x2 blocks: text stays readable.
        for (unsigned y = 0; y < out_h; y++) {
            const uint32_t* r0  = (const uint32_t*)(data + (2 * y) * pitch);
            const uint32_t* r1  = (const uint32_t*)(data + (2 * y + 1) * pitch);
            uint16_t*       dst = out + y * out_w;
            for (unsigned x = 0; x < out_w; x++) {
                dst[x] = (uint16_t)to565(average4(r0[2 * x], r0[2 * x + 1], r1[2 * x], r1[2 * x + 1]));
            }
        }
    } else {
        // Larger than twice the panel: every factor-th pixel.
        for (unsigned y = 0; y < out_h; y++) {
            const uint32_t* row = (const uint32_t*)(data + (y * factor) * pitch);
            uint16_t*       dst = out + y * out_w;
            for (unsigned x = 0; x < out_w; x++) {
                dst[x] = (uint16_t)to565(row[x * factor]);
            }
        }
    }
}

void dbp_video_refresh(const void* data, unsigned width, unsigned height, size_t pitch) {
    if (data == NULL) {
        stats.dupes++;  // no new frame: the panel keeps the last one
        return;
    }
    stats.width  = width;
    stats.height = height;
    if (!video_ok || !want_draw || width == 0 || height == 0) {
        stats.skipped++;
        return;
    }

    // Shrink by a whole factor until it fits the panel.
    unsigned factor = 1;
    while (width / factor > PANEL_W || height / factor > PANEL_H) {
        factor++;
    }
    const unsigned out_w = width / factor;
    const unsigned out_h = height / factor;
    if (out_w != shown_w || out_h != shown_h || width != source_w || height != source_h) {
        set_size(out_w, out_h, width, height);
    }
    if (size_bad) {
        stats.skipped++;
        return;
    }

    uint16_t* picture = pick_picture();
    if (picture == NULL) {
        stats.skipped++;
        return;
    }
    const int64_t t0 = esp_timer_get_time();
    convert((const uint8_t*)data, pitch, width, height, factor, picture, out_w, out_h);
    stats.draw_us += (uint64_t)(esp_timer_get_time() - t0);
    tpk_display_present_async(picture);
    stats.drawn++;
    drew_last = true;
}
