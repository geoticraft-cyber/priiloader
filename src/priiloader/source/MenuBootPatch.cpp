/* SPDX-License-Identifier: GPL-2.0-only */
#include <algorithm>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <ogc/isfs.h>
#include <ogc/sha.h>
#include "Deflicker.h"
#include "MenuBootPatch.h"
#include "executables.h"
#include "menu_ds3_bin.h"
#include "mount.h"

namespace
{
	static_assert(sizeof(MenuBootPayload) == 0xb8, "Menu payload header ABI");
	static_assert(offsetof(MenuBootPayload, pixelFormatStub) == 0xa0, "Pixel format stub ABI");
	static_assert(offsetof(MenuBootPayload, ditherStub) == 0xa8, "Dither stub ABI");
	static_assert(offsetof(MenuBootPayload, pokeDitherStub) == 0xb0, "Poke dither stub ABI");

	constexpr std::size_t ControllerAddressSize = 6;

	bool IsControllerAddress(const u8* address)
	{
		const u8* end = address + ControllerAddressSize;
		return std::any_of(address, end, [](u8 byte) { return byte != 0; }) &&
			std::any_of(address, end, [](u8 byte) { return byte != 0xff; });
	}

	bool ReadPairingFile(const char* path, u8* buffer, u32 size)
	{
		const s32 fd = ISFS_Open(path, ISFS_OPEN_READ);
		if (fd < 0)
			return false;
		alignas(32) fstats status{};
		const bool read = ISFS_GetFileStats(fd, &status) >= 0 && status.file_length == size &&
			ISFS_Read(fd, buffer, size) == static_cast<s32>(size);
		ISFS_Close(fd);
		return read;
	}

	int HexValue(char digit)
	{
		if (digit >= '0' && digit <= '9')
			return digit - '0';
		if (digit >= 'a' && digit <= 'f')
			return digit - 'a' + 10;
		if (digit >= 'A' && digit <= 'F')
			return digit - 'A' + 10;
		return -1;
	}

	bool ReadControllerConfig(StorageDevice storage, u8 (&address)[ControllerAddressSize])
	{
		FILE* file = std::fopen(BuildPath("/apps/priiloader/dualshock3.txt", storage).c_str(), "r");
		if (!file)
			return false;
		char line[21]{};
		const bool read = std::fgets(line, sizeof(line), file) && std::fgetc(file) == EOF;
		std::fclose(file);
		if (!read || std::strcspn(line, "\r\n") != 17)
			return false;

		for (std::size_t i = 0; i < ControllerAddressSize; ++i)
		{
			const int high = HexValue(line[3 * i]);
			const int low = HexValue(line[3 * i + 1]);
			if (high < 0 || low < 0 || (i + 1 < ControllerAddressSize && line[3 * i + 2] != ':'))
				return false;
			address[i] = static_cast<u8>((high << 4) | low);
		}
		return IsControllerAddress(address);
	}

	bool ReadDualShock3Address(u8 (&address)[ControllerAddressSize])
	{
		alignas(32) u8 record[32]{};
		// Pair My DS3 saves the controller address in the stock SDK's byte order.
		if (ReadPairingFile("/shared2/sys/ds3wiibt.dat", record, sizeof(address)) && IsControllerAddress(record))
		{
			std::copy_n(record, sizeof(address), address);
			return true;
		}

		// Earlier fork versions stored the address in libogc's byte order.
		if (ReadPairingFile("/title/00000001/00000002/data/ds3pair", record, sizeof(record)) &&
			std::memcmp(record, "DS3", 3) == 0 && (record[3] == 1 || record[3] == 2) &&
			IsControllerAddress(record + 4))
		{
			std::reverse_copy(record + 4, record + 4 + sizeof(address), address);
			return true;
		}

		const u8 mounts = GetMountedFlags();
		return (HAS_SD_FLAG(mounts) && ReadControllerConfig(StorageDevice::SD, address)) ||
			(HAS_USB_FLAG(mounts) && ReadControllerConfig(StorageDevice::USB, address));
	}

	struct MenuVersion
	{
		u16 version;
		u32 hash[5];
		u32 channelGridCaller;
		u32 gxCopyFilter;
		MenuOptionsConfig options;
	u32 pixelFormat, dither, pokeDither;
	};

