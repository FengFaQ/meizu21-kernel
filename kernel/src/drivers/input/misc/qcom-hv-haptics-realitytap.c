// SPDX-License-Identifier: GPL-2.0-only
/*
 * qcom-hv-haptics-realitytap.c - Meizu/AWA "realitytap" 字符设备
 *
 * 逆向自 ROM 模块 /mods/vendor_dlkm/qcom-hv-haptics.ko（未 strip，含 .symtab）。
 * 证据与逐条地址见取证卷 HAPTICS-EV.md 与 disasm/。
 *
 * 设计取舍（与 ROM 的差异，均为有意为之，见 INTEGRATION.md §6）:
 *  1) ROM 把状态内嵌在 struct haptics_chip 的 0x380..0x3fc；本草稿放进独立
 *     ctx（kzalloc），芯片结构体零改动，功能等价。ROM 同一语义的全局指针
 *     g_realitytap_ptr 在 .bss，本文件保留 g_rt。
 *  2) ROM 的 misc_register 返回值被丢弃；本实现检查并回滚。
 *  3) ROM 的 remove 不调用 misc_deregister / cancel_work_sync；本实现补齐。
 *  4) mmap 的 prot 校验 ROM 用 vm_get_page_prot(mm->def_flags | 0xfb)，
 *     本实现用同一语义的常量掩码 VM_READ|VM_WRITE|VM_SHARED，
 *     因此只接受 PROT_READ|PROT_WRITE 的 MAP_SHARED。
 *     （初版误写成 vm_get_page_prot(vma->vm_flags) 自比，恒等→无校验，
 *       P10 已修正。）
 *
 * 防御性加固（P10，均为内核内部实现，不改用户可见 ABI）:
 *  a) ctx 引用计数 + 设备移除标记：remove 后已打开的 fd/VMA 仍持有有效
 *     ctx，新的 file 操作直接 -ENODEV，彻底消除 remove 与 open/ioctl/mmap
 *     的竞态（含 chip 释放后的 UAF）。
 *  b) 槽环不再使用共享页 +0x08 的 next 指针。ROM 把内核虚拟地址写进这块
 *     用户可 mmap 写的页，既泄露内核地址，又让用户态能决定内核下一跳。
 *     P10-R1 起环次序完全由 ctx 内私有游标 slot_idx 按
 *     (slot_idx + 1) % RT_SLOT_NUM 确定步进；+0x08/+0x0c 为保留字段，
 *     恒 0 且内核永不读取。
 *  c) 私有页在分配后整页清零；共享页任何字节都不来自内核地址。搬运 chunk
 *     与槽内偏移受 RT_BUF_SIZE / RT_SLOT_DATA_LEN 约束。
 *  d) ring_lock 串行化 work/IRQ/ioctl 对 slot_idx、offset、buf 的访问。
 *  e) 设备移除顺序: 清 g_rt+置 dead → deregsiter → 排空在途 file 操作 →
 *     synchronize_irq → cancel work → 放 registry 引用。VMA 通过 vm_ops
 *     计数，页在最后一个映射关闭后才释放。
 */
#ifdef RT_STANDALONE_SYNTAX_CHECK
#include "rt-syntax-shim.h"
#else
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/types.h>
#include <linux/errno.h>
#include <linux/slab.h>
#include <linux/gfp.h>
#include <linux/mm.h>
#include <linux/fs.h>
#include <linux/miscdevice.h>
#include <linux/device.h>
#include <linux/uaccess.h>
#include <linux/mutex.h>
#include <linux/atomic.h>
#include <linux/refcount.h>
#include <linux/spinlock.h>
#include <linux/workqueue.h>
#include <linux/delay.h>
#include <linux/nvmem-consumer.h>
#include <linux/version.h>
#include <linux/interrupt.h>
#include <asm/memory.h>
#endif

#include "qcom-hv-haptics-realitytap.h"

/* ---- 与主驱动共享的寄存器定义（值来自 qcom-hv-haptics.c:203） ---- */
#define HAP_CFG_CAL_EN_REG		0x72
#define HAP_CFG_CAL_EN_FIFO_START_MASK	0x0c	/* FACT: work_proc 0x684c 的 mask */

#ifdef RT_STANDALONE_SYNTAX_CHECK
#define RT_GFP_KERNEL		0
#else
#define RT_GFP_KERNEL		GFP_KERNEL
#endif

/* 单个 realitytap 实例的全部私有状态 */
struct realitytap_ctx {
	struct haptics_chip	*chip;
	void			*buf;		/* 16000 B 连续暂存（ROM chip+0x380） */
	unsigned long		page;		/* order-2 私有页（ROM chip+0x388） */
	u32			slot_idx;	/* 当前槽号 0..15（私有游标，替代 ROM next） */
	struct work_struct	stream_work;	/* ROM chip+0x398 */
	struct work_struct	erase_work;	/* ROM chip+0x3c8 */
	s16			offset;		/* 当前槽已消费字节（ROM chip+0x3f8） */
	u32			mode;		/* 流模式标志（ROM chip+0x3fc） */
	struct miscdevice	misc;
	/* --- P10 防御性字段（ROM 无，纯内核内部状态） --- */
	refcount_t		refs;		/* registry + open fd + VMA 引用 */
	struct mutex		io_lock;	/* 串行化 file 操作与 remove */
	struct mutex		ring_lock;	/* 保护 slot_idx/offset/buf（见锁定顺序） */
	bool			dead;		/* 设备已移除，禁止再触达 chip */
	bool			misc_registered;
};

