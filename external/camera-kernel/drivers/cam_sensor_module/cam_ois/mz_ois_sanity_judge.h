/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Meizu 21 (M2461) DW9784 OIS sanity-check decision helpers.
 *
 * These are the two pure decision points of the stock OIS sanity loop:
 *  - the sampling branch that flags a sample whose absolute value exceeds
 *    the criterion, and
 *  - the final branch that turns the accumulated error count into a
 *    pass/fail result.
 *
 * Both functions only inspect their arguments; they perform no I/O, take no
 * locks and touch no global state.
 */

#ifndef __MZ_OIS_SANITY_JUDGE_H
#define __MZ_OIS_SANITY_JUDGE_H

#include <linux/types.h>

/**
 * mz_ois_sanity_sample_failed - test one signed sample pair against a limit
 * @x: first signed 16-bit sample
 * @y: second signed 16-bit sample
 * @criterion: limit both samples' absolute values are compared against
 *
 * Evaluates both samples in @c int arithmetic and takes the absolute value
 * of each.  A sample fails when its absolute value is strictly greater than
 * @criterion.
 *
 * Return: true if either sample exceeds @criterion, false otherwise.
 */
bool mz_ois_sanity_sample_failed(s16 x, s16 y, int criterion);

/**
 * mz_ois_sanity_judge - decide the sanity result from an error count
 * @errors: number of samples that exceeded the criterion
 * @level: highest error count still considered acceptable
 *
 * Return: -1 when @errors is strictly greater than @level, 0 otherwise.
 */
int mz_ois_sanity_judge(int errors, int level);

#endif /* __MZ_OIS_SANITY_JUDGE_H */
