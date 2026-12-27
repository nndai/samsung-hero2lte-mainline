// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Generic Syscon Poweroff Driver
 *
 * Copyright (c) 2015, National Instruments Corp.
 * Author: Moritz Fischer <moritz.fischer@ettus.com>
 */

#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/notifier.h>
#include <linux/mfd/syscon.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/platform_device.h>
#include <linux/pm.h>
#include <linux/power_supply.h>
#include <linux/reboot.h>
#include <linux/regmap.h>

struct syscon_poweroff_data {
	struct regmap *map;
	void __iomem *power_key_dat;
	struct clk *power_key_clk;
	struct notifier_block poweroff_nb;
	bool charger_online;
	u32 offset;
	u32 value;
	u32 mask;
};

/* Query the battery driver before device_shutdown() takes down I2C. */
static int hero2lte_poweroff_notify(struct notifier_block *nb,
				    unsigned long action, void *unused)
{
	static const char * const inputs[] = { "ac", "usb", "wireless" };
	struct syscon_poweroff_data *data =
		container_of(nb, struct syscon_poweroff_data, poweroff_nb);
	int i;

	if (action != SYS_POWER_OFF)
		return NOTIFY_DONE;

	data->charger_online = false;
	for (i = 0; i < ARRAY_SIZE(inputs); i++) {
		union power_supply_propval online;
		struct power_supply *psy;
		int ret;

		psy = power_supply_get_by_name(inputs[i]);
		if (!psy)
			continue;
		ret = power_supply_get_property(psy, POWER_SUPPLY_PROP_ONLINE, &online);
		power_supply_put(psy);
		if (!ret && online.intval > 0) {
			data->charger_online = true;
			pr_info("hero2lte-poweroff: %s online, requesting charger boot\n",
				inputs[i]);
			break;
		}
	}

	return NOTIFY_DONE;
}

/*
 * Samsung sec_power_off(): SEC_POWER_OFF in INFORM2 followed by SWRESET.
 * Clear the shim's recovery request first. Never reset on an unverified
 * mode write. If the reset fails, fall back to dropping PS_HOLD.
 */
static int hero2lte_charger_restart(struct regmap *map)
{
	const unsigned int normal = 0x12345670;
	unsigned int inform2, inform3;
	int ret;

	ret = regmap_write(map, 0x80c, normal);
	if (!ret)
		ret = regmap_write(map, 0x808, 0);
	if (!ret)
		ret = regmap_read(map, 0x80c, &inform3);
	if (!ret)
		ret = regmap_read(map, 0x808, &inform2);
	if (ret)
		return ret;
	if (inform3 != normal || inform2)
		return -EIO;

	ret = regmap_write(map, 0x400, 1);
	if (ret)
		return ret;
	mdelay(1000);
	return -ETIMEDOUT;
}

/* Samsung 57af758d sec_power_off(): wait for active-low Power to go high. */
static int hero2lte_wait_power_key(struct syscon_poweroff_data *data)
{
	u32 value;
	int ret;

	ret = clk_enable(data->power_key_clk);
	if (ret)
		return ret;
	ret = readl_poll_timeout_atomic(data->power_key_dat, value,
				       value & BIT(4), 1000, 20000000);
	clk_disable(data->power_key_clk);

	return ret;
}

static int syscon_poweroff(struct sys_off_data *off_data)
{
	struct syscon_poweroff_data *data = off_data->cb_data;
	int ret;

	if (data->power_key_dat) {
		ret = hero2lte_wait_power_key(data);
		if (ret) {
			pr_emerg("hero2lte-poweroff: Power release not confirmed (%d), restarting\n",
				 ret);
			emergency_restart();
			return NOTIFY_DONE;
		}
	}

	if (data->charger_online) {
		ret = hero2lte_charger_restart(data->map);
		pr_emerg("hero2lte-poweroff: charger reset failed (%d), powering off\n", ret);
	}

	/* Issue the poweroff */
	regmap_update_bits(data->map, data->offset, data->mask, data->value);

	mdelay(1000);

	pr_emerg("Unable to poweroff system\n");

	return NOTIFY_DONE;
}

