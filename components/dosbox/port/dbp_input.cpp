// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Badge keys to the core. The BSP's queue has 32 places and drops what does
// not fit, while retro_run can take long on the interpreter. So a task takes
// the events from it at once and keeps the scancodes in a larger queue
// (tanmatsu-keen sdl2_events.c:575-600). The power button and the volume keys
// are handled there too, so they work while the game is busy.
//
// The power button asks for the app's menu (dbp_tanmatsu.cpp opens it between
// two frames). So do the gamepad's Home, or its Select with Start, and a
// click of the mouse's wheel: each device can open it alone. While the menu
// shows, it reads the BSP's queue itself (tpk_menu), and the drain task
// waits.
//
// input_poll (first thing in retro_run, on the frontend task) takes the
// scancodes, turns them into RETROK codes with the Fn layer, and calls the
// core's keyboard callback. held[] says truthfully which RETROK keys are down:
// every frame the core lets go of keys input_state does not report as held
// (dosbox_pure_libretro.cpp:419-424, 3536-3537).
//
// Fn layer (Fn, or the logo key): F1-F6 = F7-F12, arrows = PgUp/PgDn/Home/End,
// Backspace = Del, Tab = Ins, right Shift = CapsLock, P = Pause, Esc = the
// DOS Pure menu (the joypad's L3 on port 0; the app's menu has a row for it
// too). What a
// key became when it went down is kept, so it comes up as the same key
// whatever Fn does meanwhile (tanmatsu-amiga keys.c fn_made).

#include <algorithm>
#include <atomic>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <vector>

#include "bsp/input.h"
#include "dbp_frontend.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/task.h"
#include "pages.h"
#include "tpk_crashlog.h"
#include "usb_mouse.h"

static const char TAG[] = "dbp_input";

#define SC_RELEASE 0x80u
#define SC_FN      0x55u
#define SC_LOGO    0xE05Bu
#define SC_VOL_UP  0xE030u
#define SC_VOL_DN  0xE02Eu
// Set by the drain task on a press while the BSP says Fn is down. The BSP
// sends the Fn scancode last in each report of the coprocessor
// (badge_bsp_input.c:344-346), so in a chord that lands in one report the
// other key comes before Fn: its own order would map Fn+Esc as Esc.
#define SC_FNFLAG  0x10000u

// What a key can become besides a RETROK code
#define MADE_L3 0xFFFFu

static QueueHandle_t          bsp_queue   = NULL;
static QueueHandle_t          game_queue  = NULL;   // uint32_t scancodes
static bool                   direct      = false;  // no drain task: input_poll reads the BSP queue
static std::atomic<bool>      lost{false};          // the game queue was full: a release may be gone
static retro_keyboard_event_t keyboard_cb = NULL;

// Frontend task only
static uint8_t  held[RETROK_LAST];  // physical keys down per RETROK code
static uint16_t made[256];          // per physical key (escaped ones at 0x80+): what it became
static bool     fn_key  = false;
static bool     fn_logo = false;
static bool     l3_held   = false;  // Fn+Esc is down
static bool     l3_tap    = false;  // Fn+Esc went down since the last poll
static bool     l3_report = false;  // what the core reads this frame
static bool     l3_asked  = false;  // the app's menu asked for DOSBox Pure's: one tap

// The app's menu: wanted (since when), and open
static std::atomic<bool>    menu_wanted{false};
static std::atomic<int64_t> menu_wanted_us{0};
static std::atomic<bool>    menu_open{false};
static std::atomic<bool>    drain_parked{false};  // the drain task leaves the BSP's queue to the menu

static void want_menu(void) {
    // The time first: who sees the flag (dbp_input_menu_waits_us()) must
    // not count from the menu before this one
    if (!menu_wanted.load()) {
        menu_wanted_us = esp_timer_get_time();
        menu_wanted    = true;
    }
}

// ---- scancode to RETROK ----

