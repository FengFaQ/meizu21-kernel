// SPDX-License-Identifier: GPL-2.0-only
/*
 * wlan_firmware_service - WLFW (WLAN firmware) QMI service description tables
 *
 * Reconstructed from the vendor module vendor_dlkm/lib/modules/
 * wlan_firmware_service.ko (83,640 bytes, Meizu M2461 / SM8650 / Flyme 12.6).
 *
 * The module carries no code: .text is empty.  It is a pure data-export
 * module that publishes the QMI element-info tables of the WLFW service so
 * that other vendor modules (qmi_helpers users) can encode/decode WLFW QMI
 * messages against one shared copy of the tables.
 *
 * Reconstruction notes
 * --------------------
 * The vendor ships these tables generated from the WLFW QMI IDL.  The IDL
 * struct declarations themselves are not recoverable from the .ko (the
 * symbol table only carries the table objects), so each .offset below is the
 * literal value the vendor build expanded offsetof() to, and each .elem_size
 * is the literal sizeof() value.  All other fields (.data_type, .elem_len,
 * .array_type, .tlv_type) and the .ei_array links are the original named
 * enumerators / symbols recovered from the .data bytes plus the .rela.data
 * relocations.
 *
 * Table definition order reproduces the vendor .data layout exactly (120
 * objects, 0x5420 bytes, no gaps or overlaps); the ten tables that contain
 * only a QMI_EOTI terminator are all-zero and land in .bss exactly as in the
 * vendor object (10 objects, 0x140 bytes).
 */

#include <linux/module.h>
#include <linux/of.h>
#include <linux/soc/qcom/qmi.h>
#include <linux/types.h>

/*
 * The vendor IDL references these two tables before their definitions (they
 * are emitted at the end of .data, offsets 0x52e0 and 0x53a0).  The forward
 * declarations are incomplete array tentatives completed further down, which
 * does not change the emitted object layout.
 */
static struct qmi_elem_info wlfw_pmu_param_v01_ei[];
static struct qmi_elem_info wlfw_mem_cfg_s_v01_ei[];

struct qmi_elem_info dms_get_mac_address_req_msg_v01_ei[] = {
	{
		.data_type	= QMI_SIGNED_4_BYTE_ENUM,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 1,
		.offset		= 0,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(dms_get_mac_address_req_msg_v01_ei);

struct qmi_elem_info dms_get_mac_address_resp_msg_v01_ei[] = {
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 0,
		.ei_array	= qmi_response_type_v01_ei,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 4,
	},
	{
		.data_type	= QMI_DATA_LEN,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 8,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 8,
		.elem_size	= 1,
		.array_type	= VAR_LEN_ARRAY,
		.tlv_type	= 16,
		.offset		= 12,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(dms_get_mac_address_resp_msg_v01_ei);

struct qmi_elem_info wlfw_ind_register_req_msg_v01_ei[] = {
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 0,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 1,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 17,
		.offset		= 2,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 17,
		.offset		= 3,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 18,
		.offset		= 4,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 18,
		.offset		= 5,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 19,
		.offset		= 6,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 19,
		.offset		= 7,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 20,
		.offset		= 8,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 20,
		.offset		= 9,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 21,
		.offset		= 10,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 21,
		.offset		= 12,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 22,
		.offset		= 16,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 22,
		.offset		= 17,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 23,
		.offset		= 18,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 23,
		.offset		= 19,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 24,
		.offset		= 20,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 24,
		.offset		= 21,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 25,
		.offset		= 22,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 25,
		.offset		= 24,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 26,
		.offset		= 28,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 26,
		.offset		= 29,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 27,
		.offset		= 30,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 27,
		.offset		= 31,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 28,
		.offset		= 32,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 28,
		.offset		= 33,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 29,
		.offset		= 34,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 29,
		.offset		= 35,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 30,
		.offset		= 36,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 30,
		.offset		= 37,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 31,
		.offset		= 38,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 31,
		.offset		= 39,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 32,
		.offset		= 40,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 32,
		.offset		= 41,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 33,
		.offset		= 42,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 33,
		.offset		= 43,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 34,
		.offset		= 44,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 34,
		.offset		= 45,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 35,
		.offset		= 46,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 35,
		.offset		= 47,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 36,
		.offset		= 48,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 36,
		.offset		= 49,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_ind_register_req_msg_v01_ei);

struct qmi_elem_info wlfw_ind_register_resp_msg_v01_ei[] = {
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 0,
		.ei_array	= qmi_response_type_v01_ei,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 4,
	},
	{
		.data_type	= QMI_UNSIGNED_8_BYTE,
		.elem_len	= 1,
		.elem_size	= 8,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 8,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_ind_register_resp_msg_v01_ei);

struct qmi_elem_info wlfw_fw_ready_ind_msg_v01_ei[] = {
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_fw_ready_ind_msg_v01_ei);

struct qmi_elem_info wlfw_msa_ready_ind_msg_v01_ei[] = {
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 0,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 4,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 17,
		.offset		= 8,
	},
	{
		.data_type	= QMI_UNSIGNED_2_BYTE,
		.elem_len	= 1,
		.elem_size	= 2,
		.array_type	= NO_ARRAY,
		.tlv_type	= 17,
		.offset		= 10,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_msa_ready_ind_msg_v01_ei);

struct qmi_elem_info wlfw_pin_connect_result_ind_msg_v01_ei[] = {
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 0,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 4,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 17,
		.offset		= 8,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 17,
		.offset		= 12,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 18,
		.offset		= 16,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 18,
		.offset		= 20,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_pin_connect_result_ind_msg_v01_ei);

struct qmi_elem_info wlfw_wlan_mode_req_msg_v01_ei[] = {
	{
		.data_type	= QMI_SIGNED_4_BYTE_ENUM,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 1,
		.offset		= 0,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 4,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 5,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 17,
		.offset		= 6,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 17,
		.offset		= 7,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 18,
		.offset		= 8,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 18,
		.offset		= 12,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_wlan_mode_req_msg_v01_ei);

struct qmi_elem_info wlfw_wlan_mode_resp_msg_v01_ei[] = {
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 0,
		.ei_array	= qmi_response_type_v01_ei,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_wlan_mode_resp_msg_v01_ei);

static struct qmi_elem_info wlfw_ce_tgt_pipe_cfg_s_v01_ei[] = {
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 0,
	},
	{
		.data_type	= QMI_SIGNED_4_BYTE_ENUM,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 4,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 8,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 12,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 16,
	},
	{
		.data_type	= QMI_EOTI,
	},
};

static struct qmi_elem_info wlfw_ce_svc_pipe_cfg_s_v01_ei[] = {
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 0,
	},
	{
		.data_type	= QMI_SIGNED_4_BYTE_ENUM,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 4,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 8,
	},
	{
		.data_type	= QMI_EOTI,
	},
};

static struct qmi_elem_info wlfw_shadow_reg_cfg_s_v01_ei[] = {
	{
		.data_type	= QMI_UNSIGNED_2_BYTE,
		.elem_len	= 1,
		.elem_size	= 2,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 0,
	},
	{
		.data_type	= QMI_UNSIGNED_2_BYTE,
		.elem_len	= 1,
		.elem_size	= 2,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 2,
	},
	{
		.data_type	= QMI_EOTI,
	},
};

static struct qmi_elem_info wlfw_shadow_reg_v2_cfg_s_v01_ei[] = {
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 0,
	},
	{
		.data_type	= QMI_EOTI,
	},
};

static struct qmi_elem_info wlfw_rri_over_ddr_cfg_s_v01_ei[] = {
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 0,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 4,
	},
	{
		.data_type	= QMI_EOTI,
	},
};

