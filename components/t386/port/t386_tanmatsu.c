// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-FileCopyrightText: 2026 Yejun Yang
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The badge's side of tiny386 with tab5-pc's translator: the platform layer
// pc.h asks for (get_uticks, bigmalloc, pcmalloc, load_rom: after tab5-pc's
// firmware/tab5_386/src/host.c, MIT), the PC's start, the run loop on core 1,
// the picture onto the panel from core 0, the badge's keyboard, the sound
// to the speaker, a key script for runs without a human and a heartbeat
// with the guest's instructions per second.
//
// The app's menu (the power button; Home or Select with Start on a gamepad;
// a click of a mouse's wheel) makes the PC stand still: its task and the
// sound task wait, and the PC's clock, get_uticks(), stands still with them.
// All of the PC's time comes from that one clock (the timer chip, the
// keyboard, the picture's retrace), so the game goes on as if nothing
// happened. The menu draws into the PC's picture, which is drawn again
// in full afterwards: the app has no other picture to spare.

#include "usb_mouse.h"
#include <stddef.h>
#include "t386_plugin_head.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "esp_cache.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "bsp/input.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "gamemenu.h"
#include "pages.h"
#include "testplay.h"
#include "tpk_audio.h"
#include "tpk_audio_ring.h"
#include "tpk_display.h"
#include "tpk_sdlog.h"

#include "tab5_config.h"
#include "pc.h"
#include "ini.h"
#include "i386.h"
#include "i8042.h"
#include "vga.h"

static const char* TAG = "t386";

// ---- the platform layer (pc.h) --------------------------------------------

// The PC's clock: the badge's, less the time that the PC stood still for
// the menu. 32 bits, as the PC counts.
static atomic_uint stood_still;

uint32_t get_uticks(void) {
    return (uint32_t)esp_timer_get_time() - atomic_load_explicit(&stood_still, memory_order_relaxed);
}

void* bigmalloc(size_t size) {
    void* p = heap_caps_aligned_calloc(128, 1, size, MALLOC_CAP_SPIRAM);
    if (p == NULL) {
        ESP_LOGE(TAG, "bigmalloc: no PSRAM for %u bytes", (unsigned)size);
        abort();
    }
    return p;
}

static char* pcram;
static long  pcram_off, pcram_len;

void pcmalloc_init(void* ptr, long len) {
    pcram     = ptr;
    pcram_off = 0;
    pcram_len = len;
}

void* pcmalloc(long size) {
    size = (size + 31) / 32 * 32;
    if (pcram_off + size > pcram_len) {
        ESP_LOGE(TAG, "pcmalloc: %ld bytes don't fit (%ld of %ld used)", size, pcram_off, pcram_len);
        abort();
    }
    void* p = pcram + pcram_off;
    pcram_off += size;
    return p;
}

// ROMs from files on the card only (no built-in BIOS yet).
int load_rom(void* phys_mem, const char* file, uword addr, int backward) {
    FILE* fp = file != NULL && file[0] == '/' ? fopen(file, "rb") : NULL;
    if (fp == NULL) {
        ESP_LOGE(TAG, "rom %s: not found", file ? file : "(none)");
        return 0;
    }
    fseek(fp, 0, SEEK_END);
    long len = ftell(fp);
    rewind(fp);
    char* dst = (char*)phys_mem + addr - (backward ? len : 0);
    for (long done = 0; done < len;) {
        ssize_t n = read(fileno(fp), dst + done, len - done);
        if (n <= 0) {
            break;
        }
        done += n;
    }
    fclose(fp);
    ESP_LOGI(TAG, "rom %s: %ld bytes", file, len);
    return (int)len;
}

// ne2000.c's ESP32 build sends packets through this (no network), and ide.c's
// raw card disk uses rawsd (disks are image files here).
void (*_Atomic esp32_send_packet)(uint8_t* buf, int size) = NULL;
void* rawsd = NULL;

// tab5-pc's hooks that its sketch defines
extern void (*t386_shutdown)(void);
extern VGAState* t386_vga;
void t386_lfb_hooks(void);
void t386_vga_fw_update(void);
bool t386_vga_picture(VGAState* s, int* w, int* h);
uint32_t t386_vga_frame_hash(VGAState* s);
void t386_jit_report(char* buf, int len);

// ---- the run ---------------------------------------------------------------

#define FB_W 720
#define FB_H 480

static PC*            pc;
static uint16_t*      fb;
static atomic_bool    stop_flag;
static atomic_bool    cpu_done;
static atomic_uint_fast64_t busy_cycles;  // (64-bit atomics take a lock: fine once per step)
static atomic_uint irq0_raised, irq0_taken, pc_steps;  // the timer counted (see __wrap_i8259_set_irq)
static atomic_uint opl_writes;                          // AdLib register writes (__wrap_adlib_write)

// The menu: asked for by the gamepad or the mouse (the PC's task reads
// them), and the two tasks that wait while it shows.
static atomic_bool menu_wanted;
static atomic_bool park, cpu_parked, sound_parked;

