// SPDX-License-Identifier: GPL-2.0
/*
 * Samsung Exynos8890 PCIe Wi-Fi host.
 *
 * PHY values and the ELBI sequence are adapted from Samsung's GPLv2
 * pci-exynos8890_cal.c and pci-exynos.c (Copyright 2013 Samsung Electronics).
 */
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/interrupt.h>
#include <linux/hero2lte-pcie.h>
#include <linux/pm_runtime.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/kobject.h>
#include <linux/mfd/syscon.h>
#include <linux/moduleparam.h>
#include <linux/of.h>
#include <linux/pci.h>
#include <linux/hero2lte-irq.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>
#include <linux/workqueue.h>

#include "pcie-designware.h"

#define ELBI_IRQ_PULSE        0x000
#define ELBI_IRQ_ENABLE       0x00c
#define ELBI_LEVEL_ENABLE     0x010
#define ELBI_SPECIAL_ENABLE   0x014
#define ELBI_SW_WAKE          0x018
#define ELBI_LTSSM_ENABLE     0x02c
#define ELBI_L1_WORKAROUND    0x038
#define ELBI_LINK_STATE       0x074
#define ELBI_PM_DSTATE        0x088
#define ELBI_EXIT_L1_MODE     0x0f4
#define ELBI_LINKDOWN_RESET   0x1b8
#define ELBI_CORE_RESET       0x1d0
#define ELBI_PCS_RESET        0x288
#define ELBI_PHY_RESET        0x28c
#define ELBI_MAC_RESET        0x290
#define ELBI_Q_CHANNEL        0x2c8
#define ELBI_INTX             (BIT(0) | BIT(2) | BIT(4) | BIT(6))
#define ELBI_LINK_DOWN        BIT(30)
#define ELBI_IRQ_MASK         (ELBI_INTX | ELBI_LINK_DOWN)

#define PMU_WIFI0_PHY         0x071c
#define FSYS1_WIFI0_TX_CLK    0x230
#define FSYS1_WIFI0_RX_CLK    0x234
#define FSYS1_WIFI0_REF_CLK   0x240
#define PHY_CLK_SELECT        BIT(12)
#define PHY_CLK_IGNORE        BIT(27)

static const unsigned int phy_clk_regs[] = {
	FSYS1_WIFI0_TX_CLK, FSYS1_WIFI0_RX_CLK, FSYS1_WIFI0_REF_CLK,
};

#define NUM_BUS_CLOCKS 5

struct exynos8890_pcie {
	struct dw_pcie pci;
	void __iomem *elbi;
	void __iomem *phy;
	void __iomem *pcs;
	void __iomem *sysreg;
	struct regmap *pmu;
	struct regmap *cmu;
	struct gpio_desc *enable;
	struct gpio_desc *reset;
	struct clk_bulk_data bus_clocks[NUM_BUS_CLOCKS];
	unsigned int saved_mux[ARRAY_SIZE(phy_clk_regs)];
	unsigned int saved_power;
	struct work_struct link_down_work;
	bool notify_link_down;
};

static void update_bits(void __iomem *reg, u32 mask, u32 value)
{
	writel((readl(reg) & ~mask) | value, reg);
}

static void reset_phy_block(void __iomem *reg)
{
	writel(1, reg);
	udelay(10);
	writel(0, reg);
	udelay(10);
	writel(1, reg);
	udelay(10);
}

