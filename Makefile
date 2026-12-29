# SPDX-FileCopyrightText: 2024 Nicolai Electronics
# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: CC0-1.0

# Device parameters
DEVICE ?= tanmatsu

# Application metadata (see metadata/metadata.json)
APP_SLUG ?= com.annejan.dosbox
APP_TITLE ?= DOSBox
APP_REVISION ?= 4
APP_DIR ?= /int/apps/$(APP_SLUG)

# Build parameters
# RELEASE=1: no log, stall detector, unattended runs, profiler or screenshots
# (sdkconfigs/release and DOSBOX_RELEASE in the code), in a build folder of
# its own.
RELEASE ?= 0
ifeq ($(RELEASE), 1)
VARIANT := -release
VARIANT_SDKCONFIG := ;sdkconfigs/release
endif
# TEST=1: a build that plays a script by itself, for a test with nobody at
# the badge (components/dosmenu/testplay.c). It has its own name in AppFS,
# its own folder on the card (/sd/dosbox-test) and a silent speaker, so it
# stands next to the app and touches nothing of the player's.
TEST ?= 0
ifeq ($(TEST), 1)
VARIANT := $(VARIANT)-test
APP_SLUG := test.dosbox
APP_TITLE := DOSBox TEST
endif
IDF_VERSION ?= v6.0.2
BUILD ?= build/$(DEVICE)$(VARIANT)
FAT ?= 0
SDKCONFIG_DEFAULTS ?= sdkconfigs/general;sdkconfigs/$(DEVICE)$(VARIANT_SDKCONFIG)
SDKCONFIG ?= sdkconfig_$(DEVICE)$(VARIANT)

# SDK
IDF_PATH ?= $(shell if [ -f .IDF_PATH ]; then cat .IDF_PATH; elif [ -d "`pwd`/esp-idf" ]; then echo "`pwd`/esp-idf"; else echo '$(HOME)/.espressif/$(IDF_VERSION)/esp-idf'; fi)
IDF_TOOLS_PATH ?= $(shell if [ -f .IDF_TOOLS_PATH ]; then cat .IDF_TOOLS_PATH; elif [ -d "`pwd`/esp-idf-tools" ]; then echo "`pwd`/esp-idf-tools"; else echo '$(HOME)/.espressif/tools'; fi)
IDF_SOURCE ?= $(shell if [ -f .IDF_PATH ] || [ -d "`pwd`/esp-idf" ]; then echo '$(IDF_PATH)/export.sh'; else echo '$(HOME)/.espressif/tools/activate_idf_$(IDF_VERSION).sh'; fi)
IDF_EXPORT_QUIET ?= 1
IDF_GITHUB_ASSETS ?= dl.espressif.com/github_assets
IDF_INSTALL_PATH ?= $(shell echo `pwd`/esp-idf)
IDF_INSTALL_TOOLS_PATH ?= $(shell echo `pwd`/esp-idf-tools)

MAKEFLAGS += --silent
SHELL := /usr/bin/env bash


####

# Set IDF_TARGET based on device name

# Only the Tanmatsu: badge.team will not make a Konsool until the ESP32-P4X
# is stable.
ifeq ($(DEVICE), tanmatsu)
IDF_TARGET ?= esp32p4
else
$(error "DOSBox runs on the Tanmatsu: DEVICE=tanmatsu")
endif

IDF_PARAMS := -B $(BUILD) -DDEVICE=$(DEVICE) -DSDKCONFIG_DEFAULTS="$(SDKCONFIG_DEFAULTS)" -DSDKCONFIG=$(SDKCONFIG) -DIDF_TARGET=$(IDF_TARGET) -DFAT=$(FAT) -DDOSBOX_RELEASE=$(RELEASE) -DDOSBOX_TEST=$(TEST)

#####

export IDF_TOOLS_PATH
export IDF_GITHUB_ASSETS

# General targets

.PHONY: all
all: build

# Badgelink
.PHONY: badgelink
badgelink:
	rm -rf badgelink
	git clone https://github.com/badgeteam/esp32-component-badgelink.git badgelink
	cd badgelink/tools; ./install.sh