// A triple fault: the PC resets, as a board does (tab5_386.ino:1472).
static void t386_on_shutdown(void) {
    pc->reset_request = 1;
}

// Key events for the PC: (down << 31) | set-1 code (0xe0xx for the escaped
// ones). The PC's task hands them over between steps, as tab5-pc's sketch
// does (input_deliver, tab5_386.ino:156): the keyboard controller is the
// PC's, and its task runs on the other core.
static QueueHandle_t key_queue;

static void put_key(int code, bool down) {
    uint32_t e = (uint32_t)code | (down ? 0x80000000u : 0);
    if (key_queue != NULL && xQueueSend(key_queue, &e, 0) != pdTRUE) {
        ESP_LOGW(TAG, "key queue full, a key event is lost");
    }
}

// A USB gamepad as keys: tiny386 has no game port. The d-pad and the left
// stick are the arrows; the buttons are the keys most DOS action games use
// (Doom, Wolf3D, Keen: fire, use, strafe, run).
static const struct {
    size_t offset;  // of a bool in usb_pad_t
    int    code;    // set-1
} pad_keys[] = {
    {offsetof(usb_pad_t, a), 0x1d},       // Ctrl
    {offsetof(usb_pad_t, b), 0x39},       // Space
    {offsetof(usb_pad_t, x), 0x38},       // Alt
    {offsetof(usb_pad_t, y), 0x36},       // right Shift
    {offsetof(usb_pad_t, start), 0x1c},   // Enter
    {offsetof(usb_pad_t, select), 0x01},  // Esc
    {offsetof(usb_pad_t, l1), 0x0f},      // Tab
    {offsetof(usb_pad_t, r1), 0x15},      // Y (yes in a prompt)
};
static const int pad_arrows[4] = {0xe048, 0xe050, 0xe04b, 0xe04d};  // up, down, left, right

// Which pad keys are down, as bits: pad_keys first, then the four arrows.
static uint32_t pad_held(const usb_pad_t* p) {
    uint32_t held = 0;
    for (size_t i = 0; i < sizeof(pad_keys) / sizeof(pad_keys[0]); i++) {
        if (*(const bool*)((const char*)p + pad_keys[i].offset)) {
            held |= 1u << i;
        }
    }
    const int    dead = 16384;  // half way
    const size_t n    = sizeof(pad_keys) / sizeof(pad_keys[0]);
    held |= (uint32_t)(p->up || p->ly < -dead) << n;
    held |= (uint32_t)(p->down || p->ly > dead) << (n + 1);
    held |= (uint32_t)(p->left || p->lx < -dead) << (n + 2);
    held |= (uint32_t)(p->right || p->lx > dead) << (n + 3);
    return held;
}

// `none`: the PC lets go of all the pad's keys (the menu opens).
static void pad_to_keys(uint32_t* was, bool none) {
    static bool menu_was;
    usb_pad_t   p;
    const bool  in   = usb_pad_poll(&p);
    const bool  menu = in && (p.home || (p.select && p.start));
    if (menu && !menu_was) {
        atomic_store(&menu_wanted, true);
    }
    menu_was               = menu;
    const uint32_t now     = in && !none && !atomic_load(&menu_wanted) ? pad_held(&p) : 0;
    const uint32_t changed = now ^ *was;
    const size_t   n       = sizeof(pad_keys) / sizeof(pad_keys[0]);
    for (size_t i = 0; changed >> i; i++) {
        if (changed & (1u << i)) {
            ps2_put_keycode(pc->kbd, (now >> i) & 1, i < n ? pad_keys[i].code : pad_arrows[i - n]);
        }
    }
    *was = now;
}

static void cpu_task(void* arg) {
    (void)arg;
    int64_t next_mouse = 0;
    uint8_t mouse_buttons = 0;
    uint32_t pad_was = 0;
    while (!atomic_load(&stop_flag) && pc->shutdown_state != 8) {
        uint32_t e;
        while (xQueueReceive(key_queue, &e, 0) == pdTRUE) {
            ps2_put_keycode(pc->kbd, (e & 0x80000000u) != 0, (int)(e & 0xffff));
        }
        // A USB mouse as the PC's PS/2 mouse and a gamepad as keys, every
        // 5 ms (usb_mouse: the app's; this task is its only caller while the
        // PC runs).
        if (atomic_load(&park)) {
            // The menu: the PC lets go of the gamepad's keys and the
            // mouse's buttons, and stands still until the menu closes.
            pad_to_keys(&pad_was, true);
            if (mouse_buttons != 0) {
                ps2_mouse_event(pc->mouse, 0, 0, 0, 0);
                mouse_buttons = 0;
            }
            atomic_store(&cpu_parked, true);
            while (atomic_load(&park) && !atomic_load(&stop_flag)) {
                vTaskDelay(1);
            }
            atomic_store(&cpu_parked, false);
            next_mouse = 0;
            continue;
        }
        const int64_t now = esp_timer_get_time();
        if (now >= next_mouse) {
            usb_mouse_t m;
            next_mouse = now + 5000;
            if (usb_mouse_poll(&m)) {
                // A click of the wheel is the menu's, not the PC's
                static bool wheel_was;
                const bool  wheel = (m.buttons & 4) != 0;
                if (wheel && !wheel_was) {
                    atomic_store(&menu_wanted, true);
                }
                wheel_was  = wheel;
                m.buttons &= 3;
                if (m.dx != 0 || m.dy != 0 || m.wheel != 0 || m.buttons != mouse_buttons) {
                    ps2_mouse_event(pc->mouse, m.dx, m.dy, -m.wheel, m.buttons);
                    mouse_buttons = m.buttons;
                }
            }
            pad_to_keys(&pad_was, false);
        }
        uint32_t c0, c1;
        asm volatile("csrr %0, mcycle" : "=r"(c0));
        pc_step(pc);
        atomic_fetch_add_explicit(&pc_steps, 1, memory_order_relaxed);
        asm volatile("csrr %0, mcycle" : "=r"(c1));
        atomic_fetch_add(&busy_cycles, c1 - c0);
    }
    atomic_store(&cpu_done, true);
    vTaskDelete(NULL);
}

