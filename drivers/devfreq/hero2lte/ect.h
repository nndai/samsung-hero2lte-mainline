/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Exynos8890 INT/MIF ECT parser. Based on Samsung 4.4
 * ect_parser.c, exynos-mp-cpufreq.c and exynos8890_bus_mif.c.
 * Copyright (c) 2015 Samsung Electronics Co., Ltd.
 */
#include <dt-bindings/clock/samsung,exynos8890-cmu.h>
#include <linux/clk.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of_address.h>
#include <linux/slab.h>
#include <linux/unaligned.h>

#define ECT_SIZE			0x19000
#define PMU_DREX_CALIBRATION3		0x09ac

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
#include "members.h"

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

static int __init read_firmware(void)
{
	struct device_node *np __free(device_node) = NULL;
	struct device_node *pmu __free(device_node) = NULL;
	struct resource res;
	void __iomem *base;
	u32 key;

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
	iounmap(base);
	blob = kvmalloc(ECT_SIZE, GFP_KERNEL);
	if (!blob)
		return -ENOMEM;
	base = of_iomap(np, 0);
	if (!base)
		return -ENOMEM;
	memcpy_fromio(blob, base, ECT_SIZE);
	iounmap(base);
	return parse_ect(key);
}
