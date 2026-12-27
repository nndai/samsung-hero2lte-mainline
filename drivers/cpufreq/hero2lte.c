// SPDX-License-Identifier: GPL-2.0-only
/* SM-G935F rev 9 RAM test. CMU offsets follow Samsung S5E8890-cmusfr.h.
 * The Exynos8890 clock driver owns these registers. Only read them here.
 */
#include <linux/clk.h>
#include <linux/cpufreq.h>
#include <linux/energy_model.h>
#include <linux/iopoll.h>
#include <linux/mfd/samsung/s2mps16.h>
#include <linux/regmap.h>
#include <linux/io.h>
#include <linux/hero2lte-mif.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/regulator/consumer.h>

struct hero_cluster {
	void __iomem *cmu, *sysreg;
	struct clk *core, *primary, *pll, *mux, *user, *gate, *busdiv, *cnt, *pclk;
	unsigned int id, idx, transitions, first, nr_points;
	bool fault;
	struct regulator *supply;
	struct clk *dbg, *promise, *mngs_promise;
	struct cpufreq_frequency_table *table;
};

struct hero_dvfs {
	struct hero_cluster cluster[2];
	void __iomem *top;
	struct clk *mif;
	struct clk *bus;
	unsigned long mif_source_hz;
	bool attempted, limit_m1, mif_ready, full_bus;
};

static void report_clocks(struct hero_dvfs *d, int id)
{
	struct hero_cluster *c = &d->cluster[id];
	void __iomem *p = c->cmu;
	unsigned int off = id ? 0 : 4;
	u8 div[14] = {};
	int i;

	for (i = 0; i < (id ? 14 : 9); i++)
		div[i] = readl(p + 0x400 + i * 4) & 63;
	pr_info("CPU DVFS cl%d hz=%lu uv=%d pll=%08x mux=%x/%x/%x stat=%x/%x/%x div=%14ph\n",
		id, clk_get_rate(c->core), IS_ERR(c->supply) ?
		(int)PTR_ERR(c->supply) : regulator_get_voltage(c->supply),
		readl(p + 0x100), readl(p + 0x200), readl(p + 0x204), readl(p + 0x208),
		readl(p + 0x600), readl(p + 0x604), readl(p + 0x608), div);
	pr_info("CPU DVFS cl%d top mux=%x stat=%x div=%x gate=%x\n", id,
		readl(d->top + 0x380 + off), readl(d->top + 0x680 + off),
		readl(d->top + 0x4f0 + off), readl(d->top + 0x990 + off));
}

/* Measured on the rev9 handset with the 4.4 recovery kernel. */
static struct cpufreq_frequency_table points[2][17] = {
	{
		{ .frequency = 442000, .driver_data = 618750 },
		{ .frequency = 546000, .driver_data = 650000 },
		{ .frequency = 650000, .driver_data = 681250 },
		{ .frequency = 754000, .driver_data = 712500 },
		{ .frequency = 858000, .driver_data = 750000 },
		{ .frequency = 962000, .driver_data = 781250 },
		{ .frequency = 1066000, .driver_data = 818750 },
		{ .frequency = 1170000, .driver_data = 856250 },
		{ .frequency = 1274000, .driver_data = 900000 },
		{ .frequency = 1378000, .driver_data = 943750 },
		{ .frequency = 1482000, .driver_data = 987500 },
		{ .frequency = 1586000, .driver_data = 1031250 },
		{ .frequency = CPUFREQ_TABLE_END },
	}, {
		{ .frequency = 728000, .driver_data = 693750 },
		{ .frequency = 832000, .driver_data = 718750 },
		{ .frequency = 936000, .driver_data = 743750 },
		{ .frequency = 1040000, .driver_data = 768750 },
		{ .frequency = 1144000, .driver_data = 787500 },
		{ .frequency = 1248000, .driver_data = 812500 },
		{ .frequency = 1352000, .driver_data = 837500 },
		{ .frequency = 1456000, .driver_data = 862500 },
		{ .frequency = 1560000, .driver_data = 887500 },
		{ .frequency = 1664000, .driver_data = 925000 },
		{ .frequency = 1768000, .driver_data = 950000 },
		{ .frequency = 1872000, .driver_data = 981250 },
		{ .frequency = 1976000, .driver_data = 1006250 },
		{ .frequency = 2080000, .driver_data = 1031250 },
		{ .frequency = 2184000, .driver_data = 1062500 },
		{ .frequency = 2288000, .driver_data = 1093750 },
		{ .frequency = CPUFREQ_TABLE_END },
	}
};

