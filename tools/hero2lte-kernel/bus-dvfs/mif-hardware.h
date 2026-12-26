/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Read-only Exynos8890 calibration and 1794/1716 MHz qualification.
 * Samsung 57af758d: S5E8890-drampara.c, S5E8890-sfrbase.h and
 * exynos8890_bus_mif.c. Use the donor's physical SMC and DMC windows,
 * never the logical identifiers used by the shadow-register model.
 */
#include <linux/hero2lte-mif.h>
#include <linux/sizes.h>

#define HERO_DREX_CAL_PTR	0x09a4
#define HERO_CAL_ADDR		0x020c7800
#define HERO_CAL_BYTES		SZ_2K
#define HERO_SMC0		0x10800000
#define HERO_DMC_MISC0		0x10890000
#define HERO_MIF_STRIDE		SZ_1M
#define HERO_SMC_TIMING0_A	0x58
#define HERO_SMC_TIMING0_B	0x108
#define HERO_DMC_TIMING_BANK	0x3c

static int read_calibration(struct drampara_config_t *cfg)
{
	struct device_node *pmu __free(device_node) = NULL;
	struct resource res;
	void __iomem *base;
	u32 addr;

	BUILD_BUG_ON(sizeof(*cfg) > HERO_CAL_BYTES);
	pmu = of_find_compatible_node(NULL, NULL, "samsung,exynos8890-pmu");
	if (!pmu || of_address_to_resource(pmu, 0, &res) ||
	    res.start != 0x105c0000 || resource_size(&res) < HERO_DREX_CAL_PTR + 4)
		return -ENODEV;
	base = of_iomap(pmu, 0);
	if (!base)
		return -ENOMEM;
	addr = readl(base + HERO_DREX_CAL_PTR);
	iounmap(base);
	if (addr != HERO_CAL_ADDR)
		return -EOPNOTSUPP;
	base = ioremap(addr, HERO_CAL_BYTES);
	if (!base)
		return -ENOMEM;
	memcpy_fromio(cfg, base, sizeof(*cfg));
	iounmap(base);
	return 0;
}

static int mif_timing(unsigned int ch, unsigned int level, u32 *bank,
		      u32 *value, u32 *mask)
{
	void __iomem *regs;
	u32 expected[10], offset;
	bool mapped;
	int i;

	/* Live clocks already own these windows. Keep the standalone
	 * diagnostic usable when no live resources have been acquired.
	 */
	regs = mif_register(DMC_MISC0_BASE + ch * SZ_64K);
	mapped = !!regs;
	if (!mapped)
		regs = ioremap(HERO_DMC_MISC0 + ch * HERO_MIF_STRIDE, SZ_4K);
	if (!regs)
		return -ENOMEM;
	*bank = readl(regs + HERO_DMC_TIMING_BANK) & 1;
	if (!mapped)
		iounmap(regs);
	offset = *bank ? HERO_SMC_TIMING0_B : HERO_SMC_TIMING0_A;
	regs = mapped ? mif_register(SMC0_BASE + ch * SZ_64K) :
		       ioremap(HERO_SMC0 + ch * HERO_MIF_STRIDE, SZ_4K);
	if (!regs)
		return -ENOMEM;
	*value = readl(regs + offset);
	*mask = 0;
	BUILD_BUG_ON(offsetof(struct smc_dfs_table, DramTiming9) -
		     offsetof(struct smc_dfs_table, DramTiming0) != 9 * sizeof(u32));
	memcpy(expected, (const u8 *)&g_smc_dfs_table[level] +
	       offsetof(struct smc_dfs_table, DramTiming0), sizeof(expected));
	for (i = 0; i < 10; i++)
		if (readl(regs + offset + i * sizeof(u32)) == expected[i])
			*mask |= BIT(i);
	if (!mapped)
		iounmap(regs);
	return 0;
}

static int mif_supply_read(struct regulator *buck, u32 *vth)
{
	struct regmap *map;
	unsigned int reg, mask;
	int uv, ret;

	map = regulator_get_regmap(buck);
	ret = regulator_get_hardware_vsel_register(buck, &reg, &mask);
	if (!ret && (!map || IS_ERR(map) || reg != S2MPS16_REG_B1CTRL2 || mask != 0xff))
		ret = -ENODEV;
	uv = ret ?: regulator_get_voltage(buck);
	if (uv > 0) {
		u32 raw;

		ret = regmap_read_bypassed(map, reg, &raw);
		if (ret || uv != S2MPS16_BUCK_MIN1 + (raw & mask) * S2MPS16_BUCK_STEP1)
			return ret ?: -EIO;
		ret = regmap_read_bypassed(map, S2MPS16_REG_VTH_OFFSET, vth);
		if (ret)
			uv = ret;
	}
	return uv;
}

