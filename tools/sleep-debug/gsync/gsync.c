// SPDX-License-Identifier: GPL-2.0
/* Debug: run the genpd sync_state for gcc and gpucc, which never get it. */
#include <linux/module.h>
#include <linux/of.h>
#include <linux/pm_domain.h>

static int __init gsync_init(void)
{
	static const char * const compat[] = { "qcom,gcc-sm8250", "qcom,sm8250-gpucc" };
	int i;

	for (i = 0; i < ARRAY_SIZE(compat); i++) {
		struct device_node *np = of_find_compatible_node(NULL, NULL, compat[i]);

		pr_info("gsync %s: %s\n", compat[i], np ? "synced" : "not found");
		of_genpd_sync_state(np);
		of_node_put(np);
	}
	return 0;
}

static void __exit gsync_exit(void) { }
module_init(gsync_init);
module_exit(gsync_exit);
MODULE_DESCRIPTION("genpd sync_state kick (debug)");
MODULE_LICENSE("GPL");
