/* SPDX-License-Identifier: GPL-2.0 */
/* Single BCM4359 link. Caller serializes config access and lifetime. */
static int link_matches(bool on)
{
	u16 a, b;
	u16 mask = PCI_EXP_LNKCTL_ASPMC;
	u16 want = on ? PCI_EXP_LNKCTL_ASPM_L1 : 0;

	if (pcie_capability_read_word(rc, PCI_EXP_LNKCTL, &a) ||
	    pcie_capability_read_word(ep, PCI_EXP_LNKCTL, &b) ||
	    (a & mask) != want || (b & mask) != want ||
	    !(b & PCI_EXP_LNKCTL_CLKREQ_EN))
		return -EIO;
	return 0;
}

static int link_l1(bool on)
{
	int ret;

	/* Let the PCI core update its cached policy and sequence both ports. */
	ret = pci_enable_link_state(ep, PCIE_LINK_STATE_CLKPM |
				    (on ? PCIE_LINK_STATE_L1 : 0));
	return ret ?: link_matches(on);
}

static const struct {
	bool endpoint;
	u16 offset;
} fields[] = {
	{ false, 0xb44 }, { true, 0x1b4 }, { false, 0x15c },
	{ true, 0x24c }, { false, 0x158 }, { true, 0x248 },
};

static int get_field(int i, u32 *v)
{
	struct pci_dev *dev = fields[i].endpoint ? ep : rc;

	return pci_read_config_dword(dev, fields[i].offset, v) || *v == U32_MAX ? -EIO : 0;
}

static int check_field(int i, u32 expected)
{
	u32 v = U32_MAX;

	if (get_field(i, &v) || v != expected) {
		pr_err("hero_l1ss: %s %#x read %#x expected %#x\n",
		       fields[i].endpoint ? "EP" : "RC", fields[i].offset, v, expected);
		return -EIO;
	}
	return 0;
}

static int put_field(int i, u32 value)
{
	struct pci_dev *dev = fields[i].endpoint ? ep : rc;

	if (pci_write_config_dword(dev, fields[i].offset, value))
		return -EIO;
	return check_field(i, value);
}

static int clear_enable(int i)
{
	u32 v;

	if (get_field(i, &v))
		return -EIO;
	return put_field(i, v & ~PCI_L1SS_CTL1_L1SS_MASK);
}

#include "hero2lte-l1ss-sequence.h"

/* The RC exposes the L1SS block, but not its support bits. Only accept
 * the exact pair observed on this board with the native L1 + CLKREQ policy.
 */
static bool port_ok(struct pci_dev *dev, int off, u32 cap)
{
	u32 val;
	u16 ctl;

	return dev->current_state == PCI_D0 && dev->ltr_path &&
	       pci_find_ext_capability(dev, PCI_EXT_CAP_ID_L1SS) == off &&
	       !pci_read_config_dword(dev, off + PCI_L1SS_CAP, &val) && val == cap &&
	       !pcie_capability_read_word(dev, PCI_EXP_DEVCTL2, &ctl) &&
	       ctl != U16_MAX && (ctl & PCI_EXP_DEVCTL2_LTR_EN);
}

static int preflight(void)
{
	int i;

	BUILD_BUG_ON(ARRAY_SIZE(fields) != NFIELDS);
	if (!port_ok(rc, 0x150, 0x280a00) || !port_ok(ep, 0x240, 0x9001f) ||
	    pci_find_ext_capability(ep, PCI_EXT_CAP_ID_LTR) != 0x1b0 ||
	    link_matches(true))
		return -EINVAL;
	for (i = 0; i < NFIELDS; i++)
		if (check_field(i, baseline[i]))
			return -EIO;
	return 0;
}