static struct qmi_elem_info wlfw_msi_cfg_s_v01_ei[] = {
	{
		.data_type	= QMI_UNSIGNED_2_BYTE,
		.elem_len	= 1,
		.elem_size	= 2,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 0,
	},
	{
		.data_type	= QMI_UNSIGNED_2_BYTE,
		.elem_len	= 1,
		.elem_size	= 2,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 2,
	},
	{
		.data_type	= QMI_EOTI,
	},
};

static struct qmi_elem_info wlfw_shadow_reg_v3_cfg_s_v01_ei[] = {
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 0,
	},
	{
		.data_type	= QMI_EOTI,
	},
};

struct qmi_elem_info wlfw_wlan_cfg_req_msg_v01_ei[] = {
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 0,
	},
	{
		.data_type	= QMI_STRING,
		.elem_len	= 17,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 1,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 17,
		.offset		= 18,
	},
	{
		.data_type	= QMI_DATA_LEN,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 17,
		.offset		= 20,
	},
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 12,
		.elem_size	= 20,
		.array_type	= VAR_LEN_ARRAY,
		.tlv_type	= 17,
		.offset		= 24,
		.ei_array	= wlfw_ce_tgt_pipe_cfg_s_v01_ei,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 18,
		.offset		= 264,
	},
	{
		.data_type	= QMI_DATA_LEN,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 18,
		.offset		= 268,
	},
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 24,
		.elem_size	= 12,
		.array_type	= VAR_LEN_ARRAY,
		.tlv_type	= 18,
		.offset		= 272,
		.ei_array	= wlfw_ce_svc_pipe_cfg_s_v01_ei,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 19,
		.offset		= 560,
	},
	{
		.data_type	= QMI_DATA_LEN,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 19,
		.offset		= 564,
	},
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 24,
		.elem_size	= 4,
		.array_type	= VAR_LEN_ARRAY,
		.tlv_type	= 19,
		.offset		= 568,
		.ei_array	= wlfw_shadow_reg_cfg_s_v01_ei,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 20,
		.offset		= 664,
	},
	{
		.data_type	= QMI_DATA_LEN,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 20,
		.offset		= 668,
	},
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 36,
		.elem_size	= 4,
		.array_type	= VAR_LEN_ARRAY,
		.tlv_type	= 20,
		.offset		= 672,
		.ei_array	= wlfw_shadow_reg_v2_cfg_s_v01_ei,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 21,
		.offset		= 816,
	},
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= 8,
		.array_type	= NO_ARRAY,
		.tlv_type	= 21,
		.offset		= 820,
		.ei_array	= wlfw_rri_over_ddr_cfg_s_v01_ei,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 22,
		.offset		= 828,
	},
	{
		.data_type	= QMI_DATA_LEN,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 22,
		.offset		= 832,
	},
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 12,
		.elem_size	= 4,
		.array_type	= VAR_LEN_ARRAY,
		.tlv_type	= 22,
		.offset		= 836,
		.ei_array	= wlfw_msi_cfg_s_v01_ei,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 23,
		.offset		= 884,
	},
	{
		.data_type	= QMI_DATA_LEN,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 23,
		.offset		= 888,
	},
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 60,
		.elem_size	= 4,
		.array_type	= VAR_LEN_ARRAY,
		.tlv_type	= 23,
		.offset		= 892,
		.ei_array	= wlfw_shadow_reg_v3_cfg_s_v01_ei,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_wlan_cfg_req_msg_v01_ei);

struct qmi_elem_info wlfw_wlan_cfg_resp_msg_v01_ei[] = {
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 0,
		.ei_array	= qmi_response_type_v01_ei,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_wlan_cfg_resp_msg_v01_ei);

struct qmi_elem_info wlfw_cap_req_msg_v01_ei[] = {
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_cap_req_msg_v01_ei);

static struct qmi_elem_info wlfw_rf_chip_info_s_v01_ei[] = {
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 0,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 4,
	},
	{
		.data_type	= QMI_EOTI,
	},
};

static struct qmi_elem_info wlfw_rf_board_info_s_v01_ei[] = {
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 0,
	},
	{
		.data_type	= QMI_EOTI,
	},
};

static struct qmi_elem_info wlfw_soc_info_s_v01_ei[] = {
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 0,
	},
	{
		.data_type	= QMI_EOTI,
	},
};

static struct qmi_elem_info wlfw_fw_version_info_s_v01_ei[] = {
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 0,
	},
	{
		.data_type	= QMI_STRING,
		.elem_len	= 33,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 4,
	},
	{
		.data_type	= QMI_EOTI,
	},
};

static struct qmi_elem_info wlfw_dev_mem_info_s_v01_ei[] = {
	{
		.data_type	= QMI_UNSIGNED_8_BYTE,
		.elem_len	= 1,
		.elem_size	= 8,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 0,
	},
	{
		.data_type	= QMI_UNSIGNED_8_BYTE,
		.elem_len	= 1,
		.elem_size	= 8,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 8,
	},
	{
		.data_type	= QMI_EOTI,
	},
};

static struct qmi_elem_info wlfw_pmu_cfg_v01_ei[] = {
	{
		.data_type	= QMI_DATA_LEN,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 0,
	},
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 16,
		.elem_size	= 48,
		.array_type	= VAR_LEN_ARRAY,
		.tlv_type	= 0,
		.offset		= 4,
		.ei_array	= wlfw_pmu_param_v01_ei,
	},
	{
		.data_type	= QMI_EOTI,
	},
};

struct qmi_elem_info wlfw_cap_resp_msg_v01_ei[] = {
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 0,
		.ei_array	= qmi_response_type_v01_ei,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 4,
	},
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= 8,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 8,
		.ei_array	= wlfw_rf_chip_info_s_v01_ei,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 17,
		.offset		= 16,
	},
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 17,
		.offset		= 20,
		.ei_array	= wlfw_rf_board_info_s_v01_ei,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 18,
		.offset		= 24,
	},
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 18,
		.offset		= 28,
		.ei_array	= wlfw_soc_info_s_v01_ei,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 19,
		.offset		= 32,
	},
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= 40,
		.array_type	= NO_ARRAY,
		.tlv_type	= 19,
		.offset		= 36,
		.ei_array	= wlfw_fw_version_info_s_v01_ei,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 20,
		.offset		= 76,
	},
	{
		.data_type	= QMI_STRING,
		.elem_len	= 129,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 20,
		.offset		= 77,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 21,
		.offset		= 206,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 21,
		.offset		= 207,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 22,
		.offset		= 208,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 22,
		.offset		= 212,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 23,
		.offset		= 216,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 23,
		.offset		= 220,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 24,
		.offset		= 224,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 24,
		.offset		= 228,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 25,
		.offset		= 232,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 25,
		.offset		= 236,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 26,
		.offset		= 240,
	},
	{
		.data_type	= QMI_UNSIGNED_8_BYTE,
		.elem_len	= 1,
		.elem_size	= 8,
		.array_type	= NO_ARRAY,
		.tlv_type	= 26,
		.offset		= 248,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 27,
		.offset		= 256,
	},
	{
		.data_type	= QMI_SIGNED_4_BYTE_ENUM,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 27,
		.offset		= 260,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 28,
		.offset		= 264,
	},
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 4,
		.elem_size	= 16,
		.array_type	= STATIC_ARRAY,
		.tlv_type	= 28,
		.offset		= 272,
		.ei_array	= wlfw_dev_mem_info_s_v01_ei,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 29,
		.offset		= 336,
	},
	{
		.data_type	= QMI_STRING,
		.elem_len	= 17,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 29,
		.offset		= 337,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 30,
		.offset		= 354,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 30,
		.offset		= 356,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 31,
		.offset		= 360,
	},
	{
		.data_type	= QMI_UNSIGNED_2_BYTE,
		.elem_len	= 1,
		.elem_size	= 2,
		.array_type	= NO_ARRAY,
		.tlv_type	= 31,
		.offset		= 362,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 32,
		.offset		= 364,
	},
	{
		.data_type	= QMI_SIGNED_4_BYTE_ENUM,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 32,
		.offset		= 368,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 33,
		.offset		= 372,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 33,
		.offset		= 373,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 34,
		.offset		= 374,
	},
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= 772,
		.array_type	= NO_ARRAY,
		.tlv_type	= 34,
		.offset		= 376,
		.ei_array	= wlfw_pmu_cfg_v01_ei,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 35,
		.offset		= 1148,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 35,
		.offset		= 1149,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 36,
		.offset		= 1150,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 36,
		.offset		= 1151,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 37,
		.offset		= 1152,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 37,
		.offset		= 1153,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 38,
		.offset		= 1154,
	},
	{
		.data_type	= QMI_SIGNED_4_BYTE_ENUM,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 38,
		.offset		= 1156,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 39,
		.offset		= 1160,
	},
	{
		.data_type	= QMI_SIGNED_4_BYTE_ENUM,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 39,
		.offset		= 1164,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_cap_resp_msg_v01_ei);

