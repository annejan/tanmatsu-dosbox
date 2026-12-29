// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The core's picture to the panel. DOSBox Pure gives XRGB8888 (pitch
// width*4), or with the 8-bit path (patch/dbp_raw8.h) the colour numbers of
// a 256-colour picture plus its palette. tpk_display takes RGB565 pictures.
// So each drawn frame is converted into one of three pictures: an 8-bit one
// by the PPA's blend engine through a colour table, the rest on the CPU; which the present task
// then scales with the PPA while the next frame runs. The core reuses its
// buffer, so the conversion is done before video_cb returns. This runs on
// core 1 while the emulation thread runs the next frame on core 0.
//
// A picture larger than the panel (SVGA 1024x768) is shrunk by a whole
// factor first: tpk_display only scales up.

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../patch/dbp_raw8.h"
#include "dbp_frontend.h"
#include "dbp_tanmatsu.h"
#include "driver/ppa.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "pages.h"
#include "tpk_display.h"

static const char TAG[] = "dbp_video";

#define PANEL_W  800
#define PANEL_H  480
#define PICTURES 3
#define PICTURE_ALIGN 128
#define PICTURE_BYTES ((PANEL_W * PANEL_H * 2 + PICTURE_ALIGN - 1) & ~(PICTURE_ALIGN - 1))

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
static bool     last_by_ppa = false;  // the PPA wrote the last picture, not the CPU
static float    shown_aspect = 1.2f;  // the pixel shape that goes with it

static dbp_video_stats_t stats;

