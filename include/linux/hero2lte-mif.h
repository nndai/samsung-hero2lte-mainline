/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_HERO2LTE_MIF_H
#define _LINUX_HERO2LTE_MIF_H

#include <linux/types.h>

#define HERO2LTE_MIF_BOOT_PLL		3588000000UL
#define HERO2LTE_MIF_TRIAL_PLL		3432000000UL
#define HERO2LTE_MIF_TRIAL_M1_KHZ	1976000U
#define HERO2LTE_MIF_LOW_A53_KHZ		1170000U
#define HERO2LTE_MIF_LOW_M1_KHZ		1456000U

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
	return cluster ? HERO2LTE_MIF_LOW_M1_KHZ : HERO2LTE_MIF_LOW_A53_KHZ;
}

/*
 * The caller holds its own MIF lock and CPU maximum requests across
 * the complete low-rate interval. The callback must run in process
 * context and cannot call back into cpufreq. A successful callback
 * must verify the new clocks on all four channels and their timing.
 * On error the provider must restore the previous verified state.
 */
int hero2lte_mif_transition(unsigned long from_hz, unsigned long to_hz,
			    int (*switch_mif)(void *), void *data);

/* Apply and verify the running INT floor. Zero releases the MIF vote. */
int hero2lte_int_mif_floor(u32 khz);
#endif
