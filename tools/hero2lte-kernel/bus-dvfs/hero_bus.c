// SPDX-License-Identifier: GPL-2.0-only
/*
 * Exynos8890 INT clock trial and MIF preflight. Based on Samsung 4.4
 * ect_parser.c, exynos-mp-cpufreq.c and exynos8890_bus_mif.c.
 * Copyright (c) 2015 Samsung Electronics Co., Ltd.
 */
#include <linux/cpufreq.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of_address.h>
#include <linux/slab.h>
#include <linux/unaligned.h>

#define ECT_SIZE			0x19000
#define PMU_DREX_CALIBRATION3		0x09ac
#define DEVFREQ_MIF_SWITCH_FREQ_HI	936000
#define DEVFREQ_MIF_SWITCH_FREQ		528000
#define DEVFREQ_MIF_BUS3_PLL_THRESHOLD	845000
#define DEVFREQ_MIF_BUCK_CTRL		1539000
#define DEVFREQ_MIF_CMOS_FREQ		468000
#define SWITCH_CMOS_VOLT_OFFSET		56250

/* 4.4 exynos8890.dtsi active UFS/USB/PCIe floor, in domain kHz. */
#define FSYS_INT_FLOOR			255000U

static const u32 int_min_table[] = {
	400000, 336000, 336000, 255000, 255000, 200000,
	200000, 200000, 200000, 200000, 200000, 200000,
};

static const u32 mif_levels[] = {
	1794000, 1716000, 1539000, 1352000, 1144000, 1014000,
	845000, 676000, 546000, 421000, 286000, 208000,
};

/* Keep the 4.4 cursor layout, but validate every length and relative
 * offset before following firmware-provided data. ECT is little endian.
 */
struct ect_view {
	const u8 *data;
	size_t size;
};

static void *blob;
static struct ect_view little, big, rates, transitions, timing_data;
static const char *mif_labels[36];
static u32 selected_rows, pscdc_rows;

static bool take(struct ect_view *v, size_t n)
{
	if (n > v->size)
		return false;
	v->data += n;
	v->size -= n;
	return true;
}

static bool word(struct ect_view *v, u32 *result)
{
	if (v->size < 4)
		return false;
	*result = get_unaligned_le32(v->data);
	return take(v, 4);
}

static bool name(struct ect_view *v, const char **s)
{
	u32 len;

	if (!word(v, &len) || len > 128 || len >= v->size || v->data[len] ||
	    memchr(v->data, 0, len))
		return false;
	*s = (const char *)v->data;
	return take(v, ALIGN(len + 1, 4));
}

static int lookup(struct ect_view v, bool top, const char *key, struct ect_view *result)
{
	struct ect_view base = v;
	const char *s;
	u32 count, offset;

	if (!take(&v, top ? 12 : 8) || !word(&v, &count) || count > 128)
		return -EINVAL;
	while (count--) {
		if (!name(&v, &s) || !word(&v, &offset))
			return -EINVAL;
		if (!strcmp(key, s)) {
			if (!IS_ALIGNED(offset, 4) || !take(&base, offset))
				return -EINVAL;
			*result = base;
			return 0;
		}
	}
	return -ENOENT;
}

#include "asv.h"
#include "int.h"

static int check_mif(struct ect_view dvfs)
{
	struct ect_view v;
	const char *clk;
	u32 num, levels, rate, enabled, pll, i;

	if (dvfs.size < 12 || get_unaligned_le32(dvfs.data) != 2 ||
	    lookup(dvfs, false, "dvfs_mif", &v) ||
	    !take(&v, 16) || !word(&v, &num) || !word(&v, &levels) ||
	    num != 36 || levels != ARRAY_SIZE(mif_levels))
		return -EINVAL;
	for (i = 0; i < num; i++) {
		if (!name(&v, &clk) || (!i && strcmp(clk, "MIF_PLL")) ||
		    (i == num - 1 && strcmp(clk, "BUS3_PLL")))
			return -EINVAL;
		mif_labels[i] = clk;
	}
	for (i = 0; i < levels; i++)
		if (!word(&v, &rate) || !word(&v, &enabled) ||
		    rate != mif_levels[i] || (i <= 9 && !enabled))
			return -EINVAL;
	rates = v;
	if (v.size < num * levels * 4 || !word(&v, &pll) || pll != 3588000)
		return -EINVAL;
	return 0;
}

