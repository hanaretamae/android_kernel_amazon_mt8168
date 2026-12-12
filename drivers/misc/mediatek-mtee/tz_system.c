/*
 * Copyright (C) 2015 MediaTek Inc.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details.
 */


#include <linux/module.h>
#include "tz_linear_stack.h"
#include "tz_smc_alias.h"
#include <linux/smp.h>
#include <linux/arm-smccc.h>
#include <linux/irqflags.h>
#include <linux/preempt.h>
#include <linux/io.h>
#include <linux/types.h>
#include <linux/mm.h>
#include <linux/slab.h>
#include <linux/of.h>
#include <linux/of_reserved_mem.h>
#include <linux/sizes.h>
#include <linux/semaphore.h>
#include <linux/bitops.h>
#include <asm/cacheflush.h>
#include <linux/vmalloc.h>
#include <linux/delay.h>
#include <linux/kthread.h>
#include <linux/uaccess.h>
#include <linux/completion.h>
#include <linux/sched/task_stack.h>
#include <linux/wait.h>

#include "tz_cross/trustzone.h"
#include "tz_cross/ta_system.h"
#include "trustzone/kree/system.h"
#include "kree_int.h"
#include "sys_ipc.h"
#include "kree/mem.h"


#define ARM_SMC_CALLING_CONVENTION

static int KREE_ServPuts(u32 op, u8 param[REE_SERVICE_BUFFER_SIZE]);
static int KREE_ServUSleep(u32 op, u8 param[REE_SERVICE_BUFFER_SIZE]);
static int tz_ree_service(u32 op, u8 param[REE_SERVICE_BUFFER_SIZE]);
static int KREE_ServThread_Create(u32 op,
					u8 uparam[REE_SERVICE_BUFFER_SIZE]);

static const KREE_REE_Service_Func ree_service_funcs[] = {
	0,
	KREE_ServPuts,
	KREE_ServUSleep,
	KREE_ServMutexCreate,
	KREE_ServMutexDestroy,
	KREE_ServMutexLock,
	KREE_ServMutexUnlock,
	KREE_ServMutexTrylock,
	KREE_ServMutexIslock,
	KREE_ServSemaphoreCreate,
	KREE_ServSemaphoreDestroy,
	KREE_ServSemaphoreDown,
	KREE_ServSemaphoreDownTimeout,
	KREE_ServSemaphoreDowntrylock,
	KREE_ServSemaphoreUp,
#if 0
	KREE_ServWaitqCreate,
	KREE_ServWaitqDestroy,
	KREE_ServWaitqWaitevent,
	KREE_ServWaitqWaiteventTimeout,
	KREE_ServWaitqWakeup,
#endif
	KREE_ServRequestIrq,
	KREE_ServEnableIrq,
	KREE_ServEnableClock,
	KREE_ServDisableClock,
	KREE_ServThread_Create,

	KREE_ServSemaphoreDownInterruptible,
	NULL,
	NULL,
	KREE_ServPMGet,
	KREE_ServPMPut,
};

#define ree_service_funcs_num \
	(ARRAY_SIZE(ree_service_funcs))

#define SMC_UNK 0xffffffff
#define SMC_MTEE_SERVICE_CALL (0x72000008)

/*
 * The TEE is handed kernel virtual addresses (the parameter array, the REE
 * service buffer, MEM parameter buffers) and translates them itself. The
 * vendor 4.14 kernel had them on the stack, which is vmap'd here; keep them
 * in the linear map (kmalloc).
 */
struct tz_call_buf {
	union MTEEC_PARAM param[4];
	u64 ree[REE_SERVICE_BUFFER_SIZE / sizeof(u64)];
};

/*
 * One MTEE service call. The TEE gets the parameter array (x4) and a buffer
 * for REE service requests (x5), and returns with x1 != 0 while it needs a
 * REE service (x2 is the service, its parameters are in the buffer); the call
 * is then resumed. The result is in x3. x4-x17 are not preserved by the TEE
 * (SMCCC 1.0).
 */
static bool trace_smc = IS_ENABLED(CONFIG_MTK_MTEE_EARLY_DIAGNOSTIC);
module_param(trace_smc, bool, 0644);
MODULE_PARM_DESC(trace_smc, "Log the first eight SMC responses per call");

/* Optional firmware ABI: physical address + a board-supplied legacy offset.
 * Only the kmalloc-backed SMC parameter and REE buffers are translated here.
 */
static unsigned long tee_va_offset;
module_param(tee_va_offset, ulong, 0644);
MODULE_PARM_DESC(tee_va_offset, "Legacy firmware VA offset for SMC buffers (0: native VA)");

static bool physical_buffers;
module_param(physical_buffers, bool, 0644);
MODULE_PARM_DESC(physical_buffers, "Pass physical SMC buffers when no legacy offset is set");

/* Diagnostic only for the untagged Cortex-A53 on onyx. Restore the
 * original TCR before callbacks or task scheduling. Keep IRQs enabled unless
 * explicitly testing the IRQ mask; onyx has no tagged kernel pointers.
 */
static bool disable_tbi1;
module_param(disable_tbi1, bool, 0644);
MODULE_PARM_DESC(disable_tbi1, "Diagnostic: clear TBI1 only during SMC on untagged onyx");

static bool mask_smc_irqs;
module_param(mask_smc_irqs, bool, 0644);
MODULE_PARM_DESC(mask_smc_irqs, "Diagnostic: mask IRQs during SMC without changing TBI1");

static bool set_ntwi;
module_param(set_ntwi, bool, 0444);
MODULE_PARM_DESC(set_ntwi, "Diagnostic: match stock SCTLR nTWI only during SMC");

static bool mask_smc_fiqs;
module_param(mask_smc_fiqs, bool, 0444);
MODULE_PARM_DESC(mask_smc_fiqs, "Diagnostic: mask only FIQ across SMC, preserving IRQ state");

static bool legacy_event_stream;
module_param(legacy_event_stream, bool, 0444);
MODULE_PARM_DESC(legacy_event_stream, "Diagnostic: use measured 4.14 CNTKCTL event interval across SMC");

static bool capture_registers;
module_param(capture_registers, bool, 0444);
MODULE_PARM_DESC(capture_registers, "Diagnostic: capture x0-x17, zero unused x8-x17 inputs");

/* Use the extended assembly wrapper only to load/store register state.
 * The function ID and x0-x7 inputs stay the same. This does not negotiate
 * SMCCC 1.2 or assume that caller-clobbered return registers have ABI meaning.
 */
static void mtee_raw_smc_direct(unsigned long a0, unsigned long a1, unsigned long a2,
			 unsigned long a3, unsigned long a4, unsigned long a5,
			 unsigned long a6, unsigned long a7, struct arm_smccc_res *res)
{
	struct arm_smccc_1_2_regs args = {
		.a0 = a0, .a1 = a1, .a2 = a2, .a3 = a3,
		.a4 = a4, .a5 = a5, .a6 = a6, .a7 = a7,
	};
	struct arm_smccc_1_2_regs out;
	static unsigned int captures;

	if (!capture_registers) {
		arm_smccc_smc(a0, a1, a2, a3, a4, a5, a6, a7, res);
		return;
	}
	arm_smccc_1_2_smc(&args, &out);
	res->a0 = out.a0;
	res->a1 = out.a1;
	res->a2 = out.a2;
	res->a3 = out.a3;
	if (trace_smc && captures < 8) {
		pr_info("mtee-regs: step=%u x4=%lx x5=%lx x6=%lx x7=%lx x8=%lx x9=%lx x10=%lx\n",
			captures, out.a4, out.a5, out.a6, out.a7, out.a8, out.a9, out.a10);
		pr_info("mtee-regs: step=%u x11=%lx x12=%lx x13=%lx x14=%lx x15=%lx x16=%lx x17=%lx\n",
			captures, out.a11, out.a12, out.a13, out.a14, out.a15, out.a16, out.a17);
		captures++;
	}
}

static bool linear_smc_stack;
module_param(linear_smc_stack, bool, 0444);
MODULE_PARM_DESC(linear_smc_stack, "Diagnostic: invoke SMC on a private linear stack (task context only)");

struct mtee_linear_call {
	unsigned long args[8];
	struct arm_smccc_res *result;
};

static void mtee_smc_linear_invoke(void *argument)
{
	struct mtee_linear_call *call = argument;
	unsigned long sp;
	static unsigned int traces;

	asm volatile("mov %0, sp" : "=r"(sp) : : "memory");
	if (trace_smc && traces < 8) {
		pr_info("mtee-linear-smc: sp=%lx linear=%d\n", sp,
			virt_addr_valid((void *)sp));
		traces++;
	}
	mtee_raw_smc_direct(call->args[0], call->args[1], call->args[2],
		call->args[3], call->args[4], call->args[5], call->args[6],
		call->args[7], call->result);
}

static void mtee_raw_smc(unsigned long a0, unsigned long a1, unsigned long a2,
			 unsigned long a3, unsigned long a4, unsigned long a5,
			 unsigned long a6, unsigned long a7, struct arm_smccc_res *res)
{
	struct mtee_linear_call call = {
		.args = { a0, a1, a2, a3, a4, a5, a6, a7 }, .result = res,
	};
	static bool reported;
	int ret;

	if (!linear_smc_stack) {
		mtee_raw_smc_direct(a0, a1, a2, a3, a4, a5, a6, a7, res);
		return;
	}
	ret = mtee_call_on_linear_stack(mtee_smc_linear_invoke, &call);
	if (ret) {
		/* No SMC was issued. Report transport failure, never success. */
		*res = (struct arm_smccc_res) {
			.a0 = SMC_UNK, .a3 = TZ_RESULT_ERROR_NOT_SUPPORTED,
		};
		if (!reported) {
			pr_warn("mtee-linear-smc: call rejected before SMC: %d\n", ret);
			reported = true;
		}
	}
}

