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
# T386_ONLY=1: a build without DOSBox Pure, for measuring the second engine
# while both together are over the app size limit
if(T386_ONLY)
    set(EXCLUDE_COMPONENTS dosbox)
endif()
project(application)
