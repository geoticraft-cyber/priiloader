/* SPDX-License-Identifier: GPL-2.0-only */
.section .payload_header,"awx",@progbits
.balign 4
.long 0x44533331
.long RegisterHook
.long ReadHook
.globl MenuDs3Address
MenuDs3Address:
.space 8
.globl MenuRegister
.type MenuRegister,@function
MenuRegister:
nop
nop
.globl MenuKpadRead
.type MenuKpadRead,@function
MenuKpadRead:
nop
nop
.long MenuVideoHook
.long MenuSdGridHook
.long ControllerProbeHook
.globl MenuOptions
MenuOptions:
.space 52
.long 0, 0
.long ConnectionRequestHook
.long SecurityAccessHook
.globl MenuConnectionRequest
.type MenuConnectionRequest,@function
MenuConnectionRequest:
nop
nop
.globl MenuSecurityAccess
.type MenuSecurityAccess,@function
MenuSecurityAccess:
nop
nop
.globl MenuVideoFlags
MenuVideoFlags:
.long 0
.long WudSecurityHook
.globl MenuWudSecurity
.type MenuWudSecurity,@function
MenuWudSecurity:
nop
nop

/* Header offsets match MenuBootPayload; all hooks preserve the caller's LR. */
.long MenuPixelFormatHook
.long MenuDitherHook
.long MenuPokeDitherHook
MenuPixelFormatStub:
nop
nop
MenuDitherStub:
nop
nop
MenuPokeDitherStub:
nop
nop

.section .text,"ax",@progbits
MenuPixelFormatHook:
li 3,0 /* GX_PF_RGB8_Z24 */
li 4,0 /* GX_ZC_LINEAR */
b MenuPixelFormatStub
MenuDitherHook:
li 3,0 /* GX_FALSE */
b MenuDitherStub
MenuPokeDitherHook:
li 3,0 /* GX_FALSE */
b MenuPokeDitherStub
