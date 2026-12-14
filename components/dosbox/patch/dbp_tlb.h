// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A small TLB for DOSBox Pure, put in the patched tree's include/ folder by
// dbp_patch.cmake and included from include/paging.h.
//
// Upstream keeps five arrays of 1M entries (one per 4 KB linear page): 20 MB
// on a 32-bit target, too much for the badge's 32 MB of PSRAM. This file puts
// a hashed, tagged, direct-mapped cache of DBP_TLB_SLOTS slots in their place
// (64K slots: 1.5 MiB on RV32). paging.tlb.read[page] and friends become
// proxy objects, so the ~100 places in paging.cpp, memory.cpp and paging.h
// that index the arrays compile unchanged.
//
// The rules that keep upstream's behaviour:
// - A page that is not in its slot reads as a page in the init state, the
//   state PAGING_InitTLB gives every page: read and write 0, both handlers
//   the init page handler, phys_page 0. Any access to it goes to the init
//   handler, which walks the page tables (or firstmb) and links it again.
// - Only a write to phys_page takes a slot. PAGING_LinkPage,
//   PAGING_LinkPage_ReadOnly and PAGING_LinkPageNew all write phys_page first.
//   The page that held the slot drops back to the init state, as if
//   PAGING_UnlinkPages had been called on it. Its next access links it again,
//   from the page tables that hold now (a real CPU with a small TLB does the
//   same).
// - Any other write to a page that is not in its slot is dropped: the page
//   stays in the init state. These are the resets of PAGING_ClearTLB and
//   PAGING_UnlinkPages (already true), and PAGING_SwitchCPL going over its
//   link lists, which may still name evicted pages. Dropping those is right:
//   the init handler links the page again with the CPL that holds then.
// - A page that is in its slot behaves exactly like the full TLB, including
//   the phys_page value that upstream keeps after an unlink.
//
// The first DBP_TLB_LOW_PAGES pages (16 MB of linear addresses) skip all of
// that: each has a slot of its own in dbp_tlb_low, always present, indexed
// directly, as upstream's arrays. Real mode (all of it below 0x110000) and
// the low part of DOS extenders' flat memory never touch the hashed slots.
// A NULL handler there stands for the init handler, so that a flush is a
// memset. On the badge the hashed lookup was ~20% of the emulation thread
// (build 4 profile, Wolf3D).
//
// A second window of DBP_TLB_HIGH_PAGES direct slots (dbp_tlb_high) starts at
// the first page above the low window that takes a slot, rounded down to the
// window size, and stays there. DPMI hosts put their flat memory in one block
// high up: CWSDPMI (Quake) uses 15 MB at linear 256 MB, where the hashed
// lookup was ~29% of the emulation thread (badge profile, 2026-12-14). Pages
// outside both windows use the hashed slots as before.

#ifndef DBP_TLB_H
#define DBP_TLB_H

#include <string.h>

// Number of slots: a power of two. The host test builds with 256 to force
// evictions all the time.
#ifndef DBP_TLB_SLOTS
#define DBP_TLB_SLOTS 65536
#endif

// Pages below this have direct slots (dbp_tlb_low). 0 turns them off (the
// host test does, to keep the hashed slots under test).
#ifndef DBP_TLB_LOW_PAGES
#define DBP_TLB_LOW_PAGES 4096
#endif

// Direct slots of the high window. 0 turns it off (the host test does, to
// keep the hashed slots under test). A power of two.
#ifndef DBP_TLB_HIGH_PAGES
#define DBP_TLB_HIGH_PAGES 4096
#endif

// Lets the build put the slots in a given section, for example PSRAM.
#ifndef DBP_TLB_STORAGE_ATTR
#define DBP_TLB_STORAGE_ATTR
#endif

