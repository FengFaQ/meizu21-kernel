// SPDX-License-Identifier: GPL-2.0-only
/*
 * I54-06: bounded sanity-show core for the DW9784 OIS sanity attribute.
 *
 * Reproduces only the stock sanity_show sequence:
 *   - reject a controller that is not in CAM_OIS_START;
 *   - issue the stock "pass" write-back command first (the stock path
 *     ignores its return value);
 *   - read pairs of fixed axis samples through mz_ois_sanity_read_sample();
 *   - count one error per pair whose |x| or |y| exceeds the criterion;
 *   - sleep 5 ms after every pair;
 *   - judge the accumulated errors against the configured level;
 *   - issue the stock "fail" write-back command when the check failed;
 *   - persist the outcome through mz_ois_sanity_status_write();
 *   - format the numeric result into the sysfs buffer.
 *
 * The caller owns @ctrl, holds ctrl->ois_mutex and has already validated the
 * CCI master path; this translation unit takes no lock, performs no
 * registration and starts no calibration of its own.
 *
 * No EXPORT_SYMBOL: the symbol stays inside camera.ko.
 */
#include <linux/delay.h>
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/sysfs.h>
#include <linux/types.h>

#include "cam_ois_dev.h"

#include "mz_ois_sanity_parse.h"
#include "mz_ois_sanity_sample.h"
#include "mz_ois_sanity_judge.h"
#include "mz_ois_sanity_command.h"
#include "mz_ois_cali_transaction.h"

#include "mz_ois_sanity_show_core.h"

/*
 * Upper bound on the sample count.
 *
 * The stock loop accepts an unvalidated, extreme range.  This bound is
 * intentionally narrower than that unverified range: it exists only so a
 * sysfs store cannot hold ctrl->ois_mutex across an unbounded sample loop.
 * It is a kernel liveness guard, not a recovered OEM limit.
 */
#define MZ_OIS_SANITY_MAX_COUNT	1000

ssize_t mz_ois_sanity_show_core(struct cam_ois_ctrl_t *ctrl,
				const struct mz_ois_sanity_settings *settings,
				char *buf)
{
	int errors = 0;
	int rc;
	int i;

	if (!ctrl || !settings || !buf)
		return -EINVAL;

	if (ctrl->cam_ois_state != CAM_OIS_START)
		return -EIO;

	if (settings->count > MZ_OIS_SANITY_MAX_COUNT)
		return -ERANGE;

	/*
	 * Stock issues the "pass" command before sampling and ignores its
	 * result; keep that exact behaviour here.
	 */
	mz_ois_sanity_command(ctrl, false);

	for (i = 0; i < settings->count; i++) {
		s16 x;
		s16 y;

		rc = mz_ois_sanity_read_sample(ctrl, &x, &y);
		if (rc < 0)
			return sysfs_emit(buf, "%d\n", rc);

		/* A pair contributes at most one error. */
		errors += mz_ois_sanity_sample_failed(x, y,
						      settings->criterion);

		mdelay(5);
	}

	rc = mz_ois_sanity_judge(errors, settings->level);
	if (rc != 0)
		mz_ois_sanity_command(ctrl, true);

	/*
	 * Persist the outcome after the device commands; the write-back is
	 * best effort and must not replace the sanity result.
	 */
	i = mz_ois_sanity_status_write(rc != 0);
	if (i)
		pr_err("mz_ois_sanity: status write failed: %d\n", i);

	return sysfs_emit(buf, "%d\n", rc);
}