struct qmi_elem_info wlfw_bdf_download_req_msg_v01_ei[] = {
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 1,
		.offset		= 0,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 1,
	},
	{
		.data_type	= QMI_SIGNED_4_BYTE_ENUM,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 4,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 17,
		.offset		= 8,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 17,
		.offset		= 12,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 18,
		.offset		= 16,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 18,
		.offset		= 20,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 19,
		.offset		= 24,
	},
	{
		.data_type	= QMI_DATA_LEN,
		.elem_len	= 1,
		.elem_size	= 2,
		.array_type	= NO_ARRAY,
		.tlv_type	= 19,
		.offset		= 28,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 6144,
		.elem_size	= 1,
		.array_type	= VAR_LEN_ARRAY,
		.tlv_type	= 19,
		.offset		= 32,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 20,
		.offset		= 6176,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 20,
		.offset		= 6177,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 21,
		.offset		= 6178,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 21,
		.offset		= 6179,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_bdf_download_req_msg_v01_ei);

struct qmi_elem_info wlfw_bdf_download_resp_msg_v01_ei[] = {
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 0,
		.ei_array	= qmi_response_type_v01_ei,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 4,
	},
	{
		.data_type	= QMI_UNSIGNED_8_BYTE,
		.elem_len	= 1,
		.elem_size	= 8,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 8,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_bdf_download_resp_msg_v01_ei);

