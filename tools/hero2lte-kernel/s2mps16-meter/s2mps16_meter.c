// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * S2MPS16 ADC from Samsung 4.4 57af758d drivers/rtc/rtc-sec.c
 * and include/linux/mfd/samsung/s2mps16.h. BUCK channels only.
 * Copyright (c) 2012 Samsung Electronics Co., Ltd
 */
#include <linux/i2c.h>
#include <linux/mfd/samsung/s2mps16.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/regmap.h>

#define S2MPS16_MAX_ADC_CHANNEL 8
#define S2MPS16_ADCEN_MASK 0x80
#define S2MPS16_BS 15625
#define S2MPS16_BT 46875
#define S2MPS16_BV 15625
#define S2MPS16_BB 15625

static const unsigned int s2mps16_buck_coeffs[12] = {
	S2MPS16_BS, S2MPS16_BT, S2MPS16_BS, S2MPS16_BS,
	S2MPS16_BS, S2MPS16_BT, S2MPS16_BS, S2MPS16_BV,
	S2MPS16_BV, S2MPS16_BS, S2MPS16_BS, S2MPS16_BB
};

static const u8 adc_reg[S2MPS16_MAX_ADC_CHANNEL] = { 1, 2, 3, 4, 5, 6, 7, 8 };
static u8 saved_mux[S2MPS16_MAX_ADC_CHANNEL];
static unsigned int saved_ctrl;
static struct device *pmic;
static struct regmap *map;
static DEFINE_MUTEX(adc_lock);

static int s2m_adc_read_data(u8 *adc_val)
{
	int ret;

	ret = regmap_write(map, S2MPS16_REG_ADC_CTRL2, 0xcf);
	if (ret)
		return ret;
	return regmap_raw_read(map, S2MPS16_REG_ADC_DATA, adc_val,
			       S2MPS16_MAX_ADC_CHANNEL);
}

static ssize_t rails_show(struct device *dev, struct device_attribute *attr,
			  char *buf)
{
	u8 adc_val[S2MPS16_MAX_ADC_CHANNEL];
	int i, ret, len = 0;

	mutex_lock(&adc_lock);
	ret = s2m_adc_read_data(adc_val);
	mutex_unlock(&adc_lock);
	if (ret)
		return ret;
	for (i = 0; i < ARRAY_SIZE(adc_reg); i++)
		len += sysfs_emit_at(buf, len, "%u %u %u\n", adc_reg[i],
				     adc_val[i], adc_val[i] *
				     s2mps16_buck_coeffs[adc_reg[i] - 1]);
	return len;
}
static DEVICE_ATTR_RO(rails);

static void restore_adc(void)
{
	if (regmap_write(map, S2MPS16_REG_ADC_CTRL2, saved_ctrl))
		dev_err(pmic, "ADC control restore failed\n");
}

static int __init meter_init(void)
{
	unsigned int ctrl1;
	int ret;

	if (!of_machine_is_compatible("samsung,hero2lte"))
		return -ENODEV;
	pmic = bus_find_device_by_name(&i2c_bus_type, NULL, "2-0066");
	if (!pmic)
		return -ENODEV;
	ret = -ENODEV;
	if (!of_device_is_compatible(pmic->of_node, "samsung,s2mps16-pmic"))
		goto put;
	map = dev_get_regmap(pmic, NULL);
	if (!map)
		goto put;
	ret = regmap_read(map, S2MPS16_REG_ADC_CTRL1, &ctrl1);
	if (!ret)
		ret = regmap_read(map, S2MPS16_REG_ADC_CTRL2, &saved_ctrl);
	if (ret)
		goto put;
	dev_info(pmic, "ADC control before sampling: %02x %02x\n",
		 ctrl1, saved_ctrl);
	if (saved_ctrl && saved_ctrl != S2MPS16_ADCEN_MASK) {
		ret = -EBUSY;
		goto put;
	}
	/* Read pointer increments before the first byte, as for 0xcf. */
	ret = regmap_write(map, S2MPS16_REG_ADC_CTRL2, 0x5f);
	if (!ret)
		ret = regmap_raw_read(map, S2MPS16_REG_ADC_DATA, saved_mux,
				      sizeof(saved_mux));
	if (ret) {
		restore_adc();
		goto put;
	}
	dev_info(pmic, "ADC mux: %*ph\n", (int)sizeof(saved_mux), saved_mux);
	/* Never reprogram the mux. Reject non-stock firmware mappings. */
	if (memcmp(saved_mux, adc_reg, sizeof(saved_mux))) {
		restore_adc();
		ret = -EINVAL;
		goto put;
	}
	ret = regmap_write(map, S2MPS16_REG_ADC_CTRL2, S2MPS16_ADCEN_MASK);
	if (!ret)
		ret = device_create_file(pmic, &dev_attr_rails);
	if (!ret)
		return 0;
	restore_adc();
put:
	put_device(pmic);
	return ret;
}

static void __exit meter_exit(void)
{
	device_remove_file(pmic, &dev_attr_rails);
	restore_adc();
	put_device(pmic);
}
module_init(meter_init);
module_exit(meter_exit);

MODULE_DESCRIPTION("Temporary Galaxy S7 edge S2MPS16 BUCK current meter");
MODULE_LICENSE("GPL");