static int exynos8890_phy_init(struct exynos8890_pcie *host)
{
	/* Channel 0, 26 MHz reference, one lane, Gen 1. */
	static const u8 common[] = {
		0x01, 0x0f, 0xa6, 0x31, 0x90, 0x62, 0x20, 0x00,
		0x00, 0xa7, 0x0a, 0x37, 0x20, 0x08, 0xef, 0xfc,
		0x96, 0x14, 0x00, 0x10, 0x60, 0x01, 0x00, 0x00,
		0x04, 0x10,
	};
	static const u8 lane[] = {
		0x31, 0xf4, 0xf4, 0x80, 0x25, 0x40, 0xd8, 0x03,
		0x35, 0x55, 0x4c, 0xc3, 0x10, 0x54, 0x70, 0xc5,
		0x00, 0x2f, 0x38, 0xa4, 0x00, 0x3b, 0x30, 0x9a,
		0x64, 0x00, 0x1f, 0x83, 0x1b, 0x01, 0xe0, 0x00,
		0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1d,
		0x00,
	};
	unsigned int i;
	int ret;

	update_bits(host->sysreg, BIT(1), 0);
	update_bits(host->sysreg + 0xc, GENMASK(7, 1), 3 << 2);
	reset_phy_block(host->elbi + ELBI_PCS_RESET);

	for (i = 0; i < ARRAY_SIZE(common); i++)
		writel(common[i], host->phy + i * 4);
	for (i = 0; i < ARRAY_SIZE(lane); i++)
		writel(lane[i], host->phy + (0x30 + i) * 4);

	writel(0x14, host->phy + 0x5c * 4);
	writel(0x70, host->pcs + 0xf8);
	update_bits(host->pcs + 0xc, BIT(4), BIT(4));
	reset_phy_block(host->elbi + ELBI_MAC_RESET);
	reset_phy_block(host->elbi + ELBI_PHY_RESET);

	for (i = 0; i < ARRAY_SIZE(phy_clk_regs); i++) {
		ret = regmap_update_bits(host->cmu, phy_clk_regs[i],
					 PHY_CLK_SELECT | PHY_CLK_IGNORE, PHY_CLK_SELECT);
		if (ret)
			return ret;
	}
	update_bits(host->elbi + ELBI_SW_WAKE, BIT(1), 0);
	return 0;
}

static void exynos8890_phy_down(struct exynos8890_pcie *host)
{
	/* exynos_phy_all_pwrdn() from pci-exynos8890_cal.c */
	update_bits(host->phy + 0x15 * 4, GENMASK(6, 3), GENMASK(6, 3));
	writel(0xff, host->phy + 0x4e * 4);
	writel(0x3f, host->phy + 0x4f * 4);
	readl(host->phy + 0x4f * 4);
}

/* Samsung 4.4 exynos_pcie_resumed_phydown() runs before WLAN_REG_ON. */
static int exynos8890_phy_park(struct exynos8890_pcie *host)
{
	unsigned int i;
	int ret;

	ret = exynos8890_phy_init(host);
	if (ret)
		return ret;

	exynos8890_phy_down(host);
	for (i = 0; i < ARRAY_SIZE(phy_clk_regs); i++) {
		ret = regmap_update_bits(host->cmu, phy_clk_regs[i],
					 PHY_CLK_SELECT | PHY_CLK_IGNORE, host->saved_mux[i]);
		if (ret)
			return ret;
	}
	return 0;
}

static bool link_active(u32 state)
{
	state &= 0x1f;
	return state >= 0x0d && state <= 0x14;
}

static bool exynos8890_link_up(struct dw_pcie *pci)
{
	struct exynos8890_pcie *host = container_of(pci, struct exynos8890_pcie, pci);

	return link_active(readl(host->elbi + ELBI_LINK_STATE));
}

#include "hero2lte-wifi-pm.h"

/*
 * Like Samsung 4.4 exynos_pcie_work(), notify outside the ISR. Keep the uevent
 * for old profiles and route native recovery to a separate work item.
 */
static void exynos8890_link_down_work(struct work_struct *work)
{
	struct exynos8890_pcie *host = container_of(work, struct exynos8890_pcie,
						  link_down_work);
	static char *env[] = { "SS7E_PCIE_FAULT=link-down", NULL };

	wifi_link_fault(host);
	kobject_uevent_env(&host->pci.dev->kobj, KOBJ_CHANGE, env);
}

static irqreturn_t exynos8890_irq(int irq, void *data)
{
	struct exynos8890_pcie *host = data;
	u32 status = readl(host->elbi + ELBI_IRQ_PULSE) & ELBI_IRQ_MASK;

	if (!status)
		return IRQ_NONE;
	writel(status, host->elbi + ELBI_IRQ_PULSE);
	if ((status & ELBI_LINK_DOWN) && READ_ONCE(host->notify_link_down)) {
		dev_warn_ratelimited(host->pci.dev,
				     "Wi-Fi PCIe link-down pulse, LTSSM %#x, PM D-state %#x\n",
				     readl(host->elbi + ELBI_LINK_STATE) & 0x1f,
				     readl(host->elbi + ELBI_PM_DSTATE));
		schedule_work(&host->link_down_work);
	}
	return IRQ_HANDLED;
}

