/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef MENU_DS3_PAYLOAD_H
#define MENU_DS3_PAYLOAD_H

#include <stddef.h>
#include <stdint.h>

#define MENU_DS3_BASE 0x812fc000u
#define MENU_DS3_LIMIT 0x812fdf00u
#define MENU_REGISTER_ENTRY 0x815aa588u
#define MENU_KPAD_READ_ENTRY 0x81587984u
#define MENU_WPAD_PROBE_ENTRY 0x8157aa24u
#define MENU_CONTROLLER_PROBE_CALL 0x81337584u
#define MENU_CONNECTION_REQUEST_ENTRY 0x815a0770u
#define MENU_SECURITY_ENTRY 0x815a0070u
#define MENU_WUD_SECURITY_ENTRY 0x8158d554u
#define MENU_DS3_MAGIC 0x44533331u

typedef struct {
	uint32_t videoConfigure, readChannelGrid;
	uint32_t system, getScene, animateButton, setButtonHandler, setSdHandler;
	uint32_t reserveScene, fadeOut, tvRemoteSlot, enableTvRemote, soundSystem, playSound;
} MenuOptionsConfig;

typedef struct {
	uint32_t magic;
	uint32_t registerHook;
	uint32_t readHook;
	uint8_t address[8];
	uint32_t registerStub[2];
	uint32_t readStub[2];
	uint32_t videoHook, sdHook, controllerProbeHook;
	MenuOptionsConfig options;
	uint32_t videoStub[2];
	uint32_t connectionHook, securityHook;
	uint32_t connectionStub[2], securityStub[2];
	uint32_t videoFlags;
	uint32_t wudSecurityHook, wudSecurityStub[2];
	uint32_t pixelFormatHook, ditherHook, pokeDitherHook;
	uint32_t pixelFormatStub[2], ditherStub[2], pokeDitherStub[2];
} MenuBootPayload;

#endif
