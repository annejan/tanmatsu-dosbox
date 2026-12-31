// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// DOSBox for Tanmatsu: brings up the badge, lists the games on the SD card,
// lets the player choose one (or a bare DOS prompt), and hands over to
// DOSBox Pure (components/dosbox) or to the tiny386 PC (components/t386).
// The list and the messages are pages of the app's menu (components/dosmenu,
// on the port kit's tpk_menu): badge keys, a gamepad or a mouse work them.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "bsp/device.h"
#include "bsp/display.h"
#include "bsp/input.h"
#include "bsp/storage.h"
#include "dbp_tanmatsu.h"
#include "dosdirs.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "gamelist.h"
#include "gamemenu.h"
#include "miniz.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "pages.h"
#include "sdkconfig.h"
#include "t386_tanmatsu.h"
#include "testplay.h"
#include "tpk_crashlog.h"
#include "tpk_sdlog.h"
#include "usb_mouse.h"

static char const TAG[] = "main";

#define SD_ROOT "/sd"

// DOS games keep their files open through DOS handles, and DOSBox adds the
// log, stdout.txt and the save zip: the BSP's 10 open files are too few.
#define SD_MAX_FILES 24

// The last choice, so the next start has it selected.
#define NVS_NAMESPACE DOS_NVS
#define NVS_KEY_LAST  "last"

// A folder with this file is a PC for tiny386 (components/t386), not a game
// for DOSBox: the ini names its BIOS and disk images.
#define T386_INI GAMELIST_PC_INI

// The FreeDOS PC that comes with the app (metadata.json assets): its C:
// disk, packed (tools/t386/mkfreedos.py), and the BIOS images are in the
// app's folder. The first start unpacks the disk to FREEDOS_DIR, outside the
// app's folder: the launcher deletes that folder on an update, and the disk
// holds what the user installs on it.
#define FREEDOS_NAME   "freedos"
#define FREEDOS_DIR    DBP_GAMES_DIR "/" FREEDOS_NAME
#define FREEDOS_PACKED "hda.img.z"
#define FREEDOS_SIZE   (32u << 20)  // hda.img: what the packed image unpacks to
static const char* const APP_DIRS[] = DOS_APP_DIRS;

// Back to the list of games after a game: the app starts again, as the
// engines cannot start a second time in one run. A plain restart keeps the
// launcher's app slot in RTC memory.
static void back_to_list(void) __attribute__((noreturn));
static void back_to_list(void) {
    ESP_LOGI(TAG, "Back to the list of games");
    pages_volume_save();
    testplay_leaving(true);
    usb_mouse_stop();
    tpk_sdlog_flush();
    tpk_sdlog_stop();
    esp_restart();
}

static void leave(void) __attribute__((noreturn));
static void leave(void) {
    ESP_LOGI(TAG, "To the launcher");
    pages_volume_save();
    testplay_leaving(false);
    usb_mouse_stop();
    tpk_sdlog_flush();
    tpk_sdlog_stop();
    bsp_device_restart_to_launcher();
    for (;;) vTaskDelay(portMAX_DELAY);
}

// Shows a message until the player answers it, then returns to the launcher.
static void fatal_message(const char* head, const char* text) __attribute__((noreturn));
static void fatal_message(const char* head, const char* text) {
    ESP_LOGE(TAG, "%s: %s", head, text);
    tpk_sdlog_flush();
    gamemenu_error(head, text);
    leave();
}

// The BSP owns the SD card. A card that was busy in the launcher a moment ago
// can need a second try.
static esp_err_t mount_sd_card(void) {
    esp_err_t err = ESP_FAIL;
    for (int attempt = 0; attempt < 3; attempt++) {
        err = bsp_storage_mount_advanced(BSP_STORAGE_TYPE_SDCARD, SD_ROOT, SD_MAX_FILES, false);
        if (err == ESP_OK) {
            return ESP_OK;
        }
        ESP_LOGW(TAG, "SD mount attempt %d failed: %s", attempt + 1, esp_err_to_name(err));
        vTaskDelay(pdMS_TO_TICKS(300));
    }
    return err;
}

// The app folder that holds the packed FreeDOS disk and the BIOS images, or
// NULL.
static const char* freedos_app_dir(void) {
    for (size_t i = 0; i < sizeof(APP_DIRS) / sizeof(APP_DIRS[0]); i++) {
        char        path[64];
        struct stat st;
        snprintf(path, sizeof(path), "%s/" FREEDOS_PACKED, APP_DIRS[i]);
        if (stat(path, &st) == 0) {
            return APP_DIRS[i];
        }
    }
    return NULL;
}

