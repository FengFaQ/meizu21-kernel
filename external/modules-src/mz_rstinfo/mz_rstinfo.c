// SPDX-License-Identifier: GPL-2.0
/*
 * Meizu reset information driver (M2461 / SM8650 pineapple)
 *
 * Reconstructed from the stock vendor_dlkm mz_rstinfo.ko (BTF + disassembly).
 * The reset info, reset counters, reset logs and SSR crash records live in the
 * "rstinfo" partition, accessed through sd_partition_rw() (meizu_private.ko).
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/platform_device.h>
#include <linux/of.h>
#include <linux/kobject.h>
#include <linux/sysfs.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/uaccess.h>
#include <linux/slab.h>
#include <linux/vmalloc.h>
#include <linux/mutex.h>
#include <linux/rtc.h>
#include <linux/time.h>
#include <linux/ktime.h>
#include <linux/delay.h>
#include <linux/string.h>
#include <linux/workqueue.h>
#include <linux/timer.h>
#include <linux/jiffies.h>
#include <linux/utsname.h>
#include <linux/fs.h>
#include <linux/list.h>
#include <linux/kstrtox.h>

#define RSTINFO_NAME		"rstinfo"
#define RSTINFO_HDR_SIZE	0x49d8
#define RSTCNT_TYPE_MAX		7
#define RSTLOG_SLOTS		16
#define RSTLOG_ENTITY_SIZE	0x80000
#define RSTSSR_INFO_SIZE	0x298
#define RSTSSR_HDR_SIZE		0xd90
#define RSTSSR_RECORDS		48
#define RSTSSR_MAX_RECORDS	0x400

#define RSTINFO_MAGIC		0xaeeabced
#define RSTSSR_MAGIC		0x53535243
#define BACKED_RSTINFO		0x55
#define CURRENT_RSTINFO		0xaa
#define PERSISTENT_RAM_SIG	0x43474244

struct rstcnt_entity {
	u8 type;
	u8 subtype;
	u32 index;
	time64_t time;
	char linux_ver[64];
	char android_ver[64];
	char build_time[64];
};

struct rstcnt_header {
	u32 index[RSTCNT_TYPE_MAX];
	u64 rstcnt[RSTCNT_TYPE_MAX];
};

struct ocp_item {
	bool ocp_occurred;
	u8 pmic_index;
	u8 smps_count;
	u8 ldo_count;
	u8 bob_count;
};

struct ocp_info {
	struct ocp_item item[20];
};

struct reset_info {
	u8 backed_rstinfo;
	u8 restart_reason;
	u8 reason;
	u32 warm_reason;
	u32 pon_reason;
	u32 poff_reason;
	u32 gcc_reset_status;
	u32 s3_reset_reason;
	u32 fault_reason;
	u32 on_reason;
	u32 off_reason;
	struct ocp_info ocpinfo;
	char pon_log[1024];
};

struct rstlog_header {
	u32 index;
	u32 logsum;
	u32 length[RSTLOG_SLOTS];
	u32 type[RSTLOG_SLOTS];
	u32 rstcnt_inedx[RSTLOG_SLOTS];
	struct reset_info rstinfo[RSTLOG_SLOTS];
};

struct rstinfo_header {
	u32 magic;
	u32 version;
	u32 blksize;
	u32 rstcnt_offset;
	u32 rstcnt_size;
	u32 rstlog_offset;
	u32 rstlog_size;
	struct rstcnt_header rstcnt_head;
	struct rstlog_header rstlog_head;
	time64_t delt;
	u32 rstssn_offset;
	u32 rstssn_size;
	u32 rstssr_offset;
	u32 rstssr_size;
};

struct rstssr_info {
	int magic;
	u64 index;
	char subsystem_name[64];
	char crash_type[64];
	time64_t crash_time;
	char crash_info[512];
};

struct rstssr_header {
	int record_count;
	u64 crash_times[RSTSSR_RECORDS];
	char subsystem_name[RSTSSR_RECORDS * 64];
	int info_start;
	int info_end;
};

struct ssr_info_list {
	struct rstssr_info ssr_info;
	struct list_head list;
	struct work_struct ssr_crash_write_partition_handle;
};

struct persistent_ram_buffer {
	uint32_t sig;
	atomic_t start;
	uint32_t size;
	uint8_t data[];
};

extern int sd_partition_rw(const char *part_name, const int write,
			   const loff_t offset, void *buffer, const size_t len);
extern void (*send_ssrinfo_to_rstinfo)(char *subsystem_name, char *crash_type,
				       char *crash_info, size_t len);
extern struct uts_namespace init_uts_ns;

char *reset_reason_str[] = {
	"unknown reboot",
	"normal reboot",
	"panic reboot",
	"soc error",
	"hardware error",
	"android reboot",
	"android root",
};

char *sm8550_pmic_str[] = {
	"PMK8550(Azura)#A",
	"PM8550(Humu)#B",
	"PM8550VS_1(V6_C)#C",
	"PM8550VS_2(V6_D)#D",
	"PM8550VS_3(V6_E)#E",
	"PM8550VE(V8_F)#F",
	"PM8550VS_4(V6_G)#G",
	"PM8550B(Kohala)#H",
	"N/A",
	"N/A",
	"N/A",
	"N/A",
	"N/A",
	"N/A",
};

static char *qpnp_on_seq_reason[] = {
	"N/A",
	"N/A",
	"N/A",
	"N/A",
	"Triggered from Warm sequence",
	"Triggered from PON sequence",
	"Triggered from Shutdown sequence",
	"Triggered from Hard reset sequence",
};

static char *qpnp_off_seq_reason[] = {
	"N/A",
	"N/A",
	"Triggered from Raw_xvdd_rb event occured",
	"Triggered from Raw_dvdd_rb event occured",
	"Triggered from Immediate_xvdd_shutdown s2 Reset",
	"Triggered from S3_RESET_FAULT_N",
	"Triggered from S3_RESET_PBS_WATCHDOG_TO",
	"Triggered from S3_RESET_PBS_NACK",
	"Triggered from S3_RESET_KPDPWR_ANDOR_RESIN",
	"Triggered from Fault-handling sequence",
	"Triggered from Normal powering-off sequence",
};

static char *qpnp_pon_reason[] = {
	"N/A",
	"N/A",
	"N/A",
	"N/A",
	"N/A",
	"N/A",
	"N/A",
	"Triggered from KPD (Power Key Press)",
};

static char *qpnp_poff_warm_reason[] = {
	"Triggered from SOFT (Software)",
	"Triggered from PS_HOLD (PS_HOLD/MSM Controlled Shutdown)",
	"Triggered from PMIC_WD (PMIC Watchdog)",
	"Triggered from GP1 (Keypad_Reset1)",
	"Triggered from GP2 (Keypad_Reset2)",
	"Triggered from KPDPWR_AND_RESIN (Power Key and Reset Line)",
	"Triggered from RESIN_N (Reset Line/Volume Down Key)",
	"Triggered from KPDPWR_N (Long Power Key Hold)",
};

static char *qpnp_fault_reason[] = {
	"Triggered from GP_FAULT0",
	"Triggered from GP_FAULT1",
	"Triggered from GP_FAULT2",
	"Triggered from GP_FAULT3",
	"Triggered from MBG_FAULT",
	"Triggered from OVLO (Over Voltage Lock Out)",
	"Triggered from UVLO (Under Voltage Lock Out)",
	"Triggered from AVDD_RB",
	"N/A",
	"N/A",
	"N/A",
	"Triggered from FAULT_FAULT_N",
	"Triggered from FAULT_PBS_WATCHDOG_TO",
	"Triggered from FAULT_PBS_NACK",
	"Triggered from FAULT_RESTART_PON",
	"Triggered from OTST3 (Over Temperature)",
};

static struct rstinfo_header rstinfo_head;
struct reset_info rstinfo;
static LIST_HEAD(head_ssr_crash);
static u64 current_crash_times;

static unsigned int console_size;
static unsigned int xbl_size;

static struct workqueue_struct *rstinfo_workqueue;
static struct delayed_work rstinfo_work;

static struct timer_list encrypt_timer;
int g_decrypt_flg;

static DEFINE_MUTEX(rstinfo_lock);
static DEFINE_MUTEX(write_partition_mutex);

static int kelog_slot;

int pm_pon_reset_cfg_type;
int pm_pon_reset_source_type;
int pm_pon_irq_type;
int pm_pon_pbl_status_type;
int pm_pon_spare_reg_type;
int pm_pon_trigger_type;
int pm_pon_option_bit_type;
int pm_app_pon_reset_cfg_type;
int pm_app_pon_reset_source_type;
int pm_pon_on_state_reason_type;
int pm_pon_off_state_reason_type;
int pm_pon_soft_reset_reason_type;

static struct kobj_attribute sys_rstinfo_enable;

static const struct of_device_id mz_rstinfo_of_match[];
static struct platform_driver mz_rstinfo_driver;
static int mz_rstinfo_probe(struct platform_device *pdev);
static int mz_rstinfo_remove(struct platform_device *pdev);

static const struct proc_ops rstinfo_cnt_debug_fops;
static const struct proc_ops rstinfo_cntlog_debug_fops;
static const struct proc_ops rstinfo_rstlog_debug_fops;
static const struct proc_ops rstinfo_android_rst_debug_fops;
static const struct proc_ops rootinfo_cnt_debug_fops;
static const struct proc_ops rstinfo_last_rstlog_fops;
static const struct proc_ops rstinfo_kelog_fops;
static const struct proc_ops rstinfo_reset_reason_ops;
static const struct proc_ops rstssr_current_ops;
static const struct proc_ops rstssr_times_ops;
static const struct proc_ops rstssr_record_ops;

static int rstinfo_cnt_debug_show(struct seq_file *m, void *v);
static int rstinfo_cntlog_debug_show(struct seq_file *m, void *v);
static int rstinfo_rstlog_debug_show(struct seq_file *m, void *v);
static int rstinfo_cnt_android_debug_show(struct seq_file *m, void *v);
static int rstinfo_last_rstlog_show(struct seq_file *m, void *v);
static int rstinfo_kelog_show(struct seq_file *m, void *v);
static int rstssr_current_show(struct seq_file *m, void *v);
static int rstssr_times_show(struct seq_file *m, void *v);
static int rstssr_record_show(struct seq_file *m, void *v);
void rstinfo_rstcnt_dump_index(struct seq_file *m, u8 type, int index);
void rstinfo_print_reason(struct reset_info *info);

noinline int rstinfo_ssr_init(struct proc_dir_entry *dir);
int rstinfo_msm_init(void);
void rstinfo_update_rstcnt(u8 type, u8 subtype);
struct reset_info *rstinfo_get_info(void);
noinline  bool rstinfo_is_kernel_abnormal(int reason);
noinline  bool rstinfo_is_abnormal(int reason);
void rstinfo_rstcnt_header_print(struct seq_file *m);
void rstinfo_rstcnt_dump_type(struct seq_file *m, u8 type);
void rstinfo_rstcnt_entity_print(struct seq_file *m,
				 struct rstcnt_entity *entity);
int rstinfo_rstlog_entity_read(int index, char *buf);
void rstinfo_rstlog_entity_write(void *buf);
void print_xbl_log_and_console(struct seq_file *s, char *buf);
void print_rstssr_times(struct seq_file *m);
void rstinfo_reason_show(struct seq_file *m, struct reset_info *info);
char *rstinfo_get_on_seq_reason(struct reset_info *info);
char *rstinfo_get_off_seq_reason(struct reset_info *info);
char *rstinfo_get_pon_reason(struct reset_info *info);
char *rstinfo_get_poff_reason(struct reset_info *info);
char *rstinfo_get_warm_reason(struct reset_info *info);
char *rstinfo_get_fault_reason(struct reset_info *info);
char *rstinfo_get_s3_reset_reason(struct reset_info *info);

noinline int rstinfo_read(void *buf, loff_t off, int len)
{
	return sd_partition_rw(RSTINFO_NAME, 0, off, buf, len);
}

noinline int rstinfo_write(void *buf, loff_t off, int len)
{
	return sd_partition_rw(RSTINFO_NAME, 1, off, buf, len);
}

static void mz_rstinfo_platform_data(struct device_node *np)
{
	if (of_property_read_u32(np, "console-size", &console_size))
		pr_err("rstinfo: %s: Can't read console-size.\n", __func__);
	if (of_property_read_u32(np, "xbl-log-size", &xbl_size))
		pr_err("rstinfo: %s: Can't read xbl-log-size.\n", __func__);
}

static void mz_rstinfo_work(struct work_struct *work);
static void rstinfo_encrypt_erase(char *cmd);
static void debugfs_encrypt_func(struct timer_list *timer);

static int mz_rstinfo_probe(struct platform_device *pdev)
{
	struct device_node *np = pdev->dev.of_node;
	struct kobject *kobj;
	struct proc_dir_entry *dir;

	if (np)
		mz_rstinfo_platform_data(np);

	kobj = kobject_create_and_add(RSTINFO_NAME, NULL);
	if (!kobj) {
		pr_err("rstinfo: create rstinfo_kobj failed\n");
		return -1;
	}

	if (sysfs_create_file(kobj, &sys_rstinfo_enable.attr)) {
		pr_err("rstinfo: create rstinfo_enable node failed\n");
		kobject_put(kobj);
		return -1;
	}

	timer_setup(&encrypt_timer, debugfs_encrypt_func, 0);
	encrypt_timer.expires = jiffies + HZ;

	dir = proc_mkdir(RSTINFO_NAME, NULL);
	if (!dir) {
		pr_err("rstinfo: create proc dir failed\n");
		return -1;
	}

	proc_create("rstinfo_cnt", 0664, dir, &rstinfo_cnt_debug_fops);
	proc_create("rstinfo_cnt_log", 0444, dir, &rstinfo_cntlog_debug_fops);
	proc_create("rstinfo_rst_log", 0444, dir, &rstinfo_rstlog_debug_fops);
	proc_create("rstinfo_android_cnt", 0664, dir,
		    &rstinfo_android_rst_debug_fops);
	proc_create("rootinfo_cnt", 0664, dir, &rootinfo_cnt_debug_fops);
	proc_create("last_rstlog", 0444, dir, &rstinfo_last_rstlog_fops);
	proc_create("kelog", 0664, dir, &rstinfo_kelog_fops);
	rstinfo_ssr_init(dir);

	rstinfo_workqueue = create_singlethread_workqueue("rstinfo_wq");
	INIT_DELAYED_WORK(&rstinfo_work, mz_rstinfo_work);
	queue_delayed_work(system_wq, &rstinfo_work, 2 * HZ);
	return 0;
}

static int mz_rstinfo_remove(struct platform_device *pdev)
{
	return -EBUSY;
}

static void debugfs_encrypt_func(struct timer_list *timer)
{
	g_decrypt_flg = 0;
}

static void mz_rstinfo_work(struct work_struct *work)
{
	static bool rstinfo_ready;
	struct rtc_time tm;
	time64_t now, delt;
	struct rtc_device *rtc;
		struct reset_info *info;
	char *buf;
	u8 reason;
	u32 slot;
	int ret;

	pr_info("rstinfo: rstinfo: %s\n", __func__);

	if (!rstinfo_ready) {
		if (rstinfo_msm_init())
			goto requeue;
	} else {
		now = ktime_get_real_seconds();
		rtc_time64_to_tm(now, &tm);
		while ((tm.tm_year + 1900) < 1971) {
			pr_info("rstinfo: rstinfo:wait for systime ready.\n");
			msleep(10000);
			now = ktime_get_real_seconds();
			rtc_time64_to_tm(now, &tm);
		}

		rtc = rtc_class_open("rtc0");
		if (!rtc) {
			pr_err("rstinfo: rstinfo:unable to open rtc device %s\n",
			       "rtc0");
			return;
		}
		rtc_read_time(rtc, &tm);
		rtc_class_close(rtc);
		now = ktime_get_real_seconds();
		delt = now - rtc_tm_to_time64(&tm);
		if (delt >= 1 && rstinfo_head.delt != delt) {
			rstinfo_head.delt = delt;
			if (sd_partition_rw(RSTINFO_NAME, 1, 0, &rstinfo_head,
					    RSTINFO_HDR_SIZE))
				pr_err("rstinfo: update rstinfo header failed\n");
			pr_info("rstinfo: rstinfo_head.delt updated\n");
		}
		pr_info("rstinfo: rstinfo:[rtc] %d-%02d-%02d %02d:%02d:%02d\n",
			tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
			tm.tm_hour, tm.tm_min, tm.tm_sec);
		rtc_time64_to_tm(now, &tm);
		pr_info("rstinfo: rstinfo:[sys] %d-%02d-%02d %02d:%02d:%02d\n",
			tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
			tm.tm_hour, tm.tm_min, tm.tm_sec);
		pr_info("rstinfo: rstinfo:delt %lld\n", rstinfo_head.delt);
		return;
	}

	ret = sd_partition_rw(RSTINFO_NAME, 0, 0, &rstinfo_head, RSTINFO_HDR_SIZE);
	if (ret) {
		pr_err("rstinfo: read rstinfo_head failed, ret %d\n", ret);
		goto requeue;
	}

	if (rstinfo_head.magic != RSTINFO_MAGIC) {
		memset(&rstinfo_head, 0, RSTINFO_HDR_SIZE);
		pr_err("rstinfo: error rstinfo magic.\n");
		goto reinit;
	}

	if (rstinfo_head.blksize == 0x1000 && rstinfo_head.version == 0xc &&
	    rstinfo_head.rstcnt_offset == 0x3000 && rstinfo_head.rstcnt_size == 0x70000 &&
	    rstinfo_head.rstlog_offset == 0x7003000 &&
	    rstinfo_head.rstlog_size == 0x800000 &&
	    rstinfo_head.rstssn_offset == 0x7803000 &&
	    rstinfo_head.rstssn_size == 0x1000 &&
	    rstinfo_head.rstssr_offset == 0x7804000 &&
	    rstinfo_head.rstssr_size == 0x100000)
		goto header_ok;

reinit:
	pr_err("rstinfo: rstinfo_head is invalid, reinit\n");
	memset(&rstinfo_head, 0, RSTINFO_HDR_SIZE);
	rstinfo_head.magic = RSTINFO_MAGIC;
	rstinfo_head.version = 0xc;
	rstinfo_head.blksize = 0x1000;
	rstinfo_head.rstcnt_offset = 0x3000;
	rstinfo_head.rstcnt_size = 0x70000;
	rstinfo_head.rstlog_offset = 0x7003000;
	rstinfo_head.rstlog_size = 0x800000;
	rstinfo_head.rstssn_offset = 0x7803000;
	rstinfo_head.rstssn_size = 0x1000;
	rstinfo_head.rstssr_offset = 0x7804000;
	rstinfo_head.rstssr_size = 0x100000;
	ret = sd_partition_rw(RSTINFO_NAME, 1, 0, &rstinfo_head, RSTINFO_HDR_SIZE);
	if (ret) {
		pr_err("rstinfo: set need_resetinfo failed\n");
		goto requeue;
	}

header_ok:
	info = rstinfo_get_info();
	reason = info->reason;
	rstinfo_update_rstcnt(reason, 0);
	slot = rstinfo_head.rstlog_head.index;

	info = rstinfo_get_info();
	if (rstinfo_is_kernel_abnormal(reason)) {
		buf = vzalloc(RSTLOG_ENTITY_SIZE);
		if (buf) {
			sd_partition_rw(RSTINFO_NAME, 0, 0x1200000, buf,
					RSTLOG_ENTITY_SIZE);
			if (!*((u32 *)buf + 2)) {
				vfree(buf);
				goto ready;
			}
			rstinfo_rstlog_entity_write(buf);
			rstinfo_head.rstlog_head.length[slot] = RSTLOG_ENTITY_SIZE;
			vfree(buf);
			rstinfo_head.rstlog_head.type[slot] = reason;
			rstinfo_head.rstlog_head.rstcnt_inedx[slot] =
				rstinfo_head.rstcnt_head.index[reason] - 1;
			memcpy(&rstinfo_head.rstlog_head.rstinfo[slot], info,
			       sizeof(struct reset_info));
			rstinfo_head.rstlog_head.index = (slot + 1) % RSTLOG_SLOTS;
			if (rstinfo_head.rstlog_head.logsum <= 15)
				rstinfo_head.rstlog_head.logsum++;
			ret = sd_partition_rw(RSTINFO_NAME, 1, 0, &rstinfo_head,
					      RSTINFO_HDR_SIZE);
			if (ret) {
				pr_err("rstinfo: update rstinfo header failed, ret %d\n",
				       ret);
				goto ready;
			}
			pr_info("rstinfo: recorded an abnormal reboot, %d(%s)\n",
				reason, reset_reason_str[reason]);
		}
	}

ready:
	pr_info("rstinfo: %s ok!\n", "rstinfo_init");
	rstinfo_ready = true;

requeue:
	queue_delayed_work(rstinfo_workqueue, &rstinfo_work, HZ);
}

static ssize_t rstinfo_enable_store(struct kobject *kobj,
				    struct kobj_attribute *attr,
				    const char *buf, size_t count)
{
	rstinfo_encrypt_erase((char *)buf);
	return count;
}

static void rstinfo_encrypt_erase(char *cmd)
{
	unsigned long long key;
	struct rtc_time tm;
	int now;

	if (g_decrypt_flg) {
		if (!strcmp(cmd, "erase\n")) {
			memset(&rstinfo_head, 0, RSTINFO_HDR_SIZE);
			if (sd_partition_rw(RSTINFO_NAME, 1, 0, &rstinfo_head,
					    RSTINFO_HDR_SIZE))
				pr_err("rstinfo: update rstinfo header failed\n");
		} else if (!strcmp(cmd, "encrypt\n")) {
			g_decrypt_flg = 0;
		}
		return;
	}

	if (kstrtoull(cmd, 10, &key))
		return;
	rtc_time64_to_tm(ktime_get_real_seconds() - sys_tz.tz_minuteswest * 60, &tm);
	now = tm.tm_year + tm.tm_wday;
	pr_info("rstinfo: enter %d, key %d\n", (int)key, now);
	if (key >= (u32)max(now - 24, 0) && key <= (u32)(now + 24))
		g_decrypt_flg = 1;
	mod_timer(&encrypt_timer, jiffies + 100 * HZ);
}

static int rstinfo_cnt_debug_open(struct inode *inode, struct file *file)
{
	return single_open(file, rstinfo_cnt_debug_show, (void *)-1);
}

static ssize_t rstinfo_cnt_debug_write(struct file *file,
				       const char __user *buf,
				       size_t count, loff_t *ppos)
{
	char cmd[64] = {0};
	size_t len = min(count, (size_t)63);

	if (copy_from_user(cmd, buf, len))
		return -EFAULT;
	cmd[len] = 0;
	mutex_lock(&rstinfo_lock);
	rstinfo_encrypt_erase(cmd);
	mutex_unlock(&rstinfo_lock);
	return len;
}

static int rstinfo_cnt_debug_show(struct seq_file *m, void *v)
{
	if (g_decrypt_flg) {
		mutex_lock(&rstinfo_lock);
		rstinfo_rstcnt_header_print(m);
		mutex_unlock(&rstinfo_lock);
	} else {
		seq_puts(m, "content is encrypt\n");
	}
	return 0;
}

void rstinfo_rstcnt_header_print(struct seq_file *m)
{
	u64 total = 0;
	int i;

	seq_puts(m, "------------------------\n");
	for (i = 0; i < RSTCNT_TYPE_MAX; i++) {
		if (!rstinfo_is_kernel_abnormal(i))
			continue;
		seq_printf(m, "[   %-22s   ]\t(%llu)\n", reset_reason_str[i],
			   rstinfo_head.rstcnt_head.rstcnt[i]);
		total += rstinfo_head.rstcnt_head.rstcnt[i];
	}
	seq_printf(m, "exception reboot cnt: %llu\n", total);
	seq_puts(m, "-----\n");
}

static int rstinfo_cntlog_debug_open(struct inode *inode, struct file *file)
{
	return single_open(file, rstinfo_cntlog_debug_show, inode->i_private);
}

static int rstinfo_cntlog_debug_show(struct seq_file *seq, void *v)
{
	struct seq_file m = { };
	char *buf;
	int i;

	if (!g_decrypt_flg) {
		seq_puts(seq, "content is encrypt\n");
		return 0;
	}
	buf = vzalloc(0x10000);
	if (!buf)
		return -1;
	m.buf = buf;
	m.size = 0x10000;
	mutex_lock(&rstinfo_lock);
	rstinfo_rstcnt_header_print(&m);
	for (i = 0; i < RSTCNT_TYPE_MAX; i++) {
		if (rstinfo_is_abnormal(i))
			rstinfo_rstcnt_dump_type(&m, i);
	}
	mutex_unlock(&rstinfo_lock);
	seq_write(seq, buf, m.count);
	vfree(buf);
	return 0;
}

void rstinfo_rstcnt_dump_type(struct seq_file *m, u8 type)
{
	char *buf;
	int index, i;

	index = rstinfo_head.rstcnt_head.index[type];
	buf = vzalloc(0x10000);
	if (sd_partition_rw(RSTINFO_NAME, 0, 0x3000 | ((u32)type << 16), buf,
			    0x10000)) {
		seq_puts(m, "read rstcnt_entity fail!\n");
		return;
	}
	index -= 1;
	if (index < 0)
		index = 15;
	for (i = 0; i < 16; i++) {
		rstinfo_rstcnt_entity_print(
			m, (struct rstcnt_entity *)(buf + (index << 12)));
		index -= 1;
		if (index < 0)
			index = 15;
	}
	vfree(buf);
}

void rstinfo_rstcnt_entity_print(struct seq_file *m,
				 struct rstcnt_entity *entity)
{
	struct rtc_time tm;

	if (!entity->build_time[0])
		return;
	rtc_time64_to_tm(entity->time, &tm);
	seq_printf(m, "| %u: %s %u-%u | ", entity->index,
		   reset_reason_str[entity->type], entity->type,
		   entity->subtype);
	seq_printf(m, "%s | ", entity->linux_ver);
	seq_printf(m, "%s | ", entity->android_ver);
	seq_printf(m, "%s | ", entity->build_time);
	seq_printf(m, "UTC time %d-%d-%d %d:%d:%d |\n",
		   tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
		   tm.tm_hour, tm.tm_min, tm.tm_sec);
}

static int rstinfo_rstlog_debug_open(struct inode *inode, struct file *file)
{
	return single_open(file, rstinfo_rstlog_debug_show, inode->i_private);
}

static int rstinfo_rstlog_debug_show(struct seq_file *m, void *v)
{
	u32 i;

	if (!g_decrypt_flg) {
		seq_puts(m, "content is encrypt\n");
		return 0;
	}
	mutex_lock(&rstinfo_lock);
	if (rstinfo_head.rstlog_head.logsum) {
		seq_puts(m, "------------------------\n");
		seq_printf(m, "recent: %d\n",
			   rstinfo_head.rstlog_head.index - 1);
		seq_printf(m, "entity_max_size: 0x%x\n", RSTLOG_ENTITY_SIZE);
		seq_printf(m, "logsum: %llu\n",
			   (u64)rstinfo_head.rstlog_head.logsum);
		seq_puts(m, "------------------------\n");
		for (i = 0; i < rstinfo_head.rstlog_head.logsum; i++)
			seq_printf(m, "| %u: %s |\n", i,
				   reset_reason_str
					   [rstinfo_head.rstlog_head.type[i]]);
		seq_puts(m, "------------------------\n");
	}
	mutex_unlock(&rstinfo_lock);
	return 0;
}

static int rstinfo_android_rst_debug_open(struct inode *inode,
					  struct file *file)
{
	return single_open(file, rstinfo_cnt_android_debug_show, (void *)5);
}

static ssize_t rstinfo_android_rst_debug_write(struct file *file,
					       const char __user *buf,
					       size_t count, loff_t *ppos)
{
	char cmd[16] = {0};
	char num[4] = {0};
	int n = 0;

	if (count > sizeof(cmd)) {
		if (copy_from_user(cmd, buf, sizeof(cmd)))
			return -EFAULT;
	} else {
		if (copy_from_user(cmd, buf, count))
			return -EFAULT;
	}
	if (strlen(cmd) >= 2) {
		strncpy(num, cmd + 7, 3);
		num[3] = 0;
	}
	mutex_lock(&rstinfo_lock);
	if (!strncmp(cmd, "reboot", 6)) {
		char *p = num;

		while (*p >= '0' && *p <= '9')
			n = n * 10 + (*p++ - '0');
		rstinfo_update_rstcnt(5, n);
	}
	mutex_unlock(&rstinfo_lock);
	return count;
}

static int rstinfo_cnt_android_debug_show(struct seq_file *m, void *v)
{
	u32 type = (u32)(unsigned long)m->private;

	if (!g_decrypt_flg) {
		seq_puts(m, "content is encrypt\n");
		return 0;
	}
	pr_info("rstinfo: cnt show get type %ld\n", (long)m->private);
	mutex_lock(&rstinfo_lock);
	seq_printf(m, "%llu\n-------------\n%s: %llu\n\n",
		   rstinfo_head.rstcnt_head.rstcnt[type],
		   reset_reason_str[type],
		   rstinfo_head.rstcnt_head.rstcnt[type]);
	rstinfo_rstcnt_dump_type(m, type);
	mutex_unlock(&rstinfo_lock);
	return 0;
}

void rstinfo_update_rstcnt(u8 type, u8 subtype)
{
	struct rstcnt_entity entity = {
		.android_ver = "Flyme x.x.x.x",
	};
	struct rtc_time tm;
	u32 index;
	int ret;

	rstinfo_head.rstcnt_head.rstcnt[type]++;
	index = rstinfo_head.rstcnt_head.index[type];
	if (rstinfo_is_abnormal(type)) {
		entity.type = type;
		entity.subtype = subtype;
		entity.time = ktime_get_real_seconds();
		strncpy(entity.linux_ver, utsname()->release,
			sizeof(entity.linux_ver));
		strncpy(entity.build_time, init_uts_ns.name.version,
			sizeof(entity.build_time));
		rtc_time64_to_tm(entity.time, &tm);
		if (tm.tm_year + 1900 <= 1979)
			entity.time += rstinfo_head.delt;
		entity.index = index;
		ret = sd_partition_rw(RSTINFO_NAME, 1,
				      (loff_t)(index << 12) +
					      ((loff_t)type << 16) + 0x3000,
				      &entity, sizeof(entity));
		if (ret)
			pr_err("rstinfo: write rstcnt entity failed, ret %d\n",
			       ret);
		rstinfo_head.rstcnt_head.index[type] = (index + 1) & 0xf;
	}
	ret = sd_partition_rw(RSTINFO_NAME, 1, 0, &rstinfo_head,
			      RSTINFO_HDR_SIZE);
	if (!ret)
		pr_info("rstinfo: updated rstcnt with type %d\n", type);
	else
		pr_err("rstinfo: update rstinfo header failed, ret %d\n", ret);
}

static int rstinfo_android_root_debug_open(struct inode *inode,
					   struct file *file)
{
	return single_open(file, rstinfo_cnt_android_debug_show, (void *)6);
}

static ssize_t rstinfo_android_root_debug_write(struct file *file,
						const char __user *buf,
						size_t count, loff_t *ppos)
{
	char cmd[16] = {0};

	if (count > sizeof(cmd)) {
		if (copy_from_user(cmd, buf, sizeof(cmd)))
			return -EFAULT;
	} else {
		if (copy_from_user(cmd, buf, count))
			return -EFAULT;
	}
	mutex_lock(&rstinfo_lock);
	if (!strncmp(cmd, "root", 4))
		rstinfo_update_rstcnt(6, 0);
	mutex_unlock(&rstinfo_lock);
	return count;
}

static int rstinfo_last_rstlog_open(struct inode *inode, struct file *file)
{
	return single_open_size(file, rstinfo_last_rstlog_show, inode->i_private,
				RSTLOG_ENTITY_SIZE);
}

static int rstinfo_last_rstlog_show(struct seq_file *m, void *v)
{
	struct reset_info *info = rstinfo_get_info();
	char *buf;

	if (!rstinfo_is_kernel_abnormal(info->reason)) {
		pr_info("rstinfo: %s: kernel is normal\n", __func__);
		return 0;
	}
	mutex_lock(&rstinfo_lock);
	seq_puts(m, "------------------------\n");
	print_rstssr_times(m);
	seq_puts(m, "------------------------\n");
	buf = vzalloc(RSTLOG_ENTITY_SIZE);
	if (!buf) {
		mutex_unlock(&rstinfo_lock);
		return -1;
	}
	sd_partition_rw(RSTINFO_NAME, 0, 0x1200000, buf, RSTLOG_ENTITY_SIZE);
	print_xbl_log_and_console(m, buf);
	vfree(buf);
	mutex_unlock(&rstinfo_lock);
	return 0;
}

void print_xbl_log_and_console(struct seq_file *s, char *buf)
{
	struct persistent_ram_buffer *pbuf = (struct persistent_ram_buffer *)buf;
	unsigned int start, size;
	long len;
	int i;

	if (pbuf->sig != PERSISTENT_RAM_SIG)
		return;
	start = atomic_read(&pbuf->start);
	size = pbuf->size;
	pr_info("rstinfo: %s: read log size=0x%x log start=0x%x\n", __func__,
		size, start);
	if (size < start)
		return;
	if (!size || size >= console_size)
		return;
	seq_puts(s, "xbl log:\n");
	len = (long)xbl_size - 1;
	if (len >= 1) {
		for (i = 0; i < len; i++) {
			if (!buf[console_size + i]) {
				len = i;
				break;
			}
		}
	} else {
		len = 0;
	}
	if (seq_write(s, buf + console_size, len))
		pr_err("rstinfo: %s: seq_write xbl log fail\n", __func__);
	seq_puts(s, "\nkernel log:\n");
	if (seq_write(s, pbuf->data + start, size - start))
		pr_err("rstinfo: %s: seq_write kernel log fail\n", __func__);
	if (seq_write(s, pbuf->data, start))
		pr_err("rstinfo: %s: seq_write kernel log fail\n", __func__);
	seq_puts(s, "\n");
}

static int rstinfo_kelog_open(struct inode *inode, struct file *file)
{
	return single_open_size(file, rstinfo_kelog_show, inode->i_private,
				RSTLOG_ENTITY_SIZE);
}

static ssize_t rstinfo_kelog_write(struct file *file,
				   const char __user *buf,
				   size_t count, loff_t *ppos)
{
	char cmd[64] = {0};
	unsigned long long slot;
	size_t len = min(count, (size_t)63);

	if (copy_from_user(cmd, buf, len))
		return -EFAULT;
	cmd[len] = 0;
	mutex_lock(&rstinfo_lock);
	if (kstrtoull(cmd, 10, &slot)) {
		len = -1;
		goto out;
	}
	kelog_slot = slot;
out:
	mutex_unlock(&rstinfo_lock);
	return len;
}

static int rstinfo_kelog_show(struct seq_file *m, void *v)
{
	char *buf;
	int ret;

	if (!g_decrypt_flg) {
		seq_puts(m, "content is encrypt\n");
		return 0;
	}
	mutex_lock(&rstinfo_lock);
	if (!rstinfo_head.rstlog_head.logsum) {
		ret = 0;
		goto unlock;
	}
	if (kelog_slot >= rstinfo_head.rstlog_head.logsum) {
		seq_printf(m, "%d slot is invalid.\n", kelog_slot);
		ret = 0;
		goto unlock;
	}
	pr_info("rstinfo: %s: kelog_slot=%d\n", __func__, kelog_slot);
	buf = vzalloc(RSTLOG_ENTITY_SIZE);
	if (!buf) {
		ret = -1;
		goto free;
	}
	rstinfo_reason_show(m, &rstinfo_head.rstlog_head.rstinfo[kelog_slot]);
	rstinfo_rstcnt_dump_index(
		m, rstinfo_head.rstlog_head.type[kelog_slot],
		rstinfo_head.rstlog_head.rstcnt_inedx[kelog_slot]);
	seq_puts(m, "\n");
	if (rstinfo_head.rstlog_head.length[kelog_slot]) {
		ret = rstinfo_rstlog_entity_read(kelog_slot, buf);
		if (ret)
			seq_printf(
				m,
				"rstlog in slot %d is invalid ret %d, size %ld, skip\n",
				kelog_slot, ret,
				(long)rstinfo_head.rstlog_head
					.length[kelog_slot]);
		else
			print_xbl_log_and_console(m, buf);
	} else {
		ret = 0;
	}
free:
	vfree(buf);
unlock:
	mutex_unlock(&rstinfo_lock);
	return ret;
}

void rstinfo_rstcnt_dump_index(struct seq_file *m, u8 type, int index)
{
	struct rstcnt_entity entity = { };

	if (!sd_partition_rw(RSTINFO_NAME, 0,
			     ((loff_t)(int)index << 12) +
				     ((u32)type << 16) + 0x3000,
			     &entity, sizeof(entity)))
		rstinfo_rstcnt_entity_print(m, &entity);
	else
		seq_puts(m, "read rstcnt_entity fail!\n");
}

int rstinfo_rstlog_entity_read(int index, char *buf)
{
	u32 len;
	int ret;

	len = rstinfo_head.rstlog_head.length[index];
	if (len > RSTLOG_ENTITY_SIZE) {
		if (index / 2 > 0x92a)
			return -1;
		len = RSTLOG_ENTITY_SIZE;
	}
	ret = sd_partition_rw(RSTINFO_NAME, 0,
			      (loff_t)(0x73000 | (index << 19)), buf, len);
	if (ret)
		pr_err("rstinfo: read rstlog entity failed\n");
	return ret;
}

void rstinfo_rstlog_entity_write(void *buf)
{
	int ret;

	ret = sd_partition_rw(RSTINFO_NAME, 1,
			      (loff_t)(0x73000 |
				       (rstinfo_head.rstlog_head.index << 19)),
			      buf, RSTLOG_ENTITY_SIZE);
	if (ret)
		pr_err("rstinfo: write rstlog entity body failed, ret %d\n",
		       ret);
}

struct reset_info *rstinfo_get_info(void)
{
	return &rstinfo;
}

noinline  bool rstinfo_is_kernel_abnormal(int reason)
{
	return (reason & ~1) == 2 || reason == 4;
}

noinline  bool rstinfo_is_abnormal(int reason)
{
	return reason >= 2 && reason <= 6;
}

static char *rstinfo_reason_str(u32 value, char **table, int start, int num)
{
	int i;

	for (i = start; i < num; i++)
		if (value & (1 << i))
			return table[i];
	return "N/A";
}

char *rstinfo_get_on_seq_reason(struct reset_info *info)
{
	return rstinfo_reason_str(info->on_reason, qpnp_on_seq_reason, 0, 8);
}

char *rstinfo_get_off_seq_reason(struct reset_info *info)
{
	return rstinfo_reason_str(info->off_reason, qpnp_off_seq_reason, 0, 11);
}

char *rstinfo_get_pon_reason(struct reset_info *info)
{
	return rstinfo_reason_str(info->pon_reason, qpnp_pon_reason, 0, 8);
}

char *rstinfo_get_poff_reason(struct reset_info *info)
{
	return rstinfo_reason_str(info->poff_reason, qpnp_poff_warm_reason, 0,
				  8);
}

char *rstinfo_get_warm_reason(struct reset_info *info)
{
	return rstinfo_reason_str(info->warm_reason, qpnp_poff_warm_reason, 0,
				  8);
}

char *rstinfo_get_fault_reason(struct reset_info *info)
{
	return rstinfo_reason_str(info->fault_reason, qpnp_fault_reason, 0, 16);
}

char *rstinfo_get_s3_reset_reason(struct reset_info *info)
{
	return rstinfo_reason_str(info->off_reason, qpnp_off_seq_reason, 5, 11);
}

void print_ocp_info(struct reset_info *info, struct seq_file *m)
{
	struct ocp_item *item;
	bool found = false;
	int i;

	for (i = 0; i < 20; i++) {
		item = &info->ocpinfo.item[i];
		if (!item->ocp_occurred)
			continue;
		if (item->pmic_index > 13)
			continue;
		if (m)
			seq_printf(m,
				   "OCP occurred: pmic_id: %d %s, smps:%d, ldo:%d, bob:%d\n",
				   item->pmic_index,
				   sm8550_pmic_str[item->pmic_index],
				   item->smps_count, item->ldo_count,
				   item->bob_count);
		else
			pr_info("rstinfo: OCP occurred: pmic_id: %d %s, smps:%d, ldo:%d, bob:%d\n",
				item->pmic_index,
				sm8550_pmic_str[item->pmic_index],
				item->smps_count, item->ldo_count,
				item->bob_count);
		found = true;
	}
	if (!found) {
		if (m)
			seq_puts(m, "OCP occurred: N/A\n");
		else
			pr_info("rstinfo: OCP occurred: N/A\n");
	}
}

void rstinfo_print_reason(struct reset_info *info)
{
	pr_info("rstinfo: %s: %s, restart reason=%d\n", __func__,
		info->backed_rstinfo == BACKED_RSTINFO ? "BACKED_RSTINFO" :
							 "CURRENT_RSTINFO",
		info->restart_reason);
	pr_info("rstinfo: ON SEQ: %s\n", rstinfo_get_on_seq_reason(info));
	pr_info("rstinfo: OFF SEQ: %s\n", rstinfo_get_off_seq_reason(info));
	pr_info("rstinfo: PON: %s\n", rstinfo_get_pon_reason(info));
	pr_info("rstinfo: POFF: %s\n", rstinfo_get_poff_reason(info));
	pr_info("rstinfo: FAULT: %s\n", rstinfo_get_fault_reason(info));
	pr_info("rstinfo: WARM: %s\n", rstinfo_get_warm_reason(info));
	pr_info("rstinfo: S3 Reset: %s\n", rstinfo_get_s3_reset_reason(info));
	pr_info("rstinfo: Pon Log Event:\n");
	pr_info("rstinfo: %s", info->pon_log);
}

void rstinfo_reason_show(struct seq_file *m, struct reset_info *info)
{
	seq_printf(m, "%s: %s\n", __func__,
		   info->backed_rstinfo == BACKED_RSTINFO ? "BACKED_RSTINFO" :
							    "CURRENT_RSTINFO");
	if (info->reason <= 6)
		seq_printf(m, "\nReset Reason Type: %s\n\n",
			   reset_reason_str[info->reason]);
	seq_printf(m, "GCC_RESET_STATUS: 0x%08X\n", info->gcc_reset_status);
	if (info->backed_rstinfo == BACKED_RSTINFO && info->reason != 4)
		seq_printf(m, "Restart Reason: 0x%02X\n", info->restart_reason);
	seq_printf(m, "PON Seq Reason: %s\n", rstinfo_get_on_seq_reason(info));
	seq_printf(m, "POFF Seq Reason: %s\n",
		   rstinfo_get_off_seq_reason(info));
	seq_printf(m, "S3 Reset Reason: %s\n",
		   rstinfo_get_s3_reset_reason(info));
	seq_printf(m, "FAULT Reason: %s\n", rstinfo_get_fault_reason(info));
	seq_printf(m, "PON Reason: %s\n", rstinfo_get_pon_reason(info));
	seq_printf(m, "POFF Reason: %s\n", rstinfo_get_poff_reason(info));
	seq_printf(m, "WARM Reason: %s\n", rstinfo_get_warm_reason(info));
	if (m) {
		seq_puts(m, "\nPon Log Event:\n");
		seq_printf(m, "%s", info->pon_log);
	} else {
		pr_info("rstinfo: Pon Log Event:\n");
		pr_info("rstinfo: %s", info->pon_log);
	}
}

static int rstinfo_reset_reason_show(struct seq_file *m, void *v)
{
	rstinfo_reason_show(m, &rstinfo);
	seq_printf(m, "\nANDROID_VERSION: %s\n", "Flyme x.x.x.x");
	seq_printf(m, "LINUX_VERSION: %s\n", utsname()->release);
	seq_printf(m, "BUILD_TIME: %s\n", init_uts_ns.name.version);
	return 0;
}

int rstinfo_msm_init(void)
{
	struct reset_info *info = rstinfo_get_info();
	struct reset_info buf;
	int ret;

	ret = rstinfo_read(info, 0x1000, sizeof(*info));
	if (ret)
		goto read_fail;

	if (info->backed_rstinfo == BACKED_RSTINFO) {
		rstinfo_print_reason(info);
		switch (info->restart_reason) {
		case 27:
			info->reason = 2;
			break;
		case 29:
			info->reason = 4;
			break;
		default:
			info->reason = info->gcc_reset_status ? 3 : 1;
			break;
		}
	} else {
		ret = rstinfo_read(info, 0x2000, sizeof(*info));
		if (ret)
			goto read_fail;
		info->reason = 1;
		if (info->backed_rstinfo == CURRENT_RSTINFO) {
			rstinfo_print_reason(info);
			if (!(info->poff_reason & 0xe0) &&
			    !(info->warm_reason & 0xe0)) {
				if (info->fault_reason & 0x90f0)
					info->reason = 4;
			}
		}
	}

	if (!proc_create("reset_reason", 0444, NULL,
			 &rstinfo_reset_reason_ops)) {
		pr_err("rstinfo: create reset_reason node failed\n");
		return -1;
	}

	if (info->backed_rstinfo == BACKED_RSTINFO) {
		memset(&buf, 0, sizeof(buf));
		ret = rstinfo_write(&buf, 0x1000, sizeof(buf));
		pr_info("rstinfo: clear_resetinfo %s!\n",
			ret ? "failed" : "sucess");
	}
	return 0;

read_fail:
	pr_err("rstinfo: read reset info failed, ret %d\n", ret);
	return ret;
}

static int rstinfo_reset_reason_open(struct inode *inode, struct file *file)
{
	return single_open(file, rstinfo_reset_reason_show, inode->i_private);
}

void print_rstssr_times(struct seq_file *m)
{
	struct rstssr_header *h;
	int i;

	h = kzalloc(sizeof(*h), GFP_KERNEL);
	if (rstinfo_read(h, 0x873000, sizeof(*h)))
		return;
	if (h->record_count < 1)
		goto out;
	for (i = 0; i < h->record_count; i++)
		seq_printf(m, "%s crash times: %ld\n",
			   &h->subsystem_name[i * 64],
			   (long)h->crash_times[i + 1]);
out:
	kfree(h);
}

static void rstssr_write_partition_handle_work(struct work_struct *work);

void get_ssrinfo(char *subsystem_name, char *crash_type, char *crash_info,
		 size_t len)
{
	struct ssr_info_list *ssr;
	struct ssr_info_list *pos;
	struct rtc_time tm;
	int count = 0;

	ssr = kmalloc(sizeof(*ssr), GFP_KERNEL);
	if (!ssr)
		return;
	strncpy(ssr->ssr_info.crash_info, crash_info,
		min(len, (size_t)512));
	strcpy(ssr->ssr_info.crash_type, crash_type);
	strcpy(ssr->ssr_info.subsystem_name, subsystem_name);
	ssr->ssr_info.magic = RSTSSR_MAGIC;
	ssr->ssr_info.crash_time = ktime_get_real_seconds() - sys_tz.tz_minuteswest * 60;
	if (ssr->ssr_info.index == (u64)-1)
		ssr->ssr_info.index = current_crash_times++;
	list_for_each_entry(pos, &head_ssr_crash, list)
		count++;
	if (count >= RSTSSR_MAX_RECORDS) {
		pos = list_first_entry(&head_ssr_crash, struct ssr_info_list,
				       list);
		list_del(&pos->list);
		kfree(pos);
	}
	list_add_tail(&ssr->list, &head_ssr_crash);
	rtc_time64_to_tm(ssr->ssr_info.crash_time, &tm);
	INIT_WORK(&ssr->ssr_crash_write_partition_handle,
		  rstssr_write_partition_handle_work);
	queue_work(system_unbound_wq, &ssr->ssr_crash_write_partition_handle);
}

static void rstssr_write_partition_handle_work(struct work_struct *work)
{
	struct ssr_info_list *ssr = container_of(
		work, struct ssr_info_list, ssr_crash_write_partition_handle);
	struct rstssr_header *h;
	int rec, i, ret;

	h = kmalloc(sizeof(*h), GFP_KERNEL);
	mutex_lock(&write_partition_mutex);
	rstinfo_read(h, 0x873000, sizeof(*h));

	if (h->record_count + h->info_end > 0x3fe) {
		if (h->record_count + h->info_end != 0x3ff)
			goto out;
		if (rstinfo_write(&ssr->ssr_info,
				  0x874000 + ((loff_t)h->record_count << 10),
				  sizeof(ssr->ssr_info)))
			return;
		ret = h->info_start + 1;
		if (ret > 0x3ff)
			ret = 0;
		h->info_start = ret;
		ret = h->info_end - 1;
		if (ret < 0)
			ret = 0x3ff;
		h->info_end = ret;
	} else {
		if (rstinfo_write(&ssr->ssr_info,
				  0x874000 + ((loff_t)h->info_end << 10),
				  sizeof(ssr->ssr_info)))
			return;
		h->info_start = 0;
		h->info_end++;
		if (h->info_end == 0x3ff) {
			h->info_start = 0x3ff;
			h->info_end = 0;
		}
	}

	rec = h->record_count;
	for (i = 0; i < rec; i++) {
		if (!strcmp(h->subsystem_name + i * 64,
			    ssr->ssr_info.subsystem_name))
			break;
	}
	if (i < rec) {
		if (h->crash_times[i] != (u64)-1)
			h->crash_times[i]++;
	} else {
		strcpy(h->subsystem_name + rec * 64,
		       ssr->ssr_info.subsystem_name);
		h->record_count = rec + 1;
		h->crash_times[rec]++;
	}
	rstinfo_write(h, 0x873000, sizeof(*h));

out:
	mutex_unlock(&write_partition_mutex);
	kfree(h);
}

noinline int rstinfo_ssr_init(struct proc_dir_entry *dir)
{
	INIT_LIST_HEAD(&head_ssr_crash);
	proc_create("rstssr_current", 0664, dir, &rstssr_current_ops);
	proc_create("rstssr_times", 0664, dir, &rstssr_times_ops);
	proc_create("rstssr_record", 0664, dir, &rstssr_record_ops);
	send_ssrinfo_to_rstinfo = get_ssrinfo;
	return 0;
}

static int rstssr_current_open(struct inode *inode, struct file *file)
{
	return single_open(file, rstssr_current_show, inode->i_private);
}

static int rstssr_current_show(struct seq_file *m, void *v)
{
	struct ssr_info_list *pos;
	struct rtc_time tm;

	list_for_each_entry(pos, &head_ssr_crash, list) {
		if (pos->ssr_info.magic != RSTSSR_MAGIC)
			continue;
		rtc_time64_to_tm(pos->ssr_info.crash_time, &tm);
		seq_printf(m,
			   "[%d][%d-%02d-%02d %02d:%02d:%02d] %s %s: %s\n",
			   (int)pos->ssr_info.index, tm.tm_year + 1900,
			   tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min,
			   tm.tm_sec, pos->ssr_info.subsystem_name,
			   pos->ssr_info.crash_type,
			   pos->ssr_info.crash_info);
	}
	return 0;
}

static int rstssr_times_open(struct inode *inode, struct file *file)
{
	return single_open(file, rstssr_times_show, inode->i_private);
}

static ssize_t rstssr_write(struct file *file, const char __user *buf,
			    size_t count, loff_t *ppos)
{
	char cmd[64] = {0};
	char *zero, *page;
	loff_t off;
	size_t len = min(count, (size_t)63);
	int ret = 0;

	if (copy_from_user(cmd, buf, len))
		return -EFAULT;
	cmd[len] = 0;
	if (strncmp(cmd, "erase\n", 6))
		return -EFAULT;
	mutex_lock(&write_partition_mutex);
	zero = kmalloc(0x1000, GFP_KERNEL);
	page = kmalloc(0x400, GFP_KERNEL);
	ret = rstinfo_write(zero, 0x873000, 0x1000);
	for (off = 0x874000; off < 0x974000; off += 0x400)
		ret |= rstinfo_write(page, off, 0x400);
	pr_err("rstinfo-ss: %s ret %d\n", __func__, ret);
	kfree(zero);
	kfree(page);
	mutex_unlock(&write_partition_mutex);
	return count;
}

static int rstssr_times_show(struct seq_file *m, void *v)
{
	struct rstssr_header *h;
	int i;

	if (!g_decrypt_flg) {
		seq_puts(m, "content is encrypt\n");
		return 0;
	}
	h = kzalloc(sizeof(*h), GFP_KERNEL);
	if (rstinfo_read(h, 0x873000, sizeof(*h)))
		return 0;
	if (h->record_count < 1)
		goto out;
	for (i = 0; i < h->record_count; i++)
		seq_printf(m, "%s crash times: %ld\n",
			   &h->subsystem_name[i * 64],
			   (long)h->crash_times[i + 1]);
out:
	kfree(h);
	return 0;
}

static int rstssr_record_open(struct inode *inode, struct file *file)
{
	return single_open(file, rstssr_record_show, inode->i_private);
}

static int rstssr_record_show(struct seq_file *m, void *v)
{
	struct rstssr_header *h;
	struct rstssr_info *ssr;
	struct rtc_time tm;
	int start, end, max, i;

	if (!g_decrypt_flg) {
		seq_puts(m, "content is encrypt\n");
		return 0;
	}
	h = kmalloc(sizeof(*h), GFP_KERNEL);
	if (rstinfo_read(h, 0x874000, sizeof(*h)))
		return -1;
	if (h->record_count >= 1) {
		for (i = 1; i < h->record_count; i++)
			seq_printf(m, "%s crash times: %ld\n",
				   h->subsystem_name + (i - 1) * 64,
				   (long)h->crash_times[i]);
	}
	seq_puts(m, "----------------------------------\n");
	ssr = kmalloc(sizeof(*ssr), GFP_KERNEL);
	start = h->info_start;
	end = h->info_end;
	max = (start + end < 0x3ff) ? end : 0x400;
	for (i = start; i < max; i++) {
		rstinfo_read(ssr, 0x874000 + ((loff_t)i << 10), sizeof(*ssr));
		if (ssr->magic != RSTSSR_MAGIC)
			continue;
		rtc_time64_to_tm(ssr->crash_time, &tm);
		seq_printf(m,
			   "[%d-%02d-%02d %02d:%02d:%02d] %s %s: %s\n",
			   tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
			   tm.tm_hour, tm.tm_min, tm.tm_sec,
			   ssr->subsystem_name, ssr->crash_type,
			   ssr->crash_info);
	}
	if (start + end >= 0x3ff && start >= 1) {
		for (i = 0; i < start; i++) {
			rstinfo_read(ssr, 0x874000 + ((loff_t)i << 10),
				     sizeof(*ssr));
			if (ssr->magic != RSTSSR_MAGIC)
				continue;
			rtc_time64_to_tm(ssr->crash_time, &tm);
			seq_printf(m,
				   "[%d-%02d-%02d %02d:%02d:%02d] %s %s: %s\n",
				   tm.tm_year + 1900, tm.tm_mon + 1,
				   tm.tm_mday, tm.tm_hour, tm.tm_min,
				   tm.tm_sec, ssr->subsystem_name,
				   ssr->crash_type, ssr->crash_info);
		}
	}
	kfree(h);
	kfree(ssr);
	return 0;
}

static const struct proc_ops rstinfo_cnt_debug_fops = {
	.proc_open = rstinfo_cnt_debug_open,
	.proc_read = seq_read,
	.proc_write = rstinfo_cnt_debug_write,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static const struct proc_ops rstinfo_cntlog_debug_fops = {
	.proc_open = rstinfo_cntlog_debug_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static const struct proc_ops rstinfo_rstlog_debug_fops = {
	.proc_open = rstinfo_rstlog_debug_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static const struct proc_ops rstinfo_android_rst_debug_fops = {
	.proc_open = rstinfo_android_rst_debug_open,
	.proc_read = seq_read,
	.proc_write = rstinfo_android_rst_debug_write,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static const struct proc_ops rootinfo_cnt_debug_fops = {
	.proc_open = rstinfo_android_root_debug_open,
	.proc_read = seq_read,
	.proc_write = rstinfo_android_root_debug_write,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static const struct proc_ops rstinfo_last_rstlog_fops = {
	.proc_open = rstinfo_last_rstlog_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static const struct proc_ops rstinfo_kelog_fops = {
	.proc_open = rstinfo_kelog_open,
	.proc_read = seq_read,
	.proc_write = rstinfo_kelog_write,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static const struct proc_ops rstinfo_reset_reason_ops = {
	.proc_open = rstinfo_reset_reason_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static const struct proc_ops rstssr_current_ops = {
	.proc_open = rstssr_current_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static const struct proc_ops rstssr_times_ops = {
	.proc_open = rstssr_times_open,
	.proc_read = seq_read,
	.proc_write = rstssr_write,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static const struct proc_ops rstssr_record_ops = {
	.proc_open = rstssr_record_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static struct kobj_attribute sys_rstinfo_enable =
	__ATTR(rstinfo_enable, 0220, NULL, rstinfo_enable_store);

static const struct of_device_id mz_rstinfo_of_match[] = {
	{ .compatible = "mz_rstinfo" },
	{ },
};
MODULE_DEVICE_TABLE(of, mz_rstinfo_of_match);

static struct platform_driver mz_rstinfo_driver = {
	.probe = mz_rstinfo_probe,
	.remove = mz_rstinfo_remove,
	.driver = {
		.name = "mz_rstinfo",
		.of_match_table = mz_rstinfo_of_match,
	},
};

static int __init mz_rstinfo_init(void)
{
	return platform_driver_register(&mz_rstinfo_driver);
}

static void __exit mz_rstinfo_exit(void)
{
	platform_driver_unregister(&mz_rstinfo_driver);
}

module_init(mz_rstinfo_init);
module_exit(mz_rstinfo_exit);

MODULE_DESCRIPTION("Meizu reset infomation driver");
MODULE_AUTHOR("<bsp@meizu.com>");
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Meizu stability test driver");
MODULE_AUTHOR("<bsp@meizu.com>");
MODULE_LICENSE("GPL");
MODULE_AUTHOR("bsp@meizu");
MODULE_LICENSE("GPL v2");
MODULE_IMPORT_NS(VFS_internal_I_am_really_a_filesystem_and_am_NOT_a_driver);

EXPORT_SYMBOL_GPL(g_decrypt_flg);
EXPORT_SYMBOL_GPL(get_ssrinfo);
