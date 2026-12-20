/* SPDX-License-Identifier: GPL-2.0-only */
/* Samsung S5E8890 CMU TOP, ordered like ECT dvfs_int. */
#include <linux/clk-provider.h>
#include <linux/regulator/consumer.h>
#include <linux/mfd/samsung/s2mps16.h>
#include <linux/regmap.h>

#define MEMBER(name, reg, div, bits) { #name, CLK_MOUT_TOP_##name, \
	CLK_DOUT_TOP_##name, reg, div, bits }
static const struct {
	const char *name;
	u16 mid, did, con, div;
	u8 width;
} members[] = {
	MEMBER(ACLK_BUS0_528, 0x0258, 0x03B8, 2),
	MEMBER(ACLK_BUS1_528, 0x0264, 0x03C4, 2),
	MEMBER(ACLK_BUS0_200, 0x025C, 0x03BC, 2),
	MEMBER(PCLK_BUS0_132, 0x0260, 0x03C0, 2),
	MEMBER(PCLK_BUS1_132, 0x0268, 0x03C8, 2),
	MEMBER(ACLK_IMEM_266, 0x0288, 0x03E8, 2),
	MEMBER(ACLK_IMEM_200, 0x028C, 0x03EC, 2),
	MEMBER(ACLK_IMEM_100, 0x0290, 0x03F0, 2),
	MEMBER(ACLK_MFC_600, 0x027C, 0x03DC, 3),
	MEMBER(ACLK_MSCL0_528, 0x0280, 0x03E0, 2),
	MEMBER(ACLK_MSCL1_528, 0x0284, 0x03E4, 2),
	MEMBER(ACLK_PERIS_66, 0x029C, 0x03FC, 2),
	MEMBER(ACLK_FSYS0_200, 0x0294, 0x03F4, 2),
	MEMBER(ACLK_FSYS1_200, 0x0298, 0x03F8, 2),
	MEMBER(ACLK_PERIC0_66, 0x02A0, 0x0400, 2),
	MEMBER(ACLK_PERIC1_66, 0x02A4, 0x0404, 2),
	MEMBER(ACLK_ISP0_TREX_528, 0x02B0, 0x0410, 3),
	MEMBER(ACLK_ISP0_ISP0_528, 0x02A8, 0x0408, 3),
	MEMBER(ACLK_ISP0_TPU_400, 0x02AC, 0x040C, 3),
	MEMBER(ACLK_ISP1_ISP1_468, 0x02B4, 0x0414, 3),
	MEMBER(ACLK_CAM1_ARM_672, 0x02D4, 0x0434, 3),
	MEMBER(ACLK_CAM1_TREX_VRA_528, 0x02D8, 0x0438, 3),
	MEMBER(ACLK_CAM1_TREX_B_528, 0x02DC, 0x043C, 3),
	MEMBER(ACLK_CAM1_BUS_264, 0x02E0, 0x0440, 3),
	MEMBER(ACLK_CAM1_PERI_84, 0x02E4, 0x0444, 1),
	MEMBER(ACLK_CAM1_CSIS2_414, 0x02E8, 0x0448, 3),
	MEMBER(ACLK_CAM1_CSIS3_132, 0x02EC, 0x044C, 1),
	MEMBER(ACLK_CAM1_SCL_566, 0x02F0, 0x0450, 3),
	MEMBER(ACLK_ISP0_PXL_ASBS_IS_C_FROM_IS_D, 0x0390, 0x04DC, 3),
};
#undef MEMBER

#define NCLK ARRAY_SIZE(members)
static u8 src[2][NCLK], ratio[2][NCLK];
static struct regulator *buck4, *buck5, *ldo8;
static struct regmap *pmic;
static struct clk *cmux[NCLK], *cdiv[NCLK];

static int parse_int(struct ect_view dvfs)
{
	struct ect_view v;
	const char *s;
	u32 n, levels, rate, en, val;
	int i, j, k;

	if (lookup(dvfs, false, "dvfs_int", &v) || !take(&v, 16) ||
	    !word(&v, &n) || !word(&v, &levels) || n != 59 || levels != INT_LEVELS)
		return -EINVAL;

	for (i = 0; i < n; i++) {
		if (!name(&v, &s))
			return -EINVAL;
		if (i == 56) {
			if (strcmp(s, "MFC_PLL_DVFS"))
				return -EINVAL;
			continue;
		}
		k = i >= 57 ? 28 : i % 28;
		if (strncmp(s, i < 28 || i == 57 ? "TOP_MUX_" : "TOP_DIV_", 8) ||
		    strcmp(s + 8, members[k].name))
			return -EINVAL;
	}
	for (i = 0; i < levels; i++)
		if (!word(&v, &rate) || !word(&v, &en) ||
		    (!i && (!en || rate != 690000)) ||
		    (i == 10 && (!en || rate != 468000 || rate < int_min_table[0])))
			return -EINVAL;

	for (i = 0; i <= 10; i++) {
		for (j = 0; j < n; j++) {
			if (!word(&v, &val))
				return -EINVAL;
			if (i && i != 10)
				continue;
			if (j == 56) {
				if (val != (i ? 0 : 598000))
					return -EINVAL;
				continue;
			}
			k = j >= 57 ? 28 : j % 28;
			if (j < 28 || j == 57) {
				if (val >= BIT(members[k].width))
					return -ERANGE;
				src[!!i][k] = val;
			} else {
				if (val > 15)
					return -ERANGE;
				ratio[!!i][k] = val;
			}
		}
	}
	return 0;
}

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
				    src[0][i], ratio[0][i], src[1][i], ratio[1][i]);
	}
	return at;
}

static const struct kernel_param_ops state_ops = { .get = state_get };
module_param_cb(int_state, &state_ops, NULL, 0400);
