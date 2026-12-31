// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A small libretro frontend for DOSBox Pure, linked statically. See
// dbp_frontend.h for the tasks.
//
// How a frame goes: retro_run (on the frontend task, core 1) waits for the
// emulation thread (core 0) to finish the frame in flight, mixes its sound,
// lets the next frame start, and then hands us the sound (audio_batch_cb)
// and the picture (video_cb) while that next frame runs. The sound goes into
// tpk_audio_ring, which waits while it is full: the codec's clock paces the
// whole emulation. Nothing here waits on a timer.
//
// The app's menu (run_menu()) opens between two frames: retro_run is not
// called while it shows, so the emulation thread ends the frame it is in and
// waits, and DOS stands still. DOS makes its time from emulated cycles, and
// the core takes the time its thread waited out of its speed measurement,
// so the game goes on as if nothing happened (hosttest: the same frames and
// sound after 180 s). The sound ring runs empty and holds its last sample.

#include <atomic>
#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "bsp/device.h"
#include "dbp_frontend.h"
#include "dbp_tanmatsu.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_pthread.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "gamemenu.h"
#include "pages.h"
#include "testplay.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "libretro.h"
#include "sdkconfig.h"
#include "tpk_audio.h"
#include "tpk_audio_ring.h"
#include "tpk_crashlog.h"
#include "tpk_display.h"
#include "tpk_panel_refresh.h"
#include "tpk_profiler.h"
#include "../patch/dbp_raw8.h"
#include "tpk_sdlog.h"
#include "usb_mouse.h"

static const char TAG[] = "dbp";

// The tick profiler on the emulation thread, on in debug builds. DOSBox
// Pure ends that thread and starts a new one on every restart from its
// menu, and the profiler then reads a task that is gone: do not restart
// from the menu in a measuring run. Report:
//   port-kit/tools/profile_report.py profile.bin build/tanmatsu/application.elf
#ifndef DBP_PROFILE
#define DBP_PROFILE 1
#endif

// The frontend's stack. DOSBox Pure mounts drives, mixes, runs its menu and
// restarts DOS on this task; zip reading alone has a 27 KB frame
// (drive_zip.cpp:1243-1245: a tinfl_decompressor and a 16 KB buffer).
#define FRONTEND_STACK (64 * 1024)

// How long the core may take to stop its thread at the end, and then to
// write its save zip. The zip is rewritten in place ("rb+", the central
// directory last: drive_union.cpp:361,546-551), so a restart in the middle
// of it loses every change the game saved: once the thread has stopped, wait
// long. A few MB to the card can take seconds.
#define UNLOAD_STOP_MS 5000
#define UNLOAD_SAVE_MS 120000

// How long the frontend may take to notice the power button (the menu, or
// the way out) before the input task leaves without it: the emulation hangs.
#define LEAVE_WATCHDOG_US (15 * 1000 * 1000)

// The core's CPU speed, for the heartbeat (include/cpu.h:59; Bit32s is
// int32_t, include/config.h:246).
extern int32_t CPU_CycleMax;

static char          content_path[DBP_PATH_MAX];
static const char*   content     = NULL;
static TaskHandle_t  front_task  = NULL;
static bool          core_loaded = false;  // retro_load_game succeeded and its thread runs
static double        core_fps    = 70.0;   // DOS frames a second (SET_SYSTEM_AV_INFO)
static uint32_t      codec_rate  = 32000;
static uint32_t      frames_run  = 0;
static TaskHandle_t  emu_task    = NULL;   // the core's emulation thread

// ---- leaving ----

// 0 running, 1 asked (power button), 2 the frontend leaves, 3 the input task
// leaves because the frontend did not.
static std::atomic<int> leave_state{0};
static int64_t          leave_asked_us = 0;

void dbp_request_leave(void) {
    if (leave_state.load() != 0) {
        return;
    }
    leave_asked_us = esp_timer_get_time();
    int expected   = 0;
    if (leave_state.compare_exchange_strong(expected, 1)) {
        ESP_LOGI(TAG, "Leaving asked");
    }
}

static uint32_t auto_leave_s = 0;

void dbp_tanmatsu_auto_leave(uint32_t seconds) {
    auto_leave_s = seconds;
}

void dbp_tanmatsu_key_script(const char* script) {
    dbp_input_set_script(script);
}

void dbp_tanmatsu_option(const char* key, const char* value) {
    dbp_option_override(key, value);
}

void dbp_tanmatsu_volume(int percent) {
    pages_volume_set(percent);
}

