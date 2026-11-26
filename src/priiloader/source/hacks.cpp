/*

priiloader - A tool which allows to change the default boot up sequence on the Wii console

Copyright (C) 2008-2019  DacoTaco

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation version 2.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301, USA.


*/

#include <stdio.h>
#include <stdlib.h>
#include <gccore.h>
#include <ogc/machine/processor.h>
#include <string.h>
#include <vector>
#include <algorithm>
#include <iterator>

#include "gecko.h"
#include "hacks.h"
#include "MenuBootPatch.h"
#include "SystemMenu.h"
#include "mem2_manager.h"
#include "vWii.h"

std::vector<system_hack> system_hacks;
std::vector<u8> states_hash;

namespace
{
	constexpr char FatHacksPath[] = "/apps/priiloader/hacks_hash.ini";
	constexpr char NandHacksPath[] = "/title/00000001/00000002/data/hackshas.ini";
	constexpr char NandStatesPath[] = "/title/00000001/00000002/data/hacksh_s.ini";
	constexpr char BuiltinStateMarker[] = {'P', 'L', 'H', 1};
	constexpr size_t BuiltinStateSize = sizeof(BuiltinStateMarker) + 1;

	struct BuiltinHackDefinition
	{
		BuiltinMenuHack id;
		const char* key;
		const char* description;
		u16 minVersion;
		u16 maxVersion;
	};

	constexpr BuiltinHackDefinition BuiltinHacks[] = {
		{BuiltinMenuHack::BootSdMenu, "boot_sd_menu", "Boot Directly to SD Card Menu", 512, 518},
		{BuiltinMenuHack::Framebuffer480, "framebuffer_480", "Framebuffer", 512, 518},
		{BuiltinMenuHack::DualShock3, "dualshock3", "PS3 Controller (Experimental)", 513, 513},
		{BuiltinMenuHack::RemoveDeflicker, "remove_deflicker", "Remove Deflicker", 33, 4610},
		{BuiltinMenuHack::DisableDither24Bit, "disable_dither_24bit", "Disable Dithering + Force 24-bit Color", 512, 518},
	};

	std::string fatHacksContents;
	size_t fileHackCount = 0;

	u8 BuiltinStateBit(BuiltinMenuHack id)
	{
		return 1u << (static_cast<u8>(id) - 1);
	}

	std::string ReadNandFile(const char* path)
	{
		const s32 fd = ISFS_Open(path, ISFS_OPEN_READ);
		if (fd < 0)
			return {};

		STACK_ALIGN(fstats, status, 1, 32);
		std::string contents;
		if (ISFS_GetFileStats(fd, status) >= 0 && status->file_length > 0)
		{
			const u32 size = status->file_length;
			auto* buffer = static_cast<char*>(mem_align(32, ALIGN32(size)));
			if (buffer)
			{
				if (ISFS_Read(fd, buffer, size) == static_cast<s32>(size))
					contents.assign(buffer, size);
				mem_free(buffer);
			}
		}
		ISFS_Close(fd);
		return contents;
	}

	std::string ReadFatHacks(StorageDevice source)
	{
		FILE* file = fopen(BuildPath(FatHacksPath, source).c_str(), "rb");
		if (!file)
			return {};

		std::string contents;
		if (fseek(file, 0, SEEK_END) == 0)
		{
			const long size = ftell(file);
			if (size > 0 && fseek(file, 0, SEEK_SET) == 0)
			{
				contents.resize(size);
				if (fread(&contents[0], 1, contents.size(), file) != contents.size())
					contents.clear();
			}
		}
		fclose(file);
		return contents;
	}

	bool WriteNandFile(const char* path, const void* data, u32 size)
	{
		auto* buffer = mem_align(32, ALIGN32(size));
		if (!buffer)
			return false;
		memcpy(buffer, data, size);

		s32 fd = ISFS_Open(path, ISFS_OPEN_RW);
		if (fd >= 0)
		{
			STACK_ALIGN(fstats, status, 1, 32);
			if (ISFS_GetFileStats(fd, status) < 0)
			{
				ISFS_Close(fd);
				mem_free(buffer);
				return false;
			}
			if (status->file_length != size)
			{
				ISFS_Close(fd);
				fd = -1;
				ISFS_Delete(path);
			}
		}

		if (fd < 0 && ISFS_CreateFile(path, 0, 3, 3, 3) >= 0)
			fd = ISFS_Open(path, ISFS_OPEN_RW);

		bool saved = false;
		if (fd >= 0)
		{
			const s32 written = ISFS_Write(fd, buffer, size);
			const s32 closed = ISFS_Close(fd);
			saved = written == static_cast<s32>(size) && closed >= 0;
		}
		mem_free(buffer);
		return saved;
	}
}

