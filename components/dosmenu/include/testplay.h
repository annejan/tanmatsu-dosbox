// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// A test with nobody at the badge (make build TEST=1): the app plays a
// script by itself and writes down what happened. See testplay.c. In the
// app itself all of this is nothing.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifdef DOSBOX_TEST
// At the app's start, with the card in: which part of the test this run is,
// the record, the watchdog. False: this run is no part of the test (the
// run before this one crashed): the record says so, and the app leaves.
bool testplay_begin(void);
// A line in the record: "<milliseconds since the start> <text>"
void testplay_record(const char* format, ...) __attribute__((format(printf, 1, 2)));
// The script begins. A second call does nothing.
void testplay_start(void);
// The list of games shows, or not: the script waits for that.
void testplay_in_list(bool on);
// The menu in a game shows, or not: the script waits for that, and the
// sound that is kept is the sound around it (testplay_sound()).
void testplay_in_menu(bool on);
// While a menu waits for the player: the picture that the script asked for
void testplay_menu_idle(void);
// A page that only says something was shown (the FreeDOS disk unpacks):
// the same
void testplay_page(void);
// In play, once a frame or more often, on the task that draws: the picture
// that the script asked for (`hardware_wrote`: as tpk_display_dump()).
// True: the script asks the engine for a line with its counters
// (testplay_record("stats ...")).
bool testplay_frame(bool hardware_wrote);
// The sound on its way to the codec, stereo frames: the test keeps the half
// second before the menu and the 2.5 s after it, to look at the join.
void testplay_sound(const int16_t* frames, uint32_t count);
// The app leaves, to the list of games (it starts again: the next part of
// the test follows) or to the launcher: the last line
void testplay_leaving(bool to_list);
#else
static inline bool testplay_begin(void) {
    return true;
}
static inline void testplay_record(const char* format, ...) {
    (void)format;
}
static inline void testplay_start(void) {
}
static inline void testplay_in_list(bool on) {
    (void)on;
}
static inline void testplay_in_menu(bool on) {
    (void)on;
}
static inline void testplay_menu_idle(void) {
}
static inline void testplay_page(void) {
}
static inline bool testplay_frame(bool hardware_wrote) {
    (void)hardware_wrote;
    return false;
}
static inline void testplay_sound(const int16_t* frames, uint32_t count) {
    (void)frames;
    (void)count;
}
static inline void testplay_leaving(bool to_list) {
    (void)to_list;
}
#endif

#ifdef __cplusplus
}
#endif
