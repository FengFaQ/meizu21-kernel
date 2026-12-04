/* SPDX-License-Identifier: GPL-2.0 */
#ifndef __MZBP_H__
#define __MZBP_H__

#include <linux/types.h>
#include <linux/kref.h>
#include <linux/spinlock.h>
#include <linux/mutex.h>
#include <linux/list.h>
#include <linux/wait.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/fs.h>
#include <linux/miscdevice.h>
#include <linux/poll.h>
#include <linux/kthread.h>
#include <linux/vmalloc.h>
#include <linux/ktime.h>
#include <linux/kernel.h>
#include <linux/bitops.h>

struct mzbp_logger;
struct mzbp_binary_journal;
struct mzbp_repeat_timer;
struct mzbp_trigger_mgr;
struct mzbp_trigger_event;

typedef struct {
	atomic_t atomic;
} mzbp_atomic_t;

typedef union __mzid {
	struct {
		uint32_t sid;
		uint16_t tid;
		uint16_t mid;
	};
	uint64_t id;
} mzid_t;

struct mzbp_reference {
	struct kref kref;
};

struct mzbp_spinlock {
	spinlock_t mtx;
};

struct mzbp_mutex {
	struct mutex mtx;
};

enum mzbp_data_type {
	MZBP_DATA_TYPE_UINT32 = 0,
	MZBP_DATA_TYPE_INT32,
	MZBP_DATA_TYPE_UINT64,
	MZBP_DATA_TYPE_INT64,
	MZBP_DATA_TYPE_STRING,
	MZBP_DATA_TYPE_MAX,
};

enum mzbp_iterator_status {
	MZBP_ITERATOR_STATUS_STARTED = 0,
	MZBP_ITERATOR_STATUS_ENDED,
};

struct mzbp_mzid_allocator {
	mzbp_atomic_t idpool;
	uint16_t mid;
	uint16_t tid;
};

struct mzbp_binary_format_entry {
	char name_prealloc[20];
	const char *name;
	size_t namesize;
	enum mzbp_data_type type;
	size_t dataoff;
};

struct mzbp_binary_format {
	unsigned long flags;
	unsigned long has_string:1;
	unsigned long registered:1;
	struct list_head list;
	struct mzbp_reference reference;
	size_t stringoff;
	mzid_t mzid;
	size_t entry_used_size;
	struct mzbp_binary_format_entry entrys[0];
};

struct mzbp_binary_format_datatype {
	enum mzbp_data_type type;
	const char *name;
};

struct mzbp_binary_format_build_parameter {
	unsigned long flags;
	size_t count;
	struct mzbp_binary_format_datatype *types;
};

struct mzbp_binary_format_entry_rawdata {
	uint64_t type;
	uint64_t nameoff;
};

struct mzbp_binary_format_rawdata {
	uint64_t magic;
	uint64_t version;
	mzid_t mzid;
	uint64_t entry_count;
};

struct mzbp_binary_format_builder {
	size_t entry_used_size;
	size_t entry_alloc_size;
	struct mzbp_binary_format_entry entrys_prealloc[10];
	struct mzbp_binary_format_entry *entrys;
};

struct mzbp_binary_format_mgr {
	struct mzbp_spinlock format_lists_lock;
	struct list_head format_lists;
	struct mzbp_mzid_allocator mzid_allocator;
	struct mzbp_reference reference;
};

struct mzbp_binary_format_mgr_iterator {
	struct mzbp_binary_format_mgr *mgr;
	struct mzbp_binary_format *pos;
};

struct mzbp_binary_format_meta_head {
	uint64_t magic;
	uint64_t version;
};

struct mzbp_format_value {
	union {
		uint32_t uint32;
		int32_t int32;
		uint64_t uint64;
		int64_t int64;
		char *string;
	};
};

typedef int (*mzbp_binary_format_iterator_callback)(struct mzbp_binary_format *format,
						   char *name,
						   enum mzbp_data_type type,
						   void *param);

struct mzbp_memory_pool {
	size_t mem_slot_size;
	size_t mem_slot_count;
	uint64_t alloc_slot_off;
	unsigned long alloc_failed_slot_count;
	struct mzbp_spinlock memory_lock;
	unsigned long *used_bitmap;
	char *memory;
};

struct mzbp_thread {
	void *param;
	wait_queue_head_t waitq;
	void (*routine)(void *param);
	struct task_struct *task;
};

typedef void (*mzbp_repeat_timer_callback_t)(struct mzbp_repeat_timer *timer, void *param);

struct mzbp_repeat_timer {
	uint32_t repeat_ms;
	unsigned long repeat_cnt;
	void *private_data;
	mzbp_repeat_timer_callback_t callback;
	struct mzbp_thread thread;
};

