/* SPDX-License-Identifier: GPL-2.0-only */
/* Physical SFR map from Samsung 57af758d S5E8890-sfrbase.h. */
#include <linux/reboot.h>
#include <linux/bitfield.h>
#include <linux/irqflags.h>

static struct mif_window {
	u32 id, phys, size;
	void __iomem *base;
} mif_windows[] = {
	{ CMU_TOP_BASE, 0x10570000, SZ_8K },
	{ CMU_CCORE_BASE, 0x105b0000, SZ_8K },
	{ CMU_MIF0_BASE, 0x10850000, SZ_16K },
	{ CMU_MIF1_BASE, 0x10950000, SZ_16K },
	{ CMU_MIF2_BASE, 0x10a50000, SZ_16K },
	{ CMU_MIF3_BASE, 0x10b50000, SZ_16K },
	{ DMC_MISC_CCORE_BASE, 0x10520000, SZ_64K },
	{ SMC0_BASE, 0x10800000, SZ_4K },
	{ SMC1_BASE, 0x10900000, SZ_4K },
	{ SMC2_BASE, 0x10a00000, SZ_4K },
	{ SMC3_BASE, 0x10b00000, SZ_4K },
	{ LPDDR4_PHY0_BASE, 0x10820000, SZ_4K },
	{ LPDDR4_PHY1_BASE, 0x10920000, SZ_4K },
	{ LPDDR4_PHY2_BASE, 0x10a20000, SZ_4K },
	{ LPDDR4_PHY3_BASE, 0x10b20000, SZ_4K },
	{ DMC_MISC0_BASE, 0x10890000, SZ_4K },
	{ DMC_MISC1_BASE, 0x10990000, SZ_4K },
	{ DMC_MISC2_BASE, 0x10a90000, SZ_4K },
	{ DMC_MISC3_BASE, 0x10b90000, SZ_4K },
};

/* Index and provider order are checked against the ECT names before use. */
#define CH(n, id) { n, CLK_##id }
#define T(id) CH(4, id)
static const struct { u8 provider; u16 id; } mif_clock_ids[] = {
	CH(0, MOUT_MIF0_PCLK_MIF), CH(1, MOUT_MIF1_PCLK_MIF),
	CH(2, MOUT_MIF2_PCLK_MIF), CH(3, MOUT_MIF3_PCLK_MIF),
	CH(0, MOUT_MIF0_SCLK_HPM_MIF), CH(1, MOUT_MIF1_SCLK_HPM_MIF),
	CH(2, MOUT_MIF2_SCLK_HPM_MIF), CH(3, MOUT_MIF3_SCLK_HPM_MIF),
	T(MOUT_TOP_ACLK_CCORE_528), T(MOUT_TOP_ACLK_CCORE_264),
	T(MOUT_TOP_ACLK_CCORE_132), T(MOUT_TOP_PCLK_CCORE_66),
	T(MOUT_TOP_ACLK_CCORE_G3D_800),
	CH(0, DOUT_MIF0_PCLK_MIF), CH(1, DOUT_MIF1_PCLK_MIF),
	CH(2, DOUT_MIF2_PCLK_MIF), CH(3, DOUT_MIF3_PCLK_MIF),
	CH(0, DOUT_MIF0_SCLK_HPM_MIF), CH(1, DOUT_MIF1_SCLK_HPM_MIF),
	CH(2, DOUT_MIF2_SCLK_HPM_MIF), CH(3, DOUT_MIF3_SCLK_HPM_MIF),
	T(DOUT_TOP_ACLK_CCORE_528), T(DOUT_TOP_ACLK_CCORE_264),
	T(DOUT_TOP_ACLK_CCORE_132), T(DOUT_TOP_PCLK_CCORE_66),
	T(DOUT_TOP_ACLK_CCORE_G3D_800),
	CH(0, MOUT_MIF0_PCLK_SMC), CH(1, MOUT_MIF1_PCLK_SMC),
	CH(2, MOUT_MIF2_PCLK_SMC), CH(3, MOUT_MIF3_PCLK_SMC),
	CH(0, DOUT_MIF0_PCLK_SMC), CH(1, DOUT_MIF1_PCLK_SMC),
	CH(2, DOUT_MIF2_PCLK_SMC), CH(3, DOUT_MIF3_PCLK_SMC),
};
#undef CH
#undef T
static struct clk *live_clk[ARRAY_SIZE(mif_clock_ids)], *live_pll[4];
static struct clk *live_gate, *live_mux, *live_bus3;
static struct regulator *live_buck;
static struct regmap *live_pmic;
static unsigned int live_level;
static bool gate_acquired, trial_armed, trial_complete, trial_failed;
static bool auto_active, auto_full;
#define MIF_PLL_LAST	6	/* 845 MHz, last row with a dedicated MIF PLL */
/* The expanded path requires both a matching DT and an explicit request.
 * Do not silently promote an installed seven-row service to BUS3.
 */
static bool mif_bus3_trial, mif_cold;
module_param(mif_bus3_trial, bool, 0400);
MODULE_PARM_DESC(mif_bus3_trial, "Include ECT BUS3 rows at 676, 546 and 421 MHz");

static bool mif_samsung318_timing;
module_param(mif_samsung318_timing, bool, 0400);
MODULE_PARM_DESC(mif_samsung318_timing, "Compare the Samsung 3.18 timing lookup on RAM-only BUS3 trials");

static bool mif_vendor_rails, mif_vendor_rails_active;
module_param(mif_vendor_rails, bool, 0400);
MODULE_PARM_DESC(mif_vendor_rails, "Compare Samsung BUCK1 and LDO9 modes on RAM-only BUS3 trials");

static bool mif_pll_trial;
module_param(mif_pll_trial, bool, 0400);
MODULE_PARM_DESC(mif_pll_trial, "Samsung Vth command qualification for adjacent PLL transitions");
static bool mif_ubuntu_trial;
module_param(mif_ubuntu_trial, bool, 0400);
MODULE_PARM_DESC(mif_ubuntu_trial, "Explicit native Ubuntu UFS qualification, never enable at boot");
static bool mif_ubuntu_enable;
module_param(mif_ubuntu_enable, bool, 0400);
MODULE_PARM_DESC(mif_ubuntu_enable, "Enable the hardware-qualified Ubuntu PLL range on the final device tree");

static unsigned int manual_steps;
static struct drampara_config_t auto_training;
/* Retain the same CCF handles and exclusive rate claim across BUS3 rows. */
static bool bus3_held;
static unsigned int live_switches;
static int live_trial_error;
static typeof(&hero2lte_int_mif_floor) set_int_floor;
static unsigned int live_int_floor;

static void __iomem *mif_register(u32 id)
{
	int i;

	if (!IS_ALIGNED(id, sizeof(u32)))
		return NULL;
	for (i = 0; i < ARRAY_SIZE(mif_windows); i++) {
		struct mif_window *w = &mif_windows[i];

		if (w->base && id >= w->id && id - w->id < w->size)
			return w->base + (id - w->id);
	}
	return NULL;
}

static bool mif_parked_on_bus0(void);
static int mif_verify_source(unsigned int row);

static void mif_live_trigger_pscdc(u32 ctrl)
{
	void __iomem *reg = mif_register((unsigned long)PSCDC_CTRL0);
	unsigned long flags;
	u32 val;

	/*
	 * Samsung cal_dfs_set_rate[_switch]() holds dfs->lock with IRQs
	 * disabled across the request and busy wait. Keep that property
	 * while PSCDC owns the clocks. CCF operations stay outside it.
	 */
	local_irq_save(flags);
	writel(ctrl, reg);
	trial.error = readl_poll_timeout_atomic(reg, val,
					       !(val & GENMASK(31, 30)), 0, 1000);
	local_irq_restore(flags);
	if (!trial.error) {
		trial.completed++;
		if (trial.completed == 1 &&
		    (!matrix[live_level][0] || !matrix[trial.target][0]) &&
		    !mif_parked_on_bus0())
			trial.error = -EIO;
		if (trial.completed == 2)
			trial.error = mif_verify_source(trial.target);
		if (trial.error) {
			pr_err("hero_mif: PSCDC phase %d source mismatch\n", trial.completed);
			return;
		}
		mif_trace("hero_mif: PSCDC phase %d complete\n", trial.completed);
	} else {
		pr_err("hero_mif: PSCDC phase %d timeout ctrl=%08x\n", trial.completed + 1, val);
	}
}

static int live_mux_set(struct clk *clk, u32 val)
{
	struct clk *parent = parent_clk(clk, val);
	int ret;

	if (IS_ERR(parent))
		return PTR_ERR(parent);
	ret = clk_set_parent(clk, parent);
	if (!ret && !clk_is_match(clk_get_parent(clk), parent))
		ret = -EIO;
	clk_put(parent);
	return ret;
}

/*
 * Samsung S5E8890-pll.c _clk_pll1419x_set_pms and _enable.
 * MIF_CLK_CTRL0 is the common PMS/enable register. MIF[0-3]_PLL_CON0
 * mirrors the per-channel state. Program their lock counters separately.
 */
