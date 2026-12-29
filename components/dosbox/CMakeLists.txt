# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: CC0-1.0
#
# DOSBox Pure (the libretro core) and its Tanmatsu frontend as an ESP-IDF
# component.
#
# The core comes from the dosbox-pure/ submodule, unchanged. At configure
# time patch/dbp_patch.cmake copies it into the build folder and makes a few
# checked edits (the small TLB, no Voodoo, no CHD): the copy is what gets
# built. The source list is every .cpp of the copy, as upstream's own
# Makefile lists them (SOURCES, Makefile:29-33), less the parts the badge
# leaves out; patch/ and port/ have small versions of what those parts
# provided. port/ is the libretro frontend: video, sound, keys, the way out.

set(DBP_UPSTREAM ${CMAKE_CURRENT_LIST_DIR}/dosbox-pure)
set(DBP_TREE ${CMAKE_BINARY_DIR}/dbp_tree)

if(NOT EXISTS ${DBP_UPSTREAM}/dosbox_pure_libretro.cpp)
    message(FATAL_ERROR "The dosbox-pure submodule is missing. Run: git submodule update --init")
endif()

# The patched copy (nothing happens in ESP-IDF's first, script-mode pass).
include(${CMAKE_CURRENT_LIST_DIR}/patch/dbp_patch.cmake)
dbp_prepare_tree(${DBP_UPSTREAM} ${DBP_TREE})

file(GLOB core_srcs
    ${DBP_TREE}/*.cpp
    ${DBP_TREE}/src/*.cpp
    ${DBP_TREE}/src/*/*.cpp
    ${DBP_TREE}/src/*/*/*.cpp)
# Left out, each with a stand-in that keeps the rest of the core linking:
#  - voodoo.cpp: no 3dfx card (config.h has C_DBP_ENABLE_VOODOO off in the
#    copy; patch/dbp_stub_voodoo.cpp).
#  - midi.cpp, nukedsc55.cpp: no MIDI synths (TSF, MT-32, SC-55). midi.cpp
#    names all three outside their #ifdefs, so it cannot be built without
#    them (patch/dbp_stub_midi.cpp).
#  - dos_keyboard_layout.cpp: DOS keyboard layouts other than US. Its tables
#    are 103 KB of initialised data, which ESP-IDF keeps in internal RAM
#    (port/dbp_stubs.cpp).
#  - the dynamic cores: RISC-V has none, and with DISABLE_DYNAREC they are
#    empty files.
list(FILTER core_srcs EXCLUDE REGEX "/src/hardware/(voodoo|nukedsc55)\\.cpp$")
list(FILTER core_srcs EXCLUDE REGEX "/src/dos/dos_keyboard_layout\\.cpp$")
list(FILTER core_srcs EXCLUDE REGEX "/src/gui/midi\\.cpp$")
list(FILTER core_srcs EXCLUDE REGEX "/src/cpu/core_dyn(rec|_x86)\\.cpp$")

# The stand-ins for the parts left out. They are built like the core, from
# the copy's include/.
set(stub_srcs
    patch/dbp_stub_midi.cpp
    patch/dbp_stub_voodoo.cpp
    port/dbp_stubs.cpp
)

set(port_srcs
    port/dbp_audio.cpp
    port/dbp_input.cpp
    port/dbp_options.cpp
    port/dbp_raw8.cpp
    port/dbp_tlb_hot.cpp
    port/dbp_tanmatsu.cpp
    port/dbp_video.cpp
)

idf_component_register(
    SRCS ${core_srcs} ${stub_srcs} ${port_srcs}
    INCLUDE_DIRS port
    PRIV_INCLUDE_DIRS ${DBP_UPSTREAM}/libretro-common/include
    REQUIRES freertos dosmenu
    PRIV_REQUIRES
        badge-bsp
        esp_driver_ppa
        esp_lcd
        esp_timer
        fatfs
        heap
        log
        pthread
        tpk_audio
        tpk_audio_ring
        tpk_crashlog
        tpk_display
        usb_mouse
        tpk_profiler
        tpk_sdlog
        vfs
    LDFRAGMENTS linker.lf
)

