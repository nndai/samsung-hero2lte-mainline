/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Samsung 57af758d S5E8890-dfs.c, pwrcal-dfs.c, exynos8890_bus_mif.c.
 * Copyright (c) 2015 Samsung Electronics Co., Ltd.
 * Keep the original two-phase PSCDC sequence and clock ordering.
 */
/* If MIF frequency is higher than 1600Mhz,
   ACLK_CCORE_800 needs 936Mhz(from BUS3_PLL)
   because of PSCDC clock constraints. */
#define BUS3_PLL_ENABLE_THRESHOLD	1600000
#define MIF_SWITCH_FREQ_HIGH	936000
#define MIF_SWITCH_FREQ_LOW	528000


static unsigned int dfsmif_paraset;
static void dfsmif_trans_pre(unsigned int rate_from, unsigned int rate_to)
{
	dmc_misc_direct_dmc_enable(true);
}

static void dfsmif_trans_post(unsigned int rate_from, unsigned int rate_to)
{
	dmc_misc_direct_dmc_enable(false);
}

static void dfsmif_switch_pre(unsigned int rate_from, unsigned int rate_to)
{
	unsigned long long rate;

	dfsmif_paraset = (dfsmif_paraset + 1) % 2;
	rate = (unsigned long long)rate_to * 1000;
	pwrcal_dmc_set_dvfs(rate, dfsmif_paraset);
}

static void dfsmif_switch_post(unsigned int rate_from, unsigned int rate_to)
{
}
static int mif_trans_div(int lv_from, int lv_to, struct dfs_table *table, int opt)
{
	unsigned int from;
	unsigned int to;
	int trans;
	int i;
	struct pwrcal_clk *clk;

	for (i = 1; i < table->num_of_members; i++) {
		clk = table->members[i];
		if (is_div(clk)) {
			if (lv_from >= 0)
				from = get_value(table, lv_from, i);
			else
				from = pwrcal_div_get_ratio(clk) - 1;

			to = get_value(table, lv_to, i);

			trans = 0;
			switch (opt) {
			case TRANS_HIGH:
				if (from < to)
					trans = 1;
				break;
			case TRANS_LOW:
				if (from > to)
					trans = 1;
				break;
			case TRANS_DIFF:
				if (from != to)
					trans = 1;
				break;
			case TRANS_FORCE:
				trans = 1;
				break;
			default:
				break;
			}
			if (trans == 0)
				continue;

			if (pwrcal_div_set_ratio(clk, to + 1))
				goto errorout;
		}
	}
	return 0;

errorout:
	pr_err("%s %s %d\n", __func__, clk->name, to + 1);
	return -1;
}

static int mif_trans_pll(int lv_from, int lv_to, struct dfs_table *table, int opt)
{
	unsigned long long rate;
	unsigned int from;
	unsigned int to;
	int trans;
	int i;
	struct pwrcal_clk *clk;

	for (i = 1; i < table->num_of_members; i++) {
		clk = table->members[i];
		if (is_pll(clk)) {
			if (lv_from >= 0) {
				from = get_value(table, lv_from, i);
			} else {
				rate = pwrcal_pll_get_rate(clk);
				do_div(rate, 1000);
				from = (unsigned int)rate;
			}

			to = get_value(table, lv_to, i);

			trans = 0;
			switch (opt) {
			case TRANS_HIGH:
				if (from < to)
					trans = 1;
				if (to == 0)
					trans = 0;
				break;
			case TRANS_LOW:
				if (from > to)
					trans = 1;
				if (from == 0)
					trans = 0;
				break;
			case TRANS_DIFF:
				if (from != to)
					trans = 1;
				break;
			case TRANS_FORCE:
				trans = 1;
				break;
			default:
				break;
			}

			if (trans == 0)
				continue;

			rate = (unsigned long long)to * 1000;
			if (rate != 0) {
				if (pwrcal_pll_set_rate(clk, rate))
					goto errorout;
				if (pwrcal_pll_is_enabled(clk) != 1)
					if (pwrcal_pll_enable(clk))
						goto errorout;
			} else {
				if (pwrcal_pll_is_enabled(clk) != 0)
					if (pwrcal_pll_disable(clk))
						goto errorout;
			}
		}
	}
	return 0;

errorout:
	pr_err("%s %s %d\n", __func__, clk->name, to);
	return -1;
}