static const unsigned int count[2] = { 12, 16 };

static struct hero_dvfs *active;
static DEFINE_MUTEX(transition_lock);
static DEFINE_MUTEX(start_lock);

static int supply_uv(struct hero_cluster *c)
{
	struct regmap *map = regulator_get_regmap(c->supply);
	unsigned int val, reg, mask;

	if (IS_ERR_OR_NULL(map) ||
	    regulator_get_hardware_vsel_register(c->supply, &reg, &mask) ||
	    reg != (c->id ? S2MPS16_REG_B2CTRL2 : S2MPS16_REG_B3CTRL2) ||
	    mask != 0xff || regmap_read_bypassed(map, reg, &val))
		return -EIO;
	return 300000 + 6250 * val;
}

/*
 * The verified rev9 LDO7_DVS encoding is 0xde: tracking enabled,
 * delta 100 mV. All qualified voltages stay below the Samsung
 * 1.25 V SRAM limit with that delta, so keep tracking engaged.
 */
static bool mngs_tracking_ok(struct hero_cluster *c, unsigned int uv)
{
	struct regmap *map = regulator_get_regmap(c->supply);
	unsigned int value;

	return uv <= 1150000 && !IS_ERR_OR_NULL(map) &&
	       !regmap_read_bypassed(map, S2MPS16_REG_LDO7_DVS, &value) &&
	       value == 0xde;
}

static int mngs_set_ema(struct hero_cluster *c, unsigned int uv)
{
	u32 ema = uv >= 900000 ? 0x001091b9 : 0x001095b9;

	writel(ema, c->sysreg + 0x314);
	writel(0, c->sysreg + 0x1040);
	if (readl(c->sysreg + 0x314) != ema || readl(c->sysreg + 0x1040))
		return -EIO;
	return 0;
}

/* transition_lock protects the raw voltage supplied by hero_target(). */
static int set_uv(struct hero_cluster *c, unsigned int old_uv, unsigned int uv)
{
	int ret;

	if (c->sysreg) {
		if (!mngs_tracking_ok(c, uv))
			return -EIO;
		/* Samsung changes EMA before lowering V, after raising V. */
		if (uv < old_uv && mngs_set_ema(c, uv))
			return -EIO;
	}
	ret = regulator_set_voltage(c->supply, uv, uv);

	if (ret)
		return ret;
	/* Largest difference is 412.5 mV, ramp is 12000 uV/us. */
	usleep_range(50, 100);
	/* check_boot() validates the conversion against the regulator.
	 * Keep the uncached selector readback after every change. A second
	 * query for the same selector adds a full PMIC transaction.
	 */
	if (supply_uv(c) != uv)
		return -EIO;
	if (c->sysreg && (!mngs_tracking_ok(c, uv) ||
			 (uv > old_uv && mngs_set_ema(c, uv))))
		return -EIO;
	return 0;
}

static int select_source(struct hero_cluster *c, bool alternate)
{
	struct clk *parent = alternate ? c->user : c->primary;
	u32 status;
	int ret;

	ret = clk_set_parent(c->mux, parent);
	if (ret)
		return ret;
	return readl_poll_timeout(c->cmu + 0x608, status,
				  (status & 0x3000) == (alternate ? 0x2000 : 0x1000),
				  1, 1000);
}

static int set_child_div(struct hero_cluster *c, struct clk *clk, u32 offset,
			 unsigned int ratio)
{
	u32 status;
	int ret = clk_set_rate(clk, DIV_ROUND_UP(clk_get_rate(c->core), ratio));

	if (ret)
		return ret;
	return readl_poll_timeout(c->cmu + offset, status,
				  (status & (BIT(25) | (offset == 0x424 ? 63 : 15))) ==
				  ratio - 1, 1, 1000);
}

