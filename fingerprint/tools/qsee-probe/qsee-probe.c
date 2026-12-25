// SPDX-License-Identifier: GPL-2.0
/*
 * gts7xl test for the downstream 4.19 (TWRP) kernel: load TrustZone apps
 * through Qualcomm's own qseecom driver, to see whether TZ accepts securefp
 * (refused with -47 by our mainline legacy loader). Images come through
 * request_firmware: point firmware_class.path at the mounted apnhlos image/.
 */
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/string.h>
struct qseecom_handle;

int qseecom_start_app(struct qseecom_handle **handle, char *app_name, uint32_t size);
int qseecom_shutdown_app(struct qseecom_handle **handle);

static char *apps = "securefp";
module_param(apps, charp, 0444);
static uint sb = 4198400;
module_param(sb, uint, 0444);

static struct qseecom_handle *h[8];
static int n;

static int __init probe_init(void)
{
	char buf[128], *p = buf, *name;

	strlcpy(buf, apps, sizeof(buf));
	while ((name = strsep(&p, ",")) && n < 8) {
		int ret = qseecom_start_app(&h[n], name, sb);

		pr_info("qsee-probe: start %s (sb %u): %d\n", name, sb, ret);
		if (!ret)
			n++;
	}
	return 0;
}

static void __exit probe_exit(void)
{
	while (n--)
		pr_info("qsee-probe: shutdown: %d\n", qseecom_shutdown_app(&h[n]));
}

module_init(probe_init);
module_exit(probe_exit);
MODULE_LICENSE("GPL");
