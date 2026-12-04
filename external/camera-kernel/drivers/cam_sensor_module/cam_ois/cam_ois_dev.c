// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2017-2021, The Linux Foundation. All rights reserved.
 * Copyright (c) 2022-2023 Qualcomm Innovation Center, Inc. All rights reserved.
 */

#include "cam_ois_dev.h"
#include "cam_req_mgr_dev.h"
#include "cam_ois_soc.h"
#include "cam_ois_core.h"
#include "meizu_cam.h"
#include "mz_ois_kernel_control.h"
#include "mz_ois_kernel_xy.h"
#include "mz_ois_reset_kernel.h"
#include "mz_ois_kernel_cali_data.h"
#include "mz_ois_enable_cci_attr.h"
#include "mz_ois_cali_attr.h"
#include "mz_ois_angle_attr.h"
#include "mz_ois_sanity_attr.h"
#include "mz_dw9784_cci_ops.h"
#include "mz_ois_reg_data_attr.h"
#include "cam_debug_util.h"
#include "camera_main.h"
#include "cam_compat.h"

static struct cam_i3c_ois_data {
	struct cam_ois_ctrl_t                       *o_ctrl;
	struct completion                            probe_complete;
} g_i3c_ois_data[MAX_CAMERAS];

struct completion *cam_ois_get_i3c_completion(uint32_t index)
{
	return &g_i3c_ois_data[index].probe_complete;
}

static int cam_ois_subdev_close_internal(struct v4l2_subdev *sd,
	struct v4l2_subdev_fh *fh)
{
	struct cam_ois_ctrl_t *o_ctrl =
		v4l2_get_subdevdata(sd);

	if (!o_ctrl) {
		CAM_ERR(CAM_OIS, "o_ctrl ptr is NULL");
			return -EINVAL;
	}

	mutex_lock(&(o_ctrl->ois_mutex));
	cam_ois_shutdown(o_ctrl);
	mutex_unlock(&(o_ctrl->ois_mutex));

	return 0;
}

static int cam_ois_subdev_close(struct v4l2_subdev *sd,
	struct v4l2_subdev_fh *fh)
{
	bool crm_active = cam_req_mgr_is_open();

	if (crm_active) {
		CAM_DBG(CAM_OIS, "CRM is ACTIVE, close should be from CRM");
		return 0;
	}

	return cam_ois_subdev_close_internal(sd, fh);
}

static long cam_ois_subdev_ioctl(struct v4l2_subdev *sd,
	unsigned int cmd, void *arg)
{
	int                       rc     = 0;
	struct cam_ois_ctrl_t *o_ctrl = v4l2_get_subdevdata(sd);

	switch (cmd) {
	case VIDIOC_CAM_CONTROL:
		rc = cam_ois_driver_cmd(o_ctrl, arg);
		if (rc)
			CAM_ERR(CAM_OIS,
				"Failed with driver cmd: %d", rc);
		break;
	case CAM_SD_SHUTDOWN:
		if (!cam_req_mgr_is_shutdown()) {
			CAM_ERR(CAM_CORE, "SD shouldn't come from user space");
			return 0;
		}
		rc = cam_ois_subdev_close_internal(sd, NULL);
		break;
	default:
		CAM_ERR(CAM_OIS, "Wrong IOCTL cmd: %u", cmd);
		rc = -ENOIOCTLCMD;
		break;
	}

	return rc;
}

static int32_t cam_ois_update_i2c_info(struct cam_ois_ctrl_t *o_ctrl,
	struct cam_ois_i2c_info_t *i2c_info)
{
	struct cam_sensor_cci_client        *cci_client = NULL;

	if (o_ctrl->io_master_info.master_type == CCI_MASTER) {
		cci_client = o_ctrl->io_master_info.cci_client;
		if (!cci_client) {
			CAM_ERR(CAM_OIS, "failed: cci_client %pK",
				cci_client);
			return -EINVAL;
		}
		cci_client->cci_i2c_master = o_ctrl->cci_i2c_master;
		cci_client->sid = (i2c_info->slave_addr) >> 1;
		cci_client->retries = 3;
		cci_client->id_map = 0;
		cci_client->i2c_freq_mode = i2c_info->i2c_freq_mode;
	}

