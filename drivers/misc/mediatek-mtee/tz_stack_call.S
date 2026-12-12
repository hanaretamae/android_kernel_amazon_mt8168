/* SPDX-License-Identifier: GPL-2.0 */
/* Diagnostic variant of arm64 entry.S call_on_irq_stack.
 * x0 = argument, x1 = function, x2 = aligned stack top.
 * Caller disables preemption; IRQ state is restored while function runs.
 */
#include <linux/linkage.h>
#include <asm/assembler.h>

SYM_FUNC_START(mtee_stack_call_asm)
	save_and_disable_daif x9
	stp x29, x30, [sp, #-16]!
	mov x29, sp
	mov sp, x2
	restore_irq x9
	blr x1
	save_and_disable_daif x9
	mov sp, x29
	ldp x29, x30, [sp], #16
	restore_irq x9
	ret
SYM_FUNC_END(mtee_stack_call_asm)
