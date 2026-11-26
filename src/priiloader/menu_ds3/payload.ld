/* SPDX-License-Identifier: GPL-2.0-only */
/* Stock SDK entry points for the 4.3U menu (v513). */
ENTRY(RegisterHook)
PROVIDE(memcpy = 0x81330230);
PROVIDE(memset = 0x81330334);
PROVIDE(MenuHidConnectInd = 0x815a8874);
PROVIDE(MenuConnectRsp = 0x815aa9e8);
PROVIDE(MenuConfigReq = 0x815aab78);
PROVIDE(MenuConfigRsp = 0x815aac30);
PROVIDE(MenuDisconnectReq = 0x815aad00);
PROVIDE(MenuDisconnectRsp = 0x815aada4);
PROVIDE(MenuDataWrite = 0x815aae48);
PROVIDE(MenuWpadProbe = 0x8157aa24);
PROVIDE(MenuGetBuffer = 0x8158f0dc);
PROVIDE(MenuFreeBuffer = 0x8158f364);
PROVIDE(MenuDisableInterrupts = 0x81530884);
PROVIDE(MenuRestoreInterrupts = 0x815308ac);
PROVIDE(MenuGetTime = 0x81535c80);
PROVIDE(MenuLinkConnectionRequest = 0x815ac630);
PROVIDE(MenuConnectingAddress = 0x81171ccc);
PROVIDE(MenuConnectingClass = 0x81171cd2);

SECTIONS
{
	. = 0x812fc000;
	.payload : {
		KEEP(*(.payload_header))
		*(.text .text.*)
		*(.rodata .rodata.*)
		*(.data .data.*)
		. = ALIGN(8);
		*(.bss .bss.* COMMON)
		/* Keep zero-filled state in the bytes copied at boot. */
		BYTE(0)
		. = ALIGN(32);
	}
	/DISCARD/ : { *(.eh_frame*) *(.comment) *(.note*) }
	ASSERT(SIZEOF(.payload) <= 0x1f00, "Menu DS3 payload exceeds reserved space")
}