	return 0;
}

#ifdef CONFIG_COMPAT
static long cam_ois_init_subdev_do_ioctl(struct v4l2_subdev *sd,
	unsigned int cmd, unsigned long arg)
{
	struct cam_control cmd_data;
	int32_t rc = 0;

	if (copy_from_user(&cmd_data, (void __user *)arg,
		sizeof(cmd_data))) {
		CAM_ERR(CAM_OIS,
			"Failed to copy from user_ptr=%pK size=%zu",
			(void __user *)arg, sizeof(cmd_data));
		return -EFAULT;
	}

	switch (cmd) {
	case VIDIOC_CAM_CONTROL:
		rc = cam_ois_subdev_ioctl(sd, cmd, &cmd_data);
		if (rc) {
			CAM_ERR(CAM_OIS,
				"Failed in ois suddev handling rc %d",
				rc);
			return rc;
		}
		break;
	default:
		CAM_ERR(CAM_OIS, "Invalid compat ioctl: %d", cmd);
		rc = -ENOIOCTLCMD;
		break;
	}

	if (!rc) {
		if (copy_to_user((void __user *)arg, &cmd_data,
			sizeof(cmd_data))) {
			CAM_ERR(CAM_OIS,
				"Failed to copy from user_ptr=%pK size=%zu",
				(void __user *)arg, sizeof(cmd_data));
			rc = -EFAULT;
		}
	}
	return rc;
}
#endif

static const struct v4l2_subdev_internal_ops cam_ois_internal_ops = {
	.close = cam_ois_subdev_close,
};

static struct v4l2_subdev_core_ops cam_ois_subdev_core_ops = {
	.ioctl = cam_ois_subdev_ioctl,
#ifdef CONFIG_COMPAT
	.compat_ioctl32 = cam_ois_init_subdev_do_ioctl,
#endif
};

static struct v4l2_subdev_ops cam_ois_subdev_ops = {
	.core = &cam_ois_subdev_core_ops,
};

static int cam_ois_init_subdev_param(struct cam_ois_ctrl_t *o_ctrl)
{
	int rc = 0;

	o_ctrl->v4l2_dev_str.internal_ops = &cam_ois_internal_ops;
	o_ctrl->v4l2_dev_str.ops = &cam_ois_subdev_ops;
	strlcpy(o_ctrl->device_name, CAM_OIS_NAME,
		sizeof(o_ctrl->device_name));
	o_ctrl->v4l2_dev_str.name = o_ctrl->device_name;
	o_ctrl->v4l2_dev_str.sd_flags =
		(V4L2_SUBDEV_FL_HAS_DEVNODE | V4L2_SUBDEV_FL_HAS_EVENTS);
	o_ctrl->v4l2_dev_str.ent_function = CAM_OIS_DEVICE_TYPE;
	o_ctrl->v4l2_dev_str.token = o_ctrl;
	 o_ctrl->v4l2_dev_str.close_seq_prior = CAM_SD_CLOSE_MEDIUM_PRIORITY;

	rc = cam_register_subdev(&(o_ctrl->v4l2_dev_str));
	if (rc)
		CAM_ERR(CAM_OIS, "fail to create subdev");

	return rc;
}

static int cam_ois_i2c_component_bind(struct device *dev,
	struct device *master_dev, void *data)
{
	int                          rc = 0;
	struct i2c_client           *client = NULL;
	struct cam_ois_ctrl_t       *o_ctrl = NULL;
	struct cam_ois_soc_private  *soc_private = NULL;

	client = container_of(dev, struct i2c_client, dev);
	if (client == NULL) {
		CAM_ERR(CAM_OIS, "Invalid Args client: %pK",
			client);
		return -EINVAL;
	}

	o_ctrl = kzalloc(sizeof(*o_ctrl), GFP_KERNEL);
	if (!o_ctrl) {
		CAM_ERR(CAM_OIS, "kzalloc failed");
		rc = -ENOMEM;
		goto probe_failure;
	}

	i2c_set_clientdata(client, o_ctrl);

	o_ctrl->soc_info.dev = &client->dev;
	o_ctrl->soc_info.dev_name = client->name;
	o_ctrl->ois_device_type = MSM_CAMERA_I2C_DEVICE;
	o_ctrl->io_master_info.master_type = I2C_MASTER;
	o_ctrl->io_master_info.client = client;

