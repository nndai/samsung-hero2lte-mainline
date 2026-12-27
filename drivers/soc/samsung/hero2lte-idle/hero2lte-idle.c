// SPDX-License-Identifier: GPL-2.0-only
/*
 * Command-mode idle for the S-Boot display on SM-G935F.
 * DECON trigger and line wait from Samsung 4.4 decon_reg_8890.c:
 * Copyright 2013-2015 Samsung Electronics
 * Jiun Yu <jiun.yu@samsung.com>
 * HS clock from Samsung 4.4 decon_8890/dsim_reg_8890.c and regs-dsim.h
 * Copyright 2013-2015 Samsung Electronics
 * Jiun Yu <jiun.yu@samsung.com>, Seuni Park <seuni.park@samsung.com>
 */
#include <linux/bitfield.h>
#include <linux/clk.h>
#include <linux/clk-provider.h>
#include <linux/delay.h>
#include <linux/i2c.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/ioport.h>
#include <linux/mfd/samsung/s2mps16.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of_address.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>
#include <video/mipi_display.h>

#include <dt-bindings/clock/samsung,exynos8890-cmu.h>

#include "disp-poweroff.h"
#include "gpu-poweroff.h"
#include "media-poweroff.h"

#define DECON_CONTROL			0x0000
#define DECON_ENABLE			(BIT(1) | BIT(0))
#define DECON_RUN_STATUS		BIT(4)
#define DECON_RUNNING			(BIT(8) | BIT(4) | BIT(1))
#define DECON_SHADOW_UPDATE		0x0060
#define DECON_SHADOW_GLOBAL		BIT(31)
#define HW_SW_TRIG_CONTROL		0x0070
#define HW_TRIG_EN			BIT(4)
#define HW_TRIG_MASK			BIT(5)
#define DISPIF_LINE_COUNT		0x008c
#define FRAME_ID			0x02a0
#define DSIM_PLL_STABLE			BIT(24)
#define DSIM_DPHY_STATUS		0x0008
#define DSIM_STATUS_STOP_STATE_CLK	BIT(8)
#define DSIM_STATUS_ULPS_CLK		BIT(9)
#define DSIM_STATUS_ULPS_DAT		GENMASK(7, 4)
#define DSIM_STATUS_TX_READY_HS_CLK	BIT(10)
#define DSIM_SWRST			0x000c
#define DSIM_SWRST_RESET		BIT(0)
#define DSIM_CLKCTRL			0x0010
#define DSIM_CLKCTRL_BYTECLK_EN	BIT(17)
#define DSIM_CLKCTRL_ESCCLK_EN		BIT(16)
#define DSIM_CLKCTRL_LANE_ESCCLK_EN	GENMASK(12, 8)
#define DSIM_CLKCTRL_ESC_PRESCALER	GENMASK(15, 0)
#define DSIM_CLKCTRL_TX_REQUEST_HSCLK	BIT(20)
#define DSIM_ESCMODE			0x001c
#define DSIM_ESCMODE_ULPS_ENTER		(BIT(3) | BIT(1))
#define DSIM_ESCMODE_ULPS_EXIT		(BIT(2) | BIT(0))
#define DSIM_CONFIG			0x0030
#define DSIM_CONFIG_NONCONTINUOUS_CLOCK_LANE	BIT(31)
#define DSIM_CONFIG_LANES		GENMASK(4, 0)
#define DSIM_INTSRC			0x0034
#define DSIM_INTMSK			0x0038
#define DSIM_INTMSK_TRANSFER		(BIT(29) | BIT(28) | BIT(24) | BIT(18) | BIT(15))
#define DSIM_PLLCTRL			0x0094
#define DSIM_PLLCTRL_PLL_EN		BIT(23)
#define DSIM_PLL_CTRL1			0x0098
#define DSIM_PLL_CTRL2			0x009c
#define DSIM_PKTHDR			0x003c
#define DSIM_SFR_CTRL			0x0048
#define DSIM_SFR_CTRL_STANDBY		BIT(4)
#define DSIM_FIFOCTRL			0x004c
#define DSIM_CMD_CONFIG			0x0078
#define DSIM_HEADER_DONE		BIT(28)
#define DSIM_HEADER_EMPTY		BIT(10)
#define DSIM_PACKET_GO_ENABLE		BIT(21)

/* Samsung pwrcal/S5E8890/S5E8890-cmusfr.h and disp0_post(). */
#define QCH_CTRL_DECON0			0x2010
#define QCH_CTRL_DSIM0			0x2020
#define QSTATE_CTRL_DSIM0		0x240c
#define QSTATE_CTRL_DECON0		0x2438
#define HWACG_QCH_ENABLE		0x000f1001
#define HWACG_QCH_DISABLE		0x000f1000
#define HWACG_QSTATE_CLOCK_ENABLE	0x00000003

enum panel_idle {
	REFRESH,
	HOLD_FRAME,
	DISPLAY_OFF,
};

/* The handoff driver runs only at probe. It has no runtime writers. */
static struct platform_device *panel;
static void __iomem *decon, *dsim;
static DEFINE_MUTEX(panel_lock);
static enum panel_idle mode;
static void __iomem *disp0;
static bool gated;
static bool hs_stopped;
static bool ulps_requested;
static bool ulps_exit_ack;
static bool pipeline_stopped;

