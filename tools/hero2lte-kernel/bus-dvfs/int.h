/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Exynos8890 INT domain for SM-G935F.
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

#include <linux/delay.h>

/* sysfs frequency is effective BUS0/1 Hz, not Samsung's domain OPP ID. */
static void __iomem *top;
static struct device *bus_dev;
static struct devfreq *df;
static bool scale_voltage;
module_param(scale_voltage, bool, 0400);
MODULE_PARM_DESC(scale_voltage, "Apply rev9 ASV L10 after clock verification");

static DEFINE_MUTEX(bus_lock);
#include "members.h"

static struct clk *mfc_mux, *mfc_parent[2], *source[2][NCLK];
static bool dirty;


static int verify_div(int i, u8 val)
{
	u32 r;

	return readl_poll_timeout(top + members[i].div, r,
				  (r & (BIT(25) | 15)) == val, 1, 1000);
}

static int verify_mux(int i, int level)
{
	u32 r, mask = BIT(BIT(members[i].width)) - 1;
	u32 sel = src[level][i], reg = members[i].con;

	if (!clk_is_match(clk_get_parent(cmux[i]), source[level][i]) ||
	    !(readl(top + reg) & BIT(21)) ||
	    (((readl(top + reg) >> 12) & (BIT(members[i].width) - 1)) != sel))
		return -EIO;
	return readl_poll_timeout(top + reg + 0x300, r,
				  ((r >> 12) & mask) == BIT(sel), 1, 1000);
}

/* Samsung pwrcal-dfs.c TRANS_HIGH precedes TRANS_DIFF and TRANS_LOW.
 * Use live ratios as lv_from = -1, including on a partial rollback.
 */
static int dfs_trans_div(int level, bool high)
{
	int i, ret;

	for (i = 0; i < NCLK; i++) {
		unsigned int from = readl(top + members[i].div) & 15;
		unsigned int to = ratio[level][i];
		unsigned long rate;

		if (from == to || (from < to) != high)
			continue;
		rate = DIV_ROUND_UP(clk_get_rate(cmux[i]), to + 1);
		if (!rate || clk_round_rate(cdiv[i], rate) != rate)
			return -EINVAL;
		ret = clk_set_rate(cdiv[i], rate);
		if (ret || verify_div(i, to)) {
			pr_err("hero_bus: divider %s to %u failed\n", members[i].name, to);
			return ret ?: -ETIMEDOUT;
		}
	}
	return 0;
}

static int dfs_trans_mux(int level)
{
	int i, ret;

	for (i = 0; i < NCLK; i++) {
		if (clk_is_match(clk_get_parent(cmux[i]), source[level][i]))
			continue;
		ret = clk_set_parent(cmux[i], source[level][i]);
		if (ret || verify_mux(i, level)) {
			pr_err("hero_bus: mux %s failed\n", members[i].name);
			return ret ?: -ETIMEDOUT;
		}
	}
	return 0;
}

/* 4.4 _clk_pll141xx_mfc_disable switches TOP_MUX_MFC_PLL to OSC first.
 * Keep the shared PLL itself locked. The bootloader holds it outside CCF.
 */
static int mfc_select(int sel)
{
	int ret;
	u32 r;

	if (!(readl(top + 0x180) & BIT(29)))
		return -EIO;
	if (!clk_is_match(clk_get_parent(mfc_mux), mfc_parent[sel])) {
		ret = clk_set_parent(mfc_mux, mfc_parent[sel]);
		if (ret)
			return ret;
	}
	return readl_poll_timeout(top + 0x510, r, ((r >> 12) & 3) == BIT(sel), 1, 1000);
}

static int verify_clocks(int level)
{
	unsigned long hz = level ? INT_LOW : INT_BOOT;
	int i;

	for (i = 0; i < NCLK; i++) {
		unsigned long p = clk_get_rate(source[level][i]);

		if (!p || verify_mux(i, level) || verify_div(i, ratio[level][i]) ||
		    clk_get_rate(cdiv[i]) != DIV_ROUND_UP(p, ratio[level][i] + 1))
			return -EIO;
	}
	if (clk_get_rate(cdiv[0]) != hz || clk_get_rate(cdiv[1]) != hz ||
	    clk_get_rate(cdiv[12]) != 200000000 || clk_get_rate(cdiv[13]) != 200000000 ||
	    !clk_is_match(clk_get_parent(mfc_mux), mfc_parent[!level]) ||
	    ((readl(top + 0x510) >> 12) & 3) != BIT(!level))
		return -EIO;
	return 0;
}