static void mtee_smc(unsigned long a0, unsigned long a1, unsigned long a2,
		     unsigned long a3, unsigned long a4, unsigned long a5,
		     unsigned long a6, unsigned long a7, struct arm_smccc_res *res)
{
	unsigned long flags = 0, saved_tcr, active_tcr;
	unsigned long saved_daif = 0;
	unsigned long saved_cntkctl = 0, active_cntkctl;
	unsigned long saved_sctlr, active_sctlr;
	static bool logged;
	bool clear_tbi1 = disable_tbi1;
	bool mask_irqs = mask_smc_irqs;
	bool mask_fiqs = mask_smc_fiqs;
	bool use_legacy_event = legacy_event_stream;
	bool enable_ntwi = set_ntwi;

	if (!clear_tbi1 && !mask_irqs && !enable_ntwi && !mask_fiqs && !use_legacy_event) {
		mtee_raw_smc(a0, a1, a2, a3, a4, a5, a6, a7, res);
		return;
	}
	preempt_disable();
	if (mask_irqs)
		local_irq_save(flags);
	if (mask_fiqs) {
		asm volatile("mrs %0, daif" : "=r"(saved_daif));
		asm volatile("msr daifset, #1; isb" : : : "memory");
		if (trace_smc && !logged) {
			unsigned long observed_daif;

			asm volatile("mrs %0, daif" : "=r"(observed_daif));
			pr_info("mtee-smc: FIQ context DAIF=%lx/%lx\n", saved_daif, observed_daif);
		}
	}
	if (use_legacy_event) {
		asm volatile("mrs %0, cntkctl_el1" : "=r"(saved_cntkctl));
		/* EVNTI[7:4] only; preserve event enable/direction and all other bits. */
		active_cntkctl = (saved_cntkctl & ~0xf0UL) | 0xa0UL;
		asm volatile("msr cntkctl_el1, %0; isb" : : "r"(active_cntkctl) : "memory");
		if (trace_smc && !logged) {
			unsigned long observed_cntkctl;

			asm volatile("mrs %0, cntkctl_el1" : "=r"(observed_cntkctl));
			pr_info("mtee-smc: event context CNTKCTL=%lx/%lx\n", saved_cntkctl, observed_cntkctl);
		}
	}
	asm volatile("mrs %0, tcr_el1" : "=r"(saved_tcr));
	active_tcr = clear_tbi1 ? saved_tcr & ~(1UL << 38) : saved_tcr;
	asm volatile("mrs %0, sctlr_el1" : "=r"(saved_sctlr));
	active_sctlr = enable_ntwi ? saved_sctlr | (1UL << 16) : saved_sctlr;
	asm volatile("msr tcr_el1, %0; isb" : : "r"(active_tcr) : "memory");
	asm volatile("msr sctlr_el1, %0; isb" : : "r"(active_sctlr) : "memory");
	if (trace_smc && !logged) {
		unsigned long observed_tcr, observed_sctlr;

		asm volatile("mrs %0, tcr_el1" : "=r"(observed_tcr));
		asm volatile("mrs %0, sctlr_el1" : "=r"(observed_sctlr));
		pr_info("mtee-smc: context TCR=%lx/%lx SCTLR=%lx/%lx\n",
			saved_tcr, observed_tcr, saved_sctlr, observed_sctlr);
		logged = true;
	}
	mtee_raw_smc(a0, a1, a2, a3, a4, a5, a6, a7, res);
	asm volatile("msr sctlr_el1, %0; isb" : : "r"(saved_sctlr) : "memory");
	asm volatile("msr tcr_el1, %0; isb" : : "r"(saved_tcr) : "memory");
	if (use_legacy_event)
		asm volatile("msr cntkctl_el1, %0; isb" : : "r"(saved_cntkctl) : "memory");
	if (mask_fiqs)
		asm volatile("msr daif, %0; isb" : : "r"(saved_daif) : "memory");
	if (mask_irqs)
		local_irq_restore(flags);
	preempt_enable();
}

/*
 * The defaults below are the settings the onyx TEE (Fire OS 7, 4.14 ABI)
 * works with on this kernel: REE and parameter buffers on the task stack,
 * passed at their legacy VAs, REE services served from the shadow page
 * (second memory-region of the mediatek,mtee node), IRQ-context calls via
 * the high page, and four call workers (docs/PORTING_PLAN.md, tests 161 to
 * 391, where they were passed on the command line). The parameters stay
 * for diagnosis; the checks in tz_service_call() refuse inconsistent sets.
 */
static bool vmalloc_buffers;
module_param(vmalloc_buffers, bool, 0444);
MODULE_PARM_DESC(vmalloc_buffers, "Diagnostic: use mapped vmalloc SMC buffers (native VA only)");

static bool alias_buffers;
module_param(alias_buffers, bool, 0444);
MODULE_PARM_DESC(alias_buffers, "Diagnostic: owned legacy VA mapping for SYS_INIT buffers");

static bool stack_ree = true;
module_param(stack_ree, bool, 0444);
MODULE_PARM_DESC(stack_ree, "Diagnostic: REE buffer on the current task stack (native VA only)");

static unsigned int stack_ree_bias = 8;
module_param(stack_ree_bias, uint, 0444);
MODULE_PARM_DESC(stack_ree_bias, "Diagnostic: 0 or 8 byte REE offset in an aligned task-stack allocation");

static bool stack_params = true;
module_param(stack_params, bool, 0444);
MODULE_PARM_DESC(stack_params, "Diagnostic: parameter array on current task stack (native VA only)");

static bool legacy_stack_va = true;
module_param(legacy_stack_va, bool, 0444);
MODULE_PARM_DESC(legacy_stack_va, "Diagnostic: encode actual stack-buffer PA as legacy VA (does not create mappings)");

static bool stack_mem_payloads = true;
module_param(stack_mem_payloads, bool, 0444);
MODULE_PARM_DESC(stack_mem_payloads, "Diagnostic: bounded 128-byte MEM payloads on the aliased task stack");

static bool legacy_params_only = true;
module_param(legacy_params_only, bool, 0444);
MODULE_PARM_DESC(legacy_params_only, "Diagnostic: legacy parameter/UUID alias with native REE address");

static bool map_legacy_stack = true;
module_param(map_legacy_stack, bool, 0444);
MODULE_PARM_DESC(map_legacy_stack, "Diagnostic: pin/map the shared stack page at its legacy VA (requires legacy_stack_va)");

static bool mtee_diag_phys(const void *buffer, phys_addr_t *physical)
{
	struct page *page;

	if (virt_addr_valid(buffer)) {
		*physical = virt_to_phys(buffer);
		return true;
	}
	if (!is_vmalloc_addr(buffer))
		return false;
	page = vmalloc_to_page(buffer);
	if (!page)
		return false;
	*physical = page_to_phys(page) + offset_in_page(buffer);
	return true;
}

static void mtee_trace_buffer(const char *label, const void *buffer)
{
	phys_addr_t physical;

	if (!mtee_diag_phys(buffer, &physical)) {
		pr_info("mtee-buffer: %s va=%lx unresolved\n", label, (unsigned long)buffer);
		return;
	}
	pr_info("mtee-buffer: %s va=%lx pa=%llx legacy=%llx\n", label,
		(unsigned long)buffer, (unsigned long long)physical,
		(unsigned long long)(physical + 0xffffffbfc0000000ULL));
}

static unsigned long mtee_smc_address(const void *buffer)
{
	if (!tee_va_offset && !physical_buffers)
		return (unsigned long)buffer;
	return (unsigned long)virt_to_phys(buffer) + tee_va_offset;
}

/* Read only active session fields; never dump unused stack/padding bytes. */
static void mtee_trace_session_input(u32 handle, u32 op, u32 types,
				     const union MTEEC_PARAM *param)
{
	const void *uuid;
	u32 size;

	if (handle != MTEE_SESSION_HANDLE_SYSTEM ||
	    op != TZCMD_SYS_SESSION_CREATE || (types & 0xff) != TZPT_MEM_INPUT)
		return;
	if (!param)
		return;
	uuid = param[0].mem.buffer;
	size = param[0].mem.size;
	pr_info("mtee-input: types=%x param_bytes=%zu union_bytes=%zu buffer_offset=%zu size_offset=%zu value_a_offset=%zu value_b_offset=%zu\n",
		types, 4 * sizeof(*param), sizeof(*param),
		offsetof(union MTEEC_PARAM, mem.buffer),
		offsetof(union MTEEC_PARAM, mem.size),
		offsetof(union MTEEC_PARAM, value.a),
		offsetof(union MTEEC_PARAM, value.b));
	pr_info("mtee-input: param=%lx uuid=%lx size=%u\n",
		(unsigned long)param, (unsigned long)uuid, size);
	/* A session UUID is 36 characters plus its terminating NUL. */
	if (uuid && size == 37)
		pr_info("mtee-input: uuid_bytes=%37phN\n", uuid);
}

#define MTEE_STACK_MEM_CAPACITY 128

struct mtee_mem_bounce {
	void *original;
	u32 size;
	u32 type;
	bool used;
};

static u32 mtee_mem_bounce_prepare(union MTEEC_PARAM *param, u32 type,
				 struct mtee_mem_bounce *bounce, u8 *storage)
{
	bounce->used = false;
	if (!param->mem.size) {
		bounce->original = param->mem.buffer;
		bounce->size = 0;
		bounce->type = type;
		bounce->used = true;
		return TZ_RESULT_SUCCESS;
	}
	if (!param->mem.buffer)
		return TZ_RESULT_ERROR_BAD_PARAMETERS;
	if (param->mem.size > MTEE_STACK_MEM_CAPACITY)
		return TZ_RESULT_ERROR_NOT_SUPPORTED;
	bounce->original = param->mem.buffer;
	bounce->size = param->mem.size;
	bounce->type = type;
	if (type == TZPT_MEM_OUTPUT)
		memset(storage, 0, bounce->size);
	else
		memcpy(storage, bounce->original, bounce->size);
	param->mem.buffer = storage;
	bounce->used = true;
	return TZ_RESULT_SUCCESS;
}

static void mtee_mem_bounce_finish(union MTEEC_PARAM *param,
				   const struct mtee_mem_bounce *bounce)
{
	u32 copied;

	if (!bounce->used)
		return;
	copied = param->mem.size < bounce->size ? param->mem.size : bounce->size;
	if (copied && bounce->type != TZPT_MEM_INPUT)
		memcpy(bounce->original, param->mem.buffer, copied);
	param->mem.buffer = bounce->original;
}

/*
 * Diagnostic: the REE service buffer in a page above 2 GiB, from the
 * "memory-region" of the mediatek,mtee node, handed to the TEE at its
 * legacy (4.14 linear) VA. The page is in the 6.18 linear map, so the
 * kernel uses it directly. It is split into REE_SERVICE_BUFFER_SIZE slots,
 * one per concurrent call (a call sleeps in REE services such as
 * semaphore down, so a slot cannot be per CPU).
 */
#define MTEE_HIGH_REE_MIN_PA 0x80000000ULL
#define MTEE_HIGH_REE_END_PA 0x100000000ULL
#define MTEE_HIGH_REE_SLOTS (PAGE_SIZE / REE_SERVICE_BUFFER_SIZE)
#define MTEE_LEGACY_VA_OFFSET 0xffffffbfc0000000ULL

