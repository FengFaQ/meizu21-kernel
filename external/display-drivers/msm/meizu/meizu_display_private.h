/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Meizu display private extension types.
 *
 * The retail msm_drm.ko proves the exported prototypes use these enum types
 * (kCFI type hashes of the retail module match these tag names), but the
 * original private header is not part of the open-source vendor drop.  The
 * panel-event enum is recovered exactly from the retail kernel's BTF
 * (cs_press_m68.ko / panel_event_notifier.ko).  The enumerator names of the
 * power/fingerprint enums are not recoverable from the module image; only the
 * values observed in the disassembly are fixed below.
 */
#ifndef _MEIZU_DISPLAY_PRIVATE_H_
#define _MEIZU_DISPLAY_PRIVATE_H_

#include <linux/types.h>

struct dsi_panel;
struct drm_panel;

/* Recovered exactly from the retail kernel BTF. */
enum panel_event_notifier_tag {
	PANEL_EVENT_NOTIFICATION_NONE,
	PANEL_EVENT_NOTIFICATION_PRIMARY,
	PANEL_EVENT_NOTIFICATION_SECONDARY,
	PANEL_EVENT_NOTIFICATION_MAX,
};

enum panel_event_notification_type {
	DRM_PANEL_EVENT_NONE,
	DRM_PANEL_EVENT_BLANK,
	DRM_PANEL_EVENT_UNBLANK,
	DRM_PANEL_EVENT_BLANK_LP,
	DRM_PANEL_EVENT_FPS_CHANGE,
	DRM_PANEL_EVENT_OFP_UI_READY,
	DRM_PANEL_EVENT_OFP_UI_DISAPPEAR,
	DRM_PANEL_EVENT_MAX,
};

/*
 * Values observed in the retail code: display_get_power_status() reports
 * 2 for "on" and 0 otherwise, and the retail log distinguishes "off or doze".
 */
enum display_power_status {
	DISPLAY_POWER_STATUS_OFF = 0,
	DISPLAY_POWER_STATUS_DOZE = 1,
	DISPLAY_POWER_STATUS_ON = 2,
};

/*
 * Enumerators not recoverable; the retail code treats the value as an opaque
 * scene index (OFD compares 1 and 5).  Only the tag name is proven by kCFI.
 */
enum display_fingerprint_scene {
	DISPLAY_FINGERPRINT_SCENE_DEFAULT = 0,
};

/*
 * Kernel-side notification layout used by this tree's
 * panel_event_notification_trigger(): notif_type, notif_data{old_fps,new_fps,
 * early_trigger}, panel.  The retail (newer) header appends a u32 "data"
 * member before "panel"; this tree's panel_event_notifier module does not
 * consume it, so the exported helper logs it but cannot forward it.
 */
struct panel_event_notification {
	enum panel_event_notification_type notif_type;
	struct {
		u32 old_fps;
		u32 new_fps;
		bool early_trigger;
	} notif_data;
	struct drm_panel *panel;
};

extern void panel_event_notification_trigger(
		enum panel_event_notifier_tag tag,
		struct panel_event_notification *notification);

#endif /* _MEIZU_DISPLAY_PRIVATE_H_ */