// Where the way out ends: the list of games (the app starts again), or the
// launcher.
static bool leave_to_launcher = false;

[[noreturn]] static void restart_to_launcher(void) {
    usb_mouse_stop();
    bsp_device_restart_to_launcher();
    for (;;) {
        vTaskDelay(portMAX_DELAY);
    }
}

// The power button goes back to the list of games. DOSBox Pure cannot start
// a second time in one run, so the app restarts: a plain restart keeps the
// launcher's app slot in RTC memory, and the app starts again. A run without
// a human (dbp_tanmatsu_auto_leave()) goes to the launcher, where BadgeLink
// is.
[[noreturn]] static void restart_to_list(void) {
    if (auto_leave_s != 0 || leave_to_launcher) {
        testplay_leaving(false);
        restart_to_launcher();
    }
    testplay_leaving(true);
    usb_mouse_stop();
    esp_restart();
}

// The input task's way out: the frontend is stuck (in retro_run, waiting for
// a frame that does not come). No save: the core cannot be stopped safely.
// Only syncs the log: a flush could wait on the card's lock, which the
// emulation thread may hold.
[[noreturn]] static void leave_without_core(void) {
    ESP_LOGW(TAG, "The emulation did not answer the power button in %d s: leaving without saving",
             (int)(LEAVE_WATCHDOG_US / 1000000));
    tpk_crashlog_pause(true);
    tpk_sdlog_sync();
    tpk_audio_stop();
    tpk_display_present_wait_ms(500);
    ESP_LOGI(TAG, "Leaving: done (no save)");
    tpk_sdlog_sync();
    vTaskDelay(pdMS_TO_TICKS(300));
    restart_to_list();
}

void dbp_leave_watchdog(void) {
    // The menu was asked for and the frontend does not open it: it is stuck
    // in retro_run, as when it does not answer the way out.
    if (leave_state.load() == 0 && dbp_input_menu_waits_us() >= LEAVE_WATCHDOG_US) {
        int expected = 0;
        if (leave_state.compare_exchange_strong(expected, 3)) {
            leave_without_core();
        }
        return;
    }
    if (leave_state.load() != 1 || esp_timer_get_time() - leave_asked_us < LEAVE_WATCHDOG_US) {
        return;
    }
    int expected = 1;
    if (leave_state.compare_exchange_strong(expected, 3)) {
        leave_without_core();
    }
}

// Set by __wrap_pthread_create when a thread did not start. The core ignores
// that (dbp_threads.h:26) and the next retro_run would wait for ever for a
// frame from the missing emulation thread; this happens again at each
// restart from the core's menu, in retro_run.
static std::atomic<bool> thread_failed{false};

