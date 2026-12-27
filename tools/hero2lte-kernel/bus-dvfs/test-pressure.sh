#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Run with the pressure-copy binary on the Ubuntu full-bus profile as root.
set -eu
ram=${1:?path to RAM benchmark}
test -x "$ram"
p=/sys/module/hero_bus/parameters
c=/sys/devices/system/cpu/cpufreq
grep -q '^active=1 hold=0 .* error=0$' "$p/mif_auto"
grep -q '^mode=1 ready=1 .* errors=0$' "$p/mif_pressure"
a=$c/policy0/scaling_min_freq
m=$c/policy4/scaling_max_freq
old_a=$(cat "$a")
old_m=$(cat "$m")
test "$old_a" = 442000
test "$old_m" = 2288000
test "$(cat "$c/policy4/scaling_min_freq")" = 728000
test "$(cat "$c/policy0/scaling_max_freq")" = 1586000
restore() {
	echo 1 > "$p/mif_pressure"
	echo "$old_a" > "$a"
	echo "$old_m" > "$m"
}
trap restore EXIT
trap 'exit 1' HUP INT TERM
echo 728000 > "$m"
echo 1586000 > "$a"
for mode in 0 2 1; do
	test "$(cat /sys/class/thermal/thermal_zone0/temp)" -lt 70000
	echo "$mode" > "$p/mif_pressure"
	sleep 1
	cat "$p/mif_auto"
	expected=1014000
	if [ "$mode" = 2 ]; then expected=1352000; fi
	grep -q "a53=1586000 m1=728000 .* khz=$expected error=0$" "$p/mif_auto"
	before=$(sed -n 's/.*raises=\([0-9]*\).*/\1/p' "$p/mif_pressure")
	"$ram"
	cat "$p/mif_pressure"
	grep -q ' errors=0$' "$p/mif_pressure"
	grep -q ' error=0$' "$p/mif_auto"
	if [ "$mode" = 1 ]; then
		after=$(sed -n 's/.*raises=\([0-9]*\).*/\1/p' "$p/mif_pressure")
		test "$after" -gt "$before"
		sleep 1
		grep -q ' boost=0 ' "$p/mif_pressure"
	fi
done
