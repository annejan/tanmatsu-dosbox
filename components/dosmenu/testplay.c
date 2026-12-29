// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// A test with nobody at the badge (make build TEST=1). The app plays a
// script from the card by itself: it presses the badge's keys through the
// BSP (bsp_input_inject_event(), so the menu and the game read them as they
// read the real keys), waits for the menu or the game, and writes down what
// happened. A gamepad and a mouse cannot be played this way: those are
// tested on the PC (hosttest/menutest.c).
//
// Everything is in the test's own folder on the card, DOS_GAMES_DIR:
//
//   part1.txt, part2.txt ...  the scripts. "Other game" starts the app
//                             again: each start plays the next part.
//   stage.txt                 which part the next start plays (written when
//                             the app leaves to the list; gone otherwise)
//   record.txt                what happened, a line each, with the time
//   shot-<part><letter>.raw   pictures (the kit's tools/shot2png.py)
//   sound-<part><letter>.raw  the sound around a menu, stereo s16
//
// A script: the first line is the number of seconds after which the part is
// given up (to the launcher). Then words, with spaces, commas or new lines
// between them; a # starts a comment, a " a note for the record, both to
// the end of the line.
//
//   500  3s          wait, in milliseconds or seconds
//   list? menu? play?  wait until the list of games shows, the menu in a
//                    game shows, the game runs (play?60: for 60 s at most)
//   power            the power button
//   up down left right enter esc back home end pgup pgdn f1
//                    a key for a menu (down*3: three times)
//   'k               a letter: the list jumps to the next name with it
//   t:down           the same, and the time until the page shows
//   @enter @a @f1    a key for the game; @+ctrl holds it, @-ctrl lets go
//   shot             a picture: of the menu, or of the game
//   stats            the engine's counters, since the last "stats"
//   sound            the sound from before the last menu and after it
//   volume?          the volume setting
//   volume=60        somebody listens: the speaker at this volume (a
//                    script without it plays with the speaker silent)
//   fill=300 unfill  empty game files in the folder, for a long list

#include "testplay.h"

#ifdef DOSBOX_TEST

#include <dirent.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "bsp/device.h"
#include "bsp/input.h"
#include "dosdirs.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "pages.h"
#include "tpk_audio_ring.h"
#include "tpk_display.h"
#include "tpk_menu.h"

#define RECORD DOS_GAMES_DIR "/record.txt"
#define STAGE  DOS_GAMES_DIR "/stage.txt"
#define FILLER "zz-fill-"

static SemaphoreHandle_t record_lock;
static int               stage = 1;
static bool              has_next;
static char              script[4096];
static int               watchdog_s;
static volatile bool     finished;
static volatile bool     playing;  // the player task has words of the script left
static volatile bool     in_menu, in_list;
static volatile unsigned frames;
static volatile int      shot_due;  // 0: none; else the picture's number, from 1
static volatile bool     stats_due;
static int               shots;
static int64_t           menu_since;

// The sound around a menu: the last BEFORE_MS before it opened, in a ring,
// and the first AFTER_MS after it closed.
#define SOUND_RATE_MAX 36000
#define BEFORE_FRAMES  (SOUND_RATE_MAX / 2)
#define AFTER_FRAMES   (SOUND_RATE_MAX * 5 / 2)
enum {
    SOUND_BEFORE,  // the game plays: the ring
    SOUND_MENU,    // the menu shows: nothing should come
    SOUND_AFTER,   // the game plays again: until the part after is full
    SOUND_FULL
};
static int16_t*         sound;  // BEFORE_FRAMES + AFTER_FRAMES stereo frames, or NULL
static volatile int     sound_phase;
static uint32_t         sound_ring_at, sound_ring_count, sound_after, sound_in_menu;
static int              sounds;

void testplay_record(const char* format, ...) {
    const int64_t now = esp_timer_get_time();
    // Not for ever: the watchdog must get to the launcher when the task
    // that holds the lock hangs in the card
    if (record_lock != NULL && xSemaphoreTake(record_lock, pdMS_TO_TICKS(3000)) != pdTRUE) {
        ESP_LOGW("testplay", "a line of the record is lost: the card is busy (%s)", format);
        return;
    }
    FILE* f = fopen(RECORD, "a");
    if (f == NULL) {
        ESP_LOGW("testplay", "a line of the record is lost: cannot open " RECORD " (%s)", format);
    } else {
        fprintf(f, "%7lld ", (long long)(now / 1000));
        va_list args;
        va_start(args, format);
        vfprintf(f, format, args);
        va_end(args);
        fputc('\n', f);
        fclose(f);
    }
    if (record_lock != NULL) {
        xSemaphoreGive(record_lock);
    }
}

