// SPDX-License-Identifier: GPL-2.0-only
#include <linux/gpio/driver.h>
#include <linux/iio/consumer.h>

/* Translate the vendor GPIO properties on the Exynos two-cell banks. */
int hero_get_named_gpio(struct device_node *node, const char *name, int index)
{
	struct of_phandle_args args;
	struct gpio_device *gdev;
	struct gpio_desc *desc;
	int ret;

	ret = of_parse_phandle_with_args(node, name, "#gpio-cells", index, &args);
	if (ret)
		return ret;
	gdev = gpio_device_find_by_fwnode(of_fwnode_handle(args.np));
	of_node_put(args.np);
	if (!gdev)
		return -EPROBE_DEFER;

	desc = gpio_device_get_desc(gdev, args.args[0]);
	ret = IS_ERR(desc) ? PTR_ERR(desc) : desc_to_gpio(desc);
	gpio_device_put(gdev);
	return ret;
}


/* Validate board dependencies before creating any MAX77854 children. */
int hero_power_check_inputs(struct device *dev)
{
	static const char * const tables[] = {
		"battery,input_current_limit", "battery,fast_charging_current",
		"battery,full_check_current_1st", "battery,full_check_current_2nd",
	};
	static const char * const names[] = { "adc-temp", "adc-chg-temp" };
	struct device_node *np __free(device_node) = of_find_node_by_path("/battery");
	struct iio_channel *channel;
	int i, raw, ret;

	if (!of_device_is_available(np))
		return -ENODEV;
	for (i = 0; i < ARRAY_SIZE(tables); i++)
		if (of_property_count_u32_elems(np, tables[i]) != POWER_SUPPLY_TYPE_MAX)
			return dev_err_probe(dev, -EINVAL, "Invalid %s length\n", tables[i]);

	for (i = 0; i < ARRAY_SIZE(names); i++) {
		channel = iio_channel_get(dev, names[i]);
		if (IS_ERR(channel))
			return dev_err_probe(dev, PTR_ERR(channel), "%s unavailable\n", names[i]);
		ret = iio_read_channel_raw(channel, &raw);
		iio_channel_release(channel);
		if (ret < 0 || raw <= 0 || raw >= 4095)
			return dev_err_probe(dev, ret < 0 ? ret : -ERANGE,
					     "%s read failed\n", names[i]);
	}
	return 0;
}
