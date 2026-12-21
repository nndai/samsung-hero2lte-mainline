#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
set -eu

cd /usr/local/lib/ss7e/mif-dvfs
params=/sys/module/hero_bus/parameters
int=/sys/class/devfreq/hero-int
state=/run/ss7e-mif-int-min
low_int=/sys/firmware/devicetree/base/samsung,hero2lte-int-400-ubuntu

case "${1:-}" in
	start)
		test "$(cat /etc/ss7e-lvm-root)" = ss7e-ufs-ubuntu-v1
		test ! -d "$params"
		sha256sum -c SHA256SUMS
		cat "$int/min_freq" > "$state"
		cleanup() {
			if [ -w "$params/mif_auto" ]; then
				echo 528000000 > "$int/min_freq"
				echo 0 > "$params/mif_auto"
			fi
			rmmod hero_bus 2>/dev/null || :
			cat "$state" > "$int/min_freq"
			rm -f "$state"
		}
		trap cleanup EXIT
		# Arm MIF at its qualified boot floor.
		echo 528000000 > "$int/min_freq"
		test "$(cat "$int/cur_freq")" = 528000000
		insmod ./hero_bus.ko inspect_only=1 mif_pll_trial=1 mif_ubuntu_trial=1 mif_ubuntu_enable=1
		echo pll > "$params/mif_auto"
		grep -Eq '^active=1 .* khz=1794000 error=0$' "$params/mif_auto"
		# Release the userspace floor after MIF has been armed at its boot OPP.
		# The INT driver retains its own boot floor and the MIF QoS request.
		if [ -e "$low_int" ]; then
			test "$(cat "$int/governor")" = powersave
			echo 400000000 > "$int/min_freq"
		fi
		trap - EXIT
		;;
	stop)
		echo 528000000 > "$int/min_freq"
		test "$(cat "$int/cur_freq")" = 528000000
		echo 0 > "$params/mif_auto"
		grep -Eq '^khz=1794000 .* error=0$' "$params/mif_trial"
		rmmod hero_bus
		cat "$state" > "$int/min_freq"
		rm -f "$state"
		;;
	*) exit 2 ;;
esac
