// SPDX-License-Identifier: GPL-2.0
/*
 * Meizu binary print (mzbp) logger, journal, trigger and char devices.
 *
 * Reconstructed from the M2461 vendor_dlkm mzbp.ko (no source available).
 */

#include "mzbp.h"

#define MZBP_LOGGER_MISC_NAME	"mzbp_logger"
#define MZBP_TRIGGER_MISC_NAME	"mzbp_trigger"

#define MZBP_TRIGGER_IOCTL	0x40181907

#define MZBP_IOCTL_FORMAT_START	0x40081908
#define MZBP_IOCTL_FORMAT_NEXT	0x40081909
#define MZBP_IOCTL_FORMAT_STOP	0x4008190a
#define MZBP_IOCTL_LISTEN	0x4008190b
#define MZBP_IOCTL_UNLISTEN	0x4008190c
#define MZBP_IOCTL_SELECT_JOURNAL 0x40101904
#define MZBP_IOCTL_JOURNAL_NEXT	0x40101905
#define MZBP_IOCTL_JOURNAL_STOP	0x40101906
#define MZBP_IOCTL_LOGGER_START	0x40181901
#define MZBP_IOCTL_LOGGER_NEXT	0x40181902
#define MZBP_IOCTL_LOGGER_STOP	0x40181903

static struct mzbp_trigger_driver gtrigger;
static struct mzbp_logger_mgr *g_logger_mgr;
static struct mzbp_binary_format_mgr *g_format_mgr;

static int mzbp_logger_fops_open(struct inode *inode, struct file *filp);
static int mzbp_logger_fops_release(struct inode *inode, struct file *filp);
static ssize_t mzbp_logger_fops_read(struct file *filp, char __user *ubuf,
				     size_t len, loff_t *offset);
static unsigned int mzbp_logger_fops_poll(struct file *filp,
					  struct poll_table_struct *wait);
static long mzbp_logger_fops_ioctl(struct file *filp, unsigned int cmd,
				   unsigned long param);

static int mzbp_trigger_fops_open(struct inode *inode, struct file *filp);
static int mzbp_trigger_fops_release(struct inode *inode, struct file *filp);
static ssize_t mzbp_trigger_fops_read(struct file *filp, char __user *ubuf,
				      size_t len, loff_t *offset);
static unsigned int mzbp_trigger_fops_poll(struct file *filp,
					   struct poll_table_struct *wait);
static long mzbp_trigger_fops_ioctl(struct file *filp, unsigned int cmd,
				    unsigned long param);

static const struct file_operations mzbp_logger_fops = {
	.owner = THIS_MODULE,
	.read = mzbp_logger_fops_read,
	.poll = mzbp_logger_fops_poll,
	.unlocked_ioctl = mzbp_logger_fops_ioctl,
	.open = mzbp_logger_fops_open,
	.release = mzbp_logger_fops_release,
};

static const struct file_operations mzbp_trigger_fops = {
	.owner = THIS_MODULE,
	.read = mzbp_trigger_fops_read,
	.poll = mzbp_trigger_fops_poll,
	.unlocked_ioctl = mzbp_trigger_fops_ioctl,
	.open = mzbp_trigger_fops_open,
	.release = mzbp_trigger_fops_release,
};

static struct miscdevice mzbp_logger_miscdevice = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = MZBP_LOGGER_MISC_NAME,
	.fops = &mzbp_logger_fops,
};

static struct miscdevice mzbp_trigger_miscdevice = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = MZBP_TRIGGER_MISC_NAME,
	.fops = &mzbp_trigger_fops,
};

/* ------------------------------------------------------------------ */
/* repeat timer                                                        */
/* ------------------------------------------------------------------ */

static int __mzbp_thread_routine(void *param)
{
	struct mzbp_thread *thread = param;

	thread->routine(thread->param);
	return 0;
}

static void __mzbp_repeat_timer_routine(void *param)
{
	struct mzbp_repeat_timer *timer = param;
	struct mzbp_thread *thread = &timer->thread;
	unsigned long jiffies;

	while (!kthread_should_stop()) {
		timer->repeat_cnt++;
		timer->callback(timer, timer->private_data);

		jiffies = __msecs_to_jiffies(timer->repeat_ms);
		if (kthread_should_stop())
			break;
		if (!jiffies)
			continue;

		wait_event_interruptible_timeout(thread->waitq,
						 kthread_should_stop(), jiffies);
	}
}

struct mzbp_repeat_timer *alloc_mzbp_repeat_timer(mzbp_repeat_timer_callback_t callback,
						  uint32_t repeat_ms, const char *name, void *param)
{
	struct mzbp_repeat_timer *timer;
	struct task_struct *task;

	timer = kmalloc(sizeof(*timer), GFP_KERNEL);
	if (!timer) {
		pr_err("%s: alloc memory failed.\n", __func__);
		return NULL;
	}

	timer->repeat_ms = repeat_ms;
	timer->repeat_cnt = 0;
	timer->private_data = param;
	timer->callback = callback;
	timer->thread.param = timer;
	init_waitqueue_head(&timer->thread.waitq);
	timer->thread.routine = __mzbp_repeat_timer_routine;

	task = kthread_create_on_node(__mzbp_thread_routine,
				      &timer->thread, -1, name ? name : "mzbp_timer");
	timer->thread.task = task;
	if (!IS_ERR_OR_NULL(task)) {
		wake_up_process(task);
	} else {
		kfree(timer);
		timer = NULL;
	}

	return timer;
}

void free_mzbp_repeat_timer(struct mzbp_repeat_timer *timer)
{
	__wake_up(&timer->thread.waitq, TASK_NORMAL, 1, NULL);
	kthread_stop(timer->thread.task);
	timer->thread.task = NULL;
	kfree(timer);
}

static void __mzbp_logger_repeat_timer_routine(struct mzbp_repeat_timer *timer,
					       void *param)
{
	struct mzbp_logger *logger = param;

	logger->desc.repeat_poll(logger, logger->desc.repeat_poll_param);
}

/* ------------------------------------------------------------------ */
/* logger                                                              */
/* ------------------------------------------------------------------ */

struct mzbp_logger *alloc_mzbp_logger(const char *name, struct mzbp_logger_desc *desc)
{
	struct mzbp_logger *logger;
	size_t namelen;
	size_t namesize;

	namelen = strlen(name);
	logger = kmalloc(namelen + sizeof(*logger) + 1, GFP_KERNEL);
	if (!logger) {
		pr_err("%s: alloc memory failed.\n", __func__);
		return NULL;
	}

	memset(logger, 0, sizeof(*logger));

	logger->pool = alloc_mzbp_memory_pool(0x40, 0x400);
	if (!logger->pool) {
		kfree(logger);
		return NULL;
	}