// Set 1, not escaped. The badge has no keypad or F7-F12, a USB keyboard does.
// (A list of pairs: g++ does not take sparse designated array initializers.)
static const struct {
    uint8_t  code;
    uint16_t key;
} plain_pairs[] = {
    {0x01, RETROK_ESCAPE},
    {0x02, RETROK_1},
    {0x03, RETROK_2},
    {0x04, RETROK_3},
    {0x05, RETROK_4},
    {0x06, RETROK_5},
    {0x07, RETROK_6},
    {0x08, RETROK_7},
    {0x09, RETROK_8},
    {0x0A, RETROK_9},
    {0x0B, RETROK_0},
    {0x0C, RETROK_MINUS},
    {0x0D, RETROK_EQUALS},
    {0x0E, RETROK_BACKSPACE},
    {0x0F, RETROK_TAB},
    {0x10, RETROK_q},
    {0x11, RETROK_w},
    {0x12, RETROK_e},
    {0x13, RETROK_r},
    {0x14, RETROK_t},
    {0x15, RETROK_y},
    {0x16, RETROK_u},
    {0x17, RETROK_i},
    {0x18, RETROK_o},
    {0x19, RETROK_p},
    {0x1A, RETROK_LEFTBRACKET},
    {0x1B, RETROK_RIGHTBRACKET},
    {0x1C, RETROK_RETURN},
    {0x1D, RETROK_LCTRL},
    {0x1E, RETROK_a},
    {0x1F, RETROK_s},
    {0x20, RETROK_d},
    {0x21, RETROK_f},
    {0x22, RETROK_g},
    {0x23, RETROK_h},
    {0x24, RETROK_j},
    {0x25, RETROK_k},
    {0x26, RETROK_l},
    {0x27, RETROK_SEMICOLON},
    {0x28, RETROK_QUOTE},
    {0x29, RETROK_BACKQUOTE},
    {0x2A, RETROK_LSHIFT},
    {0x2B, RETROK_BACKSLASH},
    {0x2C, RETROK_z},
    {0x2D, RETROK_x},
    {0x2E, RETROK_c},
    {0x2F, RETROK_v},
    {0x30, RETROK_b},
    {0x31, RETROK_n},
    {0x32, RETROK_m},
    {0x33, RETROK_COMMA},
    {0x34, RETROK_PERIOD},
    {0x35, RETROK_SLASH},
    {0x36, RETROK_RSHIFT},
    {0x37, RETROK_KP_MULTIPLY},
    {0x38, RETROK_LALT},
    {0x39, RETROK_SPACE},  // all three space bars send this one
    {0x3A, RETROK_CAPSLOCK},
    {0x3B, RETROK_F1},
    {0x3C, RETROK_F2},
    {0x3D, RETROK_F3},
    {0x3E, RETROK_F4},
    {0x3F, RETROK_F5},
    {0x40, RETROK_F6},
    {0x41, RETROK_F7},
    {0x42, RETROK_F8},
    {0x43, RETROK_F9},
    {0x44, RETROK_F10},
    {0x45, RETROK_NUMLOCK},
    {0x46, RETROK_SCROLLOCK},
    {0x47, RETROK_KP7},
    {0x48, RETROK_KP8},
    {0x49, RETROK_KP9},
    {0x4A, RETROK_KP_MINUS},
    {0x4B, RETROK_KP4},
    {0x4C, RETROK_KP5},
    {0x4D, RETROK_KP6},
    {0x4E, RETROK_KP_PLUS},
    {0x4F, RETROK_KP1},
    {0x50, RETROK_KP2},
    {0x51, RETROK_KP3},
    {0x52, RETROK_KP0},
    {0x53, RETROK_KP_PERIOD},
    {0x54, RETROK_SYSREQ},
    {0x56, RETROK_OEM_102},
    {0x57, RETROK_F11},
    {0x58, RETROK_F12},
};

static uint16_t plain_map[0x80];  // filled from plain_pairs at the start

