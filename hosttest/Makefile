# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: CC0-1.0
#
# Host test of the patched DOSBox Pure tree (the harness is harness.cpp).
# Builds the core five times on a PC, each linked with harness.cpp:
#   upstream  - the submodule as it is (full TLB of 1M entries, all files)
#   tlb65536  - the patched tree, 64K TLB slots (what the badge uses)
#   tlb256    - the patched tree, 256 slots, so pages push each other out
#   tlb64     - the patched tree, 64 slots (the smallest), even more so
#   raw8      - as tlb65536, with the 8-bit picture path on (dbp_raw8.h):
#               the harness turns its frames back into XRGB8888 to hash them
# and runs the games in run_tests.sh with each: the frame hashes must match.
# The patched builds use the badge's source list: without midi.cpp,
# nukedsc55.cpp and voodoo.cpp, with the stubs from components/dosbox/patch/.
#
#   make -j16                 build all five
#   make test KEEN4=... WOLF3D=... DOOM=... QUAKE=...   build and compare
#
# Nothing is written to the source tree: all output goes to $(OUT).

UPSTREAM ?= $(abspath ../components/dosbox/dosbox-pure)
PATCH    ?= $(abspath ../components/dosbox/patch/dbp_patch.cmake)
OUT      ?= $(or $(TMPDIR),/tmp)/dbp-hosttest
CMAKE    ?= cmake

BUILDS := upstream tlb65536 tlb256 tlb64 raw8

PATCHDIR := $(dir $(PATCH))
BADGE := EXCLUDE="src/gui/midi.cpp src/hardware/nukedsc55.cpp src/hardware/voodoo.cpp" \
	EXTRA="$(PATCHDIR)dbp_stub_midi.cpp $(PATCHDIR)dbp_stub_voodoo.cpp $(PATCHDIR)../port/dbp_raw8.cpp $(PATCHDIR)../port/dbp_tlb_hot.cpp"

.PHONY: all tree $(BUILDS) test menutest volumetest clean

all: $(BUILDS)

# dbp_patch.cmake does nothing when the tree is up to date.
tree:
	$(CMAKE) -DSRC=$(UPSTREAM) -DDST=$(OUT)/tree -P $(PATCH)

upstream:
	$(MAKE) -f core.mk TREE=$(UPSTREAM) BUILD=$(OUT)/upstream DEFS=

# tlb65536 has the badge's direct slots for the low 16 MB; tlb256 has none,
# so every page goes through the hashed slots; tlb64 has them for real mode
# only (DBP_TLB_LOW_PAGES, dbp_tlb.h).
tlb65536: tree
	$(MAKE) -f core.mk TREE=$(OUT)/tree BUILD=$(OUT)/$@ DEFS=-DDBP_TLB_SLOTS=65536 $(BADGE)

tlb256: tree
	$(MAKE) -f core.mk TREE=$(OUT)/tree BUILD=$(OUT)/$@ DEFS="-DDBP_TLB_SLOTS=256 -DDBP_TLB_LOW_PAGES=0 -DDBP_TLB_HIGH_PAGES=0" $(BADGE)

tlb64: tree
	$(MAKE) -f core.mk TREE=$(OUT)/tree BUILD=$(OUT)/$@ DEFS="-DDBP_TLB_SLOTS=64 -DDBP_TLB_LOW_PAGES=0x110 -DDBP_TLB_HIGH_PAGES=0" $(BADGE)

raw8: tree
	$(MAKE) -f core.mk TREE=$(OUT)/tree BUILD=$(OUT)/$@ DEFS="-DDBP_TLB_SLOTS=65536 -DHARNESS_RAW8" $(BADGE)

test: all
	OUT=$(OUT) ./run_tests.sh

# The app's menu on the PC (menutest.c): the list of games and the menu in a
# game, every page by the badge's keys, by a gamepad and by a mouse. The
# pictures go to $(OUT)/menu/shots. The BSP's input header and hid-host come
# from managed_components, which a badge build fetches ("make build" once).
KIT     := $(abspath ../port-kit/components)
MENU    := $(KIT)/tpk_menu
MC      := $(abspath ../managed_components)
DOSMENU := $(abspath ../components/dosmenu)
MENU_FLAGS := -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined \
	-DTPK_MENU_COUNT_PIXELS -DTPK_MENU_CHECK_DRAW \
	-I $(MENU)/test/stubs -I $(MC)/badgeteam__badge-bsp -I $(MC)/badgeteam__hid-host/include \
	-I $(KIT)/tpk_badge_hid/include -I $(MENU)/include -I $(MENU)/src -I $(MENU)/test -I $(DOSMENU)/include
MENU_SRCS := menutest.c $(DOSMENU)/gamemenu.c $(DOSMENU)/gamelist.c \
	$(MENU)/src/tpk_menu.c $(MENU)/src/tpk_menu_draw.c $(MENU)/src/tpk_menu_font.c

menutest:
	mkdir -p $(OUT)/menu/shots
	$(CC) $(MENU_FLAGS) -o $(OUT)/menu/menutest $(MENU_SRCS)
	$(OUT)/menu/menutest $(OUT)/menu $(OUT)/menu/shots

# The volume at the start (volumetest.c): the launcher's, or the one that the
# player set in the app. The linker drops the rest of pages.c.
VOLUME_FLAGS := -O1 -g -D_GNU_SOURCE -Wall -Wextra -Werror -ffunction-sections -fdata-sections \
	-Wl,--gc-sections '-Dheap_caps_aligned_calloc(align,n,size,caps)=aligned_alloc(align,(n)*(size))' -I stubs -I $(KIT)/tpk_audio/test/stubs -I $(KIT)/../test/stubs -I $(DOSMENU)/include \
	-I $(KIT)/tpk_audio/include -I $(KIT)/tpk_display/include -I $(KIT)/tpk_crashlog/include -I $(MENU)/include \
	-I $(MC)/badgeteam__badge-bsp

volumetest:
	mkdir -p $(OUT)/menu
	$(CC) $(VOLUME_FLAGS) -o $(OUT)/menu/volumetest volumetest.c $(DOSMENU)/pages.c $(KIT)/tpk_audio/src/tpk_audio_launcher.c
	$(OUT)/menu/volumetest

clean:
	rm -rf $(OUT)
