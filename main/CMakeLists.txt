# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: CC0-1.0
#
# The start of the app: the badge, the SD card, the log and the game list.
# DOSBox itself is the dosbox component.
idf_component_register(
	SRCS
		"main.c"
		"jitspike.c"
	PRIV_REQUIRES
		badge-bsp
		pax-gfx
		dosbox
		tpk_sdlog
		tpk_crashlog
		esp_app_format
		esp_lcd
		fatfs
		nvs_flash
		esp_mm
	INCLUDE_DIRS
		"."
)
