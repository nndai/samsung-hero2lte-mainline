/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Samsung 57af758d drivers/cpufreq/exynos-mp-cpufreq.c.
 * Track the two exynos_mif_qos requests even when automatic MIF is off.
 * The vendor table was descending. In cpufreq notifiers compare kHz.
 */
static DEFINE_SPINLOCK(vote_lock);
static void mif_auto_event(void);
static struct {
	u32 rate[2], floor[2], increases[2], decreases[2], invalid, changes;
	u64 started, last, dwell[MIF_OPPS];
	int level;
	bool seen[2], active;
} votes;

static int mif_vote_level(void)
{
	u32 floor = max3(votes.floor[0], votes.floor[1], 421000U);
	int lv = dfs_get_lv(floor);

	if (lv < 0 || lv >= MIF_OPPS || mif_levels[lv] != floor) {
		votes.invalid++;
		return 0;
	}
	return lv;
}

static void mif_vote_set(unsigned int cluster, u32 rate, bool initial, bool up)
{
	u32 floor;
	bool invalid;
	int lv;
	u64 now;

	/* exynos_mp_cpufreq_parse_minlock leaves the lowest OPP at zero. */
	invalid = !rate || exynos_mp_cpufreq_parse_minlock(cluster ? big : little, rate, &floor) ||
		  (!floor && rate != (cluster ? 728000 : 442000));
	guard(spinlock)(&vote_lock);
	/* Registration can race the initial snapshot of the other cluster. */
	if (initial && votes.seen[cluster])
		return;
	if (invalid) {
		/* The ramdisk loads hero_bus before starting cpufreq. */
		if (rate || !initial)
			votes.invalid++;
		floor = mif_levels[0];
	}
	votes.seen[cluster] = !!rate;
	votes.rate[cluster] = rate;
	votes.floor[cluster] = floor;
	if (!votes.active)
		return;
	if (!initial) {
		if (up)
			votes.increases[cluster]++;
		else
			votes.decreases[cluster]++;
	}
	lv = mif_vote_level();
	if (lv == votes.level)
		return;
	now = ktime_get_ns();
	votes.dwell[votes.level] += now - votes.last;
	votes.last = now;
	votes.level = lv;
	votes.changes++;
}

static int mif_cpu_event(struct notifier_block *nb, unsigned long event, void *ptr)
{
	const struct cpufreq_freqs *freqs = ptr;
	unsigned int cluster = freqs->policy->cpu / 4;

	if (cluster >= ARRAY_SIZE(votes.floor))
		return NOTIFY_DONE;
	/* Raise the request before an increase. Drop it after a decrease.
	 * The cpufreq core sends a reverse transition on failure.
	 */
	if (event == CPUFREQ_PRECHANGE && freqs->new > freqs->old) {
		mif_vote_set(cluster, freqs->new, false, true);
		mif_auto_event();
	} else if (event == CPUFREQ_POSTCHANGE && freqs->new < freqs->old) {
		mif_vote_set(cluster, freqs->new, false, false);
		mif_auto_event();
	}
	return NOTIFY_OK;
}

static struct notifier_block mif_votes_nb = {
	.notifier_call = mif_cpu_event,
};

static int mif_vote_start(void)
{
	int ret;

	ret = cpufreq_register_notifier(&mif_votes_nb, CPUFREQ_TRANSITION_NOTIFIER);
	if (ret)
		return ret;
	mif_vote_set(0, cpufreq_quick_get(0), true, false);
	mif_vote_set(1, cpufreq_quick_get(4), true, false);
	guard(spinlock)(&vote_lock);
	votes.started = votes.last = ktime_get_ns();
	votes.level = mif_vote_level();
	votes.active = true;
	return 0;
}

static int votes_get(char *buf, const struct kernel_param *kp)
{
	typeof(votes) copy;
	int i, at;
	u64 now;

	scoped_guard(spinlock, &vote_lock) {
		if (!votes.active)
			return -EAGAIN;
		copy = votes;
		now = ktime_get_ns();
	}
	copy.dwell[copy.level] += now - copy.last;
	at = sysfs_emit(buf,
			"ns=%llu changes=%u invalid=%u little_up=%u little_down=%u big_up=%u big_down=%u\n",
			now - copy.started, copy.changes, copy.invalid, copy.increases[0],
			copy.decreases[0], copy.increases[1], copy.decreases[1]);
	for (i = 0; i < MIF_OPPS; i++)
		at += sysfs_emit_at(buf, at, "%u %llu\n", mif_levels[i], copy.dwell[i]);
	return at;
}

static const struct kernel_param_ops votes_ops = { .get = votes_get };
module_param_cb(mif_votes, &votes_ops, NULL, 0400);
