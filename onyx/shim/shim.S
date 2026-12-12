// SPDX-License-Identifier: GPL-2.0
//
// Relocation shim for booting a recent arm64 kernel from the stock onyx LK
// (docs/PORTING_PLAN.md, Step G1-c). It looks like an old arm64 Image
// (text_offset 0x80000), so LK can load it where it loads the stock kernel
// (0x40080000). Kernels since 5.8 have text_offset 0 and must start on a
// 2 MiB boundary (Documentation/arch/arm64/booting.rst), so the shim copies
// the real Image that follows it (at PAYLOAD_OFF) to the next 2 MiB boundary
// and enters it with x0 (the DTB) unchanged.
//
// Entered with the MMU off (data accesses are Device memory: keep them
// aligned). Build-time symbols: PAYLOAD_SIZE (multiple of 16), IMAGE_SIZE.

	.text
	.globl	_start
_start:
	b	entry			// code0
	.long	0			// code1
	.quad	0x80000			// text_offset
	.quad	IMAGE_SIZE		// image_size
	.quad	0xa			// flags: LE, 4K pages, anywhere
	.quad	0, 0, 0			// res2-4
	.ascii	"ARM\x64"		// magic
	.long	0			// res5

entry:
	adr	x4, _start
	add	x5, x4, #PAYLOAD_OFF	// source
	// destination: next 2 MiB boundary strictly above _start
	add	x6, x4, #0x200000
	and	x6, x6, #~0x1fffff
	ldr	x7, =PAYLOAD_SIZE

	// The destination is above the source and the ranges overlap:
	// copy backwards, 16 bytes at a time.
	add	x8, x5, x7		// source end
	add	x9, x6, x7		// destination end
1:	ldp	x10, x11, [x8, #-16]!
	stp	x10, x11, [x9, #-16]!
	cmp	x8, x5
	b.hi	1b

	dsb	sy
	ic	iallu
	dsb	sy
	isb

	mov	x1, xzr
	mov	x2, xzr
	mov	x3, xzr
	br	x6

	.ltorg
	.balign	16
