// SPDX-License-Identifier: GPL-2.0
/*
 * gts7xl test: boot the secure processor (SPSS) like stock PIL does
 * (qcom,pil-tz-generic, PAS 14, qcom,signal-aop), to see whether a SPSS
 * left in its boot ROM is what keeps CX/AOSS from collapsing in suspend.
 */
#include <linux/delay.h>
#include <linux/firmware.h>
#include <linux/firmware/qcom/qcom_scm.h>
#include <linux/firmware/qcom/qcom_pas.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/pm_domain.h>
#include <linux/pm_runtime.h>
#include <linux/soc/qcom/mdt_loader.h>
#include <linux/soc/qcom/qcom_aoss.h>

static char *fw = "spss2p";
module_param(fw, charp, 0444);
static uint pas = 14;
module_param(pas, uint, 0444);
static ulong base = 0x8be00000, size = 0x100000;
module_param(base, ulong, 0444);
module_param(size, ulong, 0444);
static char *msg;
module_param(msg, charp, 0444);
static bool shutdown;
module_param(shutdown, bool, 0444);

static struct platform_device *pdev;
static struct device *cx_root, *mx_root, *cx_pd, *mx_pd;

/*
 * Stock holds CX and MX at TURBO while SPSS boots (proxy votes). Borrow the
 * rpmhpd domains through bus-less devices pointing at nodes that use them.
 */
static struct device *vote(struct device **root, const char *rname, const char *compat, int idx)
{
	struct device_node *np = of_find_compatible_node(NULL, NULL, compat);
	struct device *pd;

	if (!np)
		return NULL;
	*root = root_device_register(rname);
	if (IS_ERR(*root)) {
		*root = NULL;
		of_node_put(np);
		return NULL;
	}
	(*root)->of_node = np;
	pd = dev_pm_domain_attach_by_id(*root, idx);
	if (IS_ERR_OR_NULL(pd)) {
		pr_info("spss-boot: %s attach %ld\n", rname, PTR_ERR(pd));
		return NULL;
	}
	pr_info("spss-boot: %s turbo %d get %d\n", rname,
		dev_pm_genpd_set_performance_state(pd, 384), pm_runtime_resume_and_get(pd));
	return pd;
}

static void unvote(struct device **root, struct device *pd)
{
	if (pd) {
		dev_pm_genpd_set_performance_state(pd, 0);
		pm_runtime_put(pd);
		dev_pm_domain_detach(pd, true);
	}
	if (*root) {
		of_node_put((*root)->of_node);
		(*root)->of_node = NULL;
		root_device_unregister(*root);
	}
}

static int aop_send(const char *m)
{
	struct device_node *np = of_find_compatible_node(NULL, NULL, "qcom,sm8250-aoss-qmp");
	struct platform_device *aoss = np ? of_find_device_by_node(np) : NULL;
	struct qmp *qmp = aoss ? platform_get_drvdata(aoss) : NULL;
	int ret = qmp ? qmp_send(qmp, "%s", m) : -ENODEV;

	of_node_put(np);
	if (aoss)
		put_device(&aoss->dev);
	pr_info("spss-boot: qmp \"%s\": %d\n", m, ret);
	return ret;
}

static int __init spss_boot_init(void)
{
	const struct firmware *f;
	char path[64];
	void *va;
	int ret;

	if (msg)
		return aop_send(msg) < 0 ? -EIO : 0;
	if (shutdown) {
		/* UEFI starts SPSS on kona: ask TZ to stop it */
		int r = qcom_pas_shutdown(pas);

		pr_info("spss-boot: pas %u shutdown %d\n", pas, r);
		if (!r)
			aop_send("{class: image, res: load_state, name: spss, val: off}");
		return 0;
	}
	if (!qcom_scm_is_available())
		return -EPROBE_DEFER;
	pdev = platform_device_register_simple("gts7xl-spss-boot", -1, NULL, 0);
	if (IS_ERR(pdev))
		return PTR_ERR(pdev);
	cx_pd = vote(&cx_root, "spss-cx", "qcom,sm8250-cdsp-pas", 0);
	mx_pd = vote(&mx_root, "spss-mx", "qcom,sm8250-venus", 2);
	pr_info("spss-boot: pas %u supported %d\n", pas, qcom_pas_supported(pas));
	snprintf(path, sizeof(path), "qcom/sm8250/gts7xl/%s.mdt", fw);
	ret = request_firmware(&f, path, &pdev->dev);
	if (ret)
		goto out;
	va = memremap(base, size, MEMREMAP_WC);
	if (!va) {
		release_firmware(f);
		ret = -ENOMEM;
		goto out;
	}
	aop_send("{class: image, res: load_state, name: spss, val: on}");
	/* Metadata in a TZ memory (SHM bridge) buffer, as the IPA loader needed */
	{
		struct qcom_pas_context *ctx = devm_qcom_pas_context_alloc(&pdev->dev, pas, base, size);

		if (IS_ERR(ctx)) {
			ret = PTR_ERR(ctx);
		} else {
			ctx->use_tzmem = true;
			ret = qcom_mdt_pas_load(ctx, f, path, NULL);
		}
	}
	memunmap(va);
	release_firmware(f);
	if (!ret)
		ret = qcom_pas_auth_and_reset(pas);
	pr_info("spss-boot: %s pas %u at 0x%lx: %d\n", fw, pas, base, ret);
	msleep(2000);
out:
	unvote(&mx_root, mx_pd);
	unvote(&cx_root, cx_pd);
	platform_device_unregister(pdev);
	return ret ? ret : 0;
}

static void __exit spss_boot_exit(void)
{
}

module_init(spss_boot_init);
module_exit(spss_boot_exit);
MODULE_DESCRIPTION("gts7xl test: boot SPSS through TrustZone");
MODULE_LICENSE("GPL");
MODULE_IMPORT_NS("QCOM_PAS");