static void watchdog_task(void* arg) {
    (void)arg;
    for (int s = 0; s < watchdog_s && !finished; s++) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
    if (!finished) {
        testplay_record("WATCHDOG: part %d did not end in %d s (%s); to the launcher", stage, watchdog_s,
                        in_list ? "the list shows" : in_menu ? "the menu shows" : "in play");
        unlink(STAGE);
        bsp_device_restart_to_launcher();
    }
    vTaskDelete(NULL);
}

static void part_path(char* path, size_t size, int part) {
    snprintf(path, size, DOS_GAMES_DIR "/part%d.txt", part);
}

bool testplay_begin(void) {
    record_lock = xSemaphoreCreateMutex();
    FILE* f     = fopen(STAGE, "r");
    if (f != NULL) {
        if (fscanf(f, "%d", &stage) != 1 || stage < 1) {
            stage = 1;
        }
        fclose(f);
        unlink(STAGE);  // a start by hand, or after a crash, is part 1 again
    }
    const esp_reset_reason_t why     = esp_reset_reason();
    const bool               crashed = why == ESP_RST_PANIC || why == ESP_RST_INT_WDT || why == ESP_RST_TASK_WDT ||
                                       why == ESP_RST_WDT;
    const esp_app_desc_t*    app     = esp_app_get_description();
    char                     elf[17];
    esp_app_get_elf_sha256(elf, sizeof(elf));
    testplay_record("part %d begins: version %s, built %s %s, ELF %s, reset reason %d; PSRAM free %u, internal %u",
                    stage, app->version, app->date, app->time, elf, (int)why,
                    (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                    (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    if (crashed) {
        testplay_record("FAILED: the run before this one crashed (reset reason %d); to the launcher", (int)why);
        return false;
    }
    char path[64];
    part_path(path, sizeof(path), stage);
    f = fopen(path, "r");
    if (f == NULL) {
        // A person has the badge: the app as it is, with sound
        testplay_record("no script %s: nobody plays", path);
        pages_silent(false);
        return true;
    }
    char line[32] = "";
    if (fgets(line, sizeof(line), f) != NULL) {
        watchdog_s = atoi(line);
    }
    const size_t n = fread(script, 1, sizeof(script) - 1, f);
    script[n]      = '\0';
    fclose(f);
    if (watchdog_s <= 0) {
        testplay_record("FAILED: %s does not begin with the seconds for the part", path);
        script[0] = '\0';
        return true;
    }
    struct stat st;
    part_path(path, sizeof(path), stage + 1);
    has_next = stat(path, &st) == 0;
    // Above the audio task: a part that hangs with its tasks busy still ends
    xTaskCreatePinnedToCore(watchdog_task, "test-watchdog", 4096, NULL, 12, NULL, 1);
    return true;
}

void testplay_in_list(bool on) {
    in_list = on;
}

void testplay_in_menu(bool on) {
    if (on) {
        menu_since = esp_timer_get_time();
        if (sound_phase == SOUND_BEFORE) {
            sound_in_menu = 0;
            sound_phase   = SOUND_MENU;
        } else if (sound_phase == SOUND_AFTER) {
            sound_phase = SOUND_FULL;  // the part after the menu before this one ends here
        }
        in_menu = true;
        testplay_record("the menu opens");
    } else {
        in_menu = false;
        if (sound_phase == SOUND_MENU) {
            sound_after = 0;
            sound_phase = SOUND_AFTER;
        }
        testplay_record("the menu closed after %.1f s", (esp_timer_get_time() - menu_since) / 1e6);
    }
}

void testplay_sound(const int16_t* data, uint32_t count) {
    if (sound == NULL) {
        return;
    }
    switch (sound_phase) {
        case SOUND_BEFORE:
            for (uint32_t i = 0; i < count; i++) {
                sound[sound_ring_at * 2]     = data[i * 2];
                sound[sound_ring_at * 2 + 1] = data[i * 2 + 1];
                sound_ring_at                = (sound_ring_at + 1) % BEFORE_FRAMES;
            }
            sound_ring_count = sound_ring_count + count < BEFORE_FRAMES ? sound_ring_count + count : BEFORE_FRAMES;
            break;
        case SOUND_MENU:
            sound_in_menu += count;
            break;
        case SOUND_AFTER: {
            const uint32_t room = AFTER_FRAMES - sound_after;
            const uint32_t n    = count < room ? count : room;
            memcpy(sound + (BEFORE_FRAMES + sound_after) * 2, data, n * 4);
            sound_after += n;
            if (sound_after == AFTER_FRAMES) {
                sound_phase = SOUND_FULL;
            }
            break;
        }
        default:
            break;
    }
}

// The kept sound to the card: the part before the menu in its order, then
// the part after
static void write_sound(void) {
    char path[64];
    snprintf(path, sizeof(path), DOS_GAMES_DIR "/sound-%d%c.raw", stage, 'a' + sounds++ % 26);
    FILE* f = fopen(path, "wb");
    if (f == NULL) {
        testplay_record("FAILED: cannot write %s", path);
        return;
    }
    const uint32_t before = sound_ring_count;
    const uint32_t first  = before == BEFORE_FRAMES ? sound_ring_at : 0;
    fwrite(sound + first * 2, 4, before - first, f);
    fwrite(sound, 4, first, f);
    fwrite(sound + BEFORE_FRAMES * 2, 4, sound_after, f);
    fclose(f);
    testplay_record("sound: %s, %u frames before the menu, %u after, %u while it showed, codec %u Hz", path,
                    (unsigned)before, (unsigned)sound_after, (unsigned)sound_in_menu,
                    (unsigned)tpk_audio_ring_rate());
    sound_ring_at = sound_ring_count = 0;
    sound_phase                      = SOUND_BEFORE;
}

static void shot_path(char* path, size_t size) {
    snprintf(path, size, DOS_GAMES_DIR "/shot-%d%c.raw", stage, 'a' + (shot_due - 1) % 26);
}

static void shot_done(const char* what, esp_err_t result, const char* path, int64_t from) {
    testplay_record("picture of %s: %s (%s) in %lld ms", what, path, esp_err_to_name(result),
                    (long long)((esp_timer_get_time() - from) / 1000));
    shot_due = 0;
}

static void shot_of_page(const char* what) {
    char path[64];
    shot_path(path, sizeof(path));
    tpk_display_present_wait();  // the page is whole, and nothing draws into it meanwhile
    const int64_t from = esp_timer_get_time();
    shot_done(what, tpk_display_dump_picture(path, pages_shown(), TPK_MENU_W, TPK_MENU_H, TPK_MENU_W, false), path,
              from);
}

void testplay_menu_idle(void) {
    if (shot_due != 0 && (in_menu || in_list) && pages_shown() != NULL) {
        shot_of_page(in_list ? "the list" : "the menu");
    }
}

void testplay_page(void) {
    if (shot_due != 0 && pages_shown() != NULL) {
        shot_of_page("a page");
    }
}

bool testplay_frame(bool hardware_wrote) {
    frames = frames + 1;
    if (shot_due != 0 && !in_menu && !in_list) {
        char path[64];
        shot_path(path, sizeof(path));
        const int64_t from = esp_timer_get_time();
        shot_done("the game", tpk_display_dump(path, hardware_wrote), path, from);
    }
    const bool asked = stats_due;
    stats_due        = false;
    return asked;
}

void testplay_leaving(bool to_list) {
    // The key that makes the app leave is often the script's last word: the
    // player first says that it read the script to its end
    for (int waited = 0; playing && waited < 1000; waited += 20) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (to_list && has_next) {
        FILE* f = fopen(STAGE, "w");
        if (f != NULL) {
            fprintf(f, "%d\n", stage + 1);
            fclose(f);
        }
    }
    testplay_record("part %d ends: the app leaves to %s%s", stage, to_list ? "the list of games" : "the launcher",
                    to_list && has_next ? ", the next part follows" : "");
    finished = true;
}

// ---- the keys ---------------------------------------------------------------

static const struct {
    const char*                name;
    bsp_input_navigation_key_t key;
} menu_keys[] = {
    {"esc", BSP_INPUT_NAVIGATION_KEY_ESC},      {"up", BSP_INPUT_NAVIGATION_KEY_UP},
    {"down", BSP_INPUT_NAVIGATION_KEY_DOWN},    {"left", BSP_INPUT_NAVIGATION_KEY_LEFT},
    {"right", BSP_INPUT_NAVIGATION_KEY_RIGHT},  {"enter", BSP_INPUT_NAVIGATION_KEY_RETURN},
    {"back", BSP_INPUT_NAVIGATION_KEY_BACKSPACE}, {"home", BSP_INPUT_NAVIGATION_KEY_HOME},
    {"end", BSP_INPUT_NAVIGATION_KEY_END},      {"pgup", BSP_INPUT_NAVIGATION_KEY_PGUP},
    {"pgdn", BSP_INPUT_NAVIGATION_KEY_PGDN},    {"f1", BSP_INPUT_NAVIGATION_KEY_F1},
};

// The game's keys are scancodes, PC set 1, as the badge's keyboard sends
static const struct {
    const char* name;
    uint32_t    code;
} game_keys[] = {
    {"esc", 0x01},   {"enter", 0x1c}, {"space", 0x39}, {"ctrl", 0x1d},   {"alt", 0x38},    {"shift", 0x2a},
    {"tab", 0x0f},   {"bksp", 0x0e},  {"up", 0xe048},  {"down", 0xe050}, {"left", 0xe04b}, {"right", 0xe04d},
    {"fn", 0x55},    {"f1", 0x3b},    {"f2", 0x3c},    {"f3", 0x3d},     {"f4", 0x3e},     {"f5", 0x3f},
    {"f6", 0x40},    {"1", 0x02},     {"2", 0x03},     {"3", 0x04},      {"4", 0x05},      {"5", 0x06},
    {"6", 0x07},     {"7", 0x08},     {"8", 0x09},     {"9", 0x0a},      {"0", 0x0b},      {"q", 0x10},
    {"w", 0x11},     {"e", 0x12},     {"r", 0x13},     {"t", 0x14},      {"y", 0x15},      {"u", 0x16},
    {"i", 0x17},     {"o", 0x18},     {"p", 0x19},     {"a", 0x1e},      {"s", 0x1f},      {"d", 0x20},
    {"f", 0x21},     {"g", 0x22},     {"h", 0x23},     {"j", 0x24},      {"k", 0x25},      {"l", 0x26},
    {"z", 0x2c},     {"x", 0x2d},     {"c", 0x2e},     {"v", 0x2f},      {"b", 0x30},      {"n", 0x31},
    {"m", 0x32},     {"dot", 0x34},   {"minus", 0x0c}, {"bslash", 0x2b},
};

// `how`: 0 down and up, 1 down only, -1 up only
static bool press(const char* name, int how, int hold_ms) {
    bsp_input_event_t event = {0};
    if (name[0] == '\'' && name[1] != '\0') {
        // A letter, as the keyboard sends its text: the list jumps to it
        event.type                  = INPUT_EVENT_TYPE_KEYBOARD;
        event.args_keyboard.ascii   = name[1];
        event.args_keyboard.utf8[0] = name[1];
        bsp_input_inject_event(&event);
        return true;
    }
    if (strcmp(name, "power") == 0) {
        event.type             = INPUT_EVENT_TYPE_ACTION;
        event.args_action.type = BSP_INPUT_ACTION_TYPE_POWER_BUTTON;
    } else if (name[0] == '@') {
        event.type = INPUT_EVENT_TYPE_SCANCODE;
        for (size_t i = 0; i < sizeof(game_keys) / sizeof(game_keys[0]); i++) {
            if (strcmp(name + 1, game_keys[i].name) == 0) event.args_scancode.scancode = game_keys[i].code;
        }
        if (event.args_scancode.scancode == 0) {
            return false;
        }
    } else {
        event.type = INPUT_EVENT_TYPE_NAVIGATION;
        for (size_t i = 0; i < sizeof(menu_keys) / sizeof(menu_keys[0]); i++) {
            if (strcmp(name, menu_keys[i].name) == 0) event.args_navigation.key = menu_keys[i].key;
        }
        if (event.args_navigation.key == BSP_INPUT_NAVIGATION_KEY_NONE) {
            return false;
        }
    }
    const uint32_t code = event.args_scancode.scancode;
    for (int down = 1; down >= 0; down--) {
        if ((down && how < 0) || (!down && how > 0)) {
            continue;
        }
        if (event.type == INPUT_EVENT_TYPE_ACTION) {
            event.args_action.state = down;
        } else if (event.type == INPUT_EVENT_TYPE_SCANCODE) {
            event.args_scancode.scancode = code | (down ? 0 : BSP_INPUT_SCANCODE_RELEASE_MODIFIER);
        } else {
            event.args_navigation.state = down;
        }
        bsp_input_inject_event(&event);
        if (down && how == 0) vTaskDelay(pdMS_TO_TICKS(hold_ms));
    }
    return true;
}

// The part cannot go on: say so, and leave
static void give_up(const char* why) {
    testplay_record("FAILED: %s; to the launcher", why);
    unlink(STAGE);
    finished = true;
    playing  = false;
    bsp_device_restart_to_launcher();
    vTaskDelete(NULL);
}

static void filler_path(char* path, size_t size, int i) {
    snprintf(path, size, DOS_GAMES_DIR "/" FILLER "%03d.zip", i);
}

static void fill(int count) {
    const int64_t from = esp_timer_get_time();
    int           made = 0;
    for (int i = 0; i < count; i++) {
        char path[64];
        filler_path(path, sizeof(path), i);
        FILE* f = fopen(path, "w");
        if (f != NULL) {
            fclose(f);
            made++;
        }
    }
    testplay_record("fill: %d of %d empty game files in %lld ms", made, count,
                    (long long)((esp_timer_get_time() - from) / 1000));
}

static void unfill(void) {
    // A folder that changes while it is read can skip names: read it again
    // until a pass finds none
    int gone = 0;
    for (int pass = 0, found = 1; pass < 20 && found > 0; pass++) {
        found    = 0;
        DIR* dir = opendir(DOS_GAMES_DIR);
        if (dir == NULL) {
            break;
        }
        struct dirent* entry;
        while ((entry = readdir(dir)) != NULL) {
            char path[400];
            if (strncmp(entry->d_name, FILLER, sizeof(FILLER) - 1) == 0 &&
                snprintf(path, sizeof(path), DOS_GAMES_DIR "/%s", entry->d_name) < (int)sizeof(path) &&
                unlink(path) == 0) {
                found++;
            }
        }
        closedir(dir);
        gone += found;
    }
    testplay_record("unfill: %d files removed", gone);
}

// Waits until `*flag` is `want`, and for the game also until it makes frames
static void wait_for(const char* word, volatile bool* flag, bool want, bool play) {
    const char*   digits  = word + strcspn(word, "0123456789");
    const int     limit   = (*digits != '\0' ? atoi(digits) : 20) * 1000;
    const int64_t from    = esp_timer_get_time();
    unsigned      frames0 = frames;
    int           waited  = 0;
    for (; waited < limit; waited += 20) {
        if (play ? (!in_menu && !in_list && frames - frames0 >= 3) : *flag == want) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (waited >= limit) {
        char why[96];
        snprintf(why, sizeof(why), "\"%s\" did not come in %d s", word, limit / 1000);
        give_up(why);
    }
    testplay_record("%s after %lld ms", word, (long long)((esp_timer_get_time() - from) / 1000));
    vTaskDelay(pdMS_TO_TICKS(150));
}

static void player_task(void* arg) {
    (void)arg;
    for (const char* c = script; *c != '\0';) {
        c += strspn(c, " \t\r\n,");
        if (*c == '#' || *c == '"') {
            const size_t n = strcspn(c, "\r\n");
            if (*c == '"') {
                testplay_record("script: %.*s", (int)n - 1, c + 1);
            }
            c += n;
            continue;
        }
        char         word[48];
        const size_t n = strcspn(c, " \t\r\n,");
        if (n == 0) {
            break;
        }
        snprintf(word, sizeof(word), "%.*s", (int)(n < sizeof(word) - 1 ? n : sizeof(word) - 1), c);
        c          += n;
        int   times = 1;
        char* star  = strchr(word, '*');
        if (star != NULL) {
            *star = '\0';
            times = atoi(star + 1);
        }
        if (word[0] >= '0' && word[0] <= '9') {
            const int amount = atoi(word);
            vTaskDelay(pdMS_TO_TICKS(word[strlen(word) - 1] == 's' ? amount * 1000 : amount));
        } else if (strncmp(word, "list?", 5) == 0) {
            wait_for(word, &in_list, true, false);
        } else if (strncmp(word, "menu?", 5) == 0) {
            wait_for(word, &in_menu, true, false);
        } else if (strncmp(word, "play?", 5) == 0) {
            wait_for(word, NULL, false, true);
        } else if (strcmp(word, "shot") == 0) {
            vTaskDelay(pdMS_TO_TICKS(150));  // what the step before did is on the panel by then
            shot_due = ++shots;
            for (int waited = 0; shot_due != 0; waited += 10) {
                vTaskDelay(pdMS_TO_TICKS(10));
                if (waited > 20000) {
                    give_up("a picture was not written in 20 s");
                }
            }
        } else if (strcmp(word, "stats") == 0) {
            stats_due = true;
            for (int waited = 0; stats_due; waited += 10) {
                vTaskDelay(pdMS_TO_TICKS(10));
                if (waited > 5000) {
                    give_up("the engine did not write its counters in 5 s");
                }
            }
        } else if (strcmp(word, "sound") == 0) {
            for (int waited = 0; sound != NULL && sound_phase != SOUND_FULL && waited < 10000; waited += 20) {
                vTaskDelay(pdMS_TO_TICKS(20));
            }
            if (sound == NULL) {
                testplay_record("FAILED: no memory to keep the sound");
            } else {
                if (sound_phase != SOUND_FULL) {
                    testplay_record("FAILED: the sound after the menu did not fill in 10 s (phase %d, %u frames)",
                                    sound_phase, (unsigned)sound_after);
                }
                write_sound();
            }
        } else if (strcmp(word, "volume?") == 0) {
            testplay_record("volume %d", pages_volume(0));
        } else if (strncmp(word, "volume=", 7) == 0) {
            // Somebody listens to this run: the speaker at this volume
            pages_volume_set(atoi(word + 7));
            pages_silent(false);
        } else if (strncmp(word, "fill=", 5) == 0) {
            fill(atoi(word + 5));
        } else if (strcmp(word, "unfill") == 0) {
            unfill();
        } else if (strncmp(word, "t:", 2) == 0) {
            const unsigned shows = pages_shows();
            const int64_t  from  = esp_timer_get_time();
            if (!press(word + 2, 0, 60)) {
                testplay_record("script: no key \"%s\"", word);
            }
            int waited = 0;
            for (; pages_shows() == shows && waited < 2000; waited += 2) {
                vTaskDelay(1);
            }
            testplay_record("%s: the page shows after %lld ms%s", word,
                            (long long)((esp_timer_get_time() - from) / 1000),
                            pages_shows() == shows ? " (FAILED: it did not)" : "");
            vTaskDelay(pdMS_TO_TICKS(120));
        } else {
            const int  how  = word[0] == '@' && word[1] == '+' ? 1 : word[0] == '@' && word[1] == '-' ? -1 : 0;
            char       name[sizeof(word) + 1];
            snprintf(name, sizeof(name), "%s%s", how != 0 ? "@" : "", word + (how != 0 ? 2 : 0));
            for (int i = 0; i < times; i++) {
                if (!press(name, how, 80)) {
                    testplay_record("script: no key \"%s\"", word);
                    break;
                }
                vTaskDelay(pdMS_TO_TICKS(170));
            }
        }
    }
    testplay_record("the script of part %d is played", stage);
    playing = false;
    vTaskDelete(NULL);
}

void testplay_start(void) {
    static bool started;
    if (started || script[0] == '\0') {
        return;
    }
    started = true;
    if (strstr(script, "sound") != NULL) {
        sound = heap_caps_malloc((size_t)(BEFORE_FRAMES + AFTER_FRAMES) * 4, MALLOC_CAP_SPIRAM);
    }
    // Above the game's tasks: the script keeps its times when the game is busy
    playing = true;
    xTaskCreate(player_task, "test-player", 6144, NULL, 10, NULL);
}

#endif  // DOSBOX_TEST
