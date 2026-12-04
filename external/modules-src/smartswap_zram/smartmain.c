// SPDX-License-Identifier: Dual BSD/GPL
/*
 * smartswap memory-cgroup / swapd / perf / reporting layer.
 * Reconstructed from smartswap_zram.ko (MZkernelLib/.../smartswap/smartmain.c).
 */
#define pr_fmt(fmt) "smartswap: " fmt

#include <linux/module.h>
#include <linux/slab.h>
#include <linux/vmalloc.h>
#include <linux/mm.h>
#include <linux/swap.h>
#include <linux/swapops.h>
#include <linux/memcontrol.h>
#include <linux/cgroup.h>
#include <linux/kthread.h>
#include <linux/freezer.h>
#include <linux/cpuhotplug.h>
#include <linux/cpumask.h>
#include <linux/cpuset.h>
#include <linux/eventfd.h>
#include <linux/file.h>
#include <linux/namei.h>
#include <linux/fs.h>
#include <linux/psi.h>
#include <linux/sched/clock.h>
#include <linux/sched/task.h>
#include <linux/sort.h>
#include <linux/delay.h>
#include <linux/ktime.h>
#include <linux/timekeeping.h>
#include <linux/seq_file.h>
#include <linux/vmstat.h>
#include <linux/mmzone.h>
#include <linux/nodemask.h>
#include <linux/memory.h>
#include <trace/hooks/mm.h>
#include <trace/hooks/vmscan.h>

#include "smartswap_zram.h"

static __maybe_unused struct mem_cgroup *(*g_mem_cgroup_from_id)(unsigned short id);
static int (*g_cgroup_add_legacy_cftypes)(struct cgroup_subsys *ss, struct cftype *cfts);
static unsigned long (*g_try_to_free_mem_cgroup_pages)(struct mem_cgroup *mcg,
						       unsigned long nr, gfp_t gfp,
						       unsigned int reclaim_options);

/* stat object and global config (ROM: .bss) */
struct smartswap_stat *smartswap_stat;
struct smartswap_cfg global_settings;
atomic_t swapd_enabled;
struct swapd_ctx swapd_ctx_g;
struct task_struct *snapshotd_task;
unsigned long zram_wm_ratio = 75;
unsigned long compress_ratio = 30;
unsigned long max_reclaim_size = 100;
unsigned long hs_swap_anon_refault_threshold = 22000;
unsigned long anon_refault_snapshot_min_interval = 200;
unsigned long empty_round_skip_interval = 20;
unsigned long max_skip_interval = 1000;
unsigned long empty_round_check_threshold = 10;
int swapd_pid = -1;
unsigned long swapd_shrink_window;
unsigned long swapd_shrink_limit_per_window;
unsigned long swapd_nap_jiffies;
unsigned long reclaim_exceed_sleep_ms;
unsigned long max_reclaimin_size;
struct notifier_block swapd_notifier_nb;
struct eventfd_ctx *swapd_press_efd[NR_CPUS];
struct kmem_cache *smartswap_cache;
char loop_device[64];
struct workqueue_struct *smartswap_proc_read_workqueue;
struct workqueue_struct *smartswap_proc_write_workqueue;
struct zram *swapd_zram;
int avail_buffers;
int min_avail_buffers = 80;
int high_avail_buffers = 600;
unsigned long long free_swap_threshold = 100000ULL;
unsigned long cpuload_threshold = 100;
atomic_t swapd_pause;
int smartswap_fault_out_first = 1;
int smartswap_shrink_af_ratio = 50;
int lat_loglevel;
unsigned long swapd_skip_interval;
unsigned long global_anon_refault_ratio;
bool last_round_is_empty;
unsigned long last_swapd_time;
unsigned long zram_crit_thres;
unsigned long last_anon_snapshot_time;
static int log_level = HYB_MAX;
static struct task_struct *snapshotd_run_task;
static unsigned long snapshotd_wait_flag;
static wait_queue_head_t snapshotd_wait;
static int __maybe_unused snapshotd_init_flag;
static int score_list_lock;
static LIST_HEAD(score_head);
static unsigned long __maybe_unused swapd_last_window_start;
static unsigned long __maybe_unused swapd_last_window_shrink;
static unsigned long swapd_online;
static unsigned long __maybe_unused perf_last_dump_lat_jiffies;
static struct eventfd_ctx *swapd_press_efd_ctx;
static int tune_scan_type_count;

static const char *scene_name[SCENE_MAX] = {
	"reclaim_in", "fault_out", "batch_out", "pre_out",
};
static const char *key_point_name[STAGE_MAX] = {
	"START", "INIT", "IOENTRY_ALLOC", "FIND_EXTENT", "IO_EXTENT",
	"SEGMENT_ALLOC", "BIO_ALLOC", "SUBMIT_BIO", "END_IO", "SCHED_WORK",
	"END_WORK", "CALL_BACK", "WAKE_UP", "ZRAM_LOCK", "DONE",
};
static const char *__maybe_unused cpuset_desc[5] = { "BG", "FG", "TOP", "UX", "OTHERS" };

int smartswap_loglevel(void)
{
	return log_level;
}

void smartswap_loglevel_set(int level)
{
	log_level = level;
}

void smartswap_stat_init(struct smartswap_stat *stat)
{
	int i, j;

	if (!stat)
		return;
	for (i = 0; i < SMART_LAT_SCENES; i++) {
		atomic64_set(&stat->lat[i].latency_tot, 0);
		atomic64_set(&stat->lat[i].latency_max, 0);
		atomic64_set(&stat->lat[i].timeout_cnt, 0);
		atomic64_set(&stat->io_fail_cnt[i], 0);
		atomic64_set(&stat->alloc_fail_cnt[i], 0);
	}
	for (i = 0; i < SMART_FAULT_LEVELS; i++) {
		atomic64_set(&stat->fault_stat[i].timeout_100ms_cnt, 0);
		atomic64_set(&stat->fault_stat[i].timeout_500ms_cnt, 0);
	}
	for (i = 0; i < SMART_FAULT_BUCKETS; i++) {
		atomic64_set(&stat->fault_lat_stat[i].total_cnt, 0);
		for (j = 0; j < SMART_LAT_BUCKETS; j++)
			atomic64_set(&stat->fault_lat_stat[i].hist[j], 0);
	}
	spin_lock_init(&stat->record.lock);
}

struct smartswap_stat *smartswap_get_stat_obj(void)
{
	return smartswap_stat;
}

/* ------------------------------------------------------------------ */
/* memcg cache                                                        */
/* ------------------------------------------------------------------ */
memcg_hybs_t *smartswap_cache_alloc(struct mem_cgroup *memcg, bool atomic)
{
	memcg_hybs_t *hybs;
	gfp_t gfp = atomic ? GFP_ATOMIC : GFP_KERNEL;

	if (!smartswap_cache)
		return NULL;
	hybs = kmem_cache_alloc(smartswap_cache, gfp | __GFP_ZERO);
	if (!hybs)
		return NULL;
	hybs->memcg = memcg;
	refcount_set(&hybs->usage, 1);
	atomic64_set(&hybs->ub_ufs2zram_ratio, 0);
	atomic_set(&hybs->ub_zram2ufs_ratio, 0);
	atomic_set(&hybs->ub_mem2zram_ratio, 0);
	atomic_set(&hybs->refault_threshold, 0);
	INIT_LIST_HEAD(&hybs->score_node);
	INIT_LIST_HEAD(&hybs->link_list);
	spin_lock_init(&hybs->zram_init_lock);
	mutex_init(&hybs->swap_lock);
	return hybs;
}

void __put_memcg_cache(memcg_hybs_t *hybs)
{
	if (!hybs)
		return;
	if (!refcount_dec_and_test(&hybs->usage))
		return;
	kmem_cache_free(smartswap_cache, hybs);
}

void memcg_app_score_update(struct mem_cgroup *target)
{
	memcg_hybs_t *hybs;
	unsigned long score = 0;

	if (!target)
		return;
	hybs = (memcg_hybs_t *)(unsigned long)target->android_oem_data1[0];
	if (!hybs)
		return;
	score = atomic64_read(&hybs->app_score);
	if (score > 100)
		score = 100;
	atomic64_set(&hybs->app_score, score);
}

static void smartswap_score_link(memcg_hybs_t *hybs, bool add)
{
	unsigned long flags;

	if (!hybs)
		return;
	spin_lock_irqsave((spinlock_t *)&score_list_lock, flags);
	if (add) {
		if (list_empty(&hybs->score_node))
			list_add_tail(&hybs->score_node, &score_head);
	} else {
		if (!list_empty(&hybs->score_node))
			list_del_init(&hybs->score_node);
	}
	spin_unlock_irqrestore((spinlock_t *)&score_list_lock, flags);
}

struct lruvec *memcg_lruvec(struct mem_cgroup *memcg)
{
	if (!memcg)
		return NULL;
	return &memcg->nodeinfo[0]->lruvec;
}

unsigned long memcg_anon_pages(struct mem_cgroup *memcg)
{
	if (!memcg)
		return 0;
	return page_counter_read(&memcg->memory);
}

struct mem_cgroup *get_next_memcg(struct mem_cgroup *prev)
{
	static int last_id;
	struct mem_cgroup *memcg;
	int id;

