// SPDX-License-Identifier: BSD-3-Clause
/*
 * LD_PRELOAD for Samsung's fingerprint stack in the bionic chroot, which has no
 * property service: answer property_get() with the stock tablet's values.
 * ro.hardware.keystore = mdfpp makes the stack use Samsung's skeymast TA for
 * the auth token key, as stock does, instead of keymaster64.
 */
int strcmp(const char *, const char *);
unsigned long strlen(const char *);
void *memcpy(void *, const void *, unsigned long);

#define PROP_VALUE_MAX 92

static const char *const props[][2] = {
	{ "ro.hardware.keystore", "mdfpp" },
	{ "ro.build.type", "user" },
	{ "ro.hardware.chipname", "SM8250" },
	{ "ro.soc.model", "SM8250" },
	{ "ro.product.vendor.name", "gts7xlwifixx" },
	{ "ro.board.platform", "kona" },
	{ "ro.hardware", "qcom" },
	{ "ro.boot.hardware", "qcom" },
	{ "ro.vendor.build.security_patch", "2024-08-01" },
};

int property_get(const char *key, char *value, const char *def)
{
	const char *v = def;
	unsigned long n;

	for (unsigned i = 0; i < sizeof(props) / sizeof(props[0]); i++)
		if (!strcmp(key, props[i][0]))
			v = props[i][1];
	if (!v) {
		value[0] = 0;
		return 0;
	}
	n = strlen(v);
	if (n >= PROP_VALUE_MAX)
		n = PROP_VALUE_MAX - 1;
	memcpy(value, v, n);
	value[n] = 0;
	return (int)n;
}