static int mif_trans_mux(int lv_from, int lv_to, struct dfs_table *table, int opt)
{
	unsigned int from;
	unsigned int to;
	int trans;
	int i;
	struct pwrcal_clk *clk;

	for (i = 1; i < table->num_of_members; i++) {
		clk = table->members[i];
		if (is_mux(clk)) {
			if (lv_from >= 0)
				from = get_value(table, lv_from, i);
			else
				from = pwrcal_mux_get_src(clk);

			to = get_value(table, lv_to, i);

			trans = 0;
			switch (opt) {
			case TRANS_HIGH:
				if (from < to)
					trans = 1;
				break;
			case TRANS_LOW:
				if (from > to)
					trans = 1;
				break;
			case TRANS_DIFF:
				if (from != to)
					trans = 1;
				break;
			case TRANS_FORCE:
				trans = 1;
				break;
			default:
				break;
			}

			if (trans == 0)
				continue;

			if (pwrcal_mux_set_src(clk, to) != 0)
				goto errorout;
		}
	}

	return 0;

errorout:
	pr_err("%s %s %d\n", __func__, clk->name, to);
	return -1;
}
static void pscdc_trans(unsigned int sci_rate,
			unsigned int aclk_mif_rate,
			unsigned int top_mux_bus_pll,
			unsigned int top_div_bus_pll,
			unsigned int mif_mux_mif_pll,
			unsigned int mif_mux_bus_pll,
			unsigned int mif_mux_aclk_mif_pll,
			unsigned int top_mux_ccore,
			unsigned int top_div_ccore,
			unsigned int ccore_mux_user,
			unsigned int mif_pause)
{
	unsigned int div_ccore_cur;

	div_ccore_cur = pwrcal_getf(CLK_CON_DIV_ACLK_CCORE_800, 0, 0xF);

	pwrcal_writel(PSCDC_CTRL_MIF0,	0x00000001);
	pwrcal_writel(PSCDC_CTRL_MIF1,	0x00000001);
	pwrcal_writel(PSCDC_CTRL_MIF2,	0x00000001);
	pwrcal_writel(PSCDC_CTRL_MIF3,	0x00000001);
	pwrcal_writel(PSCDC_CTRL_CCORE,	0x00000001);
	pwrcal_writel(PSCDC_CTRL1,	(sci_rate << 16) | aclk_mif_rate);
	pwrcal_writel(PSCDC_SMC_FIFO_CLK_CON0,	0x80000000 | (top_mux_bus_pll << 12));
	pwrcal_writel(PSCDC_SMC_FIFO_CLK_CON1,	0x80020000 | (mif_mux_mif_pll << 12));
	pwrcal_writel(PSCDC_SMC_FIFO_CLK_CON2,	0x80030000 | (mif_mux_bus_pll << 12));
	pwrcal_writel(PSCDC_SMC_FIFO_CLK_CON3,	0x80040000 | (mif_mux_aclk_mif_pll << 12));
	pwrcal_writel(PSCDC_SMC_FIFO_CLK_CON4,	0x00000000);

	if (div_ccore_cur > top_div_ccore) {
		pwrcal_writel(PSCDC_SCI_FIFO_CLK_CON0,	0x80000000 | (top_mux_ccore << 12));
		pwrcal_writel(PSCDC_SCI_FIFO_CLK_CON1,	0x80010000 | (top_div_ccore));
	} else {
		pwrcal_writel(PSCDC_SCI_FIFO_CLK_CON0,	0x80010000 | (top_div_ccore));
		pwrcal_writel(PSCDC_SCI_FIFO_CLK_CON1,	0x80000000 | (top_mux_ccore << 12));
	}
	pwrcal_writel(PSCDC_SCI_FIFO_CLK_CON2,	0x80020000 | (ccore_mux_user << 12));
	pwrcal_writel(PSCDC_SCI_FIFO_CLK_CON3,	0x00000000);

	if (mif_live && trial.completed == 1 && top_mux_bus_pll == 3) {
		trial.error = mif_live_bus3_preflight();
		if (trial.error)
			return;
	}
	if (mif_live) {
		mif_trace("hero_mif: trigger phase %d sci=%u smc=%u\n",
			 trial.completed + 1, sci_rate, aclk_mif_rate);
		if (!trial.error)
			mif_live_trigger_pscdc(0x40000000 | (mif_pause << 31));
		return;
	}
	pwrcal_writel(PSCDC_CTRL0, 0x40000000 | (mif_pause << 31));
	mif_wait_pscdc();
}

/* parent rate table of mux_aclk_ccore_800 */
struct aclk_ccore_800_table {
	unsigned int rate;
	unsigned int mux;
	unsigned int div;
	unsigned int sci_ratio;
	unsigned int smc_ratio;
};
static struct aclk_ccore_800_table rate_table_aclk_ccore_800[12];
static bool switching_mode;