static void redraw(void* opaque, int x, int y, int w, int h) {
    (void)opaque, (void)x, (void)y, (void)w, (void)h;
}

static int last_pw, last_ph;

static void present(void) {
    int pw, ph;
    if (!t386_vga_picture(pc->vga, &pw, &ph) || pw > FB_W || ph > FB_H) {
        pw = FB_W, ph = FB_H;
    }
    if (pw != last_pw || ph != last_ph) {
        // Size first: it sets the stride to the width.
        tpk_display_set_picture_size(pw, ph);
        tpk_display_set_picture_stride(FB_W);
        ESP_LOGI(TAG, "picture %dx%d", pw, ph);
        last_pw = pw, last_ph = ph;
    }
    const uint16_t* p = fb + (size_t)(FB_H - ph) / 2 * FB_W + (FB_W - pw) / 2;
    esp_cache_msync(fb, (size_t)FB_W * FB_H * 2, ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED);
    tpk_display_present(p);
}

static void screenshot(const char* dir, int n) {
    char path[128];
    snprintf(path, sizeof(path), "%s/shot-%02d.ppm", dir, n);
    FILE* f = fopen(path, "wb");
    if (f == NULL) {
        return;
    }
    int w = last_pw, h = last_ph;
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    // One write of the whole picture: a write per row took 5.7 s for
    // 640x400, and the key script stood still all that time.
    const uint16_t* p   = fb + (size_t)(FB_H - h) / 2 * FB_W + (FB_W - w) / 2;
    uint8_t*        rgb = heap_caps_aligned_alloc(64, (size_t)w * h * 3, MALLOC_CAP_SPIRAM);
    if (rgb != NULL) {
        uint8_t* o = rgb;
        for (int y = 0; y < h; y++) {
            for (int x = 0; x < w; x++) {
                uint16_t c = p[(size_t)y * FB_W + x];
                *o++       = (c >> 8) & 0xf8;
                *o++       = (c >> 3) & 0xfc;
                *o++       = (c << 3) & 0xf8;
            }
        }
        fflush(f);
        fwrite(rgb, 1, (size_t)w * h * 3, f);
        heap_caps_free(rgb);
    }
    fclose(f);
    ESP_LOGI(TAG, "Screenshot: %s, %dx%d", path, w, h);
}

typedef struct {
    const char* name;
    int         code;  // PC scan code set 1; 0xe0xx for the extended ones
} key_name_t;

static const key_name_t key_names[] = {
    {"esc", 0x01},   {"enter", 0x1c},  {"space", 0x39},  {"ctrl", 0x1d},   {"alt", 0x38},
    {"shift", 0x2a}, {"tab", 0x0f},    {"bksp", 0x0e},   {"up", 0xe048},   {"down", 0xe050},
    {"left", 0xe04b}, {"right", 0xe04d}, {"f1", 0x3b},   {"f2", 0x3c},     {"f10", 0x44},
    {"1", 0x02},     {"2", 0x03},      {"3", 0x04},      {"y", 0x15},      {"n", 0x31},
    {"a", 0x1e},     {"c", 0x2e},      {"d", 0x20},      {"i", 0x17},      {"l", 0x26},
    {"s", 0x1f},     {"w", 0x11},      {"r", 0x13},      {"o", 0x18},      {"x", 0x2d},
};

static int key_code(const char* name) {
    for (size_t i = 0; i < sizeof(key_names) / sizeof(key_names[0]); i++) {
        if (strcmp(key_names[i].name, name) == 0) {
            return key_names[i].code;
        }
    }
    return -1;
}

typedef struct {
    uint32_t ms;
    int      code;  // -1: screenshot
    int      down;  // 1 down, 0 up, 2 both
} key_event_t;

