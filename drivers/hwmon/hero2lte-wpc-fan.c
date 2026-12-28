// SPDX-License-Identifier: GPL-2.0-only
/*
 * SM-G935F TP7015 (VIB_PWM), Samsung PWM1 at 25 kHz.
 * Requires the opt-in fan DT and an external open-drain stage with its
 * input pulled low when the SoC is unpowered. Never controls LDO34.
 */
#include <linux/hwmon.h>
#include <linux/iio/consumer.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/platform_device.h>
#include <linux/pm.h>
#include <linux/property.h>
#include <linux/pwm.h>
#include <linux/workqueue.h>

#define FAN_PERIOD_NS		40000
#define FAN_POLL_MS		1000
#define FAN_MARGIN_MC		2000
#define FAN_RAMP_MC		8000
#define FAN_MAX_DUTY		255

struct hero_fan {
	struct device *dev;
	struct pwm_device *pwm;
	struct pwm_state pwm_state;
	struct iio_channel *adc;
	struct delayed_work work;
	struct mutex lock;
	u32 *table;
	int pairs;
	int target;
	int offset;
	int temperature;
	int duty;
	bool sensor_fault;
};

static int hero_fan_temperature(const u32 *table, int pairs, int raw, int *temp)
{
	int i;

	if (raw < (int)table[0] || raw > (int)table[2 * (pairs - 1)])
		return -ERANGE;

	for (i = 1; i < pairs; i++) {
		int lo = table[2 * (i - 1)], hi = table[2 * i];
		int warm = (s32)table[2 * (i - 1) + 1];
		int cool = (s32)table[2 * i + 1];

		if (raw <= hi) {
			*temp = warm - DIV_ROUND_CLOSEST((warm - cool) * (raw - lo),
							 hi - lo);
			return 0;
		}
	}

	return -ERANGE;
}

static int hero_fan_duty(int temp, int target)
{
	int full = target - FAN_MARGIN_MC;
	int level = clamp(temp - (full - FAN_RAMP_MC), 0, FAN_RAMP_MC);

	return DIV_ROUND_CLOSEST(level * FAN_MAX_DUTY, FAN_RAMP_MC);
}

static int hero_fan_apply(struct hero_fan *fan, int duty)
{
	struct pwm_state state = fan->pwm_state;
	int ret;

	if (fan->duty == duty)
		return 0;

	/*
	 * The Samsung provider cannot produce a literal 0% duty. A constant
	 * inactive output is 100% duty with the opposite polarity instead.
	 * The DT polarity accounts for inversion by the external sink stage.
	 */
	if (!duty) {
		state.polarity = state.polarity == PWM_POLARITY_NORMAL ?
				 PWM_POLARITY_INVERSED : PWM_POLARITY_NORMAL;
		state.duty_cycle = state.period;
	} else {
		state.duty_cycle = DIV_ROUND_CLOSEST_ULL(state.period * duty,
							 FAN_MAX_DUTY);
	}

	ret = pwm_apply_might_sleep(fan->pwm, &state);
	fan->duty = ret ? -1 : duty;
	return ret;
}

static void hero_fan_update(struct work_struct *work)
{
	struct hero_fan *fan = container_of(to_delayed_work(work),
					  struct hero_fan, work);
	int ret, raw, temp, duty;

	ret = iio_read_channel_raw(fan->adc, &raw);
	if (ret >= 0)
		ret = hero_fan_temperature(fan->table, fan->pairs, raw, &temp);

	scoped_guard(mutex, &fan->lock) {
		fan->sensor_fault = ret < 0;
		if (fan->sensor_fault) {
			duty = FAN_MAX_DUTY;
		} else {
			fan->temperature = temp + fan->offset;
			duty = hero_fan_duty(fan->temperature, fan->target);
		}
		ret = hero_fan_apply(fan, duty);
		if (ret) {
			dev_err_ratelimited(fan->dev, "cannot update fan PWM: %d\n", ret);
			hero_fan_apply(fan, FAN_MAX_DUTY);
		}
	}

	queue_delayed_work(system_freezable_wq, &fan->work,
			   msecs_to_jiffies(FAN_POLL_MS));
}