	soc_private = kzalloc(sizeof(struct cam_ois_soc_private),
		GFP_KERNEL);
	if (!soc_private) {
		rc = -ENOMEM;
		goto octrl_free;
	}

	o_ctrl->soc_info.soc_private = soc_private;
	rc = cam_ois_driver_soc_init(o_ctrl);
	if (rc) {
		CAM_ERR(CAM_OIS, "failed: cam_sensor_parse_dt rc %d", rc);
		goto soc_free;
	}

	rc = cam_ois_init_subdev_param(o_ctrl);
	if (rc)
		goto soc_free;

	cam_sensor_module_add_i2c_device((void *) o_ctrl, CAM_SENSOR_OIS);

	mutex_init(&(o_ctrl->ois_mutex));
	o_ctrl->cam_ois_state = CAM_OIS_INIT;

	return rc;

soc_free:
	kfree(soc_private);
octrl_free:
	kfree(o_ctrl);
probe_failure:
	return rc;
}

static void cam_ois_i2c_component_unbind(struct device *dev,
	struct device *master_dev, void *data)
{
	int                             i;
	struct i2c_client              *client = NULL;
	struct cam_ois_ctrl_t          *o_ctrl = NULL;
	struct cam_hw_soc_info         *soc_info;

	client = container_of(dev, struct i2c_client, dev);
	if (!client) {
		CAM_ERR(CAM_OIS,
			"Failed to get i2c client");
		return;
	}

	o_ctrl = i2c_get_clientdata(client);
	if (!o_ctrl) {
		CAM_ERR(CAM_OIS, "ois device is NULL");
		return;
	}

	CAM_INFO(CAM_OIS, "i2c driver remove invoked");
	soc_info = &o_ctrl->soc_info;

	for (i = 0; i < soc_info->num_clk; i++) {
		if (!soc_info->clk[i]) {
			CAM_DBG(CAM_OIS, "%s handle is NULL skip put",
				soc_info->clk_name[i]);
			continue;
		}
		devm_clk_put(soc_info->dev, soc_info->clk[i]);
	}

	mutex_lock(&(o_ctrl->ois_mutex));
	cam_ois_shutdown(o_ctrl);
	mutex_unlock(&(o_ctrl->ois_mutex));
	cam_unregister_subdev(&(o_ctrl->v4l2_dev_str));

	kfree(o_ctrl->soc_info.soc_private);
	v4l2_set_subdevdata(&o_ctrl->v4l2_dev_str.sd, NULL);
	kfree(o_ctrl);
}

const static struct component_ops cam_ois_i2c_component_ops = {
	.bind = cam_ois_i2c_component_bind,
	.unbind = cam_ois_i2c_component_unbind,
};

static int cam_ois_i2c_driver_probe(struct i2c_client *client,
	const struct i2c_device_id *id)
{
	int rc = 0;

	if (client == NULL || id == NULL) {
		CAM_ERR(CAM_OIS, "Invalid Args client: %pK id: %pK",
			client, id);
		return -EINVAL;
	}

	if (!i2c_check_functionality(client->adapter, I2C_FUNC_I2C)) {
		CAM_ERR(CAM_OIS, "%s :: i2c_check_functionality failed",
			client->name);
		return -EFAULT;
	}

	CAM_DBG(CAM_OIS, "Adding sensor ois component");
	rc = component_add(&client->dev, &cam_ois_i2c_component_ops);
	if (rc)
		CAM_ERR(CAM_OIS, "failed to add component rc: %d", rc);

	return rc;
}

#if KERNEL_VERSION(6, 1, 0) <= LINUX_VERSION_CODE
void cam_ois_i2c_driver_remove(struct i2c_client *client)
{
	component_del(&client->dev, &cam_ois_i2c_component_ops);
}
#else
static int cam_ois_i2c_driver_remove(struct i2c_client *client)
{
	component_del(&client->dev, &cam_ois_i2c_component_ops);

	return 0;
}
#endif

