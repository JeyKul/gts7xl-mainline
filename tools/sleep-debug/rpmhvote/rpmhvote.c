// SPDX-License-Identifier: GPL-2.0
/* Debug: cache sleep/wake RPMh votes, "addr:sleep:wake,..." (hex). Sent at the next flush. */
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <soc/qcom/rpmh.h>
#include <soc/qcom/tcs.h>

static char *votes = "";
module_param(votes, charp, 0444);

static int __init rpmhvote_init(void)
{
	struct device_node *np = of_find_compatible_node(NULL, NULL, "qcom,sm8250-rpmh-clk");
	struct platform_device *pdev = np ? of_find_device_by_node(np) : NULL;
	char *buf, *p, *v;
	u32 a, s, w;

	of_node_put(np);
	if (!pdev)
		return -ENODEV;
	buf = kstrdup(votes, GFP_KERNEL);
	p = buf;
	while (p && (v = strsep(&p, ","))) {
		struct tcs_cmd c = { 0 };
		int r1, r2;

		if (sscanf(v, "%x:%x:%x", &a, &s, &w) != 3)
			continue;
		c.addr = a;
		c.data = w;
		r1 = rpmh_write(&pdev->dev, RPMH_WAKE_ONLY_STATE, &c, 1);
		c.data = s;
		r2 = rpmh_write(&pdev->dev, RPMH_SLEEP_STATE, &c, 1);
		pr_info("rpmhvote 0x%05x sleep 0x%x wake 0x%x: %d %d\n", a, s, w, r1, r2);
	}
	kfree(buf);
	put_device(&pdev->dev);
	return 0;
}

static void __exit rpmhvote_exit(void) { }
module_init(rpmhvote_init);
module_exit(rpmhvote_exit);
MODULE_DESCRIPTION("RPMh sleep/wake vote injection (debug)");
MODULE_LICENSE("GPL");
