/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Replay the Samsung MIF callbacks using logical SFRs and in-memory clocks.
 * The original Linux port uses a 64 KiB logical stride between SMC banks.
 * Do not use these numbers for MMIO. No mapping or writes to DRAM hardware.
 */
#define MIF_N 36
#define MIF_ROWS 12
#define MIF_OPPS 10

static const char * const mif_names[] = {
	"MIF_PLL",
	"MIF0_MUX_PCLK_MIF",
	"MIF1_MUX_PCLK_MIF",
	"MIF2_MUX_PCLK_MIF",
	"MIF3_MUX_PCLK_MIF",
	"MIF0_MUX_SCLK_HPM_MIF",
	"MIF1_MUX_SCLK_HPM_MIF",
	"MIF2_MUX_SCLK_HPM_MIF",
	"MIF3_MUX_SCLK_HPM_MIF",
	"TOP_MUX_ACLK_CCORE_528",
	"TOP_MUX_ACLK_CCORE_264",
	"TOP_MUX_ACLK_CCORE_132",
	"TOP_MUX_PCLK_CCORE_66",
	"TOP_MUX_ACLK_CCORE_G3D_800",
	"MIF0_DIV_PCLK_MIF",
	"MIF1_DIV_PCLK_MIF",
	"MIF2_DIV_PCLK_MIF",
	"MIF3_DIV_PCLK_MIF",
	"MIF0_DIV_SCLK_HPM_MIF",
	"MIF1_DIV_SCLK_HPM_MIF",
	"MIF2_DIV_SCLK_HPM_MIF",
	"MIF3_DIV_SCLK_HPM_MIF",
	"TOP_DIV_ACLK_CCORE_528",
	"TOP_DIV_ACLK_CCORE_264",
	"TOP_DIV_ACLK_CCORE_132",
	"TOP_DIV_PCLK_CCORE_66",
	"TOP_DIV_ACLK_CCORE_G3D_800",
	"MIF0_MUX_PCLK_SMC",
	"MIF1_MUX_PCLK_SMC",
	"MIF2_MUX_PCLK_SMC",
	"MIF3_MUX_PCLK_SMC",
	"MIF0_DIV_PCLK_SMC",
	"MIF1_DIV_PCLK_SMC",
	"MIF2_DIV_PCLK_SMC",
	"MIF3_DIV_PCLK_SMC",
	"BUS3_PLL",
};

static struct {
	u32 id, value;
} shadow[384];

static struct {
	int error, completed, training_waits, bus3_refs;
	unsigned int records, writes, updates, bank, target;
	u32 ccore_div, int_req, uv, target_uv, mr14, mr22;
	bool high_vth, samsung318_timing;
} trial;

static void record_mr_command(u32 addr, u32 value);
static bool mif_live;
static void __iomem *mif_register(u32 id);
static void mif_live_trigger_pscdc(u32 ctrl);
static int mif_live_bus3_preflight(void);
static int mif_live_voltage(u32 uv);
static int mif_live_vth(bool high);
struct pwrcal_clk;
static int mif_live_clock(struct pwrcal_clk *c, u32 val);

static void pwrcal_writel(void *addr, u32 value)
{
	unsigned int i;
	u32 id = (unsigned long)addr;

	if (trial.error)
		return;
	if (mif_live) {
		void __iomem *reg = mif_register(id);

		if (reg)
			writel(value, reg);
		else
			trial.error = -EINVAL;
		return;
	}
	if (!IS_ALIGNED(id, 4) || !id) {
		trial.error = -EINVAL;
		return;
	}
	for (i = 0; i < trial.records; i++)
		if (shadow[i].id == id)
			break;
	if (i == ARRAY_SIZE(shadow)) {
		trial.error = -ENOSPC;
		return;
	}
	if (i == trial.records)
		trial.records++;
	shadow[i].id = id;
	shadow[i].value = value;
	record_mr_command(id, value);
	trial.writes++;
}

static u32 pwrcal_readl(void *addr)
{
	int i;

	if (mif_live) {
		void __iomem *reg = mif_register((unsigned long)addr);

		if (reg)
			return readl(reg);
		trial.error = -EINVAL;
		return 0;
	}
	for (i = 0; i < trial.records; i++)
		if (shadow[i].id == (unsigned long)addr)
			return shadow[i].value;
	/* A cold replay starts with an empty synthetic register bank. */
	return 0;
}

static int mif_wait_training(int n);
#include "samsung-dram.h"

