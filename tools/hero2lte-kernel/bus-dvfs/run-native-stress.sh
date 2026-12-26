#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
set -eu

cd "$(dirname "$0")"
trial=$(pwd)
test -x ./ram-retention
test -x ./ram-bandwidth
test ! -e ./stress.bin
test ! -e ./stress.stop

export MIF_STRESS_DIR="$trial"
export MIF_VTH_LOG="$trial/vth-kernel.log"
mkfifo ./kernel.pipe
dmesg --follow-new > ./kernel.pipe &
kernel_pid=$!
grep --line-buffered -E 'hero_mif: Vth|I/O error|Oops:|panic|Mem abort|ufs.*(error|timeout)|watchdog.*lockup' \
	< ./kernel.pipe > "$MIF_VTH_LOG" &
filter_pid=$!
python3 -B ./native-ufs-integrity.py "$trial" > ./ufs-stress.log &
storage_pid=$!
export MIF_STRESS_PID="$storage_pid"

finish() {
	touch ./stress.stop
	wait "$storage_pid" || :
	kill "$kernel_pid" "$filter_pid" 2>/dev/null || :
	wait "$kernel_pid" "$filter_pid" 2>/dev/null || :
	rm -f ./kernel.pipe
}
trap finish EXIT
sleep 2
kill -0 "$storage_pid"
sh ./run-native-mif.sh
touch ./stress.stop
wait "$storage_pid"
sha256sum stress.bin > stress.sha256
sync -f .
echo NATIVE_STRESS_COMPLETE
