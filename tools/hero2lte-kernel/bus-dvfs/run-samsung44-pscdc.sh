#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
set -eu
test "$(hostname)" = hero2lte-samsung44-ram
test -e /probe/storage-ro
case "$(uname -r)" in 4.4.*) ;; *) exit 2 ;; esac
for disk in /sys/block/sd* /sys/block/mmcblk*; do
	[ -r "$disk/dev" ] || continue
	test "$(cat "$disk/ro")" = 1
done
if grep -q '^/dev/block/' /proc/mounts; then
	exit 2
fi
uname -r
cat /sys/class/devfreq/17000010.devfreq_mif/available_frequencies
/probe/test-vth44 --bus3
test "$(dmesg | grep -c 'hero_mif44: before')" -ge 2
test "$(dmesg | grep -c 'hero_mif44: after')" -ge 2
dmesg | grep 'hero_mif44:'
