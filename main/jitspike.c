// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Debug builds only: a measurement, not a feature. It answers what a JIT on
// the ESP32-P4 would need, before anyone writes one:
//   1. Can code written at run time into PSRAM (and internal RAM) run?
//   2. What does it cost to publish new code (write-back of the L1 data
//      cache, drop of the L1 instruction caches), per method?
//   3. How fast does code run from PSRAM against internal RAM, for small and
//      large code (L1 I-cache 16 KB, L2 cache 256 KB)?
//   4. Does code that is rewritten and published 10000 times ever run stale,
//      per method?
//   5. Misaligned loads: allowed, and their cost?
// Start it with "!jitspike" as the first line of /sd/dosbox/autorun.txt.
//
// The cache recipe (write back L1D to L2, drop L1I, each twice, then
// fence.i) follows yejun/tab5-pc firmware/tab5_386/src/t386_i386.c (MIT).

#include <stdint.h>
#include <string.h>
#include "esp_cache.h"
#include "esp_cpu.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_memory_utils.h"
#include "esp_private/esp_cache_private.h"
#include "esp32p4/rom/cache.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "soc/cache_reg.h"
#include "tpk_sdlog.h"

static const char TAG[] = "jitspike";

typedef int (*fn_t)(void);

// RV32 encodings.
#define R_ZERO 0
#define R_T0   5
#define R_A0   10
static uint32_t rv_addi(int rd, int rs1, int imm) {
    return ((uint32_t)(imm & 0xfff) << 20) | (rs1 << 15) | (rd << 7) | 0x13;
}
static uint32_t rv_lui(int rd, uint32_t imm20) {
    return (imm20 << 12) | (rd << 7) | 0x37;
}
static uint32_t rv_beq(int rs1, int rs2, int off) {
    uint32_t i = (uint32_t)off;
    return (((i >> 12) & 1) << 31) | (((i >> 5) & 0x3f) << 25) | (rs2 << 20) | (rs1 << 15) |
           (((i >> 1) & 0xf) << 8) | (((i >> 11) & 1) << 7) | 0x63;
}
static uint32_t rv_jal(int rd, int off) {
    uint32_t i = (uint32_t)off;
    return (((i >> 20) & 1) << 31) | (((i >> 1) & 0x3ff) << 21) | (((i >> 11) & 1) << 20) |
           (((i >> 12) & 0xff) << 12) | (rd << 7) | 0x6f;
}
#define RV_RET 0x00008067u

// Publishing methods.
enum { SYNC_NONE, SYNC_RAW, SYNC_MSYNC, SYNC_COUNT };
static const char* const sync_name[SYNC_COUNT] = {"fence.i only", "raw L1 ops x2", "esp_cache_msync"};

static void cache_op(uint32_t map, uint32_t op, uintptr_t a, uint32_t n) {
    REG_WRITE(CACHE_SYNC_MAP_REG, map);
    REG_WRITE(CACHE_SYNC_ADDR_REG, a);
    REG_WRITE(CACHE_SYNC_SIZE_REG, n);
    for (int i = 0; i < 2; i++) {
        REG_WRITE(CACHE_SYNC_CTRL_REG, op);
        while (!REG_GET_BIT(CACHE_SYNC_CTRL_REG, CACHE_SYNC_DONE)) {
        }
    }
}