static int parse_keys(const char* keys, key_event_t* ev, int max) {
    int n = 0;
    for (const char* line = keys; line != NULL && *line != '\0' && n < max;) {
        float s;
        char  key[16] = "", how[8] = "";
        if (sscanf(line, "%f %15s %7s", &s, key, how) >= 2) {
            int code = strcmp(key, "shot") == 0 ? -1 : key_code(key);
            if (code != -1 || strcmp(key, "shot") == 0) {
                ev[n].ms   = (uint32_t)(s * 1000);
                ev[n].code = code;
                ev[n].down = strcmp(how, "down") == 0 ? 1 : strcmp(how, "up") == 0 ? 0 : 2;
                n++;
            }
        }
        line = strchr(line, '\n');
        line = line != NULL ? line + 1 : NULL;
    }
    return n;
}

// ---- the badge's keyboard ---------------------------------------------------
//
// The badge sends PC scan codes, set 1, with 0x80 for a release and 0xe0xx
// for the escaped keys: the PC takes them as they are. Fn (or the logo key)
// gives the keys the badge does not have, as in DOSBox (dbp_input.cpp):
// F1-F6 = F7-F12, arrows = PgUp/PgDn/Home/End, Backspace = Del, Tab = Ins,
// right Shift = CapsLock. What a key became when it went down is kept, so
// it comes up as the same key whatever Fn does meanwhile. The volume keys
// set the volume, the power button opens the app's menu.

#define SC_RELEASE 0x80u
#define SC_FN      0x55
#define SC_LOGO    0xe05b
#define SC_VOL_UP  0xe030
#define SC_VOL_DN  0xe02e

static uint16_t made[256];  // per physical key (escaped ones at 0x80+): what went down
static bool     fn_key, fn_logo;

static int map_fn(int code) {
    switch (code) {
        case 0x3b: return 0x41;    // F7
        case 0x3c: return 0x42;    // F8
        case 0x3d: return 0x43;    // F9
        case 0x3e: return 0x44;    // F10
        case 0x3f: return 0x57;    // F11
        case 0x40: return 0x58;    // F12
        case 0xe048: return 0xe049;  // PgUp
        case 0xe050: return 0xe051;  // PgDn
        case 0xe04b: return 0xe047;  // Home
        case 0xe04d: return 0xe04f;  // End
        case 0x0e: return 0xe053;  // Del
        case 0x0f: return 0xe052;  // Ins
        case 0x36: return 0x3a;    // CapsLock
        default: return 0;
    }
}

// One event from the BSP. Returns true when the player wants the menu.
static bool handle_input(const bsp_input_event_t* event) {
    if (event->type == INPUT_EVENT_TYPE_ACTION) {
        return event->args_action.type == BSP_INPUT_ACTION_TYPE_POWER_BUTTON && event->args_action.state;
    }
    if (event->type != INPUT_EVENT_TYPE_SCANCODE) {
        return false;  // navigation and text events repeat the scancodes
    }
    uint32_t sc      = (uint32_t)event->args_scancode.scancode;
    int      code    = (int)(sc & ~SC_RELEASE);
    bool     pressed = (sc & SC_RELEASE) == 0;
    if (code == SC_VOL_UP || code == SC_VOL_DN) {
        if (pressed) {
            pages_volume(code == SC_VOL_UP ? 1 : -1);
        }
        return false;
    }
    if (code == SC_FN || code == SC_LOGO) {
        *(code == SC_FN ? &fn_key : &fn_logo) = pressed;
        return false;
    }
    // Set 1 below 0x60 and the escaped keys only: tiny386 takes codes from
    // 0x60 up as Linux input codes (i8042.c INPUT_MAKE_KEY_MIN).
    if (!(code < 0x60 || (code >= 0xe000 && code < 0xe080))) {
        return false;
    }
    int slot = code < 0x80 ? code : 0x80 | (code & 0x7f);
    if (pressed) {
        // The BSP sends Fn last in a report: ask it too (dbp_input.cpp SC_FNFLAG).
        bool fn_down = false;
        bsp_input_read_scancode(BSP_INPUT_SCANCODE_FN, &fn_down);
        int key = (fn_key || fn_logo || fn_down) ? map_fn(code) : 0;
        if (key == 0) {
            key = code;
        }
        if (made[slot] != 0 && made[slot] != key) {
            put_key(made[slot], false);
        }
        made[slot] = (uint16_t)key;
        put_key(key, true);
    } else if (made[slot] != 0) {
        put_key(made[slot], false);
        made[slot] = 0;
    }
    return false;
}

// ---- sound ------------------------------------------------------------------
//
// tiny386 mixes the Sound Blaster, the AdLib and the PC speaker at 44.1 kHz
// stereo (mixer_callback, MIXER_BUF_LEN samples a call). The codec takes
// what the ring measured (about 32-34 kHz): linear steps between the mixer's
// frames, in 16.16. A task of its own makes it (as tab5-pc's audio.h): fed
// from the main loop, which also draws the picture, the ring ran empty
// 30-60 times in 5 s and the music dragged. The ring's write waits above
// its high mark, which paces the task; the PC keeps its own time.

#define MIX_RATE   44100
#define OUT_CHUNK  256

static bool     sound_on;
static uint32_t mix_step;  // mixer frames per codec frame, 16.16
static uint32_t mix_frac = 0x10000;
static int16_t  mix_in[MIXER_BUF_LEN];
static int      mix_in_frames, mix_in_at;
static int16_t  prev_l, prev_r, cur_l, cur_r;