.PHONY: install
install: build install-metadata
	cd badgelink/tools; ./badgelink.sh appfs upload $(APP_SLUG) "$(APP_TITLE)" $(APP_REVISION) ../../$(BUILD)/application.bin

# Install on the SD card instead of in AppFS. The launcher lists the app from
# $(SD_APP_DIR) and copies the binary into AppFS when it starts; with
# "Auto-cleanup AppFS" on, it makes room by removing such a copy of another
# app. BIN= names another binary, such as a release download. "fs mkdir" on
# a folder that exists makes badgelink time out, hence "fs stat" first.
# After a new binary on the card: "appfs delete $(APP_SLUG)", or the launcher
# starts the old copy.
SD_APP_DIR ?= /sd/apps/$(APP_SLUG)
APP_EXECUTABLE ?= dosbox.bin
BIN ?= $(BUILD)/application.bin
.PHONY: install-sd
install-sd: $(if $(filter $(BUILD)/application.bin,$(BIN)),build)
	cd badgelink/tools; \
	for dir in /sd/apps $(SD_APP_DIR); do \
		./badgelink.sh fs stat $$dir > /dev/null 2>&1 || ./badgelink.sh fs mkdir $$dir; \
	done; \
	for f in metadata.json icon16.png icon32.png icon64.png LICENSE; do \
		./badgelink.sh fs upload $(SD_APP_DIR)/$$f ../../metadata/$$f; \
	done; \
	./badgelink.sh fs upload $(SD_APP_DIR)/$(APP_EXECUTABLE) $(abspath $(BIN))

# DOS games onto the card, one folder or .zip each: make install-games GAMES="path/keen4 path/wolf3d.zip"
# A folder is copied whole into /sd/dosbox/<folder name>/. Paths with spaces do not work.
GAMES ?=
.PHONY: install-games
install-games:
	cd badgelink/tools; \
	./badgelink.sh fs stat /sd/dosbox > /dev/null 2>&1 || ./badgelink.sh fs mkdir /sd/dosbox; \
	for g in $(abspath $(GAMES)); do \
		if [ -d "$$g" ]; then \
			base=$$(basename "$$g"); \
			./badgelink.sh fs stat "/sd/dosbox/$$base" > /dev/null 2>&1 || ./badgelink.sh fs mkdir "/sd/dosbox/$$base"; \
			(cd "$$g" && find . -type d | sed 's#^\./##; /^\.$$/d') | while read -r d; do \
				./badgelink.sh fs stat "/sd/dosbox/$$base/$$d" > /dev/null 2>&1 || ./badgelink.sh fs mkdir "/sd/dosbox/$$base/$$d"; \
			done; \
			(cd "$$g" && find . -type f | sed 's#^\./##') | while read -r f; do \
				./badgelink.sh fs upload "/sd/dosbox/$$base/$$f" "$$g/$$f"; \
			done; \
		else \
			./badgelink.sh fs upload "/sd/dosbox/$$(basename "$$g")" "$$g"; \
		fi; \
	done

# The tiny386 engine is a plugin, build/<device>/plugins/t386.plg: it works
# only with the app binary of the same build. After every "make install",
# install the plugin of that build too.
.PHONY: install-plugin
install-plugin: build
	cd badgelink/tools; \
	for dir in /sd/dosbox /sd/dosbox/t386; do \
		./badgelink.sh fs stat $$dir > /dev/null 2>&1 || ./badgelink.sh fs mkdir $$dir; \
	done; \
	./badgelink.sh fs upload /sd/dosbox/t386/t386.plg ../../$(BUILD)/plugins/t386.plg

# The files that come with the app (metadata.json "assets", into the app's
# folder): the tiny386 plugin of this build, the BIOS images (SeaBIOS, from
# tiny386's release) and the FreeDOS PC's C: disk, packed. The disk is made
# from FreeDOS 1.4 Lite by tools/t386/mkfreedos.py (needs pyfatfs: a venv in
# build/venv). "make install-assets" puts them where the launcher would.
FD14_URL    := https://download.freedos.org/1.4/FD14-LiteUSB.zip
FD14_SHA256 := 857dcd2ebf9d3d094320154db5fb5b830acba6fb98f981a95a0ca7ab3350338b
ASSETS      := $(BUILD)/assets

