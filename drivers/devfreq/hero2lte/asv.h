/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Samsung 57af758d: exynos-smc.S, ect_parser.c, S5E8890-asv.c.
 * Copyright (c) 2015 Samsung Electronics Co., Ltd.
 * Constrain the vendor interface to the four INT/MIF calibration words.
 */
#include <linux/arm-smccc.h>
#include <linux/bitfield.h>

#define PMIC_VOLTAGE_STEP 6250
#define INT_LEVELS 17
#include "levels.h"

struct bus_asv {
	u32 mif[ARRAY_SIZE(mif_levels)];
	u32 interconnect[INT_LEVELS];
	u32 version, thr, delta;
	u8 mif_dvs;
	int error;
};

static struct bus_asv asv;

static int asv_get_asvinfo(u32 *mif, u32 *interconnect)
{
	struct arm_smccc_res res;
	static const u32 thr[] = { 800000, 750000, 850000, 900000 };
	static const u32 delta[] = { 50000, 0, 75000, 100000 };
	/* BUCK1 cases of Samsung 57af758d s2m_set_ldo_dvs_control(). */
	static const u8 mif_vthr[] = { 4, 3, 5, 6 };
	static const u8 mif_delta[] = { 1, 0, 2, 3 };
	u32 fuse[4];
	int i;

	for (i = 0; i < ARRAY_SIZE(fuse); i++) {
		u32 addr = 0x101e9004 + 4 * i;

		dsb(sy);
		arm_smccc_smc((u32)-101, 0xc0000000U | (addr >> 2),
			      0, 0, 0, 0, 0, 0, &res);
		if (res.a0)
			return -EACCES;
		fuse[i] = res.a2;
	}
	if (!(fuse[2] & BIT(7)))
		return -ENODATA;
	asv.version = fuse[2] & 127;
	/* Samsung s2mps16.c s2m_init_dvs: LDO8 shares INT and DISP/CAM. */
	asv.thr = thr[(fuse[3] >> 12) & 3];
	asv.delta = delta[(fuse[3] >> 14) & 3];
	/* asv_get_pmic_info() keeps the MIF fields in bits 19:16. */
	asv.mif_dvs = (mif_vthr[(fuse[3] >> 16) & 3] << 5) |
		      (mif_delta[(fuse[3] >> 18) & 3] << 3);
	*mif = fuse[0] >> 16;
	*interconnect = fuse[1] & 0xffff;
	return 0;
}

static int asv_mif_margin(struct ect_view root, u32 key, u32 *margin)
{
	struct ect_view timing, v;
	u32 version, count, lo, hi = 0, off, cols, rows;
	int i;

	if (lookup(root, true, "TIMING", &timing))
		return -EINVAL;
	v = timing;
	if (!word(&v, &version) || !take(&v, 4) || !word(&v, &count) || count > 128)
		return -EINVAL;
	while (count--) {
		if (!word(&v, &lo) || (version >= 3 && !word(&v, &hi)) ||
		    !word(&v, &off))
			return -EINVAL;
		if (hi || lo != ((key & 0xffffff00) | 3))
			continue;
		if (!take(&timing, off) || !word(&timing, &cols) ||
		    !word(&timing, &rows) || !cols || rows > timing.size / 4 / cols ||
		    rows * cols < ARRAY_SIZE(mif_levels))
			return -EINVAL;
		for (i = 0; i < ARRAY_SIZE(mif_levels); i++)
			if (!word(&timing, &margin[i]))
				return -EINVAL;
		break;
	}
	return 0;
}