static bool high_ree;
module_param(high_ree, bool, 0444);
MODULE_PARM_DESC(high_ree, "Diagnostic: REE buffer in the reserved high page at its legacy VA (requires legacy_params_only)");

/*
 * Diagnostic: keep the high REE slot coherent with memory around each SMC,
 * in case the TEE maps normal-world memory non-cacheable: write back and
 * drop the kernel's lines before entering the TEE, drop them again before
 * the kernel reads what the TEE wrote.
 */
static bool high_ree_flush;
module_param(high_ree_flush, bool, 0444);
MODULE_PARM_DESC(high_ree_flush, "Diagnostic: clean/invalidate the high REE slot to PoC around each SMC");

static void mtee_high_ree_to_tee(const void *slot)
{
	unsigned long start = (unsigned long)slot;

	dcache_clean_inval_poc(start, start + REE_SERVICE_BUFFER_SIZE);
}

static void mtee_high_ree_from_tee(const void *slot)
{
	unsigned long start = (unsigned long)slot;

	dcache_inval_poc(start, start + REE_SERVICE_BUFFER_SIZE);
}

/*
 * Diagnostic: also map the high page at its legacy VA in the normal-world
 * page tables (test 158 passed that VA unmapped). Unlike the alias helper,
 * the VA may be in the vmalloc window (PA >= 0xc0000000); an existing
 * mapping is never replaced.
 */
static bool high_ree_map;
module_param(high_ree_map, bool, 0444);
MODULE_PARM_DESC(high_ree_map, "Diagnostic: map the high REE page at its legacy VA (any kernel VA window)");

static struct vm_struct *mtee_high_map_area;

static int mtee_high_ree_map_legacy(phys_addr_t base)
{
	unsigned long address = (unsigned long)(base + MTEE_LEGACY_VA_OFFSET);
	struct page *page = pfn_to_page(PHYS_PFN(base));
	int ret;

	if (address < MODULES_VADDR || address > VMALLOC_END - 2 * PAGE_SIZE)
		return -ERANGE;
	mtee_high_map_area = __get_vm_area_caller(PAGE_SIZE, VM_MAP, address,
			address + 2 * PAGE_SIZE, __builtin_return_address(0));
	if (!mtee_high_map_area)
		return -ENOMEM;
	if ((unsigned long)mtee_high_map_area->addr != address) {
		ret = -EADDRNOTAVAIL;
		goto fail;
	}
	ret = vmap_pages_range(address, address + PAGE_SIZE, PAGE_KERNEL, &page, PAGE_SHIFT);
	if (ret)
		goto fail;
	if (vmalloc_to_page((void *)address) != page) {
		ret = -EFAULT;
		goto fail;
	}
	pr_info("mtee-high-ree: mapped pa=%llx at va=%lx\n", (unsigned long long)base, address);
	return 0;
fail:
	free_vm_area(mtee_high_map_area);
	mtee_high_map_area = NULL;
	return ret;
}

static DEFINE_MUTEX(mtee_high_ree_setup_lock);
static DEFINE_SPINLOCK(mtee_high_ree_lock);
static struct semaphore mtee_high_ree_free =
	__SEMAPHORE_INITIALIZER(mtee_high_ree_free, MTEE_HIGH_REE_SLOTS);
static unsigned long mtee_high_ree_used;
/*
 * Diagnostic: start the slots this many bytes into the high page (a multiple
 * of 8), e.g. 0x618 like the vmapped stack buffer whose legacy address the
 * TEE accepted. Fewer slots fit after a bias.
 */
static unsigned int high_ree_bias;
module_param(high_ree_bias, uint, 0444);
MODULE_PARM_DESC(high_ree_bias, "Diagnostic: byte offset of the first high REE slot in its page");
static unsigned int mtee_high_ree_slots = MTEE_HIGH_REE_SLOTS;

/*
 * Diagnostic: tests 117-154 accepted the REE buffer only while it was on the
 * calling task's stack, 0x438 bytes below SP (4.14: linear stack; 6.18: the
 * vmapped stack, whose legacy-formula PA is the wrong page). Map the high
 * page at its legacy VA as well, and make each SMC with SP inside that alias:
 * slot i has its REE buffer at 8 + i * 0x480 and SP 0x438 above it, the same
 * offsets as the 6.18 vmapped stack in tests 122-150. Only the SMC
 * instruction runs on the alias, with IRQs masked; no C code uses it.
 */
#define MTEE_ALIAS_STACK_STRIDE 0x480
#define MTEE_ALIAS_STACK_REE 0x8
#define MTEE_ALIAS_STACK_SP 0x438
#define MTEE_ALIAS_STACK_SLOTS \
	((PAGE_SIZE - MTEE_ALIAS_STACK_REE - MTEE_ALIAS_STACK_SP) / MTEE_ALIAS_STACK_STRIDE + 1)

static bool alias_smc_stack;
module_param(alias_smc_stack, bool, 0444);
MODULE_PARM_DESC(alias_smc_stack, "Diagnostic: SMC with SP on the legacy-VA alias of the high REE page (requires high_ree)");

static struct mtee_smc_alias mtee_high_alias;

static unsigned long mtee_alias_stack_ree_offset(unsigned int slot)
{
	return MTEE_ALIAS_STACK_REE + slot * MTEE_ALIAS_STACK_STRIDE;
}

/* SMCCC 1.0: x0-x17 may change; x18-x30 and SP are preserved by EL3. */
static void mtee_smc_on_stack(unsigned long a0, unsigned long a1, unsigned long a2,
			      unsigned long a3, unsigned long a4, unsigned long a5,
			      unsigned long sp, struct arm_smccc_res *res)
{
	register unsigned long x0 asm("x0") = a0;
	register unsigned long x1 asm("x1") = a1;
	register unsigned long x2 asm("x2") = a2;
	register unsigned long x3 asm("x3") = a3;
	register unsigned long x4 asm("x4") = a4;
	register unsigned long x5 asm("x5") = a5;
	register unsigned long x6 asm("x6") = 0;
	register unsigned long x7 asm("x7") = 0;
	unsigned long flags;

	local_irq_save(flags);
	asm volatile("mov x19, sp\n\t"
		     "mov sp, %[sp]\n\t"
		     "smc #0\n\t"
		     "mov sp, x19"
		     : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3),
		       "+r"(x4), "+r"(x5), "+r"(x6), "+r"(x7)
		     : [sp] "r"(sp)
		     : "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15",
		       "x16", "x17", "x19", "memory");
	local_irq_restore(flags);
	res->a0 = x0;
	res->a1 = x1;
	res->a2 = x2;
	res->a3 = x3;
}
static phys_addr_t mtee_high_ree_base;

static bool mtee_high_ree_range_ok(phys_addr_t base, phys_addr_t size)
{
	return base >= MTEE_HIGH_REE_MIN_PA && PAGE_ALIGNED(base) &&
	       size >= PAGE_SIZE && base + PAGE_SIZE <= MTEE_HIGH_REE_END_PA;
}

static int mtee_high_ree_setup(void)
{
	struct device_node *node, *region = NULL;
	struct reserved_mem *rmem = NULL;
	int ret = 0;

	mutex_lock(&mtee_high_ree_setup_lock);
	if (mtee_high_ree_base)
		goto out;
	node = of_find_compatible_node(NULL, NULL, "mediatek,mtee");
	if (node)
		region = of_parse_phandle(node, "memory-region", 0);
	of_node_put(node);
	if (region)
		rmem = of_reserved_mem_lookup(region);
	of_node_put(region);
	if (!rmem || !mtee_high_ree_range_ok(rmem->base, rmem->size) ||
	    !pfn_valid(PHYS_PFN(rmem->base))) {
		pr_info("mtee-high-ree: no usable memory-region\n");
		ret = -ENODEV;
		goto out;
	}
	if (high_ree_bias % 8 || high_ree_bias > PAGE_SIZE - REE_SERVICE_BUFFER_SIZE) {
		pr_info("mtee-high-ree: bad bias %u\n", high_ree_bias);
		ret = -EINVAL;
		goto out;
	}
	/* No slot has been handed out yet: setup runs once, before any get. */
	mtee_high_ree_slots = (PAGE_SIZE - high_ree_bias) / REE_SERVICE_BUFFER_SIZE;
	if (alias_smc_stack) {
		int mapped;

		if (high_ree_bias) {
			ret = -EINVAL;
			goto out;
		}
		mapped = mtee_alias_map_existing(&mtee_high_alias,
						 pfn_to_page(PHYS_PFN(rmem->base)));
		if (mapped) {
			pr_info("mtee-high-ree: alias map failed %d\n", mapped);
			ret = mapped;
			goto out;
		}
		if ((unsigned long)mtee_high_alias.address !=
		    (unsigned long)(rmem->base + MTEE_LEGACY_VA_OFFSET)) {
			mtee_alias_free(&mtee_high_alias);
			ret = -EFAULT;
			goto out;
		}
		mtee_high_ree_slots = MTEE_ALIAS_STACK_SLOTS;
	}
	sema_init(&mtee_high_ree_free, mtee_high_ree_slots);
	if (high_ree_map) {
		int mapped = mtee_high_ree_map_legacy(rmem->base);

		if (mapped) {
			pr_info("mtee-high-ree: legacy map failed %d\n", mapped);
			ret = mapped;
			goto out;
		}
	}
	memset(phys_to_virt(rmem->base), 0, PAGE_SIZE);
	mtee_high_ree_base = rmem->base;
	pr_info("mtee-high-ree: pa=%llx legacy=%llx slots=%u bias=%x\n",
		(unsigned long long)rmem->base,
		(unsigned long long)(rmem->base + MTEE_LEGACY_VA_OFFSET),
		mtee_high_ree_slots, high_ree_bias);
out:
	mutex_unlock(&mtee_high_ree_setup_lock);
	return ret;
}

static u64 *mtee_high_ree_get(unsigned int *slot)
{
	unsigned int i;

	down(&mtee_high_ree_free);
	spin_lock(&mtee_high_ree_lock);
	i = find_first_zero_bit(&mtee_high_ree_used, mtee_high_ree_slots);
	__set_bit(i, &mtee_high_ree_used);
	spin_unlock(&mtee_high_ree_lock);
	*slot = i;
	if (alias_smc_stack)
		return phys_to_virt(mtee_high_ree_base + mtee_alias_stack_ree_offset(i));
	return phys_to_virt(mtee_high_ree_base + high_ree_bias + i * REE_SERVICE_BUFFER_SIZE);
}

