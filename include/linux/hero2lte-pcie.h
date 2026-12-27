/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _LINUX_HERO2LTE_PCIE_H
#define _LINUX_HERO2LTE_PCIE_H
#include <linux/types.h>
struct device;

#if IS_ENABLED(CONFIG_PCI_EXYNOS8890_HERO2LTE) && IS_ENABLED(CONFIG_PCIEASPM)
void hero_wifi_ready(struct device *dev);
void hero_wifi_traffic(struct device *dev, unsigned int bytes);
void hero_wifi_fault(struct device *dev);
#else
static inline void hero_wifi_ready(struct device *dev) {}
static inline void hero_wifi_traffic(struct device *dev, unsigned int bytes) {}
static inline void hero_wifi_fault(struct device *dev) {}
#endif
#endif