struct mzbp_logger_desc {
	unsigned long flags_print_to_logbuf:1;
	void (*repeat_poll)(struct mzbp_logger *logger, void *param);
	void *repeat_poll_param;
	unsigned long repeat_ms;
};

struct mzbp_logger_rawdata {
	uint32_t rawdata_size;
	uint32_t namesize;
	mzid_t mzid;
	char name[0];
};

struct mzbp_logger_callback {
	struct list_head list;
	void (*on_insert_callback)(struct mzbp_logger *logger,
				   struct mzbp_binary_journal *journal,
				   void *param);
	void *on_insert_callback_param;
};

typedef void (*mzbp_logger_insert_callback_t)(struct mzbp_logger *logger,
					      struct mzbp_binary_journal *journal,
					      void *param);

struct mzbp_logger {
	unsigned long flags;
	struct mzbp_reference reference;
	struct list_head list;
	struct mzbp_logger_desc desc;
	struct mzbp_binary_format *default_format;
	struct mzbp_repeat_timer *repeat_timer;
	struct mzbp_spinlock callback_list_lock;
	struct list_head callback_list;
	struct mzbp_memory_pool *pool;
	struct list_head journal_list;
	struct mzbp_spinlock journal_list_lock;
	struct mzbp_logger_rawdata rawdata;
};

struct mzbp_logger_mgr {
	struct mzbp_mzid_allocator idpool;
	struct mzbp_reference reference;
	struct mzbp_mutex loggers_lock;
	struct list_head loggers;
};

struct mzbp_logger_mgr_iterator {
	int first;
	struct mzbp_logger_mgr *mgr;
	struct mzbp_logger *pos;
};

struct mzbp_logger_iterator {
	struct mzbp_logger *logger;
	struct mzbp_binary_journal *pos;
};

struct mzbp_binary_journal_rawdata {
	uint32_t rawdata_size;
	uint32_t reserverd;
	uint64_t boottime_ms;
	mzid_t format_mzid;
	char journal_buf[0];
};

struct mzbp_binary_journal {
	struct mzbp_binary_format *format;
	struct mzbp_logger *logger;
	struct mzbp_reference reference;
	struct list_head list;
	struct mzbp_binary_journal_rawdata rawdata;
};

struct mzbp_trigger_event_rawdata {
	uint64_t boottime_ms;
	uint32_t eventname_size;
	uint32_t default_logger_size;
	char eventbuf[0];
};

struct mzbp_trigger_event {
	struct mzbp_trigger_mgr *mgr;
	unsigned long flags;
	mzid_t mzid;
	struct mzbp_reference reference;
	struct list_head list;
	size_t rawdata_size;
	struct mzbp_trigger_event_rawdata rawdata;
};

typedef void (*on_insert_event_callback)(struct mzbp_trigger_mgr *mgr,
					 struct mzbp_trigger_event *event,
					 void *param);

struct mzbp_trigger_mgr_callback {
	on_insert_event_callback on_insert_event;
	void *on_insert_event_param;
};

struct mzbp_trigger_mgr {
	struct mzbp_mzid_allocator idpool;
	uint32_t flags;
	struct mzbp_reference reference;
	size_t events_free_pool_size;
	struct mzbp_spinlock events_free_pool_lock;
	struct list_head events_free_pool;
	struct mzbp_spinlock events_lock;
	struct list_head events;
	size_t event_size;
	struct mzbp_trigger_mgr_callback callback;
};

struct mzbp_trigger_driver {
	struct miscdevice *misc;
	wait_queue_head_t waitqueue;
	struct mzbp_trigger_mgr *trigger_mgr;
};

struct mzbp_trigger_user {
	struct mzbp_mutex event_mtx;
	struct mzbp_trigger_event *event;
};

struct mzbp_exchange_header {
	size_t rawdata_size;
};

struct mzbp_format_iterator_exchange {
	struct mzbp_exchange_header header;
	char rawdata_expand[0];
};

struct mzbp_journal_iterator_exchange {
	struct mzbp_exchange_header header;
	mzid_t mzid;
	char rawdata_expand[0];
};

struct mzbp_logger_listen_exchange {
	mzid_t mzid;
};

struct mzbp_logger_user {
	enum mzbp_iterator_status logger_iterator_status;
	struct mzbp_mutex logger_iterator_mtx;
	struct mzbp_logger_mgr_iterator logger_iterator;
	struct mzbp_logger *logger;
	enum mzbp_iterator_status journal_iterator_status;
	struct mzbp_mutex journal_iterator_mtx;
	struct mzbp_logger_iterator journal_iterator;
	struct mzbp_logger *journal_logger;
	struct mzbp_binary_journal *journal;
	enum mzbp_iterator_status format_iterator_status;
	struct mzbp_mutex format_iterator_mtx;
	struct mzbp_binary_format_mgr_iterator format_iterator;
	struct mzbp_binary_format *format;
	struct mzbp_mutex callback_mutex;
	struct list_head callback_list;
	wait_queue_head_t waitqueue;
};

