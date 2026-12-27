// SPDX-License-Identifier: GPL-2.0-only
/*
 * Exynos8890 INT clock trial and MIF preflight. Based on Samsung 4.4
 * ect_parser.c, exynos-mp-cpufreq.c and exynos8890_bus_mif.c.
 * Copyright (c) 2015 Samsung Electronics Co., Ltd.
 */
#include <linux/cpufreq.h>
#include <linux/hero2lte-mif.h>
#include "ect.h"

static bool inspect_only;
module_param(inspect_only, bool, 0400);
MODULE_PARM_DESC(inspect_only, "Read ECT and model transitions without claiming INT clocks");

static bool scale_voltage;
module_param(scale_voltage, bool, 0400);
MODULE_PARM_DESC(scale_voltage, "Apply rev9 ASV L10 after clock verification");

#include "int.h"

#define DEVFREQ_MIF_SWITCH_FREQ_HI	936000
#define DEVFREQ_MIF_SWITCH_FREQ		528000
#define DEVFREQ_MIF_BUS3_PLL_THRESHOLD	845000
#define DEVFREQ_MIF_BUCK_CTRL		1539000
#define DEVFREQ_MIF_CMOS_FREQ		468000
#define SWITCH_CMOS_VOLT_OFFSET		56250

/* 4.4 exynos8890.dtsi active UFS/USB/PCIe floor, in domain kHz. */
#define FSYS_INT_FLOOR			255000U

static int int_levels_get(char *buf, const struct kernel_param *kp)
{
	int row, i, at = 0;

	for (row = 0; row < INT_LEVELS; row++) {
		at += sysfs_emit_at(buf, at, "%u %u %u %u", int_levels[row],
				    row < HERO_INT_OPPS, asv.interconnect[row],
				    row < 10 ? 598000 : 0);
		for (i = 0; i < NCLK; i++)
			at += sysfs_emit_at(buf, at, " %x%x", src[row][i], ratio[row][i]);
		at += sysfs_emit_at(buf, at, "\n");
	}
	return at;
}

static const struct kernel_param_ops int_levels_ops = { .get = int_levels_get };
module_param_cb(int_all_levels, &int_levels_ops, NULL, 0400);

static int state_get(char *buf, const struct kernel_param *kp)
{
	int i, at;
	u32 val;

	guard(mutex)(&bus_lock);
	if (!top || IS_ERR_OR_NULL(pmic))
		return -ENODEV;
	if (regmap_read_bypassed(pmic, S2MPS16_REG_LDO8_DVS, &val))
		return -EIO;
	at = sysfs_emit(buf, "ldo8=%d dvs=%02x int=%d cam=%d thr=%u delta=%u mfc=%08x\n",
			regulator_get_voltage(ldo8), val, regulator_get_voltage(buck4),
			regulator_get_voltage(buck5), asv.thr, asv.delta, readl(top + 0x180));
	for (i = 0; i < NCLK; i++) {
		u32 con = readl(top + members[i].con);
		u32 div = readl(top + members[i].div);
		u32 stat = readl(top + members[i].con + 0x300);

		at += sysfs_emit_at(buf, at, "%s %08x %08x %08x %lu %u:%u %u:%u\n",
				    members[i].name, con, stat, div, clk_get_rate(cdiv[i]),
				    src[0][i], ratio[0][i], src[10][i], ratio[10][i]);
	}
	return at;
}

static const struct kernel_param_ops state_ops = { .get = state_get };
module_param_cb(int_state, &state_ops, NULL, 0400);

static int exynos_mp_cpufreq_parse_minlock(struct ect_view domain,
					   u32 frequency, u32 *mif_freq)
{
	u32 i, count, main, sub;

	if (!word(&domain, &count) || count > 64)
		return -EINVAL;
	for (i = 0; i < count; ++i) {
		if (!word(&domain, &main) || !word(&domain, &sub))
			return -EINVAL;
		if (main == frequency) {
			*mif_freq = sub;
			return 0;
		}
	}
	*mif_freq = 0;
	return 0;
}

