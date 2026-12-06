// SPDX-License-Identifier: GPL-2.0
/* Debug: read back the apps DRV's RPMh votes and the sleep/wake TCS contents. */
#include <linux/module.h>
#include <linux/debugfs.h>
#include <linux/io.h>
#include <linux/of.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/seq_file.h>
#include <linux/cpu_pm.h>
#include <linux/suspend.h>
#include <linux/pm_domain.h>
#include <linux/pm_runtime.h>
#include <linux/device/bus.h>
#include <soc/qcom/rpmh.h>
#include <soc/qcom/tcs.h>
#include "rpmh-internal.h"
#include "res.h"

/* rpmh-rsc v2.7 layout (SM8250) */
#define TCS_OFF		672
#define CMD_OFF		20
#define CMD_ENABLE	0x1c
#define CMD_ADDR	0x34
#define CMD_DATA	0x38

static struct device *rdev;

static struct rsc_drv *drv;
static struct dentry *dir;

struct cache_req {
	u32 addr;
	u32 sleep_val;
	u32 wake_val;
	struct list_head list;
};

struct batch_cache_req {
	struct list_head list;
	int count;
	struct rpmh_request rpm_msgs[];
};

static const char *rname(u32 a)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(res); i++)
		if (res[i].a == a)
			return res[i].n;
	return "?";
}

static bool in_cache(u32 a)
{
	struct cache_req *p;
	struct batch_cache_req *b;
	int i, j;

	list_for_each_entry(p, &drv->client.cache, list)
		if (p->addr == a)
			return true;
	list_for_each_entry(b, &drv->client.batch_cache, list)
		for (i = 0; i < b->count; i++)
			for (j = 0; j < b->rpm_msgs[i].msg.num_cmds; j++)
				if (b->rpm_msgs[i].msg.cmds[j].addr == a)
					return true;
	return false;
}

static int votes_show(struct seq_file *s, void *unused)
{
	struct cache_req *p;
	struct batch_cache_req *b;
	unsigned long flags;
	int i, j;

	spin_lock_irqsave(&drv->client.cache_lock, flags);
	seq_puts(s, "== cache (addr name sleep wake)\n");
	list_for_each_entry(p, &drv->client.cache, list)
		seq_printf(s, "0x%05x %-26s s=0x%x w=0x%x\n", p->addr, rname(p->addr), p->sleep_val, p->wake_val);
	seq_puts(s, "== batch (state addr name data)\n");
	list_for_each_entry(b, &drv->client.batch_cache, list)
		for (i = 0; i < b->count; i++)
			for (j = 0; j < b->rpm_msgs[i].msg.num_cmds; j++)
				seq_printf(s, "%d 0x%05x %-26s 0x%x\n", b->rpm_msgs[i].msg.state,
					   b->rpm_msgs[i].msg.cmds[j].addr,
					   rname(b->rpm_msgs[i].msg.cmds[j].addr),
					   b->rpm_msgs[i].msg.cmds[j].data);
	seq_puts(s, "== cmd-db resources Linux never voted\n");
	for (i = 0; i < ARRAY_SIZE(res); i++)
		if (!in_cache(res[i].a))
			seq_printf(s, "0x%05x %s\n", res[i].a, res[i].n);
	spin_unlock_irqrestore(&drv->client.cache_lock, flags);
	return 0;
}
DEFINE_SHOW_ATTRIBUTE(votes);

static int tcs_show(struct seq_file *s, void *unused)
{
	static const char * const names[] = { "sleep", "wake", "active", "control" };
	int t, id, j;

	for (t = 0; t < TCS_TYPE_NR; t++) {
		struct tcs_group *g = &drv->tcs[t];

		seq_printf(s, "type %d off %u num %d ncpt %d\n", g->type, g->offset, g->num_tcs, g->ncpt);
		for (id = g->offset; id < g->offset + g->num_tcs; id++) {
			void __iomem *b = drv->tcs_base + TCS_OFF * id;
			u32 en = readl(b + CMD_ENABLE);

			seq_printf(s, " %s tcs%d enable 0x%x\n", g->type < 4 ? names[g->type] : "?", id, en);
			for (j = 0; j < g->ncpt; j++) {
				u32 a = readl(b + CMD_ADDR + CMD_OFF * j);
				u32 d = readl(b + CMD_DATA + CMD_OFF * j);
				if (a || d)
					seq_printf(s, "  [%2d]%c 0x%05x = 0x%x\n", j, en & BIT(j) ? '*' : ' ', a, d);
			}
		}
	}
	return 0;
}
DEFINE_SHOW_ATTRIBUTE(tcs);

static char snap[8192];
static int snap_len;

