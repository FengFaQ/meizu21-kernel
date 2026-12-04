// SPDX-License-Identifier: GPL-2.0-only
/*
 * Meizu display private extension: power-status / panel-event / fingerprint
 * scene accessors exported to the rest of the vendor module set.
 *
 * Reconstructed from the retail msm_drm.ko (d75697db...e7743f) symbol table,
 * .rela.text relocations, referenced .rodata strings and kCFI type hashes.
 * The original translation unit is not present in the open-source vendor
 * drop; link-order evidence puts these routines in the Meizu-owned region
 * between dsi/dsi_display_test.o and dsi/dsi_parser.o.
 */

#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/types.h>
#include <linux/errno.h>
#include <linux/string.h>
#include <drm/drm_panel.h>

#include "meizu_display_private.h"
#include "../dsi/dsi_panel.h"

/* Log knobs shared with the other Meizu display units. */
int xjmz_dsi_log_type;
int xjmz_lcd_log_level = 3;

/* Power state, exported through display_set/get_power_status(). */
static int display_status = 1;
/* Keep the retail 32-bit .data object (prevents 1-byte narrowing). */
static int *const display_status_ref __attribute__((used)) = &display_status;

/* AOD state, driven from display_set_power_status(). */
static u8 xjsd_aod_state;

/* Current fingerprint (OFP) scene. */
static int display_current_scene;

#define LCD_ERR(fmt, ...) \
	pr_err("[LCD][ERR][%s:%d] " fmt, __func__, __LINE__, ##__VA_ARGS__)
#define LCD_INFO(fmt, ...) \
	pr_info("[LCD][INFO][%s:%d] " fmt, __func__, __LINE__, ##__VA_ARGS__)

noinline int display_customize_log_control(int type)
{
	return (xjmz_dsi_log_type & type) != 0;
}

noinline void display_panel_set_aod_state(bool state)
{
	xjsd_aod_state = state;

	if (xjmz_lcd_log_level >= 2)
		LCD_INFO("aod_state = %d\n", state);
}

noinline u8 display_panel_get_aod_state(void)
{
	return xjsd_aod_state;
}

/**
 * display_set_power_status() - record display power state.
 * @status: DISPLAY_POWER_STATUS_OFF powers down, anything else powers up.
 *
 * Turning the display off also drops a pending AOD state so that a later
 * power-on does not resume the always-on panel unexpectedly.
 */
void display_set_power_status(enum display_power_status status)
{
	if (status) {
		display_status = 1;
	} else {
		display_status = 0;
		if (display_panel_get_aod_state())
			display_panel_set_aod_state(false);
	}
}
EXPORT_SYMBOL(display_set_power_status);

/**
 * display_get_power_status() - report display power state.
 * @status: output, DISPLAY_POWER_STATUS_ON when powered on, OFF otherwise.
 */
void display_get_power_status(enum display_power_status *status)
{
	*status = display_status ?
		DISPLAY_POWER_STATUS_ON : DISPLAY_POWER_STATUS_OFF;
}
EXPORT_SYMBOL(display_get_power_status);

enum display_fingerprint_scene display_get_fingerprint_scene(void)
{
	return (enum display_fingerprint_scene)display_current_scene;
}
EXPORT_SYMBOL(display_get_fingerprint_scene);

void display_set_fingerprint_scene(enum display_fingerprint_scene scene)
{
	display_current_scene = scene;

	if (display_customize_log_control(0x20))
		pr_err("[[xOFP]] dsi %s display_current_scene=%d\n",
		       __func__, display_current_scene);
}
EXPORT_SYMBOL(display_set_fingerprint_scene);

/**
 * display_panel_event_data_notifier_trigger() - relay a panel event.
 * @panel: DSI panel whose event is being reported.
 * @type: DRM panel event type.
 * @data: event payload (logged; this tree's notifier layout has no data slot).
 * @early_trigger: true when raised before the commit is applied.
 *
 * Return: 0 on success, -ENODEV on a NULL panel.
 */
int display_panel_event_data_notifier_trigger(struct dsi_panel *panel,
					      enum panel_event_notification_type type,
					      u32 data, bool early_trigger)
{
	struct panel_event_notification notification = { 0 };
	enum panel_event_notifier_tag tag;

	if (!panel) {
		LCD_ERR("Invalid params\n");
		return -ENODEV;
	}

	if (!strcmp(panel->type, "secondary"))
		tag = PANEL_EVENT_NOTIFICATION_SECONDARY;
	else
		tag = PANEL_EVENT_NOTIFICATION_PRIMARY;

	if (xjmz_lcd_log_level >= 2)
		LCD_INFO("[%s] type=0x%X, data=%d, early_trigger=%d\n",
			 panel->type, type, data, early_trigger);

	notification.notif_type = type;
	notification.notif_data.early_trigger = early_trigger;
	notification.panel = &panel->drm_panel;
	panel_event_notification_trigger(tag, &notification);

	return 0;
}
EXPORT_SYMBOL(display_panel_event_data_notifier_trigger);
