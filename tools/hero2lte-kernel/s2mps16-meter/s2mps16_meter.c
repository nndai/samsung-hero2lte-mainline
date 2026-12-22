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
#define S2MPS16_ADC_MUX_PROGRAM 0x50
#define S2MPS16_ADC_MUX_READ 0x5f
#define S2MPS16_ADC_SAMPLE_STREAM 0xcf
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
static bool mux_changed;
static bool initialize_empty_mux;
module_param(initialize_empty_mux, bool, 0400);
MODULE_PARM_DESC(initialize_empty_mux, "Temporarily initialize the Samsung BUCK map when the ADC is disabled and empty");
static struct device *pmic;
static struct regmap *map;
static DEFINE_MUTEX(adc_lock);

static int s2m_adc_read_data(u8 *adc_val)
{
	int ret;

	ret = regmap_write(map, S2MPS16_REG_ADC_CTRL2, S2MPS16_ADC_SAMPLE_STREAM);
	if (ret)
		return ret;
	return regmap_noinc_read(map, S2MPS16_REG_ADC_DATA, adc_val,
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

/* Samsung 4.4 adc_init(): enable mux programming, then send one burst.
 * ADC_DATA is a single port with an internal pointer, not a register range.
 */
static int program_mux(const u8 *mux)
{
	int ret;

	ret = regmap_write(map, S2MPS16_REG_ADC_CTRL2, S2MPS16_ADC_MUX_PROGRAM);
	if (ret)
		return ret;
	return regmap_noinc_write(map, S2MPS16_REG_ADC_DATA,
				  mux, S2MPS16_MAX_ADC_CHANNEL);
}

static int read_mux(u8 *mux)
{
	int ret;

	ret = regmap_write(map, S2MPS16_REG_ADC_CTRL2, S2MPS16_ADC_MUX_READ);
	if (ret)
		return ret;
	return regmap_noinc_read(map, S2MPS16_REG_ADC_DATA,
				 mux, S2MPS16_MAX_ADC_CHANNEL);
}

static void restore_adc(void)
{
	if (mux_changed && program_mux(saved_mux))
		dev_err(pmic, "ADC channel restore failed\n");
	if (regmap_write(map, S2MPS16_REG_ADC_CTRL2, saved_ctrl))
		dev_err(pmic, "ADC control restore failed\n");
}

static int __init meter_init(void)
{
	u8 observed[S2MPS16_MAX_ADC_CHANNEL];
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
	/* After a watchdog reset CTRL2 can retain the stream position of
	 * our own reader. The isolated read-only UFS image uses the same
	 * initramfs. Still require the exact BUCK1..8 mux below.
	 */
	if (saved_ctrl && saved_ctrl != S2MPS16_ADCEN_MASK &&
	    !((saved_ctrl & 0xf8) == (S2MPS16_ADC_SAMPLE_STREAM & 0xf8) &&
	      (of_property_read_bool(of_root, "samsung,hero2lte-mif-ram-test") ||
	       of_property_read_bool(of_root, "samsung,hero2lte-g3d-ram-test") ||
	       (IS_BUILTIN(CONFIG_SCSI_UFS_READ_ONLY) &&
		!IS_ENABLED(CONFIG_SCSI_UFS_HERO2LTE_USERDATA) &&
		!IS_ENABLED(CONFIG_SCSI_UFS_HERO2LTE_SYSTEM) &&
		of_property_read_bool(of_root, "samsung,hero2lte-mif-ufs-ro-test"))))) {
		ret = -EBUSY;
		goto put;
	}
	ret = read_mux(saved_mux);
	if (ret)
		goto restore;
	dev_info(pmic, "ADC mux: %*ph\n", (int)sizeof(saved_mux), saved_mux);
	if (memcmp(saved_mux, adc_reg, sizeof(saved_mux))) {
		ret = -EINVAL;
		if (!initialize_empty_mux || ctrl1 || saved_ctrl ||
		    memchr_inv(saved_mux, 0, sizeof(saved_mux)))
			goto restore;

		mux_changed = true;
		ret = program_mux(adc_reg);
		if (!ret)
			ret = read_mux(observed);
		if (ret)
			goto restore;
		if (memcmp(observed, adc_reg, sizeof(observed))) {
			dev_err(pmic, "ADC mux readback: %*ph\n",
				(int)sizeof(observed), observed);
			ret = -EIO;
			goto restore;
		}
		dev_info(pmic, "Using temporary Samsung BUCK1-8 ADC map\n");
	}
	ret = regmap_write(map, S2MPS16_REG_ADC_CTRL2, S2MPS16_ADCEN_MASK);
	if (!ret)
		ret = device_create_file(pmic, &dev_attr_rails);
	if (!ret)
		return 0;
restore:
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
