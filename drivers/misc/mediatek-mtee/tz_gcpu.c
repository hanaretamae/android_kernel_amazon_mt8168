// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2019 MediaTek Inc.
 *
 * From the vendor kernel's drivers/misc/mediatek/gcpu/mt8xxx/gcpu.c: tell the
 * GCPU TA that the kernel side is up. The TEE waits for this before it uses
 * the GCPU crypto engine, which keymaster needs to decrypt its key blobs
 * (test 163: "GCPU_CreateInstance ... Wait kernel driver init time out",
 * then "OcbDecryptKey failed, ret = -33"). The vendor driver's suspend and
 * resume callbacks belong to a platform device it never registers, so they
 * never run there; they are left out.
 */

#include <linux/printk.h>
#include <linux/string.h>
#include "trustzone/kree/system.h"
#include "tz_cross/ta_gcpu.h"
#include "tz_gcpu.h"

int tz_gcpu_kernel_init_done(void)
{
	KREE_SESSION_HANDLE session;
	union MTEEC_PARAM param[4];
	int ret, close_ret;

	ret = KREE_CreateSession(TZ_TA_GCPU_UUID, &session);
	if (ret != TZ_RESULT_SUCCESS) {
		pr_warn("mtee-gcpu: KREE_CreateSession error, ret = %x\n", ret);
		return ret;
	}
	memset(param, 0, sizeof(param));
	ret = KREE_TeeServiceCall(session, TZCMD_GCPU_KERNEL_INIT_DONE, 0, param);
	if (ret != TZ_RESULT_SUCCESS)
		pr_warn("mtee-gcpu: KERNEL_INIT_DONE error, ret = %x\n", ret);
	close_ret = KREE_CloseSession(session);
	if (close_ret != TZ_RESULT_SUCCESS)
		pr_warn("mtee-gcpu: KREE_CloseSession error, ret = %x\n", close_ret);
	if (ret == TZ_RESULT_SUCCESS)
		pr_info("mtee-gcpu: kernel init done\n");
	return ret != TZ_RESULT_SUCCESS ? ret : close_ret;
}
