// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// What the files of the libretro frontend share. Not for main/: that only
// sees dbp_tanmatsu.h.
//
// Tasks (core, priority):
//   frontend "dbp-front" (1, 5): retro_init/load/run, video_cb, audio_batch_cb
//   input drain "dbp-input" (1, 6): BSP queue -> our queue, power, volume
//   emulation pthread "dbp-emu" (0, 5): DOSBox itself, 2 MB stack in PSRAM
//   kit tasks: present (1, 8), audio (1, 10), sdlog (1, 3)
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "libretro.h"

// Name of the emulation pthread, to find its task handle (log, profiler).
#define DBP_EMU_THREAD_NAME "dbp-emu"

// ---- dbp_options.cpp ----

/// The value of a core option, or NULL for one we leave at the core's default.
const char* dbp_option_value(const char* key);
/// Debug builds: a value in place of the table's, for this run.
void dbp_option_override(const char* key, const char* value);

/// Log the whole table once, so a log says what the run used.
void dbp_options_log(void);

// ---- dbp_audio.cpp ----

/// Start converting the core's rate to `codec_rate` (the measured one).
void dbp_audio_init(uint32_t core_rate, uint32_t codec_rate);
/// false: the sound did not start. Batches are then dropped and paced by the
/// clock, because nothing would drain the ring.
void dbp_audio_set_sound(bool ok);

/// libretro audio_sample_batch: convert and write to the ring (may wait).
size_t dbp_audio_batch(const int16_t* data, size_t frames);

/// Microseconds spent waiting in tpk_audio_ring_write since the start: that
/// wait is pacing, not work, so the frame timing leaves it out.
uint64_t dbp_audio_wait_us(void);

// ---- dbp_video.cpp ----

/// Set up the display and the three pictures. False when nothing can be shown.
bool dbp_video_init(void);

/// Whether the next video_cb should draw (decided before each retro_run).
void dbp_video_want_draw(bool draw);

/// True when the last retro_run put a picture on its way to the panel.
bool dbp_video_drew_last(void);

/// libretro video_refresh.
void dbp_video_refresh(const void* data, unsigned width, unsigned height, size_t pitch);
/// Debug builds: write the next frame DOS gives, at its own size, to
/// DBP_GAMES_DIR/shot-NN.ppm (the key script's "shot"). From the frontend task.
void dbp_video_request_shot(void);

typedef struct {
    uint32_t drawn;     ///< pictures converted and presented
    uint32_t skipped;   ///< frames not drawn (by choice or no free picture)
    uint32_t dupes;     ///< video_cb(NULL): the core had no new frame
    uint64_t draw_us;   ///< time spent converting
    uint32_t ppa;       ///< 8-bit frames converted by the PPA
    unsigned width;     ///< last frame size from the core
    unsigned height;
} dbp_video_stats_t;

void dbp_video_get_stats(dbp_video_stats_t* out);

// ---- dbp_input.cpp ----

/// Start the drain task on the BSP queue. False if it could not start: the
/// frontend then reads the BSP queue itself.
bool dbp_input_start(QueueHandle_t bsp_queue);

/// The core's keyboard callback (SET_KEYBOARD_CALLBACK).
void dbp_input_set_keyboard_callback(retro_keyboard_event_t callback);

/// libretro input_poll: take the waiting keys and hand them to the core.
void dbp_input_poll(void);
/// Debug builds: scripted keys, "<seconds> <key> [down|up]" a line (see
/// dbp_input.cpp). The text is parsed at once.
void dbp_input_set_script(const char* text);

/// libretro input_state.
int16_t dbp_input_state(unsigned port, unsigned device, unsigned index, unsigned id);

// ---- dbp_tanmatsu.cpp ----

/// The power button was pressed (from the drain task).
void dbp_request_leave(void);

/// Called by the drain task now and then: leaves on its own when the
/// frontend has not reacted to the power button for a few seconds.
void dbp_leave_watchdog(void);