static int restore_ulps(void);

/* Keep DISP0 powered and leave all secure clocks and shared buses alone.
 * The handoff owns DECON0 and DSIM0 exclusively. The CMU driver sets
 * these four fields once at probe, before the module can be loaded.
 */
static int disp0_check(bool enabled)
{
	u32 qch = enabled ? HWACG_QCH_ENABLE : HWACG_QCH_DISABLE;
	u32 state = enabled ? HWACG_QSTATE_CLOCK_ENABLE : 0;

	if (!disp0)
		return -ENODEV;
	if ((readl(disp0 + QCH_CTRL_DECON0) & HWACG_QCH_ENABLE) != qch ||
	    (readl(disp0 + QCH_CTRL_DSIM0) & HWACG_QCH_ENABLE) != qch ||
	    (readl(disp0 + QSTATE_CTRL_DSIM0) & 3) != state ||
	    (readl(disp0 + QSTATE_CTRL_DECON0) & 3) != state)
		return -EIO;
	return 0;
}

static int disp0_restore(void)
{
	int ret;

	if (!gated)
		return 0;
	writel(0, disp0 + QSTATE_CTRL_DECON0);
	writel(0, disp0 + QSTATE_CTRL_DSIM0);
	writel(HWACG_QCH_DISABLE, disp0 + QCH_CTRL_DSIM0);
	writel(HWACG_QCH_DISABLE, disp0 + QCH_CTRL_DECON0);
	ret = disp0_check(false);
	if (!ret)
		gated = false;
	return ret;
}

static int disp0_enable(void)
{
	int ret;

	if (mode == REFRESH)
		return -EBUSY;
	ret = disp0_check(gated);
	if (ret || gated)
		return ret;

	writel(HWACG_QCH_ENABLE, disp0 + QCH_CTRL_DECON0);
	writel(HWACG_QCH_ENABLE, disp0 + QCH_CTRL_DSIM0);
	writel(HWACG_QSTATE_CLOCK_ENABLE, disp0 + QSTATE_CTRL_DSIM0);
	writel(HWACG_QSTATE_CLOCK_ENABLE, disp0 + QSTATE_CTRL_DECON0);
	gated = true;
	ret = disp0_check(true);
	if (ret)
		disp0_restore();
	return ret;
}

static void decon_reg_set_trigger(bool enable)
{
	u32 val = readl(decon + HW_SW_TRIG_CONTROL);

	if (enable)
		val &= ~HW_TRIG_MASK;
	else
		val |= HW_TRIG_MASK;
	writel(val, decon + HW_SW_TRIG_CONTROL);
}

/* DECON0/DISPIF0, as in the command-mode path of decon_reg_stop(). */
static int decon_reg_wait_linecnt_is_zero_timeout(unsigned long timeout)
{
	unsigned long delay_time = 100;
	unsigned long cnt = timeout / delay_time;
	u32 linecnt;

	do {
		linecnt = readl(decon + DISPIF_LINE_COUNT) & 0xffff;
		if (!linecnt)
			break;
		cnt--;
		udelay(delay_time);
	} while (cnt);

	if (!cnt)
		return -EBUSY;
	return 0;
}

/* S6E3HF4 short-write path from the tested hero2lte-panel.c (4848c8bcf). */
static int panel_dcs_short_write(u8 command)
{
	u32 config, value;
	int ret;

	ret = readl_poll_timeout(dsim + DSIM_FIFOCTRL, value,
				 value & DSIM_HEADER_EMPTY, 50, 40000);
	if (ret)
		return ret;

	config = readl(dsim + DSIM_CMD_CONFIG);
	writel(config & ~DSIM_PACKET_GO_ENABLE, dsim + DSIM_CMD_CONFIG);
	writel(DSIM_HEADER_DONE, dsim + DSIM_INTSRC);
	writel(MIPI_DSI_DCS_SHORT_WRITE | (command << 8), dsim + DSIM_PKTHDR);
	ret = readl_poll_timeout(dsim + DSIM_INTSRC, value,
				 value & DSIM_HEADER_DONE, 50, 40000);
	if (!ret)
		writel(DSIM_HEADER_DONE, dsim + DSIM_INTSRC);
	writel(config, dsim + DSIM_CMD_CONFIG);
	return ret;
}

static int panel_display_enable(bool enable)
{
	return panel_dcs_short_write(enable ? MIPI_DCS_SET_DISPLAY_ON :
					    MIPI_DCS_SET_DISPLAY_OFF);
}

static bool panel_running(void)
{
	return (readl(decon + DECON_CONTROL) & DECON_RUNNING) == DECON_RUNNING &&
	       (readl(decon + HW_SW_TRIG_CONTROL) & HW_TRIG_EN) &&
	       (readl(dsim) & DSIM_PLL_STABLE);
}

/* dsim_reg_set_hs_clock() and dsim_reg_wait_hs_clk_ready(), DSIM0 only.
 * Keep standby, byte/escape clocks, PHY and PLL as set by the bootloader.
 */
