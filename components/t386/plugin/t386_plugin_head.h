// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The head of the tiny386 plugin: the first bytes of t386.plg, and of the
// plugin area once the plugin is loaded. The plugin is a raw image, linked
// to run at the address of the app's plugin area (plugin.ld), so loading it
// is a copy and nothing else: no relocation, no symbol table. The app
// (components/t386_loader) checks this head before it loads the rest.
//
// After tanmatsu-scummvm's engine plugins (components/scummvm/plugin/).

#pragma once

#include <stdint.h>

#define T386_PLUGIN_MAGIC        0x36383354u  // "T386"
#define T386_PLUGIN_HEAD_VERSION 1u
// The placeholder that link_plugin.py replaces with the app's ELF SHA-256:
// exactly 64 characters.
#define T386_PLUGIN_SHA_PLACEHOLDER "t386-plugin-sha-placeholder-0123456789abcdef0123456789abcdef0123"

typedef void (*t386_plugin_func_t)(void);
typedef void (*t386_plugin_run_t)(const char* ini, unsigned seconds, const char* keys);

typedef struct {
    uint32_t magic;
    uint32_t head_version;
    // The SHA-256 of the app's ELF file that the plugin was linked against,
    // in hex. The plugin calls the app's functions at fixed addresses: with
    // any other app it crashes.
    char     app_elf_sha256[65];
    char     name[15];
    uint32_t link_address;  // where the image must be: the plugin area
    uint32_t file_end;      // link_address + the size of the file
    uint32_t end;           // file_end + .bss
    const t386_plugin_func_t* ctors;
    const t386_plugin_func_t* ctors_end;
    const t386_plugin_func_t* dtors;
    const t386_plugin_func_t* dtors_end;
    // The engine: t386_tanmatsu_run() of components/t386_loader/include/t386_tanmatsu.h
    t386_plugin_run_t run;
} t386_plugin_head_t;

// The plugin's entry, in components/t386/port/t386_tanmatsu.c.
void t386_plugin_main(const char* ini, unsigned seconds, const char* keys);
