// SPDX-License-Identifier: GPL-2.0-only
/*
 * icc_video_camera_regulator_workaround_{lock,unlock}
 *
 * 恢复依据（ROM 反汇编 + 重定位，非猜测）：
 *   msm-mmrm.ko::.text
 *     4054 <icc_video_camera_regulator_workaround_lock>:
 *       adrp x0, .data+0x120 ; add x0,x0,#0 ; bl mutex_lock
 *     407c <icc_video_camera_regulator_workaround_unlock>:
 *       adrp x0, .data+0x120 ; add x0,x0,#0 ; bl mutex_unlock
 *   R_AARCH64_ADR_PREL_PG_HI21/ADD_ABS_LO12_NC -> .data+0x120 (同一 mutex)
 *   R_AARCH64_CALL26 -> mutex_lock / mutex_unlock
 * 导出：__ksymtab + __kcrctab 均存在；ROM CRC：
 *   lock   = 0xdd105f74
 *   unlock = 0x1f4a43e4
 * 消费者：camera.ko, msm_video.ko（ROM 中均为 U 引用，已核实）
 */
#include <linux/module.h>
#include <linux/mutex.h>

static DEFINE_MUTEX(icc_video_camera_regulator_lock);

void icc_video_camera_regulator_workaround_lock(void)
{
	mutex_lock(&icc_video_camera_regulator_lock);
}
EXPORT_SYMBOL(icc_video_camera_regulator_workaround_lock);

void icc_video_camera_regulator_workaround_unlock(void)
{
	mutex_unlock(&icc_video_camera_regulator_lock);
}
EXPORT_SYMBOL(icc_video_camera_regulator_workaround_unlock);
