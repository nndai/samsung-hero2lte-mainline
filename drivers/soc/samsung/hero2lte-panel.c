// SPDX-License-Identifier: GPL-2.0-only
/* Bootloader scanout handoff for the SM-G935F console. */
#include <linux/delay.h>
#include <linux/io.h>
#include <linux/of.h>
#include <linux/platform_device.h>

#define DECON_CONTROL		0x0000
#define DECON_TRIG		0x0070
#define DECON_LINE		0x008c
#define DECON_FRAME		0x02a0
#define DECON_CMD_MODE		BIT(8)
#define DECON_RUN		BIT(4)
#define DECON_ENABLED		BIT(1)
#define TRIG_AUTO_MASK		BIT(12)
#define TRIG_SW			BIT(8)
#define TRIG_HW_MASK		BIT(5)
#define TRIG_HW_EN		BIT(4)
#define DSIM_PLL_STABLE		BIT(24)

struct hero_panel {
	void __iomem *decon;
	void __iomem *dsim;
};

static void hero_panel_refresh(struct device *dev, struct hero_panel *p)
{
	u32 control = readl(p->decon + DECON_CONTROL);
	u32 trigger = readl(p->decon + DECON_TRIG);
	u32 dsi = readl(p->dsim);
	u32 frame = readl(p->decon + DECON_FRAME);
	u32 line = readl(p->decon + DECON_LINE);
	u32 elapsed, updated;

	/* Only take over a DSI command-mode path already running from S-Boot.
	 * Keep all other mode, clock, GPIO and power settings.
	 */
	if ((control & (DECON_CMD_MODE | DECON_RUN | DECON_ENABLED)) !=
	    (DECON_CMD_MODE | DECON_RUN | DECON_ENABLED) || !(dsi & DSIM_PLL_STABLE)) {
		dev_info(dev, "S-Boot scanout inactive: control=%08x trig=%08x dsi=%08x line=%08x\n",
			 control, trigger, dsi, line);
		return;
	}

	/* 4.4 regs-decon.h and decon_reg_set_trigger(). Leave TE unmasked
	 * on successive frames because fbcon updates the surface in place.
	 */
	updated = (trigger & ~(TRIG_AUTO_MASK | TRIG_SW | TRIG_HW_MASK)) | TRIG_HW_EN;
	if (updated != trigger)
		writel(updated, p->decon + DECON_TRIG);
	msleep(180);
	elapsed = readl(p->decon + DECON_FRAME) - frame;
	dev_info(dev, "DECON handoff: control=%08x trig=%08x->%08x dsi=%08x frames=%u line=%08x\n",
		 control, trigger, readl(p->decon + DECON_TRIG), dsi, elapsed, line);
}

static int hero_panel_probe(struct platform_device *pdev)
{
	struct hero_panel *p;
	struct device *dev = &pdev->dev;

	if (!of_machine_is_compatible("samsung,hero2lte"))
		return -ENODEV;
	p = devm_kzalloc(dev, sizeof(*p), GFP_KERNEL);
	if (!p)
		return -ENOMEM;
	p->decon = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(p->decon))
		return PTR_ERR(p->decon);
	p->dsim = devm_platform_ioremap_resource(pdev, 1);
	if (IS_ERR(p->dsim))
		return PTR_ERR(p->dsim);
	hero_panel_refresh(dev, p);
	return 0;
}

static const struct of_device_id hero_panel_of_match[] = {
	{ .compatible = "samsung,hero2lte-panel-handoff" },
	{}
};

static struct platform_driver hero_panel_driver = {
	.probe = hero_panel_probe,
	.driver = {
		.name = "hero2lte-panel",
		.of_match_table = hero_panel_of_match,
		.suppress_bind_attrs = true,
	},
};
builtin_platform_driver(hero_panel_driver);
