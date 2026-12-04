/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Minimal declaration set for the datarmnet QMAP/rmnet-core TX path.
 *
 * The datarmnet "core" tree is not part of the published datarmnet-ext drop.
 * Reconstructed from the ROM module and verified by byte-identical code
 * generation:
 *
 *  - ROM rmnet_perf_tether.ko, DATARMNET136e008d70:
 *        mov  w1, #0xff     ; RMNET_CH_CTL == 0xff
 *        mov  w2, wzr       ; from_at == false
 *        bl   rmnet_qmap_send
 *    -> three-argument call, channel id 0xff.
 *
 * Only declarations live here; no implementation is provided or faked.
 */
#ifndef _RMNET_QMAP_H_
#define _RMNET_QMAP_H_

#include <linux/types.h>
#include <linux/skbuff.h>

#define RMNET_CH_CTL 0xff

int rmnet_qmap_send(struct sk_buff *skb, u8 channel_id, bool from_at);

#endif /* _RMNET_QMAP_H_ */