static uint16_t map_plain(uint32_t code) {
    if (code < 0x80) {
        return plain_map[code];
    }
    switch (code) {
        case 0xE01C: return RETROK_KP_ENTER;
        case 0xE01D: return RETROK_RCTRL;
        case 0xE035: return RETROK_KP_DIVIDE;  // set 1
        case 0xE04A: return RETROK_KP_DIVIDE;  // what tpk_badge_hid sends
        case 0xE037: return RETROK_PRINT;
        case 0xE038: return RETROK_RALT;
        case 0xE046: return RETROK_PAUSE;  // Ctrl+Break
        case 0xE047: return RETROK_HOME;
        case 0xE048: return RETROK_UP;
        case 0xE049: return RETROK_PAGEUP;
        case 0xE04B: return RETROK_LEFT;
        case 0xE04D: return RETROK_RIGHT;
        case 0xE04F: return RETROK_END;
        case 0xE050: return RETROK_DOWN;
        case 0xE051: return RETROK_PAGEDOWN;
        case 0xE052: return RETROK_INSERT;
        case 0xE053: return RETROK_DELETE;
        default: return 0;  // fake shifts, media keys, right meta, menu
    }
}

// With Fn held: the keys the badge does not have. 0 when Fn changes nothing.
static uint16_t map_fn(uint32_t code) {
    switch (code) {
        case 0x3B: return RETROK_F7;
        case 0x3C: return RETROK_F8;
        case 0x3D: return RETROK_F9;
        case 0x3E: return RETROK_F10;
        case 0x3F: return RETROK_F11;
        case 0x40: return RETROK_F12;
        case 0xE048: return RETROK_PAGEUP;
        case 0xE050: return RETROK_PAGEDOWN;
        case 0xE04B: return RETROK_HOME;
        case 0xE04D: return RETROK_END;
        case 0x0E: return RETROK_DELETE;
        case 0x0F: return RETROK_INSERT;
        case 0x36: return RETROK_CAPSLOCK;
        case 0x19: return RETROK_PAUSE;
        case 0x01: return MADE_L3;
        default: return 0;
    }
}

// ---- to the core ----

// Shift, Ctrl, Alt and Meta from what is held. No lock bits: the core copies
// those into the BIOS LED flags on every key press
// (bios_keyboard.cpp:243-249), so DOS keeps its own CapsLock state this way.
static uint16_t modifiers(void) {
    uint16_t mods = 0;
    if (held[RETROK_LSHIFT] || held[RETROK_RSHIFT]) mods |= RETROKMOD_SHIFT;
    if (held[RETROK_LCTRL] || held[RETROK_RCTRL]) mods |= RETROKMOD_CTRL;
    if (held[RETROK_LALT] || held[RETROK_RALT]) mods |= RETROKMOD_ALT;
    if (held[RETROK_LMETA] || held[RETROK_RMETA]) mods |= RETROKMOD_META;
    return mods;
}

static void key_down(uint16_t key) {
    if (key == MADE_L3) {
        // A tap whose press and release come in one poll still shows as down
        // for one frame: the core only reads L3 as a level
        // (dosbox_pure_libretro.cpp:3523-3527).
        l3_held = true;
        l3_tap  = true;
        return;
    }
    if (key >= RETROK_LAST) {
        return;
    }
    // Two physical keys can make one RETROK key (Fn+Left and a USB Home):
    // the core hears it go down once and up once.
    if (held[key]++ == 0 && keyboard_cb != NULL) {
        keyboard_cb(true, key, 0, modifiers());
    }
}

static void key_up(uint16_t key) {
    if (key == MADE_L3) {
        l3_held = false;
        return;
    }
    if (key >= RETROK_LAST || held[key] == 0) {
        return;
    }
    if (--held[key] == 0 && keyboard_cb != NULL) {
        keyboard_cb(false, key, 0, modifiers());
    }
}

// Lift every key: after events were lost, a release may be among them.
static void release_all(void) {
    for (size_t i = 0; i < sizeof(made) / sizeof(made[0]); i++) {
        if (made[i] != 0) {
            const uint16_t key = made[i];
            made[i]            = 0;
            key_up(key);
        }
    }
    memset(held, 0, sizeof(held));
    fn_key  = false;
    fn_logo   = false;
    l3_held   = false;
    l3_tap    = false;
    l3_report = false;
}

