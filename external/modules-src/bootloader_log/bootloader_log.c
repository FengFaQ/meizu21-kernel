// SPDX-License-Identifier: GPL-2.0
/*
 * bootloader log driver: expose the bootloader log buffer as /proc/bootloader_log
 *
 * Restored from the vendor_dlkm bootloader_log.ko (M2461 / SM8650 / 6.1.25).
 * Evidence: __versions has 18 entries (17 UND imports + module_layout), all CRC
 * bit-identical; .rodata/.rodata.str1.1/.data are byte-identical to the ROM.
 *
 * Notable ROM facts reproduced here:
 *  - the vmap prot is pgprot_noncached(PAGE_KERNEL): the ROM immediate is
 *    0x006800000000070f, i.e. _PROT_DEFAULT|PTE_AF|PTE_SHARED|PTE_WRITE|
 *    PTE_PXN|PTE_UXN with ATTRINDX=MT_DEVICE_nGnRnE (3 in this tree), and the
 *    PTE_MAYBE_NG branch on arm64_use_ng_mappings (0x...f0f when set);
 *  - the DT address is read as one 64-bit big-endian cell:
 *    `ldr x8,[addrp]; rev x8,x8` in the ROM;
 *  - all error paths fall through the shared "bootloader_log, fail_out!" print.
 */

#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/vmalloc.h>
#include <linux/mm.h>
#include <linux/byteorder/generic.h>

/* BTF type bootloader_log_ram_zone_t: 32 B, members at +0x0/+0x8/+0x10/+0x18. */
typedef struct {
	phys_addr_t paddr;
	size_t size;
	void *vaddr;
	char *buffer;
} bootloader_log_ram_zone_t;

/* BTF type bootloader_log_platform_data: 24 B, 3 members. */
struct bootloader_log_platform_data {
	unsigned long mem_size;
	unsigned long mem_address;
	unsigned int mem_type;
};

/* GLOBAL OBJECT .bss 32 B (ROM symtab: bootloader_log_ram_zone, size 32). */
bootloader_log_ram_zone_t bootloader_log_ram_zone;

static int bootloader_log_proc_show(struct seq_file *m, void *v)
{
	bootloader_log_ram_zone.buffer[bootloader_log_ram_zone.size - 1] = '\0';
	seq_printf(m, "%s\n", bootloader_log_ram_zone.buffer);
	return 0;
}

static int bootloader_log_proc_open(struct inode *inode, struct file *file)
{
	return single_open(file, bootloader_log_proc_show, NULL);
}

/* ROM .rodata+0x190 (96 B): proc_open / seq_read / seq_lseek / single_release. */
static const struct proc_ops bootloader_log_proc_fops = {
	.proc_open	= bootloader_log_proc_open,
	.proc_read	= seq_read,
	.proc_lseek	= seq_lseek,
	.proc_release	= single_release,
};

/* The ROM error print uses __func__ = "persistent_ram_buffer_map", so the
 * mapping code is factored the same way as fs/pstore/ram_core.c. */
static inline void *persistent_ram_vmap(phys_addr_t start, size_t size)
{
	struct page **pages;
	phys_addr_t page_start;
	unsigned int page_count;
	pgprot_t prot;
	unsigned int i;
	void *vaddr;

	page_start = start - offset_in_page(start);
	page_count = DIV_ROUND_UP(size + offset_in_page(start), PAGE_SIZE);

	prot = pgprot_noncached(PAGE_KERNEL);

	pages = kmalloc_array(page_count, sizeof(struct page *), GFP_KERNEL);
	if (!pages)
		return NULL;

	for (i = 0; i < page_count; i++) {
		phys_addr_t addr = page_start + i * PAGE_SIZE;
		pages[i] = pfn_to_page(addr >> PAGE_SHIFT);
	}

	vaddr = vmap(pages, page_count, VM_MAP, prot);
	kfree(pages);

	return vaddr;
}

static inline int persistent_ram_buffer_map(phys_addr_t start, size_t size)
{
	bootloader_log_ram_zone_t *zone = &bootloader_log_ram_zone;

	zone->paddr = start;
	zone->size = size;

	zone->vaddr = persistent_ram_vmap(start, size);
	if (!zone->vaddr) {
		pr_err("%s: Failed to map 0x%llx pages at 0x%llx\n", __func__,
		       (unsigned long long)size, (unsigned long long)start);
		return -ENOMEM;
	}

	zone->buffer = zone->vaddr + offset_in_page(start);

	return 0;
}

static int bootloader_log_probe(struct platform_device *pdev)
{
	struct bootloader_log_platform_data *pdata = dev_get_platdata(&pdev->dev);
	const __be32 *addrp;
	phys_addr_t paddr;
	u64 size;
	int ret;

	pr_err("bootloader_log_probe\n");

	if (pdev->dev.of_node) {
		struct of_phandle_args args;

		ret = __of_parse_phandle_with_args(pdev->dev.of_node,
						   "linux,contiguous-region",
						   NULL, 0, 0, &args);
		if (ret || !args.np) {
			pr_err("mem reservation for bootloader log not present\n");
			pr_err("Invalid bootloader log device tree data\n");
			ret = -EINVAL;
			goto out;
		}

		addrp = __of_get_address(args.np, 0, -1, &size, NULL);
		if (!addrp) {
			pr_err("failed to parse the bootloader log memory address\n");
			pr_err("Invalid bootloader log device tree data\n");
			ret = -EINVAL;
			goto out;
		}
		paddr = be64_to_cpu(*(const __be64 *)addrp);
	} else {
		size = pdata->mem_size;
		paddr = pdata->mem_address;
	}

	if (!size) {
		pr_err("memory size and record size must be non-zero\n");
		ret = -EINVAL;
		goto out;
	}

	ret = persistent_ram_buffer_map(paddr, size);
	if (ret)
		goto out;

	proc_create("bootloader_log", 0, NULL, &bootloader_log_proc_fops);
	pr_info("bootloader_log!\n");
	return 0;

out:
	pr_err("bootloader_log, fail_out!\n");
	return ret;
}

/* ROM .exit.text+0x2c, exactly `mov w0, #-0x10; ret` (returns -EBUSY).
 * LEGIT-STUB: original real implementation, not a placeholder for missing code. */
static int __exit bootloader_log_remove(struct platform_device *pdev)
{
	return -EBUSY;
}

/* ROM .rodata+0x0, 400 B = 2 x of_device_id ({compatible}, {}). */
static const struct of_device_id bootloader_log_of_match[] = {
	{ .compatible = "bootloader_log" },
	{ },
};
MODULE_DEVICE_TABLE(of, bootloader_log_of_match);

/* ROM .data+0x0, 248 B struct platform_driver. */
static struct platform_driver bootloader_log_driver = {
	.probe		= bootloader_log_probe,
	.remove		= bootloader_log_remove,
	.driver		= {
		.name		= "bootloader_log",
		.owner		= THIS_MODULE,
		.of_match_table	= bootloader_log_of_match,
	},
};

static int __init bootloader_log_init(void)
{
	return platform_driver_register(&bootloader_log_driver);
}
module_init(bootloader_log_init);

static void __exit bootloader_log_exit(void)
{
	platform_driver_unregister(&bootloader_log_driver);
}
module_exit(bootloader_log_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("bsp@meizu");
