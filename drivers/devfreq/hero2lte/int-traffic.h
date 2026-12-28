/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Adapt Samsung 57af758d sec_argos.c's throughput-to-INT QoS request
 * to the native OPPs. Account completed traffic without
 * polling devices. Keep the MIF and boot QoS requests independent.
 */
#if IS_BUILTIN(CONFIG_EXYNOS8890_HERO2LTE_INT) && IS_ENABLED(CONFIG_TRACEPOINTS)
#include <linux/blk-mq.h>
#include <linux/cpufreq.h>
#include <linux/netdevice.h>
#include <trace/events/block.h>
#include <trace/events/net.h>

#define TRAFFIC_WINDOW_MS 100
#define TRAFFIC_HOLD_MS 300

enum traffic_source { UFS_TRAFFIC, WIFI_TRAFFIC, TRAFFIC_COUNT };

/* Only use OPPs independent of BUS3. Higher tiers expire separately
 * so a stream of small packets cannot keep a previous peak pinned.
 */
enum traffic_tier { TRAFFIC_LOW, TRAFFIC_MID, TRAFFIC_HIGH, TRAFFIC_TIERS };
static const u32 traffic_khz[] = { 336000, 400000, 690000 };
static struct traffic_window {
	unsigned long start;
	u32 bytes, threshold[TRAFFIC_TIERS];
	unsigned int next;
} traffic_windows[TRAFFIC_COUNT];
static struct device_node *traffic_ufs;
static struct dev_pm_qos_request traffic_qos;
static DEFINE_SPINLOCK(traffic_lock);
static unsigned long traffic_until[TRAFFIC_TIERS];
static bool traffic_registered;
static u32 traffic_voted;
module_param_named(traffic_khz, traffic_voted, uint, 0444);
MODULE_PARM_DESC(traffic_khz, "Active INT traffic vote before ECT and boot floors");

/*
 * Adapt the Samsung 3.18 throughput monitor to short journal bursts.
 * Eight small writes in 100 ms can saturate a synchronous writer without
 * ever crossing the INT byte threshold. Also cover high IOPS bursts
 * on the same IRQ cluster, without boosting isolated or bulk reads.
 */
static struct freq_qos_request io_qos;
static struct cpufreq_policy *io_policy;
static unsigned long io_until, sync_until, journal_until;
static unsigned int sync_count;
static bool sync_boost = true;
module_param(sync_boost, bool, 0644);
MODULE_PARM_DESC(sync_boost, "Briefly raise the A53 floor for repeated UFS flushes");
static unsigned int small_writes, small_reads;

static void release_io_floor(void)
{
	if (io_policy) {
		freq_qos_remove_request(&io_qos);
		cpufreq_cpu_put(io_policy);
		io_policy = NULL;
	}
}

static void update_io_floor(s32 khz)
{
	struct cpufreq_policy *policy;

	if (!khz) {
		release_io_floor();
		return;
	}
	if (io_policy) {
		freq_qos_update_request(&io_qos, khz);
		return;
	}

	policy = cpufreq_cpu_get(0);
	if (!policy)
		return;
	if (freq_qos_add_request(&policy->constraints, &io_qos,
				 FREQ_QOS_MIN, khz) < 0)
		cpufreq_cpu_put(policy);
	else
		io_policy = policy;
}

static void traffic_update(struct work_struct *work);
static DECLARE_DELAYED_WORK(traffic_work, traffic_update);

static void traffic_update(struct work_struct *work)
{
	unsigned long flags, now, delay = 0;
	s32 cpu_khz = 0;
	u32 khz = 0;
	int ret, i;

	spin_lock_irqsave(&traffic_lock, flags);
	now = jiffies;
	for (i = TRAFFIC_HIGH; i >= 0; i--) {
		if (traffic_until[i] && time_before(now, traffic_until[i])) {
			khz = full_int ? traffic_khz[i] : profile.initial_freq / HZ_PER_KHZ;
			delay = traffic_until[i] - now;
			break;
		}
		traffic_until[i] = 0;
	}
	if (io_until && time_before(now, io_until)) {
		cpu_khz = 962000;
		delay = min_not_zero(delay, io_until - now);
	} else {
		io_until = 0;
	}
	if (sync_until && time_before(now, sync_until)) {
		cpu_khz = 1378000;
		delay = min_not_zero(delay, sync_until - now);
	} else {
		sync_until = 0;
	}
	if (journal_until && time_before(now, journal_until)) {
		cpu_khz = 1586000;
		delay = min_not_zero(delay, journal_until - now);
	} else {
		journal_until = 0;
	}
	if (delay)
		mod_delayed_work(system_freezable_wq, &traffic_work, delay);
	spin_unlock_irqrestore(&traffic_lock, flags);
	update_io_floor(cpu_khz);
	if (traffic_voted == khz)
		return;
	ret = dev_pm_qos_update_request(&traffic_qos, khz);
	if (ret < 0)
		dev_warn_ratelimited(bus_dev, "INT traffic QoS failed: %d\n", ret);
	else
		WRITE_ONCE(traffic_voted, khz);
}

