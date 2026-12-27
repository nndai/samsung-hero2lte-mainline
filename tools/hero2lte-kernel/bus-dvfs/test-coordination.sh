#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Read-only checks after the full-bus profile has released its boot vote.
set -euo pipefail
cpu=/sys/devices/system/cpu
em=/sys/kernel/debug/energy_model
params=/sys/module/hero_bus/parameters

expect() {
	local value
	value=$(cat "$1")
	if [[ $value != "$2" ]]; then
		printf '%s expected %s got %s\n' "$1" "$2" "$value" >&2
		exit 1
	fi
}

expect /proc/sys/kernel/sched_energy_aware 1
expect "$cpu/cpufreq/schedutil/rate_limit_us" 12000
expect "$cpu/cpufreq/schedutil/down_rate_limit_us" 26000
for first in 0 4; do
	policy=$cpu/cpufreq/policy$first
	domain=$em/cpu$first
	expect "$policy/scaling_governor" schedutil
	if (( first == 0 )); then
		cap=621
		states=12
	else
		cap=1024
		states=16
	fi
	for ((i=first; i<first+4; i++)); do
		expect "$cpu/cpu$i/cpu_capacity" "$cap"
	done
	read -ra opps < "$policy/scaling_available_frequencies"
	[[ ${#opps[@]} == "$states" ]]
	previous=0
	perf=0
	for freq in "${opps[@]}"; do
		state=$domain/ps:$freq
		expect "$state/frequency" "$freq"
		power=$(cat "$state/power")
		current=$(cat "$state/performance")
		(( power > previous && current > perf ))
		previous=$power
		perf=$current
	done
	(( perf == cap ))
	echo "CPU$first capacity $cap, $states increasing energy states"
done

check_irq() {
	local irq
	irq=$(awk -v name="$1" 'index($0, name) {sub(":", "", $1); print $1}' /proc/interrupts)
	[[ $irq =~ ^[0-9]+$ ]]
	expect "/proc/irq/$irq/effective_affinity_list" "$2"
	echo "$1 IRQ $irq on CPU$2"
}

check_irq 10550000.i2c 0
check_irq ufshcd 1
check_irq brcmf_pcie_intr 2
check_irq dwc3 3
grep -Eq '^active=1 hold=0 .* error=0$' "$params/mif_auto"
grep -Eq '^mode=1 ready=1 .* errors=0$' "$params/mif_pressure"
grep -Eq '^khz=.* error=0$' "$params/mif_trial"
grep -Eq '^(0|336000|400000|690000)$' /sys/module/hero_int/parameters/traffic_khz
expect /sys/fs/ext4/sda19/errors_count 0
echo "Full-bus coordination checks passed"
