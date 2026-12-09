// SPDX-License-Identifier: GPL-2.0-only
/*
 * Samsung S6SA552 touchscreen controller (Galaxy S7 / S7 edge)
 *
 * Based on Samsung's sec_ts driver in the universal8890 kernel: the
 * controller boots its own firmware from flash, reports one 8-byte event
 * per READ_ONE_EVENT, and only needs SENSE_ON to start scanning. The
 * firmware update, factory and gesture paths of sec_ts are not here.
 */

#include <linux/delay.h>
#include <linux/i2c.h>
#include <linux/input.h>
#include <linux/input/mt.h>
#include <linux/input/touchscreen.h>
#include <linux/interrupt.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/regulator/consumer.h>

#define S6SA552_SENSE_ON		0x40
#define S6SA552_SENSE_OFF		0x41
#define S6SA552_SW_RESET		0x42
#define S6SA552_READ_DEVICE_ID		0x52
#define S6SA552_READ_BOOT_STATUS	0x55
#define S6SA552_CLEAR_EVENT_STACK	0x60
#define S6SA552_READ_ONE_EVENT		0x71

#define S6SA552_EVENT_SIZE		8
#define S6SA552_MAX_EVENTS		128
#define S6SA552_MAX_FINGERS		10
#define S6SA552_MAX_COORD		4095

/* byte 0: [7:6] event id, [5:3] touch type, [2:0] touch status (action) */
#define S6SA552_EID_STATUS		0
#define S6SA552_EID_COORDINATE		1
#define S6SA552_EID_GESTURE		2

#define S6SA552_STATUS_ACK		0x01
#define S6SA552_ACK_BOOT_COMPLETE	0x0c

#define S6SA552_ACTION_PRESS		1
#define S6SA552_ACTION_MOVE		2
#define S6SA552_ACTION_RELEASE		3

#define S6SA552_BOOT_APP_MODE		0x20

struct s6sa552_data {
	struct i2c_client *client;
	struct input_dev *input;
	struct touchscreen_properties prop;
	struct regulator_bulk_data supplies[2];
};

static int s6sa552_write_cmd(struct s6sa552_data *ts, u8 cmd)
{
	int ret = i2c_master_send(ts->client, &cmd, 1);

	return ret == 1 ? 0 : (ret < 0 ? ret : -EIO);
}

/* the register is written, then read in a transfer of its own (as sec_ts) */
static int s6sa552_read(struct s6sa552_data *ts, u8 reg, u8 *buf, int len)
{
	int ret;

	ret = s6sa552_write_cmd(ts, reg);
	if (ret)
		return ret;
	usleep_range(100, 150);
	ret = i2c_master_recv(ts->client, buf, len);
	return ret == len ? 0 : (ret < 0 ? ret : -EIO);
}

static void s6sa552_report_coordinate(struct s6sa552_data *ts, const u8 *ev)
{
	int action = ev[0] & 0x07;
	int id = (ev[1] & 0x0f) - 1;
	unsigned int x, y;

	if (id < 0 || id >= S6SA552_MAX_FINGERS)
		return;

	input_mt_slot(ts->input, id);
	if (action == S6SA552_ACTION_RELEASE) {
		input_mt_report_slot_inactive(ts->input);
		return;
	}
	if (action != S6SA552_ACTION_PRESS && action != S6SA552_ACTION_MOVE)
		return;

	x = (ev[2] << 4) | (ev[4] >> 4);
	y = (ev[3] << 4) | (ev[4] & 0x0f);
	input_mt_report_slot_state(ts->input, MT_TOOL_FINGER, true);
	touchscreen_report_pos(ts->input, &ts->prop, x, y, true);
	input_report_abs(ts->input, ABS_MT_TOUCH_MAJOR, ev[6]);
	input_report_abs(ts->input, ABS_MT_TOUCH_MINOR, ev[7]);
	input_report_abs(ts->input, ABS_MT_PRESSURE, ev[5] ?: 1);
}

static irqreturn_t s6sa552_irq(int irq, void *dev_id)
{
	struct s6sa552_data *ts = dev_id;
	u8 ev[S6SA552_EVENT_SIZE];
	int i, ret;

	for (i = 0; i < S6SA552_MAX_EVENTS; i++) {
		ret = s6sa552_read(ts, S6SA552_READ_ONE_EVENT, ev, sizeof(ev));
		if (ret) {
			dev_err_ratelimited(&ts->client->dev, "reading an event: %d\n", ret);
			break;
		}

		switch (ev[0] >> 6) {
		case S6SA552_EID_COORDINATE:
			s6sa552_report_coordinate(ts, ev);
			continue;
		case S6SA552_EID_STATUS:
			/* the last event: an empty one or a status */
			if (ev[0] == S6SA552_STATUS_ACK && ev[1] == S6SA552_ACK_BOOT_COMPLETE &&
			    ev[2] == 0x20) {
				/* the controller's watchdog reset it: scan again */
				dev_warn(&ts->client->dev, "controller reset itself\n");
				s6sa552_write_cmd(ts, S6SA552_SENSE_ON);
			}
			break;
		default:
			continue;	/* gestures: not used */
		}
		break;
	}
	if (i == S6SA552_MAX_EVENTS)
		s6sa552_write_cmd(ts, S6SA552_CLEAR_EVENT_STACK);

	input_mt_sync_frame(ts->input);
	input_sync(ts->input);

	return IRQ_HANDLED;
}

