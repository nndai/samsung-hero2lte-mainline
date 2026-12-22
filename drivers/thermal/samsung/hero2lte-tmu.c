// SPDX-License-Identifier: GPL-2.0-only
/* Exynos8890 TEM1456X, CPU instances only, for isolated hero2lte trials.
 * Register fields and conversion follow 8890q 57af758d exynos_tmu{,_data}.
 * No PLL/regulator, interrupt, emulation or nonvolatile writes.
 */
#include <linux/bitfield.h>
#include <linux/clk.h>
#include <linux/iopoll.h>
#include <linux/hero2lte-mif.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/thermal.h>

#define TRIM0		0x00
#define CONTROL		0x20
#define CORE_EN		BIT(0)
#define TRIP_EN		BIT(12)
#define STATUS		0x28
#define VALID_P0	BIT(12)
#define CUR_TEMP	0x40
#define RISE67		0x50
#define TRIP_CODE	GENMASK(24, 16)
#define EMUL		0x160

struct cpu_tmu {
	void __iomem *base;
	struct clk *cluster;
	int low, span;
	unsigned int id;
};

static int temp_mc(const struct cpu_tmu *t, int code)
{
	return 25000 + (code - t->low) * 60000 / t->span;
}

static int read_mc(struct cpu_tmu *t, int *mc)
{
	u32 status, code;

	if ((readl(t->base + CONTROL) & (CORE_EN | TRIP_EN)) != (CORE_EN | TRIP_EN) ||
	    (readl(t->base + EMUL) & BIT(0)))
		return -EIO;
	if (readl_poll_timeout(t->base + STATUS, status, status & VALID_P0, 100, 30000))
		return -ETIMEDOUT;
	code = readl(t->base + CUR_TEMP) & 0x1ff;
	if (!code || code == 0x1ff)
		return -ERANGE;
	*mc = temp_mc(t, code);
	return 0;
}

static int hero_zone_temp(struct thermal_zone_device *tz, int *mc)
{
	struct cpu_tmu *t = thermal_zone_device_priv(tz);
	int ret = read_mc(t, mc);

	if (IS_BUILTIN(CONFIG_EXYNOS8890_HERO2LTE_INT))
		hero2lte_bus_temperature(t->id, !ret, ret ? 0 : *mc);
	return ret;
}

/*
 * Report the demand band to step_wise even when the quantized
 * temperature is unchanged across consecutive polls.
 */
static int hero_zone_trend(struct thermal_zone_device *tz,
			   const struct thermal_trip *trip, enum thermal_trend *trend)
{
	int mc, ret = hero_zone_temp(tz, &mc);

	if (ret)
		return ret;
	if (mc >= trip->temperature)
		*trend = THERMAL_TREND_RAISING;
	else if (mc < trip->temperature - trip->hysteresis)
		*trend = THERMAL_TREND_DROPPING;
	else
		*trend = THERMAL_TREND_STABLE;
	return 0;
}

static const struct thermal_zone_device_ops hero_zone_ops = {
	.get_temp = hero_zone_temp,
	.get_trend = hero_zone_trend,
};

/* Temperature in mC, CCF cluster rate in Hz, trip level in mC. */
static ssize_t sample_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct cpu_tmu *t = dev_get_drvdata(dev);
	int mc, ret = read_mc(t, &mc);
	int trip = temp_mc(t, FIELD_GET(TRIP_CODE, readl(t->base + RISE67)));

	if (ret)
		return ret;
	return sysfs_emit(buf, "%d %lu %d\n", mc, clk_get_rate(t->cluster), trip);
}
static DEVICE_ATTR_RO(sample);

