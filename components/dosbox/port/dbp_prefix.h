// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Included before every file of the DOSBox Pure core (-include, see
// components/dosbox/CMakeLists.txt): the place for declarations the core
// expects of a Unix-like libc that picolibc on ESP-IDF lacks. Keep it small:
// every core file sees each line here.
//
// Empty for now. picolibc declares all the core uses; the two functions it
// declares but does not have, ftime() and nanosleep(), are in dbp_stubs.cpp.
#pragma once
