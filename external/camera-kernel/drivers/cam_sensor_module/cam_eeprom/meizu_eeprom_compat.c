// SPDX-License-Identifier: GPL-2.0-only
/* Meizu 21 Pro EEPROM compatibility. */

#include <linux/err.h>
#include <linux/string.h>

#include "cam_eeprom_dev.h"
#include "meizu_eeprom_compat.h"

#define MEIZU_EEPROM_CACHE_PART_NAME        "camera"
#define MEIZU_EEPROM_CACHE_SLOT_SIZE        0x6400
#define MEIZU_EEPROM_CACHE_DATA_SLOT_BASE   10
#define MEIZU_EEPROM_CACHE_METADATA_SIZE    131
#define MEIZU_EEPROM_CACHE_RELOAD_OFFSET    128
#define MEIZU_EEPROM_CACHE_LENGTH_OFFSET    129
#define MEIZU_EEPROM_CACHE_ID_OFFSET        29
#define MEIZU_EEPROM_CACHE_ID_SIZE          10
#define MEIZU_EEPROM_CACHE_IDENTITY_SIZE    40

/*
 * meizu_private.ko: int sd_partition_rw(const char *name, int write,
 *                                        loff_t offset, void *buf, size_t len)
 * Argument order from ROM read_data_form_partition() 0x18b040.
 */
extern int sd_partition_rw(const char *name, int write, loff_t offset,
			   void *buf, size_t len);

/* ROM read_data_form_partition() 0x18b040: sd_partition_rw("camera", 0, ...) */
static int meizu_eeprom_cache_read(u64 offset, void *buffer, size_t length)
{
	if (!buffer || !length)
		return -EINVAL;

	return sd_partition_rw(MEIZU_EEPROM_CACHE_PART_NAME, 0, (loff_t)offset,
			       buffer, length);
}

static int meizu_eeprom_cache_layout(struct cam_eeprom_ctrl_t *e_ctrl,
				     struct cam_eeprom_memory_block_t *block,
				      struct cam_eeprom_memory_map_t **identity_map,
				      u64 *metadata_offset, u64 *data_offset)
{
	int j;

	if (!e_ctrl || !block || !block->map || !block->mapdata ||
	    !block->num_map || !block->num_data)
		return -EINVAL;

	if (e_ctrl->soc_info.index >= MEIZU_EEPROM_CACHE_DATA_SLOT_BASE ||
	    block->num_data > MEIZU_EEPROM_CACHE_SLOT_SIZE)
		return -ERANGE;

	*identity_map = NULL;
	for (j = 0; j < block->num_map; j++) {
		if (!block->map[j].mem.valid_size)
			continue;
		if (*identity_map)
			return -EINVAL;
		*identity_map = &block->map[j];
	}

	if (!*identity_map ||
	    (*identity_map)->mem.valid_size < MEIZU_EEPROM_CACHE_IDENTITY_SIZE ||
	    (*identity_map)->mem.valid_size != block->num_data)
		return -EINVAL;

	*metadata_offset = (u64)e_ctrl->soc_info.index *
		MEIZU_EEPROM_CACHE_SLOT_SIZE;
	*data_offset = (u64)(e_ctrl->soc_info.index +
		MEIZU_EEPROM_CACHE_DATA_SLOT_BASE) *
		MEIZU_EEPROM_CACHE_SLOT_SIZE;

	return 0;
}

static bool meizu_eeprom_cache_identity_valid(const u8 *identity)
{
	return memchr_inv(identity + MEIZU_EEPROM_CACHE_ID_OFFSET, 0,
		MEIZU_EEPROM_CACHE_ID_SIZE) &&
		memchr_inv(identity + MEIZU_EEPROM_CACHE_ID_OFFSET, 0xff,
			   MEIZU_EEPROM_CACHE_ID_SIZE);
}

int meizu_eeprom_read_cached_memory(struct cam_eeprom_ctrl_t *e_ctrl,
				    struct cam_eeprom_memory_block_t *block)
{
	struct cam_eeprom_memory_map_t *identity_map;
	struct cam_eeprom_soc_private *eb_info;
	struct cam_eeprom_i2c_info_t saved_i2c_info;
	u8 metadata[MEIZU_EEPROM_CACHE_METADATA_SIZE];
	u8 identity[MEIZU_EEPROM_CACHE_IDENTITY_SIZE];
	u64 metadata_offset;
	u64 data_offset;
	u16 cached_size;
	bool i2c_info_changed = false;
	int rc;

	rc = meizu_eeprom_cache_layout(e_ctrl, block, &identity_map,
				       &metadata_offset, &data_offset);
	if (rc)
		return rc;

	rc = meizu_eeprom_cache_read(metadata_offset, metadata,
				     sizeof(metadata));
	if (rc)
		goto restore_i2c;

	cached_size = metadata[MEIZU_EEPROM_CACHE_LENGTH_OFFSET] |
		(metadata[MEIZU_EEPROM_CACHE_LENGTH_OFFSET + 1] << 8);
	if (metadata[MEIZU_EEPROM_CACHE_RELOAD_OFFSET] != 0 ||
	    cached_size != block->num_data) {
		rc = -ENODATA;
		goto restore_i2c;
	}

	eb_info = e_ctrl->soc_info.soc_private;
	if (!eb_info) {
		rc = -EINVAL;
		goto restore_i2c;
	}

	if (identity_map->saddr) {
		saved_i2c_info = eb_info->i2c_info;
		i2c_info_changed = true;
		eb_info->i2c_info.slave_addr = identity_map->saddr;
		rc = cam_eeprom_update_i2c_info(e_ctrl, &eb_info->i2c_info);
		if (rc)
			goto restore_i2c;
	}

	rc = camera_io_dev_read_seq(&e_ctrl->io_master_info,
				    identity_map->mem.addr, identity,
				    identity_map->mem.addr_type,
				    identity_map->mem.data_type,
				    sizeof(identity));
	if (rc < 0)
		goto restore_i2c;

	if (!meizu_eeprom_cache_identity_valid(identity) ||
	    metadata[1] != identity[1] ||
	    memcmp(metadata + MEIZU_EEPROM_CACHE_ID_OFFSET,
		   identity + MEIZU_EEPROM_CACHE_ID_OFFSET,
		   MEIZU_EEPROM_CACHE_ID_SIZE)) {
		rc = -ENODATA;
		goto restore_i2c;
	}

	rc = meizu_eeprom_cache_read(data_offset, block->mapdata,
				     block->num_data);
	if (!rc && (block->mapdata[1] != identity[1] ||
		    memcmp(block->mapdata + MEIZU_EEPROM_CACHE_ID_OFFSET,
			   identity + MEIZU_EEPROM_CACHE_ID_OFFSET,
		   MEIZU_EEPROM_CACHE_ID_SIZE)))
		rc = -EBADMSG;

restore_i2c:
	if (i2c_info_changed) {
		int restore_rc;

		eb_info->i2c_info = saved_i2c_info;
		restore_rc = cam_eeprom_update_i2c_info(e_ctrl,
							&eb_info->i2c_info);
		if (!rc)
			rc = restore_rc;
	}
	return rc;
}