static int exynos8890_init(struct dw_pcie_rp *port)
{
	struct dw_pcie *pci = to_dw_pcie_from_pp(port);
	struct exynos8890_pcie *host = container_of(pci, struct exynos8890_pcie, pci);
	int ret, irq;

	dev_info(pci->dev, "Wi-Fi PCIe starting ELBI and PCS setup\n");
	writel(0, host->elbi + ELBI_LTSSM_ENABLE);
	update_bits(host->pcs + 0xec, BIT(3), BIT(3));
	writel(0, host->elbi + ELBI_CORE_RESET);
	udelay(20);
	writel(1, host->elbi + ELBI_CORE_RESET);
	gpiod_set_value_cansleep(host->reset, 0);
	usleep_range(18000, 20000);

	update_bits(host->elbi + ELBI_EXIT_L1_MODE, BIT(0) | BIT(4),
		    BIT(0) | BIT(4));
	writel(BIT(1), host->elbi + ELBI_LINKDOWN_RESET);
	update_bits(host->elbi + ELBI_Q_CHANNEL, GENMASK(1, 0), GENMASK(1, 0));
	dev_info(pci->dev, "Wi-Fi PCIe applying PHY calibration\n");
	ret = exynos8890_phy_init(host);
	if (ret)
		return ret;
	writel(1, host->elbi + ELBI_L1_WORKAROUND);

	/* Channel 0 uses the legacy viewport within its single DBI page. */
	if (dw_pcie_readl_dbi(pci, PCIE_ATU_VIEWPORT) == U32_MAX)
		return dev_err_probe(pci->dev, -ENODEV, "PCIe iATU viewport unavailable\n");

	writel(0, host->elbi + ELBI_LEVEL_ENABLE);
	writel(0, host->elbi + ELBI_SPECIAL_ENABLE);
	writel(ELBI_IRQ_MASK, host->elbi + ELBI_IRQ_PULSE);
	irq = platform_get_irq(to_platform_device(pci->dev), 0);
	if (irq < 0)
		return irq;
	ret = devm_request_irq(pci->dev, irq, exynos8890_irq, IRQF_SHARED,
			       dev_name(pci->dev), host);
	if (!ret) {
		hero2lte_place_irq(pci->dev, irq);
		writel(ELBI_INTX, host->elbi + ELBI_IRQ_ENABLE);
	}
	return ret;
}

static int exynos8890_start_link(struct dw_pcie *pci)
{
	struct exynos8890_pcie *host = container_of(pci, struct exynos8890_pcie, pci);
	u32 state, target;
	int ret;

	dev_info(pci->dev, "Wi-Fi PCIe programming DesignWare DBI\n");
	dw_pcie_writel_dbi(pci, 0xb40, 0x1a); /* 26 MHz AUX clock */
	target = dw_pcie_readw_dbi(pci, 0x70 + PCI_EXP_LNKCTL2);
	target &= ~PCI_EXP_LNKCTL2_TLS;
	dw_pcie_writew_dbi(pci, 0x70 + PCI_EXP_LNKCTL2,
			   target | PCI_EXP_LNKCTL2_TLS_2_5GT);
	update_bits(host->sysreg + 0xc, BIT(16) | BIT(14) | BIT(12),
		    BIT(14) | BIT(12));
	update_bits(host->pcs + 0xec, BIT(3), 0);

	writel(1, host->elbi + ELBI_LTSSM_ENABLE);
	ret = readl_poll_timeout(host->elbi + ELBI_LINK_STATE, state,
				 link_active(state), 10, 250000);
	if (ret) {
		dev_err(pci->dev, "Wi-Fi link training timed out (LTSSM %#x)\n",
			state & 0x1f);
		return ret;
	}
	dev_info(pci->dev, "Wi-Fi PCIe link active (LTSSM %#x)\n", state & 0x1f);

	return 0;
}

