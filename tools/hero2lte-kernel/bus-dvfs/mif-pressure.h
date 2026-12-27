// SPDX-License-Identifier: GPL-2.0-only
/* CPU L2 refills estimate read pressure, not DRAM controller throughput.
 * Sample only busy clusters whose ECT floor still leaves room to boost.
 * No perf calls under the CPU transition or bus locks.
 */
#include <linux/perf_event.h>

#define PRESSURE_LEVEL 3 /* 1352 MHz, below the Vth crossing */
/* Ignore isolated scheduler spikes. Shorten only the first interval
 * after opening counters, not the steady-state sampling period.
 */
#define PRESSURE_START_MS 24
#define PRESSURE_FIRST_MS 32
#define PRESSURE_MS 60
#define PRESSURE_ON 2048 /* decimal MB/s */
#define PRESSURE_OFF 1280

enum pressure_mode { PRESSURE_OFFLINE, PRESSURE_AUTO, PRESSURE_FORCE };
static unsigned int pressure_mode = PRESSURE_AUTO;
static bool pressure_ready, pressure_boost;
static u32 pressure_rate, pressure_samples, pressure_errors, pressure_raises;
static unsigned long pressure_until;
static void mif_auto_update(void);
static void pressure_sample(struct work_struct *work);
static DECLARE_DELAYED_WORK(pressure_work, pressure_sample);

/* Exclusively owned by pressure_work, or teardown after cancellation. */
static struct {
	struct perf_event *event;
	u64 count, running;
} refill[8];

static void pressure_close(unsigned int cpu)
{
	if (refill[cpu].event)
		perf_event_release_kernel(refill[cpu].event);
	refill[cpu].event = NULL;
}

static unsigned int pressure_clusters(void)
{
	unsigned int mask = 0;

	lockdep_assert_held(&bus_lock);
	if (!pressure_ready || auto_boot_hold || auto_error || pressure_mode != PRESSURE_AUTO)
		return 0;
	guard(spinlock)(&vote_lock);
	if (votes.level > PRESSURE_LEVEL) {
		if (votes.rate[0] >= 1378000)
			mask |= BIT(0);
		if (votes.rate[1] >= 1456000)
			mask |= BIT(1);
	}
	return mask;
}

static void pressure_kick(void)
{
	if (pressure_clusters())
		queue_delayed_work(system_unbound_wq, &pressure_work,
				   msecs_to_jiffies(PRESSURE_START_MS));
}

static void pressure_sample(struct work_struct *work)
{
	struct perf_event_attr attr = {
		.type = PERF_TYPE_RAW,
		.size = sizeof(attr),
		.config = 0x17, /* Armv8 L2D_CACHE_REFILL on A53 and M1 */
	};
	unsigned int mask, sampled, cpu, failures = 0;
	u32 mbps[2] = {};
	bool prev, opened = false;

	scoped_guard(mutex, &bus_lock)
		mask = pressure_clusters();
	sampled = mask;
	for (cpu = 0; cpu < ARRAY_SIZE(refill); cpu++) {
		typeof(refill[0]) *r = &refill[cpu];
		u64 count, enabled, running, ns;

		if (!(mask & BIT(cpu / 4)) || !cpu_online(cpu)) {
			pressure_close(cpu);
			continue;
		}
		if (!r->event) {
			r->event = perf_event_create_kernel_counter(&attr, cpu, NULL, NULL, NULL);
			if (IS_ERR(r->event)) {
				r->event = NULL;
				failures++;
				continue;
			}
			opened = true;
			r->count = perf_event_read_value(r->event, &enabled, &r->running);
			continue;
		}
		count = perf_event_read_value(r->event, &enabled, &running);
		ns = running - r->running;
		if (ns >= 20 * NSEC_PER_MSEC && ns <= 500 * NSEC_PER_MSEC &&
		    count >= r->count)
			mbps[cpu / 4] += div64_u64((count - r->count) * 64000, ns);
		r->count = count;
		r->running = running;
	}

	guard(mutex)(&bus_lock);
	pressure_errors += failures;
	prev = pressure_boost;
	mask &= pressure_clusters();
	pressure_rate = (mask & 1 ? mbps[0] : 0) + (mask & 2 ? mbps[1] : 0);
	if (mask)
		pressure_samples++;
	if (pressure_rate >= (prev ? PRESSURE_OFF : PRESSURE_ON)) {
		pressure_until = jiffies + msecs_to_jiffies(180);
		pressure_boost = true;
		if (!prev)
			pressure_raises++;
	} else if (!mask || time_after_eq(jiffies, pressure_until)) {
		pressure_boost = false;
	}
	if (prev != pressure_boost)
		mif_auto_update();
	/* Always run one last cleanup after a concurrent downshift. */
	if (pressure_ready && (sampled || pressure_clusters()))
		queue_delayed_work(system_unbound_wq, &pressure_work,
				   msecs_to_jiffies(opened ? PRESSURE_FIRST_MS : PRESSURE_MS));
}

static void pressure_stop(void)
{
	unsigned int cpu;

	scoped_guard(mutex, &bus_lock) {
		pressure_ready = false;
		pressure_boost = false;
		pressure_rate = 0;
	}
	cancel_delayed_work_sync(&pressure_work);
	for (cpu = 0; cpu < ARRAY_SIZE(refill); cpu++)
		pressure_close(cpu);
}

static int pressure_set(const char *value, const struct kernel_param *kp)
{
	unsigned int mode;

	if (kstrtouint(value, 10, &mode) || mode > PRESSURE_FORCE)
		return -EINVAL;
	guard(mutex)(&bus_lock);
	pressure_mode = mode;
	pressure_boost = false;
	pressure_rate = 0;
	if (pressure_ready) {
		mif_auto_update();
		pressure_kick();
	}
	return 0;
}

static int pressure_get(char *buf, const struct kernel_param *kp)
{
	guard(mutex)(&bus_lock);
	return sysfs_emit(buf, "mode=%u ready=%u boost=%u refill_MBps=%u samples=%u raises=%u errors=%u\n",
			  pressure_mode, pressure_ready, pressure_boost, pressure_rate,
			  pressure_samples, pressure_raises, pressure_errors);
}

static const struct kernel_param_ops pressure_ops = {
	.set = pressure_set,
	.get = pressure_get,
};
module_param_cb(mif_pressure, &pressure_ops, NULL, 0600);
MODULE_PARM_DESC(mif_pressure, "0 ECT only, 1 automatic L2 refill vote, 2 diagnostic 1352 MHz minimum");
