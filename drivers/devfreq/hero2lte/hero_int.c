// SPDX-License-Identifier: GPL-2.0-only
/*
 * Samsung 57af758d exynos-devfreq8890.c, exynos8890_bus_int.c and
 * exynos8890.dtsi. The INT client uses timed boot QoS and zero polling.
 * The original DT continues to use the two qualified BUS0 rates.
 */
#include <linux/hero2lte-mif.h>
#include <linux/pm_qos.h>
#include <linux/reboot.h>
#include <linux/suspend.h>
#include <linux/units.h>
#include <linux/workqueue.h>

#include "ect.h"

static bool scale_voltage = true;
module_param(scale_voltage, bool, 0400);
MODULE_PARM_DESC(scale_voltage, "Scale BUCK4 and LDO8 after clock verification");
static bool enabled = true;
module_param(enabled, bool, 0400);
MODULE_PARM_DESC(enabled, "Enable SM-G935F INT DVFS");

#include "int.h"
#include "cold.h"

#define BOOT_QOS_SECONDS	40

static struct dev_pm_qos_request boot_qos, mif_qos;
static DEFINE_MUTEX(mif_qos_lock);
static bool mif_qos_ready;
static u32 mif_qos_khz;
static void release_boot(struct work_struct *work);

/* MIF holds its CPU lock before calling here. Do not issue a QoS vote
 * from this callback. INT transitions use the same physical TOP CMU.
 */
int hero2lte_int_guard_mif(bool bus3, int (*apply)(void *), void *data)
{
	int ret;

	guard(mutex)(&bus_lock);
	if (!full_int || !READ_ONCE(mif_qos_ready) || !apply)
		return -ENODEV;
	if ((bus3 || bus3_in_use) && int_needs_bus3(int_row))
		return -EBUSY;
	if (int_levels[int_row] < int_floor || verify_clocks(int_row))
		return -EIO;
	ret = apply(data);
	if (!ret)
		bus3_in_use = bus3;
	return ret;
}
EXPORT_SYMBOL_GPL(hero2lte_int_guard_mif);
static DECLARE_DELAYED_WORK(boot_work, release_boot);

/*
 * Samsung exynos8890_bus_mif.c votes for an INT floor. The provider
 * owns the QoS request for its lifetime. MIN_FREQUENCY uses kHz.
 * Updating it can call int_target(), so keep bus_lock out of this path.
 */
int hero2lte_int_mif_floor(u32 khz)
{
	unsigned long actual;
	int ret;

	if (khz > INT_LOW / HZ_PER_KHZ)
		return -ERANGE;

	guard(mutex)(&mif_qos_lock);
	if (!mif_qos_ready)
		return -ENODEV;

	/* Without a MIF client the source is the boot PLL at 1794 MHz. */
	if (full_int && !khz)
		khz = int_min_table[0];
	scoped_guard(mutex, &bus_lock)
		int_floor = khz;
	ret = dev_pm_qos_update_request(&mif_qos, khz);
	if (ret < 0) {
		guard(mutex)(&bus_lock);
		int_floor = mif_qos_khz;
		return ret;
	}
	ret = int_get_freq(bus_dev, &actual);
	if (!ret && actual < khz * HZ_PER_KHZ)
		ret = -ERANGE;
	if (ret) {
		scoped_guard(mutex, &bus_lock)
			int_floor = mif_qos_khz;
		if (dev_pm_qos_update_request(&mif_qos, mif_qos_khz) < 0)
			dev_err(bus_dev, "cannot restore the previous MIF INT floor\n");
	} else {
		mif_qos_khz = khz;
	}
	return ret;
}
EXPORT_SYMBOL_GPL(hero2lte_int_mif_floor);

static void release_boot(struct work_struct *work)
{
	int ret;

	mutex_lock(&bus_lock);
	hold_boot = false;
	mutex_unlock(&bus_lock);
	ret = dev_pm_qos_update_request(&boot_qos, 0);
	if (ret < 0)
		dev_err(bus_dev, "cannot release INT boot QoS: %d\n", ret);
}

/* Restore L0 before reboot even if a userspace maximum is still in effect.
 * Do not hold bus_lock while the PM QoS notifier takes the devfreq lock.
 */
static int force_boot(void)
{
	int ret;

	cancel_delayed_work_sync(&boot_work);
	mutex_lock(&bus_lock);
	hold_boot = true;
	mutex_unlock(&bus_lock);
	ret = dev_pm_qos_update_request(&boot_qos, profile.initial_freq / HZ_PER_KHZ);
	if (ret < 0)
		return ret;
	guard(mutex)(&bus_lock);
	return restore_int();
}

