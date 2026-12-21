/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_HERO2LTE_MIF_H
#define _LINUX_HERO2LTE_MIF_H

#include <linux/bitfield.h>
#include <linux/io.h>

#define HERO2LTE_MIF_BOOT_PLL		3588000000UL
#define HERO2LTE_MIF_TRIAL_PLL		3432000000UL
#define HERO2LTE_MIF_TRIAL_M1_KHZ	1976000U
#define HERO2LTE_MIF_LOW_A53_KHZ		1170000U
#define HERO2LTE_MIF_LOW_M1_KHZ		1456000U

/* The ECT MIF_PLL column is zero for these three board OPPs. Use
 * BUS3_PLL in Hz, including the fractional rate of the 421 MHz row.
 */
static inline bool hero2lte_mif_uses_bus3(unsigned long hz)
{
	return hz == 1352000000UL || hz == 1092000000UL || hz == 841750000UL;
}

/* PSCDC writes the muxes behind CCF. Read the source selected by the
 * hardware, including the TOP gate and the one-hot mux status fields.
 * Samsung 57af758d S5E8890-cmu.c and dfs_mif_get_rate().
 */
static inline bool hero2lte_bus3_pll_ok(void __iomem *top, unsigned long hz)
{
	u32 con = readl(top + 0x160);
	u32 m = FIELD_GET(GENMASK(25, 16), con);
	u32 p = FIELD_GET(GENMASK(13, 8), con);
	u32 s = FIELD_GET(GENMASK(2, 0), con);

	if (!hero2lte_mif_uses_bus3(hz) || !p ||
	    (con & (BIT(31) | BIT(29))) != (BIT(31) | BIT(29)) ||
	    26000000ULL * m != (u64)hz * (p << s))
		return false;

	return (readl(top + 0x20c) & BIT(12)) &&
	       FIELD_GET(GENMASK(13, 12), readl(top + 0x50c)) == BIT(1);
}

static inline bool hero2lte_mif_bus3_ok(void __iomem *top, unsigned long hz)
{
	return hero2lte_bus3_pll_ok(top, hz) &&
	       FIELD_GET(GENMASK(14, 12), readl(top + 0x388)) == 3 &&
	       FIELD_GET(GENMASK(19, 12), readl(top + 0x688)) == BIT(3) &&
	       (readl(top + 0x998) & BIT(0));
}

static inline bool hero2lte_mif_has_pll(unsigned long hz)
{
	switch (hz) {
	case HERO2LTE_MIF_BOOT_PLL:
	case HERO2LTE_MIF_TRIAL_PLL:
	case 3078400000UL:
	case 2704000000UL:
	case 2288000000UL:
	case 2028000000UL:
	case 1690000000UL:
		return true;
	default:
		return false;
	}
}

static inline unsigned int hero2lte_mif_cpu_cap(unsigned long hz,
					       unsigned int cluster)
{
	if (!hz || hz == HERO2LTE_MIF_BOOT_PLL)
		return ~0U;
	if (hz == HERO2LTE_MIF_TRIAL_PLL)
		return cluster ? HERO2LTE_MIF_TRIAL_M1_KHZ : ~0U;
	/* RAM qualification holds both policies at the lowest board OPP. */
	if (hero2lte_mif_uses_bus3(hz))
		return cluster ? 728000U : 442000U;
	return cluster ? HERO2LTE_MIF_LOW_M1_KHZ : HERO2LTE_MIF_LOW_A53_KHZ;
}

/*
 * The caller holds its own MIF lock and CPU maximum requests across
 * the complete low-rate interval. Rates identify the physical source,
 * either MIF_PLL or BUS3_PLL. The callback must run in process
 * context and cannot call back into cpufreq. A successful callback
 * must verify the new clocks on all four channels and their timing.
 * On error the provider must restore the previous verified state.
 */
int hero2lte_mif_transition(unsigned long from_hz, unsigned long to_hz,
			    int (*switch_mif)(void *), void *data);

/* Apply and verify the running INT floor. Zero releases the MIF vote. */
int hero2lte_int_mif_floor(u32 khz);
#endif
