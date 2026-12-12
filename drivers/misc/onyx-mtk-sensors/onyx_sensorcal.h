/* SPDX-License-Identifier: GPL-2.0 */
/*
 * IDME values that LK puts in the device tree (/idme/<name>/value), where the
 * 4.14 idme driver reads them: the accelerometer's factory offsets
 * (sensorcal: x, y, z as little-endian s16 in hex, e.g. "BA00D9FF5F00"), the
 * ambient light calibration (alscal: 4 bytes in hex, little-endian) and the
 * cover glass colour (tp_cg_color, hex). 6.18 has no idme driver, but LK
 * passes the same nodes (test 203).
 */
#ifndef ONYX_SENSORCAL_H
#define ONYX_SENSORCAL_H
#include <linux/kernel.h>
#include <linux/kstrtox.h>
#include <linux/of.h>
#include <linux/string.h>
#include <linux/types.h>

static inline const char *onyx_idme(const char *name)
{
	char path[32];
	struct device_node *np;
	const char *v = NULL;

	snprintf(path, sizeof(path), "/idme/%s", name);
	np = of_find_node_by_path(path);
	if (np) {
		v = of_get_property(np, "value", NULL);
		of_node_put(np);
	}
	return v;
}

static inline unsigned int idme_get_sensorcal(s16 *data, uint8_t size)
{
	const char *v = onyx_idme("sensorcal");
	u8 raw[2];
	int i;

	if (!v || strlen(v) < 4 * (size_t)size)
		return 1;
	for (i = 0; i < size; i++) {
		if (hex2bin(raw, v + 4 * i, 2))
			return 1;
		data[i] = (s16)(raw[0] | (raw[1] << 8));
	}
	return 0;
}

static inline unsigned int idme_get_alscal_value(void)
{
	const char *v = onyx_idme("alscal");
	u8 b[4];

	if (!v || strlen(v) < 8 || hex2bin(b, v, 4))
		return 0;
	return b[0] | (b[1] << 8) | (b[2] << 16) | ((unsigned int)b[3] << 24);
}

static inline unsigned int idme_get_tp_cg_color(void)
{
	const char *v = onyx_idme("tp_cg_color");
	char buf[8];
	unsigned int rs = 0;

	if (!v || !*v)
		return 0;
	strscpy(buf, v, sizeof(buf));
	if (kstrtouint(buf, 16, &rs))
		return 0;
	return rs;
}
#endif