static void mtee_high_ree_put(unsigned int slot)
{
	spin_lock(&mtee_high_ree_lock);
	__clear_bit(slot, &mtee_high_ree_used);
	spin_unlock(&mtee_high_ree_lock);
	up(&mtee_high_ree_free);
}

/*
 * Diagnostic, read only: the TEE seems to turn the REE buffer address into a
 * physical one with the 4.14 linear formula. Show the 128 bytes at that
 * physical address (through the 6.18 linear map) so the log tells what the
 * TEE found there and what it wrote, next to the kernel's own buffer.
 */
static bool trace_ree_shadow;
module_param(trace_ree_shadow, bool, 0444);
MODULE_PARM_DESC(trace_ree_shadow, "Diagnostic: log the REE buffer at its legacy-formula physical address");

static const u8 *mtee_ree_shadow(unsigned long ree_address, phys_addr_t *physical)
{
	u64 pa = (u64)ree_address - MTEE_LEGACY_VA_OFFSET;

	if (pa < 0x40000000ULL || pa > MTEE_HIGH_REE_END_PA - REE_SERVICE_BUFFER_SIZE ||
	    PHYS_PFN(pa) != PHYS_PFN(pa + REE_SERVICE_BUFFER_SIZE - 1) ||
	    !pfn_valid(PHYS_PFN(pa)))
		return NULL;
	*physical = pa;
	return phys_to_virt(pa);
}

static void mtee_trace_ree_shadow(const char *when, unsigned int step,
				  unsigned long ree_address, const void *kernel)
{
	phys_addr_t physical;
	const u8 *shadow = mtee_ree_shadow(ree_address, &physical);

	if (!shadow) {
		pr_info("mtee-shadow: %s step=%u ree=%lx unresolved\n", when, step, ree_address);
		return;
	}
	pr_info("mtee-shadow: %s step=%u pa=%llx same=%d\n", when, step,
		(unsigned long long)physical, shadow == kernel);
	pr_info("mtee-shadow: tee0 %64phN\n", shadow);
	pr_info("mtee-shadow: tee1 %64phN\n", shadow + 64);
	if (shadow != kernel) {
		pr_info("mtee-shadow: ree0 %64phN\n", kernel);
		pr_info("mtee-shadow: ree1 %64phN\n", (const u8 *)kernel + 64);
	}
}

/*
 * Diagnostic: test 152 showed that with the native (vmapped) stack REE
 * address, the TEE reads and writes the REE buffer at that address's
 * legacy-formula PA, a different page. Serve REE services from that page:
 * the TEE then sees the kernel's replies. The page must lie in the second
 * memory-region of the mediatek,mtee node, reserved so that nothing else
 * uses it.
 */
static bool shadow_ree = true;
module_param(shadow_ree, bool, 0444);
MODULE_PARM_DESC(shadow_ree, "Diagnostic: serve REE services from the legacy-formula PA of the native stack REE buffer");

/* See mtee_call_workers_start() below. */
static unsigned int shadow_workers = 4;
module_param(shadow_workers, uint, 0444);
MODULE_PARM_DESC(shadow_workers, "Run task-context calls whose stack is outside the REE shadow on this many boot-time threads (requires shadow_ree)");
static int mtee_call_workers_start(void);

static DEFINE_MUTEX(mtee_shadow_setup_lock);
static phys_addr_t mtee_shadow_base, mtee_shadow_size;

static int mtee_shadow_setup(void)
{
	struct device_node *node, *region = NULL;
	struct reserved_mem *rmem = NULL;
	int ret = 0;

	mutex_lock(&mtee_shadow_setup_lock);
	if (mtee_shadow_size)
		goto out;
	node = of_find_compatible_node(NULL, NULL, "mediatek,mtee");
	if (node)
		region = of_parse_phandle(node, "memory-region", 1);
	of_node_put(node);
	if (region)
		rmem = of_reserved_mem_lookup(region);
	of_node_put(region);
	if (!rmem || !PAGE_ALIGNED(rmem->base) || rmem->size < PAGE_SIZE ||
	    rmem->base < 0x40000000ULL || rmem->base + rmem->size > MTEE_HIGH_REE_END_PA ||
	    !pfn_valid(PHYS_PFN(rmem->base)) ||
	    !pfn_valid(PHYS_PFN(rmem->base + rmem->size - 1))) {
		pr_info("mtee-shadow-ree: no usable memory-region 1\n");
		ret = -ENODEV;
		goto out;
	}
	mtee_shadow_base = rmem->base;
	mtee_shadow_size = rmem->size;
	if (shadow_workers && mtee_call_workers_start()) {
		mtee_shadow_size = 0;
		ret = -ENOMEM;
		goto out;
	}
	pr_info("mtee-shadow-ree: region pa=%llx size=%llx\n",
		(unsigned long long)rmem->base, (unsigned long long)rmem->size);
out:
	mutex_unlock(&mtee_shadow_setup_lock);
	return ret;
}

/* The kernel view of the TEE's REE buffer, or NULL outside the region. */
static u64 *mtee_shadow_buffer(unsigned long ree_address)
{
	phys_addr_t physical;
	const u8 *shadow = mtee_ree_shadow(ree_address, &physical);

	if (!shadow || physical < mtee_shadow_base ||
	    physical + REE_SERVICE_BUFFER_SIZE > mtee_shadow_base + mtee_shadow_size)
		return NULL;
	return (u64 *)shadow;
}

/*
 * shadow_ree serves the REE buffer at the legacy-formula PA of the caller's
 * vmapped stack, which must fall in the reserved shadow region. Stacks
 * vmapped at boot do (tests 156, 157); later ones, e.g. Android's HAL
 * threads, may not. With shadow_workers=N, N kernel threads are started at
 * the first call (at boot), their stacks are checked to lie in the region,
 * and task-context calls from any other stack run on one of them.
 */
#define MTEE_SHADOW_WORKERS_MAX 8

struct mtee_call_request {
	struct list_head node;
	u32 handle, op, arg1, result;
	struct tz_call_buf *buf;
	const struct mtee_smc_alias *alias;
	struct completion done;
};

static u32 tz_service_call(u32 handle, u32 op, u32 arg1,
			   struct tz_call_buf *buf, const struct mtee_smc_alias *alias);

static LIST_HEAD(mtee_call_queue);
static DEFINE_SPINLOCK(mtee_call_lock);
static DECLARE_WAIT_QUEUE_HEAD(mtee_call_wait);
static struct task_struct *mtee_call_workers[MTEE_SHADOW_WORKERS_MAX];
static unsigned int mtee_call_worker_count;
static atomic_t mtee_call_forwarded = ATOMIC_INIT(0);

static bool mtee_stack_in_shadow(struct task_struct *task)
{
	unsigned long low = (unsigned long)task_stack_page(task);
	unsigned long address;

	/* Every REE_SERVICE_BUFFER_SIZE-aligned buffer on the stack. */
	for (address = low; address < low + THREAD_SIZE; address += REE_SERVICE_BUFFER_SIZE)
		if (!mtee_shadow_buffer(address))
			return false;
	return true;
}

static bool mtee_is_call_worker(void)
{
	unsigned int i;

	for (i = 0; i < mtee_call_worker_count; i++)
		if (mtee_call_workers[i] == current)
			return true;
	return false;
}

static int mtee_call_worker(void *unused)
{
	for (;;) {
		struct mtee_call_request *req;

		/* Kernel threads ignore signals; interruptible avoids hung-task reports. */
		wait_event_interruptible(mtee_call_wait, !list_empty(&mtee_call_queue));
		spin_lock(&mtee_call_lock);
		req = list_first_entry_or_null(&mtee_call_queue, struct mtee_call_request, node);
		if (req)
			list_del(&req->node);
		spin_unlock(&mtee_call_lock);
		if (!req)
			continue;
		req->result = tz_service_call(req->handle, req->op, req->arg1, req->buf, req->alias);
		complete(&req->done);
	}
	return 0;
}

/* Called with mtee_shadow_setup_lock held, once the region is known. */
static int mtee_call_workers_start(void)
{
	unsigned int i, wanted = min_t(unsigned int, shadow_workers, MTEE_SHADOW_WORKERS_MAX);

	for (i = 0; i < wanted; i++) {
		struct task_struct *task = kthread_create(mtee_call_worker, NULL, "mtee-call/%u", i);

		if (IS_ERR(task))
			break;
		if (!mtee_stack_in_shadow(task)) {
			/* Never woken: it stays parked in TASK_UNINTERRUPTIBLE before running. */
			pr_warn("mtee-shadow-ree: worker %u stack %px outside the shadow\n",
				i, task_stack_page(task));
			kthread_stop(task);
			break;
		}
		mtee_call_workers[mtee_call_worker_count++] = task;
		wake_up_process(task);
	}
	pr_info("mtee-shadow-ree: %u of %u call workers\n", mtee_call_worker_count, wanted);
	return mtee_call_worker_count ? 0 : -ENOMEM;
}

static bool mtee_call_needs_worker(void)
{
	return shadow_workers && in_task() && !mtee_is_call_worker() &&
		!mtee_stack_in_shadow(current);
}

static u32 mtee_call_on_worker(u32 handle, u32 op, u32 arg1, struct tz_call_buf *buf,
			       const struct mtee_smc_alias *alias)
{
	struct mtee_call_request req = {
		.handle = handle, .op = op, .arg1 = arg1, .buf = buf, .alias = alias,
	};

	init_completion(&req.done);
	/* Logged without trace_smc: Android makes too many calls to trace them all. */
	if (atomic_inc_return(&mtee_call_forwarded) <= 8)
		pr_info("mtee-shadow-ree: forwarding handle=%x op=%x from %s stack %px\n",
			handle, op, current->comm, task_stack_page(current));
	spin_lock(&mtee_call_lock);
	list_add_tail(&req.node, &mtee_call_queue);
	spin_unlock(&mtee_call_lock);
	wake_up(&mtee_call_wait);
	wait_for_completion(&req.done);
	return req.result;
}

/*
 * Diagnostic: TZCMD_SYS_IRQ comes from the TEE IRQ handler, where the task
 * stack paths above (vmap, sleeping) cannot run. Pass its VALUE parameters
 * from a per-CPU slot in the high page (mapped at its legacy VA from task
 * context beforehand) and its REE buffer on the IRQ stack, served at the
 * TEE's legacy-formula page as with shadow_ree. MEM parameters are refused.
 */
static bool irq_shadow = true;
module_param(irq_shadow, bool, 0444);
MODULE_PARM_DESC(irq_shadow, "Diagnostic: SMCs from IRQ context via the high page and the REE shadow (requires shadow_ree)");