	if (!prev)
		last_id = 0;
	for (id = last_id + 1; id < 65536; id++) {
		memcg = mem_cgroup_from_id((unsigned short)id);
		if (memcg) {
			last_id = id;
			return memcg;
		}
	}
	last_id = 0;
	return NULL;
}

void get_next_memcg_break(struct mem_cgroup *memcg)
{
	(void)memcg;
}

/* ------------------------------------------------------------------ */
/* hooks                                                              */
/* ------------------------------------------------------------------ */
static void mem_cgroup_alloc_hook(void *data, struct mem_cgroup *memcg)
{
	memcg_hybs_t *hybs;

	if (!memcg || !smartswap_cache)
		return;
	hybs = smartswap_cache_alloc(memcg, true);
	if (!hybs)
		return;
	memcg->android_oem_data1[0] = (unsigned long)hybs;
}

/*
 * smartswap_memcg_init - attach a zram instance to an existing memcg cache.
 *
 * The stock module exposes this helper (0x2f4 bytes in the vendor .ko) and
 * uses it when a memcg is created after zram has already been initialised.
 * The reconstructed alloc hook creates the cache lazily; keep this entry
 * point so both call paths converge on the same state.
 */
void smartswap_memcg_init(struct zram *zram, struct mem_cgroup *memcg)
{
	memcg_hybs_t *hybs;

	if (!memcg || !smartswap_cache)
		return;

	hybs = (memcg_hybs_t *)(unsigned long)memcg->android_oem_data1[0];
	if (!hybs) {
		hybs = smartswap_cache_alloc(memcg, false);
		if (!hybs)
			return;
		memcg->android_oem_data1[0] = (unsigned long)hybs;
	}
	if (zram)
		hybs->zram = zram;
}

static void mem_cgroup_free_hook(void *data, struct mem_cgroup *memcg)
{
	memcg_hybs_t *hybs;

	if (!memcg)
		return;
	hybs = (memcg_hybs_t *)(unsigned long)memcg->android_oem_data1[0];
	if (!hybs)
		return;
	smartswap_score_link(hybs, false);
	__put_memcg_cache(hybs);
	memcg->android_oem_data1[0] = 0;
}

static void mem_cgroup_css_online_hook(void *data, struct cgroup_subsys_state *css,
				       struct mem_cgroup *memcg)
{
	memcg_hybs_t *hybs;

	if (!memcg)
		return;
	hybs = (memcg_hybs_t *)(unsigned long)memcg->android_oem_data1[0];
	if (!hybs)
		return;
	strscpy(hybs->name, memcg->css.cgroup->kn->name, sizeof(hybs->name));
}

static void mem_cgroup_css_offline_hook(void *data, struct cgroup_subsys_state *css,
					struct mem_cgroup *memcg)
{
	smartswap_memcg_deinit(memcg);
}

static void smartzram_tune_swappiness_hook(void *data, int *swappiness)
{
	if (swappiness && smartswap_core_enabled())
		*swappiness = 60;
}

static void tune_scan_type_hook(void *data, char *scan_type)
{
	tune_scan_type_count++;
	(void)data;
	(void)scan_type;
}

static void android_vh_eswap_show_mem(void *data, unsigned int filter,
				      nodemask_t *nodemask)
{
	unsigned long total = 0, used = 0;

	if (smartswap_stored_info(&total, &used))
		return;
	pr_info("eswapOrignalSize:%lu eswapSizeCur:%lu\n", total, used);
}

void alloc_pages_slowpath_hook(void *data, gfp_t gfp_flags,
				      unsigned int order, unsigned long delta)
{
	if (swapd_enabled.counter && order == 0)
		wake_all_swapd();
}

void rmqueue_hook(void *data, struct zone *preferred_zone,
			 struct zone *zone, unsigned int order, gfp_t gfp_flags,
			 unsigned int alloc_flags, int migratetype)
{
	(void)data; (void)preferred_zone; (void)zone; (void)order;
	(void)gfp_flags; (void)alloc_flags; (void)migratetype;
}

/* ------------------------------------------------------------------ */
/* getters used by cgroup files                                       */
/* ------------------------------------------------------------------ */
u64 get_zram_wm_ratio_value(void) { return zram_wm_ratio; }
u64 get_compress_ratio_value(void) { return compress_ratio; }
unsigned int get_avail_buffers_value(void) { return avail_buffers; }
unsigned int get_min_avail_buffers_value(void) { return min_avail_buffers; }
unsigned int get_high_avail_buffers_value(void) { return high_avail_buffers; }
u64 get_swapd_max_reclaim_size(void) { return max_reclaim_size; }
u64 get_free_swap_threshold_value(void) { return free_swap_threshold; }
unsigned long long get_hs_swap_anon_refault_threshold_value(void)
{
	return hs_swap_anon_refault_threshold;
}
unsigned long get_anon_refault_snapshot_min_interval_value(void)
{
	return anon_refault_snapshot_min_interval;
}
unsigned long long get_empty_round_skip_interval_value(void)
{
	return empty_round_skip_interval;
}
unsigned long long get_max_skip_interval_value(void) { return max_skip_interval; }
unsigned long long get_empty_round_check_threshold_value(void)
{
	return empty_round_check_threshold;
}
unsigned long long get_zram_critical_threshold_value(void) { return zram_crit_thres; }
u64 get_cpuload_threshold_value(void) { return cpuload_threshold; }

unsigned long long smartswap_read_zram_pagefault(void)
{
	struct zram *zram = swapd_zram;

	if (!zram)
		return 0;
	return atomic64_read(&zram->stats.num_writes);
}

unsigned long zram_used_pages(void)
{
	if (!swapd_zram)
		return 0;
	return atomic64_read(&swapd_zram->stats.pages_stored);
}

unsigned long get_nr_zram_total(void)
{
	unsigned long total;

	if (!swapd_zram)
		return 1;
	total = (swapd_zram->disksize >> PAGE_SHIFT) -
		(swapd_zram->increase_nr_pages >> 1);
	return total ? total : 1;
}

bool free_swap_is_low(void)
{
	struct sysinfo info;

	si_swapinfo(&info);
	return (unsigned long long)info.freeswap < free_swap_threshold;
}
EXPORT_SYMBOL(free_swap_is_low);

bool free_zram_is_ok(void)
{
	unsigned long total, used, inc;

	if (!swapd_zram)
		return true;
	inc = swapd_zram->increase_nr_pages >> 1;
	total = (swapd_zram->disksize >> PAGE_SHIFT) - inc;
	if (!total)
		total = 1;
	used = atomic64_read(&swapd_zram->stats.pages_stored);
	total -= total >> 6;
	return used < total && (used - inc) <= (total - inc);
}

bool zram_watermark_ok(void)
{
	unsigned long total, used, water;

	if (!swapd_zram)
		return true;
	total = swapd_zram->disksize >> PAGE_SHIFT;
	used = atomic64_read(&swapd_zram->stats.pages_stored);
	water = zram_crit_thres ? zram_crit_thres : total / 100 * zram_wm_ratio;
	return used < water;
}

bool zram_watermark_exceed(void)
{
	return !zram_watermark_ok();
}

bool smartswap_stored_wm_ok(void)
{
	unsigned long total = 0, used = 0;

	if (!smartswap_stat)
		return true;
	used = atomic64_read(&smartswap_stat->stored_pages);
	total = atomic64_read(&smartswap_stat->stored_wm_ratio);
	return total == 0 || used < total;
}

unsigned int system_cur_avail_buffers(void)
{
	struct sysinfo info;
	unsigned long avail;

	si_meminfo(&info);
	avail = global_zone_page_state(NR_FREE_PAGES) +
		global_node_page_state(NR_FILE_PAGES);
	avail_buffers = (int)(avail >> (20 - PAGE_SHIFT));
	return avail_buffers;
}

bool high_buffer_is_suitable(void)
{
	return system_cur_avail_buffers() >= high_avail_buffers;
}

bool get_memcg_anon_refault_status(struct mem_cgroup *memcg, pg_data_t *pgdat)
{
	memcg_hybs_t *hybs;

	if (!memcg)
		return false;
	hybs = (memcg_hybs_t *)(unsigned long)memcg->android_oem_data1[0];
	if (!hybs)
		return false;
	if (!hybs->refault_threshold.counter)
		return false;
	return READ_ONCE(hybs->reclaimed_pagefault) >
		(unsigned long long)atomic_read(&hybs->refault_threshold);
}

/* ------------------------------------------------------------------ */
/* reporting                                                          */
/* ------------------------------------------------------------------ */
unsigned long long smartswap_read_memcg_stats(struct mem_cgroup *mcg,
					      enum smartswap_memcg_member member)
{
	memcg_hybs_t *hybs;