	logger->default_format = mzbp_binary_format_build_by_parameter(logger,
						&default_build_param);
	if (!logger->default_format) {
		free_mzbp_memory_pool(logger->pool);
		kfree(logger);
		return NULL;
	}

	if (desc)
		logger->desc = *desc;

	namesize = namelen + 1;
	logger->rawdata.rawdata_size = sizeof(logger->rawdata) + namesize;
	logger->rawdata.namesize = namesize;
	memcpy(logger->rawdata.name, name, namesize);
	logger->rawdata.name[namelen] = 0;

	kref_init(&logger->reference.kref);
	memset(&logger->callback_list_lock, 0, sizeof(logger->callback_list_lock));
	INIT_LIST_HEAD(&logger->callback_list);
	memset(&logger->journal_list_lock, 0, sizeof(logger->journal_list_lock));
	INIT_LIST_HEAD(&logger->journal_list);
	logger->repeat_timer = NULL;

	if (desc && desc->repeat_poll) {
		logger->repeat_timer = alloc_mzbp_repeat_timer(
				__mzbp_logger_repeat_timer_routine,
				desc->repeat_ms, name, logger);
		if (!logger->repeat_timer) {
			mzbp_binary_format_put(logger->default_format);
			free_mzbp_memory_pool(logger->pool);
			kfree(logger);
			return NULL;
		}
	}

	{
		struct mzbp_logger_mgr *mgr;
		int ret;

		mgr = mzbp_logger_mgr_get_instance();
		ret = mzbp_logger_mgr_register_logger(mgr, logger);
		mzbp_logger_mgr_put(mgr);
		if (ret < 0) {
			if (logger->repeat_timer)
				free_mzbp_repeat_timer(logger->repeat_timer);
			mzbp_binary_format_put(logger->default_format);
			free_mzbp_memory_pool(logger->pool);
			kfree(logger);
			return NULL;
		}
	}

	return logger;
}

struct mzbp_logger_rawdata *mzbp_logger_rawdata(struct mzbp_logger *logger)
{
	return &logger->rawdata;
}

int mzbp_logger_serialize(struct mzbp_logger *logger, char *outbuf, const size_t outbuf_size)
{
	if (sizeof(logger->rawdata) + logger->rawdata.namesize > outbuf_size)
		return -EINVAL;

	memcpy(outbuf, &logger->rawdata,
	       sizeof(logger->rawdata) + logger->rawdata.namesize);
	return 0;
}

static void mzbp_logger_release(struct kref *kref)
{
	struct mzbp_logger *logger = container_of(kref, struct mzbp_logger,
						  reference.kref);
	struct mzbp_binary_journal *journal, *tmp;

	list_for_each_entry_safe(journal, tmp, &logger->journal_list, list) {
		list_del(&journal->list);
		mzbp_binary_journal_put(journal);
	}

	if (logger->repeat_timer)
		free_mzbp_repeat_timer(logger->repeat_timer);
	mzbp_binary_format_put(logger->default_format);
	free_mzbp_memory_pool(logger->pool);
	kfree(logger);
}

void mzbp_logger_put(struct mzbp_logger *logger)
{
	BUG_ON(preempt_count());
	kref_put(&logger->reference.kref, mzbp_logger_release);
}

int mzbp_logger_insert_journal(struct mzbp_logger *logger,
			       struct mzbp_binary_journal *journal)
{
	struct mzbp_logger_callback *callback;
	unsigned long flags;

	mzbp_binary_journal_get(journal);

	spin_lock_irqsave(&logger->journal_list_lock.mtx, flags);
	list_add_tail(&journal->list, &logger->journal_list);
	spin_unlock_irqrestore(&logger->journal_list_lock.mtx, flags);

	spin_lock_irqsave(&logger->callback_list_lock.mtx, flags);
	list_for_each_entry(callback, &logger->callback_list, list)
		callback->on_insert_callback(logger, journal,
					     callback->on_insert_callback_param);
	spin_unlock_irqrestore(&logger->callback_list_lock.mtx, flags);

	return 0;
}

int mzbp_logger_register_callback(struct mzbp_logger *logger,
				  struct mzbp_logger_callback *callback)
{
	unsigned long flags;

	spin_lock_irqsave(&logger->callback_list_lock.mtx, flags);
	list_add(&callback->list, &logger->callback_list);
	spin_unlock_irqrestore(&logger->callback_list_lock.mtx, flags);

	return 0;
}

int mzbp_logger_unregister_callback(struct mzbp_logger *logger,
				    struct mzbp_logger_callback *callback)
{
	unsigned long flags;

	spin_lock_irqsave(&logger->callback_list_lock.mtx, flags);
	list_del(&callback->list);
	spin_unlock_irqrestore(&logger->callback_list_lock.mtx, flags);

	return 0;
}

void *mzbp_logger_alloc_memory(struct mzbp_logger *logger, const size_t size)
{
	struct mzbp_binary_journal *journal;
	void *mem;
	unsigned long flags;

	mem = mzbp_memory_pool_alloc_memory(logger->pool, size);
	if (mem)
		return mem;

	for (;;) {
		spin_lock_irqsave(&logger->journal_list_lock.mtx, flags);
		if (list_empty(&logger->journal_list)) {
			spin_unlock_irqrestore(&logger->journal_list_lock.mtx, flags);
			return NULL;
		}
		journal = list_first_entry(&logger->journal_list,
					   struct mzbp_binary_journal, list);
		list_del(&journal->list);
		INIT_LIST_HEAD(&journal->list);
		spin_unlock_irqrestore(&logger->journal_list_lock.mtx, flags);

		mzbp_binary_journal_put(journal);

		mem = mzbp_memory_pool_alloc_memory(logger->pool, size);
		if (mem)
			return mem;
	}
}

void mzbp_logger_free_memory(struct mzbp_logger *logger, void *pt)
{
	mzbp_memory_pool_free_memory(logger->pool, pt);
}

int mzbp_printf(struct mzbp_logger *logger, const char *format, ...)
{
	char buf[200];
	va_list args;
	int ret;

	memset(buf, 0, sizeof(buf));
	va_start(args, format);
	ret = vsnprintf(buf, sizeof(buf), format, args);
	va_end(args);

	if (ret >= sizeof(buf)) {
		pr_err("%s: The format was too large..\n", __func__);
		return -EINVAL;
	}

	ret = mzbp_binary_print(logger, logger->default_format, buf);
	return ret;
}

int mzbp_binary_print(struct mzbp_logger *logger, struct mzbp_binary_format *format, ...)
{
	struct mzbp_binary_journal *journal;
	va_list args;
	int ret;

	va_start(args, format);
	journal = alloc_mzbp_binary_journal(logger, format, args);
	if (!journal) {
		va_end(args);
		return -ENOMEM;
	}
	ret = mzbp_binary_journal_print(journal, args);
	va_end(args);

	if ((format->flags & 1) || logger->desc.flags_print_to_logbuf)
		mzbp_binary_journal_logout(journal, logger->rawdata.name);

	mzbp_logger_insert_journal(logger, journal);
	mzbp_binary_journal_put(journal);

	return ret;
}

