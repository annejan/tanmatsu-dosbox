// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-FileCopyrightText: 2020-2026 Bernhard Schelling
// SPDX-FileCopyrightText: 2002-2021 The DOSBox Team
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Functions the DOSBox Pure core calls that picolibc or the badge build does
// not have, and small stand-ins for the core files the badge leaves out.
// Built like the core (see components/dosbox/CMakeLists.txt).
#include <string.h>
#include <sys/time.h>
#include <sys/timeb.h>
#include <errno.h>
#include <time.h>
#include <unistd.h>

#include "dosbox.h"
#include "dos_inc.h"
#include "setup.h"

// bios.cpp only fakes ftime() on the systems it knows; on others it includes
// <sys/timeb.h>, which picolibc declares but does not implement. The BIOS
// clock reads it once at start-up for the time of day.
extern "C" int ftime(struct timeb* tb) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    tb->time = tv.tv_sec;
    tb->millitm = (unsigned short)(tv.tv_usec / 1000);
    tb->timezone = 0;
    tb->dstflag = 0;
    return 0;
}

// retro_sleep() (libretro-common retro_timers.h) uses nanosleep(), which
// ESP-IDF's libc does not have. The core sleeps only on a crashed or ended
// emulation (retro_run) and in the MIDI delay, both rare. usleep() waits for
// whole ticks where it can and spins for the rest.
extern "C" int nanosleep(const struct timespec* req, struct timespec* rem) {
    if (req->tv_sec < 0 || req->tv_nsec < 0 || req->tv_nsec >= 1000000000L) {
        errno = EINVAL;
        return -1;
    }
    unsigned long long us = (unsigned long long)req->tv_sec * 1000000ULL + (unsigned long long)req->tv_nsec / 1000;
    while (us) {
        // usleep() takes a useconds_t: wait in steps of at most one second.
        const useconds_t step = us > 1000000ULL ? 1000000U : (useconds_t)us;
        usleep(step);
        us -= step;
    }
    if (rem) {
        rem->tv_sec = 0;
        rem->tv_nsec = 0;
    }
    return 0;
}

// ---------------------------------------------------------------------------
// DOS keyboard layouts (src/dos/dos_keyboard_layout.cpp is left out).
//
// Its built-in layout and codepage tables are 103 KB of data with start
// values, which ESP-IDF keeps in internal RAM, plus 196 KB of buffers. The
// badge has one keyboard, with US keys: DOS keeps its US layout and
// codepage 437. KEYB reports that it cannot load another layout.

void DOS_KeyboardLayout_Init(Section*) {
    dos.loaded_codepage = 437;
}

bool DOS_LayoutKey(Bitu, Bit8u, Bit8u, Bit8u) {
    return false;
}

Bitu DOS_LoadKeyboardLayout(const char*, Bit32s, const char*) {
    return KEYB_FILENOTFOUND;
}

Bitu DOS_SwitchKeyboardLayout(const char*, Bit32s&) {
    return 0xff;
}

const char* DOS_GetLoadedLayout(void) {
    return NULL;
}

// For typing a command into DOS (dosbox_pure_run.h): which key and shift
// state make the character `c`. The US part of upstream's function.
char DBP_DOS_KeyboardLayout_MapChar(char c, bool& bShift, bool& bAltGr) {
    static const char charToScanCode[56 * 2 + 1] =
        " \x1B" "1234567890-=\b\tqwertyuiop[]  asdfghjkl;'` \\zxcvbnm,./  * !@#$%^&*()_+  QWERTYUIOP{}  ASDFGHJKL:\"~ |ZXCVBNM<>?  ";
    bShift = bAltGr = false;
    const char* psc = strchr(charToScanCode, c);
    if (psc > charToScanCode + 56) {
        bShift = true;
        c = psc[-56];
    }
    return c;
}