static int transition(int level)
{
	int ret;

	ret = dfs_trans_div(level, true);
	if (!ret && level)
		ret = mfc_select(0);
	if (!ret)
		ret = dfs_trans_mux(level);
	if (!ret && !level)
		ret = mfc_select(1);
	if (!ret)
		ret = dfs_trans_div(level, false);
	return ret ?: verify_clocks(level);
}

/* s2mps16.c s2m_get_max_int_voltage: SRAM follows max(INT, DISP/CAM, Vthr). */
static int s2m_get_max_int_voltage(int uv)
{
	int cam = regulator_get_voltage(buck5);

	if (cam != 675000)
		return -ERANGE;
	return max3(uv, cam, (int)asv.thr) + asv.delta;
}

static int verify_uv(struct regulator *supply, unsigned int uv)
{
	unsigned int reg, mask, raw;
	bool sram = supply == ldo8;

	if (regulator_get_regmap(supply) != pmic ||
	    regulator_get_hardware_vsel_register(supply, &reg, &mask) ||
	    reg != (sram ? S2MPS16_REG_L8CTRL : S2MPS16_REG_B4CTRL2) ||
	    mask != (sram ? 0x3f : 0xff) ||
	    regmap_read_bypassed(pmic, reg, &raw) ||
	    300000 + (raw & mask) * (sram ? 25000 : 6250) != uv ||
	    regulator_get_voltage(supply) != uv)
		return -EIO;
	return 0;
}

static int set_uv(struct regulator *supply, int uv)
{
	int ret = regulator_set_voltage(supply, uv, uv);

	if (ret)
		return ret;
	usleep_range(50, 100);
	return verify_uv(supply, uv);
}

static int ready_uv(void)
{
	u32 dvs;

	if (asv.error || asv.version != 8 || asv.interconnect[0] != 825000 ||
	    asv.interconnect[10] != 700000 || asv.mif[0] != 925000 ||
	    s2m_get_max_int_voltage(825000) != 875000 ||
	    s2m_get_max_int_voltage(700000) != 850000 ||
	    regmap_read_bypassed(pmic, S2MPS16_REG_LDO8_DVS, &dvs) || dvs != 0xaa ||
	    verify_uv(buck4, 825000) || verify_uv(ldo8, 875000))
		return -ERANGE;
	return 0;
}

/* s2m_set_max_int_voltage: raise SRAM before BUCK4, lower it last.
 * Include Samsung's 25 mV cold margin in the trial, even while warm.
 */
static int set_int_voltage(bool down)
{
	int uv = down ? asv.interconnect[10] + 25000 : asv.interconnect[0];
	int sram = s2m_get_max_int_voltage(uv);
	int ret;

	if (sram != (down ? 850000 : 875000))
		return -ERANGE;
	if (down) {
		ret = set_uv(buck4, uv);
		return ret ?: set_uv(ldo8, sram);
	}
	ret = set_uv(ldo8, sram);
	return ret ?: set_uv(buck4, uv);
}

static int restore_int(void)
{
	int ret = 0;

	if (!dirty)
		return 0;
	if (scale_voltage)
		ret = set_int_voltage(false);
	if (!ret)
		ret = transition(0);
	if (ret)
		pr_err("hero_bus: failed to restore INT: %d\n", ret);
	else
		dirty = false;
	return ret;
}

static int int_get_freq(struct device *dev, unsigned long *freq)
{
	guard(mutex)(&bus_lock);
	*freq = clk_get_rate(cdiv[0]);
	return verify_clocks(*freq == INT_LOW);
}