static void handle_scancode(uint32_t scancode) {
    const bool     fn_flag = (scancode & SC_FNFLAG) != 0;
    scancode &= ~SC_FNFLAG;
    const bool     release = (scancode & SC_RELEASE) != 0;
    const uint32_t code    = scancode & ~SC_RELEASE;
    if (code == SC_FN) {
        fn_key = !release;
        return;
    }
    if (code == SC_LOGO) {
        fn_logo = !release;
        return;
    }
    size_t slot;
    if (code < 0x80) {
        slot = code;
    } else if ((code & 0xFF00) == 0xE000) {
        slot = 0x80 | (code & 0x7F);
    } else {
        return;
    }
    if (release) {
        const uint16_t key = made[slot];
        made[slot]         = 0;
        if (key != 0) {
            key_up(key);
        }
        return;
    }
    if (made[slot] != 0) {
        // Down twice: its release was lost (a full queue). Lift it first, or
        // the key stays down and this press is swallowed.
        const uint16_t old = made[slot];
        made[slot]         = 0;
        key_up(old);
    }
    uint16_t key = (fn_key || fn_logo || fn_flag) ? map_fn(code) : 0;
    if (key == 0) {
        key = map_plain(code);
    }
    if (key == 0) {
        return;
    }
    made[slot] = key;
    key_down(key);
}

void dbp_input_set_keyboard_callback(retro_keyboard_event_t callback) {
    keyboard_cb = callback;
}

static void handle_event(const bsp_input_event_t* event);

// ---- key script (debug builds, unattended runs) ----
// Lines of "<seconds> <key> [down|up]", times from the first poll; without
// down or up the key is tapped (up 0.1 s later). "<seconds> shot" writes a
// screenshot of the next frame. For runs without a human:
// main.c passes what follows the second line of /sd/dosbox/autorun.txt.

struct script_event_t {
    int64_t  at_us;
    uint16_t key;
    bool     down;
};

// Not a key: "shot" writes a screenshot (dbp_video_request_shot), "menu"
// opens the app's menu as the power button does.
static const uint16_t SCRIPT_SHOT = 0xFFFF;
static const uint16_t SCRIPT_MENU = 0xFFFE;

static std::vector<script_event_t> script;
static size_t                      script_next  = 0;
static int64_t                     script_start = 0;

static uint16_t script_key(const char* name) {
    static const struct {
        const char* name;
        uint16_t    key;
    } names[] = {
        {"enter", RETROK_RETURN}, {"space", RETROK_SPACE},  {"esc", RETROK_ESCAPE},  {"up", RETROK_UP},
        {"down", RETROK_DOWN},    {"left", RETROK_LEFT},    {"right", RETROK_RIGHT}, {"ctrl", RETROK_LCTRL},
        {"alt", RETROK_LALT},     {"shift", RETROK_LSHIFT}, {"tab", RETROK_TAB},     {"backspace", RETROK_BACKSPACE},
    };
    for (const auto& n : names) {
        if (strcasecmp(name, n.name) == 0) {
            return n.key;
        }
    }
    if (name[0] != '\0' && name[1] == '\0') {
        const char c = name[0];
        if (c >= 'a' && c <= 'z') return (uint16_t)(RETROK_a + (c - 'a'));
        if (c >= 'A' && c <= 'Z') return (uint16_t)(RETROK_a + (c - 'A'));
        if (c >= '0' && c <= '9') return (uint16_t)(RETROK_0 + (c - '0'));
    }
    if ((name[0] == 'f' || name[0] == 'F') && name[1] >= '1' && name[1] <= '9') {
        const int n = atoi(name + 1);
        if (n >= 1 && n <= 12) return (uint16_t)(RETROK_F1 + n - 1);
    }
    return 0;
}

