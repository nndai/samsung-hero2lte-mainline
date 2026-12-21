/* SPDX-License-Identifier: GPL-2.0-only */
/* Report the 59 Samsung ECT fields as two compact sets of 29. */
static int int_levels_get(char *buf, const struct kernel_param *kp)
{
	int i, j, at = 0;

	for (i = 0; i < ARRAY_SIZE(int_levels); i++) {
		at += sysfs_emit_at(buf, at, "%u %u %u %u",
				    int_levels[i], int_enabled[i],
				    asv.interconnect[i], int_mfc[i]);
		for (j = 0; j < NCLK; j++)
			at += sysfs_emit_at(buf, at, " %x%x", int_mux[i][j], int_div[i][j]);
		at += sysfs_emit_at(buf, at, "\n");
	}
	return at;
}

static const struct kernel_param_ops int_levels_ops = { .get = int_levels_get };
module_param_cb(int_all_levels, &int_levels_ops, NULL, 0400);
