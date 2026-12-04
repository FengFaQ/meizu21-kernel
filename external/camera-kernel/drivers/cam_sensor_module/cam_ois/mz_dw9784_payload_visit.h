/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Pure in-memory visitor over the stock DW9784 normal payload.
 *
 * The stock normal path consumes a fixed 20992-byte image as 10496
 * little-endian 16-bit words.  This module does not produce, own, or retain
 * that image: the caller passes a read-only pointer and its length, and the
 * visitor hands each decoded word to a caller-supplied callback together with
 * the word ordinal and the stock segment selector.
 *
 * The byte offset and the "secondary" selector are not re-derived here.  Each
 * word is located by calling the already verified
 *
 *     int mz_dw9784_normal_payload_offset(size_t image_size,
 *                                         size_t word_index,
 *                                         size_t *offset, bool *secondary);
 *
 * so this module is a thin traversal layer over that proven geometry, not a
 * second copy of it.  Nothing here reads a device, touches a register, decodes
 * a command, allocates memory, or writes the image.  The buffer is inspected
 * through a const pointer and is never modified.
 *
 * API shape (deliberately minimal):
 *
 *     typedef int (*mz_dw9784_payload_visit_fn)(void *context,
 *                                               size_t ordinal,
 *                                               u16 value,
 *                                               bool secondary);
 *
 *     int mz_dw9784_payload_visit(const u8 *image, size_t length,
 *                                 mz_dw9784_payload_visit_fn callback,
 *                                 void *context);
 *
 * Contract:
 *
 * - @image NULL, @callback NULL, or @length != 20992 -> -EINVAL, and the
 *   callback is never invoked.
 * - Otherwise the visitor walks words 0 .. (length / 2 - 1) in ascending
 *   order and calls @callback once per word with:
 *       ordinal   - the word index i,
 *       value     - image[off] | ((u16)image[off + 1] << 8), where off and
 *                   secondary came from mz_dw9784_normal_payload_offset(),
 *       secondary - that function's segment selector for this word.
 * - The callback may stop the walk by returning non-zero:
 *       < 0  -> that negative value is returned to the visitor's caller
 *               unchanged,
 *       > 0  -> -EIO is returned (a positive callback result is treated as
 *               an anomalous, not a negative errno, condition),
 *       == 0 -> the walk continues.
 * - A full walk returns 0.  If the underlying offset helper ever fails, its
 *   error is returned unchanged; for the accepted length and index range that
 *   cannot happen, and no callback runs after the first non-zero result.
 *
 * There are no device or register fields anywhere in this interface: it is
 * memory-only and suitable for host-side review and testing.
 */

#ifndef MZ_DW9784_PAYLOAD_VISIT_H
#define MZ_DW9784_PAYLOAD_VISIT_H

#include <linux/types.h>

/* Exact stock normal-payload image length; any other length is rejected. */
#define MZ_DW9784_PAYLOAD_VISIT_BYTES	20992u

/**
 * typedef mz_dw9784_payload_visit_fn - per-word callback
 * @context:   opaque caller pointer, passed through unchanged.
 * @ordinal:   zero-based 16-bit word index within the payload.
 * @value:     little-endian word value decoded from the image.
 * @secondary: stock segment selector for this word.
 *
 * Return 0 to continue, a negative errno-like value to stop and propagate it,
 * or a positive value to stop and turn into -EIO.
 */
typedef int (*mz_dw9784_payload_visit_fn)(void *context, size_t ordinal,
					  u16 value, bool secondary);

/**
 * mz_dw9784_payload_visit - walk the payload and report every word
 * @image:    read-only pointer to the complete payload image.
 * @length:   length of @image in bytes; must be exactly 20992.
 * @callback: per-word callback; must not be NULL.
 * @context:  opaque pointer forwarded to @callback on every call.
 *
 * Return:
 * * 0        - the whole payload was visited and every callback returned 0.
 * * -EINVAL  - @image or @callback is NULL, or @length is not 20992.
 * * < 0      - the negative value a callback returned, or an offset-helper
 *              error, propagated unchanged.
 * * -EIO     - a callback returned a positive value.
 *
 * The image is only read.  The callback is not invoked before all of
 * @image, @callback and @length have been validated.
 */
int mz_dw9784_payload_visit(const u8 *image, size_t length,
			    mz_dw9784_payload_visit_fn callback,
			    void *context);

#endif /* MZ_DW9784_PAYLOAD_VISIT_H */
