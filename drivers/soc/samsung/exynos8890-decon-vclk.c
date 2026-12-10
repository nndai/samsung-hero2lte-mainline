// SPDX-License-Identifier: GPL-2.0-only
/*
 * Exynos8890 DECON_F video clock
 *
 * S-Boot turns the panel on and leaves DECON_F scanning out in command mode,
 * with its video clock (VCLK) on the 26 MHz oscillator. On the Galaxy S7
 * edge (S6E3HF4, 1440x2560, two DSC encoders) one transfer to the panel then
 * takes 24 ms, longer than a 60 Hz refresh, and the panel is updated 30
 * times a second. Samsung's kernel runs VCLK from DISP_PLL at 42 MHz, which
 * takes a transfer down to 11 ms.
 *
 * Switching VCLK's source in the middle of a transfer hangs DECON, so this
 * waits for the line counter to drop back to zero at the end of one and
 * switches in the idle time before the panel's next TE.
 *
 * At the faster clock DECON reads the framebuffer twice as fast, and with
 * the bus at its reset QoS (display and GPU at the same priority, no limit
 * on outstanding requests) a busy GPU starves it: DSI's HSYNC timeout
 * fires mid-frame and the panel stops. Samsung's BTS driver sets the
 * display's ports on the bus (TREX) to real-time priority and caps the
 * GPU's outstanding requests; do the same before switching.
 */

#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/ktime.h>
#include <linux/mod_devicetable.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/workqueue.h>

#define DECON_DISPIF_LINE_COUNT		0x008c
#define DECON_LINE_COUNT_MASK		0xffff
#define DECON_FRAME_ID			0x02a0

/* TREX bus QoS (Samsung's cal_bts8890) */
#define TBTS_CON			0x000
#define TBTS_TKNUPBOUND			0x010
#define TBTS_TKNLOBOUND			0x014
#define TBTS_DEMTH			0x070
#define TBTS_PRMTH			0x074
#define TBTS_DEMQOS			0x080
#define TBTS_DEFQOS			0x084
#define TBTS_PRMQOS			0x088
#define TBTS_TIMEOUT			0x090
#define TBTS_RCON			0x100
#define TBTS_WCON			0x200
#define TBTS_MASK			0x2010
#define TBTS_EMERGENTID			0x2014

#define TBTS_CON_ON			0x1001	/* timeout and urgent on */
#define TBTS_XCON_MO			0x11	/* outstanding-request (MO) mode */

/* bts-exynos8890.c's BS_DEFAULT scenario */
struct decon_bts {
	const char *name;
	u32 priority, mo, timeout;
};

static const struct decon_bts decon_bts[] = {
	{ "bts-disp0-0", 8, 0x10, 0x40 },	/* real time */
	{ "bts-disp0-1", 8, 0x10, 0x40 },
	{ "bts-g3d0", 4, 0x10, 0 },
	{ "bts-g3d1", 4, 0x10, 0 },
};

static int decon_set_bts(struct platform_device *pdev)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(decon_bts); i++) {
		const struct decon_bts *b = &decon_bts[i];
		void __iomem *base;

		base = devm_platform_ioremap_resource_byname(pdev, b->name);
		if (IS_ERR(base))
			return PTR_ERR(base);

		writel(0, base + TBTS_CON);
		writel(0, base + TBTS_RCON);
		writel(0, base + TBTS_WCON);
		writel(b->mo, base + TBTS_TKNUPBOUND);
		writel(b->mo, base + TBTS_TKNLOBOUND);
		writel(b->mo, base + TBTS_DEMTH);
		writel(b->mo, base + TBTS_PRMTH);
		writel(b->priority, base + TBTS_DEMQOS);
		writel(b->priority, base + TBTS_DEFQOS);
		writel(b->priority, base + TBTS_PRMQOS);
		if (b->timeout)
			writel(b->timeout, base + TBTS_TIMEOUT);
		writel(TBTS_XCON_MO, base + TBTS_RCON);
		writel(TBTS_XCON_MO, base + TBTS_WCON);
		writel(0, base + TBTS_EMERGENTID);
		writel(0, base + TBTS_MASK);
		writel(TBTS_CON_ON, base + TBTS_CON);
	}
	return 0;
}