static int int_target(struct device *dev, unsigned long *freq, u32 flags)
{
	struct dev_pm_opp *opp;
	int ret;

	guard(mutex)(&bus_lock);
	opp = devfreq_recommended_opp(dev, freq, flags);
	if (IS_ERR(opp))
		return PTR_ERR(opp);
	*freq = dev_pm_opp_get_freq(opp);
	dev_pm_opp_put(opp);
	if (*freq == INT_BOOT)
		return restore_int();
	if (*freq != INT_LOW)
		return -EINVAL;
	if (dirty)
		return verify_clocks(1);
	ret = ready_uv();
	if (ret || verify_clocks(0))
		return ret ?: -EIO;
	dirty = true;
	ret = transition(1);
	if (!ret && scale_voltage)
		ret = set_int_voltage(true);
	if (!ret)
		ret = verify_clocks(1);
	if (ret)
		restore_int();
	return ret;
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
	for (i = 0; i < 2; i++)
		if (!IS_ERR_OR_NULL(mfc_parent[i]))
			clk_put(mfc_parent[i]);
	if (!IS_ERR_OR_NULL(mfc_mux))
		clk_put(mfc_mux);
	for (i = 0; i < NCLK; i++) {
		int j;

		for (j = 0; j < 2; j++)
			if (!IS_ERR_OR_NULL(source[j][i]))
				clk_put(source[j][i]);
		if (!IS_ERR_OR_NULL(cmux[i]))
			clk_put(cmux[i]);
		if (!IS_ERR_OR_NULL(cdiv[i]))
			clk_put(cdiv[i]);
	}
	if (!IS_ERR_OR_NULL(ldo8))
		regulator_put(ldo8);
	if (!IS_ERR_OR_NULL(buck4))
		regulator_put(buck4);
	if (!IS_ERR_OR_NULL(buck5))
		regulator_put(buck5);
	if (top)
		iounmap(top);
}

static struct clk *parent_clk(struct clk *clk, unsigned int index)
{
	struct clk_hw *hw = clk_hw_get_parent_by_index(__clk_get_hw(clk), index);

	return hw ? clk_hw_get_clk(hw, NULL) : ERR_PTR(-ENODEV);
}

static int int_init(void)
{
	struct device_node *np __free(device_node) = NULL;
	struct resource res;
	unsigned long rate;
	int i, j, ret;

	np = of_find_compatible_node(NULL, NULL, "samsung,exynos8890-cmu-top");
	if (!np || of_address_to_resource(np, 0, &res) || res.start != 0x10570000 ||
	    resource_size(&res) < 0x700)
		return -ENODEV;
	top = of_iomap(np, 0);
	if (!top)
		return -ENOMEM;
	mfc_mux = top_clk(np, CLK_MOUT_TOP_MFC_PLL);
	if (IS_ERR(mfc_mux))
		return PTR_ERR(mfc_mux);
	for (i = 0; i < 2; i++) {
		mfc_parent[i] = parent_clk(mfc_mux, i);
		if (IS_ERR(mfc_parent[i]))
			return PTR_ERR(mfc_parent[i]);
	}
	bus_dev = root_device_register("hero-int");
	if (IS_ERR(bus_dev))
		return PTR_ERR(bus_dev);
	for (i = 0; i < NCLK; i++) {
		cmux[i] = top_clk(np, members[i].mid);
		cdiv[i] = top_clk(np, members[i].did);
		if (IS_ERR(cmux[i]) || IS_ERR(cdiv[i]))
			return -ENODEV;
		for (j = 0; j < 2; j++) {
			source[j][i] = parent_clk(cmux[i], src[j][i]);
			if (IS_ERR(source[j][i]))
				return PTR_ERR(source[j][i]);
		}
	}
	buck4 = regulator_get_optional(bus_dev, "vdd_buck4");
	buck5 = regulator_get_optional(bus_dev, "vdd_buck5");
	ldo8 = regulator_get_optional(bus_dev, "vdd_ldo8");
	if (IS_ERR(buck4) || IS_ERR(buck5) || IS_ERR(ldo8))
		return -ENXIO;
	pmic = regulator_get_regmap(buck4);
	if (IS_ERR_OR_NULL(pmic))
		return -ENODEV;
	ret = int_get_freq(NULL, &rate);
	if (ret || rate != INT_BOOT)
		return ret ?: -EBUSY;
	ret = ready_uv();
	pr_info("hero_bus: all INT clocks matched, voltage check %d\n", ret);
	if (ret)
		return ret;
	ret = dev_pm_opp_add(bus_dev, INT_BOOT, 825000);
	if (!ret)
		ret = dev_pm_opp_add(bus_dev, INT_LOW, scale_voltage ? 725000 : 825000);
	if (ret)
		return ret;
	df = devfreq_add_device(bus_dev, &profile, DEVFREQ_GOV_USERSPACE, NULL);
	return PTR_ERR_OR_ZERO(df);
}