static int exynos8890_devfreq_mif_get_switch_freq(u32 cur_freq, u32 new_freq,
						 u32 *switch_freq)
{
	*switch_freq = DEVFREQ_MIF_SWITCH_FREQ;

	if (cur_freq > DEVFREQ_MIF_SWITCH_FREQ_HI ||
	    new_freq > DEVFREQ_MIF_SWITCH_FREQ_HI)
		*switch_freq = DEVFREQ_MIF_SWITCH_FREQ_HI;

	if (cur_freq < DEVFREQ_MIF_BUS3_PLL_THRESHOLD ||
	    new_freq < DEVFREQ_MIF_BUS3_PLL_THRESHOLD)
		*switch_freq = DEVFREQ_MIF_SWITCH_FREQ;

	return 0;
}

/* Report every lock pair for comparison with the available cpufreq OPPs.
 * Unlisted frequencies in the Samsung parser contribute no request.
 */
static int minlock_get(char *buf, const struct kernel_param *kp)
{
	struct ect_view tables[] = { little, big };
	u32 cluster, count, freq, floor;
	int at = 0;

	for (cluster = 0; cluster < ARRAY_SIZE(tables); cluster++) {
		struct ect_view v = tables[cluster];

		if (!word(&v, &count) || !count || count > 64)
			return -EINVAL;
		while (count--) {
			if (!word(&v, &freq) || !word(&v, &floor))
				return -EINVAL;
			at += sysfs_emit_at(buf, at, "%u %u %u\n", cluster, freq, floor);
		}
	}
	return at;
}

static const struct kernel_param_ops minlock_ops = { .get = minlock_get };
module_param_cb(minlock, &minlock_ops, NULL, 0400);

static int policy_get(char *buf, const struct kernel_param *kp)
{
	u32 a53 = cpufreq_quick_get(0), m1 = cpufreq_quick_get(4);
	u32 a, b, floor, hop, i;

	if (!blob || !a53 || !m1 ||
	    exynos_mp_cpufreq_parse_minlock(little, a53, &a) ||
	    exynos_mp_cpufreq_parse_minlock(big, m1, &b))
		return -EINVAL;

	floor = max3(a, b, 421000U);
	for (i = 0; i < ARRAY_SIZE(mif_levels); i++) {
		if (floor != mif_levels[i])
			continue;
		exynos8890_devfreq_mif_get_switch_freq(mif_levels[0], floor, &hop);
		return sysfs_emit(buf, "a53=%u m1=%u mif_floor=%u int_from_mif=%u int_floor=%u hop=%u timing=%u pscdc=%u\n",
				  a53, m1, floor, int_min_table[i],
				  max(int_min_table[i], FSYS_INT_FLOOR), hop, selected_rows, pscdc_rows);
	}
	return -ERANGE;
}

/* Samsung pwrcal-dfs.c dfs_get_lv(), for the validated ECT frequency list. */
static int dfs_get_lv(unsigned int rate)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(mif_levels); ++i)
		if (rate >= mif_levels[i])
			return i;
	return -ERANGE;
}

/*
 * Dry run of pscdc_switch() and pscdc_trasition() for a transition from
 * the boot level. Preserve the separate temporary DMC timing row and
 * the previous-OPP switch voltage index. No rail or PLL writes here.
 */