static void record_mr_command(u32 addr, u32 value)
{
	unsigned int i, mr;
	u32 bank, row, payload, expected;

	if (value != 0x10)
		return;
	if (addr == (unsigned long)MprMrCtl) {
		mr = (pwrcal_readl(ModeRegAddr) >> 20) & 0x3f;
		if (mr != DRAM_MR14 && mr != DRAM_MR22)
			return;
		bank = !trial.completed;
		row = bank ? trial.bank : trial.target;
		payload = pwrcal_readl(ModeRegWrData);
		if (mr == DRAM_MR14) {
			expected = g_dram_dfs_table[row].DirectCmd_MR14;
			trial.mr14++;
		} else {
			expected = g_dram_dfs_table[row].DirectCmd_MR22;
			trial.mr22++;
		}
		if (payload != expected)
			trial.error = -EBADMSG;
		return;
	}
	for (i = 0; i < PHY_CH_ALL; i++) {
		unsigned long base = SMC0_BASE + i * 0x10000;

		if (addr == base + 4 &&
		    ((pwrcal_readl((void *)base) >> 20) & 0x3f) == DRAM_MR14)
			trial.mr14++;
	}
}

static int mif_wait_training(int n)
{
	void *id = SMC_TrnStatus_CH0 + n * 0x10000;
	u32 state;

	if (trial.error)
		return trial.error;
	if (mif_live) {
		void __iomem *reg = mif_register((unsigned long)id);

		if (!reg)
			return trial.error = -EINVAL;
		return trial.error = readl_poll_timeout_atomic(reg, state,
							      state == 0 || state == 8, 1, 1000);
	}
	state = pwrcal_readl(id);

	trial.training_waits++;
	if (state && state != 8)
		trial.error = -ETIMEDOUT;
	return trial.error;
}

static void pwrcal_setbit(void *addr, unsigned int shift, unsigned int value)
{
	u32 prev = pwrcal_readl(addr);

	pwrcal_writel(addr, (prev & ~BIT(shift)) | (value << shift));
}

static unsigned int pwrcal_getf(void *addr, u32 shift, u32 mask)
{
	return (pwrcal_readl(addr) >> shift) & mask;
}

static void mif_wait_pscdc(void)
{
	u32 bank = !trial.completed;
	u32 idx = bank ? trial.bank : trial.target;
	u32 value = pwrcal_readl(PSCDC_CTRL0);
	u32 first = pwrcal_readl(PSCDC_SCI_FIFO_CLK_CON0);
	u32 second = pwrcal_readl(PSCDC_SCI_FIFO_CLK_CON1);
	int i;

	if (trial.error)
		return;
	if (trial.completed >= 2 || value != 0xc0000000 ||
	    pwrcal_readl(DMC_MISC_CON0) != 0x1200000 ||
	    pwrcal_readl(bank ? DramTiming0_1 : DramTiming0_0) !=
		    g_smc_dfs_table[idx].DramTiming0 ||
	    trial.training_waits != 4 * (1 + trial.completed) ||
	    trial.bus3_refs <= 0 || (first ^ second) >> 16 != 1 ||
	    trial.int_req < int_min_table[trial.target] ||
	    (!bank && (trial.uv < trial.target_uv ||
		       (mif_levels[idx] >= DEVFREQ_MIF_BUCK_CTRL && !trial.high_vth))))
		trial.error = -EPROTO;

	for (i = 0; i < 4; i++)
		if (pwrcal_readl(DMC_MISC_CON1_CH0 + i * 0x10000) != bank ||
		    pwrcal_readl(PSCDC_CTRL_MIF0 + i * 0x10000) != 1 ||
		    pwrcal_readl(QCH_CTRL_LH_AXI_P_MIF0 + i * 0x10000) != 0x003f0000)
			trial.error = -EPROTO;

	if (trial.error)
		return;
	trial.ccore_div = ((first & BIT(16)) ? first : second) & 15;
	pwrcal_writel(CLK_CON_DIV_ACLK_CCORE_800, trial.ccore_div);
	pwrcal_writel(PSCDC_CTRL0, 0);
	trial.completed++;
}

enum { TRANS_HIGH, TRANS_LOW, TRANS_DIFF, TRANS_FORCE };
enum kind { MIF_MUX, MIF_DIV, MIF_OSC, MIF_GATE };
struct pwrcal_clk {
	const char *name;
	enum kind kind;
	u32 val;
};

struct dfs_table {
	unsigned int num_of_members;
	struct pwrcal_clk *members[MIF_N + 1];
	struct pwrcal_clk *switch_src_gate, *switch_src_usermux;
	void (*trans_pre)(unsigned int, unsigned int);
	void (*trans_post)(unsigned int, unsigned int);
	void (*switch_pre)(unsigned int, unsigned int);
	void (*switch_post)(unsigned int, unsigned int);
};