void mzbp_logger_iterator_start(struct mzbp_logger *logger,
				struct mzbp_logger_iterator *iterator)
{
	kref_get(&logger->reference.kref);
	iterator->logger = logger;
	iterator->pos = NULL;
}

struct mzbp_binary_journal *mzbp_logger_iterator_next(struct mzbp_logger_iterator *iterator,
						      struct mzbp_binary_journal **out)
{
	struct mzbp_logger *logger = iterator->logger;
	struct mzbp_binary_journal *old, *new;
	unsigned long flags;

	spin_lock_irqsave(&logger->journal_list_lock.mtx, flags);
	old = iterator->pos;
	if (old) {
		if (old->list.next == &logger->journal_list) {
			iterator->pos = NULL;
			spin_unlock_irqrestore(&logger->journal_list_lock.mtx, flags);
			mzbp_binary_journal_put(old);
			return NULL;
		}
		new = list_entry(old->list.next, struct mzbp_binary_journal, list);
		mzbp_binary_journal_get(new);
		iterator->pos = new;
		spin_unlock_irqrestore(&logger->journal_list_lock.mtx, flags);
		mzbp_binary_journal_put(old);
		if (out)
			*out = new;
		return new;
	}

	if (list_empty(&logger->journal_list)) {
		spin_unlock_irqrestore(&logger->journal_list_lock.mtx, flags);
		return NULL;
	}
	new = list_first_entry(&logger->journal_list, struct mzbp_binary_journal, list);
	mzbp_binary_journal_get(new);
	iterator->pos = new;
	spin_unlock_irqrestore(&logger->journal_list_lock.mtx, flags);
	if (out)
		*out = new;

	return new;
}

int mzbp_logger_iterator_has_next(struct mzbp_logger_iterator *iterator)
{
	struct mzbp_logger *logger = iterator->logger;
	struct mzbp_binary_journal *pos;
	unsigned long flags;
	int ret;

	spin_lock_irqsave(&logger->journal_list_lock.mtx, flags);
	pos = iterator->pos;
	if (pos) {
		if (pos->list.next == &logger->journal_list)
			ret = 0;
		else
			ret = 1;
	} else {
		ret = !list_empty(&logger->journal_list);
	}
	spin_unlock_irqrestore(&logger->journal_list_lock.mtx, flags);

	return ret;
}

void mzbp_logger_iterator_end(struct mzbp_logger_iterator *iterator)
{
	if (iterator->pos)
		mzbp_binary_journal_put(iterator->pos);
	iterator->pos = NULL;

	mzbp_logger_put(iterator->logger);
	iterator->logger = NULL;
}

/* ------------------------------------------------------------------ */
/* journal                                                             */
/* ------------------------------------------------------------------ */

struct mzbp_binary_journal *alloc_mzbp_binary_journal(struct mzbp_logger *logger,
						      struct mzbp_binary_format *format,
						      va_list args)
{
	struct mzbp_binary_journal *journal;
	size_t total = format->stringoff;
	size_t i;

	if (format->has_string && format->entry_used_size) {
		va_list aq;

		va_copy(aq, args);
		for (i = 0; i < format->entry_used_size; i++) {
			switch (format->entrys[i].type) {
			case MZBP_DATA_TYPE_UINT32:
				(void)va_arg(aq, uint32_t);
				break;
			case MZBP_DATA_TYPE_INT32:
				(void)va_arg(aq, int32_t);
				break;
			case MZBP_DATA_TYPE_UINT64:
				(void)va_arg(aq, uint64_t);
				break;
			case MZBP_DATA_TYPE_INT64:
				(void)va_arg(aq, int64_t);
				break;
			case MZBP_DATA_TYPE_STRING:
				total += strlen(va_arg(aq, char *)) + 1;
				break;
			default:
				va_end(aq);
				pr_err("%s: The data type %d was not supported..\n",
				       __func__, format->entrys[i].type);
				return NULL;
			}
		}
		va_end(aq);
	}

	if (!total)
		return NULL;

	journal = mzbp_logger_alloc_memory(logger,
			total + sizeof(struct mzbp_binary_journal));
	if (!journal)
		return NULL;

	journal->format = format;
	journal->logger = logger;
	kref_init(&journal->reference.kref);
	journal->rawdata.rawdata_size = total + sizeof(journal->rawdata);
	journal->rawdata.boottime_ms = (uint64_t)ktime_get_boottime() / 1000000;
	journal->rawdata.format_mzid = format->mzid;

	return journal;
}

int mzbp_binary_journal_print(struct mzbp_binary_journal *journal, va_list args)
{
	struct mzbp_binary_format *format = journal->format;
	size_t stringoff = format->stringoff;
	size_t i;

	for (i = 0; i < format->entry_used_size; i++) {
		struct mzbp_binary_format_entry *entry = &format->entrys[i];
		char *buf = journal->rawdata.journal_buf;

		switch (entry->type) {
		case MZBP_DATA_TYPE_UINT32:
			*(uint32_t *)(buf + entry->dataoff) = va_arg(args, uint32_t);
			break;
		case MZBP_DATA_TYPE_INT32:
			*(int32_t *)(buf + entry->dataoff) = va_arg(args, int32_t);
			break;
		case MZBP_DATA_TYPE_UINT64:
			*(uint64_t *)(buf + entry->dataoff) = va_arg(args, uint64_t);
			break;
		case MZBP_DATA_TYPE_INT64:
			*(int64_t *)(buf + entry->dataoff) = va_arg(args, int64_t);
			break;
		case MZBP_DATA_TYPE_STRING: {
			char *s = va_arg(args, char *);
			size_t len = strlen(s) + 1;

			*(uint32_t *)(buf + entry->dataoff) = (uint32_t)stringoff;
			memcpy(buf + stringoff, s, len);
			stringoff += len;
			break;
		}
		default:
			return -EINVAL;
		}
	}

	return 0;
}

void mzbp_binary_journal_logout(struct mzbp_binary_journal *journal, const char *classname)
{
	mzbp_binary_journal_rawdata_logout(journal->format, classname,
					   &journal->rawdata);
}

struct mzbp_binary_journal *mzbp_binary_journal_get(struct mzbp_binary_journal *journal)
{
	kref_get(&journal->reference.kref);
	return journal;
}

static void mzbp_binary_journal_release(struct kref *kref)
{
	struct mzbp_binary_journal *journal = container_of(kref,
			struct mzbp_binary_journal, reference.kref);

	mzbp_logger_free_memory(journal->logger, journal);
}

