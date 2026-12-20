/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Exynos8890 active INT pair for SM-G935F.
 * Adapted from Samsung 57af758d pwrcal-dfs.c (dfs_trans_mux),
 * pwrcal-cmu.c and exynos8890_bus_int.c.
 * Copyright (c) 2015 Samsung Electronics Co., Ltd.
 */
#include <linux/clk.h>
#include <linux/devfreq.h>
#include <linux/iopoll.h>
#include <linux/pm_opp.h>
#include <dt-bindings/clock/samsung,exynos8890-cmu.h>

#define INT_LOW		400000000UL
#define INT_BOOT	528000000UL

/* Only live BUS0/1 members. No change to FSYS, media, dividers or voltage. */
static const struct {
	unsigned int mux, div, con, stat, div_con;
} bus[] = {
	{ CLK_MOUT_TOP_ACLK_BUS0_528, CLK_DOUT_TOP_ACLK_BUS0_528, 0x258, 0x558, 0x3b8 },
	{ CLK_MOUT_TOP_ACLK_BUS1_528, CLK_DOUT_TOP_ACLK_BUS1_528, 0x264, 0x564, 0x3c4 },
};

static const unsigned long parent_rate[] = { INT_BOOT, INT_LOW };
static struct clk *parents[2], *mux[2], *divs[2];
static void __iomem *top;
static struct device *bus_dev;
static struct devfreq *df;

static int check_int(struct ect_view dvfs)
{
	struct ect_view v;
	const char *s;
	int i;
	u32 n, levels, rate, enabled, value;

	if (lookup(dvfs, false, "dvfs_int", &v) || !take(&v, 16) ||
	    !word(&v, &n) || !word(&v, &levels) || n != 59 || levels != 17)
		return -EINVAL;

	for (i = 0; i < n; i++) {
		if (!name(&v, &s) ||
		    (!i && strcmp(s, "TOP_MUX_ACLK_BUS0_528")) ||
		    (i == 1 && strcmp(s, "TOP_MUX_ACLK_BUS1_528")) ||
		    (i == 28 && strcmp(s, "TOP_DIV_ACLK_BUS0_528")) ||
		    (i == 29 && strcmp(s, "TOP_DIV_ACLK_BUS1_528")))
			return -EINVAL;
	}
	for (i = 0; i < levels; i++)
		if (!word(&v, &rate) || !word(&v, &enabled) ||
		    (!i && rate != 690000) ||
		    (i == 11 && (rate != int_min_table[0] || !enabled)))
			return -EINVAL;

	/* ECT L0 and L11 use /1. Only the parent changes on either bus. */
	for (i = 0; i < levels * n; i++) {
		if (!word(&v, &value))
			return -EINVAL;
		if (i / n != 0 && i / n != 11)
			continue;
		if ((i % n <= 1 && value != (i / n == 11)) ||
		    ((i % n == 28 || i % n == 29) && value))
			return -EINVAL;
	}
	return 0;
}

static int bus_verified(unsigned int i, unsigned int src)
{
	u32 val;

	if (readl_poll_timeout(top + bus[i].stat, val,
			       ((val >> 12) & 0xf) == BIT(src), 1, 1000))
		return -ETIMEDOUT;
	if ((readl(top + bus[i].con) & (BIT(21) | GENMASK(13, 12))) !=
	    (BIT(21) | (src << 12)) ||
	    (readl(top + bus[i].div_con) & (BIT(25) | 15)) ||
	    !clk_is_match(clk_get_parent(mux[i]), parents[src]) ||
	    clk_get_rate(divs[i]) != parent_rate[src])
		return -EIO;
	return 0;
}

/* Samsung TRANS_DIFF, with the existing CCF holding the clock gates. */
static int dfs_trans_mux(unsigned int i, unsigned int to)
{
	int ret;

	if (!clk_is_match(clk_get_parent(mux[i]), parents[to])) {
		ret = clk_set_parent(mux[i], parents[to]);
		if (ret)
			return ret;
	}
	return bus_verified(i, to);
}

static int restore_int(void)
{
	int i, ret = 0;

	for (i = ARRAY_SIZE(bus) - 1; i >= 0; i--)
		if (dfs_trans_mux(i, 0))
			ret = -EIO;
	if (ret)
		pr_err("hero_bus: failed to restore INT clock pair\n");
	return ret;
}

