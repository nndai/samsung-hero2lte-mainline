/* SPDX-License-Identifier: GPL-2.0-only */
/* Samsung exynos8890.dtsi: INT domain OPP IDs are not BUS0 rates. */
#define HERO_INT_OPPS 15
static const u32 int_levels[INT_LEVELS] = {
	690000, 680000, 670000, 660000, 650000, 640000, 630000, 620000,
	610000, 600000, 468000, 400000, 336000, 255000, 200000, 168000, 127000,
};

static const u32 int_bus_khz[HERO_INT_OPPS] = {
	528000, 528000, 528000, 468000, 468000, 400000, 400000, 400000,
	400000, 400000, 400000, 400000, 336000, 264000, 200000,
};

/* TOP BUS0/1 and MSCL0/1 use BUS3 / 4 at L2..L4. */
static inline bool int_needs_bus3(unsigned int row)
{
	return row >= 2 && row <= 4;
}

static inline unsigned long int_opp_hz(bool full, unsigned int row)
{
	return (full ? int_levels[row] : int_bus_khz[row]) * 1000UL;
}

static inline bool int_row_enabled(bool full, unsigned int row)
{
	return row < HERO_INT_OPPS && (full || !row || row == 10);
}