struct mzbp_logger_user_callback {
	struct mzbp_logger_callback callback;
	struct mzbp_logger_iterator journal_iterator;
	struct mzbp_logger *logger;
	struct mzbp_binary_journal *journal;
	mzid_t logger_mzid;
	struct list_head list;
};

/* mzbp_singleton_instance.c */
int open_mzbp_mzid_allocator(struct mzbp_mzid_allocator *allocator);
mzid_t mzbp_mzid_allocator_alloc_mzid(struct mzbp_mzid_allocator *allocator);
void close_mzbp_mzid_allocator(struct mzbp_mzid_allocator *allocator);
struct mzbp_trigger_mgr *mzbp_trigger_mgr_get_instance(void);
struct mzbp_logger_mgr *mzbp_logger_mgr_get_instance(void);
struct mzbp_binary_format_mgr *mzbp_binary_format_mgr_get_instance(void);
void free_mzbp_singleton_instance(void);

/* mzbp_memory_pool.c */
struct mzbp_memory_pool *alloc_mzbp_memory_pool(const size_t slot_size, const size_t slot_count);
void *mzbp_memory_pool_alloc_memory(struct mzbp_memory_pool *pool, const size_t size);
void mzbp_memory_pool_free_memory(struct mzbp_memory_pool *pool, void *pt);
void free_mzbp_memory_pool(struct mzbp_memory_pool *pool);

/* mzbp_binary_format.c */
struct mzbp_binary_format_builder *alloc_mzbp_binary_format_builder(void);
struct mzbp_binary_format *mzbp_binary_format_builder_build_format(struct mzbp_binary_format_builder *builder);
int mzbp_binary_format_builder_insert_datatype(struct mzbp_binary_format_builder *builder,
					       const char *name, enum mzbp_data_type datatype);
void free_mzbp_binary_format_builder(struct mzbp_binary_format_builder *builder);
extern struct mzbp_binary_format_build_parameter default_build_param;
struct mzbp_binary_format *mzbp_binary_format_build_by_parameter(struct mzbp_logger *logger,
								struct mzbp_binary_format_build_parameter *param);
void mzbp_binary_format_put(struct mzbp_binary_format *format);
struct mzbp_binary_format *mzbp_binary_format_get(struct mzbp_binary_format *format);
struct mzbp_binary_format *mzbp_binary_format_unserialize(const char *indata, const size_t indatalen);
int mzbp_binary_format_serialize(struct mzbp_binary_format *format, char *outdata, size_t outdatalen);
size_t mzbp_binary_format_serialize_bufsize(struct mzbp_binary_format *format);
size_t mzbp_binary_format_count(struct mzbp_binary_format *format);
int mzbp_binary_format_iterator(struct mzbp_binary_format *format, void *params,
				mzbp_binary_format_iterator_callback callback);
void mzbp_binary_format_printstruct(struct mzbp_binary_format *format);
struct mzbp_binary_format_mgr *alloc_mzbp_binary_format_mgr(void);
mzid_t mzbp_binary_format_mgr_alloc_format_mzid(struct mzbp_binary_format_mgr *mgr);
int mzbp_binary_format_mgr_insert(struct mzbp_binary_format_mgr *mgr, struct mzbp_binary_format *format);
struct mzbp_binary_format *mzbp_binary_format_mgr_lookup_and_get_format(struct mzbp_binary_format_mgr *mgr,
								       const mzid_t mzid);
struct mzbp_binary_format_mgr *mzbp_binary_format_mgr_get(struct mzbp_binary_format_mgr *mgr);
void mzbp_binary_format_mgr_put(struct mzbp_binary_format_mgr *mgr);
void mzbp_binary_format_mgr_iterator_start(struct mzbp_binary_format_mgr *mgr,
					   struct mzbp_binary_format_mgr_iterator *iterator);
struct mzbp_binary_format *mzbp_binary_format_mgr_iterator_next(struct mzbp_binary_format_mgr_iterator *iterator,
								struct mzbp_binary_format **out);
void mzbp_binary_format_mgr_iterator_end(struct mzbp_binary_format_mgr_iterator *iterator);