void dbp_input_set_script(const char* text) {
    script.clear();
    script_next = 0;
    for (const char* line = text; line != NULL && *line != '\0';) {
        const char* end = strchr(line, '\n');
        char        buf[64];
        const size_t len = end ? (size_t)(end - line) : strlen(line);
        snprintf(buf, sizeof(buf), "%.*s", (int)(len < sizeof(buf) - 1 ? len : sizeof(buf) - 1), line);
        line = end ? end + 1 : NULL;
        float seconds = 0;
        char  name[16] = "", how[8] = "";
        const int got = sscanf(buf, "%f %15s %7s", &seconds, name, how);
        if (got < 2) {
            continue;
        }
        const uint16_t key = strcasecmp(name, "shot") == 0   ? SCRIPT_SHOT
                             : strcasecmp(name, "menu") == 0 ? SCRIPT_MENU
                                                             : script_key(name);
        if (key == 0) {
            ESP_LOGW(TAG, "Key script: no key \"%s\"", name);
            continue;
        }
        const int64_t at = (int64_t)(seconds * 1e6f);
        if (key == SCRIPT_SHOT || key == SCRIPT_MENU) {
            script.push_back({at, key, true});
        } else if (got == 3 && strcasecmp(how, "up") == 0) {
            script.push_back({at, key, false});
        } else if (got == 3 && strcasecmp(how, "down") == 0) {
            script.push_back({at, key, true});
        } else {
            script.push_back({at, key, true});
            script.push_back({at + 100000, key, false});
        }
    }
    std::stable_sort(script.begin(), script.end(),
                     [](const script_event_t& a, const script_event_t& b) { return a.at_us < b.at_us; });
    ESP_LOGI(TAG, "Key script: %u events", (unsigned)script.size());
}

static void script_poll(void) {
    if (script_next >= script.size()) {
        return;
    }
    const int64_t now = esp_timer_get_time();
    if (script_start == 0) {
        script_start = now;
    }
    while (script_next < script.size() && now - script_start >= script[script_next].at_us) {
        const script_event_t& e = script[script_next++];
        if (e.key == SCRIPT_SHOT) {
            dbp_video_request_shot();
        } else if (e.key == SCRIPT_MENU) {
            want_menu();
        } else if (e.down) {
            key_down(e.key);
        } else {
            key_up(e.key);
        }
    }
}

// What a USB mouse did since the last frame (usb_mouse), for DOSBox Pure's
// RETRO_DEVICE_MOUSE questions in this frame.
static usb_mouse_t mouse;

// A USB gamepad, for RETRO_DEVICE_JOYPAD and RETRO_DEVICE_ANALOG on port 0.
// DOSBox Pure's pad mapper turns it into the DOS joystick or keys: its
// own mapping for a game it knows (keyb2joypad.h), arrows and the common
// keys otherwise. L3 opens its menu, as Fn+Esc does. Home, or Select with
// Start, opens the app's menu.
static usb_pad_t pad;
static bool      pad_in;

static uint16_t pad_mask(void) {
    // The frame in which the menu is asked for: DOS sees every button up,
    // so the second button of Select with Start does not reach the game.
    if (!pad_in || menu_wanted.load()) {
        return 0;
    }
    const struct {
        bool     on;
        unsigned id;
    } b[] = {
        {pad.a, RETRO_DEVICE_ID_JOYPAD_B},  // libretro names by SNES position: B is the bottom one
        {pad.b, RETRO_DEVICE_ID_JOYPAD_A},
        {pad.x, RETRO_DEVICE_ID_JOYPAD_Y},
        {pad.y, RETRO_DEVICE_ID_JOYPAD_X},
        {pad.select, RETRO_DEVICE_ID_JOYPAD_SELECT},
        {pad.start, RETRO_DEVICE_ID_JOYPAD_START},
        {pad.up, RETRO_DEVICE_ID_JOYPAD_UP},
        {pad.down, RETRO_DEVICE_ID_JOYPAD_DOWN},
        {pad.left, RETRO_DEVICE_ID_JOYPAD_LEFT},
        {pad.right, RETRO_DEVICE_ID_JOYPAD_RIGHT},
        {pad.l1, RETRO_DEVICE_ID_JOYPAD_L},
        {pad.r1, RETRO_DEVICE_ID_JOYPAD_R},
        {pad.l2, RETRO_DEVICE_ID_JOYPAD_L2},
        {pad.r2, RETRO_DEVICE_ID_JOYPAD_R2},
        {pad.l3, RETRO_DEVICE_ID_JOYPAD_L3},
        {pad.r3, RETRO_DEVICE_ID_JOYPAD_R3},
    };
    uint16_t m = 0;
    for (const auto& x : b) {
        if (x.on) {
            m |= (uint16_t)(1u << x.id);
        }
    }
    return m;
}