	if (!mcg)
		return 0;
	hybs = (memcg_hybs_t *)(unsigned long)mcg->android_oem_data1[0];
	if (!hybs)
		return 0;
	switch (member) {
	case MCG_ZRAM_STORED_SZ:
		return atomic64_read(&hybs->zram_stored_size);
	case MCG_ZRAM_STORED_PG_SZ:
		return atomic64_read(&hybs->zram_page_size);
	case MCG_DISK_STORED_SZ:
		return atomic64_read(&hybs->smartswap_stored_size);
	case MCG_DISK_STORED_PG_SZ:
		return atomic64_read(&hybs->smartswap_stored_pages);
	case MCG_ANON_FAULT_CNT:
		return atomic64_read(&hybs->smartswap_allfaultcnt);
	case MCG_DISK_FAULT_CNT:
		return atomic64_read(&hybs->smartswap_faultcnt);
	case MCG_ESWAPOUT_CNT:
		return atomic64_read(&hybs->smartswap_outcnt);
	case MCG_ESWAPOUT_SZ:
		return atomic64_read(&hybs->smartswap_outextcnt);
	case MCG_ESWAPIN_CNT:
		return atomic64_read(&hybs->smartswap_incnt);
	case MCG_ESWAPIN_SZ:
		return atomic64_read(&hybs->smartswap_inextcnt);
	case MCG_DISK_SPACE:
		return atomic64_read(&hybs->smartswap_stored_size);
	case MCG_DISK_SPACE_PEAK:
		return atomic64_read(&hybs->smartswap_ext_notify_free);
	default:
		return 0;
	}
}

int smartswap_stored_info(unsigned long *total, unsigned long *used)
{
	if (!total || !used)
		return -EINVAL;
	if (!swapd_zram)
		return -EINVAL;
	*total = swapd_zram->disksize;
	*used = atomic64_read(&swapd_zram->stats.compr_data_size);
	return 0;
}

void smartswap_error_record(enum smartswap_stage_err point, u32 index, int ext_id,
			    unsigned char *task_comm)
{
	struct smartswap_record_err_info *rec;
	unsigned long flags;

	if (!smartswap_stat)
		return;
	rec = &smartswap_stat->record;
	spin_lock_irqsave(&rec->lock, flags);
	if (rec->num < SMART_ERR_RECORD_NUM) {
		struct smartswap_record_err *e = &rec->record[rec->num++];

		if (task_comm)
			memcpy(e->task_comm, task_comm, TASK_COMM_LEN);
		else
			memcpy(e->task_comm, current->comm, TASK_COMM_LEN);
		e->point = point;
		e->time = ktime_get();
		e->index = index;
		e->ext_id = ext_id;
	}
	spin_unlock_irqrestore(&rec->lock, flags);
}

/* ------------------------------------------------------------------ */
/* sysfs / cgroup handlers                                            */
/* ------------------------------------------------------------------ */
ssize_t smartswap_loglevel_show(struct device *dev, struct device_attribute *attr,
				char *buf)
{
	return scnprintf(buf, PAGE_SIZE, "Hybridswap log level: %d\n", log_level);
}

ssize_t smartswap_loglevel_store(struct device *dev, struct device_attribute *attr,
				 const char *buf, size_t len)
{
	unsigned long long val = 0;
	int ret;

	ret = kstrtoull(strim((char *)buf), 0, &val);
	if (ret || val >= HYB_MAX)
		return -EINVAL;
	log_level = (int)val;
	return len;
}

ssize_t smartswap_enable_show(struct device *dev, struct device_attribute *attr,
			      char *buf)
{
	return scnprintf(buf, PAGE_SIZE, "%s\n",
			 atomic_read(&global_settings.enable) ? "disable" : "enable");
}

int smartswap_set_enable_init(bool en);
int smartswap_schedule_init(void);
void smartswap_global_setting_deinit(void);

ssize_t smartswap_enable_store(struct device *dev, struct device_attribute *attr,
			       const char *buf, size_t len)
{
	bool en;

	if (kstrtobool(buf, &en))
		return -EINVAL;
	if (en)
		return smartswap_set_enable_init(true) ? -EINVAL : len;
	smartswap_set_enable(false);
	return len;
}

ssize_t smartswap_fault_out_first_show(struct device *dev,
				       struct device_attribute *attr, char *buf)
{
	return scnprintf(buf, PAGE_SIZE, "smartswap_fault_out_first %s\n",
			 smartswap_fault_out_first ? "yes" : "no");
}

ssize_t smartswap_fault_out_first_store(struct device *dev,
					struct device_attribute *attr,
					const char *buf, size_t len)
{
	bool en;

	if (kstrtobool(buf, &en))
		return -EINVAL;
	smartswap_fault_out_first = en;
	return len;
}

ssize_t smartswap_shrink_af_ratio_show(struct device *dev,
				       struct device_attribute *attr, char *buf)
{
	return scnprintf(buf, PAGE_SIZE, "shrink_af_ration anon:file %d\n",
			 smartswap_shrink_af_ratio);
}

ssize_t smartswap_shrink_af_ratio_store(struct device *dev,
					struct device_attribute *attr,
					const char *buf, size_t len)
{
	int val;

	if (kstrtoint(buf, 0, &val) || val < 0 || val > 100)
		return -EINVAL;
	smartswap_shrink_af_ratio = val;
	return len;
}

ssize_t smartswap_swapd_pause_show(struct device *dev,
				   struct device_attribute *attr, char *buf)
{
	return scnprintf(buf, PAGE_SIZE, "swapd_pause %d\n", atomic_read(&swapd_pause));
}

ssize_t smartswap_swapd_pause_store(struct device *dev,
				    struct device_attribute *attr,
				    const char *buf, size_t len)
{
	int val;

	if (kstrtoint(buf, 0, &val))
		return -EINVAL;
	atomic_set(&swapd_pause, val);
	return len;
}

ssize_t smartswap_core_enable_show(struct device *dev,
				   struct device_attribute *attr, char *buf)
{
	return scnprintf(buf, PAGE_SIZE, "smartswap %s reclaim_in %s swapd %s\n",
			 smartswap_core_enabled() ? "enable" : "disable",
			 smartswap_reclaim_in_enable() ? "enable" : "disable",
			 smartswap_swapd_enabled() ? "enable" : "disable");
}

ssize_t smartswap_core_enable_store(struct device *dev,
				    struct device_attribute *attr,
				    const char *buf, size_t len)
{
	bool en;
	int ret;

	if (kstrtobool(buf, &en))
		return -EINVAL;
	if (en) {
		ret = smartswap_core_enable();
		if (ret)
			return ret;
	} else {
		smartswap_core_disable();
	}
	return len;
}

ssize_t backing_dev_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	return scnprintf(buf, PAGE_SIZE, "%s\n", loop_device);
}

ssize_t backing_dev_store(struct device *dev, struct device_attribute *attr,
			  const char *buf, size_t len)
{
	char *p;
	int ret;

	p = strim((char *)buf);
	ret = smartswap_bind(global_settings.zram, p);
	if (ret)
		return ret;
	strscpy(loop_device, p, sizeof(loop_device));
	return len;
}

ssize_t smartswap_loop_device_show(struct device *dev,
				   struct device_attribute *attr, char *buf)
{
	return scnprintf(buf, PAGE_SIZE, "%s\n", loop_device);
}

ssize_t smartswap_loop_device_store(struct device *dev,
				    struct device_attribute *attr,
				    const char *buf, size_t len)
{
	return len;
}

ssize_t smartswap_dev_life_show(struct device *dev, struct device_attribute *attr,
				char *buf)
{
	return scnprintf(buf, PAGE_SIZE, "%d\n", atomic_read(&global_settings.dev_life));
}

ssize_t smartswap_dev_life_store(struct device *dev, struct device_attribute *attr,
				 const char *buf, size_t len)
{
	unsigned long val;

	if (kstrtoul(buf, 0, &val))
		return -EINVAL;
	smartswap_set_dev_life(val);
	return len;
}

ssize_t smartswap_quota_day_show(struct device *dev, struct device_attribute *attr,
				 char *buf)
{
	return scnprintf(buf, PAGE_SIZE, "%lu\n", smartswap_quota_day());
}

ssize_t smartswap_quota_day_store(struct device *dev, struct device_attribute *attr,
				  const char *buf, size_t len)
{
	unsigned long val;

	if (kstrtoul(buf, 0, &val))
		return -EINVAL;
	smartswap_set_quota_day(val);
	return len;
}

ssize_t smartswap_zram_increase_show(struct device *dev,
				     struct device_attribute *attr, char *buf)
{
	if (!global_settings.zram)
		return -EINVAL;
	return scnprintf(buf, PAGE_SIZE, "%lu\n",
			 global_settings.zram->increase_nr_pages);
}

ssize_t smartswap_zram_increase_store(struct device *dev,
				      struct device_attribute *attr,
				      const char *buf, size_t len)
{
	unsigned long val;

	if (kstrtoul(buf, 0, &val))
		return -EINVAL;
	if (global_settings.zram)
		global_settings.zram->increase_nr_pages = val;
	return len;
}

ssize_t smartswap_vmstat_show(struct device *dev, struct device_attribute *attr,
			      char *buf)
{
	unsigned long reclaim = 0, batch = 0, stored = 0;

	if (!smartswap_stat)
		return -EINVAL;
	reclaim = atomic64_read(&smartswap_stat->reclaimin_pages);
	batch = atomic64_read(&smartswap_stat->batchout_pages);
	stored = atomic64_read(&smartswap_stat->stored_pages);
	return scnprintf(buf, PAGE_SIZE, "reclain-batchout-stored:%lu %lu %lu\n",
			 reclaim, batch, stored);
}

ssize_t smartswap_report_show(struct device *dev, struct device_attribute *attr,
			      char *buf)
{
	unsigned long long fault = 0, out = 0, in = 0;

	if (!smartswap_stat)
		return -EINVAL;
	fault = atomic64_read(&smartswap_stat->fault_cnt);
	out = atomic64_read(&smartswap_stat->batchout_pages);
	in = atomic64_read(&smartswap_stat->reclaimin_pages);
	return scnprintf(buf, PAGE_SIZE, "all_fault: %lld\nout_times: %lld\nin_times: %lld\n",
			 fault, out, in);
}

