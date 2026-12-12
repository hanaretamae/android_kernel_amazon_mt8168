/* SPDX-License-Identifier: GPL-2.0 */
/*
 * onyx 6.18: MediaTek's GIC extension (4.14) is not in mainline. BTIF uses
 * only mt_irq_dump_status(), to print the GIC state of its interrupt in
 * error dumps; the 6.18 GIC driver has no such dump, so it prints the
 * interrupt's number only.
 */
#ifndef ONYX_MTK_GIC_EXTEND_H
#define ONYX_MTK_GIC_EXTEND_H
#include <linux/printk.h>

static inline void mt_irq_dump_status(int irq)
{
	pr_info("mt_irq_dump_status: irq %d (no GIC dump on 6.18)\n", irq);
}
#endif
