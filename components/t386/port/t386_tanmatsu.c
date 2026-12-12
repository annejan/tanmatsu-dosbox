// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-FileCopyrightText: 2026 Yejun Yang
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The badge's side of tiny386 with tab5-pc's translator: the platform layer
// pc.h asks for (get_uticks, bigmalloc, pcmalloc, load_rom: after tab5-pc's
// firmware/tab5_386/src/host.c, MIT), the PC's start, the run loop on core 1,
// the picture onto the panel from core 0, a key script and a heartbeat with
// the guest's instructions per second.
//
// A first version for measuring: no sound out (the mixer runs, its samples
// are dropped), no keyboard but the script.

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
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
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

uint32_t get_uticks(void) {
    return (uint32_t)esp_timer_get_time();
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

// A triple fault: the PC resets, as a board does (tab5_386.ino:1472).
static void t386_on_shutdown(void) {
    pc->reset_request = 1;
}

static void cpu_task(void* arg) {
    (void)arg;
    while (!atomic_load(&stop_flag) && pc->shutdown_state != 8) {
        uint32_t c0, c1;
        asm volatile("csrr %0, mcycle" : "=r"(c0));
        pc_step(pc);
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
    int err           = ini_parse(ini, parse_conf_ini, &conf);
    if (err != 0) {
        ESP_LOGE(TAG, "%s: ini error %d", ini, err);
        return;
    }
    conf.width  = FB_W;
    conf.height = FB_H;
    ESP_LOGI(TAG, "%s: hda %s, %ld MB, i%d86, fpu %d; PSRAM free %u", ini, conf.disks[0] ? conf.disks[0] : "-",
             conf.mem_size >> 20, conf.cpu_gen, conf.fpu, (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));

    char dir[96];
    snprintf(dir, sizeof(dir), "%s", ini);
    char* slash = strrchr(dir, '/');
    if (slash != NULL) {
        *slash = '\0';
    }

    static key_event_t ev[256];
    int                n_ev = parse_keys(keys, ev, 256);

    if (tpk_display_init(FB_W, FB_H) != ESP_OK) {
        ESP_LOGE(TAG, "display init failed");
        return;
    }
    tpk_display_set_pixel_aspect(1.0f);
    fb = tpk_display_alloc_buffer(FB_W, FB_H);
    if (fb == NULL) {
        ESP_LOGE(TAG, "no frame buffer");
        return;
    }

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

    atomic_store(&stop_flag, false);
    atomic_store(&cpu_done, false);
    atomic_store(&busy_cycles, 0);
    // Priority 2: under the SD log's writer (3) and the panel's present task
    // (8), which share core 1 and would starve behind a PC that never waits.
    xTaskCreatePinnedToCore(cpu_task, "t386", 16384, NULL, 2, NULL, 1);

    int64_t       start = esp_timer_get_time(), key_hold = 0;
    int64_t       last_stat = start, next_frame = start, next_mix = start;
    long          last_insns = cpui386_get_cycle(pc->cpu);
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
                    ps2_put_keycode(pc->kbd, 1, e->code);
                }
                if (e->down != 1) {
                    if (e->down == 2) {
                        vTaskDelay(pdMS_TO_TICKS(60));
                    }
                    ps2_put_keycode(pc->kbd, 0, e->code);
                }
            }
        }
        // The mixer drives the Sound Blaster's DMA and the AdLib: 44.1 kHz
        // stereo, its samples dropped for now.
        while (next_mix <= now) {
            mixer_callback(pc, (uint8_t*)mixbuf, MIXER_BUF_LEN * 2);
            next_mix += (int64_t)(MIXER_BUF_LEN / 2) * 1000000 / 44100;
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
            last_insns = insns, last_busy = busy, last_stat = now, frames = 0;
        }
        vTaskDelay(1);
    }
    atomic_store(&stop_flag, true);
    // The caller restarts into the launcher next, which ends the PC's task
    // too: wait for it a short while only.
    for (int i = 0; i < 200 && !atomic_load(&cpu_done); i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    ESP_LOGI(TAG, "stopped%s", atomic_load(&cpu_done) ? "" : " (the PC's task did not)");
}
