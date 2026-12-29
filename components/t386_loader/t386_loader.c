// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The second engine as a plugin: t386.plg on the SD card (tiny386 with
// tab5-pc's translator, components/t386), loaded into a fixed area of PSRAM
// and run from there. The plugin is linked to run at the address of this
// area, against the app's own symbols (components/t386/plugin/): loading it
// is a copy, a cache sync and its constructors. The head of the file says
// which app build it belongs to; a plugin of another build is not used,
// because it would call the wrong addresses.
//
// After tanmatsu-scummvm's port/tanmatsu_plugins.cpp.

#include "t386_tanmatsu.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "esp_app_desc.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_heap_caps_init.h"
#include "esp_log.h"
#include "esp_memory_utils.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_cache.h"
#include "t386_plugin_head.h"

static const char* TAG = "t386-plugin";

#ifndef T386_PLUGIN_AREA_KB
#define T386_PLUGIN_AREA_KB 1536
#endif

// The plugin area. In PSRAM, which the CPU can run code from. Its address
// and size are read from the app's ELF when the plugin is linked. When
// DOSBox Pure runs instead, t386_area_to_heap() gives it to the heap.
static bool area_given;
EXT_RAM_BSS_ATTR __attribute__((aligned(128))) uint8_t t386_plugin_area[T386_PLUGIN_AREA_KB * 1024];

// Where the plugin is looked for, first match wins: next to an app that
// the app repository installed (SD card or internal flash), then the folder
// that "make install-plugin" fills.
#ifdef DOSBOX_TEST
// A test build: its own folder only (dosdirs.h)
static const char* const s_plugin_paths[] = {
    "/sd/dosbox-test/.app/t386.plg",
};
#else
static const char* const s_plugin_paths[] = {
    "/sd/apps/com.annejan.dosbox/t386.plg",
    "/int/apps/com.annejan.dosbox/t386.plg",
    "/sd/dosbox/t386/t386.plg",
};
#endif

// The whole SHA-256 of the app's ELF file. Not esp_app_get_elf_sha256():
// that gives only the first CONFIG_APP_RETRIEVE_LEN_ELF_SHA digits.
static const char* app_sha256(void) {
    static char sha[65];
    if (!sha[0]) {
        const uint8_t* raw = esp_app_get_description()->app_elf_sha256;
        for (int i = 0; i < 32; i++) {
            snprintf(sha + 2 * i, 3, "%02x", raw[i]);
        }
    }
    return sha;
}

// Reads the head of a plugin file and checks that it is the plugin of this
// app build and that it fits. Leaves the file at its start.
static bool read_head(FILE* f, const char* path, t386_plugin_head_t* head) {
    if (fread(head, 1, sizeof(*head), f) != sizeof(*head) || head->magic != T386_PLUGIN_MAGIC) {
        ESP_LOGW(TAG, "%s: not a tiny386 plugin", path);
        return false;
    }
    if (head->head_version != T386_PLUGIN_HEAD_VERSION) {
        ESP_LOGW(TAG, "%s: plugin format %u, this app reads %u", path, (unsigned)head->head_version,
                 T386_PLUGIN_HEAD_VERSION);
        return false;
    }
    head->app_elf_sha256[64] = 0;
    if (strcmp(head->app_elf_sha256, app_sha256()) != 0) {
        ESP_LOGW(TAG, "%s: made for another build of the app (%.16s, this app is %.16s)", path,
                 head->app_elf_sha256, app_sha256());
        return false;
    }
    if (head->link_address != (uint32_t)t386_plugin_area) {
        ESP_LOGW(TAG, "%s: linked for %08lx, the area is at %p", path, (unsigned long)head->link_address,
                 t386_plugin_area);
        return false;
    }
    if (head->end < head->file_end || head->file_end < head->link_address + sizeof(*head) ||
        head->end - head->link_address > sizeof(t386_plugin_area)) {
        ESP_LOGW(TAG, "%s: %lu bytes, the area has %u", path, (unsigned long)(head->end - head->link_address),
                 (unsigned)sizeof(t386_plugin_area));
        return false;
    }
    fseek(f, 0, SEEK_SET);
    return true;
}