/*
 * I54-WaveA: reg_data hardware read callback.
 *
 * Stock show (.text+0x1602a8) issues four WORD/WORD reads in the fixed order
 * 0x7000, 0x7001, 0x7110, 0x7140 with no locking.  This callback keeps the
 * same single-register transaction but takes ctrl->ois_mutex around it, so a
 * reg_data show can never interleave with fw_upgrade or another OIS access
 * on the same CCI master.  The descriptor's own lock already serialises two
 * concurrent reg_data shows.
 */
static int mz_ois_reg_data_cci_read(void *context, u32 reg, u32 *value)
{
	struct cam_ois_ctrl_t *ctrl = context;
	int rc;

	if (!ctrl || !value)
		return -EINVAL;

	mutex_lock(&ctrl->ois_mutex);
	rc = camera_io_dev_read(&ctrl->io_master_info, reg, value,
				CAMERA_SENSOR_I2C_TYPE_WORD,
				CAMERA_SENSOR_I2C_TYPE_WORD, false);
	mutex_unlock(&ctrl->ois_mutex);

	if (rc < 0)
		return rc;
	return rc ? -EIO : 0;
}

static const struct mz_ois_reg_data_ops mz_ois_reg_data_cci_ops = {
	.read = mz_ois_reg_data_cci_read,
};

static int cam_ois_component_bind(struct device *dev,
	struct device *master_dev, void *data)
{
	int32_t                         rc = 0, i = 0;
	struct cam_ois_ctrl_t          *o_ctrl = NULL;
	struct cam_ois_soc_private     *soc_private = NULL;
	bool                            i3c_i2c_target;
	struct platform_device *pdev = to_platform_device(dev);

	i3c_i2c_target = of_property_read_bool(pdev->dev.of_node, "i3c-i2c-target");
	if (i3c_i2c_target)
		return 0;

	o_ctrl = kzalloc(sizeof(struct cam_ois_ctrl_t), GFP_KERNEL);
	if (!o_ctrl)
		return -ENOMEM;

	o_ctrl->soc_info.pdev = pdev;
	o_ctrl->pdev = pdev;
	o_ctrl->soc_info.dev = &pdev->dev;
	o_ctrl->soc_info.dev_name = pdev->name;

	o_ctrl->ois_device_type = MSM_CAMERA_PLATFORM_DEVICE;

	o_ctrl->io_master_info.master_type = CCI_MASTER;
	o_ctrl->io_master_info.cci_client = kzalloc(
		sizeof(struct cam_sensor_cci_client), GFP_KERNEL);
	if (!o_ctrl->io_master_info.cci_client)
		goto free_o_ctrl;

	soc_private = kzalloc(sizeof(struct cam_ois_soc_private),
		GFP_KERNEL);
	if (!soc_private) {
		rc = -ENOMEM;
		goto free_cci_client;
	}
	o_ctrl->soc_info.soc_private = soc_private;
	soc_private->power_info.dev  = &pdev->dev;

	memset(&o_ctrl->fw_info, 0, sizeof(struct cam_cmd_ois_fw_info));

	INIT_LIST_HEAD(&(o_ctrl->i2c_init_data.list_head));
	INIT_LIST_HEAD(&(o_ctrl->i2c_calib_data.list_head));
	INIT_LIST_HEAD(&(o_ctrl->i2c_fwinit_data.list_head));
	for (i = 0; i < MAX_OIS_FW_COUNT; i++) {
		INIT_LIST_HEAD(&(o_ctrl->i2c_fw_init_data[i].list_head));
		INIT_LIST_HEAD(&(o_ctrl->i2c_fw_finalize_data[i].list_head));
	}
	INIT_LIST_HEAD(&(o_ctrl->i2c_fw_version_data.list_head));
	INIT_LIST_HEAD(&(o_ctrl->i2c_mode_data.list_head));
	INIT_LIST_HEAD(&(o_ctrl->i2c_time_data.list_head));
	mutex_init(&(o_ctrl->ois_mutex));
	rc = cam_ois_driver_soc_init(o_ctrl);
	if (rc) {
		CAM_ERR(CAM_OIS, "failed: soc init rc %d", rc);
		goto free_soc;
	}

	rc = cam_ois_init_subdev_param(o_ctrl);
	if (rc)
		goto free_soc;

