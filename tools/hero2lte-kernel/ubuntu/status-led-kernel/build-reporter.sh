#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
set -eu
out=${1:?Usage: build-reporter.sh OUTPUT}
src=$(dirname "$0")
mkdir -p "$(dirname "$out")"
"${CC:-aarch64-linux-gnu-gcc}" ${SYSROOT:+--sysroot="$SYSROOT"} ${CFLAGS:-} \
    ${SYSROOT:+-L"$SYSROOT/usr/lib/aarch64-linux-gnu"} \
    -std=gnu17 -Os -Wall -Wextra -Wno-unused-parameter -D_FORTIFY_SOURCE=2 \
    -fstack-protector-strong -Wl,--allow-shlib-undefined,-z,relro,-z,now -s \
    "$src/report-systemd.c" -o "$out" -lsystemd