ssize_t smartswap_stat_snap_show(struct device *dev,
				 struct device_attribute *attr, char *buf)
{
	struct smartswap_stat *s = smartswap_stat;
	int n = 0;

	if (!s)
		return -EINVAL;
	n += scnprintf(buf + n, PAGE_SIZE - n, "version: %d\n", 1);
	n += scnprintf(buf + n, PAGE_SIZE - n, "%8llu %8llu\n",
		       atomic64_read(&s->stored_pages), atomic64_read(&s->stored_size));
	n += scnprintf(buf + n, PAGE_SIZE - n, "reclaimin_pages:%lld\n",
		       atomic64_read(&s->reclaimin_pages));
	n += scnprintf(buf + n, PAGE_SIZE - n, "batchout_pages:%lld\n",
		       atomic64_read(&s->batchout_pages));
	n += scnprintf(buf + n, PAGE_SIZE - n, "fault_cnt:%lld\n",
		       atomic64_read(&s->fault_cnt));
	return n;
}

static int meminfo_show(struct smartswap_stat *s, char *buf, ssize_t size)
{
	return scnprintf(buf, size,
			 "zramCompressedSize:%llu\neswapCompressedSize:%llu\n"
			 "zramOrignalSize:%llu\neswapOrignalSize:%llu\n",
			 atomic64_read(&s->zram_stored_size),
			 atomic64_read(&s->stored_size),
			 atomic64_read(&s->zram_stored_pages) << PAGE_SHIFT,
			 atomic64_read(&s->stored_pages) << PAGE_SHIFT);
}

ssize_t smartswap_meminfo_show(struct device *dev, struct device_attribute *attr,
			       char *buf)
{
	if (!smartswap_stat)
		return -EINVAL;
	return meminfo_show(smartswap_stat, buf, PAGE_SIZE);
}

int smartswap_psi_show(struct seq_file *m, void *v)
{
	memcg_hybs_t *hybs = NULL;
	struct mem_cgroup *memcg = NULL;

	if (m->private)
		memcg = mem_cgroup_from_css((struct cgroup_subsys_state *)m->private);
	if (memcg)
		hybs = (memcg_hybs_t *)(unsigned long)memcg->android_oem_data1[0];
	if (hybs)
		seq_printf(m, "%s %llu %lu %lu %lu %llu\n", hybs->name,
			   atomic64_read(&hybs->smartswap_allfaultcnt),
			   atomic64_read(&hybs->smartswap_faultcnt),
			   atomic64_read(&hybs->smartswap_outcnt),
			   atomic64_read(&hybs->smartswap_incnt),
			   atomic64_read(&hybs->smartswap_stored_size));
	return 0;
}

int smartswap_lat_show(struct seq_file *m, void *v)
{
	int i;

	if (!smartswap_stat)
		return 0;
	for (i = 0; i < SMART_LAT_SCENES; i++)
		seq_printf(m, "%s_latency_tot: %lld\n%s_latency_max: %lld\n",
			   scene_name[i],
			   atomic64_read(&smartswap_stat->lat[i].latency_tot),
			   scene_name[i],
			   atomic64_read(&smartswap_stat->lat[i].latency_max));
	return 0;
}

int memcg_total_info_per_app_show(struct seq_file *m, void *v)
{
	struct mem_cgroup *memcg;
	int id;

	for (id = 1; id < 65536; id++) {
		memcg = mem_cgroup_from_id((unsigned short)id);
		if (!memcg)
			continue;
		seq_printf(m, "memcg %d\n", id);
	}
	return 0;
}

int memcg_swap_stat_show(struct seq_file *m, void *v)
{
	return 0;
}

int mem_cgroup_name_show(struct seq_file *m, void *v)
{
	struct mem_cgroup *memcg = mem_cgroup_from_css(seq_css(m));
	memcg_hybs_t *hybs;

	if (!memcg)
		return 0;
	hybs = (memcg_hybs_t *)(unsigned long)memcg->android_oem_data1[0];
	seq_printf(m, "%s\n", hybs ? hybs->name : memcg->css.cgroup->kn->name);
	return 0;
}

ssize_t mem_cgroup_name_write(struct kernfs_open_file *of, char *buf,
			      size_t nbytes, loff_t off)
{
	struct mem_cgroup *memcg = mem_cgroup_from_css(of_css(of));
	memcg_hybs_t *hybs;

	if (!memcg)
		return -EINVAL;
	hybs = (memcg_hybs_t *)(unsigned long)memcg->android_oem_data1[0];
	if (!hybs)
		return -EINVAL;
	strscpy(hybs->name, strim(buf), sizeof(hybs->name));
	return nbytes;
}

int memcg_id_show(struct seq_file *m, void *v)
{
	struct mem_cgroup *memcg = mem_cgroup_from_css(seq_css(m));

	seq_printf(m, "id is %d\n", memcg ? (int)memcg->id.id : 0);
	return 0;
}

int memcg_watermark_ok_show(struct seq_file *m, void *v)
{
	struct mem_cgroup *memcg = mem_cgroup_from_css(seq_css(m));
	memcg_hybs_t *hybs;

	if (!memcg)
		return 0;
	hybs = (memcg_hybs_t *)(unsigned long)memcg->android_oem_data1[0];
	if (hybs)
		seq_printf(m, "watermark_ok: %lu\n", hybs->zram_watermark);
	return 0;
}

int memcg_active_app_info_list_show(struct seq_file *m, void *v)
{
	return 0;
}

s64 mem_cgroup_app_score_read(struct cgroup_subsys_state *css, struct cftype *cft)
{
	struct mem_cgroup *memcg = mem_cgroup_from_css(css);
	memcg_hybs_t *hybs;

	hybs = memcg ? (memcg_hybs_t *)(unsigned long)memcg->android_oem_data1[0] : NULL;
	return hybs ? atomic64_read(&hybs->app_score) : 0;
}

int mem_cgroup_app_score_write(struct cgroup_subsys_state *css, struct cftype *cft,
			       s64 val)
{
	struct mem_cgroup *memcg = mem_cgroup_from_css(css);
	memcg_hybs_t *hybs;

	hybs = memcg ? (memcg_hybs_t *)(unsigned long)memcg->android_oem_data1[0] : NULL;
	if (!hybs)
		return -EINVAL;
	atomic64_set(&hybs->app_score, val);
	memcg_app_score_update(memcg);
	return 0;
}

s64 mem_cgroup_app_uid_read(struct cgroup_subsys_state *css, struct cftype *cft)
{
	struct mem_cgroup *memcg = mem_cgroup_from_css(css);
	memcg_hybs_t *hybs;

	hybs = memcg ? (memcg_hybs_t *)(unsigned long)memcg->android_oem_data1[0] : NULL;
	return hybs ? atomic64_read(&hybs->app_uid) : 0;
}

int mem_cgroup_app_uid_write(struct cgroup_subsys_state *css, struct cftype *cft,
			     s64 val)
{
	struct mem_cgroup *memcg = mem_cgroup_from_css(css);
	memcg_hybs_t *hybs;

	hybs = memcg ? (memcg_hybs_t *)(unsigned long)memcg->android_oem_data1[0] : NULL;
	if (!hybs)
		return -EINVAL;
	atomic64_set(&hybs->app_uid, val);
	return 0;
}

s64 mem_cgroup_ub_ufs2zram_ratio_read(struct cgroup_subsys_state *css,
				      struct cftype *cft)
{
	struct mem_cgroup *memcg = mem_cgroup_from_css(css);
	memcg_hybs_t *hybs;

	hybs = memcg ? (memcg_hybs_t *)(unsigned long)memcg->android_oem_data1[0] : NULL;
	return hybs ? atomic64_read(&hybs->ub_ufs2zram_ratio) : 0;
}

int mem_cgroup_ub_ufs2zram_ratio_write(struct cgroup_subsys_state *css,
				       struct cftype *cft, s64 val)
{
	struct mem_cgroup *memcg = mem_cgroup_from_css(css);
	memcg_hybs_t *hybs;

	hybs = memcg ? (memcg_hybs_t *)(unsigned long)memcg->android_oem_data1[0] : NULL;
	if (!hybs)
		return -EINVAL;
	atomic64_set(&hybs->ub_ufs2zram_ratio, val);
	return 0;
}

int mem_cgroup_force_swapin_write(struct cgroup_subsys_state *css,
				  struct cftype *cft, s64 val)
{
	struct mem_cgroup *memcg = mem_cgroup_from_css(css);
	memcg_hybs_t *hybs;

	hybs = memcg ? (memcg_hybs_t *)(unsigned long)memcg->android_oem_data1[0] : NULL;
	if (!hybs)
		return -EINVAL;
	hybs->in_swapin = !!val;
	return 0;
}

int mem_cgroup_force_swapout_write(struct cgroup_subsys_state *css,
				   struct cftype *cft, s64 val)
{
	struct mem_cgroup *memcg = mem_cgroup_from_css(css);
	memcg_hybs_t *hybs;

	hybs = memcg ? (memcg_hybs_t *)(unsigned long)memcg->android_oem_data1[0] : NULL;
	if (!hybs)
		return -EINVAL;
	hybs->force_swapout = !!val;
	if (val)
		smartswap_force_reclaim(memcg);
	return 0;
}

