// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The core options we answer GET_VARIABLE with. Every value must be one of
// the values core_options.h lists for its key: the core takes anything else
// as the default, and DBP_Option::Apply asserts that the value stuck
// (dosbox_pure_libretro.cpp:2254). Keys not in this table get false, so the
// core uses its own default.

#include <string.h>

#include "dbp_frontend.h"
#include "esp_log.h"

static const char TAG[] = "dbp_options";

typedef struct {
    const char* key;
    const char* value;
} dbp_option_t;

static const dbp_option_t options[] = {
    // The interpreter: there is no RISC-V dynarec. "simple" fetches code
    // straight from guest RAM, not through the TLB: Wolf3D in play ran at
    // ~1800 cycles against ~1300 with "normal" (badge, 2026-12-12). DOSBox
    // switches to "normal" by itself when a game turns paging on (most
    // extenders, through VCPI), and for good. Simple runs the wrong bytes
    // for code in the EMS page frame or in handler memory: the DOS Pure menu
    // can set "normal" for such a game.
    {"dosbox_pure_cpu_core", "simple"},
    // As fast as the P4 can: auto-cycles scales CPU_CycleMax from how long
    // the emulation thread is busy each frame.
    {"dosbox_pure_cycles", "max"},
    // Busy at most 90% of a frame: the rest is for the mixing that retro_run
    // does between frames and for PSRAM contention from the other core.
    {"dosbox_pure_cycle_limit", "0.9"},
    // 8 MB guest RAM: enough for DOS games, and leaves PSRAM for the rest.
    {"dosbox_pure_memory_size", "8"},
    // SVGA S3 with 1 MB video memory: all VGA modes and VESA 640x480x256,
    // with less PSRAM than the default 2 MB.
    {"dosbox_pure_machine", "svga"},
    {"dosbox_pure_svga", "svga_s3"},
    {"dosbox_pure_svgamem", "1"},
    // The mixer only takes rates from a list (dosbox.cpp:719); 32000 is the
    // codec's asked rate, and dbp_audio.cpp converts to what it really runs.
    {"dosbox_pure_audiorate", "32000"},
    // Sound Blaster 16 with OPL by DBOPL: cheap and what most games want.
    {"dosbox_pure_sblaster_type", "sb16"},
    {"dosbox_pure_sblaster_adlib_mode", "auto"},
    // "nuked" runs a full OPL3 per sample at 49716 Hz: too slow here.
    {"dosbox_pure_sblaster_adlib_emu", "default"},
    // No MIDI: no SoundFonts or ROMs, and the synths are compiled out.
    {"dosbox_pure_midi", "disabled"},
    // No Gravis Ultrasound: 32 voices and patch files.
    {"dosbox_pure_gus", "false"},
    // No 3dfx: far too slow, and compiled out.
    {"dosbox_pure_voodoo", "off"},
    // Not "auto": that probes for an OpenGL context at load. "0" is
    // single-threaded software, so no worker threads either.
    {"dosbox_pure_voodoo_perf", "0"},
    // No save states or rewind: nothing to keep buffers for.
    {"dosbox_pure_savestate", "disabled"},
    // The joypad L3 opens the DOS Pure menu; Fn+Esc fakes L3.
    {"dosbox_pure_on_screen_keyboard", "true"},
    // Mouse on (a USB mouse later; the core sees no movement until then).
    {"dosbox_pure_mouse_input", "true"},
    // No statistics on the screen: the heartbeat in the log has them.
    {"dosbox_pure_perfstats", "none"},
    // Output at the DOS rate: the sound ring paces, not a fixed fps.
    {"dosbox_pure_force60fps", "false"},
    // No aspect change in the core: tpk_display scales pixels tall.
    {"dosbox_pure_aspect_correction", "false"},
};

// Debug builds, unattended runs: values that take the place of the table's
// ("opt <key>=<value>" lines in autorun.txt), for A/B runs without a rebuild.
static char overrides[8][2][48];
static int  override_count = 0;

void dbp_option_override(const char* key, const char* value) {
    if (override_count >= 8) {
        ESP_LOGW(TAG, "Too many overrides: %s ignored", key);
        return;
    }
    strlcpy(overrides[override_count][0], key, sizeof(overrides[0][0]));
    strlcpy(overrides[override_count][1], value, sizeof(overrides[0][1]));
    override_count++;
    ESP_LOGI(TAG, "Override: %s = %s", key, value);
}

const char* dbp_option_value(const char* key) {
    if (key == NULL) {
        return NULL;
    }
    for (int i = 0; i < override_count; i++) {
        if (strcmp(overrides[i][0], key) == 0) {
            return overrides[i][1];
        }
    }
    for (size_t i = 0; i < sizeof(options) / sizeof(options[0]); i++) {
        if (strcmp(options[i].key, key) == 0) {
            return options[i].value;
        }
    }
    return NULL;
}

void dbp_options_log(void) {
    for (size_t i = 0; i < sizeof(options) / sizeof(options[0]); i++) {
        ESP_LOGI(TAG, "%s = %s", options[i].key, options[i].value);
    }
}
