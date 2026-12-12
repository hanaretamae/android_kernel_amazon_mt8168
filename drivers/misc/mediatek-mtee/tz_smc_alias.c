// SPDX-License-Identifier: GPL-2.0
/* Onyx-only diagnostic alias; the kernel's normal memory layout is unchanged. */
#include <linux/errno.h>
#include <linux/gfp.h>
#include <linux/irqflags.h>
#include <linux/kernel.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/preempt.h>
#include <linux/sched.h>
#include <linux/slab.h>
#include <linux/vmalloc.h>
#include <asm/cacheflush.h>
#include <asm/memory.h>
#include <asm/pgtable.h>
#include "tz_smc_alias.h"

/* NS never dereferences an AttrIndx=4 alias: it is device memory in 6.18,
 * but normal memory in the measured 4.14 MAIR layout. Only firmware gets it.
 * This does not change MAIR or any existing page table entry.
 */
static bool alias_attr4;
module_param(alias_attr4, bool, 0444);
MODULE_PARM_DESC(alias_attr4, "Diagnostic: legacy AttrIndx=4 on the private SMC alias only");

#if IS_BUILTIN(CONFIG_MTK_MTEE)
void mtee_alias_free(struct mtee_smc_alias *alias)
{
	if (alias->area)
		free_vm_area(alias->area);
	if (alias->page) {
		if (alias->borrowed)
			put_page(alias->page);
		else
			__free_page(alias->page);
	}
	*alias = (struct mtee_smc_alias) {};
}

int mtee_alias_alloc(struct mtee_smc_alias *alias, size_t size)
{
	const unsigned long offset = 0xffffffbfc0000000UL;
	unsigned long address;
	pgprot_t prot = PAGE_KERNEL;
	int ret;

	*alias = (struct mtee_smc_alias) {};
	if (!in_task() || !preemptible() || irqs_disabled() ||
	    VA_BITS != 39 || PAGE_SIZE != 4096 || IS_ENABLED(CONFIG_KASAN))
		return -EOPNOTSUPP;
	if (!size || size > PAGE_SIZE)
		return -EINVAL;
	alias->page = alloc_page(GFP_KERNEL | __GFP_ZERO);
	if (!alias->page)
		return -ENOMEM;
	address = (unsigned long)page_to_phys(alias->page) + offset;
	/* Stay in the module VA window, away from the kernel image/other maps. */
	if (address < MODULES_VADDR || address > MODULES_END - 2 * PAGE_SIZE) {
		ret = -ERANGE;
		goto fail;
	}
	/* Keep the ordinary guard page; never replace an existing mapping. */
	alias->area = __get_vm_area_caller(PAGE_SIZE, VM_MAP, address,
			address + 2 * PAGE_SIZE, (const void *)_RET_IP_);
	if (!alias->area) {
		ret = -ENOMEM;
		goto fail;
	}
	if ((unsigned long)alias->area->addr != address) {
		ret = -EADDRNOTAVAIL;
		goto fail;
	}
	if (alias_attr4)
		prot = __pgprot((pgprot_val(prot) & ~PTE_ATTRINDX_MASK) | PTE_ATTRINDX(4));
	ret = vmap_pages_range(address, address + PAGE_SIZE, prot,
			&alias->page, PAGE_SHIFT);
	if (ret)
		goto fail;
	if (vmalloc_to_page((void *)address) != alias->page) {
		ret = -EFAULT;
		goto fail;
	}
	alias->normal = page_address(alias->page);
	alias->address = (void *)address;
	pr_info("mtee-alias: mapping prot=%llx attr4=%u\n",
		(unsigned long long)pgprot_val(prot), alias_attr4);
	return 0;
fail:
	mtee_alias_free(alias);
	return ret;
}

int mtee_alias_map_existing(struct mtee_smc_alias *alias, struct page *page)
{
	const unsigned long offset = 0xffffffbfc0000000UL;
	unsigned long address;
	pgprot_t prot = PAGE_KERNEL;
	int ret;

	*alias = (struct mtee_smc_alias) {};
	if (!in_task() || !preemptible() || irqs_disabled() ||
	    VA_BITS != 39 || PAGE_SIZE != 4096 || IS_ENABLED(CONFIG_KASAN))
		return -EOPNOTSUPP;
	if (!page)
		return -EINVAL;
	get_page(page);
	alias->page = page;
	alias->borrowed = true;
	address = (unsigned long)page_to_phys(alias->page) + offset;
	/* Stay in the module VA window, away from the kernel image/other maps. */
	if (address < MODULES_VADDR || address > MODULES_END - 2 * PAGE_SIZE) {
		ret = -ERANGE;
		goto fail;
	}
	/* Keep the ordinary guard page; never replace an existing mapping. */
	alias->area = __get_vm_area_caller(PAGE_SIZE, VM_MAP, address,
			address + 2 * PAGE_SIZE, (const void *)_RET_IP_);
	if (!alias->area) {
		ret = -ENOMEM;
		goto fail;
	}
	if ((unsigned long)alias->area->addr != address) {
		ret = -EADDRNOTAVAIL;
		goto fail;
	}
	if (alias_attr4)
		prot = __pgprot((pgprot_val(prot) & ~PTE_ATTRINDX_MASK) | PTE_ATTRINDX(4));
	ret = vmap_pages_range(address, address + PAGE_SIZE, prot,
			&alias->page, PAGE_SHIFT);
	if (ret)
		goto fail;
	if (vmalloc_to_page((void *)address) != alias->page) {
		ret = -EFAULT;
		goto fail;
	}
	/* Never clean/invalidate a live task stack page through this alias. */
	alias->normal = NULL;
	alias->address = (void *)address;
	pr_info("mtee-alias: mapping prot=%llx attr4=%u\n",
		(unsigned long long)pgprot_val(prot), alias_attr4);
	pr_info("mtee-alias: borrowed pa=%llx va=%lx\n",
		(unsigned long long)page_to_phys(page), address);
	return 0;
fail:
	mtee_alias_free(alias);
	return ret;
}