static bool mif_source_ok(struct hero_dvfs *d, unsigned long hz)
{
	if (clk_get_rate(d->bus) != 1056000000UL)
		return false;
	if (hero2lte_mif_uses_bus3(hz))
		return hero2lte_mif_bus3_ok(d->top, hz);
	return hero2lte_mif_has_pll(hz) && clk_get_rate(d->mif) == hz;
}

static bool buses_ok(struct hero_dvfs *d)
{
	/* MIF0 PLL 3588 MHz corresponds to ECT MIF 1794 MHz. */
	return mif_source_ok(d, d->mif_source_hz ?: HERO2LTE_MIF_BOOT_PLL);
}

/*
 * Both CPU policies share transition_lock. The RAM trial checks its
 * conservative cluster ceilings against the vendor ECT.
 */
int hero2lte_mif_transition(unsigned long from_hz, unsigned long to_hz,
			    int (*switch_mif)(void *), void *data)
{
	struct hero_dvfs *d;
	int i, ret;

	if (!switch_mif ||
	    (!hero2lte_mif_has_pll(to_hz) && !hero2lte_mif_uses_bus3(to_hz)))
		return -EINVAL;
	guard(mutex)(&transition_lock);
	d = READ_ONCE(active);
	if (!d || !smp_load_acquire(&d->mif_ready))
		return -ENODEV;
	if (!buses_ok(d) || (d->mif_source_hz ?: HERO2LTE_MIF_BOOT_PLL) != from_hz ||
	    d->cluster[0].fault || d->cluster[1].fault)
		return -EIO;
	for (i = 0; i < ARRAY_SIZE(d->cluster); i++)
		if (clk_get_rate(d->cluster[i].core) >
		    hero2lte_mif_limit(to_hz, i, d->full_bus) * 1000UL)
			return -EBUSY;

	if (d->full_bus) {
		if (!IS_BUILTIN(CONFIG_EXYNOS8890_HERO2LTE_INT))
			return -ENODEV;
		ret = hero2lte_int_guard_mif(hero2lte_mif_uses_bus3(to_hz), switch_mif, data);
	} else {
		ret = switch_mif(data);
	}
	if (ret)
		return ret;
	/* The provider also verifies the four channel muxes and timings. */
	if (!mif_source_ok(d, to_hz))
		return -EIO;
	d->mif_source_hz = to_hz;
	return 0;
}
EXPORT_SYMBOL_GPL(hero2lte_mif_transition);

/* ECT dvfs_little uses zero-based divider fields. Keep the existing
 * conservative PROMISE /4 at 858 MHz, including the 1056 MHz bus hop.
 */
static unsigned int apollo_pclk_div(unsigned int idx)
{
	if (idx == 11)
		return 10;
	return idx >= 8 ? 9 : 8;
}

static unsigned int apollo_promise_div(unsigned int idx)
{
	return idx >= 9 ? 5 : 4;
}

static int apollo_dividers(struct hero_cluster *c, unsigned int idx)
{
	unsigned int pclk = apollo_pclk_div(idx);

	if (set_child_div(c, c->dbg, 0x40c, pclk) ||
	    set_child_div(c, c->pclk, 0x410, pclk) ||
	    set_child_div(c, c->promise, 0x41c, apollo_promise_div(idx)))
		return -EIO;
	return 0;
}

/* Zero-based PCLK, CNTCLK and PROMISE fields from ECT dvfs_big. */
static const u8 mngs_dividers[][3] = {
	{ 5, 5, 2 }, { 5, 6, 2 }, { 6, 6, 2 }, { 6, 7, 3 },
	{ 7, 7, 3 }, { 7, 7, 3 }, { 7, 7, 3 }, { 7, 7, 4 },
	{ 7, 7, 4 }, { 7, 7, 4 }, { 7, 7, 5 }, { 7, 7, 5 },
	{ 7, 7, 5 }, { 7, 7, 6 }, { 7, 7, 6 }, { 7, 7, 6 },
};

static int set_mngs_dividers(struct hero_cluster *c, unsigned int idx)
{
	const u8 *div = mngs_dividers[idx];

	if (set_child_div(c, c->pclk, 0x424, div[0] + 1) ||
	    set_child_div(c, c->cnt, 0x428, div[1] + 1) ||
	    set_child_div(c, c->mngs_promise, 0x430, div[2] + 1))
		return -EIO;
	return 0;
}

