// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// DOSBox for Tanmatsu: brings up the badge, lists the games on the SD card,
// lets the player choose one (or a bare DOS prompt), and hands over to
// DOSBox Pure (components/dosbox).

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include "bsp/device.h"
#include "bsp/display.h"
#include "bsp/input.h"
#include "bsp/storage.h"
#include "dbp_tanmatsu.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "miniz.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "pax_fonts.h"
#include "pax_gfx.h"
#include "pax_text.h"
#include "sdkconfig.h"
#include "tpk_crashlog.h"
#include "tpk_sdlog.h"
#include "t386_tanmatsu.h"
#include "usb_mouse.h"

static char const TAG[] = "main";

#define SD_ROOT "/sd"
// What the player sees on the card: DBP_GAMES_DIR without the mount point.
#define GAMES_FOLDER_SHOWN "/dosbox"

// DOS games keep their files open through DOS handles, and DOSBox adds the
// log, stdout.txt and the save zip: the BSP's 10 open files are too few.
#define SD_MAX_FILES 24

// The list: the DOS prompt and up to 256 games. FAT names are at most 255
// characters, so every name on the card fits.
#define MAX_GAMES    256
#define MAX_ENTRIES  (MAX_GAMES + 1)
#define NAME_MAX_LEN 256

// The look of the screens on the 800x480 panel. The sky mono font is 7x9
// pixels: at 18 it is scaled by exactly 2 and stays sharp.
#define MARGIN_X      40
#define TITLE_SIZE    36
#define HELP_SIZE     14
#define TEXT_SIZE     18
#define LIST_TOP      112
#define ROW_HEIGHT    28
#define LIST_ROWS     11
#define LABEL_CHARS   50  // 14-pixel characters that fit between the margins
#define COLOR_BACK    0xFF0000AA  // the DOS blue
#define COLOR_TITLE   0xFFFFFF55
#define COLOR_TEXT    0xFFFFFFFF
#define COLOR_DIM     0xFFAAAAAA
#define COLOR_BAR     0xFF00AAAA
#define COLOR_BAR_TXT 0xFF000000

// The last choice, so the next start has it selected.
#define NVS_NAMESPACE "dosbox"
#define NVS_KEY_LAST  "last"

typedef struct {
    char name[NAME_MAX_LEN];
    bool folder;
    bool pc;      // a folder with tiny386.ini: the second engine runs it
    bool unpack;  // the FreeDOS PC, not yet unpacked from the app's folder
} entry_t;

// A folder with this file is a PC for tiny386 (components/t386), not a game
// for DOSBox: the ini names its BIOS and disk images.
#define T386_INI "tiny386.ini"

// The FreeDOS PC that comes with the app (metadata.json assets): its C:
// disk, packed (tools/t386/mkfreedos.py), and the BIOS images are in the
// app's folder. The first start unpacks the disk to FREEDOS_DIR, outside the
// app's folder: the launcher deletes that folder on an update, and the disk
// holds what the user installs on it.
#define FREEDOS_NAME   "freedos"
#define FREEDOS_DIR    DBP_GAMES_DIR "/" FREEDOS_NAME
#define FREEDOS_PACKED "hda.img.z"
#define FREEDOS_SIZE   (32u << 20)  // hda.img: what the packed image unpacks to
static const char* const APP_DIRS[] = {"/sd/apps/com.annejan.dosbox", "/int/apps/com.annejan.dosbox"};

// One picture as large as the panel, kept while the picker runs so a key
// press does not allocate 750 KB again.
static pax_buf_t screen;
static bool      screen_ready;
static size_t    panel_h_res, panel_v_res;

// Makes the picture, turned the way the panel is. Only used before DOSBox
// owns the display.
static bool screen_init(void) {
    if (screen_ready) {
        return true;
    }
    bsp_display_color_format_t format = 0;
    bsp_display_endianness_t   endian = 0;
    if (bsp_display_get_parameters(&panel_h_res, &panel_v_res, &format, &endian) != ESP_OK) {
        return false;
    }
    if (!pax_buf_init(&screen, NULL, panel_h_res, panel_v_res, PAX_BUF_16_565RGB)) {
        return false;
    }
    pax_buf_reversed(&screen, endian == BSP_DISPLAY_ENDIAN_BIG);
    switch (bsp_display_get_default_rotation()) {
        case BSP_DISPLAY_ROTATION_90:
            pax_buf_set_orientation(&screen, PAX_O_ROT_CCW);
            break;
        case BSP_DISPLAY_ROTATION_180:
            pax_buf_set_orientation(&screen, PAX_O_ROT_HALF);
            break;
        case BSP_DISPLAY_ROTATION_270:
            pax_buf_set_orientation(&screen, PAX_O_ROT_CW);
            break;
        default:
            break;
    }
    screen_ready = true;
    return true;
}

