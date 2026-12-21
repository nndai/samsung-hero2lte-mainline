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
    for stamp, event in re.findall(
            r"^\[\s*([\d.]+)\] hero_mif: (start|verified) ", kernel, re.M):
        when = float(stamp)
        if event == "start":
            pending = when
        elif pending is not None:
            if first - .01 <= pending and when <= last + .01:
                switches.append((pending, when))
            pending = None
    if not switches:
        raise RuntimeError("kernel transition timestamps missing")
    overlap = 0
    for begin, end in switches:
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
