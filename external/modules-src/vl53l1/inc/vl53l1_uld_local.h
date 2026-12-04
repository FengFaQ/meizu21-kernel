#ifndef VL53L1_ULD_LOCAL_H
#define VL53L1_ULD_LOCAL_H

#include "vl53l1_api.h"
#include "vl53l1_core.h"
#include "vl53l1_core_support.h"
#include "vl53l1_register_funcs.h"
#include "vl53l1_silicon_core.h"
#include "vl53l1_nvm_structs.h"
#include "vl53l1_nvm.h"
#include "vl53l1_hist_char.h"
#include "vl53l1_hist_private_structs.h"
#include "vl53l1_dmax_private_structs.h"
#include "vl53l1_xtalk_private_structs.h"


/* ST "protected" numeric constants used by the algorithm sources */
#define VL53L1_D_002    0xFFFF
#define VL53L1_D_008    0xFFFF
#define VL53L1_D_003    0xFFFFFF
#define VL53L1_D_007    0xFFFFFFFF
#define VL53L1_D_005    0x7FFFFFFFFF
#define VL53L1_D_009    0xFFFFFFFFFF
#define VL53L1_D_010    0xFFFFFFFFFFFF
#define VL53L1_D_004    0xFFFFFFFFFFFFFF
#define VL53L1_D_006    0x7FFFFFFFFFFFFFFF
#define VL53L1_D_011    0xFFFFFFFFFFFFFFFF

#ifndef SUPPRESS_UNUSED_WARNING
#define SUPPRESS_UNUSED_WARNING(x) ((void)(x))
#endif