s64 mem_cgroup_zram_wm_ratio_read(struct cgroup_subsys_state *css,
				  struct cftype *cft)
{
	return zram_wm_ratio;
}

int mem_cgroup_zram_wm_ratio_write(struct cgroup_subsys_state *css,
				   struct cftype *cft, s64 val)
{
	if (val < 0 || val > 100)
		return -EINVAL;
	zram_wm_ratio = val;
	return 0;
}

s64 mem_cgroup_compress_ratio_read(struct cgroup_subsys_state *css,
				   struct cftype *cft)
{
	return compress_ratio;
}

int mem_cgroup_compress_ratio_write(struct cgroup_subsys_state *css,
				    struct cftype *cft, s64 val)
{
	if (val < 0 || val > 100)
		return -EINVAL;
	compress_ratio = val;
	return 0;
}

int mem_cgroup_lat_loglevel_write(struct cgroup_subsys_state *css,
				  struct cftype *cft, s64 val)
{
	lat_loglevel = val;
	return 0;
}

s64 mem_cgroup_stored_wm_ratio_read(struct cgroup_subsys_state *css,
				    struct cftype *cft)
{
	return atomic64_read(&smartswap_stat->stored_wm_ratio);
}

int mem_cgroup_stored_wm_ratio_write(struct cgroup_subsys_state *css,
				     struct cftype *cft, s64 val)
{
	atomic64_set(&smartswap_stat->stored_wm_ratio, val);
	return 0;
}

ssize_t mem_cgroup_force_shrink_anon(struct kernfs_open_file *of, char *buf,
				     size_t nbytes, loff_t off)
{
	struct mem_cgroup *memcg = mem_cgroup_from_css(of_css(of));
	unsigned long nr = 0;

	if (kstrtoul(strim(buf), 0, &nr))
		return -EINVAL;
	if (memcg && nr)
		g_try_to_free_mem_cgroup_pages(memcg, nr, GFP_KERNEL | __GFP_NORETRY,
					       MEMCG_RECLAIM_MAY_SWAP);
	return nbytes;
}

int smart_cgroup_add_legacy_cftypes(void)
{
	g_cgroup_add_legacy_cftypes = cgroup_add_legacy_cftypes;
	g_try_to_free_mem_cgroup_pages = try_to_free_mem_cgroup_pages;
	return 0;
}

/* ------------------------------------------------------------------ */
/* cgroup files                                                       */
/* ------------------------------------------------------------------ */
static struct cftype mem_cgroup_smartswap_legacy_files[] = {
	{ .name = "force_shrink_anon", .write = mem_cgroup_force_shrink_anon, },
	{ .name = "total_info_per_app", .flags = CFTYPE_ONLY_ON_ROOT,
	  .seq_show = memcg_total_info_per_app_show, },
	{ .name = "swap_stat", .seq_show = memcg_swap_stat_show, },
	{ .name = "name", .seq_show = mem_cgroup_name_show,
	  .write = mem_cgroup_name_write, },
	{ .name = "id", .seq_show = memcg_id_show, },
	{ .name = "watermark_ok", .seq_show = memcg_watermark_ok_show, },
	{ .name = "app_score", .read_s64 = mem_cgroup_app_score_read,
	  .write_s64 = mem_cgroup_app_score_write, },
	{ .name = "app_uid", .read_s64 = mem_cgroup_app_uid_read,
	  .write_s64 = mem_cgroup_app_uid_write, },
	{ .name = "ub_ufs2zram_ratio", .read_s64 = mem_cgroup_ub_ufs2zram_ratio_read,
	  .write_s64 = mem_cgroup_ub_ufs2zram_ratio_write, },
	{ .name = "force_swapin", .write_s64 = mem_cgroup_force_swapin_write, },
	{ .name = "force_swapout", .write_s64 = mem_cgroup_force_swapout_write, },
	{ .name = "psi", .flags = CFTYPE_ONLY_ON_ROOT, .seq_show = smartswap_psi_show, },
	{ .name = "lat_loglevel", .flags = CFTYPE_ONLY_ON_ROOT,
	  .write_s64 = mem_cgroup_lat_loglevel_write, },
	{ .name = "lat", .flags = CFTYPE_ONLY_ON_ROOT, .seq_show = smartswap_lat_show, },
	{ .name = "stored_wm_ratio", .flags = CFTYPE_ONLY_ON_ROOT,
	  .read_s64 = mem_cgroup_stored_wm_ratio_read,
	  .write_s64 = mem_cgroup_stored_wm_ratio_write, },
	{ },
};

static int swapd_memcgs_param_show(struct seq_file *m, void *v)
{
	seq_printf(m, "level %d min score: %u\nlevel %d max score: %u\n",
		   0, 0, 0, 100);
	return 0;
}

static ssize_t swapd_memcgs_param_write(struct kernfs_open_file *of, char *buf,
					size_t nbytes, loff_t off)
{
	return nbytes;
}

static int swapd_single_memcg_param_show(struct seq_file *m, void *v)
{
	return 0;
}

static ssize_t swapd_single_memcg_param_write(struct kernfs_open_file *of,
					      char *buf, size_t nbytes, loff_t off)
{
	return nbytes;
}

static int swapd_shrink_parameter_show(struct seq_file *m, void *v)
{
	seq_printf(m, "%-32s %lu(jiffies) %u(msec)\n", "swapd_shrink_window",
		   swapd_shrink_window, swapd_skip_interval);
	return 0;
}

static ssize_t swapd_shrink_parameter_write(struct kernfs_open_file *of, char *buf,
					    size_t nbytes, loff_t off)
{
	unsigned long a, b;

	if (sscanf(strim(buf), "%lu %lu", &a, &b) != 2)
		return -EINVAL;
	swapd_shrink_window = a;
	swapd_skip_interval = b;
	return nbytes;
}

static ssize_t swapd_pressure_event_control(struct kernfs_open_file *of, char *buf,
					    size_t nbytes, loff_t off)
{
	return nbytes;
}

static s64 swapd_pid_read(struct cgroup_subsys_state *css, struct cftype *cft)
{
	return swapd_pid;
}

static int avail_buffers_params_show(struct seq_file *m, void *v)
{
	seq_printf(m, "avail_buffers: %u\nmin_avail_buffers: %u\nhigh_avail_buffers: %u\n",
		   avail_buffers, min_avail_buffers, high_avail_buffers);
	return 0;
}

static ssize_t avail_buffers_params_write(struct kernfs_open_file *of, char *buf,
					  size_t nbytes, loff_t off)
{
	unsigned int a, b, c;

	if (sscanf(strim(buf), "%u %u %u", &a, &b, &c) != 3)
		return -EINVAL;
	min_avail_buffers = a;
	high_avail_buffers = b;
	avail_buffers = c;
	return nbytes;
}

static int swapd_max_reclaim_size_show(struct seq_file *m, void *v)
{
	seq_printf(m, "swapd_max_reclaim_size: %u\n", (unsigned int)max_reclaim_size);
	return 0;
}

static ssize_t swapd_max_reclaim_size_write(struct kernfs_open_file *of, char *buf,
					    size_t nbytes, loff_t off)
{
	unsigned int val;

	if (sscanf(strim(buf), "%u", &val) != 1)
		return -EINVAL;
	max_reclaim_size = val;
	return nbytes;
}

#define DEFINE_S64_FILE(name, var, type, fmt)				\
static int name##_read(struct cgroup_subsys_state *css, struct cftype *cft) \
{ return (type)(var); }						\
static int name##_write(struct cgroup_subsys_state *css, struct cftype *cft, s64 val) \
{ var = (type)val; return 0; }