extern "C" int __real_pthread_create(pthread_t* thread, const pthread_attr_t* attr, void* (*start)(void*), void* arg);
extern "C" int __wrap_pthread_create(pthread_t* thread, const pthread_attr_t* attr, void* (*start)(void*), void* arg) {
    const int res = __real_pthread_create(thread, attr, start, arg);
    if (res != 0) {
        thread_failed = true;
        ESP_LOGE(TAG, "pthread_create failed (%d): internal %u free, PSRAM %u free", res,
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    }
    return res;
}

static SemaphoreHandle_t unload_done = NULL;

static void unload_task(void* arg) {
    (void)arg;
    retro_unload_game();
    xSemaphoreGive(unload_done);
    vTaskSuspend(NULL);  // the badge restarts soon; no need to free the stack
}

// retro_unload_game() stops the emulation thread and writes the save zip
// (<save dir>/<name>.pure.zip). It waits for the thread without a limit, so it
// runs on a task of its own. We wait UNLOAD_STOP_MS for the thread to go,
// then UNLOAD_SAVE_MS for the save. Its stack is in PSRAM: deleting DOSBox
// runs the drives' destructors, deep and with large frames.
static bool unload_with_timeout(void) {
    unload_done = xSemaphoreCreateBinary();
    if (unload_done != NULL &&
        xTaskCreatePinnedToCoreWithCaps(unload_task, "dbp-unload", 64 * 1024, NULL, 5, NULL, 1,
                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) == pdPASS) {
        const int64_t start = esp_timer_get_time();
        while (xSemaphoreTake(unload_done, pdMS_TO_TICKS(100)) != pdTRUE) {
            const int64_t waited_ms = (esp_timer_get_time() - start) / 1000;
            // The thread is gone once the task list no longer has it (it can
            // linger in the list until the idle task frees it: then this
            // waits the long limit, which is the safe side).
            const bool thread_gone = xTaskGetHandle(DBP_EMU_THREAD_NAME) == NULL;
            if (waited_ms > (thread_gone ? UNLOAD_SAVE_MS : UNLOAD_STOP_MS)) {
                if (!thread_gone) {
                    return false;
                }
                ESP_LOGW(TAG, "Leaving: the save took over %d s", UNLOAD_SAVE_MS / 1000);
                return false;
            }
        }
        return true;
    }
    ESP_LOGW(TAG, "No task to unload on: unloading here, without a time limit");
    tpk_sdlog_flush();
    retro_unload_game();
    return true;
}

// main.c points stdout and stderr (DOSBox's own messages) at stdout.txt on
// the card. FAT writes a file's size only at fsync or close: without this the
// file reads as empty after every run (tanmatsu-skills, port-game references/symptoms.md). Not from the
// input task's way out: the emulation thread may hold the card's lock.
static void sync_stdout(void) {
    fflush(stdout);
    fsync(fileno(stdout));
}

// Each step logs and flushes, so that a hang shows where it was (the SNES
// port's builds 4 and 5 hung on the way out). Once the core did not stop in
// time, only sync: a flush could wait for the card's lock.
static void log_step(const char* step, bool flush) {
    ESP_LOGI(TAG, "Leaving: %s", step);
    if (flush) {
        tpk_sdlog_flush();
    } else {
        tpk_sdlog_sync();
    }
}

[[noreturn]] static void leave(void) {
    ESP_LOGI(TAG, "Leaving: %u frames run", (unsigned)frames_run);
    // Saving takes time without frames: the stall detector must not restart
    // the badge in the middle of it.
    tpk_crashlog_pause(true);
    tpk_sdlog_flush();
    pages_volume_save();
#if DBP_PROFILE && !defined(DOSBOX_RELEASE)
    // Before the unload: that ends the thread the profiler reads.
    log_step("writing the profile", true);
    tpk_profiler_stop(DBP_GAMES_DIR "/profile.bin");
#endif
    bool stopped = true;
    if (core_loaded) {
        log_step("stopping DOS and writing the save", true);
        stopped = unload_with_timeout();
        if (stopped) {
            // Only frees the core's picture buffers, and only safe once its
            // thread is gone.
            retro_deinit();
            sync_stdout();
            log_step("DOS stopped and saved", true);
        } else {
            log_step("DOS did not stop in time, going on without it", false);
        }
    }
    tpk_audio_stop();
    log_step("sound stopped", stopped);
    tpk_display_present_wait_ms(500);
    log_step("done", stopped);
    if (stopped) {
        tpk_sdlog_stop();
    } else {
        vTaskDelay(pdMS_TO_TICKS(300));  // let the log writer take the last lines
    }
    restart_to_list();
}

// ---- libretro callbacks ----

// The core's log: one line each, at most this long, to the SD card log.
#define LOG_LINE 240

static void RETRO_CALLCONV log_printf(enum retro_log_level level, const char* fmt, ...) {
    char    line[LOG_LINE];
    va_list args;
    va_start(args, fmt);
    int n = vsnprintf(line, sizeof(line), fmt, args);
    va_end(args);
    if (n < 0) {
        return;
    }
    size_t len = strlen(line);
    while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
        line[--len] = '\0';
    }
    static const char levels[] = "DIWE";
    const char        lv       = (unsigned)level < 4 ? levels[level] : '?';
    tpk_sdlog_printf("dbp %c %s%s\n", lv, line, (size_t)n >= sizeof(line) ? " [...]" : "");
}

