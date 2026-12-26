// SPDX-License-Identifier: GPL-2.0-only
/* Read-only CMU TOP snapshots during the isolated SM-G935F INT sweep. */
#include <linux/clk.h>
#include <linux/clk-provider.h>
#include <linux/module.h>
#include <linux/of_address.h>
#include <dt-bindings/clock/samsung,exynos8890-cmu.h>

static void __iomem *top;
static struct clk *mux;

static int snapshot(struct notifier_block *nb, unsigned long action, void *data)
{
	u32 con = readl(top + 0x2a8);
	u32 stat = readl(top + 0x5a8);

	pr_info("hero_bus: ISP0 event=%lu con=%08x stat=%08x div=%08x BUS1=%08x/%08x BUS2=%08x/%08x\n",
		action, con, stat, readl(top + 0x408),
		readl(top + 0x120), readl(top + 0x224),
		readl(top + 0x140), readl(top + 0x228));
	return NOTIFY_OK;
}

static struct notifier_block trace_nb = { .notifier_call = snapshot };

static int __init trace_start(void)
{
	struct device_node *np __free(device_node) = NULL;
	struct resource res;
	struct of_phandle_args spec = {
		.args_count = 1,
		.args = { CLK_MOUT_TOP_ACLK_ISP0_ISP0_528 },
	};
	int ret;

	if (!of_property_read_bool(of_root, "samsung,hero2lte-full-bus-dvfs"))
		return -ENODEV;
	np = of_find_compatible_node(NULL, NULL, "samsung,exynos8890-cmu-top");
	if (!np || of_address_to_resource(np, 0, &res) ||
	    res.start != 0x10570000 || resource_size(&res) < 0x600)
		return -ENODEV;
	spec.np = np;
	mux = of_clk_get_from_provider(&spec);
	if (IS_ERR(mux))
		return PTR_ERR(mux);
	top = of_iomap(np, 0);
	if (!top) {
		clk_put(mux);
		return -ENOMEM;
	}
	ret = clk_notifier_register(mux, &trace_nb);
	if (ret) {
		iounmap(top);
		clk_put(mux);
		return ret;
	}
	snapshot(NULL, 0, NULL);
	return 0;
}
module_init(trace_start);

static void __exit trace_stop(void)
{
	clk_notifier_unregister(mux, &trace_nb);
	clk_put(mux);
	iounmap(top);
}
module_exit(trace_stop);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("SM-G935F read-only ISP0 mux transition trace");