# Without the patched copy there is nothing to build: a configure that saw no
# sources (a first run that stopped half way) must not pass quietly.
if(NOT core_srcs)
    message(FATAL_ERROR "No DOSBox Pure sources in ${DBP_TREE}")
endif()

set(dbp_srcs ${core_srcs} ${stub_srcs})

# Upstream's build settings (Makefile:223-236): the core as a static library
# (STATIC_LINKING, __LIBRETRO__), no dynamic recompiler (RISC-V has none),
# exceptions (guest page faults are thrown), and upstream's include/ folder.
# dbp_prefix.h fills what picolibc lacks. No warnings: upstream's code is not
# ours to fix. -fpermissive: drive_zip.cpp mixes unsigned int and uint32_t,
# which is unsigned long on this toolchain. C_UNALIGNED_MEMORY: the P4 loads
# and stores misaligned 16- and 32-bit values in hardware (measured with
# main/jitspike.c: ~6 cycles a load against ~4), so mem.h reads guest words
# with one load instead of byte by byte. config.h sets it for x86 only.
set_property(SOURCE ${dbp_srcs} APPEND PROPERTY COMPILE_DEFINITIONS
    STATIC_LINKING __LIBRETRO__ NDEBUG DISABLE_DYNAREC=1 _FILE_OFFSET_BITS=64
    C_UNALIGNED_MEMORY=1)
# 8192 TLB slots for the pages above the low 16 MB (dbp_tlb.h): 192 KB of
# PSRAM, not 1.5 MB. Quake at 16 MB claims 3823 pages and evicts none with
# 4096 slots on the host (hosttest, 2026-12-14). dbp_tlb_hot.cpp includes
# dbp_tlb.h too: the whole component gets it.
target_compile_definitions(${COMPONENT_LIB} PRIVATE DBP_TLB_SLOTS=8192)
set_property(SOURCE ${dbp_srcs} APPEND PROPERTY COMPILE_OPTIONS
    -w -std=gnu++11 -fexceptions -fomit-frame-pointer
    -I${DBP_TREE}/include
    -include ${CMAKE_CURRENT_LIST_DIR}/port/dbp_prefix.h)
set_property(SOURCE ${DBP_TREE}/src/dos/drive_zip.cpp APPEND PROPERTY COMPILE_OPTIONS -fpermissive)

# Size: the app must fit in 50 AppFS pages (3,276,800 bytes). Most of the core
# (DOS, shell, drives, the menu, the start-up) is built for size. What runs
# for every emulated instruction, memory access, video line or sound sample
# is built for speed, with jump tables for its big switches (ESP-IDF turns
# them off everywhere, for code in IRAM; this code is in flash).
set_property(SOURCE ${dbp_srcs} APPEND PROPERTY COMPILE_OPTIONS -Os)
set(hot_srcs ${core_srcs})
list(FILTER hot_srcs INCLUDE REGEX "/src/(cpu/[^/]*|hardware/(memory|vga[^/]*|mixer|dbopl|sblaster|pic|timer)|gui/render[^/]*|dosbox|fpu/[^/]*)\\.cpp$")
set_property(SOURCE ${hot_srcs} APPEND PROPERTY COMPILE_OPTIONS
    -O2 -fjump-tables -ftree-switch-conversion)

# The frontend keeps its warnings, at -O2.
set_property(SOURCE ${port_srcs} APPEND PROPERTY COMPILE_OPTIONS -O2)

# shared_ptr: this toolchain's libstdc++ is configured without the atomic
# lock policy, so each shared_ptr control block would make its own FreeRTOS
# mutex in internal RAM (tanmatsu-xcom, build 1). The atomic policy uses the
# RISC-V atomics. Every C++ file of the component uses it, so they agree.
target_compile_options(${COMPONENT_LIB} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-D_GLIBCXX_HAVE_ATOMIC_LOCK_POLICY>)

# The core ignores a failed pthread_create (dbp_threads.h:26) and would then
# wait for ever for a frame of the missing emulation thread: the frontend
# wraps it to notice (port/dbp_tanmatsu.cpp, __wrap_pthread_create).
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=pthread_create")
