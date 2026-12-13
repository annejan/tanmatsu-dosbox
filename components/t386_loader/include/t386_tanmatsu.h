// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// tiny386 with tab5-pc's translator, the second engine: a PC with SeaBIOS
// that boots a disk image from the SD card. The engine is a plugin,
// t386.plg (components/t386): this loads it and runs it. Without a plugin
// of this app build it logs why and returns false at once.
#pragma once
#ifdef __cplusplus
extern "C" {
#endif

// Run the PC the ini file describes (tiny386's own keys: [pc] hda, bios,
// vga_bios, mem_size ...; [cpu] gen, fpu) until `seconds` have passed (0:
// until it powers off). keys: a key script, lines of "<seconds> <key>
// [down|up]" or "<seconds> shot" (a screenshot in the ini's folder); may be
// NULL.
#include <stdbool.h>
bool t386_tanmatsu_run(const char* ini, unsigned seconds, const char* keys);

// DOSBox Pure runs instead: the plugin area (1.5 MB of PSRAM) goes to the
// heap. Only one engine runs per start of the app (both leave by a
// restart); after this, t386_tanmatsu_run() refuses.
void t386_area_to_heap(void);

#ifdef __cplusplus
}
#endif