static int mif_supply_snapshot(u32 *vth)
{
	struct regulator *buck;
	int uv;

	buck = regulator_get_optional(NULL, "vdd_buck1");
	if (IS_ERR(buck))
		return PTR_ERR(buck);
	uv = mif_supply_read(buck, vth);
	regulator_put(buck);
	return uv;
}

static int mif_pscdc_idle(void)
{
	struct device_node *top __free(device_node) = NULL;
	struct resource res;
	void __iomem *base;
	u32 ctrl;

	base = mif_register((unsigned long)PSCDC_CTRL0);
	if (base)
		return readl(base) & GENMASK(31, 30) ? -EBUSY : 0;
	top = of_find_compatible_node(NULL, NULL, "samsung,exynos8890-cmu-top");
	if (!top || of_address_to_resource(top, 0, &res) ||
	    res.start != 0x10570000 || resource_size(&res) < 0x1004)
		return -ENODEV;
	base = of_iomap(top, 0);
	if (!base)
		return -ENOMEM;
	ctrl = readl(base + 0x1000);
	iounmap(base);
	return ctrl & GENMASK(31, 30) ? -EBUSY : 0;
}

static int mif_pll_preflight(unsigned int ch)
{
	struct device_node *cmu __free(device_node) = NULL;
	struct resource res;
	char compatible[32];
	struct clk *pll;
	int ret;

	snprintf(compatible, sizeof(compatible), "samsung,exynos8890-cmu-mif%u", ch);
	cmu = of_find_compatible_node(NULL, NULL, compatible);
	if (!cmu || of_address_to_resource(cmu, 0, &res) ||
	    res.start != 0x10850000 + ch * HERO_MIF_STRIDE)
		return -ENODEV;
	/* All four MIF providers assign clock ID 1 to FOUT_MIF PLL. */
	pll = top_clk(cmu, CLK_FOUT_MIF0_PLL);
	if (IS_ERR(pll))
		return PTR_ERR(pll);
	ret = clk_get_rate(pll) == HERO2LTE_MIF_BOOT_PLL &&
	      clk_round_rate(pll, HERO2LTE_MIF_TRIAL_PLL) == HERO2LTE_MIF_TRIAL_PLL ? 0 : -ERANGE;
	clk_put(pll);
	return ret;
}

/* The Samsung Vth handle is vdd_mem (BUCK7). The MIF devfreq
 * regulator is vdd_mif (BUCK1). Both must resolve to the same PMIC.
 */
struct mif_mem_state {
	u32 vsel, dvs, ldo;
};

static int mif_mem_read(struct regmap *map, struct mif_mem_state *mem)
{
	int ret = regmap_read_bypassed(map, S2MPS16_REG_B7CTRL2, &mem->vsel);

	if (!ret)
		ret = regmap_read_bypassed(map, S2MPS16_REG_LDO9_DVS, &mem->dvs);
	if (!ret)
		ret = regmap_read_bypassed(map, S2MPS16_REG_L9CTRL, &mem->ldo);
	return ret;
}

static int mif_pmic_get(char *buf, const struct kernel_param *kp)
{
	struct mif_mem_state mem;
	struct regulator *buck;
	struct regmap *map;
	unsigned int id, ctrl, vsel, selmif, vth, ramp, reg, mask;
	int ret;

	if (!inspect_only)
		return -EPERM;
	guard(mutex)(&bus_lock);
	buck = regulator_get_optional(NULL, "vdd_buck1");
	if (IS_ERR(buck))
		return PTR_ERR(buck);
	map = regulator_get_regmap(buck);
	ret = regulator_get_hardware_vsel_register(buck, &reg, &mask);
	if (ret || IS_ERR_OR_NULL(map) || reg != S2MPS16_REG_B1CTRL2 || mask != 0xff) {
		ret = ret ?: -ENODEV;
		goto put;
	}
	ret = regmap_read_bypassed(map, S2MPS16_REG_ID, &id);
	if (!ret)
		ret = regmap_read_bypassed(map, S2MPS16_REG_B1CTRL1, &ctrl);
	if (!ret)
		ret = regmap_read_bypassed(map, S2MPS16_REG_B1CTRL2, &vsel);
	if (!ret)
		ret = regmap_read_bypassed(map, S2MPS16_REG_SELMIF, &selmif);
	if (!ret)
		ret = regmap_read_bypassed(map, S2MPS16_REG_VTH_OFFSET, &vth);
	if (!ret)
		ret = regmap_read_bypassed(map, S2MPS16_REG_BUCK_RAMP, &ramp);
	if (!ret)
		ret = mif_mem_read(map, &mem);
	if (!ret) {
		ret = sysfs_emit(buf, "id=%02x buck1_ctrl=%02x buck1_vsel=%02x ",
				 id, ctrl, vsel);
		ret += sysfs_emit_at(buf, ret, "buck7_vsel=%02x ldo9=%02x dvs=%02x asv_dvs=%02x ",
				     mem.vsel, mem.ldo, mem.dvs, asv.mif_dvs);
		ramp = (ramp >> S2MPS16_BUCK_RAMP_SHIFT2) & S2MPS16_BUCK_RAMP_MASK;
		ret += sysfs_emit_at(buf, ret, "selmif=%02x vth=%02x buck1_ramp=%u\n",
				     selmif, vth, ramp);
	}
put:
	regulator_put(buck);
	return ret;
}

