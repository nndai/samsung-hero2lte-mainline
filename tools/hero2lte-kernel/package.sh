#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0
set -euo pipefail

here=$(dirname "$(realpath "$0")")
repo=$(git -C "$here" rev-parse --show-toplevel)
out=$(realpath "${1:?usage: package.sh BUILD_DIR BASELINE_BOOT BASELINE_SHA INITRAMFS [BOOTLOADER]}")
baseline=$(realpath "${2:?full BOOT backup}")
baseline_sha=${3:?verified baseline SHA-256}
initramfs=$(realpath "${4:?gzip initramfs}")
bootloader=${5:-G935FXXU8EVG3}
bundle="$out/bundle"
support="$here/../hero2lte-ram/support"
recovery=$(realpath "${TWRP_IMAGE:-"$repo/../../assets/rom/TWRP_hero2lte-origin-for-kernel4.4.img"}")
dtb=$(cat "$out/runtime-dtb")
case "$dtb" in
	exynos8890-hero2lte-native-power-c2.dtb) ;;
	exynos8890-hero2lte-native-headless-display.dtb|exynos8890-hero2lte-native-headless-media.dtb|exynos8890-hero2lte-native-mif-pmic.dtb|exynos8890-hero2lte-native-full-bus.dtb|exynos8890-hero2lte-native-fixed-bus.dtb)
		grep -Fxq 'CONFIG_EXYNOS8890_HERO2LTE_IDLE=y' "$out/linux/.config"
		;;
	*) exit 1 ;;
esac
[[ "$(cat "$out/source-commit")" == "$(git -C "$repo" rev-parse HEAD)" ]]
mkdir -p "$bundle"
python3 -B "$here/boot-assets.py" extract "$baseline" "$baseline_sha" "$bundle" --bootloader "$bootloader"
"$here/../hero2lte-ram/shim.sh" "$out" "$dtb" > "$out/shim.log"
cp "$out/linux/arch/arm64/boot/Image" "$out/shim"/shim.{bin,dtb} "$bundle/"
python3 -B "$here/boot-assets.py" image "$bundle" "$initramfs" "$out/boot-native.img" --bootloader "$bootloader"

PYTHONPATH="$support" python3 -B - "$out" "$baseline" "$bootloader" <<'PY'
import sys
from package import installer, Path

out, baseline = map(Path, sys.argv[1:3])
bootloader = sys.argv[3]
original = baseline.read_bytes()
probe = (out / "boot-native.img").read_bytes()
installer(out, "hero2lte-native-BOOT-only", original, probe, bootloader=bootloader)
installed = probe + original[len(probe):]
(out / "expected-full.img").write_bytes(installed)
installer(out, "rollback-BOOT-only", installed, original, bootloader=bootloader)
PY

python3 -B "$support/test-installer.py" "$recovery" "$baseline" \
	"$out/hero2lte-native-BOOT-only.zip" --bootloader "$bootloader" > "$out/install-verify.log"
python3 -B "$support/test-installer.py" "$recovery" "$out/expected-full.img" \
	"$out/rollback-BOOT-only.zip" --bootloader "$bootloader" > "$out/rollback-verify.log"
