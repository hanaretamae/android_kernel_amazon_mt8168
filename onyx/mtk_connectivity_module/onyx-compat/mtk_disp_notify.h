/* SPDX-License-Identifier: GPL-2.0 */
/*
 * onyx 6.18: MediaTek's display blank notifier (5.10+ vendor kernels) does
 * not exist. The display on onyx is on from boot, and the 4.14 kernel sends
 * the drivers an UNBLANK event at boot: registering delivers that one event,
 * so the drivers start in the state they reach on 4.14. Later blank changes
 * are not reported (the connectivity firmware is told the screen stays on).
 */
#ifndef ONYX_MTK_DISP_NOTIFY_H
#define ONYX_MTK_DISP_NOTIFY_H
#include <linux/notifier.h>

#define MTK_DISP_EARLY_EVENT_BLANK	0x00
#define MTK_DISP_EVENT_BLANK		0x01
#define MTK_DISP_BLANK_UNBLANK		0x00
#define MTK_DISP_BLANK_POWERDOWN	0x01

static inline int mtk_disp_notifier_register(const char *source,
					     struct notifier_block *nb)
{
	int blank = MTK_DISP_BLANK_UNBLANK;

	nb->notifier_call(nb, MTK_DISP_EVENT_BLANK, &blank);
	return 0;
}

static inline int mtk_disp_notifier_unregister(struct notifier_block *nb)
{
	return 0;
}
#endif