static int dsim_reg_set_hs_clock(bool en)
{
	bool noncont = readl(dsim + DSIM_CONFIG) & DSIM_CONFIG_NONCONTINUOUS_CLOCK_LANE;
	u32 val = readl(dsim + DSIM_CLKCTRL);
	unsigned int cnt = 1000;

	if (en)
		val |= DSIM_CLKCTRL_TX_REQUEST_HSCLK;
	else
		val &= ~DSIM_CLKCTRL_TX_REQUEST_HSCLK;
	writel(val, dsim + DSIM_CLKCTRL);
	if (!!(readl(dsim + DSIM_CLKCTRL) & DSIM_CLKCTRL_TX_REQUEST_HSCLK) != en)
		return -EIO;
	if (en && !noncont) {
		do {
			val = readl(dsim + DSIM_DPHY_STATUS);
			cnt--;
			udelay(10);
		} while (!(val & DSIM_STATUS_TX_READY_HS_CLK) && cnt);
		if (!cnt)
			return -EBUSY;
	}
	return 0;
}

static int restore_hs(void)
{
	int ret;

	if (ulps_requested) {
		ret = restore_ulps();
		if (ret)
			return ret;
	}
	if (!hs_stopped)
		return 0;
	ret = dsim_reg_set_hs_clock(true);
	if (!ret)
		hs_stopped = false;
	return ret;
}

static int stop_hs(void)
{
	u32 val;
	int ret;

	if (mode != HOLD_FRAME || gated || !panel_running() ||
	    !(readl(decon + HW_SW_TRIG_CONTROL) & HW_TRIG_MASK) ||
	    !(readl(dsim + DSIM_FIFOCTRL) & DSIM_HEADER_EMPTY) ||
	    !(readl(dsim + DSIM_CLKCTRL) & DSIM_CLKCTRL_TX_REQUEST_HSCLK) ||
	    !(readl(dsim + DSIM_DPHY_STATUS) & DSIM_STATUS_TX_READY_HS_CLK))
		return -EBUSY;
	hs_stopped = true;
	ret = dsim_reg_set_hs_clock(false);
	if (!ret)
		ret = readl_poll_timeout(dsim + DSIM_DPHY_STATUS, val,
					 (val & DSIM_STATUS_STOP_STATE_CLK) &&
					 !(val & DSIM_STATUS_TX_READY_HS_CLK), 10, 10000);
	if (ret)
		return restore_hs() ?: ret;
	return 0;
}

/* Samsung Mobile DDI sequence from dsim_reg_set_smddi_ulps().
 * This stage keeps the DISP0 and PHY power domains on.
 */
static void dsim_ulps_request(u32 mask, bool set)
{
	u32 val = readl(dsim + DSIM_ESCMODE);

	writel(set ? val | mask : val & ~mask, dsim + DSIM_ESCMODE);
}

static int dsim_ulps_wait(bool entered)
{
	u32 val, mask = DSIM_STATUS_ULPS_DAT | DSIM_STATUS_ULPS_CLK;

	return readl_poll_timeout(dsim + DSIM_DPHY_STATUS, val,
				  (val & mask) == (entered ? mask : 0), 10, 10000);
}

static int restore_ulps(void)
{
	u32 val;
	int ret, entry;

	/* dsim_reg_exit_ulps_and_start(): retain the vendor HS/standby
	 * preamble so the DDI observes the expected lane level.
	 */
	dsim_reg_set_hs_clock(true);
	val = readl(dsim + DSIM_SFR_CTRL);
	writel(val | DSIM_SFR_CTRL_STANDBY, dsim + DSIM_SFR_CTRL);
	ret = dsim_reg_set_hs_clock(false);
	if (ret)
		return ret;
	dsim_ulps_request(DSIM_ESCMODE_ULPS_ENTER, true);
	entry = dsim_ulps_wait(true);
	dsim_ulps_request(DSIM_ESCMODE_ULPS_EXIT, true);
	ret = dsim_ulps_wait(false);
	if (!ret) {
		udelay(1000);
		dsim_ulps_request(DSIM_ESCMODE_ULPS_EXIT, false);
		dsim_ulps_request(DSIM_ESCMODE_ULPS_ENTER, false);
		ulps_exit_ack = true;
		ulps_requested = false;
		return 0;
	}
	dsim_ulps_request(DSIM_ESCMODE_ULPS_EXIT | DSIM_ESCMODE_ULPS_ENTER, false);
	return entry ?: ret;
}

static int enter_ulps(void)
{
	int ret;

	/* Hero2lte S6E3HF4 is a Samsung four-data-lane command-mode panel. */
	if ((readl(dsim + DSIM_CONFIG) & DSIM_CONFIG_LANES) != DSIM_CONFIG_LANES ||
	    !(readl(dsim + DSIM_SFR_CTRL) & DSIM_SFR_CTRL_STANDBY) ||
	    (readl(dsim + DSIM_ESCMODE) & (DSIM_ESCMODE_ULPS_ENTER | DSIM_ESCMODE_ULPS_EXIT)))
		return -EBUSY;
	ret = stop_hs();
	if (ret)
		return ret;
	ulps_requested = true;
	ulps_exit_ack = false;
	dsim_ulps_request(DSIM_ESCMODE_ULPS_ENTER, true);
	ret = dsim_ulps_wait(true);
	dsim_ulps_request(DSIM_ESCMODE_ULPS_ENTER, false);
	if (ret)
		return restore_hs() ?: ret;
	return 0;
}