#define MTEE_IRQ_PARAM_OFFSET 0x800
#define MTEE_IRQ_PARAM_SIZE (4 * sizeof(union MTEEC_PARAM))

static DEFINE_MUTEX(mtee_irq_setup_lock);
static struct mtee_smc_alias mtee_irq_alias;
static phys_addr_t mtee_irq_page_pa;
static u8 *mtee_irq_page;
static atomic_t mtee_irq_traced = ATOMIC_INIT(0);

static int mtee_irq_page_setup(void)
{
	struct device_node *node, *region = NULL;
	struct reserved_mem *rmem = NULL;
	int ret = 0;

	mutex_lock(&mtee_irq_setup_lock);
	if (mtee_irq_page)
		goto out;
	node = of_find_compatible_node(NULL, NULL, "mediatek,mtee");
	if (node)
		region = of_parse_phandle(node, "memory-region", 0);
	of_node_put(node);
	if (region)
		rmem = of_reserved_mem_lookup(region);
	of_node_put(region);
	if (!rmem || !mtee_high_ree_range_ok(rmem->base, rmem->size) ||
	    !pfn_valid(PHYS_PFN(rmem->base)) ||
	    MTEE_IRQ_PARAM_OFFSET + nr_cpu_ids * MTEE_IRQ_PARAM_SIZE > PAGE_SIZE) {
		ret = -ENODEV;
		goto out;
	}
	ret = mtee_alias_map_existing(&mtee_irq_alias, pfn_to_page(PHYS_PFN(rmem->base)));
	if (ret)
		goto out;
	mtee_irq_page_pa = rmem->base;
	/* Publish the page only after the alias exists. */
	smp_store_release(&mtee_irq_page, (u8 *)phys_to_virt(rmem->base));
	pr_info("mtee-irq: page pa=%llx alias=%lx\n", (unsigned long long)rmem->base,
		(unsigned long)mtee_irq_alias.address);
out:
	if (ret)
		pr_info("mtee-irq: setup failed %d\n", ret);
	mutex_unlock(&mtee_irq_setup_lock);
	return ret;
}

static u32 mtee_irq_service_call(u32 handle, u32 op, u32 arg1, struct tz_call_buf *buf)
{
	u64 ree_stack[REE_SERVICE_BUFFER_SIZE / sizeof(u64) + 1] __aligned(16);
	u8 *page = smp_load_acquire(&mtee_irq_page);
	unsigned long param_address, ree_address;
	struct arm_smccc_res res;
	unsigned int i, cpu, step = 0;
	u64 *ree;
	u8 *slot;
	u32 result;

	if (!page)
		return TZ_RESULT_ERROR_NOT_SUPPORTED;
	for (i = 0; i < 4; i++) {
		unsigned int type = (arg1 >> (8 * i)) & 0xff;

		if (type == TZPT_MEM_INPUT || type == TZPT_MEM_OUTPUT || type == TZPT_MEM_INOUT)
			return TZ_RESULT_ERROR_BAD_PARAMETERS;
	}
	/* Like stack_ree_bias=8; the REE buffer itself is the TEE's view. */
	ree_address = (unsigned long)(ree_stack + 1);
	ree = mtee_shadow_buffer(ree_address);
	if (!ree) {
		if (trace_smc && atomic_inc_return(&mtee_irq_traced) <= 4)
			pr_info("mtee-irq: REE %lx outside the shadow region\n", ree_address);
		return TZ_RESULT_ERROR_NOT_SUPPORTED;
	}
	memset(ree, 0, REE_SERVICE_BUFFER_SIZE);
	cpu = smp_processor_id();
	slot = page + MTEE_IRQ_PARAM_OFFSET + cpu * MTEE_IRQ_PARAM_SIZE;
	memcpy(slot, buf->param, MTEE_IRQ_PARAM_SIZE);
	param_address = (unsigned long)(mtee_irq_page_pa + MTEE_IRQ_PARAM_OFFSET +
					cpu * MTEE_IRQ_PARAM_SIZE + MTEE_LEGACY_VA_OFFSET);
	if (trace_smc && atomic_inc_return(&mtee_irq_traced) <= 4)
		pr_info("mtee-irq: handle=%x op=%x types=%x cpu=%u param=%lx ree=%lx\n",
			handle, op, arg1, cpu, param_address, ree_address);
	mtee_smc(SMC_MTEE_SERVICE_CALL, handle, op, arg1, param_address, ree_address,
		 0, 0, &res);
	for (;;) {
		if ((u32)res.a0 == SMC_UNK) {
			result = TZ_RESULT_ERROR_NOT_SUPPORTED;
			break;
		}
		if (!res.a1) {
			result = res.a3;
			break;
		}
		res.a1 = tz_ree_service(res.a2, (u8 *)ree);
		mtee_smc(SMC_MTEE_SERVICE_CALL, res.a1, res.a2, res.a3,
			 param_address, ree_address, 0, 0, &res);
		step++;
	}
	if (trace_smc && atomic_read(&mtee_irq_traced) <= 4)
		pr_info("mtee-irq: result=%x steps=%u\n", result, step);
	memcpy(buf->param, slot, MTEE_IRQ_PARAM_SIZE);
	return result;
}

/*
 * MEM payloads larger than the stack bounce (MTEE_STACK_MEM_CAPACITY), such
 * as the page list of a shared memory registration ((pages + 1) * 8 bytes:
 * 264 bytes for the 128 KiB output buffer of the Gatekeeper HAL, tests 344
 * and 413-415), go through the third memory-region of the mediatek,mtee
 * node: reserved RAM whose legacy VA (PA + MTEE_LEGACY_VA_OFFSET) lies in
 * the module VA window, mapped there once, as the stack page is for each
 * call. The TEE resolves that VA with the legacy formula to the region.
 * One call at a time uses it.
 */
static bool big_mem_payloads = true;
module_param(big_mem_payloads, bool, 0444);
MODULE_PARM_DESC(big_mem_payloads, "MEM payloads above the stack bounce in the third memory-region at its legacy VA (requires stack_mem_payloads and map_legacy_stack)");

static DEFINE_MUTEX(mtee_mem_big_setup_lock);
/* Held by one call from its first large payload until mtee_mem_big_finish_all. */
static DEFINE_MUTEX(mtee_mem_big_lock);
static struct mtee_smc_alias mtee_mem_big_alias;
static phys_addr_t mtee_mem_big_base;
static u32 mtee_mem_big_size;
static u8 *mtee_mem_big_kernel;
static atomic_t mtee_mem_big_logged = ATOMIC_INIT(0);

struct mtee_mem_big {
	void *original;
	u32 offset;
	u32 size;
	u32 type;
	bool used;
};

static int mtee_mem_big_setup(void)
{
	struct device_node *node, *region = NULL;
	struct reserved_mem *rmem = NULL;
	int ret = 0;

	if (smp_load_acquire(&mtee_mem_big_kernel))
		return 0;
	mutex_lock(&mtee_mem_big_setup_lock);
	if (mtee_mem_big_kernel)
		goto out;
	node = of_find_compatible_node(NULL, NULL, "mediatek,mtee");
	if (node)
		region = of_parse_phandle(node, "memory-region", 2);
	of_node_put(node);
	if (region)
		rmem = of_reserved_mem_lookup(region);
	of_node_put(region);
	if (!rmem || !rmem->size || !PAGE_ALIGNED(rmem->base) ||
	    !PAGE_ALIGNED(rmem->size) || rmem->size > SZ_1M ||
	    rmem->base < 0x40000000ULL || !pfn_valid(PHYS_PFN(rmem->base)) ||
	    !pfn_valid(PHYS_PFN(rmem->base + rmem->size - 1))) {
		pr_info("mtee-mem-big: no usable memory-region 2\n");
		ret = -ENODEV;
		goto out;
	}
	ret = mtee_alias_map_contig(&mtee_mem_big_alias, pfn_to_page(PHYS_PFN(rmem->base)),
				    rmem->size >> PAGE_SHIFT);
	if (ret) {
		pr_warn("mtee-mem-big: legacy VA of %pa not mapped: %d\n", &rmem->base, ret);
		goto out;
	}
	mtee_mem_big_base = rmem->base;
	mtee_mem_big_size = rmem->size;
	smp_store_release(&mtee_mem_big_kernel, (u8 *)phys_to_virt(rmem->base));
	pr_info("mtee-mem-big: region pa=%llx size=%x va=%lx\n",
		(unsigned long long)rmem->base, mtee_mem_big_size,
		(unsigned long)mtee_mem_big_alias.address);
out:
	mutex_unlock(&mtee_mem_big_setup_lock);
	return ret;
}

/* Copy a payload into the region after *offset; the call holds the region. */
static u32 mtee_mem_big_prepare(union MTEEC_PARAM *param, u32 type,
				struct mtee_mem_big *big, u32 *offset, bool *locked)
{
	u32 size = param->mem.size, at = ALIGN(*offset, 64);
	u32 ret = TZ_RESULT_SUCCESS;
	u8 *kernel;

	big->used = false;
	if (!param->mem.buffer)
		ret = TZ_RESULT_ERROR_BAD_PARAMETERS;
	else if (mtee_mem_big_setup())
		ret = TZ_RESULT_ERROR_NOT_SUPPORTED;
	else if (at > mtee_mem_big_size || size > mtee_mem_big_size - at)
		ret = TZ_RESULT_ERROR_OUT_OF_MEMORY;
	if (ret == TZ_RESULT_SUCCESS) {
		if (!*locked) {
			mutex_lock(&mtee_mem_big_lock);
			*locked = true;
		}
		kernel = mtee_mem_big_kernel + at;
		if (type != TZPT_MEM_OUTPUT)
			memcpy(kernel, param->mem.buffer, size);
		else
			memset(kernel, 0, size);
		dcache_clean_inval_poc((unsigned long)kernel, (unsigned long)kernel + size);
		big->original = param->mem.buffer;
		big->offset = at;
		big->size = size;
		big->type = type;
		big->used = true;
		*offset = at + size;
		param->mem.buffer = (void *)(unsigned long)
			(mtee_mem_big_base + at + MTEE_LEGACY_VA_OFFSET);
	}
	if (ret != TZ_RESULT_SUCCESS && atomic_inc_return(&mtee_mem_big_logged) <= 16)
		pr_warn("mtee-mem-big: bytes=%u type=%u at=%x ret=%x\n", size, type, at, ret);
	return ret;
}

