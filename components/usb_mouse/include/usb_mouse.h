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

void usb_mouse_start(void);
void usb_mouse_stop(void);

// Fills *m and returns true when a mouse is in. Without a new report the
// movement is 0 and the buttons are as before. One caller only.
bool usb_mouse_poll(usb_mouse_t* m);

#ifdef __cplusplus
}
#endif