static int resume_refresh(void)
{
	int ret = 0;

	if (mode == DISPLAY_OFF)
		ret = panel_display_enable(true);
	decon_reg_set_trigger(true);
	if (!ret)
		mode = REFRESH;
	return ret;
}

/* Samsung 4.4 decon_reg_direct_on_off() and global shadow update.
 * Retain the mode and DSC registers by omitting the software reset.
 */
static int set_decon_running(bool enable)
{
	u32 val = readl(decon + DECON_CONTROL);

	writel(enable ? val | DECON_ENABLE : val & ~DECON_ENABLE,
	       decon + DECON_CONTROL);
	writel(DECON_SHADOW_GLOBAL, decon + DECON_SHADOW_UPDATE);
	return readl_poll_timeout(decon + DECON_CONTROL, val,
				  !!(val & DECON_RUN_STATUS) == enable, 10, 20000);
}

static int set_panel_idle(unsigned int target)
{
	int ret;

	if (target > DISPLAY_OFF)
		return -EINVAL;
	if (target == mode)
		return 0;
	ret = restore_hs();
	if (ret)
		return ret;
	if (pipeline_stopped) {
		ret = set_decon_running(true);
		if (ret)
			return ret;
		pipeline_stopped = false;
	}
	ret = disp0_restore();
	if (ret)
		return ret;
	if (!target)
		return resume_refresh();
	if (!panel_running())
		return -EIO;

	if (mode == REFRESH) {
		decon_reg_set_trigger(false);
		ret = decon_reg_wait_linecnt_is_zero_timeout(50000);
		if (ret) {
			decon_reg_set_trigger(true);
			return ret;
		}
		mode = HOLD_FRAME;
	}

	/* Keep the hardware trigger masked until the console needs a frame.
	 * Resetting DECON here would lose the bootloader's DSC timing.
	 */
	if (target != mode) {
		ret = panel_display_enable(target != DISPLAY_OFF);
		if (ret) {
			mode = DISPLAY_OFF;
			resume_refresh();
			return ret;
		}
		mode = target;
	}
	return 0;
}

static ssize_t panel_idle_show(struct device *dev,
			       struct device_attribute *attr, char *buf)
{
	guard(mutex)(&panel_lock);
	return sysfs_emit(buf, "%u\n", mode);
}

static ssize_t panel_idle_store(struct device *dev,
				struct device_attribute *attr,
				const char *buf, size_t count)
{
	unsigned int target;
	int ret;

	ret = kstrtouint(buf, 0, &target);
	if (ret)
		return ret;
	guard(mutex)(&panel_lock);
	ret = set_panel_idle(target);
	return ret ? ret : count;
}
static DEVICE_ATTR_RW(panel_idle);

static ssize_t frame_id_show(struct device *dev, struct device_attribute *attr,
			     char *buf)
{
	guard(mutex)(&panel_lock);
	return sysfs_emit(buf, "%u\n", readl(decon + FRAME_ID));
}
static DEVICE_ATTR_RO(frame_id);

static ssize_t disp0_hwacg_show(struct device *dev,
				struct device_attribute *attr, char *buf)
{
	int ret;

	guard(mutex)(&panel_lock);
	ret = disp0_check(gated);
	return ret ? ret : sysfs_emit(buf, "%u\n", gated);
}

static ssize_t disp0_hwacg_store(struct device *dev,
				 struct device_attribute *attr,
				 const char *buf, size_t count)
{
	bool enable;
	int ret;

	ret = kstrtobool(buf, &enable);
	if (ret)
		return ret;
	guard(mutex)(&panel_lock);
	if (hs_stopped)
		return -EBUSY;
	ret = enable ? disp0_enable() : disp0_restore();
	return ret ? ret : count;
}
static DEVICE_ATTR_RW(disp0_hwacg);

static ssize_t dsim_hs_idle_show(struct device *dev,
				 struct device_attribute *attr, char *buf)
{
	guard(mutex)(&panel_lock);
	return sysfs_emit(buf, "%u\n", hs_stopped);
}

static ssize_t dsim_hs_idle_store(struct device *dev,
				  struct device_attribute *attr,
				  const char *buf, size_t count)
{
	bool stop;
	int ret;

	ret = kstrtobool(buf, &stop);
	if (ret)
		return ret;
	guard(mutex)(&panel_lock);
	if (pipeline_stopped || (ulps_requested && stop))
		return -EBUSY;
	if (stop != hs_stopped)
		ret = stop ? stop_hs() : restore_hs();
	return ret ? ret : count;
}
static DEVICE_ATTR_RW(dsim_hs_idle);

static ssize_t dsim_hs_status_show(struct device *dev,
				    struct device_attribute *attr, char *buf)
{
	u32 status;