static struct realitytap_ctx *g_rt;
static DEFINE_SPINLOCK(g_rt_lock);	/* 保护 g_rt、dead 与 refs 的取用 */
static DEFINE_MUTEX(g_rt_mutex);	/* 串行化 realitytap_init/exit */

/*
 * 锁顺序（环内所有路径一致）:
 *   io_lock / g_rt_mutex  ->  play.lock（chip 侧）->  ring_lock
 * 任何路径都不得在持有 ring_lock 时再去取 play.lock 或 io_lock。
 */
static void realitytap_ctx_free(struct realitytap_ctx *rt);

static inline struct realitytap_slot *rt_slot_at(unsigned long page, int i)
{
	return (struct realitytap_slot *)(page + (unsigned long)i * RT_SLOT_SIZE);
}

/*
 * 当前槽指针完全由内核私有索引导出，不再从共享页读取下一跳：
 * 用户态即便把 +0x08 改成任意值，也不会影响内核访问哪一个槽。
 * 改写 slot_idx 的路径（fill_chunk / clean_buf / 初始化）必须持有
 * ring_lock；work_proc 只在轮询 magic 时做一次无锁快照读取，与 ROM
 * 无锁读 chip+0x390 的语义一致。
 */
static inline struct realitytap_slot *rt_cur_slot(struct realitytap_ctx *rt)
{
	if (!rt->page)
		return NULL;

	return rt_slot_at(rt->page, READ_ONCE(rt->slot_idx) % RT_SLOT_NUM);
}

/* 确定步进：0..15 环形递增；新槽从头消费。调用者须持有 ring_lock。 */
static inline void rt_cursor_step(struct realitytap_ctx *rt)
{
	rt->slot_idx = (rt->slot_idx + 1) % RT_SLOT_NUM;
	rt->offset = 0;
}

static void realitytap_ctx_put(struct realitytap_ctx *rt)
{
	if (rt && refcount_dec_and_test(&rt->refs))
		realitytap_ctx_free(rt);
}

/* 取一个引用；失败返回 NULL（g_rt 为空或已移除）。 */
static struct realitytap_ctx *realitytap_ctx_get(void)
{
	struct realitytap_ctx *rt;
	unsigned long flags;

	spin_lock_irqsave(&g_rt_lock, flags);
	rt = g_rt;
	if (rt && !rt->dead && refcount_inc_not_zero(&rt->refs))
		;
	else
		rt = NULL;
	spin_unlock_irqrestore(&g_rt_lock, flags);

	return rt;
}

/* IRQ 上下文使用：只观察，不取引用（调用者必须保证在 IRQ 线程内）。 */
static struct realitytap_ctx *realitytap_ctx_peek(struct haptics_chip *chip)
{
	struct realitytap_ctx *rt;
	unsigned long flags;

	spin_lock_irqsave(&g_rt_lock, flags);
	rt = g_rt;
	if (!rt || rt->dead || rt->chip != chip)
		rt = NULL;
	spin_unlock_irqrestore(&g_rt_lock, flags);

	return rt;
}

/* ---------------------------------------------------------------- */
/* 槽环 / 私有页                                                    */
/* ---------------------------------------------------------------- */

void realitytap_clean_buf(struct haptics_chip *chip)
{
	struct realitytap_ctx *rt = realitytap_ctx_peek(chip);
	int i;

	/*
	 * FACT: realitytap_clean_buf 0xcec8 展开为 16 次
	 *       strb magic=0 + strh len=0。ROM 通过 +0x8 的 next 遍历；
	 *       本实现按 0..15 索引直接遍历，不依赖共享页指针。
	 */
	if (!rt || !rt->page)
		return;

	mutex_lock(&rt->ring_lock);
	for (i = 0; i < RT_SLOT_NUM; i++) {
		struct realitytap_slot *s = rt_slot_at(rt->page, i);

		WRITE_ONCE(s->magic, 0);
		WRITE_ONCE(s->len, 0);
	}

	rt->slot_idx = 0;
	rt->offset = 0;
	mutex_unlock(&rt->ring_lock);
}

static int realitytap_slot_alloc(struct realitytap_ctx *rt)
{
	int i, n;
	int rc = -ENOMEM;

	/* FACT: probe 0x3ca8 kmalloc_large(0x3e80=16000, GFP_KERNEL) */
	rt->buf = kmalloc_large(RT_BUF_SIZE, RT_GFP_KERNEL);
	if (!rt->buf)
		return -ENOMEM;

	/* FACT: probe 0x3cbc __get_free_pages(GFP_KERNEL, order=2) */
	rt->page = __get_free_pages(RT_GFP_KERNEL, 2);
	if (!rt->page) {
		rc = -ENOMEM;
		goto err_buf;
	}

	/*
	 * FACT: probe 0x3ce0 stset [page_flags], BIT(12) —— 标记为 reserved page，
	 *       防止该物理页被伙伴系统回收/迁移（对 4 个 page 逐个处理）。
	 */
	n = RT_PAGE_SIZE >> PAGE_SHIFT;
	for (i = 0; i < n; i++)
		SetPageReserved(virt_to_page((void *)(rt->page + (unsigned long)i * PAGE_SIZE)));

	/*
	 * P10-R1: 整页清零。ROM 在此逐槽写 next 内核指针（probe 0x3cf0..0x3dd8），
	 * 共享页因此含内核地址；本实现不写任何指针，整页（含 +0x08/+0x0c/
	 * +0x10 保留字段和全部 data）从分配起就是全 0，用户态只会看到自己
	 * 写入的数据。
	 */
	memset((void *)rt->page, 0, RT_PAGE_SIZE);

	/* 16 槽 magic/len 已由上面 memset 清零；此处显式重申 ABI 初值。 */
	for (i = 0; i < RT_SLOT_NUM; i++) {
		struct realitytap_slot *s = rt_slot_at(rt->page, i);

		WRITE_ONCE(s->magic, 0);
		WRITE_ONCE(s->len, 0);
	}

	rt->slot_idx = 0;
	rt->offset = 0;
	rt->mode = 0;
	return 0;

err_buf:
	kfree(rt->buf);
	rt->buf = NULL;
	return rc;
}

