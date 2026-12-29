# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: CC0-1.0
#
# The app's menu, for both engines: the list of games and the menu in a
# game, on the port kit's tpk_menu.
idf_component_register(
	SRCS
		"gamelist.c"
		"gamemenu.c"
		"pages.c"
		"testplay.c"
	INCLUDE_DIRS
		"include"
	REQUIRES
		tpk_menu
	PRIV_REQUIRES
		tpk_display
		tpk_audio
		tpk_audio_ring
		tpk_crashlog
		badge-bsp
		esp_app_format
		esp_timer
		nvs_flash
		log
)