VL53L1_Error VL53L1_f_001(uint16_t target_reflectance, VL53L1_dmax_calibration_data_t *pcal, VL53L1_hist_gen3_dmax_config_t *pcfg, VL53L1_histogram_bin_data_t *pbins, VL53L1_hist_gen3_dmax_private_data_t *pdata, int16_t *pambient_dmax_mm);
uint32_t VL53L1_f_002(uint32_t events_threshold, uint32_t ref_signal_events, uint32_t ref_distance_mm, uint32_t signal_thresh_sigma);
void VL53L1_f_016(VL53L1_hist_gen3_algo_private_data_t *palgo);
VL53L1_Error VL53L1_f_018(uint16_t ambient_threshold_events_scaler, int32_t ambient_threshold_sigma, int32_t min_ambient_threshold_events, uint8_t algo__crosstalk_compensation_enable, VL53L1_histogram_bin_data_t *pbins, VL53L1_histogram_bin_data_t *pxtalk, VL53L1_hist_gen3_algo_private_data_t *palgo);
VL53L1_Error VL53L1_f_019(VL53L1_hist_gen3_algo_private_data_t *palgo);
VL53L1_Error VL53L1_f_020(VL53L1_hist_gen3_algo_private_data_t *palgo);
VL53L1_Error VL53L1_f_021(VL53L1_hist_gen3_algo_private_data_t *palgo);
VL53L1_Error VL53L1_f_028(VL53L1_HistTargetOrder target_order, VL53L1_hist_gen3_algo_private_data_t *palgo);
VL53L1_Error VL53L1_f_022(uint8_t pulse_no, VL53L1_histogram_bin_data_t *pbins, VL53L1_hist_gen3_algo_private_data_t *palgo);
VL53L1_Error VL53L1_f_027(uint8_t pulse_no, uint8_t clip_events, VL53L1_histogram_bin_data_t *pbins, VL53L1_hist_gen3_algo_private_data_t *palgo);
VL53L1_Error VL53L1_f_030(int16_t VL53L1_p_022, int16_t VL53L1_p_026, uint8_t VL53L1_p_031, uint8_t clip_events, VL53L1_histogram_bin_data_t *pbins, uint32_t *pphase);
VL53L1_Error VL53L1_f_023(uint8_t pulse_no, VL53L1_histogram_bin_data_t *pbins, VL53L1_hist_gen3_algo_private_data_t *palgo, int32_t pad_value, VL53L1_histogram_bin_data_t *ppulse);
VL53L1_Error VL53L1_f_026(uint8_t bin, uint8_t sigma_estimator__sigma_ref_mm, uint8_t VL53L1_p_031, uint8_t VL53L1_p_055, uint8_t crosstalk_compensation_enable, VL53L1_histogram_bin_data_t *phist_data_ap, VL53L1_histogram_bin_data_t *phist_data_zp, VL53L1_histogram_bin_data_t *pxtalk_hist, uint16_t *psigma_est);
void VL53L1_f_029(uint8_t range_id, uint8_t valid_phase_low, uint8_t valid_phase_high, uint16_t sigma_thres, VL53L1_histogram_bin_data_t *pbins, VL53L1_hist_pulse_data_t *ppulse, VL53L1_range_data_t *pdata);
void VL53L1_f_032(VL53L1_hist_gen4_algo_filtered_data_t *palgo);
VL53L1_Error VL53L1_f_033(VL53L1_dmax_calibration_data_t *pdmax_cal, VL53L1_hist_gen3_dmax_config_t *pdmax_cfg, VL53L1_hist_post_process_config_t *ppost_cfg, VL53L1_histogram_bin_data_t *pbins_input, VL53L1_histogram_bin_data_t *pxtalk, VL53L1_hist_gen3_algo_private_data_t *palgo3, VL53L1_hist_gen4_algo_filtered_data_t *pfiltered, VL53L1_hist_gen3_dmax_private_data_t *pdmax_algo, VL53L1_range_results_t *presults, uint8_t histo_merge_nb);
VL53L1_Error VL53L1_f_034(uint8_t pulse_no, VL53L1_histogram_bin_data_t *ppulse, VL53L1_hist_gen3_algo_private_data_t *palgo3, VL53L1_hist_gen4_algo_filtered_data_t *pfiltered);
VL53L1_Error VL53L1_f_035(uint8_t pulse_no, uint16_t noise_threshold, VL53L1_hist_gen4_algo_filtered_data_t *pfiltered, VL53L1_hist_gen3_algo_private_data_t *palgo3);
VL53L1_Error VL53L1_f_036(uint8_t bin, int32_t VL53L1_p_003, int32_t VL53L1_p_018, int32_t VL53L1_p_001, int32_t ax, int32_t bx, int32_t cx, int32_t VL53L1_p_004, uint8_t VL53L1_p_031, uint32_t *pmean_phase);
void VL53L1_f_013(uint8_t VL53L1_p_018, uint8_t filter_woi, VL53L1_histogram_bin_data_t *pbins, int32_t *pa, int32_t *pb, int32_t *pc);
VL53L1_Error VL53L1_f_011(uint16_t vcsel_width, uint16_t fast_osc_frequency, uint32_t total_periods_elapsed, uint16_t VL53L1_p_006, VL53L1_range_data_t *pdata, uint8_t histo_merge_nb);
void VL53L1_f_012(uint16_t gain_factor, int16_t range_offset_mm, VL53L1_range_data_t *pdata);
void VL53L1_f_037(VL53L1_histogram_bin_data_t *pdata, int32_t ambient_estimate_counts_per_bin);
void VL53L1_f_004(VL53L1_histogram_bin_data_t *pxtalk, VL53L1_histogram_bin_data_t *pbins, VL53L1_histogram_bin_data_t *pxtalk_realigned);
int8_t VL53L1_f_038(VL53L1_histogram_bin_data_t *pdata1, VL53L1_histogram_bin_data_t *pdata2);
VL53L1_Error VL53L1_f_039(VL53L1_histogram_bin_data_t *pidata, VL53L1_histogram_bin_data_t *podata);
VL53L1_Error VL53L1_hist_process_data(VL53L1_dmax_calibration_data_t *pdmax_cal, VL53L1_hist_gen3_dmax_config_t *pdmax_cfg, VL53L1_hist_post_process_config_t *ppost_cfg, VL53L1_histogram_bin_data_t *pbins_input, VL53L1_xtalk_histogram_data_t *pxtalk_shape, uint8_t *pArea1, uint8_t *pArea2, VL53L1_range_results_t *presults, uint8_t *HistMergeNumber);
VL53L1_Error VL53L1_hist_ambient_dmax(uint16_t target_reflectance, VL53L1_dmax_calibration_data_t *pdmax_cal, VL53L1_hist_gen3_dmax_config_t *pdmax_cfg, VL53L1_histogram_bin_data_t *pbins, int16_t *pambient_dmax_mm);
VL53L1_Error VL53L1_ipp_hist_process_data(VL53L1_DEV Dev, VL53L1_dmax_calibration_data_t *pdmax_cal, VL53L1_hist_gen3_dmax_config_t *pdmax_cfg, VL53L1_hist_post_process_config_t *ppost_cfg, VL53L1_histogram_bin_data_t *pbins, VL53L1_xtalk_histogram_data_t *pxtalk, uint8_t *pArea1, uint8_t *pArea2, uint8_t *phisto_merge_nb, VL53L1_range_results_t *presults);
VL53L1_Error VL53L1_ipp_hist_ambient_dmax(VL53L1_DEV Dev, uint16_t target_reflectance, VL53L1_dmax_calibration_data_t *pdmax_cal, VL53L1_hist_gen3_dmax_config_t *pdmax_cfg, VL53L1_histogram_bin_data_t *pbins, int16_t *pambient_dmax_mm);
VL53L1_Error VL53L1_ipp_xtalk_calibration_process_data(VL53L1_DEV Dev, VL53L1_xtalk_range_results_t *pxtalk_ranges, VL53L1_xtalk_histogram_data_t *pxtalk_shape, VL53L1_xtalk_calibration_results_t *pxtalk_cal);
VL53L1_Error VL53L1_ipp_hist_xtalk_correction(VL53L1_DEV Dev, VL53L1_customer_nvm_managed_t *pcustomer, VL53L1_dynamic_config_t *pdyn_cfg, VL53L1_xtalk_histogram_data_t *pxtalk_shape, VL53L1_histogram_bin_data_t *pip_hist_data, VL53L1_histogram_bin_data_t *pop_hist_data, VL53L1_histogram_bin_data_t *pxtalk_count_data);
VL53L1_Error VL53L1_ipp_generate_dual_reflectance_xtalk_samples(VL53L1_DEV Dev, VL53L1_xtalk_range_results_t *pxtalk_results, uint16_t expected_target_distance_mm, uint8_t higher_reflectance, VL53L1_histogram_bin_data_t *pxtalk_avg_samples);
uint16_t VL53L1_f_042(uint8_t sigma_estimator__effective_pulse_width_ns, uint8_t sigma_estimator__effective_ambient_width_ns, uint8_t sigma_estimator__sigma_ref_mm, VL53L1_range_data_t *pdata);
uint16_t VL53L1_f_044(uint8_t sigma_estimator__effective_pulse_width_ns, uint8_t sigma_estimator__effective_ambient_width_ns, uint8_t sigma_estimator__sigma_ref_mm, VL53L1_range_data_t *pdata);
VL53L1_Error VL53L1_f_045(uint8_t sigma_estimator__sigma_ref_mm, uint32_t VL53L1_p_003, uint32_t VL53L1_p_018, uint32_t VL53L1_p_001, uint32_t a_zp, uint32_t c_zp, uint32_t bx, uint32_t ax_zp, uint32_t cx_zp, uint32_t VL53L1_p_004, uint16_t fast_osc_frequency, uint16_t *psigma_est);
VL53L1_Error VL53L1_f_014(uint8_t sigma_estimator__sigma_ref_mm, uint32_t VL53L1_p_003, uint32_t VL53L1_p_018, uint32_t VL53L1_p_001, uint32_t a_zp, uint32_t c_zp, uint32_t bx, uint32_t ax_zp, uint32_t cx_zp, uint32_t VL53L1_p_004, uint16_t fast_osc_frequency, uint16_t *psigma_est);
uint32_t VL53L1_f_046(uint64_t VL53L1_p_003, uint32_t size);
uint32_t VL53L1_f_043(uint32_t VL53L1_p_003, uint32_t VL53L1_p_018);
VL53L1_Error VL53L1_xtalk_calibration_process_data(VL53L1_xtalk_range_results_t *pxtalk_results, VL53L1_xtalk_histogram_data_t *pxtalk_shape, VL53L1_xtalk_calibration_results_t *pxtalk_cal);
VL53L1_Error VL53L1_generate_dual_reflectance_xtalk_samples(VL53L1_xtalk_range_results_t *pxtalk_results, uint16_t expected_target_distance_mm, uint8_t higher_reflectance, VL53L1_histogram_bin_data_t *pxtalk_avg_samples);
VL53L1_Error VL53L1_f_050(VL53L1_histogram_bin_data_t *pzone_avg_1, VL53L1_histogram_bin_data_t *pzone_avg_2, uint16_t expected_target_distance, uint8_t subtract_amb, uint8_t higher_reflectance, VL53L1_histogram_bin_data_t *pxtalk_output);
VL53L1_Error VL53L1_f_049(VL53L1_histogram_bin_data_t *pavg_bins, VL53L1_xtalk_algo_data_t *pdebug, VL53L1_xtalk_range_data_t *pxtalk_data, uint8_t histogram__window_start, uint8_t histogram__window_end, VL53L1_xtalk_histogram_shape_t *pxtalk_shape);
VL53L1_Error VL53L1_f_047(VL53L1_xtalk_range_results_t *pxtalk_results, VL53L1_xtalk_algo_data_t *pdebug, int16_t *xgradient, int16_t *ygradient);
VL53L1_Error VL53L1_f_048(VL53L1_xtalk_range_data_t *pxtalk_data, VL53L1_xtalk_algo_data_t *pdebug, uint32_t *xtalk_mean_offset_kcps);
VL53L1_Error VL53L1_f_053(VL53L1_histogram_bin_data_t *phist_data, VL53L1_xtalk_range_data_t *pxtalk_data, VL53L1_xtalk_algo_data_t *pdebug, VL53L1_xtalk_histogram_shape_t *pxtalk_histo);
VL53L1_Error VL53L1_f_054(VL53L1_customer_nvm_managed_t *pcustomer, VL53L1_dynamic_config_t *pdyn_cfg, VL53L1_xtalk_histogram_data_t *pxtalk_shape, VL53L1_histogram_bin_data_t *pip_hist_data, VL53L1_histogram_bin_data_t *pop_hist_data, VL53L1_histogram_bin_data_t *pxtalk_count_data);
VL53L1_Error VL53L1_f_040(uint32_t mean_offset, int16_t xgradient, int16_t ygradient, int8_t centre_offset_x, int8_t centre_offset_y, uint16_t roi_effective_spads, uint8_t roi_centre_spad, uint8_t roi_xy_size, uint32_t *xtalk_rate_kcps);
VL53L1_Error VL53L1_f_041(VL53L1_histogram_bin_data_t *phist_data, VL53L1_xtalk_histogram_shape_t *pxtalk_data, uint32_t xtalk_rate_kcps, VL53L1_histogram_bin_data_t *pxtalkcount_data);
VL53L1_Error VL53L1_f_055(VL53L1_histogram_bin_data_t *phist_data, VL53L1_histogram_bin_data_t *pxtalk_data, uint8_t xtalk_bin_offset);
VL53L1_Error VL53L1_f_052(VL53L1_histogram_bin_data_t *pxtalk_data, uint32_t amb_threshold, uint8_t VL53L1_p_022, uint8_t VL53L1_p_026);
VL53L1_Error VL53L1_f_051(uint8_t sigma_mult, int32_t VL53L1_p_004, uint32_t *ambient_noise);

#endif
