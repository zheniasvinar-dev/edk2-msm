_Head:
	/* Set _Entry address */
	adr	x1, _Payload

	/* Jump to the real code */
	b	_Start

	/* Fake Linux kernel header */

_StackBase0: //has to be 0 on some devices
	/* Text Offset */
	.quad 0

_StackSize0:
	/* Image Size */
	.quad 0

	/* Flags */
	.quad 0

	/* Reserved */
	.quad 0

	/* Reserved */
	.quad 0

	/* Reserved */
	.quad 0

	/* ARM64 Magic */
	.ascii "ARM\x64"

	/* Reserved */
	.long 0

	.ascii "EDK2-MSM"

_StackBase:
	/* Text Offset */
	.quad UEFI_BASE

_StackSize:
	/* Image Size */
	.quad UEFI_SIZE

_Start:

#ifdef LAUREL_ENTRY_PROBE
	/* Mi A3 entry-only probe. Resources verified in the device DT and
	 * msm-poweroff.c. Does not touch flash or enter UEFI. */
	movz w9, #0
	movk w9, #0x5c00, lsl #16
	mov w10, #1560
_LaurelClearRow:
	mov w11, #180
_LaurelClearPixels:
	stp xzr, xzr, [x9], #16
	subs w11, w11, #1
	b.ne _LaurelClearPixels
	subs w10, w10, #1
	b.ne _LaurelClearRow
	movz w9, #0
	movk w9, #0x5c00, lsl #16
	mov x12, #-1
	mov w10, #64
_LaurelWhiteRow:
	mov w11, #180
_LaurelWhitePixels:
	stp x12, x12, [x9], #16
	subs w11, w11, #1
	b.ne _LaurelWhitePixels
	subs w10, w10, #1
	b.ne _LaurelWhiteRow
	dsb sy
	mov w12, #4
_LaurelDelayOuter:
	movz w11, #0x0800, lsl #16
_LaurelDelay:
	subs w11, w11, #1
	b.ne _LaurelDelay
	subs w12, w12, #1
	b.ne _LaurelDelayOuter
	/* Normal reboot-to-bootloader IMEM reason, followed by PSCI reset. */
	movz w9, #0x565c
	movk w9, #0x0c12, lsl #16
	movz w10, #0x5500
	movk w10, #0x7766, lsl #16
	str w10, [x9]
	dsb sy
	movz w0, #9
	movk w0, #0x8400, lsl #16
	mov x1, #0
	mov x2, #0
	mov x3, #0
	smc #0
	b _Dead
#endif
	mov	x4, x1
	ldr	x5, _StackBase
	cmp	x4, x5
	beq	_Entry
	ldr	x6,	_StackSize

_CopyLoop:
	ldp	x2, x3, [x4], #16
	stp	x2, x3, [x5], #16
	subs	x6, x6, #16
	b.ne	_CopyLoop
	ldr	x5, _StackBase

_Entry:
	br	x5

_Dead:
	/* We should never get here */
	b	_Dead

.text
.align 4

_Payload:
	/* Your code will get ran right after this binary */