static void mtee_mem_big_finish(union MTEEC_PARAM *param, struct mtee_mem_big *big)
{
	u8 *kernel;
	u32 copied;

	if (!big->used)
		return;
	kernel = mtee_mem_big_kernel + big->offset;
	dcache_clean_inval_poc((unsigned long)kernel, (unsigned long)kernel + big->size);
	copied = min(param->mem.size, big->size);
	if (copied && big->type != TZPT_MEM_INPUT)
		memcpy(big->original, kernel, copied);
	param->mem.buffer = big->original;
	big->used = false;
}

static void mtee_mem_big_finish_all(union MTEEC_PARAM *params, struct mtee_mem_big *big,
				    bool *locked)
{
	unsigned int i;

	for (i = 0; i < 4; i++)
		mtee_mem_big_finish(&params[i], &big[i]);
	if (*locked) {
		mutex_unlock(&mtee_mem_big_lock);
		*locked = false;
	}
}

static u32 tz_service_call(u32 handle, u32 op, u32 arg1,
			   struct tz_call_buf *buf, const struct mtee_smc_alias *alias)
{
	u64 ree_stack[REE_SERVICE_BUFFER_SIZE / sizeof(u64) + 1] __aligned(16);
	u64 *ree_buffer = buf->ree;
	union MTEEC_PARAM param_stack[4];
	u8 mem_stack[4][MTEE_STACK_MEM_CAPACITY] __aligned(16);
	struct mtee_mem_bounce mem_bounce[4] = {};
	struct mtee_mem_big mem_big[4] = {};
	u32 big_offset = 0;
	bool big_locked = false;
	void *original_mem[4] = {};
	bool converted_mem[4] = {};
	unsigned int high_slot = 0;
	unsigned long alias_sp = 0;
	bool high_held = false;
	struct mtee_smc_alias borrowed_alias = {};
	u32 result;
	struct arm_smccc_res res;
	unsigned long reply;
	unsigned int step = 0;
	unsigned long param_address = mtee_smc_address(buf->param);
	unsigned long ree_address = mtee_smc_address(buf->ree);

	if (irq_shadow && !shadow_ree)
		return TZ_RESULT_ERROR_BAD_PARAMETERS;
	if (irq_shadow && !in_task())
		return mtee_irq_service_call(handle, op, arg1, buf);
	if (irq_shadow && mtee_irq_page_setup())
		return TZ_RESULT_ERROR_NOT_SUPPORTED;
	if (shadow_ree && (high_ree || !stack_ree || !legacy_params_only))
		return TZ_RESULT_ERROR_BAD_PARAMETERS;
	if (shadow_ree && mtee_shadow_setup())
		return TZ_RESULT_ERROR_NOT_SUPPORTED;
	if (shadow_workers && !shadow_ree)
		return TZ_RESULT_ERROR_BAD_PARAMETERS;
	if (mtee_call_needs_worker())
		return mtee_call_on_worker(handle, op, arg1, buf, alias);
	if (alias_smc_stack && !high_ree)
		return TZ_RESULT_ERROR_BAD_PARAMETERS;
	if (high_ree && !legacy_params_only)
		return TZ_RESULT_ERROR_BAD_PARAMETERS;
	if (high_ree && mtee_high_ree_setup())
		return TZ_RESULT_ERROR_NOT_SUPPORTED;
	if (stack_mem_payloads && !legacy_params_only)
		return TZ_RESULT_ERROR_BAD_PARAMETERS;
	if (legacy_params_only && (!legacy_stack_va || !map_legacy_stack))
		return TZ_RESULT_ERROR_BAD_PARAMETERS;
	if (map_legacy_stack && !legacy_stack_va)
		return TZ_RESULT_ERROR_BAD_PARAMETERS;
	if (stack_ree || stack_params) {
		/* Never feed a vmapped stack to virt_to_phys or an alias offset. */
		if (alias || tee_va_offset || physical_buffers || !in_task())
			return TZ_RESULT_ERROR_BAD_PARAMETERS;
	}
	if (stack_params) {
		memcpy(param_stack, buf->param, sizeof(param_stack));
		param_address = (unsigned long)param_stack;
	}
	if (stack_ree) {
		if (stack_ree_bias != 0 && stack_ree_bias != 8)
			return TZ_RESULT_ERROR_BAD_PARAMETERS;
		memset(ree_stack, 0, sizeof(ree_stack));
		ree_buffer = ree_stack + stack_ree_bias / sizeof(u64);
		ree_address = (unsigned long)ree_buffer;
	}
	if (alias) {
		param_address = (unsigned long)alias->address + offsetof(struct tz_call_buf, param);
		ree_address = (unsigned long)alias->address + offsetof(struct tz_call_buf, ree);
		pr_info("mtee-alias: SMC normal=%lx mapped=%lx same_page=%d\n",
			(unsigned long)buf, (unsigned long)alias->address,
			vmalloc_to_page(alias->address) == alias->page);
	}
	if (trace_smc && !alias && !tee_va_offset && !physical_buffers &&
	    handle == MTEE_SESSION_HANDLE_SYSTEM &&
	    (op == TZCMD_SYS_INIT || op == TZCMD_SYS_SESSION_CREATE)) {
		mtee_trace_buffer("param", (void *)param_address);
		mtee_trace_buffer("ree", (void *)ree_address);
		if (op == TZCMD_SYS_SESSION_CREATE && (arg1 & 0xff) == TZPT_MEM_INPUT) {
			const union MTEEC_PARAM *params = (void *)param_address;

			mtee_trace_buffer("uuid", params[0].mem.buffer);
			pr_info("mtee-buffer: types=%x uuid_size=%u\n", arg1, params[0].mem.size);
		}
	}
	if (trace_smc)
		mtee_trace_session_input(handle, op, arg1, (void *)param_address);
	if (legacy_stack_va) {
		phys_addr_t physical, stack_page;
		unsigned int i;

		if (!stack_params || !stack_ree || alias || tee_va_offset ||
		    physical_buffers || !in_task())
			return TZ_RESULT_ERROR_BAD_PARAMETERS;
		if (!mtee_diag_phys(param_stack, &physical) ||
		    physical < 0x40000000ULL || physical >= 0x100000000ULL)
			return TZ_RESULT_ERROR_BAD_PARAMETERS;
		stack_page = physical & PAGE_MASK;
		if (map_legacy_stack && sizeof(param_stack) > PAGE_SIZE - offset_in_page(physical))
			return TZ_RESULT_ERROR_BAD_PARAMETERS;
		param_address = physical + 0xffffffbfc0000000ULL;
		if (!mtee_diag_phys(ree_buffer, &physical) ||
		    physical < 0x40000000ULL || physical >= 0x100000000ULL)
			return TZ_RESULT_ERROR_BAD_PARAMETERS;
		if (map_legacy_stack && ((physical & PAGE_MASK) != stack_page ||
		    REE_SERVICE_BUFFER_SIZE > PAGE_SIZE - offset_in_page(physical)))
			return TZ_RESULT_ERROR_BAD_PARAMETERS;
		if (!legacy_params_only)
			ree_address = physical + 0xffffffbfc0000000ULL;
		for (i = 0; i < 4; i++) {
			unsigned int type = (arg1 >> (8 * i)) & 0xff;

			if (type != TZPT_MEM_INPUT && type != TZPT_MEM_OUTPUT &&
			    type != TZPT_MEM_INOUT)
				continue;
			if (stack_mem_payloads && big_mem_payloads && map_legacy_stack &&
			    param_stack[i].mem.size > MTEE_STACK_MEM_CAPACITY) {
				u32 prepared = mtee_mem_big_prepare(&param_stack[i], type,
					&mem_big[i], &big_offset, &big_locked);

				if (prepared) {
					mtee_mem_big_finish_all(param_stack, mem_big, &big_locked);
					return prepared;
				}
				if (trace_smc)
					pr_info("mtee-mem: handle=%x op=%x slot=%u big va=%lx bytes=%u\n",
						handle, op, i,
						(unsigned long)param_stack[i].mem.buffer,
						param_stack[i].mem.size);
				continue;
			}
			if (stack_mem_payloads) {
				u32 prepared = mtee_mem_bounce_prepare(&param_stack[i], type,
					&mem_bounce[i], mem_stack[i]);

				if (prepared) {
					mtee_mem_big_finish_all(param_stack, mem_big, &big_locked);
					return prepared;
				}
				/* No address translation/dereference for absent payloads. */
				if (!param_stack[i].mem.size)
					continue;
			}
			if (trace_smc)
				pr_info("mtee-mem: handle=%x op=%x slot=%u va=%lx bytes=%u\n",
					handle, op, i, (unsigned long)param_stack[i].mem.buffer,
					param_stack[i].mem.size);
			if (!mtee_diag_phys(param_stack[i].mem.buffer, &physical) ||
			    physical < 0x40000000ULL || physical >= 0x100000000ULL) {
				mtee_mem_big_finish_all(param_stack, mem_big, &big_locked);
				return TZ_RESULT_ERROR_BAD_PARAMETERS;
			}
			if (trace_smc)
				pr_info("mtee-mem: slot=%u pa=%llx stack_page=%llx\n",
					i, (unsigned long long)physical,
					(unsigned long long)stack_page);
			if (map_legacy_stack && ((physical & PAGE_MASK) != stack_page ||
			    param_stack[i].mem.size > PAGE_SIZE - offset_in_page(physical))) {
				mtee_mem_big_finish_all(param_stack, mem_big, &big_locked);
				return TZ_RESULT_ERROR_BAD_PARAMETERS;
			}
			original_mem[i] = param_stack[i].mem.buffer;
			converted_mem[i] = true;
			param_stack[i].mem.buffer = (void *)(unsigned long)
				(physical + 0xffffffbfc0000000ULL);
		}
		if (map_legacy_stack) {
			int mapped = mtee_alias_map_existing(&borrowed_alias,
				pfn_to_page(stack_page >> PAGE_SHIFT));

			if (mapped) {
				mtee_mem_big_finish_all(param_stack, mem_big, &big_locked);
				return mapped == -ENOMEM ? TZ_RESULT_ERROR_OUT_OF_MEMORY :
					TZ_RESULT_ERROR_NOT_SUPPORTED;
			}
		}
	}
	if (high_ree) {
		/* Nothing can fail from here on: the slot is always returned. */
		ree_buffer = mtee_high_ree_get(&high_slot);
		high_held = true;
		memset(ree_buffer, 0, REE_SERVICE_BUFFER_SIZE);
		if (high_ree_flush)
			mtee_high_ree_to_tee(ree_buffer);
		ree_address = (unsigned long)(virt_to_phys(ree_buffer) + MTEE_LEGACY_VA_OFFSET);
		if (alias_smc_stack)
			alias_sp = ree_address + MTEE_ALIAS_STACK_SP;
		if (trace_smc)
			pr_info("mtee-high-ree: handle=%x op=%x slot=%u ree=%lx sp=%lx\n",
				handle, op, high_slot, ree_address, alias_sp);
	}
	if (shadow_ree) {
		u64 *shadow = mtee_shadow_buffer(ree_address);

		if (shadow) {
			memset(shadow, 0, REE_SERVICE_BUFFER_SIZE);
			ree_buffer = shadow;
		}
		if (trace_smc)
			pr_info("mtee-shadow-ree: handle=%x op=%x ree=%lx used=%d\n",
				handle, op, ree_address, shadow != NULL);
	}
	if (trace_smc)
		pr_info("mtee-smc: handle=%x op=%x param=%lx ree=%lx offset=%lx vmalloc=%u\n",
			handle, op, param_address, ree_address, tee_va_offset, vmalloc_buffers);
	if (alias)
		mtee_alias_sync(alias);
	if (trace_ree_shadow)
		mtee_trace_ree_shadow("before", 0, ree_address, ree_buffer);
	if (alias_sp)
		mtee_smc_on_stack(SMC_MTEE_SERVICE_CALL, handle, op, arg1,
				  param_address, ree_address, alias_sp, &res);
	else
		mtee_smc(SMC_MTEE_SERVICE_CALL, handle, op, arg1,
			      param_address, ree_address,
			      0, 0, &res);
	for (;;) {
		if (high_held && high_ree_flush)
			mtee_high_ree_from_tee(ree_buffer);
		if (alias)
			mtee_alias_sync(alias);
		if (trace_smc && step < 8)
			pr_info("mtee-smc: step=%u x0=%lx x1=%lx x2=%lx x3=%lx\n",
				step, res.a0, res.a1, res.a2, res.a3);
		/* SMCCC error codes may be zero- or sign-extended. */
		if ((u32)res.a0 == SMC_UNK) {
			result = TZ_RESULT_ERROR_NOT_SUPPORTED;
			break;
		}
		if (trace_ree_shadow && !res.a1)
			mtee_trace_ree_shadow("done", step, ree_address, ree_buffer);
		if (!res.a1) {
			result = res.a3;
			break;
		}

		/* Keep all returned values in ordinary C storage across
		 * the REE callback, which can clobber x0-x17. The kernel's
		 * SMCCC wrapper reloads inputs immediately before SMC.
		 */
		if (trace_ree_shadow && step < 8)
			mtee_trace_ree_shadow("service", step, ree_address, ree_buffer);
		reply = tz_ree_service(res.a2, (u8 *)ree_buffer);
		if (trace_ree_shadow && step < 8)
			mtee_trace_ree_shadow("reply", step, ree_address, ree_buffer);
		if (high_held && high_ree_flush)
			mtee_high_ree_to_tee(ree_buffer);
		if (alias)
			mtee_alias_sync(alias);
		if (alias_sp)
			mtee_smc_on_stack(SMC_MTEE_SERVICE_CALL, reply, res.a2, res.a3,
					  param_address, ree_address, alias_sp, &res);
		else
			mtee_smc(SMC_MTEE_SERVICE_CALL, reply, res.a2, res.a3,
				      param_address, ree_address, 0, 0, &res);
		step++;
	}
	if (legacy_stack_va) {
		unsigned int i;

		/* Restore NS-owned pointers before callers copy/free MEM payloads. */
		for (i = 0; i < 4; i++)
			if (converted_mem[i])
				param_stack[i].mem.buffer = original_mem[i];
	}
	/* Before the stack bounce: a big slot holds its own original pointer. */
	mtee_mem_big_finish_all(param_stack, mem_big, &big_locked);
	if (stack_mem_payloads) {
		unsigned int i;

		for (i = 0; i < 4; i++)
			mtee_mem_bounce_finish(&param_stack[i], &mem_bounce[i]);
	}
	if (stack_params)
		memcpy(buf->param, param_stack, sizeof(param_stack));
	if (map_legacy_stack)
		mtee_alias_free(&borrowed_alias);
	if (high_held)
		mtee_high_ree_put(high_slot);
	return result;
}

