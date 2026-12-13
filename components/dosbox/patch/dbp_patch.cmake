# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-FileCopyrightText: 2020-2026 Bernhard Schelling
# SPDX-FileCopyrightText: 2002-2021 The DOSBox Team
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The find texts below quote DOSBox Pure's code (GPL-2.0-or-later); this
# file is under the GPL version 3 or later, as the rest of the port.
#
# Makes a patched copy of the DOSBox Pure tree. The submodule stays as
# upstream has it; the build compiles the copy.
#
# Two ways to use it:
#   include(dbp_patch.cmake)
#   dbp_prepare_tree(<upstream_dir> <out_dir>)
# or from a shell:
#   cmake -DSRC=<upstream_dir> -DDST=<out_dir> -P dbp_patch.cmake
#
# It copies the files a build needs (sources, headers, licence texts), puts
# the files of this folder that the edits include in <out_dir>/include/, and
# applies the edits listed in _dbp_edits() below. Each edit is a text to find
# and a text to put in its place. The text must be found exactly once, or the
# step stops with an error that names the file and the edit: then upstream
# changed and the edit must be checked by hand.
#
# A stamp (<out_dir>/.dbp_patch_stamp) holds a hash of the upstream file list
# and contents and of the files in this folder. When it matches, nothing is
# done. When it does not, only files whose contents change are written, so a
# build only compiles again what changed.
#
# The find texts keep upstream's tabs: do not let an editor turn them into
# spaces.

if(CMAKE_SCRIPT_MODE_FILE STREQUAL CMAKE_CURRENT_LIST_FILE)
    cmake_minimum_required(VERSION 3.22)
endif()

set(DBP_PATCH_DIR "${CMAKE_CURRENT_LIST_DIR}")

# What to copy, relative to the upstream folder. Images, Android files,
# project files and the 2 MB keyb2joypad.yml (keyb2joypad.cpp is made from it
# and is in the tree) are left out.
set(DBP_PATCH_GLOBS *.cpp *.h *.c *.inl *.inc LICENSE DOSBOX-AUTHORS DOSBOX-THANKS)
set(DBP_PATCH_SKIP "^(\\.git|images/|jni/)|\\.vcxproj")

# Files of this folder that the edits include. They go to <out_dir>/include/.
set(DBP_PATCH_INJECT dbp_tlb.h dbp_raw8.h)

