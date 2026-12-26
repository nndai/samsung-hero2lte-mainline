// SPDX-License-Identifier: GPL-2.0-only
#include <linux/fs_struct.h>
#include <linux/inetdevice.h>
#include <linux/input.h>
#include <linux/leds.h>
#include <linux/magic.h>
#include <linux/module.h>
#include <linux/netdevice.h>
#include <linux/of.h>
#include <linux/power_supply.h>
#include <linux/reboot.h>
#include <linux/tracepoint.h>
#include <linux/workqueue.h>
#include <net/inet_hashtables.h>

#include "../../../../fs/ext4/ext4.h"

#define SS7E_WIFI "wlp1s0"
#define MONITOR_PORT 8443

enum status { OFF, FAULT, LOW, ONLINE, READY, SHUTDOWN };
enum color { RED, GREEN, BLUE, TOUCHKEYS, LED_COUNT };

static struct led_lookup_data lookups[] = {
	{ .provider = "red:status", .dev_id = "ss7e-status-led", .con_id = "red" },
	{ .provider = "green:status", .dev_id = "ss7e-status-led", .con_id = "green" },
	{ .provider = "blue:status", .dev_id = "ss7e-status-led", .con_id = "blue" },
	{ .provider = "white:status:touchkeys", .dev_id = "ss7e-status-led", .con_id = "touchkeys" },
};
static struct led_classdev *leds[LED_COUNT];
static struct device *consumer;
static struct tracepoint *ext4_error_tp;
static dev_t root_dev;
static bool ext4_failed;
static bool systemd_failed;
static bool running;
static bool shutting_down;
static enum status previous;
static void update(struct work_struct *work);
static DECLARE_DELAYED_WORK(status_work, update);

/* Two pulses with a short gap and a longer pause. */
static const unsigned int beacon_ms[] = { 250, 250, 250, 2500 };
static unsigned int beacon_step;
static enum color beacon_color;

static void step_beacon(struct work_struct *work)
{
	struct led_classdev *led = leds[beacon_color];
	unsigned int step = beacon_step;

	led_set_brightness(led, step % 2 ? LED_OFF : led->max_brightness);
	beacon_step = (step + 1) % ARRAY_SIZE(beacon_ms);
	queue_delayed_work(system_power_efficient_wq, to_delayed_work(work),
			   msecs_to_jiffies(beacon_ms[step]));
}
static DECLARE_DELAYED_WORK(beacon_work, step_beacon);

static void power_key_held(struct work_struct *work)
{
	orderly_poweroff(false);
}
static DECLARE_DELAYED_WORK(power_key_work, power_key_held);

struct power_key_handle {
	struct input_handle handle;
	bool armed;
};

static void key_event(struct input_handle *handle, unsigned int type,
		      unsigned int code, int value)
{
	struct power_key_handle *key =
		container_of(handle, struct power_key_handle, handle);

	if (type != EV_KEY || code != KEY_POWER)
		return;
	if (value == 1 && key->armed)
		queue_delayed_work(system_power_efficient_wq, &power_key_work,
				   msecs_to_jiffies(10000));
	else if (value == 0) {
		cancel_delayed_work(&power_key_work);
		key->armed = true;
	}
}

static int key_connect(struct input_handler *handler, struct input_dev *dev,
		       const struct input_device_id *id)
{
	struct power_key_handle *key;
	struct input_handle *handle;
	unsigned long flags;
	int ret;

	if (!dev->name || strcmp(dev->name, "gpio-keys"))
		return -ENODEV;
	key = kzalloc_obj(*key);
	if (!key)
		return -ENOMEM;
	handle = &key->handle;
	handle->dev = dev;
	handle->handler = handler;
	handle->name = "ss7e-poweroff";
	ret = input_register_handle(handle);
	if (ret)
		goto free_handle;
	ret = input_open_device(handle);
	if (!ret) {
		/* A boot hold already down at attach must be released first. */
		spin_lock_irqsave(&dev->event_lock, flags);
		key->armed = !test_bit(KEY_POWER, dev->key);
		spin_unlock_irqrestore(&dev->event_lock, flags);
		return 0;
	}
	input_unregister_handle(handle);
free_handle:
	kfree(key);
	return ret;
}

static void key_disconnect(struct input_handle *handle)
{
	input_close_device(handle);
	input_unregister_handle(handle);
	cancel_delayed_work_sync(&power_key_work);
	kfree(container_of(handle, struct power_key_handle, handle));
}

static const struct input_device_id key_ids[] = {
	{
		.flags = INPUT_DEVICE_ID_MATCH_EVBIT | INPUT_DEVICE_ID_MATCH_KEYBIT,
		.evbit = { BIT(EV_KEY) },
		.keybit = { [BIT_WORD(KEY_POWER)] = BIT_MASK(KEY_POWER) },
	},
	{ }
};

static struct input_handler power_keys = {
	.name = "ss7e-poweroff",
	.id_table = key_ids,
	.event = key_event,
	.connect = key_connect,
	.disconnect = key_disconnect,
};