.PHONY: assets
assets:
	test -f $(BUILD)/plugins/t386.plg || { echo "build first: make build"; exit 1; }
	mkdir -p $(ASSETS) build/fd14
	cp $(BUILD)/plugins/t386.plg assets/t386/bios.bin assets/t386/vgabios.bin $(ASSETS)/
	test -f build/fd14/FD14LITE.img || { \
		curl -sSfL $(FD14_URL) -o build/fd14/FD14-LiteUSB.zip && \
		echo "$(FD14_SHA256)  build/fd14/FD14-LiteUSB.zip" | sha256sum -c - && \
		unzip -o -q build/fd14/FD14-LiteUSB.zip FD14LITE.img -d build/fd14; }
	test -x build/venv/bin/python || { \
		python3 -m venv build/venv && build/venv/bin/pip -q install pyfatfs==1.1.0 fs==2.4.16 'setuptools<81'; }
	build/venv/bin/python -I tools/t386/mkfreedos.py build/fd14/FD14LITE.img $(ASSETS)
	rm -f $(ASSETS)/hda.img

.PHONY: install-assets
install-assets: assets
	cd badgelink/tools; \
	./badgelink.sh fs stat /sd/apps/$(APP_SLUG) > /dev/null 2>&1 || ./badgelink.sh fs mkdir /sd/apps/$(APP_SLUG); \
	for f in t386.plg bios.bin vgabios.bin hda.img.z; do \
		./badgelink.sh fs upload /sd/apps/$(APP_SLUG)/$$f ../../$(ASSETS)/$$f || exit 1; \
	done

.PHONY: install-metadata
install-metadata:
	cd badgelink/tools; \
	./badgelink.sh fs mkdir $(APP_DIR) || true; \
	./badgelink.sh fs upload $(APP_DIR)/metadata.json ../../metadata/metadata.json; \
	./badgelink.sh fs upload $(APP_DIR)/icon16.png ../../metadata/icon16.png; \
	./badgelink.sh fs upload $(APP_DIR)/icon32.png ../../metadata/icon32.png; \
	./badgelink.sh fs upload $(APP_DIR)/icon64.png ../../metadata/icon64.png; \
	./badgelink.sh fs upload $(APP_DIR)/LICENSE ../../metadata/LICENSE

.PHONY: run
run:
	cd badgelink/tools; ./badgelink.sh start $(APP_SLUG)

# Preparation

.PHONY: prepare
prepare: sdk

.PHONY: submodules
submodules: 
	if [ ! -f .submodules_update_done ]; then \
		echo "Updating submodules"; \
		git submodule update --init --recursive; \
		touch .submodules_update_done; \
	fi

.PHONY: sdk
sdk:
	if test -d "$(IDF_INSTALL_PATH)"; then echo -e "ESP-IDF target folder exists!\r\nPlease remove the folder or un-set the environment variable."; exit 1; fi
	if test -d "$(IDF_INSTALL_TOOLS_PATH)"; then echo -e "ESP-IDF tools target folder exists!\r\nPlease remove the folder or un-set the environment variable."; exit 1; fi
	git clone --recursive --branch "$(IDF_VERSION)" https://github.com/espressif/esp-idf.git "$(IDF_INSTALL_PATH)" --depth=1 --shallow-submodules
	cd "$(IDF_INSTALL_PATH)"; git submodule update --init --recursive
	cd "$(IDF_INSTALL_PATH)"; bash install.sh all

.PHONY: eim-sdk
eim-sdk:
	eim install --do-not-track true -i $(IDF_VERSION)

.PHONY: check-sdk
check-sdk:
	@if test -n "$(IDF_PATH)" && test -d "$(IDF_PATH)"; then \
		printf '%s\n' "ESP-IDF $(IDF_VERSION) found!"; \
	else \
		printf 'ESP-IDF SDK not found. %s\n' "Please install ESP-IDF $(IDF_VERSION), either by running 'make prepare' (installs to this folder) or 'make eim-sdk' (installs using Espressif installation manager) or if manually installed set the IDF_PATH and IDF_TOOLS_PATH environment variables or create files .IDF_PATH and .IDF_TOOLS_PATH in this folder containing the paths." >&2; \
		exit 1; \
	fi

