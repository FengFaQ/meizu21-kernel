/* SPDX-License-Identifier: Dual BSD/GPL */
/*
 * Meizu smartswap_zram: hybrid zram + e-swap driver.
 * Reconstructed from the ROM module smartswap_zram.ko (M2461, 6.1.25),
 * using its split BTF for types/prototypes and its disassembly for bodies.
 * Original paths (from .rodata.str):
 *   MZkernelLib/kversion-6.1/mz_perf/smartswap_zram/zram_drv.c
 *   MZkernelLib/kversion-6.1/mz_perf/smartswap_zram/smartswap/smartmain.c
 *   MZkernelLib/kversion-6.1/mz_perf/smartswap_zram/smartswap/smartswap.c
 */
#ifndef _SMARTSWAP_ZRAM_H_
#define _SMARTSWAP_ZRAM_H_

#include <linux/types.h>
#include <linux/kernel.h>
#include <linux/atomic.h>
#include <linux/spinlock.h>
#include <linux/mutex.h>
#include <linux/wait.h>
#include <linux/list.h>
#include <linux/workqueue.h>
#include <linux/timer.h>
#include <linux/ktime.h>
#include <linux/cgroup-defs.h>
#include <linux/memcontrol.h>
#include <linux/mmzone.h>
#include <linux/zsmalloc.h>
#include <linux/blkdev.h>
#include <linux/device.h>
#include <linux/crypto.h>
#include <linux/seq_file.h>
#include <linux/sysinfo.h>
#include <linux/kref.h>
#include <linux/mm.h>

#include "zcomp.h"

#define SMARTSWAP_MAX_MCG		65536
#define SMARTSWAP_MAX_EXT		(1 << 23)
#define SMARTSWAP_MAX_OBJ		(1 << 23)
#define IO_EXTENT_PAGES			8
#define IO_EXTENT_INDEX_MAX		160
#define SMARTSEG_ENTRIES		256
#define SMART_ERR_RECORD_NUM		10
#define SMART_LAT_BUCKETS		12
#define SMART_FAULT_BUCKETS		5
#define SMART_LAT_SCENES		4
#define SMART_FAULT_LEVELS		2
#define SMART_STAGE_NUM			15
#define SMART_SCENE_NUM			4