#define HERO_MIF_PLL_CTRL	((void *)(CMU_TOP_BASE + 0x1080))
#define HERO_MIF_PLL_MUX	0x1088 /* Samsung MIF_CLK_CTRL2 */
#define HERO_MIF_PLL_STAT	0x0600
#define HERO_MIF_BUS_SEL	0x0388 /* TOP SCLK_BUS_PLL_MIF */
#define HERO_TOP_BUS1_PLL	0x0120
#define HERO_TOP_BUS1_MUX	0x0204
#define HERO_TOP_BUS1_STAT	0x0504
#define HERO_TOP_BUS1_SCLK_MUX	0x0224
#define HERO_TOP_BUS1_SCLK_STAT	0x0524
#define HERO_TOP_CCORE_MUX	0x0240
#define HERO_TOP_CCORE_DIV	0x03a0
#define HERO_TOP_CCORE_STAT	0x0540
#define HERO_TOP_CCORE_GATE	0x0800
#define HERO_TOP_PSCDC_MUX	0x0378
#define HERO_TOP_PSCDC_DIV	0x04d8
#define HERO_TOP_PSCDC_STAT	0x0678
#define HERO_TOP_PSCDC_GATE	0x0984
#define HERO_PSCDC_RATE		400000000UL
#define HERO_TOP_MUX_GATE	BIT(21)
#define HERO_MIF_BUS_USER_SEL	0x0204 /* Same offset on all four CMUs */
#define HERO_MIF_BUS_USER_STAT	0x0604
#define HERO_MIF_ACLK_SEL	0x0208
#define HERO_MIF_ACLK_STAT	0x0608
#define HERO_MIF_MUX_SHIFT	12
#define HERO_MIF_PLL_ENABLE	BIT(31)
#define HERO_MIF_PLL_LOCKED	BIT(29)
#define HERO_MIF_PLL_PMS		(GENMASK(25, 16) | GENMASK(13, 8) | GENMASK(2, 0))

static void __iomem *mif_pll_reg(unsigned int channel, u32 offset)
{
	return mif_register(CMU_MIF0_BASE + channel * SZ_64K + offset);
}

static unsigned long mif_source_hz(unsigned int level)
{
	return (matrix[level][0] ?: matrix[level][MIF_N - 1]) * 1000UL;
}

/* As in S5E8890-cmu.c, each binary mux has a one-hot status field. */
static bool mif_channel_mux(unsigned int ch, u32 offset, bool sel)
{
	u32 con = readl(mif_pll_reg(ch, offset));
	u32 stat = readl(mif_pll_reg(ch, offset + 0x400));

	return FIELD_GET(BIT(12), con) == sel &&
	       FIELD_GET(GENMASK(13, 12), stat) == BIT(sel);
}

/*
 * S5E8890-cmu.c _pwrcal_private_mux_set_src() verifies all four
 * BUS_PLL_USER status fields after writing the common TOP selector.
 */
static int mif_set_bus_user(u32 sel)
{
	unsigned int ch;
	u32 stat;
	int ret;

	if (sel > 1)
		return -EINVAL;
	ret = live_mux_set(live_mux, sel);
	if (ret)
		return ret;
	for (ch = 0; ch < ARRAY_SIZE(live_pll); ch++) {
		ret = readl_poll_timeout_atomic(mif_pll_reg(ch, HERO_MIF_BUS_USER_STAT),
					       stat,
					       FIELD_GET(GENMASK(13, 12), stat) == BIT(sel),
					       1, 1000);
		if (ret) {
			pr_err("hero_mif: BUS_PLL_USER channel=%u sel=%u stat=%08x: %d\n",
			       ch, sel, stat, ret);
			return ret;
		}
	}
	return 0;
}

/* Only the 528 MHz switch clock is independent of both MIF_PLL and
 * BUS3_PLL. Check PSCDC physically parked all four channels on BUS0
 * before touching either PLL on a BUS3 transition.
 */
static bool mif_parked_on_bus0(void)
{
	void __iomem *top = mif_register(CMU_TOP_BASE);
	unsigned int ch;

	if (trial.completed != 1 || !gate_acquired ||
	    FIELD_GET(GENMASK(14, 12), readl(top + HERO_MIF_BUS_SEL)) ||
	    FIELD_GET(GENMASK(19, 12), readl(top + 0x688)) != BIT(0) ||
	    !(readl(top + 0x998) & BIT(0)))
		return false;
	for (ch = 0; ch < ARRAY_SIZE(live_pll); ch++)
		if (!mif_channel_mux(ch, HERO_MIF_ACLK_SEL, true) ||
		    !mif_channel_mux(ch, HERO_MIF_BUS_USER_SEL, true))
			return false;
	return true;
}

static bool mif_full_bus_config(void)
{
	return of_property_read_bool(of_root, "samsung,hero2lte-full-bus-dvfs");
}

static bool mif_pscdc_clock_ok(void __iomem *top)
{
	u32 con = readl(top + HERO_TOP_PSCDC_MUX);
	u32 stat = readl(top + HERO_TOP_PSCDC_STAT);
	u32 div = readl(top + HERO_TOP_PSCDC_DIV);

	/* BUS1 PLL is 800 MHz, with SCLK_BUS1 selecting the /2 input. */
	if ((readl(top + HERO_TOP_BUS1_PLL) &
	     (HERO_MIF_PLL_ENABLE | HERO_MIF_PLL_LOCKED | HERO_MIF_PLL_PMS)) !=
	    (HERO_MIF_PLL_ENABLE | HERO_MIF_PLL_LOCKED | (400U << 16) | (13U << 8)) ||
	    (readl(top + HERO_TOP_BUS1_MUX) & (HERO_TOP_MUX_GATE | BIT(12))) !=
	    (HERO_TOP_MUX_GATE | BIT(12)) ||
	    FIELD_GET(GENMASK(13, 12), readl(top + HERO_TOP_BUS1_STAT)) != BIT(1) ||
	    FIELD_GET(BIT(12), readl(top + HERO_TOP_BUS1_SCLK_MUX)) != 1 ||
	    FIELD_GET(GENMASK(13, 12), readl(top + HERO_TOP_BUS1_SCLK_STAT)) != BIT(1))
		return false;

	return (con & HERO_TOP_MUX_GATE) &&
	       FIELD_GET(GENMASK(13, 12), con) == 1 &&
	       FIELD_GET(GENMASK(15, 12), stat) == BIT(1) &&
	       !(div & (BIT(25) | GENMASK(3, 0))) &&
	       (readl(top + HERO_TOP_PSCDC_GATE) & BIT(0));
}

/*
 * Samsung disable_cppll_sharing_bus012_enable() restores the PSCDC
 * controller to TOP_MUX_SCLK_BUS1_PLL, divider 1, for AP operation.
 * Keep the controller independent of the BUS3 PLL it will retune.
 */
static int mif_prepare_pscdc_clock(void)
{
	struct device_node *np __free(device_node) = NULL;
	void __iomem *top = mif_register(CMU_TOP_BASE);
	struct clk *mux, *div, *parent;
	int ret;

	if (!mif_full_bus_config())
		return 0;
	if (mif_pscdc_clock_ok(top))
		return 0;

	np = of_find_compatible_node(NULL, NULL, "samsung,exynos8890-cmu-top");
	if (!np)
		return -ENODEV;
	mux = top_clk(np, CLK_MOUT_TOP_ACLK_PSCDC_400);
	if (IS_ERR(mux))
		return PTR_ERR(mux);
	div = top_clk(np, CLK_DOUT_TOP_ACLK_PSCDC_400);
	if (IS_ERR(div)) {
		ret = PTR_ERR(div);
		goto put_mux;
	}

	parent = parent_clk(mux, 1);
	if (IS_ERR(parent)) {
		ret = PTR_ERR(parent);
		goto put_div;
	}

	if (clk_get_rate(parent) != HERO_PSCDC_RATE) {
		ret = -EIO;
		goto put_parent;
	}
	ret = clk_set_parent(mux, parent);
	if (!ret)
		ret = clk_set_rate(div, HERO_PSCDC_RATE);
	if (!ret && !mif_pscdc_clock_ok(top))
		ret = -EIO;

put_parent:
	clk_put(parent);
put_div:
	clk_put(div);
put_mux:
	clk_put(mux);
	return ret;
}

static void mif_trace_phy(unsigned int ch)
{
	/* Samsung's PHY0 virtual register ID is separate from PHY1-3. */
	static const u32 phy_base[] = {
		LPDDR4_PHY0_BASE, LPDDR4_PHY1_BASE,
		LPDDR4_PHY2_BASE, LPDDR4_PHY3_BASE,
	};
	void *phy = (void *)(unsigned long)phy_base[ch];
	void *smc = (void *)(unsigned long)(SMC0_BASE + ch * SZ_64K);
	void *misc = (void *)(unsigned long)(DMC_MISC0_BASE + ch * SZ_64K);

	mif_trace("hero_mif_phy: ch=%u misc=%08x/%08x/%08x train=%08x cal=%08x offset=%08x\n",
		  ch, pwrcal_readl(misc + 0x14), pwrcal_readl(misc + 0x3c),
		  pwrcal_readl(misc + 0x54), pwrcal_readl(smc + 0x1d0),
		  pwrcal_readl(phy + 0x08),
		  pwrcal_readl(phy + 0x40));
	mif_trace("hero_mif_phy: ch=%u dvfs=%08x bank0=%08x/%08x/%08x/%08x/%08x bank1=%08x/%08x/%08x/%08x/%08x\n",
		  ch, pwrcal_readl(phy + 0xb8), pwrcal_readl(phy + 0xbc),
		  pwrcal_readl(phy + 0xc4), pwrcal_readl(phy + 0xcc),
		  pwrcal_readl(phy + 0xd4), pwrcal_readl(phy + 0xdc),
		  pwrcal_readl(phy + 0xc0), pwrcal_readl(phy + 0xc8),
		  pwrcal_readl(phy + 0xd0), pwrcal_readl(phy + 0xd8),
		  pwrcal_readl(phy + 0xe0));
}

