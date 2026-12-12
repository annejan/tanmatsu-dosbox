// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The head of the plugin (t386_plugin_head.h). plugin.ld puts it first.
// The name and the app's SHA-256 are set by link_plugin.py.
//
// This file is in libt386.a, but nothing in the app refers to it, so the
// app's link takes nothing from that library: all of it goes in the plugin.

#include "t386_plugin_head.h"

extern char __plugin_area[];
extern char __plugin_file_end[];
extern char __plugin_end[];
extern const t386_plugin_func_t __plugin_ctors[];
extern const t386_plugin_func_t __plugin_ctors_end[];
extern const t386_plugin_func_t __plugin_dtors[];
extern const t386_plugin_func_t __plugin_dtors_end[];

__attribute__((section(".t386_plugin_head"), used)) const t386_plugin_head_t t386_plugin_head = {
    .magic          = T386_PLUGIN_MAGIC,
    .head_version   = T386_PLUGIN_HEAD_VERSION,
    .app_elf_sha256 = T386_PLUGIN_SHA_PLACEHOLDER,
    .name           = "",
    .link_address   = (uint32_t)__plugin_area,
    .file_end       = (uint32_t)__plugin_file_end,
    .end            = (uint32_t)__plugin_end,
    .ctors          = __plugin_ctors,
    .ctors_end      = __plugin_ctors_end,
    .dtors          = __plugin_dtors,
    .dtors_end      = __plugin_dtors_end,
    .run            = t386_plugin_main,
};
