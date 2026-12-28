#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Exercise direct DMA and page-cache coherency on the full-bus Ubuntu image.
set -euo pipefail

queue=/sys/block/sda/queue
ufs=/sys/bus/platform/devices/155a0000.ufs
stats=/sys/kernel/debug/ufshcd/155a0000.ufs/stats

check_health() {
	test "$(cat /sys/fs/ext4/sda19/errors_count)" = 0
	awk -F: '$NF !~ /^ *0$/ {print; bad=1} END {exit bad || !NR}' "$stats"
}

test "$(findmnt -rn -o FSTYPE -T /dev/shm)" = tmpfs
test "$(findmnt -rn -o MAJ:MIN -T /var/tmp)" = "$(cat /sys/class/block/sda19/dev)"
test "$(findmnt -rn -o FSTYPE -T /var/tmp)" = ext4
test -e "$ufs/of_node/dma-coherent"
test "$(cat "$queue/max_segment_size")" = 4096
test "$(cat "$queue/max_hw_sectors_kb")" = 512
test "$(cat "$queue/max_sectors_kb")" = 512
grep -Fq '[none]' "$queue/scheduler"
check_health

trace=/sys/kernel/tracing/instances/hero-ufs-$$
file=
reference=
mkdir "$trace"
cleanup() {
	echo 0 > "$trace/tracing_on"
	if [[ -n ${file:-} ]]; then
		rm -f -- "$file"
	fi
	if [[ -n $reference ]]; then
		rm -f -- "$reference"
	fi
	rmdir "$trace"
}
trap cleanup EXIT
file=$(mktemp /var/tmp/hero-ufs.XXXXXXXX)
reference=$(mktemp /dev/shm/hero-ufs.XXXXXXXX)
dd if=/dev/urandom of="$reference" bs=1M count=16 iflag=fullblock status=none
expected=$(sha256sum < "$reference")
echo 0 > "$trace/tracing_on"
echo 4096 > "$trace/buffer_size_kb"
echo 1 > "$trace/events/swiotlb/swiotlb_bounced/enable"
echo 1 > "$trace/events/dma/dma_map_sg/enable"
echo 1 > "$trace/tracing_on"

# Compare the source bytes against both read paths after a direct write.
dd if="$reference" of="$file" bs=1M oflag=direct conv=fsync status=none
test "$(stat -c %s "$file")" = 16777216
test "$(dd if="$file" bs=1M iflag=direct status=none | sha256sum)" = "$expected"
test "$(sha256sum < "$file")" = "$expected"

# Overwrite through the page cache, then bypass it to read back.
dd if=/dev/urandom of="$file" bs=1M count=16 iflag=fullblock conv=fsync status=none
expected=$(sha256sum < "$file")
test "$(dd if="$file" bs=64K iflag=direct status=none | sha256sum)" = "$expected"
echo 0 > "$trace/tracing_on"
check_health

awk '
/entries-in-buffer\/entries-written:/ {
	split($3, counts, "/")
	complete = counts[1] == counts[2]
}
/155a0000\.ufs/ {
	if (/swiotlb_bounced:/) bounced++
	if (/dma_map_sg:/) {
		maps++
		split($0, parts, /dma_addrs=\{0x/)
		split(parts[2], addresses, /[,}]/)
		if (length(addresses[1]) == 9 && addresses[1] ~ /^8[89a-f]/) high++
	}
}
END {
	printf "UFS maps %d, starting in high RAM %d, bounced %d\n", maps, high, bounced
	if (!complete || !maps || bounced) exit 1
	if (!high) { print "High RAM was not exercised. Retry the test."; exit 2 }
}' "$trace/trace"
