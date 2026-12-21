#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
set -eu

cd "$(dirname "$0")"
export MIF_PROBE_DIR="$PWD"
dev=/sys/class/devfreq/hero-int
params=/sys/module/hero_bus/parameters
test -e /sys/firmware/devicetree/base/samsung,hero2lte-mif-pmic-test
test "$(id -u)" = 0
test "$(cat /etc/ss7e-lvm-root)" = ss7e-ufs-ubuntu-v1
sha256sum -c SHA256SUMS
test ! -d "$params"
test ! -d /sys/module/s2mps16_meter

previous_int=$(cat "$dev/min_freq")
cleanup() {
	if [ "$(cat /sys/class/power_supply/battery/batt_slate_mode)" = 1 ]; then
		echo 0 > /sys/class/power_supply/battery/batt_slate_mode
	fi
	rmmod s2mps16_meter || :
	if grep -q '^khz=1794000 .* error=0$' "$params/mif_trial"; then
		rmmod hero_bus
		echo "$previous_int" > "$dev/min_freq"
	fi
}
insmod ./hero_bus.ko inspect_only=1 mif_pll_trial=1 mif_ubuntu_trial=1
trap cleanup EXIT
if [ -w "$params/mif_verbose" ]; then
	echo 1 > "$params/mif_verbose"
fi
insmod ./s2mps16_meter.ko initialize_empty_mux=1
echo 528000000 > "$dev/min_freq"
test "$(cat "$dev/cur_freq")" = 528000000
sh ./mif-cycle.sh 8 auto-pll
