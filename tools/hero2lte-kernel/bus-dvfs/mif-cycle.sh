#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
set -eu

param=/sys/module/hero_bus/parameters
watchdog=/sys/class/watchdog/watchdog0
ram=/probe/ram-bandwidth
rails=/sys/bus/i2c/devices/2-0066/rails
a53=/sys/devices/system/cpu/cpufreq/policy0
m1=/sys/devices/system/cpu/cpufreq/policy4
samples=${1:-8}
profile=${2:-adjacent}
case "$profile" in
	adjacent) levels='1716'; little_max=1586000; big_max=1976000 ;;
	upper) levels='1716 1539 1716'; little_max=1170000; big_max=1456000 ;;
	boundary) levels='1352 1539'; little_max=1170000; big_max=1456000 ;;
	pll) levels='1716 1539 1352 1144 1014 845 1014 1144 1352 1539 1716'
	     little_max=1170000; big_max=1456000 ;;
	bus3) levels='1716 1539 1352 1144 1014 845 676 546 421 546 676 845 1014 1144 1352 1539 1716'
	      little_max=442000; big_max=728000 ;;
	*) echo "Use adjacent, upper, boundary, pll or bus3"; exit 2 ;;
esac

case "$samples" in
	4|8|12) ;;
	*) echo "Use 4, 8 or 12 samples per phase"; exit 2 ;;
esac
ufs=0
dt=/sys/firmware/devicetree/base
if [ -e "$dt/samsung,hero2lte-mif-ufs-ro-test" ]; then
	test "$profile" = upper
	test ! -e "$dt/samsung,hero2lte-mif-ram-test"
	ufs=1
else
	test -e "$dt/samsung,hero2lte-mif-ram-test"
fi
test "${3:-0}" != 1 || test "$ufs" = 1
case "$(awk '$2 == "/" {print $3; exit}' /proc/mounts)" in
	rootfs|ramfs|tmpfs) ;;
	*) echo "Expected RAM root"; exit 1 ;;
esac
if [ "$ufs" -eq 1 ]; then
	! grep -Eq '^/dev/(sd|dm-)' /proc/mounts
	for disk in /sys/class/block/sd*; do
		test "$(cat "$disk/ro")" = 1
	done
	for part in sda14 sda18; do
		case "$(readlink -f "/sys/class/block/$part")" in
			*/155a0000.ufs/*/block/sda/"$part") ;;
			*) echo "Unexpected UFS partition $part"; exit 1 ;;
		esac
	done
else
	test ! -e /sys/block/sda
fi
test ! -e /sys/block/mmcblk0
test "$(cat /sys/class/power_supply/battery/status)" = Charging
test -r "$rails"
cat "$param/mif_pmic_state"
grep -q 'buck1_ramp=1$' "$param/mif_pmic_state"
test "$(cat "$param/mif_live_clocks")" = 'ccf_match=1 error=0'

if [ ! -e "$m1/scaling_max_freq" ]; then
	echo 1 > /sys/bus/platform/drivers/hero2lte-dvfs/cpu-dvfs/start
fi
test "$(cat "$param/mif_cpu_interlock")" = 'held=1 live=0'
cat "$param/mif_calibration"
old_little="$(cat "$a53/scaling_max_freq")"
old_big="$(cat "$m1/scaling_max_freq")"
restore_limit() {
	if [ -n "${retention_pid:-}" ]; then
		kill "$retention_pid" 2>/dev/null || :
	fi
	echo "$old_little" > "$a53/scaling_max_freq"
	echo "$old_big" > "$m1/scaling_max_freq"
}
trap restore_limit EXIT
echo "$little_max" > "$a53/scaling_max_freq"
echo "$big_max" > "$m1/scaling_max_freq"
for i in 1 2 3 4 5; do
	[ "$(cat "$a53/scaling_cur_freq")" -le "$little_max" ] &&
	[ "$(cat "$m1/scaling_cur_freq")" -le "$big_max" ] && break
	sleep 1
done
test "$(cat "$a53/scaling_max_freq")" = "$little_max"
test "$(cat "$m1/scaling_max_freq")" = "$big_max"
test "$(cat "$a53/scaling_cur_freq")" -le "$little_max"
test "$(cat "$m1/scaling_cur_freq")" -le "$big_max"

# Open and service the hardware watchdog in the test process itself.
# If a blocking MMIO operation hangs, no other process will feed it.
test "$(cat "$watchdog/identity")" = 'S3C2410 Watchdog'
test -c /dev/watchdog0
test "$(cat "$watchdog/timeout")" -ge 15
exec 9>/dev/watchdog0
kick() { printf . >&9; }

mkfifo /run/mif-retention-in /run/mif-retention-out
exec 7<>/run/mif-retention-in
exec 8<>/run/mif-retention-out
/probe/ram-retention <&7 >&8 9>&- &
retention_pid=$!
retention_ok() {
	# The watchdog remains active if the reader cannot finish.
	read -r marker <&8
	test "$marker" = MIF_RETENTION_OK
	echo "$marker"
}
retention_ok

ufs_check() {
	for part in sda14 sda18; do
		kick
		dd if="/dev/$part" of=/run/mif-ufs-sample iflag=direct \
			bs=1048576 count=4 status=none
		test "$(wc -c </run/mif-ufs-sample)" = 4194304
		sum="$(sha256sum /run/mif-ufs-sample)"
		if [ "$1" = baseline ]; then
			printf '%s\n' "$sum" > "/run/mif-ufs-$part.sha"
		else
			test "$sum" = "$(cat "/run/mif-ufs-$part.sha")"
		fi
		printf 'MIF_UFS_READ_OK %s %s\n' "$1" "$part"
	done
	rm -f /run/mif-ufs-sample
}

read_phase() {
	active="$1"
	cat "$param/mif_trial"
	grep -Fxq "$active" "$param/mif_trial"
	echo "MIF_SOURCE $active int_khz=$(cat "$param/mif_int_floor_khz")"
	cat "$param/mif_clock_sources"
	cat "$param/mif_pmic_state"
	sleep 2
	i=0
	lib=/sys/class/regulator
	voltage=
	for r in "$lib"/regulator.*; do
		[ "$(cat "$r/name")" = vdd_buck1 ] || continue
		voltage="$r/microvolts"
		break
	done
	test -n "$voltage"
	while [ "$i" -lt "$samples" ]; do
		kick
		uv="$(cat "$voltage")"
		awk -v uv="$uv" -v phase="$active" '$1 == 1 {printf "mif_power %s current_ua=%d voltage_uv=%d power_mw=%.3f\n", phase, $3, uv, $3*uv/1000000000}' "$rails"
		sleep 1
		i=$((i+1))
	done
	kick
	"$ram"
}

if [ "$ufs" -eq 1 ]; then ufs_check baseline; fi
read_phase 'khz=1794000 switches=0 armed=0 complete=0 error=0'
count=0
for mhz in $levels 1794; do
	kick
	echo "$mhz" > "$param/mif_trial"
	count=$((count+1))
	complete=0
	[ "$mhz" != 1794 ] || complete=1
	printf 'c\n' >&7
	retention_ok
	if [ "$ufs" -eq 1 ]; then ufs_check "$mhz"; fi
	read_phase "khz=${mhz}000 switches=$count armed=1 complete=$complete error=0"
done
printf 'q\n' >&7
wait "$retention_pid"
retention_pid=
restore_limit
trap - EXIT
if [ "$ufs" -eq 1 ]; then echo 'MIF_UFS_RO_TEST=PASS'; fi
echo 'MIF_RAM_TEST=PASS'
/probe/reboot-recovery
