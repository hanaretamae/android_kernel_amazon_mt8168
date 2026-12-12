// SPDX-License-Identifier: GPL-2.0
/* Optional onyx diagnostic; normal task and IRQ stacks are unchanged. */
#include <linux/delay.h>
#include <linux/errno.h>
#include <linux/gfp.h>
#include <linux/irqflags.h>
#include <linux/kernel.h>
#include <linux/mm.h>
#include <linux/preempt.h>
#include <linux/sched.h>
#include <asm/thread_info.h>
#include "tz_linear_stack.h"

extern void mtee_stack_call_asm(void *argument, void (*function)(void *), void *top);

struct mtee_stack_context {
	void (*function)(void *);
	void *argument;
	unsigned long base;
	unsigned long observed;
	bool linear;
	bool valid;
};

static void mtee_stack_invoke(void *argument)
{
	struct mtee_stack_context *context = argument;
	unsigned long sp;

	asm volatile("mov %0, sp" : "=r"(sp) : : "memory");
	context->observed = sp;
	context->linear = virt_addr_valid((void *)sp);
	context->valid = context->linear && sp >= context->base &&
		sp < context->base + THREAD_SIZE;
	if (context->valid)
		context->function(context->argument);
}

int mtee_call_on_linear_stack(void (*function)(void *), void *argument)
{
	struct mtee_stack_context context;
	struct page *pages;
	unsigned int order = get_order(2 * THREAD_SIZE);
	void *base;

	/* Never allocate or switch stacks in atomic, IRQ or SCS context. */
	if (!in_task() || !preemptible() || irqs_disabled() ||
	    IS_ENABLED(CONFIG_SHADOW_CALL_STACK))
		return -EOPNOTSUPP;
	pages = alloc_pages(GFP_KERNEL | __GFP_ZERO, order);
	if (!pages)
		return -ENOMEM;
	base = page_address(pages);
	if (!IS_ALIGNED((unsigned long)base, 2 * THREAD_SIZE)) {
		__free_pages(pages, order);
		return -EINVAL;
	}
	context = (struct mtee_stack_context) {
		.function = function, .argument = argument,
		.base = (unsigned long)base,
	};
	preempt_disable();
	mtee_stack_call_asm(&context, mtee_stack_invoke, base + THREAD_SIZE);
	preempt_enable();
	__free_pages(pages, order);
	if (!context.valid)
		return -EFAULT;
	return 0;
}

struct mtee_stack_test {
	unsigned long value;
	unsigned long result;
	unsigned long observed;
	bool irq_masked;
	bool linear;
};

static void mtee_stack_test_function(void *argument)
{
	struct mtee_stack_test *test = argument;
	unsigned long sp;

	asm volatile("mov %0, sp" : "=r"(sp) : : "memory");
	test->observed = sp;
	test->linear = virt_addr_valid((void *)sp);
	test->irq_masked = irqs_disabled();
	test->result = test->value ^ 0x4d544545UL;
	/* Exercise interrupt-enabled execution without scheduling on this stack. */
	mdelay(20);
}

int mtee_linear_stack_selftest(void)
{
	struct mtee_stack_test test = { .value = 0x12345678UL };
	unsigned long before, after;
	unsigned int count = preempt_count();
	bool masked = irqs_disabled();
	int ret;

	asm volatile("mov %0, sp" : "=r"(before) : : "memory");
	ret = mtee_call_on_linear_stack(mtee_stack_test_function, &test);
	asm volatile("mov %0, sp" : "=r"(after) : : "memory");
	if (ret)
		return ret;
	pr_info("mtee-linear-stack: before=%lx observed=%lx after=%lx linear=%d irq_masked=%d\n",
		before, test.observed, after, test.linear, test.irq_masked);
	if (before != after || count != preempt_count() ||
	    masked != irqs_disabled() || test.irq_masked || !test.linear ||
	    test.result != (test.value ^ 0x4d544545UL))
		return -EIO;
	return 0;
}