void mzbp_binary_journal_put(struct mzbp_binary_journal *journal)
{
	kref_put(&journal->reference.kref, mzbp_binary_journal_release);
}

void mzbp_binary_journal_rawdata_logout(struct mzbp_binary_format *format,
					const char *classname,
					struct mzbp_binary_journal_rawdata *rawdata)
{
	char buf[300];
	size_t remaining = sizeof(buf);
	size_t i;
	uint64_t ms;
	uint64_t sec;

	memset(buf, 0, sizeof(buf));

	for (i = 0; i < format->entry_used_size; i++) {
		struct mzbp_binary_format_entry *entry = &format->entrys[i];
		char *journal_buf = rawdata->journal_buf;
		int n;

		switch (entry->type) {
		case MZBP_DATA_TYPE_UINT32:
			n = snprintf(buf + (sizeof(buf) - remaining), remaining,
				     "<%s=%u>", entry->name,
				     *(uint32_t *)(journal_buf + entry->dataoff));
			break;
		case MZBP_DATA_TYPE_INT32:
			n = snprintf(buf + (sizeof(buf) - remaining), remaining,
				     "<%s=%d>", entry->name,
				     *(int32_t *)(journal_buf + entry->dataoff));
			break;
		case MZBP_DATA_TYPE_UINT64:
			n = snprintf(buf + (sizeof(buf) - remaining), remaining,
				     "<%s=%llu>", entry->name,
				     *(uint64_t *)(journal_buf + entry->dataoff));
			break;
		case MZBP_DATA_TYPE_INT64:
			n = snprintf(buf + (sizeof(buf) - remaining), remaining,
				     "<%s=%lld>", entry->name,
				     *(int64_t *)(journal_buf + entry->dataoff));
			break;
		case MZBP_DATA_TYPE_STRING: {
			uint32_t off = *(uint32_t *)(journal_buf + entry->dataoff);

			n = snprintf(buf + (sizeof(buf) - remaining), remaining,
				     "<%s=%s>", entry->name, journal_buf + off);
			break;
		}
		default:
			return;
		}

		if (n <= 0 || (size_t)n >= remaining) {
			pr_err("%s: the outdata length was mistake..\n", __func__);
			return;
		}
		remaining -= n;
	}

	ms = rawdata->boottime_ms;
	sec = ms / 1000;
	ms = ms % 1000;
	pr_info("[%lu.%.3lu][%s]%s.\n", (unsigned long)sec,
		(unsigned long)ms, classname, buf);
}

/* ------------------------------------------------------------------ */
/* trigger                                                             */
/* ------------------------------------------------------------------ */

int mzbp_trigger_event(const char *eventname, const char *default_logger)
{
	struct mzbp_trigger_mgr *mgr;
	size_t eventname_size;
	size_t default_logger_size;
	int ret;

	mgr = mzbp_trigger_mgr_get_instance();
	eventname_size = strlen(eventname) + 1;
	default_logger_size = default_logger ? strlen(default_logger) + 1 : 0;

	ret = mzbp_trigger_mgr_trigger_event(mgr, eventname, eventname_size,
					     default_logger, default_logger_size);
	mzbp_trigger_mgr_put(mgr);

	return ret;
}

struct mzbp_trigger_mgr *alloc_mzbp_trigger_mgr(void)
{
	struct mzbp_trigger_mgr *mgr;

	mgr = kmalloc(sizeof(*mgr), GFP_KERNEL);
	if (!mgr) {
		pr_err("%s: alloc memory failed.\n", __func__);
		return NULL;
	}
	memset(mgr, 0, sizeof(*mgr));

	if (open_mzbp_mzid_allocator(&mgr->idpool) < 0) {
		kfree(mgr);
		return NULL;
	}

	mgr->flags = 0;
	kref_init(&mgr->reference.kref);
	mgr->events_free_pool_size = 0;
	memset(&mgr->events_free_pool_lock, 0, sizeof(mgr->events_free_pool_lock));
	INIT_LIST_HEAD(&mgr->events_free_pool);
	memset(&mgr->events_lock, 0, sizeof(mgr->events_lock));
	INIT_LIST_HEAD(&mgr->events);
	mgr->event_size = 0;

	return mgr;
}

static void mzbp_trigger_mgr_release(struct kref *kref)
{
	struct mzbp_trigger_mgr *mgr = container_of(kref, struct mzbp_trigger_mgr,
						    reference.kref);
	struct mzbp_trigger_event *event, *tmp;

	list_for_each_entry_safe(event, tmp, &mgr->events, list) {
		list_del(&event->list);
		mzbp_trigger_event_put(event);
	}
	list_for_each_entry_safe(event, tmp, &mgr->events_free_pool, list) {
		list_del(&event->list);
		kfree(event);
	}

	close_mzbp_mzid_allocator(&mgr->idpool);
	kfree(mgr);
}

void mzbp_trigger_mgr_put(struct mzbp_trigger_mgr *mgr)
{
	kref_put(&mgr->reference.kref, mzbp_trigger_mgr_release);
}

struct mzbp_trigger_mgr *mzbp_trigger_mgr_get(struct mzbp_trigger_mgr *mgr)
{
	kref_get(&mgr->reference.kref);
	return mgr;
}

int mzbp_trigger_mgr_prealloc(struct mzbp_trigger_mgr *mgr)
{
	int i;

	for (i = 0; i < 10; i++) {
		struct mzbp_trigger_event *event;
		unsigned long flags;

		event = kmalloc(0x98, GFP_KERNEL);
		if (!event) {
			pr_err("%s: alloc memory faile..\n", __func__);
			continue;
		}
		memset(event, 0, 0x90);
		event->mgr = mgr;
		event->flags = 1;

		spin_lock_irqsave(&mgr->events_free_pool_lock.mtx, flags);
		list_add_tail(&event->list, &mgr->events_free_pool);
		spin_unlock_irqrestore(&mgr->events_free_pool_lock.mtx, flags);
	}

	mgr->flags = 1;

	return 0;
}

