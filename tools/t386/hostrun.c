// SPDX-FileCopyrightText: 2024-2025 Chunhui He
// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: BSD-3-Clause
//
// Built from tiny386's main.c. Build: see tools/t386/README.md.
// Headless tiny386 for testing disk images and key scripts on the PC:
// hostrun <ini> <seconds> <keyscript> <outdir>. Key script lines as on the
// badge: "<s> <key> [down|up]" or "<s> shot". Screenshots are PPM files.
// With T386_WAV=<file>, the mixer's sound (44.1 kHz stereo, in real time)
// goes to a WAV file. Built with -Wl,--wrap=adlib_write, it counts the
// AdLib register writes a second, to compare with the badge.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/mman.h>
#include "pc.h"

uint32_t get_uticks() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)ts.tv_sec * 1000000 + (uint32_t)ts.tv_nsec / 1000;
}
void* bigmalloc(size_t size) {
    return mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
}
int load_rom(void* phys_mem, const char* file, uword addr, int backward) {
    FILE* fp = fopen(file, "rb");
    if (fp == NULL) { perror(file); abort(); }
    fseek(fp, 0, SEEK_END);
    int len = ftell(fp);
    rewind(fp);
    fread((char*)phys_mem + (backward ? addr - len : addr), 1, len, fp);
    fclose(fp);
    return len;
}
static long opl_writes;
void __real_adlib_write(void* opaque, uint32_t nport, uint32_t val);
void __wrap_adlib_write(void* opaque, uint32_t nport, uint32_t val) {
    if (nport & 1) opl_writes++;
    __real_adlib_write(opaque, nport, val);
}
static void wav_header(FILE* f, uint32_t frames) {
    uint32_t data = frames * 4, riff = 36 + data, fmt = 16, rate = 44100, bps = 44100 * 4;
    uint16_t pcm = 1, ch = 2, align = 4, bits = 16;
    fseek(f, 0, SEEK_SET);
    fwrite("RIFF", 1, 4, f); fwrite(&riff, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f); fwrite(&fmt, 4, 1, f);
    fwrite(&pcm, 2, 1, f); fwrite(&ch, 2, 1, f); fwrite(&rate, 4, 1, f); fwrite(&bps, 4, 1, f);
    fwrite(&align, 2, 1, f); fwrite(&bits, 2, 1, f); fwrite("data", 1, 4, f); fwrite(&data, 4, 1, f);
}
static int pw, ph;
static void redraw(void* o, int x, int y, int w, int h) {
    if (x + w > pw) pw = x + w;
    if (y + h > ph) ph = y + h;
}
static const struct { const char* n; int c; } keys[] = {
    {"esc", 0x01}, {"enter", 0x1c}, {"space", 0x39}, {"ctrl", 0x1d}, {"alt", 0x38}, {"shift", 0x2a},
    {"tab", 0x0f}, {"bksp", 0x0e}, {"up", 0xe048}, {"down", 0xe050}, {"left", 0xe04b}, {"right", 0xe04d},
    {"f1", 0x3b}, {"f2", 0x3c}, {"f10", 0x44}, {"1", 0x02}, {"2", 0x03}, {"3", 0x04}, {"y", 0x15},
    {"n", 0x31}, {"a", 0x1e}, {"c", 0x2e}, {"d", 0x20}, {"i", 0x17}, {"l", 0x26}, {"s", 0x1f},
    {"w", 0x11}, {"r", 0x13}, {"o", 0x18}, {"x", 0x2d},
};
int main(int argc, char** argv) {
    if (argc < 5) { fprintf(stderr, "hostrun ini seconds keys outdir\n"); return 1; }
    PCConfig conf;
    memset(&conf, 0, sizeof(conf));
    conf.mem_size = 16 << 20; conf.vga_mem_size = 1 << 20; conf.cpu_gen = 4; conf.fpu = 1; conf.fill_cmos = 1;
    if (ini_parse(argv[1], parse_conf_ini, &conf)) { fprintf(stderr, "ini\n"); return 1; }
    conf.width = 720; conf.height = 480;
    uint32_t* fb = bigmalloc(720 * 480 * 4);
    PC* pc = pc_new(redraw, NULL, (u8*)fb, &conf);
    load_bios_and_reset(pc);
    pc->boot_start_time = get_uticks();
    struct { double t; int code, down; } ev[256]; int n = 0, next = 0, shots = 0;
    FILE* kf = fopen(argv[3], "r"); char line[128];
    while (kf && fgets(line, sizeof(line), kf) && n < 256) {
        double s; char k[16] = "", how[8] = "";
        if (sscanf(line, "%lf %15s %7s", &s, k, how) < 2 || line[0] == '!') continue;
        int code = -2;
        if (!strcmp(k, "shot")) code = -1;
        for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) if (!strcmp(keys[i].n, k)) code = keys[i].c;
        if (code == -2) continue;
        ev[n].t = s; ev[n].code = code; ev[n].down = !strcmp(how, "down") ? 1 : !strcmp(how, "up") ? 0 : 2; n++;
    }
    double secs = atof(argv[2]), hold = 0;
    FILE* wav = getenv("T386_WAV") ? fopen(getenv("T386_WAV"), "wb") : NULL;
    uint32_t wav_frames = 0;
    if (wav) wav_header(wav, 0);
    long last_opl = 0;
    uint32_t t0 = get_uticks(); long last = 0; double lastt = 0;
    for (;;) {
        for (int i = 0; i < 64; i++) { pc_step(pc); }
        pc_vga_step(pc);
        double t = (get_uticks() - t0) / 1e6;
        if (t >= secs) break;
        // The mixer in real time, 1024 frames a call (MIXER_BUF_LEN 2048 here)
        while (wav && wav_frames + 1024 <= t * 44100) {
            static int16_t buf[2048];
            memset(buf, 0, sizeof(buf));  // the SB writes nothing when idle, and the OPL adds
            mixer_callback(pc, (uint8_t*)buf, sizeof(buf));
            fwrite(buf, 1, sizeof(buf), wav);
            wav_frames += 1024;
        }
        if (t - lastt >= 5) {
            long c = cpui386_get_cycle(pc->cpu);
            fprintf(stderr, "%.0f s: %.1f M instr/s, %.0f AdLib writes/s\n", t, (c - last) / (t - lastt) / 1e6,
                    (opl_writes - last_opl) / (t - lastt));
            last = c; lastt = t; last_opl = opl_writes;
        }
        if (next < n && ev[next].t <= t && t >= hold) {
            if (ev[next].code == -1) {
                char p[256]; snprintf(p, sizeof(p), "%s/shot-%02d.ppm", argv[4], shots++);
                vga_refresh(pc->vga, redraw, NULL, 1);
                FILE* f = fopen(p, "wb"); fprintf(f, "P6\n%d %d\n255\n", pw, ph);
                for (int y = 0; y < ph; y++) for (int x = 0; x < pw; x++) {
                    uint32_t c = fb[y * 720 + x]; fputc(c >> 16, f); fputc(c >> 8, f); fputc(c, f);
                }
                fclose(f); fprintf(stderr, "%.1f s: %s %dx%d\n", t, p, pw, ph);
            } else {
                hold = t + 0.06;
                if (ev[next].down != 0) ps2_put_keycode(pc->kbd, 1, ev[next].code);
                if (ev[next].down != 1) {
                    if (ev[next].down == 2) { uint32_t w = get_uticks(); while (get_uticks() - w < 60000) { pc_step(pc); } }
                    ps2_put_keycode(pc->kbd, 0, ev[next].code);
                }
            }
            next++;
        }
    }
    if (wav) { wav_header(wav, wav_frames); fclose(wav); }
    return 0;
}
