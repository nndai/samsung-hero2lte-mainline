/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Samsung 57af758d S5E8890-pmu.c g3d_prev(), g3d_config() and
 * pwrcal-pmu.c blkpwr_disable(). G3D off is a one-way RAM trial.
 */

#define G3D_PMU_CONFIG	0x4060
#define G3D_PMU_STATUS	0x4064
#define G3D_PMU_OPTION	0x4068
#define G3D_DURATION0	0x4070
#define G3D_MEMORY_OPT	0x4a68
#define G3D_PLL_USER	0x0200
#define TOP_G3D_PLL_CON0	0x01e0

static void g3d_update(void __iomem *reg, u32 mask, u32 value)
{
	writel((readl(reg) & ~mask) | value, reg);
}

static int g3d_poweroff(void)
{
	struct device_node *pmu __free(device_node) = NULL;
	struct device_node *top __free(device_node) = NULL;
	struct device_node *cmu __free(device_node) = NULL;
	struct device_node *gpu __free(device_node) = NULL;
	void __iomem *pmu_regs, *top_regs = NULL, *g3d_regs = NULL;
	struct resource res;
	u32 status;
	int ret = -ENODEV;

	pmu = of_find_compatible_node(NULL, NULL, "samsung,exynos8890-pmu");
	top = of_find_compatible_node(NULL, NULL, "samsung,exynos8890-cmu-top");
	cmu = of_find_compatible_node(NULL, NULL, "samsung,exynos8890-cmu-g3d");
	gpu = of_find_compatible_node(NULL, NULL, "samsung,exynos8890-mali");

	/* The CMU must have no provider: once the domain is off, reading it
	 * (including via clk_summary or suspend) can cause an external abort.
	 */
	if (!gpu || of_device_is_available(gpu) || !cmu ||
	    of_device_is_available(cmu) || !pmu || !top ||
	    of_address_to_resource(pmu, 0, &res) ||
	    res.start != 0x105c0000 || resource_size(&res) < G3D_MEMORY_OPT + 4 ||
	    of_address_to_resource(top, 0, &res) ||
	    res.start != 0x10570000 || resource_size(&res) < TOP_G3D_PLL_CON0 + 4 ||
	    of_address_to_resource(cmu, 0, &res) ||
	    res.start != 0x14aa0000 || resource_size(&res) < G3D_PLL_USER + 4)
		return -ENODEV;

	pmu_regs = of_iomap(pmu, 0);
	if (!pmu_regs)
		return -ENOMEM;
	status = readl(pmu_regs + G3D_PMU_STATUS) & 0xf;
	if (!status) {
		ret = 0;
		goto out;
	}
	if (status != 0xf || (readl(pmu_regs + G3D_PMU_CONFIG) & 0xf) != 0xf) {
		ret = -EBUSY;
		goto out;
	}
	top_regs = of_iomap(top, 0);
	g3d_regs = of_iomap(cmu, 0);
	if (!top_regs || !g3d_regs) {
		ret = -ENOMEM;
		goto out;
	}

	pr_notice("hero_g3d: park PLL user on oscillator\n");
	g3d_update(g3d_regs + G3D_PLL_USER, BIT(12), 0);
	ret = readl_poll_timeout(g3d_regs + G3D_PLL_USER, status,
				 !(status & (BIT(26) | BIT(12))), 1, 1000);
	if (ret)
		goto reset;
	g3d_update(top_regs + TOP_G3D_PLL_CON0, BIT(31), 0);
	if (readl(top_regs + TOP_G3D_PLL_CON0) & BIT(31)) {
		ret = -EIO;
		goto reset;
	}

	writel(0x1, pmu_regs + G3D_PMU_OPTION);
	g3d_update(pmu_regs + G3D_DURATION0, GENMASK(11, 0), 0x363);
	writel(0x1, pmu_regs + G3D_MEMORY_OPT);
	pr_notice("hero_g3d: request G3D domain off\n");
	g3d_update(pmu_regs + G3D_PMU_CONFIG, 0xf, 0);
	ret = readl_poll_timeout(pmu_regs + G3D_PMU_STATUS, status, !(status & 0xf),
				 2, 10000);
	if (ret)
		goto reset;
	pr_notice("hero_g3d: G3D off verified at PMU\n");
	goto out;
reset:
	pr_emerg("hero_g3d: power-off incomplete, error: %d\n", ret);
out:
	if (g3d_regs)
		iounmap(g3d_regs);
	if (top_regs)
		iounmap(top_regs);
	iounmap(pmu_regs);
	return ret;
}