bool system_hack::AppliesTo(u32 version) const
{
	return min_version <= version && version <= max_version &&
		(builtin == BuiltinMenuHack::None || builtin == BuiltinMenuHack::RemoveDeflicker ||
		 (!CheckvWii() && SupportsMenuBootHacks(version)));
}

bool IsBuiltinMenuHackEnabled(BuiltinMenuHack hack)
{
	for (size_t i = 0; i < system_hacks.size(); ++i)
		if (states_hash[i] == 1 && system_hacks[i].builtin == hack)
			return true;
	return false;
}

s32 GetMasterHackIndexByID(const std::string& ID )
{
	s32 index = -1;
	u32 sysver = GetSysMenuVersion();
	auto it = std::find_if(system_hacks.begin(), system_hacks.end(), [&](const system_hack& obj) 
		{
			return obj.masterID == ID && obj.AppliesTo(sysver);
		});
	// if we have an iterator , then we will retrieve the index of the iterator
	if (it != system_hacks.end())  
		index = std::distance(system_hacks.begin(), it);
	return index;
}

static std::string trim(const std::string& str)
{
    size_t first = str.find_first_not_of("\t ");
    if (std::string::npos == first)
        return {};

    size_t last = str.find_last_not_of("\t ");
    return str.substr(first, (last - first + 1));
}