	guard(mutex)(&panel_lock);
	status = readl(dsim + DSIM_DPHY_STATUS);
	return sysfs_emit(buf, "%u %u %u %u\n",
			  !!(readl(dsim + DSIM_CLKCTRL) & DSIM_CLKCTRL_TX_REQUEST_HSCLK),
			  !!(status & DSIM_STATUS_TX_READY_HS_CLK),
			  !!(status & DSIM_STATUS_STOP_STATE_CLK),
			  !!(readl(dsim + DSIM_CONFIG) & DSIM_CONFIG_NONCONTINUOUS_CLOCK_LANE));
}
static DEVICE_ATTR_RO(dsim_hs_status);

static ssize_t dsim_ulps_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	u32 val;

	guard(mutex)(&panel_lock);
	val = readl(dsim + DSIM_DPHY_STATUS);
	return sysfs_emit(buf, "%u %u\n", !!(val & DSIM_STATUS_ULPS_CLK),
			  (u32)FIELD_GET(DSIM_STATUS_ULPS_DAT, val));
}

static ssize_t dsim_ulps_store(struct device *dev, struct device_attribute *attr,
			      const char *buf, size_t count)
{
	bool enter;
	int ret = kstrtobool(buf, &enter);

	if (ret)
		return ret;
	guard(mutex)(&panel_lock);
	if (pipeline_stopped)
		return -EBUSY;
	if (enter && !ulps_requested)
		ret = enter_ulps();
	else if (!enter && ulps_requested)
		ret = restore_hs();
	return ret ? ret : count;
}
static DEVICE_ATTR_RW(dsim_ulps);

static ssize_t dsim_ulps_exit_ack_show(struct device *dev,
				       struct device_attribute *attr, char *buf)
{
	guard(mutex)(&panel_lock);
	return sysfs_emit(buf, "%u\n", ulps_exit_ack);
}
static DEVICE_ATTR_RO(dsim_ulps_exit_ack);

static ssize_t pipeline_idle_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	guard(mutex)(&panel_lock);
	return sysfs_emit(buf, "%u %u\n", pipeline_stopped,
			  !!(readl(decon + DECON_CONTROL) & DECON_RUN_STATUS));
}

static ssize_t pipeline_idle_store(struct device *dev, struct device_attribute *attr,
				   const char *buf, size_t count)
{
	bool stop;
	int ret = kstrtobool(buf, &stop);

	if (ret)
		return ret;
	guard(mutex)(&panel_lock);
	if (stop == pipeline_stopped)
		return count;
	if (!stop) {
		ret = set_panel_idle(REFRESH);
		return ret ? ret : count;
	}
	/* The console blanks first. Hold that black frame before stopping. */
	ret = set_panel_idle(HOLD_FRAME);
	if (ret)
		return ret;
	ret = enter_ulps();
	if (!ret) {
		pipeline_stopped = true;
		ret = set_decon_running(false);
	}
	if (ret)
		set_panel_idle(REFRESH);
	return ret ? ret : count;
}
static DEVICE_ATTR_RW(pipeline_idle);

/* Capture the active S-Boot DSC mode for a future cold reconstruction.
 * 4.4 decon.h dsc_read() and regs-decon.h DSC_CONTROL/DSC_PPS offsets.
 */
static ssize_t dsc_snapshot_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	static const u16 offsets[] = {
		0x00, 0x04, 0x08, 0x0c, 0x10, 0x20, 0x24, 0x28,
		0x2c, 0x30, 0x34, 0x38, 0x3c, 0x40,
	};
	unsigned int encoder, i, len = 0;

	guard(mutex)(&panel_lock);
	if (!panel_running() || ulps_requested || gated)
		return -EBUSY;
	for (encoder = 0; encoder < 2; encoder++) {
		resource_size_t base = 0x13962000 + encoder * SZ_4K;
		void __iomem *dsc;

		if (!request_mem_region(base, SZ_4K, KBUILD_MODNAME))
			return -EBUSY;
		dsc = ioremap(base, SZ_4K);
		if (!dsc) {
			release_mem_region(base, SZ_4K);
			return -ENOMEM;
		}
		for (i = 0; i < ARRAY_SIZE(offsets); i++)
			len += sysfs_emit_at(buf, len, "dsc%u.%02x=%08x\n", encoder,
					     offsets[i], readl(dsc + offsets[i]));
		iounmap(dsc);
		release_mem_region(base, SZ_4K);
	}
	return len;
}
static DEVICE_ATTR_RO(dsc_snapshot);

static struct attribute *idle_attrs[] = {
	&dev_attr_panel_idle.attr,
	&dev_attr_frame_id.attr,
	&dev_attr_disp0_hwacg.attr,
	&dev_attr_dsim_hs_idle.attr,
	&dev_attr_dsim_hs_status.attr,
	&dev_attr_dsim_ulps.attr,
	&dev_attr_dsim_ulps_exit_ack.attr,
	&dev_attr_pipeline_idle.attr,
	&dev_attr_dsc_snapshot.attr,
	NULL
};
ATTRIBUTE_GROUPS(idle);