static void publish(int how, void* p, size_t n) {
    uintptr_t a = (uintptr_t)p & ~(uintptr_t)127;
    uintptr_t e = ((uintptr_t)p + n + 127) & ~(uintptr_t)127;
    asm volatile("fence rw, rw" ::: "memory");
    if (how == SYNC_RAW) {
        esp_cache_sync_ops_enter_critical_section();
        cache_op(CACHE_MAP_L1_DCACHE, CACHE_WRITEBACK_ENA, a, e - a);
        cache_op(CACHE_MAP_L1_ICACHE_MASK, CACHE_INVALIDATE_ENA, a, e - a);
        esp_cache_sync_ops_exit_critical_section();
    } else if (how == SYNC_MSYNC) {
        esp_cache_msync((void*)a, e - a, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        esp_cache_msync((void*)a, e - a, ESP_CACHE_MSYNC_FLAG_DIR_M2C | ESP_CACHE_MSYNC_FLAG_TYPE_INST);
    }
    asm volatile("fence.i" ::: "memory");
}

static bool in_psram(const void* p) {
    return esp_ptr_external_ram(p);
}

// Lets the SD log task write the lines so far, before a step that may crash.
static void settle(void) {
    vTaskDelay(pdMS_TO_TICKS(100));
    tpk_sdlog_sync();
}

// 1. "addi a0, zero, 42; ret" in the buffer, called.
static bool exec_test(const char* what, uint32_t* buf) {
    buf[0] = rv_addi(R_A0, R_ZERO, 42);
    buf[1] = RV_RET;
    publish(in_psram(buf) ? SYNC_RAW : SYNC_MSYNC, buf, 8);
    ESP_LOGI(TAG, "1. calling code in %s at %p", what, buf);
    settle();
    int r = ((fn_t)buf)();
    ESP_LOGI(TAG, "1. %s: returned %d (%s)", what, r, r == 42 ? "runs" : "WRONG");
    return r == 42;
}

// 2. Cycles to publish a dirty 1 KB block.
static void sync_cost(uint32_t* buf) {
    for (int how = SYNC_RAW; how < SYNC_COUNT; how++) {
        uint32_t total = 0, worst = 0;
        const int n = 1000;
        for (int i = 0; i < n; i++) {
            for (int w = 0; w < 256; w++) {
                buf[w] = rv_addi(R_A0, R_ZERO, i & 0x7ff);
            }
            uint32_t c0 = esp_cpu_get_cycle_count();
            publish(how, buf, 1024);
            uint32_t c = esp_cpu_get_cycle_count() - c0;
            total += c;
            if (c > worst) {
                worst = c;
            }
        }
        ESP_LOGI(TAG, "2. publish 1 KB with %s: %lu cycles average, %lu worst", sync_name[how],
                 (unsigned long)(total / n), (unsigned long)worst);
    }
}

// 3. A loop of k "addi a0, a0, 1" run `iterations` times; returns
// instructions per 1000 cycles.
static size_t emit_loop(uint32_t* buf, int k, int iterations) {
    size_t i  = 0;
    int    lo = iterations & 0xfff;
    if (lo >= 0x800) {
        lo -= 0x1000;
    }
    buf[i++] = rv_addi(R_A0, R_ZERO, 0);
    buf[i++] = rv_lui(R_T0, (uint32_t)((iterations - lo) >> 12) & 0xfffff);
    buf[i++] = rv_addi(R_T0, R_T0, lo);
    size_t loop = i;
    for (int j = 0; j < k; j++) {
        buf[i++] = rv_addi(R_A0, R_A0, 1);
    }
    buf[i++] = rv_addi(R_T0, R_T0, -1);
    buf[i++] = rv_beq(R_T0, R_ZERO, 8);  // done: over the jump
    buf[i]   = rv_jal(R_ZERO, (int)(loop - i) * 4);
    i++;
    buf[i++] = RV_RET;
    return i;
}

static void fetch_test(const char* what, uint32_t* buf, size_t words_max, int k, int iterations) {
    if ((size_t)k + 8 > words_max) {
        return;
    }
    settle();
    size_t n = emit_loop(buf, k, iterations);
    publish(in_psram(buf) ? SYNC_RAW : SYNC_MSYNC, buf, n * 4);
    ((fn_t)buf)();  // warm
    uint32_t c0 = esp_cpu_get_cycle_count();
    int      r  = ((fn_t)buf)();
    uint32_t c  = esp_cpu_get_cycle_count() - c0;
    uint64_t instructions = (uint64_t)(k + 3) * iterations;
    ESP_LOGI(TAG, "3. %s, loop of %d instructions (%u KB) x %d: %lu cycles, %llu instructions per 1000 cycles%s", what,
             k + 3, (unsigned)((k + 3) * 4 / 1024), iterations, (unsigned long)c,
             (unsigned long long)(instructions * 1000 / (c ? c : 1)), r == k * iterations ? "" : " (WRONG SUM)");
}

// 4. Rewrite "addi a0, zero, v; ret", publish, call; count wrong returns.
// "fence.i only" is not tried: on the badge it fetched zeros (an illegal
// instruction, MTVAL 0) on the first call, so the cache operations are
// needed, not only fence.i.
static void stale_test(uint32_t* buf) {
    for (int how = SYNC_RAW; how < SYNC_COUNT; how++) {
        int       wrong = 0;
        const int n     = 10000;
        for (int i = 0; i < n; i++) {
            int v  = i % 2000;
            buf[0] = rv_addi(R_A0, R_ZERO, v);
            buf[1] = RV_RET;
            publish(how, buf, 8);
            if (((fn_t)buf)() != v) {
                wrong++;
            }
        }
        ESP_LOGI(TAG, "4. rewrite and run %d times with %s: %d stale", n, sync_name[how], wrong);
    }
}

// 5. Misaligned 32-bit loads.
static void misaligned_test(uint8_t* data) {
    volatile uint32_t* aligned = (volatile uint32_t*)data;
    volatile uint32_t* odd     = (volatile uint32_t*)(data + 1);
    uint32_t           sum     = 0;
    uint32_t           c0      = esp_cpu_get_cycle_count();
    for (int i = 0; i < 10000; i++) {
        sum += *aligned;
    }
    uint32_t ca = esp_cpu_get_cycle_count() - c0;
    ESP_LOGI(TAG, "5. 10000 aligned loads: %lu cycles. Now misaligned ones (a crash here means: not allowed)",
             (unsigned long)ca);
    settle();
    c0 = esp_cpu_get_cycle_count();
    for (int i = 0; i < 10000; i++) {
        sum += *odd;
    }
    uint32_t cm = esp_cpu_get_cycle_count() - c0;
    ESP_LOGI(TAG, "5. 10000 misaligned loads: %lu cycles (sum %lu)", (unsigned long)cm, (unsigned long)sum);
}

void jitspike_run(void) {
    ESP_LOGI(TAG, "JIT spike: internal free %u, PSRAM free %u", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    const size_t big   = 512 * 1024;
    uint32_t*    ps    = heap_caps_aligned_calloc(128, 1, big, MALLOC_CAP_SPIRAM);
    const size_t small = 16 * 1024;
    uint32_t*    in    = heap_caps_aligned_calloc(128, 1, small, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (ps == NULL || in == NULL) {
        ESP_LOGE(TAG, "no memory");
        return;
    }
    bool ps_ok = exec_test("PSRAM", ps);
    bool in_ok = exec_test("internal RAM", in);
    settle();
    if (ps_ok) {
        sync_cost(ps);
        settle();
        stale_test(ps);
        settle();
    }
    static const int ks[] = {64, 1024, 3500};
    for (unsigned i = 0; i < sizeof(ks) / sizeof(ks[0]); i++) {
        if (in_ok) {
            fetch_test("internal RAM", in, small / 4, ks[i], 2000);
        }
        if (ps_ok) {
            fetch_test("PSRAM", ps, big / 4, ks[i], 2000);
        }
    }
    if (ps_ok) {
        fetch_test("PSRAM", ps, big / 4, 16384, 200);   // 64 KB: past L1I
        fetch_test("PSRAM", ps, big / 4, 65536, 50);    // 256 KB: L2 size
        fetch_test("PSRAM", ps, big / 4, 122880, 20);   // 480 KB: past L2
    }
    ESP_LOGI(TAG, "JIT spike done, apart from misaligned loads");
    settle();
    misaligned_test((uint8_t*)in);
    misaligned_test((uint8_t*)ps);
    heap_caps_free(ps);
    heap_caps_free(in);
    ESP_LOGI(TAG, "JIT spike: all done");
    settle();
}
