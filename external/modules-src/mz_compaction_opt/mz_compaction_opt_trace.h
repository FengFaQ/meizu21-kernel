/* SPDX-License-Identifier: GPL-2.0 */
/*
 * mz_compaction_opt_trace.h - private trace event header for mz_compaction_opt.
 *
 * Reconstructed from the ROM module's .BTF / .data / .init.data:
 *   - trace system name  : "compaction_opt"
 *   - trace event        : compaction_opt_fix_extrfrag
 *   - TP_PROTO/BTF       : (struct zone *zone, unsigned long nr_all,
 *                           unsigned long nr_high, unsigned long nr_all_trivial,
 *                           unsigned long nr_high_trivial, unsigned int order)
 *   - record layout      : idx(enum zone_type)@8, nr_all@16, nr_high@24,
 *                           nr_all_trivial@32, nr_high_trivial@40,
 *                           score@48, fix_score@56, order@64; size 72
 *   - TP_printk format   : .rodata.str1.1 +0x243 (verbatim)
 *   - TRACE_DEFINE_ENUM list and order: .init.data entries 0..19 (verbatim)
 */

#undef TRACE_SYSTEM
#define TRACE_SYSTEM compaction_opt

#undef TRACE_INCLUDE_FILE
#define TRACE_INCLUDE_FILE mz_compaction_opt_trace

#if !defined(_MZ_COMPACTION_OPT_TRACE_H) || defined(TRACE_HEADER_MULTI_READ)
#define _MZ_COMPACTION_OPT_TRACE_H

#include <linux/types.h>
#include <linux/tracepoint.h>
#include <linux/mmzone.h>
#include <linux/compaction.h>

/*
 * The ROM's .init.data contains exactly these 20 trace_eval_map entries in
 * this order (values verified: COMPACT_* 0..8, prio 0..2, zone_type 0..2,
 * lru_list 0..4).  They are the TRACE_DEFINE_ENUM() block of the vendor copy
 * of include/trace/events/compaction.h; this tree's copy no longer carries it.
 */
TRACE_DEFINE_ENUM(COMPACT_SKIPPED);
TRACE_DEFINE_ENUM(COMPACT_DEFERRED);
TRACE_DEFINE_ENUM(COMPACT_CONTINUE);
TRACE_DEFINE_ENUM(COMPACT_SUCCESS);
TRACE_DEFINE_ENUM(COMPACT_PARTIAL_SKIPPED);
TRACE_DEFINE_ENUM(COMPACT_COMPLETE);
TRACE_DEFINE_ENUM(COMPACT_NO_SUITABLE_PAGE);
TRACE_DEFINE_ENUM(COMPACT_NOT_SUITABLE_ZONE);
TRACE_DEFINE_ENUM(COMPACT_CONTENDED);
TRACE_DEFINE_ENUM(COMPACT_PRIO_SYNC_FULL);
TRACE_DEFINE_ENUM(COMPACT_PRIO_SYNC_LIGHT);
TRACE_DEFINE_ENUM(COMPACT_PRIO_ASYNC);
TRACE_DEFINE_ENUM(ZONE_DMA32);
TRACE_DEFINE_ENUM(ZONE_NORMAL);
TRACE_DEFINE_ENUM(ZONE_MOVABLE);
TRACE_DEFINE_ENUM(LRU_INACTIVE_ANON);
TRACE_DEFINE_ENUM(LRU_ACTIVE_ANON);
TRACE_DEFINE_ENUM(LRU_INACTIVE_FILE);
TRACE_DEFINE_ENUM(LRU_ACTIVE_FILE);
TRACE_DEFINE_ENUM(LRU_UNEVICTABLE);

TRACE_EVENT(compaction_opt_fix_extrfrag,

	TP_PROTO(struct zone *zone, unsigned long nr_all,
		 unsigned long nr_high, unsigned long nr_all_trivial,
		 unsigned long nr_high_trivial, unsigned int order),

	TP_ARGS(zone, nr_all, nr_high, nr_all_trivial, nr_high_trivial, order),

	TP_STRUCT__entry(
		__field(enum zone_type, idx)
		__field(unsigned long, nr_all)
		__field(unsigned long, nr_high)
		__field(unsigned long, nr_all_trivial)
		__field(unsigned long, nr_high_trivial)
		__field(unsigned long, score)
		__field(unsigned long, fix_score)
		__field(unsigned int, order)
	),

	TP_fast_assign(
		__entry->idx = zone_idx(zone);
		__entry->nr_all = nr_all;
		__entry->nr_high = nr_high;
		__entry->nr_all_trivial = nr_all_trivial;
		__entry->nr_high_trivial = nr_high_trivial;
		__entry->score = (nr_all - nr_high) * 100 / nr_all;
		__entry->fix_score = (nr_all - nr_all_trivial +
				      nr_high_trivial - nr_high) * 100 /
				     (nr_all - nr_all_trivial);
		__entry->order = order;
	),

	TP_printk("zone=%-8s nr_all=%ld nr_high=%ld nr_all_trivial=%ld nr_high_trivial=%ld order=%d score=%ld fix_score=%ld",
		__print_symbolic(__entry->idx,
			{ZONE_DMA32, "DMA32"},
			{ZONE_NORMAL, "Normal"},
			{ZONE_MOVABLE, "Movable"}),
		__entry->nr_all, __entry->nr_high, __entry->nr_all_trivial,
		__entry->nr_high_trivial, __entry->order, __entry->score,
		__entry->fix_score)
);

#endif /* _MZ_COMPACTION_OPT_TRACE_H */

/* This part must be outside protection */
#include <trace/define_trace.h>