static void release_panel(void)
{
	if (disp0)
		iounmap(disp0);
	if (dsim)
		iounmap(dsim);
	if (decon)
		iounmap(decon);
	put_device(&panel->dev);
}

static void __iomem *map_disabled_cmu(const char *compatible,
				      resource_size_t base)
{
	struct device_node *np __free(device_node) =
		of_find_compatible_node(NULL, NULL, compatible);
	struct resource res;

	if (!np || of_device_is_available(np) ||
	    of_address_to_resource(np, 0, &res) || res.start != base ||
	    resource_size(&res) != 0x8000)
		return NULL;
	return of_iomap(np, 0);
}

/* Samsung dsim_reg_stop_and_enter_ulps(), after ULPS is acknowledged. */
static int dsim_finish_poweroff(void)
{
	u32 val;

	writel(readl(dsim + DSIM_SFR_CTRL) & ~DSIM_SFR_CTRL_STANDBY,
	       dsim + DSIM_SFR_CTRL);
	writel(readl(dsim + DSIM_CLKCTRL) & ~DSIM_CLKCTRL_TX_REQUEST_HSCLK,
	       dsim + DSIM_CLKCTRL);
	writel(readl(dsim + DSIM_CONFIG) & ~DSIM_CONFIG_LANES, dsim + DSIM_CONFIG);
	udelay(300);
	writel(readl(dsim + DSIM_CLKCTRL) & ~DSIM_CLKCTRL_LANE_ESCCLK_EN,
	       dsim + DSIM_CLKCTRL);
	writel(readl(dsim + DSIM_CLKCTRL) & ~DSIM_CLKCTRL_BYTECLK_EN,
	       dsim + DSIM_CLKCTRL);
	writel(0, dsim + DSIM_PLL_CTRL1);
	writel(0, dsim + DSIM_PLL_CTRL2);
	val = readl(dsim + DSIM_CLKCTRL);
	val &= ~(DSIM_CLKCTRL_ESCCLK_EN | DSIM_CLKCTRL_ESC_PRESCALER);
	writel(val | 0xff, dsim + DSIM_CLKCTRL);
	writel(readl(dsim + DSIM_PLLCTRL) & ~DSIM_PLLCTRL_PLL_EN, dsim + DSIM_PLLCTRL);
	writel(readl(dsim + DSIM_SWRST) | DSIM_SWRST_RESET, dsim + DSIM_SWRST);
	return readl_poll_timeout(dsim + DSIM_SWRST, val,
				  !(val & DSIM_SWRST_RESET), 10, 10000);
}

static int __init hero_display_poweroff(void)
{
	struct device_node *np __free(device_node) =
		of_find_compatible_node(NULL, NULL, "samsung,hero2lte-panel-handoff");
	struct device_node *fb __free(device_node) =
		of_find_compatible_node(NULL, NULL, "simple-framebuffer");
	void __iomem *pmu = NULL, *cmu0 = NULL, *cmu1 = NULL;
	int ret = -ENODEV;

	if (!np || of_device_is_available(np) || (fb && of_device_is_available(fb)))
		return -EBUSY;

	cmu0 = map_disabled_cmu("samsung,exynos8890-cmu-disp0", 0x13ad0000);
	cmu1 = map_disabled_cmu("samsung,exynos8890-cmu-disp1", 0x13f00000);
	pmu = ioremap(0x105c0000, 0x5000);
	decon = of_iomap(np, 0);
	dsim = of_iomap(np, 1);
	if (!cmu0 || !cmu1 || !pmu || !decon || !dsim)
		goto out;

	if ((readl(pmu + 0x4084) & 0xf) != 0xf || !panel_running()) {
		ret = -EIO;
		goto out;
	}

	decon_reg_set_trigger(false);
	ret = decon_reg_wait_linecnt_is_zero_timeout(50000);
	if (ret)
		goto out;

	mode = HOLD_FRAME;

	/* Normal-mode exit callback in Samsung's S6E3HF4 panel driver. */
	ret = panel_display_enable(false);
	if (ret)
		goto out;
	ret = panel_dcs_short_write(MIPI_DCS_ENTER_SLEEP_MODE);
	if (ret)
		goto out;
	msleep(120);
	writel(readl(dsim + DSIM_INTMSK) | DSIM_INTMSK_TRANSFER, dsim + DSIM_INTMSK);
	ret = enter_ulps();
	if (ret)
		goto out;
	ret = set_decon_running(false);
	if (ret)
		goto out;
	pr_info("hero2lte-disp: panel asleep, DSIM in ULPS, DECON stopped\n");

	ret = dsim_finish_poweroff();
	if (ret) {
		pr_err("hero2lte-disp: DSIM software reset timed out\n");
		goto out;
	}

	/* Samsung exynos8890.dtsi makes DISP1 a child of DISP0. */
	ret = disp_power_off(cmu1, pmu + 0x41a0, disp1_prev, ARRAY_SIZE(disp1_prev));
	if (ret) {
		pr_err("hero2lte-disp: DISP1 power-off failed (%d)\n", ret);
		goto read_state;
	}
	ret = disp_power_off(cmu0, pmu + 0x4080, disp0_prev, ARRAY_SIZE(disp0_prev));
	if (ret)
		pr_err("hero2lte-disp: DISP0 power-off failed (%d)\n", ret);
read_state:
	pr_info("hero2lte-disp: DISP1=%#x/%#x DISP0=%#x/%#x\n",
		readl(pmu + 0x41a0) & 0xf, readl(pmu + 0x41a4) & 0xf,
		readl(pmu + 0x4080) & 0xf, readl(pmu + 0x4084) & 0xf);
out:
	if (ret)
		pr_err("hero2lte-disp: shutdown failed (%d)\n", ret);
	if (dsim)
		iounmap(dsim);
	if (decon)
		iounmap(decon);
	if (cmu0)
		iounmap(cmu0);
	if (cmu1)
		iounmap(cmu1);
	if (pmu)
		iounmap(pmu);
	return ret;
}