int mzbp_trigger_mgr_trigger_event(struct mzbp_trigger_mgr *mgr, const char *eventname,
				   size_t eventname_size, const char *default_logger,
				   size_t default_logger_size)
{
	struct mzbp_trigger_event *event = NULL;
	size_t total = eventname_size + default_logger_size;
	unsigned long flags;

	if (total <= 0x50) {
		spin_lock_irqsave(&mgr->events_free_pool_lock.mtx, flags);
		if (!list_empty(&mgr->events_free_pool)) {
			event = list_first_entry(&mgr->events_free_pool,
						 struct mzbp_trigger_event, list);
			list_del(&event->list);
		}
		spin_unlock_irqrestore(&mgr->events_free_pool_lock.mtx, flags);
	}

	if (!event) {
		event = kmalloc(total + sizeof(*event), GFP_KERNEL);
		if (!event) {
			pr_err("%s: alloc memory failed.\n", __func__);
			return -ENOMEM;
		}
		event->mgr = mgr;
		event->flags = 0;
	}

	event->mzid = mzbp_mzid_allocator_alloc_mzid(&mgr->idpool);
	kref_init(&event->reference.kref);
	event->rawdata_size = total + sizeof(event->rawdata);
	event->rawdata.boottime_ms = (uint64_t)ktime_get_boottime() / 1000000;
	event->rawdata.eventname_size = eventname_size;
	event->rawdata.default_logger_size = default_logger_size;
	memcpy(event->rawdata.eventbuf, eventname, eventname_size);
	memcpy(event->rawdata.eventbuf + eventname_size, default_logger,
	       default_logger_size);

	kref_get(&event->reference.kref);

	spin_lock_irqsave(&mgr->events_lock.mtx, flags);
	list_add_tail(&event->list, &mgr->events);
	mgr->event_size++;
	spin_unlock_irqrestore(&mgr->events_lock.mtx, flags);

	if (mgr->event_size >= 1001) {
		struct mzbp_trigger_event *old = NULL;

		spin_lock_irqsave(&mgr->events_lock.mtx, flags);
		if (!list_empty(&mgr->events)) {
			old = list_first_entry(&mgr->events,
					       struct mzbp_trigger_event, list);
			list_del(&old->list);
			mgr->event_size++;
		}
		spin_unlock_irqrestore(&mgr->events_lock.mtx, flags);
		if (old)
			mzbp_trigger_event_put(old);
	}

	if (mgr->callback.on_insert_event)
		mgr->callback.on_insert_event(mgr, event,
					      mgr->callback.on_insert_event_param);

	mzbp_trigger_event_put(event);

	return 0;
}

struct mzbp_trigger_event *mzbp_trigger_mgr_get_event(struct mzbp_trigger_mgr *mgr)
{
	struct mzbp_trigger_event *event = NULL;
	unsigned long flags;

	spin_lock_irqsave(&mgr->events_lock.mtx, flags);
	if (!list_empty(&mgr->events)) {
		event = list_first_entry(&mgr->events, struct mzbp_trigger_event, list);
		list_del(&event->list);
		mgr->event_size++;
	}
	spin_unlock_irqrestore(&mgr->events_lock.mtx, flags);

	return event;
}

struct mzbp_trigger_event *mzbp_trigger_event_get(struct mzbp_trigger_event *event)
{
	kref_get(&event->reference.kref);
	return event;
}

static void mzbp_trigger_event_release(struct kref *kref)
{
	struct mzbp_trigger_event *event = container_of(kref,
			struct mzbp_trigger_event, reference.kref);

	if (event->flags & 1) {
		struct mzbp_trigger_mgr *mgr = event->mgr;
		unsigned long flags;

		spin_lock_irqsave(&mgr->events_free_pool_lock.mtx, flags);
		if (mgr->flags & 1) {
			list_add_tail(&event->list, &mgr->events_free_pool);
			spin_unlock_irqrestore(&mgr->events_free_pool_lock.mtx, flags);
			return;
		}
		spin_unlock_irqrestore(&mgr->events_free_pool_lock.mtx, flags);
	}

	kfree(event);
}

void mzbp_trigger_event_put(struct mzbp_trigger_event *event)
{
	kref_put(&event->reference.kref, mzbp_trigger_event_release);
}

int mzbp_trigger_mgr_event_ready(struct mzbp_trigger_mgr *mgr)
{
	return !list_empty(&mgr->events);
}

int mzbp_trigger_mgr_set_on_insert_event(struct mzbp_trigger_mgr *mgr,
					 on_insert_event_callback on_insert_event,
					 void *param)
{
	if (mgr->callback.on_insert_event) {
		pr_err("%s: The event was registered..\n", __func__);
		return -EBUSY;
	}

	mgr->callback.on_insert_event = on_insert_event;
	mgr->callback.on_insert_event_param = param;

	return 0;
}

const char *mzbp_trigger_event_name(struct mzbp_trigger_event *event)
{
	return event->rawdata.eventbuf;
}

const char *mzbp_trigger_event_logger(struct mzbp_trigger_event *event)
{
	return event->rawdata.eventbuf + event->rawdata.eventname_size;
}

static void mzbp_on_insert_event_callback(struct mzbp_trigger_mgr *mgr,
					  struct mzbp_trigger_event *event,
					  void *param)
{
	pr_info("%s: name:%s, logger:%s.\n", __func__,
		mzbp_trigger_event_name(event), mzbp_trigger_event_logger(event));
	__wake_up(&gtrigger.waitqueue, TASK_NORMAL, 1, NULL);
}

/* ------------------------------------------------------------------ */
/* trigger char device                                                 */
/* ------------------------------------------------------------------ */

static int mzbp_trigger_fops_open(struct inode *inode, struct file *filp)
{
	struct mzbp_trigger_user *user;

	user = kmalloc(sizeof(*user), GFP_KERNEL);
	if (!user) {
		pr_err("%s: alloc memory failed.\n", __func__);
		return -ENOMEM;
	}

	mutex_init(&user->event_mtx.mtx);
	user->event = NULL;
	filp->private_data = user;

	return 0;
}

static int mzbp_trigger_fops_release(struct inode *inode, struct file *filp)
{
	struct mzbp_trigger_user *user = filp->private_data;

	kfree(user);
	return 0;
}

static ssize_t mzbp_trigger_fops_read(struct file *filp, char __user *ubuf,
				      size_t len, loff_t *offset)
{
	return 0;
}

static unsigned int mzbp_trigger_fops_poll(struct file *filp,
					   struct poll_table_struct *wait)
{
	poll_wait(filp, &gtrigger.waitqueue, wait);
	return mzbp_trigger_mgr_event_ready(gtrigger.trigger_mgr) ? 1 : 0;
}

static long mzbp_trigger_fops_ioctl(struct file *filp, unsigned int cmd,
				    unsigned long param)
{
	struct mzbp_trigger_user *user = filp->private_data;
	struct mzbp_trigger_event *event;
	uint64_t event_size, user_size;
	long ret = 0;

	if (cmd != MZBP_TRIGGER_IOCTL) {
		pr_err("%s: The ioctl %u was not supported..\n", __func__, cmd);
		return -EINVAL;
	}

	if (copy_from_user(&user_size, (void __user *)param, sizeof(user_size)))
		return -EINVAL;

	mutex_lock(&user->event_mtx.mtx);
	event = user->event;
	if (event)
		user->event = NULL;
	else
		event = mzbp_trigger_mgr_get_event(gtrigger.trigger_mgr);
	if (!event) {
		mutex_unlock(&user->event_mtx.mtx);
		return -ENODEV;
	}

	event_size = event->rawdata_size;
	if (copy_to_user((void __user *)param, &event_size, sizeof(event_size))) {
		ret = -EINVAL;
		goto out;
	}

	if (user_size < event_size) {
		ret = -ENOSPC;
		goto out;
	}

	if (copy_to_user((void __user *)(param + 8), &event->rawdata, event_size)) {
		ret = -EINVAL;
		goto out;
	}

out:
	user->event = event;
	mutex_unlock(&user->event_mtx.mtx);

	return ret;
}