static bool clock_ok(struct hero_cluster *c, unsigned int idx)
{
	static const u32 pll[2][16] = {
		{ 0xa0cc0302, 0xa07e0301, 0xa0960301, 0xa0ae0301,
		  0xa0c60301, 0xa0de0301, 0xa07b0300, 0xa0870300,
		  0xa0930300, 0xa09f0300, 0xa0ab0300, 0xa0b70300 },
		{ 0xa1500302, 0xa0c00301, 0xa0d80301, 0xa0f00301,
		  0xa1080301, 0xa1200301, 0xa1380301, 0xa1500301,
		  0xa1680301, 0xa0c00300, 0xa0cc0300, 0xa0d80300,
		  0xa0e40300, 0xa0f00300, 0xa0fc0300, 0xa1080300 }
	};
	unsigned long hz = points[c->id][idx].frequency * 1000UL;

	if (c->promise &&
	    ((readl(c->cmu + 0x40c) & (BIT(25) | 15)) != apollo_pclk_div(idx) - 1 ||
	     (readl(c->cmu + 0x410) & (BIT(25) | 15)) != apollo_pclk_div(idx) - 1 ||
	     (readl(c->cmu + 0x41c) & (BIT(25) | 7)) != apollo_promise_div(idx) - 1))
		return false;

	if (c->mngs_promise &&
	    (readl(c->cmu + 0x430) & (BIT(25) | 7)) != mngs_dividers[idx][2])
		return false;
	return readl(c->cmu + 0x100) == pll[c->id][idx] &&
	       (readl(c->cmu + 0x600) & 0x3000) == 0x2000 &&
	       (readl(c->cmu + 0x608) & 0x3000) == 0x1000 &&
	       clk_get_rate(c->pll) == hz && clk_get_rate(c->core) == hz &&
	       (!c->id ||
		((readl(c->cmu + 0x428) & (BIT(25) | 15)) == mngs_dividers[idx][1] &&
		 (readl(c->cmu + 0x424) & (BIT(25) | 63)) == mngs_dividers[idx][0]));
}

/* Keep the temporary source alive throughout the trial, including errors.
 * The alternate clock is slower than the higher point and is selected
 * only while the higher voltage is verified. Never lower V on a fault.
 */
static int change_clock(struct hero_cluster *c, unsigned int idx,
			const char **stage)
{
	unsigned long hz = points[c->id][idx].frequency * 1000UL;
	u32 status;

	*stage = "alternate-precheck";
	if (clk_get_rate(c->user) != (c->id ? 528000000 : 1056000000) ||
	    (readl(c->cmu + 0x604) & 0x3000) != 0x2000)
		return -EIO;
	*stage = "dividers-before-switch";
	if (c->id && !c->mngs_promise &&
	    (set_child_div(c, c->cnt, 0x428, 7) ||
	     set_child_div(c, c->pclk, 0x424, 7)))
		return -EIO;
	if (c->mngs_promise && idx > c->idx && set_mngs_dividers(c, idx))
		return -EIO;
	/* Slow the children before raising the parent, speed them up last. */
	if (c->promise && idx > c->idx && apollo_dividers(c, idx))
		return -EIO;
	*stage = "select-alternate";
	if (select_source(c, true))
		return -EIO;
	*stage = "verify-alternate-rate";
	if (clk_get_rate(c->core) != clk_get_rate(c->user))
		return -EIO;
	*stage = "program-pll";
	if (clk_set_rate(c->pll, hz) || clk_get_rate(c->pll) != hz ||
	    readl_poll_timeout(c->cmu + 0x100, status, status & BIT(29), 1, 1000))
		return -EIO;
	*stage = "select-pll";
	if (select_source(c, false))
		return -EIO;
	*stage = "dividers-after-switch";
	if (c->id && !c->mngs_promise &&
	    ((!idx && set_child_div(c, c->cnt, 0x428, 6)) ||
	     (idx != 2 && set_child_div(c, c->pclk, 0x424, 6))))
		return -EIO;
	if (c->mngs_promise && idx < c->idx && set_mngs_dividers(c, idx))
		return -EIO;
	if (c->promise && idx < c->idx && apollo_dividers(c, idx))
		return -EIO;
	*stage = "verify-final-clock";
	return clock_ok(c, idx) ? 0 : -EIO;
}

