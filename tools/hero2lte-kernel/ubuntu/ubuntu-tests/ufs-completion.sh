#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Exercise overlapping IRQ and io_uring IOPOLL completions on the legacy UFS
# doorbell. Use independent, disposable files on the Ubuntu partition only.
set -euo pipefail

test "$(findmnt -rn -o MAJ:MIN -T /var/tmp)" = "$(cat /sys/class/block/sda19/dev)"
test "$(findmnt -rn -o FSTYPE -T /var/tmp)" = ext4
test "$(cat /sys/block/sda/queue/io_poll)" = 1
test "$(df --output=avail -k /var/tmp | tail -1)" -gt 262144
command -v fio >/dev/null
stats=/sys/kernel/debug/ufshcd/155a0000.ufs/stats

health() {
	test "$(cat /sys/fs/ext4/sda19/errors_count)" = 0
	awk -F: '$NF !~ /^ *0$/ {print; bad=1} END {exit bad || !NR}' "$stats"
}

health
tmp=$(mktemp -d /var/tmp/ufs-completion.XXXXXXXX)
trap 'rm -rf -- "$tmp"' EXIT
cd "$tmp"
cat >jobs <<'JOBS'
[global]
direct=1
size=32m
bs=4k
iodepth=8
verify=crc32c
verify_fatal=1
rw=randwrite
refill_buffers=1
exitall_on_error=1

[interrupt]
ioengine=libaio
end_fsync=1
filename=interrupt.bin

[polled]
ioengine=io_uring
hipri=1
filename=polled.bin
JOBS
timeout 120 fio --eta=never --output-format=json --output=report jobs || { cat report; exit 1; }
# IOPOLL rings reject fsync SQEs. Sync both files outside the ring.
sync interrupt.bin polled.bin
python3 - <<'PY'
import json
with open("report") as f:
    jobs = json.load(f)["jobs"]
assert {j["jobname"] for j in jobs} == {"interrupt", "polled"}
for j in jobs:
    assert not j["error"], j["error"]
    for op in ("write", "read"):
        n = j[op]["io_bytes"]
        if n != 32 * 1024**2:
            raise RuntimeError((j["jobname"], op, n))
        print(j["jobname"], op, n, "bytes")
PY
health