static s64 hs_swap_anon_refault_threshold_read(struct cgroup_subsys_state *css,
					       struct cftype *cft)
{
	return hs_swap_anon_refault_threshold;
}
static int hs_swap_anon_refault_threshold_write(struct cgroup_subsys_state *css,
						struct cftype *cft, s64 val)
{
	hs_swap_anon_refault_threshold = val;
	return 0;
}
static s64 empty_round_skip_interval_read(struct cgroup_subsys_state *css,
					  struct cftype *cft)
{
	return empty_round_skip_interval;
}
static int empty_round_skip_interval_write(struct cgroup_subsys_state *css,
					   struct cftype *cft, s64 val)
{
	empty_round_skip_interval = val;
	return 0;
}
static s64 max_skip_interval_read(struct cgroup_subsys_state *css, struct cftype *cft)
{
	return max_skip_interval;
}
static int max_skip_interval_write(struct cgroup_subsys_state *css,
				   struct cftype *cft, s64 val)
{
	max_skip_interval = val;
	return 0;
}
static s64 empty_round_check_threshold_read(struct cgroup_subsys_state *css,
					    struct cftype *cft)
{
	return empty_round_check_threshold;
}
static int empty_round_check_threshold_write(struct cgroup_subsys_state *css,
					     struct cftype *cft, s64 val)
{
	empty_round_check_threshold = val;
	return 0;
}
static s64 anon_refault_snapshot_min_interval_read(struct cgroup_subsys_state *css,
						   struct cftype *cft)
{
	return anon_refault_snapshot_min_interval;
}
static int anon_refault_snapshot_min_interval_write(struct cgroup_subsys_state *css,
						    struct cftype *cft, s64 val)
{
	anon_refault_snapshot_min_interval = val;
	return 0;
}
static s64 zram_critical_thres_read(struct cgroup_subsys_state *css, struct cftype *cft)
{
	return zram_crit_thres;
}
static int zram_critical_thres_write(struct cgroup_subsys_state *css,
				     struct cftype *cft, s64 val)
{
	zram_crit_thres = val;
	return 0;
}
static s64 cpuload_threshold_read(struct cgroup_subsys_state *css, struct cftype *cft)
{
	return cpuload_threshold;
}
static int cpuload_threshold_write(struct cgroup_subsys_state *css,
				   struct cftype *cft, s64 val)
{
	cpuload_threshold = val;
	return 0;
}
static s64 reclaim_exceed_sleep_ms_read(struct cgroup_subsys_state *css,
					struct cftype *cft)
{
	return reclaim_exceed_sleep_ms;
}
static int reclaim_exceed_sleep_ms_write(struct cgroup_subsys_state *css,
					 struct cftype *cft, s64 val)
{
	reclaim_exceed_sleep_ms = val;
	return 0;
}
static int swapd_bind_read(struct seq_file *m, void *v)
{
	seq_printf(m, "%*pbl\n", cpumask_pr_args(&swapd_ctx_g.tasks[0].swapd_bind_cpumask));
	return 0;
}
static ssize_t swapd_bind_write(struct kernfs_open_file *of, char *buf,
				size_t nbytes, loff_t off)
{
	char *p = strim(buf);

	if (!strcmp(p, "all") || !strcmp(p, "0-3"))
		sprintf(p, "0-3");
	cpulist_parse(p, &swapd_ctx_g.tasks[0].swapd_bind_cpumask);
	return nbytes;
}
static u64 max_reclaimin_size_mb_read(struct cgroup_subsys_state *css,
				      struct cftype *cft)
{
	return max_reclaimin_size;
}
static int max_reclaimin_size_mb_write(struct cgroup_subsys_state *css,
				       struct cftype *cft, u64 val)
{
	max_reclaimin_size = val;
	return 0;
}
static int swapd_nap_jiffies_show(struct seq_file *m, void *v)
{
	seq_printf(m, "%-32s %lu\n", "swapd_nap_jiffies", swapd_nap_jiffies);
	return 0;
}
static ssize_t swapd_nap_jiffies_write(struct kernfs_open_file *of, char *buf,
				       size_t nbytes, loff_t off)
{
	unsigned long val;

	if (kstrtoul(strim(buf), 0, &val))
		return -EINVAL;
	swapd_nap_jiffies = val;
	return nbytes;
}

static struct cftype mem_cgroup_swapd_legacy_files[] = {
	{ .name = "active_app_info_list", .flags = CFTYPE_ONLY_ON_ROOT,
	  .seq_show = memcg_active_app_info_list_show, },
	{ .name = "zram_wm_ratio", .flags = CFTYPE_ONLY_ON_ROOT,
	  .read_s64 = mem_cgroup_zram_wm_ratio_read,
	  .write_s64 = mem_cgroup_zram_wm_ratio_write, },
	{ .name = "compress_ratio", .flags = CFTYPE_ONLY_ON_ROOT,
	  .read_s64 = mem_cgroup_compress_ratio_read,
	  .write_s64 = mem_cgroup_compress_ratio_write, },
	{ .name = "swapd_pressure", .flags = CFTYPE_ONLY_ON_ROOT,
	  .write = swapd_pressure_event_control, },
	{ .name = "swapd_pid", .flags = CFTYPE_ONLY_ON_ROOT,
	  .read_s64 = swapd_pid_read, },
	{ .name = "avail_buffers", .flags = CFTYPE_ONLY_ON_ROOT,
	  .seq_show = avail_buffers_params_show,
	  .write = avail_buffers_params_write, },
	{ .name = "swapd_max_reclaim_size", .flags = CFTYPE_ONLY_ON_ROOT,
	  .seq_show = swapd_max_reclaim_size_show,
	  .write = swapd_max_reclaim_size_write, },
	{ .name = "area_anon_refault_threshold", .flags = CFTYPE_ONLY_ON_ROOT,
	  .read_s64 = hs_swap_anon_refault_threshold_read,
	  .write_s64 = hs_swap_anon_refault_threshold_write, },
	{ .name = "empty_round_skip_interval", .flags = CFTYPE_ONLY_ON_ROOT,
	  .read_s64 = empty_round_skip_interval_read,
	  .write_s64 = empty_round_skip_interval_write, },
	{ .name = "max_skip_interval", .flags = CFTYPE_ONLY_ON_ROOT,
	  .read_s64 = max_skip_interval_read,
	  .write_s64 = max_skip_interval_write, },
	{ .name = "empty_round_check_threshold", .flags = CFTYPE_ONLY_ON_ROOT,
	  .read_s64 = empty_round_check_threshold_read,
	  .write_s64 = empty_round_check_threshold_write, },
	{ .name = "anon_refault_snapshot_min_interval", .flags = CFTYPE_ONLY_ON_ROOT,
	  .read_s64 = anon_refault_snapshot_min_interval_read,
	  .write_s64 = anon_refault_snapshot_min_interval_write, },
	{ .name = "swapd_memcgs_param", .flags = CFTYPE_ONLY_ON_ROOT,
	  .seq_show = swapd_memcgs_param_show,
	  .write = swapd_memcgs_param_write, },
	{ .name = "swapd_single_memcg_param",
	  .seq_show = swapd_single_memcg_param_show,
	  .write = swapd_single_memcg_param_write, },
	{ .name = "zram_critical_threshold", .flags = CFTYPE_ONLY_ON_ROOT,
	  .read_s64 = zram_critical_thres_read,
	  .write_s64 = zram_critical_thres_write, },
	{ .name = "cpuload_threshold", .flags = CFTYPE_ONLY_ON_ROOT,
	  .read_s64 = cpuload_threshold_read,
	  .write_s64 = cpuload_threshold_write, },
	{ .name = "reclaim_exceed_sleep_ms", .flags = CFTYPE_ONLY_ON_ROOT,
	  .read_s64 = reclaim_exceed_sleep_ms_read,
	  .write_s64 = reclaim_exceed_sleep_ms_write, },
	{ .name = "swapd_bind", .flags = CFTYPE_ONLY_ON_ROOT,
	  .seq_show = swapd_bind_read, .write = swapd_bind_write, },
	{ .name = "max_reclaimin_size_mb", .flags = CFTYPE_ONLY_ON_ROOT,
	  .read_u64 = max_reclaimin_size_mb_read,
	  .write_u64 = max_reclaimin_size_mb_write, },
	{ .name = "swapd_shrink_parameter", .flags = CFTYPE_ONLY_ON_ROOT,
	  .seq_show = swapd_shrink_parameter_show,
	  .write = swapd_shrink_parameter_write, },
	{ .name = "swapd_nap_jiffies", .flags = CFTYPE_ONLY_ON_ROOT,
	  .seq_show = swapd_nap_jiffies_show,
	  .write = swapd_nap_jiffies_write, },
	{ },
};

/* ------------------------------------------------------------------ */
/* swapd                                                              */
/* ------------------------------------------------------------------ */
void swapd_pressure_report(enum swapd_pressure_level level)
{
	if (!swapd_press_efd_ctx)
		return;
	if (level == LEVEL_MEDIUM)
		eventfd_signal(swapd_press_efd_ctx, 1);
	else if (level == LEVEL_CRITICAL)
		eventfd_signal(swapd_press_efd_ctx, 2);
}

void update_swapd_memcg_param(struct mem_cgroup *memcg)
{
	memcg_hybs_t *hybs;

	if (!memcg)
		return;
	hybs = (memcg_hybs_t *)(unsigned long)memcg->android_oem_data1[0];
	if (!hybs)
		return;
	atomic_set(&hybs->refault_threshold, (int)hs_swap_anon_refault_threshold);
}

pg_data_t *first_online_pgdat(void)
{
	return NODE_DATA(first_online_node);
}

pg_data_t *next_online_pgdat(pg_data_t *pgdat)
{
	int nid = next_online_node(pgdat->node_id);

	return nid == MAX_NUMNODES ? NULL : NODE_DATA(nid);
}

struct zone *next_zone(struct zone *zone)
{
	pg_data_t *pgdat = zone->zone_pgdat;

	if (zone < pgdat->node_zones + MAX_NR_ZONES - 1)
		zone++;
	else if ((pgdat = next_online_pgdat(pgdat)))
		zone = pgdat->node_zones;
	else
		zone = NULL;
	return zone;
}

void wake_all_swapd(void)
{
	int i;

	for (i = 0; i < nr_cpu_ids; i++) {
		if (swapd_press_efd[i])
			eventfd_signal(swapd_press_efd[i], 1);
	}
	if (swapd_press_efd_ctx)
		eventfd_signal(swapd_press_efd_ctx, 1);
}

void wakeup_snapshotd(void)
{
	if (!snapshotd_run_task)
		return;
	set_bit(0, &snapshotd_wait_flag);
	wake_up_process(snapshotd_run_task);
}

int swapd_update_cpumask(struct task_struct *task, char *buf, struct pglist_data *pgdat)
{
	if (!task)
		return -EINVAL;
	if (sscanf(buf, "%*[^0-9]0-3"))
		return -EINVAL;
	return set_cpus_allowed_ptr(task, cpu_possible_mask);
}