/*
 * Map count physically contiguous pages, owned by the caller, at their
 * legacy VA (PA + offset). The alias takes no reference: free the alias
 * before the pages.
 */
int mtee_alias_map_contig(struct mtee_smc_alias *alias, struct page *first,
			  unsigned int count)
{
	const unsigned long offset = 0xffffffbfc0000000UL;
	unsigned long address, size = (unsigned long)count << PAGE_SHIFT;
	struct page **pages;
	unsigned int i;
	int ret;

	*alias = (struct mtee_smc_alias) {};
	if (!in_task() || !preemptible() || irqs_disabled() ||
	    VA_BITS != 39 || PAGE_SIZE != 4096 || IS_ENABLED(CONFIG_KASAN))
		return -EOPNOTSUPP;
	if (!first || !count)
		return -EINVAL;
	address = (unsigned long)page_to_phys(first) + offset;
	/* Stay in the module VA window, with the guard page after the range. */
	if (address < MODULES_VADDR || address + size > MODULES_END - PAGE_SIZE)
		return -ERANGE;
	pages = kmalloc_array(count, sizeof(*pages), GFP_KERNEL);
	if (!pages)
		return -ENOMEM;
	for (i = 0; i < count; i++)
		pages[i] = first + i;	/* one allocation: one memmap run */
	/* Never replace an existing mapping. */
	alias->area = __get_vm_area_caller(size, VM_MAP, address,
			address + size + PAGE_SIZE, (const void *)_RET_IP_);
	if (!alias->area) {
		ret = -ENOMEM;
		goto fail;
	}
	if ((unsigned long)alias->area->addr != address) {
		ret = -EADDRNOTAVAIL;
		goto fail;
	}
	ret = vmap_pages_range(address, address + size, PAGE_KERNEL, pages, PAGE_SHIFT);
	if (ret)
		goto fail;
	if (vmalloc_to_page((void *)address) != first ||
	    vmalloc_to_page((void *)(address + size - PAGE_SIZE)) != pages[count - 1]) {
		ret = -EFAULT;
		goto fail;
	}
	kfree(pages);
	alias->address = (void *)address;
	return 0;
fail:
	kfree(pages);
	mtee_alias_free(alias);
	return ret;
}

void mtee_alias_sync(const struct mtee_smc_alias *alias)
{
	if (alias->normal)
		dcache_clean_inval_poc((unsigned long)alias->normal,
			(unsigned long)alias->normal + PAGE_SIZE);
}
#else
/* Fixed-address reservation is a built-in diagnostic, not a module API. */
int mtee_alias_alloc(struct mtee_smc_alias *alias, size_t size)
{
	*alias = (struct mtee_smc_alias) {};
	(void)size;
	return -EOPNOTSUPP;
}
int mtee_alias_map_existing(struct mtee_smc_alias *alias, struct page *page)
{
	*alias = (struct mtee_smc_alias) {};
	(void)page;
	return -EOPNOTSUPP;
}
int mtee_alias_map_contig(struct mtee_smc_alias *alias, struct page *first,
			  unsigned int count)
{
	*alias = (struct mtee_smc_alias) {};
	(void)first;
	(void)count;
	return -EOPNOTSUPP;
}
void mtee_alias_free(struct mtee_smc_alias *alias)
{
	*alias = (struct mtee_smc_alias) {};
}
void mtee_alias_sync(const struct mtee_smc_alias *alias)
{
	(void)alias;
}
#endif

int mtee_alias_selftest(void)
{
	struct mtee_smc_alias alias;
	u64 *normal, *mapped;
	int ret;

	/* The visibility selftest dereferences the alias: never use device attr. */
	if (alias_attr4)
		return -EOPNOTSUPP;
	ret = mtee_alias_alloc(&alias, sizeof(u64));
	if (ret)
		return ret;
	normal = alias.normal;
	mapped = alias.address;
	WRITE_ONCE(*normal, 0x4d54454512345678ULL);
	mtee_alias_sync(&alias);
	ret = READ_ONCE(*mapped) == 0x4d54454512345678ULL ? 0 : -EIO;
	if (!ret) {
		WRITE_ONCE(*mapped, 0x123456784d544545ULL);
		mtee_alias_sync(&alias);
		if (READ_ONCE(*normal) != 0x123456784d544545ULL)
			ret = -EIO;
	}
	pr_info("mtee-alias: normal=%lx mapped=%lx same_page=%d result=%d\n",
		(unsigned long)normal, (unsigned long)mapped,
		vmalloc_to_page(mapped) == alias.page, ret);
	mtee_alias_free(&alias);
	return ret;
}