void dbp_input_poll(void) {
    script_poll();
    usb_mouse_poll(&mouse);
    pad_in = usb_pad_poll(&pad);
    // The app's menu by a gamepad alone and by a mouse alone, on the press
    static bool    pad_menu_was, mouse_menu_was;
    const bool     pad_menu   = pad_in && (pad.home || (pad.select && pad.start));
    const bool     mouse_menu = (mouse.buttons & 4) != 0;
    if ((pad_menu && !pad_menu_was) || (mouse_menu && !mouse_menu_was)) {
        want_menu();
    }
    pad_menu_was   = pad_menu;
    mouse_menu_was = mouse_menu;
    const bool l3_now = l3_asked;
    l3_asked          = false;
    if (direct) {
        l3_tap = l3_now;
        bsp_input_event_t event;
        while (xQueueReceive(bsp_queue, &event, 0) == pdTRUE) {
            handle_event(&event);
        }
        l3_report = l3_held || l3_tap;
        return;
    }
    if (game_queue == NULL) {
        return;
    }
    l3_tap = l3_now;
    const bool was_lost = lost.exchange(false);
    uint32_t   scancode;
    while (xQueueReceive(game_queue, &scancode, 0) == pdTRUE) {
        handle_scancode(scancode);
    }
    if (was_lost) {
        // After the queued events: they could press a key whose release is
        // among the lost ones.
        ESP_LOGW(TAG, "Key events lost: all keys lifted");
        release_all();
    }
    l3_report = l3_held || l3_tap;
}

int16_t dbp_input_state(unsigned port, unsigned device, unsigned index, unsigned id) {
    if (port != 0) {
        return 0;
    }
    switch (device & RETRO_DEVICE_MASK) {
        case RETRO_DEVICE_KEYBOARD: return (id < RETROK_LAST && held[id] != 0) ? 1 : 0;
        case RETRO_DEVICE_JOYPAD: {
            const uint16_t m = pad_mask() | (l3_report ? (uint16_t)(1u << RETRO_DEVICE_ID_JOYPAD_L3) : 0);
            if (id == RETRO_DEVICE_ID_JOYPAD_MASK) {
                return (int16_t)m;
            }
            return (id < 16 && (m & (1u << id)) != 0) ? 1 : 0;
        }
        case RETRO_DEVICE_ANALOG:
            if (!pad_in || id > RETRO_DEVICE_ID_ANALOG_Y) {
                return 0;
            }
            if (index == RETRO_DEVICE_INDEX_ANALOG_LEFT) {
                return id == RETRO_DEVICE_ID_ANALOG_X ? pad.lx : pad.ly;
            }
            if (index == RETRO_DEVICE_INDEX_ANALOG_RIGHT) {
                return id == RETRO_DEVICE_ID_ANALOG_X ? pad.rx : pad.ry;
            }
            return 0;
        case RETRO_DEVICE_MOUSE:
            switch (id) {
                case RETRO_DEVICE_ID_MOUSE_X: return (int16_t)std::clamp(mouse.dx, -32768, 32767);
                case RETRO_DEVICE_ID_MOUSE_Y: return (int16_t)std::clamp(mouse.dy, -32768, 32767);
                case RETRO_DEVICE_ID_MOUSE_LEFT: return (mouse.buttons & 1) ? 1 : 0;
                case RETRO_DEVICE_ID_MOUSE_RIGHT: return (mouse.buttons & 2) ? 1 : 0;
                case RETRO_DEVICE_ID_MOUSE_MIDDLE: return 0;  // the wheel's click opens the app's menu
                case RETRO_DEVICE_ID_MOUSE_WHEELUP: return mouse.wheel > 0 ? 1 : 0;
                case RETRO_DEVICE_ID_MOUSE_WHEELDOWN: return mouse.wheel < 0 ? 1 : 0;
                default: return 0;
            }
        default: return 0;  // no pointer
    }
}

// ---- the drain task ----

// How long the task waits for an event before it looks at the way out again.
#define DRAIN_POLL_MS 50