struct qmi_elem_info wlfw_cal_report_req_msg_v01_ei[] = {
	{
		.data_type	= QMI_DATA_LEN,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 1,
		.offset		= 0,
	},
	{
		.data_type	= QMI_SIGNED_4_BYTE_ENUM,
		.elem_len	= 5,
		.elem_size	= 4,
		.array_type	= VAR_LEN_ARRAY,
		.tlv_type	= 1,
		.offset		= 4,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 24,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 25,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 17,
		.offset		= 26,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 17,
		.offset		= 27,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 18,
		.offset		= 28,
	},
	{
		.data_type	= QMI_UNSIGNED_8_BYTE,
		.elem_len	= 1,
		.elem_size	= 8,
		.array_type	= NO_ARRAY,
		.tlv_type	= 18,
		.offset		= 32,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_cal_report_req_msg_v01_ei);

struct qmi_elem_info wlfw_cal_report_resp_msg_v01_ei[] = {
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 0,
		.ei_array	= qmi_response_type_v01_ei,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_cal_report_resp_msg_v01_ei);

struct qmi_elem_info wlfw_initiate_cal_download_ind_msg_v01_ei[] = {
	{
		.data_type	= QMI_SIGNED_4_BYTE_ENUM,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 1,
		.offset		= 0,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 4,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 8,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 17,
		.offset		= 12,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 17,
		.offset		= 16,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_initiate_cal_download_ind_msg_v01_ei);

struct qmi_elem_info wlfw_cal_download_req_msg_v01_ei[] = {
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 1,
		.offset		= 0,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 1,
	},
	{
		.data_type	= QMI_SIGNED_4_BYTE_ENUM,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 4,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 17,
		.offset		= 8,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 17,
		.offset		= 12,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 18,
		.offset		= 16,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 18,
		.offset		= 20,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 19,
		.offset		= 24,
	},
	{
		.data_type	= QMI_DATA_LEN,
		.elem_len	= 1,
		.elem_size	= 2,
		.array_type	= NO_ARRAY,
		.tlv_type	= 19,
		.offset		= 28,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 6144,
		.elem_size	= 1,
		.array_type	= VAR_LEN_ARRAY,
		.tlv_type	= 19,
		.offset		= 32,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 20,
		.offset		= 6176,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 20,
		.offset		= 6177,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 21,
		.offset		= 6178,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 21,
		.offset		= 6180,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_cal_download_req_msg_v01_ei);

struct qmi_elem_info wlfw_cal_download_resp_msg_v01_ei[] = {
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 0,
		.ei_array	= qmi_response_type_v01_ei,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_cal_download_resp_msg_v01_ei);

struct qmi_elem_info wlfw_initiate_cal_update_ind_msg_v01_ei[] = {
	{
		.data_type	= QMI_SIGNED_4_BYTE_ENUM,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 1,
		.offset		= 0,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 4,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 8,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 12,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_initiate_cal_update_ind_msg_v01_ei);

struct qmi_elem_info wlfw_cal_update_req_msg_v01_ei[] = {
	{
		.data_type	= QMI_SIGNED_4_BYTE_ENUM,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 1,
		.offset		= 0,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 4,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_cal_update_req_msg_v01_ei);

struct qmi_elem_info wlfw_cal_update_resp_msg_v01_ei[] = {
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 0,
		.ei_array	= qmi_response_type_v01_ei,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 4,
	},
	{
		.data_type	= QMI_SIGNED_4_BYTE_ENUM,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 8,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 17,
		.offset		= 12,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 17,
		.offset		= 16,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 18,
		.offset		= 20,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 18,
		.offset		= 24,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 19,
		.offset		= 28,
	},
	{
		.data_type	= QMI_DATA_LEN,
		.elem_len	= 1,
		.elem_size	= 2,
		.array_type	= NO_ARRAY,
		.tlv_type	= 19,
		.offset		= 32,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 6144,
		.elem_size	= 1,
		.array_type	= VAR_LEN_ARRAY,
		.tlv_type	= 19,
		.offset		= 36,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 20,
		.offset		= 6180,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 20,
		.offset		= 6181,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 21,
		.offset		= 6182,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 21,
		.offset		= 6184,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_cal_update_resp_msg_v01_ei);

struct qmi_elem_info wlfw_msa_info_req_msg_v01_ei[] = {
	{
		.data_type	= QMI_UNSIGNED_8_BYTE,
		.elem_len	= 1,
		.elem_size	= 8,
		.array_type	= NO_ARRAY,
		.tlv_type	= 1,
		.offset		= 0,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 8,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_msa_info_req_msg_v01_ei);

static struct qmi_elem_info wlfw_memory_region_info_s_v01_ei[] = {
	{
		.data_type	= QMI_UNSIGNED_8_BYTE,
		.elem_len	= 1,
		.elem_size	= 8,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 0,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 8,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 12,
	},
	{
		.data_type	= QMI_EOTI,
	},
};

struct qmi_elem_info wlfw_msa_info_resp_msg_v01_ei[] = {
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 0,
		.ei_array	= qmi_response_type_v01_ei,
	},
	{
		.data_type	= QMI_DATA_LEN,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 3,
		.offset		= 4,
	},
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 2,
		.elem_size	= 16,
		.array_type	= VAR_LEN_ARRAY,
		.tlv_type	= 3,
		.offset		= 8,
		.ei_array	= wlfw_memory_region_info_s_v01_ei,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_msa_info_resp_msg_v01_ei);

struct qmi_elem_info wlfw_msa_ready_req_msg_v01_ei[] = {
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_msa_ready_req_msg_v01_ei);

struct qmi_elem_info wlfw_msa_ready_resp_msg_v01_ei[] = {
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 0,
		.ei_array	= qmi_response_type_v01_ei,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_msa_ready_resp_msg_v01_ei);

struct qmi_elem_info wlfw_ini_req_msg_v01_ei[] = {
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 0,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 1,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_ini_req_msg_v01_ei);

struct qmi_elem_info wlfw_ini_resp_msg_v01_ei[] = {
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 0,
		.ei_array	= qmi_response_type_v01_ei,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_ini_resp_msg_v01_ei);

struct qmi_elem_info wlfw_athdiag_read_req_msg_v01_ei[] = {
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 1,
		.offset		= 0,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 4,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 3,
		.offset		= 8,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_athdiag_read_req_msg_v01_ei);

struct qmi_elem_info wlfw_athdiag_read_resp_msg_v01_ei[] = {
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 0,
		.ei_array	= qmi_response_type_v01_ei,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 4,
	},
	{
		.data_type	= QMI_DATA_LEN,
		.elem_len	= 1,
		.elem_size	= 2,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 8,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 6144,
		.elem_size	= 1,
		.array_type	= VAR_LEN_ARRAY,
		.tlv_type	= 16,
		.offset		= 12,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_athdiag_read_resp_msg_v01_ei);

struct qmi_elem_info wlfw_athdiag_write_req_msg_v01_ei[] = {
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 1,
		.offset		= 0,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 4,
	},
	{
		.data_type	= QMI_DATA_LEN,
		.elem_len	= 1,
		.elem_size	= 2,
		.array_type	= NO_ARRAY,
		.tlv_type	= 3,
		.offset		= 8,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 6144,
		.elem_size	= 1,
		.array_type	= VAR_LEN_ARRAY,
		.tlv_type	= 3,
		.offset		= 12,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_athdiag_write_req_msg_v01_ei);

struct qmi_elem_info wlfw_athdiag_write_resp_msg_v01_ei[] = {
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 0,
		.ei_array	= qmi_response_type_v01_ei,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_athdiag_write_resp_msg_v01_ei);

struct qmi_elem_info wlfw_vbatt_req_msg_v01_ei[] = {
	{
		.data_type	= QMI_UNSIGNED_8_BYTE,
		.elem_len	= 1,
		.elem_size	= 8,
		.array_type	= NO_ARRAY,
		.tlv_type	= 1,
		.offset		= 0,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_vbatt_req_msg_v01_ei);

struct qmi_elem_info wlfw_vbatt_resp_msg_v01_ei[] = {
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 0,
		.ei_array	= qmi_response_type_v01_ei,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_vbatt_resp_msg_v01_ei);

struct qmi_elem_info wlfw_mac_addr_req_msg_v01_ei[] = {
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 0,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 6,
		.elem_size	= 1,
		.array_type	= STATIC_ARRAY,
		.tlv_type	= 16,
		.offset		= 1,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_mac_addr_req_msg_v01_ei);

struct qmi_elem_info wlfw_mac_addr_resp_msg_v01_ei[] = {
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 0,
		.ei_array	= qmi_response_type_v01_ei,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_mac_addr_resp_msg_v01_ei);

static struct qmi_elem_info wlfw_host_ddr_range_s_v01_ei[] = {
	{
		.data_type	= QMI_UNSIGNED_8_BYTE,
		.elem_len	= 1,
		.elem_size	= 8,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 0,
	},
	{
		.data_type	= QMI_UNSIGNED_8_BYTE,
		.elem_len	= 1,
		.elem_size	= 8,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 8,
	},
	{
		.data_type	= QMI_EOTI,
	},
};

static struct qmi_elem_info wlfw_host_mlo_chip_info_s_v01_ei[] = {
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 0,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 1,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 2,
		.elem_size	= 1,
		.array_type	= STATIC_ARRAY,
		.tlv_type	= 0,
		.offset		= 2,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 2,
		.elem_size	= 1,
		.array_type	= STATIC_ARRAY,
		.tlv_type	= 0,
		.offset		= 4,
	},
	{
		.data_type	= QMI_EOTI,
	},
};

static struct qmi_elem_info wlfw_host_mlo_chip_v2_info_s_v01_ei[] = {
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= 6,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 0,
		.ei_array	= wlfw_host_mlo_chip_info_s_v01_ei,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 6,
	},
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 2,
		.elem_size	= 6,
		.array_type	= STATIC_ARRAY,
		.tlv_type	= 0,
		.offset		= 7,
		.ei_array	= wlfw_host_mlo_chip_info_s_v01_ei,
	},
	{
		.data_type	= QMI_EOTI,
	},
};

static struct qmi_elem_info wlfw_host_pcie_link_info_s_v01_ei[] = {
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 0,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 4,
	},
	{
		.data_type	= QMI_EOTI,
	},
};

struct qmi_elem_info wlfw_host_cap_req_msg_v01_ei[] = {
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 0,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 4,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 17,
		.offset		= 8,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 17,
		.offset		= 12,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 18,
		.offset		= 16,
	},
	{
		.data_type	= QMI_DATA_LEN,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 18,
		.offset		= 20,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 32,
		.elem_size	= 4,
		.array_type	= VAR_LEN_ARRAY,
		.tlv_type	= 18,
		.offset		= 24,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 19,
		.offset		= 152,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 19,
		.offset		= 153,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 20,
		.offset		= 154,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 20,
		.offset		= 155,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 21,
		.offset		= 156,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 21,
		.offset		= 157,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 22,
		.offset		= 158,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 22,
		.offset		= 159,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 23,
		.offset		= 160,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 23,
		.offset		= 161,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 24,
		.offset		= 162,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 24,
		.offset		= 163,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 25,
		.offset		= 164,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 25,
		.offset		= 165,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 26,
		.offset		= 166,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 26,
		.offset		= 167,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 27,
		.offset		= 168,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 27,
		.offset		= 172,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 28,
		.offset		= 176,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 28,
		.offset		= 177,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 29,
		.offset		= 178,
	},
	{
		.data_type	= QMI_UNSIGNED_2_BYTE,
		.elem_len	= 1,
		.elem_size	= 2,
		.array_type	= NO_ARRAY,
		.tlv_type	= 29,
		.offset		= 180,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 30,
		.offset		= 182,
	},
	{
		.data_type	= QMI_STRING,
		.elem_len	= 65,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 30,
		.offset		= 183,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 31,
		.offset		= 248,
	},
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 3,
		.elem_size	= 16,
		.array_type	= STATIC_ARRAY,
		.tlv_type	= 31,
		.offset		= 256,
		.ei_array	= wlfw_host_ddr_range_s_v01_ei,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 32,
		.offset		= 304,
	},
	{
		.data_type	= QMI_SIGNED_4_BYTE_ENUM,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 32,
		.offset		= 308,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 33,
		.offset		= 312,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 33,
		.offset		= 313,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 34,
		.offset		= 314,
	},
	{
		.data_type	= QMI_UNSIGNED_2_BYTE,
		.elem_len	= 1,
		.elem_size	= 2,
		.array_type	= NO_ARRAY,
		.tlv_type	= 34,
		.offset		= 316,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 35,
		.offset		= 318,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 35,
		.offset		= 319,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 36,
		.offset		= 320,
	},
	{
		.data_type	= QMI_UNSIGNED_2_BYTE,
		.elem_len	= 1,
		.elem_size	= 2,
		.array_type	= NO_ARRAY,
		.tlv_type	= 36,
		.offset		= 322,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 37,
		.offset		= 324,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 37,
		.offset		= 325,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 38,
		.offset		= 326,
	},
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 3,
		.elem_size	= 6,
		.array_type	= STATIC_ARRAY,
		.tlv_type	= 38,
		.offset		= 327,
		.ei_array	= wlfw_host_mlo_chip_info_s_v01_ei,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 39,
		.offset		= 345,
	},
	{
		.data_type	= QMI_UNSIGNED_8_BYTE,
		.elem_len	= 1,
		.elem_size	= 8,
		.array_type	= NO_ARRAY,
		.tlv_type	= 39,
		.offset		= 352,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 40,
		.offset		= 360,
	},
	{
		.data_type	= QMI_UNSIGNED_2_BYTE,
		.elem_len	= 1,
		.elem_size	= 2,
		.array_type	= NO_ARRAY,
		.tlv_type	= 40,
		.offset		= 362,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 41,
		.offset		= 364,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 41,
		.offset		= 365,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 42,
		.offset		= 366,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 42,
		.offset		= 368,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 43,
		.offset		= 372,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 43,
		.offset		= 376,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 44,
		.offset		= 380,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 44,
		.offset		= 384,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 45,
		.offset		= 388,
	},
	{
		.data_type	= QMI_DATA_LEN,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 45,
		.offset		= 392,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 20,
		.elem_size	= 4,
		.array_type	= VAR_LEN_ARRAY,
		.tlv_type	= 45,
		.offset		= 396,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 46,
		.offset		= 476,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 46,
		.offset		= 477,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 47,
		.offset		= 478,
	},
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 4,
		.elem_size	= 19,
		.array_type	= STATIC_ARRAY,
		.tlv_type	= 47,
		.offset		= 479,
		.ei_array	= wlfw_host_mlo_chip_v2_info_s_v01_ei,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 48,
		.offset		= 555,
	},
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= 8,
		.array_type	= NO_ARRAY,
		.tlv_type	= 48,
		.offset		= 556,
		.ei_array	= wlfw_host_pcie_link_info_s_v01_ei,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_host_cap_req_msg_v01_ei);