static void next_mixer_frame(void) {
    if (mix_in_at == mix_in_frames) {
        // Cleared first, as tab5-pc's audio.h does: the SB writes nothing when
        // it is idle, and the OPL is added to what is there. Not cleared, each
        // chunk carried the last one: the music smeared, clipped and dragged.
        memset(mix_in, 0, sizeof(mix_in));
        mixer_callback(pc, (uint8_t*)mix_in, MIXER_BUF_LEN * 2);
        mix_in_frames = MIXER_BUF_LEN / 2;
        mix_in_at     = 0;
    }
    prev_l = cur_l, prev_r = cur_r;
    cur_l  = mix_in[2 * mix_in_at];
    cur_r  = mix_in[2 * mix_in_at + 1];
    mix_in_at++;
}

static atomic_bool sound_stop, sound_done;
static int16_t*    capture;      // capture_frames stereo frames, or NULL
static uint32_t    capture_frames, capture_at;
static int64_t     capture_start_us;

static void sound_task(void* arg) {
    (void)arg;
    static int16_t out[OUT_CHUNK * 2];
    while (!atomic_load(&sound_stop)) {
        if (atomic_load(&park)) {
            // The menu: no sound is made, so the Sound Blaster and the AdLib
            // stand still with the PC
            atomic_store(&sound_parked, true);
            vTaskDelay(1);
            continue;
        }
        atomic_store(&sound_parked, false);
        for (int i = 0; i < OUT_CHUNK; i++) {
            while (mix_frac >= 0x10000) {
                next_mixer_frame();
                mix_frac -= 0x10000;
            }
            int f          = (int)mix_frac;
            out[2 * i]     = (int16_t)(prev_l + (((cur_l - prev_l) * f) >> 16));
            out[2 * i + 1] = (int16_t)(prev_r + (((cur_r - prev_r) * f) >> 16));
            mix_frac += mix_step;
        }
        if (capture != NULL && capture_at < capture_frames && esp_timer_get_time() >= capture_start_us) {
            uint32_t n = capture_frames - capture_at < OUT_CHUNK ? capture_frames - capture_at : OUT_CHUNK;
            memcpy(capture + 2 * capture_at, out, n * 4);
            capture_at += n;
        }
        testplay_sound(out, OUT_CHUNK);
        tpk_audio_ring_write(out, OUT_CHUNK);
    }
    atomic_store(&sound_done, true);
    vTaskDelete(NULL);
}

// tab5-pc's PIT drops timer periods that ended while the PC's task was held
// up, and raises one interrupt for them (i8254.c, pit_drop_missed). Counted
// in pit_dropped: Wolf3D plays its AdLib music from a 700 Hz timer, so a
// dropped period is music time lost.
extern int      pit_drop_missed;
extern uint32_t pit_dropped;

// Timer interrupts raised by the PIT, and taken by the CPU (vector 8 in
// real mode), counted through --wrap (plugin/link_plugin.py wraps what the
// plugin defines a __wrap_ for).
int  __real_i8259_read_irq(void* s);
void __real_i8259_set_irq(void* s, int irq, int level);
void __wrap_i8259_set_irq(void* s, int irq, int level) {
    if (irq == 0 && level) {
        atomic_fetch_add_explicit(&irq0_raised, 1, memory_order_relaxed);
    }
    __real_i8259_set_irq(s, irq, level);
}
void __real_adlib_write(void* opaque, uint32_t nport, uint32_t val);
void __wrap_adlib_write(void* opaque, uint32_t nport, uint32_t val) {
    if (nport & 1) {
        atomic_fetch_add_explicit(&opl_writes, 1, memory_order_relaxed);
    }
    __real_adlib_write(opaque, nport, val);
}
int __wrap_i8259_read_irq(void* s) {
    int vector = __real_i8259_read_irq(s);
    if (vector == 8) {
        atomic_fetch_add_explicit(&irq0_taken, 1, memory_order_relaxed);
    }
    return vector;
}

// [t386] capture = <s>: 10 s of what goes to the codec, from <s> seconds
// on, into the ini's folder as capture.raw (stereo s16 at the codec's rate).
static unsigned capture_from_s;

// The badge's own ini keys, then tiny386's: [t386] pit_drop_missed = 0|1,
// capture = <s>.
static int conf_ini(void* user, const char* section, const char* name, const char* value) {
    if (strcmp(section, "t386") == 0) {
        if (strcmp(name, "pit_drop_missed") == 0) {
            pit_drop_missed = atoi(value);
        } else if (strcmp(name, "capture") == 0) {
            capture_from_s = (unsigned)atoi(value);
        }
        return 1;
    }
    return parse_conf_ini(user, section, name, value);
}

