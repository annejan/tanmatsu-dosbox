// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// After tanmatsu-descent's components/dxx/port/usb_hid.c (start, stop and the
// mouse part).
#include "usb_mouse.h"
#include "badge_hid_host.h"
#include "bsp/input.h"
#include "bsp/power.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "usb/usb_host.h"
#include <string.h>

static char const TAG[] = "usb-mouse";

static volatile bool started;

static void usb_mouse_task(void* arg) {
    (void)arg;
    // Let the app get through its start before the USB host claims its share.
    vTaskDelay(pdMS_TO_TICKS(3000));
    // The USB-A port off for a moment first: a device that stayed powered
    // through the restart into this app (the port is the launcher's or the
    // last app's until now) sees a fresh plug-in. Started over BadgeLink, a
    // dongle that was in never CONNECTed without this (2026-12-12).
    bool was_on = false;
    bsp_power_get_usb_host_boost_enabled(&was_on);
    bsp_power_set_usb_host_boost_enabled(false);
    vTaskDelay(pdMS_TO_TICKS(500));
    esp_err_t err = bsp_power_set_usb_host_boost_enabled(true);
    ESP_LOGI(TAG, "USB-A power was %s; off 0.5 s, then on: %s", was_on ? "on" : "off", esp_err_to_name(err));
    vTaskDelay(pdMS_TO_TICKS(200));
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "USB host power failed: %s", esp_err_to_name(err));
        vTaskDelete(NULL);
        return;
    }
    QueueHandle_t input_queue = NULL;
    bsp_input_get_queue(&input_queue);
    err = badge_hid_init(input_queue);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "USB HID host failed: %s", esp_err_to_name(err));
        bsp_power_set_usb_host_boost_enabled(false);
        vTaskDelete(NULL);
        return;
    }
    ESP_LOGI(TAG, "USB HID host started");
    started = true;
    // A device that is in at the start connects now: its CONNECTED and
    // VID:PID lines are INFO. After that, INFO is a line for every report.
    // What the USB host itself sees, every 2 s: devices it has enumerated,
    // whether badge_hid has opened one or not.
    for (int i = 0; i < 10; i++) {
        vTaskDelay(pdMS_TO_TICKS(2000));
        usb_host_lib_info_t info = {0};
        uint8_t             addr[8];
        int                 count = 0;
        usb_host_lib_info(&info);
        usb_host_device_addr_list_fill(sizeof(addr), addr, &count);
        ESP_LOGI(TAG, "USB host: %d devices, %d clients, %d addresses", info.num_devices, info.num_clients, count);
    }
    esp_log_level_set("BADGE_HID_HOST", ESP_LOG_WARN);
    vTaskDelete(NULL);
}

void usb_mouse_start(void) {
    // badge_hid logs every report at INFO: WARN from 20 s after the host
    // starts (usb_mouse_task).
    esp_log_level_set("BADGE_HID_DRIVER", ESP_LOG_ERROR);
    xTaskCreatePinnedToCore(usb_mouse_task, "usb-mouse", 4096, NULL, 4, NULL, 0);
}

void usb_mouse_stop(void) {
    if (!started) {
        return;
    }
    // Cutting the port's power under a running host, with a device still
    // plugged in, crashes the host when the device goes. With a device in,
    // badge_hid_deinit() refuses and the power stays on: the restart to the
    // launcher resets the host anyway.
    started = false;
    if (badge_hid_deinit() == ESP_OK) {
        bsp_power_set_usb_host_boost_enabled(false);
    }
}

// A stick byte (128 in the middle) to a libretro axis.
static int16_t axis(uint8_t v) {
    int a = ((int)v - 128) * 256;
    return (int16_t)(a > 32767 ? 32767 : a < -32768 ? -32768 : a);
}

bool usb_pad_poll(usb_pad_t* p) {
    static bool seen;
    memset(p, 0, sizeof(*p));
    if (!started) {
        return false;
    }
    badge_hid_state_t state;
    badge_hid_take_state(&state, false, true);
    if (!state.gamepad_seen) {
        seen = false;
        return false;
    }
    const gamepad_report_t* g = &state.gamepad;
    if (!seen) {
        ESP_LOGI(TAG, "Gamepad: %s %s (%04x:%04x)", state.manufacturer, state.product, state.vid, state.pid);
        seen = true;
    }
    // What is held now. A press and release between two frames is lost:
    // gamepad_pressed counts usage numbers, which the names do not map back to.
    p->a = g->buttons.a, p->b = g->buttons.b, p->x = g->buttons.x, p->y = g->buttons.y;
    p->select = g->buttons.select, p->start = g->buttons.start, p->home = g->buttons.home;
    p->l1 = g->buttons.l1, p->r1 = g->buttons.r1, p->l2 = g->buttons.l2 || g->lt > 128;
    p->r2 = g->buttons.r2 || g->rt > 128, p->l3 = g->buttons.l3, p->r3 = g->buttons.r3;
    p->up = g->dpad_up, p->down = g->dpad_down, p->left = g->dpad_left, p->right = g->dpad_right;
    p->lx = axis(g->lx), p->ly = axis(g->ly), p->rx = axis(g->rx), p->ry = axis(g->ry);
    return true;
}

bool usb_mouse_poll(usb_mouse_t* m) {
    static uint32_t sequence;
    static int      x, y, scroll;
    static bool     seen;
    static uint8_t  held;  // the buttons for polls without a new report

    m->dx = m->dy = m->wheel = 0;
    m->buttons = held;
    if (!started) {
        return false;
    }
    badge_hid_state_t state;
    badge_hid_take_state(&state, true, false);
    if (!state.mouse_seen) {
        seen = false;
        held = m->buttons = 0;
        return false;
    }
    if (!seen) {
        // The first report: count from here.
        ESP_LOGI(TAG, "Mouse: %s %s", state.manufacturer, state.product);
        x = state.mouse_x, y = state.mouse_y, scroll = state.mouse_scroll;
        sequence = state.sequence;
        seen     = true;
    }
    if (state.sequence != sequence || (state.mouse_pressed | state.mouse_released) != 0) {
        sequence = state.sequence;
        m->dx    = state.mouse_x - x;
        m->dy    = state.mouse_y - y;
        m->wheel = state.mouse_scroll - scroll;
        x = state.mouse_x, y = state.mouse_y, scroll = state.mouse_scroll;
        // A press and its release between two polls: held for this one.
        m->buttons = (state.mouse.buttons.val | state.mouse_pressed) & 0x07;
        held       = state.mouse.buttons.val & 0x07;
    }
    return true;
}