static int mif_live_bus3_preflight(void)
{
	void __iomem *top = mif_register(CMU_TOP_BASE);
	u32 parent = readl(top + 0x20c);
	u32 mux = readl(top + HERO_MIF_BUS_SEL);
	u32 ccore = readl(top + HERO_TOP_CCORE_MUX);
	bool ready = (!mif_full_bus_config() || mif_pscdc_clock_ok(top)) &&
		     mif_parked_on_bus0() && (parent & HERO_TOP_MUX_GATE) &&
		     (mux & HERO_TOP_MUX_GATE) && (ccore & HERO_TOP_MUX_GATE) &&
		     (readl(top + HERO_TOP_CCORE_GATE) & BIT(0));
	unsigned int ch;

	/*
	 * Samsung's CCORE mux parent 1 is TOP_MUX_BUS1_PLL. PSCDC writes
	 * the selector directly and cannot bring up an unprepared PLL.
	 */
	if (rate_table_aclk_ccore_800[trial.target].mux == 1) {
		u32 pll = readl(top + HERO_TOP_BUS1_PLL);
		u32 sel = readl(top + HERO_TOP_BUS1_MUX);
		u32 stat = readl(top + HERO_TOP_BUS1_STAT);

		mif_trace("hero_mif: CCORE BUS1 pll=%08x sel=%08x stat=%08x\n",
			  pll, sel, stat);
		ready &= (pll & (HERO_MIF_PLL_ENABLE | HERO_MIF_PLL_LOCKED)) ==
			 (HERO_MIF_PLL_ENABLE | HERO_MIF_PLL_LOCKED) &&
			 (sel & (HERO_TOP_MUX_GATE | BIT(12))) ==
			 (HERO_TOP_MUX_GATE | BIT(12)) &&
			 FIELD_GET(GENMASK(13, 12), stat) == BIT(1);
	}

	mif_trace("hero_mif: BUS3 pre-trigger parent=%08x mux=%08x ccore=%08x/%08x fifo=%08x/%08x ctrl1=%08x pscdc_mux=%08x\n",
		  parent, mux, ccore, readl(top + HERO_TOP_CCORE_DIV),
		  pwrcal_readl(PSCDC_SCI_FIFO_CLK_CON0),
		  pwrcal_readl(PSCDC_SCI_FIFO_CLK_CON1),
		  pwrcal_readl(PSCDC_CTRL1), readl(top + HERO_TOP_PSCDC_MUX));
	for (ch = 0; ch < 4; ch++) {
		u32 bank, timing, mask;
		int ret = mif_timing(ch, trial.target, &bank, &timing, &mask);

		if (ret)
			return ret;
		mif_trace("hero_mif: BUS3 channel=%u DREX bank=%u timing=%08x match=%03x\n",
			  ch, bank, timing, mask);
		mif_trace_phy(ch);
		if (trial.error)
			return trial.error;
		ready &= !bank && mask == GENMASK(9, 0);
	}

	/* Same fields as samsung44-pscdc-snapshot.patch, before CTRL0. */
	mif_trace("hero_mif: BUS3 snapshot ctl=%08x sci=%08x bus3=%08x memmux=%08x/%08x ccore=%08x pscdc=%08x mifpll=%08x/%08x/%08x/%08x\n",
		  pwrcal_readl(PSCDC_CTRL0), pwrcal_readl(PSCDC_CTRL1),
		  readl(top + 0x0160), mux, readl(top + 0x0688),
		  readl(top + HERO_TOP_CCORE_STAT), readl(top + HERO_TOP_PSCDC_MUX),
		  readl(mif_pll_reg(0, 0x100)), readl(mif_pll_reg(1, 0x100)),
		  readl(mif_pll_reg(2, 0x100)), readl(mif_pll_reg(3, 0x100)));
	if (!ready)
		pr_err("hero_mif: BUS3 phase 2 blocked by clock or DREX readback\n");
	return ready ? 0 : -EIO;
}

/*
 * Samsung pwrcal_pll_disable()/pwrcal_pll_set_rate() switch
 * TOP_MUX_MIF_PLL through the common selector and wait for all
 * four channel mirrors via _pwrcal_private_mux_set_src().
 */
static int mif_set_shared_pll_mux(bool pll)
{
	void __iomem *top = mif_register(CMU_TOP_BASE);
	u32 val = readl(top + HERO_MIF_PLL_MUX);
	unsigned int ch;
	int ret;

	writel((val & ~BIT(12)) | FIELD_PREP(BIT(12), pll),
	       top + HERO_MIF_PLL_MUX);
	for (ch = 0; ch < ARRAY_SIZE(live_pll); ch++) {
		ret = readl_poll_timeout_atomic(mif_pll_reg(ch, HERO_MIF_PLL_STAT),
					       val,
					       FIELD_GET(GENMASK(13, 12), val) == BIT(pll),
					       1, 1000);
		if (ret) {
			pr_err("hero_mif: MIF PLL mux channel=%u target=%u status=%08x\n",
			       ch, pll, val);
			return ret;
		}
	}
	mif_trace("hero_mif: MIF PLL mux select=%u on all channels\n", pll);
	return 0;
}

static int mif_disable_shared_pll(void)
{
	void __iomem *shared = mif_register((unsigned long)HERO_MIF_PLL_CTRL);
	u32 val;
	unsigned int ch;
	int ret;

	if (trial.completed != 1)
		return -EPROTO;
	/* PLL-backed transitions disable it in mif_broadcast_rate(). */
	if (matrix[trial.target][0])
		return 0;
	if (!mif_parked_on_bus0())
		return -EIO;
	ret = mif_set_shared_pll_mux(false);
	if (ret)
		return ret;
	val = readl(shared);
	if (val & HERO_MIF_PLL_ENABLE)
		writel(val & ~HERO_MIF_PLL_ENABLE, shared);
	for (ch = 0; ch < ARRAY_SIZE(live_pll); ch++) {
		ret = readl_poll_timeout_atomic(mif_pll_reg(ch, 0x100), val,
						!(val & HERO_MIF_PLL_ENABLE), 1, 1000);
		if (ret)
			return ret;
	}
	return 0;
}

static int mif_set_bus3(u32 khz)
{
	void __iomem *top = mif_register(CMU_TOP_BASE);
	unsigned long hz = khz * 1000UL;
	u32 val, lock, p;
	int ret;

	if (trial.completed != 1 || khz != matrix[trial.target][MIF_N - 1])
		return -EPROTO;
	if (clk_get_rate(live_bus3) != hz) {
		u32 ccore = FIELD_GET(GENMASK(14, 12), readl(top + HERO_TOP_CCORE_MUX));
		u32 stat = FIELD_GET(GENMASK(19, 12), readl(top + HERO_TOP_CCORE_STAT));

		if (!bus3_held || !mif_parked_on_bus0() ||
		    (mif_full_bus_config() && !mif_pscdc_clock_ok(top)))
			return -EIO;
		/* CCORE parents 3 and 4 both depend on BUS3 in S5E8890-cmu.c. */
		if (ccore == 3 || ccore == 4 || stat != BIT(ccore)) {
			pr_err("hero_mif: cannot retune BUS3 with CCORE sel=%u stat=%02x\n",
			       ccore, stat);
			return -EIO;
		}
		/* The Exynos8890 CCF driver carries the 4.4 PMS table. */
		ret = clk_set_rate(live_bus3, hz);
		if (ret)
			return ret;
		ret = readl_poll_timeout_atomic(top + 0x160, val,
						val & HERO_MIF_PLL_LOCKED, 1, 1000);
		if (ret)
			return ret;
		/* Match the donor's PMS write and lock counter before PSCDC
		 * can take DRAM off its temporary BUS0 source.
		 */
		lock = readl(top + 0x60);
		p = FIELD_GET(GENMASK(13, 8), val);
		mif_trace("hero_mif: BUS3 %u kHz con0=%08x lock=%u expected=%u\n",
			 khz, val, lock, p * 150);
		/* _clk_pll141xx_set_pms writes bit 5 but does not require
		 * it to read back. Verify the actual PMS, enable, lock and
		 * mux instead, including the return to the 1872 MHz source.
		 */
		if (!p || lock != p * 150 || !hero2lte_bus3_source_ok(top, hz))
			return -EIO;
	}
	if (!matrix[trial.target][0] && !hero2lte_bus3_pll_ok(top, hz))
		return -EIO;
	return clk_get_rate(live_bus3) == hz ? 0 : -EIO;
}

static int mif_broadcast_rate(u32 khz)
{
	void __iomem *shared = mif_register((unsigned long)HERO_MIF_PLL_CTRL);
	u32 val, mdiv, pdiv = 3, sdiv = 0, pms;
	int ch, ret;

	if (trial.completed != 1)
		return -EPROTO;
	if (!matrix[live_level][0] && !mif_parked_on_bus0())
		return -EIO;
	switch (khz) {
	case 3588000:
		mdiv = 207;
		break;
	case 3432000:
		mdiv = 198;
		break;
	case 3078400:
		mdiv = 296;
		pdiv = 5;
		break;
	case 2704000:
		mdiv = 156;
		break;
	case 2288000:
		mdiv = 132;
		break;
	case 2028000:
		mdiv = 117;
		break;
	case 1690000:
		mdiv = 195;
		sdiv = 1;
		break;
	default:
		return -EINVAL;
	}
	pms = (mdiv << 16) | (pdiv << 8) | sdiv;
	val = readl(shared);
	mif_trace("hero_mif: shared PLL before=%08x target_pms=%08x\n", val, pms);

	writel(val & ~HERO_MIF_PLL_ENABLE, shared);
	for (ch = 0; ch < ARRAY_SIZE(live_pll); ch++)
		writel(pdiv * 150, mif_pll_reg(ch, 0));
	val = (val & ~(HERO_MIF_PLL_PMS | HERO_MIF_PLL_ENABLE)) | pms;
	writel(val, shared);
	writel(val | HERO_MIF_PLL_ENABLE, shared);
	for (ch = 0; ch < ARRAY_SIZE(live_pll); ch++) {
		ret = readl_poll_timeout_atomic(mif_pll_reg(ch, 0x100), val,
						(val & HERO_MIF_PLL_LOCKED) &&
						(val & HERO_MIF_PLL_PMS) == pms, 1, 1000);
		if (ret) {
			pr_err("hero_mif: PLL %d con0=%08x result=%d\n", ch, val, ret);
			return ret;
		}
		mif_trace("hero_mif: PLL %d con0=%08x result=%d\n", ch, val, ret);
		/* GET_RATE_NOCACHE recalculates the CCF tree from the mirror. */
		if (clk_get_rate(live_pll[ch]) != khz * 1000UL)
			return -EIO;
	}
	if (!matrix[live_level][0])
		return mif_set_shared_pll_mux(true);
	return 0;
}

