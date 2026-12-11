// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A fixed wall clock for the host test. The core reads time() and
// gettimeofday() for the CMOS clock (cmos.cpp), the BIOS tick count at boot
// (bios.cpp) and file dates. Defined here, in the program itself, they take
// the place of the C library's for the core's calls, so every run boots at
// the same moment. Timers inside the emulation run from emulated cycles and
// are not affected.

#include <sys/time.h>
#include <time.h>

// 1993-12-10 12:00:00 UTC: the day Doom came out.
#define FIXED_TIME 755524800

time_t time(time_t *t) {
    if (t) *t = FIXED_TIME;
    return FIXED_TIME;
}

int gettimeofday(struct timeval *restrict tv, void *restrict tz) {
    (void)tz;
    tv->tv_sec = FIXED_TIME;
    tv->tv_usec = 0;
    return 0;
}
