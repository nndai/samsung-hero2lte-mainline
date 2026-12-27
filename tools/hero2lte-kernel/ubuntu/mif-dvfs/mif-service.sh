#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
set -eu

cd /usr/local/lib/ss7e/mif-dvfs
params=/sys/module/hero_bus/parameters
int=/sys/class/devfreq/hero-int
state=/run/ss7e-mif-int-min
low_int=/sys/firmware/devicetree/base/samsung,hero2lte-int-400-ubuntu

boot=528000000
idle=400000000
range=pll
bus3=0
reboot421=0
if [ -e /sys/firmware/devicetree/base/samsung,hero2lte-full-bus-dvfs ]; then
	boot=690000000
	idle=200000000
	# Enable BUS3 on UFS only after the RAM and read-only sweeps.
	if [ -f /etc/ss7e-mif-bus3 ]; then
		test "$(cat /etc/ss7e-mif-bus3)" = hero2lte-421-1794
		range=full
		bus3=1
		if [ -f /etc/ss7e-mif-reboot421 ]; then
			test "$(cat /etc/ss7e-mif-reboot421)" = hero2lte-reboot-421
			reboot421=1
		fi
	fi
fi

case "${1:-}" in
	start)
		root=$(findmnt -rn -o SOURCE,FSTYPE /)
		case "$root" in
			'/dev/sda18[/ss7e-ubuntu2404] ext4')
				rootdev=sda18
				partlabel=USERDATA
				;;
			'/dev/sda19[/ss7e-ubuntu2404] ext4')
				rootdev=sda19
				partlabel=UBUNTU
				;;
			*)
				rootdev=
				test "$(cat /etc/ss7e-lvm-root)" = ss7e-ufs-ubuntu-v1
				;;
		esac
		if [ -n "$rootdev" ]; then
			test "$(cat /etc/ss7e-root-id)" = ss7e-ubuntu2404-v1
			test "$(blkid -s PARTLABEL -o value "/dev/$rootdev")" = "$partlabel"
			test "$(cat "/sys/fs/ext4/$rootdev/errors_count")" = 0
		fi
		test ! -d "$params"
		sha256sum -c SHA256SUMS
		cat "$int/min_freq" > "$state"
		cleanup() {
			if [ -w "$params/mif_auto" ]; then
				echo "$boot" > "$int/min_freq"
				echo 0 > "$params/mif_auto"
			fi
			rmmod hero_bus 2>/dev/null || :
			cat "$state" > "$int/min_freq"
			rm -f "$state"
		}
		trap cleanup EXIT
		# Arm MIF at its qualified boot floor.
		echo "$boot" > "$int/min_freq"
		test "$(cat "$int/cur_freq")" = "$boot"
		insmod ./hero_bus.ko inspect_only=1 mif_pll_trial=1 mif_ubuntu_trial=1 \
			mif_ubuntu_enable=1 mif_bus3_trial="$bus3" \
			mif_direct_pll="$bus3" mif_reboot_421="$reboot421"
		echo "$range" > "$params/mif_auto"
		grep -Eq '^active=1 .* khz=1794000 error=0$' "$params/mif_auto"
		# Release the userspace floor after MIF has been armed at its boot OPP.
		# The INT driver retains its own boot floor and the MIF QoS request.
		if [ -e "$low_int" ]; then
			test "$(cat "$int/governor")" = powersave
			echo "$idle" > "$int/min_freq"
		fi
		trap - EXIT
		;;
	stop)
		echo "$boot" > "$int/min_freq"
		test "$(cat "$int/cur_freq")" = "$boot"
		if [ "$(cat "$params/mif_reboot_421")" = Y ] &&
		   [ "$(systemctl is-system-running 2>/dev/null || :)" = stopping ]; then
			# Leave the module pinned for the reboot notifier.
			exit 0
		fi
		echo 0 > "$params/mif_auto"
		grep -Eq '^khz=1794000 .* error=0$' "$params/mif_trial"
		rmmod hero_bus
		# Keep the boot floor through the board reset. A restart re-arms
		# the service and releases it after checking both domains.
		if [ "$boot" = 528000000 ]; then
			cat "$state" > "$int/min_freq"
		fi
		rm -f "$state"
		;;
	*) exit 2 ;;
esac
