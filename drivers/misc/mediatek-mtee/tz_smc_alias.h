/* SPDX-License-Identifier: GPL-2.0 */
#ifndef MTEE_SMC_ALIAS_H
#define MTEE_SMC_ALIAS_H
#include <linux/types.h>
struct page;
struct vm_struct;
struct mtee_smc_alias {
	struct page *page;
	struct vm_struct *area;
	void *normal;
	void *address;
};
int mtee_alias_alloc(struct mtee_smc_alias *alias, size_t size);
void mtee_alias_free(struct mtee_smc_alias *alias);
void mtee_alias_sync(const struct mtee_smc_alias *alias);
int mtee_alias_selftest(void);
#endif
