// SPDX-License-Identifier: GPL-2.0-only
/*
 * Meizu 21 (M2461) DW9784 OIS sanity-check decision helpers.
 *
 * The stock OIS sanity loop reads a pair of signed 16-bit samples per
 * iteration, increments an error counter once when the absolute value of
 * either sample is strictly greater than a criterion, and finally reports a
 * failure when the accumulated error count is strictly greater than a level.
 *
 * These two helpers reproduce only those branch decisions.  They are pure:
 * they read their arguments only and never perform device access.
 */

#include "mz_ois_sanity_judge.h"

bool mz_ois_sanity_sample_failed(s16 x, s16 y, int criterion)
{
	int ax = (int)x;
	int ay = (int)y;

	if (ax < 0)
		ax = -ax;
	if (ay < 0)
		ay = -ay;

	return ax > criterion || ay > criterion;
}

int mz_ois_sanity_judge(int errors, int level)
{
	return errors > level ? -1 : 0;
}
