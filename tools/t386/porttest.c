// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: BSD-3-Clause
//
// Do tiny386's 16-bit and 32-bit port accesses do what a PC's bus does
// (patches/0001-wide-port-accesses.patch)? Two PCs in the same state: one
// takes a word where the other takes two bytes, or a dword where the other
// takes two words. The values must be the same, and so must be every port
// that is read back afterwards. The clock stands still, so nothing else
// differs. Build and run: tools/t386/README.md.
#include "pc.c"
#include <sys/mman.h>

static uint32_t now_us = 1000;
uint32_t get_uticks() { return now_us; }
void* bigmalloc(size_t size) {
    return mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
}
int load_rom(void* phys_mem, const char* file, uword addr, int backward) { return 0; }
static void redraw(void* o, int x, int y, int w, int h) {}

static unsigned checks, bad;
static void same(const char* what, int port, uint32_t a, uint32_t b) {
    checks++;
    if (a != b && ++bad <= 40) printf("%s 0x%x: 0x%x, in parts 0x%x\n", what, port, a, b);
}

// Ports with a register wider than a byte, or a meaning of their own
static bool disk_dma(int p) { return p >= 0xc000 && p < 0xc010; }   // the IDE bus master, which takes every width
static bool own_word(int p) {
    return disk_dma(p) || p == 0x1ce || p == 0x1cf || p == 0x1f0 || p == 0x170 || p == 0xcf8 || p == 0xcfc || p == 0xcfe ||
           p == 0x310 || p == 0x220;
}
static bool own_dword(int p) {
    return disk_dma(p) || p == 0x1f0 || p == 0x170 || p == 0x3cc || p == 0xcf8 || p == 0xcfc || p == 0xf1f0 || p == 0xf1f4;
}

static PC* make(void) {
    PCConfig conf;
    memset(&conf, 0, sizeof(conf));
    conf.mem_size = 4 << 20; conf.vga_mem_size = 1 << 20; conf.cpu_gen = 4; conf.fpu = 1; conf.fill_cmos = 1;
    conf.width = 720; conf.height = 480;
    PC* pc = pc_new(redraw, NULL, (u8*)bigmalloc(720 * 480 * 4), &conf);
    static const struct { int port, val; } start[] = {
        {0x3c2, 0x67},                                             // the VGA: colour, so 0x3d4 to 0x3da answer
        {0x3c4, 2}, {0x3ce, 5}, {0x3d4, 0x0e}, {0x3c7, 0},
        {0x43, 0x36}, {0x40, 0x34}, {0x40, 0x12},                  // the timer: 0x1234, low byte then high byte
        {0x70, 0x14},                                              // the CMOS: the equipment byte
        {0x0c, 0}, {0x00, 0x78}, {0x00, 0x56}, {0x01, 0xbc}, {0x01, 0x9a}, {0x0c, 0},   // DMA 0
        {0x21, 0xb8}, {0xa1, 0x8f},                                // the interrupt masks
        {0x22c, 0xe1},                                             // the Sound Blaster: its version
        {0x224, 0x22},                                             // its mixer: the main volume
    };
    for (size_t i = 0; i < sizeof(start) / sizeof(start[0]); i++) pc_io_write(pc, start[i].port, start[i].val);
    ps2_put_keycode(pc->kbd, 1, 0x1e);
    return pc;
}
static uint32_t two_bytes(PC* pc, int p) {
    uint32_t v = pc_io_read(pc, p);
    return v | (uint32_t)pc_io_read(pc, p + 1) << 8;
}
static uint32_t two_words(PC* pc, int p) {
    uint32_t v = pc_io_read16(pc, p);
    return v | (uint32_t)pc_io_read16(pc, p + 2) << 16;
}
static void read_back(const char* what, PC* a, PC* b) {
    for (int p = 0; p < 0x10000; p++) same(what, p, pc_io_read(a, p), pc_io_read(b, p));
}
// Not to be written at random: the PC's reset, the consoles, and the
// interrupt controllers' set-up, where tiny386 stops at a mode it has not
static bool keep_off(int p, int n) {
    for (int i = p; i < p + n; i++) {
        if (i == 0x92 || i == 0x402 || i == 0x3f8 || (i & ~1) == 0x20 || (i & ~1) == 0xa0) return true;
    }
    return false;
}

int main(void) {
    if (freopen("/dev/null", "w", stderr) == NULL) return 2;
    PC *a = make(), *b = make();
    for (int p = 0; p < 0x10000; p++) {
        now_us += 37;
        if (!own_word(p)) same("inw", p, pc_io_read16(a, p), two_bytes(b, p));
    }
    for (int p = 0; p < 0x10000; p++) {
        now_us += 37;
        if (!own_dword(p)) same("ind", p, pc_io_read32(a, p), two_words(b, p));
    }
    read_back("after the reads: inb", a, b);

    uint32_t r = 1;
    for (int round = 0; round < 200; round++) {
        a = make(), b = make();
        for (int i = 0; i < 64; i++) {
            r = r * 1103515245 + 12345;
            const int      p = (r >> 8) % 0x400;
            const uint32_t v = r * 2654435761u;
            now_us += 37;
            if (i & 1) {
                if (own_word(p) || keep_off(p, 2)) continue;
                pc_io_write16(a, p, (u16)v);
                pc_io_write(b, p, v & 0xff), pc_io_write(b, p + 1, v >> 8 & 0xff);
            } else {
                if (own_dword(p) || keep_off(p, 4)) continue;
                pc_io_write32(a, p, v);
                pc_io_write16(b, p, v & 0xffff), pc_io_write16(b, p + 2, v >> 16);
            }
        }
        for (int p = 0; p < 0x500; p++) same("after the writes: inb", p, pc_io_read(a, p), pc_io_read(b, p));
        munmap(a->phys_mem, a->phys_mem_size), munmap(b->phys_mem, b->phys_mem_size);
    }

    // The interrupt controller: the end of an interrupt and the mask at once
    a = make(), b = make();
    pc_io_write16(a, 0x20, 0x5a20);
    pc_io_write(b, 0x20, 0x20), pc_io_write(b, 0x21, 0x5a);
    same("outw, then inb", 0x21, pc_io_read(a, 0x21), pc_io_read(b, 0x21));
    same("outw, then inb: the mask", 0x21, pc_io_read(a, 0x21), 0x5a);

    // What the boot sector demos do: the retrace, by a word from 0x3da
    a = make();
    unsigned on = 0, off = 0;
    for (int i = 0; i < 20000; i++) {
        now_us += 10;
        vga_step(a->vga);
        if (pc_io_read16(a, 0x3da) & 8) on++; else off++;
    }
    printf("inw 0x3da in 0.2 s: retrace %u times, none %u times\n", on, off);
    if (on == 0 || off == 0) bad++;

    // A million reads of a port that nothing answers: one line
    FILE* log = tmpfile();
    if (log == NULL) return 2;
    stderr = log;
    memset(port_named, 0, sizeof(port_named));
    for (int i = 0; i < 1000000; i++) pc_io_read16(a, 0x5550), pc_io_write16(a, 0x5550, 0);
    fflush(log);
    printf("two ports without a device, a million words in and out: %ld bytes of messages\n", ftell(log));
    if (ftell(log) == 0 || ftell(log) > 200) bad++;
    printf("%u values compared, %u differ\n", checks, bad);
    return bad != 0;
}