static const struct dw_pcie_ops exynos8890_pcie_ops = {
	.link_up = exynos8890_link_up,
	.start_link = exynos8890_start_link,
};

static const struct dw_pcie_host_ops exynos8890_host_ops = {
	.init = exynos8890_init,
};

static int exynos8890_pcie_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct exynos8890_pcie *host;
	void __iomem **regs[4];
	static const char * const names[] = { "elbi", "phy", "sysreg", "pcs" };
	static const char * const bus_names[] = { "pclk", "dbi", "slv", "mstr", "pcie_bus" };
	unsigned int i;
	int ret;

	if (!of_machine_is_compatible("samsung,hero2lte") || pci_msi_enabled())
		return -ENODEV;
	host = devm_kzalloc(dev, sizeof(*host), GFP_KERNEL);
	if (!host)
		return -ENOMEM;

	host->pci.dev = dev;
	INIT_WORK(&host->link_down_work, exynos8890_link_down_work);
	host->pci.ops = &exynos8890_pcie_ops;
	host->pci.pp.ops = &exynos8890_host_ops;
	regs[0] = &host->elbi;
	regs[1] = &host->phy;
	regs[2] = &host->sysreg;
	regs[3] = &host->pcs;
	for (i = 0; i < ARRAY_SIZE(names); i++) {
		*regs[i] = devm_ioremap_resource(dev,
				platform_get_resource_byname(pdev, IORESOURCE_MEM, names[i]));
		if (IS_ERR(*regs[i]))
			return PTR_ERR(*regs[i]);
	}
	host->pci.elbi_base = host->elbi;

	host->pmu = syscon_regmap_lookup_by_phandle(dev->of_node, "samsung,pmu");
	if (IS_ERR(host->pmu))
		return PTR_ERR(host->pmu);
	host->cmu = syscon_regmap_lookup_by_phandle(dev->of_node, "samsung,fsys1");
	if (IS_ERR(host->cmu))
		return PTR_ERR(host->cmu);
	for (i = 0; i < ARRAY_SIZE(phy_clk_regs); i++) {
		ret = regmap_read(host->cmu, phy_clk_regs[i], &host->saved_mux[i]);
		if (ret)
			return ret;
	}
	ret = regmap_read(host->pmu, PMU_WIFI0_PHY, &host->saved_power);
	if (ret)
		return ret;
	for (i = 0; i < NUM_BUS_CLOCKS; i++)
		host->bus_clocks[i].id = bus_names[i];
	ret = devm_clk_bulk_get(dev, NUM_BUS_CLOCKS, host->bus_clocks);
	if (ret)
		return ret;
	host->reset = devm_gpiod_get(dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(host->reset))
		return PTR_ERR(host->reset);
	host->enable = devm_gpiod_get(dev, "enable", GPIOD_OUT_LOW);
	if (IS_ERR(host->enable))
		return PTR_ERR(host->enable);

	dev_info(dev, "Wi-Fi PCIe GPJ1 configured, enabling channel clocks\n");
	ret = clk_bulk_prepare_enable(NUM_BUS_CLOCKS, host->bus_clocks);
	if (ret)
		return ret;
	ret = regmap_update_bits(host->pmu, PMU_WIFI0_PHY, BIT(0), BIT(0));
	if (ret)
		goto disable_wlan;

	/* Hold PERST and WLAN_EN inactive during initial PHY calibration. */
	writel(0, host->elbi + ELBI_LTSSM_ENABLE);
	ret = exynos8890_phy_park(host);
	if (ret)
		goto restore_phy;

	gpiod_set_value_cansleep(host->enable, 1);
	msleep(200);
	dev_info(dev, "Wi-Fi PCIe PHY power on, clearing PHY power-down\n");
	update_bits(host->phy + 0x15 * 4, GENMASK(6, 3), 0);
	writel(0, host->phy + 0x4e * 4);
	writel(0, host->phy + 0x4f * 4);
	wifi_start(host);
	ret = dw_pcie_host_init(&host->pci.pp);
	if (!ret) {
		platform_set_drvdata(pdev, host);
		/* Samsung 4.4 clears stale pulses before enabling Link Down. */
		writel(ELBI_LINK_DOWN, host->elbi + ELBI_IRQ_PULSE);
		WRITE_ONCE(host->notify_link_down, true);
		update_bits(host->elbi + ELBI_IRQ_ENABLE, ELBI_LINK_DOWN, ELBI_LINK_DOWN);
		return 0;
	}

	wifi_stop(host);
	writel(0, host->elbi + ELBI_IRQ_ENABLE);
	writel(0, host->elbi + ELBI_LTSSM_ENABLE);
	exynos8890_phy_down(host);