// Unpacks the FreeDOS disk from the app's folder to FREEDOS_DIR and writes
// its tiny386.ini, last, so that a cut-short unpack starts again. The packed
// file is a zlib stream; the ROM's inflate (tinfl) unpacks it.
static bool unpack_freedos(void) {
    const char* app = freedos_app_dir();
    if (app == NULL) {
        return false;
    }
    char path[96];
    snprintf(path, sizeof(path), "%s/" FREEDOS_PACKED, app);
    mkdir(DBP_GAMES_DIR, 0777);
    mkdir(FREEDOS_DIR, 0777);
    // The unpacked bytes go to the card 512 KB at a time, from a buffer on
    // the 128-byte cache line: the SD host DMAs only from such a buffer, and
    // reads any other through its 2 KB bounce buffer (80.7 s for 32 MB).
    const size_t        IN      = 16384;
    const size_t        OUT     = 512 * 1024;
    FILE*               in      = fopen(path, "rb");
    FILE*               out     = fopen(FREEDOS_DIR "/hda.img", "wb");
    uint8_t*            inbuf   = malloc(IN);
    uint8_t*            dict    = malloc(TINFL_LZ_DICT_SIZE);
    uint8_t*            outbuf  = heap_caps_aligned_alloc(128, OUT, MALLOC_CAP_SPIRAM);
    tinfl_decompressor* d       = malloc(sizeof(tinfl_decompressor));
    bool                ok      = in != NULL && out != NULL && inbuf != NULL && dict != NULL && outbuf != NULL && d != NULL;
    size_t              total   = 0, next_shown = 0, out_at = 0;
    tinfl_status        status  = TINFL_STATUS_FAILED;
    const int64_t       started = esp_timer_get_time();
    if (ok) {
        tinfl_init(d);
        size_t in_avail = 0, in_at = 0, dict_at = 0;
        bool   eof      = false;
        for (;;) {
            if (in_at == in_avail && !eof) {
                in_avail = fread(inbuf, 1, IN, in);
                in_at    = 0;
                eof      = in_avail < IN;
            }
            size_t in_n  = in_avail - in_at;
            size_t out_n = TINFL_LZ_DICT_SIZE - dict_at;
            status       = tinfl_decompress(d, inbuf + in_at, &in_n, dict, dict + dict_at, &out_n,
                                            TINFL_FLAG_PARSE_ZLIB_HEADER | (eof ? 0 : TINFL_FLAG_HAS_MORE_INPUT));
            in_at += in_n;
            for (size_t done = 0; done < out_n;) {
                size_t n = out_n - done < OUT - out_at ? out_n - done : OUT - out_at;
                memcpy(outbuf + out_at, dict + dict_at + done, n);
                out_at += n;
                done += n;
                if (out_at == OUT) {
                    if (fwrite(outbuf, 1, OUT, out) != OUT) {
                        status = TINFL_STATUS_FAILED;
                        break;
                    }
                    out_at = 0;
                }
            }
            if (status == TINFL_STATUS_FAILED) {
                break;
            }
            dict_at = (dict_at + out_n) & (TINFL_LZ_DICT_SIZE - 1);
            total += out_n;
            if (total >= next_shown) {
                char message[64];
                snprintf(message, sizeof(message), "Unpacking FreeDOS: %u of %u MB", (unsigned)(total >> 20),
                         FREEDOS_SIZE >> 20);
                gamemenu_busy(FREEDOS_NAME, message);
                testplay_page();
                next_shown += 1u << 20;
            }
            if (status <= TINFL_STATUS_DONE) {
                break;
            }
        }
        if (status == TINFL_STATUS_DONE && out_at != 0 && fwrite(outbuf, 1, out_at, out) != out_at) {
            status = TINFL_STATUS_FAILED;
        }
    }
    heap_caps_free(outbuf);
    free(d);
    free(dict);
    free(inbuf);
    if (in != NULL) {
        fclose(in);
    }
    if (out != NULL && fclose(out) != 0) {
        ok = false;
    }
    ok = ok && status == TINFL_STATUS_DONE && total == FREEDOS_SIZE;
    ESP_LOGI(TAG, "FreeDOS: %s unpacked to %u bytes in %.1f s, %s", path, (unsigned)total,
             (esp_timer_get_time() - started) / 1e6, ok ? "done" : "failed");
    if (!ok) {
        return false;
    }
    FILE* ini = fopen(FREEDOS_DIR "/" T386_INI ".new", "w");
    if (ini == NULL) {
        return false;
    }
    fprintf(ini,
            "; The FreeDOS PC (tiny386). Written by the app on the first start:\n"
            "; the BIOS images are in the app's folder, the disk is hda.img here.\n"
            "[pc]\nbios = %s/bios.bin\nvga_bios = %s/vgabios.bin\nhda = " FREEDOS_DIR "/hda.img\n"
            "mem_size = 16M\nvga_mem_size = 1M\nfill_cmos = 1\n[cpu]\ngen = 4\nfpu = 1\n",
            app, app);
    if (fclose(ini) != 0 || rename(FREEDOS_DIR "/" T386_INI ".new", FREEDOS_DIR "/" T386_INI) != 0) {
        return false;
    }
    return true;
}