// Gives the picture's memory back before DOSBox starts. The panel keeps
// showing the last picture: the BSP copied it.
static void screen_free(void) {
    if (screen_ready) {
        pax_buf_destroy(&screen);
        screen_ready = false;
    }
}

// Starts a picture with the title on it.
static bool screen_begin(void) {
    if (!screen_init()) {
        return false;
    }
    pax_background(&screen, COLOR_BACK);
    pax_draw_text(&screen, COLOR_TITLE, pax_font_sky_mono, TITLE_SIZE, MARGIN_X, 24, "DOSBox");
    return true;
}

// Puts the picture on the panel.
static void screen_end(const char* footer) {
    if (footer != NULL) {
        pax_draw_text(&screen, COLOR_DIM, pax_font_sky_mono, HELP_SIZE, MARGIN_X, pax_buf_get_height(&screen) - 36,
                      footer);
    }
    bsp_display_blit(0, 0, panel_h_res, panel_v_res, pax_buf_get_pixels(&screen));
    // The panel driver copies the picture after the call: wait for that
    // before the picture is drawn over.
    bsp_display_wait(UINT32_MAX);
}

// Draws a screen with the title, a message and a footer.
static void show_screen(const char* message, const char* footer) {
    if (screen_begin()) {
        pax_draw_text(&screen, COLOR_TEXT, pax_font_sky_mono, TEXT_SIZE, MARGIN_X, 96, message);
        screen_end(footer);
    }
}

// The text of a row: a folder gets a slash, and a name too long for the
// panel is cut with a "~" at the end.
static void make_label(char* out, size_t size, const entry_t* entry) {
    snprintf(out, size, "%s%s%s", entry->name, entry->folder ? "/" : "",
             entry->unpack ? " (tiny386 PC, new: unpacks 32 MB)" : entry->pc ? " (tiny386 PC)" : "");
    if (strlen(out) > LABEL_CHARS) {
        out[LABEL_CHARS - 1] = '~';
        out[LABEL_CHARS]     = '\0';
    }
}

// Draws the list with the selected entry on a bar.
static void show_list(const entry_t* entries, int count, int selected) {
    if (!screen_begin()) {
        return;
    }
    pax_draw_text(&screen, COLOR_DIM, pax_font_sky_mono, HELP_SIZE, MARGIN_X, 72,
                  "Enter: start   Esc, Power: launcher   In DOS: Power back to this list");
    int first = selected - LIST_ROWS / 2;
    if (first > count - LIST_ROWS) first = count - LIST_ROWS;
    if (first < 0) first = 0;
    const float width = (float)pax_buf_get_width(&screen) - 2 * (MARGIN_X - 8);
    for (int i = first; i < count && i < first + LIST_ROWS; i++) {
        char      label[NAME_MAX_LEN + 2];
        const int y = LIST_TOP + ROW_HEIGHT * (i - first);
        make_label(label, sizeof(label), &entries[i]);
        if (i == selected) {
            pax_simple_rect(&screen, COLOR_BAR, MARGIN_X - 8, y - 5, width, ROW_HEIGHT);
        }
        pax_draw_text(&screen, i == selected ? COLOR_BAR_TXT : COLOR_TEXT, pax_font_sky_mono, TEXT_SIZE, MARGIN_X, y,
                      label);
    }
    char footer[96];
    if (count == 1) {
        snprintf(footer, sizeof(footer), "No games yet: put game folders or .zip files in " GAMES_FOLDER_SHOWN);
    } else {
        snprintf(footer, sizeof(footer), "%d of %d   Left/right: page", selected + 1, count);
    }
    screen_end(footer);
}

