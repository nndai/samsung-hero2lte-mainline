# Hero2lte PCIe and voltage checks

Keep USB SSH available during Wi-Fi disconnection tests. Inspect the
`async` line in debugfs `ieee80211/phy*/msgbuf_stats`. For the 4415 on
hero2lte, a disconnect can leave frames with firmware until it receives
FLOW_RING_DELETE. Match deletes and acknowledgments after reconnection
and check txids after traffic stops. A late TX completion releases its
original DMA mapping without decrementing a reused ring's counter.
The reference sequence is dhd_bus_flow_ring_delete_request() in the
4.4 bcmdhd4361 tree. The firmware and driver here differ from DHD.

## Voltage audit

On a cool, charged handset run ubuntu/ubuntu-tests/voltage-audit.py as
root, feeding drivers/cpufreq/hero2lte.c on stdin. It exercises one
policy at a time within the current limits. Keep the session connected.
Check that both sets of limits return to their initial values. Columns
are policy, frequency (kHz), CPU readback and target (uV), MIF rate
(MHz), BUCK1 readback and target (uV), and CPU fault flag. The PMIC
registers indicate programmed setpoints only.

The 4.4 Exynos8890 device tree describes APM and closed-loop DVFS.
The hero2lte defconfig does not enable EXYNOS_MBOX, EXYNOS_CL_DVFS_CPU
or EXYNOS_CL_DVFS_MIF. Check the guarded paths in exynos-mp-cpufreq.c,
exynos8890_bus_mif.c and sec-core.c before considering firmware control.
Keep the existing PMIC transition checks and Vth diagnostics enabled.

## Results on the test handset

Build 19 still logged two TX timeouts during disconnection under load.
With asynchronous deletion, build 20 reconnected three times. Firmware
acknowledged all six delete requests and the TX ID count returned to zero.
All 28 CPU setpoints matched and nine MIF levels were observed. Some Vth
transitions remained unconfirmed. No voltage reduction was applied.

Experimental builds 19–22 also explored system suspend. UFS rejected
START STOP UNIT, a later build faulted saving pinctrl state and the
last full sleep attempt did not restore USB on schedule. These experimental
suspend changes are excluded from the always-on server configuration.
