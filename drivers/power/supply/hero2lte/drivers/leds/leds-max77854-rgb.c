// SPDX-License-Identifier: GPL-2.0-only
/*
 * RGB status LED on the Samsung Galaxy S7 edge.
 * Copyright (C) 2013 Maxim Integrated Product
 *
 * Register sequence from Samsung 57af758d leds-max77854-rgb.c.
 */
#include <linux/i2c.h>
#include <linux/leds.h>
#include <linux/mfd/max77854-private.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>

struct max77854_status_led {
	struct led_classdev cdev;
	struct i2c_client *i2c;
	unsigned int channel;
};

static enum led_brightness max77854_status_get(struct led_classdev *cdev)
{
	struct max77854_status_led *led =
		container_of(cdev, struct max77854_status_led, cdev);
	u8 value;
	int ret;

	ret = max77854_read_reg(led->i2c, MAX77854_RGBLED_REG_LEDEN, &value);
	if (ret)
		return ret;
	if (!(value & (3 << (led->channel * 2))))
		return LED_OFF;

	ret = max77854_read_reg(led->i2c,
				MAX77854_RGBLED_REG_LED0BRT + led->channel, &value);
	return ret ? ret : value;
}

static int max77854_status_set(struct led_classdev *cdev,
			       enum led_brightness brightness)
{
	struct max77854_status_led *led =
		container_of(cdev, struct max77854_status_led, cdev);
	unsigned int shift = led->channel * 2;
	int ret;

	if (brightness) {
		ret = max77854_write_reg(led->i2c,
					 MAX77854_RGBLED_REG_LED0BRT + led->channel,
					 brightness);
		if (ret)
			return ret;
	}

	/* Program current first, then set the channel to steady-on or off. */
	return max77854_update_reg(led->i2c, MAX77854_RGBLED_REG_LEDEN,
				   brightness ? BIT(shift) : 0, 3 << shift);
}

static int max77854_status_off(struct i2c_client *i2c)
{
	/* LED1–3 are RGB. Leave the separate LED0 channel untouched. */
	return max77854_update_reg(i2c, MAX77854_RGBLED_REG_LEDEN, 0, GENMASK(7, 2));
}

static int max77854_status_probe(struct platform_device *pdev)
{
	static const char * const names[] = {
		"red:status", "green:status", "blue:status",
	};
	/* Samsung hero2lte normal current 10, with ratios 100/40/210. */
	static const unsigned int limits[] = { 10, 4, 21 };
	struct max77854_dev *chip = dev_get_drvdata(pdev->dev.parent);
	struct max77854_status_led *leds;
	unsigned int i;
	int ret;

	if (!chip || !chip->i2c)
		return -ENODEV;
	leds = devm_kcalloc(&pdev->dev, ARRAY_SIZE(names), sizeof(*leds), GFP_KERNEL);
	if (!leds)
		return -ENOMEM;

	ret = max77854_status_off(chip->i2c);
	if (!ret)
		ret = max77854_write_reg(chip->i2c, MAX77854_RGBLED_REG_LEDRMP, 0);
	if (ret)
		return dev_err_probe(&pdev->dev, ret, "cannot disable status LEDs\n");

	for (i = 0; i < ARRAY_SIZE(names); i++) {
		leds[i].i2c = chip->i2c;
		leds[i].channel = i + 1;
		leds[i].cdev.name = names[i];
		leds[i].cdev.max_brightness = limits[i];
		leds[i].cdev.brightness_get = max77854_status_get;
		leds[i].cdev.brightness_set_blocking = max77854_status_set;
		ret = devm_led_classdev_register(&pdev->dev, &leds[i].cdev);
		if (ret)
			return dev_err_probe(&pdev->dev, ret, "cannot register status LED\n");
	}

	if (of_property_read_bool(of_root, "samsung,hero2lte-status-led"))
		led_set_brightness(&leds[2].cdev, 4);

	return 0;
}

static void max77854_status_shutdown(struct platform_device *pdev)
{
	struct max77854_dev *chip = dev_get_drvdata(pdev->dev.parent);

	max77854_status_off(chip->i2c);
}

static struct platform_driver max77854_status_driver = {
	.driver.name = "leds-max77854-rgb",
	.probe = max77854_status_probe,
	.shutdown = max77854_status_shutdown,
};
module_platform_driver(max77854_status_driver);

MODULE_DESCRIPTION("MAX77854 front RGB status LED for hero2lte");
MODULE_LICENSE("GPL");
