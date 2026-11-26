/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef PRIILOADER_DUALSHOCK3_HID_H
#define PRIILOADER_DUALSHOCK3_HID_H

#include <stdint.h>

static const uint8_t DualShock3EnableReport[] = {0x53, 0xf4, 0x42, 0x03, 0, 0};

/* HIDP Set_Report, output report 1. No rumble, player LED 1 on. */
static const uint8_t DualShock3PlayerLightReport[] = {
	0x52, 0x01, 0, 0, 0, 0, 0,
	0, 0, 0, 0, 0x02,
	0xff, 0x27, 0x10, 0x00, 0x32,
	0xff, 0x27, 0x10, 0x00, 0x32,
	0xff, 0x27, 0x10, 0x00, 0x32,
	0xff, 0x27, 0x10, 0x00, 0x32,
	0, 0, 0, 0, 0,
};

#endif
