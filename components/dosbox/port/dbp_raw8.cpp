// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The frame records of the 8-bit path: see patch/dbp_raw8.h. Runs on the
// emulation thread (frame end) and is read by the frontend (video_cb). The
// core shows buffer n while it draws buffer n+1 (three buffers), so a
// record is only written while its buffer is not shown.

#include "../patch/dbp_raw8.h"

#include <string.h>

bool dbp_raw8_enabled = false;
bool dbp_raw8_active  = false;
bool dbp_raw8_written = false;

typedef struct {
    dbp_raw8_frame_t frame;
    bool             is8;  // the buffer holds 8-bit lines
} record_t;

static record_t records[3];

// 8-bit lines to XRGB8888 in place, right to left: pixel x's 4 bytes start
// at byte 4x, so a write only covers bytes already read.
static void expand(record_t* r) {
    const dbp_raw8_frame_t* f = &r->frame;
    uint8_t*                p = (uint8_t*)f->pixels;
    for (uint32_t y = 0; y < f->height; y++, p += f->pitch) {
        uint32_t* out = (uint32_t*)p;
        for (uint32_t x = f->width; x-- > 0;) {
            out[x] = f->clut[p[x]] & 0x00FFFFFFu;
        }
    }
    r->is8 = false;
}

void DBP_Raw8_FrameEnd(uint32_t* video, uint32_t width, uint32_t /*height*/, uint32_t pad_x, uint32_t pad_y,
                       uint32_t src_w, uint32_t src_h, const uint8_t* palette, unsigned index, bool need32) {
    if (index > 2) {
        return;
    }
    record_t* r = &records[index];
    if (dbp_raw8_written) {
        // New 8-bit lines in this buffer: record them and their palette.
        dbp_raw8_written = false;
        dbp_raw8_frame_t* f = &r->frame;
        f->video            = video;
        f->pixels           = (const uint8_t*)(video + width * pad_y + pad_x);
        f->width            = src_w;
        f->height           = src_h;
        f->pitch            = width * 4;
        for (int i = 0; i < 256; i++) {
            const uint8_t* e = palette + i * 4;
            f->clut[i]       = 0xFF000000u | ((uint32_t)e[0] << 16) | ((uint32_t)e[1] << 8) | e[2];
        }
        r->is8 = true;
    } else {
        // Drawn by the 32-bit scaler (every frame end follows a whole frame
        // of lines: render.cpp has no line cache here).
        r->is8 = false;
    }
    if (r->is8 && need32) {
        expand(r);
    }
}

void DBP_Raw8_Make32(unsigned index) {
    if (index <= 2 && records[index].is8) {
        expand(&records[index]);
    }
}

const dbp_raw8_frame_t* dbp_raw8_lookup(const void* video) {
    for (int i = 0; i < 3; i++) {
        if (records[i].is8 && records[i].frame.video == video) {
            return &records[i].frame;
        }
    }
    return NULL;
}
