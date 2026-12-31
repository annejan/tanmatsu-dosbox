// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// The badge's side of the menu: the display, the picture that the pages are
// drawn into, the volume and where it is kept. gamemenu.c has the rows.
//
// PSRAM is short when a large DOS game runs (Quake leaves under 1 MB), so
// the menu has no picture of its own in a game. The app makes one picture at
// its start, for the list of games; the engine that starts then takes it as
// one of its own, and lends the menu a picture while the game stands still.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// The display (tpk_display, once for the whole app), the picture and the
// menu. False: nothing can be shown.
bool pages_init(void);

// The app's one picture: TPK_MENU_W x TPK_MENU_H RGB565, 128-byte aligned.
// The engine that starts may use it as its own from then on, when it gives
// the menu a source of pictures.
uint16_t* pages_picture(void);

// The engine's source: a picture that the panel does not hold now and that
// the game does not need, for the menu to draw into. It may wait.
void pages_set_source(uint16_t* (*picture)(void));

// Which engine's keys the page of F1 shows
void pages_set_engine(bool tiny386);

// Called 100 times a second while a menu waits for the player
void pages_set_idle(void (*idle)(void));

// The volume, 0 to 100, for both engines. pages_volume(): the player changes
// it by `step` steps of 10 (0: none); returns it. The start is the volume
// that the player set in this app, kept in NVS, or else the launcher's:
// pages_volume_load(), called in app_main(). pages_volume_save() before the
// app ends writes only what the player changed. pages_volume_set(): for this
// run only (a run without a human). pages_silent(): the speaker stays silent
// whatever the setting is; a test build starts that way, and its script
// player lifts it when nobody plays a script (testplay.c).
int  pages_volume(int step);
void pages_volume_set(int percent);
void pages_volume_load(void);
void pages_volume_save(void);
void pages_silent(bool on);

// The menu's "Leave" in the tiny386 engine, which is a plugin and returns
// to the app without a value: true when the app goes to the launcher next,
// not to the list of games.
void pages_set_leave(bool to_launcher);
bool pages_leave_to_launcher(void);

// The page that was shown last, and how many were shown: for a test
const uint16_t* pages_shown(void);
unsigned        pages_shows(void);

#ifdef __cplusplus
}
#endif
