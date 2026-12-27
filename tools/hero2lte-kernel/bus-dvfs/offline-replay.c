// SPDX-License-Identifier: GPL-2.0-only
/* Userspace adapter for check_ect44.py. Live hardware access always aborts. */
#include <assert.h>
#include <errno.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "samsung,exynos8890-cmu.h"

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
#define __iomem
#define BIT(n) (1UL << (n))
#define ALIGN(x, n) (((x) + (n) - 1) & ~((n) - 1))
#define IS_ALIGNED(x, n) (!((x) & ((n) - 1)))
#define ARRAY_SIZE(a) (sizeof(a) / sizeof(*(a)))
#define U16_MAX UINT16_MAX
#define guard(x) (void)
#define bus_lock dummy_lock
static int dummy_lock;
#define pr_err(...) fprintf(stderr, __VA_ARGS__)
#define dsb(x) ((void)0)
#define do_div(x, n) ((x) /= (n))
#define mif_trace(...) ((void)0)
#define pr_warn(...) fprintf(stderr, __VA_ARGS__)
#define pr_info(...) ((void)0)
#define readl_poll_timeout_atomic(...) (abort(), -EIO)
#define writel(...) abort()
#define readl(...) (abort(), 0)
#define sysfs_emit_at(b, at, ...) snprintf((b) + (at), 4096-(at), __VA_ARGS__)
#define sysfs_emit(b, ...) sysfs_emit_at(b, 0, __VA_ARGS__)
#define read_asv(...) 0

static u32 get_unaligned_le32(const void *p)
{
	u32 v;

	memcpy(&v, p, sizeof(v));
	return v;
}

/* Replay a coherent vote snapshot in this single-threaded harness. */
#define lockdep_assert_held(x) ((void)(x))
#define scoped_guard(...)
#define min_t(t, a, b) ((t)(a) < (t)(b) ? (t)(a) : (t)(b))
static bool auto_full, mif_pll_trial, mif_bus3_trial;
static struct { u32 rate[2], level; } votes;
#include "driver.inc"

static void *mif_register(u32 id) { abort(); }
static void mif_live_trigger_pscdc(u32 ctrl) { abort(); }
static int mif_live_bus3_preflight(void) { abort(); }
static int mif_live_voltage(u32 uv) { abort(); }
static int mif_live_vth(bool high) { abort(); }
static int mif_live_clock(struct pwrcal_clk *c, u32 val) { abort(); }

#include "offline-int.h"

static void check_pll_votes(void)
{
	mif_pll_trial = true;
	votes.rate[0] = 442000;
	votes.rate[1] = 1560000;
	votes.level = 5;
	assert(mif_levels[mif_demand_now().target] == 1716000);
	mif_pll_minlock = true;
	assert(mif_levels[mif_demand_now().target] == 1014000);
	votes.rate[1] = 728000;
	votes.rate[0] = 1586000;
	assert(mif_levels[mif_demand_now().target] == 1014000);
	votes.rate[0] = 442000;
	votes.level = 9;
	assert(mif_levels[mif_demand_now().target] == 845000);
	/* A stale low floor must never defeat a CPU ceiling. */
	votes.rate[1] = 2288000;
	assert(mif_levels[mif_demand_now().target] == 1794000);
	votes.rate[1] = 728000;
	auto_error = -EIO;
	assert(!mif_demand_now().target);
	auto_error = 0;
	auto_boot_hold = true;
	assert(!mif_demand_now().target);
	auto_boot_hold = false;
	auto_full = mif_bus3_trial = true;
	mif_pll_minlock = false;
	assert(mif_levels[mif_demand_now().target] == 421000);
	puts("PASS PLL MINLOCK, legacy caps, 845 floor, boot/error holds and BUS3");
}