# ---------------------------------------------------------------------------
# The edits. Each one: a name, the file, the text to find, the new text.
# ---------------------------------------------------------------------------
function(_dbp_edits)
    # --- The small TLB (see dbp_tlb.h) ---------------------------------------

    # paging.h: make the TLB types known before PagingBlock uses them.
    _dbp_edit(tlb-include include/paging.h
[==[struct PagingBlock {]==]
[==[#include "dbp_tlb.h" // DBP_TLB: hashed TLB, see that file
struct PagingBlock {]==])

    # paging.h: the five arrays of 1M entries (20 MB on RV32) become proxy
    # objects over dbp_tlb_slots (dbp_tlb.h). All code that indexes paging.tlb.* is kept.
    _dbp_edit(tlb-arrays include/paging.h
[==[	struct {
		HostPt read[TLB_SIZE];
		HostPt write[TLB_SIZE];
		PageHandler * readhandler[TLB_SIZE];
		PageHandler * writehandler[TLB_SIZE];
		Bit32u	phys_page[TLB_SIZE];
	} tlb;]==]
[==[	DBP_TLB tlb; // DBP_TLB: DBP_TLB_SLOTS slots in dbp_tlb_slots, not 5 arrays of TLB_SIZE]==])

    # paging.cpp: define the slots next to the paging block, so they end up
    # in the same section (PSRAM on the badge).
    _dbp_edit(tlb-storage src/cpu/paging.cpp
[==[PagingBlock paging;]==]
[==[PagingBlock paging;
DBP_TLB_DEFINE_STORAGE // DBP_TLB: the slots of the hashed TLB]==])

    # paging.cpp: a page that is not in the TLB has the init page handler as
    # its handlers, so the proxy must read the current one. Make it global
    # under a name that cannot clash, and keep the old name for the code.
    _dbp_edit(tlb-init-handler src/cpu/paging.cpp
[==[static PageHandler* init_page_handler;]==]
[==[PageHandler* dbp_tlb_init_handler; // DBP_TLB: the proxy TLB reads it (was static)
#define init_page_handler dbp_tlb_init_handler]==])

    # paging.cpp, PAGING_InitTLB: upstream clears the arrays with memset (and
    # asserts their layout for that) and fills 2M handler slots. With the
    # proxy that is: mark every slot empty.
    _dbp_edit(tlb-inittlb src/cpu/paging.cpp
[==[	DBP_STATIC_ASSERT(offsetof(PagingBlock, tlb.write) == offsetof(PagingBlock, tlb.read) + sizeof(paging.tlb.read));
	memset(paging.tlb.read, 0, sizeof(paging.tlb.read) + sizeof(paging.tlb.write));
	for (Bitu i=0;i<TLB_SIZE;i++) paging.tlb.readhandler[i]=init_page_handler;
	for (Bitu i=0;i<TLB_SIZE;i++) paging.tlb.writehandler[i]=init_page_handler;]==]
[==[	DBP_TLB_Flush(); // DBP_TLB: every page back to the init state]==])

    # paging.cpp, save states: the 4 MB phys_page array does not exist any
    # more. A load clears the TLB and the link lists right after, so no
    # phys_page value of the save is ever used: leave it out of the state.
    # States of this build do not load in other builds and the other way
    # round.
    _dbp_edit(tlb-save src/cpu/paging.cpp
[==[	ar.SerializeSparse(paging.tlb.phys_page, sizeof(paging.tlb.phys_page));]==]
[==[	// DBP_TLB: no phys_page array to save]==])

    # paging.cpp, loading a save state: same as PAGING_InitTLB. The loop that
    # follows only writes the init handler to pages that are no longer in
    # the TLB, which does nothing.
    _dbp_edit(tlb-load src/cpu/paging.cpp
[==[		memset(paging.tlb.read, 0, sizeof(paging.tlb.read));
		memset(paging.tlb.write, 0, sizeof(paging.tlb.write));]==]
[==[		DBP_TLB_Flush(); // DBP_TLB: every page back to the init state]==])

    # --- Features the badge leaves out -----------------------------------------
    # Each one was built and run on the host without it (hosttest/).

    # The 3dfx Voodoo card (src/hardware/voodoo.cpp, ~80 KB of code): no
    # game for it would run at a usable speed on the badge. With the define
    # off voodoo.cpp compiles to nothing; dbp_stub_voodoo.cpp gives the
    # functions the rest of the core still calls.
    _dbp_edit(no-voodoo include/config.h
[==[#define C_DBP_ENABLE_VOODOO
]==]
[==[//#define C_DBP_ENABLE_VOODOO // DBP: off on the badge (dbp_patch.cmake)
]==])

    # dosbox_pure_libretro.cpp applies the voodoo core options to properties
    # of the [pci] section that only exist with the define: without it
    # GetProp() gives NULL and check_variables() crashes at load. Skip that
    # block.
    _dbp_edit(no-voodoo-options-begin dosbox_pure_libretro.cpp
[==[	if (active_mchar == 's')
	{
		Section& sec_pci = *control->GetSection("pci");]==]
[==[	#ifdef C_DBP_ENABLE_VOODOO // DBP: the [pci] voodoo properties only exist with it
	if (active_mchar == 's')
	{
		Section& sec_pci = *control->GetSection("pci");]==])
    _dbp_edit(no-voodoo-options-end dosbox_pure_libretro.cpp
[==[		DBP_Option::GetAndApply(sec_pci, "voodoo_scale", DBP_Option::voodoo_scale);
	}]==]
[==[		DBP_Option::GetAndApply(sec_pci, "voodoo_scale", DBP_Option::voodoo_scale);
	}
	#endif]==])

    # Same for the video_voodoo key of a DOS.YML file (dosbox_pure_run.h):
    # without the define the key is not known.
    _dbp_edit(no-voodoo-yml dosbox_pure_run.h
[==[||Parse("video_voodoo", "pci", "voodoo" , "v1_8mb","8mb" , "v1_4mb","4mb" , "none","false" , "")
]==]
[==[#ifdef C_DBP_ENABLE_VOODOO // DBP: the [pci] voodoo property only exists with it
						||Parse("video_voodoo", "pci", "voodoo" , "v1_8mb","8mb" , "v1_4mb","4mb" , "none","false" , "")
						#endif
]==])

    # CHD CD images (cdrom_image.cpp): a compressed format for CD games,
    # which the badge has no use for. Saves the CHD reader and its
    # decompressors.
    # --- 8-bit pictures without the 32-bit scaler (see dbp_raw8.h) ---------
    # The line handler: the line's colour numbers to the start of its 32-bit
    # line. One output line per input line, as Normal1x's linear handler.
    _dbp_edit(raw8-line src/gui/render.cpp
[==[static void RENDER_EmptyLineHandler(const void * src) {
}
]==]
[==[static void RENDER_EmptyLineHandler(const void * src) {
}

#include "dbp_raw8.h" // DBP_RAW8: 8-bit lines as they are (dbp_patch.cmake)
static void DBP_Raw8_Line(const void * src) {
	if (src) { memcpy(render.scale.outWrite, src, render.src.width); dbp_raw8_written = true; }
	render.scale.outWrite += render.scale.outPitch;
}
]==])
    _dbp_edit(raw8-reset src/gui/render.cpp
[==[	gfx_flags=GFX_SetSize(width,height,gfx_flags,gfx_scalew,gfx_scaleh,&RENDER_CallBack);
]==]
[==[	gfx_flags=GFX_SetSize(width,height,gfx_flags,gfx_scalew,gfx_scaleh,&RENDER_CallBack);
	dbp_raw8_active = false; // DBP_RAW8: set again below for 8-bit sources
]==])
    _dbp_edit(raw8-select src/gui/render.cpp
[==[		render.scale.linePalHandler = (*lineBlock)[4][render.scale.outMode];
]==]
[==[		render.scale.linePalHandler = (*lineBlock)[4][render.scale.outMode];
		if (dbp_raw8_enabled && render.scale.outMode == scalerMode32 && !render.scale.complexHandler) { // DBP_RAW8
			render.scale.lineHandler = render.scale.linePalHandler = DBP_Raw8_Line;
			dbp_raw8_active = true;
		}
]==])
    # The frame end: record the frame, or turn it into XRGB8888 when the core
    # draws over it next (doubled lines, borders, its menu).
    _dbp_edit(raw8-frame-end dosbox_pure_libretro.cpp
[==[	const Bit32u dblw = (Bit32u)render.src.dblw, dblh = (Bit32u)render.src.dblh, srcw = (Bit32u)render.src.width, srch = (Bit32u)render.src.height;
]==]
[==[	DBP_Raw8_FrameEnd(buf.video, buf.width, buf.height, buf.pad_x, buf.pad_y, (Bit32u)render.src.width, (Bit32u)render.src.height, (const Bit32u*)render.pal.lut.b32, // DBP_RAW8
		(unsigned)((buffer_active + 1) % 3), (buf.pad_x | buf.pad_y) || (dbp_doublescan && (render.src.dblw || render.src.dblh)) || (dbp_intercept_next && dbp_intercept_next->usegfx()));
	const Bit32u dblw = (Bit32u)render.src.dblw, dblh = (Bit32u)render.src.dblh, srcw = (Bit32u)render.src.width, srch = (Bit32u)render.src.height;
]==])
    _dbp_edit(raw8-slow-loading dosbox_pure_libretro.cpp
[==[	DBP_BufferDrawing& buf = (DBP_BufferDrawing&)dbp_buffers[buffer_active];
]==]
[==[	DBP_Raw8_Make32((unsigned)buffer_active); // DBP_RAW8: the box below is XRGB8888
	DBP_BufferDrawing& buf = (DBP_BufferDrawing&)dbp_buffers[buffer_active];
]==])
    _dbp_edit(raw8-include dosbox_pure_libretro.cpp
[==[#include "dosbox_pure_run.h"
]==]
[==[#include "dosbox_pure_run.h"
#include "dbp_raw8.h" // DBP_RAW8 (dbp_patch.cmake)
]==])

    # Out of PSRAM (Quake with 16 MB of DOS RAM): realloc returns NULL and the
    # memset after it wrote to address 0 (store access fault, 2026-12-12).
    # Now the frame is skipped: GFX_StartUpdate returns false, as in boot.
    # Esc (or Backspace) in the start menu, the full-screen list of programs
    # DOSBox Pure shows before DOS runs, goes back to the app's list of
    # games. Upstream refreshes the menu there, a dead end on the badge.
    _dbp_edit(esc-to-list dosbox_pure_osd.h
[==[		else if (ok_type == IT_MAINMENU || (res == RES_CANCEL && list.back().type != IT_CLOSEOSD))
]==]
[==[		else if (res == RES_CANCEL && DBP_FullscreenOSD && listmode == IT_MAINMENU) // DBP: (dbp_patch.cmake)
		{
			void dbp_request_leave(void);
			dbp_request_leave();
		}
		else if (ok_type == IT_MAINMENU || (res == RES_CANCEL && list.back().type != IT_CLOSEOSD))
]==])
    _dbp_edit(no-oom-crash dosbox_pure_libretro.cpp
[==[		if (buf.cap < w * h * 4) buf.video = (Bit32u*)realloc(buf.video, (buf.cap = w * h * 4));
]==]
[==[		if (buf.cap < w * h * 4) { // DBP: no crash out of memory (dbp_patch.cmake)
			Bit32u* grown = (Bit32u*)realloc(buf.video, w * h * 4);
			if (!grown) return false;
			buf.video = grown; buf.cap = w * h * 4;
		}
]==])

    # 256 directory searches at once, not 2048: every mounted folder
    # (localDrive) holds a 512-byte path for each, 1 MB of PSRAM at 2048.
    # DOSBox before 0.73 had 256. A search past that reuses the oldest slot.
    _dbp_edit(opendirs include/dos_system.h
[==[#define MAX_OPENDIRS 2048
]==]
[==[#define MAX_OPENDIRS 256 // DBP: 2048 upstream; 1 MB of PSRAM per drive (dbp_patch.cmake)
]==])

    # The horizontal blank test of the VGA status read (port 3DAh, which
    # games poll in tight loops) in single precision: the P4's FPU has no
    # double, and newlib's fmod costs 4-7% of Keen's emulation thread. Time
    # in the frame is under ~20 ms: in a float that is ~1 ns off, against an
    # hblank of a few microseconds.
    _dbp_edit(p3da-float src/hardware/vga_misc.cpp
[==[		double timeInLine=fmod(timeInFrame,vga.draw.delay.htotal);
]==]
[==[		const float tf = (float)timeInFrame, ht = (float)vga.draw.delay.htotal; // DBP: float, not fmod (dbp_patch.cmake)
		const float timeInLine = tf - (float)(int)(tf / ht) * ht;
]==])

    _dbp_edit(no-chd include/config.h
[==[#define C_DBP_SUPPORT_CDROM_CHD_IMAGE
]==]
[==[//#define C_DBP_SUPPORT_CDROM_CHD_IMAGE // DBP: off on the badge (dbp_patch.cmake)
]==])

    # Not switched off: C_DBP_SUPPORT_MIDI_TSF, _MT32 and _SC55. midi.cpp
    # names Midi_tsf, Midi_mt32 and Midi_sc55 outside their #ifdefs
    # (DBP_MIDI_StartupError), so it does not compile without them. The
    # badge build leaves midi.cpp and nukedsc55.cpp out instead and links
    # dbp_stub_midi.cpp.
endfunction()

# ---------------------------------------------------------------------------
# Machinery
# ---------------------------------------------------------------------------

# Apply one edit to the copy of <file> held in a global property.
function(_dbp_edit name file find replace)
    string(MAKE_C_IDENTIFIER "${file}" key)
    get_property(edited GLOBAL PROPERTY _DBP_EDITED_FILES)
    if(NOT file IN_LIST edited)
        if(NOT EXISTS "${_DBP_SRC}/${file}")
            message(FATAL_ERROR "dbp_patch: edit '${name}': ${file} is not in ${_DBP_SRC}")
        endif()
        file(READ "${_DBP_SRC}/${file}" text)
        set_property(GLOBAL PROPERTY _DBP_TEXT_${key} "${text}")
        set_property(GLOBAL APPEND PROPERTY _DBP_EDITED_FILES "${file}")
    endif()
    get_property(text GLOBAL PROPERTY _DBP_TEXT_${key})
    string(FIND "${text}" "${find}" first)
    string(FIND "${text}" "${find}" last REVERSE)
    if(first EQUAL -1)
        message(FATAL_ERROR "dbp_patch: edit '${name}' in ${file}: the text to find is not there. Upstream changed: check the edit in ${DBP_PATCH_DIR}/dbp_patch.cmake.\nText:\n${find}")
    endif()
    if(NOT first EQUAL last)
        message(FATAL_ERROR "dbp_patch: edit '${name}' in ${file}: the text to find is there more than once. Make it longer.\nText:\n${find}")
    endif()
    string(REPLACE "${find}" "${replace}" text "${text}")
    set_property(GLOBAL PROPERTY _DBP_TEXT_${key} "${text}")
    get_property(count GLOBAL PROPERTY _DBP_EDIT_COUNT)
    math(EXPR count "${count} + 1")
    set_property(GLOBAL PROPERTY _DBP_EDIT_COUNT ${count})
endfunction()

# Write <path> only when its contents change, so make and ninja do not see a
# new file.
function(_dbp_write_if_changed path text)
    if(EXISTS "${path}")
        file(READ "${path}" old)
        if(old STREQUAL text)
            return()
        endif()
    endif()
    get_filename_component(dir "${path}" DIRECTORY)
    file(MAKE_DIRECTORY "${dir}")
    file(WRITE "${path}" "${text}")
endfunction()

function(dbp_prepare_tree src dst)
    # ESP-IDF reads each component's CMakeLists once in script mode only to
    # find its requirements: nothing to do then.
    if(CMAKE_BUILD_EARLY_EXPANSION)
        return()
    endif()
    get_filename_component(src "${src}" ABSOLUTE)
    get_filename_component(dst "${dst}" ABSOLUTE)
    if(NOT EXISTS "${src}/include/paging.h")
        message(FATAL_ERROR "dbp_patch: ${src} is not a DOSBox Pure tree (no include/paging.h). Run git submodule update --init?")
    endif()
    string(FIND "${dst}/" "${src}/" inside)
    if(inside EQUAL 0)
        message(FATAL_ERROR "dbp_patch: the output ${dst} must not be inside the upstream tree ${src}")
    endif()

    # The upstream files to copy.
    set(globs "")
    foreach(g IN LISTS DBP_PATCH_GLOBS)
        list(APPEND globs "${src}/${g}")
    endforeach()
    file(GLOB_RECURSE files RELATIVE "${src}" ${globs})
    list(FILTER files EXCLUDE REGEX "${DBP_PATCH_SKIP}")
    list(SORT files)
    list(LENGTH files nfiles)

    # The stamp: every file name and content hash, upstream and ours.
    set(patch_files "${DBP_PATCH_DIR}/dbp_patch.cmake")
    foreach(f IN LISTS DBP_PATCH_INJECT)
        list(APPEND patch_files "${DBP_PATCH_DIR}/${f}")
    endforeach()
    set(listing "")
    foreach(f IN LISTS files)
        file(SHA256 "${src}/${f}" h)
        string(APPEND listing "${f} ${h}\n")
    endforeach()
    foreach(f IN LISTS patch_files)
        file(SHA256 "${f}" h)
        get_filename_component(n "${f}" NAME)
        string(APPEND listing "patch/${n} ${h}\n")
    endforeach()
    string(SHA256 stamp "${listing}")

    # Run CMake again when upstream or the patch changes.
    if(NOT CMAKE_SCRIPT_MODE_FILE)
        set(deps ${patch_files})
        foreach(f IN LISTS files)
            list(APPEND deps "${src}/${f}")
        endforeach()
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${deps})
    endif()

    set(stamp_file "${dst}/.dbp_patch_stamp")
    if(EXISTS "${stamp_file}")
        file(READ "${stamp_file}" old_stamp)
        if(old_stamp STREQUAL stamp)
            message(STATUS "dbp_patch: ${dst} is up to date")
            return()
        endif()
        # Not up to date: remove the stamp first, so a run that stops half way
        # is done again.
        file(REMOVE "${stamp_file}")
    endif()

    # Edit in memory first: an edit that fails stops before anything is
    # written.
    set(_DBP_SRC "${src}")
    set_property(GLOBAL PROPERTY _DBP_EDITED_FILES "")
    set_property(GLOBAL PROPERTY _DBP_EDIT_COUNT 0)
    _dbp_edits()
    get_property(edited GLOBAL PROPERTY _DBP_EDITED_FILES)
    get_property(nedits GLOBAL PROPERTY _DBP_EDIT_COUNT)

    # Copy, then write the edited files.
    foreach(f IN LISTS files)
        if(NOT f IN_LIST edited)
            get_filename_component(dir "${dst}/${f}" DIRECTORY)
            file(MAKE_DIRECTORY "${dir}")
            file(COPY_FILE "${src}/${f}" "${dst}/${f}" ONLY_IF_DIFFERENT)
        endif()
    endforeach()
    foreach(f IN LISTS edited)
        string(MAKE_C_IDENTIFIER "${f}" key)
        get_property(text GLOBAL PROPERTY _DBP_TEXT_${key})
        _dbp_write_if_changed("${dst}/${f}" "${text}")
    endforeach()
    set(expected ${files})
    foreach(f IN LISTS DBP_PATCH_INJECT)
        file(COPY_FILE "${DBP_PATCH_DIR}/${f}" "${dst}/include/${f}" ONLY_IF_DIFFERENT)
        list(APPEND expected "include/${f}")
    endforeach()

    # Remove files that upstream no longer has, so they are not compiled.
    file(GLOB_RECURSE present RELATIVE "${dst}" "${dst}/*")
    foreach(f IN LISTS present)
        if(NOT f IN_LIST expected AND NOT f STREQUAL ".dbp_patch_stamp")
            file(REMOVE "${dst}/${f}")
        endif()
    endforeach()

    file(WRITE "${stamp_file}" "${stamp}")
    message(STATUS "dbp_patch: wrote ${dst} (${nfiles} files, ${nedits} edits)")
endfunction()

# Script mode: cmake -DSRC=... -DDST=... -P dbp_patch.cmake
if(CMAKE_SCRIPT_MODE_FILE STREQUAL CMAKE_CURRENT_LIST_FILE)
    if(NOT DEFINED SRC OR NOT DEFINED DST)
        message(FATAL_ERROR "usage: cmake -DSRC=<upstream_dir> -DDST=<out_dir> -P dbp_patch.cmake")
    endif()
    dbp_prepare_tree("${SRC}" "${DST}")
endif()