static struct pwrcal_clk cells[MIF_N + 1], sw_gate, sw_mux;
static u32 matrix[MIF_ROWS][MIF_N];

#define get_value(tbl, lv, col) matrix[lv][(col) - 1]
#define is_pll(c) ((c)->kind == MIF_OSC)
#define is_mux(c) ((c)->kind == MIF_MUX)
#define is_div(c) ((c)->kind == MIF_DIV)
#define pwrcal_div_get_ratio(c) ((c)->val + 1)
#define pwrcal_mux_get_src(c) ((c)->val)
#define pwrcal_pll_get_rate(c) ((c)->val * 1000ULL)
#define pwrcal_pll_is_enabled(c) (!!(c)->val)
#define CLK_MIF_PLL (&cells[1])
#define CLK(x) CLK_##x
#define VCLK(x) (&trial.bus3_refs)
#define vclk_enable(ref) (++*(ref))
#define vclk_disable(ref) (--*(ref))

static int record_clock(struct pwrcal_clk *c, u32 value)
{
	if (trial.error)
		return trial.error;
	if (mif_live) {
		int ret = mif_live_clock(c, value);

		if (ret)
			return trial.error = ret;
	}
	c->val = value;
	trial.updates++;
	return 0;
}

#define pwrcal_gate_enable(c) record_clock(c, 1)
#define pwrcal_gate_disable(c) record_clock(c, 0)
#define pwrcal_div_set_ratio(c, r) record_clock(c, (r) - 1)
#define pwrcal_mux_set_src(c, s) record_clock(c, s)
#define pwrcal_pll_disable(c) record_clock(c, 0)
#define pwrcal_pll_set_rate(c, r) record_clock(c, (r) / 1000)
#define pwrcal_pll_enable(c) ((c)->val ? 0 : -EINVAL)

#include "samsung-pscdc.h"

static struct dfs_table dfsmif_table = {
	.num_of_members = ARRAY_SIZE(cells),
	.switch_src_gate = &sw_gate,
	.switch_src_usermux = &sw_mux,
	.trans_pre = dfsmif_trans_pre,
	.trans_post = dfsmif_trans_post,
	.switch_pre = dfsmif_switch_pre,
	.switch_post = dfsmif_switch_post,
};

static int init_mif_tables(void)
{
	struct ect_view clk = rates, p = transitions, dram = timing_data;
	static u32 words[14 * num_of_dram_parameter];
	int i, j;

	if (!blob || asv.error || selected_rows != 14 || pscdc_rows != MIF_ROWS)
		return -EINVAL;
	for (i = 0; i < MIF_N; i++) {
		struct pwrcal_clk *c = &cells[i + 1];

		c->name = mif_names[i];
		c->kind = strstr(c->name, "_DIV_") ? MIF_DIV :
			  strstr(c->name, "_MUX_") ? MIF_MUX : MIF_OSC;
		dfsmif_table.members[i + 1] = c;
	}
	for (i = 0; i < MIF_ROWS; i++) {
		struct aclk_ccore_800_table *r = &rate_table_aclk_ccore_800[i];

		mif_freq_to_level[i] = mif_levels[i] * 1000ULL;
		if (!word(&p, &r->rate) || !word(&p, &r->mux) || !word(&p, &r->div) ||
		    !word(&p, &r->sci_ratio) || !word(&p, &r->smc_ratio) ||
		    r->mux > 7 || r->div > 15 || r->sci_ratio > U16_MAX ||
		    r->smc_ratio > U16_MAX || r->rate > U16_MAX)
			return -ERANGE;
		for (j = 0; j < MIF_N; j++) {
			u32 *val = &matrix[i][j];

			if (!mif_labels[j] || strcmp(mif_names[j], mif_labels[j]) ||
			    !word(&clk, val) ||
			    (is_mux(&cells[j + 1]) && *val > 7) ||
			    (is_div(&cells[j + 1]) && *val > 15))
				return -EINVAL;
		}
		if (i && !sw_volt_table[0] && mif_levels[i] < DEVFREQ_MIF_SWITCH_FREQ_HI)
			sw_volt_table[0] = asv.mif[i - 1];
		if (i && !sw_volt_table[1] && mif_levels[i] < DEVFREQ_MIF_SWITCH_FREQ)
			sw_volt_table[1] = asv.mif[i - 1];
	}
	for (i = 0; i < ARRAY_SIZE(words); i++)
		if (!word(&dram, &words[i]))
			return -EINVAL;
	dfs_dram_param_init(words);
	return 0;
}