#ifndef MODULE
static bool headless_media_off __initdata;

/*
 * TOP remains accessible after the local CMUs have lost power. Only
 * release firmware gates for verified-off domains. A balanced CCF vote
 * protects other consumers, but must not toggle an unclaimed PLL.
 * Leave the MFC, MSCL, ISP and CAM1 ACLK paths alone. INT DVFS verifies
 * their TOP mux enables even while their end devices are powered off.
 */
static int __init hero_media_clocks_off(void)
{
	static const struct {
		unsigned int first, last;
	} groups[] = {
		{ CLK_GOUT_TOP_ACLK_DISP0_0_400, CLK_GOUT_TOP_ACLK_DISP1_1_400 },
		{ CLK_GOUT_TOP_ACLK_CAM0_CSIS0_414, CLK_GOUT_TOP_ACLK_CAM0_TREX_528 },
		{ CLK_GOUT_TOP_SCLK_DISP0_DECON0_ECLK0, CLK_GOUT_TOP_SCLK_DISP1_DECON1_ECLK1 },
		{ CLK_GOUT_TOP_SCLK_CAM1_ISP_SPI0, CLK_GOUT_TOP_SCLK_CAM1_ISP_UART },
		{ CLK_GOUT_TOP_SCLK_ISP_SENSOR0, CLK_GOUT_TOP_SCLK_ISP_SENSOR3 },
	};
	struct device_node *top __free(device_node) = NULL;
	struct of_phandle_args args = { .args_count = 1 };
	unsigned int i, id, gated = 0;

	if (!headless_media_off ||
	    !of_property_read_bool(of_root, "samsung,hero2lte-media-clock-gating"))
		return 0;

	top = of_find_compatible_node(NULL, NULL, "samsung,exynos8890-cmu-top");
	if (!top)
		return -ENODEV;
	args.np = top;
	for (i = 0; i < ARRAY_SIZE(groups); i++) {
		for (id = groups[i].first; id <= groups[i].last; id++) {
			struct clk_hw *hw;
			struct clk *clk;

			args.args[0] = id;
			clk = of_clk_get_from_provider(&args);
			if (IS_ERR(clk))
				continue;
			hw = __clk_get_hw(clk);
			if (!clk_hw_is_enabled(hw) || clk_hw_is_prepared(hw))
				goto put;
			while (hw && !clk_hw_is_prepared(hw)) {
				if (str_has_prefix(clk_hw_get_name(hw), "fout_"))
					goto put;
				hw = clk_hw_get_parent(hw);
			}
			if (hw && !clk_prepare_enable(clk)) {
				clk_disable_unprepare(clk);
				if (!__clk_is_enabled(clk))
					gated++;
			}
put:
			clk_put(clk);
		}
	}
	pr_info("hero_media: gated %u unused TOP clocks\n", gated);
	return 0;
}
late_initcall_sync(hero_media_clocks_off);

static int __init hero_ddi_rails_off(void)
{
	struct device_node *np __free(device_node) = NULL;
	struct i2c_client *pmic;
	struct regmap *map;
	unsigned int value;
	int ret = -ENODEV;

	np = of_find_compatible_node(NULL, NULL, "maxim,max77838");
	if (!np)
		return ret;
	pmic = of_find_i2c_device_by_node(np);
	if (!pmic)
		return ret;

	device_lock(&pmic->dev);
	map = dev_get_regmap(&pmic->dev, NULL);
	if (!map || pmic->addr != 0x60)
		goto out;

	/* EN bits for the 1.8 V and 3.0 V display IC rails. Keep DDR BUCK on. */
	ret = regmap_update_bits(map, 0x03, BIT(0) | BIT(2), 0);
	if (!ret)
		ret = regmap_read(map, 0x03, &value);
	if (!ret && (value & (BIT(0) | BIT(2))))
		ret = -EIO;
	if (!ret)
		dev_notice(&pmic->dev, "headless DDI LDO1 and LDO3 off\n");
out:
	device_unlock(&pmic->dev);
	put_device(&pmic->dev);
	return ret;
}