static int hero_target(struct cpufreq_policy *policy, unsigned int idx)
{
	struct hero_cluster *c = policy->driver_data;
	struct cpufreq_frequency_table *table = points[c->id];
	unsigned int old_uv, new_uv, switch_uv;
	const char *stage = "precheck";
	bool first_fault;
	int actual_uv;

	guard(mutex)(&transition_lock);
	if (idx >= c->nr_points)
		return -EINVAL;
	idx += c->first;
	if (table[idx].frequency > hero2lte_mif_limit(active->mif_source_hz, c->id,
						      active->full_bus))
		return -EBUSY;
	/* After a fault, only accept requests that reduce frequency from a
	 * known hardware state. Leave the other policy available.
	 */
	if (c->fault && idx > c->idx)
		return -EIO;
	if (idx == c->idx)
		return 0;
	old_uv = table[c->idx].driver_data;
	new_uv = table[idx].driver_data;
	switch_uv = max(old_uv, new_uv);
	/* APOLLO's alternate source is 1056 MHz. Retain the measured
	 * 1066 MHz voltage during the switch even between lower points.
	 */
	if (!c->id)
		switch_uv = max(switch_uv, 818750U);
	actual_uv = supply_uv(c);
	if (!buses_ok(active) || !clock_ok(c, c->idx) || actual_uv < 0 ||
	    (c->fault ? (unsigned int)actual_uv < old_uv : (unsigned int)actual_uv != old_uv))
		goto fault;
	if (c->fault)
		switch_uv = max(switch_uv, (unsigned int)actual_uv);
	stage = "raise-supply";
	if (switch_uv > (unsigned int)actual_uv && set_uv(c, actual_uv, switch_uv))
		goto fault;
	if (change_clock(c, idx, &stage))
		goto fault;
	/* The PLL already changed even if reducing the voltage then fails. */
	c->idx = idx;
	stage = "lower-supply";
	/* Recheck the intermediate voltage after changing the PLL. */
	if (switch_uv > new_uv &&
	    (supply_uv(c) != switch_uv || set_uv(c, switch_uv, new_uv)))
		goto fault;
	c->transitions++;
	return 0;
fault:
	first_fault = !c->fault;
	c->fault = true;
	/*
	 * If the PLL or a divider failed mid-transition, the known OPP may
	 * no longer describe the hardware. Try the checked alternate clock
	 * only if its voltage is already present and it reduces the rate.
	 */
	if (!clock_ok(c, c->idx) && buses_ok(active) &&
	    clk_get_rate(c->user) == (c->id ? 528000000UL : 1056000000UL) &&
	    supply_uv(c) >= (c->id ? 693750 : 818750) &&
	    clk_get_rate(c->core) > clk_get_rate(c->user) &&
	    !select_source(c, true))
		pr_warn("CPU DVFS cl%u on alternate clock after failure\n", c->id);
	if (first_fault) {
		pr_err("CPU DVFS fault cl%u target=%u stage=%s alternate=%lu Hz\n",
		       c->id, table[idx].frequency, stage, clk_get_rate(c->user));
		report_clocks(active, c->id);
	}
	return -EIO;
}

static int hero_init(struct cpufreq_policy *policy)
{
	unsigned int cpu, id = policy->cpu / 4;
	struct hero_cluster *c;

	if (id >= 2)
		return -EINVAL;
	c = &active->cluster[id];
	policy->clk = c->core;
	policy->driver_data = c;
	policy->freq_table = c->table;
	policy->cpuinfo.transition_latency = 2000000;
	/* Respond to bursts sooner, but coalesce CPU and MIF downshifts. */
	policy->transition_delay_us = active->full_bus ? 12000 : 26000;
	policy->down_transition_delay_us = active->full_bus ? 26000 : 0;
	policy->shared_ramp = active->full_bus && id == 1;
	cpumask_clear(policy->cpus);
	for (cpu = id * 4; cpu < id * 4 + 4; cpu++)
		cpumask_set_cpu(cpu, policy->cpus);
	return 0;
}

