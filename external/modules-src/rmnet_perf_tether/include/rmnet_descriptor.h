/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Minimal declaration of the datarmnet RX fragment descriptor.
 *
 * The datarmnet "core" tree is not part of the published datarmnet-ext drop.
 * rmnet_perf_tether.c only ever handles this type behind a pointer (the
 * ingress hook prototype), so an incomplete type is sufficient and no layout
 * is asserted.  The ROM codegen never dereferences it:
 * DATARMNETe70d5ec61a receives it in x2 and only forwards/passes it on.
 *
 * Only type declarations live here; no implementation is provided or faked.
 */
#ifndef _RMNET_DESCRIPTOR_H_
#define _RMNET_DESCRIPTOR_H_

struct rmnet_frag_descriptor;

#endif /* _RMNET_DESCRIPTOR_H_ */