static void realitytap_slot_free(struct realitytap_ctx *rt)
{
	int i, n;

	/* FACT: haptics_remove 0x443c/0x444c —— kfree(buf) 然后 free_pages(page, 2) */
	if (rt->page) {
		n = RT_PAGE_SIZE >> PAGE_SHIFT;
		for (i = 0; i < n; i++)
			ClearPageReserved(virt_to_page((void *)(rt->page + (unsigned long)i * PAGE_SIZE)));
		free_pages(rt->page, 2);
		rt->page = 0;
	}

	kfree(rt->buf);
	rt->buf = NULL;
	rt->slot_idx = 0;
}

/* 最后一个引用释放时才真正归还私有页与 ctx。 */
static void realitytap_ctx_free(struct realitytap_ctx *rt)
{
	if (!rt)
		return;

	realitytap_slot_free(rt);
	kfree(rt);
}

/* ---------------------------------------------------------------- */
/* 流式搬运                                                         */
/* ---------------------------------------------------------------- */

/*
 * 从当前槽拷一段到 rt->buf，凑满 chunk 后交给 FIFO。
 * 返回 1 表示本次搬了数据（调用者的 IRQ 分支应直接返回），0 表示没有数据。
 *
 * FACT: fifo_empty_irq_handler 0x5124..0x515c
 *       memcpy(buf + written, slot + 0x18, len); slot->magic = 0xff;
 *       slot->len = 0; slot = slot->next;
 */
static int realitytap_fill_chunk(struct realitytap_ctx *rt, u32 chunk)
{
	struct haptics_chip *chip;
	struct realitytap_slot *s;
	u32 total = 0;
	int len;

	if (!rt || !rt->mode || !rt->buf || !rt->page)
		return 0;

	chip = rt->chip;

	/* chunk 来自 hw_type/FIFO DT 配置，绝不允许越过暂存缓冲区。 */
	if (chunk > RT_BUF_SIZE)
		chunk = RT_BUF_SIZE;

	mutex_lock(&rt->ring_lock);

	s = rt_cur_slot(rt);
	if (!s) {
		mutex_unlock(&rt->ring_lock);
		return 0;
	}

	while (total < chunk) {
		s32 avail;
		s16 slen;
		u8 magic;

		magic = READ_ONCE(s->magic);
		if (magic == RT_MAGIC_END) {
			rt->mode = 0;
			break;
		}
		if (magic != RT_MAGIC_DATA)
			break;

		slen = READ_ONCE(s->len);
		if (slen <= 0 || slen > RT_SLOT_DATA_LEN) {
			/* 长度非法：按已消费处理，避免死循环 */
			WRITE_ONCE(s->magic, RT_MAGIC_DONE);
			WRITE_ONCE(s->len, 0);
			rt_cursor_step(rt);
			s = rt_cur_slot(rt);
			continue;
		}

		/* 续传偏移必须落在本槽负载区间内 */
		if (rt->offset < 0 || rt->offset >= slen) {
			WRITE_ONCE(s->magic, RT_MAGIC_DONE);
			WRITE_ONCE(s->len, 0);
			rt_cursor_step(rt);
			s = rt_cur_slot(rt);
			continue;
		}

		/*
		 * FACT: ROM 用 chip+0x3f8 记录"当前槽已搬多少"（0x5114/0x5128 读，
		 *       0x51a0 写），源地址 = slot + 0x18 + 偏移（0x513c 的 add x1,x8,#0x18）。
		 *       这里用 rt->offset 复现，跨 IRQ/work 调用保持续传。
		 */
		avail = (s32)slen - (s32)rt->offset;
		if ((u32)avail > chunk - total)
			avail = (s32)(chunk - total);

		len = (int)avail;
		memcpy((u8 *)rt->buf + total, s->data + rt->offset, len);
		total += (u32)len;
		rt->offset = (s16)(rt->offset + len);

		if (rt->offset >= slen) {
			/*
			 * 整槽搬完：ROM 0x6b58 置 magic=0xff、len=0，再走 next。
			 * 本实现用私有游标确定步进；共享页 +0x08 不参与寻址。
			 */
			WRITE_ONCE(s->magic, RT_MAGIC_DONE);
			WRITE_ONCE(s->len, 0);
			rt_cursor_step(rt);
			s = rt_cur_slot(rt);
		}
	}

	if (!total) {
		mutex_unlock(&rt->ring_lock);
		return 0;
	}

	if (haptics_update_memory_data(chip, rt->buf, total) < 0) {
		dev_err(rt_chip_dev(chip), "RealityTap upload FIFO data fail\n");
		rt->mode = 0;
		total = 0;
	}

	mutex_unlock(&rt->ring_lock);
	return (int)total;
}