static int plan_get(char *buf, const struct kernel_param *kp)
{
	unsigned int pos = 0, i;

	if (!blob)
		return -ENODEV;
	for (i = 1; i <= 9; ++i) {
		struct ect_view to = rates, sw = transitions, dst = transitions;
		u32 target = mif_levels[i], hop, sw_timing, mif, bus3;
		u32 sci, mux, div, dst_mux, dst_div, dst_sci, dst_smc;
		int lv;

		exynos8890_devfreq_mif_get_switch_freq(mif_levels[0], target, &hop);
		lv = dfs_get_lv(hop) - 1;
		if (lv < 0 || lv >= pscdc_rows || i >= pscdc_rows)
			return -ERANGE;
		sw_timing = ARRAY_SIZE(mif_levels) + (hop == DEVFREQ_MIF_SWITCH_FREQ);
		if (!take(&to, i * 36 * 4) || !word(&to, &mif) ||
		    !take(&to, 34 * 4) || !word(&to, &bus3) ||
		    !take(&sw, lv * 5 * 4) || !word(&sw, &sci) ||
		    !word(&sw, &mux) || !word(&sw, &div) ||
		    !take(&dst, (i * 5 + 1) * 4) || !word(&dst, &dst_mux) ||
		    !word(&dst, &dst_div) || !word(&dst, &dst_sci) ||
		    !word(&dst, &dst_smc) || sw_timing >= selected_rows ||
		    (!mif && (!bus3 || hop == DEVFREQ_MIF_SWITCH_FREQ_HI)))
			return -EINVAL;

		pos += sysfs_emit_at(buf, pos,
				     "target=%u mif_pll=%u bus3_pll=%u hop=%u row=%d dmc=%u,%u sw=%u,%u,%u,%u dst=%u,%u,%u,%u vth_down=%u cmos_offset_uv=%u\n",
				     target, mif, bus3, hop, lv, sw_timing, i,
				     sci, hop / 2000, mux, div, dst_sci, dst_smc, dst_mux, dst_div,
				     target < DEVFREQ_MIF_BUCK_CTRL,
				     target <= DEVFREQ_MIF_CMOS_FREQ ? SWITCH_CMOS_VOLT_OFFSET : 0);
	}
	return pos;
}

static const struct kernel_param_ops plan_ops = {
	.get = plan_get,
};
module_param_cb(plan, &plan_ops, NULL, 0400);

static const struct kernel_param_ops policy_ops = {
	.get = policy_get,
};
module_param_cb(policy, &policy_ops, NULL, 0400);

static bool mif_verbose;
module_param(mif_verbose, bool, 0600);
MODULE_PARM_DESC(mif_verbose, "Log MIF transitions for diagnostic runs");

#define mif_trace(fmt, ...) \
	do { \
		if (unlikely(mif_verbose)) \
			pr_notice(fmt, ##__VA_ARGS__); \
	} while (0)

#include "mif.h"
#include "mif-votes.h"
#include "mif-hardware.h"
#include "mif-live.h"
#include "mif-auto.h"

static int __init hero_bus_init(void)
{
	int ret;

	mif_pll_minlock = mif_ubuntu_enable && mif_ubuntu_trial && mif_pll_trial &&
		mif_full_bus_config() &&
		of_property_read_bool(of_root, "samsung,hero2lte-mif-pll-minlock");
	ret = read_firmware();
	if (!ret && !inspect_only)
		ret = prepare_int();
	if (!ret && !inspect_only) {
		df = devfreq_add_device(bus_dev, &profile, DEVFREQ_GOV_USERSPACE, NULL);
		ret = PTR_ERR_OR_ZERO(df);
	}
	if (!ret)
		ret = mif_vote_start();
	if (!ret) {
		ret = register_reboot_notifier(&mif_reboot_nb);
		if (ret)
			cpufreq_unregister_notifier(&mif_votes_nb, CPUFREQ_TRANSITION_NOTIFIER);
	}
	if (!ret && mif_bus3_trial) {
		ret = hero2lte_bus_register_cold(&mif_cold_nb);
		if (ret) {
			unregister_reboot_notifier(&mif_reboot_nb);
			cpufreq_unregister_notifier(&mif_votes_nb, CPUFREQ_TRANSITION_NOTIFIER);
		}
	}
	if (ret) {
		int_cleanup();
		kvfree(blob);
		blob = NULL;
	}
	return ret;
}
module_init(hero_bus_init);

static void __exit hero_bus_exit(void)
{
	if (mif_bus3_trial)
		hero2lte_bus_unregister_cold(&mif_cold_nb);
	unregister_reboot_notifier(&mif_reboot_nb);
	cpufreq_unregister_notifier(&mif_votes_nb, CPUFREQ_TRANSITION_NOTIFIER);
	mif_release_int_floor();
	int_cleanup();
	kvfree(blob);
}
module_exit(hero_bus_exit);

MODULE_DESCRIPTION("SM-G935F INT devfreq and ECT memory policy preflight");
MODULE_LICENSE("GPL");
