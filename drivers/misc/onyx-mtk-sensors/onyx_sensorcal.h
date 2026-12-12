/* SPDX-License-Identifier: GPL-2.0 */
/*
 * The 4.14 kernel reads the accelerometer's factory offsets from IDME
 * (/proc/idme/sensorcal: x, y, z as little-endian s16 in hex, e.g.
 * "BA00D9FF5F00"). 6.18 has no IDME driver: the same text can be given as
 * the module parameter "sensorcal"; without it the offsets are 0.
 */
#ifndef ONYX_SENSORCAL_H
#define ONYX_SENSORCAL_H
#include <linux/kernel.h>
#include <linux/moduleparam.h>
#include <linux/string.h>
#include <linux/types.h>

static char *onyx_sensorcal = "";
module_param_named(sensorcal, onyx_sensorcal, charp, 0444);

static inline unsigned int idme_get_sensorcal(s16 *data, uint8_t size)
{
	u8 raw[2];
	int i;

	if (strlen(onyx_sensorcal) < 4 * (size_t)size)
		return 1;
	for (i = 0; i < size; i++) {
		if (hex2bin(raw, onyx_sensorcal + 4 * i, 2))
			return 1;
		data[i] = (s16)(raw[0] | (raw[1] << 8));
	}
	return 0;
}
#endif