/* Keep the full table for the RAM qualification profile and cooling indices.
 * On the shared profile, CPU4 stopped responding under model loading with
 * the 936 MHz point enabled. Keep the boot and 832 MHz points available.
 */
static int hero_verify(struct cpufreq_policy_data *policy)
{
	if (active->limit_m1 && policy->cpu >= 4)
		cpufreq_verify_within_limits(policy, 0, 832000);
	return cpufreq_generic_frequency_table_verify(policy);
}

/*
 * Samsung 4.4 exynos-mp-cpufreq.c get_power_value(), per core at full
 * load. Keep the calibrated microvolts until the final division. This
 * estimates dynamic power only, with no contribution from MIF or INT.
 */
static int hero_active_power(struct device *dev, unsigned long *power,
			     unsigned long *freq)
{
	unsigned int id = dev->id / 4;
	unsigned int i;

	if (id >= ARRAY_SIZE(points))
		return -EINVAL;
	for (i = 0; i < count[id]; i++) {
		const struct cpufreq_frequency_table *opp = &points[id][i];
		u64 uv = opp->driver_data;

		if (opp->frequency < *freq)
			continue;
		*freq = opp->frequency;
		*power = div64_u64(uv * uv * (id ? 68 : 10) * (*freq / 1000),
				   100000000000ULL);
		return 0;
	}
	return -ERANGE;
}

static void hero_register_em(struct cpufreq_policy *policy)
{
	struct hero_cluster *c = policy->driver_data;
	struct em_data_callback cb = EM_DATA_CB(hero_active_power);
	int ret;

	if (!active->full_bus || c->first || c->nr_points != count[c->id] ||
	    !IS_ENABLED(CONFIG_ENERGY_MODEL))
		return;

	ret = em_dev_register_perf_domain(get_cpu_device(policy->cpu), c->nr_points,
					  &cb, policy->related_cpus, true);
	if (ret && ret != -EEXIST)
		pr_warn("hero8890: CPU%u Energy Model unavailable: %d\n", policy->cpu, ret);
}

static struct cpufreq_driver hero_freq = {
	.register_em = hero_register_em,
	.name = "hero8890",
	.flags = CPUFREQ_IS_COOLING_DEV,
	.init = hero_init,
	.verify = hero_verify,
	.get = cpufreq_generic_get,
	.target_index = hero_target,
};

static int check_boot(struct hero_dvfs *d, struct hero_cluster *c)
{
	static const u8 div[2][14] = {
		{ 0, 2, 5, 7, 7, 5, 5, 3, 1 },
		{ 0, 2, 4, 3, 3, 7, 7, 7, 3, 5, 5, 3, 2, 1 }
	};
	struct regmap *map = regulator_get_regmap(c->supply);
	int i, uv = points[c->id][c->idx].driver_data;
	unsigned int dvs, off = c->id ? 0 : 4;

	if (IS_ERR_OR_NULL(map) ||
	    regmap_read_bypassed(map, c->id ? S2MPS16_REG_LDO7_DVS : S2MPS16_REG_LDO10_DVS,
				 &dvs))
		return -EIO;
	pr_info("CPU DVFS cl%u LDO-DVS=%#x raw-uv=%d\n", c->id, dvs, supply_uv(c));
	if (c->sysreg && !mngs_tracking_ok(c, points[1][count[1] - 1].driver_data))
		return -EINVAL;
	if (c->promise && dvs != 0x8e)
		return -EINVAL;
	if ((c->id && !(dvs & BIT(2))) || !clock_ok(c, c->idx) ||
	    supply_uv(c) != uv || regulator_get_voltage(c->supply) != uv ||
	    (readl(d->top + 0x680 + off) & 0xf000) != 0x1000 ||
	    readl(d->top + 0x4f0 + off) != 0 ||
	    !(readl(d->top + 0x990 + off) & BIT(0)) ||
	    readl(c->cmu + 0x204) != 0x200000)
		return -EINVAL;
	for (i = 0; i < (c->id ? 14 : 9); i++)
		if ((readl(c->cmu + 0x400 + 4 * i) & (BIT(25) | 63)) != div[c->id][i])
			return -EINVAL;
	for (i = c->first; i < c->first + c->nr_points; i++) {
		unsigned long hz = points[c->id][i].frequency * 1000UL;

		if (clk_round_rate(c->pll, hz) != hz)
			return -EINVAL;
	}
	return 0;
}

