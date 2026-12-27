/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Exynos8890 MIF, Samsung 57af758d exynos8890.dtsi,
 * exynos-mp-cpufreq.c and governor_simpleexynos.c.
 * Copyright (C) 2011 Samsung Electronics
 *
 * With use_get_dev=false, devfreq_simple_exynos_func() returns the
 * minimum QoS request, clamped by any maximum. No usage polling.
 * Aggregate the CPU votes here. Nesting a device PM QoS update for INT
 * inside a MIF PM QoS notifier would re-enter dev_pm_qos_mtx on Linux 7.3.
 */
#include <linux/workqueue.h>

#define MIF_BOOT_QOS_SECONDS	40
#define MIF_UPPER_LAST		2	/* 1539 MHz, above the Vth crossing */

static DEFINE_MUTEX(auto_control_lock);
static bool auto_boot_hold;
static int auto_error;

#include "mif-pressure.h"

static bool mif_direct_pll;
module_param(mif_direct_pll, bool, 0600);
MODULE_PARM_DESC(mif_direct_pll, "Allow automatic 1014/1352 MHz MIF PLL transitions");

struct mif_demand {
	u32 cpu[2], floor;
	unsigned int target;
};

static struct mif_demand mif_demand_now(void)
{
	struct mif_demand req;

	lockdep_assert_held(&bus_lock);
	scoped_guard(spinlock, &vote_lock) {
		req.cpu[0] = votes.rate[0];
		req.cpu[1] = votes.rate[1];
		req.floor = mif_levels[votes.level];
		req.target = min_t(unsigned int, votes.level, MIF_OPPS - 1);
		if (!auto_full)
			req.target = min_t(unsigned int, req.target,
					   mif_pll_trial ? MIF_PLL_LAST : MIF_UPPER_LAST);
	}
	if (pressure_ready && (pressure_boost || pressure_mode == PRESSURE_FORCE))
		req.target = min_t(unsigned int, req.target, PRESSURE_LEVEL);
	if (!req.cpu[0] || !req.cpu[1] || auto_boot_hold || auto_error)
		req.target = 0;
	/* The ECT minimum and the trial CPU ceilings must both hold. */
	while (req.target) {
		unsigned long hz = mif_source_hz(req.target);

		if (req.cpu[0] <= mif_cpu_limit(hz, 0) &&
		    req.cpu[1] <= mif_cpu_limit(hz, 1))
			break;
		req.target--;
	}
	return req;
}

static int mif_auto_move(unsigned int target, bool direct)
{
	int ret;

	lockdep_assert_held(&bus_lock);
	while (live_level != target) {
		unsigned int next = live_level < target ? live_level + 1 : live_level - 1;
		unsigned int skip = live_level < target ? next + 1 : next - 1;
		bool jump = direct && auto_full && mif_pll_trial &&
			    skip >= min(live_level, target) &&
			    skip <= max(live_level, target) &&
			    mif_direct_pair(live_level, skip);

		ret = mif_step(jump ? skip : next, jump);
		if (ret)
			return ret;
	}
	return 0;
}

static void mif_auto_update(void)
{
	struct mif_demand req;
	int ret;

	lockdep_assert_held(&bus_lock);
	if (!auto_active || auto_boot_hold || auto_error)
		return;
	req = mif_demand_now();
	ret = mif_auto_move(req.target, READ_ONCE(mif_direct_pll));
	if (!ret)
		return;

	/* Freeze further requests after the first refusal. If an earlier
	 * step completed, return by verified steps to the boot frequency.
	 * A failure inside PSCDC goes through the existing restart path.
	 */
	auto_error = ret;
	live_trial_error = ret;
	ret = mif_auto_move(0, false);
	pr_err("hero_mif: automatic request %u kHz failed %d, restore=%d current=%u\n",
	       mif_levels[req.target], auto_error, ret, mif_levels[live_level]);
}

/* Called outside vote_lock by the sleepable cpufreq transition chain.
 * Complete an upward request before cpufreq enters hero_target().
 * Its own cap check still applies if the request cannot be satisfied.
 */
static void mif_auto_event(void)
{
	if (!READ_ONCE(auto_active))
		return;
	guard(mutex)(&bus_lock);
	mif_auto_update();
	pressure_kick();
}

static void mif_auto_release_boot(struct work_struct *work)
{
	guard(mutex)(&bus_lock);
	auto_boot_hold = false;
	mif_auto_update();
	pressure_kick();
}
static DECLARE_DELAYED_WORK(mif_boot_work, mif_auto_release_boot);

static int mif_auto_check_boot(void)
{
	int ret = mif_check_supply();

	if (!ret)
		ret = mif_verify_source(0);
	if (!ret)
		ret = verify_ect_clocks(0);
	return ret;
}

/* Called with bus_lock held. The voltage callback needs all four PHY
 * mappings and a pinned BUCK1 handle, just like the PSCDC path.
 */
static int mif_cold_set(bool cold)
{
	int ret;

	if (!mif_bus3_trial || cold == mif_cold)
		return 0;
	ret = mif_check_supply();
	if (!ret)
		ret = mif_pscdc_idle();
	if (!ret)
		ret = mif_live_voltage(hero2lte_bus_uv(asv.mif[live_level], cold));
	if (!ret)
		mif_cold = cold;
	return ret;
}