struct decon_vclk {
	struct device *dev;
	void __iomem *regs;
	void __iomem *dsim;
	struct clk *vclk;
	struct clk *vclk_mux;
	struct clk *pll;
	struct clk *pll_mux;
	struct delayed_work watch;
	struct delayed_work switch_work;
	u32 frame;
	u32 switch_delay_ms;
	unsigned int recoveries;
	unsigned int failed;
};

/*
 * The panel watchdog. With the faster VCLK the panel sometimes leaves
 * 60 Hz a few seconds into boot: its TE drops to 30 Hz, or stops and
 * the screen freezes. Why isn't known yet; a sleep-in, sleep-out
 * cycle brings it back (the panel keeps its settings through sleep, as
 * Samsung's driver relies on), so watch DECON's frame counter and do
 * that when the panel falls behind.
 */
#define DSIM_INTSRC			0x0034
#define DSIM_INTSRC_SFR_PH_FIFO_EMPTY	BIT(28)
#define DSIM_PKTHDR			0x003c

#define MIPI_DSI_DCS_SHORT_WRITE	0x05
#define MIPI_DSI_DCS_SHORT_WRITE_PARAM	0x15

#define WATCH_PERIOD_MS			500
#define WATCH_MIN_FRAMES		20	/* of 30 in 500 ms at 60 Hz */
#define WATCH_MAX_TRIES			5

static int dsim_dcs(struct decon_vclk *dv, u8 di, u8 cmd, u8 param)
{
	u32 val;

	writel(DSIM_INTSRC_SFR_PH_FIFO_EMPTY, dv->dsim + DSIM_INTSRC);
	writel(di | cmd << 8 | param << 16, dv->dsim + DSIM_PKTHDR);
	return readl_poll_timeout(dv->dsim + DSIM_INTSRC, val,
				  val & DSIM_INTSRC_SFR_PH_FIFO_EMPTY, 100, 20000);
}

static void panel_sleep_cycle(struct decon_vclk *dv)
{
	dsim_dcs(dv, MIPI_DSI_DCS_SHORT_WRITE, 0x28, 0);	/* display off */
	usleep_range(20000, 21000);
	dsim_dcs(dv, MIPI_DSI_DCS_SHORT_WRITE, 0x10, 0);	/* sleep in */
	msleep(120);
	dsim_dcs(dv, MIPI_DSI_DCS_SHORT_WRITE, 0x11, 0);	/* sleep out */
	msleep(120);
	dsim_dcs(dv, MIPI_DSI_DCS_SHORT_WRITE_PARAM, 0x35, 0);	/* TE on */
	dsim_dcs(dv, MIPI_DSI_DCS_SHORT_WRITE, 0x29, 0);	/* display on */
}

static void decon_vclk_watch(struct work_struct *work)
{
	struct decon_vclk *dv = container_of(work, struct decon_vclk, watch.work);
	u32 frame = readl(dv->regs + DECON_FRAME_ID), frames = frame - dv->frame;
	unsigned long next = msecs_to_jiffies(WATCH_PERIOD_MS);

	if (frames >= WATCH_MIN_FRAMES) {
		dv->failed = 0;
	} else if (dv->failed < WATCH_MAX_TRIES) {
		dv->failed++;
		dv->recoveries++;
		dev_warn(dv->dev, "panel at %u frames/s: sleep in and out (%u)\n",
			 frames * 1000 / WATCH_PERIOD_MS, dv->recoveries);
		panel_sleep_cycle(dv);
	} else {
		next = 10 * HZ;		/* it doesn't help: stop hammering */
	}
	dv->frame = readl(dv->regs + DECON_FRAME_ID);
	schedule_delayed_work(&dv->watch, next);
}

static u32 decon_line(struct decon_vclk *dv)
{
	return readl(dv->regs + DECON_DISPIF_LINE_COUNT) & DECON_LINE_COUNT_MASK;
}

/* wait (up to 100 ms, three 30 Hz frames) for a transfer to end */
static int decon_wait_transfer_end(struct decon_vclk *dv)
{
	ktime_t timeout = ktime_add_ms(ktime_get(), 100);
	u32 prev = decon_line(dv), line;

	while (ktime_before(ktime_get(), timeout)) {
		line = decon_line(dv);
		if (prev && !line)
			return 0;
		prev = line;
		cpu_relax();
	}
	return -ETIMEDOUT;
}

