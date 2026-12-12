# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: CC0-1.0
#
# A USB mouse (and USB keyboards) for both engines, through the port kit's
# tpk_badge_hid.
idf_component_register(
	SRCS
		"usb_mouse.c"
	INCLUDE_DIRS
		"include"
	PRIV_REQUIRES
		badge-bsp
		tpk_badge_hid
		log
		usb
)
