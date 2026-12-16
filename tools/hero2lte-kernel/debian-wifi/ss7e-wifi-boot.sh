#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
set -eu

host=157a0000.pcie
driver=/sys/bus/platform/drivers/exynos8890-wifi-pcie
device=/sys/bus/platform/devices/$host

if ! /usr/local/sbin/ss7e-wifi-start; then
    if [ ! -e "$device" ] || [ ! -w "$driver/bind" ] ||
       [ -L "$driver/$host" ]; then
        echo "PCIe probe failed and the Wi-Fi controller cannot be rebound." >&2
        exit 1
    fi

    # Reuse the host driver's PERST, PHY and link training sequence.
    echo "Retrying Wi-Fi PCIe after the first probe failed."
    printf '%s\n' "$host" > "$driver/bind"
fi

# A synchronous host bind can precede asynchronous firmware loading.
for attempt in $(seq 1 20); do
    if [ -e /sys/class/net/wlp1s0 ]; then
        case "$(readlink -f /sys/class/net/wlp1s0/device)" in
            */"$host"/*) exit 0 ;;
        esac
    fi
    sleep 1
done

echo "The Wi-Fi interface did not appear after PCIe initialization." >&2
exit 1