static umode_t hero_fan_visible(const void *data, enum hwmon_sensor_types type,
			       u32 attr, int channel)
{
	if (type == hwmon_temp &&
	    (attr == hwmon_temp_max || attr == hwmon_temp_offset))
		return 0644;
	return 0444;
}

static int hero_fan_read(struct device *dev, enum hwmon_sensor_types type,
			 u32 attr, int channel, long *val)
{
	struct hero_fan *fan = dev_get_drvdata(dev);

	guard(mutex)(&fan->lock);
	if (type == hwmon_pwm && attr == hwmon_pwm_input) {
		if (fan->duty < 0)
			return -ENODATA;
		*val = fan->duty;
		return 0;
	}
	if (type != hwmon_temp)
		return -EOPNOTSUPP;

	switch (attr) {
	case hwmon_temp_input:
		if (fan->sensor_fault)
			return -ENODATA;
		*val = fan->temperature;
		return 0;
	case hwmon_temp_fault:
		*val = fan->sensor_fault;
		return 0;
	case hwmon_temp_max:
		*val = fan->target;
		return 0;
	case hwmon_temp_offset:
		*val = fan->offset;
		return 0;
	default:
		return -EOPNOTSUPP;
	}
}

static int hero_fan_write(struct device *dev, enum hwmon_sensor_types type,
			  u32 attr, int channel, long val)
{
	struct hero_fan *fan = dev_get_drvdata(dev);

	if (type != hwmon_temp)
		return -EOPNOTSUPP;

	guard(mutex)(&fan->lock);
	switch (attr) {
	case hwmon_temp_max:
		if (val < 30000 || val > 60000)
			return -ERANGE;
		fan->target = val;
		return 0;
	case hwmon_temp_offset:
		if (val < -10000 || val > 10000)
			return -ERANGE;
		fan->offset = val;
		return 0;
	default:
		return -EOPNOTSUPP;
	}
}

static const struct hwmon_channel_info * const hero_fan_info[] = {
	HWMON_CHANNEL_INFO(temp, HWMON_T_INPUT | HWMON_T_FAULT |
			  HWMON_T_MAX | HWMON_T_OFFSET),
	HWMON_CHANNEL_INFO(pwm, HWMON_PWM_INPUT),
	NULL
};

static const struct hwmon_ops hero_fan_hwmon_ops = {
	.is_visible = hero_fan_visible,
	.read = hero_fan_read,
	.write = hero_fan_write,
};

static const struct hwmon_chip_info hero_fan_chip_info = {
	.ops = &hero_fan_hwmon_ops,
	.info = hero_fan_info,
};

static void hero_fan_stop(void *data)
{
	struct hero_fan *fan = data;

	cancel_delayed_work_sync(&fan->work);
	if (hero_fan_apply(fan, FAN_MAX_DUTY))
		dev_warn(fan->dev, "cannot set full fan duty at stop\n");
}