static void refresh(void)
{
	if (READ_ONCE(running))
		mod_delayed_work(system_power_efficient_wq, &status_work, 0);
}

static int set_systemd_failed(const char *value, const struct kernel_param *kp)
{
	bool failed;
	int ret = kstrtobool(value, &failed);

	if (ret)
		return ret;
	if (READ_ONCE(systemd_failed) != failed) {
		WRITE_ONCE(systemd_failed, failed);
		refresh();
	}
	return 0;
}

static const struct kernel_param_ops fault_ops = {
	.set = set_systemd_failed,
	.get = param_get_bool,
};
module_param_cb(systemd_failed, &fault_ops, &systemd_failed, 0600);

static int start_shutdown(const char *value, const struct kernel_param *kp)
{
	bool start;
	int ret = kstrtobool(value, &start);

	if (ret)
		return ret;
	WRITE_ONCE(shutting_down, start);
	refresh();
	return 0;
}

static const struct kernel_param_ops shutdown_ops = {
	.set = start_shutdown,
	.get = param_get_bool,
};
module_param_cb(shutdown, &shutdown_ops, &shutting_down, 0600);

static void set_led(enum status status)
{
	enum color selected;
	unsigned long on = 0, off = 0;
	int i;

	if (status == previous)
		return;
	if (previous == ONLINE || previous == READY)
		cancel_delayed_work_sync(&beacon_work);
	previous = status;
	for (i = 0; i < TOUCHKEYS; i++)
		led_set_brightness(leds[i], LED_OFF);

	switch (status) {
	case FAULT:
		selected = RED;
		on = off = 200;
		break;
	case LOW:
	case SHUTDOWN:
		selected = RED;
		break;
	case ONLINE:
	case READY:
		beacon_color = status == ONLINE ? GREEN : BLUE;
		beacon_step = 0;
		queue_delayed_work(system_power_efficient_wq, &beacon_work, 0);
		return;
	default:
		return;
	}

	led_set_brightness(leds[selected], leds[selected]->max_brightness);
	if (off)
		led_blink_set(leds[selected], &on, &off);
}

static int reboot_event(struct notifier_block *nb, unsigned long event, void *data)
{
	if (event != SYS_RESTART && event != SYS_HALT && event != SYS_POWER_OFF)
		return NOTIFY_DONE;

	WRITE_ONCE(shutting_down, true);
	WRITE_ONCE(running, false);
	cancel_delayed_work_sync(&status_work);
	if (leds[RED] && leds[GREEN] && leds[BLUE])
		set_led(SHUTDOWN);
	return NOTIFY_DONE;
}
static struct notifier_block reboot_nb = { .notifier_call = reboot_event };

static bool read_network(bool *has_ip)
{
	const struct in_ifaddr *ifa;
	struct in_device *in_dev;
	struct net_device *dev;
	bool listening = false;

	*has_ip = false;
	rcu_read_lock();
	dev = dev_get_by_name_rcu(&init_net, SS7E_WIFI);
	if (!dev || !netif_running(dev) || !netif_carrier_ok(dev))
		goto unlock;

	in_dev = __in_dev_get_rcu(dev);
	if (!in_dev)
		goto unlock;

	in_dev_for_each_ifa_rcu(ifa, in_dev) {
		const struct sock *listener;

		if (ifa->ifa_scope != RT_SCOPE_UNIVERSE)
			continue;

		*has_ip = true;
		listener = inet_lookup_listener(&init_net, NULL, 0, 0, 0,
						ifa->ifa_local, htons(MONITOR_PORT),
						dev->ifindex, 0);
		if (listener) {
			listening = true;
			break;
		}
	}
unlock:
	rcu_read_unlock();
	return listening;
}

static bool battery_low(void)
{
	union power_supply_propval capacity;
	struct power_supply *battery = power_supply_get_by_name("battery");
	bool low;

	if (!battery)
		return false;
	low = !power_supply_get_property(battery, POWER_SUPPLY_PROP_CAPACITY,
					 &capacity) && capacity.intval <= 20;
	power_supply_put(battery);
	return low;
}

static bool leds_ready(void)
{
	int i;

	for (i = 0; i < LED_COUNT; i++) {
		struct led_classdev *led;

		if (leds[i])
			continue;
		led = led_get(consumer, (char *)lookups[i].con_id);
		if (IS_ERR(led)) {
			if (i != TOUCHKEYS)
				return false;
			continue;
		}
		leds[i] = led;
		if (i == TOUCHKEYS) {
			led_trigger_remove(led);
			led_set_brightness(led, LED_OFF);
		}
	}
	return true;
}

static void update(struct work_struct *work)
{
	bool has_ip, listening;

	if (!leds_ready())
		goto retry;

	listening = read_network(&has_ip);
	if (READ_ONCE(shutting_down)) {
		set_led(SHUTDOWN);
		return;
	}
	if (READ_ONCE(ext4_failed) || READ_ONCE(systemd_failed))
		set_led(FAULT);
	else if (battery_low())
		set_led(LOW);
	else
		set_led(listening ? ONLINE : READY);

	if (!has_ip)
		return;
retry:
	/* Socket listen/close has no network-device notifier. */
	if (READ_ONCE(running))
		queue_delayed_work(system_power_efficient_wq, &status_work,
				   msecs_to_jiffies(3000));
}

