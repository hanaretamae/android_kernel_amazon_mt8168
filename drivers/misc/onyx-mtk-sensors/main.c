// SPDX-License-Identifier: GPL-2.0
/*
 * MediaTek sensors-1.0 (accelerometer, mc34xx; ambient light, ltr559) of the
 * onyx 4.14 kernel as one module for 6.18: the stock vendor's sensor HAL (sensors.mt8168.so) uses its
 * misc devices and sysfs. The 4.14 initcall levels (subsys, module, late) are
 * kept as the call order below. docs/PORTING_PLAN.md, Step G1-c.
 */
#include <linux/module.h>

int onyx_init_sensor_event(void);
int onyx_init_sensor_attr(void);
int onyx_init_sensor_list(void);
int onyx_init_mc34xx(void);
int onyx_init_accel(void);
int onyx_init_ltr559(void);
int onyx_init_alsps(void);
void onyx_exit_sensor_list(void);
void onyx_exit_mc34xx(void);
void onyx_exit_accel(void);
void onyx_exit_ltr559(void);
void onyx_exit_alsps(void);

static int __init onyx_mtk_sensors_init(void)
{
	int ret;

	ret = onyx_init_sensor_event();
	if (ret)
		pr_err("onyx-mtk-sensors: sensor_event: %d\n", ret);
	ret = onyx_init_sensor_attr();
	if (ret)
		pr_err("onyx-mtk-sensors: sensor_attr: %d\n", ret);
	ret = onyx_init_sensor_list();
	if (ret)
		pr_err("onyx-mtk-sensors: sensor_list: %d\n", ret);
	ret = onyx_init_mc34xx();
	if (ret)
		pr_err("onyx-mtk-sensors: mc34xx: %d\n", ret);
	ret = onyx_init_accel();
	if (ret)
		pr_err("onyx-mtk-sensors: accel: %d\n", ret);
	ret = onyx_init_ltr559();
	if (ret)
		pr_err("onyx-mtk-sensors: ltr559: %d\n", ret);
	ret = onyx_init_alsps();
	if (ret)
		pr_err("onyx-mtk-sensors: alsps: %d\n", ret);
	return 0;
}
module_init(onyx_mtk_sensors_init);

static void __exit onyx_mtk_sensors_exit(void)
{
	onyx_exit_alsps();
	onyx_exit_ltr559();
	onyx_exit_accel();
	onyx_exit_mc34xx();
	onyx_exit_sensor_list();
}
module_exit(onyx_mtk_sensors_exit);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("MediaTek sensors-1.0 accelerometer (mc34xx) and ambient light (ltr559) for onyx");