static int int_get_freq(struct device *dev, unsigned long *freq)
{
	unsigned long rate = clk_get_rate(divs[0]);
	int i, ret;

	if (rate != INT_LOW && rate != INT_BOOT)
		return -EIO;
	for (i = 0; i < ARRAY_SIZE(bus); i++) {
		ret = bus_verified(i, rate == INT_LOW);
		if (ret)
			return ret;
	}
	*freq = rate;
	return 0;
}

static int int_target(struct device *dev, unsigned long *freq, u32 flags)
{
	struct dev_pm_opp *opp;
	unsigned long old;
	int i, ret;

	opp = devfreq_recommended_opp(dev, freq, flags);
	if (IS_ERR(opp))
		return PTR_ERR(opp);
	*freq = dev_pm_opp_get_freq(opp);
	dev_pm_opp_put(opp);
	if (*freq != INT_LOW && *freq != INT_BOOT)
		return -EINVAL;
	ret = int_get_freq(dev, &old);
	if (ret || old == *freq)
		return ret;
	for (i = 0; i < ARRAY_SIZE(bus); i++) {
		if (clk_get_rate(parents[i]) != parent_rate[i])
			return -ERANGE;
	}
	for (i = 0; i < ARRAY_SIZE(bus); i++) {
		ret = dfs_trans_mux(i, *freq == INT_LOW);
		if (ret) {
			restore_int();
			return ret;
		}
	}
	return 0;
}

static struct devfreq_dev_profile profile = {
	.initial_freq = INT_BOOT,
	.target = int_target,
	.get_cur_freq = int_get_freq,
};

static struct clk *top_clk(struct device_node *np, unsigned int id)
{
	struct of_phandle_args args = { .np = np, .args_count = 1, .args = { id } };

	return of_clk_get_from_provider(&args);
}

static void int_cleanup(void)
{
	int i;

	if (!IS_ERR_OR_NULL(df)) {
		devfreq_remove_device(df);
		restore_int();
	}
	if (!IS_ERR_OR_NULL(bus_dev)) {
		dev_pm_opp_remove_all_dynamic(bus_dev);
		root_device_unregister(bus_dev);
	}
	for (i = 0; i < ARRAY_SIZE(bus); i++) {
		if (!IS_ERR(divs[i]))
			clk_put(divs[i]);
		if (!IS_ERR(mux[i]))
			clk_put(mux[i]);
		if (!IS_ERR(parents[i]))
			clk_put(parents[i]);
	}
	if (top)
		iounmap(top);
}

static int int_init(void)
{
	struct device_node *np __free(device_node) = NULL;
	struct resource res;
	unsigned long rate;
	int i, ret;

	np = of_find_compatible_node(NULL, NULL, "samsung,exynos8890-cmu-top");
	if (!np || of_address_to_resource(np, 0, &res) || res.start != 0x10570000 ||
	    resource_size(&res) < 0x568)
		return -ENODEV;
	top = of_iomap(np, 0);
	if (!top)
		return -ENOMEM;
	parents[0] = top_clk(np, CLK_MOUT_TOP_SCLK_BUS0_PLL);
	parents[1] = top_clk(np, CLK_MOUT_TOP_SCLK_BUS1_PLL);
	for (i = 0; i < ARRAY_SIZE(bus); i++) {
		mux[i] = top_clk(np, bus[i].mux);
		divs[i] = top_clk(np, bus[i].div);
		if (IS_ERR(parents[i]) || IS_ERR(mux[i]) || IS_ERR(divs[i]))
			return -ENODEV;
		pr_info("hero_bus: bus%d mux=%08x stat=%08x div=%08x\n",
			i, readl(top + bus[i].con), readl(top + bus[i].stat),
			readl(top + bus[i].div_con));
	}
	ret = int_get_freq(NULL, &rate);
	if (ret || rate != INT_BOOT)
		return ret ?: -EBUSY;
	bus_dev = root_device_register("hero-int");
	if (IS_ERR(bus_dev))
		return PTR_ERR(bus_dev);
	for (i = 0; i < ARRAY_SIZE(parent_rate); i++) {
		ret = dev_pm_opp_add(bus_dev, parent_rate[i], 0);
		if (ret)
			return ret;
	}
	df = devfreq_add_device(bus_dev, &profile, DEVFREQ_GOV_USERSPACE, NULL);
	return PTR_ERR_OR_ZERO(df);
}