static int select_timing(struct ect_view table, u32 query_key)
{
	struct ect_view v = table;
	u32 version, count, offset, lo, hi = 0, cols;

	if (!word(&v, &version) || !take(&v, 4) || !word(&v, &count) || count > 128)
		return -EINVAL;
	while (count--) {
		if (!word(&v, &lo) || (version >= 3 && !word(&v, &hi)) ||
		    !word(&v, &offset))
			return -EINVAL;
		/* 4.4 dfs_dram_param_init() falls back to size 3 for a zero key. */
		if (query_key ? (hi || lo != (query_key | 1)) : lo != 3)
			continue;
		if (!take(&table, offset) || !word(&table, &cols) ||
		    !word(&table, &selected_rows) || cols != 38 ||
		    selected_rows < ARRAY_SIZE(mif_levels) + 2 ||
		    selected_rows > table.size / (cols * 4))
			return -EINVAL;
		timing_data = table;
		return 0;
	}
	return -ENOENT;
}

static int parse_ect(u32 calibration)
{
	struct ect_view root = { blob, ECT_SIZE };
	struct ect_view dvfs, gen, pscdc, timing, minlock;
	u32 size, cols;

	if (!blob || memcmp(blob, "PARA", 4))
		return -ENODATA;
	size = get_unaligned_le32(root.data + 8);
	if (size > ECT_SIZE || size < 16)
		return -EINVAL;
	root.size = size;
	if (lookup(root, true, "DVFS", &dvfs) || check_mif(dvfs) || parse_int(dvfs))
		return -EPROTO;
	if (lookup(root, true, "GEN", &gen) || lookup(gen, false, "PSCDC", &pscdc) ||
	    !word(&pscdc, &cols) || !word(&pscdc, &pscdc_rows) ||
	    cols != 5 || pscdc_rows < 12 || pscdc_rows > pscdc.size / (cols * 4))
		return -ENOMSG;
	transitions = pscdc;
	if (lookup(root, true, "TIMING", &timing) || select_timing(timing, calibration))
		return -ENXIO;
	if (lookup(root, true, "MINLOCK", &minlock) ||
	    lookup(minlock, false, "dvfs_little", &little) ||
	    lookup(minlock, false, "dvfs_big", &big))
		return -ENOENT;
	asv.error = read_asv(root, calibration);
	return 0;
}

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

static int __init hero_bus_init(void)
{
	struct device_node *np __free(device_node) = NULL;
	struct device_node *pmu __free(device_node) = NULL;
	struct resource res;
	void __iomem *base;
	u32 key;
	int ret;

	if (!of_device_is_compatible(of_root, "samsung,hero2lte"))
		return -ENODEV;
	np = of_find_node_by_path("/reserved-memory/ect@a0000000");
	pmu = of_find_compatible_node(NULL, NULL, "samsung,exynos8890-pmu");
	if (!np || !of_property_read_bool(np, "no-map") ||
	    of_address_to_resource(np, 0, &res) || res.start != 0xa0000000 ||
	    resource_size(&res) != ECT_SIZE || !pmu ||
	    of_address_to_resource(pmu, 0, &res) || res.start != 0x105c0000 ||
	    resource_size(&res) < PMU_DREX_CALIBRATION3 + 4)
		return -ENODEV;
	base = of_iomap(pmu, 0);
	if (!base)
		return -ENOMEM;
	key = readl(base + PMU_DREX_CALIBRATION3);
	pr_info("hero_bus: training base=%08x\n", readl(base + 0x09a4));
	iounmap(base);
	blob = kvmalloc(ECT_SIZE, GFP_KERNEL);
	if (!blob)
		return -ENOMEM;
	base = of_iomap(np, 0);
	if (!base) {
		kvfree(blob);
		return -ENOMEM;
	}
	memcpy_fromio(blob, base, ECT_SIZE);
	iounmap(base);
	ret = parse_ect(key);
	if (!ret)
		ret = int_init();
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
	int_cleanup();
	kvfree(blob);
}
module_exit(hero_bus_exit);

#include "mif.h"

MODULE_DESCRIPTION("SM-G935F INT devfreq and ECT memory policy preflight");
MODULE_LICENSE("GPL");