// Shows a message on the panel until a key is pressed, then returns to the
// launcher.
static void fatal_message(const char* message) __attribute__((noreturn));
static void fatal_message(const char* message) {
    ESP_LOGE(TAG, "%s", message);
    show_screen(message, "Press any key to return to the launcher");
    tpk_sdlog_flush();

    QueueHandle_t queue = NULL;
    if (bsp_input_get_queue(&queue) == ESP_OK) {
        bsp_input_event_t event;
        // A key that was down when the app started is released about now:
        // that is not an answer. Every key of the badge and of a USB
        // keyboard sends a scancode when it goes down.
        vTaskDelay(pdMS_TO_TICKS(500));
        xQueueReset(queue);
        while (xQueueReceive(queue, &event, portMAX_DELAY) == pdTRUE) {
            if (event.type == INPUT_EVENT_TYPE_KEYBOARD) {
                break;
            }
            if (event.type == INPUT_EVENT_TYPE_SCANCODE &&
                (event.args_scancode.scancode & BSP_INPUT_SCANCODE_RELEASE_MODIFIER) == 0) {
                break;
            }
            if (event.type == INPUT_EVENT_TYPE_ACTION &&
                event.args_action.type == BSP_INPUT_ACTION_TYPE_POWER_BUTTON && event.args_action.state) {
                break;
            }
        }
    }
    tpk_sdlog_stop();
    bsp_device_restart_to_launcher();
    for (;;) vTaskDelay(portMAX_DELAY);
}

// Back to the list of games after a game: the app starts again, as the
// engines cannot start a second time in one run. A plain restart keeps the
// launcher's app slot in RTC memory.
static void back_to_list(void) __attribute__((noreturn));
static void back_to_list(void) {
    ESP_LOGI(TAG, "Back to the list of games");
    usb_mouse_stop();
    tpk_sdlog_flush();
    tpk_sdlog_stop();
    esp_restart();
}