void realitytap_erase_work_proc(struct work_struct *work)
{
	struct realitytap_ctx *rt = container_of(work, struct realitytap_ctx, erase_work);
	struct haptics_chip *chip;
	struct mutex *lock;
	int i, rc;
	u32 fill;

	if (!rt || !rt->chip || READ_ONCE(rt->dead))
		return;

	chip = rt->chip;
	if (!rt->mode)
		return;

	/*
	 * ROM 0x72a4: if (!mode || !is_busy) return; then poll the FIFO fill
	 * status up to 99 times with usleep_range(1000, 1001).
	 */
	if (!rt_chip_fifo_busy(chip))
		return;

	for (i = 0; i < 99; i++) {
		rc = haptics_get_fifo_fill_status(chip, &fill);
		if (rc < 0 || fill == 0)
			break;
		usleep_range(1000, 1001);
	}

	lock = rt_chip_play_lock(chip);
	mutex_lock(lock);
	mutex_lock(&rt->ring_lock);

	/*
	 * ROM 0x72a4: all 16 slots -> magic 0xAA, len 0.
	 * 按索引遍历全部 16 槽；不跟随共享页 +0x08 的旧 next 指针，
	 * 因此用户改写该保留字段无法改变被擦除的槽集合或次序。
	 */
	for (i = 0; i < RT_SLOT_NUM; i++) {
		struct realitytap_slot *slot = rt_slot_at(rt->page, i);

		WRITE_ONCE(slot->magic, RT_MAGIC_END);
		WRITE_ONCE(slot->len, 0);
	}

	rt->offset = 0;
	mutex_unlock(&rt->ring_lock);

	rt_chip_mark_stream_stopped(chip);

	rc = rt_chip_update_ptn_bits(chip, 0x2a, 0xf, 0);
	if (rc < 0)
		dev_err(rt_chip_dev(chip), "clear PTN start failed, rc=%d\n", rc);

	rc = haptics_stop_fifo_play(chip);
	if (rc < 0)
		dev_err(rt_chip_dev(chip), "stop FIFO play failed, rc=%d\n", rc);

	rt->mode = 0;
	mutex_unlock(lock);
}

void realitytap_work_proc(struct work_struct *work)
{
	struct realitytap_ctx *rt = container_of(work, struct realitytap_ctx, stream_work);
	struct haptics_chip *chip;
	struct mutex *lock;
	struct realitytap_slot *s;
	u32 chunk;
	int rc, total = 0;

	if (READ_ONCE(rt->dead) || !rt->chip)
		return;

	chip = rt->chip;
	lock = rt_chip_play_lock(chip);
	chunk = rt_chip_stream_chunk(chip);

	/*
	 * FACT: work_proc 0x6840 cancel_work_sync()
	 * FACT: 0x6844..0x686c 对 (cfg_addr_base + 0x72) 做 update_bits(mask=0xc, val=0)
	 */
	cancel_work_sync(&rt->erase_work);

	rc = haptics_masked_write(chip, rt_chip_cfg_addr_base(chip),
				  HAP_CFG_CAL_EN_REG, HAP_CFG_CAL_EN_FIFO_START_MASK, 0);
	if (rc < 0)
		dev_err(rt_chip_dev(chip), "RealityTap clear FIFO start fail, rc=%d\n", rc);

	/* FACT: 0x687c..0x68ac —— 等用户态写 0x55，usleep_range(1000,1001) 最多 100 次 */
	s = rt_cur_slot(rt);
	if (s && READ_ONCE(s->magic) != RT_MAGIC_DATA &&
	    READ_ONCE(s->magic) != RT_MAGIC_END) {
		int wait;

		for (wait = 0; wait < 100; wait++) {
			if (READ_ONCE(s->magic) == RT_MAGIC_DATA ||
			    READ_ONCE(s->magic) == RT_MAGIC_END)
				break;
			usleep_range(1000, 1001);
		}
	}

	if (s && READ_ONCE(s->magic) == RT_MAGIC_DATA) {
		total = realitytap_fill_chunk(rt, chunk);
		if (total > 0) {
			/* FACT: 0x71d4..0x7200 —— 供电、等 hboost、使能播放 */
			rc = haptics_enable_hpwr_vreg(chip, true);
			if (rc < 0)
				dev_err(rt_chip_dev(chip), "RealityTap enable hpwr fail, rc=%d\n", rc);
			else {
				rc = haptics_wait_hboost_ready(chip);
				if (rc < 0)
					dev_err(rt_chip_dev(chip), "RealityTap wait hboost fail, rc=%d\n", rc);
				else {
					rc = haptics_enable_play(chip, true);
					if (rc < 0)
						dev_err(rt_chip_dev(chip), "RealityTap enable play fail, rc=%d\n", rc);
				}
			}
		}
	}

	if (READ_ONCE(rt->mode)) {
		unsigned long flags;

		/*
		 * FACT: 0x7254..0x7260 queue_work_on(WORK_CPU_UNBOUND, system_wq, ...)
		 * 与 realitytap_exit 的 dead 置位共用 g_rt_lock，保证 cancel_work_sync
		 * 返回后不会再有新的实例入队。
		 */
		spin_lock_irqsave(&g_rt_lock, flags);
		if (g_rt == rt && !rt->dead)
			queue_work_on(WORK_CPU_UNBOUND, system_wq,
				      &rt->stream_work);
		spin_unlock_irqrestore(&g_rt_lock, flags);

		return;
	}

	/* 流结束：停播并把偏移清零（FACT: 0x6d44 haptics_stop_fifo_play 在 play.lock 下） */
	mutex_lock(lock);
	haptics_stop_fifo_play(chip);
	mutex_unlock(lock);

	mutex_lock(&rt->ring_lock);
	rt->offset = 0;
	mutex_unlock(&rt->ring_lock);

	if (!READ_ONCE(rt->dead) && rt_chip_fifo_irq(chip) > 0)
		enable_irq(rt_chip_fifo_irq(chip));
}

