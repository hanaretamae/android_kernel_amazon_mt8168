/* SPDX-License-Identifier: GPL-2.0 */
/*
 * onyx: the MediaTek configuration the connectivity drivers were built with
 * on 4.14 (the LineageOS 20 kernel's .config). These options do not exist in
 * 6.18; the drivers test them with #ifdef/#if defined. Kernel options that
 * also exist in 6.18 (CONFIG_IPV6, ...) are left to 6.18's autoconf.h.
 */
#ifndef ONYX_CONN_CONFIG_H
#define ONYX_CONN_CONFIG_H
#define CONFIG_MACH_MT8168 1
#define CONFIG_MTK_PLATFORM "mt8168"
#define CONFIG_MTK_COMBO 1
#define CONFIG_MTK_COMBO_CHIP "CONSYS_8168"
#define CONFIG_MTK_COMBO_CHIP_CONSYS_8168 1
#define CONFIG_MTK_COMBO_BT 1
#define CONFIG_MTK_COMBO_WIFI 1
#define CONFIG_MTK_BTIF 1
#define CONFIG_MTK_EMI 1
#define CONFIG_MTK_BASE_POWER 1
#define CONFIG_MTK_PMIC_COMMON 1
#define CONFIG_MTK_PMIC_NEW_ARCH 1
#define CONFIG_MTK_PMIC_CHIP_MT6357 1
#define CONFIG_MTK_RTC 1
/* Removed from mainline in 5.x; the drivers use it for wake locks. */
#define CONFIG_ANDROID 1
#endif