static int battery_event(struct notifier_block *nb, unsigned long event, void *data)
{
	struct power_supply *psy = data;

	if (event == PSY_EVENT_PROP_CHANGED && !strcmp(psy->desc->name, "battery"))
		refresh();
	return NOTIFY_DONE;
}

static int link_event(struct notifier_block *nb, unsigned long event, void *data)
{
	struct net_device *dev = netdev_notifier_info_to_dev(data);

	if (net_eq(dev_net(dev), &init_net) && !strcmp(dev->name, SS7E_WIFI))
		refresh();
	return NOTIFY_DONE;
}

static int addr_event(struct notifier_block *nb, unsigned long event, void *data)
{
	struct in_ifaddr *ifa = data;
	struct net_device *dev = ifa->ifa_dev->dev;

	if (net_eq(dev_net(dev), &init_net) && !strcmp(dev->name, SS7E_WIFI))
		refresh();
	return NOTIFY_DONE;
}

static struct notifier_block battery_nb = { .notifier_call = battery_event };
static struct notifier_block link_nb = { .notifier_call = link_event };
static struct notifier_block addr_nb = { .notifier_call = addr_event };

static void root_ext4_error(void *data, struct super_block *sb,
		       const char *function, unsigned int line)
{
	if (sb->s_dev == root_dev) {
		WRITE_ONCE(ext4_failed, true);
		refresh();
	}
}

static void find_ext4_error(struct tracepoint *tp, void *data)
{
	if (!strcmp(tp->name, "ext4_error"))
		ext4_error_tp = tp;
}

static int __init status_init(void)
{
	struct super_block *sb;
	struct path root;
	int ret, i;

	if (!of_machine_is_compatible("samsung,hero2lte"))
		return -ENODEV;

	get_fs_root(current->fs, &root);
	sb = root.dentry->d_sb;
	if (sb->s_magic == EXT4_SUPER_MAGIC) {
		root_dev = sb->s_dev;
		ext4_failed = le32_to_cpu(READ_ONCE(EXT4_SB(sb)->s_es->s_error_count)) != 0;
	}
	path_put(&root);
	if (!root_dev)
		return -ENODEV;

	for_each_kernel_tracepoint(find_ext4_error, NULL);
	if (!ext4_error_tp)
		return -ENODEV;

	consumer = root_device_register("ss7e-status-led");
	if (IS_ERR(consumer))
		return PTR_ERR(consumer);
	for (i = 0; i < LED_COUNT; i++)
		led_add_lookup(&lookups[i]);

	ret = tracepoint_probe_register(ext4_error_tp, root_ext4_error, NULL);
	if (ret)
		goto remove_lookup;
	ret = power_supply_reg_notifier(&battery_nb);
	if (ret)
		goto unregister_ext4;
	ret = register_netdevice_notifier(&link_nb);
	if (ret)
		goto unregister_battery;
	ret = register_inetaddr_notifier(&addr_nb);
	if (ret)
		goto unregister_link;
	ret = register_reboot_notifier(&reboot_nb);
	if (ret)
		goto unregister_addr;
	ret = input_register_handler(&power_keys);
	if (ret)
		goto unregister_reboot;
	WRITE_ONCE(running, true);
	refresh();
	return 0;

unregister_reboot:
	unregister_reboot_notifier(&reboot_nb);
unregister_addr:
	unregister_inetaddr_notifier(&addr_nb);
unregister_link:
	unregister_netdevice_notifier(&link_nb);
unregister_battery:
	power_supply_unreg_notifier(&battery_nb);
unregister_ext4:
	tracepoint_probe_unregister(ext4_error_tp, root_ext4_error, NULL);
	tracepoint_synchronize_unregister();
remove_lookup:
	for (i = 0; i < LED_COUNT; i++)
		led_remove_lookup(&lookups[i]);
	root_device_unregister(consumer);
	return ret;
}

static void __exit status_exit(void)
{
	int i;

	WRITE_ONCE(running, false);
	input_unregister_handler(&power_keys);
	cancel_delayed_work_sync(&power_key_work);
	unregister_reboot_notifier(&reboot_nb);
	unregister_inetaddr_notifier(&addr_nb);
	unregister_netdevice_notifier(&link_nb);
	power_supply_unreg_notifier(&battery_nb);
	tracepoint_probe_unregister(ext4_error_tp, root_ext4_error, NULL);
	tracepoint_synchronize_unregister();
	cancel_delayed_work_sync(&status_work);
	cancel_delayed_work_sync(&beacon_work);
	for (i = 0; i < LED_COUNT; i++) {
		if (leds[i]) {
			led_set_brightness(leds[i], LED_OFF);
			led_put(leds[i]);
		}
		led_remove_lookup(&lookups[i]);
	}
	root_device_unregister(consumer);
}

module_init(status_init);
module_exit(status_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Kernel status LED policy for Galaxy S7 edge Ubuntu");