// The app's menu. The PC and its sound stand still while it shows, and so
// does the PC's clock: see the top of this file. The keys that the PC holds
// are let go first: their releases go to the menu, not to the PC.
static gamemenu_did_t run_menu(const char* dir) {
    for (int slot = 0; slot < 256; slot++) {
        if (made[slot] != 0) {
            put_key(made[slot], false);
            made[slot] = 0;
        }
    }
    fn_key = fn_logo = false;
    const int64_t from = esp_timer_get_time();
    atomic_store(&park, true);
    for (int i = 0; i < 200 && !(atomic_load(&cpu_parked) && (atomic_load(&sound_parked) || !sound_on)); i++) {
        vTaskDelay(1);
    }
    if (!atomic_load(&cpu_parked)) {
        ESP_LOGW(TAG, "menu: the PC's task did not stand still in 2 s");
    }
    const int64_t parked = esp_timer_get_time();
    tpk_display_present_wait();
    const char*           slash = strrchr(dir, '/');
    const gamemenu_host_t host  = {
        .game        = slash != NULL ? slash + 1 : dir,
        .dosbox_menu = false,
        .volume      = pages_volume,
    };
    testplay_in_menu(true);
    const gamemenu_did_t did = gamemenu_run(&host);
    ESP_LOGI(TAG, "menu: %d after %.1f s (the PC stood still after %d ms)", (int)did,
             (esp_timer_get_time() - from) / 1e6, (int)((parked - from) / 1000));
    if (did == GAMEMENU_OTHER || did == GAMEMENU_LEAVE) {
        return did;  // the PC stays as it is: the app restarts next
    }
    tpk_display_present_wait();
    // The events of the menu are not the PC's, nor is the button that closed it
    QueueHandle_t input = NULL;
    if (bsp_input_get_queue(&input) == ESP_OK && input != NULL) {
        xQueueReset(input);
    }
    usb_mouse_forget();
    atomic_store(&menu_wanted, false);
    // The PC's clock goes on from where it stood
    atomic_fetch_add(&stood_still, (uint32_t)(esp_timer_get_time() - parked));
    atomic_store(&park, false);
    testplay_in_menu(false);
    return did;
}