/*
 * Samsung pwrcal_mux_set_src() waits for the one-hot status after
 * each CCORE parent change. A CCF parent match only checks the cache.
 */
static int mif_set_ect_mux(unsigned int i, u32 val)
{
	static const struct {
		u16 id, con;
		u8 width;
	} top_muxes[] = {
		{ CLK_MOUT_TOP_ACLK_CCORE_528, 0x024c, 8 },
		{ CLK_MOUT_TOP_ACLK_CCORE_264, 0x0244, 4 },
		{ CLK_MOUT_TOP_ACLK_CCORE_132, 0x0250, 4 },
		{ CLK_MOUT_TOP_PCLK_CCORE_66, 0x0254, 4 },
		{ CLK_MOUT_TOP_ACLK_CCORE_G3D_800, 0x0248, 8 },
	};
	void __iomem *top = mif_register(CMU_TOP_BASE);
	unsigned int j;
	u32 stat, mask;
	int ret;

	ret = live_mux_set(live_clk[i], val);
	if (ret || mif_clock_ids[i].provider != 4)
		return ret;
	for (j = 0; j < ARRAY_SIZE(top_muxes); j++)
		if (mif_clock_ids[i].id == top_muxes[j].id)
			break;
	if (j == ARRAY_SIZE(top_muxes) || val >= top_muxes[j].width)
		return -EINVAL;

	mask = BIT(top_muxes[j].width) - 1;
	ret = readl_poll_timeout_atomic(top + top_muxes[j].con + 0x300, stat,
				       ((stat >> 12) & mask) == BIT(val), 0, 1000);
	if (ret)
		pr_err("hero_mif: %s parent=%u stat=%08x: %d\n",
		       mif_names[i + 1], val, stat, ret);
	return ret;
}

/* Samsung pwrcal_div_set_ratio() waits for bit 25 to clear. */
static int mif_wait_ect_div(unsigned int i, u32 val)
{
	void __iomem *reg;
	u32 raw, mask;
	unsigned int id = mif_clock_ids[i].id;
	unsigned int ch = mif_clock_ids[i].provider;
	int ret;

	if (ch < 4) {
		switch (id) {
		case CLK_DOUT_MIF0_PCLK_MIF:
			reg = mif_pll_reg(ch, 0x400);
			mask = 7;
			break;
		case CLK_DOUT_MIF0_PCLK_SMC:
			reg = mif_pll_reg(ch, 0x404);
			mask = 7;
			break;
		case CLK_DOUT_MIF0_SCLK_HPM_MIF:
			reg = mif_pll_reg(ch, 0x408);
			mask = 3;
			break;
		default:
			return -EINVAL;
		}
	} else {
		static const struct { u16 id, offset; } top_divs[] = {
			{ CLK_DOUT_TOP_ACLK_CCORE_528, 0x03ac },
			{ CLK_DOUT_TOP_ACLK_CCORE_264, 0x03a4 },
			{ CLK_DOUT_TOP_ACLK_CCORE_132, 0x03b0 },
			{ CLK_DOUT_TOP_PCLK_CCORE_66, 0x03b4 },
			{ CLK_DOUT_TOP_ACLK_CCORE_G3D_800, 0x03a8 },
		};
		unsigned int j;

		for (j = 0; j < ARRAY_SIZE(top_divs); j++)
			if (id == top_divs[j].id)
				break;
		if (j == ARRAY_SIZE(top_divs))
			return -EINVAL;
		reg = mif_register(CMU_TOP_BASE + top_divs[j].offset);
		mask = 15;
	}
	if (!reg || val > mask)
		return -EINVAL;
	ret = readl_poll_timeout_atomic(reg, raw, (raw & (mask | BIT(25))) == val,
				       0, 1000);
	if (ret)
		pr_err("hero_mif: %s divider=%u readback=%08x: %d\n",
		       mif_names[i + 1], val + 1, raw, ret);
	return ret;
}

static int mif_live_clock(struct pwrcal_clk *c, u32 val)
{
	struct clk *clk;
	unsigned long hz;
	int i, ret;

	if (c == &sw_gate) {
		if (val && !gate_acquired) {
			ret = clk_prepare_enable(live_gate);
			if (!ret)
				gate_acquired = true;
			return ret;
		}
		if (!val && gate_acquired) {
			clk_disable_unprepare(live_gate);
			gate_acquired = false;
		}
		return 0;
	}
	if (c == &sw_mux)
		return mif_set_bus_user(val);
	if (c == CLK(MIF_PLL))
		return val ? mif_broadcast_rate(val) : mif_disable_shared_pll();
	if (c == &cells[MIF_N])
		return mif_set_bus3(val);
	i = c - cells - 2;
	if (i < 0 || i >= ARRAY_SIZE(live_clk))
		return -EINVAL;
	clk = live_clk[i];
	if (is_mux(c))
		return mif_set_ect_mux(i, val);
	if (!is_div(c))
		return -EINVAL;
	hz = DIV_ROUND_UP(clk_get_rate(clk_get_parent(clk)), val + 1);
	if (!hz || clk_round_rate(clk, hz) != hz)
		return -ERANGE;
	ret = clk_set_rate(clk, hz);
	return ret ?: mif_wait_ect_div(i, val);
}

static void release_live_resources(void)
{
	int i;

	if (bus3_held || auto_active)
		return;
	for (i = 0; i < ARRAY_SIZE(mif_windows); i++)
		if (mif_windows[i].base) {
			iounmap(mif_windows[i].base);
			mif_windows[i].base = NULL;
		}
	for (i = 0; i < ARRAY_SIZE(live_clk); i++) {
		if (!IS_ERR_OR_NULL(live_clk[i]))
			clk_put(live_clk[i]);
		live_clk[i] = NULL;
	}
	for (i = 0; i < ARRAY_SIZE(live_pll); i++) {
		if (!IS_ERR_OR_NULL(live_pll[i]))
			clk_put(live_pll[i]);
		live_pll[i] = NULL;
	}
	if (!IS_ERR_OR_NULL(live_gate))
		clk_put(live_gate);
	if (!IS_ERR_OR_NULL(live_mux))
		clk_put(live_mux);
	if (!IS_ERR_OR_NULL(live_bus3))
		clk_put(live_bus3);
	live_gate = live_mux = live_bus3 = NULL;
}

static int acquire_live_resources(void)
{
	struct device_node *np[5] = {};
	int i, ret = -ENODEV;

	BUILD_BUG_ON(ARRAY_SIZE(mif_clock_ids) != MIF_N - 2);
	if (bus3_held || auto_active)
		return 0;
	for (i = 0; i < 4; i++) {
		char compatible[32];

		snprintf(compatible, sizeof(compatible), "samsung,exynos8890-cmu-mif%d", i);
		np[i] = of_find_compatible_node(NULL, NULL, compatible);
		if (!np[i])
			goto out;
		live_pll[i] = top_clk(np[i], CLK_FOUT_MIF0_PLL);
		if (IS_ERR(live_pll[i]) ||
		    clk_round_rate(live_pll[i], HERO2LTE_MIF_TRIAL_PLL) != HERO2LTE_MIF_TRIAL_PLL)
			goto out;
	}
	np[4] = of_find_compatible_node(NULL, NULL, "samsung,exynos8890-cmu-top");
	if (!np[4])
		goto out;
	for (i = 0; i < ARRAY_SIZE(live_clk); i++) {
		live_clk[i] = top_clk(np[mif_clock_ids[i].provider], mif_clock_ids[i].id);
		if (IS_ERR(live_clk[i]))
			goto out;
	}
	live_gate = top_clk(np[4], CLK_GOUT_TOP_SCLK_BUS_PLL_MIF);
	live_mux = top_clk(np[4], CLK_MOUT_TOP_BUS_PLL_MIF);
	live_bus3 = top_clk(np[4], CLK_FOUT_BUS3_PLL);
	if (IS_ERR(live_gate) || IS_ERR(live_mux) || IS_ERR(live_bus3))
		goto out;
	for (i = 0; i < ARRAY_SIZE(mif_windows); i++) {
		struct mif_window *w = &mif_windows[i];

		w->base = ioremap(w->phys, w->size);
		if (!w->base) {
			ret = -ENOMEM;
			goto out;
		}
	}
	ret = 0;
out:
	for (i = 0; i < ARRAY_SIZE(np); i++)
		of_node_put(np[i]);
	if (ret)
		release_live_resources();
	return ret;
}

static int mif_validate_source(unsigned int row)
{
	unsigned long hz;

	if (row >= MIF_OPPS)
		return -EINVAL;
	if (mif_bus3_trial && (!asv.mif[row] || asv.mif[row] < 600000 ||
			       asv.mif[row] > 925000 || asv.mif[row] % 6250 ||
			       (row && asv.mif[row] > asv.mif[row - 1])))
		return -ERANGE;
	hz = mif_source_hz(row);
	if (DIV_ROUND_CLOSEST(hz, 2000000UL) != mif_levels[row] / 1000)
		return -EINVAL;
	if (!matrix[row][0])
		return hero2lte_mif_uses_bus3(hz) ? 0 : -ERANGE;
	return hero2lte_mif_has_pll(hz) && matrix[row][MIF_N - 1] == 1872000 ? 0 : -ERANGE;
}