	rc = cam_ois_update_i2c_info(o_ctrl, &soc_private->i2c_info);
	if (rc) {
		CAM_ERR(CAM_OIS, "failed: to update i2c info rc %d", rc);
		goto unreg_subdev;
	}
	o_ctrl->bridge_intf.device_hdl = -1;

	cam_sensor_module_add_i2c_device((void *) o_ctrl, CAM_SENSOR_OIS);

	platform_set_drvdata(pdev, o_ctrl);
	o_ctrl->cam_ois_state = CAM_OIS_INIT;

	g_i3c_ois_data[o_ctrl->soc_info.index].o_ctrl = o_ctrl;
	init_completion(&g_i3c_ois_data[o_ctrl->soc_info.index].probe_complete);

	/* I54-02: publish the stock "ois_enable" attribute best-effort.  The
	 * hook applies the stock low-16-bit soc_info.index filter itself and
	 * never fails bind.  The callbacks resolve this controller through
	 * dev_get_drvdata(dev), set above by platform_set_drvdata().
	 */
	rc = mz_ois_kernel_connect_bind(&pdev->dev, o_ctrl,
					o_ctrl->soc_info.index);
	if (rc) {
		CAM_ERR(CAM_OIS, "mz ois connect bind failed rc %d", rc);
		rc = 0;
	}

	/* I54-02/06: publish the stock "ois_xy" attribute best-effort.  The
	 * stock selector is low16(soc_info.index) == 0; the hook applies that
	 * filter itself and never fails bind.  It resolves this controller
	 * through dev_get_drvdata(dev), set above.
	 */
	rc = mz_ois_xy_connect_bind(&pdev->dev, o_ctrl,
				    o_ctrl->soc_info.index);
	if (rc) {
		CAM_ERR(CAM_OIS, "mz ois xy connect bind failed rc %d", rc);
		rc = 0;
	}

	/* I54-02/07: publish the stock "ois_reset" attribute best-effort.
	 * Same low16(soc_info.index) == 0 selector as the two nodes above;
	 * the helper only creates on this device's own drvdata.  A failure
	 * is logged and never unwinds bind.
	 */
	if ((o_ctrl->soc_info.index & 0xffffU) == 0 &&
	    dev_get_drvdata(&pdev->dev) == o_ctrl) {
		rc = mz_ois_reset_attr_create(&pdev->dev);
		if (rc) {
			CAM_ERR(CAM_OIS, "mz ois reset attr create failed rc %d",
				rc);
			rc = 0;
		}
	}

	/* I54-02/06: publish the stock "cali_data" attribute best-effort.
	 * The fourth node uses the same low16(soc_info.index) == 0 selector;
	 * mz_ois_cali_data_connect_bind() re-checks drvdata and that
	 * selector itself.  A failure is logged and never unwinds bind.
	 * show/store touch only this layer's private s32, never o_ctrl, so
	 * an unbind drain cannot race a freed controller.
	 */
	rc = mz_ois_cali_data_connect_bind(&pdev->dev, o_ctrl,
					   o_ctrl->soc_info.index);
	if (rc) {
		CAM_ERR(CAM_OIS, "mz ois cali_data connect bind failed rc %d",
			rc);
		rc = 0;
	}

	/* I54-04: publish the stock "ois_enable_cci" attribute best-effort.
	 * The helper applies the same low16(soc_info.index) == 0 selector and
	 * never fails bind; a failure is logged and the bind result is kept.
	 */
	rc = mz_ois_enable_cci_bind(&pdev->dev, o_ctrl,
				    o_ctrl->soc_info.index);
	if (rc) {
		CAM_ERR(CAM_OIS, "mz ois enable_cci bind failed rc %d", rc);
		rc = 0;
	}

	/* I54-07: publish the sixth stock "ois_cali" attribute best-effort.
	 * Same low16(soc_info.index) == 0 selector; a bind failure is logged
	 * and never unwinds the component bind.
	 */
	rc = mz_ois_cali_attr_bind(&pdev->dev, o_ctrl,
				   o_ctrl->soc_info.index);
	if (rc) {
		CAM_ERR(CAM_OIS, "mz ois cali attr bind failed rc %d", rc);
		rc = 0;
	}

