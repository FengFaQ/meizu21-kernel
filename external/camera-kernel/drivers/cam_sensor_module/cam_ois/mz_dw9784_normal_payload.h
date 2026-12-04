/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Stock DW9784 normal-payload word geometry, exposed as pure arithmetic.
 *
 * The stock download path walks the 20992-byte DW9784 payload one 16-bit
 * little-endian word at a time.  The stock firmware has two contiguous
 * segments within that one image:
 *
 *   words    0 .. 10239  -> image bytes     0 .. 20479  (main segment)
 *   words 10240 .. 10495 -> image bytes 20480 .. 20991  (secondary segment)
 *
 * Both segments are read from the same original image.  "Secondary" is only a
 * segment selector for the caller; it is not a second buffer, a second
 * transfer, or a different source.  This module intentionally contains no
 * image bytes, no device I/O, no register/address access, and no state: it
 * only converts a validated word index into a byte offset plus that selector.
 *
 * Evidence: 07/out/cold07-fw-lifecycle/coordinator-stock-payload-geometry.tsv
 * (fixed stock camera.ko SHA256, main_source_bytes [0,20480), and
 * secondary_source_bytes [20480,20992)).  The TSV is the authority for the
 * fixed 20992-byte length and the 20480-byte segment boundary; this header
 * does not restate any hardware sequence.
 *
 * The API is deliberately small so it can be reviewed on the host without a
 * kernel tree, firmware blob, device, or stock disassembly.
 */

#ifndef MZ_DW9784_NORMAL_PAYLOAD_H
#define MZ_DW9784_NORMAL_PAYLOAD_H

#include <linux/types.h>

/**
 * mz_dw9784_normal_payload_offset - map a payload word to its byte offset
 *
 * @image_size:  caller-supplied length of the complete payload image.
 *               Only the exact stock length 20992 is accepted.
 * @word_index:  16-bit word position in the image, 0 .. 10495 inclusive.
 * @offset:      output byte offset of that word; on success it is exactly
 *               2 * @word_index (0 .. 20990, always even).
 * @secondary:   output segment selector; on success it is true for words in
 *               [10240, 10495] (image bytes [20480, 20991]) and false for
 *               words in [0, 10239] (image bytes [0, 20479]).
 *
 * This function performs no I/O and has no side effects beyond writing the
 * two output parameters on success.  On failure neither output is written,
 * so a caller can keep its previous values or leave them uninitialised.
 *
 * Return:
 * * 0        - @word_index is in range; @offset and @secondary were written.
 * * -EINVAL  - @offset or @secondary is NULL, or @image_size is 0 (empty
 *              image) or any length other than 20992.
 * * -ERANGE  - @image_size is valid but @word_index is 10496 or larger.
 *
 * The order of checks makes -EINVAL authoritative for an invalid length: an
 * index that is out of range for a well-formed image is reported as -ERANGE,
 * while a malformed image is rejected before the index is considered.
 */
int mz_dw9784_normal_payload_offset(size_t image_size, size_t word_index,
				    size_t *offset, bool *secondary);

#endif /* MZ_DW9784_NORMAL_PAYLOAD_H */
