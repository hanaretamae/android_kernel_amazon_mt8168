# SPDX-License-Identifier: GPL-2.0
ccflags-y += -I$(src)
ccflags-y += -DCONFIG_MTK_MC34XX -DCONFIG_CUSTOM_KERNEL_ACCELEROMETER
ccflags-y += -DCONFIG_MTK_LTR559 -DCONFIG_CUSTOM_KERNEL_ALSPS -DCONFIG_IDME
obj-$(CONFIG_ONYX_MTK_SENSORS) += onyx-mtk-sensors.o
onyx-mtk-sensors-y := main.o sensor_event.o sensor_attr.o sensor_list.o hwmsen_helper.o sensor_dts.o sensor_performance.o mc34xx.o accel.o accel_factory.o ltr559.o alsps.o alsps_factory.o