.PHONY: print-sdk
print-sdk:
	echo "ESP-IDF path:               $(IDF_PATH)"
	echo "ESP-IDF tools:              $(IDF_TOOLS_PATH)"
	echo "ESP-IDF source command:     $(IDF_SOURCE)"
	echo "ESP-IDF installation path:  $(IDF_INSTALL_PATH)"
	echo "ESP-IDF installation tools: $(IDF_INSTALL_TOOLS_PATH)"

.PHONY: reinstallsdk
reinstallsdk:
	cd "$(IDF_PATH)"; bash install.sh all

.PHONY: removesdk
removesdk:
	rm -rf "$(IDF_PATH)"
	rm -rf "$(IDF_TOOLS_PATH)"

.PHONY: refreshsdk
refreshsdk: removesdk sdk

.PHONY: menuconfig
menuconfig:
	source "$(IDF_SOURCE)" && idf.py menuconfig -DDEVICE=$(DEVICE) -DSDKCONFIG_DEFAULTS="$(SDKCONFIG_DEFAULTS)" -DSDKCONFIG=$(SDKCONFIG) -DIDF_TARGET=$(IDF_TARGET)
	
# Cleaning

.PHONY: clean
clean:
	rm -rf $(BUILD)
	rm -f .submodules_update_done
	rm -rf managed_components
	rm -f sdkconfig_*

.PHONY: fullclean
fullclean: clean
	rm -rf build
	rm -f sdkconfig_*
	rm -f sdkconfig
	rm -f sdkconfig.old
	rm -f sdkconfig.ci
	rm -f sdkconfig.defaults

# Check if build environment is set up correctly
.PHONY: checkbuildenv
checkbuildenv:
	if [ -z "$(IDF_PATH)" ]; then echo "IDF_PATH is not set!"; exit 1; fi
	if [ -z "$(IDF_TOOLS_PATH)" ]; then echo "IDF_TOOLS_PATH is not set!"; exit 1; fi

# Building

.PHONY: build
build: check-sdk checkbuildenv
	source "$(IDF_SOURCE)" >/dev/null && idf.py $(IDF_PARAMS) build

.PHONY: reconfigure
reconfigure: check-sdk checkbuildenv
	source "$(IDF_SOURCE)" >/dev/null && idf.py $(IDF_PARAMS) reconfigure

# Hardware

# No flash, erase or monitor targets: never point esptool or idf.py at a
# badge's serial port. Apps go on the badge over badgelink (make install).

.PHONY: openocd
openocd:
	source "$(IDF_SOURCE)" && idf.py $(IDF_PARAMS) openocd

.PHONY: openocdftdi
openocdftdi:
	source "$(IDF_SOURCE)" && idf.py $(IDF_PARAMS) openocd --openocd-commands "-f board/esp32p4-ftdi.cfg"

.PHONY: gdb
gdb:
	source "$(IDF_SOURCE)" && idf.py $(IDF_PARAMS) gdb

.PHONY: gdbgui
gdbgui:
	source "$(IDF_SOURCE)" && idf.py $(IDF_PARAMS) gdbgui

.PHONY: gdbtui
gdbtui:
	source "$(IDF_SOURCE)" && idf.py $(IDF_PARAMS) gdbtui

# Tools

.PHONY: size
size:
	source "$(IDF_SOURCE)" && idf.py $(IDF_PARAMS) size

.PHONY: size-components
size-components:
	source "$(IDF_SOURCE)" && idf.py $(IDF_PARAMS) size-components

.PHONY: size-files
size-files:
	source "$(IDF_SOURCE)" && idf.py $(IDF_PARAMS) size-files

# Formatting

.PHONY: format
format:
	find main/ components/dosbox/port components/dosbox/patch \( -iname '*.h' -o -iname '*.c' -o -iname '*.cpp' \) | xargs clang-format -i

# Build all targets
.PHONY: buildall
buildall:
	$(MAKE) build DEVICE=tanmatsu