static int prepare_source(struct hero_dvfs *d, struct hero_cluster *c)
{
	unsigned long hz = c->id ? 528000000UL : 1056000000UL;
	u32 status;

	/* Neither parent may be automatically gated while reparenting. */
	if (clk_prepare_enable(c->primary) || clk_prepare_enable(c->gate) ||
	    clk_set_rate(c->busdiv, hz) ||
	    readl_poll_timeout(d->top + (c->id ? 0x4f0 : 0x4f4), status,
			       (status & (BIT(25) | 15)) == c->id, 1, 1000) ||
	    clk_get_rate(c->gate) != hz ||
	    clk_set_parent(c->user, c->gate) ||
	    readl_poll_timeout(c->cmu + 0x604, status,
			       (status & 0x3000) == 0x2000, 1, 1000) ||
	    clk_get_rate(c->user) != hz)
		return -EIO;
	return 0;
}

/* The only writer is the isolated ramdisk after TMU and watchdog checks. */
static ssize_t start_store(struct device *dev, struct device_attribute *attr,
			   const char *buf, size_t count)
{
	struct hero_dvfs *d = dev_get_drvdata(dev);
	int i, ret;

	guard(mutex)(&start_lock);
	if (!sysfs_streq(buf, "1") || d->attempted || !buses_ok(d))
		return -EINVAL;
	d->attempted = true;
	for (i = 0; i < 2; i++) {
		ret = check_boot(d, &d->cluster[i]);
		if (ret)
			return ret;
	}
	for (i = 0; i < 2; i++) {
		ret = prepare_source(d, &d->cluster[i]);
		if (ret)
			return ret;
	}
	if (d->cluster[0].promise) {
		/* 4.4 dfslittle_set_ema uses one setting across all OPPs. */
		void __iomem *ema = devm_ioremap(dev, 0x11940320, sizeof(u32));

		if (!ema)
			return -ENOMEM;
		if (readl(ema) != 0x492)
			writel(0x492, ema);
		if (readl(ema) != 0x492)
			return -EIO;
	}
	if (d->cluster[1].sysreg &&
	    mngs_set_ema(&d->cluster[1], points[1][0].driver_data))
		return -EIO;
	WRITE_ONCE(active, d);
	ret = cpufreq_register_driver(&hero_freq);
	if (ret) {
		WRITE_ONCE(active, NULL);
		return ret;
	}
	smp_store_release(&d->mif_ready, true);
	return count;
}
static DEVICE_ATTR_WO(start);

static ssize_t rails_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct hero_dvfs *d = dev_get_drvdata(dev);
	struct hero_cluster *a = &d->cluster[0], *b = &d->cluster[1];

	guard(mutex)(&transition_lock);
	return sysfs_emit(buf, "%d %d %u %u %d\n", supply_uv(a), supply_uv(b),
			  a->transitions, b->transitions, a->fault || b->fault);
}
static DEVICE_ATTR_RO(rails);

