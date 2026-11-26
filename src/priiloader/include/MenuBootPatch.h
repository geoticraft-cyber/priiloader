/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef PRIILOADER_MENU_BOOT_PATCH_H
#define PRIILOADER_MENU_BOOT_PATCH_H

#include <cstddef>
#include <gctypes.h>
#include "../menu_ds3/payload.h"

struct MenuBootPatchResult
{
	std::size_t payloadSize = 0;
	const char* bootFileError = nullptr;
	const char* dualShock3Error = nullptr;
	const char* sdMenuError = nullptr;
	const char* framebufferError = nullptr;
	const char* colorError = nullptr;
};

bool SupportsMenuBootHacks(u16 version);
std::size_t MenuBootPatchExtraBytes();
MenuBootPatchResult PrepareMenuBootPatch(void* binary, std::size_t originalSize, u16 version,
		bool useDualShock3, bool bootSd, bool framebuffer, bool color24Bit);
std::size_t PatchWiiMenuDeflicker(void* binary, std::size_t size, u16 version);

#endif
