# SPDX-FileCopyrightText: 2024 Nicolai Electronics
# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: CC0-1.0
cmake_minimum_required(VERSION 3.22)
# The port kit's components, from the submodule at port-kit/.
set(EXTRA_COMPONENT_DIRS ${CMAKE_CURRENT_LIST_DIR}/port-kit/components)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# make build RELEASE=1: leave out the debugging aids (see the Makefile)
if(DOSBOX_RELEASE)
    idf_build_set_property(COMPILE_DEFINITIONS "DOSBOX_RELEASE" APPEND)
endif()
# T386_ONLY=1 (cmake -DT386_ONLY=1, not passed by the Makefile): a build
# without DOSBox Pure, only the tiny386 plugin and its loader.
if(T386_ONLY)
    set(EXCLUDE_COMPONENTS dosbox)
endif()
# A release build has no way to start tiny386 yet (main.c starts it from
# autorun.txt, a debugging aid): no plugin, nothing kept for it.
if(DOSBOX_RELEASE)
    list(APPEND EXCLUDE_COMPONENTS t386)
endif()
project(application)

# The tiny386 plugin (components/t386): linked after the app, against its
# symbols, to build/<device>/plugins/t386.plg. The app keeps what the
# plugin uses (plugin_externs.rsp), so the app is linked after the plugin's
# library is compiled.
get_property(t386_lib GLOBAL PROPERTY T386_PLUGIN_LIB)
if(t386_lib)
    idf_build_get_property(exe EXECUTABLE)
    idf_build_get_property(python PYTHON)
    get_property(externs GLOBAL PROPERTY T386_PLUGIN_EXTERNS)
    get_property(plugin_dir GLOBAL PROPERTY T386_PLUGIN_DIR)
    add_dependencies(${exe} t386_plugin_externs)
    set_property(TARGET ${exe} APPEND PROPERTY LINK_DEPENDS ${externs})
    target_link_options(${exe} PRIVATE "-Wl,@${externs}")
    get_filename_component(tool_dir ${CMAKE_C_COMPILER} DIRECTORY)
    set(out ${CMAKE_BINARY_DIR}/plugins/t386.plg)
    add_custom_command(OUTPUT ${out}
        COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/plugins
        COMMAND ${python} ${plugin_dir}/link_plugin.py --name t386 --app $<TARGET_FILE:${exe}>
            --lib $<TARGET_FILE:${t386_lib}> --lds ${plugin_dir}/plugin.ld --out ${out}
            --cc ${CMAKE_C_COMPILER} --nm ${tool_dir}/riscv32-esp-elf-nm
            --objcopy ${tool_dir}/riscv32-esp-elf-objcopy
        DEPENDS ${exe} ${t386_lib} ${plugin_dir}/link_plugin.py ${plugin_dir}/plugin.ld
        COMMENT "Linking the tiny386 plugin"
        VERBATIM)
    add_custom_target(t386_plugin ALL DEPENDS ${out})
endif()