static int asv_voltage_init_table(struct ect_view root, bool mif, u32 info, u32 key)
{
	const char *domain = mif ? "dvfs_mif" : "dvfs_int";
	struct ect_view block, v, ssa, margin = {}, levels, enabled = {};
	u32 dram[INT_LEVELS] = {}, param[12] = {};
	u32 version, groups, n, tables, cols, rows, id, i, g, l, uv, mhz;
	u32 *out = mif ? asv.mif : asv.interconnect;
	u32 step, margin_step = 0, ssa10 = (info >> 8) & 3, ssa11 = (info >> 10) & 3;
	int group = (int)(info & 15) + sign_extend32((info >> 4) & 15, 3);
	int ret;

	if (lookup(root, true, "ASV", &block) || lookup(block, false, domain, &v) ||
	    !word(&block, &version) || !word(&v, &groups) || !word(&v, &n) ||
	    !word(&v, &tables) || version < 2 || version > 3 ||
	    n != (mif ? ARRAY_SIZE(mif_levels) : INT_LEVELS) || !groups ||
	    groups > 32 || tables > 128 || group < 0 || group >= groups)
		return -EPROTO;
	step = version >= 3 ? 1 : 4;
	levels = v;
	if (!take(&v, n * 4))
		return -EINVAL;
	for (i = 0; i < tables; i++) {
		if (!word(&v, &id) || !take(&v, 8))
			return -EINVAL;
		enabled = v;
		if (!take(&v, n * 4) || v.size < groups * n * step)
			return -EINVAL;
		if (id == asv.version)
			break;
		take(&v, groups * n * step);
	}
	if (i == tables)
		return -ENOENT;
	ret = lookup(root, true, "MARGIN", &block);
	if (!ret) {
		ret = lookup(block, false, domain, &margin);
		if (!ret) {
			if (!word(&block, &version) || !word(&margin, &g) ||
			    !word(&margin, &l) || g != groups || l != n)
				return -EMSGSIZE;
			margin_step = version >= 2 ? 1 : 4;
			if (margin.size < g * l * margin_step)
				return -EMSGSIZE;
		}
	}
	if (ret && ret != -ENOENT)
		return ret;
	if (mif && asv_mif_margin(root, key, dram))
		return -EBADMSG;
	if (lookup(root, true, "GEN", &block))
		return -EINVAL;
	ret = lookup(block, false, mif ? "SSA_MIF" : "SSA_INT", &ssa);
	if (!ret) {
		if (!word(&ssa, &cols) || !word(&ssa, &rows) || !rows ||
		    cols < ARRAY_SIZE(param) || cols > 64 || rows > ssa.size / 4 / cols ||
		    !take(&ssa, min(asv.version, rows - 1) * cols * 4))
			return -EINVAL;
		for (i = 0; i < ARRAY_SIZE(param); i++)
			if (!word(&ssa, &param[i]))
				return -EINVAL;
	} else if (ret != -ENOENT) {
		return ret;
	}

	for (i = 0; i < n; i++) {
		u32 idx = i * groups + group, en;

		if (!word(&levels, &mhz) || !word(&enabled, &en) ||
		    (mif && mhz != mif_levels[i] / 1000) ||
		    (!mif && mhz != int_levels[i] / 1000))
			return -EILSEQ;
		if (!en)
			continue;
		uv = step == 1 ? v.data[idx] * PMIC_VOLTAGE_STEP :
				 get_unaligned_le32(v.data + idx * 4);
		if (margin_step)
			uv += margin_step == 1 ? margin.data[idx] * PMIC_VOLTAGE_STEP :
			      get_unaligned_le32(margin.data + idx * 4);
		uv += dram[i];
		uv += param[4 + (i < param[1] ? ssa10 : ssa11 + 4)];
		if (param[2])
			uv = max(uv, param[2] + (info >> 12) * param[3]);
		if (uv < 500000 || uv > 1000000)
			return -ERANGE;
		out[i] = uv;
	}
	return 0;
}

static int read_asv(struct ect_view root, u32 key)
{
	u32 mif, interconnect;
	int ret = asv_get_asvinfo(&mif, &interconnect);

	if (!ret)
		ret = asv_voltage_init_table(root, false, interconnect, key);
	if (!ret)
		ret = asv_voltage_init_table(root, true, mif, key);
	return ret;
}

static int asv_get(char *buf, const struct kernel_param *kp)
{
	int i, at;

	at = sysfs_emit(buf, "version=%u error=%d\nint_uv", asv.version, asv.error);
	for (i = 0; i < ARRAY_SIZE(asv.interconnect); i++)
		at += sysfs_emit_at(buf, at, " %u", asv.interconnect[i]);
	at += sysfs_emit_at(buf, at, "\nmif_uv");
	for (i = 0; i < ARRAY_SIZE(asv.mif); i++)
		at += sysfs_emit_at(buf, at, " %u", asv.mif[i]);
	return at + sysfs_emit_at(buf, at, "\n");
}

static const struct kernel_param_ops asv_ops = { .get = asv_get };
module_param_cb(voltage_table, &asv_ops, NULL, 0400);
