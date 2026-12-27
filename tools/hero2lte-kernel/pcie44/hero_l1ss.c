// SPDX-License-Identifier: GPL-2.0
/* Bounded, non-persistent SM-G935F Wi-Fi L1SS trial. No PCI capability fixups. */
#include <linux/delay.h>
#include <linux/module.h>
#include <linux/netdevice.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/pci.h>
#include <linux/pm_runtime.h>
#include <linux/suspend.h>
#include <net/net_namespace.h>

static unsigned int mode;
module_param(mode, uint, 0400);
MODULE_PARM_DESC(mode, "0 inspect, 1 timings, 2 L1.1, 3 Samsung L1.2");
static unsigned int seconds = 5;
module_param(seconds, uint, 0400);
static unsigned int samples, idle12, high_windows;
module_param(samples, uint, 0400);
module_param(idle12, uint, 0400);
module_param(high_windows, uint, 0400);
static struct pci_dev *rc, *ep;
static struct net_device *wifi;
static void __iomem *elbi;

#include "../../../drivers/pci/controller/dwc/hero2lte-l1ss.h"

static u64 traffic(void)
{
	struct rtnl_link_stats64 buf;
	const struct rtnl_link_stats64 *s = dev_get_stats(wifi, &buf);

	return s->rx_bytes + s->tx_bytes;
}

/* Keep rebind out of a transaction, never out of the observation interval. */
static bool same_device(void)
{
	struct pci_dev *present = pci_get_domain_bus_and_slot(0, 1, 0);
	bool same = present == ep && !pci_dev_is_disconnected(ep) && ep->driver;

	pci_dev_put(present);
	return same;
}

static int trial(void)
{
	unsigned long start;
	u64 bytes;
	int ret, undo;
	bool busy = false;
	unsigned int i;

	ret = preflight();
	pr_info("hero_l1ss: preflight=%d mode=%u\n", ret, mode);
	if (ret || !mode)
		return ret;
	ret = program(mode);
	if (ret)
		goto restore;
	start = jiffies;
	bytes = traffic();
	for (i = 0; i < seconds * 10; i++) {
		u32 status;
		u64 now;
		unsigned long elapsed;
		bool high;

		pci_unlock_rescan_remove();
		msleep(100);
		pci_lock_rescan_remove();
		if (!same_device())
			return -ENODEV; /* rebind has reset this link */
		status = readl(elbi + 0x20);
		if (status == U32_MAX || !netif_carrier_ok(wifi)) {
			ret = -ENOLINK;
			break;
		}
		samples++;
		if (status & BIT(23))
			idle12++;
		if (i % 10 != 9)
			continue;
		/* Samsung Argos WIFI threshold, aggregate traffic in Mbps. */
		now = traffic();
		elapsed = jiffies_to_msecs(jiffies - start);
		high = now < bytes || now - bytes > (u64)18750 * elapsed;
		bytes = now;
		start = jiffies;
		high_windows += high;
		if (mode >= SHALLOW && high != busy) {
			busy = high;
			ret = program(busy ? BUSY : mode);
			if (ret)
				break;
		}
		if (link_matches(!busy)) {
			ret = -EIO;
			break;
		}
	}
restore:
	undo = program(BASE);
	if (!undo)
		undo = preflight();
	pr_info("hero_l1ss: mode=%u result=%d rollback=%d idle12=%u/%u high=%u\n",
		mode, ret, undo, idle12, samples, high_windows);
	return undo ?: ret;
}

static int __init hero_l1ss_init(void)
{
	struct resource res;
	struct device *host;
	unsigned int flags;
	int ret = -ENODEV;

	if (!of_machine_is_compatible("samsung,hero2lte") || mode > DEEP ||
	    seconds < 1 || seconds > 30 || ktime_get_boottime_seconds() < 40)
		return -EINVAL;

	flags = lock_system_sleep();
	pci_lock_rescan_remove();
	ep = pci_get_domain_bus_and_slot(0, 1, 0);
	if (!ep || !ep->driver || ep->vendor != 0x14e4 || ep->device != 0x4415)
		goto out;
	rc = pci_upstream_bridge(ep);
	if (!rc || rc->vendor != 0x16c3 || rc->device != 0xabcd ||
	    !pci_is_root_bus(rc->bus) || !rc->bus->bridge)
		goto out;
	host = rc->bus->bridge->parent;
	if (!host || !of_device_is_compatible(host->of_node, "samsung,hero2lte-wifi-pcie") ||
	    of_address_to_resource(host->of_node, 2, &res) ||
	    res.start != 0x15660000 || resource_size(&res) != SZ_4K)
		goto out;
	wifi = dev_get_by_name(&init_net, "wlp1s0");
	if (!wifi || wifi->dev.parent != &ep->dev || !netif_carrier_ok(wifi))
		goto put_net;
	elbi = ioremap(res.start, resource_size(&res));
	if (!elbi)
		goto put_net;
	ret = -EBUSY;
	if (pm_runtime_get_if_active(&ep->dev) > 0) {
		if (pm_runtime_get_if_active(&rc->dev) > 0) {
			ret = trial();
			pm_runtime_put(&rc->dev);
		}
		pm_runtime_put(&ep->dev);
	}
	iounmap(elbi);
put_net:
	if (wifi)
		dev_put(wifi);
out:
	pci_dev_put(ep);
	pci_unlock_rescan_remove();
	unlock_system_sleep(flags);
	return ret;
}

static void __exit hero_l1ss_exit(void) {}
module_init(hero_l1ss_init);
module_exit(hero_l1ss_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Timed hero2lte Samsung PCIe L1SS trial with rollback");
