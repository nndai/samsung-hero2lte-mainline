#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0
set -euo pipefail
project=$(realpath "$1")
firmware="$project/assets/firmware/hero2lte-lineage24/lib/firmware/wifi"
regdb="$project/assets/firmware/regdb"
support="$(dirname "$(realpath "$0")")/support"

# SM-G935F's vendor CID is murata_b90s_c0. Match its C0+ RF calibration.
printf '%s  %s\n' \
	31a8c8055b0f55f9478e06c4d17c3a902035f608b2130a778752752173a00805 "$firmware/bcmdhd_sta.bin_c0_plus_blob" \
	3c4d742e1b4378228be2a79a211e2784378903c3305e57f61b30a77de430bc9a "$firmware/nvram.txt_murata_c0_plus" \
	570b852047bdea65430c7d67187f40562fa272faa6297da952e4fdd12facf09d "$firmware/bcmdhd_clm.blob" |
	sha256sum -c -

cat >> initramfs.list <<EOF_CPIO
dir /run 0700 0 0
dir /tmp 1777 0 0
dir /lib 0755 0 0
dir /lib/firmware 0755 0 0
dir /lib/firmware/brcm 0755 0 0
file /lib/firmware/brcm/brcmfmac4359c-pcie.bin $firmware/bcmdhd_sta.bin_c0_plus_blob 0444 0 0
file /lib/firmware/brcm/brcmfmac4359c-pcie.txt $firmware/nvram.txt_murata_c0_plus 0444 0 0
file /lib/firmware/brcm/brcmfmac4359c-pcie.clm_blob $firmware/bcmdhd_clm.blob 0444 0 0
EOF_CPIO

if [[ "${2:-}" == firmware-only ]]; then
	printf '%s  %s\n' \
		2fb33ca0074db573e05ef7dd50bb45b63c0ff98b7e852e1105ebad536fae8e6b "$regdb/regulatory.db" \
		c941c08f51c93e46722293b85631604c3740d86c3de0c75f79aef50d2e919179 "$regdb/regulatory.db.p7s" |
		sha256sum -c -
	printf 'file /lib/firmware/%s %s 0444 0 0\n' \
		regulatory.db "$regdb/regulatory.db" regulatory.db.p7s "$regdb/regulatory.db.p7s" >> initramfs.list
	exit 0
fi

python3 -B "$support/wifi-userspace.py" "$project/assets/userspace/debian13-arm64.tar" "$regdb"

# The shared packer lists libraries as 0644. The ELF interpreter needs +x.
loader='/lib/aarch64-linux-gnu/ld-linux-aarch64.so.1'
wifi_test="$(dirname "$(realpath "$0")")/wifi-test.sh"
awk -v loader="$loader" -v wifi_test="$wifi_test" '
$1 == "file" && $2 == loader { $4 = "0755"; count++ }
$1 == "file" && $2 == "/wifi-test.sh" { $3 = wifi_test; scripts++ }
{ print }
END { if (count != 1 || scripts != 1) exit 1 }
' initramfs.list > initramfs.wifi.list
mv -- initramfs.wifi.list initramfs.list