static int hero_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct hero_dvfs *d;
	int i;

	if ((IS_ENABLED(CONFIG_NET) &&
	     !of_property_read_bool(dev->of_node, "samsung,wifi-dvfs-test")) ||
	    !of_machine_is_compatible("samsung,hero2lte") ||
	    num_online_cpus() != 8)
		return -ENODEV;
	d = devm_kzalloc(dev, sizeof(*d), GFP_KERNEL);
	if (!d)
		return -ENOMEM;
	d->full_bus = of_property_read_bool(of_root, "samsung,hero2lte-full-bus-dvfs");
	d->limit_m1 = of_property_read_bool(dev->of_node, "samsung,limit-m1-832mhz");
	d->top = devm_ioremap(dev, 0x10570000, 0x1000);
	if (!d->top)
		return -ENOMEM;
	d->mif = devm_clk_get(dev, "mif");
	d->bus = devm_clk_get(dev, "bus");
	if (IS_ERR(d->mif) || IS_ERR(d->bus))
		return -EPROBE_DEFER;
	for (i = 0; i < 2; i++) {
		struct hero_cluster *c = &d->cluster[i];
		const char *name = i ? "mngs" : "apollo";

		c->cmu = devm_ioremap(dev, i ? 0x11800000 : 0x11900000, 0x1000);
		if (!c->cmu)
			return -ENOMEM;
		c->core = devm_clk_get(dev, name);
		if (IS_ERR(c->core))
			return PTR_ERR(c->core);
		c->supply = devm_regulator_get_optional(dev, name);
		if (IS_ERR(c->supply))
			return PTR_ERR(c->supply);
		c->table = points[i];
		c->nr_points = count[i];
		if (!i && of_property_read_bool(dev->of_node, "samsung,apollo-1586mhz")) {
			c->dbg = devm_clk_get(dev, "a-dbg");
			c->pclk = devm_clk_get(dev, "a-pclk");
			c->promise = devm_clk_get(dev, "a-promise");
			if (IS_ERR(c->dbg) || IS_ERR(c->pclk) || IS_ERR(c->promise))
				return -EPROBE_DEFER;
		} else if (!i) {
			/* Older DTs lack the clocks required above 1170 MHz. */
			c->first = 4;
			c->nr_points = 4;
			c->table = devm_kmemdup(dev, points[0] + c->first,
					       sizeof(points[0][0]) * (c->nr_points + 1), GFP_KERNEL);
			if (!c->table)
				return -ENOMEM;
			c->table[4].frequency = CPUFREQ_TABLE_END;
		}
		if (i && of_property_read_bool(dev->of_node, "samsung,mngs-2288mhz")) {
			c->mngs_promise = devm_clk_get(dev, "b-promise");
			if (IS_ERR(c->mngs_promise))
				return PTR_ERR(c->mngs_promise);
			c->sysreg = devm_ioremap(dev, 0x11850000, 0x1044);
			if (!c->sysreg)
				return -ENOMEM;
		} else if (i) {
			c->table = devm_kmemdup(dev, points[1], sizeof(points[1]), GFP_KERNEL);
			if (!c->table)
				return -ENOMEM;
			c->nr_points = 3;
			c->table[3].frequency = CPUFREQ_TABLE_END;
		}
		c->id = i;
		c->idx = i ? 0 : 6;
		c->primary = devm_clk_get(dev, i ? "b-primary" : "a-primary");
		c->pll = devm_clk_get(dev, i ? "b-pll" : "a-pll");
		c->mux = devm_clk_get(dev, i ? "b-mux" : "a-mux");
		c->user = devm_clk_get(dev, i ? "b-user" : "a-user");
		c->gate = devm_clk_get(dev, i ? "b-gate" : "a-gate");
		c->busdiv = devm_clk_get(dev, i ? "b-busdiv" : "a-busdiv");
		c->cnt = devm_clk_get(dev, i ? "b-cnt" : "a-cnt");
		if (i) {
			c->pclk = devm_clk_get(dev, "b-pclk");
			if (IS_ERR(c->pclk))
				return PTR_ERR(c->pclk);
		}
		if (IS_ERR(c->primary) || IS_ERR(c->pll) || IS_ERR(c->mux) ||
		    IS_ERR(c->user) || IS_ERR(c->gate) || IS_ERR(c->busdiv) ||
		    IS_ERR(c->cnt))
			return -EPROBE_DEFER;
	}
	pr_info("CPU DVFS mif=%lu bus=%lu\n", clk_get_rate(d->mif), clk_get_rate(d->bus));
	for (i = 0; i < 2; i++)
		report_clocks(d, i);
	platform_set_drvdata(pdev, d);
	if (device_create_file(dev, &dev_attr_rails))
		return -EIO;
	return device_create_file(dev, &dev_attr_start);
}

static const struct of_device_id hero_ids[] = {
	{ .compatible = "samsung,hero2lte-dvfs-test" },
	{}
};

static struct platform_driver hero_driver = {
	.probe = hero_probe,
	.driver = {
		.name = "hero2lte-dvfs",
		.of_match_table = hero_ids,
		.suppress_bind_attrs = true,
	},
};
builtin_platform_driver(hero_driver);
