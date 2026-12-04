/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * qcom-hv-haptics-realitytap.h - Meizu/AWA "realitytap" 字符设备的共享声明
 *
 * 逆向来源: /mods/vendor_dlkm/qcom-hv-haptics.ko (未 strip), 本文所有常量/偏移
 * 均可在取证卷 HAPTICS-EV.md 与 disasm/ 中找到对应证据。
 *
 * 本头文件不含任何 #include: 由包含者在 linux/types.h 之后包含。
 */
#ifndef _QCOM_HV_HAPTICS_REALITYTAP_H
#define _QCOM_HV_HAPTICS_REALITYTAP_H

/* ------------------------------------------------------------------ */
/* 私有页 / 槽环 布局 (FACT: ROM probe 0x3cf0..0x3dd8, work_proc 0x6b48) */
/* ------------------------------------------------------------------ */
#define RT_SLOT_SIZE		0x400	/* 每槽 1024 B */
#define RT_SLOT_NUM		16	/* order-2 = 4 page = 16 KB = 16 槽 */
#define RT_SLOT_DATA_OFF	0x18	/* 负载起始 (+0x18, 由 memcpy 源地址证实) */
#define RT_SLOT_DATA_LEN	(RT_SLOT_SIZE - RT_SLOT_DATA_OFF)	/* 1000 */
#define RT_PAGE_SIZE		(RT_SLOT_SIZE * RT_SLOT_NUM)		/* 16 KB */
#define RT_BUF_SIZE		(RT_SLOT_NUM * RT_SLOT_DATA_LEN)	/* 16000 B 暂存 */

#define RT_MAGIC_DATA		0x55	/* 用户态: 本槽有数据 */
#define RT_MAGIC_END		0xAA	/* 用户态: 流结束 */
#define RT_MAGIC_DONE		0xFF	/* 内核: 本槽已消费 */

/* FACT: 单次搬运上限按 hw_type 分派 (work_proc 0x6968..0x69d4) */
#define RT_CHUNK_HAP520		0x280	/* 640 */
#define RT_CHUNK_HAP520_MV	0x400	/* 1024 */
#define RT_CHUNK_DEFAULT	0x280

/* ioctl 命令 (FACT: 跳表 .rodata+0xd4, 17 项, cmd-0x5203 <= 0x10) */
#define REALITYTAP_GET_HWINFO		0x5203
#define REALITYTAP_SETTING_GAIN		0x5205
#define REALITYTAP_STREAM_MODE		0x520a
#define REALITYTAP_GET_F0		0x5211
#define REALITYTAP_STOP_MODE		0x5212
#define REALITYTAP_CALIBRATE		0x5213
#define REALITYTAP_CMD_FIRST		0x5203
#define REALITYTAP_CMD_LAST		0x5213

#define REALITYTAP_DEV_NAME		"awa_realitytap_dev"
#define REALITYTAP_GET_HWINFO_VAL	5	/* FACT: 0x5203 返回常量 5 */

/* UNKNOWN: ROM chip+0x9c 的语义仅由 STOP_MODE 的 str w8(=1) 推出,
 *          这里映射为 fifo_status.written_done = 1 (见 rt_chip_mark_stream_stopped) */

/*
 * 槽头 ABI（用户态契约，布局不可变）:
 *   +0x00 magic / +0x02 s16 len / +0x08 保留 / +0x10 保留 / +0x18 data。
 * ROM 在 +0x08 存放"指向下一槽"的内核虚拟地址（环形链表）；该地址对
 * 用户态无意义（KASLR 后更不可解析），且共享页用户可写，任何内核指针
 * 落在共享页都等于地址泄露 + 用户可控环次序。P10-R1 起内核改用 ctx 内
 * 私有索引游标 (slot_idx + 1) % RT_SLOT_NUM 步进，+0x08 恒为 0、
 * 内核永不读取。字段本身保留以维持 0x18 数据偏移和 0x400 槽距。
 */
struct realitytap_slot {
	u8	magic;			/* +0x00: 0x55/0xAA/0xFF */
	u8	rsv0;			/* +0x01 */
	s16	len;			/* +0x02: 负载字节数 <= 1000 */
	u32	rsv1;			/* +0x04 */
	u32	rsv2;			/* +0x08: 保留（原 ROM next 槽位），恒 0，永不读取 */
	u32	rsv3;			/* +0x0c: 保留，恒 0，永不读取 */
	u64	rsv4;			/* +0x10: UNKNOWN, 未见访问；恒 0，永不读取 */
	u8	data[RT_SLOT_DATA_LEN];	/* +0x18: 用户态负载 (1000 B) */
};