struct qmi_elem_info wlfw_host_cap_resp_msg_v01_ei[] = {
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 0,
		.ei_array	= qmi_response_type_v01_ei,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_host_cap_resp_msg_v01_ei);

static struct qmi_elem_info wlfw_mem_seg_s_v01_ei[] = {
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 0,
	},
	{
		.data_type	= QMI_SIGNED_4_BYTE_ENUM,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 4,
	},
	{
		.data_type	= QMI_DATA_LEN,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 8,
	},
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 2,
		.elem_size	= 16,
		.array_type	= VAR_LEN_ARRAY,
		.tlv_type	= 0,
		.offset		= 16,
		.ei_array	= wlfw_mem_cfg_s_v01_ei,
	},
	{
		.data_type	= QMI_EOTI,
	},
};

struct qmi_elem_info wlfw_request_mem_ind_msg_v01_ei[] = {
	{
		.data_type	= QMI_DATA_LEN,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 1,
		.offset		= 0,
	},
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 52,
		.elem_size	= 48,
		.array_type	= VAR_LEN_ARRAY,
		.tlv_type	= 1,
		.offset		= 8,
		.ei_array	= wlfw_mem_seg_s_v01_ei,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_request_mem_ind_msg_v01_ei);

static struct qmi_elem_info wlfw_mem_seg_resp_s_v01_ei[] = {
	{
		.data_type	= QMI_UNSIGNED_8_BYTE,
		.elem_len	= 1,
		.elem_size	= 8,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 0,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 8,
	},
	{
		.data_type	= QMI_SIGNED_4_BYTE_ENUM,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 12,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 16,
	},
	{
		.data_type	= QMI_EOTI,
	},
};

struct qmi_elem_info wlfw_respond_mem_req_msg_v01_ei[] = {
	{
		.data_type	= QMI_DATA_LEN,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 1,
		.offset		= 0,
	},
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 52,
		.elem_size	= 24,
		.array_type	= VAR_LEN_ARRAY,
		.tlv_type	= 1,
		.offset		= 8,
		.ei_array	= wlfw_mem_seg_resp_s_v01_ei,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_respond_mem_req_msg_v01_ei);

static struct qmi_elem_info wlfw_share_mem_info_s_v01_ei[] = {
	{
		.data_type	= QMI_SIGNED_4_BYTE_ENUM,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 0,
	},
	{
		.data_type	= QMI_UNSIGNED_8_BYTE,
		.elem_len	= 1,
		.elem_size	= 8,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 8,
	},
	{
		.data_type	= QMI_UNSIGNED_8_BYTE,
		.elem_len	= 1,
		.elem_size	= 8,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 16,
	},
	{
		.data_type	= QMI_EOTI,
	},
};

struct qmi_elem_info wlfw_respond_mem_resp_msg_v01_ei[] = {
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 0,
		.ei_array	= qmi_response_type_v01_ei,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 4,
	},
	{
		.data_type	= QMI_DATA_LEN,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 8,
	},
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 8,
		.elem_size	= 24,
		.array_type	= VAR_LEN_ARRAY,
		.tlv_type	= 16,
		.offset		= 16,
		.ei_array	= wlfw_share_mem_info_s_v01_ei,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_respond_mem_resp_msg_v01_ei);

struct qmi_elem_info wlfw_fw_mem_ready_ind_msg_v01_ei[] = {
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_fw_mem_ready_ind_msg_v01_ei);

struct qmi_elem_info wlfw_fw_init_done_ind_msg_v01_ei[] = {
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 0,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 4,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 17,
		.offset		= 8,
	},
	{
		.data_type	= QMI_UNSIGNED_2_BYTE,
		.elem_len	= 1,
		.elem_size	= 2,
		.array_type	= NO_ARRAY,
		.tlv_type	= 17,
		.offset		= 10,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_fw_init_done_ind_msg_v01_ei);

struct qmi_elem_info wlfw_rejuvenate_ind_msg_v01_ei[] = {
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 0,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 1,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 17,
		.offset		= 2,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 17,
		.offset		= 3,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 18,
		.offset		= 4,
	},
	{
		.data_type	= QMI_UNSIGNED_2_BYTE,
		.elem_len	= 1,
		.elem_size	= 2,
		.array_type	= NO_ARRAY,
		.tlv_type	= 18,
		.offset		= 6,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 19,
		.offset		= 8,
	},
	{
		.data_type	= QMI_STRING,
		.elem_len	= 129,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 19,
		.offset		= 9,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_rejuvenate_ind_msg_v01_ei);

struct qmi_elem_info wlfw_rejuvenate_ack_req_msg_v01_ei[] = {
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_rejuvenate_ack_req_msg_v01_ei);

struct qmi_elem_info wlfw_rejuvenate_ack_resp_msg_v01_ei[] = {
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 0,
		.ei_array	= qmi_response_type_v01_ei,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_rejuvenate_ack_resp_msg_v01_ei);

struct qmi_elem_info wlfw_dynamic_feature_mask_req_msg_v01_ei[] = {
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 0,
	},
	{
		.data_type	= QMI_UNSIGNED_8_BYTE,
		.elem_len	= 1,
		.elem_size	= 8,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 8,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_dynamic_feature_mask_req_msg_v01_ei);

struct qmi_elem_info wlfw_dynamic_feature_mask_resp_msg_v01_ei[] = {
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 0,
		.ei_array	= qmi_response_type_v01_ei,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 4,
	},
	{
		.data_type	= QMI_UNSIGNED_8_BYTE,
		.elem_len	= 1,
		.elem_size	= 8,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 8,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 17,
		.offset		= 16,
	},
	{
		.data_type	= QMI_UNSIGNED_8_BYTE,
		.elem_len	= 1,
		.elem_size	= 8,
		.array_type	= NO_ARRAY,
		.tlv_type	= 17,
		.offset		= 24,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_dynamic_feature_mask_resp_msg_v01_ei);