static int pscdc_switch(unsigned int rate_from, unsigned int rate_switch, struct dfs_table *table)
{
	int lv_from, lv_switch;
	unsigned int rate_sci, rate_smc;	/* unit size : MHZ */
	unsigned int mux_value, div_value;
	unsigned int mux_switch;
	unsigned int mif_pll_rate = 0;

	if (switching_mode) {
		pr_warn("DVFS_MIF already uses switching clock\n");
		return 0;
	}

	lv_from = dfs_get_lv(rate_from);
	if (lv_from < 0) {
		pr_err("(%s) lv_from(%d) rate_from(%dKhz) is invalid\n", __func__, lv_from, rate_from);
		goto errorout;
	}
	lv_switch = dfs_get_lv(rate_switch) - 1;
	if (lv_switch < 0) {
		pr_err("(%s) lv_switch(%d) rate_switch(%dKhz) is invalid\n", __func__, lv_switch, rate_switch);
		goto errorout;
	}

	mif_pll_rate = get_value(table, lv_from, 1);

	/* HW constraint : Root Clock gate disable (TBD : reset value is disable) */
	pwrcal_setbit(TOP0_ROOTCLKEN_ON_GATE, 0, 0);
	pwrcal_setbit(TOP3_ROOTCLKEN_ON_GATE, 2, 0);

	pwrcal_writel(QCH_CTRL_LH_AXI_P_MIF0, 0x003F0000);
	pwrcal_writel(QCH_CTRL_LH_AXI_P_MIF1, 0x003F0000);
	pwrcal_writel(QCH_CTRL_LH_AXI_P_MIF2, 0x003F0000);
	pwrcal_writel(QCH_CTRL_LH_AXI_P_MIF3, 0x003F0000);

	vclk_enable(VCLK(p1_bus3_pll));

	if (mif_pll_rate && table->switch_src_gate)
		pwrcal_gate_enable(table->switch_src_gate);

	if (mif_pll_rate && table->switch_src_usermux)
		if (pwrcal_mux_set_src(table->switch_src_usermux, 1))
			goto errorout;

	if (table->trans_pre)
		table->trans_pre(rate_from, rate_switch);

	/*
	STEP 1. MIF_PLL -> SWITCHING PLL
		1-1. set other clock node. (prev)
		1-2. DREX control before switching.
		1-3. PSCDC run.
		1-4. DREX control after switching.
		1-5. set other clock node (post)
	*/

	/* 1-1 */
	if (mif_trans_div(lv_from, lv_switch, table, TRANS_HIGH))
		goto errorout;
	if (mif_trans_mux(lv_from, lv_switch, table, TRANS_DIFF))
		goto errorout;

	/* 1-2 */
	if (table->switch_pre)
		table->switch_pre(rate_from, rate_switch);
	if (trial.error)
		return trial.error;

	/* 1-3 */
	rate_sci = rate_table_aclk_ccore_800[lv_switch].rate;
	rate_smc = rate_switch / 2000;
	mux_value = rate_table_aclk_ccore_800[lv_switch].mux;
	div_value = rate_table_aclk_ccore_800[lv_switch].div;
	mux_switch = (rate_switch >= 936000) ? 3 : 0;
	if (mif_pll_rate)
		pscdc_trans(rate_sci, rate_smc, mux_switch, 0, 1, 1, 1, mux_value, div_value, 1, 1);
	else
		pscdc_trans(rate_sci, rate_smc, mux_switch, 0, 0, 1, 1, mux_value, div_value, 1, 1);

	switching_mode = true;

	/* 1-4 */
	if (trial.error)
		return trial.error;
	if (table->switch_post)
		table->switch_post(rate_from, rate_switch);

	/* 1-5 */
	if (mif_trans_div(lv_from, lv_switch, table, TRANS_LOW))
		goto errorout;

	if (!mif_pll_rate)
		vclk_disable(VCLK(p1_bus3_pll));

	pwrcal_pll_disable(CLK(MIF_PLL));

	if (rate_from > BUS3_PLL_ENABLE_THRESHOLD)
		vclk_disable(VCLK(p1_bus3_pll));

	return 0;

errorout:
	return -1;
}