/*
 * param[] MEM buffers must be in the linear map (KREE_TeeServiceCall and the
 * ioctl path copy them there).
 */
int KREE_TeeServiceCallNoCheck(KREE_SESSION_HANDLE handle,
					uint32_t command, uint32_t paramTypes,
					union MTEEC_PARAM param[4])
{
	struct tz_call_buf *buf;
	struct mtee_smc_alias alias = {};
	int ret;
	bool use_vmalloc = vmalloc_buffers;
	bool use_alias = alias_buffers && handle == MTEE_SESSION_HANDLE_SYSTEM &&
		command == TZCMD_SYS_INIT;

	if (use_alias && (use_vmalloc || tee_va_offset || physical_buffers || !in_task()))
		return TZ_RESULT_ERROR_BAD_PARAMETERS;

	/* vmalloc is a diagnostic for task context with native addresses only. */
	if (use_vmalloc && (!in_task() || tee_va_offset || physical_buffers))
		return TZ_RESULT_ERROR_BAD_PARAMETERS;
	/* TZCMD_SYS_IRQ comes from the interrupt handler. */
	if (use_alias) {
		ret = mtee_alias_alloc(&alias, sizeof(*buf));
		if (ret) {
			pr_warn("mtee-alias: allocation rejected before SMC: %d\n", ret);
			return ret == -ENOMEM ? TZ_RESULT_ERROR_OUT_OF_MEMORY :
				TZ_RESULT_ERROR_NOT_SUPPORTED;
		}
		buf = alias.normal;
	} else if (use_vmalloc)
		buf = vzalloc(sizeof(*buf));
	else
		buf = kzalloc(sizeof(*buf), in_task() ? GFP_KERNEL : GFP_ATOMIC);
	if (!buf)
		return TZ_RESULT_ERROR_OUT_OF_MEMORY;
	memcpy(buf->param, param, sizeof(buf->param));

	ret = (int)tz_service_call(handle, command, paramTypes, buf, use_alias ? &alias : NULL);

	memcpy(param, buf->param, sizeof(buf->param));
	if (use_alias)
		mtee_alias_free(&alias);
	else if (use_vmalloc)
		vfree(buf);
	else
		kfree(buf);
	return ret;
}


int KREE_TeeServiceCall(KREE_SESSION_HANDLE handle, uint32_t command,
			      uint32_t paramTypes, union MTEEC_PARAM oparam[4])
{
	int i, do_copy = 0;
	int ret;
	uint32_t tmpTypes;
	union MTEEC_PARAM param[4];

	if (vmalloc_buffers && (!in_task() || tee_va_offset || physical_buffers))
		return TZ_RESULT_ERROR_BAD_PARAMETERS;

	/* Diagnostic vmalloc mode must also cover nested MEM payloads. */
	/* Parameter processing. */
	memset(param, 0, sizeof(param));
	tmpTypes = paramTypes;
	for (i = 0; tmpTypes; i++) {
		enum TZ_PARAM_TYPES type = tmpTypes & 0xff;

		tmpTypes >>= 8;
		switch (type) {
		case TZPT_VALUE_INPUT:
		case TZPT_VALUE_INOUT:
			param[i] = oparam[i];
			break;
		case TZPT_VALUE_OUTPUT:
			/* reset to zero if output */
			param[i].value.a = 0;
			param[i].value.b = 0;
			break;

		case TZPT_MEM_INPUT:
		case TZPT_MEM_OUTPUT:
		case TZPT_MEM_INOUT:
			/* Check if point to kernel low memory */
			param[i] = oparam[i];
			if (vmalloc_buffers || param[i].mem.buffer < (void *)PAGE_OFFSET ||
			    param[i].mem.buffer >= high_memory) {
				/* No, we need to copy.... */
				if (param[i].mem.size > TEE_PARAM_MEM_LIMIT) {
					param[i].mem.buffer = 0;
					ret = TZ_RESULT_ERROR_OUT_OF_MEMORY;
					goto error;
				}

				param[i].mem.buffer = vmalloc_buffers ?
					vmalloc(param[i].mem.size) :
					kmalloc(param[i].mem.size, GFP_KERNEL);
				if (!param[i].mem.buffer) {
					ret = TZ_RESULT_ERROR_OUT_OF_MEMORY;
					goto error;
				}

				if (type != TZPT_MEM_OUTPUT)
					memcpy(param[i].mem.buffer,
						oparam[i].mem.buffer,
						param[i].mem.size);
			}
			break;

		case TZPT_MEMREF_INPUT:
		case TZPT_MEMREF_OUTPUT:
		case TZPT_MEMREF_INOUT:
			/* Check if share memory is valid. */
			/* Not done yet. */
			param[i] = oparam[i];
			break;

		default:
			/* Bad format, return. */
			return TZ_RESULT_ERROR_BAD_FORMAT;
		}
	}

	/* Real call. */
	do_copy = 1;
	ret = KREE_TeeServiceCallNoCheck(handle, command, paramTypes, param);

error:
	tmpTypes = paramTypes;
	for (i = 0; tmpTypes; i++) {
		enum TZ_PARAM_TYPES type = tmpTypes & 0xff;

		tmpTypes >>= 8;
		switch (type) {
		case TZPT_VALUE_INOUT:
		case TZPT_VALUE_OUTPUT:
			oparam[i] = param[i];
			break;

		case TZPT_MEM_INPUT:
		case TZPT_MEM_OUTPUT:
		case TZPT_MEM_INOUT:
			/* Check if point to kernel memory */
			if (param[i].mem.buffer &&
			(param[i].mem.buffer != oparam[i].mem.buffer)) {
				if (type != TZPT_MEM_INPUT && do_copy)
					memcpy(oparam[i].mem.buffer,
						param[i].mem.buffer,
						param[i].mem.size);
				if (vmalloc_buffers)
					vfree(param[i].mem.buffer);
				else
					kfree(param[i].mem.buffer);
			}
			break;

		case TZPT_MEMREF_INPUT:
		case TZPT_MEMREF_OUTPUT:
		case TZPT_MEMREF_INOUT:
		case TZPT_VALUE_INPUT:
		default:
			/* Nothing to do */
			break;
		}
	}

	return ret;
}
EXPORT_SYMBOL(KREE_TeeServiceCall);

static int KREE_ServPuts(u32 op, u8 param[REE_SERVICE_BUFFER_SIZE])
{
	param[REE_SERVICE_BUFFER_SIZE - 1] = 0;
	pr_info("%s", param);
	return TZ_RESULT_SUCCESS;
}

