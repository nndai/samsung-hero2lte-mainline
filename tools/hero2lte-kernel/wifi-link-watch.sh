#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
set -eu
host=157a0000.pcie
driver=/sys/bus/platform/drivers/exynos8890-wifi-pcie
endpoint=/sys/bus/pci/devices/0000:01:00.0
failures=0
attempts=0

test "$(cat "$endpoint/vendor")" = 0x14e4
test "$(cat "$endpoint/device")" = 0x4415
case "$(readlink -f "$endpoint")" in
  */"$host"/*) ;;
  *) exit 1 ;;
esac

while sleep 1; do
    if ! test -L "$driver/$host"; then
        echo "PCIe Wi-Fi host is unbound"
        exit 1
    fi
    id=$(od -An -tx1 -N4 "$endpoint/config" 2>/dev/null | tr -d ' \n')
    if [ "$id" != ffffffff ]; then
        failures=0
        continue
    fi
    failures=$((failures + 1))
    [ "$failures" -ge 3 ] || continue

    attempts=$((attempts + 1))
    echo "PCIe Wi-Fi endpoint returned ffff:ffff 3 times, recovery $attempts/3"
    printf '%s\n' "$host" > "$driver/unbind"
    if ! printf '%s\n' "$host" > "$driver/bind"; then
        echo "PCIe Wi-Fi host bind failed"
        exit 1
    fi

    for wait in 1 2 3 4 5 6 7 8 9 10; do
        id=$(od -An -tx1 -N4 "$endpoint/config" 2>/dev/null | tr -d ' \n')
        [ "$id" != e4141544 ] || break
        sleep 1
    done
    echo "PCIe Wi-Fi config after recovery: ${id:-unavailable}"
    if [ "$attempts" -eq 3 ]; then
        echo "Recovery attempt limit reached"
        exit 0
    fi
    failures=0
    sleep 15
done