static int hero_tmu_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct resource *res;
	struct cpu_tmu *t;
	struct thermal_zone_device *tz;
	struct clk *clk;
	u32 trim, ctrl, trip, reg, status;
	int ret, mc, limit, trip_degree;

	if (!of_machine_is_compatible("samsung,hero2lte"))
		return -ENODEV;
	t = devm_kzalloc(dev, sizeof(*t), GFP_KERNEL);
	if (!t)
		return -ENOMEM;
	t->base = devm_platform_get_and_ioremap_resource(pdev, 0, &res);
	if (IS_ERR(t->base))
		return PTR_ERR(t->base);
	if ((res->start != 0x10060000 && res->start != 0x10064000) ||
	    resource_size(res) != 0x200)
		return -EINVAL;
	t->cluster = devm_clk_get(dev, "cluster");
	if (IS_ERR(t->cluster))
		return dev_err_probe(dev, PTR_ERR(t->cluster), "cluster clock\n");
	clk = devm_clk_get_enabled(dev, "pclk");
	if (IS_ERR(clk))
		return dev_err_probe(dev, PTR_ERR(clk), "pclk\n");
	clk = devm_clk_get_enabled(dev, "sclk");
	if (IS_ERR(clk))
		return dev_err_probe(dev, PTR_ERR(clk), "sclk\n");

	trim = readl(t->base + TRIM0);
	t->low = trim & 0x1ff;
	t->span = (trim & BIT(23)) ? (int)((trim >> 9) & 0x1ff) - t->low : 60;
	ctrl = readl(t->base + CONTROL);
	reg = readl(t->base + RISE67);
	trip = FIELD_GET(TRIP_CODE, reg);
	status = readl(t->base + STATUS);
	dev_info(dev, "TMU low=%d span=%d two=%d core=%d valid=%d trip_en=%d code=%u hz=%lu\n",
		 t->low, t->span, !!(trim & BIT(23)), !!(ctrl & CORE_EN),
		 !!(status & VALID_P0), !!(ctrl & TRIP_EN), trip, clk_get_rate(t->cluster));
	if (!t->low || t->low >= 0x1ff || t->span < 20 || t->span > 180 ||
	    (readl(t->base + EMUL) & BIT(0)))
		return -EINVAL;

	/*
	 * S-Boot on rev 9 leaves both calibrated converters running with
	 * THERM_TRIP_EN clear. Preserve all other control and trip fields.
	 * Never loosen an existing hardware limit. Stop on other silicon.
	 */
	if (!(ctrl & CORE_EN) || !(status & VALID_P0) || !(trim & BIT(23)) ||
	    t->span != 56 || t->low != (res->start == 0x10060000 ? 44 : 43))
		return -ENODEV;
	/* Samsung 4.4 uses 115 C for the CPU hardware trip. */
	trip_degree = of_property_read_bool(dev->of_node, "samsung,hero2lte-vendor-hw-trip") ?
		      115 : 90;
	limit = t->low + (trip_degree - 25) * t->span / 60;
	if (!(ctrl & TRIP_EN)) {
		mc = temp_mc(t, readl(t->base + CUR_TEMP) & 0x1ff);
		if (mc < 10000 || mc >= 62000 || trip != 141)
			return -ERANGE;
		writel((reg & ~TRIP_CODE) | FIELD_PREP(TRIP_CODE, limit),
		       t->base + RISE67);
		if (FIELD_GET(TRIP_CODE, readl(t->base + RISE67)) != limit)
			return -EIO;
		writel(ctrl | TRIP_EN, t->base + CONTROL);
	}
	ret = read_mc(t, &mc);
	trip = FIELD_GET(TRIP_CODE, readl(t->base + RISE67));
	dev_info(dev, "TMU sample ret=%d mc=%d trip_mc=%d status=%#x\n",
		 ret, ret ? 0 : mc, temp_mc(t, trip), readl(t->base + STATUS));
	if (ret)
		return ret;
	t->id = res->start == 0x10064000;
	tz = devm_thermal_of_zone_register(dev, 0, t, &hero_zone_ops);
	if (IS_ERR(tz))
		return dev_err_probe(dev, PTR_ERR(tz), "CPU thermal zone\n");
	platform_set_drvdata(pdev, t);
	return device_create_file(dev, &dev_attr_sample);
}

static const struct of_device_id hero_tmu_match[] = {
	{ .compatible = "samsung,hero2lte-cpu-tmu" },
	{}
};

static struct platform_driver hero_tmu_driver = {
	.driver = {
		.name = "hero2lte-cpu-tmu",
		.of_match_table = hero_tmu_match,
		.suppress_bind_attrs = true,
	},
	.probe = hero_tmu_probe,
};
builtin_platform_driver(hero_tmu_driver);