static bool RETRO_CALLCONV environment(unsigned cmd, void* data) {
    switch (cmd) {
        case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
            // The core needs XRGB8888 (dosbox_pure_libretro.cpp:3078-3083).
            return data != NULL && *(const enum retro_pixel_format*)data == RETRO_PIXEL_FORMAT_XRGB8888;
        case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
            // Absolute paths: the core then skips getcwd (cross.cpp:159-163).
            *(const char**)data = DBP_SYSTEM_DIR;
            return true;
        case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY:
            *(const char**)data = DBP_SAVE_DIR;
            return true;
        case RETRO_ENVIRONMENT_GET_VARIABLE: {
            struct retro_variable* var   = (struct retro_variable*)data;
            const char*            value = dbp_option_value(var->key);
            if (value == NULL) {
                return false;  // the core's default
            }
            var->value = value;
            return true;
        }
        case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
            if (data != NULL) {
                *(bool*)data = false;  // options never change while running
            }
            return false;
        case RETRO_ENVIRONMENT_SET_KEYBOARD_CALLBACK:
            dbp_input_set_keyboard_callback(((const struct retro_keyboard_callback*)data)->callback);
            return true;
        case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
            ((struct retro_log_callback*)data)->log = log_printf;
            return true;
        case RETRO_ENVIRONMENT_SET_GEOMETRY:
            // video_cb carries the size of each frame: nothing to do.
            return true;
        case RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO: {
            const struct retro_system_av_info* av = (const struct retro_system_av_info*)data;
            if (av->timing.fps > 1.0) {
                core_fps = av->timing.fps;
            }
            ESP_LOGI(TAG, "DOS now %ux%u at %.3f Hz", av->geometry.base_width, av->geometry.base_height,
                     av->timing.fps);
            return true;
        }
        case RETRO_ENVIRONMENT_GET_THROTTLE_STATE:
            // Not answered: the core then runs one DOS frame per retro_run at
            // its own rate (dosbox_pure_libretro.cpp:3444-3451).
            return false;
        default: return false;
    }
}

static void RETRO_CALLCONV video_refresh(const void* data, unsigned width, unsigned height, size_t pitch) {
    dbp_video_refresh(data, width, height, pitch);
}

static void RETRO_CALLCONV audio_sample(int16_t left, int16_t right) {
    // The core only uses the batch call.
    (void)left;
    (void)right;
}

static size_t RETRO_CALLCONV audio_sample_batch(const int16_t* data, size_t frames) {
    return dbp_audio_batch(data, frames);
}

static void RETRO_CALLCONV input_poll(void) {
    dbp_input_poll();
}

static int16_t RETRO_CALLCONV input_state(unsigned port, unsigned device, unsigned index, unsigned id) {
    return dbp_input_state(port, device, index, id);
}

// ---- the frontend task ----

