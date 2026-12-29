// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Tanmatsu frontend of DOSBox Pure: a small libretro frontend that links
// the core statically. main/main.c picks what to run and calls
// dbp_tanmatsu_run(); everything from there on (video, sound, keys, the way
// out) is in components/dosbox/port/.
#pragma once
#include <stdbool.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

#include "dosdirs.h"

#ifdef __cplusplus
extern "C" {
#endif

/// Where the games are: one folder or .zip per game in here (dosdirs.h: a
/// test build has a folder of its own).
#define DBP_GAMES_DIR DOS_GAMES_DIR
/// DOSBox Pure's save folder (what a game writes goes to <name>.pure.zip here).
#define DBP_SAVE_DIR DBP_GAMES_DIR "/.saves"
/// DOSBox Pure's system folder.
#define DBP_SYSTEM_DIR DBP_GAMES_DIR "/.system"
/// The log on the SD card, and the one of the run before.
#define DBP_LOG_PATH DBP_GAMES_DIR "/log.txt"
#define DBP_LOG_OLD_PATH DBP_GAMES_DIR "/log-old.txt"
/// The longest content path dbp_tanmatsu_run() takes, with its 0 byte.
#define DBP_PATH_MAX 256

/// Debug builds: leave by itself, as with the power button, this many
/// seconds after DOS starts (0: never). For runs without a human
/// (/sd/dosbox/autorun.txt, main.c). Call before dbp_tanmatsu_run().
void dbp_tanmatsu_auto_leave(uint32_t seconds);

/// Debug builds: keys to press by themselves, "<seconds> <key> [down|up]" a
/// line, seconds from the first frame (keys: enter, space, esc, up, down,
/// left, right, ctrl, alt, shift, tab, backspace, a-z, 0-9, f1-f12; "shot"
/// writes a screenshot, DBP_GAMES_DIR/shot-NN.ppm). Call
/// before dbp_tanmatsu_run().
void dbp_tanmatsu_key_script(const char* script);

/// Debug builds: a core option value in place of the built-in one, for A/B
/// runs (autorun.txt "opt <key>=<value>" lines). Call before dbp_tanmatsu_run().
void dbp_tanmatsu_option(const char* key, const char* value);

/// The volume to start at, 0-100 (default: tpk_audio's). Unattended runs
/// start low. Call before dbp_tanmatsu_run().
void dbp_tanmatsu_volume(int percent);

/// Run DOSBox Pure on `content`: a full path to a game folder, a .zip or
/// .dosz, an .exe/.com/.bat, a disc image, or NULL for a DOS prompt with the
/// start menu. `input_queue` is the BSP input queue (bsp_input_get_queue()).
/// The BSP, the display (bsp_display_*), the SD card at /sd and the SD log
/// are set up by the caller; the panel may still show the caller's picker.
/// Never returns: the power button saves and restarts into the launcher.
void dbp_tanmatsu_run(const char* content, QueueHandle_t input_queue) __attribute__((noreturn));

#ifdef __cplusplus
}
#endif