#ifdef DOSBOX_TEST
// A line for the test's record, when its script asks: the counters since
// the line before.
static void test_stats(void) {
    static int64_t  last_us;
    static long     last_insns;
    static unsigned last_raised, last_taken, last_opl;
    static uint32_t last_underruns, last_consumed, last_dropped;
    const int64_t   now       = esp_timer_get_time();
    const double    secs      = last_us != 0 ? (now - last_us) / 1e6 : 0.0;
    const long      insns     = cpui386_get_cycle(pc->cpu);
    const unsigned  raised    = atomic_load(&irq0_raised), taken = atomic_load(&irq0_taken);
    const unsigned  opl       = atomic_load(&opl_writes);
    uint32_t        underruns = 0, consumed = 0;
    if (sound_on) {
        tpk_audio_ring_stats(&underruns, &consumed);
    }
    testplay_record("stats tiny386: %.2f s, %.2f M instructions/s, timer %.0f/s raised, %.0f/s taken, %.1f/s "
                    "dropped, AdLib %.0f writes/s, ring %u, underruns %u, sound %.0f frames/s (codec %u Hz), "
                    "picture %dx%d, PSRAM free %u, internal %u",
                    secs, secs > 0 ? (insns - last_insns) / secs / 1e6 : 0.0,
                    secs > 0 ? (raised - last_raised) / secs : 0.0, secs > 0 ? (taken - last_taken) / secs : 0.0,
                    secs > 0 ? (pit_dropped - last_dropped) / secs : 0.0, secs > 0 ? (opl - last_opl) / secs : 0.0,
                    (unsigned)(sound_on ? tpk_audio_ring_level() : 0), (unsigned)(underruns - last_underruns),
                    secs > 0 ? (consumed - last_consumed) / secs : 0.0,
                    (unsigned)(sound_on ? tpk_audio_ring_rate() : 0), last_pw, last_ph,
                    (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                    (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    last_us = now, last_insns = insns, last_raised = raised, last_taken = taken, last_opl = opl;
    last_underruns = underruns, last_consumed = consumed, last_dropped = pit_dropped;
}
#endif

// The plugin's entry (t386_plugin_head.h): t386_tanmatsu_run() in the app
// loads the plugin and calls this.
void t386_plugin_main(const char* ini, unsigned seconds, const char* keys) {
    static PCConfig conf;
    memset(&conf, 0, sizeof(conf));
    conf.mem_size     = 16 * 1024 * 1024;
    conf.vga_mem_size = 1024 * 1024;
    conf.cpu_gen      = 4;
    conf.fpu          = 1;
    conf.fill_cmos    = 1;
    int err           = ini_parse(ini, conf_ini, &conf);
    if (err != 0) {
        ESP_LOGE(TAG, "%s: ini error %d", ini, err);
        return;
    }
    conf.width  = FB_W;
    conf.height = FB_H;
    ESP_LOGI(TAG, "%s: hda %s, %ld MB, i%d86, fpu %d, pit_drop_missed %d; PSRAM free %u", ini,
             conf.disks[0] ? conf.disks[0] : "-", conf.mem_size >> 20, conf.cpu_gen, conf.fpu, pit_drop_missed,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));

    char dir[96];
    snprintf(dir, sizeof(dir), "%s", ini);
    char* slash = strrchr(dir, '/');
    if (slash != NULL) {
        *slash = '\0';
    }

    static key_event_t ev[256];
    int                n_ev = parse_keys(keys, ev, 256);

    // The display is the app's (pages_init()), and so is the picture: the
    // one that the list of games was drawn into, 800x480, of which the PC
    // uses 720x480. The app's menu draws into it while the PC stands still.
    tpk_display_present_wait();
    tpk_display_set_pixel_aspect(1.0f);
    fb = pages_picture();
    if (fb == NULL) {
        ESP_LOGE(TAG, "no frame buffer");
        return;
    }
    // (The panel keeps the page that says what starts until the PC draws.)
    memset(fb, 0, (size_t)FB_W * FB_H * 2);

    pc = pc_new(redraw, NULL, (u8*)fb, &conf);
    t386_shutdown = t386_on_shutdown;
    t386_lfb_hooks();
    t386_vga = pc->vga;
    t386_vga_fw_update();
    load_bios_and_reset(pc);
    pc->boot_start_time = get_uticks();
    ESP_LOGI(TAG, "PC ready; PSRAM free %u, internal %u", (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    tpk_sdlog_sync();

    key_queue = xQueueCreate(128, sizeof(uint32_t));
    QueueHandle_t input = NULL;
    if (bsp_input_get_queue(&input) == ESP_OK && input != NULL) {
        xQueueReset(input);  // keys pressed in the game list are not for the PC
    }
    // Quiet when nobody is there: unattended runs happen at night too.
    if (seconds != 0) {
        pages_volume_set(15);
    }
    sound_on = tpk_audio_ring_start() == ESP_OK;
    if (sound_on) {
        uint32_t rate = tpk_audio_ring_measure_rate();
        mix_step      = (uint32_t)(((uint64_t)MIX_RATE << 16) / rate);
        ESP_LOGI(TAG, "sound: %d Hz to the codec's %u Hz", MIX_RATE, (unsigned)rate);
        if (capture_from_s != 0) {
            capture_frames   = rate * 10;
            capture          = heap_caps_malloc((size_t)capture_frames * 4, MALLOC_CAP_SPIRAM);
            capture_at       = 0;
            capture_start_us = esp_timer_get_time() + (int64_t)capture_from_s * 1000000;
            ESP_LOGI(TAG, "capture: 10 s from %u s on, %s", capture_from_s, capture ? "" : "no memory");
        }
    } else {
        ESP_LOGE(TAG, "no sound: the audio task did not start");
    }

    atomic_store(&stop_flag, false);
    atomic_store(&cpu_done, false);
    atomic_store(&busy_cycles, 0);
    // Priority 2: under the SD log's writer (3) and the panel's present task
    // (8), which share core 1 and would starve behind a PC that never waits.
    xTaskCreatePinnedToCore(cpu_task, "t386", 16384, NULL, 2, NULL, 1);
    atomic_store(&sound_stop, false);
    atomic_store(&sound_done, !sound_on);
    // Above the main loop (picture, keys), below the audio task that drains
    // the ring; core 0, away from the PC.
    if (sound_on && xTaskCreatePinnedToCore(sound_task, "t386-snd", 4096, NULL, 4, NULL, 0) != pdPASS) {
        ESP_LOGE(TAG, "no sound task");
        sound_on = false;
        atomic_store(&sound_done, true);
    }

    int64_t       start = esp_timer_get_time(), key_hold = 0;
    int64_t       last_stat = start, next_frame = start, next_mix = start;
    long          last_insns = cpui386_get_cycle(pc->cpu);
    uint32_t      last_dropped = pit_dropped, last_underruns = 0, last_consumed = 0;
    unsigned      last_raised = 0, last_taken = 0, last_steps = 0, last_opl = 0;
    uint64_t      last_busy  = 0;
    uint32_t      last_hash  = 0;
    unsigned      frames = 0, shots = 0;
    int           next_ev = 0;
    static int16_t mixbuf[MIXER_BUF_LEN];

    while (!atomic_load(&cpu_done)) {
        int64_t  now = esp_timer_get_time();
        uint32_t ms  = (uint32_t)((now - start) / 1000);
        if (seconds != 0 && ms >= seconds * 1000u) {
            break;
        }
        bool              menu = atomic_exchange(&menu_wanted, false);
        bsp_input_event_t event;
        while (input != NULL && xQueueReceive(input, &event, 0) == pdTRUE) {
            menu |= handle_input(&event);
        }
        if (menu) {
            const int64_t        from = esp_timer_get_time();
            const gamemenu_did_t did  = run_menu(dir);
            if (did == GAMEMENU_OTHER || did == GAMEMENU_LEAVE) {
                pages_set_leave(did == GAMEMENU_LEAVE);
                ESP_LOGI(TAG, "menu: leaving");
                break;
            }
            // The picture again, in full: the menu drew over it. The counts
            // of the heartbeat and the key script go on from here.
            const int64_t still = esp_timer_get_time() - from;
            memset(fb, 0, (size_t)FB_W * FB_H * 2);
            last_pw = last_ph = 0;
            vga_refresh(pc->vga, redraw, NULL, 1);
            present();
            last_hash   = t386_vga_frame_hash(pc->vga);
            start      += still;
            last_stat  += still;
            next_mix   += still;
            next_frame  = esp_timer_get_time() + 33333;
            now         = esp_timer_get_time();
            ms          = (uint32_t)((now - start) / 1000);
        }
#ifdef DOSBOX_TEST
        if (testplay_frame(false)) {
            test_stats();
        }
#endif
        // One key event per 60 ms at most: the guest reads the keyboard
        // once a frame, and a press and release within one frame is lost.
        // A screenshot moves the script's clock on by the time it took.
        if (next_ev < n_ev && ev[next_ev].ms <= ms && now >= key_hold) {
            key_event_t* e = &ev[next_ev++];
            if (e->code == -1) {
                int64_t t0 = esp_timer_get_time();
                screenshot(dir, shots++);
                start += esp_timer_get_time() - t0;
            } else {
                key_hold = esp_timer_get_time() + 60000;
                if (e->down != 0) {
                    put_key(e->code, true);
                }
                if (e->down != 1) {
                    if (e->down == 2) {
                        vTaskDelay(pdMS_TO_TICKS(60));
                    }
                    put_key(e->code, false);
                }
            }
        }
        // The mixer drives the Sound Blaster's DMA and the AdLib: it must
        // run at 44.1 kHz also when there is no sound.
        if (!sound_on) {
            while (next_mix <= now) {
                mixer_callback(pc, (uint8_t*)mixbuf, MIXER_BUF_LEN * 2);
                next_mix += (int64_t)(MIXER_BUF_LEN / 2) * 1000000 / MIX_RATE;
            }
        }
        if (now >= next_frame) {
            next_frame = now + 33333;
            uint32_t hash = t386_vga_frame_hash(pc->vga);
            if (hash != last_hash) {
                last_hash = hash;
                vga_refresh(pc->vga, redraw, NULL, pc->full_update != 0);
                if (pc->full_update == 2) {
                    pc->full_update = 0;
                }
                present();
                frames++;
            }
        }
        if (now - last_stat >= 5000000) {
            long     insns = cpui386_get_cycle(pc->cpu);
            uint64_t busy  = atomic_load(&busy_cycles);
            double   dt    = (now - last_stat) / 1e6;
            char     jit[200];
            t386_jit_report(jit, sizeof(jit));
            ESP_LOGI(TAG, "%.2f M guest instructions/s, %.1f frames/s, core 1 %.0f%% in pc_step; PSRAM %u free",
                     (insns - last_insns) / dt / 1e6, frames / dt, (busy - last_busy) / dt / 3.6e6,
                     (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
            ESP_LOGI(TAG, "%s", jit);
            uint32_t underruns = 0, consumed = 0;
            if (sound_on) {
                tpk_audio_ring_stats(&underruns, &consumed);
            }
            ESP_LOGI(TAG, "timer: %.1f periods/s dropped (drop %s); sound: %.0f frames/s, %u underruns, ring %u",
                     (pit_dropped - last_dropped) / dt, pit_drop_missed ? "on" : "off", (consumed - last_consumed) / dt,
                     (unsigned)(underruns - last_underruns), (unsigned)(sound_on ? tpk_audio_ring_level() : 0));
            last_dropped = pit_dropped, last_underruns = underruns, last_consumed = consumed;
            unsigned raised = atomic_load(&irq0_raised), taken = atomic_load(&irq0_taken), steps = atomic_load(&pc_steps);
            unsigned opl    = atomic_load(&opl_writes);
            ESP_LOGI(TAG, "irq0: %.0f/s raised, %.0f/s taken; %.0f steps/s; %.0f AdLib writes/s",
                     (raised - last_raised) / dt, (taken - last_taken) / dt, (steps - last_steps) / dt,
                     (opl - last_opl) / dt);
            last_raised = raised, last_taken = taken, last_steps = steps, last_opl = opl;
            last_insns = insns, last_busy = busy, last_stat = now, frames = 0;
        }
        vTaskDelay(1);
    }
    atomic_store(&stop_flag, true);
    atomic_store(&sound_stop, true);
    // The caller restarts into the launcher next, which ends the PC's task
    // too: wait for it a short while only.
    for (int i = 0; i < 200 && !(atomic_load(&cpu_done) && atomic_load(&sound_done)); i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    ESP_LOGI(TAG, "stopped%s", atomic_load(&cpu_done) ? "" : " (the PC's task did not)");
    if (capture != NULL && capture_at == capture_frames) {
        char path[128];
        snprintf(path, sizeof(path), "%s/capture.raw", dir);
        FILE* f = fopen(path, "wb");
        if (f != NULL) {
            fwrite(capture, 4, capture_frames, f);
            fclose(f);
            ESP_LOGI(TAG, "capture: %s, %u frames at %u Hz", path, (unsigned)capture_frames, (unsigned)tpk_audio_ring_rate());
        }
    }
}
