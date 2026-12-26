#!/usr/bin/env python3
"""Keep a bounded text copy of kernel logs and relevant trace events."""

from pathlib import Path
from collections import deque
import json
import os
import re
import shutil
import subprocess
import sys

def capture(current, boot, runner=subprocess.run):
    """Advance the cursor only after the text copy is durable."""
    state = current.with_suffix(".cursor")
    args = ["journalctl", "-k", "-b", "-o", "json",
            "--output-fields=MESSAGE,PRIORITY", "--no-pager"]
    cursor = None
    try:
        saved = json.loads(state.read_text())
        if saved["boot"] == boot and current.stat().st_size == saved["size"]:
            cursor = saved["cursor"]
    except (FileNotFoundError, ValueError, KeyError, TypeError):
        pass
    opts = {"stdout": subprocess.PIPE, "text": True, "errors": "replace", "timeout": 40}
    if cursor:
        result = runner(args + ["--after-cursor=" + cursor], **opts)
        if result.returncode:
            # An invalidated journal cursor must not block all future updates.
            cursor = None
    if not cursor:
        result = runner(args + ["-n", "10000"], **opts)
    result.check_returncode()
    charge = re.compile(r"^(sec-battery |sec_bat_|max77|\[FG\] |muic_print_reg_)", re.I)
    rows = deque(maxlen=10000)
    last = None
    for line in result.stdout.splitlines():
        entry = json.loads(line)
        last = entry["__CURSOR"]
        priority = int(entry.get("PRIORITY", 6))
        message = entry.get("MESSAGE", "")
        if isinstance(message, list):
            message = bytes(message).decode("utf-8", errors="replace")
        if priority >= 6 and charge.match(message):
            continue
        stamp = int(entry["__MONOTONIC_TIMESTAMP"]) / 1_000_000
        rows.append(f"[{stamp:12.6f}] <{priority}> {message}\n".encode())
    if cursor and last is None:
        return
    # Append the delta. Only rebuild the bounded copy when it grows too large.
    if not cursor or current.stat().st_size + sum(map(len, rows)) > 2 * 1024 * 1024:
        if cursor:
            with current.open("rb") as prev:
                next(prev, None)
                retained = deque(prev, maxlen=10000)
            retained.extend(rows)
            rows = retained
        temp = current.with_suffix(".tmp")
        with temp.open("wb") as output:
            output.write(f"Boot ID {boot}\n".encode())
            output.writelines(rows)
            output.flush()
            os.fsync(output.fileno())
        temp.replace(current)
    elif rows:
        with current.open("ab") as output:
            output.writelines(rows)
            output.flush()
            os.fsync(output.fileno())
    temp = state.with_suffix(".cursor-tmp")
    temp.write_text(json.dumps(dict(boot=boot, size=current.stat().st_size, cursor=last)))
    temp.replace(state)


def main():
    directory = Path("/var/log/ss7e-kernel")
    tracefs = Path("/sys/kernel/tracing")
    boot_id = Path("/proc/sys/kernel/random/boot_id").read_text().strip()
    marker = Path("/run/ss7e-kernel-trace-ready")

    # Reapply when switching between idle and diagnostic profiles.
    cpu_trace = os.environ.get("SS7E_TRACE_CPU") == "1"
    profile = "cpu-trace\n" if cpu_trace else "idle\n"
    previous = marker.read_text() if marker.exists() else ""
    if previous != profile:
        try:
            dyndbg = Path("/proc/dynamic_debug/control")
            if dyndbg.is_file():
                flag = "+p" if cpu_trace else "-p"
                dyndbg.write_text(f"func __target_index {flag}\n")

            if tracefs.joinpath("tracing_on").is_file():
                for event in ("power/cpu_idle", "power/cpu_frequency"):
                    enable = tracefs / "events" / event / "enable"
                    if enable.is_file():
                        enable.write_text("1\n" if cpu_trace else "0\n")
            if not previous and tracefs.joinpath("tracing_on").is_file():
                tracefs.joinpath("trace_clock").write_text("mono\n")
                tracefs.joinpath("buffer_size_kb").write_text("128\n")
                for event in (
                    "pci/pcie_link_event", "pci_controller/pcie_ltssm_state_transition",
                    "brcmfmac/brcmf_err",
                ):
                    enable = tracefs / "events" / event / "enable"
                    if enable.is_file():
                        enable.write_text("1\n")
                broadcom = tracefs / "events/brcmfmac/brcmf_dbg"
                if broadcom.is_dir():
                    # PCIe, connection and firmware events. Exclude packet payload traces.
                    broadcom.joinpath("filter").write_text(
                        "level == 524288 || level == 32768 || level == 1024\n"
                    )
                    broadcom.joinpath("enable").write_text("1\n")
                tracefs.joinpath("tracing_on").write_text("1\n")
        except OSError as error:
            print(f"Kernel trace setup: {error}", file=sys.stderr)
        else:
            marker.write_text(profile)

    current = directory / "kernel.log"
    trace = directory / "trace.log"
    boot_file = directory / "boot-id"
    if boot_file.exists() and boot_file.read_text().strip() != boot_id:
        for path in (current, trace):
            if path.exists():
                path.replace(directory / f"previous-{path.name}")
    boot_file.write_text(boot_id + "\n")

    capture(current, boot_id)

    source = tracefs / "trace"
    if source.is_file():
        temp = trace.with_suffix(".tmp")
        with source.open("rb") as events, temp.open("wb") as output:
            shutil.copyfileobj(events, output)
            output.flush()
            os.fsync(output.fileno())
        temp.replace(trace)


if __name__ == "__main__":
    main()