static int hero2lte_power_key_probe(struct platform_device *pdev,
				    struct syscon_poweroff_data *data)
{
	struct device *dev = &pdev->dev;
	struct device_node *np __free(device_node) = NULL;
	struct resource res;

	if (!of_machine_is_compatible("samsung,hero2lte") || data->offset != 0x330c ||
	    data->mask != BIT(8) || data->value)
		return -EINVAL;

	np = of_parse_phandle(dev->of_node, "samsung,power-key-pinctrl", 0);
	if (!np || !of_device_is_compatible(np, "samsung,exynos8890-pinctrl") ||
	    of_address_to_resource(np, 0, &res) ||
	    res.start != 0x10580000 || resource_size(&res) < 0x48)
		return -EINVAL;

	/* Read GPA2DAT without claiming or changing gpio-keys' GPA2[4]. */
	data->power_key_dat = devm_ioremap(dev, res.start + 0x44, sizeof(u32));
	if (!data->power_key_dat)
		return -ENOMEM;
	data->power_key_clk = devm_clk_get_prepared(dev, "power-key");
	return PTR_ERR_OR_ZERO(data->power_key_clk);
}

static int syscon_poweroff_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct syscon_poweroff_data *data;
	int mask_err, value_err, ret;

	data = devm_kzalloc(dev, sizeof(*data), GFP_KERNEL);
	if (!data)
		return -ENOMEM;

	data->map = syscon_regmap_lookup_by_phandle(dev->of_node, "regmap");
	if (IS_ERR(data->map)) {
		data->map = syscon_node_to_regmap(dev->parent->of_node);
		if (IS_ERR(data->map)) {
			dev_err(dev, "unable to get syscon");
			return PTR_ERR(data->map);
		}
	}

	if (of_property_read_u32(dev->of_node, "offset", &data->offset)) {
		dev_err(dev, "unable to read 'offset'");
		return -EINVAL;
	}

	value_err = of_property_read_u32(dev->of_node, "value", &data->value);
	mask_err = of_property_read_u32(dev->of_node, "mask", &data->mask);
	if (value_err && mask_err) {
		dev_err(dev, "unable to read 'value' and 'mask'");
		return -EINVAL;
	}

	if (value_err) {
		/* support old binding */
		data->value = data->mask;
		data->mask = 0xFFFFFFFF;
	} else if (mask_err) {
		/* support value without mask*/
		data->mask = 0xFFFFFFFF;
	}

	if (of_device_is_compatible(dev->of_node, "samsung,hero2lte-syscon-poweroff")) {
		ret = hero2lte_power_key_probe(pdev, data);
		if (ret)
			return dev_err_probe(dev, ret, "cannot read the Power key at shutdown\n");

		if (IS_REACHABLE(CONFIG_POWER_SUPPLY)) {
			data->poweroff_nb.notifier_call = hero2lte_poweroff_notify;
			ret = devm_register_reboot_notifier(dev, &data->poweroff_nb);
			if (ret)
				return dev_err_probe(dev, ret, "cannot monitor shutdown\n");
		}
	}

	return devm_register_sys_off_handler(&pdev->dev,
					     SYS_OFF_MODE_POWER_OFF,
					     SYS_OFF_PRIO_DEFAULT,
					     syscon_poweroff, data);
}

static const struct of_device_id syscon_poweroff_of_match[] = {
	{ .compatible = "samsung,hero2lte-syscon-poweroff" },
	{ .compatible = "syscon-poweroff" },
	{}
};

static struct platform_driver syscon_poweroff_driver = {
	.probe = syscon_poweroff_probe,
	.driver = {
		.name = "syscon-poweroff",
		.of_match_table = syscon_poweroff_of_match,
	},
};
builtin_platform_driver(syscon_poweroff_driver);