struct qmi_elem_info wlfw_m3_info_req_msg_v01_ei[] = {
	{
		.data_type	= QMI_UNSIGNED_8_BYTE,
		.elem_len	= 1,
		.elem_size	= 8,
		.array_type	= NO_ARRAY,
		.tlv_type	= 1,
		.offset		= 0,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 8,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_m3_info_req_msg_v01_ei);

struct qmi_elem_info wlfw_m3_info_resp_msg_v01_ei[] = {
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 0,
		.ei_array	= qmi_response_type_v01_ei,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_m3_info_resp_msg_v01_ei);

struct qmi_elem_info wlfw_xo_cal_ind_msg_v01_ei[] = {
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 1,
		.offset		= 0,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_xo_cal_ind_msg_v01_ei);

struct qmi_elem_info wlfw_cal_done_ind_msg_v01_ei[] = {
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 0,
	},
	{
		.data_type	= QMI_UNSIGNED_8_BYTE,
		.elem_len	= 1,
		.elem_size	= 8,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 8,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_cal_done_ind_msg_v01_ei);

struct qmi_elem_info wlfw_qdss_trace_req_mem_ind_msg_v01_ei[] = {
	{
		.data_type	= QMI_DATA_LEN,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 1,
		.offset		= 0,
	},
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 52,
		.elem_size	= 48,
		.array_type	= VAR_LEN_ARRAY,
		.tlv_type	= 1,
		.offset		= 8,
		.ei_array	= wlfw_mem_seg_s_v01_ei,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_qdss_trace_req_mem_ind_msg_v01_ei);

struct qmi_elem_info wlfw_qdss_trace_mem_info_req_msg_v01_ei[] = {
	{
		.data_type	= QMI_DATA_LEN,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 1,
		.offset		= 0,
	},
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 52,
		.elem_size	= 24,
		.array_type	= VAR_LEN_ARRAY,
		.tlv_type	= 1,
		.offset		= 8,
		.ei_array	= wlfw_mem_seg_resp_s_v01_ei,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 1256,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 1257,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_qdss_trace_mem_info_req_msg_v01_ei);

struct qmi_elem_info wlfw_qdss_trace_mem_info_resp_msg_v01_ei[] = {
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 0,
		.ei_array	= qmi_response_type_v01_ei,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_qdss_trace_mem_info_resp_msg_v01_ei);

struct qmi_elem_info wlfw_qdss_trace_save_ind_msg_v01_ei[] = {
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 1,
		.offset		= 0,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 4,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 8,
	},
	{
		.data_type	= QMI_DATA_LEN,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 12,
	},
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 52,
		.elem_size	= 24,
		.array_type	= VAR_LEN_ARRAY,
		.tlv_type	= 16,
		.offset		= 16,
		.ei_array	= wlfw_mem_seg_resp_s_v01_ei,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 17,
		.offset		= 1264,
	},
	{
		.data_type	= QMI_STRING,
		.elem_len	= 17,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 17,
		.offset		= 1265,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_qdss_trace_save_ind_msg_v01_ei);

struct qmi_elem_info wlfw_qdss_trace_data_req_msg_v01_ei[] = {
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 1,
		.offset		= 0,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_qdss_trace_data_req_msg_v01_ei);

struct qmi_elem_info wlfw_qdss_trace_data_resp_msg_v01_ei[] = {
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 0,
		.ei_array	= qmi_response_type_v01_ei,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 4,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 8,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 17,
		.offset		= 12,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 17,
		.offset		= 16,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 18,
		.offset		= 20,
	},
	{
		.data_type	= QMI_DATA_LEN,
		.elem_len	= 1,
		.elem_size	= 2,
		.array_type	= NO_ARRAY,
		.tlv_type	= 18,
		.offset		= 24,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 6144,
		.elem_size	= 1,
		.array_type	= VAR_LEN_ARRAY,
		.tlv_type	= 18,
		.offset		= 28,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 19,
		.offset		= 6172,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 19,
		.offset		= 6173,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_qdss_trace_data_resp_msg_v01_ei);

struct qmi_elem_info wlfw_qdss_trace_config_download_req_msg_v01_ei[] = {
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 0,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 4,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 17,
		.offset		= 8,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 17,
		.offset		= 12,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 18,
		.offset		= 16,
	},
	{
		.data_type	= QMI_DATA_LEN,
		.elem_len	= 1,
		.elem_size	= 2,
		.array_type	= NO_ARRAY,
		.tlv_type	= 18,
		.offset		= 20,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 6144,
		.elem_size	= 1,
		.array_type	= VAR_LEN_ARRAY,
		.tlv_type	= 18,
		.offset		= 24,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 19,
		.offset		= 6168,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 19,
		.offset		= 6169,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_qdss_trace_config_download_req_msg_v01_ei);

struct qmi_elem_info wlfw_qdss_trace_config_download_resp_msg_v01_ei[] = {
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 0,
		.ei_array	= qmi_response_type_v01_ei,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_qdss_trace_config_download_resp_msg_v01_ei);

struct qmi_elem_info wlfw_qdss_trace_mode_req_msg_v01_ei[] = {
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 0,
	},
	{
		.data_type	= QMI_SIGNED_4_BYTE_ENUM,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 4,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 17,
		.offset		= 8,
	},
	{
		.data_type	= QMI_UNSIGNED_8_BYTE,
		.elem_len	= 1,
		.elem_size	= 8,
		.array_type	= NO_ARRAY,
		.tlv_type	= 17,
		.offset		= 16,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 18,
		.offset		= 24,
	},
	{
		.data_type	= QMI_SIGNED_4_BYTE_ENUM,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 18,
		.offset		= 28,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_qdss_trace_mode_req_msg_v01_ei);

struct qmi_elem_info wlfw_qdss_trace_mode_resp_msg_v01_ei[] = {
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 0,
		.ei_array	= qmi_response_type_v01_ei,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_qdss_trace_mode_resp_msg_v01_ei);

struct qmi_elem_info wlfw_qdss_trace_free_ind_msg_v01_ei[] = {
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 0,
	},
	{
		.data_type	= QMI_DATA_LEN,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 4,
	},
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 52,
		.elem_size	= 24,
		.array_type	= VAR_LEN_ARRAY,
		.tlv_type	= 16,
		.offset		= 8,
		.ei_array	= wlfw_mem_seg_resp_s_v01_ei,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_qdss_trace_free_ind_msg_v01_ei);

struct qmi_elem_info wlfw_shutdown_req_msg_v01_ei[] = {
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 0,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 1,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_shutdown_req_msg_v01_ei);

struct qmi_elem_info wlfw_shutdown_resp_msg_v01_ei[] = {
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 0,
		.ei_array	= qmi_response_type_v01_ei,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_shutdown_resp_msg_v01_ei);

struct qmi_elem_info wlfw_antenna_switch_req_msg_v01_ei[] = {
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_antenna_switch_req_msg_v01_ei);

struct qmi_elem_info wlfw_antenna_switch_resp_msg_v01_ei[] = {
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 0,
		.ei_array	= qmi_response_type_v01_ei,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 4,
	},
	{
		.data_type	= QMI_UNSIGNED_8_BYTE,
		.elem_len	= 1,
		.elem_size	= 8,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 8,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_antenna_switch_resp_msg_v01_ei);

struct qmi_elem_info wlfw_antenna_grant_req_msg_v01_ei[] = {
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 0,
	},
	{
		.data_type	= QMI_UNSIGNED_8_BYTE,
		.elem_len	= 1,
		.elem_size	= 8,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 8,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_antenna_grant_req_msg_v01_ei);

struct qmi_elem_info wlfw_antenna_grant_resp_msg_v01_ei[] = {
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 0,
		.ei_array	= qmi_response_type_v01_ei,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_antenna_grant_resp_msg_v01_ei);

