# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: CC0-1.0
#
# The app's side of the tiny386 plugin (components/t386): the plugin area in
# PSRAM, and t386_tanmatsu_run(), which loads t386.plg from the SD card into
# it and runs it.

set(T386_PLUGIN_AREA_KB 1536 CACHE STRING "Size of the PSRAM area that holds the tiny386 plugin")

idf_component_register(
    SRCS t386_loader.c
    INCLUDE_DIRS include
    PRIV_INCLUDE_DIRS ../t386/plugin
    PRIV_REQUIRES esp_app_format esp_hw_support esp_mm heap)

target_compile_definitions(${COMPONENT_LIB} PRIVATE T386_PLUGIN_AREA_KB=${T386_PLUGIN_AREA_KB})