static void traffic_account(enum traffic_source source, unsigned int bytes, bool write)
{
	struct traffic_window *window = &traffic_windows[source];
	unsigned long flags, now;
	bool wake = false;

	spin_lock_irqsave(&traffic_lock, flags);
	now = jiffies;
	if (!window->start ||
	    time_after_eq(now, window->start + msecs_to_jiffies(TRAFFIC_WINDOW_MS))) {
		window->start = now;
		window->bytes = 0;
		window->next = 0;
		if (source == UFS_TRAFFIC) {
			small_writes = 0;
			small_reads = 0;
			sync_count = 0;
		}
	}
	/*
	 * Only successful UFS cache flushes reach here with zero bytes.
	 * Count them separately from the data I/O. Renew once per window,
	 * and leave the durability and ordering of each flush unchanged.
	 */
	if (source == UFS_TRAFFIC && !bytes) {
		if (!full_int || !READ_ONCE(sync_boost))
			goto out;
		/*
		 * Let sparse syncs finish at the normal OPP. A sustained
		 * stream of at least 16 flushes per window benefits from
		 * a short extra A53 vote. Never change flush ordering.
		 */
		switch (++sync_count) {
		case 4:
			wake = !sync_until || time_after_eq(now, sync_until);
			sync_until = now + msecs_to_jiffies(125);
			break;
		case 16:
			wake = !journal_until || time_after_eq(now, journal_until);
			journal_until = now + msecs_to_jiffies(125);
			break;
		}
		goto out;
	}
	if (source == UFS_TRAFFIC && full_int && bytes <= SZ_16K &&
	    (write ? ++small_writes == 8 : ++small_reads == 384)) {
		if (!io_until || time_after_eq(now, io_until))
			wake = true;
		io_until = now + msecs_to_jiffies(200);
	}
	if (window->next == TRAFFIC_TIERS)
		goto out;
	window->bytes += min(bytes, window->threshold[TRAFFIC_HIGH] - window->bytes);
	while (window->next < TRAFFIC_TIERS &&
	       window->bytes >= window->threshold[window->next]) {
		unsigned long *until = &traffic_until[window->next++];

		if (!*until || time_after_eq(now, *until))
			wake = true;
		*until = now + msecs_to_jiffies(TRAFFIC_HOLD_MS);
	}
out:
	if (wake)
		mod_delayed_work(system_freezable_wq, &traffic_work, 0);
	spin_unlock_irqrestore(&traffic_lock, flags);
}

static void traffic_block(void *data, struct request *rq, blk_status_t error,
			  unsigned int bytes)
{
	struct device *dev;

	if (error || !rq->q->disk || (!bytes && req_op(rq) != REQ_OP_FLUSH))
		return;
	for (dev = disk_to_dev(rq->q->disk); dev; dev = dev->parent) {
		if (dev->of_node == traffic_ufs) {
			traffic_account(UFS_TRAFFIC, bytes, req_op(rq) == REQ_OP_WRITE);
			return;
		}
	}
}

static void traffic_rx(void *data, struct sk_buff *skb)
{
	if (skb->dev->ieee80211_ptr)
		traffic_account(WIFI_TRAFFIC, skb->len, false);
}

static void traffic_tx(void *data, struct sk_buff *skb, int rc,
		       struct net_device *dev, unsigned int length)
{
	if (rc == NETDEV_TX_OK && dev->ieee80211_ptr)
		traffic_account(WIFI_TRAFFIC, length, false);
}

static int hero_int_traffic_start(void)
{
	u32 mbps[TRAFFIC_COUNT], tiers[TRAFFIC_COUNT * 2];
	bool staged = full_int && of_property_present(of_root, "samsung,hero2lte-int-tiers-mbps");
	int ret, i;

	if (!of_property_present(of_root, "samsung,hero2lte-int-traffic-mbps"))
		return 0;
	ret = of_property_read_u32_array(of_root, "samsung,hero2lte-int-traffic-mbps",
					 mbps, ARRAY_SIZE(mbps));
	if (ret)
		return ret;
	if (staged) {
		ret = of_property_read_u32_array(of_root, "samsung,hero2lte-int-tiers-mbps",
						 tiers, ARRAY_SIZE(tiers));
		if (ret)
			return ret;
	}
	for (i = 0; i < TRAFFIC_COUNT; i++) {
		u32 *limit = traffic_windows[i].threshold;
		u32 mid = staged ? tiers[i * 2] : mbps[i];
		u32 high = staged ? tiers[i * 2 + 1] : mbps[i];

		if (!mbps[i] || mbps[i] > mid || mid > high || high > 10000)
			return -ERANGE;
		limit[TRAFFIC_LOW] = mbps[i] * (125 * TRAFFIC_WINDOW_MS);
		limit[TRAFFIC_MID] = mid * (125 * TRAFFIC_WINDOW_MS);
		limit[TRAFFIC_HIGH] = high * (125 * TRAFFIC_WINDOW_MS);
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
	release_io_floor();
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
	release_io_floor();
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
