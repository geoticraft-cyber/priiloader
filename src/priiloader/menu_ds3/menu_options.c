/* SPDX-License-Identifier: GPL-2.0-only */
#include "payload.h"

extern MenuOptionsConfig MenuOptions;
extern uint32_t MenuVideoFlags;

enum {
	SceneBoard = 4,
	SceneButton = 5,
	SceneSdMenu = 0x24,
	GridNormal = 1,
	GridStartingSdMenu = 6,
	FaderReady = 1,
	SelectSdAnimation = 43,
	SdReadyFrames = 180,
};

typedef struct {
	uint32_t tvMode;
	uint16_t fbWidth, efbHeight, xfbHeight;
	uint16_t xOrigin, yOrigin, viWidth, viHeight;
	uint32_t xfbMode;
	uint8_t fieldRendering, antiAlias;
	uint8_t samplePattern[12][2], verticalFilter[7];
} RenderMode;

_Static_assert(sizeof(RenderMode) == 0x3c, "GX render mode ABI");

static uint16_t remainingFrames = SdReadyFrames;

static void* GetPointer(void* object, unsigned offset)
{
	return *(void**)((uint8_t*)object + offset);
}

void MenuVideoHook(RenderMode* mode)
{
	void (*configure)(RenderMode*) = (void (*)(RenderMode*))(uintptr_t)MenuOptions.videoConfigure;
	if (!mode || !mode->fbWidth || mode->fbWidth > 720) {
		configure(mode);
		return;
	}

	/* VIConfigure consumes its argument synchronously. Other threads may use mode. */
	RenderMode output = *mode;
	if (MenuVideoFlags & 1) {
		output.viWidth = output.fbWidth;
		output.xOrigin = (720 - output.fbWidth) / 2;
	}

	configure(&output);
}

void MenuSdGridHook(void* grid)
{
	uint8_t* system = (uint8_t*)(uintptr_t)MenuOptions.system;
	uint8_t* channelGrid = grid;
	if (!remainingFrames)
		goto normal;
	if (*(int32_t*)(channelGrid + 0xc4) != 0 || system[0x2bc]) {
		/* A channel jump, safe mode or a return to the menu takes priority. */
		remainingFrames = 0;
		goto normal;
	}
	--remainingFrames;
	void* manager = GetPointer(system, 0x64);
	void* fader = GetPointer(system, 0xc4);
	if (*(int32_t*)(channelGrid + 0xc0) != GridNormal || !manager || !fader ||
	    *(int32_t*)((uint8_t*)fader + 4) != FaderReady)
		goto normal;

	void* (*getScene)(void*, int) = (void* (*)(void*, int))(uintptr_t)MenuOptions.getScene;
	uint8_t* board = getScene(manager, SceneBoard);
	void* button = getScene(manager, SceneButton);
	if (!board || !button)
		goto normal;

	/* Run the same scene transition as the stock SD icon. */
	remainingFrames = 0;
	((void (*)(void*, int))(uintptr_t)MenuOptions.animateButton)(button, SelectSdAnimation);
	((void (*)(void*, void*, void*))(uintptr_t)MenuOptions.setButtonHandler)(button, NULL, NULL);
	((void (*)(void*, void*))(uintptr_t)MenuOptions.setSdHandler)((uint8_t*)button + 0x70, NULL);
	((void (*)(void*, int, void*))(uintptr_t)MenuOptions.reserveScene)(grid, SceneSdMenu, NULL);
	board[0xfb4] = 1;
	((uint8_t (*)(void*))(uintptr_t)MenuOptions.fadeOut)(fader);
	void* tvRemote = *(void**)(uintptr_t)MenuOptions.tvRemoteSlot;
	if (tvRemote)
		((void (*)(void*, int))(uintptr_t)MenuOptions.enableTvRemote)(tvRemote, 0);
	*(int32_t*)(channelGrid + 0xc0) = GridStartingSdMenu;
	((void (*)(void*, const char*))(uintptr_t)MenuOptions.playSound)(
		(void*)(uintptr_t)MenuOptions.soundSystem, "WIPL_SE_DECIDE");
	return;

normal:
	((void (*)(void*))(uintptr_t)MenuOptions.readChannelGrid)(grid);
}