/* ------------------------------------------------------------------ */
/* logger char device                                                  */
/* ------------------------------------------------------------------ */

static int mzbp_logger_fops_open(struct inode *inode, struct file *filp)
{
	struct mzbp_logger_user *user;

	user = kmalloc(sizeof(*user), GFP_KERNEL);
	if (!user) {
		pr_err("%s: alloc memory failed.\n", __func__);
		return -ENOMEM;
	}

	user->logger_iterator_status = MZBP_ITERATOR_STATUS_ENDED;
	mutex_init(&user->logger_iterator_mtx.mtx);
	user->logger = NULL;

	user->journal_iterator_status = MZBP_ITERATOR_STATUS_ENDED;
	mutex_init(&user->journal_iterator_mtx.mtx);
	user->journal_logger = NULL;
	user->journal = NULL;

	user->format_iterator_status = MZBP_ITERATOR_STATUS_ENDED;
	mutex_init(&user->format_iterator_mtx.mtx);
	user->format = NULL;

	mutex_init(&user->callback_mutex.mtx);
	INIT_LIST_HEAD(&user->callback_list);
	init_waitqueue_head(&user->waitqueue);

	filp->private_data = user;

	return 0;
}

static int mzbp_logger_fops_release(struct inode *inode, struct file *filp)
{
	struct mzbp_logger_user *user = filp->private_data;
	struct mzbp_logger_user_callback *callback, *tmp;

	mutex_lock(&user->logger_iterator_mtx.mtx);
	if (user->logger_iterator_status == MZBP_ITERATOR_STATUS_STARTED) {
		mzbp_logger_mgr_iterator_end(&user->logger_iterator);
		user->logger = NULL;
		user->logger_iterator_status = MZBP_ITERATOR_STATUS_ENDED;
	}
	mutex_unlock(&user->logger_iterator_mtx.mtx);

	mutex_lock(&user->journal_iterator_mtx.mtx);
	if (user->journal_iterator_status == MZBP_ITERATOR_STATUS_STARTED) {
		mzbp_logger_iterator_end(&user->journal_iterator);
		user->journal = NULL;
		if (user->journal_logger) {
			mzbp_logger_put(user->journal_logger);
			user->journal_logger = NULL;
		}
		user->journal_iterator_status = MZBP_ITERATOR_STATUS_ENDED;
	}
	mutex_unlock(&user->journal_iterator_mtx.mtx);

	mutex_lock(&user->format_iterator_mtx.mtx);
	if (user->format_iterator_status == MZBP_ITERATOR_STATUS_STARTED) {
		mzbp_binary_format_mgr_iterator_end(&user->format_iterator);
		user->format = NULL;
		user->format_iterator_status = MZBP_ITERATOR_STATUS_ENDED;
	}
	mutex_unlock(&user->format_iterator_mtx.mtx);

	mutex_lock(&user->callback_mutex.mtx);
	list_for_each_entry_safe(callback, tmp, &user->callback_list, list) {
		list_del(&callback->list);
		mzbp_logger_iterator_end(&callback->journal_iterator);
		mzbp_logger_unregister_callback(callback->logger, &callback->callback);
		mzbp_logger_put(callback->logger);
		kfree(callback);
	}
	mutex_unlock(&user->callback_mutex.mtx);

	kfree(user);

	return 0;
}

static ssize_t mzbp_logger_fops_read(struct file *filp, char __user *ubuf,
				     size_t len, loff_t *offset)
{
	return 0;
}

static unsigned int mzbp_logger_fops_poll(struct file *filp,
					  struct poll_table_struct *wait)
{
	struct mzbp_logger_user *user = filp->private_data;
	struct mzbp_logger_user_callback *callback;
	unsigned int ret = 0;

	poll_wait(filp, &user->waitqueue, wait);

	mutex_lock(&user->callback_mutex.mtx);
	list_for_each_entry(callback, &user->callback_list, list) {
		if (mzbp_logger_iterator_has_next(&callback->journal_iterator)) {
			ret = 1;
			break;
		}
	}
	mutex_unlock(&user->callback_mutex.mtx);

	return ret;
}

static void mzbp_logger_insert_callback(struct mzbp_logger *logger,
					struct mzbp_binary_journal *journal,
					void *param)
{
	struct mzbp_logger_user *user = param;

	__wake_up(&user->waitqueue, TASK_NORMAL, 1, NULL);
}

static int mzbp_logger_get_format_locked(struct mzbp_logger_user *user,
					 struct mzbp_binary_format **format)
{
	if (user->format) {
		*format = user->format;
		user->format = NULL;
		return 0;
	}

	*format = mzbp_binary_format_mgr_iterator_next(&user->format_iterator, NULL);
	return *format ? 0 : -ENODEV;
}

static int mzbp_logger_get_journal_locked(struct mzbp_logger_user *user,
					  struct mzbp_binary_journal **journal)
{
	if (user->journal) {
		*journal = user->journal;
		user->journal = NULL;
		return 0;
	}

	*journal = mzbp_logger_iterator_next(&user->journal_iterator, NULL);
	return *journal ? 0 : -ENODEV;
}

static int mzbp_logger_get_logger_locked(struct mzbp_logger_user *user,
					 struct mzbp_logger **logger)
{
	if (user->logger) {
		*logger = user->logger;
		user->logger = NULL;
		return 0;
	}

	*logger = mzbp_logger_mgr_iterator_next(&user->logger_iterator, NULL);
	return *logger ? 0 : -ENODEV;
}