	// Addresses from the Wii Menu decompilation's 4.3 regional symbol maps.
	constexpr MenuVersion Versions[] = {
		{512, {0xc94c8e67, 0x1854d56f, 0xa2abd4c4, 0xc886e6c6, 0x2a2c7f0e}, 0x813aa128, 0x8156e1f8,
			{0x815664a8, 0x813ab6e8, 0x81089008, 0x8140a424, 0x8139be44, 0x8139bc28, 0x813ea37c,
			 0x81409280, 0x81620284, 0x816c7e78, 0x813612d4, 0x8108992c, 0x8136a920}, 0x815707b4, 0x8157085c, 0x8156d49c},
		{513, {0x26116613, 0xf624061b, 0xa99c8d1a, 0x299aaa6e, 0xfa85670d}, 0x813aae3c, 0x815452b8,
			{0x8153d568, 0x813ac3fc, 0x81089008, 0x8140b138, 0x8139cb58, 0x8139c93c, 0x813eb02c,
			 0x81409f94, 0x815f7068, 0x81698778, 0x81361e20, 0x8108992c, 0x8136b46c}, 0x81547874, 0x8154791c, 0x8154455c},
		{514, {0x2ebea6ed, 0x22473857, 0xed64b12d, 0xaa71ae2d, 0x1ed61708}, 0x813aaf38, 0x815453b4,
			{0x8153d664, 0x813ac4f8, 0x81089008, 0x8140b234, 0x8139cc54, 0x8139ca38, 0x813eb128,
			 0x8140a090, 0x815f72c0, 0x8169a618, 0x81361ec8, 0x8108992c, 0x8136b514}, 0x81547970, 0x81547a18, 0x81544658},
		{518, {0x98496cc8, 0x467f0749, 0xd7605fc1, 0x75b19118, 0x27aa1fd0}, 0x813aa17c, 0x8151e070,
			{0x81516320, 0x813ab73c, 0x81089008, 0x8140a5f8, 0x8139be98, 0x8139bc7c, 0x813ea524,
			 0x81409454, 0x815cfc54, 0x8166cd90, 0x813611b4, 0x8108992c, 0x8136a800}, 0x8152062c, 0x815206d4, 0x8151d314},
	};

	const MenuVersion* FindMenuVersion(u16 version)
	{
		for (const auto& entry : Versions)
		{
			if (entry.version == version)
				return &entry;
		}
		return nullptr;
	}

	u8* FindLoadedRange(dolhdr& header, std::size_t size, u32 address, std::size_t bytes)
	{
		const auto find = [&](const auto& addresses, const auto& offsets, const auto& lengths) -> u8*
		{
			for (std::size_t i = 0; i < std::size(addresses); ++i)
			{
				const u32 begin = addresses[i];
				const u32 offset = offsets[i];
				const u32 length = lengths[i];
				if (offset < 0x100 || offset > size || length > size - offset || length < bytes)
					continue;
				if (address >= begin && address - begin <= length - bytes)
					return reinterpret_cast<u8*>(&header) + offset + (address - begin);
			}
			return nullptr;
		};

		if (auto* text = find(header.addressText, header.offsetText, header.sizeText))
			return text;
		// The stock Wii Menu boot DOL loads the main program as a data section.
		// These lookups only resolve known code addresses for the selected menu version.
		return find(header.addressData, header.offsetData, header.sizeData);
	}

	bool MakeBranch(u32 from, u32 to, u32& word)
	{
		const int64_t displacement = static_cast<int64_t>(to) - from;
		if ((displacement & 3) || displacement < -0x2000000 || displacement >= 0x2000000)
			return false;
		word = 0x48000000u | (static_cast<u32>(displacement) & 0x03fffffcu);
		return true;
	}

	bool MakeHook(u32 entry, u32 hook, u32 stub, u32 first, u32& branch, u32* trampoline)
	{
		// A stack frame allocation or mflr r0 can execute at the trampoline.
		if ((first & 0xffff0000u) != 0x94210000u && first != 0x7c0802a6u)
			return false;
		trampoline[0] = first;
		return MakeBranch(entry, hook, branch) && MakeBranch(stub + 4, entry + 4, trampoline[1]);
	}

	u32* FindMenuCall(dolhdr& header, std::size_t size, u32 caller, u32 callerSize, u32 callee, u32& hookAddress)
	{
		u32* call = nullptr;
		for (u32 offset = 0; offset < callerSize; offset += 4)
		{
			const u32 address = caller + offset;
			auto* instruction = reinterpret_cast<u32*>(FindLoadedRange(header, size, address, sizeof(u32)));
			u32 branch;
			if (!instruction || !MakeBranch(address, callee, branch))
				return nullptr;
			if ((*instruction & ~1u) != branch)
				continue;
			if (call)
				return nullptr;
			call = instruction;
			hookAddress = address;
		}
		return call;
	}

	bool PatchMenuCall(dolhdr& header, std::size_t size, u32 caller, u32 callerSize, u32 callee, u32 hook)
	{
		u32 callAddress = 0;
		u32 branch = 0;
		auto* instruction = FindMenuCall(header, size, caller, callerSize, callee, callAddress);
		if (!instruction || !MakeBranch(callAddress, hook, branch))
			return false;
		*instruction = branch | (*instruction & 1);
		return true;
	}
}