static_assert((DBP_TLB_SLOTS & (DBP_TLB_SLOTS - 1)) == 0, "DBP_TLB_SLOTS must be a power of two");
static_assert(DBP_TLB_SLOTS >= 64 && DBP_TLB_SLOTS <= 1024 * 1024, "DBP_TLB_SLOTS must be 64 .. 1M");
static_assert((DBP_TLB_HIGH_PAGES & (DBP_TLB_HIGH_PAGES - 1)) == 0, "DBP_TLB_HIGH_PAGES must be a power of two");

class PageHandler;

// One slot. tag and read first: the hot read path loads only these two, in
// the same cache line (an 8-byte pair at a 24-byte stride never spans two).
// One array of slots, not one array per field: on RV32 the per-field arrays
// need one more address add per access and a second cache line.
struct DBP_TLBSlot {
    Bit32u tag; // linear page held here, DBP_TLB_NOPAGE when empty
    HostPt read;
    HostPt write;
    PageHandler *readhandler;
    PageHandler *writehandler;
    Bit32u phys_page;
};

enum : Bit32u { DBP_TLB_NOPAGE = 0xFFFFFFFFu };

extern DBP_TLBSlot dbp_tlb_slots[DBP_TLB_SLOTS];
extern DBP_TLBSlot dbp_tlb_low[DBP_TLB_LOW_PAGES ? DBP_TLB_LOW_PAGES : 1];
// The direct slots' read and write pointers, the fields used on every guest
// memory access, are kept apart from dbp_tlb_low (whose read and write stay
// unused): 4 bytes a page, so that the build can keep them in internal RAM
// (16 KB each for 16 MB; the badge build profile had 19% of the emulation
// thread on the load of a direct slot in PSRAM). Defined in
// port/dbp_tlb_hot.cpp, which needs none of the core's headers.
extern HostPt dbp_tlb_low_read[DBP_TLB_LOW_PAGES ? DBP_TLB_LOW_PAGES : 1];
extern HostPt dbp_tlb_low_write[DBP_TLB_LOW_PAGES ? DBP_TLB_LOW_PAGES : 1];
// The high window: its first page (DBP_TLB_HIGH_NONE until a page takes it),
// its slots, and their read and write pointers apart, as for the low window.
// Pages run to 0xFFFFF: page - DBP_TLB_HIGH_NONE wraps to far above any
// window size, so the window test needs no extra check while there is none.
enum : Bit32u { DBP_TLB_HIGH_NONE = 0x40000000u };
extern Bitu dbp_tlb_high_base;
extern DBP_TLBSlot dbp_tlb_high[DBP_TLB_HIGH_PAGES ? DBP_TLB_HIGH_PAGES : 1];
extern HostPt dbp_tlb_high_read[DBP_TLB_HIGH_PAGES ? DBP_TLB_HIGH_PAGES : 1];
extern HostPt dbp_tlb_high_write[DBP_TLB_HIGH_PAGES ? DBP_TLB_HIGH_PAGES : 1];
// Upstream's init_page_handler (paging.cpp), made global by the patch: it is
// the handler of every page that is not in the TLB.
extern PageHandler *dbp_tlb_init_handler;
// Diagnostics: how often a slot was taken, and how often that pushed out
// another page.
extern Bit32u dbp_tlb_claims, dbp_tlb_evictions;

// Slot of a page. x ^ (x >> 4) is a bijection on any number of bits, so two
// pages that differ only in their low log2(DBP_TLB_SLOTS) bits never share a
// slot: with 64K slots, two pages in the same aligned 256 MB never collide.
// The shift also folds the higher page bits into the index: the S3 LFB at
// 0xC0000000 shares slots with pages near 0x0CCCC000 (205 MB), not with low
// memory. Three instructions: shift, xor, mask.
static INLINE DBP_TLBSlot &DBP_TLB_Slot(Bitu page) {
    return dbp_tlb_slots[(page ^ (page >> 4)) & (DBP_TLB_SLOTS - 1)];
}