static const struct kernel_param_ops mif_pmic_ops = { .get = mif_pmic_get };
module_param_cb(mif_pmic_state, &mif_pmic_ops, NULL, 0400);

static int calibration_get(char *buf, const struct kernel_param *kp)
{
	struct drampara_config_t cfg;
	struct exynos_devfreq_data data;
	unsigned int ch, at, i;
	u32 vth;
	bool offset_ok, vref_ok;
	int ret, uv, down, up;

	if (!inspect_only)
		return -EPERM;
	guard(mutex)(&bus_lock);
	ret = mif_pscdc_idle();
	if (!ret)
		ret = init_mif_tables();
	if (ret)
		return ret;
	ret = read_calibration(&cfg);
	if (ret)
		return ret;
	offset_ok = cfg.phy_offset.magic == PHY_OFFSET_CONFIG_MAGIC;
	vref_ok = cfg.vref.num_of_level >= 14 &&
		  cfg.vref.num_of_level <= MAX_NUM_DVFS_LEVEL &&
		  cfg.vref.write.vref == 1;
	/* Export validation only. Keep device-specific training data private. */
	at = sysfs_emit(buf, "offset_valid=%u vref_valid=%u write_vref=%u levels=%u bytes=%zu\n",
			offset_ok, vref_ok, cfg.vref.write.vref, cfg.vref.num_of_level, sizeof(cfg));
	at += sysfs_emit_at(buf, at,
			    "asv_1794_uv=%u asv_1716_uv=%u timing_1794=%08x timing_1716=%08x timing_936=%08x\n",
			    asv.mif[0], asv.mif[1], g_smc_dfs_table[0].DramTiming0,
			    g_smc_dfs_table[1].DramTiming0, g_smc_dfs_table[MIF_ROWS].DramTiming0);
	uv = mif_supply_snapshot(&vth);
	if (uv < 0)
		return uv;
	training = cfg;
	down = replay_pair(0, 1, &data, false);
	up = replay_pair(1, 0, &data, false);
	memzero_explicit(&training, sizeof(training));
	memzero_explicit(&cfg, sizeof(cfg));
	at += sysfs_emit_at(buf, at,
			    "buck1_uv=%d vth=%02x replay_down=%d replay_up=%d\n",
			    uv, vth, down, up);
	for (i = 0; i < MIF_ROWS + 2; i++) {
		const struct dram_dfs_table *mode = &g_dram_dfs_table[i];

		at += sysfs_emit_at(buf, at, "row=%u mr14=%02x mr22=%02x\n",
				    i, mode->DirectCmd_MR14, mode->DirectCmd_MR22);
	}
	for (ch = 0; ch < 4; ch++) {
		u32 bank, value, mask;

		ret = mif_pll_preflight(ch);
		if (!ret)
			ret = mif_timing(ch, 0, &bank, &value, &mask);
		if (ret)
			return ret;
		at += sysfs_emit_at(buf, at, "channel=%u bank=%u timing=%08x ect_match=%u mask=%03x pll_round_hz=3432000000\n",
				    ch, bank, value, value == g_smc_dfs_table[0].DramTiming0, mask);
	}
	return at;
}

static const struct kernel_param_ops calibration_ops = { .get = calibration_get };
module_param_cb(mif_calibration, &calibration_ops, NULL, 0400);

/* On a kernel containing the CPU interlock, prove a no-change operation
 * enters the same critical section used by the cpufreq target handler.
 */
static int mif_no_change(void *data)
{
	bool *entered = data;

	*entered = true;
	return 0;
}

static int mif_cpu_interlock_get(char *buf, const struct kernel_param *kp)
{
	typeof(&hero2lte_mif_transition) interlock;
	bool entered = false;
	int ret;

	if (!inspect_only)
		return -EPERM;
	interlock = symbol_get(hero2lte_mif_transition);
	if (!interlock)
		return sysfs_emit(buf, "held=0 live=0 unavailable=1\n");
	ret = interlock(HERO2LTE_MIF_BOOT_PLL, HERO2LTE_MIF_BOOT_PLL,
			mif_no_change, &entered);
	symbol_put(hero2lte_mif_transition);
	if (ret)
		return ret;
	return sysfs_emit(buf, "held=%u live=0\n", entered);
}

static const struct kernel_param_ops mif_interlock_ops = { .get = mif_cpu_interlock_get };
module_param_cb(mif_cpu_interlock, &mif_interlock_ops, NULL, 0400);