static int pscdc_trasition(unsigned int rate_switch, unsigned int rate_to, struct dfs_table *table)
{
	int lv_to, lv_switch;
	unsigned int rate_sci, rate_smc;	/* unit size : MHZ */
	unsigned int mux_value, div_value;
	unsigned int mif_pll_rate = 0;

	if (!switching_mode) {
		pr_err("DVFS_MIF doesn't use switching clock.\n");
		goto errorout;
	}

	lv_switch = dfs_get_lv(rate_switch) - 1;
	if (lv_switch < 0) {
		pr_err("(%s) lv_switch(%d) rate_switch(%dKhz) is invalid\n", __func__, lv_switch, rate_switch);
		goto errorout;
	}
	lv_to = dfs_get_lv(rate_to);
	if (lv_to < 0) {
		pr_err("(%s) lv_to(%d) rate_to(%dKhz) is invalid\n", __func__, lv_to, rate_to);
		goto errorout;
	}

	if (rate_switch == MIF_SWITCH_FREQ_HIGH && !(get_value(table, lv_to, 1))) {
		pr_err("(%s) DVFS_MIF can't change to lv(%d)\n", __func__, lv_to);
		goto errorout;
	}

	if (rate_to > BUS3_PLL_ENABLE_THRESHOLD)
		vclk_enable(VCLK(p1_bus3_pll));

	mif_pll_rate = get_value(table, lv_to, 1);
	if (!mif_pll_rate)
		vclk_enable(VCLK(p1_bus3_pll));
	/*
	STEP 2. PLL transition
	*/
	if (mif_trans_pll(lv_switch, lv_to, table, TRANS_FORCE))
		goto errorout;

	/*
	STEP 3. SWITCHING->MIF_PLL
		3-1. set other clock node.
		3-2. DREX control before switching.
		3-3. PSCDC run.
		3-4. DREX control after switching.
	*/
	/* 3-1 */
	if (mif_trans_div(lv_switch, lv_to, table, TRANS_HIGH))
		goto errorout;
	if (mif_trans_mux(lv_switch, lv_to, table, TRANS_DIFF))
		goto errorout;

	/* 3-2 */
	if (table->switch_pre)
		table->switch_pre(rate_switch, rate_to);
	if (trial.error)
		return trial.error;

	/* 3-3 */
	mux_value = rate_table_aclk_ccore_800[lv_to].mux;
	div_value = rate_table_aclk_ccore_800[lv_to].div;
	rate_sci = rate_table_aclk_ccore_800[lv_to].sci_ratio;
	rate_smc = rate_table_aclk_ccore_800[lv_to].smc_ratio;
	if (mif_pll_rate)
		pscdc_trans(rate_sci, rate_smc, 0, 0, 1, 1, 0, mux_value, div_value, 1, 1);
	else
		pscdc_trans(rate_sci, rate_smc, 3, 0, 0, 1, 1, mux_value, div_value, 1, 1);

	switching_mode = false;

	/* 3-4 */
	if (trial.error)
		return trial.error;
	if (table->switch_post)
		table->switch_post(rate_switch, rate_to);

	/* 3-5 */
	if (mif_trans_div(lv_switch, lv_to, table, TRANS_LOW))
		goto errorout;

	if (table->trans_post)
		table->trans_post(rate_switch, rate_to);

	pwrcal_writel(QCH_CTRL_LH_AXI_P_MIF0, 0x003F1001);
	pwrcal_writel(QCH_CTRL_LH_AXI_P_MIF1, 0x003F1001);
	pwrcal_writel(QCH_CTRL_LH_AXI_P_MIF2, 0x003F1001);
	pwrcal_writel(QCH_CTRL_LH_AXI_P_MIF3, 0x003F1001);

	if (mif_pll_rate && table->switch_src_usermux)
		if (pwrcal_mux_set_src(table->switch_src_usermux, 0))
			goto errorout;

	if (mif_pll_rate && table->switch_src_gate)
		pwrcal_gate_disable(table->switch_src_gate);

	vclk_disable(VCLK(p1_bus3_pll));

	return 0;

errorout:
	return -1;
}

#define DEVFREQ_MIF_DIFF_FREQ 962000
static u32 sw_volt_table[2];

struct exynos_devfreq_data {
	u32 old_freq, new_freq, switch_freq, new_idx;
	u32 old_volt;
	u32 new_volt;
	u32 switch_volt;
};

static int exynos8890_devfreq_mif_get_switch_voltage(u32 cur_freq, u32 new_freq,
						struct exynos_devfreq_data *data)
{
	/* if switching PLL is CMOS I/O mode level, it should be add a voltage offset */
	if (cur_freq <= DEVFREQ_MIF_CMOS_FREQ || new_freq <= DEVFREQ_MIF_CMOS_FREQ) {
		data->switch_volt = sw_volt_table[1] + SWITCH_CMOS_VOLT_OFFSET;
		goto out;
	}

	if (cur_freq > DEVFREQ_MIF_DIFF_FREQ && new_freq > DEVFREQ_MIF_DIFF_FREQ) {
		data->switch_volt = 0;
		goto out;
	}

	if (cur_freq >= new_freq)
		data->switch_volt = data->old_volt;
	else if (cur_freq < new_freq)
		data->switch_volt = data->new_volt;

out:
	//pr_info("Selected switching voltage: %uuV\n", data->switch_volt);
	return 0;
}
