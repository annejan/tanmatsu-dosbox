# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: CC0-1.0
#
# One native build of DOSBox Pure plus the harness: called by Makefile with
# TREE (source tree), BUILD (output folder), DEFS (extra defines), EXCLUDE
# (upstream files to leave out, relative to TREE) and EXTRA (more sources,
# for example the stubs of components/dosbox/patch/).
# Flags as upstream's Makefile for a static Linux build without dynarec.

CXX ?= g++
CC  ?= gcc

SRCS := $(wildcard $(TREE)/*.cpp $(TREE)/src/*.cpp $(TREE)/src/*/*.cpp $(TREE)/src/*/*/*.cpp)
SRCS := $(filter-out $(addprefix $(TREE)/,$(EXCLUDE)),$(SRCS))
OBJS := $(patsubst $(TREE)/%.cpp,$(BUILD)/obj/%.o,$(SRCS))
OBJS += $(patsubst %.cpp,$(BUILD)/extra/%.o,$(notdir $(EXTRA)))
vpath %.cpp $(sort $(dir $(EXTRA)))
HARNESS_OBJS := $(BUILD)/harness.o $(BUILD)/harness_time.o

COREFLAGS := -O2 -std=gnu++11 -fomit-frame-pointer -fexceptions -DNDEBUG \
	-Wno-address-of-packed-member -Wno-format -Wno-switch -Wno-psabi \
	-DSTATIC_LINKING -D__LIBRETRO__ -DDISABLE_DYNAREC=1 -D_FILE_OFFSET_BITS=64 \
	-ffunction-sections -pthread -I$(TREE)/include $(DEFS) -MMD -MP

$(BUILD)/harness: $(OBJS) $(HARNESS_OBJS)
	$(CXX) -O2 -pthread -Wl,--gc-sections -o $@ $^ -lpthread

$(BUILD)/obj/%.o: $(TREE)/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(COREFLAGS) -c $< -o $@

$(BUILD)/extra/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(COREFLAGS) -Wall -c $< -o $@

$(BUILD)/harness.o: harness.cpp
	@mkdir -p $(dir $@)
	$(CXX) -O2 -std=gnu++17 -Wall -I$(TREE)/libretro-common/include $(DEFS) -MMD -MP -c $< -o $@

$(BUILD)/harness_time.o: harness_time.c
	@mkdir -p $(dir $@)
	$(CC) -O2 -std=gnu11 -Wall -MMD -MP -c $< -o $@

-include $(OBJS:.o=.d) $(HARNESS_OBJS:.o=.d)
