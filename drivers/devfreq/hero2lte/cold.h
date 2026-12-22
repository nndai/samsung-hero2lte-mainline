/* SPDX-License-Identifier: GPL-2.0-only */
/* Samsung cpu_cooling.c cpufreq_set_cur_temp() and exynos-devfreq8890.c.
 * Use the colder cluster. A missing or invalid reading requests the margin.
 * Never call into CCF, cpufreq or the PMIC with a thermal zone lock held.
 */
static unsigned long cold_mask = BIT(0) | BIT(1);
static BLOCKING_NOTIFIER_HEAD(bus_cold_chain);
static bool cold_enabled;

bool hero2lte_bus_cold(void)
{
	return READ_ONCE(cold_mask) != 0;
}
EXPORT_SYMBOL_GPL(hero2lte_bus_cold);

int hero2lte_bus_register_cold(struct notifier_block *nb)
{
	return blocking_notifier_chain_register(&bus_cold_chain, nb);
}
EXPORT_SYMBOL_GPL(hero2lte_bus_register_cold);

void hero2lte_bus_unregister_cold(struct notifier_block *nb)
{
	blocking_notifier_chain_unregister(&bus_cold_chain, nb);
}
EXPORT_SYMBOL_GPL(hero2lte_bus_unregister_cold);

static void bus_cold_update(struct work_struct *work)
{
	bool cold = hero2lte_bus_cold();

	scoped_guard(mutex, &bus_lock) {
		if (!cold_enabled)
			return;
		if (int_cold != cold) {
			int ret;

			int_cold = cold;
			ret = set_int_voltage(int_row, !cold);
			if (ret) {
				hold_boot = true;
				dirty = true;
				dev_err(bus_dev, "cold voltage failed %d, restore=%d\n",
					ret, restore_int());
			}
		}
	}
	/* The MIF client can take the CPU lock. Release the INT lock first. */
	blocking_notifier_call_chain(&bus_cold_chain, cold, NULL);
}
static DECLARE_WORK(bus_cold_work, bus_cold_update);

void hero2lte_bus_temperature(unsigned int cluster, bool valid, int mc)
{
	bool cold = !valid || mc < 15000;

	if (cluster > 1 || test_bit(cluster, &cold_mask) == cold)
		return;
	if (cold)
		set_bit(cluster, &cold_mask);
	else
		clear_bit(cluster, &cold_mask);
	if (READ_ONCE(cold_enabled))
		schedule_work(&bus_cold_work);
}

static void bus_cold_stop(void)
{
	WRITE_ONCE(cold_enabled, false);
	cancel_work_sync(&bus_cold_work);
}
