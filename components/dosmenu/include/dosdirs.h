// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// Where the app's files are on the card. A test build (make build TEST=1)
// has a folder of its own for everything, so a test with nobody at the badge
// reads and writes nothing of the player's.
#pragma once

#ifdef DOSBOX_TEST
#define DOS_GAMES_DIR "/sd/dosbox-test"
// The files that come with the app: the tiny386 plugin, the BIOS images and
// the packed FreeDOS disk. A name with a dot: the list of games leaves it out.
#define DOS_APP_DIRS  {"/sd/dosbox-test/.app"}
// What the app keeps in NVS: the last game, the volume
#define DOS_NVS       "dosboxtest"
#else
#define DOS_GAMES_DIR "/sd/dosbox"
#define DOS_APP_DIRS  {"/sd/apps/com.annejan.dosbox", "/int/apps/com.annejan.dosbox"}
#define DOS_NVS       "dosbox"
#endif
