// SPDX-License-Identifier: GPL-2.0
/*
 * mz_info - star_unit_info SMEM publish
 *
 * Second translation unit of mz_info.  Publishes the Meizu identification
 * block (magic/project_id/hw_id/rf_id) to the modem over qcom SMEM.
 */
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/types.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/soc/qcom/smem.h>

struct star_unit_info {
	u32 magic;
	u32 project_id;
	u32 hw_id;
	u32 rf_id;
	u8 reserved[32];
};

#define STAR_UNIT_INFO_MAGIC	0x77665544
#define STAR_UNIT_SMEM_HOST	(-1)
#define STAR_UNIT_SMEM_ITEM	0x86
#define STAR_UNIT_SMEM_SIZE	0x400

extern u32 meizu_get_project_id(void);
extern u32 meizu_get_hw_id(void);
extern u32 nfc_read_rf_id(void);

static struct star_unit_info *sui;

int star_unit_info_init(void)
{
	struct star_unit_info *info;
	size_t size;

	info = kzalloc(STAR_UNIT_SMEM_SIZE, GFP_KERNEL);
	if (!info) {
		pr_err("%s: failed to allocate space for star_unit_info\n",
		       "star_unit_smem_setup");
		return 0;
	}

	info->magic = STAR_UNIT_INFO_MAGIC;
	info->project_id = meizu_get_project_id();
	info->hw_id = meizu_get_hw_id();
	info->rf_id = nfc_read_rf_id();
	pr_err("star_unit_info (SMEM) for modem: magic = 0x%08x,project_id = 0x%x, hw_id = 0x%x, rf_id = 0x%x\n",
	       info->magic, info->project_id, info->hw_id, info->rf_id);

	if (qcom_smem_alloc(STAR_UNIT_SMEM_HOST, STAR_UNIT_SMEM_ITEM,
			    STAR_UNIT_SMEM_SIZE)) {
		pr_err("%s: failed to allocate star_unit_info in SMEM\n",
		       "star_unit_smem_setup");
		goto out;
	}

	sui = qcom_smem_get(STAR_UNIT_SMEM_HOST, STAR_UNIT_SMEM_ITEM, &size);
	if (!sui || size != STAR_UNIT_SMEM_SIZE) {
		pr_err("%s: failed to allocate star_unit_info in SMEM\n",
		       "star_unit_smem_setup");
		goto out;
	}
	memcpy(sui, info, STAR_UNIT_SMEM_SIZE);
out:
	kfree(info);
	return 0;
}