static int mif_verify_source(unsigned int row)
{
	void __iomem *top = mif_register(CMU_TOP_BASE);
	bool bus = !matrix[row][0];
	unsigned int ch;

	if ((bus && !gate_acquired) ||
	    clk_get_rate(live_bus3) != matrix[row][MIF_N - 1] * 1000UL ||
	    (bus && !hero2lte_mif_bus3_ok(top, mif_source_hz(row))))
		return -EIO;

	for (ch = 0; ch < ARRAY_SIZE(live_pll); ch++) {
		u32 con = readl(mif_pll_reg(ch, 0x100));

		if (!mif_channel_mux(ch, HERO_MIF_ACLK_SEL, bus) ||
		    !mif_channel_mux(ch, bus ? HERO_MIF_BUS_USER_SEL : 0x200, true))
			return -EIO;
		if (bus) {
			if (con & HERO_MIF_PLL_ENABLE)
				return -EIO;
		} else if (!(con & HERO_MIF_PLL_ENABLE) || !(con & HERO_MIF_PLL_LOCKED) ||
			   clk_get_rate(live_pll[ch]) != mif_source_hz(row)) {
			return -EIO;
		}
	}
	return 0;
}

/* PSCDC changes the parent outside CCF. Compare the actual divider
 * fields, even when the framework still has the former parent rate.
 * All four CMU_MIF instances use the same local clock IDs and offsets.
 */
static bool mif_channel_clock_ok(unsigned int ch, unsigned int id, u32 val)
{
	u32 offset, mask;

	switch (id) {
	case CLK_MOUT_MIF0_PCLK_MIF:
	case CLK_MOUT_MIF0_SCLK_HPM_MIF:
	case CLK_MOUT_MIF0_PCLK_SMC:
		offset = 0x210 + 4 * (id - CLK_MOUT_MIF0_PCLK_MIF);
		return FIELD_GET(GENMASK(13, 12), readl(mif_pll_reg(ch, offset))) == val;
	case CLK_DOUT_MIF0_PCLK_MIF:
		offset = 0x400;
		mask = 7;
		break;
	case CLK_DOUT_MIF0_SCLK_HPM_MIF:
		offset = 0x408;
		mask = 3;
		break;
	case CLK_DOUT_MIF0_PCLK_SMC:
		offset = 0x404;
		mask = 7;
		break;
	default:
		return false;
	}
	return (readl(mif_pll_reg(ch, offset)) & (BIT(25) | mask)) == val;
}

static int verify_ect_clocks(unsigned int row)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(live_clk); i++) {
		struct pwrcal_clk *cell = &cells[i + 2];
		struct clk *parent;
		u32 val = matrix[row][i + 1];
		unsigned long rate;
		bool ok;

		if (mif_clock_ids[i].provider < 4) {
			ok = mif_channel_clock_ok(mif_clock_ids[i].provider,
						  mif_clock_ids[i].id, val);
		} else if (is_mux(cell)) {
			parent = parent_clk(live_clk[i], val);
			if (IS_ERR(parent))
				return PTR_ERR(parent);
			ok = clk_is_match(clk_get_parent(live_clk[i]), parent);
			clk_put(parent);
		} else {
			rate = clk_get_rate(clk_get_parent(live_clk[i]));
			ok = rate && clk_get_rate(live_clk[i]) == DIV_ROUND_UP(rate, val + 1);
		}
		if (!ok) {
			pr_warn("hero_mif: %s differs from ECT row %u\n", cell->name, row);
			return -EIO;
		}
	}
	return 0;
}

/* This inspection is available without enabling the RAM test path. */
static int live_clocks_get(char *buf, const struct kernel_param *kp)
{
	int ret;

	if (!inspect_only)
		return -EPERM;
	guard(mutex)(&bus_lock);
	ret = init_mif_tables();
	if (!ret)
		ret = acquire_live_resources();
	if (ret)
		return ret;
	ret = verify_ect_clocks(live_level);
	release_live_resources();
	return sysfs_emit(buf, "ccf_match=%u error=%d\n", !ret, ret);
}

/*
 * PSCDC can bypass CCF when switching the physical ACLK source.
 * Expose its selectors and status before attempting the BUS3-backed
 * 676/546/421 MHz rows. A bus selection alone is not a DRAM rate.
 */
static int live_clock_sources_get(char *buf, const struct kernel_param *kp)
{
	int ret, at = 0;
	unsigned int ch;
	u32 top;

	if (!inspect_only)
		return -EPERM;
	guard(mutex)(&bus_lock);
	ret = mif_pscdc_idle();
	if (!ret)
		ret = acquire_live_resources();
	if (ret)
		return ret;
	top = readl(mif_register(CMU_TOP_BASE + HERO_MIF_BUS_SEL));
	at += sysfs_emit_at(buf, at, "top_bus_sel=%u bus3_pll_hz=%lu\n",
			    (u32)FIELD_GET(GENMASK(14, HERO_MIF_MUX_SHIFT), top), clk_get_rate(live_bus3));
	top = readl(mif_register(CMU_TOP_BASE + HERO_MIF_PLL_MUX));
	at += sysfs_emit_at(buf, at, "mif_pll_mux=%u status=",
			    (u32)FIELD_GET(BIT(12), top));
	for (ch = 0; ch < ARRAY_SIZE(live_pll); ch++) {
		u32 status = readl(mif_pll_reg(ch, HERO_MIF_PLL_STAT));

		at += sysfs_emit_at(buf, at, "%s%u", ch ? "/" : "",
				    (u32)FIELD_GET(GENMASK(13, 12), status));
	}
	at += sysfs_emit_at(buf, at, "\n");
	for (ch = 0; ch < ARRAY_SIZE(live_pll); ch++) {
		u32 mux = readl(mif_pll_reg(ch, HERO_MIF_ACLK_SEL));
		u32 status = readl(mif_pll_reg(ch, HERO_MIF_ACLK_STAT));
		u32 pll = readl(mif_pll_reg(ch, 0x0100));
		u32 sel = (u32)FIELD_GET(BIT(HERO_MIF_MUX_SHIFT), mux);
		u32 stat = (u32)FIELD_GET(GENMASK(13, HERO_MIF_MUX_SHIFT), status);
		const char *source = stat == BIT(sel) ? (sel ? "bus" : "mif-pll") : "unsettled";

		at += sysfs_emit_at(buf, at, "channel=%u source=%s select=%u status=%u ",
				    ch, source, sel, stat);
		at += sysfs_emit_at(buf, at, "pll_lock=%u pll_enabled=%u\n",
				    !!(pll & HERO_MIF_PLL_LOCKED), !!(pll & HERO_MIF_PLL_ENABLE));
	}
	release_live_resources();
	return at;
}

static const struct kernel_param_ops live_clock_sources_ops = {
	.get = live_clock_sources_get,
};
module_param_cb(mif_clock_sources, &live_clock_sources_ops, NULL, 0400);

/* Samsung 57af758d S5E8890-pll.c _clk_pll141xx_set_pms() clears
 * bit 26 and sets bit 5. The generic CCF rate change preserves them.
 * Inspect the boot settings without changing either clock or rail.
 */
static int mif_bus3_get(char *buf, const struct kernel_param *kp)
{
	void __iomem *top;
	u32 con, p;
	int ret;

	if (!inspect_only)
		return -EPERM;
	guard(mutex)(&bus_lock);
	ret = mif_pscdc_idle();
	if (!ret)
		ret = acquire_live_resources();
	if (ret)
		return ret;
	top = mif_register(CMU_TOP_BASE);
	con = readl(top + 0x160);
	p = FIELD_GET(GENMASK(13, 8), con);
	ret = sysfs_emit(buf, "con0=%08x lock=%u expected_lock=%u pms_flags_match=%u\n",
			 con, readl(top + 0x60), p * 150,
			 (con & (BIT(26) | BIT(5))) == BIT(5));
	ret += sysfs_emit_at(buf, ret, "mux=%08x stat=%08x bus=%08x sel=%08x div=%08x gate=%08x\n",
			     readl(top + 0x20c), readl(top + 0x50c),
			     readl(top + HERO_MIF_BUS_SEL), readl(top + 0x688),
			     readl(top + 0x4f8), readl(top + 0x998));
	release_live_resources();
	return ret;
}

static const struct kernel_param_ops mif_bus3_ops = { .get = mif_bus3_get };
module_param_cb(mif_bus3_state, &mif_bus3_ops, NULL, 0400);

static const struct kernel_param_ops live_clocks_ops = { .get = live_clocks_get };
module_param_cb(mif_live_clocks, &live_clocks_ops, NULL, 0400);

/*
 * 4.4 holds the DDRPHY Q-channels in software mode while BUCK1 slews.
 * Restore the observed HWACG state in the reverse order, as in
 * S5E8890-drampara.c smc_set_qchannel().
 */
static int mif_live_voltage(u32 uv)
{
	u32 val[4], man[4], selector;
	int i, ret;

	for (i = 0; i < 4; i++) {
		void __iomem *v = mif_pll_reg(i, 0x0a08);
		void __iomem *m = mif_pll_reg(i, 0x1a08);

		val[i] = readl(v);
		man[i] = readl(m);
		writel(val[i] | BIT(0), v);
		writel(man[i] | BIT(0), m);
	}
	ret = regulator_set_voltage(live_buck, uv, uv);
	if (!ret) {
		/* mif_check_supply() has verified this BUCK1 regulator and map. */
		ret = regmap_read_bypassed(live_pmic, S2MPS16_REG_B1CTRL2, &selector);
		if (!ret && uv != S2MPS16_BUCK_MIN1 + selector * S2MPS16_BUCK_STEP1)
			ret = -EIO;
	}
	for (i = 3; i >= 0; i--) {
		writel(man[i], mif_pll_reg(i, 0x1a08));
		writel(val[i], mif_pll_reg(i, 0x0a08));
	}
	return ret;
}

/*
 * Samsung 57af758d drivers/regulator/s2mps16.c, BUCK1 branch of
 * s2m_set_ldo_dvs_control(). The 4.4 hero board sets buck_dvs_on
 * during probe. Limit the port to a storage-free MIF trial and keep
 * the initial LDO9 setting for the return to the boot clock.
 */
#define MIF_DVS_MASK	GENMASK(7, 3)

static struct mif_mem_state boot_mem;
static bool mif_dvs_active;
static bool vth_boot_zero, vth_no_echo;
static unsigned int vth_up, vth_down, vth_unconfirmed;

