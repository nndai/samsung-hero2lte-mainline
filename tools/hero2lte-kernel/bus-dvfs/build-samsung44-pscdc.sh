#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Build an instrumented vendor Image in the isolated donor worktree.
set -euo pipefail
project=/home/dai/ss7e
work="$project/build/ubuntu-lvm/samsung44-pscdc"
src="$work/source"
out="$work/linux"
here="$(dirname "$(realpath "$0")")"

test "$(git -C "$src" rev-parse HEAD)" = 57af758d2bf2298690bfba532d461ca79d55afc9
for name in samsung44-pscdc-snapshot samsung44-no-storage-bio; do
	patch="$here/$name.patch"
	if git -C "$src" apply --check "$patch" 2>/dev/null; then
		git -C "$src" apply "$patch"
	else
		git -C "$src" apply --reverse --check "$patch"
	fi
done
# Kconfig sources this file even with CONFIG_KSU disabled.
if [[ ! -r "$src/KernelSU/kernel/Kconfig" ]]; then
	if [[ -d "$src/KernelSU" ]]; then
		rmdir "$src/KernelSU"
	fi
	ln -s "$project/src/kernel-rom44/KernelSU" "$src/KernelSU"
fi
test -r "$src/drivers/kernelsu/Kconfig"
mkdir -p "$out/scripts/kconfig" "$work/toolbin"
arm64="$project/toolchains/android-aarch64-4.9/bin"
arm32="$project/toolchains/android-arm-4.9/bin"
ln -sfn "$arm64/aarch64-linux-android-gcc-4.9.x" "$work/toolbin/aarch64-linux-android-gcc"
ln -sfn "$arm32/arm-linux-androideabi-gcc-4.9.x" "$work/toolbin/arm-linux-androideabi-gcc"
export PATH="$work/toolbin:$arm64:$arm32:$PATH"
export ARCH=arm64 CROSS_COMPILE=aarch64-linux-android- CROSS_COMPILE_ARM32=arm-linux-androideabi-
cp "$project/evidence/rom44/rom-4.4.302.config" "$out/.config"
# The RAM probe has no need for KernelSU or block storage.
"$src/scripts/config" --file "$out/.config" --disable KSU \
	--disable SCSI_UFSHCD --disable MMC --disable BLK_DEV_SD --disable FMP_UFS --disable DM_CRYPT \
	--disable UFS_FMP_DM_CRYPT --disable UFS_FMP_ECRYPT_FS --disable UFS_FMP_EXT4CRYPT_FS
for table in zconf.hash.c zconf.lex.c zconf.tab.c; do
	cp "$src/scripts/kconfig/${table}_shipped" "$out/scripts/kconfig/$table"
done
make -s -C "$src" O="$out" olddefconfig
make -s -C "$src" O="$out" -j"${JOBS:-10}" Image
