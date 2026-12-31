// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT

#include "pages.h"

#include "dosdirs.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "gamemenu.h"
#include "nvs.h"
#include "testplay.h"
#include "tpk_audio.h"
#include "tpk_crashlog.h"
#include "tpk_display.h"
#include "tpk_menu.h"

static char const TAG[] = "pages";

// The PPA writes DOSBox's 8-bit frames into this picture later: it wants the
// 128-byte line of the L2 cache, for the address and for the size.
#define PICTURE_ALIGN 128
#define PICTURE_BYTES ((TPK_MENU_W * TPK_MENU_H * 2 + PICTURE_ALIGN - 1) & ~(PICTURE_ALIGN - 1))

#define NVS_NAMESPACE  DOS_NVS
#define NVS_KEY_VOLUME "volume"
#define VOLUME_STEP    10

static uint16_t* own;                // the app's one picture
static uint16_t* (*source)(void);    // the engine's, once it runs
static const uint16_t* shown;
static volatile unsigned shows;
static void (*app_idle)(void);
static int  volume = -1;             // -1: not read yet
static bool volume_changed;          // by the player: to be kept
static bool leave_to_launcher;

// tpk_menu_config_t.picture: a picture that the panel does not read
static uint16_t* page_picture(void) {
    if (source != NULL) {
        return source();
    }
    while (tpk_display_picture_busy(own)) {
        vTaskDelay(1);
    }
    return own;
}

// tpk_menu_config_t.show: square pixels, one for one on the panel. The size
// that the game's picture has (tpk_display_set_picture_size()) stays; the
// engine sets its pixel shape again when the menu closes.
static void page_show(const uint16_t* picture) {
    shown = picture;
    shows = shows + 1;
    tpk_display_set_pixel_aspect(1.0f);
    tpk_display_present_async_sized(picture, TPK_MENU_W, TPK_MENU_H, TPK_MENU_W);
}

static void page_idle(void) {
    tpk_crashlog_progress();  // the menu waits for the player: that is no stall
    testplay_menu_idle();
    if (app_idle != NULL) {
        app_idle();
    }
}

static void volume_key(int step) {
    pages_volume(step);
    gamemenu_volume_key(0);  // the Volume row, when it shows
}

static tpk_menu_config_t config = {
    .machine = "DOSBox",
    .picture = page_picture,
    .show    = page_show,
    .volume  = volume_key,
    .idle    = page_idle,
    // (no accent and no mark: the common blue of the emulators)
};

bool pages_init(void) {
    tpk_display_set_pixel_aspect(1.0f);
    if (tpk_display_init(TPK_MENU_W, TPK_MENU_H) != ESP_OK) {
        ESP_LOGE(TAG, "The display did not start");
        return false;
    }
    own = heap_caps_aligned_calloc(PICTURE_ALIGN, 1, PICTURE_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (own == NULL) {
        ESP_LOGE(TAG, "No memory for the menu's picture");
        return false;
    }
    pages_set_engine(false);
    tpk_menu_init(&config);
    return true;
}

uint16_t* pages_picture(void) {
    return own;
}

void pages_set_source(uint16_t* (*picture)(void)) {
    source = picture;
}

void pages_set_engine(bool tiny386) {
    gamemenu_keys(tiny386, &config.keys, &config.key_count);
}

void pages_set_idle(void (*idle)(void)) {
    app_idle = idle;
}

const uint16_t* pages_shown(void) {
    return shown;
}

unsigned pages_shows(void) {
    return shows;
}

void pages_set_leave(bool to_launcher) {
    leave_to_launcher = to_launcher;
}

bool pages_leave_to_launcher(void) {
    return leave_to_launcher;
}

// ---- The volume -----------------------------------------------------------------

// A test build plays a script by itself, also at night: the setting is
// kept, the speaker stays silent until the test says that nobody plays.
#ifdef DOSBOX_TEST
static bool silent = true;
#else
static bool silent = false;
#endif

static void volume_apply(void) {
    if (volume >= 0) {
        tpk_audio_set_volume(silent ? 0 : volume);
    }
}

void pages_silent(bool on) {
    silent = on;
    volume_apply();
}

int pages_volume(int step) {
    if (volume < 0) {
        volume = tpk_audio_get_volume();
    }
    if (step != 0) {
        const int was = volume;
        pages_volume_set(volume + step * VOLUME_STEP);
        volume_changed = volume_changed || volume != was;
        ESP_LOGI(TAG, "Volume %d%%", volume);
    }
    return volume;
}

void pages_volume_set(int percent) {
    volume = percent < 0 ? 0 : percent > 100 ? 100 : percent;
    volume_apply();
}

void pages_volume_load(void) {
    nvs_handle_t handle = 0;
    uint8_t      kept   = 0;
    bool         own    = false;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle) == ESP_OK) {
        // Only a volume that the player set is in there (pages_volume_save()),
        // in 0.4.0 and 0.4.1 too: the fixed 100 of those was never stored.
        if (nvs_get_u8(handle, NVS_KEY_VOLUME, &kept) == ESP_OK && kept <= 100) {
            volume = kept;
            own    = true;
        }
        nvs_close(handle);
    }
    if (!own) {
        volume = tpk_audio_launcher_volume();
    }
    ESP_LOGI(TAG, "Volume %d%%, %s", volume, own ? "set in this app" : "the launcher's");
    volume_apply();
}

void pages_volume_save(void) {
    if (!volume_changed) {
        return;
    }
    nvs_handle_t handle = 0;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) {
        return;
    }
    if (nvs_set_u8(handle, NVS_KEY_VOLUME, (uint8_t)volume) == ESP_OK && nvs_commit(handle) == ESP_OK) {
        volume_changed = false;
    }
    nvs_close(handle);
}
