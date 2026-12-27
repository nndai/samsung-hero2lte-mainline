/* SPDX-License-Identifier: GPL-2.0 */
/* SM-G935F has one dedicated Wi-Fi host. The recovery work must outlive
 * ->remove(), since device_reprobe() frees the original devres itself.
 */
#ifdef CONFIG_PCIEASPM
static struct pci_dev *rc, *ep;
#include "hero2lte-l1ss.h"

static DEFINE_SPINLOCK(wifi_lock);
static DEFINE_MUTEX(wifi_power_lock);
static struct exynos8890_pcie *wifi_host;
static struct device *reset_dev;
static unsigned long window, hold_until, allow_after, next_retry;
static unsigned int window_bytes, recoveries, switches, failures;
static enum profile applied;
static bool blocked, manual_off, kernel_recovery;
static void wifi_policy_work(struct work_struct *work);
static void wifi_recover_work(struct work_struct *work);
static DECLARE_DELAYED_WORK(policy_work, wifi_policy_work);
static DECLARE_DELAYED_WORK(reset_work, wifi_recover_work);
module_param(kernel_recovery, bool, 0444);
module_param(recoveries, uint, 0444);
module_param(switches, uint, 0444);
module_param(failures, uint, 0444);

static void wifi_queue_reset(struct device *dev)
{
	unsigned long delay = 0;

	lockdep_assert_held(&wifi_lock);
	if (reset_dev || manual_off || recoveries >= 3)
		return;
	blocked = true;
	if (recoveries && time_before(jiffies, next_retry))
		delay = next_retry - jiffies;
	reset_dev = get_device(dev);
	queue_delayed_work(system_freezable_wq, &reset_work, delay);
}

static void wifi_recover_work(struct work_struct *work)
{
	struct device *dev;
	int ret = 0;

	mutex_lock(&wifi_power_lock);
	spin_lock_irq(&wifi_lock);
	dev = reset_dev;
	if (!manual_off && kernel_recovery) {
		recoveries++;
		next_retry = jiffies + 15 * HZ;
		spin_unlock_irq(&wifi_lock);
		dev_warn(dev, "Wi-Fi PCIe recovery %u/3, fallback to L1\n", recoveries);
		ret = device_reprobe(dev);
		spin_lock_irq(&wifi_lock);
	}
	reset_dev = NULL;
	if (ret < 0 || (!manual_off && !wifi_host))
		wifi_queue_reset(dev);
	spin_unlock_irq(&wifi_lock);
	put_device(dev);
	mutex_unlock(&wifi_power_lock);
}

static void wifi_link_fault(struct exynos8890_pcie *host)
{
	unsigned long flags;

	spin_lock_irqsave(&wifi_lock, flags);
	if (wifi_host == host)
		wifi_queue_reset(host->pci.dev);
	spin_unlock_irqrestore(&wifi_lock, flags);
}

void hero_wifi_fault(struct device *dev)
{
	unsigned long flags;

	spin_lock_irqsave(&wifi_lock, flags);
	if (wifi_host && ep && dev == &ep->dev)
		wifi_queue_reset(wifi_host->pci.dev);
	spin_unlock_irqrestore(&wifi_lock, flags);
}
EXPORT_SYMBOL_GPL(hero_wifi_fault);

void hero_wifi_ready(struct device *dev)
{
	struct pci_dev *child = to_pci_dev(dev);
	struct pci_dev *parent = pci_upstream_bridge(child);

	if (!parent || !parent->bus->bridge || child->vendor != 0x14e4 ||
	    child->device != 0x4415 || parent->vendor != 0x16c3 || parent->device != 0xabcd)
		return;
	spin_lock_irq(&wifi_lock);
	if (wifi_host && !ep && parent->bus->bridge->parent == wifi_host->pci.dev) {
		ep = pci_dev_get(child);
		rc = parent;
		window = hold_until = jiffies;
		window_bytes = 0;
		allow_after = jiffies + 40 * HZ;
		if (!blocked)
			queue_delayed_work(system_freezable_wq, &policy_work, 40 * HZ);
	}
	spin_unlock_irq(&wifi_lock);
}
EXPORT_SYMBOL_GPL(hero_wifi_ready);

/* Samsung Argos threshold (150 Mbit/s), 100 ms windows, 1 s quiet time.
 * Only a threshold crossing schedules work. Idle links have no polling.
 */
void hero_wifi_traffic(struct device *dev, unsigned int bytes)
{
	const unsigned int limit = 150 * 125 * 100;
	unsigned long flags, now;

	if (!READ_ONCE(kernel_recovery) || READ_ONCE(blocked))
		return;
	spin_lock_irqsave(&wifi_lock, flags);
	if (!wifi_host || !ep || dev != &ep->dev || blocked)
		goto out;
	now = jiffies;
	if (time_after_eq(now, window + msecs_to_jiffies(100))) {
		window = now;
		window_bytes = 0;
	}
	if (window_bytes < limit) {
		window_bytes += min(bytes, limit - window_bytes);
		if (window_bytes == limit) {
			hold_until = now + HZ;
			if (time_after_eq(now, allow_after) && applied != BUSY)
				mod_delayed_work(system_freezable_wq, &policy_work, 0);
		}
	}
out:
	spin_unlock_irqrestore(&wifi_lock, flags);
}
EXPORT_SYMBOL_GPL(hero_wifi_traffic);

