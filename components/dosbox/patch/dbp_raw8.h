// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// 8-bit pictures without the 32-bit scaler (dbp_patch.cmake, edits raw8-*).
//
// DOSBox Pure only draws XRGB8888: for every DOS line of a 256-colour (or
// EGA, CGA, text) picture, the scaler looks each pixel up in the palette and
// writes 4 bytes into PSRAM. On the badge that was 27% of the emulation
// thread (Wolf3D, build 3 profile). With these edits the line handler copies
// the line's colour numbers as they are, to the start of its 32-bit line in
// the core's buffer, and the frame end records the palette. The frontend
// then turns the picture into RGB565 with the PPA, on the other core.
//
// The frame end turns the picture into XRGB8888 after all (on the emulation
// thread) when the core itself draws over it: its menu and on-screen
// keyboard, borders, doubled lines. Then the frontend gets a normal frame.
//
// Included by the patched render.cpp and dosbox_pure_libretro.cpp, built in
// port/dbp_raw8.cpp, which needs none of the core's headers.

#pragma once

#include <stdint.h>

// Set by the frontend before the core starts: use the 8-bit path.
extern bool dbp_raw8_enabled;
// The render chose the 8-bit line copy for the current picture mode.
extern bool dbp_raw8_active;
// A line was copied since the last frame end: the buffer holds 8-bit lines.
extern bool dbp_raw8_written;

// The line handler for 8-bit source lines is in the patched render.cpp
// (raw8-line), next to the render state it uses.

// At the core's frame end for buffer `index` (0-2) (dosbox_pure_libretro.cpp,
// GFX_EndUpdate). `palette`: render.pal.lut.b32, the 256 XRGB8888 colours
// the 32-bit scaler would have used for this frame (set at the frame's start
// by Check_Palette; render.pal.rgb may already hold the next frame's changes,
// which made 20 of 2500 Doom frames differ in the host test). `need32`: the
// core will draw over it in XRGB8888.
void DBP_Raw8_FrameEnd(uint32_t* video, uint32_t width, uint32_t height, uint32_t pad_x, uint32_t pad_y,
                       uint32_t src_w, uint32_t src_h, const uint32_t* palette, unsigned index, bool need32);

// The core draws over buffer `index` outside a frame end (its slow-loading
// box): turn it into XRGB8888 first, if it is 8-bit.
void DBP_Raw8_Make32(unsigned index);

// What the frontend gets for a frame that video_cb received as `video`.
typedef struct {
    const void*    video;   // the buffer, as video_cb gives it
    const uint8_t* pixels;  // the first 8-bit pixel (past any padding)
    uint32_t       width;   // pixels
    uint32_t       height;
    uint32_t       pitch;   // bytes from one line to the next
    uint32_t       clut[256];  // 0xFF000000 | r << 16 | g << 8 | b
} dbp_raw8_frame_t;

// The 8-bit frame of a buffer, or NULL: then it is XRGB8888 as usual.
const dbp_raw8_frame_t* dbp_raw8_lookup(const void* video);