/* The live backend uses the same voltage order as the shadow replay. */
static void replay_voltage(u32 uv)
{
	if (trial.error)
		return;
	if (!uv || uv % 6250)
		trial.error = -ERANGE;
	else if (mif_live && uv != trial.uv)
		trial.error = mif_live_voltage(uv);
	if (!trial.error)
		trial.uv = uv;
}

static int replay_vth(bool high)
{
	if (trial.error)
		return trial.error;
	if (trial.completed != (high ? 1 : 2) || trial.high_vth == high)
		return -EPROTO;
	if (mif_live) {
		int ret = mif_live_vth(high);

		if (ret)
			return ret;
	}
	trial.high_vth = high;
	return 0;
}

/* Samsung exynos8890_bus_mif.c and exynos-devfreq8890.c switch path. */
static int exynos8890_devfreq_mif_change_to_switch_freq(struct exynos_devfreq_data *data)
{
	if (pscdc_switch(data->old_freq, data->switch_freq, &dfsmif_table)) {
		return -EINVAL;
	}

	if (data->old_freq < DEVFREQ_MIF_BUCK_CTRL &&
		data->new_freq >= DEVFREQ_MIF_BUCK_CTRL) {
		return replay_vth(true);
	}

	return 0;
}

static int exynos8890_devfreq_mif_restore_from_switch_freq(struct exynos_devfreq_data *data)
{
	if (pscdc_trasition(data->switch_freq, data->new_freq, &dfsmif_table)) {
		return -EINVAL;
	}

	if (data->old_freq >= DEVFREQ_MIF_BUCK_CTRL &&
		data->new_freq < DEVFREQ_MIF_BUCK_CTRL) {
		return replay_vth(false);
	}

	return 0;
}

static int exynos8890_devfreq_mif_set_freq_prepare(struct exynos_devfreq_data *data)
{
	if (data->old_freq < data->new_freq)
		trial.int_req = int_min_table[data->new_idx];

	return 0;
}

static int exynos8890_devfreq_mif_set_freq_post(struct exynos_devfreq_data *data)
{
	if (data->old_freq > data->new_freq)
		trial.int_req = int_min_table[data->new_idx];

	return 0;
}

static int replay_devfreq(struct exynos_devfreq_data *data)
{
	u32 switch_volt = data->switch_volt;
	int ret;

	exynos8890_devfreq_mif_set_freq_prepare(data);
	if (switch_volt > data->old_volt)
		replay_voltage(switch_volt);
	if (trial.error)
		return trial.error;

	ret = exynos8890_devfreq_mif_change_to_switch_freq(data);
	if (ret || trial.error)
		return trial.error ?: ret;

	if (switch_volt && switch_volt < data->old_volt)
		replay_voltage(switch_volt);

	if (switch_volt < data->new_volt)
		replay_voltage(data->new_volt);
	if (trial.error)
		return trial.error;

	ret = exynos8890_devfreq_mif_restore_from_switch_freq(data);
	if (ret || trial.error)
		return trial.error ?: ret;

	if (switch_volt > data->new_volt)
		replay_voltage(data->new_volt);
	if (trial.error)
		return trial.error;

	return exynos8890_devfreq_mif_set_freq_post(data);
}

/* The lowest ECT voltage can be missing. The donor DTS value is used
 * only for the shadow replay, and never passed to a regulator.
 */
static u32 replay_mif_uv(unsigned int level)
{
	return asv.mif[level] ?: (level >= MIF_OPPS ? 875000 : 0);
}

