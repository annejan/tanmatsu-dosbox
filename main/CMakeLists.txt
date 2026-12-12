# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: CC0-1.0
#
# The start of the app: the badge, the SD card, the log and the game list.
# DOSBox itself is the dosbox component.
set(main_srcs "main.c" "jitspike.c")
set(main_dosbox dosbox)
set(main_priv_inc "")
if(T386_ONLY)
	list(APPEND main_srcs "t386_only.c")
	set(main_dosbox "")
	set(main_priv_inc "../components/dosbox/port")
endif()
idf_component_register(
	SRCS
		${main_srcs}
	PRIV_INCLUDE_DIRS
		${main_priv_inc}
	PRIV_REQUIRES
		badge-bsp
		pax-gfx
		${main_dosbox}
		t386_loader
		tpk_sdlog
		tpk_crashlog
		esp_app_format
		esp_lcd
		fatfs
		nvs_flash
		esp_mm
		esp_timer
		usb_mouse
	INCLUDE_DIRS
		"."
)
