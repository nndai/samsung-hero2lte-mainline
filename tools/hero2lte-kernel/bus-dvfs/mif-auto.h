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
	if (!req.cpu[0] || !req.cpu[1] || auto_boot_hold || auto_error)
		req.target = 0;
	/* The ECT minimum and the trial CPU ceilings must both hold. */
	while (req.target) {
		unsigned long hz = mif_source_hz(req.target);

		if (req.cpu[0] <= hero2lte_mif_cpu_cap(hz, 0) &&
		    req.cpu[1] <= hero2lte_mif_cpu_cap(hz, 1))
			break;
		req.target--;
	}
	return req;
}

static int mif_auto_move(unsigned int target)
{
	int ret;

	lockdep_assert_held(&bus_lock);
	while (live_level != target) {
		unsigned int next = live_level < target ? live_level + 1 : live_level - 1;

		ret = mif_step(next);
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
	ret = mif_auto_move(req.target);
	if (!ret)
		return;

	/* Freeze further requests after the first refusal. If an earlier
	 * step completed, return by verified steps to the boot frequency.
	 * A failure inside PSCDC goes through the existing restart path.
	 */
	auto_error = ret;
	live_trial_error = ret;
	ret = mif_auto_move(0);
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
}

static void mif_auto_release_boot(struct work_struct *work)
{
	guard(mutex)(&bus_lock);
	auto_boot_hold = false;
	mif_auto_update();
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
	if (pll != mif_pll_trial)
		return -EPERM;
	if (mif_ubuntu_enable) {
		if (!pll || !mif_ubuntu_trial ||
		    !of_property_read_bool(of_root, "samsung,hero2lte-mif-auto-ubuntu") ||
		    trial_armed || trial_complete || live_switches)
			return -EPERM;
	} else if (full || pll) {
		/* Same module lifetime, both physical Vth directions and
		 * every selected row. Never expand a storage-enabled profile.
		 */
		if ((IS_ENABLED(CONFIG_SCSI_UFSHCD) && !pll) || !trial_complete ||
		    live_trial_error || manual_steps != 2 * last ||
		    live_switches != manual_steps)
			return -EPERM;
		if (pll && (vth_down != 1 || vth_up != 1))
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
	guard(mutex)(&bus_lock);
	auto_boot_hold = false;
	ret = mif_auto_move(0);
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

static int mif_auto_reboot(struct notifier_block *nb, unsigned long action, void *data)
{
	int ret;

	guard(mutex)(&auto_control_lock);
	ret = mif_auto_stop();
	if (ret)
		pr_err("hero_mif: cannot restore boot clocks before reboot: %d\n", ret);
	return NOTIFY_DONE;
}

static struct notifier_block mif_reboot_nb = {
	.notifier_call = mif_auto_reboot,
	.priority = 1, /* Restore MIF before the INT provider. */
};
