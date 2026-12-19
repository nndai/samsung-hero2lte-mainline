#!/bin/busybox sh
# SPDX-License-Identifier: GPL-2.0
set -eu

udc=15400000.usb
for attempt in 1 2 3 4 5; do
    [ -d "/sys/class/udc/$udc" ] && break
    sleep 1
done
[ -d "/sys/class/udc/$udc" ]
[ -d /sys/kernel/config/usb_gadget ] ||
    mount -t configfs configfs /sys/kernel/config

gadget=/sys/kernel/config/usb_gadget/ss7e
mkdir "$gadget"
cd "$gadget"
printf '0x1d6b\n' > idVendor
printf '0x0104\n' > idProduct
printf '0x0101\n' > bcdDevice
printf 'high-speed\n' > max_speed
printf '0xef\n' > bDeviceClass
printf '0x02\n' > bDeviceSubClass
printf '0x01\n' > bDeviceProtocol
mkdir strings/0x409 configs/c.1 configs/c.1/strings/0x409 functions/acm.console
printf 'SS7E\n' > strings/0x409/manufacturer
printf 'Galaxy S7 edge USB console and network\n' > strings/0x409/product
printf 'hero2lte-ncm-acm\n' > strings/0x409/serialnumber
printf 'Console and Ethernet\n' > configs/c.1/strings/0x409/configuration

if mkdir functions/ncm.network &&
    printf '02:53:53:37:45:01\n' > functions/ncm.network/host_addr &&
    printf '02:53:53:37:45:02\n' > functions/ncm.network/dev_addr &&
    ln -s functions/ncm.network configs/c.1/ncm.network &&
    ln -s functions/acm.console configs/c.1/acm.console &&
    printf '%s\n' "$udc" > UDC; then
    printf '<6>SS7E USB gadget: ACM and NCM ready\n' > /dev/kmsg
else
    [ ! -L configs/c.1/ncm.network ] || rm configs/c.1/ncm.network
    [ -L configs/c.1/acm.console ] || ln -s functions/acm.console configs/c.1/acm.console
    printf '%s\n' "$udc" > UDC
    printf '<4>SS7E USB gadget: serial fallback only\n' > /dev/kmsg
fi