static int replay_pair(int from, int to, struct exynos_devfreq_data *data, bool busy)
{
	u32 old = mif_levels[from], dest = mif_levels[to], hop;
	int i, ret;

	if (!replay_mif_uv(from) || !replay_mif_uv(to) || !sw_volt_table[1])
		return -ERANGE;
	exynos8890_devfreq_mif_get_switch_freq(old, dest, &hop);
	data->old_freq = old;
	data->new_freq = dest;
	data->new_idx = to;
	data->switch_freq = hop;
	data->old_volt = replay_mif_uv(from);
	data->new_volt = replay_mif_uv(to);
	exynos8890_devfreq_mif_get_switch_voltage(old, dest, data);
	memset(&trial, 0, sizeof(trial));
	trial.bus3_refs = (old > BUS3_PLL_ENABLE_THRESHOLD) + !matrix[from][0];
	trial.target = to;
	trial.high_vth = old >= DEVFREQ_MIF_BUCK_CTRL;
	trial.uv = data->old_volt;
	trial.target_uv = data->new_volt;
	trial.int_req = int_min_table[from];
	trial.bank = MIF_ROWS + (hop == DEVFREQ_MIF_SWITCH_FREQ);
	switching_mode = false;
	dfsmif_paraset = 0;
	sw_gate.val = !matrix[from][0];
	sw_mux.val = sw_gate.val;
	for (i = 0; i < MIF_N; i++)
		cells[i + 1].val = matrix[from][i];
	pwrcal_writel(CLK_CON_DIV_ACLK_CCORE_800, rate_table_aclk_ccore_800[from].div);

	if (busy)
		pwrcal_writel(SMC_TrnStatus_CH0, 1);
	ret = replay_devfreq(data);
	if (trial.error || ret || switching_mode || dfsmif_paraset ||
	    trial.high_vth != (dest >= DEVFREQ_MIF_BUCK_CTRL) ||
	    trial.uv != data->new_volt || trial.int_req != int_min_table[to] ||
	    trial.completed != 2 || trial.training_waits != 8 ||
	    trial.bus3_refs != (dest > BUS3_PLL_ENABLE_THRESHOLD) + !matrix[to][0] ||
	    trial.ccore_div != rate_table_aclk_ccore_800[to].div ||
	    sw_gate.val != !matrix[to][0] || sw_mux.val != sw_gate.val ||
	    pwrcal_readl(DMC_MISC_CON0) != 0x200000)
		return trial.error ?: -EINVAL;
	/* Each phase sets MR22 and either broadcasts MR14 or writes per rank. */
	if (trial.mr22 != 2 ||
	    trial.mr14 != (training.vref.num_of_level && training.vref.write.vref ? 16 : 2))
		return -EBADMSG;
	for (i = 0; i < MIF_N; i++)
		if (cells[i + 1].val != matrix[to][i])
			return -EILSEQ;
	for (i = 0; i < 4; i++)
		if (pwrcal_readl(QCH_CTRL_LH_AXI_P_MIF0 + i * 0x10000) != 0x003f1001)
			return -EIO;
	return 0;
}

static int replay_levels(char *buf, unsigned int levels)
{
	struct exynos_devfreq_data data;
	int i, j, ret, pass, count = 0, at = 0;

	guard(mutex)(&bus_lock);
	ret = init_mif_tables();
	if (ret)
		return sysfs_emit(buf, "tables error=%d\n", ret);
	memset(&training, 0, sizeof(training));
	for (pass = 0; pass < 2; pass++) {
		if (pass) {
			training.phy_offset.magic = PHY_OFFSET_CONFIG_MAGIC;
			training.vref.num_of_level = 14;
			training.vref.write.vref = 1;
			for (i = 0; i < PHY_CH_ALL; i++) {
				training.phy_offset.lock[i] = 64;
				training.phy_offset.gate[i][0] = 8;
				for (j = 0; j < 14; j++)
					training.vref.vref_write[i][j] = 10 + i + j;
			}
		}
		for (i = 0; i < levels; i++) {
			for (j = 0; j < levels; j++) {
				if (i == j)
					continue;
				ret = replay_pair(i, j, &data, false);
				if (ret)
					return sysfs_emit(buf, "%d->%d error=%d phase=%d ops=%u mr14=%u mr22=%u\n",
							  i, j, ret, trial.completed, trial.writes,
							  trial.mr14, trial.mr22);
				if (!i && !pass)
					at += sysfs_emit_at(buf, at,
							    "%u kHz row=%u uv=%u switch_uv=%u writes=%u clocks=%u\n",
							    mif_levels[j], trial.bank, data.new_volt,
							    data.switch_volt, trial.writes, trial.updates);
				count++;
			}
		}
	}
	/* A busy PHY must stop the first phase before PSCDC switches banks. */
	ret = replay_pair(0, 9, &data, true);
	if (ret != -ETIMEDOUT || trial.completed)
		return sysfs_emit(buf, "busy check error=%d phase=%d\n", ret, trial.completed);
	return at + sysfs_emit_at(buf, at, "simulated=%d busy=blocked live=0 training=synthetic donor_mr14_fallback=MR22\n", count);
}

static int replay_get(char *buf, const struct kernel_param *kp)
{
	return replay_levels(buf, MIF_OPPS);
}

static int all_mif_get(char *buf, const struct kernel_param *kp)
{
	return replay_levels(buf, MIF_ROWS);
}

static const struct kernel_param_ops all_mif_ops = { .get = all_mif_get };
module_param_cb(mif_all_levels, &all_mif_ops, NULL, 0400);

static const struct kernel_param_ops replay_ops = { .get = replay_get };
module_param_cb(mif_replay, &replay_ops, NULL, 0400);