static bool in_suspend;
static const char * const devs[] = {
	"1d84000.ufshc", "998000.serial", "a6f8800.usb", "88c000.i2c", "980000.i2c",
	"ae00000.display-subsystem", "af00000.clock-controller", "ad00000.clock-controller",
	"ae01000.display-controller", "ae94000.dsi", "1c00000.pcie", "100000.clock-controller",
	"1d87000.phy", "aa00000.video-codec", "ac6a000.camss",
};
static struct device *devp[ARRAY_SIZE(devs)];

static int peek_snap(void)
{
	struct cache_req *p;
	struct batch_cache_req *b;
	int i, j;

	snap_len = 0;
	list_for_each_entry(p, &drv->client.cache, list)
		if (snap_len < sizeof(snap) - 80)
			snap_len += scnprintf(snap + snap_len, sizeof(snap) - snap_len,
					      "0x%05x %-26s s=0x%x w=0x%x\n", p->addr, rname(p->addr), p->sleep_val, p->wake_val);
	list_for_each_entry(b, &drv->client.batch_cache, list)
		for (i = 0; i < b->count; i++)
			for (j = 0; j < b->rpm_msgs[i].msg.num_cmds; j++)
				if (snap_len < sizeof(snap) - 80)
					snap_len += scnprintf(snap + snap_len, sizeof(snap) - snap_len,
						"batch st%d 0x%05x %-20s 0x%x\n", b->rpm_msgs[i].msg.state,
						b->rpm_msgs[i].msg.cmds[j].addr, rname(b->rpm_msgs[i].msg.cmds[j].addr),
						b->rpm_msgs[i].msg.cmds[j].data);
	for (i = 0; i < ARRAY_SIZE(devs); i++) {
		struct device *d = devp[i];
		struct generic_pm_domain_data *gd;

		if (!d || snap_len > sizeof(snap) - 120)
			continue;
		gd = (d->power.subsys_data && d->power.subsys_data->domain_data) ?
			container_of(d->power.subsys_data->domain_data, struct generic_pm_domain_data, base) : NULL;
		snap_len += scnprintf(snap + snap_len, sizeof(snap) - snap_len,
				      "dev %-28s rpm=%d usage=%d pstate=%u rpm_pstate=%u\n", devs[i],
				      d->power.runtime_status, atomic_read(&d->power.usage_count),
				      gd ? gd->performance_state : 0, gd ? gd->rpm_pstate : 0);
	}
	return 0;
}

static int peek_cpu_pm(struct notifier_block *nb, unsigned long action, void *v)
{
	if (action == CPU_PM_ENTER && READ_ONCE(in_suspend) &&
	    spin_trylock(&drv->client.cache_lock)) {
		peek_snap();
		spin_unlock(&drv->client.cache_lock);
	}
	return NOTIFY_OK;
}

static int peek_pm(struct notifier_block *nb, unsigned long action, void *v)
{
	if (action == PM_SUSPEND_PREPARE)
		WRITE_ONCE(in_suspend, true);
	else if (action == PM_POST_SUSPEND)
		WRITE_ONCE(in_suspend, false);
	return NOTIFY_OK;
}

static struct notifier_block peek_cpu_nb = { .notifier_call = peek_cpu_pm };
static struct notifier_block peek_pm_nb = { .notifier_call = peek_pm };

static int snap_show(struct seq_file *s, void *unused)
{
	seq_write(s, snap, snap_len);
	return 0;
}
DEFINE_SHOW_ATTRIBUTE(snap);

static int __init rpmhpeek_init(void)
{
	struct device_node *np = of_find_compatible_node(NULL, NULL, "qcom,sm8250-rpmh-clk");
	struct platform_device *pdev = np ? of_find_device_by_node(np) : NULL;

	of_node_put(np);
	if (!pdev)
		return -ENODEV;
	rdev = &pdev->dev;
	drv = dev_get_drvdata(rdev->parent);
	if (!drv)
		return -ENODEV;
	dir = debugfs_create_dir("rpmhpeek", NULL);
	debugfs_create_file("votes", 0400, dir, NULL, &votes_fops);
	debugfs_create_file("tcs", 0400, dir, NULL, &tcs_fops);
	{
		int i;

		for (i = 0; i < ARRAY_SIZE(devs); i++)
			devp[i] = bus_find_device_by_name(&platform_bus_type, NULL, devs[i]);
	}
	debugfs_create_file("snap", 0400, dir, NULL, &snap_fops);
	register_pm_notifier(&peek_pm_nb);
	cpu_pm_register_notifier(&peek_cpu_nb);
	return 0;
}

static void __exit rpmhpeek_exit(void)
{
	cpu_pm_unregister_notifier(&peek_cpu_nb);
	{
		int i;

		for (i = 0; i < ARRAY_SIZE(devs); i++)
			put_device(devp[i]);
	}
	unregister_pm_notifier(&peek_pm_nb);
	debugfs_remove_recursive(dir);
	put_device(rdev);
}
module_init(rpmhpeek_init);
module_exit(rpmhpeek_exit);
MODULE_DESCRIPTION("RPMh vote readback (debug)");
MODULE_LICENSE("GPL");
