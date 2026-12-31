// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// The volume at the start of the app, on a PC: the real pages.c and the port
// kit's real tpk_audio_launcher_volume(), with settings (NVS) that this test
// keeps. Each start is a process of its own, as on the badge; the settings
// go from one start to the next. Both engines get their volume from here:
// tpk_audio_set_volume() before the engine starts, pages_volume() after.
//   make volumetest

#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#include "bsp/input.h"
#include "nvs.h"
#include "pages.h"
#include "tpk_audio.h"

enum {
    SPEAKER,
    HEADPHONES,
    APP,
    KEYS
};
static const char* const names[KEYS][2] = {
    {"system", "speaker.volume"}, {"system", "hp.volume"}, {"dosbox", "volume"}};

static struct shared {
    int      kept[KEYS];  // -1: not there
    unsigned writes;
    int      sounds;      // what the codec has at the end of a start
} * nvs;
static bool plugged;

static const char* const spaces[] = {"system", "dosbox"};
esp_err_t nvs_open(const char* space, nvs_open_mode_t mode, nvs_handle_t* handle) {
    (void)mode;
    for (nvs_handle_t s = 0; s < 2; s++) {
        if (strcmp(space, spaces[s]) == 0) {
            *handle = s;
            return ESP_OK;
        }
    }
    return ESP_FAIL;
}
static int* find(nvs_handle_t handle, const char* key) {
    for (int i = 0; i < KEYS; i++) {
        if (strcmp(names[i][0], spaces[handle]) == 0 && strcmp(names[i][1], key) == 0) {
            return &nvs->kept[i];
        }
    }
    return NULL;
}
esp_err_t nvs_get_u8(nvs_handle_t handle, const char* key, uint8_t* value) {
    const int* kept = find(handle, key);
    if (kept == NULL || *kept < 0) {
        return ESP_FAIL;
    }
    *value = (uint8_t)*kept;
    return ESP_OK;
}
esp_err_t nvs_set_u8(nvs_handle_t handle, const char* key, uint8_t value) {
    int* kept = find(handle, key);
    if (kept == NULL || handle == 0) {  // (the launcher's are not ours to write)
        nvs->writes += 1000;
        return ESP_FAIL;
    }
    *kept = value;
    nvs->writes++;
    return ESP_OK;
}
esp_err_t nvs_commit(nvs_handle_t handle) {
    (void)handle;
    return ESP_OK;
}
void nvs_close(nvs_handle_t handle) {
    (void)handle;
}

// tpk_audio.c's part: 100 until somebody sets it
static int codec = 100;
void tpk_audio_set_volume(int percent) {
    codec = percent;
}
int tpk_audio_get_volume(void) {
    return codec;
}
bool esp_ptr_external_ram(const void* p) {
    (void)p;
    return false;
}
esp_err_t bsp_input_read_action(bsp_input_action_type_t action, bool* out_state) {
    (void)action;
    *out_state = plugged;
    return ESP_OK;
}

static int failures, checks;

// One start of the app. keys: '+' and '-' the volume keys or the menu's row,
// 'r' a run without a human, which sets 15 for itself.
static void start(const char* what, const char* keys, int want_first, int want_last, int want_kept, unsigned want_writes) {
    fflush(stdout);
    const unsigned writes = nvs->writes;
    const pid_t    child  = fork();
    if (child == 0) {
        pages_volume_load();
        const int first = codec;
        for (const char* k = keys; *k != '\0'; k++) {
            if (*k == 'r') {
                pages_volume_set(15);
            } else {
                pages_volume(*k == '+' ? 1 : -1);
            }
        }
        nvs->sounds     = codec;
        const int shown = pages_volume(0);
        pages_volume_save();
        _exit(first == want_first && shown == codec ? 0 : 1);
    }
    int status = 1;
    waitpid(child, &status, 0);
    checks++;
    if (status != 0 || nvs->sounds != want_last || nvs->kept[APP] != want_kept || nvs->writes - writes != want_writes) {
        failures++;
        printf("%s: FAILED (last %d, kept %d, %u writes)\n", what, nvs->sounds, nvs->kept[APP], nvs->writes - writes);
    }
}

static void settings(int speaker, int headphones, int app) {
    nvs->kept[SPEAKER] = speaker, nvs->kept[HEADPHONES] = headphones, nvs->kept[APP] = app;
}

int main(void) {
    nvs = mmap(NULL, sizeof(*nvs), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (nvs == MAP_FAILED) {
        return 2;
    }
    settings(70, 30, -1);
    start("the launcher's, and it is not stored", "", 70, 70, -1, 0);
    nvs->kept[SPEAKER] = 40;
    start("the launcher's has changed", "", 40, 40, -1, 0);
    plugged = true;
    start("headphones", "", 30, 30, -1, 0);
    plugged = false;
    start("the player sets one", "++", 40, 60, 60, 1);
    start("the player's wins", "", 60, 60, 60, 0);
    nvs->kept[SPEAKER] = 90;
    start("the player's wins over a new one of the launcher", "", 60, 60, 60, 0);
    plugged = true;
    start("the player's wins with headphones", "", 60, 60, 60, 0);
    plugged = false;
    settings(70, 30, 20);
    start("one that 0.4.0 or 0.4.1 stored", "", 20, 20, 20, 0);
    start("down to silence", "---", 20, 0, 0, 1);
    start("silence is kept", "", 0, 0, 0, 0);
    settings(0, 0, -1);
    start("the launcher is silent", "", 0, 0, -1, 0);
    start("a key at the end of the scale changes nothing", "-", 0, 0, -1, 0);
    settings(-1, -1, -1);
    start("no volume in the launcher", "", 100, 100, -1, 0);
    settings(73, -1, -1);
    start("a step from a volume between the tens", "+", 73, 83, 83, 1);
    settings(70, 30, -1);
    start("a run without a human stores nothing", "r", 70, 15, -1, 0);
    printf("the volume at the start: %d starts, %d failed\n", checks, failures);
    return failures != 0;
}
