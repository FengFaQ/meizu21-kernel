/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _MZ_OIS_SANITY_PARSE_H
#define _MZ_OIS_SANITY_PARSE_H

#include <linux/kernel.h>
#include <linux/types.h>

/*
 * Sanity gate parameters carried by the OIS controller and shared with the
 * sysfs attribute layer.
 */
struct mz_ois_sanity_settings {
	int criterion;
	int count;
	int level;
};

/* Initializer only; valid in a static or automatic initializer. */
#define MZ_OIS_SANITY_DEFAULTS	{ .criterion = 60, .count = 100, .level = 10 }

size_t mz_ois_sanity_parse(struct mz_ois_sanity_settings *settings,
			   const char *buf, size_t count);

#endif /* _MZ_OIS_SANITY_PARSE_H */