// The name chosen last time, or "" for the DOS prompt or none.
static void load_last(char* out, size_t size) {
    out[0]              = '\0';
    nvs_handle_t handle = 0;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle) != ESP_OK) {
        return;
    }
    size_t length = size;
    if (nvs_get_str(handle, NVS_KEY_LAST, out, &length) != ESP_OK) {
        out[0] = '\0';
    }
    nvs_close(handle);
}

static void save_last(const char* name) {
    nvs_handle_t handle = 0;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) {
        return;
    }
    if (nvs_set_str(handle, NVS_KEY_LAST, name) == ESP_OK) {
        nvs_commit(handle);
    }
    nvs_close(handle);
}

void app_main(void) {
    const bool crashed = tpk_crashlog_pending();
#if !CONFIG_TPK_CRASHLOG
    // Without the panic wrapper nothing clears the app slot after a crash:
    // go to the launcher instead of starting again, so a crash cannot loop.
    if (tpk_crashlog_previous_reset_crashed()) {
        bsp_device_restart_to_launcher();
    }
#endif

    esp_err_t res = nvs_flash_init();
    if (res == ESP_ERR_NVS_NO_FREE_PAGES || res == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }

    // RGB565 with two DPI framebuffers: tpk_display draws straight into the
    // one that is not on screen (tpk_display.c, tpk_display_init()).
    const bsp_configuration_t bsp_configuration = {
        .display =
            {
                .requested_color_format = BSP_DISPLAY_COLOR_FORMAT_16_565RGB,
                .num_fbs                = 2,
            },
    };
    res = bsp_device_initialize(&bsp_configuration);
    if (res != ESP_OK) {
        ESP_LOGE(TAG, "Failed to initialize the BSP: %s", esp_err_to_name(res));
        bsp_device_restart_to_launcher();
        return;
    }

    // The display and the menu: from here on the app can say what is wrong.
    // The volume is the one the player set last in this app, else the launcher's.
    if (!pages_init()) {
        bsp_device_restart_to_launcher();
        return;
    }
    pages_volume_load();

    if (mount_sd_card() != ESP_OK) {
        if (crashed) {
            // Nowhere to write the report: do not keep the player waiting.
            bsp_device_restart_to_launcher();
            return;
        }
        fatal_message("No SD card", "Put your DOS games in the folder /dosbox on an SD card:\n"
                                    "a folder or a .zip file for each game.");
    }

    // The games folder holds the log too, so make it first.
    mkdir(DBP_GAMES_DIR, 0777);
    // A test build: the record of the test, and which part of it this run is
    const bool test_ok = testplay_begin();
#ifndef DOSBOX_RELEASE
    // The P4 has no serial console on the Tanmatsu: keep the log on the card.
    tpk_sdlog_start(DBP_LOG_PATH, DBP_LOG_OLD_PATH);
    // DOSBox's own messages, on stdout and stderr. With picolibc, stderr is a
    // plain global pointer that shares one static stream with stdout, and
    // freopen() on that does not take: point them at a new stream instead.
    // tpk_sdlog keeps the console it saw at the start. A run that only
    // reports a crash keeps the crashed run's stdout.txt.
    FILE* game_log = crashed ? NULL : fopen(DBP_GAMES_DIR "/stdout.txt", "w");
    if (game_log != NULL) {
        setvbuf(game_log, NULL, _IOLBF, 512);
        stderr = game_log;
        stdout = game_log;
    }
#endif
    // The ELF hash changes at every link: sha256sum of the saved ELF files
    // finds the build that wrote this log.
    const esp_app_desc_t* app = esp_app_get_description();
    char                  elf[17];
    esp_app_get_elf_sha256(elf, sizeof(elf));
    ESP_LOGI(TAG, "DOSBox for Tanmatsu %s, built %s %s, ELF %s", app->version, app->date, app->time, elf);

    // A crash early in start-up must not take its own report with it: write
    // the previous one now, and get it onto the card. The release has no log:
    // this file is all that a crash or a stall leaves there.
    tpk_crashlog_report_file(DBP_GAMES_DIR "/crash.txt");
    tpk_sdlog_flush();
    if (crashed || !test_ok) {
        // This run only reports the crash of the previous one: if DOSBox
        // crashes at start, it must not start again and again.
        tpk_sdlog_stop();
        bsp_device_restart_to_launcher();
        return;
    }
    // The stall detector is not started here: the picker waits for the
    // player as long as it takes. DOSBox starts it (dbp_tanmatsu_run()).

    QueueHandle_t queue = NULL;
    if (bsp_input_get_queue(&queue) != ESP_OK || queue == NULL) {
        // No keys to answer a message with
        ESP_LOGE(TAG, "The keyboard did not start");
        leave();
    }
    // A USB mouse for both engines, and USB keyboards (3 s from now).
    usb_mouse_start();

    // The list lives in PSRAM: about 72 KB that internal RAM needs more.
    gamelist_entry_t* entries = heap_caps_calloc(GAMELIST_MAX, sizeof(gamelist_entry_t), MALLOC_CAP_SPIRAM);
    tpk_row_t*        rows    = heap_caps_calloc(GAMELIST_MAX, sizeof(tpk_row_t), MALLOC_CAP_SPIRAM);
    if (entries == NULL || rows == NULL) {
        fatal_message("Out of memory", "There is no memory for the list of games.");
    }
    struct stat st;
    // The FreeDOS PC is not unpacked yet (or not to the end: the ini is
    // written last), and the app's folder has the packed disk.
    const bool unpack = stat(FREEDOS_DIR "/" T386_INI, &st) != 0 && freedos_app_dir() != NULL;
    bool       more   = false;
    const int  count  = gamelist_find(entries, DBP_GAMES_DIR, DBP_PATH_MAX, unpack ? FREEDOS_NAME : NULL, &more);
    ESP_LOGI(TAG, "%d game(s) in " DBP_GAMES_DIR "%s", count - 1, more ? ", and more that the list does not hold" : "");

    char last[GAMELIST_NAME];
    load_last(last, sizeof(last));
    int selected = 0;
    for (int i = 1; i < count && last[0] != '\0'; i++) {
        if (strcmp(entries[i].name, last) == 0) {
            selected = i;
            break;
        }
    }

#ifndef DOSBOX_RELEASE
    // A run without a human: /sd/dosbox/autorun.txt holds the content (under
    // /sd/dosbox, may end in #PROGRAM.EXE inside a zip; "-" for the DOS
    // prompt) and, on the next line, the seconds before leaving by itself.
    // Any further lines are keys to press: "<seconds> <key> [down|up]"
    // (dbp_tanmatsu_key_script()), or core options for this run:
    // "opt <key>=<value>". They start at 15% volume ("volume <0-100>"). It is renamed first, so a crash does not
    // start it again.
    {
        FILE* f = fopen(DBP_GAMES_DIR "/autorun.txt", "r");
        if (f != NULL) {
            static char auto_path[DBP_PATH_MAX];
            static char keys[2048];
            char        name[GAMELIST_NAME] = "";
            char        line[32]           = "";
            unsigned    seconds            = 0;
            size_t      keys_len           = 0;
            if (fgets(name, sizeof(name), f) != NULL) {
                name[strcspn(name, "\r\n")] = '\0';
                if (fgets(line, sizeof(line), f) == NULL || sscanf(line, "%u", &seconds) != 1) {
                    seconds = 0;
                }
                keys_len = fread(keys, 1, sizeof(keys) - 1, f);
            }
            keys[keys_len] = '\0';
            fclose(f);
            remove(DBP_GAMES_DIR "/autorun-done.txt");
            rename(DBP_GAMES_DIR "/autorun.txt", DBP_GAMES_DIR "/autorun-done.txt");
            if (strncmp(name, "!t386 ", 6) == 0) {
                // "!t386 <ini under /sd/dosbox>": the second engine
                static char ini[DBP_PATH_MAX + 16];
                snprintf(ini, sizeof(ini), DBP_GAMES_DIR "/%s", name + 6);
                pages_set_engine(true);
                tpk_sdlog_flush();
                t386_tanmatsu_run(ini, seconds, keys);
                tpk_sdlog_flush();
                vTaskDelay(pdMS_TO_TICKS(500));
                leave();
            }
            if (strcmp(name, "!jitspike") == 0) {
                extern void jitspike_run(void);
                jitspike_run();
                vTaskDelay(pdMS_TO_TICKS(1000));
                leave();
            }
            if (name[0] != '\0') {
                free(entries);
                const char* auto_content = NULL;
                if (strcmp(name, "-") != 0) {
                    snprintf(auto_path, sizeof(auto_path), DBP_GAMES_DIR "/%s", name);
                    auto_content = auto_path;
                }
                ESP_LOGI(TAG, "Autorun: %s, leaving after %u s", auto_content ? auto_content : "the DOS prompt",
                         seconds);
                tpk_sdlog_flush();
                dbp_tanmatsu_auto_leave(seconds);
                dbp_tanmatsu_key_script(keys);
                // Quiet unless asked: unattended runs happen at night too.
                dbp_tanmatsu_volume(15);
                // "opt <key>=<value>" lines: core options for this run.
                for (char* line = keys; line != NULL && *line != '\0';) {
                    char* end = strchr(line, '\n');
                    if (end != NULL) {
                        *end = '\0';
                    }
                    line[strcspn(line, "\r")] = '\0';
                    char* eq = strchr(line, '=');
                    if (strncmp(line, "volume ", 7) == 0) {
                        dbp_tanmatsu_volume(atoi(line + 7));
                    } else if (strncmp(line, "opt ", 4) == 0 && eq != NULL) {
                        *eq = '\0';
                        dbp_tanmatsu_option(line + 4, eq + 1);
                    }
                    line = end != NULL ? end + 1 : NULL;
                }
                xQueueReset(queue);
                t386_area_to_heap();
                dbp_tanmatsu_run(auto_content, queue);
            }
        }
    }
#endif

    testplay_record("the list shows: %d rows%s", count, more ? ", more on the card" : "");
    testplay_in_list(true);
    testplay_start();
    const bool chose = gamemenu_list(entries, count, rows, &selected, more);
    testplay_in_list(false);
    if (!chose) {
        leave();
    }
    const int choice = selected;
    testplay_record("chosen: row %d, %s", choice, entries[choice].name);

    // Static: the engines keep the path for as long as they run.
    static char name[GAMELIST_NAME];
    static char content_path[sizeof(DBP_GAMES_DIR) + GAMELIST_NAME + sizeof(T386_INI) + 2];
    const bool  pc      = entries[choice].pc;
    const bool  new_pc  = entries[choice].unpack;
    const char* content = NULL;
    snprintf(name, sizeof(name), "%s", entries[choice].name);
    free(rows);
    free(entries);
    save_last(choice == 0 ? "" : name);

    if (pc) {
        // The second engine: tiny386 boots the PC that the folder's ini describes.
        if (new_pc && !unpack_freedos()) {
            fatal_message("FreeDOS did not unpack", "Is there 32 MB free on the SD card?");
        }
        snprintf(content_path, sizeof(content_path), DBP_GAMES_DIR "/%s/" T386_INI, name);
        pages_set_engine(true);
        gamemenu_busy(name, "Starting. The power button opens the menu");
        ESP_LOGI(TAG, "Starting tiny386: %s", content_path);
        tpk_sdlog_flush();
        if (!t386_tanmatsu_run(content_path, 0, NULL)) {
            fatal_message("The tiny386 engine is missing", "Its file, t386.plg, is not on the card or is from another\n"
                                                           "version. Install the app again.");
        }
        tpk_sdlog_flush();
        vTaskDelay(pdMS_TO_TICKS(500));
        if (pages_leave_to_launcher()) {
            leave();
        }
        back_to_list();
    }
    if (choice != 0) {
        snprintf(content_path, sizeof(content_path), DBP_GAMES_DIR "/%s", name);
        content = content_path;
    }
    gamemenu_busy(name, "Starting. The power button opens the menu");
    ESP_LOGI(TAG, "Starting %s", content != NULL ? content : "the DOS prompt");
    tpk_sdlog_flush();

    // Keys pressed while the list was up are not for DOS.
    xQueueReset(queue);
    t386_area_to_heap();
    dbp_tanmatsu_run(content, queue);
}