// Every page back to the init state (PAGING_InitTLB, load of a save state).
// Only the tags matter: a slot's other fields are set when it is taken.
// The direct slots: all fields to the init state (NULL handlers stand for
// the init handler).
static inline void DBP_TLB_Flush(void) {
    for (Bitu i = 0; i < DBP_TLB_SLOTS; i++) dbp_tlb_slots[i].tag = DBP_TLB_NOPAGE;
    if (DBP_TLB_LOW_PAGES) {
        memset(dbp_tlb_low, 0, sizeof(dbp_tlb_low));
        memset(dbp_tlb_low_read, 0, sizeof(dbp_tlb_low_read));
        memset(dbp_tlb_low_write, 0, sizeof(dbp_tlb_low_write));
    }
    if (DBP_TLB_HIGH_PAGES) {
        // The window stays where it is: no hashed slot holds one of its pages.
        memset(dbp_tlb_high, 0, sizeof(dbp_tlb_high));
        memset(dbp_tlb_high_read, 0, sizeof(dbp_tlb_high_read));
        memset(dbp_tlb_high_write, 0, sizeof(dbp_tlb_high_write));
    }
}

// Give the slot to a page, in the init state.
static inline void DBP_TLB_Claim(DBP_TLBSlot &s, Bitu page) {
    dbp_tlb_claims++;
    if (s.tag != DBP_TLB_NOPAGE) dbp_tlb_evictions++;
    s.tag = (Bit32u)page;
    s.read = s.write = 0;
    s.readhandler = s.writehandler = dbp_tlb_init_handler;
    s.phys_page = 0;
}

template <typename T> struct DBP_TLBDefault {
    static INLINE T get(void) { return T(0); }
    static INLINE T low(T v) { return v; }
};
template <> struct DBP_TLBDefault<PageHandler *> {
    static INLINE PageHandler *get(void) { return dbp_tlb_init_handler; }
    // A direct slot's NULL handler is the init handler.
    static INLINE PageHandler *low(PageHandler *v) { return v ? v : dbp_tlb_init_handler; }
};

// The field of a direct slot: read and write from their own arrays.
template <typename T, T DBP_TLBSlot::*M> struct DBP_TLBLow {
    static INLINE T &at(Bitu page) { return dbp_tlb_low[page].*M; }
};
template <> struct DBP_TLBLow<HostPt, &DBP_TLBSlot::read> {
    static INLINE HostPt &at(Bitu page) { return dbp_tlb_low_read[page]; }
};
template <> struct DBP_TLBLow<HostPt, &DBP_TLBSlot::write> {
    static INLINE HostPt &at(Bitu page) { return dbp_tlb_low_write[page]; }
};

// The same for a slot of the high window (index from its first page).
template <typename T, T DBP_TLBSlot::*M> struct DBP_TLBHigh {
    static INLINE T &at(Bitu i) { return dbp_tlb_high[i].*M; }
};
template <> struct DBP_TLBHigh<HostPt, &DBP_TLBSlot::read> {
    static INLINE HostPt &at(Bitu i) { return dbp_tlb_high_read[i]; }
};
template <> struct DBP_TLBHigh<HostPt, &DBP_TLBSlot::write> {
    static INLINE HostPt &at(Bitu i) { return dbp_tlb_high_write[i]; }
};

