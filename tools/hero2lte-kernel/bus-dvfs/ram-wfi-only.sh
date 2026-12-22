#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Isolate CPU idle from MIF/PSCDC on a volatile RAM-only boot.
set -eu

test -e /sys/firmware/devicetree/base/samsung,hero2lte-mif-ram-test
test ! -e /sys/block/sda
test ! -e /sys/block/mmcblk0
cpu=/sys/devices/system/cpu
test "$(cat "$cpu/online")" = 0-7

for n in 0 1 2 3 4 5 6 7; do
	idle="$cpu/cpu$n/cpuidle"
	test "$(cat "$idle/state0/name")" = WFI
	test "$(cat "$idle/state0/disable")" = 0
	test -d "$idle/state1"
	for state in "$idle"/state*; do
		[ "${state##*/}" != state0 ] || continue
		echo 1 > "$state/disable"
		test "$(cat "$state/disable")" = 1
	done
done
echo MIF_WFI_ONLY
