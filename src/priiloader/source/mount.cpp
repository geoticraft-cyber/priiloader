/*

priiloader(preloader mod) - A tool which allows to change the default boot up sequence on the Wii console

Copyright (C) 2013-2019  DacoTaco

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
#include <stdarg.h>
#include <unistd.h>
#include <string.h>
#include <sys/param.h>
#include <atomic>

#include <gccore.h>

#include "mount.h"
#include "settings.h"
#include "gecko.h"

#define SD_UNMOUNTPOINT "sd:"
#define USB_UNMOUNTPOINT "usb:"
#define NAND_MOUNTPOINT ""

using namespace std;

static constexpr char SD_MOUNTPOINT[] = "sd";
static constexpr char USB_MOUNTPOINT[] = "usb";
static constexpr char FAT_MOUNTPOINT[] = "fat";
static atomic<const char*> __mountPoint{SD_MOUNTPOINT};
static atomic<mountChangedCallback> __pollCallback{nullptr};
static bool _init = false;
static u8 notMountableFlag = 0;
static atomic<bool> _sdMounted{false};
static atomic<bool> _usbMounted{false};
static lwp_t mnt_thread_handle = LWP_THREAD_NULL;
static atomic<bool> quit_thread{false};

//this tells libdvm to not mount usb automatically, because they can be *very* slow in mounting...
unsigned g_dvmOgcUsbMount = 0;

void _pollMount(void)
{
	const u8 oldFlags = GetMountedFlags();

	//sd card removed?
	if (_sdMounted && !__io_wiisd.isInserted())
	{
		fatUnmount(SD_UNMOUNTPOINT);
		gprintf("SD: Unmounted");
		__io_wiisd.shutdown();
		_sdMounted = false;
	}

	//or usb removed?
	if (_usbMounted && __io_usbstorage.startup() && !__io_usbstorage.isInserted())
	{
		fatUnmount(USB_UNMOUNTPOINT);
		_usbMounted = false;
		gprintf("USB: Unmounted");
	}

	//check sd it we can mount it?
	if (!_sdMounted && __io_wiisd.startup() && __io_wiisd.isInserted() && !(notMountableFlag & StorageDevice::SD))
	{
		if (fatMountSimple(SD_MOUNTPOINT, &__io_wiisd))
		{
			_sdMounted = true;
			gprintf("SD: Mounted");
		}
		else
		{
			notMountableFlag |= StorageDevice::SD;
			gprintf("SD: Failed to mount");
		}
	}

	//or can we mount usb?
	if (__io_usbstorage.startup() && __io_usbstorage.isInserted() && !_usbMounted && !(notMountableFlag & StorageDevice::USB))
	{
		if (fatMountSimple(USB_MOUNTPOINT, &__io_usbstorage))
		{
			_usbMounted = true;
			gprintf("USB: Mounted");
		}
		else
		{
			notMountableFlag |= StorageDevice::USB;
			gprintf("USB: Failed to mount");
		}
	}

	//check not mountable flags
	if (notMountableFlag > 0)
	{
		if ((notMountableFlag & StorageDevice::USB) && !__io_usbstorage.isInserted())
		{
			notMountableFlag &= ~StorageDevice::USB;
			gdprintf("USB: NM Flag Reset");
			__io_usbstorage.shutdown();
		}
		if ((notMountableFlag & StorageDevice::SD) && !__io_wiisd.isInserted())
		{
			//not needed for SD yet but just to be on the safe side
			notMountableFlag &= ~StorageDevice::SD;
			gdprintf("SD: NM Flag Reset");
			__io_wiisd.shutdown();
		}
	}

	const char* oldMountPoint = __mountPoint.load();
	const char* mountPoint = oldMountPoint;

	//verify settings and set mountPoint
	switch (settings ? settings->PreferredMountPoint : MOUNT_AUTO)
	{
		case MOUNT_USB:
			if (_usbMounted)
				mountPoint = USB_MOUNTPOINT;
			break;
		case MOUNT_SD:
		case MOUNT_AUTO:
		default:
			if (_sdMounted)
				mountPoint = SD_MOUNTPOINT;
			else if (_usbMounted)
				mountPoint = USB_MOUNTPOINT;
			else
				mountPoint = FAT_MOUNTPOINT;
			break;
	}

	//something changed, notify client?
	__mountPoint.store(mountPoint);
	if (oldMountPoint != mountPoint)
		gprintf("Mount switch to %s", mountPoint);
	if (oldMountPoint != mountPoint || oldFlags != GetMountedFlags())
	{
		const auto callback = __pollCallback.load();
		if (callback)
			callback(_sdMounted, _usbMounted);
	}
}

void* _mountThread(void* args)
{
	while (!quit_thread)
	{
		_pollMount();
		usleep(50000);
	}

	return 0;
}
void InitMounts(mountChangedCallback callback)
{
	if(__pollCallback == NULL && callback != NULL)
		__pollCallback = callback;

	if (_init)
		return;

	quit_thread = false;
	_init = LWP_CreateThread(&mnt_thread_handle, _mountThread, NULL, NULL, 16 * 1024, 50) >= 0;
}

void ShutdownMounts()
{
	if (!_init)
		return;

	// Let an in-flight mount finish before unmounting either device.
	quit_thread = true;
	if (mnt_thread_handle != LWP_THREAD_NULL) 
		LWP_JoinThread(mnt_thread_handle, NULL);
	mnt_thread_handle = LWP_THREAD_NULL;

	//unmount devices
	if (_sdMounted)
		fatUnmount(SD_UNMOUNTPOINT);
	_sdMounted = false;
	__io_wiisd.shutdown();

	if (_usbMounted)
		fatUnmount(USB_UNMOUNTPOINT);
	_usbMounted = false;
	__io_usbstorage.shutdown();

	__pollCallback = NULL;
	notMountableFlag = 0;
	_init = false;
}

u8 GetMountedFlags()
{
	u8 flags = 0;

	if (_sdMounted)
		flags |= StorageDevice::SD;

	if (_usbMounted)
		flags |= StorageDevice::USB;

	return flags;
}

string BuildPath(const char* path, StorageDevice device)
{
	string output;
	string semiColon;
	string backslash;
	string mountPoint;
	u32 inputLen = 0;
	const u32 maxInputLen = (MAXPATHLEN + NAME_MAX) - 10;

	if (path == NULL)
		return output;
	
	inputLen = strnlen(path, maxInputLen);
	if (inputLen == 0 || inputLen >= maxInputLen)
		return output;

	//add semicolon or backslash to the path if needed
	semiColon = (path[0] == ':') ? "" : ":";
	backslash = (path[0] == '/' || path[1] == '/') ? "" : "/";
	switch (device)
	{
		case StorageDevice::NAND:
			mountPoint = NAND_MOUNTPOINT;
			semiColon = "";
			break;
		case StorageDevice::USB:
			mountPoint = USB_MOUNTPOINT;
			break;
		case StorageDevice::SD:
			mountPoint = SD_MOUNTPOINT;
			break;
		case StorageDevice::Auto:
		default:
		{
			mountPoint = __mountPoint.load();
			break;
		}
	}

	// "sd" + ":" + "/" + path
	output = mountPoint + semiColon + backslash + path;
	return output;
}
