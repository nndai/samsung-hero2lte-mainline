/* SPDX-License-Identifier: GPL-2.0 */
/* Samsung 57af758d exynos_pcie_config_l1ss, with Linux ASPM ordering.
 * The caller must serialize against host teardown and hold both ports in D0.
 * Keep L1 off until both ends agree. Never write capability or status bits.
 */
enum field { TIMER, LATENCY, RC2, EP2, RC1, EP1, NFIELDS };
enum profile { BASE, TIMING, SHALLOW, DEEP, BUSY };

static const unsigned int baseline[NFIELDS] = {
	[TIMER] = 0xd2, [LATENCY] = 0, [RC2] = 0x28,
	[EP2] = 0x28, [RC1] = 0xa00, [EP1] = 0,
};

static int program(enum profile p)
{
	unsigned int rc = baseline[RC1], ep = baseline[EP1], bits = 0;
	bool vendor = p != BASE;

	if (p == SHALLOW)
		bits = 0xa; /* PCI-PM and ASPM L1.1 */
	else if (p == DEEP)
		bits = 0xf; /* also L1.2 */
	if (vendor) {
		rc |= 0x2000;
		/* aspm_calc_l12_info: only the root implements CM restore. */
	}

	/* Disable downstream first. Do not rewrite timing over live enables. */
	if (link_l1(false) || clear_enable(EP1) || clear_enable(RC1))
		return -EIO;
	if (put_field(TIMER, vendor ? 0xea : baseline[TIMER]) ||
	    put_field(LATENCY, vendor ? 0x10031003 : baseline[LATENCY]) ||
	    put_field(RC2, vendor ? 0x69 : baseline[RC2]) ||
	    put_field(EP2, vendor ? 0x69 : baseline[EP2]) ||
	    put_field(RC1, rc) || put_field(EP1, ep))
		return -EIO;

	/* Check both enable fields while ordinary L1 is still inhibited. */
	if (bits && (put_field(RC1, rc | bits) || put_field(EP1, ep | bits)))
		return -EIO;
	if (p != BUSY && link_l1(true))
		return -EIO;
	return check_field(RC1, rc | bits) || check_field(EP1, ep | bits) ? -EIO : 0;
}