/* mzbp_logger_mgr.c */
struct mzbp_logger_mgr *alloc_mzbp_logger_mgr(void);
struct mzbp_logger_mgr *mzbp_logger_mgr_get(struct mzbp_logger_mgr *mgr);
void mzbp_logger_mgr_put(struct mzbp_logger_mgr *mgr);
int mzbp_logger_mgr_register_logger(struct mzbp_logger_mgr *mgr, struct mzbp_logger *logger);
struct mzbp_logger *mzbp_logger_mgr_get_logger_by_mzid(struct mzbp_logger_mgr *mgr, const mzid_t mzid);
void mzbp_logger_mgr_iterator_start(struct mzbp_logger_mgr *mgr,
				    struct mzbp_logger_mgr_iterator *iterator);
struct mzbp_logger *mzbp_logger_mgr_iterator_next(struct mzbp_logger_mgr_iterator *iterator,
						  struct mzbp_logger **out);
void mzbp_logger_mgr_iterator_end(struct mzbp_logger_mgr_iterator *iterator);

/* mzbp_logger.c */
struct mzbp_logger *alloc_mzbp_logger(const char *name, struct mzbp_logger_desc *desc);
struct mzbp_logger_rawdata *mzbp_logger_rawdata(struct mzbp_logger *logger);
void mzbp_logger_put(struct mzbp_logger *logger);
int mzbp_logger_serialize(struct mzbp_logger *logger, char *outbuf, const size_t outbuf_size);
int mzbp_logger_insert_journal(struct mzbp_logger *logger, struct mzbp_binary_journal *journal);
int mzbp_logger_register_callback(struct mzbp_logger *logger, struct mzbp_logger_callback *callback);
int mzbp_logger_unregister_callback(struct mzbp_logger *logger, struct mzbp_logger_callback *callback);
void *mzbp_logger_alloc_memory(struct mzbp_logger *logger, const size_t size);
void mzbp_logger_free_memory(struct mzbp_logger *logger, void *pt);
int mzbp_printf(struct mzbp_logger *logger, const char *format, ...);
int mzbp_binary_print(struct mzbp_logger *logger, struct mzbp_binary_format *format, ...);
void mzbp_logger_iterator_start(struct mzbp_logger *logger, struct mzbp_logger_iterator *iterator);
struct mzbp_binary_journal *mzbp_logger_iterator_next(struct mzbp_logger_iterator *iterator,
						      struct mzbp_binary_journal **out);
int mzbp_logger_iterator_has_next(struct mzbp_logger_iterator *iterator);
void mzbp_logger_iterator_end(struct mzbp_logger_iterator *iterator);

struct mzbp_binary_journal *alloc_mzbp_binary_journal(struct mzbp_logger *logger,
						      struct mzbp_binary_format *format, va_list args);
int mzbp_binary_journal_print(struct mzbp_binary_journal *journal, va_list args);
void mzbp_binary_journal_logout(struct mzbp_binary_journal *journal, const char *classname);
struct mzbp_binary_journal *mzbp_binary_journal_get(struct mzbp_binary_journal *journal);
void mzbp_binary_journal_put(struct mzbp_binary_journal *journal);
void mzbp_binary_journal_rawdata_logout(struct mzbp_binary_format *format, const char *classname,
					struct mzbp_binary_journal_rawdata *rawdata);

int mzbp_trigger_event(const char *eventname, const char *default_logger);
struct mzbp_trigger_mgr *alloc_mzbp_trigger_mgr(void);
void mzbp_trigger_mgr_put(struct mzbp_trigger_mgr *mgr);
struct mzbp_trigger_mgr *mzbp_trigger_mgr_get(struct mzbp_trigger_mgr *mgr);
int mzbp_trigger_mgr_prealloc(struct mzbp_trigger_mgr *mgr);
int mzbp_trigger_mgr_trigger_event(struct mzbp_trigger_mgr *mgr, const char *eventname,
				   size_t eventname_size, const char *default_logger,
				   size_t default_logger_size);
struct mzbp_trigger_event *mzbp_trigger_event_get(struct mzbp_trigger_event *event);
struct mzbp_trigger_event *mzbp_trigger_mgr_get_event(struct mzbp_trigger_mgr *mgr);
void mzbp_trigger_event_put(struct mzbp_trigger_event *event);
int mzbp_trigger_mgr_event_ready(struct mzbp_trigger_mgr *mgr);
int mzbp_trigger_mgr_set_on_insert_event(struct mzbp_trigger_mgr *mgr,
					 on_insert_event_callback on_insert_event, void *param);
const char *mzbp_trigger_event_name(struct mzbp_trigger_event *event);
const char *mzbp_trigger_event_logger(struct mzbp_trigger_event *event);

struct mzbp_repeat_timer *alloc_mzbp_repeat_timer(mzbp_repeat_timer_callback_t callback,
						  uint32_t repeat_ms, const char *name, void *param);
void free_mzbp_repeat_timer(struct mzbp_repeat_timer *timer);

#endif /* __MZBP_H__ */
