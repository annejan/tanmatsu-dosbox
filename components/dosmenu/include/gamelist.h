// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// The games on the card: one folder or one file per game in the games
// folder. Only the C library's folder calls, so hosttest/menutest.c reads a
// made-up card with it on the PC.
#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// FAT names are at most 255 characters, so every name on the card fits.
#define GAMELIST_NAME 256
// Up to 256 games, the DOS prompt and the FreeDOS PC that is not unpacked yet
#define GAMELIST_GAMES 256
#define GAMELIST_MAX   (GAMELIST_GAMES + 2)

// A folder with this file is a PC for tiny386 (components/t386), not a game
// for DOSBox: the ini names its BIOS and disk images.
#define GAMELIST_PC_INI "tiny386.ini"

typedef struct {
    char name[GAMELIST_NAME];
    bool folder;
    bool pc;      // a folder with tiny386.ini: the second engine runs it
    bool unpack;  // the FreeDOS PC, not yet unpacked from the app's folder
} gamelist_entry_t;

// Fills entries[] (room for GAMELIST_MAX) and returns how many: the DOS
// prompt, then `new_pc` when it is not NULL (the FreeDOS PC that the app
// will unpack; a folder of that name is then left out), then the folders and
// the files of `folder` that DOSBox can start, by name. Names that start
// with a dot are left out, and paths of `path_max` characters or more.
// *more: there were more games than fit (may be NULL).
int gamelist_find(gamelist_entry_t* entries, const char* folder, size_t path_max, const char* new_pc, bool* more);

// What DOSBox Pure can start: archives, programs, disc and disk images, and
// playlists of images.
bool gamelist_is_game_file(const char* name);

#ifdef __cplusplus
}
#endif
