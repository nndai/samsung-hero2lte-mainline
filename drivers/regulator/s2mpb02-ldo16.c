// SPDX-License-Identifier: GPL-2.0-only
/* Samsung 57af758d: S2MPB02 LDO16 descriptor and register layout. */
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/regmap.h>
#include <linux/regulator/driver.h>

#define S2MPB02_BST_CTRL2	0x1d
#define S2MPB02_L16CTRL		0x2d

static const struct regulator_ops s2mpb02_ldo16_ops = {
	.enable = regulator_enable_regmap,
	.disable = regulator_disable_regmap,
	.is_enabled = regulator_is_enabled_regmap,
	.list_voltage = regulator_list_voltage_linear,
	.map_voltage = regulator_map_voltage_linear,
	.get_voltage_sel = regulator_get_voltage_sel_regmap,
	.set_voltage_sel = regulator_set_voltage_sel_regmap,
};

static const struct regulator_desc s2mpb02_ldo16 = {
	.name = "s2mpb02-ldo16",
	.of_match = "ldo16",
	.regulators_node = "regulators",
	.type = REGULATOR_VOLTAGE,
	.owner = THIS_MODULE,
	.ops = &s2mpb02_ldo16_ops,
	.min_uV = 600000,
	.uV_step = 25000,
	.n_voltages = 128,
	.vsel_reg = S2MPB02_L16CTRL,
	.vsel_mask = GENMASK(6, 0),
	.enable_reg = S2MPB02_L16CTRL,
	.enable_mask = BIT(7),
	.enable_time = 180,
};

static const struct regmap_config s2mpb02_regmap = {
	.reg_bits = 8,
	.val_bits = 8,
	.max_register = S2MPB02_L16CTRL,
};

static int s2mpb02_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct regulator_config config = { .dev = dev };
	unsigned int revision;
	int ret;

	config.regmap = devm_regmap_init_i2c(client, &s2mpb02_regmap);
	if (IS_ERR(config.regmap))
		return PTR_ERR(config.regmap);

	ret = regmap_read(config.regmap, S2MPB02_BST_CTRL2, &revision);
	if (ret)
		return dev_err_probe(dev, ret, "cannot read S2MPB02\n");

	return PTR_ERR_OR_ZERO(devm_regulator_register(dev, &s2mpb02_ldo16,
						      &config));
}

static const struct of_device_id s2mpb02_match[] = {
	{ .compatible = "samsung,s2mpb02-ldo16" },
	{ }
};
MODULE_DEVICE_TABLE(of, s2mpb02_match);

static struct i2c_driver s2mpb02_driver = {
	.probe = s2mpb02_probe,
	.driver = {
		.name = "s2mpb02-ldo16",
		.of_match_table = s2mpb02_match,
	},
};
module_i2c_driver(s2mpb02_driver);

MODULE_DESCRIPTION("Samsung S2MPB02 touch-key LDO");
MODULE_LICENSE("GPL");
