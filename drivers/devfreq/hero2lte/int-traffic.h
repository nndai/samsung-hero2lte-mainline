/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Adapt Samsung 57af758d sec_argos.c's throughput-to-INT QoS request
 * to the native OPPs. Account completed traffic without
 * polling devices. Keep the MIF and boot QoS requests independent.
 */
#if IS_BUILTIN(CONFIG_EXYNOS8890_HERO2LTE_INT) && IS_ENABLED(CONFIG_TRACEPOINTS)
#include <linux/blk-mq.h>
#include <linux/netdevice.h>
#include <trace/events/block.h>
#include <trace/events/net.h>

#define TRAFFIC_WINDOW_MS 100
#define TRAFFIC_HOLD_MS 300

enum traffic_source { UFS_TRAFFIC, WIFI_TRAFFIC, TRAFFIC_COUNT };

static struct traffic_window {
	unsigned long start;
	u32 bytes, threshold;
} traffic_windows[TRAFFIC_COUNT];
static struct device_node *traffic_ufs;
static struct dev_pm_qos_request traffic_qos;
static DEFINE_SPINLOCK(traffic_lock);
static unsigned long traffic_until;
static bool traffic_registered;
static bool traffic_voted;

static void traffic_update(struct work_struct *work);
static DECLARE_DELAYED_WORK(traffic_work, traffic_update);

static void traffic_update(struct work_struct *work)
{
	unsigned long flags, now;
	bool busy;
	int ret;

	spin_lock_irqsave(&traffic_lock, flags);
	now = jiffies;
	busy = traffic_until && time_before(now, traffic_until);
	if (busy)
		mod_delayed_work(system_freezable_wq, &traffic_work, traffic_until - now);
	else
		traffic_until = 0;
	spin_unlock_irqrestore(&traffic_lock, flags);
	if (traffic_voted == busy)
		return;
	ret = dev_pm_qos_update_request(&traffic_qos, busy ? profile.initial_freq / HZ_PER_KHZ : 0);
	if (ret < 0)
		dev_warn_ratelimited(bus_dev, "INT traffic QoS failed: %d\n", ret);
	else
		traffic_voted = busy;
}

static void traffic_account(enum traffic_source source, unsigned int bytes)
{
	struct traffic_window *window = &traffic_windows[source];
	unsigned long flags, now = jiffies;

	spin_lock_irqsave(&traffic_lock, flags);
	if (!window->start ||
	    time_after_eq(now, window->start + msecs_to_jiffies(TRAFFIC_WINDOW_MS))) {
		window->start = now;
		window->bytes = 0;
	}
	if (window->bytes >= window->threshold)
		goto out;
	window->bytes += min(bytes, window->threshold - window->bytes);
	if (window->bytes >= window->threshold) {
		bool wake = !traffic_until || time_after_eq(now, traffic_until);

		traffic_until = now + msecs_to_jiffies(TRAFFIC_HOLD_MS);
		if (wake)
			mod_delayed_work(system_freezable_wq, &traffic_work, 0);
	}
out:
	spin_unlock_irqrestore(&traffic_lock, flags);
}

static void traffic_block(void *data, struct request *rq, blk_status_t error,
			  unsigned int bytes)
{
	struct device *dev;

	if (error || !bytes || !rq->q->disk)
		return;
	for (dev = disk_to_dev(rq->q->disk); dev; dev = dev->parent) {
		if (dev->of_node == traffic_ufs) {
			traffic_account(UFS_TRAFFIC, bytes);
			return;
		}
	}
}

static void traffic_rx(void *data, struct sk_buff *skb)
{
	if (skb->dev->ieee80211_ptr)
		traffic_account(WIFI_TRAFFIC, skb->len);
}

static void traffic_tx(void *data, struct sk_buff *skb, int rc,
		       struct net_device *dev, unsigned int length)
{
	if (rc == NETDEV_TX_OK && dev->ieee80211_ptr)
		traffic_account(WIFI_TRAFFIC, length);
}

static int hero_int_traffic_start(void)
{
	u32 mbps[TRAFFIC_COUNT];
	int ret, i;

	if (!of_property_present(of_root, "samsung,hero2lte-int-traffic-mbps"))
		return 0;
	ret = of_property_read_u32_array(of_root, "samsung,hero2lte-int-traffic-mbps",
					 mbps, ARRAY_SIZE(mbps));
	if (ret)
		return ret;
	for (i = 0; i < TRAFFIC_COUNT; i++) {
		if (!mbps[i] || mbps[i] > 10000)
			return -ERANGE;
		traffic_windows[i].threshold = mbps[i] * (125 * TRAFFIC_WINDOW_MS);
	}
	traffic_ufs = of_find_compatible_node(NULL, NULL, "samsung,exynos8890-ufs");
	if (!traffic_ufs)
		return -ENODEV;
	ret = dev_pm_qos_add_request(bus_dev, &traffic_qos, DEV_PM_QOS_MIN_FREQUENCY, 0);
	if (ret < 0)
		goto put_node;
	ret = register_trace_block_rq_complete(traffic_block, NULL);
	if (ret)
		goto remove_request;
	ret = register_trace_net_dev_xmit(traffic_tx, NULL);
	if (ret)
		goto unregister_block;
	ret = register_trace_netif_receive_skb(traffic_rx, NULL);
	if (ret)
		goto unregister_tx;
	traffic_registered = true;
	return 0;

unregister_tx:
	unregister_trace_net_dev_xmit(traffic_tx, NULL);
unregister_block:
	unregister_trace_block_rq_complete(traffic_block, NULL);
	tracepoint_synchronize_unregister();
	cancel_delayed_work_sync(&traffic_work);
remove_request:
	dev_pm_qos_remove_request(&traffic_qos);
put_node:
	of_node_put(traffic_ufs);
	return ret;
}

static void hero_int_traffic_stop(void)
{
	if (!traffic_registered)
		return;
	traffic_registered = false;
	unregister_trace_netif_receive_skb(traffic_rx, NULL);
	unregister_trace_net_dev_xmit(traffic_tx, NULL);
	unregister_trace_block_rq_complete(traffic_block, NULL);
	tracepoint_synchronize_unregister();
	cancel_delayed_work_sync(&traffic_work);
	dev_pm_qos_remove_request(&traffic_qos);
	of_node_put(traffic_ufs);
}
#else
static int hero_int_traffic_start(void)
{
	return 0;
}

static void hero_int_traffic_stop(void)
{
}
#endif