static int KREE_ServUSleep(u32 op, u8 uparam[REE_SERVICE_BUFFER_SIZE])
{
	struct ree_service_usleep *param = (struct ree_service_usleep *)uparam;

	usleep_range(param->ustime-1, param->ustime);
	return TZ_RESULT_SUCCESS;
}

/* TEE Kthread create by REE service, TEE service call body
 */
static int kree_thread_function(void *arg)
{
	union MTEEC_PARAM param[4];
	uint32_t paramTypes;
	int ret;
	struct REE_THREAD_INFO *info = (struct REE_THREAD_INFO *)arg;

	paramTypes = TZ_ParamTypes2(TZPT_VALUE_INPUT, TZPT_VALUE_OUTPUT);
	param[0].value.a = (uint32_t) info->handle;

	/* free parameter resource */
	kfree(info);

	/* create TEE kthread */
	ret = KREE_TeeServiceCall(
			(KREE_SESSION_HANDLE) MTEE_SESSION_HANDLE_SYSTEM,
			TZCMD_SYS_THREAD_CREATE, paramTypes, param);

	return ret;
}

/* TEE Kthread create by REE service
 */
static int KREE_ServThread_Create(u32 op,
			u8 uparam[REE_SERVICE_BUFFER_SIZE])
{
	struct REE_THREAD_INFO *info;

	/* get parameters */
	/* the resource will be freed after the thread stops */
	info = kmalloc(sizeof(struct REE_THREAD_INFO), GFP_KERNEL);
	if (info == NULL)
		return TZ_RESULT_ERROR_OUT_OF_MEMORY;

	memcpy(info, uparam, sizeof(struct REE_THREAD_INFO));

	/* create thread and run ... */
	if (!kthread_run(kree_thread_function, info, info->name))
		return TZ_RESULT_ERROR_GENERIC;

	return TZ_RESULT_SUCCESS;
}


static int tz_ree_service(u32 op, u8 param[REE_SERVICE_BUFFER_SIZE])
{
	KREE_REE_Service_Func func;

	if (op >= ree_service_funcs_num)
		return TZ_RESULT_ERROR_BAD_PARAMETERS;

	func = ree_service_funcs[op];
	if (!func)
		return TZ_RESULT_ERROR_BAD_PARAMETERS;

	return (func) (op, param);
}


/* Read-only diagnostic snapshot; do not read destructive GIC acknowledge regs. */
static void mtee_log_cpu_context(void)
{
	u64 value;

	asm volatile("mrs %0, currentel" : "=r"(value));
	pr_info("mtee-context: currentel=%llx\n", value);
	asm volatile("mrs %0, spsel" : "=r"(value));
	pr_info("mtee-context: spsel=%llx\n", value);
	asm volatile("mrs %0, daif" : "=r"(value));
	pr_info("mtee-context: daif=%llx\n", value);
	asm volatile("mrs %0, ttbr0_el1" : "=r"(value));
	pr_info("mtee-context: ttbr0_el1=%llx\n", value);
	asm volatile("mrs %0, ttbr1_el1" : "=r"(value));
	pr_info("mtee-context: ttbr1_el1=%llx\n", value);
	asm volatile("mrs %0, tpidr_el1" : "=r"(value));
	pr_info("mtee-context: tpidr_el1=%llx\n", value);
	asm volatile("mrs %0, contextidr_el1" : "=r"(value));
	pr_info("mtee-context: contextidr_el1=%llx\n", value);
	asm volatile("mrs %0, cpacr_el1" : "=r"(value));
	pr_info("mtee-context: cpacr_el1=%llx\n", value);
	asm volatile("mrs %0, cntkctl_el1" : "=r"(value));
	pr_info("mtee-context: cntkctl_el1=%llx\n", value);
	asm volatile("mrs %0, cntp_ctl_el0" : "=r"(value));
	pr_info("mtee-context: cntp_ctl_el0=%llx\n", value);
	asm volatile("mrs %0, cntv_ctl_el0" : "=r"(value));
	pr_info("mtee-context: cntv_ctl_el0=%llx\n", value);
	asm volatile("mrs %0, vbar_el1" : "=r"(value));
	pr_info("mtee-context: vbar_el1=%llx\n", value);
	asm volatile("mrs %0, s3_0_c12_c12_5" : "=r"(value));
	pr_info("mtee-context: s3_0_c12_c12_5=%llx\n", value);
	asm volatile("mrs %0, s3_0_c12_c12_4" : "=r"(value));
	pr_info("mtee-context: s3_0_c12_c12_4=%llx\n", value);
	asm volatile("mrs %0, s3_0_c4_c6_0" : "=r"(value));
	pr_info("mtee-context: s3_0_c4_c6_0=%llx\n", value);
	asm volatile("mrs %0, s3_0_c12_c12_7" : "=r"(value));
	pr_info("mtee-context: s3_0_c12_c12_7=%llx\n", value);
	asm volatile("mrs %0, s3_0_c12_c12_3" : "=r"(value));
	pr_info("mtee-context: s3_0_c12_c12_3=%llx\n", value);
}

int KREE_InitTZ(void)
{
	uint32_t paramTypes;
	union MTEEC_PARAM param[4];
	int ret;

	if (trace_smc)
		mtee_log_cpu_context();

	if (trace_smc) {
		u64 tcr, sctlr, mair;
		unsigned long sp;

		asm volatile("mrs %0, tcr_el1" : "=r"(tcr));
		asm volatile("mrs %0, sctlr_el1" : "=r"(sctlr));
		asm volatile("mrs %0, mair_el1" : "=r"(mair));
		asm volatile("mov %0, sp" : "=r"(sp));
		pr_info("mtee-smc: stack=%lx linear=%d\n", sp, virt_addr_valid((void *)sp));
		pr_info("mtee-smc: initial CPU=%u\n", raw_smp_processor_id());
		pr_info("mtee-smc: TCR=%llx SCTLR=%llx MAIR=%llx PAGE_OFFSET=%lx\n",
			tcr, sctlr, mair, PAGE_OFFSET);
	}
	paramTypes = TZPT_NONE;
	ret = KREE_TeeServiceCall(
			(KREE_SESSION_HANDLE) MTEE_SESSION_HANDLE_SYSTEM,
			TZCMD_SYS_INIT, paramTypes, param);

	return ret;
}


static bool stack_uuid = true;
module_param(stack_uuid, bool, 0444);
MODULE_PARM_DESC(stack_uuid, "Diagnostic: bounded session UUID on task stack (requires stack buffers)");

int KREE_CreateSession(const char *ta_uuid, KREE_SESSION_HANDLE *pHandle)
{
	uint32_t paramTypes;
	union MTEEC_PARAM param[4];
	int ret;

	if (!ta_uuid || !pHandle)
		return TZ_RESULT_ERROR_BAD_PARAMETERS;

	param[0].mem.buffer = (char *)ta_uuid;
	param[0].mem.size = strlen(ta_uuid) + 1;
	paramTypes = TZ_ParamTypes2(TZPT_MEM_INPUT, TZPT_VALUE_OUTPUT);

	if (stack_uuid) {
		char uuid[128];
		size_t length;

		if (!stack_ree || !stack_params || !in_task() ||
		    tee_va_offset || physical_buffers || alias_buffers)
			return TZ_RESULT_ERROR_BAD_PARAMETERS;
		length = strnlen(ta_uuid, sizeof(uuid));
		if (length == sizeof(uuid))
			return TZ_RESULT_ERROR_BAD_PARAMETERS;
		/* NoCheck is synchronous: keep UUID alive through every callback. */
		memcpy(uuid, ta_uuid, length + 1);
		memset(param, 0, sizeof(param));
		param[0].mem.buffer = uuid;
		param[0].mem.size = length + 1;
		ret = KREE_TeeServiceCallNoCheck(
			(KREE_SESSION_HANDLE) MTEE_SESSION_HANDLE_SYSTEM,
			TZCMD_SYS_SESSION_CREATE, paramTypes, param);
	} else
		ret = KREE_TeeServiceCall(
			(KREE_SESSION_HANDLE) MTEE_SESSION_HANDLE_SYSTEM,
			TZCMD_SYS_SESSION_CREATE, paramTypes, param);

	if (ret == TZ_RESULT_SUCCESS)
		*pHandle = (KREE_SESSION_HANDLE)param[1].value.a;

	return ret;
}
EXPORT_SYMBOL(KREE_CreateSession);

int KREE_CreateSessionWithTag(const char *ta_uuid,
					KREE_SESSION_HANDLE *pHandle,
					const char *tag)
{
	uint32_t paramTypes;
	union MTEEC_PARAM param[4];
	int ret;

	if (!ta_uuid || !pHandle)
		return TZ_RESULT_ERROR_BAD_PARAMETERS;

	param[0].mem.buffer = (char *)ta_uuid;
	param[0].mem.size = strlen(ta_uuid) + 1;
	param[1].mem.buffer = (char *)tag;
	if (tag != NULL && strlen(tag) != 0)
		param[1].mem.size = strlen(tag) + 1;
	else
		param[1].mem.size = 0;
	paramTypes = TZ_ParamTypes3(TZPT_MEM_INPUT,
					TZPT_MEM_INPUT,
					TZPT_VALUE_OUTPUT);

	ret = KREE_TeeServiceCall(
			(KREE_SESSION_HANDLE) MTEE_SESSION_HANDLE_SYSTEM,
			TZCMD_SYS_SESSION_CREATE_WITH_TAG, paramTypes, param);

	if (ret == TZ_RESULT_SUCCESS)
		*pHandle = (KREE_SESSION_HANDLE)param[2].value.a;

	return ret;
}
EXPORT_SYMBOL(KREE_CreateSessionWithTag);

int KREE_CloseSession(KREE_SESSION_HANDLE handle)
{
	uint32_t paramTypes;
	union MTEEC_PARAM param[4];
	int ret;

	param[0].value.a = (uint32_t) handle;
	paramTypes = TZ_ParamTypes1(TZPT_VALUE_INPUT);

	ret = KREE_TeeServiceCall(
			(KREE_SESSION_HANDLE) MTEE_SESSION_HANDLE_SYSTEM,
			TZCMD_SYS_SESSION_CLOSE, paramTypes, param);

	return ret;
}
EXPORT_SYMBOL(KREE_CloseSession);

#include "tz_cross/tz_error_strings.h"

const char *TZ_GetErrorString(int res)
{
	return _TZ_GetErrorString(res);
}
EXPORT_SYMBOL(TZ_GetErrorString);
