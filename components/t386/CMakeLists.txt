# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: CC0-1.0
#
# tiny386 (an i386 PC: SeaBIOS, VGA, IDE, Sound Blaster) with tab5-pc's
# translator to RISC-V, as a second engine next to DOSBox Pure.
#
# Both upstreams are submodules, unchanged. tiny386 is copied into the build
# folder with tab5-pc's patches (t386_tree.cmake); tab5-pc's core wrappers
# (firmware/tab5_386/src/t386_*.c: each includes one tiny386 file plus its
# fast paths and the translator) are built from the submodule in place. The
# Tab5's own firmware (its Arduino sketch, LVGL, Wi-Fi, web page) is not
# used: port/ is the badge's side.
#
# All of this is a plugin, not part of the app: the app with both engines is
# over the 3.2 MB AppFS limit. libt386.a is compiled here like any other
# component, but nothing in the app refers to it, so the app's link takes
# nothing from it. The main project's CMakeLists.txt then links the whole
# library against the app's symbols into t386.plg (plugin/), which the app
# loads into a fixed PSRAM area (components/t386_loader). The app keeps
# every function that the plugin calls: plugin_externs.rsp lists them for
# the app's link.

set(T386_UPSTREAM ${CMAKE_CURRENT_LIST_DIR}/tiny386)
set(T386_TAB5 ${CMAKE_CURRENT_LIST_DIR}/tab5-pc)
set(T386_SRC ${T386_TAB5}/firmware/tab5_386/src)
set(T386_TREE ${CMAKE_BINARY_DIR}/t386_tree)

if(NOT EXISTS ${T386_UPSTREAM}/i386.c OR NOT EXISTS ${T386_SRC}/t386_i386.c)
    message(FATAL_ERROR "The tiny386 or tab5-pc submodule is missing. Run: git submodule update --init")
endif()

include(${CMAKE_CURRENT_LIST_DIR}/t386_tree.cmake)
t386_prepare_tree(${T386_UPSTREAM} ${T386_TAB5}/vendor/patches ${T386_TREE})

set(core_srcs
    ${T386_SRC}/t386_adlib.c
    ${T386_SRC}/t386_fmopl.c
    ${T386_SRC}/t386_fpu.c
    ${T386_SRC}/t386_i386.c
    ${T386_SRC}/t386_i8042.c
    ${T386_SRC}/t386_i8254.c
    ${T386_SRC}/t386_i8257.c
    ${T386_SRC}/t386_i8259.c
    ${T386_SRC}/t386_ide.c
    ${T386_SRC}/t386_ini.c
    ${T386_SRC}/t386_misc.c
    ${T386_SRC}/t386_ne2000.c
    ${T386_SRC}/t386_pc.c
    ${T386_SRC}/t386_pci.c
    ${T386_SRC}/t386_pcspk.c
    ${T386_SRC}/t386_sb16.c
    ${T386_SRC}/t386_vga.c
    ${T386_SRC}/t386_vgafont.c)
file(GLOB port_srcs ${CMAKE_CURRENT_LIST_DIR}/port/*.c)

idf_component_register(
    SRCS ${core_srcs} ${port_srcs} plugin/plugin_head.c
    PRIV_INCLUDE_DIRS plugin ${T386_SRC} ${T386_TAB5}/firmware/tab5_386 ${T386_TREE}
    PRIV_REQUIRES esp_timer esp_mm esp_driver_uart esp_driver_sdmmc sdmmc fatfs
                  badge-bsp tpk_display tpk_audio tpk_audio_ring tpk_sdlog usb_mouse dosmenu)

# As tab5-pc's build: its wrappers pick -O3 or size per file with pragmas.
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-all -Wno-error -Wno-unused-function
    -Wno-implicit-fallthrough -Wno-unused-variable -Wno-unused-but-set-variable
    -Wno-incompatible-pointer-types -Wno-int-conversion -Wno-format -Wno-maybe-uninitialized
    -fno-strict-aliasing)
set_source_files_properties(${T386_SRC}/t386_fmopl.c PROPERTIES COMPILE_OPTIONS "-fsingle-precision-constant")

# ---- The plugin ----
#
# What the plugin uses from the app, for the app's link (the main project's
# CMakeLists.txt passes it as -Wl,@file).
idf_build_get_property(python PYTHON)
get_filename_component(tool_dir ${CMAKE_C_COMPILER} DIRECTORY)
set(externs ${CMAKE_CURRENT_BINARY_DIR}/plugin_externs.rsp)
add_custom_command(OUTPUT ${externs}
    COMMAND ${python} ${CMAKE_CURRENT_LIST_DIR}/plugin/plugin_externs.py --nm ${tool_dir}/riscv32-esp-elf-nm
        --out ${externs} $<TARGET_FILE:${COMPONENT_LIB}>
    DEPENDS ${CMAKE_CURRENT_LIST_DIR}/plugin/plugin_externs.py ${COMPONENT_LIB}
    COMMENT "Listing what the tiny386 plugin uses from the app"
    VERBATIM)
add_custom_target(t386_plugin_externs DEPENDS ${externs})

set_property(GLOBAL PROPERTY T386_PLUGIN_LIB ${COMPONENT_LIB})
set_property(GLOBAL PROPERTY T386_PLUGIN_EXTERNS ${externs})
set_property(GLOBAL PROPERTY T386_PLUGIN_DIR ${CMAKE_CURRENT_LIST_DIR}/plugin)
