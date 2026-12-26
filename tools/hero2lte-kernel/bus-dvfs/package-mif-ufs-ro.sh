#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
here=$(dirname "$(realpath "$0")")
repo=$(git -C "$here" rev-parse --show-toplevel)
profile=ufs-ro
if [[ ${1:-} == --ram-only ]]; then
	profile=ram
	shift
fi
out=$(realpath "${1:?build output for the chosen MIF kernel}")
boot=$(realpath "${2:?known full BOOT backup}")
hash=${3:?known full BOOT SHA-256}
baseline_ram=$(realpath "${4:?known initramfs with static BusyBox}")
kout="$out/linux"
conf="$kout/.config"
export ARCH=arm64 CROSS_COMPILE=${CROSS_COMPILE:-aarch64-linux-gnu-}

required=(USB_CONFIGFS USB_CONFIGFS_ACM DEVTMPFS S3C2410_WATCHDOG WATCHDOG_NOWAYOUT
	  EXYNOS8890_HERO2LTE_INT REGULATOR_S2MPS11 MODULES CPU_FREQ_GOV_USERSPACE
	  ARM64_HERO2LTE_TLBI DEVFREQ_GOV_POWERSAVE)
excluded=(SCSI_UFS_HERO2LTE_USERDATA SCSI_UFS_HERO2LTE_SYSTEM MMC
	  USB_STORAGE USB_UAS ATA BLK_DEV_NVME)
if [[ $profile == ram ]]; then
	excluded+=(SCSI_UFSHCD BLK_DEV_SD)
else
	required+=(SCSI_UFSHCD SCSI_UFS_EXYNOS SCSI_UFS_READ_ONLY BLK_DEV_SD)
fi
for key in "${required[@]}"; do
	grep -Fxq "CONFIG_$key=y" "$conf"
done
for key in "${excluded[@]}"; do
	if grep -Eq "^CONFIG_$key=[ym]$" "$conf"; then
		echo "Unsafe configuration for the $profile trial ($key)" >&2
		exit 1
	fi
done

staging="$out/files"
mkdir -p "$staging"
dts=exynos8890-hero2lte-native-power-c2.dtb
dt="$kout/arch/arm64/boot/dts/exynos/$dts"
backup=$(mktemp "$out/stock-dtb.XXXXXX")
cp "$dt" "$backup"
trap 'mv -f "$backup" "$dt"' EXIT
for mode in ram ufs-ro; do
	property="samsung,hero2lte-mif-$mode-test"
	if [[ $mode == "$profile" ]]; then
		fdtput "$dt" / "$property"
	elif fdtget -p "$dt" / | grep -Fxq "$property"; then
		fdtput -d "$dt" / "$property"
	fi
done
if [[ ${HERO_FULL_BUS:-0} == 1 ]]; then
	fdtput "$dt" / samsung,hero2lte-full-bus-dvfs
	fdtget "$dt" / samsung,hero2lte-full-bus-dvfs >/dev/null
fi
mode_property=$(fdtget -p "$dt" / | grep '^samsung,hero2lte-mif-.*-test$')
[[ $mode_property == "samsung,hero2lte-mif-$profile-test" ]]
if [[ $(fdtget -t x "$dt" /reserved-memory/ramoops@92000000 reg) == '0 92000000 8000' ]]; then
	fdtput -t x "$dt" /reserved-memory/ramoops@92000000 record-size 2000
	fdtput -t x "$dt" /reserved-memory/ramoops@92000000 console-size 2000
fi

make -s -C "$kout" LOCALVERSION= M="$here" modules
meter="$here/../s2mps16-meter"
make -s -C "$kout" LOCALVERSION= M="$meter" modules
install -m 0644 "$here/hero_bus.ko" "$meter/s2mps16_meter.ko" "$staging/"
install -m 0755 "$here/init-mif-ram.sh" "$here/mif-cycle.sh" "$staging/"
for unit in ram-bandwidth ram-retention reboot-recovery; do
	"${CROSS_COMPILE}gcc" -Wall -Wextra -Werror -O3 -static "$here/$unit.c" -o "$staging/$unit"
done
sh -n "$staging/init-mif-ram.sh"
sh -n "$staging/mif-cycle.sh"
ubuntu=()
if [[ -n ${MIF_UBUNTU_LVM_INITRAMFS:-} ]]; then
	[[ $profile == ufs-ro ]]
	sh -n "$here/mif-ubuntu.sh"
	ubuntu+=("$MIF_UBUNTU_LVM_INITRAMFS")
fi
python3 -B "$here/make-mif-initramfs.py" "$baseline_ram" "$staging" "$out/mif-initramfs.cpio.gz" "${ubuntu[@]}"
printf '%s\n' "$dts" > "$out/runtime-dtb"
git -C "$repo" rev-parse HEAD > "$out/source-commit"
"$here/../package.sh" "$out" "$boot" "$hash" "$out/mif-initramfs.cpio.gz" G935FXXU8ETI2