static int mif_temperature(struct notifier_block *nb, unsigned long cold, void *ptr)
{
	int ret;

	guard(mutex)(&bus_lock);
	if (!auto_active)
		return NOTIFY_DONE;
	ret = mif_cold_set(cold);
	if (ret) {
		auto_error = ret;
		pr_err("hero_mif: cold voltage change failed %d\n", ret);
	}
	return notifier_from_errno(ret);
}

static struct notifier_block mif_cold_nb = { .notifier_call = mif_temperature };

static int mif_auto_start(bool full, bool pll)
{
	typeof(&hero2lte_mif_transition) interlock;
	unsigned int last = full ? MIF_OPPS - 1 : pll ? MIF_PLL_LAST : MIF_UPPER_LAST;
	bool entered = false;
	unsigned int i;
	int ret;

	guard(mutex)(&bus_lock);
	ret = mif_check_profile();
	if (ret)
		return ret;
	if (!votes.active || auto_active || trial_failed || live_level ||
	    gate_acquired || bus3_held || mif_dvs_active)
		return -EBUSY;
	if (mif_bus3_trial ? !full : pll != mif_pll_trial)
		return -EPERM;
	if (mif_ubuntu_enable) {
		if ((!pll && !mif_bus3_trial) || !mif_ubuntu_trial ||
		    !of_property_read_bool(of_root, "samsung,hero2lte-mif-auto-ubuntu") ||
		    trial_armed || trial_complete || live_switches)
			return -EPERM;
	} else if (full || pll) {
		/* Same module lifetime, both physical Vth directions and
		 * every selected row before accepting automatic requests.
		 */
		if ((IS_ENABLED(CONFIG_SCSI_UFSHCD) && !mif_pll_trial) || !trial_complete ||
		    live_trial_error || manual_steps != 2 * last ||
		    live_switches != manual_steps)
			return -EPERM;
		if (mif_pll_trial && (vth_down != 1 || vth_up != 1))
			return -EPROTO;
	} else if (trial_armed || trial_complete || live_switches) {
		return -EBUSY;
	}
	ret = mif_pscdc_idle();
	if (!ret)
		ret = init_mif_tables();
	if (ret)
		return ret;
	for (i = 0; i <= last; i++) {
		ret = mif_validate_source(i);
		if (!ret)
			ret = mif_check_cpu_caps(i);
		if (ret)
			return ret;
	}
	for (i = 0; i < 2; i++) {
		u32 rate = cpufreq_quick_get(i * 4);

		if (!rate)
			return -EAGAIN;
		mif_vote_set(i, rate, true, false);
	}
	interlock = symbol_get(hero2lte_mif_transition);
	if (!interlock)
		return -ENODEV;
	ret = interlock(HERO2LTE_MIF_BOOT_PLL, HERO2LTE_MIF_BOOT_PLL,
			mif_no_change, &entered);
	symbol_put(hero2lte_mif_transition);
	if (ret || !entered)
		return ret ?: -EIO;
	ret = acquire_live_resources();
	if (ret)
		return ret;
	live_buck = regulator_get_optional(NULL, "vdd_buck1");
	if (IS_ERR(live_buck)) {
		release_live_resources();
		return PTR_ERR(live_buck);
	}
	ret = read_calibration(&auto_training);
	if (!ret && (auto_training.phy_offset.magic != PHY_OFFSET_CONFIG_MAGIC ||
		     auto_training.vref.write.vref))
		ret = -EILSEQ;
	if (!ret)
		ret = mif_auto_check_boot();
	if (!ret && mif_ubuntu_enable)
		ret = mif_check_mem_supply();
	if (!ret)
		ret = mif_apply_int_floor(0);
	if (!ret && mif_bus3_trial)
		ret = mif_cold_set(hero2lte_bus_cold());
	if (ret || !try_module_get(THIS_MODULE)) {
		regulator_put(live_buck);
		memzero_explicit(&auto_training, sizeof(auto_training));
		release_live_resources();
		return ret ?: -ENODEV;
	}

	/* Keep the MMIO mappings, clock handles and provider pinned until
	 * the last verified step back to 1794 MHz, including boot holds.
	 */
	auto_error = 0;
	live_trial_error = 0;
	trial_complete = false;
	pressure_ready = full && mif_bus3_trial && mif_ubuntu_enable &&
			 mif_levels[PRESSURE_LEVEL] == 1352000;
	auto_full = full;
	auto_boot_hold = true;
	WRITE_ONCE(auto_active, true);
	schedule_delayed_work(&mif_boot_work, MIF_BOOT_QOS_SECONDS * HZ);
	return 0;
}