static int mif_vth_get(char *buf, const struct kernel_param *kp)
{
	guard(mutex)(&bus_lock);
	return sysfs_emit(buf, "MIF_VTH trial=%u up=%u down=%u unconfirmed=%u no_echo=%u\n",
			  mif_pll_trial, vth_up, vth_down, vth_unconfirmed, vth_no_echo);
}

static const struct kernel_param_ops mif_vth_ops = { .get = mif_vth_get };
module_param_cb(mif_vth_trace, &mif_vth_ops, NULL, 0400);

static int mif_check_mem_supply(void)
{
	struct regulator *mem;
	u32 reg, mask, id, selmif;
	int ret, uv;

	if ((IS_ENABLED(CONFIG_SCSI_UFSHCD) && !mif_pll_trial) ||
	    asv.error || asv.version != 8)
		return -EPERM;
	mem = regulator_get_optional(NULL, "vdd_buck7");
	if (IS_ERR(mem))
		return PTR_ERR(mem);
	ret = regulator_get_hardware_vsel_register(mem, &reg, &mask);
	if (!ret && (regulator_get_regmap(mem) != live_pmic ||
		     reg != S2MPS16_REG_B7CTRL2 || mask != 0xff))
		ret = -ENODEV;
	uv = ret ?: regulator_get_voltage(mem);
	regulator_put(mem);
	if (uv < 900000 || uv > 1300000)
		return uv < 0 ? uv : -ERANGE;
	ret = regmap_read_bypassed(live_pmic, S2MPS16_REG_ID, &id);
	if (!ret)
		ret = regmap_read_bypassed(live_pmic, S2MPS16_REG_SELMIF, &selmif);
	if (!ret)
		ret = mif_mem_read(live_pmic, &boot_mem);
	if (ret)
		return ret;
	if (id != 0x02 || selmif != 0xff ||
	    uv != S2MPS16_BUCK_MIN1 + boot_mem.vsel * S2MPS16_BUCK_STEP1)
		return -EILSEQ;
	if (mif_pll_trial && (boot_mem.vsel != 0x80 || boot_mem.ldo != 0xd6 ||
			      boot_mem.dvs != 0x8e || asv.mif_dvs != 0x88))
		return -EILSEQ;
	return 0;
}

static int mif_set_ldo_dvs_control(u32 value)
{
	u32 raw, expected = (boot_mem.dvs & ~MIF_DVS_MASK) | (value & MIF_DVS_MASK);
	int ret;

	ret = regmap_update_bits(live_pmic, S2MPS16_REG_LDO9_DVS, MIF_DVS_MASK, value);
	if (!ret)
		ret = regmap_read_bypassed(live_pmic, S2MPS16_REG_LDO9_DVS, &raw);
	if (ret)
		return ret;
	mif_trace("hero_mif: LDO9 DVS boot=%02x requested=%02x readback=%02x\n",
		 boot_mem.dvs, expected, raw);
	return raw == expected ? 0 : -EIO;
}

/*
 * Match the donor DTS initial modes: BUCK1 PWREN_MIF and LDO9 standby.
 * The PMIC sequence and SELMIF were checked at probe. Keep VSEL and
 * every unrelated bit intact. Only used with the isolated watchdog trial.
 */
static int mif_set_vendor_rail_modes(bool active)
{
	const unsigned int mask = S2MPS16_ENABLE_MASK;
	unsigned int buck1, ldo9;
	unsigned int old_buck1 = active ? 0xc0 : 0x80;
	unsigned int old_ldo9 = active ? 0xc0 : 0x40;
	unsigned int new_buck1 = active ? 0x80 : 0xc0;
	unsigned int new_ldo9 = active ? 0x40 : 0xc0;
	int ret;

	ret = regmap_read_bypassed(live_pmic, S2MPS16_REG_B1CTRL1, &buck1);
	if (!ret)
		ret = regmap_read_bypassed(live_pmic, S2MPS16_REG_L9CTRL, &ldo9);
	if (ret)
		return ret;
	if ((buck1 & mask) != old_buck1 || (ldo9 & mask) != old_ldo9)
		return -EILSEQ;

	/* Establish the SRAM mode before handing the MIF buck to PWREN. */
	if (active) {
		ret = regmap_update_bits(live_pmic, S2MPS16_REG_L9CTRL, mask, new_ldo9);
		if (!ret)
			ret = regmap_update_bits(live_pmic, S2MPS16_REG_B1CTRL1, mask, new_buck1);
	} else {
		ret = regmap_update_bits(live_pmic, S2MPS16_REG_B1CTRL1, mask, new_buck1);
		if (!ret)
			ret = regmap_update_bits(live_pmic, S2MPS16_REG_L9CTRL, mask, new_ldo9);
	}
	if (!ret)
		ret = regmap_read_bypassed(live_pmic, S2MPS16_REG_B1CTRL1, &buck1);
	if (!ret)
		ret = regmap_read_bypassed(live_pmic, S2MPS16_REG_L9CTRL, &ldo9);
	if (ret)
		return ret;
	if ((buck1 & mask) != new_buck1 || (ldo9 & mask) != new_ldo9 ||
	    (ldo9 & ~mask) != (boot_mem.ldo & ~mask))
		return -EIO;
	mif_vendor_rails_active = active;
	mif_trace("hero_mif: Samsung rail modes active=%u buck1_ctrl=%02x ldo9=%02x\n",
		  active, buck1, ldo9);
	return 0;
}

static int mif_check_mem_state(bool trace)
{
	struct mif_mem_state mem;
	int ret = mif_mem_read(live_pmic, &mem);

	if (ret)
		return ret;
	if (mem.vsel != boot_mem.vsel ||
	    (mif_pll_trial && mem.ldo != (mif_vendor_rails_active ?
	     (boot_mem.ldo & ~S2MPS16_ENABLE_MASK) | 0x40 : boot_mem.ldo)) ||
	    mem.dvs != ((boot_mem.dvs & ~MIF_DVS_MASK) | asv.mif_dvs))
		ret = -EILSEQ;
	if (ret)
		pr_err("hero_mif: BUCK7=%02x LDO9=%02x DVS=%02x ASV=%02x result=%d\n",
		       mem.vsel, mem.ldo, mem.dvs, asv.mif_dvs, ret);
	else if (trace)
		mif_trace("hero_mif: BUCK7=%02x LDO9=%02x DVS=%02x ASV=%02x result=%d\n",
			  mem.vsel, mem.ldo, mem.dvs, asv.mif_dvs, ret);
	return ret;
}

static int mif_live_vth(bool high)
{
	unsigned int actual = 0, value = high ? 0x04 : 0;
	bool changed;
	int ret, i, rails;

	if (!mif_dvs_active)
		return -EPROTO;

	/* Samsung 57af758d s2m_set_vth() -> sec_reg_update(), non-APM.
	 * After a non-echoing up command the old value is unknown. Force
	 * the matching down write once so regmap cannot skip it as equal.
	 */
	if (!high && vth_no_echo) {
		ret = regmap_write(live_pmic, S2MPS16_REG_VTH_OFFSET, value);
		changed = !ret;
	} else {
		ret = regmap_update_bits_check(live_pmic, S2MPS16_REG_VTH_OFFSET,
					       0xff, value, &changed);
	}
	if (ret) {
		pr_err("hero_mif: Vth update %02x failed: %d\n", value, ret);
		return ret;
	}
	/* Do not assume the I2C ACK means this selector has latched.
	 * Allow delayed readback without issuing another PMIC write.
	 */
	for (i = 0; i < 6; i++) {
		ret = regmap_read_bypassed(live_pmic, S2MPS16_REG_VTH_OFFSET, &actual);
		if (ret || actual == value)
			break;
		if (i < 5)
			usleep_range(1000, 1500);
	}
	if (ret)
		pr_err("hero_mif: Vth readback failed: %d\n", ret);
	else
		mif_trace("hero_mif: Vth requested=%02x readback=%02x checks=%d changed=%u\n",
			 value, actual, min(i + 1, 6), changed);
	/* Capture the independent SRAM and memory selectors even on a
	 * Vth mismatch, before the isolated kernel restarts.
	 */
	rails = mif_check_mem_state(true);
	if (ret || rails)
		return ret ?: rails;
	if (actual != value) {
		/* The 4.4 driver checks the command result. Keep strict echo
		 * everywhere except this handset's isolated PLL experiment.
		 * A zero readback is also observed on the original boot OPP.
		 */
		if (!mif_pll_trial || !vth_boot_zero || !high || !changed || actual ||
		    mif_levels[live_level] != 1352000 ||
		    mif_levels[trial.target] != DEVFREQ_MIF_BUCK_CTRL ||
		    trial.completed != 1 || vth_down != vth_up + 1 ||
		    regulator_get_voltage(live_buck) != trial.uv)
			return -EIO;
		mif_trace("hero_mif: Vth command accepted, threshold unconfirmed on RAM trial\n");
		vth_unconfirmed++;
	}
	vth_no_echo = actual != value;
	if (high)
		vth_up++;
	else
		vth_down++;
	return 0;
}

/* The Samsung MINLOCK table applies to PLL rows independently of BUS3.
 * Keep the qualification caps for old DTs and manual trials. The kernel
 * interlock and the module must both use the full-bus table.
 */
static bool mif_pll_minlock;

static unsigned int mif_cpu_limit(unsigned long hz, unsigned int cluster)
{
	return hero2lte_mif_limit(hz, cluster, mif_bus3_trial || mif_pll_minlock);
}

/* Validate the actual ECT CPU votes for every policy OPP below its cap. */
static int mif_check_cpu_caps(unsigned int level)
{
	u32 cluster, count, cpu, request;
	unsigned long hz = mif_source_hz(level);

	for (cluster = 0; cluster < 2; cluster++) {
		struct ect_view v = cluster ? big : little;
		unsigned int cap = mif_cpu_limit(hz, cluster);

		if (!word(&v, &count) || !count || count > 64)
			return -EINVAL;
		while (count--) {
			if (!word(&v, &cpu) || !word(&v, &request))
				return -EINVAL;
			if (cpu <= cap && request > mif_levels[level])
				return -ERANGE;
		}
	}
	return 0;
}

