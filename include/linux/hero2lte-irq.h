/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_HERO2LTE_IRQ_H
#define _LINUX_HERO2LTE_IRQ_H

#include <linux/device.h>
#include <linux/interrupt.h>
#include <linux/of.h>

/* Optional initial placement only. Do not override later affinity writes. */
static inline void hero2lte_place_irq(struct device *dev, unsigned int irq)
{
#if IS_ENABLED(CONFIG_EXYNOS8890_HERO2LTE_INT) && defined(CONFIG_SMP)
	struct device_node *np;
	int cpu;

	np = of_parse_phandle(dev->of_node, "samsung,hero2lte-irq-cpu", 0);
	if (!np)
		return;
	cpu = of_cpu_node_to_id(np);
	of_node_put(np);
	if (cpu < 0 || !cpu_online(cpu) ||
	    !cpumask_test_cpu(cpu, irq_default_affinity) ||
	    !irq_can_set_affinity(irq))
		return;
	if (irq_set_affinity(irq, cpumask_of(cpu)))
		dev_warn(dev, "cannot route IRQ %u to CPU%d\n", irq, cpu);
#endif
}
#endif