	/* I54-07: publish the stock OIS "angle" attribute best-effort on the
	 * existing platform CCI path.  The helper applies the same
	 * low16(soc_info.index) == 0 selector; it is void and never unwinds
	 * the component bind.
	 */
	mz_ois_angle_attr_bind(&pdev->dev, o_ctrl->soc_info.index);

	/* I54-07: publish the stock OIS "sanity" attribute best-effort on the
	 * existing platform CCI path.  The helper applies the same
	 * low16(soc_info.index) == 0 selector; it is void and never unwinds
	 * the component bind.
	 */
	mz_ois_sanity_attr_bind(&pdev->dev, o_ctrl->soc_info.index);

	/* I54-WaveA: publish the ninth stock attribute "fw_upgrade" with the
	 * real CCI backend.  drvdata is already installed above, so show()
	 * resolves this controller as soon as the file appears.  A failure is
	 * logged and never unwinds the component bind, matching the other
	 * eight layers.
	 */
	rc = mz_ois_owned_fw_attr_bind(&o_ctrl->owned_fw_attr, &pdev->dev,
				       &mz_dw9784_cci_ops);
	if (rc) {
		CAM_ERR(CAM_OIS, "mz ois fw_upgrade bind failed rc %d", rc);
		rc = 0;
	}

	/* I54-WaveA: publish the tenth stock attribute "reg_data" (0444).
	 * The descriptor's read callback takes ctrl->ois_mutex per register.
	 */
	rc = mz_ois_reg_data_attr_bind(&o_ctrl->reg_data_attr, &pdev->dev,
				       &mz_ois_reg_data_cci_ops, o_ctrl);
	if (rc) {
		CAM_ERR(CAM_OIS, "mz ois reg_data bind failed rc %d", rc);
		rc = 0;
	}

	/* ROM 0x161968..0x161980 */
	meizu_cam_ois_bind(&pdev->dev, o_ctrl->soc_info.index);

	CAM_DBG(CAM_OIS, "Component bound successfully");
	return rc;
unreg_subdev:
	cam_unregister_subdev(&(o_ctrl->v4l2_dev_str));
free_soc:
	kfree(soc_private);
free_cci_client:
	kfree(o_ctrl->io_master_info.cci_client);
free_o_ctrl:
	kfree(o_ctrl);
	return rc;
}

static void cam_ois_component_unbind(struct device *dev,
	struct device *master_dev, void *data)
{
	int                             i;
	struct cam_ois_ctrl_t          *o_ctrl;
	struct cam_hw_soc_info         *soc_info;
	bool                            i3c_i2c_target;
	struct platform_device *pdev = to_platform_device(dev);

	i3c_i2c_target = of_property_read_bool(pdev->dev.of_node, "i3c-i2c-target");
	if (i3c_i2c_target)
		return;

	o_ctrl = platform_get_drvdata(pdev);
	if (!o_ctrl) {
		CAM_ERR(CAM_OIS, "ois device is NULL");
		return;
	}

	/* Remove only the attribute this layer created.  device_remove_file()
	 * drains in-flight callbacks without taking ois_mutex; the vendor
	 * unbind clears platform drvdata at its own later step.
	 */
	mz_ois_kernel_connect_unbind(&pdev->dev);

	/* Same drain rule for the second stock node: remove only what the
	 * ois_xy layer created; device_remove_file() waits out callbacks.
	 */
	mz_ois_xy_connect_unbind(&pdev->dev);

	/* Same drain rule for the third stock node: remove only what the
	 * ois_reset layer created; device_remove_file() waits out callbacks.
	 */
	mz_ois_reset_attr_remove(&pdev->dev);

	/* Same drain rule for the fourth stock node (cali_data): remove only
	 * what this layer created; device_remove_file() drains callbacks.
	 */
	mz_ois_cali_data_connect_unbind(&pdev->dev);

	/* Same drain rule for the fifth stock node (ois_enable_cci): remove
	 * only what this layer created; device_remove_file() drains callbacks.
	 */
	mz_ois_enable_cci_unbind(&pdev->dev);

	/* Same drain rule for the sixth stock node (ois_cali): remove only
	 * what this layer created; device_remove_file() drains callbacks.
	 */
	mz_ois_cali_attr_unbind(&pdev->dev);