static int hardware_switch(void *arg)
{
	unsigned int to = *(unsigned int *)arg;
	struct exynos_devfreq_data data;
	int i, ret;

	if (gate_acquired != !matrix[live_level][0])
		return -EPROTO;
	ret = mif_verify_source(live_level);
	if (ret)
		pr_err("hero_mif: source %u kHz lost before switch (%d)\n",
		       mif_levels[live_level], ret);
	if (!ret)
		ret = verify_ect_clocks(live_level);
	if (ret)
		return ret;
	memset(&trial, 0, sizeof(trial));
	dfsmif_paraset = 0;
	switching_mode = false;
	trial.target = to;
	trial.samsung318_timing = mif_samsung318_timing;
	trial.bus3_refs = (mif_levels[live_level] > BUS3_PLL_ENABLE_THRESHOLD) +
			  !matrix[live_level][0];
	trial.high_vth = mif_levels[live_level] >= DEVFREQ_MIF_BUCK_CTRL;
	trial.int_req = int_min_table[live_level];
	sw_gate.val = sw_mux.val = gate_acquired;
	for (i = 0; i < MIF_N; i++)
		cells[i + 1].val = matrix[live_level][i];
	data.old_freq = mif_levels[live_level];
	data.new_freq = mif_levels[to];
	data.new_idx = to;
	data.old_volt = hero2lte_bus_uv(asv.mif[live_level], mif_cold);
	data.new_volt = hero2lte_bus_uv(asv.mif[to], mif_cold);
	exynos8890_devfreq_mif_get_switch_freq(data.old_freq, data.new_freq, &data.switch_freq);
	if (!data.old_volt || !data.new_volt ||
	    ((!matrix[live_level][0] || !matrix[to][0]) && data.switch_freq != 528000) ||
	    (data.switch_freq != 936000 && data.switch_freq != 528000))
		return -ERANGE;
	ret = regulator_get_voltage(live_buck);
	if (ret != data.old_volt) {
		pr_err("hero_mif: old BUCK1 %d uV, expected %u\n", ret, data.old_volt);
		return -EIO;
	}
	trial.uv = data.old_volt;
	exynos8890_devfreq_mif_get_switch_voltage(data.old_freq, data.new_freq, &data);
	/* This branch uses the 546 MHz ASV row rather than old/new_volt. */
	if (data.old_freq <= DEVFREQ_MIF_CMOS_FREQ || data.new_freq <= DEVFREQ_MIF_CMOS_FREQ)
		data.switch_volt = hero2lte_bus_uv(data.switch_volt, mif_cold);
	if (regulator_is_supported_voltage(live_buck, data.new_volt, data.new_volt) <= 0 ||
	    (data.switch_volt && regulator_is_supported_voltage(live_buck, data.switch_volt,
							       data.switch_volt) <= 0))
		return -ERANGE;
	if (mif_dvs_active) {
		ret = mif_check_mem_state(false);
		if (ret)
			return ret;
	} else if (data.new_freq < DEVFREQ_MIF_BUCK_CTRL) {
		ret = mif_set_ldo_dvs_control(asv.mif_dvs);
		if (!ret)
			ret = mif_check_mem_state(true);
		if (ret) {
			if (mif_set_ldo_dvs_control(boot_mem.dvs))
				goto fail;
			return ret;
		}
		mif_dvs_active = true;
	}
	if (mif_vendor_rails && !matrix[to][0] && matrix[live_level][0]) {
		ret = mif_set_vendor_rail_modes(true);
		if (ret)
			goto fail;
	}
	mif_trace("hero_mif: start %u -> %u kHz via %u kHz\n",
		 data.old_freq, data.new_freq, data.switch_freq);
	if (mif_samsung318_timing && data.switch_freq == 528000)
		mif_trace("hero_mif: Samsung 3.18 528 MHz timing OPP row=%u\n",
			  convert_to_level(528 * MHZ));
	mif_live = true;
	ret = replay_devfreq(&data);
	mif_live = false;
	if (ret || trial.error || trial.completed != 2 || dfsmif_paraset || switching_mode ||
	    trial.bus3_refs != (mif_levels[to] > BUS3_PLL_ENABLE_THRESHOLD) + !matrix[to][0] ||
	    gate_acquired != !matrix[to][0] ||
	    sw_gate.val != !matrix[to][0] || sw_mux.val != sw_gate.val)
		goto fail;
	ret = mif_verify_source(to);
	if (ret)
		goto fail;
	for (i = 0; i < 4; i++) {
		u32 bank, timing, mask;

		ret = mif_timing(i, to, &bank, &timing, &mask);
		if (ret || bank || mask != GENMASK(9, 0))
			goto fail;
	}
	ret = regulator_get_voltage(live_buck) == data.new_volt ? verify_ect_clocks(to) : -EIO;
	if (ret)
		goto fail;
	if (mif_dvs_active) {
		ret = mif_check_mem_state(false);
		if (!ret && !to)
			ret = mif_set_ldo_dvs_control(boot_mem.dvs);
		if (ret)
			goto fail;
		if (!to)
			mif_dvs_active = false;
	}
	if (mif_vendor_rails_active && matrix[to][0]) {
		ret = mif_set_vendor_rail_modes(false);
		if (ret)
			goto fail;
	}
	live_level = to;
	live_switches++;
	mif_trace("hero_mif: verified %u kHz via %s at %lu Hz\n",
		 mif_levels[to], gate_acquired ? "BUS3" : "MIF_PLL", mif_source_hz(to));
	return 0;
fail:
	/* No further register changes on an unknown timing bank. The RAM
	 * init also holds a hardware watchdog while this operation runs.
	 */
	pr_emerg("hero_mif: failed at phase %d (%d/%d), restarting\n",
		 trial.completed, ret, trial.error);
	emergency_restart();
	return -EIO;
}

static int mif_apply_int_floor(unsigned int level)
{
	unsigned int khz = int_min_table[level];
	int ret;

	if (IS_ENABLED(CONFIG_SCSI_UFSHCD))
		khz = max(khz, FSYS_INT_FLOOR);
	if (!set_int_floor)
		set_int_floor = symbol_get(hero2lte_int_mif_floor);
	if (!set_int_floor)
		return -ENODEV;
	ret = set_int_floor(khz);
	if (!ret)
		live_int_floor = khz;
	return ret;
}

static void mif_release_int_floor(void)
{
	if (!set_int_floor)
		return;
	set_int_floor(0);
	symbol_put(hero2lte_int_mif_floor);
}

static int mif_check_profile(void)
{
	bool ufs_trial = of_property_read_bool(of_root, "samsung,hero2lte-mif-ufs-ro-test");
	bool ram_trial = of_property_read_bool(of_root, "samsung,hero2lte-mif-ram-test");

	if (mif_bus3_trial &&
	    (!mif_pll_trial || !of_machine_is_compatible("samsung,hero2lte") ||
	     !of_property_read_bool(of_root, "samsung,hero2lte-full-bus-dvfs") ||
	     !IS_BUILTIN(CONFIG_EXYNOS8890_HERO2LTE_INT)))
		return -EPERM;

	if (mif_ubuntu_trial) {
		if (!inspect_only || !mif_pll_trial || ufs_trial || ram_trial ||
		    !of_machine_is_compatible("samsung,hero2lte") ||
		    !of_property_read_bool(of_root, "samsung,hero2lte-mif-pmic-test") ||
		    !IS_BUILTIN(CONFIG_SCSI_UFSHCD) ||
		    !IS_BUILTIN(CONFIG_SCSI_UFS_READ_ONLY) ||
		    !IS_BUILTIN(CONFIG_SCSI_UFS_HERO2LTE_USERDATA) ||
		    !IS_BUILTIN(CONFIG_S3C2410_WATCHDOG))
			return -EPERM;
		return 0;
	}

	if (ufs_trial == ram_trial || !inspect_only || !IS_BUILTIN(CONFIG_WATCHDOG_NOWAYOUT) ||
	    IS_ENABLED(CONFIG_MMC) || IS_ENABLED(CONFIG_USB_STORAGE) ||
	    IS_ENABLED(CONFIG_USB_UAS) || IS_ENABLED(CONFIG_BLK_DEV_NVME) ||
	    IS_ENABLED(CONFIG_ATA))
		return -EPERM;
	if (ufs_trial) {
		if (!IS_BUILTIN(CONFIG_SCSI_UFSHCD) ||
		    !IS_BUILTIN(CONFIG_SCSI_UFS_READ_ONLY) ||
		    IS_ENABLED(CONFIG_SCSI_UFS_HERO2LTE_USERDATA) ||
		    IS_ENABLED(CONFIG_SCSI_UFS_HERO2LTE_SYSTEM))
			return -EPERM;
	} else if (IS_ENABLED(CONFIG_SCSI_UFSHCD) || IS_ENABLED(CONFIG_BLK_DEV_SD)) {
		return -EPERM;
	}
	return 0;
}

static int mif_check_supply(void)
{
	u32 vth, ramp;
	int ret, uv;

	uv = mif_supply_read(live_buck, &vth);
	if (uv <= 0 || (u32)uv != hero2lte_bus_uv(asv.mif[live_level], mif_cold) ||
	    (vth != 0 && vth != 4))
		return uv < 0 ? uv : -EILSEQ;
	if (!live_switches && !live_level && !trial_armed)
		vth_boot_zero = !vth;
	if (vth_no_echo && (!mif_pll_trial || vth ||
			    mif_levels[live_level] < DEVFREQ_MIF_BUCK_CTRL))
		return -EILSEQ;
	if (mif_dvs_active && !vth_no_echo &&
	    vth != (mif_levels[live_level] >= DEVFREQ_MIF_BUCK_CTRL ? 4 : 0))
		return -EILSEQ;
	live_pmic = regulator_get_regmap(live_buck);
	if (IS_ERR_OR_NULL(live_pmic))
		return -ENODEV;
	ret = regmap_read_bypassed(live_pmic, S2MPS16_REG_BUCK_RAMP, &ramp);
	if (ret)
		return ret;
	if (((ramp >> S2MPS16_BUCK_RAMP_SHIFT2) & S2MPS16_BUCK_RAMP_MASK) != 1) {
		pr_err("hero_mif: unexpected BUCK1 ramp register %02x\n", ramp);
		return -EILSEQ;
	}
	return 0;
}

