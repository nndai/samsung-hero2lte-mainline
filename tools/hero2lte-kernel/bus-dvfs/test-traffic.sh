#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Rate-limited direct reads on a disposable file. Use on an otherwise quiet
# Ubuntu root after the 40 s boot hold. Other traffic may raise the vote.
set -euo pipefail
qos=/sys/module/hero_int/parameters/traffic_khz
grep -q '^active=1 hold=0 .* error=0$' /sys/module/hero_bus/parameters/mif_auto
[[ $(findmnt -nro FSTYPE -T /var/tmp) == ext4 ]]
[[ -r $qos ]]
work=$(mktemp -d /var/tmp/hero-traffic.XXXXXX)
trap 'rm -f "$work/data" "$work/sum" "$work/fio.log"; rmdir "$work"' EXIT
dd if=/dev/urandom of="$work/data" bs=1M count=96 conv=fsync status=none
sha256sum "$work/data" >"$work/sum"

test_rate() {
	local rate=$1 expected=$2 matches=0 pid vote
	sleep 0.6
	fio --name=hero-int --readonly --filename="$work/data" --rw=read \
		--bs=256k --direct=1 --ioengine=libaio --iodepth=8 --rate="${rate}M" \
		--runtime=3 --time_based --output="$work/fio.log" &
	pid=$!
	for ((i=0; i<16; i++)); do
		sleep 0.2
		read -r vote < "$qos"
		if [[ $vote == "$expected" ]]; then
			((++matches))
		fi
	done
	wait "$pid"
	printf '%s MiB/s target, %s kHz vote in %d/16 samples\n' "$rate" "$expected" "$matches"
	(( matches >= 8 ))
}

test_rate 8 0
test_rate 27 336000
test_rate 70 400000
test_rate 170 690000
sleep 0.7
grep -qx 0 "$qos"
sha256sum -c "$work/sum"
