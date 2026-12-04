#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/dma-fence-array.h>
#include <linux/soc/qcom/qcom_sync_file.h>
#include <linux/soc/qcom/msm_ext_display.h>

int spec_sync_wait_bind_array(struct dma_fence_array *fence_array, u32 timeout_ms)
{ return -EINVAL; }
EXPORT_SYMBOL(spec_sync_wait_bind_array);

int msm_ext_disp_register_audio_codec(struct platform_device *pdev,
		struct msm_ext_disp_audio_codec_ops *ops)
{ return 0; }
EXPORT_SYMBOL(msm_ext_disp_register_audio_codec);

int msm_ext_disp_select_audio_codec(struct platform_device *pdev,
		struct msm_ext_disp_codec_id *codec)
{ return 0; }
EXPORT_SYMBOL(msm_ext_disp_select_audio_codec);

int msm_ext_disp_register_intf(struct platform_device *pdev,
		struct msm_ext_disp_init_data *init_data)
{ return 0; }
EXPORT_SYMBOL(msm_ext_disp_register_intf);

int msm_ext_disp_deregister_intf(struct platform_device *pdev,
		struct msm_ext_disp_init_data *init_data)
{ return 0; }
EXPORT_SYMBOL(msm_ext_disp_deregister_intf);

MODULE_LICENSE("GPL v2");
MODULE_DESCRIPTION("probe");