/* ROM: "[SMARTSWAP] <%d>[%s:%d %d] [%s:%d]: cpu-%d " */
#define HS_LOG(lvl, fmt, ...)						\
	pr_err("[SMARTSWAP] <%d>[%s:%d %d] [%s:%d]: cpu-%d " fmt,	\
	       (lvl), current->comm, current->pid, current->tgid,	\
	       __func__, __LINE__, raw_smp_processor_id(), ##__VA_ARGS__)

#define hs_warn(fmt, ...)	HS_LOG(HS_LOG_WARN, fmt, ##__VA_ARGS__)
#define hs_info(fmt, ...)	HS_LOG(HS_LOG_INFO, fmt, ##__VA_ARGS__)

enum hs_loglevel {
	HS_LOG_ERR = 0,
	HS_LOG_WARN,
	HS_LOG_INFO,
	HS_LOG_DEBUG,
	HYB_MAX,
};

enum smartswap_event_item {
	SWAPD_WAKEUP = 0,
	SWAPD_REFAULT,
	SWAPD_MEDIUM_PRESS,
	SWAPD_CRITICAL_PRESS,
	SWAPD_MEMCG_RATIO_SKIP,
	SWAPD_MEMCG_REFAULT_SKIP,
	SWAPD_SHRINK_ANON,
	SWAPD_SWAPOUT,
	SWAPD_SKIP_SWAPOUT,
	SWAPD_EMPTY_ROUND,
	SWAPD_OVER_MIN_BUFFER_SKIP_TIMES,
	SWAPD_EMPTY_ROUND_SKIP_TIMES,
	SWAPD_SNAPSHOT_TIMES,
	SWAPD_SKIP_SHRINK_OF_WINDOW,
	SWAPD_MANUAL_PAUSE,
	NR_EVENT_ITEMS,
};

enum smartswap_memcg_member {
	MCG_ZRAM_STORED_SZ = 0,
	MCG_ZRAM_STORED_PG_SZ,
	MCG_DISK_STORED_SZ,
	MCG_DISK_STORED_PG_SZ,
	MCG_ANON_FAULT_CNT,
	MCG_DISK_FAULT_CNT,
	MCG_ESWAPOUT_CNT,
	MCG_ESWAPOUT_SZ,
	MCG_ESWAPIN_CNT,
	MCG_ESWAPIN_SZ,
	MCG_DISK_SPACE,
	MCG_DISK_SPACE_PEAK,
};

enum smartswap_stage_err {
	SCENE_FAULT_OUT_INIT_FAIL = 0,
	SCENE_FAULT_OUT_ENTRY_ALLOC_FAIL,
	SCENE_FAULT_OUT_IO_ENTRY_PARA_FAIL,
	SCENE_FAULT_OUT_SEGMENT_ALLOC_FAIL,
	SCENE_FAULT_OUT_BIO_ALLOC_FAIL,
	SCENE_FAULT_OUT_BIO_ADD_FAIL,
	SCENE_FAULT_OUT_IO_FAIL,
	STAGE_ERR_MAX,
};

enum smartswap_scene {
	SCENE_RECLAIM_IN = 0,
	SCENE_FAULT_OUT,
	SCENE_BATCH_OUT,
	SCENE_PRE_OUT,
	SCENE_MAX,
};

enum smartswap_stage {
	STAGE_START = 0,
	STAGE_INIT,
	STAGE_IOENTRY_ALLOC,
	STAGE_FIND_EXTENT,
	STAGE_IO_EXTENT,
	STAGE_SEGMENT_ALLOC,
	STAGE_BIO_ALLOC,
	STAGE_SUBMIT_BIO,
	STAGE_END_IO,
	STAGE_SCHED_WORK,
	STAGE_END_WORK,
	STAGE_CALL_BACK,
	STAGE_WAKE_UP,
	STAGE_ZRAM_LOCK,
	STAGE_DONE,
	STAGE_MAX,
};

enum swapd_pressure_level {
	LEVEL_LOW = 0,
	LEVEL_MEDIUM,
	LEVEL_CRITICAL,
	LEVEL_COUNT,
};

struct hs_list_head {
	u32 mcg_hi:8;
	u32 lock:1;
	u32 prev:23;
	u32 mcg_lo:8;
	u32 priv:1;
	u32 next:23;
};

struct hs_list_table {
	struct hs_list_head *(*get_node)(int idx, void *private);
	void *private;
};

struct swapd_event_state {
	unsigned long event[NR_EVENT_ITEMS];
};

struct smartswap_page_pool {
	struct list_head page_pool_list;
	spinlock_t page_pool_lock;
};

struct zs_ext_para {
	struct smartswap_page_pool *pool;
	size_t alloc_size;
	bool fast;
	bool nofail;
};

struct smartswap_entry {
	int ext_id;
	sector_t addr;
	struct page **dest_pages;
	int pages_sz;
	struct list_head list;
	void *private;
	void *manager_private;
};

struct smartswap_segment_time {
	ktime_t submit_bio;
	ktime_t end_io;
};

struct smartswap_segment {
	sector_t segment_sector;
	u32 request_index;
	int extent_cnt;
	int page_cnt;
	struct list_head io_entries;
	struct smartswap_entry *io_entries_fifo[SMARTSEG_ENTRIES];
	struct work_struct endio_work;
	struct smartswap_io_req *req;
	struct smartswap_segment_time time;
	u32 bio_result;
};

struct smartswap_record_stage;

struct smartswap_io {
	struct block_device *bdev;
	enum smartswap_scene scene;
	void (*done_callback)(struct smartswap_entry *entry, int result,
			      struct smartswap_io_req *req);
	void (*complete_notify)(void *data);
	void *private;
	struct smartswap_record_stage *record;
};

struct smartswap_io_req {
	struct smartswap_io io_para;
	struct kref refcount;
	struct mutex refmutex;
	struct wait_queue_head io_wait;
	atomic_t extent_inflight;
	struct completion io_end_flag;
	struct smartswap_segment *segment;
	bool limit_inflight_flag;
	bool wait_io_finish_flag;
	int page_cnt;
	int segment_cnt;
	int nice;
	atomic64_t real_load;
};

struct smartswap_buffer {
	struct zram *zram;
	struct smartswap_page_pool *pool;
	struct page **dest_pages;
};

struct io_priv {
	struct zram *zram;
	enum smartswap_scene scene;
	struct smartswap_page_pool page_pool;
};

struct io_extent {
	int ext_id;
	struct zram *zram;
	struct mem_cgroup *mcg;
	struct page *pages[IO_EXTENT_PAGES];
	u32 index[IO_EXTENT_INDEX_MAX];
	int cnt;
	int real_load;
	struct smartswap_page_pool *pool;
};

struct smartswap_stage_info {
	unsigned int record_cnt;
	unsigned int end_cnt;
	ktime_t first_time;
	ktime_t last_time;
	s64 proc_total_time;
	s64 proc_max_time;
	unsigned long long last_ravg_sum;
	unsigned long long proc_ravg_sum;
	spinlock_t time_lock;
};

struct smartswap_record_stage {
	struct timer_list lat_monitor;
	unsigned long warning_threshold;
	int page_cnt;
	int segment_cnt;
	int nice;
	bool timeout_flag;
	unsigned char task_comm[TASK_COMM_LEN];
	struct task_struct *task;
	enum smartswap_scene scene;
	struct smartswap_stage_info key_point[SMART_STAGE_NUM];
	unsigned int seq;
};

struct smartswap_record_err {
	unsigned char task_comm[TASK_COMM_LEN];
	enum smartswap_stage_err point;
	ktime_t time;
	u32 index;
	int ext_id;
};

struct smartswap_record_err_info {
	int num;
	spinlock_t lock;
	struct smartswap_record_err record[SMART_ERR_RECORD_NUM];
};

struct smartswap_fault_lat {
	atomic64_t total_cnt;
	atomic64_t hist[SMART_LAT_BUCKETS];
};

struct smartswap_stat_latency {
	atomic64_t latency_tot;
	atomic64_t latency_max;
	atomic64_t timeout_cnt;
};

struct smartswap_fault_timeout_cnt {
	atomic64_t timeout_100ms_cnt;
	atomic64_t timeout_500ms_cnt;
};

struct smartswap_stat {
	atomic64_t reclaimin_cnt;
	atomic64_t reclaimin_bytes;
	atomic64_t reclaimin_real_load;
	atomic64_t reclaimin_bytes_daily;
	atomic64_t reclaimin_pages;
	atomic64_t reclaimin_infight;
	atomic64_t batchout_cnt;
	atomic64_t batchout_bytes;
	atomic64_t batchout_real_load;
	atomic64_t batchout_pages;
	atomic64_t batchout_inflight;
	atomic64_t fault_cnt;
	atomic64_t smartswap_fault_cnt;
	atomic64_t smartswap_fault_share_cnt;
	atomic64_t smartswap_fault_same_cnt;
	atomic64_t reout_pages;
	atomic64_t reout_bytes;
	atomic64_t zram_stored_pages;
	atomic64_t zram_stored_size;
	atomic64_t stored_pages;
	atomic64_t stored_size;
	atomic64_t notify_free;
	atomic64_t frag_cnt;
	atomic64_t mcg_cnt;
	atomic64_t ext_cnt;
	atomic64_t miss_free;
	atomic64_t mcgid_clear;
	atomic64_t skip_track_cnt;
	atomic64_t used_swap_pages;
	atomic64_t null_memcg_skip_track_cnt;
	atomic64_t stored_wm_ratio;
	atomic64_t dropped_ext_size;
	atomic64_t io_fail_cnt[SMART_LAT_SCENES];
	atomic64_t alloc_fail_cnt[SMART_LAT_SCENES];
	struct smartswap_stat_latency lat[SMART_LAT_SCENES];
	struct smartswap_fault_timeout_cnt fault_stat[SMART_FAULT_LEVELS];
	struct smartswap_record_err_info record;
	struct smartswap_fault_lat fault_lat_stat[SMART_FAULT_BUCKETS];
};

struct smartswap {
	unsigned long size;
	int nr_objs;
	int nr_exts;
	int nr_mcgs;
	unsigned long *bitmap;
	atomic_t last_alloc_bit;
	struct hs_list_table *ext_table;
	struct hs_list_head *ext;
	struct hs_list_table *obj_table;
	struct hs_list_head *rmap;
	struct hs_list_head *lru;
	atomic_t stored_exts;
	atomic_t *ext_stored_pages;
	struct fault_out_ctrl *fault_out_ctrl;
	struct workqueue_struct *fault_out_queue;
	unsigned int mcg_id_cnt[SMARTSWAP_MAX_MCG];
};

struct fault_out_ctrl {
	bool init;
	int ext_id;
	int magic;
	struct smartswap *hs_swap;
	spinlock_t lock;
	atomic_t count;
	bool ext_faulting;
	struct task_struct *task_faulting;
	struct completion fault_out_finish_flag;
	struct delayed_work fault_out_defer_work;
};

typedef struct mem_cgroup_smartswap memcg_hybs_t;

struct mem_cgroup_smartswap {
	atomic64_t ub_ufs2zram_ratio;
	atomic_t ub_zram2ufs_ratio;
	atomic64_t app_score;
	atomic64_t app_uid;
	struct list_head score_node;
	char name[32];
	struct zram *zram;
	struct mem_cgroup *memcg;
	refcount_t usage;
	atomic_t ub_mem2zram_ratio;
	atomic_t refault_threshold;
	unsigned long long reclaimed_pagefault;
	long long can_reclaimed;
	unsigned long zram_lru;
	unsigned long ext_lru;
	struct list_head link_list;
	spinlock_t zram_init_lock;
	long long can_eswaped;
	atomic64_t zram_stored_size;
	atomic64_t zram_page_size;
	unsigned long zram_watermark;
	atomic_t smartswap_extcnt;
	atomic_t smartswap_peakextcnt;
	atomic64_t smartswap_stored_pages;
	atomic64_t smartswap_stored_size;
	atomic64_t smartswap_ext_notify_free;
	atomic64_t smartswap_outcnt;
	atomic64_t smartswap_incnt;
	atomic64_t smartswap_allfaultcnt;
	atomic64_t smartswap_faultcnt;
	atomic64_t smartswap_faultcnt_share;
	atomic64_t smartswap_faultcnt_same;
	atomic64_t smartswap_outextcnt;
	atomic64_t smartswap_inextcnt;
	struct mutex swap_lock;
	bool in_swapin;
	bool force_swapout;
};

struct zram_table_entry {
	union {
		unsigned long handle;
		unsigned long element;
	};
	unsigned long flags;
	atomic_t count;
};

struct zram_stats {
	atomic64_t compr_data_size;
	atomic64_t num_reads;
	atomic64_t num_writes;
	atomic64_t failed_reads;
	atomic64_t failed_writes;
	atomic64_t invalid_io;
	atomic64_t notify_free;
	atomic64_t same_pages;
	atomic64_t huge_pages;
	atomic64_t huge_pages_since;
	atomic64_t pages_stored;
	atomic_long_t max_used_pages;
	atomic64_t writestall;
	atomic64_t miss_free;
};

struct zcomp_strm;
struct scan_control;

/* Page flags: ZRAM_FLAG_SHIFT == PAGE_SHIFT + 1 == 13 */
enum zram_pageflags {
	ZRAM_LOCK = 13,
	ZRAM_SAME,
	ZRAM_WB,
	ZRAM_UNDER_WB,
	ZRAM_HUGE,
	ZRAM_IDLE,
	ZRAM_BATCHING_OUT,
	ZRAM_FROM_SMARTSWAP,
	ZRAM_MCGID_CLEAR,
	ZRAM_IN_BD,
	__NR_ZRAM_PAGEFLAGS,
};

struct zram {
	struct zram_table_entry *table;
	struct zs_pool *mem_pool;
	struct zcomp *comp;
	struct gendisk *disk;
	struct rw_semaphore init_lock;
	unsigned long limit_pages;
	struct zram_stats stats;
	u64 disksize;
	char compressor[CRYPTO_MAX_ALG_NAME];
	bool claim;
	struct file *backing_dev;
	struct block_device *bdev;
	unsigned int old_block_size;
	unsigned long nr_pages;
	unsigned long increase_nr_pages;
	struct smartswap *hs_swap;
};

struct swapd_param {
	unsigned int min_score;
	unsigned int max_score;
	unsigned int ub_mem2zram_ratio;
	unsigned int ub_zram2ufs_ratio;
	unsigned int refault_threshold;
};

struct smartswapd_task {
	wait_queue_head_t swapd_wait;
	atomic_t swapd_wait_flag;
	struct task_struct *swapd;
	struct cpumask swapd_bind_cpumask;
};

struct swapd_ctx {
	struct smartswapd_task tasks[NR_CPUS];
	unsigned long last_reclaimin_jiffies;
};

struct smartswap_cfg {
	atomic_t enable;
	atomic_t reclaim_in_enable;
	atomic_t reclaim_in_pause;
	struct smartswap_stat *stat;
	struct workqueue_struct *reclaim_wq;
	struct zram *zram;
	atomic_t dev_life;
	unsigned long quota_day;
	struct timer_list lpc_timer;
	struct work_struct lpc_work;
};

struct async_req {
	struct mem_cgroup *mcg;
	unsigned long size;
	unsigned long out_size;
	unsigned long reclaimined_sz;
	struct work_struct work;
	int nice;
	bool preload;
};

struct schedule_para {
	void *io_handler;
	struct smartswap_entry *io_entry;
	struct smartswap_buffer io_buf;
	struct io_priv priv;
	struct smartswap_record_stage record;
};

/* ---- shared globals ---- */
extern int smartswap_loglevel(void);
extern struct zram *swapd_zram;
extern struct smartswap_stat *smartswap_stat;
extern struct smartswap_cfg global_settings;
extern atomic_t swapd_enabled;
extern struct swapd_ctx swapd_ctx_g;
extern struct task_struct *snapshotd_task;
extern unsigned long zram_wm_ratio;
extern unsigned long compress_ratio;
extern unsigned long max_reclaim_size;
extern unsigned long hs_swap_anon_refault_threshold;
extern unsigned long anon_refault_snapshot_min_interval;
extern unsigned long empty_round_skip_interval;
extern unsigned long max_skip_interval;
extern unsigned long empty_round_check_threshold;
extern int swapd_pid;
extern int avail_buffers;
extern int min_avail_buffers;
extern int high_avail_buffers;
extern unsigned long long free_swap_threshold;
extern unsigned long zram_crit_thres;
extern unsigned long cpuload_threshold;
extern unsigned long swapd_skip_interval;
extern unsigned long swapd_shrink_window;
extern unsigned long swapd_shrink_limit_per_window;
extern unsigned long swapd_nap_jiffies;
extern unsigned long reclaim_exceed_sleep_ms;
extern unsigned long max_reclaimin_size;
extern atomic_t swapd_pause;
extern int smartswap_fault_out_first;
extern int smartswap_shrink_af_ratio;
extern int lat_loglevel;
extern unsigned long global_anon_refault_ratio;
extern bool last_round_is_empty;
extern unsigned long last_swapd_time;
extern struct notifier_block swapd_notifier_nb;
extern struct eventfd_ctx *swapd_press_efd[NR_CPUS];
extern struct kmem_cache *smartswap_cache;
extern char loop_device[64];
extern struct workqueue_struct *smartswap_proc_read_workqueue;
extern struct workqueue_struct *smartswap_proc_write_workqueue;
extern unsigned long hs_swap_last_anon_pagefault;
extern unsigned long last_anon_snapshot_time;

/* ---- prototypes (reconstructed from ROM BTF) ---- */
int zcomp_cpu_up_prepare(unsigned int cpu, struct hlist_node *node);
int zcomp_cpu_dead(unsigned int cpu, struct hlist_node *node);

unsigned long smartshrink_active_list(struct mem_cgroup *memcg, unsigned long nr_to_scan, struct lruvec *lruvec, enum lru_list lru);
unsigned long smartshrink_inactive_list(struct mem_cgroup *memcg, unsigned long nr_to_scan, struct lruvec *lruvec, enum lru_list lru);
unsigned long smartshrink_list_mglru(struct mem_cgroup *memcg, unsigned long nr_to_scan, struct lruvec *lruvec, enum lru_list lru, struct scan_control *sc);
void smartswap_loglevel_set(int level);
void __put_memcg_cache(memcg_hybs_t *hybs);
ssize_t smartswap_vmstat_show(struct device *dev, struct device_attribute *attr, char *buf);
ssize_t smartswap_loglevel_store(struct device *dev, struct device_attribute *attr, const char *buf, size_t len);
ssize_t smartswap_loglevel_show(struct device *dev, struct device_attribute *attr, char *buf);
memcg_hybs_t *smartswap_cache_alloc(struct mem_cgroup *memcg, bool atomic);
void memcg_app_score_update(struct mem_cgroup *target);
struct lruvec *memcg_lruvec(struct mem_cgroup *memcg);
unsigned long memcg_anon_pages(struct mem_cgroup *memcg);
int mem_cgroup_app_uid_write(struct cgroup_subsys_state *css, struct cftype *cft, s64 val);
struct mem_cgroup *get_next_memcg(struct mem_cgroup *prev);
void get_next_memcg_break(struct mem_cgroup *memcg);
ssize_t smartswap_enable_show(struct device *dev, struct device_attribute *attr, char *buf);
ssize_t smartswap_enable_store(struct device *dev, struct device_attribute *attr, const char *buf, size_t len);
ssize_t smartswap_fault_out_first_show(struct device *dev, struct device_attribute *attr, char *buf);
ssize_t smartswap_fault_out_first_store(struct device *dev, struct device_attribute *attr, const char *buf, size_t len);
ssize_t smartswap_shrink_af_ratio_show(struct device *dev, struct device_attribute *attr, char *buf);
ssize_t smartswap_shrink_af_ratio_store(struct device *dev, struct device_attribute *attr, const char *buf, size_t len);
int smartswap_pre_init(void);
void smartswap_exit(void);
void smartswap_pre_deinit(void);
u64 get_zram_wm_ratio_value(void);
u64 get_compress_ratio_value(void);
unsigned int get_avail_buffers_value(void);
unsigned int get_min_avail_buffers_value(void);
unsigned int get_high_avail_buffers_value(void);
u64 get_swapd_max_reclaim_size(void);
u64 get_free_swap_threshold_value(void);
unsigned long long get_hs_swap_anon_refault_threshold_value(void);
unsigned long get_anon_refault_snapshot_min_interval_value(void);
unsigned long long get_empty_round_skip_interval_value(void);
unsigned long long get_max_skip_interval_value(void);
unsigned long long get_empty_round_check_threshold_value(void);
u64 get_zram_critical_threshold_value(void);
u64 get_cpuload_threshold_value(void);
void swapd_pressure_report(enum swapd_pressure_level level);
void update_swapd_memcg_param(struct mem_cgroup *memcg);
unsigned int system_cur_avail_buffers(void);
bool high_buffer_is_suitable(void);
bool get_memcg_anon_refault_status(struct mem_cgroup *memcg, pg_data_t *pgdat);
void wake_all_swapd(void);
void wakeup_snapshotd(void);
unsigned long zram_used_pages(void);
unsigned long get_nr_zram_total(void);
bool zram_watermark_ok(void);
bool free_zram_is_ok(void);
bool zram_watermark_exceed(void);
bool free_swap_is_low(void);
int swapd_run(int nid);
void swapd_stop(int nid);
void alloc_pages_slowpath_hook(void *data, gfp_t gfp_flags, unsigned int order, unsigned long delta);
void rmqueue_hook(void *data, struct zone *preferred_zone, struct zone *zone, unsigned int order, gfp_t gfp_flags, unsigned int alloc_flags, int migratetype);
ssize_t smartswap_swapd_pause_store(struct device *dev, struct device_attribute *attr, const char *buf, size_t len);
ssize_t smartswap_swapd_pause_show(struct device *dev, struct device_attribute *attr, char *buf);
void swapd_pre_init(void);
void swapd_pre_deinit(void);
int swapd_init(struct zram *zram);
void swapd_exit(void);
bool smartswap_swapd_enabled(void);
void perf_warning(struct timer_list *t);
void smartswap_error_record(enum smartswap_stage_err point, u32 index, int ext_id, unsigned char *task_comm);
ssize_t backing_dev_store(struct device *dev, struct device_attribute *attr, const char *buf, size_t len);
void smartswap_memcg_init(struct zram *zram, struct mem_cgroup *memcg);
void *smartswap_plug_start(struct smartswap_io *io_para);
int smartswap_fault_out(struct zram *zram, u32 index);
void begin_systrace(char *tag);
void end_systrace(void);
void long_val_systrace(char *value_name, unsigned long value);
void long_val_systrace_pid(char *value_name, unsigned long value, pid_t pid);
void perf_routine_begin(struct smartswap_record_stage *record, enum smartswap_stage type, ktime_t curr_time, unsigned long long current_ravg_sum);
void perf_routine_end(struct smartswap_record_stage *record, enum smartswap_stage type, ktime_t curr_time, unsigned long long current_ravg_sum);
void perf_async_set(struct smartswap_record_stage *record, enum smartswap_stage type, ktime_t start, unsigned long long start_ravg_sum);
void smartswap_perf_lat_point(struct smartswap_record_stage *record, enum smartswap_stage type);
void perf_begin(struct smartswap_record_stage *record, ktime_t start, unsigned long long start_ravg_sum, enum smartswap_scene scene, unsigned int seq);
bool task_is_vip(struct task_struct *task);
struct smartswap_stat *smartswap_get_stat_obj(void);
void smartswap_perf_lat_stat(struct smartswap_record_stage *record);
void perf_end(struct smartswap_record_stage *record);
void perf_latency_begin(struct smartswap_record_stage *record, enum smartswap_stage type);
void perf_latency_end(struct smartswap_record_stage *record, enum smartswap_stage type);
void perf_stat_io(struct smartswap_record_stage *record, int page_cnt, int segment_cnt);
bool smartswap_core_enabled(void);
int smartswap_psi_show(struct seq_file *m, void *v);
int smartswap_lat_show(struct seq_file *m, void *v);
unsigned long long smartswap_read_zram_pagefault(void);
bool is_smartswap_reclaim_work_running(void);
unsigned long long smartswap_read_memcg_stats(struct mem_cgroup *mcg, enum smartswap_memcg_member member);
ssize_t smartswap_report_show(struct device *dev, struct device_attribute *attr, char *buf);
ssize_t smartswap_stat_snap_show(struct device *dev, struct device_attribute *attr, char *buf);
int smartswap_stored_info(unsigned long *total, unsigned long *used);
ssize_t smartswap_meminfo_show(struct device *dev, struct device_attribute *attr, char *buf);
struct hs_list_table *alloc_table(struct hs_list_head *(*get_node)(int, void *), void *private, gfp_t gfp);
void hs_lock_list(int idx, struct hs_list_table *table);
void hs_unlock_list(int idx, struct hs_list_table *table);
bool hs_list_empty(int hidx, struct hs_list_table *table);
void hs_list_init(int idx, struct hs_list_table *table);
void hs_list_add_nolock(int idx, int hidx, struct hs_list_table *table);
void hs_list_add_tail_nolock(int idx, int hidx, struct hs_list_table *table);
void hs_list_del_nolock(int idx, int hidx, struct hs_list_table *table);
void hs_list_add(int idx, int hidx, struct hs_list_table *table);
void hs_list_add_tail(int idx, int hidx, struct hs_list_table *table);
void hs_list_del(int idx, int hidx, struct hs_list_table *table);
unsigned short hs_list_get_mcgid(int idx, struct hs_list_table *table);
void hs_list_set_mcgid(int idx, struct hs_list_table *table, int mcg_id);
bool hs_list_set_priv(int idx, struct hs_list_table *table);
bool hs_list_test_priv(int idx, struct hs_list_table *table);
bool hs_list_clear_priv(int idx, struct hs_list_table *table);
struct mem_cgroup *get_mem_cgroup(unsigned short mcg_id);
int obj_idx(struct smartswap *hs_swap, int idx);
int ext_idx(struct smartswap *hs_swap, int idx);
int mcg_idx(struct smartswap *hs_swap, int idx);
void free_smartswap(struct smartswap *hs_swap);
struct smartswap *alloc_smartswap(unsigned long ori_size, unsigned long comp_size);
void smartswap_check_extent(struct smartswap *hs_swap);
bool smartswap_free_extent_defer(struct smartswap *hs_swap, int ext_id);
void smartswap_free_extent(struct smartswap *hs_swap, int ext_id);
int smartswap_alloc_extent(struct smartswap *hs_swap, struct mem_cgroup *mcg);
int get_extent(struct smartswap *hs_swap, int ext_id);
void put_extent(struct smartswap *hs_swap, int ext_id);
int get_memcg_extent(struct smartswap *hs_swap, struct mem_cgroup *mcg);
unsigned long get_memcg_zram_entry(struct smartswap *hs_swap, struct mem_cgroup *mcg);
int get_extent_zram_entry(struct smartswap *hs_swap, int ext_id);
int smartswap_io_submit(struct smartswap_io_req *req, bool wait);
int smartswap_permcg_reclaim(struct mem_cgroup *mcg, unsigned long size, unsigned long *reclaimed);
void smartswap_life_protect_ctrl_work(struct work_struct *work);
void smartswap_life_protect_ctrl_timer(struct timer_list *t);
int smartswap_set_enable_init(bool en);
int smartswap_schedule_init(void);
void smartswap_global_setting_deinit(void);
bool smartswap_stored_wm_ok(void);
void zram_set_memcg(struct zram *zram, u32 index, int mcg_id);
struct mem_cgroup *zram_get_memcg(struct zram *zram, u32 index);
int zram_get_memcg_coldest_index(struct smartswap *hs_swap, struct mem_cgroup *mcg, int *index, int max_cnt);
int zram_rmap_get_extent_index(struct smartswap *hs_swap, int ext_id, int *index);
void zram_lru_add(struct zram *zram, u32 index, struct mem_cgroup *memcg);
void zram_lru_add_tail(struct zram *zram, u32 index, struct mem_cgroup *memcg);
void zram_lru_del(struct zram *zram, u32 index);
void zram_rmap_insert(struct zram *zram, u32 index);
void zram_rmap_erase(struct zram *zram, u32 index);
void *smartswap_malloc(size_t size, bool fast, bool nofail);
void smartswap_free(const void *mem);
struct page *smartswap_alloc_page_common(struct smartswap_page_pool *pool, gfp_t gfp);
unsigned long smartswap_zsmalloc(struct zs_pool *pool, size_t size, struct smartswap_page_pool *page_pool);
unsigned long zram_zsmalloc(struct zs_pool *pool, size_t size, gfp_t gfp);
struct page *smartswap_alloc_page(struct smartswap_page_pool *pool, gfp_t gfp, bool fast, bool nofail);
void smartswap_page_recycle(struct page *page, struct smartswap_page_pool *pool);
bool smartswap_reclaim_in_enable(void);
void smartswap_set_reclaim_in_disable(void);
void smartswap_set_reclaim_in_enable(bool en);
bool smartswap_reclaim_in_pause(void);
void smartswap_set_reclaim_in_pause(void);
void smartswap_clear_reclaim_in_pause(void);
void smartswap_set_enable(bool en);
bool smartswap_dev_life(void);
void smartswap_set_dev_life(bool en);
unsigned long smartswap_quota_day(void);
void smartswap_set_quota_day(unsigned long val);
bool smartswap_reach_life_protect(void);
void smartswap_close_bdev(struct block_device *bdev, struct file *backing_dev);
struct file *smartswap_open_bdev(const char *file_name);
int smartswap_bind(struct zram *zram, const char *file_name);
void smartswap_unbind(struct zram *zram);
void smartswap_stat_init(struct smartswap_stat *stat);
void smartswap_global_setting_deinit(void);
struct workqueue_struct *smartswap_get_reclaim_workqueue(void);
int smartswap_schedule_init(void);
int smartswap_set_enable_init(bool en);
int smartswap_mgr_init(struct zram *zram);
void smartswap_mgr_deinit(struct zram *zram);
ssize_t smartswap_core_enable_store(struct device *dev, struct device_attribute *attr, const char *buf, size_t len);
ssize_t smartswap_core_enable_show(struct device *dev, struct device_attribute *attr, char *buf);
ssize_t backing_dev_show(struct device *dev, struct device_attribute *attr, char *buf);
ssize_t smartswap_loop_device_store(struct device *dev, struct device_attribute *attr, const char *buf, size_t len);
ssize_t smartswap_loop_device_show(struct device *dev, struct device_attribute *attr, char *buf);
ssize_t smartswap_dev_life_store(struct device *dev, struct device_attribute *attr, const char *buf, size_t len);
ssize_t smartswap_dev_life_show(struct device *dev, struct device_attribute *attr, char *buf);
ssize_t smartswap_quota_day_store(struct device *dev, struct device_attribute *attr, const char *buf, size_t len);
ssize_t smartswap_quota_day_show(struct device *dev, struct device_attribute *attr, char *buf);
ssize_t smartswap_zram_increase_store(struct device *dev, struct device_attribute *attr, const char *buf, size_t len);
ssize_t smartswap_zram_increase_show(struct device *dev, struct device_attribute *attr, char *buf);
int mem_cgroup_lat_loglevel_write(struct cgroup_subsys_state *css, struct cftype *cft, s64 val);
int mem_cgroup_stored_wm_ratio_write(struct cgroup_subsys_state *css, struct cftype *cft, s64 val);
s64 mem_cgroup_stored_wm_ratio_read(struct cgroup_subsys_state *css, struct cftype *cft);
bool smartswap_stored_wm_ok(void);
int smartswap_core_enable(void);
void smartswap_core_disable(void);
void smartswap_memcg_deinit(struct mem_cgroup *mcg);
void smartswap_zram_lru_add(struct zram *zram, u32 index, struct mem_cgroup *memcg);
void smartswap_zram_lru_del(struct zram *zram, u32 index);
unsigned long smartswap_extent_create(struct mem_cgroup *mcg, int *ext_id, struct smartswap_buffer *buf, void *private);
void smartswap_extent_register(void *private, struct smartswap_io_req *req);
void smartswap_extent_objs_del(struct zram *zram, u32 index);
int smartswap_find_extent_by_idx(unsigned long eswpentry, struct smartswap_buffer *buf, void *private);
int smartswap_find_extent_by_memcg(struct mem_cgroup *mcg, struct smartswap_buffer *buf, void *private);
void smartswap_extent_destroy(void *private, enum smartswap_scene scene);
void smartswap_extent_exception(enum smartswap_scene scene, void *private);
struct mem_cgroup *smartswap_zram_get_memcg(struct zram *zram, u32 index);
int smartswap_submit_bio(struct smartswap_segment *segment);
void smartswap_end_io(struct bio *bio);
int smartswap_read_extent(void *io_handler, struct smartswap_entry *io_entry);
int smartswap_write_extent(void *io_handler, struct smartswap_entry *io_entry);
int smartswap_plug_finish(void *io_handler);
void smartswap_track(struct zram *zram, u32 index, struct mem_cgroup *memcg);
void smartswap_untrack(struct zram *zram, u32 index);
int smartswap_permcg_sz(struct mem_cgroup *memcg, void *data);
unsigned long smartswap_reclaim_in(unsigned long size);
int smartswap_batch_out(struct mem_cgroup *mcg, unsigned long size, bool preload);
bool smartswap_delete(struct zram *zram, u32 index);
void smartswap_mem_cgroup_deinit(struct mem_cgroup *memcg);
void smartswap_force_reclaim(struct mem_cgroup *mcg);
void mem_cgroup_id_remove_hook(void *data, struct mem_cgroup *memcg);
int get_extent_zram_entry(struct smartswap *hs_swap, int ext_id);
int smartswap_io_submit(struct smartswap_io_req *req, bool wait);
int smartswap_permcg_reclaim(struct mem_cgroup *mcg, unsigned long size, unsigned long *reclaimed);
void smartswap_life_protect_ctrl_work(struct work_struct *work);
void smartswap_life_protect_ctrl_timer(struct timer_list *t);
int smartswap_set_enable_init(bool en);
int smartswap_schedule_init(void);
void smartswap_global_setting_deinit(void);
bool smartswap_stored_wm_ok(void);

#endif /* _SMARTSWAP_ZRAM_H_ */