// Reads the first plugin of this build into the area. Returns its size in
// memory, 0 if there is none.
static size_t load(void) {
    // Internal flash (/int) switches the cache off while it reads, and with
    // it PSRAM: only a task whose stack is in internal RAM may read it.
    int  dummy;
    bool internal_stack = esp_ptr_internal(&dummy);
    for (size_t i = 0; i < sizeof(s_plugin_paths) / sizeof(s_plugin_paths[0]); i++) {
        const char* path = s_plugin_paths[i];
        if (!internal_stack && strncmp(path, "/int/", 5) == 0) {
            continue;
        }
        FILE* f = fopen(path, "rb");
        if (f == NULL) {
            continue;
        }
        t386_plugin_head_t h;
        size_t             mem_size = 0;
        if (read_head(f, path, &h)) {
            size_t file_size = h.file_end - h.link_address;
            size_t got       = fread(t386_plugin_area, 1, file_size, f);
            if (got == file_size) {
                mem_size = h.end - h.link_address;
                memset(t386_plugin_area + file_size, 0, mem_size - file_size);
                ESP_LOGI(TAG, "%s: loaded, %u bytes (%u with .bss) at %p", path, (unsigned)file_size,
                         (unsigned)mem_size, t386_plugin_area);
            } else {
                ESP_LOGE(TAG, "%s: read %u of %u bytes", path, (unsigned)got, (unsigned)file_size);
                // Whatever is in the area now is not a plugin.
                memset(t386_plugin_area, 0, sizeof(t386_plugin_head_t));
            }
        }
        fclose(f);
        if (mem_size != 0) {
            return mem_size;
        }
    }
    ESP_LOGE(TAG, "no tiny386 plugin of this build (t386.plg, next to the app or in /sd/dosbox/t386)");
    return 0;
}

void t386_area_to_heap(void) {
    if (area_given) {
        return;
    }
    // The caps that esp_psram gives the rest of PSRAM (esp_psram.c).
    const uint32_t caps[] = {MALLOC_CAP_SPIRAM | MALLOC_CAP_DEFAULT, 0,
                             MALLOC_CAP_8BIT | MALLOC_CAP_32BIT | MALLOC_CAP_SIMD};
    esp_err_t      err    = heap_caps_add_region_with_caps(caps, (intptr_t)t386_plugin_area,
                                                           (intptr_t)(t386_plugin_area + sizeof(t386_plugin_area)));
    area_given            = err == ESP_OK;
    ESP_LOGI(TAG, "Plugin area (%u KB) to the heap: %s", (unsigned)(sizeof(t386_plugin_area) / 1024),
             esp_err_to_name(err));
}

bool t386_tanmatsu_run(const char* ini, unsigned seconds, const char* keys) {
    if (area_given) {
        ESP_LOGE(TAG, "The plugin area is the heap's now: restart the app for tiny386");
        return false;
    }
    size_t mem_size = load();
    if (mem_size == 0) {
        return false;
    }
    // The code went in through the data cache: write it out to PSRAM, and
    // drop whatever the instruction cache still has of this area. Through
    // esp_cache_msync, which holds the lock of the one cache sync
    // controller: the SD card driver on the other core uses it too.
    size_t sync_size = (mem_size + 127) & ~(size_t)127;
    __asm__ volatile("fence rw, rw" ::: "memory");
    if (esp_cache_msync(t386_plugin_area, sync_size, ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_TYPE_DATA) !=
            ESP_OK ||
        esp_cache_msync(t386_plugin_area, sync_size, ESP_CACHE_MSYNC_FLAG_DIR_M2C | ESP_CACHE_MSYNC_FLAG_TYPE_INST) !=
            ESP_OK) {
        ESP_LOGE(TAG, "cache sync of the plugin area failed");
        memset(t386_plugin_area, 0, sizeof(t386_plugin_head_t));
        return false;
    }
    __asm__ volatile("fence.i" ::: "memory");

    const t386_plugin_head_t* head = (const t386_plugin_head_t*)t386_plugin_area;
    for (const t386_plugin_func_t* c = head->ctors; c < head->ctors_end; c++) {
        (*c)();
    }
    head->run(ini, seconds, keys);
    for (const t386_plugin_func_t* d = head->dtors_end; d > head->dtors;) {
        (*--d)();
    }
    // Leave nothing that looks like a plugin: a stale call into the area
    // then crashes at once instead of running old code.
    memset(t386_plugin_area, 0, sizeof(t386_plugin_head_t));
    return true;
}