bool SupportsMenuBootHacks(u16 version)
{
	return FindMenuVersion(version) != nullptr;
}

std::size_t MenuBootPatchExtraBytes()
{
	return menu_ds3_bin_size + 31;
}

MenuBootPatchResult PrepareMenuBootPatch(void* binary, std::size_t originalSize, u16 version,
		bool useDualShock3, bool bootSd, bool framebuffer, bool color24Bit)
{
	const auto* target = FindMenuVersion(version);
	if (!target)
		return {0, "This patch requires a supported Wii Menu."};

	alignas(32) u32 hash[5] = {};
	if (originalSize < 0x100 || SHA_Init() < 0)
		return {0, "Could not verify the Wii Menu boot file."};
	const s32 hashResult = SHA_Calculate(binary, originalSize, hash);
	SHA_Close();
	if (hashResult < 0 || std::memcmp(hash, target->hash, sizeof(hash)) != 0)
		return {0, "An unmodified Wii Menu boot file is required."};

	MenuBootPayload payload;
	if (menu_ds3_bin_size < sizeof(payload) || menu_ds3_bin_size > MENU_DS3_LIMIT - MENU_DS3_BASE)
		return {0, "Wii Menu patch layout check failed."};
	std::memcpy(&payload, menu_ds3_bin, sizeof(payload));
	if (payload.magic != MENU_DS3_MAGIC)
		return {0, "Wii Menu patch header check failed."};

	auto& header = *static_cast<dolhdr*>(binary);
	MenuBootPatchResult result;
	bool needsPayload = false;
	payload.options = target->options;
	payload.videoFlags = framebuffer ? 1 : 0;
	if (useDualShock3)
	{
		u8 address[ControllerAddressSize];
		if (version != 513)
			result.dualShock3Error = "PS3 input requires Wii Menu 4.3U.";
		else if (!ReadDualShock3Address(address))
			result.dualShock3Error = "No PS3 pairing found. Use Pair My DS3 before enabling this hack.";
		else
		{
			auto* registerEntry = reinterpret_cast<u32*>(FindLoadedRange(header, originalSize, MENU_REGISTER_ENTRY, sizeof(u32)));
			auto* readEntry = reinterpret_cast<u32*>(FindLoadedRange(header, originalSize, MENU_KPAD_READ_ENTRY, sizeof(u32)));
			auto* probeCall = reinterpret_cast<u32*>(FindLoadedRange(header, originalSize, MENU_CONTROLLER_PROBE_CALL, sizeof(u32)));
			auto* connectionEntry = reinterpret_cast<u32*>(FindLoadedRange(header, originalSize, MENU_CONNECTION_REQUEST_ENTRY, sizeof(u32)));
			auto* securityEntry = reinterpret_cast<u32*>(FindLoadedRange(header, originalSize, MENU_SECURITY_ENTRY, sizeof(u32)));
			auto* wudSecurityEntry = reinterpret_cast<u32*>(FindLoadedRange(header, originalSize, MENU_WUD_SECURITY_ENTRY, sizeof(u32)));
			u32 registerBranch = 0;
			u32 readBranch = 0;
			u32 originalProbe = 0;
			u32 probeBranch = 0;
			u32 connectionBranch = 0, securityBranch = 0;
			u32 wudSecurityBranch = 0;
			if (registerEntry && readEntry && probeCall && connectionEntry && securityEntry && wudSecurityEntry &&
				MakeBranch(MENU_CONTROLLER_PROBE_CALL, MENU_WPAD_PROBE_ENTRY, originalProbe) &&
				*probeCall == (originalProbe | 1) &&
				MakeBranch(MENU_CONTROLLER_PROBE_CALL, payload.controllerProbeHook, probeBranch) &&
				MakeHook(MENU_REGISTER_ENTRY, payload.registerHook,
					MENU_DS3_BASE + offsetof(MenuBootPayload, registerStub), *registerEntry,
					registerBranch, payload.registerStub) &&
				MakeHook(MENU_KPAD_READ_ENTRY, payload.readHook,
					MENU_DS3_BASE + offsetof(MenuBootPayload, readStub), *readEntry,
					readBranch, payload.readStub) &&
				MakeHook(MENU_CONNECTION_REQUEST_ENTRY, payload.connectionHook,
					MENU_DS3_BASE + offsetof(MenuBootPayload, connectionStub), *connectionEntry,
					connectionBranch, payload.connectionStub) &&
				MakeHook(MENU_SECURITY_ENTRY, payload.securityHook,
					MENU_DS3_BASE + offsetof(MenuBootPayload, securityStub), *securityEntry,
					securityBranch, payload.securityStub) &&
				MakeHook(MENU_WUD_SECURITY_ENTRY, payload.wudSecurityHook,
					MENU_DS3_BASE + offsetof(MenuBootPayload, wudSecurityStub), *wudSecurityEntry,
					wudSecurityBranch, payload.wudSecurityStub))
			{
				std::memcpy(payload.address, address, sizeof(address));
				*registerEntry = registerBranch;
				*readEntry = readBranch;
				*probeCall = probeBranch | 1;
				*connectionEntry = connectionBranch;
				*securityEntry = securityBranch;
				*wudSecurityEntry = wudSecurityBranch;
				needsPayload = true;
			}
			else
				result.dualShock3Error = "Wii Menu PS3 input hook check failed.";
		}
	}

	if (bootSd)
	{
		// ChannelSelect::calcNormal invokes its NAND grid handler only in the normal state.
		if (PatchMenuCall(header, originalSize, target->channelGridCaller, 0x1c8,
			target->options.readChannelGrid, payload.sdHook))
			needsPayload = true;
		else
			result.sdMenuError = "Wii Menu SD grid hook check failed.";
	}

	if (framebuffer)
	{
		const u32 entry = target->options.videoConfigure;
		const u32 stub = MENU_DS3_BASE + offsetof(MenuBootPayload, videoStub);
		auto* instruction = reinterpret_cast<u32*>(FindLoadedRange(header, originalSize, entry, sizeof(u32)));
		u32 branch = 0;
		if (instruction && MakeHook(entry, payload.videoHook, stub, *instruction, branch, payload.videoStub))
		{
			payload.options.videoConfigure = stub;
			*instruction = branch;
			needsPayload = true;
		}
		else
			result.framebufferError = "Wii Menu framebuffer hook check failed.";
	}

	if (color24Bit)
	{
		// Verified retail 4.3 images only. Validate every hook before changing any.
		const u32 entries[] = {target->pixelFormat, target->dither, target->pokeDither};
		const u32 hooks[] = {payload.pixelFormatHook, payload.ditherHook, payload.pokeDitherHook};
		const u32 offsets[] = {offsetof(MenuBootPayload, pixelFormatStub),
			offsetof(MenuBootPayload, ditherStub), offsetof(MenuBootPayload, pokeDitherStub)};
		u32* stubs[] = {payload.pixelFormatStub, payload.ditherStub, payload.pokeDitherStub};
		u32* instructions[3]{};
		u32 branches[3]{};
		bool valid = true;
		for (unsigned i = 0; i < 3; ++i)
		{
			instructions[i] = reinterpret_cast<u32*>(FindLoadedRange(header, originalSize, entries[i], 4));
			if (!instructions[i]) { valid = false; break; }
			const u32 first = *instructions[i];
			// Only relocate non-PC-relative SDK prologue instructions.
			const u32 opcode = first >> 26;
			if (!(opcode == 14 || opcode == 15 || opcode == 21 || opcode == 24 ||
				opcode == 32 || opcode == 36 || opcode == 37 || first == 0x7c0802a6) ||
				!MakeBranch(entries[i], hooks[i], branches[i]) ||
				!MakeBranch(MENU_DS3_BASE + offsets[i] + 4, entries[i] + 4, stubs[i][1]))
			{ valid = false; break; }
			stubs[i][0] = first;
		}
		if (valid)
		{
			for (unsigned i = 0; i < 3; ++i)
				*instructions[i] = branches[i];
			needsPayload = true;
		}
		else
			result.colorError = "Wii Menu 24-bit color/dithering hook check failed.";
	}

	if (needsPayload)
	{
		// The loader copies this into reserved MEM1 after loading the DOL.
		u8* destination = static_cast<u8*>(binary) + ((originalSize + 31) & ~std::size_t(31));
		std::memcpy(destination, menu_ds3_bin, menu_ds3_bin_size);
		std::memcpy(destination, &payload, sizeof(payload));
		result.payloadSize = menu_ds3_bin_size;
	}
	return result;
}

std::size_t PatchWiiMenuDeflicker(void* binary, std::size_t size, u16 version)
{
	auto* target = FindMenuVersion(version);
	constexpr std::size_t gxCopyFilterSize = 0x1e4;
	if (target && size >= 0x100)
	{
		auto* filter = FindLoadedRange(*static_cast<dolhdr*>(binary), size, target->gxCopyFilter, gxCopyFilterSize);
		if (filter)
			return PatchDeflickerInCode(filter, gxCopyFilterSize);
	}
	return PatchDeflickerInExecutable(binary, size);
}