struct haptics_chip;	/* 不透明: 定义在 qcom-hv-haptics.c */

/* ---- 由主驱动实现的胶水 (patch 见 INTEGRATION.md §2) ---- */
struct device *rt_chip_dev(struct haptics_chip *chip);
struct mutex *rt_chip_play_lock(struct haptics_chip *chip);
u32  rt_chip_cl_t_lra_us(struct haptics_chip *chip);
u32  rt_chip_t_lra_us(struct haptics_chip *chip);	/* 开环周期 */
void rt_chip_set_cl_t_lra_us(struct haptics_chip *chip, u32 us);
u32  rt_chip_vmax_mv(struct haptics_chip *chip);
u16  rt_chip_cfg_addr_base(struct haptics_chip *chip);
bool rt_chip_measure_impedance(struct haptics_chip *chip);
bool rt_chip_fifo_busy(struct haptics_chip *chip);
bool rt_chip_pbs_ready(struct haptics_chip *chip);
int  rt_chip_check_hw_type(struct haptics_chip *chip);	/* 0 或 -EOPNOTSUPP */
struct nvmem_device *rt_chip_hap_cfg_nvmem(struct haptics_chip *chip);
void rt_chip_set_in_calibration(struct haptics_chip *chip, bool on);
void rt_chip_mark_stream_stopped(struct haptics_chip *chip);
u32  rt_chip_stream_chunk(struct haptics_chip *chip);
u32  rt_chip_fifo_mmap_len(struct haptics_chip *chip);
u16  rt_chip_ptn_addr_base(struct haptics_chip *chip);
int  rt_chip_update_ptn_bits(struct haptics_chip *chip, u8 offset,
			     u8 mask, u8 val);
int  rt_chip_fifo_irq(struct haptics_chip *chip);

/* ---- 由主驱动 de-static 后导出 (patch 见 INTEGRATION.md §1) ---- */
int  haptics_read(struct haptics_chip *chip, u16 base, u8 offset, u8 *val, u32 length);
int  haptics_write(struct haptics_chip *chip, u16 base, u8 offset, u8 *val, u32 length);
int  haptics_masked_write(struct haptics_chip *chip, u16 base, u8 offset, u8 mask, u8 val);
int  haptics_enable_play(struct haptics_chip *chip, bool en);
int  haptics_set_vmax_mv(struct haptics_chip *chip, u32 vmax_mv);
int  haptics_set_fifo_empty_threshold(struct haptics_chip *chip, u32 thresh);
int  haptics_stop_fifo_play(struct haptics_chip *chip);
int  haptics_update_memory_data(struct haptics_chip *chip, u8 *data, u32 length);
int  haptics_get_available_fifo_memory(struct haptics_chip *chip);
int  haptics_enable_hpwr_vreg(struct haptics_chip *chip, bool en);
int  haptics_wait_hboost_ready(struct haptics_chip *chip);
int  haptics_clear_fault(struct haptics_chip *chip);
int  haptics_detect_lra_frequency(struct haptics_chip *chip);
int  haptics_detect_lra_impedance(struct haptics_chip *chip);
int  haptics_measure_realtime_lra_impedance(struct haptics_chip *chip);
int  haptics_start_auto_brake_calibration(struct haptics_chip *chip);
int  haptics_get_closeloop_lra_period(struct haptics_chip *chip, bool in_boot);
int  haptics_start_lra_calibrate(struct haptics_chip *chip);
int  haptics_get_fifo_fill_status(struct haptics_chip *chip, u32 *fill);
int  haptics_update_fifo_samples(struct haptics_chip *chip, u8 *data,
				 u32 length, bool inc_fifo);

/* ---- 本模块对外（ROM 中同为全局符号，semantic parity） ---- */
void realitytap_clean_buf(struct haptics_chip *chip);
void realitytap_work_proc(struct work_struct *work);
void realitytap_erase_work_proc(struct work_struct *work);

int  realitytap_init(struct haptics_chip *chip);
void realitytap_exit(struct haptics_chip *chip);
bool realitytap_irq_drain(struct haptics_chip *chip);
bool realitytap_stream_active(struct haptics_chip *chip);
void realitytap_schedule_erase(struct haptics_chip *chip);
int  lra_f0_calibrate(struct haptics_chip *chip);

#endif /* _QCOM_HV_HAPTICS_REALITYTAP_H */