/*
 * 供 fifo_empty_irq_handler 调用：把下一块槽数据推给 FIFO。
 * 返回 true 表示本次 IRQ 已由 realitytap 处理。
 *
 * FACT: ROM 的 handler 1648 B 比我方 732 B 多出的正是这段（0x50d4..0x51c4）。
 *
 * 仅允许在 IRQ 线程上下文调用：不取 ctx 引用，依赖 realitytap_exit 中
 * synchronize_irq() 保证 handler 返回前 ctx 不会被释放。
 */
bool realitytap_stream_active(struct haptics_chip *chip)
{
	unsigned long flags;
	bool active;

	spin_lock_irqsave(&g_rt_lock, flags);
	active = g_rt && !g_rt->dead && g_rt->chip == chip &&
		 READ_ONCE(g_rt->mode);
	spin_unlock_irqrestore(&g_rt_lock, flags);

	return active;
}

void realitytap_schedule_erase(struct haptics_chip *chip)
{
	unsigned long flags;

	spin_lock_irqsave(&g_rt_lock, flags);
	if (g_rt && !g_rt->dead && g_rt->chip == chip)
		queue_work_on(WORK_CPU_UNBOUND, system_wq, &g_rt->erase_work);
	spin_unlock_irqrestore(&g_rt_lock, flags);
}

bool realitytap_irq_drain(struct haptics_chip *chip)
{
	struct realitytap_ctx *rt;
	u32 chunk;
	bool handled;

	rt = realitytap_ctx_peek(chip);
	if (!rt || !READ_ONCE(rt->mode))
		return false;

	chunk = rt_chip_stream_chunk(chip);
	handled = realitytap_fill_chunk(rt, chunk) > 0;
	if (!handled) {
		/* 没有新数据：交给主 handler 处理 FIFO 空/停播逻辑 */
		return false;
	}

	if (READ_ONCE(rt->mode)) {
		unsigned long flags;

		spin_lock_irqsave(&g_rt_lock, flags);
		if (g_rt == rt && !rt->dead && READ_ONCE(rt->mode))
			queue_work_on(WORK_CPU_UNBOUND, system_wq,
				      &rt->stream_work);
		spin_unlock_irqrestore(&g_rt_lock, flags);
	}

	return true;
}

/* ---------------------------------------------------------------- */
/* 文件操作                                                         */
/* ---------------------------------------------------------------- */

static int realitytap_file_open(struct inode *inode, struct file *filp)
{
	struct realitytap_ctx *rt;

	/* 只有 g_rt 已发布且未移除时才允许打开；refs 保证 ctx 在 release 前存活 */
	rt = realitytap_ctx_get();
	if (!rt) {
		pr_info("awa RealityTap open: device unavailable\n");
		return -ENODEV;
	}

	/* FACT: 0xd5ec try_module_get(THIS_MODULE)，失败 -ENODEV(-0x13) */
	if (!try_module_get(THIS_MODULE)) {
		realitytap_ctx_put(rt);
		return -ENODEV;
	}

	/*
	 * 与 realitytap_exit 的 io_lock 排空点配合：若设备已判定移除，
	 * 立刻回滚；否则在持锁期间 chip 一定仍有效。
	 */
	mutex_lock(&rt->io_lock);
	if (rt->dead) {
		mutex_unlock(&rt->io_lock);
		realitytap_ctx_put(rt);
		module_put(THIS_MODULE);
		return -ENODEV;
	}

	/* FACT: 0xd5f4..0xd600 filp->private_data = g_realitytap_ptr */
	filp->private_data = rt;

	dev_info(rt_chip_dev(rt->chip), "awa RealityTap open\n");
	mutex_unlock(&rt->io_lock);
	return 0;
}

static int realitytap_file_release(struct inode *inode, struct file *filp)
{
	struct realitytap_ctx *rt = filp->private_data;

	/* FACT: 0xd62c filp->private_data = NULL */
	filp->private_data = NULL;

	if (rt) {
		mutex_lock(&rt->io_lock);
		if (!rt->dead)
			dev_info(rt_chip_dev(rt->chip), "awa RealityTap release\n");
		mutex_unlock(&rt->io_lock);

		realitytap_ctx_put(rt);
	}

	/* FACT: 0xd650 module_put(THIS_MODULE) */
	module_put(THIS_MODULE);
	return 0;
}

static ssize_t realitytap_file_read(struct file *filp, char __user *buf,
				    size_t count, loff_t *ppos)
{
	/* FACT: 0xcf94 `mov x0,x2; ret` —— 无操作，直接返回 count */
	return (ssize_t)count;
}

static ssize_t realitytap_file_write(struct file *filp, const char __user *buf,
				     size_t count, loff_t *ppos)
{
	/* FACT: 0xcfa0 `mov x0,x2; ret` */
	return (ssize_t)count;
}