struct qmi_elem_info wlfw_wfc_call_status_req_msg_v01_ei[] = {
	{
		.data_type	= QMI_DATA_LEN,
		.elem_len	= 1,
		.elem_size	= 2,
		.array_type	= NO_ARRAY,
		.tlv_type	= 1,
		.offset		= 0,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 256,
		.elem_size	= 1,
		.array_type	= VAR_LEN_ARRAY,
		.tlv_type	= 1,
		.offset		= 4,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 260,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 261,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 17,
		.offset		= 262,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 17,
		.offset		= 263,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 18,
		.offset		= 264,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 18,
		.offset		= 265,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 19,
		.offset		= 266,
	},
	{
		.data_type	= QMI_UNSIGNED_8_BYTE,
		.elem_len	= 1,
		.elem_size	= 8,
		.array_type	= NO_ARRAY,
		.tlv_type	= 19,
		.offset		= 272,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 20,
		.offset		= 280,
	},
	{
		.data_type	= QMI_UNSIGNED_2_BYTE,
		.elem_len	= 1,
		.elem_size	= 2,
		.array_type	= NO_ARRAY,
		.tlv_type	= 20,
		.offset		= 282,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 21,
		.offset		= 284,
	},
	{
		.data_type	= QMI_SIGNED_4_BYTE_ENUM,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 21,
		.offset		= 288,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_wfc_call_status_req_msg_v01_ei);

struct qmi_elem_info wlfw_wfc_call_status_resp_msg_v01_ei[] = {
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 0,
		.ei_array	= qmi_response_type_v01_ei,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_wfc_call_status_resp_msg_v01_ei);

struct qmi_elem_info wlfw_get_info_req_msg_v01_ei[] = {
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 1,
		.offset		= 0,
	},
	{
		.data_type	= QMI_DATA_LEN,
		.elem_len	= 1,
		.elem_size	= 2,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 4,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 6144,
		.elem_size	= 1,
		.array_type	= VAR_LEN_ARRAY,
		.tlv_type	= 2,
		.offset		= 8,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_get_info_req_msg_v01_ei);

struct qmi_elem_info wlfw_get_info_resp_msg_v01_ei[] = {
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 0,
		.ei_array	= qmi_response_type_v01_ei,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_get_info_resp_msg_v01_ei);

struct qmi_elem_info wlfw_respond_get_info_ind_msg_v01_ei[] = {
	{
		.data_type	= QMI_DATA_LEN,
		.elem_len	= 1,
		.elem_size	= 2,
		.array_type	= NO_ARRAY,
		.tlv_type	= 1,
		.offset		= 0,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 6144,
		.elem_size	= 1,
		.array_type	= VAR_LEN_ARRAY,
		.tlv_type	= 1,
		.offset		= 4,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 6148,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 6149,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 17,
		.offset		= 6150,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 17,
		.offset		= 6151,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 18,
		.offset		= 6152,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 18,
		.offset		= 6156,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_respond_get_info_ind_msg_v01_ei);

struct qmi_elem_info wlfw_device_info_req_msg_v01_ei[] = {
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_device_info_req_msg_v01_ei);

struct qmi_elem_info wlfw_device_info_resp_msg_v01_ei[] = {
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 0,
		.ei_array	= qmi_response_type_v01_ei,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 4,
	},
	{
		.data_type	= QMI_UNSIGNED_8_BYTE,
		.elem_len	= 1,
		.elem_size	= 8,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 8,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 17,
		.offset		= 16,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 17,
		.offset		= 20,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 18,
		.offset		= 24,
	},
	{
		.data_type	= QMI_UNSIGNED_8_BYTE,
		.elem_len	= 1,
		.elem_size	= 8,
		.array_type	= NO_ARRAY,
		.tlv_type	= 18,
		.offset		= 32,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 19,
		.offset		= 40,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 19,
		.offset		= 44,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_device_info_resp_msg_v01_ei);

struct qmi_elem_info wlfw_m3_dump_upload_req_ind_msg_v01_ei[] = {
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 1,
		.offset		= 0,
	},
	{
		.data_type	= QMI_UNSIGNED_8_BYTE,
		.elem_len	= 1,
		.elem_size	= 8,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 8,
	},
	{
		.data_type	= QMI_UNSIGNED_8_BYTE,
		.elem_len	= 1,
		.elem_size	= 8,
		.array_type	= NO_ARRAY,
		.tlv_type	= 3,
		.offset		= 16,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_m3_dump_upload_req_ind_msg_v01_ei);

struct qmi_elem_info wlfw_m3_dump_upload_done_req_msg_v01_ei[] = {
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 1,
		.offset		= 0,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 4,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_m3_dump_upload_done_req_msg_v01_ei);

struct qmi_elem_info wlfw_m3_dump_upload_done_resp_msg_v01_ei[] = {
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 0,
		.ei_array	= qmi_response_type_v01_ei,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_m3_dump_upload_done_resp_msg_v01_ei);

struct qmi_elem_info wlfw_soc_wake_req_msg_v01_ei[] = {
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 0,
	},
	{
		.data_type	= QMI_SIGNED_4_BYTE_ENUM,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 4,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_soc_wake_req_msg_v01_ei);

struct qmi_elem_info wlfw_soc_wake_resp_msg_v01_ei[] = {
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 0,
		.ei_array	= qmi_response_type_v01_ei,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_soc_wake_resp_msg_v01_ei);

struct qmi_elem_info wlfw_power_save_req_msg_v01_ei[] = {
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 0,
	},
	{
		.data_type	= QMI_SIGNED_4_BYTE_ENUM,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 4,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_power_save_req_msg_v01_ei);

struct qmi_elem_info wlfw_power_save_resp_msg_v01_ei[] = {
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 0,
		.ei_array	= qmi_response_type_v01_ei,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_power_save_resp_msg_v01_ei);

struct qmi_elem_info wlfw_wfc_call_twt_config_ind_msg_v01_ei[] = {
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 0,
	},
	{
		.data_type	= QMI_UNSIGNED_8_BYTE,
		.elem_len	= 1,
		.elem_size	= 8,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 8,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 17,
		.offset		= 16,
	},
	{
		.data_type	= QMI_UNSIGNED_2_BYTE,
		.elem_len	= 1,
		.elem_size	= 2,
		.array_type	= NO_ARRAY,
		.tlv_type	= 17,
		.offset		= 18,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 18,
		.offset		= 20,
	},
	{
		.data_type	= QMI_UNSIGNED_2_BYTE,
		.elem_len	= 1,
		.elem_size	= 2,
		.array_type	= NO_ARRAY,
		.tlv_type	= 18,
		.offset		= 22,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 19,
		.offset		= 24,
	},
	{
		.data_type	= QMI_UNSIGNED_2_BYTE,
		.elem_len	= 1,
		.elem_size	= 2,
		.array_type	= NO_ARRAY,
		.tlv_type	= 19,
		.offset		= 26,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 20,
		.offset		= 28,
	},
	{
		.data_type	= QMI_UNSIGNED_2_BYTE,
		.elem_len	= 1,
		.elem_size	= 2,
		.array_type	= NO_ARRAY,
		.tlv_type	= 20,
		.offset		= 30,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 21,
		.offset		= 32,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 21,
		.offset		= 33,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_wfc_call_twt_config_ind_msg_v01_ei);

struct qmi_elem_info wlfw_qdss_mem_ready_ind_msg_v01_ei[] = {
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_qdss_mem_ready_ind_msg_v01_ei);

struct qmi_elem_info wlfw_pcie_gen_switch_req_msg_v01_ei[] = {
	{
		.data_type	= QMI_SIGNED_4_BYTE_ENUM,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 1,
		.offset		= 0,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_pcie_gen_switch_req_msg_v01_ei);

struct qmi_elem_info wlfw_pcie_gen_switch_resp_msg_v01_ei[] = {
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 0,
		.ei_array	= qmi_response_type_v01_ei,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_pcie_gen_switch_resp_msg_v01_ei);

static struct qmi_elem_info wlfw_m3_segment_info_s_v01_ei[] = {
	{
		.data_type	= QMI_SIGNED_4_BYTE_ENUM,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 0,
	},
	{
		.data_type	= QMI_UNSIGNED_8_BYTE,
		.elem_len	= 1,
		.elem_size	= 8,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 8,
	},
	{
		.data_type	= QMI_UNSIGNED_8_BYTE,
		.elem_len	= 1,
		.elem_size	= 8,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 16,
	},
	{
		.data_type	= QMI_STRING,
		.elem_len	= 17,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 24,
	},
	{
		.data_type	= QMI_EOTI,
	},
};

struct qmi_elem_info wlfw_m3_dump_upload_segments_req_ind_msg_v01_ei[] = {
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 1,
		.offset		= 0,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 4,
	},
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 10,
		.elem_size	= 48,
		.array_type	= STATIC_ARRAY,
		.tlv_type	= 3,
		.offset		= 8,
		.ei_array	= wlfw_m3_segment_info_s_v01_ei,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_m3_dump_upload_segments_req_ind_msg_v01_ei);

struct qmi_elem_info wlfw_subsys_restart_level_req_msg_v01_ei[] = {
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 0,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 1,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_subsys_restart_level_req_msg_v01_ei);

struct qmi_elem_info wlfw_subsys_restart_level_resp_msg_v01_ei[] = {
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 0,
		.ei_array	= qmi_response_type_v01_ei,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_subsys_restart_level_resp_msg_v01_ei);

struct qmi_elem_info wlfw_ini_file_download_req_msg_v01_ei[] = {
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 0,
	},
	{
		.data_type	= QMI_SIGNED_4_BYTE_ENUM,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 4,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 17,
		.offset		= 8,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 17,
		.offset		= 12,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 18,
		.offset		= 16,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 18,
		.offset		= 20,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 19,
		.offset		= 24,
	},
	{
		.data_type	= QMI_DATA_LEN,
		.elem_len	= 1,
		.elem_size	= 2,
		.array_type	= NO_ARRAY,
		.tlv_type	= 19,
		.offset		= 28,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 6144,
		.elem_size	= 1,
		.array_type	= VAR_LEN_ARRAY,
		.tlv_type	= 19,
		.offset		= 32,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 20,
		.offset		= 6176,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 20,
		.offset		= 6177,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_ini_file_download_req_msg_v01_ei);

struct qmi_elem_info wlfw_ini_file_download_resp_msg_v01_ei[] = {
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 0,
		.ei_array	= qmi_response_type_v01_ei,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_ini_file_download_resp_msg_v01_ei);

struct qmi_elem_info wlfw_phy_cap_req_msg_v01_ei[] = {
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_phy_cap_req_msg_v01_ei);

struct qmi_elem_info wlfw_phy_cap_resp_msg_v01_ei[] = {
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 0,
		.ei_array	= qmi_response_type_v01_ei,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 4,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 5,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 17,
		.offset		= 6,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 17,
		.offset		= 8,
	},
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 18,
		.offset		= 12,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 18,
		.offset		= 16,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_phy_cap_resp_msg_v01_ei);

struct qmi_elem_info wlfw_wlan_hw_init_cfg_req_msg_v01_ei[] = {
	{
		.data_type	= QMI_OPT_FLAG,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 0,
	},
	{
		.data_type	= QMI_SIGNED_4_BYTE_ENUM,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 16,
		.offset		= 4,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_wlan_hw_init_cfg_req_msg_v01_ei);

struct qmi_elem_info wlfw_wlan_hw_init_cfg_resp_msg_v01_ei[] = {
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 0,
		.ei_array	= qmi_response_type_v01_ei,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_wlan_hw_init_cfg_resp_msg_v01_ei);

struct qmi_elem_info wlfw_pcie_link_ctrl_req_msg_v01_ei[] = {
	{
		.data_type	= QMI_SIGNED_4_BYTE_ENUM,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 1,
		.offset		= 0,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_pcie_link_ctrl_req_msg_v01_ei);

struct qmi_elem_info wlfw_pcie_link_ctrl_resp_msg_v01_ei[] = {
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 0,
		.ei_array	= qmi_response_type_v01_ei,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_pcie_link_ctrl_resp_msg_v01_ei);

struct qmi_elem_info wlfw_aux_uc_info_req_msg_v01_ei[] = {
	{
		.data_type	= QMI_UNSIGNED_8_BYTE,
		.elem_len	= 1,
		.elem_size	= 8,
		.array_type	= NO_ARRAY,
		.tlv_type	= 1,
		.offset		= 0,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 8,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_aux_uc_info_req_msg_v01_ei);

struct qmi_elem_info wlfw_aux_uc_info_resp_msg_v01_ei[] = {
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 0,
		.ei_array	= qmi_response_type_v01_ei,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_aux_uc_info_resp_msg_v01_ei);

struct qmi_elem_info wlfw_tme_lite_info_req_msg_v01_ei[] = {
	{
		.data_type	= QMI_SIGNED_4_BYTE_ENUM,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 1,
		.offset		= 0,
	},
	{
		.data_type	= QMI_UNSIGNED_8_BYTE,
		.elem_len	= 1,
		.elem_size	= 8,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 8,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 3,
		.offset		= 16,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_tme_lite_info_req_msg_v01_ei);

struct qmi_elem_info wlfw_tme_lite_info_resp_msg_v01_ei[] = {
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 0,
		.ei_array	= qmi_response_type_v01_ei,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_tme_lite_info_resp_msg_v01_ei);

struct qmi_elem_info wlfw_fw_ssr_ind_msg_v01_ei[] = {
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_fw_ssr_ind_msg_v01_ei);

struct qmi_elem_info wlfw_bmps_ctrl_req_msg_v01_ei[] = {
	{
		.data_type	= QMI_SIGNED_4_BYTE_ENUM,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 1,
		.offset		= 0,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_bmps_ctrl_req_msg_v01_ei);

struct qmi_elem_info wlfw_bmps_ctrl_resp_msg_v01_ei[] = {
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 2,
		.offset		= 0,
		.ei_array	= qmi_response_type_v01_ei,
	},
	{
		.data_type	= QMI_EOTI,
	},
};
EXPORT_SYMBOL(wlfw_bmps_ctrl_resp_msg_v01_ei);

static struct qmi_elem_info wlfw_pmu_param_v01_ei[] = {
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 32,
		.elem_size	= 1,
		.array_type	= STATIC_ARRAY,
		.tlv_type	= 0,
		.offset		= 0,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 32,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 36,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 40,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 44,
	},
	{
		.data_type	= QMI_EOTI,
	},
};

static struct qmi_elem_info wlfw_mem_cfg_s_v01_ei[] = {
	{
		.data_type	= QMI_UNSIGNED_8_BYTE,
		.elem_len	= 1,
		.elem_size	= 8,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 0,
	},
	{
		.data_type	= QMI_UNSIGNED_4_BYTE,
		.elem_len	= 1,
		.elem_size	= 4,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 8,
	},
	{
		.data_type	= QMI_UNSIGNED_1_BYTE,
		.elem_len	= 1,
		.elem_size	= 1,
		.array_type	= NO_ARRAY,
		.tlv_type	= 0,
		.offset		= 12,
	},
	{
		.data_type	= QMI_EOTI,
	},
};


/*
 * The vendor module refuses to load unless the device tree contains an
 * enabled "qcom,wlan" node: it walks every node carrying that property and
 * returns success for the first available one, -ENODEV otherwise.  This is
 * init_module at .init.text+0x4 (108 bytes; .init.text is 0x70 bytes total,
 * the first 4 bytes being the KCFI type hash prelude).
 */
static int __init wlan_firmware_service_init(void)
{
	struct device_node *node;

	for (node = of_find_node_with_property(NULL, "qcom,wlan"); node;
	     node = of_find_node_with_property(node, "qcom,wlan")) {
		if (of_device_is_available(node))
			return 0;
	}

	return -ENODEV;
}

module_init(wlan_firmware_service_init);

MODULE_LICENSE("GPL v2");
MODULE_DESCRIPTION("WLAN FW QMI service");
