/*
 * SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The tiny386 plugin: one image, linked to run at the address of the app's
 * plugin area (t386_plugin_area in components/t386_loader/t386_loader.c).
 * The link (link_plugin.py) gives that address as __plugin_area and its end
 * as __plugin_area_end, and the app's own symbols with --just-symbols: a
 * call from the plugin into the app (newlib, FreeRTOS, the port kit) goes
 * straight to the app's code. Code, data and .bss are one block, in PSRAM,
 * in the order the head describes.
 *
 * The app keeps internal RAM split into code and data (PMP): internal RAM
 * cannot take code that is loaded at run time. So the functions that
 * tab5-pc marks IRAM_ATTR (.iram1) run from PSRAM here, through the cache.
 *
 * After tanmatsu-scummvm's components/scummvm/plugin/plugin.ld.
 */

EXTERN(t386_plugin_head)

SECTIONS
{
    . = __plugin_area;

    .text : {
        KEEP(*(.t386_plugin_head))
        *(.iram1 .iram1.*)
        *(.text.unlikely .text.unlikely.*)
        *(.text .text.* .gnu.linkonce.t.*)
    }

    .rodata : ALIGN(16) {
        *(.rodata .rodata.* .gnu.linkonce.r.*)
        *(.srodata .srodata.*)
        *(.flash.rodata .flash.rodata.*)
    }

    .init_array : ALIGN(4) {
        __plugin_ctors = .;
        KEEP(*(SORT_BY_INIT_PRIORITY(.init_array.*) SORT_BY_INIT_PRIORITY(.ctors.*)))
        KEEP(*(.init_array .ctors))
        __plugin_ctors_end = .;
    }

    .fini_array : ALIGN(4) {
        __plugin_dtors = .;
        KEEP(*(SORT_BY_INIT_PRIORITY(.fini_array.*) SORT_BY_INIT_PRIORITY(.dtors.*)))
        KEEP(*(.fini_array .dtors))
        __plugin_dtors_end = .;
    }

    .data : ALIGN(16) {
        *(.data .data.* .gnu.linkonce.d.*)
        *(.sdata .sdata.* .sdata2 .sdata2.* .gnu.linkonce.s.*)
        *(.dram1 .dram1.*)
        . = ALIGN(16);
        __plugin_file_end = .;
    }

    .bss (NOLOAD) : ALIGN(16) {
        *(.sbss .sbss.* .gnu.linkonce.sb.*)
        *(.bss .bss.* .gnu.linkonce.b.*)
        *(.ext_ram.bss .ext_ram.bss.*)
        *(COMMON)
        . = ALIGN(16);
    }
    __plugin_end = .;

    ASSERT(__plugin_end <= __plugin_area_end, "The plugin does not fit in the plugin area: make T386_PLUGIN_AREA_KB bigger")

    /* No exceptions in C, and no unwinding into the plugin. */
    /DISCARD/ : {
        *(.eh_frame .eh_frame_hdr .gcc_except_table .gcc_except_table.*)
        *(.comment .note .note.*)
    }
}
