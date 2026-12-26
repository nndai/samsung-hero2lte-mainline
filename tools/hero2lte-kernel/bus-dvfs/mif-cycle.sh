#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
set -eu

param=/sys/module/hero_bus/parameters
watchdog=/sys/class/watchdog/watchdog0
probe=${MIF_PROBE_DIR:-/probe}
ram=$probe/ram-bandwidth
rails=/sys/bus/i2c/devices/2-0066/rails
a53=/sys/devices/system/cpu/cpufreq/policy0
m1=/sys/devices/system/cpu/cpufreq/policy4
samples=${1:-8}
profile=${2:-adjacent}
automatic=0
stop_low=0
case "$profile" in
	auto|auto-pll|auto-full) automatic=1 ;;
	low-pll|bus3-entry|lower) stop_low=1 ;;
esac
case "$profile" in
	auto) levels=''; little_max=1586000; big_max=2080000 ;;
	adjacent) levels='1716'; little_max=1586000; big_max=1976000 ;;
	upper) levels='1716 1539 1716'; little_max=1170000; big_max=1456000 ;;
	boundary) levels='1352 1539'; little_max=1170000; big_max=1456000 ;;
	vth-pll) levels='1716 1539 1352 1539 1716'; little_max=442000; big_max=728000 ;;
	pll) levels='1716 1539 1352 1144 1014 845 1014 1144 1352 1539 1716'
	     little_max=1170000; big_max=1456000 ;;
	low-pll|auto-pll|bus3-entry|lower|bus3|auto-full)
		levels='1716 1539 1352 1144 1014 845'
		case "$profile" in
			low-pll|auto-pll) ;;
			bus3-entry) levels="$levels 676 845" ;;
			*) levels="$levels 676 546 421 546 676 845" ;;
		esac
		levels="$levels 1014 1144 1352"
		if [ "$stop_low" = 0 ]; then levels="$levels 1539 1716"; fi
		little_max=442000; big_max=728000 ;;
	*) echo "Use adjacent, upper, auto, boundary, pll, low-pll, vth-pll, auto-pll, bus3-entry, lower, bus3 or auto-full"; exit 2 ;;
esac

case "$samples" in
	4|8|12) ;;
	*) echo "Use 4, 8 or 12 samples per phase"; exit 2 ;;
esac
ufs=0
native_ubuntu=0
dt=/sys/firmware/devicetree/base
expanded=0
if [ -e "$dt/samsung,hero2lte-full-bus-dvfs" ]; then
	expanded=1
	test "$profile" = auto-full
	test "$(cat "$param/mif_bus3_trial")" = Y
elif [ "$profile" = auto-full ]; then
	echo 'Full BUS3 qualification requires the matching device tree'
	exit 1
fi
if [ -e "$dt/samsung,hero2lte-mif-ufs-ro-test" ]; then
	case "$profile" in upper|auto|auto-pll|auto-full) ;; *) exit 1 ;; esac
	test ! -e "$dt/samsung,hero2lte-mif-ram-test"
	ufs=1
elif [ -e "$dt/samsung,hero2lte-mif-pmic-test" ]; then
	test "$profile" = auto-pll || test "$profile" = auto-full
	test "$(cat "$param/mif_ubuntu_trial")" = Y
	native_ubuntu=1
else
	test -e "$dt/samsung,hero2lte-mif-ram-test"