	/* Same drain rule for the stock OIS "angle" node: remove only what
	 * this layer created; device_remove_file() drains callbacks.  Done
	 * before the ois_mutex shutdown and the o_ctrl free path below.
	 */
	mz_ois_angle_attr_unbind(&pdev->dev);

	/* Same drain rule for the stock OIS "sanity" node: remove only what
	 * this layer created; device_remove_file() drains callbacks.  Done
	 * before the ois_mutex shutdown and the o_ctrl free path below.
	 */
	mz_ois_sanity_attr_unbind(&pdev->dev);

	/* The owned fw_upgrade node has no bind call yet, so this drain is a
	 * no-op on the zero-initialized controller; it runs here before the
	 * ois_mutex shutdown below, outside the lock.
	 */
	mz_ois_owned_fw_attr_unbind(&o_ctrl->owned_fw_attr);

	/* I54-WaveA: drain the tenth stock node too, before the ois_mutex
	 * shutdown; device_remove_file() waits for active show() calls.
	 */
	mz_ois_reg_data_attr_unbind(&o_ctrl->reg_data_attr);

	CAM_INFO(CAM_OIS, "platform driver remove invoked");
	soc_info = &o_ctrl->soc_info;
	for (i = 0; i < soc_info->num_clk; i++) {
		if (!soc_info->clk[i]) {
			CAM_DBG(CAM_OIS, "%s handle is NULL skip put",
				soc_info->clk_name[i]);
			continue;
		}
		devm_clk_put(soc_info->dev, soc_info->clk[i]);
	}

	mutex_lock(&(o_ctrl->ois_mutex));
	cam_ois_shutdown(o_ctrl);
	mutex_unlock(&(o_ctrl->ois_mutex));
	cam_unregister_subdev(&(o_ctrl->v4l2_dev_str));

	kfree(o_ctrl->soc_info.soc_private);
	kfree(o_ctrl->io_master_info.cci_client);
	platform_set_drvdata(pdev, NULL);
	v4l2_set_subdevdata(&o_ctrl->v4l2_dev_str.sd, NULL);
	kfree(o_ctrl);
}

const static struct component_ops cam_ois_component_ops = {
	.bind = cam_ois_component_bind,
	.unbind = cam_ois_component_unbind,
};

static int32_t cam_ois_platform_driver_probe(
	struct platform_device *pdev)
{
	int rc = 0;

	CAM_DBG(CAM_OIS, "Adding OIS Sensor component");
	rc = component_add(&pdev->dev, &cam_ois_component_ops);
	if (rc)
		CAM_ERR(CAM_OIS, "failed to add component rc: %d", rc);

	return rc;
}

static int cam_ois_platform_driver_remove(struct platform_device *pdev)
{
	component_del(&pdev->dev, &cam_ois_component_ops);
	return 0;
}

static const struct of_device_id cam_ois_dt_match[] = {
	{ .compatible = "qcom,ois" },
	{ }
};

static const struct of_device_id cam_ois_i2c_dt_match[] = {
	{ .compatible = "qcom,cam-i2c-ois" },
	{ }
};

MODULE_DEVICE_TABLE(of, cam_ois_dt_match);
MODULE_DEVICE_TABLE(of, cam_ois_i2c_dt_match);

struct platform_driver cam_ois_platform_driver = {
	.driver = {
		.name = "qcom,ois",
		.owner = THIS_MODULE,
		.of_match_table = cam_ois_dt_match,
	},
	.probe = cam_ois_platform_driver_probe,
	.remove = cam_ois_platform_driver_remove,
};
static const struct i2c_device_id cam_ois_i2c_id[] = {
	{ OIS_DRIVER_I2C, (kernel_ulong_t)NULL},
	{ }
};

struct i2c_driver cam_ois_i2c_driver = {
	.id_table = cam_ois_i2c_id,
	.probe  = cam_ois_i2c_driver_probe,
	.remove = cam_ois_i2c_driver_remove,
	.driver = {
		.name = OIS_DRIVER_I2C,
		.owner = THIS_MODULE,
		.of_match_table = cam_ois_i2c_dt_match,
		.suppress_bind_attrs = true,
	},
};

static struct i3c_device_id ois_i3c_id[MAX_I3C_DEVICE_ID_ENTRIES + 1];