#ifndef DOSBOX_RELEASE
static void alloc_failed(size_t size, uint32_t caps, const char* function) {
    // Free sizes only: heap_caps_get_largest_free_block() walks the heap with
    // interrupts off and makes the panel blink.
    ESP_LOGW(TAG, "Allocation of %u bytes (caps 0x%x) failed in %s; internal %u free, PSRAM %u free",
             (unsigned)size, (unsigned)caps, function ? function : "?",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
}
#endif

// The emulation thread is a pthread with a 2 MB stack (dbp_threads.h:2,26).
// ESP-IDF puts pthread stacks in internal RAM unless told otherwise, and the
// core ignores a failed pthread_create, so set PSRAM and core 0 for every
// thread this task creates: at load, and at every restart from the menu.
static void set_emulation_thread_config(void) {
    esp_pthread_cfg_t cfg = esp_pthread_get_default_config();
    cfg.stack_alloc_caps  = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
    cfg.pin_to_core       = 0;
    cfg.prio              = 5;
    cfg.inherit_cfg       = false;
    cfg.thread_name       = DBP_EMU_THREAD_NAME;
    const esp_err_t res   = esp_pthread_set_cfg(&cfg);
    if (res != ESP_OK) {
        ESP_LOGE(TAG, "esp_pthread_set_cfg: %s: the emulation thread will not start", esp_err_to_name(res));
    }
}

static bool sound_ok = false;

static bool load_core(void) {
    struct retro_system_info sys;
    retro_get_system_info(&sys);
    ESP_LOGI(TAG, "%s %s", sys.library_name, sys.library_version);

    // The order the core expects (dosbox_pure_libretro.cpp:2108-3335).
    retro_set_environment(environment);
    retro_set_video_refresh(video_refresh);
    retro_set_audio_sample(audio_sample);
    retro_set_audio_sample_batch(audio_sample_batch);
    retro_set_input_poll(input_poll);
    retro_set_input_state(input_state);
    retro_init();
    dbp_options_log();

    set_emulation_thread_config();
    const size_t psram_before = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    // Path only (need_fullpath). No content: the core accepts NULL and
    // starts a DOS prompt with its start menu (dosbox_pure_libretro.cpp:3333).
    struct retro_game_info info;
    memset(&info, 0, sizeof(info));
    info.path       = content;
    // 8-bit pictures as colour numbers, converted by the PPA on core 1
    // (patch/dbp_raw8.h): the 32-bit scaler took 27% of core 0.
    dbp_raw8_enabled = true;
    const bool ok   = retro_load_game(content != NULL ? &info : NULL);
    const size_t psram_after = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    TaskHandle_t emu = xTaskGetHandle(DBP_EMU_THREAD_NAME);
    ESP_LOGI(TAG, "retro_load_game %s; PSRAM free %u before, %u after; emulation thread %s",
             ok ? "ok" : "FAILED", (unsigned)psram_before, (unsigned)psram_after, emu != NULL ? "running" : "MISSING");
    if (!ok) {
        return false;
    }
    if (emu == NULL || thread_failed.load()) {
        // retro_get_system_av_info would wait for it for ever.
        ESP_LOGE(TAG, "The emulation thread did not start (no PSRAM for its 2 MB stack?)");
        return false;
    }
    core_loaded = true;

    // Runs the first frame, and sets the core's sample rate: without this
    // call the core mixes nothing (dosbox_pure_libretro.cpp:3335-3365).
    struct retro_system_av_info av;
    memset(&av, 0, sizeof(av));
    retro_get_system_av_info(&av);
    if (av.timing.fps > 1.0) {
        core_fps = av.timing.fps;
    }
    const uint32_t core_rate = (uint32_t)lround(av.timing.sample_rate);
    ESP_LOGI(TAG, "First frame: %ux%u at %.3f Hz, sound %u Hz", av.geometry.base_width, av.geometry.base_height,
             av.timing.fps, (unsigned)core_rate);
    if (core_rate != 32000) {
        ESP_LOGW(TAG, "The core mixes at %u Hz, not 32000: converting from that", (unsigned)core_rate);
    }
    dbp_audio_init(core_rate, codec_rate);
    tpk_sdlog_sync();

#if DBP_PROFILE && !defined(DOSBOX_RELEASE)
    tpk_profiler_start(emu, 0);
#endif
    emu_task = emu;
    return true;
}

// The game's name for the menu's title: the last part of the content's
// path, or what runs without one.
static const char* game_name(void) {
    if (content == NULL) {
        return "DOS prompt";
    }
    const char* slash = strrchr(content, '/');
    return slash != NULL && slash[1] != '\0' ? slash + 1 : content;
}

// The app's menu, between two frames. DOS stands still for as long as it
// shows: see the top of this file.
static void run_menu(void) {
    const int64_t  opened   = esp_timer_get_time();
    const uint32_t frame_at = frames_run;
    dbp_input_menu_begin();
    tpk_crashlog_pause(true);  // the menu waits for the player: that is no stall
    const gamemenu_host_t host = {
        .game        = game_name(),
        .dosbox_menu = true,
        .volume      = pages_volume,
    };
    testplay_in_menu(true);
    const gamemenu_did_t did = gamemenu_run(&host);
    ESP_LOGI(TAG, "Menu: %d after %.1f s, at frame %u", (int)did, (esp_timer_get_time() - opened) / 1e6,
             (unsigned)frame_at);
    if (did == GAMEMENU_OTHER || did == GAMEMENU_LEAVE) {
        // Stopping DOS and writing what the game saved takes a moment
        gamemenu_busy(host.game, "Closing the game...");
        leave_to_launcher = did == GAMEMENU_LEAVE;
        int expected      = 0;
        leave_state.compare_exchange_strong(expected, 2);
        leave();
    }
    dbp_video_menu_closed();
    dbp_input_menu_end(did == GAMEMENU_DOSBOX_MENU);
    testplay_in_menu(false);
    tpk_crashlog_pause(false);
    tpk_crashlog_progress();
}

#ifdef DOSBOX_TEST
// A line for the test's record, when its script asks: the counters since
// the line before.
static void test_stats(void) {
    static int64_t           last_us;
    static uint32_t          last_frames, last_underruns, last_consumed;
    static dbp_video_stats_t last_video;
    const int64_t            now = esp_timer_get_time();
    uint32_t                 underruns = 0, consumed = 0;
    tpk_audio_ring_stats(&underruns, &consumed);
    dbp_video_stats_t video;
    dbp_video_get_stats(&video);
    tpk_panel_refresh_stats_t refresh;
    tpk_panel_refresh_stats(&refresh, true);
    const double secs = last_us != 0 ? (now - last_us) / 1e6 : 0.0;
    testplay_record("stats dosbox: frame %u, %.2f s, %.1f run/s, %.1f drawn/s, cycles %d, ring %u, underruns %u, "
                    "sound %.0f frames/s (codec %u Hz), refreshes %u, late %u, longest gap %u us, PSRAM free %u, "
                    "internal %u",
                    (unsigned)frames_run, secs, secs > 0 ? (frames_run - last_frames) / secs : 0.0,
                    secs > 0 ? (video.drawn - last_video.drawn) / secs : 0.0, (int)CPU_CycleMax,
                    (unsigned)tpk_audio_ring_level(), (unsigned)(underruns - last_underruns),
                    secs > 0 ? (consumed - last_consumed) / secs : 0.0, (unsigned)codec_rate,
                    (unsigned)refresh.refreshes, (unsigned)refresh.late, (unsigned)refresh.longest_us,
                    (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                    (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    last_us        = now;
    last_frames    = frames_run;
    last_underruns = underruns;
    last_consumed  = consumed;
    last_video     = video;
}
#endif

static void frontend_task(void* arg) {
    (void)arg;

    // The sound first: measuring the codec's real rate takes 1.2 s. (The
    // volume is set already, pages_volume_load(): tpk_audio keeps it and
    // sets it again at its start.)
    sound_ok = tpk_audio_ring_start() == ESP_OK;
    if (sound_ok) {
        codec_rate = tpk_audio_ring_measure_rate();
    } else {
        ESP_LOGE(TAG, "The sound did not start: running without it, paced by the clock");
    }
    dbp_audio_set_sound(sound_ok);
    dbp_audio_init(32000, codec_rate);
    if (!dbp_video_init()) {
        ESP_LOGE(TAG, "No display: running without a picture");
    }

    if (!load_core()) {
        ESP_LOGE(TAG, "DOSBox Pure did not start");
        int expected = 0;
        leave_state.compare_exchange_strong(expected, 2);
        leave();
    }

    // Draw or skip (tanmatsu-snes snes_port.c:826-863). Draw when the ring
    // holds enough sound to cover what a drawn frame costs, on top of the low
    // mark, and at least 1 frame in max_skip + 1. A test on the ring alone
    // starved the sound in Star Fox (snes build 12). Times are per retro_run,
    // without the wait in the ring (that is pacing, not work), as running
    // averages in us.
    double   drawn_avg   = 8000;
    double   skipped_avg = 4000;
    uint32_t max_skip    = 3;
    uint32_t skipped     = 0;

#ifndef DOSBOX_RELEASE
    int64_t           log_start     = esp_timer_get_time();
    uint32_t          log_run       = 0;
    uint64_t          log_run_us    = 0;  // retro_run time, without the ring wait
    uint64_t          log_wait_us   = dbp_audio_wait_us();
    // Run time in us (FREERTOS_GENERATE_RUN_TIME_STATS): what the emulation
    // thread used, and what was left idle on each core.
    uint32_t          log_emu_rt    = 0;
    uint32_t          log_idle0_rt  = ulTaskGetIdleRunTimeCounterForCore(0);
    uint32_t          log_idle1_rt  = ulTaskGetIdleRunTimeCounterForCore(1);
    uint32_t          log_underruns = 0;
    uint32_t          log_consumed  = 0;
    dbp_video_stats_t log_video;
    dbp_video_get_stats(&log_video);
    tpk_audio_ring_stats(&log_underruns, &log_consumed);
#endif

    for (;;) {
        if (leave_state.load() == 1) {
            int expected = 1;
            if (leave_state.compare_exchange_strong(expected, 2)) {
                leave();
            }
        }
        if (dbp_input_menu_wanted() && leave_state.load() == 0) {
            run_menu();
#ifndef DOSBOX_RELEASE
            // The heartbeat's 5 s begin again: the time in the menu is not the game's
            log_start     = esp_timer_get_time();
            log_run       = frames_run;
            log_run_us    = 0;
            log_wait_us   = dbp_audio_wait_us();
            log_idle0_rt  = ulTaskGetIdleRunTimeCounterForCore(0);
            log_idle1_rt  = ulTaskGetIdleRunTimeCounterForCore(1);
            if (emu_task != NULL) {
                TaskStatus_t status = {};
                vTaskGetInfo(emu_task, &status, pdFALSE, eRunning);
                log_emu_rt = (uint32_t)status.ulRunTimeCounter;
            }
            dbp_video_get_stats(&log_video);
            tpk_audio_ring_stats(&log_underruns, &log_consumed);
#endif
        }

        if (thread_failed.load()) {
            // A restart from the core's menu could not start its thread: the
            // next retro_run would wait for ever. The core cannot be unloaded
            // either (that waits for the thread too).
            ESP_LOGE(TAG, "The emulation thread did not start after a restart: leaving");
            core_loaded  = false;
            int expected = 0;
            leave_state.compare_exchange_strong(expected, 2);
            leave();
        }
        const uint32_t draw_at = CONFIG_TPK_AUDIO_RING_LOW + (uint32_t)(drawn_avg * codec_rate / 1e6);
        // Without sound the ring stays empty: it cannot say when to skip.
        dbp_video_want_draw(!sound_ok || tpk_audio_ring_level() >= draw_at || skipped >= max_skip);

        const uint64_t wait0 = dbp_audio_wait_us();
        const int64_t  t0    = esp_timer_get_time();
        retro_run();
        const int64_t  took  = esp_timer_get_time() - t0 - (int64_t)(dbp_audio_wait_us() - wait0);
        frames_run++;
#ifdef DOSBOX_TEST
        if (testplay_frame(dbp_video_last_by_ppa())) {
            test_stats();
        }
#endif
#ifndef DOSBOX_RELEASE
        if (auto_leave_s != 0 && frames_run == (uint32_t)(auto_leave_s * core_fps)) {
            ESP_LOGI(TAG, "Auto leave after %u s", (unsigned)auto_leave_s);
            dbp_request_leave();
        }
#endif

        const bool drawn = dbp_video_drew_last();
        skipped          = drawn ? 0 : skipped + 1;
        if (drawn) {
            drawn_avg = drawn_avg * 0.9 + took * 0.1;
        } else {
            skipped_avg = skipped_avg * 0.9 + took * 0.1;
        }
        {
            // Drawing 1 frame in k fits the frame when
            // (drawn + (k - 1) x skipped) / k <= the budget, a frame less 3 ms.
            const double budget = 1e6 / core_fps - 3000;
            uint32_t     k      = 4;
            if (skipped_avg < budget - 500) {
                while (k < 8 && (drawn_avg + (k - 1) * skipped_avg) / k > budget) {
                    k++;
                }
            } else {
                k = 8;
            }
            max_skip = k - 1;
        }

        tpk_crashlog_progress();
#ifndef DOSBOX_RELEASE
        if (frames_run == 1) {
            tpk_sdlog_sync();
        }
        log_run_us += (uint64_t)(took > 0 ? took : 0);
        const int64_t now = esp_timer_get_time();
        if (now - log_start >= 5000000) {
            const double      secs = (now - log_start) / 1e6;
            const uint32_t    runs = frames_run - log_run;
            dbp_video_stats_t video;
            dbp_video_get_stats(&video);
            uint32_t underruns, consumed;
            tpk_audio_ring_stats(&underruns, &consumed);
            tpk_display_stats_t shown;
            tpk_display_get_stats(&shown);
            const uint64_t wait   = dbp_audio_wait_us();
            const uint32_t drawn_n = video.drawn - log_video.drawn;
            TaskStatus_t   emu_status = {};
            if (emu_task != NULL) {
                vTaskGetInfo(emu_task, &emu_status, pdFALSE, eRunning);
            }
            const uint32_t idle0 = ulTaskGetIdleRunTimeCounterForCore(0);
            const uint32_t idle1 = ulTaskGetIdleRunTimeCounterForCore(1);
            const double   wall  = (double)(now - log_start);
            // The SD log cuts lines at 255 characters: two lines.
            tpk_sdlog_printf(
                "dbp: %.1f run/s, %.1f drawn/s (1 in %u, %u by PPA), DOS %ux%u at %.2f Hz; per run %.2f ms (draw "
                "%.2f ms), ring wait %.2f ms; ring %u, %u underruns, %.0f Hz taken of %u\n",
                runs / secs, drawn_n / secs, (unsigned)(max_skip + 1), (unsigned)(video.ppa - log_video.ppa),
                video.width, video.height, core_fps,
                runs ? log_run_us / 1000.0 / runs : 0.0,
                drawn_n ? (video.draw_us - log_video.draw_us) / 1000.0 / drawn_n : 0.0,
                runs ? (wait - log_wait_us) / 1000.0 / runs : 0.0, (unsigned)tpk_audio_ring_level(),
                (unsigned)(underruns - log_underruns), (consumed - log_consumed) / secs, (unsigned)codec_rate);
            tpk_sdlog_printf(
                "dbp: cycles %d; emulation thread %.0f%%, idle core 0 %.0f%%, core 1 %.0f%%; internal %u, PSRAM "
                "%u free, stack %u; display %u shown, %u replaced, %u timeouts\n",
                (int)CPU_CycleMax, (uint32_t)(emu_status.ulRunTimeCounter - log_emu_rt) * 100.0 / wall,
                (uint32_t)(idle0 - log_idle0_rt) * 100.0 / wall, (uint32_t)(idle1 - log_idle1_rt) * 100.0 / wall,
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM), (unsigned)uxTaskGetStackHighWaterMark(NULL),
                (unsigned)shown.presented, (unsigned)shown.replaced, (unsigned)shown.signal_timeouts);
            log_emu_rt   = (uint32_t)emu_status.ulRunTimeCounter;
            log_idle0_rt = idle0;
            log_idle1_rt = idle1;
            tpk_sdlog_sync();
            sync_stdout();
            log_start     = now;
            log_run       = frames_run;
            log_run_us    = 0;
            log_wait_us   = wait;
            log_underruns = underruns;
            log_consumed  = consumed;
            log_video     = video;
        }
#endif
    }
}

// ---- start ----

// The BSP reads the keyboard in a task of priority 0 (tanmatsu-amiga
// port.c:1769-1787): with both cores busy it would wait for a gap and keys
// would lag or get lost. It blocks on a semaphore, so above us it only takes
// what the keys need.
static void raise_keyboard_task(void) {
    // FreeRTOS keeps the first configMAX_TASK_NAME_LEN - 1 characters
    static const char full[] = "Tanmatsu coprocessor interrupt task";
    char              name[configMAX_TASK_NAME_LEN];
    const size_t      keep = sizeof(full) - 1 < sizeof(name) - 1 ? sizeof(full) - 1 : sizeof(name) - 1;
    memcpy(name, full, keep);
    name[keep]               = '\0';
    TaskHandle_t coprocessor = xTaskGetHandle(name);
    if (coprocessor != NULL) {
        vTaskPrioritySet(coprocessor, 7);
    } else {
        ESP_LOGW(TAG, "No coprocessor task \"%s\": keys may lag", name);
    }
}

static void make_dir(const char* path) {
    if (mkdir(path, 0777) != 0 && errno != EEXIST) {
        ESP_LOGW(TAG, "Cannot make %s: %s", path, strerror(errno));
    }
}

void dbp_tanmatsu_run(const char* content_arg, QueueHandle_t input_queue) {
    if (content_arg != NULL && content_arg[0] != '\0') {
        if (strlen(content_arg) >= sizeof(content_path)) {
            ESP_LOGE(TAG, "Path too long, starting without it: %s", content_arg);
        } else {
            snprintf(content_path, sizeof(content_path), "%s", content_arg);
            content = content_path;
        }
    }
    ESP_LOGI(TAG, "DOSBox Pure: %s", content ? content : "no game, DOS prompt and start menu");
#ifndef DOSBOX_RELEASE
    heap_caps_register_failed_alloc_callback(alloc_failed);
#endif
    tpk_crashlog_watch();
    make_dir(DBP_GAMES_DIR);
    make_dir(DBP_SAVE_DIR);
    make_dir(DBP_SYSTEM_DIR);
    if (TPK_AUDIO_SAMPLE_RATE != 32000) {
        ESP_LOGW(TAG, "CONFIG_TPK_AUDIO_SAMPLE_RATE is %d, not 32000: the codec runs far from the core's rate",
                 TPK_AUDIO_SAMPLE_RATE);
    }

    raise_keyboard_task();
    // Above the tasks we start, until they all run (tanmatsu-snes: without
    // this, USB started 50 s late).
    const UBaseType_t priority = uxTaskPriorityGet(NULL);
    vTaskPrioritySet(NULL, 6);
    dbp_input_start(input_queue);
    // Internal RAM for the stack: it is used all the time. PSRAM if that fails.
    if (xTaskCreatePinnedToCore(frontend_task, "dbp-front", FRONTEND_STACK, NULL, 5, &front_task, 1) != pdPASS) {
        ESP_LOGW(TAG, "No internal RAM for the frontend's stack: using PSRAM");
        if (xTaskCreatePinnedToCoreWithCaps(frontend_task, "dbp-front", FRONTEND_STACK, NULL, 5, &front_task, 1,
                                            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
            ESP_LOGE(TAG, "The frontend task did not start");
            tpk_sdlog_flush();
            tpk_sdlog_stop();
            restart_to_launcher();
        }
    }
    vTaskPrioritySet(NULL, priority);
    for (;;) {
        vTaskDelay(portMAX_DELAY);
    }
}
