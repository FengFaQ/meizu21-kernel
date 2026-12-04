// SPDX-License-Identifier: GPL-2.0-only
/*
 * Pure-in-memory geometry for the stock DW9784 normal payload.
 *
 * See mz_dw9784_normal_payload.h for the contract and the evidence citation.
 * The only inputs are the declared image length, a word index, and two output
 * pointers.  Nothing here reads firmware bytes, talks to a device, decodes a
 * command, or writes a file.
 *
 * Derivation of the constants, from the fixed stock geometry:
 *
 *   image bytes        20992
 *   word width             2  (one 16-bit little-endian word per index)
 *   word count         20992 / 2 = 10496, valid indices 0 .. 10495
 *   main segment       bytes [0, 20480)    = words [0, 10240)
 *   secondary segment  bytes [20480, 20992) = words [10240, 10496)
 *
 * The secondary flag is therefore true iff the index is at or beyond the
 * first secondary word, 20480 / 2 = 10240.
 */

#include <linux/errno.h>

#include "mz_dw9784_normal_payload.h"

#define MZ_DW9784_NORMAL_IMAGE_BYTES	20992u
#define MZ_DW9784_NORMAL_WORD_BYTES	2u
#define MZ_DW9784_NORMAL_WORD_COUNT \
	(MZ_DW9784_NORMAL_IMAGE_BYTES / MZ_DW9784_NORMAL_WORD_BYTES)
#define MZ_DW9784_SECONDARY_FIRST_WORD	10240u

int mz_dw9784_normal_payload_offset(size_t image_size, size_t word_index,
				    size_t *offset, bool *secondary)
{
	/*
	 * Reject unusable output pointers and every non-stock image length,
	 * including the empty image, as -EINVAL.  Checking the length before
	 * the index keeps the error contract unambiguous for malformed images.
	 */
	if (!offset || !secondary)
		return -EINVAL;
	if (image_size != MZ_DW9784_NORMAL_IMAGE_BYTES)
		return -EINVAL;

	/*
	 * 10496 words exist, so the largest valid index is 10495.  size_t is
	 * unsigned, so only the upper bound needs an explicit check.
	 */
	if (word_index >= MZ_DW9784_NORMAL_WORD_COUNT)
		return -ERANGE;

	/*
	 * Both writes happen only after every check passed.  The index bound
	 * guarantees 2 * word_index <= 20990, so the multiplication cannot
	 * overflow or reach past the accepted image.
	 */
	*offset = word_index * MZ_DW9784_NORMAL_WORD_BYTES;
	*secondary = word_index >= MZ_DW9784_SECONDARY_FIRST_WORD;
	return 0;
}
