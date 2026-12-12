// SPDX-License-Identifier: GPL-2.0
/*
 * /proc/idme for Amazon onyx (Fire HD 8, 10th generation, MT8168).
 *
 * The bootloader passes each IDME field as /idme/<name> in the device
 * tree, with the bytes in "value" and a mode in "permission". As the
 * stock 4.14 kernel's idme driver (drivers/misc/idme.c, Copyright 2013
 * Amazon Technologies, Inc., GPL-2.0) did, show each field read-only in
 * /proc/idme/<name>; mac_sec is readable by its owner, system (1000),
 * only. The stock vendor's IDME HAL reads these files.
 */
#include <linux/module.h>
#include <linux/of.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/stat.h>
#include <linux/uidgid.h>

#define ONYX_IDME_MAC_SEC	"mac_sec"
#define ONYX_IDME_MAC_SEC_UID	1000

static struct proc_dir_entry *onyx_idme_dir;

static int onyx_idme_show(struct seq_file *seq, void *v)
{
	const struct property *value = seq->private;

	seq_write(seq, value->value, value->length);
	return 0;
}

static int onyx_idme_open(struct inode *inode, struct file *file)
{
	return single_open(file, onyx_idme_show, pde_data(inode));
}

static const struct proc_ops onyx_idme_ops = {
	.proc_open = onyx_idme_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static int __init onyx_idme_init(void)
{
	struct device_node *root, *child;

	root = of_find_node_by_path("/idme");
	if (!root)
		return -ENODEV;

	onyx_idme_dir = proc_mkdir("idme", NULL);
	if (!onyx_idme_dir) {
		of_node_put(root);
		return -ENOMEM;
	}

	/*
	 * The device tree from the bootloader is never freed, so the
	 * properties outlive the files.
	 */
	for_each_child_of_node(root, child) {
		const char *name = of_node_full_name(child);
		struct property *value = of_find_property(child, "value", NULL);
		struct proc_dir_entry *pde;
		bool mac_sec = !strcmp(name, ONYX_IDME_MAC_SEC);
		u32 perm;

		if (!value || of_property_read_u32(child, "permission", &perm))
			continue;
		/* The fields cannot be written. */
		perm &= 0777 & ~0222;
		if (mac_sec)
			perm = 0400;
		pde = proc_create_data(name, perm, onyx_idme_dir, &onyx_idme_ops, value);
		if (!pde) {
			pr_warn("onyx-idme: cannot create /proc/idme/%s\n", name);
			continue;
		}
		if (mac_sec)
			proc_set_user(pde, KUIDT_INIT(ONYX_IDME_MAC_SEC_UID), GLOBAL_ROOT_GID);
	}
	of_node_put(root);
	return 0;
}
module_init(onyx_idme_init);

static void __exit onyx_idme_exit(void)
{
	proc_remove(onyx_idme_dir);
}
module_exit(onyx_idme_exit);

MODULE_DESCRIPTION("Amazon IDME fields in /proc/idme for onyx");
MODULE_LICENSE("GPL");