static void leave(void) __attribute__((noreturn));
static void leave(void) {
    ESP_LOGI(TAG, "To the launcher");
    usb_mouse_stop();
    tpk_sdlog_flush();
    tpk_sdlog_stop();
    bsp_device_restart_to_launcher();
    for (;;) vTaskDelay(portMAX_DELAY);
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

static bool has_ending(const char* name, const char* ending) {
    const size_t n = strlen(name), e = strlen(ending);
    return n > e && strcasecmp(name + n - e, ending) == 0;
}

// What DOSBox Pure can start: archives, programs, disc and disk images, and
// playlists of images.
static bool is_content_file(const char* name) {
    static const char* const endings[] = {".zip", ".dosz", ".exe", ".com", ".bat", ".iso", ".cue",
                                          ".img", ".ima",  ".vhd", ".m3u", NULL};  // no .chd: compiled out (patch/dbp_patch.cmake, no-chd)
    for (const char* const* e = endings; *e != NULL; e++) {
        if (has_ending(name, *e)) {
            return true;
        }
    }
    return false;
}

static int by_name(const void* a, const void* b) {
    return strcasecmp(((const entry_t*)a)->name, ((const entry_t*)b)->name);
}

// Fills entries[] with the DOS prompt and then the games: the folders and the
// files DOSBox can start, sorted. Returns how many, the DOS prompt included.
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

static int find_games(entry_t* entries) {
    strcpy(entries[0].name, "DOS prompt (no game)");
    entries[0].folder = false;
    entries[0].pc     = false;
    entries[0].unpack = false;
    int         count = 1;
    struct stat st;
    // Not unpacked yet (or not to the end: the ini is written last).
    const bool unpack = stat(FREEDOS_DIR "/" T386_INI, &st) != 0 && freedos_app_dir() != NULL;
    if (unpack) {
        strcpy(entries[count].name, FREEDOS_NAME);
        entries[count].folder = true;
        entries[count].pc     = true;
        entries[count].unpack = true;
        count++;
    }
    DIR* dir = opendir(DBP_GAMES_DIR);
    if (dir == NULL) {
        return count;
    }
    struct dirent* entry;
    while ((entry = readdir(dir)) != NULL && count < MAX_ENTRIES) {
        // Hidden names are DOSBox's own folders (.saves, .system) and the
        // "._" files a Mac leaves behind.
        // Longer paths than dbp_tanmatsu_run() takes are not offered.
        if (entry->d_name[0] == '.' || strlen(entry->d_name) >= NAME_MAX_LEN ||
            sizeof(DBP_GAMES_DIR) + strlen(entry->d_name) >= DBP_PATH_MAX) {
            continue;
        }
        bool folder = entry->d_type == DT_DIR;
        if (entry->d_type == DT_UNKNOWN) {
            char        path[sizeof(DBP_GAMES_DIR) + NAME_MAX_LEN + 1];
            struct stat st;
            snprintf(path, sizeof(path), DBP_GAMES_DIR "/%s", entry->d_name);
            folder = stat(path, &st) == 0 && S_ISDIR(st.st_mode);
        }
        if (!folder && !is_content_file(entry->d_name)) {
            continue;
        }
        if (unpack && strcmp(entry->d_name, FREEDOS_NAME) == 0) {
            continue;  // listed above
        }
        strcpy(entries[count].name, entry->d_name);
        entries[count].folder = folder;
        entries[count].pc     = false;
        entries[count].unpack = false;
        if (folder) {
            char        ini[sizeof(DBP_GAMES_DIR) + NAME_MAX_LEN + sizeof(T386_INI) + 2];
            struct stat st;
            snprintf(ini, sizeof(ini), DBP_GAMES_DIR "/%s/" T386_INI, entry->d_name);
            entries[count].pc = stat(ini, &st) == 0;
        }
        count++;
    }
    closedir(dir);
    if (count == MAX_ENTRIES) {
        ESP_LOGW(TAG, "More than %d games: the list shows the first %d found", MAX_GAMES, MAX_GAMES);
    }
    qsort(entries + 1, count - 1, sizeof(entry_t), by_name);
    return count;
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
                show_screen(message, "First start of the FreeDOS PC (tiny386)");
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

// Lets the player choose one of entries[], starting at `selected`. Returns
// its place, or -1 when the player wants to leave.
static int choose(QueueHandle_t queue, const entry_t* entries, int count, int selected) {
    show_list(entries, count, selected);
    // The key that started the app in the launcher is not an answer.
    vTaskDelay(pdMS_TO_TICKS(300));
    xQueueReset(queue);

    for (;;) {
        bsp_input_event_t event;
        if (xQueueReceive(queue, &event, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        if (event.type == INPUT_EVENT_TYPE_ACTION && event.args_action.type == BSP_INPUT_ACTION_TYPE_POWER_BUTTON &&
            event.args_action.state) {
            return -1;
        }
        // One key is several events. The navigation events have all the
        // keys of this menu, and the three space bars each have their own.
        if (event.type != INPUT_EVENT_TYPE_NAVIGATION || !event.args_navigation.state) {
            continue;
        }
        int next = selected;
        switch (event.args_navigation.key) {
            case BSP_INPUT_NAVIGATION_KEY_UP:
                next = (selected + count - 1) % count;
                break;
            case BSP_INPUT_NAVIGATION_KEY_DOWN:
                next = (selected + 1) % count;
                break;
            case BSP_INPUT_NAVIGATION_KEY_LEFT:
            case BSP_INPUT_NAVIGATION_KEY_PGUP:
                next = selected - LIST_ROWS;
                if (next < 0) next = 0;
                break;
            case BSP_INPUT_NAVIGATION_KEY_RIGHT:
            case BSP_INPUT_NAVIGATION_KEY_PGDN:
                next = selected + LIST_ROWS;
                if (next > count - 1) next = count - 1;
                break;
            case BSP_INPUT_NAVIGATION_KEY_HOME:
                next = 0;
                break;
            case BSP_INPUT_NAVIGATION_KEY_END:
                next = count - 1;
                break;
            case BSP_INPUT_NAVIGATION_KEY_RETURN:
            case BSP_INPUT_NAVIGATION_KEY_SPACE_L:
            case BSP_INPUT_NAVIGATION_KEY_SPACE_M:
            case BSP_INPUT_NAVIGATION_KEY_SPACE_R:
                return selected;
            case BSP_INPUT_NAVIGATION_KEY_ESC:
                return -1;
            default:
                break;
        }
        if (next != selected) {
            selected = next;
            show_list(entries, count, selected);
        }
    }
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

    if (mount_sd_card() != ESP_OK) {
        if (crashed) {
            // Nowhere to write the report: do not keep the player waiting.
            bsp_device_restart_to_launcher();
            return;
        }
        fatal_message("No SD card found.\n\n"
                      "Put your DOS games in the folder\n" GAMES_FOLDER_SHOWN " on the SD card:\n"
                      "one folder or .zip file per game.");
    }

    // The games folder holds the log too, so make it first.
    mkdir(DBP_GAMES_DIR, 0777);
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
    // the previous one now, and get it onto the card.
    tpk_crashlog_report();
    tpk_crashlog_report_stall();
    tpk_sdlog_flush();
    if (crashed) {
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
        fatal_message("The keyboard did not start.");
    }
    // A USB mouse for both engines, and USB keyboards (3 s from now).
    usb_mouse_start();

    // The list lives in PSRAM: about 66 KB that internal RAM needs more.
    entry_t* entries = heap_caps_calloc(MAX_ENTRIES, sizeof(entry_t), MALLOC_CAP_SPIRAM);
    if (entries == NULL) {
        entries = calloc(MAX_ENTRIES, sizeof(entry_t));
    }
    if (entries == NULL) {
        fatal_message("Out of memory for the list of games.");
    }
    const int count = find_games(entries);
    ESP_LOGI(TAG, "%d game(s) in " DBP_GAMES_DIR, count - 1);

    char last[NAME_MAX_LEN];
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
            char        name[NAME_MAX_LEN] = "";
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
                screen_free();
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
                screen_free();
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

    const int choice = choose(queue, entries, count, selected);
    if (choice < 0) {
        leave();
    }

    // Static: DOSBox keeps the path for as long as it runs.
    static char content_path[sizeof(DBP_GAMES_DIR) + NAME_MAX_LEN + 1];
    const char* content = NULL;
    char        message[NAME_MAX_LEN + 32];
    if (choice == 0) {
        save_last("");
        snprintf(message, sizeof(message), "Starting the DOS prompt...");
    } else if (entries[choice].pc) {
        // The second engine: tiny386 boots the PC that the folder's ini describes.
        static char ini[sizeof(DBP_GAMES_DIR) + NAME_MAX_LEN + sizeof(T386_INI) + 2];
        if (entries[choice].unpack && !unpack_freedos()) {
            show_screen("Unpacking the FreeDOS disk failed: is there 32 MB free on the SD card?",
                        "Power: leave");
            tpk_sdlog_flush();
            vTaskDelay(pdMS_TO_TICKS(6000));
            leave();
        }
        save_last(entries[choice].name);
        snprintf(ini, sizeof(ini), DBP_GAMES_DIR "/%s/" T386_INI, entries[choice].name);
        snprintf(message, sizeof(message), "Starting %.*s (tiny386)...", LABEL_CHARS - 22, entries[choice].name);
        free(entries);
        show_screen(message, "Fn: F7-F12, PgUp/PgDn, Home/End, Del, Ins   Power: back to the list");
        screen_free();
        ESP_LOGI(TAG, "Starting tiny386: %s", ini);
        tpk_sdlog_flush();
        if (!t386_tanmatsu_run(ini, 0, NULL)) {
            show_screen("The tiny386 engine (t386.plg) is missing or from another build",
                        "Install it with this app: make install-plugin   Power: leave");
            tpk_sdlog_flush();
            vTaskDelay(pdMS_TO_TICKS(6000));
        }
        tpk_sdlog_flush();
        vTaskDelay(pdMS_TO_TICKS(500));
        back_to_list();
    } else {
        save_last(entries[choice].name);
        snprintf(content_path, sizeof(content_path), DBP_GAMES_DIR "/%s", entries[choice].name);
        content = content_path;
        snprintf(message, sizeof(message), "Starting %.*s...", LABEL_CHARS - 12, entries[choice].name);
    }
    free(entries);

    show_screen(message, "Fn+Esc: DOSBox menu and on-screen keyboard   Power: back to the list");
    screen_free();
    ESP_LOGI(TAG, "Starting %s", content != NULL ? content : "the DOS prompt");
    tpk_sdlog_flush();

    // Keys pressed while the list was up are not for DOS.
    xQueueReset(queue);
    t386_area_to_heap();
    dbp_tanmatsu_run(content, queue);
}
