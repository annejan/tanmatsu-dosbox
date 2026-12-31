# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: CC0-1.0
#
# The tiny386 tree that gets built: the tiny386/ submodule (unchanged),
# copied into the build folder with tab5-pc's patches applied
# (tab5-pc/vendor/patches, as its tools/fetch_vendor.sh does) and then this
# port's own (patches/), and the OPL tables (fmopl.inc) generated as
# upstream's "make prepare" does.
function(t386_prepare_tree upstream patches tree)
    set(stamp ${tree}/.t386_prepared)
    file(GLOB patch_files ${patches}/*.patch)
    list(SORT patch_files)
    # This port's own patches come after them.
    file(GLOB own_patches ${CMAKE_CURRENT_LIST_DIR}/patches/*.patch)
    list(SORT own_patches)
    list(APPEND patch_files ${own_patches})
    # The stamp: the patches' names and, for this port's own, what is in them
    set(state "${patch_files}")
    foreach(p ${own_patches})
        file(SHA256 ${p} sum)
        string(APPEND state " ${sum}")
    endforeach()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${own_patches})
    string(SHA256 now "${state}")
    if(EXISTS ${stamp})
        file(READ ${stamp} old)
        if(old STREQUAL now)
            return()
        endif()
    endif()
    file(REMOVE_RECURSE ${tree})
    file(MAKE_DIRECTORY ${tree})
    file(GLOB top LIST_DIRECTORIES false ${upstream}/*.c ${upstream}/*.h ${upstream}/*.def ${upstream}/*.inc)
    file(COPY ${top} DESTINATION ${tree})
    file(COPY ${upstream}/fast ${upstream}/seabios DESTINATION ${tree})
    foreach(p ${patch_files})
        # (patch, not git apply: the build folder is inside this repository,
        # and git apply would take the paths as the repository's)
        execute_process(COMMAND patch -p1 -s -N -i ${p}
            WORKING_DIRECTORY ${tree} RESULT_VARIABLE r OUTPUT_VARIABLE e ERROR_VARIABLE e)
        if(NOT r EQUAL 0)
            message(FATAL_ERROR "t386: ${p} does not apply: ${e}")
        endif()
    endforeach()
    find_program(HOSTCC NAMES cc gcc clang REQUIRED)
    execute_process(COMMAND ${HOSTCC} -DGENTABLE ${tree}/fmopl.c -o ${tree}/fmoplgen -lm
        RESULT_VARIABLE r ERROR_VARIABLE e)
    if(NOT r EQUAL 0)
        message(FATAL_ERROR "t386: fmoplgen does not build: ${e}")
    endif()
    execute_process(COMMAND ${tree}/fmoplgen OUTPUT_FILE ${tree}/fmopl.inc RESULT_VARIABLE r)
    if(NOT r EQUAL 0)
        message(FATAL_ERROR "t386: fmoplgen failed")
    endif()
    file(REMOVE ${tree}/fmoplgen)
    file(WRITE ${stamp} "${now}")
endfunction()
