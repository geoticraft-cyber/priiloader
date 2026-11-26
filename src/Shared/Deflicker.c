// SPDX-License-Identifier: GPL-2.0-only

#include "Deflicker.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

static uint16_t Read16(const uint8_t* p)
{
	return (uint16_t)(p[0] << 8) | p[1];
}

static uint32_t Read32(const uint8_t* p)
{
	return ((uint32_t)Read16(p) << 16) | Read16(p + 2);
}

static void Write32(uint8_t* p, uint32_t value)
{
	p[0] = value >> 24;
	p[1] = value >> 16;
	p[2] = value >> 8;
	p[3] = value;
}

static bool InFile(size_t fileSize, size_t offset, size_t length)
{
	return offset <= fileSize && length <= fileSize - offset;
}

static bool LoadsFilterCoefficients(const uint8_t* code, size_t size, size_t offset)
{
	unsigned loads = 0;
	for (unsigned i = 0; i < 20 && InFile(size, offset, 4); ++i, offset += 4)
	{
		uint32_t word = Read32(code + offset);
		if ((word & 0xFC1FFFF8) == 0x88060000 && (word & 7) < 7)
			loads |= 1u << (word & 7);
		if (loads == 0x7F)
			return true;
		if (word >> 26 == 18 || word == 0x4E800020)
			break;
	}
	return false;
}

static bool LoadsNeutralCoefficients(const uint8_t* code, size_t size, size_t offset)
{
	uint32_t reg53 = 0;
	uint32_t reg54 = 0;
	bool first = false;
	bool second = false;
	for (unsigned i = 0; i < 16 && InFile(size, offset, 4); ++i, offset += 4)
	{
		uint32_t word = Read32(code + offset);
		unsigned source = (word >> 21) & 31;
		unsigned dest = (word >> 16) & 31;
		uint32_t reg = 1u << source;
		if ((word & 0xFC1FFFFF) == 0x3C005359)
			reg53 |= reg;
		if ((word & 0xFC1FFFFF) == 0x3C005400)
			reg54 |= reg;
		if (dest == source && (word & 0xFC00FFFF) == 0x60005000 && (reg53 & reg))
			first = true;
		if (dest == source && (word & 0xFC00FFFF) == 0x60000015 && (reg54 & reg))
			second = true;
		if (first && second)
			return true;
		if (word >> 26 == 18 || word == 0x4E800020)
			break;
	}
	return false;
}

// The Nintendo SDK's GXSetCopyFilter signature used by USB Loader GX.
static bool MatchesNintendoFilter(const uint8_t* code, size_t branch)
{
	static const uint32_t signature[] = {
		0x3D20CC01, 0x39400061, 0x99498000, 0x2C050000, 0x38800053, 0x39600000,
		0x90098000, 0x38000054, 0x39800000, 0x508BC00E, 0x99498000, 0x500CC00E,
		0x90698000, 0x99498000, 0x90E98000, 0x99498000, 0x91098000,
	};
	if (branch < sizeof(signature))
		return false;
	const uint8_t* start = code + branch - sizeof(signature);
	for (size_t i = 0; i < sizeof(signature) / sizeof(signature[0]); ++i)
	{
		if (Read32(start + i * 4) != signature[i])
			return false;
	}
	return true;
}

size_t PatchDeflickerInCode(void* code, size_t size)
{
	uint8_t* bytes = code;
	size_t changed = 0;
	for (size_t branch = 4; InFile(size, branch, 4); branch += 4)
	{
		uint32_t word = Read32(bytes + branch);
		// Ignore the prediction bit on conditional branches.
		uint32_t condition = word & 0xFFDF0003;
		if (condition != 0x41820000 && condition != 0x40820000)
			continue;

		ptrdiff_t displacement = (int16_t)(word & 0xFFFC);
		if (displacement < -(ptrdiff_t)branch)
			continue;
		size_t target = branch + displacement;
		if (!InFile(size, target, 4))
			continue;

		bool equal = condition == 0x41820000;
		if (word == 0x41820040 && MatchesNintendoFilter(bytes, branch))
		{
			Write32(bytes + branch, 0x48000040);
		}
		else
		{
			// libogc generates one branch per anti-aliasing path in some builds.
			if (!LoadsNeutralCoefficients(bytes, size, equal ? target : branch + 4) ||
				!LoadsFilterCoefficients(bytes, size, equal ? branch + 4 : target))
				continue;
			Write32(bytes + branch, equal ? 0x48000000 | (displacement & 0x03FFFFFC) : 0x60000000);
		}
		++changed;
	}
	return changed;
}

static size_t PatchElf(uint8_t* bytes, size_t size)
{
	// ELF32, big endian, PowerPC.
	if (size < 52 || bytes[4] != 1 || bytes[5] != 2 || Read16(bytes + 18) != 20)
		return 0;

	size_t table = Read32(bytes + 32);
	size_t stride = Read16(bytes + 46);
	size_t count = Read16(bytes + 48);
	size_t changed = 0;
	bool hasText = false;
	if (table >= 52 && stride >= 40 && InFile(size, table, stride * count))
	{
		for (size_t i = 0; i < count; ++i)
		{
			uint8_t* section = bytes + table + i * stride;
			if (Read32(section + 4) != 1 || !(Read32(section + 8) & 4))
				continue;
			hasText = true;
			size_t offset = Read32(section + 16);
			size_t length = Read32(section + 20);
			if (offset >= 52 && InFile(size, offset, length))
				changed += PatchDeflickerInCode(bytes + offset, length);
		}
	}
	if (hasText)
		return changed;

	table = Read32(bytes + 28);
	stride = Read16(bytes + 42);
	count = Read16(bytes + 44);
	if (table < 52 || stride < 32 || !InFile(size, table, stride * count))
		return 0;
	for (size_t i = 0; i < count; ++i)
	{
		uint8_t* segment = bytes + table + i * stride;
		if (Read32(segment) != 1 || !(Read32(segment + 24) & 1))
			continue;
		size_t offset = Read32(segment + 4);
		size_t length = Read32(segment + 16);
		// Some linkers include the file header in the first mapped segment.
		if (offset < 52 && length > 52 - offset)
		{
			length -= 52 - offset;
			offset = 52;
		}
		if (offset >= 52 && InFile(size, offset, length))
			changed += PatchDeflickerInCode(bytes + offset, length);
	}
	return changed;
}

size_t PatchDeflickerInExecutable(void* executable, size_t size)
{
	uint8_t* bytes = executable;
	if (size >= 4 && memcmp(bytes, "\x7F" "ELF", 4) == 0)
		return PatchElf(bytes, size);

	if (size < 0x100)
		return 0;

	// DOL has seven text sections. Data sections may contain arbitrary bytes.
	size_t changed = 0;
	for (unsigned i = 0; i < 7; ++i)
	{
		size_t offset = Read32(bytes + i * 4);
		uint32_t address = Read32(bytes + 0x48 + i * 4);
		size_t length = Read32(bytes + 0x90 + i * 4);
		if (address >= 0x100 && offset >= 0x100 && InFile(size, offset, length))
			changed += PatchDeflickerInCode(bytes + offset, length);
	}
	return changed;
}