static void handle_event(const bsp_input_event_t* event) {
    switch (event->type) {
        case INPUT_EVENT_TYPE_SCANCODE: {
            uint32_t       scancode = (uint32_t)event->args_scancode.scancode;
            const uint32_t code     = scancode & ~SC_RELEASE;
            const bool     pressed  = (scancode & SC_RELEASE) == 0;
            if (code == SC_VOL_UP || code == SC_VOL_DN) {
                if (pressed) {
                    pages_volume(code == SC_VOL_UP ? 1 : -1);
                }
                return;
            }
            bool fn_down = false;
            if (pressed && code != SC_FN && bsp_input_read_scancode(BSP_INPUT_SCANCODE_FN, &fn_down) == ESP_OK &&
                fn_down) {
                scancode |= SC_FNFLAG;
            }
            if (direct) {
                handle_scancode(scancode);  // on the frontend task already
            } else if (xQueueSend(game_queue, &scancode, 0) != pdTRUE) {
                lost = true;
            }
            return;
        }
        case INPUT_EVENT_TYPE_ACTION:
            if (event->args_action.type == BSP_INPUT_ACTION_TYPE_POWER_BUTTON && event->args_action.state) {
                want_menu();
            }
            return;
        default:
            // Navigation and text events repeat what the scancodes say; a USB
            // pad's navigation events are not keys.
            return;
    }
}

static void drain_task(void* arg) {
    (void)arg;
    bsp_input_event_t event;
    for (;;) {
        if (menu_open.load()) {
            // The menu takes the events itself
            drain_parked = true;
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        drain_parked = false;
        if (xQueueReceive(bsp_queue, &event, pdMS_TO_TICKS(DRAIN_POLL_MS)) == pdTRUE) {
            if (menu_open.load()) {
                // The menu opened while this waited: the event is the menu's
                xQueueSendToFront(bsp_queue, &event, 0);
                continue;
            }
            handle_event(&event);
#ifndef DOSBOX_RELEASE
            // Only on an event: a call on every poll would hide a stalled
            // emulation from the stall detector.
            tpk_crashlog_progress();
#endif
        }
        dbp_leave_watchdog();
    }
}

// ---- the app's menu ----

bool dbp_input_menu_wanted(void) {
    return menu_wanted.load();
}

int64_t dbp_input_menu_waits_us(void) {
    return menu_wanted.load() && !menu_open.load() ? esp_timer_get_time() - menu_wanted_us.load() : 0;
}

void dbp_input_menu_begin(void) {
    menu_open = true;
    // The drain task lets go of the BSP's queue within its poll time. Not
    // for ever: it ends when the core does not take its keys.
    for (int i = 0; i < 200 && !direct && game_queue != NULL && !drain_parked.load(); i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    // DOS must not keep a key down for as long as the menu shows: the keys'
    // releases go to the menu. What waited in the queue is dropped.
    if (game_queue != NULL) {
        xQueueReset(game_queue);
    }
    lost = false;
    release_all();
}

void dbp_input_menu_end(bool dosbox_menu) {
    // What the mouse moved in the menu is not for DOS, nor the button that
    // closed it
    usb_mouse_forget();
    l3_asked    = dosbox_menu;
    menu_wanted = false;
    menu_open   = false;
}

bool dbp_input_start(QueueHandle_t queue) {
    for (size_t i = 0; i < sizeof(plain_pairs) / sizeof(plain_pairs[0]); i++) {
        plain_map[plain_pairs[i].code & 0x7F] = plain_pairs[i].key;
    }
    bsp_queue = queue;
    if (bsp_queue == NULL) {
        ESP_LOGE(TAG, "No input queue from the BSP");
        return false;
    }
    game_queue = xQueueCreate(512, sizeof(uint32_t));
    // Above the frontend, below the picture and the sound. 8 KB internal: a
    // power press the frontend does not answer runs the way out here (log,
    // I2C to the codec).
    if (game_queue == NULL || xTaskCreatePinnedToCore(drain_task, "dbp-input", 8192, NULL, 6, NULL, 1) != pdPASS) {
        ESP_LOGE(TAG, "No input task: reading the BSP queue once a frame (keys may be lost)");
        if (game_queue != NULL) {
            vQueueDelete(game_queue);
            game_queue = NULL;
        }
        direct = true;
        return false;
    }
    return true;
}
