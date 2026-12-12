// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The read and write pointers of the TLB's direct slots (patch/dbp_tlb.h,
// dbp_tlb_low_read and dbp_tlb_low_write). They are here, not in paging.cpp
// with the other slots, because linker.lf keeps this file's static data in
// internal RAM, while paging.cpp's goes to PSRAM. One of them is loaded for
// every guest memory access below 16 MB.
//
// No core headers: HostPt is Bit8u *, and Bit8u is uint8_t (config.h, mem.h).
// DBP_TLB_LOW_PAGES must match dbp_tlb.h's (the host test sets it for both).

#include <stdint.h>

#ifndef DBP_TLB_LOW_PAGES
#define DBP_TLB_LOW_PAGES 4096
#endif

alignas(64) uint8_t* dbp_tlb_low_read[DBP_TLB_LOW_PAGES ? DBP_TLB_LOW_PAGES : 1];
alignas(64) uint8_t* dbp_tlb_low_write[DBP_TLB_LOW_PAGES ? DBP_TLB_LOW_PAGES : 1];
