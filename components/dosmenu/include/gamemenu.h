// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// DOSBox's menu: its rows and what they do. The pages, the look and the
// input are the port kit's (tpk_menu); the work is the app's. Nothing in
// here touches the hardware, so hosttest/menutest.c plays these same pages
// on the PC. After tanmatsu-snes components/snes/port/gamemenu.c.
//
// The start:  the list of games, the DOS prompt first.
// The menu:   Back to the game, Options, Other game, Leave.
// Options:    Volume, DOSBox menu (DOSBox Pure's own, not in tiny386), Keys.
//
// A DOS machine has no state to save and no reset that is safe for a game's
// files, so there is no Save, Load or Restart row: DOSBox Pure's own menu
// restarts DOS, and Other game starts the same game again.
#pragma once

#include <stdbool.h>
#include "gamelist.h"
#include "tpk_menu.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    GAMEMENU_BACK,         // to the game
    GAMEMENU_DOSBOX_MENU,  // to the game, with DOSBox Pure's own menu open
    GAMEMENU_OTHER,        // to the list of games
    GAMEMENU_LEAVE,        // to the launcher
} gamemenu_did_t;

typedef struct {
    const char* game;         // the game's name, the page's title
    bool        dosbox_menu;  // the row "DOSBox menu": DOSBox Pure runs the game
    // Changes the volume by `step` steps (0: none) and returns it, 0 to 100.
    int (*volume)(int step);
} gamemenu_host_t;

// The menu in a game. Returns what to do next.
gamemenu_did_t gamemenu_run(const gamemenu_host_t* host);

// Draws the menu's first page and returns: for a picture of it with nobody
// at the badge.
void gamemenu_show(const gamemenu_host_t* host);

// tpk_menu_config_t.volume, while a menu of gamemenu_run() shows
void gamemenu_volume_key(int step);

// The list of games. `rows`: room for `count` rows. *chosen: the entry that
// is chosen, in and out. True: start it. False: to the launcher.
bool gamemenu_list(const gamelist_entry_t* entries, int count, tpk_row_t* rows, int* chosen, bool more);

// The list's page, drawn once (see gamemenu_show())
void gamemenu_list_show(const gamelist_entry_t* entries, int count, tpk_row_t* rows, int chosen);

// A page with a title and one line at the bottom, drawn once: "Starting",
// or how far the unpacking is.
void gamemenu_busy(const char* title, const char* line);

// A page that says what is wrong and waits for the player.
void gamemenu_error(const char* head, const char* text);

// The page that F1 shows, for each engine
void gamemenu_keys(bool tiny386, const tpk_key_row_t** rows, int* count);

#ifdef __cplusplus
}
#endif