static void realitytap_vma_open(struct vm_area_struct *vma)
{
	struct realitytap_ctx *rt = vma->vm_private_data;

	if (!rt)
		return;

	/* 父 VMA 持有的引用保证 refs > 0 */
	refcount_inc(&rt->refs);

	/*
	 * VMA 可以比 fd 活得更久（mmap 后 close(fd)），vm_ops 又位于本模块
	 * 的 .text 中，因此每个 VMA 必须自己钉住模块，防止 munmap 时模块已卸载。
	 */
	__module_get(THIS_MODULE);
}

static void realitytap_vma_close(struct vm_area_struct *vma)
{
	struct realitytap_ctx *rt = vma->vm_private_data;

	if (!rt)
		return;

	realitytap_ctx_put(rt);
	module_put(THIS_MODULE);
}

static const struct vm_operations_struct realitytap_vm_ops = {
	.open	= realitytap_vma_open,
	.close	= realitytap_vma_close,
};

static int realitytap_file_mmap(struct file *filp, struct vm_area_struct *vma)
{
	struct realitytap_ctx *rt = filp->private_data;
	unsigned long phys;
	int rc;

	/*
	 * FACT: 0xd48c..0xd4b4 —— vma->vm_page_prot 必须等于 RW+SHARED 的
	 *       protection_map 值（ROM: vm_get_page_prot(mm->def_flags | 0xfb)，
	 *       0xfb = VM_READ|VM_WRITE|VM_SHARED|VM_MAY*）。
	 *       原实现用 vm_get_page_prot(vma->vm_flags) 与 vma->vm_page_prot
	 *       自比，恒等，等于没做检查；此处按 ROM 语义修正：只读、MAP_PRIVATE
	 *       或带 VM_EXEC 的映射一律 -EPERM。
	 */
	if (pgprot_val(vma->vm_page_prot) !=
	    pgprot_val(vm_get_page_prot(VM_READ | VM_WRITE | VM_SHARED)))
		return -EPERM;

	/* FACT: 0xd4b8..0xd4c4 —— 必须恰好 16 KB，否则 -ENOMEM(-0xc) */
	if ((vma->vm_end - vma->vm_start) != RT_PAGE_SIZE)
		return -ENOMEM;

	/* UNKNOWN: filp->private_data 未判空（ROM 同样不判）；此处补判防空指针 */
	if (!rt)
		return -ENODEV;

	mutex_lock(&rt->io_lock);
	if (rt->dead || !rt->page) {
		mutex_unlock(&rt->io_lock);
		return -ENODEV;
	}

	dev_info(rt_chip_dev(rt->chip), "awa RealityTap mmap\n");

	/*
	 * FACT: 0xd4c8..0xd508 —— 把私有页虚拟地址换算成物理地址后取 PFN：
	 *   rd >= PAGE_OFFSET ? x - PAGE_OFFSET + memstart_addr : x - kimage_voffset
	 * 这正是内核 __pa() 的定义，这里直接复用。
	 */
	phys = __pa((void *)rt->page);

	rc = remap_pfn_range(vma, vma->vm_start, phys >> PAGE_SHIFT,
			     RT_PAGE_SIZE, vma->vm_page_prot);
	if (rc < 0) {
		dev_err(rt_chip_dev(rt->chip), "awa RealityTap mmap failed, rc=%d\n", rc);
	} else {
		/*
		 * 让 VMA 自己也持有一份 ctx 引用：设备先被移除时，私有页要等到
		 * 最后一个映射 munmap（或进程退出）后才可能被释放，避免用户态
		 * 继续访问已归还伙伴系统的页。
		 */
		vma->vm_ops = &realitytap_vm_ops;
		vma->vm_private_data = rt;
		refcount_inc(&rt->refs);
		__module_get(THIS_MODULE);
	}

	mutex_unlock(&rt->io_lock);
	return rc;
}

/*
 * FACT: realitytap_file_unlocked_ioctl 0xcfac
 *       跳表 .rodata+0xd4 共 17 项，cmd ∈ [0x5203, 0x5213]；
 *       越界/空洞命令打印 "unknown cmd" 后返回 0（不是 -EINVAL）。
 */