#include "int-traffic.h"

static int reboot_int(struct notifier_block *nb, unsigned long event, void *ptr)
{
	int ret;

	bus_cold_stop();
	hero_int_traffic_stop();
	ret = force_boot();

	if (ret)
		dev_err(bus_dev, "INT restore before reboot failed: %d\n", ret);
	return NOTIFY_DONE;
}

static int sleep_int(struct notifier_block *nb, unsigned long event, void *ptr)
{
	switch (event) {
	case PM_SUSPEND_PREPARE:
	case PM_HIBERNATION_PREPARE:
	case PM_RESTORE_PREPARE:
		return notifier_from_errno(force_boot());
	case PM_POST_SUSPEND:
	case PM_POST_HIBERNATION:
	case PM_POST_RESTORE:
		schedule_delayed_work(&boot_work, BOOT_QOS_SECONDS * HZ);
		break;
	}
	return NOTIFY_DONE;
}

static struct notifier_block reboot_nb = { .notifier_call = reboot_int };
static struct notifier_block sleep_nb = { .notifier_call = sleep_int };

static void stop_int(void)
{
	bus_cold_stop();
	hero_int_traffic_stop();
	cancel_delayed_work_sync(&boot_work);
	mutex_lock(&bus_lock);
	hold_boot = true;
	mutex_unlock(&bus_lock);
	scoped_guard(mutex, &mif_qos_lock) {
		mif_qos_ready = false;
		if (dev_pm_qos_request_active(&mif_qos))
			dev_pm_qos_remove_request(&mif_qos);
	}
	if (dev_pm_qos_request_active(&boot_qos))
		dev_pm_qos_remove_request(&boot_qos);
	int_cleanup();
}

static int __init hero_int_init(void)
{
	int ret;

	if (!enabled || !of_device_is_compatible(of_root, "samsung,hero2lte") ||
	    of_property_read_bool(of_root, "samsung,hero2lte-bus-boot-only"))
		return -ENODEV;
	ret = read_firmware();
	kvfree(blob);
	blob = NULL;
	if (ret)
		return ret;
	ret = prepare_int();
	if (ret)
		goto fail;

	hold_boot = true;
	ret = dev_pm_qos_add_request(bus_dev, &boot_qos, DEV_PM_QOS_MIN_FREQUENCY,
				     profile.initial_freq / HZ_PER_KHZ);
	if (ret < 0)
		goto fail;
	int_floor = full_int ? int_min_table[0] : 0;
	mif_qos_khz = int_floor;
	ret = dev_pm_qos_add_request(bus_dev, &mif_qos, DEV_PM_QOS_MIN_FREQUENCY,
				     int_floor);
	if (ret < 0)
		goto fail;
	df = devfreq_add_device(bus_dev, &profile, DEVFREQ_GOV_POWERSAVE, NULL);
	if (IS_ERR(df)) {
		ret = PTR_ERR(df);
		goto fail;
	}
	ret = register_reboot_notifier(&reboot_nb);
	if (ret)
		goto fail;
	ret = register_pm_notifier(&sleep_nb);
	if (ret) {
		unregister_reboot_notifier(&reboot_nb);
		goto fail;
	}
	scoped_guard(mutex, &mif_qos_lock)
		mif_qos_ready = true;
	if (full_int) {
		WRITE_ONCE(cold_enabled, true);
		schedule_work(&bus_cold_work);
	}
	ret = hero_int_traffic_start();
	if (ret)
		dev_warn(bus_dev, "INT traffic QoS unavailable: %d\n", ret);
	schedule_delayed_work(&boot_work, BOOT_QOS_SECONDS * HZ);
	dev_info(bus_dev, "INT boot QoS %us, voltage scaling %s\n",
		 BOOT_QOS_SECONDS, scale_voltage ? "on" : "off");
	return 0;
fail:
	stop_int();
	return ret;
}
late_initcall_sync(hero_int_init);

static void __exit hero_int_exit(void)
{
	unregister_pm_notifier(&sleep_nb);
	unregister_reboot_notifier(&reboot_nb);
	stop_int();
}
module_exit(hero_int_exit);

MODULE_DESCRIPTION("Samsung Galaxy S7 edge internal bus DVFS");
MODULE_LICENSE("GPL");
