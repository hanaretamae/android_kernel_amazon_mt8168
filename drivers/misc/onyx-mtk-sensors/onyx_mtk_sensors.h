/* SPDX-License-Identifier: GPL-2.0 */
#ifndef ONYX_MTK_SENSORS_H
#define ONYX_MTK_SENSORS_H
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
#endif