fi
test "${3:-0}" != 1 || test "$ufs" = 1
ubuntu_overlay=0
case "$(awk '$2 == "/" {print $3; exit}' /proc/mounts)" in
	rootfs|ramfs|tmpfs) ;;
	ext4)
		test "$native_ubuntu" = 1
		test "$(cat /etc/ss7e-lvm-root)" = ss7e-ufs-ubuntu-v1
		root=$(findmnt -n -o SOURCE /)
		dm=$(basename "$(readlink -f "$root")")
		test "$(cat "/sys/class/block/$dm/dm/name")" = ss7e--ufs-ubuntu
		for part in sda14 sda18; do
			test -e "/sys/class/block/$dm/slaves/$part"
			case "$(readlink -f "/sys/class/block/$part")" in
				*/155a0000.ufs/*/block/sda/"$part") ;;
				*) exit 1 ;;
			esac
		done
		;;
	overlay)
		test "$ufs" = 1
		test "$profile" = auto-pll || test "$profile" = auto-full
		test "$(cat /probe/ufs-ubuntu-overlay)" = ss7e-ubuntu-overlay
		ubuntu_overlay=1
		;;
	*) echo "Expected RAM root"; exit 1 ;;
esac
if [ "$ufs" -eq 1 ]; then
	if grep -Eq '^/dev/(sd|dm-)' /proc/mounts; then
		echo 'Unexpected UFS mount'
		exit 1
	fi
	for disk in /sys/class/block/sd*; do
		test "$(cat "$disk/ro")" = 1
	done
	for part in sda14 sda18; do
		case "$(readlink -f "/sys/class/block/$part")" in
			*/155a0000.ufs/*/block/sda/"$part") ;;
			*) echo "Unexpected UFS partition $part"; exit 1 ;;
		esac
	done
elif [ "$native_ubuntu" = 0 ]; then
	test ! -e /sys/block/sda
fi
if [ "$native_ubuntu" = 1 ]; then
	! grep -q '^/dev/mmc' /proc/mounts
else
	test ! -e /sys/block/mmcblk0
fi
case "$profile" in
	vth-pll|auto-pll|auto-full)
		test "$ufs" = "${3:-0}"
		test "$(cat "$param/mif_pll_trial")" = Y
		test "$(cat "$param/mif_trial")" = 'khz=1794000 switches=0 armed=0 complete=0 error=0'
		;;
	*) test ! -e "$param/mif_pll_trial" || test "$(cat "$param/mif_pll_trial")" = N ;;
esac
int_expected=400000000
if [ "$expanded" = 1 ]; then
	int_expected=690000000
	echo "$int_expected" > /sys/class/devfreq/hero-int/min_freq
elif [ "$ubuntu_overlay" = 1 ] || [ "$native_ubuntu" = 1 ]; then
	int_expected=528000000
	test "$(cat /sys/class/devfreq/hero-int/min_freq)" = "$int_expected"
fi
test "$(cat /sys/class/devfreq/hero-int/cur_freq)" = "$int_expected" || {
	echo "Wait for the INT boot QoS release before starting MIF"
	exit 1
}
test "$(cat /sys/class/power_supply/battery/status)" = Charging
test -r "$rails"
pmic_state="$(cat "$param/mif_pmic_state")"
printf '%s\n' "$pmic_state"
printf '%s\n' "$pmic_state" | grep -q 'buck1_ramp=1$'
case "$profile" in
	vth-pll|auto-pll|auto-full)
		case "$pmic_state" in
			*' selmif=ff '*) ;;
			*) echo 'PMIC SELMIF differs from the qualified configuration'; exit 1 ;;
		esac
		;;
esac
if [ -z "${MIF_STRESS_DIR:-}" ] && { [ "$ubuntu_overlay" = 1 ] || [ "$native_ubuntu" = 1 ]; } &&
   [ ! -w /sys/class/power_supply/battery/batt_slate_mode ]; then
	echo 'Slate mode is read-only on this kernel. No valid battery-only comparison.'
	exit 1
fi
test "$(cat "$param/mif_live_clocks")" = 'ccf_match=1 error=0'

if [ ! -e "$m1/scaling_max_freq" ]; then
	echo 1 > /sys/bus/platform/drivers/hero2lte-dvfs/cpu-dvfs/start
fi
test "$(cat "$param/mif_cpu_interlock")" = 'held=1 live=0'
cat "$param/mif_calibration"
old_little="$(cat "$a53/scaling_max_freq")"
old_big="$(cat "$m1/scaling_max_freq")"
if [ "$automatic" = 1 ]; then
	test "$old_little" -ge 1586000
	test "$old_big" -ge 2080000
	old_gov0="$(cat "$a53/scaling_governor")"
	old_gov4="$(cat "$m1/scaling_governor")"
fi
restore_limit() {
	if [ -n "${retention_pid:-}" ]; then
		kill "$retention_pid" 2>/dev/null || :
	fi
	if [ "$automatic" = 1 ]; then
		echo 0 > "$param/mif_auto" || return 1
	fi
	# Never raise CPU ceilings on an incomplete manual memory trial.
	grep -q '^khz=1794000 .* error=0$' "$param/mif_trial" || return 1
	if [ "$automatic" = 1 ]; then
		echo "$old_gov0" > "$a53/scaling_governor"
		echo "$old_gov4" > "$m1/scaling_governor"
	fi
	echo "$old_little" > "$a53/scaling_max_freq"
	echo "$old_big" > "$m1/scaling_max_freq"
}
report_error() {
	if [ "${slate_changed:-0}" = 1 ]; then
		echo 0 > /sys/class/power_supply/battery/batt_slate_mode || :
	fi
	dmesg | grep -E 'hero_mif:|hero_bus:|hero-int:' | tail -20 || :
	if restore_limit; then
		if [ "$native_ubuntu" = 1 ] && [ "${watchdog_open:-0}" = 1 ]; then
			printf V >&9
			exec 9>&-
		fi
	elif [ "$native_ubuntu" = 1 ]; then
		sync
	fi
	if [ -n "${scratch:-}" ]; then rm -f -- "$scratch"; fi
	if [ -n "${seed:-}" ]; then rm -f -- "$seed"; fi
	if [ -n "${readback:-}" ]; then rm -f -- "$readback"; fi
	if [ "$native_ubuntu" = 1 ] && [ "${fifos_ready:-0}" = 1 ]; then
		rm -f -- /run/mif-retention-in /run/mif-retention-out
	fi
}
trap report_error EXIT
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

test -x "$ram"
test -x "$probe/ram-retention"
# Open and service the hardware watchdog in the test process itself.
# If a blocking MMIO operation hangs, no other process will feed it.
test "$(cat "$watchdog/identity")" = 'S3C2410 Watchdog'
test -c /dev/watchdog0
test "$(cat "$watchdog/timeout")" -ge 15
exec 9>/dev/watchdog0
watchdog_open=1
kick() { printf . >&9; }

board_power() {
	battery=/sys/class/power_supply/battery
	test "$(cat "$battery/capacity")" -ge 20
	test "$(cat "$battery/batt_slate_mode")" = 0
	slate_changed=1
	echo 1 > "$battery/batt_slate_mode"
	for attempt in 1 2 3 4 5 6 7 8; do
		kick
		sleep 1
	done
	for sample in $(seq 12); do
		kick
		test "$(cat /sys/class/power_supply/usb/online)" = 0
		test "$(cat /sys/class/power_supply/ac/online)" = 0
		test "$(cat "$battery/status")" = Discharging
		read -r voltage < "$battery/voltage_now"
		read -r current < "$battery/batt_current_ua_now"
		read -r temperature < "$battery/temp"
		test "$current" -lt 0
		test "$(cat "$a53/scaling_cur_freq")" = 442000
		test "$(cat "$m1/scaling_cur_freq")" = 728000
		test "$(cat /sys/class/devfreq/hero-int/cur_freq)" = "$int_expected"
		if [ "$ubuntu_overlay" = 1 ]; then test ! -d /sys/class/net/wlp1s0; fi
		printf 'MIF_BOARD %s %s %s %s\n' "$1" "$voltage" "$current" "$temperature"
		sleep 2
	done
	echo 0 > "$battery/batt_slate_mode"
	slate_changed=0
}

if [ "$automatic" = 1 ]; then
	echo userspace > "$a53/scaling_governor"
	echo userspace > "$m1/scaling_governor"
	echo 442000 > "$a53/scaling_setspeed"
	echo 728000 > "$m1/scaling_setspeed"
	test "$(cat "$a53/scaling_cur_freq")" = 442000
	test "$(cat "$m1/scaling_cur_freq")" = 728000
fi

mkfifo /run/mif-retention-in /run/mif-retention-out
fifos_ready=1
exec 7<>/run/mif-retention-in
exec 8<>/run/mif-retention-out
"$probe/ram-retention" <&7 >&8 9>&- &
retention_pid=$!
retention_ok() {
	# The watchdog remains active if the reader cannot finish.
	read -r marker <&8
	test "$marker" = MIF_RETENTION_OK
	echo "$marker"
}
retention_ok

ufs_check() {
	stage="$1"
	for part in sda14 sda18; do
		blocks=$(($(cat "/sys/class/block/$part/size") / 2048))
		test "$blocks" -ge 16
		for offset in 0 "$((blocks / 2))" "$((blocks - 4))"; do
			kick
			dd if="/dev/$part" of=/run/mif-ufs-sample iflag=direct \
				bs=1048576 skip="$offset" count=4 status=none
			test "$(wc -c </run/mif-ufs-sample)" = 4194304
			sum="$(sha256sum /run/mif-ufs-sample)"
			sum=${sum%% *}
			baseline="/run/mif-ufs-$part-$offset.sha"
			if [ "$stage" = baseline ]; then
				printf '%s\n' "$sum" > "$baseline"
			else
				test "$sum" = "$(cat "$baseline")"
			fi
			printf 'MIF_UFS_SHA256 %s %s %s %s\n' "$stage" "$part" "$offset" "$sum"
		done
		printf 'MIF_UFS_READ_OK %s %s\n' "$stage" "$part"
	done
	rm -f /run/mif-ufs-sample
}

native_check() {
	kick
	dd if="$seed" of="$scratch" bs=1M count=4 conv=fdatasync,notrunc status=none
	dd if="$scratch" of="$readback" bs=1M count=4 iflag=direct status=none
	test "$(wc -c < "$readback")" = 4194304
	cmp "$seed" "$readback"
	printf 'MIF_UFS_RW_OK %s %s\n' "$1" "$digest"
}

# Walk every enabled INT domain ID at MIF 845, where BUS3 is free.
# The FSYS floor excludes the lowest row while UFS is present.
int_sweep() {
	intdev=/sys/class/devfreq/hero-int
	echo "INT_OPPS $(cat "$intdev/available_frequencies")"
	for step in 690:528 680:528 670:528 660:468 650:468 640:400 630:400 \
		    620:400 610:400 600:400 468:400 400:400 336:336 255:264 200:200 \
		    255:264 336:336 400:400 468:400 600:400 610:400 620:400 630:400 \
		    640:400 650:468 660:468 670:528 680:528 690:528; do
		kick
		id=${step%:*}
		rate=${step#*:}
		if [ "$id" = 200 ] && [ "$ufs$native_ubuntu" != 00 ]; then continue; fi
		echo "${id}000000" > "$intdev/min_freq"
		test "$(cat "$intdev/cur_freq")" = "${id}000000"
		test "$(cat /sys/devices/hero-int/bus0_hz)" = "${rate}000000"
		printf 'INT_OK id=%s bus0=%s\n' "$id" "$rate"
	done
}

read_phase() {
	active="$1"
	cat "$param/mif_trial"
	grep -Fxq "$active" "$param/mif_trial"
	echo "MIF_SOURCE $active int_khz=$(cat "$param/mif_int_floor_khz")"
	cat "$param/mif_clock_sources"
	if [ "$ufs" = 0 ] && [ -r "$param/mif_bus3_state" ]; then
		cat "$param/mif_bus3_state"
	fi
	cat "$param/mif_pmic_state"
	case "$profile" in
		vth-pll|auto-pll|auto-full) cat "$param/mif_vth_trace" ;;
	esac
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

check_phase() {
	mhz=$1
	count=$2
	complete=$3
	printf 'c\n' >&7
	retention_ok
	if [ "$ufs" -eq 1 ]; then ufs_check "$mhz"; fi
	if [ "$native_ubuntu" = 1 ]; then native_check "$mhz"; fi
	read_phase "khz=${mhz}000 switches=$count armed=1 complete=$complete error=0"
}

auto_phase() {
	kick
	state="$(cat "$param/mif_auto")"
	echo "MIF_AUTO $state"
	test "$(cat "$a53/scaling_cur_freq")" = "$1"
	test "$(cat "$m1/scaling_cur_freq")" = "$2"
	case "$state" in
		"active=$((1-$5)) hold=0 a53=$1 m1=$2 "*" khz=${3}000 error=0") ;;
		*) exit 1 ;;
	esac
	if [ "$expanded" = 1 ]; then
		floor="$(cat "$param/mif_int_floor_khz")"
		actual="$(cat /sys/class/devfreq/hero-int/cur_freq)"
		test "$actual" -ge "$((floor * 1000))"
		echo "INT_AUTO mif=$3 floor=$floor actual=$actual"
	fi
	check_phase "$3" "$4" "$5"
}

if [ "$ufs" -eq 1 ]; then ufs_check baseline; fi
if [ "$native_ubuntu" = 1 ]; then
	scratch=$(mktemp /var/tmp/ss7e-mif.XXXXXXXX)
	seed=$(mktemp /run/ss7e-mif-seed.XXXXXXXX)
	readback=$(mktemp /run/ss7e-mif-read.XXXXXXXX)
	dd if=/dev/urandom of="$seed" bs=1M count=4 status=none
	digest="$(sha256sum "$seed")"
	digest=${digest%% *}
	native_check baseline
fi
if [ -z "${MIF_STRESS_DIR:-}" ] && { [ "$ubuntu_overlay" = 1 ] || [ "$native_ubuntu" = 1 ]; }; then
	board_power fixed-before
fi
read_phase 'khz=1794000 switches=0 armed=0 complete=0 error=0'
count=0
if [ "$profile" != auto ]; then
	if [ "$stop_low" = 0 ]; then levels="$levels 1794"; fi
	for mhz in $levels; do
		kick
		echo "$mhz" > "$param/mif_trial"
		complete=0
		[ "$mhz" != 1794 ] || complete=1
		count=$((count+1))
		if [ "$expanded" = 1 ] && [ "$mhz" = 845 ] && [ "$count" = 6 ]; then
			int_sweep
			if [ "${MIF_MATCH_44_INT:-0}" = 1 ]; then
				test "$ufs$native_ubuntu" = 00
				test -e "$dt/samsung,hero2lte-mif-ram-test"
				echo 200000000 > /sys/class/devfreq/hero-int/min_freq
				test "$(cat /sys/class/devfreq/hero-int/cur_freq)" = 200000000
				echo 'MIF_SAMSUNG44_INT=200000'
			fi
		fi
		check_phase "$mhz" "$count" "$complete"
	done
fi
if [ "$automatic" = 1 ]; then
	kick
	if [ "$profile" = auto-full ] || [ "$profile" = auto-pll ]; then
		if [ "$profile" = auto-pll ]; then
			test "$count" = 12
			grep -q '^MIF_VTH trial=1 up=1 down=1 ' "$param/mif_vth_trace"
			idle=845
			depth=6
		else
			test "$count" = 18
			grep -q '^MIF_VTH trial=1 up=1 down=1 ' "$param/mif_vth_trace"
			idle=421
			depth=9
		fi
		echo 1586000 > "$a53/scaling_max_freq"
		echo 2080000 > "$m1/scaling_max_freq"
		echo "${profile#auto-}" > "$param/mif_auto"
	else
		echo 1 > "$param/mif_auto"
		idle=1539
		depth=2
	fi
	echo "MIF_HOLD $(cat "$param/mif_auto")"
	grep -q '^active=1 hold=1 .* khz=1794000 error=0$' "$param/mif_auto"
	left=50
	while grep -q '^active=1 hold=1 ' "$param/mif_auto"; do
		test "$left" -gt 0
		left=$((left-1))
		kick
		sleep 1
	done
	if [ "$expanded" = 1 ]; then
		echo 200000000 > /sys/class/devfreq/hero-int/min_freq
	fi
	# ECT MINLOCK at A53 1586 and M1 1976. Legacy profiles use
	# conservative caps. Full-bus policies can use the exact votes.
	little_vote=1716
	big_vote=1716
	little_steps=$((depth-1))
	big_steps=0
	if [ "$expanded" = 1 ]; then
		little_vote=1014
		big_vote=1539
		little_steps=4
		big_steps=3
	fi
	count=$((count+depth))
	auto_phase 442000 728000 "$idle" "$count" 0
	if [ -z "${MIF_STRESS_DIR:-}" ] && { [ "$ubuntu_overlay" = 1 ] || [ "$native_ubuntu" = 1 ]; }; then
		board_power auto
	fi
	echo 1586000 > "$a53/scaling_setspeed"
	count=$((count+little_steps))
	auto_phase 1586000 728000 "$little_vote" "$count" 0
	echo 1976000 > "$m1/scaling_setspeed"
	count=$((count+big_steps))
	auto_phase 1586000 1976000 "$big_vote" "$count" 0
	echo 442000 > "$a53/scaling_setspeed"
	auto_phase 442000 1976000 "$big_vote" "$count" 0
	echo 2080000 > "$m1/scaling_setspeed"
	count=$((count+depth-little_steps-big_steps))
	auto_phase 442000 2080000 1794 "$count" 0
	echo 728000 > "$m1/scaling_setspeed"
	count=$((count+depth))
	auto_phase 442000 728000 "$idle" "$count" 0
	if [ "$native_ubuntu" = 1 ] && [ -n "${MIF_STRESS_DIR:-}" ]; then
		test -s "$MIF_STRESS_DIR/stress.bin"
		stress_start=$(cut -d ' ' -f1 /proc/uptime)
		for round in $(seq 150); do
			kill -0 "$MIF_STRESS_PID"
			for request in 2080000 728000; do
				kick
				echo "$request" > "$m1/scaling_setspeed"
				rate=1794000
				if [ "$request" = 728000 ]; then rate=${idle}000; fi
				test "$(cat "$m1/scaling_cur_freq")" = "$request"
				count=$((count+depth))
				if ! grep -Fxq "khz=$rate switches=$count armed=1 complete=0 error=0" "$param/mif_trial"; then
					echo "Expected MIF $rate kHz and $count switches"
					cat "$param/mif_trial"
					exit 1
				fi
				printf 'MIF_STRESS %s %s %s %s\n' "$round" "$rate" "$count" "$(cut -d ' ' -f1 /proc/uptime)"
				sleep 2
			done
			if [ "$((round % 10))" = 0 ]; then
				printf 'c\n' >&7
				read -r marker <&8
				test "$marker" = MIF_RETENTION_OK
				echo "MIF_STRESS_RETENTION_OK $round"
			fi
		done
		echo "MIF_STRESS_DONE $stress_start $(cut -d ' ' -f1 /proc/uptime)"
	fi
	if [ "$expanded" = 1 ]; then echo 690000000 > /sys/class/devfreq/hero-int/min_freq; fi
	echo 0 > "$param/mif_auto"
	auto_phase 442000 728000 1794 "$((count+depth))" 1
	if [ -z "${MIF_STRESS_DIR:-}" ] && { [ "$ubuntu_overlay" = 1 ] || [ "$native_ubuntu" = 1 ]; }; then
		board_power fixed-after
	fi
fi
printf 'q\n' >&7
wait "$retention_pid"
retention_pid=
case "$profile" in
	vth-pll|auto-pll|auto-full)
		if [ "$expanded" = 1 ]; then
			cat "$param/mif_vth_trace"
			echo 'INT_MIF_FULL_SWEEP=PASS'
		elif [ -n "${MIF_VTH_LOG:-}" ]; then
			grep 'hero_mif: Vth requested=' "$MIF_VTH_LOG"
		else
			dmesg | grep 'hero_mif: Vth'
		fi
		;;
esac
if [ "$stop_low" = 1 ]; then
	# Stop on the low side of the unresolved Vth boundary. Keep the
	# CPU limits and watchdog in force until firmware takes over.
	echo 'MIF_LOWER_ONLY_END=1352'
else
	restore_limit
fi
trap - EXIT
if [ "$ufs" -eq 1 ]; then echo 'MIF_UFS_RO_TEST=PASS'; fi
if [ "$native_ubuntu" = 1 ]; then
	rm -f -- "$scratch" "$seed" "$readback" /run/mif-retention-in /run/mif-retention-out
	printf V >&9
	exec 9>&-
	echo 'MIF_UFS_RW_TEST=PASS'
	echo 'MIF_RAM_TEST=PASS'
	exit 0
fi
echo 'MIF_RAM_TEST=PASS'
/probe/reboot-recovery