static bool _processLine(system_hack& hack, std::string &line)
{
	try
	{
		gdprintf("processing '%s'",line.c_str());

		//if the line has a comment we will strip everything after the comment character
		auto commentPos = line.find("#");
		if(commentPos != std::string::npos)
			line.erase(commentPos);

		//trim all trailing spaces. if we end up with an empty line we just return
		line = trim(line);
		if(line.size() == 0) 
			return true;

		if(line.front() == '[' && line.back() == ']')
		{
			line = line.substr(1,line.length()-2);
			hack.desc = line;
			return true;
		}

		if(line.find("=") == std::string::npos)
			throw "Invalid line";	

		std::string type = line.substr(0,line.find("="));
		std::string value = line.substr(line.find("=")+1);
		system_patch* temp_patch;

		if(hack.patches.size() <= 0)
		{
			hack.patches.push_back(system_patch());
		}
		temp_patch = &hack.patches.back();

		if(type.length() == 0 || value.size() == 0)
			throw "failed to split line";

		if(type == "amount")
		{
			//not needed line, but we used to have it. we do nothing with it though...
			//hack.amount = strtoul(values.front().c_str(),NULL, 10);
		}
		else if(type == "master")
		{
			// Hacks with a "master" parameter are hidden, and can be enabled
			// by other hacks using the "require" parameter
			hack.masterID = value;
			return true; 
		}
		else if(type == "require")
		{
			hack.requiredID = value;
			return true; 
		}
		else if (type == "builtin")
		{
			for (const auto& definition : BuiltinHacks)
			{
				if (value == definition.key)
				{
					hack.builtin = definition.id;
					return true;
				}
			}
			throw "Unknown built-in System Menu hack";
		}
		else if(type == "maxversion")
		{
			hack.max_version = strtoul(value.c_str(),NULL, 10);
			return true;
		}
		else if(type == "minversion")
		{
			hack.min_version = strtoul(value.c_str(),NULL, 10);
			return true;
		}
		else if(type == "patch" || type == "hash")
		{
			//process patch or hash
			// patch example : patch=0x38000001,0x2c000000,0x900DA5D8,0x38000032
			//  hash example : hash=0x38000000,0x2c000000,0x40820010,0x38000036,0x900da9c8,0x480017
			//should get in the struct as 0x380000002c0000004082001038000036900da9c8480017

			//start new patch if the last patch is already a complete one
			if(	type == "hash" && 
				temp_patch->patch.size() > 0 && 
				(
					temp_patch->hash.size() > 0 || 
					temp_patch->offset != 0 
				)
			  )
			{
				hack.patches.push_back(system_patch());
				temp_patch = &hack.patches.back();
			}

			//split the value string into seperate bits
			while(value.length() > 0)
			{			
				std::string segment;
				if(value.find(",") != std::string::npos)
				{
					segment = value.substr(0,value.find(","));
					value = value.substr(value.find(",")+1);
				}
				else
				{
					segment = value;
					value.clear();
				}			

				while(segment.find(" ") != std::string::npos)
						segment = segment.replace(segment.find(" "),1,"");	

				if(segment.length() < 4 || segment.length() > 10 || segment.compare(0,2,"0x"))
					throw "Invalid " + type + " : " + segment;

				//cut off the '0x'
				segment = segment.substr(2);

				while(segment.size() > 0)
				{
					std::string subSegment;
					if(segment.size() > 2)
					{
						subSegment = segment.substr(0,2);
						segment = segment.substr(2);
					}
					else
					{
						subSegment = segment;
						segment.clear();
					}

					if(subSegment.substr(2) != "0x")
						subSegment.insert(0,"0x");

					if(type == "patch")
						temp_patch->patch.push_back(strtoul(subSegment.c_str(),NULL, 16));
					else if(type == "hash")
						temp_patch->hash.push_back(strtoul(subSegment.c_str(),NULL, 16));					
				}
			}
		}
		else if(type == "offset")
		{
			//process offset
			//example : offset=0x81000000
			if(value.size() != 10)
				throw ("Invalid offset : " + std::to_string(value.size()));

			//save the old patch and start a new one.
			if(temp_patch->patch.size() > 0 && ( temp_patch->hash.size() > 0 || temp_patch->offset != 0 ))
			{
				hack.patches.push_back(system_patch());
				temp_patch = &hack.patches.back();
			}

			u32 offset = strtoul(value.c_str(),NULL, 16);
			temp_patch->offset = offset;
		}
		else
		{
			throw "unknown type : " + type;
		}
		return true;
	}
	catch (const std::string& ex)
	{
		gprintf("_processLine Exception: %s",ex.c_str());
	}
	catch (char const* ex)
	{
		gprintf("_processLine Exception: %s",ex);
	}
	catch(...)
	{
		gprintf("_processLine General Exception: invalid line");		
	}

	return false;
}
static bool _addOrRejectHack(system_hack& hack)
{
	try
	{
		if(
			hack.min_version > 0 &&
			hack.max_version > 0 &&
			hack.desc.length() > 0 &&
			(hack.builtin != BuiltinMenuHack::None ||
			 (!hack.patches.empty() && !hack.patches.back().patch.empty() &&
			  (!hack.patches.back().hash.empty() || hack.patches.back().offset > 0))) &&
			( hack.requiredID.size() == 0 || GetMasterHackIndexByID(hack.requiredID) >= 0 )
			)
		{			
			// Keep the retail deflicker row and its saved index when importing an INI.
			if (hack.desc == "Remove Deflicker")
				hack.builtin = BuiltinMenuHack::RemoveDeflicker;

			// Keep legacy state-file indices when an older hacks file is used.
			if (hack.builtin != BuiltinMenuHack::None ||
				hack.desc == "480p graphics fix in system menu" || hack.desc == "Remove Deflicker" ||
				hack.desc == "No System Menu Background Music" ||
				hack.desc == "No System Menu SFX & Background Music")
				hack.patches.clear();
			if (hack.builtin != BuiltinMenuHack::None &&
				std::any_of(system_hacks.begin(), system_hacks.end(),
					[&](const system_hack& entry) { return entry.builtin == hack.builtin; }))
				hack.builtin = BuiltinMenuHack::None;
			gdprintf("loaded %s (v%d - v%d)",hack.desc.c_str(),hack.min_version,hack.max_version);
			system_hacks.push_back(hack);
			return true;
		}

		gdprintf("dropping invalid hack %s",hack.desc.c_str());
		if( hack.requiredID.size() != 0 && GetMasterHackIndexByID(hack.requiredID) < 0 )
			gdprintf("did not find ID");
		return false;
	}
	catch(...)
	{
		gprintf("General _addOrRejectHack exception thrown");
		return false;
	}
}
bool LoadSystemHacks(StorageDevice source)
{
	system_hacks.clear();
	states_hash.clear();
	fatHacksContents.clear();
	fileHackCount = 0;

	std::string contents = source == StorageDevice::NAND
		? ReadNandFile(NandHacksPath)
		: ReadFatHacks(source);
	if (source != StorageDevice::NAND && contents.empty())
		return false;

	// Existing NAND copies may have trailing zero padding.
	const auto terminator = contents.find('\0');
	const size_t end = terminator == std::string::npos ? contents.size() : terminator;
	system_hack hack;
	for (size_t start = 0; start < end;)
	{
		size_t next = contents.find_first_of("\r\n", start);
		if (next == std::string::npos || next > end)
			next = end;
		std::string line = trim(contents.substr(start, next - start));
		start = next + 1;

		if (line.empty())
			continue;
		if (line.front() == '[' && line.back() == ']')
		{
			_addOrRejectHack(hack);
			hack = {};
		}
		_processLine(hack, line);
	}
	_addOrRejectHack(hack);

	const u32 version = GetSysMenuVersion();
	if (source != StorageDevice::NAND && std::none_of(system_hacks.begin(), system_hacks.end(),
		[version](const system_hack& entry) { return entry.IsVisibleOn(version); }))
		return false;

	// Keep legacy file indices, including built-ins already listed in the INI.
	// New built-ins go after those rows so an old state file can still be read.
	fileHackCount = system_hacks.size();
	for (const auto& definition : BuiltinHacks)
	{
		auto existing = std::find_if(system_hacks.begin(), system_hacks.end(),
			[&](const system_hack& entry) { return entry.builtin == definition.id; });
		if (existing == system_hacks.end())
		{
			system_hacks.emplace_back();
			existing = system_hacks.end() - 1;
		}
		existing->desc = definition.description;
		existing->masterID.clear();
		existing->requiredID.clear();
		existing->min_version = definition.minVersion;
		existing->max_version = definition.maxVersion;
		existing->builtin = definition.id;
	}
	if (source != StorageDevice::NAND)
		fatHacksContents.swap(contents);

	const auto saved = ReadNandFile(NandStatesPath);
	const bool hasBuiltinState = saved.size() >= BuiltinStateSize &&
		memcmp(saved.data() + saved.size() - BuiltinStateSize,
			BuiltinStateMarker, sizeof(BuiltinStateMarker)) == 0;
	const size_t savedFileHackCount = saved.size() - (hasBuiltinState ? BuiltinStateSize : 0);
	const bool sameFileRows = savedFileHackCount == fileHackCount;
	// The restored vWii hack was appended, so older row indices still match.
	const bool beforePillarboxingRestore = hasBuiltinState && fileHackCount > 0 &&
		savedFileHackCount == fileHackCount - 1 &&
		system_hacks[fileHackCount - 1].desc == "Remove Pillarboxing Completely";
	states_hash.resize(system_hacks.size(), 0);
	for (size_t i = 0; i < system_hacks.size(); ++i)
	{
		const auto& entry = system_hacks[i];
		if (!entry.IsVisibleOn(version))
			continue;

		if (entry.builtin != BuiltinMenuHack::None && hasBuiltinState)
			states_hash[i] = (saved.back() & BuiltinStateBit(entry.builtin)) != 0;
		else if ((sameFileRows || beforePillarboxingRestore) && i < savedFileHackCount)
			states_hash[i] = saved[i] == 1;
	}
	return true;
}

bool SaveSystemHacks()
{
	if (!fatHacksContents.empty() &&
		!WriteNandFile(NandHacksPath, fatHacksContents.data(), fatHacksContents.size()))
	{
		gprintf("Could not save hacks_hash.ini to NAND");
		return false;
	}

	// Store built-in toggles by ID so changing or unplugging a hacks INI
	// cannot change their saved settings.
	u8 builtinState = 0;
	for (size_t i = 0; i < system_hacks.size(); ++i)
	{
		if (system_hacks[i].builtin != BuiltinMenuHack::None && states_hash[i] == 1)
			builtinState |= BuiltinStateBit(system_hacks[i].builtin);
	}
	std::vector<u8> saved(states_hash.begin(), states_hash.begin() + fileHackCount);
	saved.insert(saved.end(), std::begin(BuiltinStateMarker), std::end(BuiltinStateMarker));
	saved.push_back(builtinState);
	if (!WriteNandFile(NandStatesPath, saved.data(), saved.size()))
	{
		gprintf("Could not save System Menu hack settings");
		return false;
	}

	return true;
}