// What paging.tlb.<field>[page] gives: reads and writes one field of the
// page's slot. CLAIM is true only for phys_page (see the rules above).
template <typename T, T DBP_TLBSlot::*M, bool CLAIM> struct DBP_TLBRef {
    Bitu page;

    INLINE operator T() const {
        if (GCC_LIKELY(page < (Bitu)DBP_TLB_LOW_PAGES)) return DBP_TLBDefault<T>::low(DBP_TLBLow<T, M>::at(page));
        if (DBP_TLB_HIGH_PAGES) {
            const Bitu i = page - dbp_tlb_high_base;
            if (GCC_LIKELY(i < (Bitu)DBP_TLB_HIGH_PAGES)) return DBP_TLBDefault<T>::low(DBP_TLBHigh<T, M>::at(i));
        }
        const DBP_TLBSlot &s = DBP_TLB_Slot(page);
        return (s.tag == (Bit32u)page) ? s.*M : DBP_TLBDefault<T>::get();
    }
    INLINE const DBP_TLBRef &operator=(T v) const {
        if (GCC_LIKELY(page < (Bitu)DBP_TLB_LOW_PAGES)) {
            DBP_TLBLow<T, M>::at(page) = v;
            return *this;
        }
        if (DBP_TLB_HIGH_PAGES) {
            if (CLAIM && dbp_tlb_high_base == DBP_TLB_HIGH_NONE) {
                // The first page above the low window to take a slot places the window.
                dbp_tlb_high_base = page & ~(Bitu)(DBP_TLB_HIGH_PAGES - 1);
            }
            const Bitu i = page - dbp_tlb_high_base;
            if (GCC_LIKELY(i < (Bitu)DBP_TLB_HIGH_PAGES)) {
                DBP_TLBHigh<T, M>::at(i) = v;
                return *this;
            }
        }
        DBP_TLBSlot &s = DBP_TLB_Slot(page);
        if (GCC_LIKELY(s.tag == (Bit32u)page)) {
            s.*M = v;
        } else if (CLAIM) {
            DBP_TLB_Claim(s, page);
            s.*M = v;
        }
        return *this;
    }
    INLINE const DBP_TLBRef &operator|=(T v) const { return *this = static_cast<T>(static_cast<T>(*this) | v); }
    // paging.tlb.readhandler[page]->readb(addr) in memory.cpp
    INLINE T operator->() const { return static_cast<T>(*this); }
};

template <typename T, T DBP_TLBSlot::*M, bool CLAIM> struct DBP_TLBArray {
    INLINE DBP_TLBRef<T, M, CLAIM> operator[](Bitu page) const {
        DBP_TLBRef<T, M, CLAIM> r = {page};
        return r;
    }
};

// Takes the place of upstream's struct of five arrays in PagingBlock. Each
// member is an empty object: the data is in dbp_tlb_slots.
struct DBP_TLB {
    DBP_TLBArray<HostPt, &DBP_TLBSlot::read, false> read;
    DBP_TLBArray<HostPt, &DBP_TLBSlot::write, false> write;
    DBP_TLBArray<PageHandler *, &DBP_TLBSlot::readhandler, false> readhandler;
    DBP_TLBArray<PageHandler *, &DBP_TLBSlot::writehandler, false> writehandler;
    DBP_TLBArray<Bit32u, &DBP_TLBSlot::phys_page, true> phys_page;
};

// Put once in paging.cpp by the patch.
#define DBP_TLB_DEFINE_STORAGE                                                                                         \
    alignas(64) DBP_TLBSlot DBP_TLB_STORAGE_ATTR dbp_tlb_slots[DBP_TLB_SLOTS];                                       \
    alignas(64) DBP_TLBSlot DBP_TLB_STORAGE_ATTR dbp_tlb_low[DBP_TLB_LOW_PAGES ? DBP_TLB_LOW_PAGES : 1];            \
    Bitu dbp_tlb_high_base = DBP_TLB_HIGH_NONE;                                                                       \
    alignas(64) DBP_TLBSlot DBP_TLB_STORAGE_ATTR dbp_tlb_high[DBP_TLB_HIGH_PAGES ? DBP_TLB_HIGH_PAGES : 1];         \
    alignas(64) HostPt DBP_TLB_STORAGE_ATTR dbp_tlb_high_read[DBP_TLB_HIGH_PAGES ? DBP_TLB_HIGH_PAGES : 1];        \
    alignas(64) HostPt DBP_TLB_STORAGE_ATTR dbp_tlb_high_write[DBP_TLB_HIGH_PAGES ? DBP_TLB_HIGH_PAGES : 1];       \
    Bit32u dbp_tlb_claims, dbp_tlb_evictions;

#endif
