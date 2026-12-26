// SPDX-License-Identifier: GPL-2.0-only
/* Samsung 57af758d: ABOV and Cypress shared touch-key backlight commands. */
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/leds.h>
#include <linux/module.h>
#include <linux/regulator/consumer.h>

#define TOUCHKEY_LED_REG	0x00
#define TOUCHKEY_LED_ON		0x10
#define TOUCHKEY_LED_OFF	0x20

struct touchkey_backlight {
	struct led_classdev led;
	struct i2c_client *client;
};

static int touchkey_brightness_set(struct led_classdev *led,
				   enum led_brightness brightness)
{
	struct touchkey_backlight *backlight =
		container_of(led, struct touchkey_backlight, led);

	return i2c_smbus_write_byte_data(backlight->client, TOUCHKEY_LED_REG,
				brightness ? TOUCHKEY_LED_ON : TOUCHKEY_LED_OFF);
}

static void touchkey_off(void *data)
{
	struct touchkey_backlight *backlight = data;

	touchkey_brightness_set(&backlight->led, LED_OFF);
}

static int touchkey_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct touchkey_backlight *backlight;
	struct gpio_desc *detect;
	int ret;

	detect = devm_gpiod_get(dev, "sub-det", GPIOD_IN);
	if (IS_ERR(detect))
		return dev_err_probe(dev, PTR_ERR(detect), "cannot read sub-det GPIO\n");

	ret = gpiod_get_value_cansleep(detect);
	devm_gpiod_put(dev, detect);
	if (ret <= 0)
		return ret ?: -ENODEV;

	ret = devm_regulator_get_enable(dev, "vdd");
	if (ret)
		return dev_err_probe(dev, ret, "cannot enable touch-key supply\n");

	msleep(150);
	backlight = devm_kzalloc(dev, sizeof(*backlight), GFP_KERNEL);
	if (!backlight)
		return -ENOMEM;

	backlight->client = client;
	backlight->led.name = "white:status:touchkeys";
	backlight->led.max_brightness = 1;
	backlight->led.default_trigger = "default-on";
	backlight->led.brightness_set_blocking = touchkey_brightness_set;

	ret = touchkey_brightness_set(&backlight->led, LED_OFF);
	if (ret)
		return dev_err_probe(dev, ret, "touch-key LED command failed\n");

	ret = devm_add_action_or_reset(dev, touchkey_off, backlight);
	if (ret)
		return ret;

	i2c_set_clientdata(client, backlight);
	return devm_led_classdev_register(dev, &backlight->led);
}

static void touchkey_shutdown(struct i2c_client *client)
{
	touchkey_off(i2c_get_clientdata(client));
}

static const struct of_device_id touchkey_match[] = {
	{ .compatible = "abov,mc96ft16xx-touchkey-led" },
	{ .compatible = "cypress,cy8cmbr3145-touchkey-led" },
	{ }
};
MODULE_DEVICE_TABLE(of, touchkey_match);

static struct i2c_driver touchkey_driver = {
	.probe = touchkey_probe,
	.shutdown = touchkey_shutdown,
	.driver = {
		.name = "hero2lte-touchkey-led",
		.of_match_table = touchkey_match,
	},
};
module_i2c_driver(touchkey_driver);

MODULE_DESCRIPTION("Galaxy S7 edge Back and Recent key backlight");
MODULE_LICENSE("GPL");
