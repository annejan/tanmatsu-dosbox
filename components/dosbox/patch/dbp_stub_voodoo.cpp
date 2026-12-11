// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// What the core needs from src/hardware/voodoo.cpp when the patch switches
// C_DBP_ENABLE_VOODOO off (see dbp_patch.cmake): with it off voodoo.cpp
// compiles to nothing, but dosbox_pure_libretro.cpp, pic.cpp and
// dbp_serialize.cpp still call into it. There is no 3dfx card, so: never
// active, never showing a picture.
//
// Build this file together with the patched tree (it needs its include/).

#include "dosbox.h"

#ifndef C_DBP_ENABLE_VOODOO

#include "dbp_serialize.h"
#include "pic.h"

Bit8u voodoo_ogl_scale = 1;
bool voodoo_is_active() { return false; }
bool voodoo_ogl_is_showing() { return false; }
bool voodoo_ogl_have_new_image() { return false; }
bool voodoo_ogl_display() { return false; }
bool voodoo_ogl_mainthread() { return false; }
void voodoo_ogl_cleanup() {}
void voodoo_ogl_resetcontext() {}
void voodoo_ogl_initfailed() {}

// pic.cpp's list of event handlers that a save state may name. Upstream has
// two; two that are never scheduled keep the numbering of the lists after
// this one the same.
static void Voodoo_VerticalTimer(Bitu) {}
static void Voodoo_CheckScreenUpdate(Bitu) {}
DBP_SERIALIZE_SET_POINTER_LIST(PIC_EventHandler, Voodoo, Voodoo_VerticalTimer, Voodoo_CheckScreenUpdate);

// Same bytes as upstream's DBPSerialize_Voodoo writes with no card (type
// 0xFF, then the 32-bit LFB address), so the state layout stays the same.
void DBPSerialize_Voodoo(DBPArchive &ar) {
    Bit8u vtype = (Bit8u)-1;
    Bit32u current_lfb = 0;
    ar.Serialize(vtype).Serialize(current_lfb);
}

#endif