static void decon_vclk_switch(struct work_struct *work)
{
	struct decon_vclk *dv = container_of(work, struct decon_vclk, switch_work.work);
	struct device *dev = dv->dev;
	u32 frame;
	int ret;

	ret = decon_wait_transfer_end(dv);
	if (ret) {
		/* DECON isn't running: switching can't catch it mid-transfer */
		dev_info(dev, "no transfer to the panel seen\n");
	}
	ret = clk_set_parent(dv->vclk_mux, dv->pll_mux);
	if (ret) {
		dev_err(dev, "switching VCLK to the PLL: %d\n", ret);
		return;
	}

	frame = readl(dv->regs + DECON_FRAME_ID);
	msleep(100);
	dev_info(dev, "VCLK %lu Hz, %u frames in 100 ms\n", clk_get_rate(dv->vclk),
		 readl(dv->regs + DECON_FRAME_ID) - frame);
	dv->frame = readl(dv->regs + DECON_FRAME_ID);
	schedule_delayed_work(&dv->watch, msecs_to_jiffies(WATCH_PERIOD_MS));
}

static int decon_vclk_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct decon_vclk *dv;
	u32 rate;
	int ret;

	dv = devm_kzalloc(dev, sizeof(*dv), GFP_KERNEL);
	if (!dv)
		return -ENOMEM;
	dv->dev = dev;

	dv->regs = devm_platform_ioremap_resource_byname(pdev, "decon");
	if (IS_ERR(dv->regs))
		return PTR_ERR(dv->regs);
	dv->dsim = devm_platform_ioremap_resource_byname(pdev, "dsim");
	if (IS_ERR(dv->dsim))
		return PTR_ERR(dv->dsim);

	dv->pll = devm_clk_get(dev, "pll");
	if (IS_ERR(dv->pll))
		return dev_err_probe(dev, PTR_ERR(dv->pll), "getting the PLL\n");
	dv->pll_mux = devm_clk_get(dev, "pll_mux");
	if (IS_ERR(dv->pll_mux))
		return dev_err_probe(dev, PTR_ERR(dv->pll_mux), "getting the PLL mux\n");
	dv->vclk_mux = devm_clk_get(dev, "vclk_mux");
	if (IS_ERR(dv->vclk_mux))
		return dev_err_probe(dev, PTR_ERR(dv->vclk_mux), "getting the VCLK mux\n");
	/* the gate DECON gets VCLK through: keep it, and the PLL, on */
	dv->vclk = devm_clk_get_enabled(dev, "vclk");
	if (IS_ERR(dv->vclk))
		return dev_err_probe(dev, PTR_ERR(dv->vclk), "getting VCLK\n");

	if (of_property_read_u32(dev->of_node, "samsung,vclk-rate", &rate))
		return dev_err_probe(dev, -EINVAL, "no samsung,vclk-rate\n");

	ret = decon_set_bts(pdev);
	if (ret)
		return dev_err_probe(dev, ret, "setting the bus QoS\n");

	/* nothing runs from DISP_PLL yet: set it up before DECON uses it */
	ret = clk_set_rate(dv->pll, rate);
	if (ret)
		return dev_err_probe(dev, ret, "setting the PLL to %u Hz\n", rate);
	ret = clk_set_parent(dv->pll_mux, dv->pll);
	if (ret)
		return dev_err_probe(dev, ret, "selecting the PLL\n");

	INIT_DELAYED_WORK(&dv->watch, decon_vclk_watch);
	INIT_DELAYED_WORK(&dv->switch_work, decon_vclk_switch);
	/*
	 * Not right away: early in boot, about 17 s in, something trips a panel
	 * that already runs at 60 Hz (TE drops to 30 Hz or stops) in some boots.
	 * What isn't known; nothing trips it afterwards, so wait until then.
	 */
	of_property_read_u32(dev->of_node, "samsung,switch-delay-ms", &dv->switch_delay_ms);
	schedule_delayed_work(&dv->switch_work, msecs_to_jiffies(dv->switch_delay_ms));
	return 0;
}

static const struct of_device_id decon_vclk_of_match[] = {
	{ .compatible = "samsung,exynos8890-decon-vclk" },
	{ }
};

static struct platform_driver decon_vclk_driver = {
	.probe = decon_vclk_probe,
	.driver = {
		.name = "exynos8890-decon-vclk",
		.of_match_table = decon_vclk_of_match,
		.suppress_bind_attrs = true,
	},
};
builtin_platform_driver(decon_vclk_driver);
