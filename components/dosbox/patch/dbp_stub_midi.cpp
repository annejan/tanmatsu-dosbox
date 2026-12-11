// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// What the core needs from src/gui/midi.cpp when the build leaves it out
// (and src/hardware/nukedsc55.cpp with it: only midi.cpp uses that). The
// badge has no MIDI out and no room for sound fonts or MT-32/SC-55 ROMs, so
// there is no MIDI device: the MPU-401 port still answers, its bytes go
// nowhere.
//
// Build this file together with the patched tree (it needs its include/),
// and only when midi.cpp is not in the source list.

#include "dosbox.h"
#include "midi.h"
#include "setup.h"

// mpu401.cpp saves and loads these fields in save states.
DB_Midi midi;

void MIDI_Init(Section *) {}
bool MIDI_Available(void) { return false; }
void MIDI_RawOutByte(Bit8u) {}
bool MIDI_TSF_SwitchSF(const char *) { return false; }
void DBP_MIDI_ReplayCache() {}

const char *DBP_MIDI_StartupError(Section *, const char *&arg) {
    arg = NULL;
    return NULL;
}