static int swapd_thread(void *data)
{
	int nid = (long)data;
	struct smartswapd_task *t = &swapd_ctx_g.tasks[nid];

	set_freezable();
	set_user_nice(current, 0);
	swapd_update_cpumask(current, "0-3", NODE_DATA(nid));
	while (!kthread_should_stop()) {
		wait_event_freezable_timeout(t->swapd_wait,
					     atomic_read(&t->swapd_wait_flag) ||
					     kthread_should_stop(),
					     msecs_to_jiffies(swapd_nap_jiffies ?: 1000));
		atomic_set(&t->swapd_wait_flag, 0);
		if (kthread_should_stop())
			break;
		if (!smartswap_swapd_enabled() || atomic_read(&swapd_pause))
			continue;
		swapd_ctx_g.tasks[nid].swapd_bind_cpumask.bits[0] = 0;
		smartswap_reclaim_in(max_reclaim_size << 20);
	}
	return 0;
}

int swapd_run(int nid)
{
	struct task_struct *task;
	struct smartswapd_task *t;

	if (nid >= nr_cpu_ids)
		return -EINVAL;
	t = &swapd_ctx_g.tasks[nid];
	if (t->swapd)
		return 0;
	init_waitqueue_head(&t->swapd_wait);
	atomic_set(&t->swapd_wait_flag, 0);
	task = kthread_create_on_node(swapd_thread, (void *)(long)nid, nid,
				      "swapd/%d", nid);
	if (IS_ERR(task))
		return PTR_ERR(task);
	t->swapd = task;
	wake_up_process(task);
	return 0;
}

void swapd_stop(int nid)
{
	if (nid >= nr_cpu_ids)
		return;
	if (swapd_ctx_g.tasks[nid].swapd)
		kthread_stop(swapd_ctx_g.tasks[nid].swapd);
	swapd_ctx_g.tasks[nid].swapd = NULL;
}

void swapd_pre_init(void)
{
	int nid;

	for (nid = 0; nid < nr_cpu_ids; nid++)
		init_waitqueue_head(&swapd_ctx_g.tasks[nid].swapd_wait);
	init_waitqueue_head(&snapshotd_wait);
}

void swapd_pre_deinit(void) { }

static int snapshotd(void *data)
{
	set_freezable();
	while (!kthread_should_stop()) {
		wait_event_freezable_timeout(snapshotd_wait, kthread_should_stop(),
					     msecs_to_jiffies(anon_refault_snapshot_min_interval * 100));
		if (kthread_should_stop())
			break;
		last_anon_snapshot_time = jiffies;
	}
	return 0;
}

int swapd_init(struct zram *zram)
{
	int ret;

	swapd_zram = zram;
	atomic_set(&swapd_enabled, 1);
	ret = swapd_run(0);
	if (ret)
		return ret;
	if (!snapshotd_run_task)
		snapshotd_run_task = kthread_run(snapshotd, NULL, "snapshotd");
	if (IS_ERR(snapshotd_run_task))
		snapshotd_run_task = NULL;
	swapd_online = 1;
	return 0;
}

void swapd_exit(void)
{
	if (snapshotd_run_task) {
		kthread_stop(snapshotd_run_task);
		snapshotd_run_task = NULL;
	}
	swapd_stop(0);
	atomic_set(&swapd_enabled, 0);
	swapd_online = 0;
	swapd_zram = NULL;
}

bool smartswap_swapd_enabled(void)
{
	return atomic_read(&swapd_enabled) != 0;
}

static int __maybe_unused swapd_cpu_online(unsigned int cpu)
{
	if (swapd_zram && cpu < nr_cpu_ids)
		swapd_run(cpu);
	return 0;
}

static int __maybe_unused mem_hotplug_swapd_notifier(struct notifier_block *nb,
				      unsigned long action, void *data)
{
	if (action == MEM_ONLINE)
		wake_all_swapd();
	return NOTIFY_OK;
}

/* ------------------------------------------------------------------ */
/* perf / systrace                                                    */
/* ------------------------------------------------------------------ */
static void tracing_mark_write(const char *buf)
{
	trace_printk("%s", buf);
}

void begin_systrace(char *tag)
{
	char buf[64];

	snprintf(buf, sizeof(buf), "B|%d|%s\n", current->tgid, tag);
	tracing_mark_write(buf);
}

void end_systrace(void)
{
	tracing_mark_write("E|0\n");
}

void long_val_systrace(char *value_name, unsigned long value)
{
	char buf[128];

	snprintf(buf, sizeof(buf), "%s %lu\n", value_name, value);
	tracing_mark_write(buf);
}

void long_val_systrace_pid(char *value_name, unsigned long value, pid_t pid)
{
	char buf[128];

	snprintf(buf, sizeof(buf), "%s %lu %d\n", value_name, value, pid);
	tracing_mark_write(buf);
}

void perf_begin(struct smartswap_record_stage *record, ktime_t start,
		unsigned long long start_ravg_sum, enum smartswap_scene scene,
		unsigned int seq)
{
	if (!record)
		return;
	record->scene = scene;
	record->seq = seq;
	record->task = current;
	memcpy(record->task_comm, current->comm, TASK_COMM_LEN);
	record->page_cnt = 0;
	record->segment_cnt = 0;
	memset(record->key_point, 0, sizeof(record->key_point));
	record->key_point[STAGE_START].first_time = start;
	record->key_point[STAGE_START].last_time = start;
	record->key_point[STAGE_START].last_ravg_sum = start_ravg_sum;
}

void perf_end(struct smartswap_record_stage *record)
{
	if (!record)
		return;
	record->key_point[STAGE_DONE].last_time = ktime_get();
}

void perf_routine_begin(struct smartswap_record_stage *record,
			enum smartswap_stage type, ktime_t curr_time,
			unsigned long long current_ravg_sum)
{
	struct smartswap_stage_info *info;

	if (!record || type >= STAGE_MAX)
		return;
	info = &record->key_point[type];
	spin_lock(&info->time_lock);
	info->record_cnt++;
	if (!info->first_time)
		info->first_time = curr_time;
	info->last_time = curr_time;
	info->last_ravg_sum = current_ravg_sum;
	spin_unlock(&info->time_lock);
}

void perf_routine_end(struct smartswap_record_stage *record,
		      enum smartswap_stage type, ktime_t curr_time,
		      unsigned long long current_ravg_sum)
{
	struct smartswap_stage_info *info;
	s64 delta;

	if (!record || type >= STAGE_MAX)
		return;
	info = &record->key_point[type];
	delta = ktime_to_us(ktime_sub(curr_time, info->last_time));
	spin_lock(&info->time_lock);
	info->end_cnt++;
	info->proc_total_time += delta;
	if (delta > info->proc_max_time)
		info->proc_max_time = delta;
	info->proc_ravg_sum += current_ravg_sum;
	spin_unlock(&info->time_lock);
}

void perf_async_set(struct smartswap_record_stage *record,
		    enum smartswap_stage type, ktime_t start,
		    unsigned long long start_ravg_sum)
{
	perf_routine_begin(record, type, start, start_ravg_sum);
}

void smartswap_perf_lat_point(struct smartswap_record_stage *record,
			      enum smartswap_stage type)
{
	perf_routine_begin(record, type, ktime_get(), 0);
}

void perf_latency_begin(struct smartswap_record_stage *record,
			enum smartswap_stage type)
{
	perf_routine_begin(record, type, ktime_get(), 0);
}

void perf_latency_end(struct smartswap_record_stage *record,
		      enum smartswap_stage type)
{
	perf_routine_end(record, type, ktime_get(), 0);
}

void perf_stat_io(struct smartswap_record_stage *record, int page_cnt, int segment_cnt)
{
	if (!record)
		return;
	record->page_cnt += page_cnt;
	record->segment_cnt += segment_cnt;
}

void perf_dump_latency(struct smartswap_record_stage *record, ktime_t now,
		       bool all_point, bool timeout)
{
	int i;

	if (!record)
		return;
	for (i = 0; i < STAGE_MAX; i++) {
		struct smartswap_stage_info *info = &record->key_point[i];

		if (all_point || info->record_cnt)
			long_val_systrace((char *)key_point_name[i],
					  (unsigned long)info->proc_max_time);
	}
	record->timeout_flag = timeout;
	(void)now;
}

bool task_is_vip(struct task_struct *task)
{
	return task && (task->prio < 120 || task->static_prio < 120);
}

void perf_warning(struct timer_list *t)
{
	struct smartswap_record_stage *record = from_timer(record, t, lat_monitor);

	perf_dump_latency(record, ktime_get(), true, true);
}

void smartswap_perf_lat_stat(struct smartswap_record_stage *record)
{
	struct smartswap_stat *s = smartswap_stat;
	int i;

	if (!record || !s)
		return;
	for (i = 0; i < SMART_LAT_SCENES; i++) {
		if (record->scene != i)
			continue;
		atomic64_add(record->key_point[STAGE_DONE].proc_total_time,
			     &s->lat[i].latency_tot);
		if (record->key_point[STAGE_DONE].proc_max_time >
		    atomic64_read(&s->lat[i].latency_max))
			atomic64_set(&s->lat[i].latency_max,
				     record->key_point[STAGE_DONE].proc_max_time);
	}
}

/* ------------------------------------------------------------------ */
/* module glue                                                        */
/* ------------------------------------------------------------------ */
DEFINE_PER_CPU(struct swapd_event_state, swapd_event_states);