static void wifi_policy_work(struct work_struct *work)
{
	enum profile target;
	unsigned long now;
	int ret = 0, undo = 0;

	spin_lock_irq(&wifi_lock);
	if (!wifi_host || !ep || blocked) {
		spin_unlock_irq(&wifi_lock);
		return;
	}
	now = jiffies;
	target = time_before(now, hold_until) ? BUSY : DEEP;
	spin_unlock_irq(&wifi_lock);

	/* ->remove cancels this work before PCI teardown or clock gating. */
	if (target != applied) {
		pci_lock_rescan_remove();
		if (!pci_device_is_present(ep) || !ep->driver ||
		    pm_runtime_get_if_active(&ep->dev) <= 0) {
			ret = -ENODEV;
		} else {
			if (applied == BASE)
				ret = preflight();
			if (!ret) {
				ret = program(target);
				if (ret)
					undo = program(BASE);
			}
			pm_runtime_put(&ep->dev);
		}
		pci_unlock_rescan_remove();
	}
	spin_lock_irq(&wifi_lock);
	if (ret) {
		failures++;
		blocked = true;
		if (undo && wifi_host)
			wifi_queue_reset(wifi_host->pci.dev);
		if (!undo && ret != -ENODEV)
			applied = BASE;
		pr_warn("hero-wifi: L1SS fallback error=%d restore=%d\n", ret, undo);
	} else if (target != applied) {
		applied = target;
		switches++;
		if (switches == 1)
			pr_info("hero-wifi: Samsung L1SS profile %u verified\n", target);
	}
	if (wifi_host && !blocked) {
		now = jiffies;
		if (target == BUSY)
			mod_delayed_work(system_freezable_wq, &policy_work,
					 time_before(now, hold_until) ? hold_until - now : 0);
		else if (time_before(now, hold_until))
			mod_delayed_work(system_freezable_wq, &policy_work, 0);
	}
	spin_unlock_irq(&wifi_lock);
}

static int wifi_status(char *buf, const struct kernel_param *kp)
{
	unsigned long flags;
	int len;

	spin_lock_irqsave(&wifi_lock, flags);
	len = sysfs_emit(buf, "host=%u ready=%u profile=%u idle12=%u blocked=%u pending=%u\n",
			 !!wifi_host, !!ep, applied,
			 wifi_host ? !!(readl(wifi_host->elbi + 0x20) & BIT(23)) : 0,
			 blocked, !!reset_dev);
	spin_unlock_irqrestore(&wifi_lock, flags);
	return len;
}

static const struct kernel_param_ops status_ops = { .get = wifi_status };
module_param_cb(wifi_status, &status_ops, NULL, 0444);

static void wifi_start(struct exynos8890_pcie *host)
{
	if (!of_property_read_bool(of_root, "samsung,hero2lte-wifi-powersave"))
		return;
	spin_lock_irq(&wifi_lock);
	wifi_host = host;
	kernel_recovery = true;
	spin_unlock_irq(&wifi_lock);
}

static void wifi_stop(struct exynos8890_pcie *host)
{
	struct pci_dev *child;

	spin_lock_irq(&wifi_lock);
	if (wifi_host != host) {
		spin_unlock_irq(&wifi_lock);
		return;
	}
	wifi_host = NULL;
	spin_unlock_irq(&wifi_lock);
	cancel_delayed_work_sync(&policy_work);
	if (ep && applied != BASE && exynos8890_link_up(&host->pci) &&
	    pci_device_is_present(ep)) {
		pci_lock_rescan_remove();
		if (program(BASE))
			dev_warn(host->pci.dev, "resetting link after L1SS restore failed\n");
		pci_unlock_rescan_remove();
	}
	spin_lock_irq(&wifi_lock);
	child = ep;
	ep = NULL;
	rc = NULL;
	applied = BASE;
	spin_unlock_irq(&wifi_lock);
	pci_dev_put(child);
}

/* Explicit radio off, not loss of association. Preserve the ability to scan. */
static int wifi_power_set(const char *val, const struct kernel_param *kp)
{
	struct device *dev;
	bool on;
	int ret = 0;

	if (!kernel_recovery || kstrtobool(val, &on))
		return -EINVAL;
	dev = bus_find_device_by_name(&platform_bus_type, NULL, "157a0000.pcie");
	if (!dev)
		return -ENODEV;
	mutex_lock(&wifi_power_lock);
	spin_lock_irq(&wifi_lock);
	manual_off = !on;
	spin_unlock_irq(&wifi_lock);
	if (on) {
		ret = device_attach(dev);
		ret = ret > 0 ? 0 : ret ?: -ENODEV;
	} else {
		device_release_driver(dev);
	}
	mutex_unlock(&wifi_power_lock);
	put_device(dev);
	return ret;
}

static const struct kernel_param_ops power_ops = { .set = wifi_power_set };
module_param_cb(wifi_power, &power_ops, NULL, 0200);
#else
static inline void wifi_link_fault(struct exynos8890_pcie *host) {}
static inline void wifi_start(struct exynos8890_pcie *host) {}
static inline void wifi_stop(struct exynos8890_pcie *host) {}
#endif