static long mzbp_logger_fops_ioctl(struct file *filp, unsigned int cmd,
				   unsigned long param)
{
	struct mzbp_logger_user *user = filp->private_data;
	uint64_t size, user_size;
	long ret = 0;

	switch (cmd) {
	case MZBP_IOCTL_FORMAT_START:
		if (copy_from_user(&size, (void __user *)param, sizeof(size)))
			return -EINVAL;
		mutex_lock(&user->format_iterator_mtx.mtx);
		if (user->format_iterator_status == MZBP_ITERATOR_STATUS_STARTED)
			mzbp_binary_format_mgr_iterator_end(&user->format_iterator);
		mzbp_binary_format_mgr_iterator_start(g_format_mgr,
						      &user->format_iterator);
		user->format_iterator_status = MZBP_ITERATOR_STATUS_STARTED;
		mutex_unlock(&user->format_iterator_mtx.mtx);
		return 0;

	case MZBP_IOCTL_FORMAT_NEXT: {
		struct mzbp_binary_format *format;
		char stackbuf[0x80];
		char *buf;
		size_t bufsize;
		bool heap = false;

		if (copy_from_user(&user_size, (void __user *)param, sizeof(user_size)))
			return -EINVAL;
		mutex_lock(&user->format_iterator_mtx.mtx);
		if (user->format_iterator_status != MZBP_ITERATOR_STATUS_STARTED) {
			ret = -EINVAL;
			goto fmt_out;
		}
		ret = mzbp_logger_get_format_locked(user, &format);
		if (ret) {
			ret = -ENODEV;
			goto fmt_out;
		}
		bufsize = mzbp_binary_format_serialize_bufsize(format);
		if (bufsize <= sizeof(stackbuf)) {
			buf = stackbuf;
		} else {
			buf = kmalloc(bufsize, GFP_KERNEL);
			heap = true;
		}
		if (!buf) {
			user->format = format;
			ret = -ENOMEM;
			goto fmt_out;
		}
		if (mzbp_binary_format_serialize(format, buf, bufsize) < 0) {
			if (heap)
				kfree(buf);
			user->format = format;
			ret = -EINVAL;
			goto fmt_out;
		}
		size = bufsize;
		if (copy_to_user((void __user *)param, &size, sizeof(size))) {
			if (heap)
				kfree(buf);
			user->format = format;
			ret = -EINVAL;
			goto fmt_out;
		}
		if (user_size < bufsize) {
			if (heap)
				kfree(buf);
			user->format = format;
			ret = -ENOSPC;
			goto fmt_out;
		}
		if (copy_to_user((void __user *)(param + 8), buf, bufsize))
			ret = -EINVAL;
		if (heap)
			kfree(buf);
fmt_out:
		mutex_unlock(&user->format_iterator_mtx.mtx);
		return ret;
	}

	case MZBP_IOCTL_FORMAT_STOP:
		mutex_lock(&user->format_iterator_mtx.mtx);
		if (user->format_iterator_status == MZBP_ITERATOR_STATUS_STARTED) {
			mzbp_binary_format_mgr_iterator_end(&user->format_iterator);
			user->format = NULL;
			user->format_iterator_status = MZBP_ITERATOR_STATUS_ENDED;
		}
		mutex_unlock(&user->format_iterator_mtx.mtx);
		return 0;

	case MZBP_IOCTL_LISTEN: {
		struct mzbp_logger_user_callback *callback, *pos;
		mzid_t mzid;

		if (copy_from_user(&mzid, (void __user *)param, sizeof(mzid)))
			return -EINVAL;

		callback = kmalloc(sizeof(*callback), GFP_KERNEL);
		if (!callback)
			return -ENOMEM;
		callback->logger = mzbp_logger_mgr_get_logger_by_mzid(g_logger_mgr,
								      mzid);
		if (!callback->logger) {
			kfree(callback);
			return -ENODEV;
		}
		callback->callback.on_insert_callback = mzbp_logger_insert_callback;
		callback->callback.on_insert_callback_param = user;
		callback->logger_mzid = mzid;
		callback->journal = NULL;

		mzbp_logger_register_callback(callback->logger, &callback->callback);

		mutex_lock(&user->callback_mutex.mtx);
		list_for_each_entry(pos, &user->callback_list, list) {
			if (pos->logger_mzid.id == mzid.id) {
				mutex_unlock(&user->callback_mutex.mtx);
				mzbp_logger_unregister_callback(callback->logger,
								&callback->callback);
				mzbp_logger_put(callback->logger);
				kfree(callback);
				return -EBUSY;
			}
		}
		mzbp_logger_iterator_start(callback->logger, &callback->journal_iterator);
		list_add_tail(&callback->list, &user->callback_list);
		mutex_unlock(&user->callback_mutex.mtx);
		return 0;
	}

	case MZBP_IOCTL_UNLISTEN: {
		struct mzbp_logger_user_callback *callback, *tmp;
		mzid_t mzid;
		bool found = false;

		if (copy_from_user(&mzid, (void __user *)param, sizeof(mzid)))
			return -EINVAL;

		mutex_lock(&user->callback_mutex.mtx);
		list_for_each_entry_safe(callback, tmp, &user->callback_list, list) {
			if (callback->logger_mzid.id == mzid.id) {
				list_del(&callback->list);
				found = true;
				break;
			}
		}
		mutex_unlock(&user->callback_mutex.mtx);

		if (!found)
			return -EINVAL;

		mzbp_logger_iterator_end(&callback->journal_iterator);
		mzbp_logger_unregister_callback(callback->logger, &callback->callback);
		mzbp_logger_put(callback->logger);
		kfree(callback);
		return 0;
	}

	case MZBP_IOCTL_SELECT_JOURNAL: {
		struct mzbp_logger *logger;
		struct mzbp_journal_iterator_exchange req;

		if (copy_from_user(&req, (void __user *)param, sizeof(req)))
			return -EINVAL;

		logger = mzbp_logger_mgr_get_logger_by_mzid(g_logger_mgr, req.mzid);
		if (!logger)
			return -ENODEV;

		mutex_lock(&user->journal_iterator_mtx.mtx);
		if (user->journal_iterator_status == MZBP_ITERATOR_STATUS_STARTED)
			mzbp_logger_iterator_end(&user->journal_iterator);
		if (user->journal_logger)
			mzbp_logger_put(user->journal_logger);
		user->journal_logger = logger;
		user->journal = NULL;
		mzbp_logger_iterator_start(logger, &user->journal_iterator);
		user->journal_iterator_status = MZBP_ITERATOR_STATUS_STARTED;
		mutex_unlock(&user->journal_iterator_mtx.mtx);
		return 0;
	}

	case MZBP_IOCTL_JOURNAL_NEXT: {
		struct mzbp_binary_journal *journal;

		if (copy_from_user(&user_size, (void __user *)param, sizeof(user_size)))
			return -EINVAL;
		mutex_lock(&user->journal_iterator_mtx.mtx);
		if (user->journal_iterator_status != MZBP_ITERATOR_STATUS_STARTED) {
			ret = -EINVAL;
			goto journal_out;
		}
		if (mzbp_logger_get_journal_locked(user, &journal)) {
			ret = -ENODEV;
			goto journal_out;
		}
		size = journal->rawdata.rawdata_size;
		if (copy_to_user((void __user *)param, &size, sizeof(size))) {
			user->journal = journal;
			ret = -EINVAL;
			goto journal_out;
		}
		if (user_size < size) {
			user->journal = journal;
			ret = -ENOSPC;
			goto journal_out;
		}
		if (copy_to_user((void __user *)(param + 8), &journal->rawdata, size)) {
			user->journal = journal;
			ret = -EINVAL;
		}
journal_out:
		mutex_unlock(&user->journal_iterator_mtx.mtx);
		return ret;
	}

	case MZBP_IOCTL_JOURNAL_STOP:
		mutex_lock(&user->journal_iterator_mtx.mtx);
		if (user->journal_iterator_status == MZBP_ITERATOR_STATUS_STARTED) {
			mzbp_logger_iterator_end(&user->journal_iterator);
			user->journal = NULL;
			if (user->journal_logger) {
				mzbp_logger_put(user->journal_logger);
				user->journal_logger = NULL;
			}
			user->journal_iterator_status = MZBP_ITERATOR_STATUS_ENDED;
		}
		mutex_unlock(&user->journal_iterator_mtx.mtx);
		return 0;

	case MZBP_IOCTL_LOGGER_START:
		if (copy_from_user(&size, (void __user *)param, sizeof(size)))
			return -EINVAL;
		mutex_lock(&user->logger_iterator_mtx.mtx);
		if (user->logger_iterator_status == MZBP_ITERATOR_STATUS_STARTED)
			mzbp_logger_mgr_iterator_end(&user->logger_iterator);
		mzbp_logger_mgr_iterator_start(g_logger_mgr, &user->logger_iterator);
		user->logger_iterator_status = MZBP_ITERATOR_STATUS_STARTED;
		mutex_unlock(&user->logger_iterator_mtx.mtx);
		return 0;

	case MZBP_IOCTL_LOGGER_NEXT: {
		struct mzbp_logger *logger;
		struct mzbp_logger_rawdata *rawdata;

		if (copy_from_user(&user_size, (void __user *)param, sizeof(user_size)))
			return -EINVAL;
		mutex_lock(&user->logger_iterator_mtx.mtx);
		if (user->logger_iterator_status != MZBP_ITERATOR_STATUS_STARTED) {
			ret = -EINVAL;
			goto logger_out;
		}
		if (mzbp_logger_get_logger_locked(user, &logger)) {
			ret = -ENODEV;
			goto logger_out;
		}
		rawdata = mzbp_logger_rawdata(logger);
		size = rawdata->rawdata_size;
		if (copy_to_user((void __user *)param, &size, sizeof(size))) {
			user->logger = logger;
			ret = -EINVAL;
			goto logger_out;
		}
		if (user_size < size) {
			user->logger = logger;
			ret = -ENOSPC;
			goto logger_out;
		}
		if (copy_to_user((void __user *)(param + 8), rawdata, size)) {
			user->logger = logger;
			ret = -EINVAL;
		}
logger_out:
		mutex_unlock(&user->logger_iterator_mtx.mtx);
		return ret;
	}

	case MZBP_IOCTL_LOGGER_STOP:
		mutex_lock(&user->logger_iterator_mtx.mtx);
		if (user->logger_iterator_status == MZBP_ITERATOR_STATUS_STARTED) {
			mzbp_logger_mgr_iterator_end(&user->logger_iterator);
			user->logger = NULL;
			user->logger_iterator_status = MZBP_ITERATOR_STATUS_ENDED;
		}
		mutex_unlock(&user->logger_iterator_mtx.mtx);
		return 0;

	default:
		pr_err("%s: The ioctl %u was not supported..\n", __func__, cmd);
		return -EINVAL;
	}
}

