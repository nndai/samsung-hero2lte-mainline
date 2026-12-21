#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check direct I/O coverage across the recorded MIF changes."""
import argparse
from bisect import bisect_right
from pathlib import Path
import re


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mif", type=Path)
    parser.add_argument("ufs", type=Path)
    parser.add_argument("kernel", type=Path)
    args = parser.parse_args()
    mif, ufs, kernel = (p.read_text(encoding="utf-8-sig", errors="replace")
                        for p in (args.mif, args.ufs, args.kernel))
    duration = re.findall(r"^MIF_STRESS_DONE ([\d.]+) ([\d.]+)$", mif, re.M)
    if len(duration) != 1 or "NATIVE_STRESS_COMPLETE" not in mif:
        raise RuntimeError("missing completed MIF stress window")
    first, last = map(float, duration[0])
    if last - first < 600:
        raise RuntimeError("stress window shorter than 10 minutes")
    rows = re.findall(r"^UFS_IO (\d+) ([\d.]+) ([\d.]+) [0-9a-f]{64}$", ufs, re.M)
    final = re.findall(r"^UFS_PASS count=(\d+) elapsed=([\d.]+) sha256=([0-9a-f]{64})$", ufs, re.M)
    if len(final) != 1 or len(rows) != int(final[0][0]):
        raise RuntimeError("incomplete storage integrity observations")
    starts, ends = [], []
    for expected, (index, begin, end) in enumerate(rows, 1):
        begin, end = map(float, (begin, end))
        if int(index) != expected or begin > end or (ends and begin < ends[-1]):
            raise RuntimeError("invalid storage observation order")
        starts.append(begin)
        ends.append(end)
    if starts[0] > first or ends[-1] < last:
        raise RuntimeError("storage worker did not cover the full transition window")
    switches = []
    pending = None
    for start in re.finditer(
            r"^\[\s*([\d.]+)\] hero_mif: (?:start (\d+) ->|verified) (\d+) kHz",
            kernel, re.M):
        when, source, dest = start.groups()
        if source:
            pending = (float(when), int(source), int(dest))
        elif pending is not None and pending[2] == int(dest):
            switches.append((*pending, float(when)))
            pending = None
    levels = (845000, 1014000, 1144000, 1352000, 1539000, 1716000, 1794000)
    cycle = levels + levels[-2::-1]
    expected = list(zip(cycle, cycle[1:])) * 150
    candidates = [i for i, (begin, src, dst, _) in enumerate(switches)
                  if abs(begin - first) < .5 and (src, dst) == expected[0]]
    if len(candidates) != 1:
        raise RuntimeError("could not locate the start of the stress transitions")
    start = candidates[0]
    switches = switches[start:start + len(expected)]
    if [(src, dst) for _, src, dst, _ in switches] != expected:
        raise RuntimeError("incomplete kernel trace for the 150 MIF cycles")
    overlap = 0
    for begin, _, _, end in switches:
        index = bisect_right(ends, begin)
        overlap += index < len(starts) and starts[index] < end
    if not overlap:
        raise RuntimeError("no observed overlap between UFS I/O and a MIF transition")
    errors = re.findall(r"^.*(?:I/O error|Oops:|Kernel panic|soft lockup|hard LOCKUP|"
                        r"ufs.*(?:error|timeout)).*$", kernel, re.M | re.I)
    if errors:
        raise RuntimeError(f"kernel errors during storage stress: {errors[:5]}")
    print(f"PASS duration_s={last-first:.2f} io_mib={len(rows)} "
          f"mif_transitions_traced={len(switches)} transitions_during_io={overlap} "
          f"sha256={final[0][2]}")


if __name__ == "__main__":
    main()