static int cam_ois_i3c_driver_probe(struct i3c_device *client)
{
	int32_t rc = 0;
	struct cam_ois_ctrl_t            *o_ctrl = NULL;
	uint32_t                          index;
	struct device                    *dev;

	if (!client) {
		CAM_INFO(CAM_OIS, "Null Client pointer");
		return -EINVAL;
	}

	dev = &client->dev;

	CAM_DBG(CAM_OIS, "Probe for I3C Slave %s", dev_name(dev));

	rc = of_property_read_u32(dev->of_node, "cell-index", &index);
	if (rc) {
		CAM_ERR(CAM_OIS, "device %s failed to read cell-index", dev_name(dev));
		return rc;
	}

	if (index >= MAX_CAMERAS) {
		CAM_ERR(CAM_OIS, "Invalid Cell-Index: %u for %s", index, dev_name(dev));
		return -EINVAL;
	}

	o_ctrl = g_i3c_ois_data[index].o_ctrl;
	if (!o_ctrl) {
		CAM_ERR(CAM_OIS, "o_ctrl is null. I3C Probe before platfom driver probe for %s",
			dev_name(dev));
		return -EINVAL;
	}

	o_ctrl->io_master_info.i3c_client = client;

	complete_all(&g_i3c_ois_data[index].probe_complete);

	CAM_DBG(CAM_OIS, "I3C Probe Finished for %s", dev_name(dev));
	return rc;
}

static struct i3c_driver cam_ois_i3c_driver = {
	.id_table = ois_i3c_id,
	.probe = cam_ois_i3c_driver_probe,
	.remove = cam_i3c_driver_remove,
	.driver = {
		.owner = THIS_MODULE,
		.name = OIS_DRIVER_I3C,
		.of_match_table = cam_ois_dt_match,
		.suppress_bind_attrs = true,
	},
};

int cam_ois_driver_init(void)
{
	int rc = 0;
	struct device_node                      *dev;
	int num_entries = 0;

	rc = platform_driver_register(&cam_ois_platform_driver);
	if (rc) {
		CAM_ERR(CAM_OIS, "platform_driver_register failed rc = %d", rc);
		return rc;
	}

	rc = i2c_add_driver(&cam_ois_i2c_driver);
	if (rc) {
		CAM_ERR(CAM_OIS, "i2c_add_driver failed rc = %d", rc);
		goto i2c_register_err;
	}

	memset(ois_i3c_id, 0, sizeof(struct i3c_device_id) * (MAX_I3C_DEVICE_ID_ENTRIES + 1));

	dev = of_find_node_by_path(I3C_SENSOR_DEV_ID_DT_PATH);
	if (!dev) {
		CAM_DBG(CAM_OIS, "Couldnt Find the i3c-id-table dev node");
		return 0;
	}

	rc = cam_sensor_count_elems_i3c_device_id(dev, &num_entries,
		"i3c-ois-id-table");
	if (rc)
		return 0;

	rc = cam_sensor_fill_i3c_device_id(dev, num_entries,
		"i3c-ois-id-table", ois_i3c_id);
	if (rc)
		goto i3c_register_err;

	rc = i3c_driver_register_with_owner(&cam_ois_i3c_driver, THIS_MODULE);
	if (rc) {
		CAM_ERR(CAM_OIS, "i3c_driver registration failed, rc: %d", rc);
		goto i3c_register_err;
	}

	return 0;

i3c_register_err:
	i2c_del_driver(&cam_ois_i2c_driver);
i2c_register_err:
	platform_driver_unregister(&cam_ois_platform_driver);

	return rc;
}

void cam_ois_driver_exit(void)
{
	struct device_node *dev;

	platform_driver_unregister(&cam_ois_platform_driver);
	i2c_del_driver(&cam_ois_i2c_driver);

	dev = of_find_node_by_path(I3C_SENSOR_DEV_ID_DT_PATH);
	if (!dev) {
		CAM_DBG(CAM_EEPROM, "Couldnt Find the i3c-id-table dev node");
		return;
	}

	i3c_driver_unregister(&cam_ois_i3c_driver);
}

MODULE_DESCRIPTION("CAM OIS driver");
MODULE_LICENSE("GPL v2");