/* ------------------------------------------------------------------ */
/* driver init / exit                                                  */
/* ------------------------------------------------------------------ */

int mzbp_logger_driver_init(void)
{
	int ret;

	g_logger_mgr = mzbp_logger_mgr_get_instance();
	if (!g_logger_mgr)
		return -ENOMEM;

	g_format_mgr = mzbp_binary_format_mgr_get_instance();
	if (!g_format_mgr) {
		mzbp_logger_mgr_put(g_logger_mgr);
		return -ENOMEM;
	}

	pr_info("%s: %d.\n", __func__, 599);

	ret = misc_register(&mzbp_logger_miscdevice);
	if (ret < 0) {
		mzbp_binary_format_mgr_put(g_format_mgr);
		mzbp_logger_mgr_put(g_logger_mgr);
	}

	return ret;
}

void mzbp_logger_driver_exit(void)
{
	pr_info("%s: .\n", __func__);
	mzbp_binary_format_mgr_put(g_format_mgr);
	mzbp_logger_mgr_put(g_logger_mgr);
	misc_deregister(&mzbp_logger_miscdevice);
}

int mzbp_trigger_driver_init(void)
{
	int ret;

	init_waitqueue_head(&gtrigger.waitqueue);
	gtrigger.trigger_mgr = mzbp_trigger_mgr_get_instance();
	if (!gtrigger.trigger_mgr)
		return -ENOMEM;

	ret = mzbp_trigger_mgr_set_on_insert_event(gtrigger.trigger_mgr,
						   mzbp_on_insert_event_callback,
						   &gtrigger);
	if (ret < 0) {
		mzbp_trigger_mgr_put(gtrigger.trigger_mgr);
		return ret;
	}

	pr_info("%s: %d.\n", __func__, 172);

	ret = misc_register(&mzbp_trigger_miscdevice);
	if (ret < 0) {
		mzbp_trigger_mgr_put(gtrigger.trigger_mgr);
		return ret;
	}

	return 0;
}

void mzbp_trigger_driver_exit(void)
{
	pr_info("%s: .\n", __func__);
	mzbp_trigger_mgr_put(gtrigger.trigger_mgr);
	misc_deregister(&mzbp_trigger_miscdevice);
}

static int __init mzbp_break_point_init(void)
{
	int ret;

	pr_info("%s: %d.\n", __func__, 24);

	ret = mzbp_logger_driver_init();
	if (ret < 0)
		return ret;

	ret = mzbp_trigger_driver_init();
	if (ret < 0) {
		mzbp_logger_driver_exit();
		free_mzbp_singleton_instance();
		return ret;
	}

	return 0;
}

static void __exit mzbp_break_point_exit(void)
{
	pr_info("%s: .\n", __func__);
	mzbp_trigger_driver_exit();
	mzbp_logger_driver_exit();
	free_mzbp_singleton_instance();
}

module_init(mzbp_break_point_init);
module_exit(mzbp_break_point_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Even<chenyuwen1@meizu.com>");
EXPORT_SYMBOL(alloc_mzbp_logger);
EXPORT_SYMBOL(mzbp_binary_format_build_by_parameter);
EXPORT_SYMBOL(mzbp_binary_format_put);
EXPORT_SYMBOL(mzbp_binary_print);
EXPORT_SYMBOL(mzbp_logger_put);
EXPORT_SYMBOL(mzbp_printf);
EXPORT_SYMBOL(mzbp_trigger_event);