static int hero_fan_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev, *hwmon;
	struct hero_fan *fan;
	u32 target;
	int count, i, ret;

	fan = devm_kzalloc(dev, sizeof(*fan), GFP_KERNEL);
	if (!fan)
		return -ENOMEM;

	count = device_property_count_u32(dev, "samsung,adc-temperature-table");
	if (count < 4 || count > 128 || count % 2)
		return dev_err_probe(dev, -EINVAL, "invalid ADC temperature table length\n");

	fan->table = devm_kcalloc(dev, count, sizeof(*fan->table), GFP_KERNEL);
	if (!fan->table)
		return -ENOMEM;

	ret = device_property_read_u32_array(dev, "samsung,adc-temperature-table",
					     fan->table, count);
	if (ret)
		return ret;
	for (i = 0; i < count; i += 2) {
		int temp = (s32)fan->table[i + 1];

		if (!fan->table[i] || fan->table[i] >= 4095 ||
		    temp < -40000 || temp > 125000 ||
		    (i && (fan->table[i] <= fan->table[i - 2] ||
			   temp >= (s32)fan->table[i - 1])))
			return dev_err_probe(dev, -EINVAL, "invalid ADC temperature table ordering\n");
	}

	fan->pairs = count / 2;
	fan->dev = dev;
	fan->target = 45000;
	ret = device_property_read_u32(dev, "samsung,target-millicelsius", &target);
	if (!ret) {
		if (target < 30000 || target > 60000)
			return -ERANGE;
		fan->target = target;
	} else if (device_property_present(dev, "samsung,target-millicelsius")) {
		return ret;
	}

	fan->adc = devm_iio_channel_get(dev, NULL);
	if (IS_ERR(fan->adc))
		return dev_err_probe(dev, PTR_ERR(fan->adc), "cannot get WPC ADC\n");

	fan->pwm = devm_pwm_get(dev, NULL);
	if (IS_ERR(fan->pwm))
		return dev_err_probe(dev, PTR_ERR(fan->pwm), "cannot get TP7015 PWM\n");

	pwm_init_state(fan->pwm, &fan->pwm_state);
	if (fan->pwm_state.period != FAN_PERIOD_NS)
		return dev_err_probe(dev, -EINVAL, "TP7015 requires 25 kHz PWM\n");

	fan->pwm_state.enabled = true;
	fan->duty = -1;
	fan->sensor_fault = true;
	mutex_init(&fan->lock);
	INIT_DELAYED_WORK(&fan->work, hero_fan_update);
	platform_set_drvdata(pdev, fan);

	ret = hero_fan_apply(fan, FAN_MAX_DUTY);
	if (ret)
		return dev_err_probe(dev, ret, "cannot initialize fan PWM\n");

	ret = devm_add_action_or_reset(dev, hero_fan_stop, fan);
	if (ret)
		return ret;

	hwmon = devm_hwmon_device_register_with_info(dev, "ss7e_wpc_fan", fan,
						    &hero_fan_chip_info, NULL);
	if (IS_ERR(hwmon))
		return PTR_ERR(hwmon);

	queue_delayed_work(system_freezable_wq, &fan->work, 0);
	return 0;
}

static void hero_fan_shutdown(struct platform_device *pdev)
{
	hero_fan_stop(platform_get_drvdata(pdev));
}

static int hero_fan_suspend(struct device *dev)
{
	hero_fan_stop(dev_get_drvdata(dev));
	return 0;
}

static int hero_fan_resume(struct device *dev)
{
	struct hero_fan *fan = dev_get_drvdata(dev);

	queue_delayed_work(system_freezable_wq, &fan->work, 0);
	return 0;
}

static DEFINE_SIMPLE_DEV_PM_OPS(hero_fan_pm, hero_fan_suspend, hero_fan_resume);

static const struct of_device_id hero_fan_of_match[] = {
	{ .compatible = "samsung,hero2lte-wpc-fan" },
	{ }
};
MODULE_DEVICE_TABLE(of, hero_fan_of_match);

static struct platform_driver hero_fan_driver = {
	.probe = hero_fan_probe,
	.shutdown = hero_fan_shutdown,
	.driver = {
		.name = "hero2lte-wpc-fan",
		.of_match_table = hero_fan_of_match,
		.pm = pm_sleep_ptr(&hero_fan_pm),
	},
};
module_platform_driver(hero_fan_driver);

MODULE_DESCRIPTION("Galaxy S7 Edge TP7015 fan controller");
MODULE_IMPORT_NS("IIO_CONSUMER");
MODULE_LICENSE("GPL");
