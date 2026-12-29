// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A USB mouse for both engines. usb_mouse_start() starts the USB host (the
// port kit's tpk_badge_hid) 3 s later, from a task of its own; a USB
// keyboard then sends its keys into the BSP's input queue, like the badge's
// own. usb_mouse_poll() gives what the mouse did since the last call.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int     dx, dy;  // moved since the last poll, in the mouse's counts (y: down is positive)
    int     wheel;   // wheel steps since the last poll (away from the user: positive)
    uint8_t buttons; // bit 0 left, 1 right, 2 middle: held, or pressed since the last poll
} usb_mouse_t;

// A USB gamepad: the buttons by position (as on an Xbox pad, see
// gamepad_report_t in badge_hid_drivers.h) and the sticks.
typedef struct {
    bool    a, b, x, y;          // bottom, right, left, top face button
    bool    select, start, home;
    bool    l1, r1, l2, r2, l3, r3;
    bool    up, down, left, right;  // the d-pad only, not the sticks
    int16_t lx, ly, rx, ry;     // -32768..32767, 0 centred, y: down is positive
} usb_pad_t;

void usb_mouse_start(void);
void usb_mouse_stop(void);

// Fills *m and returns true when a mouse is in. Without a new report the
// movement is 0 and the buttons are as before. One caller only.
bool usb_mouse_poll(usb_mouse_t* m);

// Fills *p with what the gamepad holds now and returns true when one is in.
// One caller only.
bool usb_pad_poll(usb_pad_t* p);

// The app's menu took the mouse and the gamepad for a while: what the mouse
// moved meanwhile is forgotten, and a button that is still down from the
// menu (the click or the press that closed it) stays hidden from the game
// until it is let go. The next poll of each does it; any task may call this.
void usb_mouse_forget(void);

#ifdef __cplusplus
}
#endif