restore_phy:
	for (i = 0; i < ARRAY_SIZE(phy_clk_regs); i++)
		regmap_update_bits(host->cmu, phy_clk_regs[i],
				   PHY_CLK_SELECT | PHY_CLK_IGNORE, host->saved_mux[i]);
	regmap_update_bits(host->pmu, PMU_WIFI0_PHY, BIT(0), host->saved_power);
disable_wlan:
	gpiod_set_value_cansleep(host->reset, 1);
	gpiod_set_value_cansleep(host->enable, 0);
	clk_bulk_disable_unprepare(NUM_BUS_CLOCKS, host->bus_clocks);
	return ret;
}

static void exynos8890_pcie_remove(struct platform_device *pdev)
{
	struct exynos8890_pcie *host = platform_get_drvdata(pdev);
	unsigned int i;

	WRITE_ONCE(host->notify_link_down, false);
	update_bits(host->elbi + ELBI_IRQ_ENABLE, ELBI_LINK_DOWN, 0);
	synchronize_irq(platform_get_irq(pdev, 0));
	cancel_work_sync(&host->link_down_work);
	wifi_stop(host);
	/* Quiesce the endpoint driver before asserting PERST or dropping power. */
	dw_pcie_host_deinit(&host->pci.pp);
	writel(0, host->elbi + ELBI_IRQ_ENABLE);
	devm_free_irq(&pdev->dev, platform_get_irq(pdev, 0), host);
	gpiod_set_value_cansleep(host->reset, 1);
	writel(0, host->elbi + ELBI_LTSSM_ENABLE);
	exynos8890_phy_down(host);
	gpiod_set_value_cansleep(host->enable, 0);
	for (i = 0; i < ARRAY_SIZE(phy_clk_regs); i++)
		regmap_update_bits(host->cmu, phy_clk_regs[i],
				   PHY_CLK_SELECT | PHY_CLK_IGNORE, host->saved_mux[i]);
	regmap_update_bits(host->pmu, PMU_WIFI0_PHY, BIT(0), host->saved_power);
	clk_bulk_disable_unprepare(NUM_BUS_CLOCKS, host->bus_clocks);
}

static const struct of_device_id exynos8890_pcie_match[] = {
	{ .compatible = "samsung,hero2lte-wifi-pcie" },
	{ }
};

static struct platform_driver exynos8890_pcie_driver = {
	.probe = exynos8890_pcie_probe,
	.remove = exynos8890_pcie_remove,
	.driver = {
		.name = "exynos8890-wifi-pcie",
		.of_match_table = exynos8890_pcie_match,
		.probe_type = PROBE_PREFER_ASYNCHRONOUS,
	},
};

/*
 * Run this bring-up only after PID 1 and the recovery watchdog are active.
 * The RAM probe exposes a single USB command for setting this parameter.
 */
static int exynos8890_probe_request(const char *value, const struct kernel_param *param)
{
	static bool registered;
	bool requested;
	int ret;

	if (kstrtobool(value, &requested) || !requested ||
	    system_state != SYSTEM_RUNNING ||
	    !of_machine_is_compatible("samsung,hero2lte"))
		return -EINVAL;
	if (registered)
		return 0;

	pr_info("hero2lte: Wi-Fi PCIe probe requested\n");
	ret = platform_driver_register(&exynos8890_pcie_driver);
	registered = !ret;
	return ret;
}

static const struct kernel_param_ops exynos8890_probe_ops = {
	.set = exynos8890_probe_request,
};

module_param_cb(start, &exynos8890_probe_ops, NULL, 0200);