// The PPA blend client for 8-bit frames (components/esp_driver_ppa: L8 input
// through a table, from tanmatsu-descent). After a failure the CPU converts.
static ppa_client_handle_t blend_client = NULL;
static bool                blend_failed = false;
// The table of the frame being converted: in internal RAM, because the
// driver may load it from an interrupt (tanmatsu-skills, port-game
// references/display.md).
static DRAM_ATTR uint32_t blend_clut[256];
static uint16_t           clut565[256];  // the same for the CPU
#ifndef DOSBOX_RELEASE
static bool checked = false;  // the PPA was compared with the CPU once
#endif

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
    // The first picture is the one that the list of games was drawn into
    // (pages.c, the same size and alignment): the app has no picture of its
    // own from here on, and its menu borrows one of these three
    // (dbp_video_menu_picture()).
    pictures[0] = pages_picture();
    for (int i = 0; i < PICTURES; i++) {
        // Aligned to the L2 cache line (128 B), not tpk_display's 64: the
        // PPA blend writes into them and refuses an output that is not
        // (ppa_check_buffer_alignment(), "out.buffer addr or
        // out.buffer_size not aligned to cache line size", build 4).
        if (pictures[i] == NULL) {
            pictures[i] = (uint16_t*)heap_caps_aligned_calloc(PICTURE_ALIGN, 1, PICTURE_BYTES,
                                                              MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        }
        if (pictures[i] == NULL) {
            ESP_LOGE(TAG, "No memory for picture %d", i);
            return false;
        }
    }
    // Until the first frame says otherwise: mode 13h, 320x200 with pixels
    // 1.2 times as tall as wide (640x475 on the panel). The display itself
    // is the app's (pages_init()).
    tpk_display_present_wait();
    // The panel keeps the page that says what starts. The picture itself is
    // black from here: it is the "last picture" until DOS draws.
    memset(pictures[0], 0, PICTURE_BYTES);
    tpk_display_set_pixel_aspect(shown_aspect);
    if (tpk_display_set_picture_size(320, 200) != ESP_OK) {
        ESP_LOGE(TAG, "The display did not take the picture's size");
        return false;
    }
    pages_set_source(dbp_video_menu_picture);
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

// The app's menu draws into a picture that is not the game's last one and
// that the panel does not hold: with three pictures there is always one
// soon. The game stands still meanwhile, so nothing else takes them.
uint16_t* dbp_video_menu_picture(void) {
    for (int waited = 0; waited < 100; waited++) {
        for (int k = 1; k < PICTURES; k++) {
            uint16_t* picture = pictures[(picture_now + k) % PICTURES];
            if (!tpk_display_picture_busy(picture)) {
                return picture;
            }
        }
        vTaskDelay(1);
    }
    // A second without a free picture: a menu with a torn page is better
    // than a badge that does not answer the power button
    ESP_LOGW(TAG, "No free picture for the menu in 1 s");
    return pictures[(picture_now + 1) % PICTURES];
}

// The menu closed. It showed its pages with square pixels at the panel's
// size: back to the game's shape, and to the game's last picture, which DOS
// may not draw again for a long time (a prompt, a still screen).
void dbp_video_menu_closed(void) {
    if (!video_ok) {
        return;
    }
    tpk_display_present_wait();
    tpk_display_set_pixel_aspect(shown_aspect);
    size_bad = tpk_display_set_picture_size(shown_w, shown_h) != ESP_OK;
    if (!size_bad) {
        tpk_display_present_async(pictures[picture_now]);
    }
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
    size_bad     = tpk_display_set_picture_size(out_w, out_h) != ESP_OK;
    shown_aspect = aspect;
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

// An 8-bit frame by the PPA: the blend reads it as background and
// foreground through blend_clut, the foreground opaque, so the output is the
// picture itself (tanmatsu-shockolate sdl_video.c, blend_convert()).
static bool blend_convert(uint16_t* out, const uint8_t* pixels, unsigned w, unsigned h, size_t pitch) {
    if (blend_failed) {
        return false;
    }
    if (blend_client == NULL) {
        ppa_client_config_t config   = {};
        config.oper_type             = PPA_OPERATION_BLEND;
        config.max_pending_trans_num = 1;
        if (ppa_register_client(&config, &blend_client) != ESP_OK) {
            ESP_LOGW(TAG, "No PPA blend client: 8-bit pictures by the CPU");
            blend_failed = true;
            return false;
        }
    }
    ppa_in_pic_blk_config_t in = {};
    in.buffer                  = pixels;
    in.pic_w                   = (uint32_t)pitch;  // one byte a pixel: the line length in bytes
    in.pic_h                   = h;
    in.block_w                 = w;
    in.block_h                 = h;
    in.blend_cm                = PPA_BLEND_COLOR_MODE_A8;  // read as L8 through the table
    ppa_blend_oper_config_t op = {};
    op.in_bg                   = in;
    op.in_fg                   = in;
    op.out.buffer              = out;
    op.out.buffer_size         = PICTURE_BYTES;  // the whole picture: a multiple of the cache line
    op.out.pic_w               = w;
    op.out.pic_h               = h;
    op.out.blend_cm            = PPA_BLEND_COLOR_MODE_RGB565;
    op.bg_alpha_update_mode    = PPA_ALPHA_FIX_VALUE;
    op.bg_alpha_fix_val        = 255;
    op.fg_alpha_update_mode    = PPA_ALPHA_FIX_VALUE;
    op.fg_alpha_fix_val        = 255;
    op.mode                    = PPA_TRANS_MODE_BLOCKING;
    ppa_blend_set_l8_clut(blend_clut);
    const esp_err_t res = ppa_do_blend(blend_client, &op);
    ppa_blend_set_l8_clut(NULL);
    if (res != ESP_OK) {
        ESP_LOGW(TAG, "PPA blend failed (%s): 8-bit pictures by the CPU", esp_err_to_name(res));
        ppa_unregister_client(blend_client);
        blend_client = NULL;
        blend_failed = true;
        return false;
    }
    return true;
}

// An 8-bit frame by the CPU, shrunk by `factor` (every factor-th pixel).
static void convert8(const uint8_t* pixels, size_t pitch, unsigned factor, uint16_t* out, unsigned out_w,
                     unsigned out_h) {
    for (unsigned y = 0; y < out_h; y++) {
        const uint8_t* row = pixels + (size_t)y * factor * pitch;
        uint16_t*      dst = out + y * out_w;
        for (unsigned x = 0; x < out_w; x++) {
            dst[x] = clut565[row[x * factor]];
        }
    }
}

static void present8(const dbp_raw8_frame_t* f, unsigned factor, uint16_t* picture, unsigned out_w,
                     unsigned out_h) {
    memcpy(blend_clut, f->clut, sizeof(blend_clut));
    if (factor == 1 && blend_convert(picture, f->pixels, f->width, f->height, f->pitch)) {
        stats.ppa++;
#ifndef DOSBOX_RELEASE
        if (!checked && stats.ppa == 300) {
            // Once: the PPA against the CPU, pixel by pixel (tanmatsu-skills,
            // port-game references/display.md, "Check the PPA against the CPU in the build").
            checked        = true;
            uint16_t* ref  = (uint16_t*)heap_caps_malloc((size_t)out_w * out_h * 2, MALLOC_CAP_SPIRAM);
            if (ref != NULL) {
                for (int i = 0; i < 256; i++) {
                    clut565[i] = (uint16_t)to565(f->clut[i]);
                }
                convert8(f->pixels, f->pitch, 1, ref, out_w, out_h);
                unsigned differ = 0;
                for (unsigned i = 0; i < out_w * out_h; i++) {
                    differ += ref[i] != picture[i];
                }
                ESP_LOGI(TAG, "PPA L8 against the CPU: %u of %u pixels differ", differ, out_w * out_h);
                heap_caps_free(ref);
            }
        }
#endif
        return;
    }
    for (int i = 0; i < 256; i++) {
        clut565[i] = (uint16_t)to565(f->clut[i]);
    }
    convert8(f->pixels, f->pitch, factor, picture, out_w, out_h);
}

// ---- screenshots (debug builds, key script "shot") ----

static bool     shot_wanted = false;
static unsigned shot_count  = 0;

void dbp_video_request_shot(void) {
    shot_wanted = true;
}

// The frame as DOS made it, as binary PPM: 8-bit frames through their colour
// table, the others as XRGB8888.
static void write_shot(const void* data, unsigned width, unsigned height, size_t pitch) {
    char path[64];
    snprintf(path, sizeof(path), DBP_GAMES_DIR "/shot-%02u.ppm", shot_count++);
    const dbp_raw8_frame_t* raw = dbp_raw8_lookup(data);
    const bool              is8 = raw != NULL && raw->width == width && raw->height == height;
    uint8_t*                row = (uint8_t*)malloc(width * 3);
    FILE*                   f   = row != NULL ? fopen(path, "wb") : NULL;
    if (f == NULL) {
        ESP_LOGW(TAG, "Screenshot: cannot write %s", path);
        free(row);
        return;
    }
    fprintf(f, "P6\n%u %u\n255\n", width, height);
    for (unsigned y = 0; y < height; y++) {
        for (unsigned x = 0; x < width; x++) {
            const uint32_t c = is8 ? raw->clut[raw->pixels[y * raw->pitch + x]]
                                   : ((const uint32_t*)((const uint8_t*)data + y * pitch))[x];
            row[x * 3 + 0]   = (uint8_t)(c >> 16);
            row[x * 3 + 1]   = (uint8_t)(c >> 8);
            row[x * 3 + 2]   = (uint8_t)c;
        }
        fwrite(row, 1, width * 3, f);
    }
    fclose(f);
    free(row);
    ESP_LOGI(TAG, "Screenshot: %s, %ux%u%s", path, width, height, is8 ? " (8-bit)" : "");
}

void dbp_video_refresh(const void* data, unsigned width, unsigned height, size_t pitch) {
    if (data == NULL) {
        stats.dupes++;  // no new frame: the panel keeps the last one
        return;
    }
    stats.width  = width;
    stats.height = height;
    if (shot_wanted && width != 0 && height != 0) {
        shot_wanted = false;
        write_shot(data, width, height, pitch);
    }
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
    const int64_t           t0  = esp_timer_get_time();
    const dbp_raw8_frame_t* raw = dbp_raw8_lookup(data);
    const uint32_t          ppa = stats.ppa;
    if (raw != NULL && raw->width == width && raw->height == height) {
        present8(raw, factor, picture, out_w, out_h);
    } else {
        convert((const uint8_t*)data, pitch, width, height, factor, picture, out_w, out_h);
    }
    stats.draw_us += (uint64_t)(esp_timer_get_time() - t0);
    last_by_ppa = stats.ppa != ppa;
    tpk_display_present_async(picture);
    stats.drawn++;
    drew_last = true;
}

bool dbp_video_last_by_ppa(void) {
    return last_by_ppa;
}
