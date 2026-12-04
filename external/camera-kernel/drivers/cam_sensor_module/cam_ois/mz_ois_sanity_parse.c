// SPDX-License-Identifier: GPL-2.0
#include <linux/kernel.h>
#include <linux/types.h>

#include "mz_ois_sanity_parse.h"

size_t mz_ois_sanity_parse(struct mz_ois_sanity_settings *settings,
			   const char *buf, size_t count)
{
	sscanf(buf, "%d%d%d", &settings->criterion, &settings->count,
	       &settings->level);

	return count;
}
