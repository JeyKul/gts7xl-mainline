// SPDX-License-Identifier: GPL-2.0
/* Debug: send AOP QMP messages, ';'-separated, through the ADSP node's qcom,qmp. */
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/soc/qcom/qcom_aoss.h>

static char *msg = "";
module_param(msg, charp, 0444);

static int __init qmpsend_init(void)
{
	struct device_node *np;
	struct platform_device *pdev;
	struct qmp *qmp;
	char *buf, *p, *m;

	np = of_find_compatible_node(NULL, NULL, "qcom,sm8250-adsp-pas");
	pdev = np ? of_find_device_by_node(np) : NULL;
	of_node_put(np);
	if (!pdev)
		return -ENODEV;
	qmp = qmp_get(&pdev->dev);
	if (IS_ERR(qmp)) {
		put_device(&pdev->dev);
		return PTR_ERR(qmp);
	}
	buf = kstrdup(msg, GFP_KERNEL);
	p = buf;
	while (p && (m = strsep(&p, ";")))
		if (*m)
			pr_info("qmpsend \"%s\": %d\n", m, qmp_send(qmp, "%s", m));
	kfree(buf);
	qmp_put(qmp);
	put_device(&pdev->dev);
	return 0;
}

static void __exit qmpsend_exit(void) { }
module_init(qmpsend_init);
module_exit(qmpsend_exit);
MODULE_LICENSE("GPL");