static long realitytap_file_unlocked_ioctl(struct file *filp, unsigned int cmd,
					   unsigned long arg)
{
	struct realitytap_ctx *rt = filp->private_data;
	struct haptics_chip *chip;
	struct mutex *lock;
	u32 val32 = 0;
	long ret = 0;

	if (!rt)
		return -ENODEV;

	/* 与 realitytap_exit 互斥：dead 之后一律拒绝，且保证 chip 在本函数内有效 */
	mutex_lock(&rt->io_lock);
	if (rt->dead || !rt->chip) {
		mutex_unlock(&rt->io_lock);
		return -ENODEV;
	}

	chip = rt->chip;
	lock = rt_chip_play_lock(chip);

	dev_info(rt_chip_dev(chip), "enter, cmd=0x%x, arg=0x%lx\n", cmd, arg);

	if (cmd < REALITYTAP_CMD_FIRST || cmd > REALITYTAP_CMD_LAST) {
		dev_err(rt_chip_dev(chip), "%s, unknown cmd\n", __func__);
		ret = 0;
		goto out;
	}

	switch (cmd) {
	case REALITYTAP_GET_HWINFO:
		/* FACT: 0xd104..0xd1a4 —— 固定值 5，copy_to_user 4 字节 */
		dev_info(rt_chip_dev(chip), "cmd REALITYTAP_GET_HWINFO\n");
		val32 = REALITYTAP_GET_HWINFO_VAL;
		ret = copy_to_user((void __user *)arg, &val32, sizeof(val32)) ?
			-EFAULT : 0;
		goto out;

	case REALITYTAP_SETTING_GAIN:
		/*
		 * FACT: 0xd064..0xd0a0 —— gain = vmax * min(arg,128) / 128
		 *       （shl 7 / csel 0x80 的写法等价于 min + 移位）。
		 */
		dev_info(rt_chip_dev(chip), "cmd REALITYTAP_SETTING_GAIN\n");
		{
			u32 scale = (arg > 128) ? 128 : (u32)arg;

			val32 = rt_chip_vmax_mv(chip) * scale / 128;
		}
		ret = haptics_set_vmax_mv(chip, val32);
		if (ret < 0)
			dev_err(rt_chip_dev(chip), "set gain failed, rc=%ld\n", ret);
		goto out;

	case 0x5206:
	case 0x5209:
		/* FACT: 跳表中这两项指向 0xd038（直接 return 0） */
		ret = 0;
		goto out;

	case REALITYTAP_STREAM_MODE:
		/*
		 * FACT: 0xd0a8..0xd100
		 *   printk("cmd REALITYTAP_STREAM_MODE")
		 *   cancel_work_sync(&rt_stream_work)
		 *   mutex_lock(play.lock); haptics_stop_fifo_play(); mutex_unlock()
		 *   queue_work_on(WORK_CPU_UNBOUND, system_highpri_wq, &rt_stream_work)
		 */
		dev_info(rt_chip_dev(chip), "cmd REALITYTAP_STREAM_MODE\n");
		cancel_work_sync(&rt->stream_work);
		rt->mode = 1;
		mutex_lock(&rt->ring_lock);
		rt->offset = 0;
		mutex_unlock(&rt->ring_lock);
		mutex_lock(lock);
		haptics_stop_fifo_play(chip);
		mutex_unlock(lock);
		queue_work_on(WORK_CPU_UNBOUND, system_highpri_wq, &rt->stream_work);
		ret = 0;
		goto out;

	case REALITYTAP_GET_F0:
		/*
		 * FACT: 0xd1ec..0xd248 / 0xd2cc..0xd338
		 *   f0 = 1000000 / chip->config.cl_t_lra_us; 为 0 → -EINVAL
		 *   返回 10 * f0（单位 0.1 Hz）
		 */
		dev_info(rt_chip_dev(chip), "cmd REALITYTAP_GET_F0\n");
		{
			u32 period = rt_chip_cl_t_lra_us(chip);

			if (!period) {
				dev_err(rt_chip_dev(chip), "awa RealityTap get f0 error, ret=%d\n",
					-EINVAL);
				ret = -EINVAL;
				goto out;
			}
			val32 = 1000000 / period;
			dev_info(rt_chip_dev(chip), "awa RealityTap get f0 =%d\n", val32);
			val32 *= 10;
		}
		ret = copy_to_user((void __user *)arg, &val32, sizeof(val32)) ?
			-EFAULT : 0;
		goto out;

	case REALITYTAP_STOP_MODE:
		/*
		 * FACT: 0xd24c..0xd2a4
		 *   cancel_work_sync; mutex_lock; realitytap_clean_buf();
		 *   chip->[0x9c] = 1; haptics_set_fifo_empty_threshold(chip, 0);
		 *   haptics_stop_fifo_play(); mutex_unlock()
		 */
		dev_info(rt_chip_dev(chip), "cmd REALITYTAP_STOP_MODE\n");
		cancel_work_sync(&rt->stream_work);
		rt->mode = 0;
		mutex_lock(lock);
		realitytap_clean_buf(chip);
		rt_chip_mark_stream_stopped(chip);
		haptics_set_fifo_empty_threshold(chip, 0);
		haptics_stop_fifo_play(chip);
		mutex_unlock(lock);
		ret = 0;
		goto out;

	case REALITYTAP_CALIBRATE:
		/* FACT: 0xd02c..0xd030 mov x0,chip; bl lra_f0_calibrate */
		ret = lra_f0_calibrate(chip);
		if (ret < 0)
			dev_err(rt_chip_dev(chip), "lra_f0_calibrate failed, rc=%ld\n", ret);
		goto out;

	default:
		/* FACT: 0xd2ac..0xd2c8 —— 打印 unknown cmd 后返回 0 */
		dev_err(rt_chip_dev(chip), "%s, unknown cmd\n", __func__);
		ret = 0;
		goto out;
	}

out:
	mutex_unlock(&rt->io_lock);
	return ret;
}

static const struct file_operations realitytap_fops = {
	.owner		= THIS_MODULE,
	.read		= realitytap_file_read,
	.write		= realitytap_file_write,
	.unlocked_ioctl	= realitytap_file_unlocked_ioctl,
	.mmap		= realitytap_file_mmap,
	.open		= realitytap_file_open,
	.release	= realitytap_file_release,
	.llseek		= no_llseek,
};

/* ---------------------------------------------------------------- */
/* 初始化 / 退出                                                    */
/* ---------------------------------------------------------------- */