static int s6sa552_wait_boot(struct s6sa552_data *ts)
{
	u8 ev[S6SA552_EVENT_SIZE];
	int i;

	for (i = 0; i < 50; i++) {
		if (!s6sa552_read(ts, S6SA552_READ_ONE_EVENT, ev, sizeof(ev)) &&
		    ev[0] == S6SA552_STATUS_ACK && ev[1] == S6SA552_ACK_BOOT_COMPLETE)
			return 0;
		msleep(20);
	}
	return -ETIMEDOUT;
}

static void s6sa552_power_off(void *data)
{
	struct s6sa552_data *ts = data;

	regulator_bulk_disable(ARRAY_SIZE(ts->supplies), ts->supplies);
}

static int s6sa552_input_open(struct input_dev *dev)
{
	struct s6sa552_data *ts = input_get_drvdata(dev);

	return s6sa552_write_cmd(ts, S6SA552_SENSE_ON);
}

static void s6sa552_input_close(struct input_dev *dev)
{
	struct s6sa552_data *ts = input_get_drvdata(dev);

	s6sa552_write_cmd(ts, S6SA552_SENSE_OFF);
}

static int s6sa552_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct s6sa552_data *ts;
	u8 id[3], status;
	int ret;

	ts = devm_kzalloc(dev, sizeof(*ts), GFP_KERNEL);
	if (!ts)
		return -ENOMEM;
	ts->client = client;
	i2c_set_clientdata(client, ts);

	/* sec_ts turns the logic supply on before the analog one */
	ts->supplies[0].supply = "vdd";
	ts->supplies[1].supply = "avdd";
	ret = devm_regulator_bulk_get(dev, ARRAY_SIZE(ts->supplies), ts->supplies);
	if (ret)
		return dev_err_probe(dev, ret, "getting the supplies\n");
	ret = regulator_enable(ts->supplies[0].consumer);
	if (ret)
		return ret;
	ret = regulator_enable(ts->supplies[1].consumer);
	if (ret) {
		regulator_disable(ts->supplies[0].consumer);
		return ret;
	}
	ret = devm_add_action_or_reset(dev, s6sa552_power_off, ts);
	if (ret)
		return ret;
	msleep(70);

	if (s6sa552_wait_boot(ts))
		dev_warn(dev, "no boot-complete event (already running?)\n");

	ret = s6sa552_read(ts, S6SA552_READ_BOOT_STATUS, &status, 1);
	if (ret)
		return dev_err_probe(dev, ret, "reading the boot status\n");
	if (status != S6SA552_BOOT_APP_MODE)
		return dev_err_probe(dev, -ENODEV,
				     "not running its firmware (boot status 0x%02x)\n", status);
	if (!s6sa552_read(ts, S6SA552_READ_DEVICE_ID, id, sizeof(id)))
		dev_info(dev, "device id %02x %02x %02x\n", id[0], id[1], id[2]);

	ts->input = devm_input_allocate_device(dev);
	if (!ts->input)
		return -ENOMEM;
	ts->input->name = "s6sa552";
	ts->input->id.bustype = BUS_I2C;
	ts->input->open = s6sa552_input_open;
	ts->input->close = s6sa552_input_close;
	input_set_abs_params(ts->input, ABS_MT_POSITION_X, 0, S6SA552_MAX_COORD, 0, 0);
	input_set_abs_params(ts->input, ABS_MT_POSITION_Y, 0, S6SA552_MAX_COORD, 0, 0);
	input_set_abs_params(ts->input, ABS_MT_TOUCH_MAJOR, 0, 255, 0, 0);
	input_set_abs_params(ts->input, ABS_MT_TOUCH_MINOR, 0, 255, 0, 0);
	input_set_abs_params(ts->input, ABS_MT_PRESSURE, 0, 255, 0, 0);
	touchscreen_parse_properties(ts->input, true, &ts->prop);
	input_set_drvdata(ts->input, ts);

	ret = input_mt_init_slots(ts->input, S6SA552_MAX_FINGERS,
				  INPUT_MT_DIRECT | INPUT_MT_DROP_UNUSED);
	if (ret)
		return ret;

	s6sa552_write_cmd(ts, S6SA552_CLEAR_EVENT_STACK);
	ret = devm_request_threaded_irq(dev, client->irq, NULL, s6sa552_irq,
					IRQF_ONESHOT, "s6sa552", ts);
	if (ret)
		return ret;

	return input_register_device(ts->input);
}

static const struct of_device_id s6sa552_of_match[] = {
	{ .compatible = "samsung,s6sa552" },
	{ }
};
MODULE_DEVICE_TABLE(of, s6sa552_of_match);

static const struct i2c_device_id s6sa552_id[] = {
	{ "s6sa552" },
	{ }
};
MODULE_DEVICE_TABLE(i2c, s6sa552_id);

static struct i2c_driver s6sa552_driver = {
	.driver = {
		.name = "s6sa552",
		.of_match_table = s6sa552_of_match,
	},
	.probe = s6sa552_probe,
	.id_table = s6sa552_id,
};
module_i2c_driver(s6sa552_driver);

MODULE_DESCRIPTION("Samsung S6SA552 touchscreen driver");
MODULE_LICENSE("GPL");