static int __init hero_unused_rails_off(void)
{
	/* SM-G935 common schematic, U7000. Keep the shared BUCK8 input on. */
	static const struct {
		unsigned int reg;
		const char *name;
	} rails[] = {
		{ S2MPS16_REG_L11CTRL, "LDO11 G3D SRAM" },
		{ S2MPS16_REG_B6CTRL1, "BUCK6 G3D" },
		{ S2MPS16_REG_L25CTRL, "LDO25 GPS" },
		{ S2MPS16_REG_L31CTRL, "LDO31 codec digital" },
		{ S2MPS16_REG_L30CTRL, "LDO30 codec IO" },
		{ S2MPS16_REG_L34CTRL, "LDO34 vibrator" },
		{ S2MPS16_REG_L37CTRL, "LDO37 NFC" },
	};
	struct device_node *np __free(device_node) = NULL;
	struct i2c_client *pmic;
	struct regmap *map;
	unsigned int value;
	int ret = -ENODEV;

	if (!headless_media_off ||
	    !of_property_read_bool(of_root, "samsung,hero2lte-unused-rails-off"))
		return 0;

	np = of_find_compatible_node(NULL, NULL, "samsung,s2mps16-pmic");
	if (!np)
		return ret;
	pmic = of_find_i2c_device_by_node(np);
	if (!pmic)
		return ret;

	device_lock(&pmic->dev);
	map = dev_get_regmap(&pmic->dev, NULL);
	if (!map || pmic->addr != 0x66)
		goto out;

	for (size_t i = 0; i < ARRAY_SIZE(rails); i++) {
		ret = regmap_update_bits(map, rails[i].reg, S2MPS16_ENABLE_MASK, 0);
		if (!ret)
			ret = regmap_read_bypassed(map, rails[i].reg, &value);
		if (!ret && (value & S2MPS16_ENABLE_MASK))
			ret = -EIO;
		if (ret) {
			dev_err(&pmic->dev, "could not disable %s (%d)\n",
				rails[i].name, ret);
			break;
		}
		dev_notice(&pmic->dev, "headless %s off\n", rails[i].name);
	}
out:
	device_unlock(&pmic->dev);
	put_device(&pmic->dev);
	if (!ret) {
		ret = hero_ddi_rails_off();
		if (ret)
			pr_err("hero2lte-disp: DDI rails remain on (%d)\n", ret);
	}
	return ret;
}
late_initcall_sync(hero_unused_rails_off);
#endif

static int __init hero_idle_init(void)
{
	struct device_node *np;
	struct resource cmu;
	struct resource *res;
	int ret = -ENODEV;

	if (!of_device_is_compatible(of_root, "samsung,hero2lte"))
		return -ENODEV;
	if (of_property_read_bool(of_root, "samsung,hero2lte-display-poweroff")) {
		ret = hero_display_poweroff();
		if (ret || !of_property_read_bool(of_root, "samsung,hero2lte-media-poweroff"))
			return ret;
		ret = g3d_poweroff();
		if (!ret)
			ret = media_poweroff();
#ifndef MODULE
		headless_media_off = !ret;
#endif
		if (ret)
			pr_err("hero_media: headless shutdown incomplete (%d)\n", ret);
		return ret;
	}
	if (IS_BUILTIN(CONFIG_EXYNOS8890_HERO2LTE_IDLE))
		return 0;
	np = of_find_compatible_node(NULL, NULL, "samsung,hero2lte-panel-handoff");
	if (!np)
		return -ENODEV;
	panel = of_find_device_by_node(np);
	of_node_put(np);
	if (!panel)
		return -ENODEV;
	if (!panel->dev.driver || strcmp(dev_driver_string(&panel->dev), "hero2lte-panel"))
		goto fail;
	res = platform_get_resource(panel, IORESOURCE_MEM, 0);
	if (!res || res->start != 0x13960000 || resource_size(res) != 0x1000)
		goto fail;
	res = platform_get_resource(panel, IORESOURCE_MEM, 1);
	if (!res || res->start != 0x13900000 || resource_size(res) != 0x100)
		goto fail;
	decon = of_iomap(panel->dev.of_node, 0);
	dsim = of_iomap(panel->dev.of_node, 1);
	if (!decon || !dsim || !panel_running() ||
	    (readl(decon + HW_SW_TRIG_CONTROL) & HW_TRIG_MASK))
		goto fail;
	np = of_find_compatible_node(NULL, NULL, "samsung,exynos8890-cmu-disp0");
	if (np && of_device_is_available(np) &&
	    !of_address_to_resource(np, 0, &cmu) &&
	    cmu.start == 0x13ad0000 && resource_size(&cmu) == 0x8000)
		disp0 = of_iomap(np, 0);
	of_node_put(np);
	ret = sysfs_create_groups(&panel->dev.kobj, idle_groups);
	if (!ret)
		return 0;
fail:
	release_panel();
	return ret;
}
module_init(hero_idle_init);

static void __exit hero_idle_exit(void)
{
	if (!panel)
		return;
	sysfs_remove_groups(&panel->dev.kobj, idle_groups);
	if (set_panel_idle(REFRESH))
		dev_err(&panel->dev, "Unable to restore panel display\n");
	release_panel();
}
module_exit(hero_idle_exit);

MODULE_DESCRIPTION("SM-G935F command-mode display idle");
MODULE_LICENSE("GPL");