/* Check actual cpufreq policies against both deployment profiles. */
static void check_cpu_pairs(void)
{
	unsigned int i, j, pairs = 0;

	mif_pll_trial = true;
	mif_pll_minlock = true;
	for (i = 0; i < ARRAY_SIZE(a53_rates); i++) {
		for (j = 0; j < ARRAY_SIZE(m1_rates); j++) {
			u32 a, b, floor;

			votes.rate[0] = a53_rates[i];
			votes.rate[1] = m1_rates[j];
			assert(!exynos_mp_cpufreq_parse_minlock(little, votes.rate[0], &a));
			assert(!exynos_mp_cpufreq_parse_minlock(big, votes.rate[1], &b));
			assert(a || !i);
			assert(b || !j);
			floor = a > b ? a : b;
			if (floor < 421000)
				floor = 421000;
			votes.level = dfs_get_lv(floor);
			assert(votes.level < MIF_OPPS && mif_levels[votes.level] == floor);
			auto_full = mif_bus3_trial = true;
			assert(mif_levels[mif_demand_now().target] == floor);
			pressure_ready = true;
			pressure_boost = true;
			assert(mif_levels[mif_demand_now().target] ==
			       (floor < 1352000 ? 1352000 : floor));
			pressure_boost = false;
			pressure_mode = PRESSURE_FORCE;
			assert(mif_levels[mif_demand_now().target] ==
			       (floor < 1352000 ? 1352000 : floor));
			auto_boot_hold = true;
			assert(!mif_demand_now().target);
			auto_boot_hold = false;
			pressure_mode = PRESSURE_AUTO;
			pressure_ready = false;
			auto_full = mif_bus3_trial = false;
			assert(mif_levels[mif_demand_now().target] ==
			       (floor < 845000 ? 845000 : floor));
			pairs++;
		}
	}
	printf("PASS %u CPU pairs x PLL and BUS3 profiles\n", pairs);
}

int main(void)
{
	char output[4096];
	struct ect_view root, timing;
	u32 version, count, key, hi = 0, offset;
	FILE *file = fopen("ect.bin", "rb");
	unsigned int tables = 0;

	assert(file);
	blob = calloc(ECT_SIZE, 1);
	root.data = blob;
	root.size = fread(blob, 1, ECT_SIZE, file);
	assert(root.size == get_unaligned_le32(root.data + 8));
	fclose(file);
	assert(!lookup(root, true, "TIMING", &timing));
	assert(word(&timing, &version) && take(&timing, 4) && word(&timing, &count));
	while (count--) {
		assert(word(&timing, &key));
		if (version >= 3)
			assert(word(&timing, &hi));
		assert(word(&timing, &offset));
		if (hi || !(key & 1))
			continue;
		assert(offset + 8 <= root.size);
		/* Vendor also ships timing sets for unrelated memory parts. */
		struct ect_view table;
		assert(!lookup(root, true, "TIMING", &table));
		assert(take(&table, offset) && table.size >= 8);
		if (get_unaligned_le32(table.data) != 38 ||
		    get_unaligned_le32(table.data + 4) != 14)
			continue;
		int err = parse_ect(key);
		if (err) {
			struct ect_view dvfs;
			assert(!lookup(root, true, "DVFS", &dvfs));
			fprintf(stderr, "timing key=%x rc=%d int=%d mif=%d\n", key, err,
				parse_int(dvfs), check_mif(dvfs));
			return 1;
		}
		assert(!init_mif_tables());
		assert(replay_levels(output, MIF_OPPS) > 0);
		if (!strstr(output, "simulated=180 busy=blocked live=0")) {
			fprintf(stderr, "timing %x %s", key, output);
			return 1;
		}
		for (int i = 0; i < MIF_OPPS; i++)
			asv.mif[i] = hero2lte_bus_uv(asv.mif[i], true);
		memset(sw_volt_table, 0, sizeof(sw_volt_table));
		assert(replay_levels(output, MIF_OPPS) > 0);
		assert(strstr(output, "simulated=180 busy=blocked live=0"));
		for (int i = 0; i < MIF_OPPS; i++)
			asv.mif[i] -= 25000;
		memset(sw_volt_table, 0, sizeof(sw_volt_table));
		tables++;
	}
	assert(tables);
	printf("PASS timing tables=%u x 2 temperatures x 180 MIF transitions, busy PHY blocked\n", tables);
	for (int i = 0; i < MIF_OPPS; i++) {
		unsigned long hz = (matrix[i][0] ?: matrix[i][MIF_N-1]) * 1000UL;

		assert((hz + 1000000) / 2000000 == mif_levels[i] / 1000);
		printf("CAP %u %u %u\n", mif_levels[i], hero2lte_mif_limit(hz, 0, true),
		       hero2lte_mif_limit(hz, 1, true));
	}
	assert(!hero2lte_mif_limit(572000000, 0, true));
	assert(!hero2lte_mif_limit(416000000, 1, true));
	check_pll_votes();
	check_cpu_pairs();
	check_int();
	free(blob);
	return 0;
}
