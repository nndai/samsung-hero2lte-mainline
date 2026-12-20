#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0
set -euo pipefail

repo=$(git -C "$(dirname "$0")" rev-parse --show-toplevel)
out=$(realpath -m "${1:?usage: build.sh OUTPUT_DIR}")
case "$out/" in
	"$repo/"*) echo "Build output must be outside the source tree" >&2; exit 2 ;;
esac
mkdir -p "$out/linux"
export ARCH=arm64 CROSS_COMPILE=${CROSS_COMPILE:-aarch64-linux-gnu-}
export KBUILD_BUILD_USER=ss7e KBUILD_BUILD_HOST=hero2lte
export KBUILD_BUILD_TIMESTAMP
commit=$(git -C "$repo" rev-parse HEAD)
KBUILD_BUILD_TIMESTAMP=$(git -C "$repo" show -s --format=%cD "$commit")
kmake=(make -C "$repo" O="$out/linux" LOCALVERSION=)
dtb=exynos8890-hero2lte-native-power-c2.dtb
"${kmake[@]}" defconfig hero2lte.config
"$repo/scripts/kconfig/merge_config.sh" -m -O "$out/linux" "$out/linux/.config" \
	"$repo/tools/hero2lte-kernel/native.config" > "$out/config.log"
"${kmake[@]}" olddefconfig
for symbol in ARM64_HERO2LTE_TLBI CPU_FREQ_GOV_USERSPACE CPU_FREQ_THERMAL \
	USB_CONFIGFS USB_CONFIGFS_ACM USB_CONFIGFS_NCM S3C2410_WATCHDOG EXT4_FS OVERLAY_FS MMC_DW_EXYNOS SCSI_UFS_HERO2LTE_USERDATA \
	PCI_EXYNOS8890_HERO2LTE BRCMFMAC_PCIE CPU_IDLE ARM_PSCI_CPUIDLE HERO2LTE_SAMSUNG_POWER \
	EXYNOS8890_HERO2LTE_INT DEVFREQ_GOV_POWERSAVE; do
	grep -Fxq "CONFIG_$symbol=y" "$out/linux/.config" || {
		echo "Missing required CONFIG_$symbol=y" >&2
		exit 1
	}
done
grep -Fxq 'CONFIG_EXYNOS8890_HERO2LTE_IDLE=m' "$out/linux/.config"
"${kmake[@]}" -j"${JOBS:-8}" Image modules "exynos/$dtb"
test "$(cat "$out/linux/include/config/kernel.release")" = 7.3.0-hero2lte
"${kmake[@]}" INSTALL_MOD_PATH="$out/modules" INSTALL_MOD_STRIP=1 modules_install
printf '%s\n' "$dtb" > "$out/runtime-dtb"
printf '%s\n' "$commit" > "$out/source-commit"