bool smartswap_reclaim_in_enable(void)
{
	return atomic_read(&global_settings.reclaim_in_enable) != 0;
}

void smartswap_set_reclaim_in_disable(void)
{
	atomic_set(&global_settings.reclaim_in_enable, 0);
}

void smartswap_set_reclaim_in_enable(bool en)
{
	atomic_set(&global_settings.reclaim_in_enable, en);
}

bool smartswap_reclaim_in_pause(void)
{
	return atomic_read(&global_settings.reclaim_in_pause) != 0;
}

void smartswap_set_reclaim_in_pause(void)
{
	atomic_set(&global_settings.reclaim_in_pause, 1);
}

void smartswap_clear_reclaim_in_pause(void)
{
	atomic_set(&global_settings.reclaim_in_pause, 0);
}

void smartswap_set_enable(bool en)
{
	atomic_set(&global_settings.enable, en);
}

bool smartswap_dev_life(void)
{
	return atomic_read(&global_settings.dev_life) != 0;
}

void smartswap_set_dev_life(bool en)
{
	atomic_set(&global_settings.dev_life, en);
}

unsigned long smartswap_quota_day(void)
{
	return global_settings.quota_day;
}

void smartswap_set_quota_day(unsigned long val)
{
	global_settings.quota_day = val;
}

bool smartswap_reach_life_protect(void)
{
	unsigned long limit = global_settings.quota_day;

	if (smartswap_dev_life())
		limit /= 10;
	return smartswap_stat && limit &&
		limit < (unsigned long)atomic64_read(&smartswap_stat->stored_size);
}

bool smartswap_core_enabled(void)
{
	return atomic_read(&global_settings.enable) != 0;
}

int smartswap_core_enable(void)
{
	int ret = smartswap_set_enable_init(true);

	if (!ret)
		atomic_set(&global_settings.enable, 1);
	return ret;
}

void smartswap_core_disable(void)
{
	atomic_set(&global_settings.enable, 0);
	smartswap_set_reclaim_in_disable();
}

struct workqueue_struct *smartswap_get_reclaim_workqueue(void)
{
	return global_settings.reclaim_wq;
}

int smartswap_schedule_init(void)
{
	if (!global_settings.reclaim_wq) {
		global_settings.reclaim_wq =
			alloc_workqueue("smartswap_reclaim", WQ_UNBOUND | WQ_MEM_RECLAIM, 1);
		if (!global_settings.reclaim_wq)
			return -ENOMEM;
	}
	INIT_WORK(&global_settings.lpc_work, smartswap_life_protect_ctrl_work);
	timer_setup(&global_settings.lpc_timer, smartswap_life_protect_ctrl_timer, 0);
	return 0;
}

int smartswap_set_enable_init(bool en)
{
	if (en) {
		if (!smartswap_schedule_init())
			smartswap_set_reclaim_in_enable(true);
		else
			return -ENOMEM;
	} else {
		smartswap_set_reclaim_in_disable();
	}
	return 0;
}

struct file *smartswap_open_bdev(const char *file_name)
{
	struct file *file;

	if (!file_name || !*file_name)
		return NULL;
	file = filp_open_block(file_name, O_RDWR | O_LARGEFILE, 0);
	if (IS_ERR(file))
		return NULL;
	return file;
}

void smartswap_close_bdev(struct block_device *bdev, struct file *backing_dev)
{
	if (bdev)
		blkdev_put(bdev, FMODE_READ | FMODE_WRITE);
	if (backing_dev)
		fput(backing_dev);
}

int smartswap_bind(struct zram *zram, const char *file_name)
{
	struct file *file;
	struct block_device *bdev;
	int ret = 0;

	if (!zram)
		return -EINVAL;
	file = smartswap_open_bdev(file_name);
	if (!file)
		return -EINVAL;
	bdev = blkdev_get_by_dev(file_inode(file)->i_rdev, FMODE_READ | FMODE_WRITE, NULL);
	if (IS_ERR(bdev)) {
		fput(file);
		return -EINVAL;
	}
	zram->backing_dev = file;
	zram->bdev = bdev;
	zram->old_block_size = bdev_logical_block_size(bdev);
	set_blocksize(bdev, PAGE_SIZE);
	return ret;
}

void smartswap_unbind(struct zram *zram)
{
	if (!zram)
		return;
	if (zram->bdev)
		set_blocksize(zram->bdev, zram->old_block_size);
	smartswap_close_bdev(zram->bdev, zram->backing_dev);
	zram->bdev = NULL;
	zram->backing_dev = NULL;
}

int smartswap_mgr_init(struct zram *zram)
{
	int ret;

	if (!zram)
		return -EINVAL;
	global_settings.zram = zram;
	zram->hs_swap = alloc_smartswap(zram->disksize, zram->disksize);
	if (!zram->hs_swap)
		return -ENOMEM;
	ret = swapd_init(zram);
	if (ret) {
		free_smartswap(zram->hs_swap);
		zram->hs_swap = NULL;
		return ret;
	}
	smartswap_set_enable(true);
	return 0;
}

void smartswap_mgr_deinit(struct zram *zram)
{
	if (!zram)
		return;
	swapd_exit();
	if (zram->hs_swap) {
		free_smartswap(zram->hs_swap);
		zram->hs_swap = NULL;
	}
	global_settings.zram = NULL;
}

void smartswap_life_protect_ctrl_work(struct work_struct *work)
{
	if (smartswap_reach_life_protect())
		smartswap_set_reclaim_in_pause();
}

void smartswap_life_protect_ctrl_timer(struct timer_list *t)
{
	struct smartswap_cfg *cfg = from_timer(cfg, t, lpc_timer);

	queue_work(global_settings.reclaim_wq, &cfg->lpc_work);
}

void smartswap_global_setting_deinit(void)
{
	if (global_settings.reclaim_wq) {
		destroy_workqueue(global_settings.reclaim_wq);
		global_settings.reclaim_wq = NULL;
	}
	smartswap_unbind(global_settings.zram);
}

int smartswap_pre_init(void)
{
	smartswap_cache = kmem_cache_create("smartswap_cache",
					    sizeof(memcg_hybs_t), 0, SLAB_HWCACHE_ALIGN, NULL);
	if (!smartswap_cache)
		return -ENOMEM;
	smartswap_stat = vzalloc(sizeof(*smartswap_stat));
	if (!smartswap_stat) {
		kmem_cache_destroy(smartswap_cache);
		smartswap_cache = NULL;
		return -ENOMEM;
	}
	smartswap_stat_init(smartswap_stat);
	global_settings.stat = smartswap_stat;
	atomic_set(&global_settings.enable, 0);
	atomic_set(&global_settings.dev_life, 0);
	swapd_pre_init();
	cgroup_add_legacy_cftypes(&memory_cgrp_subsys, mem_cgroup_smartswap_legacy_files);
	cgroup_add_legacy_cftypes(&memory_cgrp_subsys, mem_cgroup_swapd_legacy_files);
	register_trace_android_vh_mem_cgroup_alloc(mem_cgroup_alloc_hook, NULL);
	register_trace_android_vh_mem_cgroup_free(mem_cgroup_free_hook, NULL);
	register_trace_android_vh_mem_cgroup_css_online(mem_cgroup_css_online_hook, NULL);
	register_trace_android_vh_mem_cgroup_css_offline(mem_cgroup_css_offline_hook, NULL);
	register_trace_android_vh_mem_cgroup_id_remove(mem_cgroup_id_remove_hook, NULL);
	register_trace_android_vh_alloc_pages_slowpath(alloc_pages_slowpath_hook, NULL);
	register_trace_android_vh_tune_scan_type(tune_scan_type_hook, NULL);
	register_trace_android_vh_smartzram_tune_swappiness(smartzram_tune_swappiness_hook, NULL);
	register_trace_android_vh_show_mem(android_vh_eswap_show_mem, NULL);
	swapd_notifier_nb.notifier_call = mem_hotplug_swapd_notifier;
	register_memory_notifier(&swapd_notifier_nb);
	return 0;
}

void smartswap_exit(void)
{
	unregister_memory_notifier(&swapd_notifier_nb);
	unregister_trace_android_vh_mem_cgroup_alloc(mem_cgroup_alloc_hook, NULL);
	unregister_trace_android_vh_mem_cgroup_free(mem_cgroup_free_hook, NULL);
	unregister_trace_android_vh_mem_cgroup_css_online(mem_cgroup_css_online_hook, NULL);
	unregister_trace_android_vh_mem_cgroup_css_offline(mem_cgroup_css_offline_hook, NULL);
	unregister_trace_android_vh_mem_cgroup_id_remove(mem_cgroup_id_remove_hook, NULL);
	unregister_trace_android_vh_alloc_pages_slowpath(alloc_pages_slowpath_hook, NULL);
	unregister_trace_android_vh_tune_scan_type(tune_scan_type_hook, NULL);
	unregister_trace_android_vh_smartzram_tune_swappiness(smartzram_tune_swappiness_hook, NULL);
	unregister_trace_android_vh_show_mem(android_vh_eswap_show_mem, NULL);
	smartswap_global_setting_deinit();
	swapd_pre_deinit();
	if (smartswap_stat) {
		vfree(smartswap_stat);
		smartswap_stat = NULL;
	}
	if (smartswap_cache) {
		kmem_cache_destroy(smartswap_cache);
		smartswap_cache = NULL;
	}
}