/*
 * Samsung devfreq can target the final OPP through the temporary clock in
 * one operation. Qualify only this PLL pair, where the endpoints and the
 * skipped 1144 MHz row share the Vth band and 936 MHz hop. The INT floor
 * still covers both endpoints.
 */
static bool mif_direct_pair(unsigned int from, unsigned int to)
{
	return (mif_levels[from] == 1014000 && mif_levels[to] == 1352000) ||
	       (mif_levels[from] == 1352000 && mif_levels[to] == 1014000);
}

/* Manual and automatic clients share every hardware precondition. */
static int mif_step(unsigned int to, bool direct)
{
	typeof(&hero2lte_mif_transition) interlock;
	unsigned int from = live_level;
	struct drampara_config_t cfg;
	const char *stage = "BUCK1";
	int ret;

	lockdep_assert_held(&bus_lock);
	if ((mif_vendor_rails || mif_samsung318_timing) &&
	    (IS_ENABLED(CONFIG_SCSI_UFSHCD) || IS_ENABLED(CONFIG_MMC) ||
	     !inspect_only || !mif_bus3_trial ||
	     !of_property_read_bool(of_root, "samsung,hero2lte-mif-ram-test")))
		return -EPERM;
	ret = mif_check_profile();
	if (ret)
		return ret;
	/* Samsung board floor is 421 MHz. Exclude the two lab-only rows. */
	if (to >= MIF_OPPS)
		return -EOPNOTSUPP;
	direct = direct && auto_active && auto_full && mif_pll_trial &&
		 mif_direct_pair(from, to);
	if (mif_pll_trial && ((!mif_bus3_trial && to > MIF_PLL_LAST) ||
			      mif_levels[MIF_PLL_LAST] != 845000 ||
			      (!direct && abs((int)to - (int)from) != 1)))
		return -EOPNOTSUPP;
	if (trial_failed || trial_complete || to == from)
		return -EBUSY;
	if (!mif_pll_trial && (IS_ENABLED(CONFIG_SCSI_UFSHCD) || (auto_active && !auto_full)) &&
	    mif_levels[to] < DEVFREQ_MIF_BUCK_CTRL)
		return -EOPNOTSUPP;
	if (!direct && (auto_active || IS_ENABLED(CONFIG_SCSI_UFSHCD) ||
			mif_levels[to] < 845000 || mif_levels[from] < 845000) &&
	    abs((int)to - (int)from) != 1)
		return -EOPNOTSUPP;
	ret = mif_pscdc_idle();
	if (!ret && !auto_active)
		ret = init_mif_tables();
	if (!ret)
		ret = mif_validate_source(from);
	if (!ret)
		ret = mif_validate_source(to);
	if (!ret && !auto_active)
		ret = read_calibration(&cfg);
	if (ret)
		return ret;
	if (auto_active)
		cfg = auto_training;
	if (cfg.phy_offset.magic != PHY_OFFSET_CONFIG_MAGIC || cfg.vref.write.vref)
		return -EILSEQ;
	ret = mif_check_cpu_caps(to);
	if (ret)
		return ret;
	if (!auto_active) {
		live_buck = regulator_get_optional(NULL, "vdd_buck1");
		if (IS_ERR(live_buck))
			return PTR_ERR(live_buck);
	}
	ret = mif_check_supply();
	if (!ret && !mif_dvs_active && mif_levels[to] < DEVFREQ_MIF_BUCK_CTRL) {
		stage = "BUCK7";
		ret = mif_check_mem_supply();
	}
	if (ret)
		goto put_buck;
	stage = "interlock lookup";
	interlock = symbol_get(hero2lte_mif_transition);
	if (!interlock) {
		ret = -ENODEV;
		goto put_buck;
	}
	stage = "clock handles";
	ret = acquire_live_resources();
	if (ret)
		goto put;
	stage = "PSCDC clock";
	ret = mif_prepare_pscdc_clock();
	if (ret) {
		void __iomem *top = mif_register(CMU_TOP_BASE);

		pr_err("hero_mif: PSCDC clock not ready: %d mux=%08x stat=%08x div=%08x gate=%08x\n",
		       ret, readl(top + HERO_TOP_PSCDC_MUX),
		       readl(top + HERO_TOP_PSCDC_STAT),
		       readl(top + HERO_TOP_PSCDC_DIV),
		       readl(top + HERO_TOP_PSCDC_GATE));
		goto release;
	}
	stage = "BUS3";
	if (clk_round_rate(live_bus3, matrix[to][MIF_N - 1] * 1000UL) !=
	    matrix[to][MIF_N - 1] * 1000UL) {
		ret = -ERANGE;
		goto release;
	}
	if (!bus3_held) {
		ret = clk_prepare_enable(live_bus3);
		if (ret)
			goto release;
		if (!matrix[to][0]) {
			ret = clk_rate_exclusive_get(live_bus3);
			if (ret) {
				clk_disable_unprepare(live_bus3);
				goto release;
			}
			bus3_held = true;
		}
	}
	/* Raise the real INT floor before the shared CPU/MIF lock.
	 * After a downshift, keep the former floor until the new
	 * voltage, PLLs and timing bank have been verified.
	 */
	stage = "INT floor";
	ret = mif_apply_int_floor(min(from, to));
	if (ret)
		goto disable_bus3;
	training = cfg;
	trial_armed = true;
	stage = "CPU interlock or callback";
	ret = interlock(mif_source_hz(from), mif_source_hz(to), hardware_switch, &to);
	memzero_explicit(&training, sizeof(training));
	memzero_explicit(&cfg, sizeof(cfg));
	if (!ret && to > from && mif_apply_int_floor(to))
		pr_warn("hero_mif: retaining conservative INT floor after downshift\n");
	/* The CPU interlock can reject a stale request before the first
	 * write. Restart only if it rejected an already changed source.
	 * hardware_switch() handles errors during PSCDC itself.
	 */
	if (ret && live_level != from) {
		trial_failed = true;
		emergency_restart();
	}
disable_bus3:
	if (bus3_held && matrix[live_level][0]) {
		clk_rate_exclusive_put(live_bus3);
		bus3_held = false;
	}
	if (!bus3_held)
		clk_disable_unprepare(live_bus3);
release:
	release_live_resources();
put:
	symbol_put(hero2lte_mif_transition);
put_buck:
	if (ret)
		pr_err("hero_mif: %u -> %u kHz refused at %s (%d)\n",
		       mif_levels[from], mif_levels[to], stage, ret);
	if (!auto_active)
		regulator_put(live_buck);
	return ret;
}

static int live_trial_set(const char *value, const struct kernel_param *kp)
{
	unsigned int last = mif_pll_trial && !mif_bus3_trial ? MIF_PLL_LAST : MIF_OPPS - 1;
	unsigned int mhz, to;
	int ret;

	ret = kstrtouint(value, 0, &mhz);
	if (ret || mhz > 1794)
		return ret ?: -EINVAL;
	for (to = 0; to < MIF_OPPS; to++)
		if (mif_levels[to] == mhz * 1000)
			break;
	guard(mutex)(&bus_lock);
	if (auto_active)
		return -EBUSY;
	/* Manual sweeps do not retain the regulator handle between steps.
	 * Only the automatic service owns it for the entire cold interval.
	 */
	if (mif_bus3_trial && hero2lte_bus_cold() && to > live_level)
		return -EAGAIN;
	ret = mif_step(to, false);
	/* Require the exact physical sweep for the selected range.
	 * Shadow replays and shorter trials cannot qualify it.
	 */
	if (!ret && live_switches == manual_steps + 1 &&
	    live_switches <= 2 * last &&
	    to == min(live_switches, 2 * last - live_switches))
		manual_steps++;
	if (!ret && live_switches == 1 && to)
		__module_get(THIS_MODULE);
	if (!ret && !to) {
		trial_complete = true;
		module_put(THIS_MODULE);
	}
	live_trial_error = ret;
	return ret;
}

static int live_trial_get(char *buf, const struct kernel_param *kp)
{
	guard(mutex)(&bus_lock);
	return sysfs_emit(buf, "khz=%u switches=%u armed=%u complete=%u error=%d\n",
			  mif_levels[live_level], live_switches, trial_armed,
			  trial_complete, live_trial_error);
}

static const struct kernel_param_ops live_trial_ops = {
	.set = live_trial_set, .get = live_trial_get,
};
module_param_cb(mif_trial, &live_trial_ops, NULL, 0600);

static int mif_frequency_get(char *buf, const struct kernel_param *kp)
{
	if (!READ_ONCE(auto_active) && !READ_ONCE(trial_armed))
		return -ENODATA;

	return sysfs_emit(buf, "%u\n", mif_levels[READ_ONCE(live_level)]);
}

static const struct kernel_param_ops mif_frequency_ops = {
	.get = mif_frequency_get,
};
module_param_cb(mif_frequency_khz, &mif_frequency_ops, NULL, 0444);
MODULE_PARM_DESC(mif_frequency_khz, "Last verified DRAM operating frequency in kHz");

static int live_int_floor_get(char *buf, const struct kernel_param *kp)
{
	guard(mutex)(&bus_lock);
	return sysfs_emit(buf, "%u\n", live_int_floor);
}

static const struct kernel_param_ops live_int_floor_ops = {
	.get = live_int_floor_get,
};
module_param_cb(mif_int_floor_khz, &live_int_floor_ops, NULL, 0400);