int realitytap_init(struct haptics_chip *chip)
{
	struct realitytap_ctx *rt;
	unsigned long flags;
	int rc;

	/*
	 * 用户态 ABI 的编译期锚点：magic+0x00 / len+0x02 / 保留+0x08 /
	 * 保留+0x10 / data+0x18 / 槽距 0x400。任何字段调整都必须先过这里。
	 */
	BUILD_BUG_ON(offsetof(struct realitytap_slot, magic) != 0x00);
	BUILD_BUG_ON(offsetof(struct realitytap_slot, len) != 0x02);
	BUILD_BUG_ON(offsetof(struct realitytap_slot, rsv2) != 0x08);
	BUILD_BUG_ON(offsetof(struct realitytap_slot, rsv4) != 0x10);
	BUILD_BUG_ON(offsetof(struct realitytap_slot, data) != 0x18);
	BUILD_BUG_ON(sizeof(struct realitytap_slot) != RT_SLOT_SIZE);

	mutex_lock(&g_rt_mutex);
	if (g_rt) {
		mutex_unlock(&g_rt_mutex);
		return -EBUSY;
	}

	rt = kzalloc(sizeof(*rt), RT_GFP_KERNEL);
	if (!rt) {
		mutex_unlock(&g_rt_mutex);
		return -ENOMEM;
	}

	rt->chip = chip;
	refcount_set(&rt->refs, 1);	/* registry 引用，exit 时释放 */
	mutex_init(&rt->io_lock);
	mutex_init(&rt->ring_lock);

	rc = realitytap_slot_alloc(rt);
	if (rc < 0)
		goto err_ctx;

	INIT_WORK(&rt->stream_work, realitytap_work_proc);
	INIT_WORK(&rt->erase_work, realitytap_erase_work_proc);

	/* FACT: .data+0x7a8 realitytap_misc{ minor=MISC_DYNAMIC_MINOR(255),
	 *       name="awa_realitytap_dev"(.rodata.str1.1+0x1e27), fops=.rodata+0x1348 } */
	rt->misc.minor = MISC_DYNAMIC_MINOR;
	rt->misc.name = REALITYTAP_DEV_NAME;
	rt->misc.fops = &realitytap_fops;

	/* 先发布 g_rt：misc_register 内 device_add 可能触发 udev 打开设备节点，
	 * 若此时 g_rt 仍为空会误返回 -ENODEV。注册失败则回滚发布。 */
	spin_lock_irqsave(&g_rt_lock, flags);
	g_rt = rt;
	spin_unlock_irqrestore(&g_rt_lock, flags);

	rc = misc_register(&rt->misc);
	if (rc < 0) {
		dev_err(rt_chip_dev(chip), "register realitytap misc device failed, rc=%d\n", rc);
		spin_lock_irqsave(&g_rt_lock, flags);
		if (g_rt == rt)
			g_rt = NULL;
		spin_unlock_irqrestore(&g_rt_lock, flags);
		goto err_work;
	}
	rt->misc_registered = true;

	mutex_unlock(&g_rt_mutex);
	return 0;

err_work:
	cancel_work_sync(&rt->stream_work);
	cancel_work_sync(&rt->erase_work);
	/* g_rt 已回滚；用引用计数释放，兼容注册期间已被打开的理论情况 */
	realitytap_ctx_put(rt);
	mutex_unlock(&g_rt_mutex);
	return rc;
err_ctx:
	kfree(rt);	/* 从未发布，refs 尚未被任何路径取用 */
	mutex_unlock(&g_rt_mutex);
	return rc;
}

void realitytap_exit(struct haptics_chip *chip)
{
	struct realitytap_ctx *rt;
	unsigned long flags;
	int irq;

	mutex_lock(&g_rt_mutex);
	rt = g_rt;
	if (!rt || rt->chip != chip) {
		mutex_unlock(&g_rt_mutex);
		return;
	}

	/*
	 * 1) 先让所有新路径失败：g_rt 清空 + dead 置位与所有 queue_work 的
	 *    判活共用 g_rt_lock，因此 cancel_work_sync 之后不会再有 work 入队。
	 */
	spin_lock_irqsave(&g_rt_lock, flags);
	g_rt = NULL;
	rt->dead = true;
	WRITE_ONCE(rt->mode, 0);
	spin_unlock_irqrestore(&g_rt_lock, flags);

	/* 2) 摘除设备节点，后续 open() 由 VFS 直接 -ENODEV。 */
	if (rt->misc_registered) {
		misc_deregister(&rt->misc);
		rt->misc_registered = false;
	}

	/*
	 * 3) 排空已通过 dead 检查、正在执行中的 file 操作；io_lock 与
	 *    open/ioctl/mmap/release 对称，保证本函数返回后 chip 不再被触达。
	 */
	mutex_lock(&rt->io_lock);
	mutex_unlock(&rt->io_lock);

	/*
	 * 4) 等待可能仍在 IRQ 线程里的 handler：它在 g_rt 清空后不会再触达
	 *    rt，而在清空之前启动的那次由 synchronize_irq 等其结束。
	 */
	irq = rt_chip_fifo_irq(chip);
	if (irq > 0)
		synchronize_irq(irq);

	/* 5) 取消 work（此时已不可能被重新入队）。 */
	cancel_work_sync(&rt->stream_work);
	cancel_work_sync(&rt->erase_work);

	/*
	 * 6) 释放 registry 引用。若仍有打开的 fd 或 VMA，ctx（含私有页）
	 *    由最后一个 release/vma_close 释放，绝不提前归还页。
	 */
	realitytap_ctx_put(rt);

	mutex_unlock(&g_rt_mutex);
}