static int mif_auto_stop(void)
{
	int ret;

	lockdep_assert_held(&auto_control_lock);
	if (!READ_ONCE(auto_active))
		return 0;
	cancel_delayed_work_sync(&mif_boot_work);
	pressure_stop();
	guard(mutex)(&bus_lock);
	auto_boot_hold = false;
	ret = mif_auto_move(0, false);
	if (!ret)
		ret = mif_cold_set(false);
	if (!ret)
		ret = mif_auto_check_boot();
	if (ret) {
		auto_error = ret;
		live_trial_error = ret;
		return ret;
	}
	WRITE_ONCE(auto_active, false);
	auto_full = false;
	trial_complete = trial_armed;
	regulator_put(live_buck);
	memzero_explicit(&auto_training, sizeof(auto_training));
	release_live_resources();
	module_put(THIS_MODULE);
	return 0;
}

static int mif_auto_set(const char *value, const struct kernel_param *kp)
{
	bool full = sysfs_streq(value, "full");
	bool pll = sysfs_streq(value, "pll");
	bool enable = full || pll;
	int ret;

	if (!enable) {
		ret = kstrtobool(value, &enable);
		if (ret)
			return ret;
	}
	guard(mutex)(&auto_control_lock);
	return enable ? mif_auto_start(full, pll) : mif_auto_stop();
}

static int mif_auto_get(char *buf, const struct kernel_param *kp)
{
	struct mif_demand req;
	int ret;

	guard(mutex)(&bus_lock);
	ret = auto_active ? 0 : init_mif_tables();
	if (ret)
		return ret;
	req = mif_demand_now();
	return sysfs_emit(buf,
			  "active=%u hold=%u a53=%u m1=%u floor=%u target=%u khz=%u error=%d\n",
			  auto_active, auto_boot_hold, req.cpu[0], req.cpu[1],
			  req.floor, mif_levels[req.target], mif_levels[live_level], auto_error);
}

static const struct kernel_param_ops mif_auto_ops = {
	.set = mif_auto_set,
	.get = mif_auto_get,
};
module_param_cb(mif_auto, &mif_auto_ops, NULL, 0600);
MODULE_PARM_DESC(mif_auto, "CPU-driven MIF: 1 upper, pll or full after matching RAM sweep, 0 stop");

/* 4.4 exynos8890_bus_mif.c caps MIF at 421 MHz for reboot. The native
 * port must lower both CPU policies first. Never override a failed vote
 * or a hardware clock check. Kept separate from a normal service stop.
 */
static bool mif_reboot_421;
module_param(mif_reboot_421, bool, 0400);
MODULE_PARM_DESC(mif_reboot_421, "Opt in to Samsung's 421 MHz reboot cap after BUS3 qualification");

static int mif_reboot_floor(void)
{
	static struct freq_qos_request limit[2];
	const unsigned int last = MIF_OPPS - 1;
	unsigned long hz;
	int ret, i;

	lockdep_assert_held(&auto_control_lock);
	cancel_delayed_work_sync(&mif_boot_work);
	pressure_stop();
	scoped_guard(mutex, &bus_lock) {
		hz = mif_source_hz(last);
		if (!auto_full || auto_error || mif_levels[last] != 421000 || hz != 841750000UL)
			return -EPERM;
		auto_boot_hold = true;
	}

	/* PRE/POSTCHANGE acquire bus_lock. Leave it free while the governor
	 * honours the cap. The hardware interlock rechecks the actual PLLs.
	 */
	for (i = 0; i < ARRAY_SIZE(limit); i++) {
		struct cpufreq_policy *policy = cpufreq_cpu_get(4 * i);
		unsigned int cap = hero2lte_mif_limit(hz, i, true);

		if (!policy)
			return -ENODEV;
		ret = freq_qos_add_request(&policy->constraints, &limit[i], FREQ_QOS_MAX, cap);
		if (ret >= 0) {
			cpufreq_update_policy(4 * i);
			ret = cpufreq_driver_target(policy, policy->cpuinfo.min_freq,
						    CPUFREQ_RELATION_L);
			if (!ret && cpufreq_quick_get(4 * i) > cap)
				ret = -EBUSY;
		}
		cpufreq_cpu_put(policy);
		if (ret)
			return ret;
	}
	guard(mutex)(&bus_lock);
	ret = mif_auto_move(last, false);
	if (!ret)
		ret = mif_check_supply() ?: mif_verify_source(last);
	if (!ret)
		ret = verify_ect_clocks(last);
	return ret;
}

static int mif_auto_reboot(struct notifier_block *nb, unsigned long action, void *data)
{
	int ret;

	guard(mutex)(&auto_control_lock);
	if (mif_reboot_421 && mif_bus3_trial && mif_ubuntu_enable && READ_ONCE(auto_active)) {
		ret = mif_reboot_floor();
		if (!ret) {
			pr_notice("hero_mif: verified 421 MHz reboot floor\n");
			return NOTIFY_DONE;
		}
		pr_err("hero_mif: reboot floor failed %d, restoring boot rate\n", ret);
	}
	ret = mif_auto_stop();
	if (ret)
		pr_err("hero_mif: cannot restore boot clocks before reboot: %d\n", ret);
	return NOTIFY_DONE;
}

static struct notifier_block mif_reboot_nb = {
	.notifier_call = mif_auto_reboot,
	.priority = 1, /* Restore MIF before the INT provider. */
};
