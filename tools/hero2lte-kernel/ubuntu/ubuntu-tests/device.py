#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Typed test agent for a locally connected hero2lte. No remote exec API."""
import concurrent.futures
import hashlib
import gzip
import errno
import http.client
import json
import os
import re
import select
import threading
import shutil
import socket
import subprocess
import sys
import tempfile
import time
import uuid
from pathlib import Path
from urllib.parse import urlsplit

BOOT = Path("/proc/sys/kernel/random/boot_id")
UFS = "/dev/sda18"
SD = "/dev/mmcblk0p2"
UFS_ID = "f2f54b79-94ff-41a3-930e-f7705fec25b8"
SD_ID = "bfcd760d-31b9-46a2-b626-553d3086a956"
IMAGE = "ss7e-test-suite:v1"
state = Path("/var/lib/ss7e-test")
notes = []
wire_lock = threading.Lock()


class TestFailure(Exception):
    pass


class TestSkip(Exception):
    pass


def send_line(text):
    with wire_lock:
        print(text, flush=True)


def follow_kernel(stop):
    try:
        fd = os.open("/dev/kmsg", os.O_RDONLY | os.O_NONBLOCK)
    except OSError:
        return
    try:
        os.lseek(fd, 0, os.SEEK_END)
        while not stop.is_set():
            if not select.select([fd], [], [], .5)[0]:
                continue
            try:
                row = os.read(fd, 65536).decode(errors="replace").strip()
            except OSError as e:
                if e.errno in (errno.EAGAIN, errno.EPIPE):
                    continue
                return
            if re.search(r"panic|oops|lockup|brcmfmac|PCIe Wi-Fi|ufs|I/O error|watchdog", row, re.I):
                for line in row.splitlines():
                    send_line("@SS7E KMSG " + line)
    finally:
        os.close(fd)


def require(ok, message):
    if not ok:
        raise TestFailure(message)


def read(path):
    return Path(path).read_text().strip()


def run(*args, timeout=15, check=True):
    p = subprocess.run(args, capture_output=True, text=True, errors="replace", timeout=timeout)
    notes.append(dict(argv=args, rc=p.returncode, stdout=p.stdout, stderr=p.stderr))
    if check:
        require(p.returncode == 0, f"{args[0]} exited {p.returncode}: {p.stderr[-350:]}")
    return p


def out(*args, **kwargs):
    return run(*args, **kwargs).stdout.strip()


def wait_until(fn, seconds, why):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        if fn():
            return
        time.sleep(1)
    raise TestFailure(why)


def root_source():
    return out("findmnt", "-n", "-o", "SOURCE", "/")


def require_ufs():
    source = root_source()
    if source == UFS + "[/ss7e-ubuntu2404]":
        return source

    device = Path(os.path.realpath(source)).name
    sysfs = Path("/sys/class/block") / device
    require(device.startswith("dm-") and (sysfs / "dm").is_dir(),
            f"Expected Ubuntu root on UFS, found {source}")
    require(read(sysfs / "dm/name") == "ss7e--ufs-ubuntu" and
            read(sysfs / "dm/uuid").startswith("LVM-"),
            "Unexpected Ubuntu logical volume")
    require({entry.name for entry in (sysfs / "slaves").iterdir()} == {"sda14", "sda18"},
            "Ubuntu logical volume must use SYSTEM and USERDATA")
    for part, label in (("/dev/sda14", "SYSTEM"), (UFS, "USERDATA")):
        require(out("lsblk", "-dn", "-o", "PARTLABEL", part) == label,
                f"Unexpected partition label for {part}")
    return source


def identity(_):
    require("hero2lte" in Path("/sys/firmware/devicetree/base/compatible").read_text(),
            "Wrong device")
    release_info = read("/usr/lib/os-release").splitlines()
    require("ID=ubuntu" in release_info and "VERSION_CODENAME=noble" in release_info,
            "Expected Ubuntu 24.04")
    require(read("/proc/1/comm") == "systemd", "PID 1 is not systemd")
    require_ufs()
    require(read("/etc/ss7e-root-id") == "ss7e-ubuntu2404-v1", "Wrong Ubuntu root marker")
    for dev in ("sda", "sda5", "sda6", "sdb", "sdc"):
        require(read(f"/sys/class/block/{dev}/ro") == "1", f"{dev} must be read-only")
    return {"release": os.uname().release, "root": root_source()}


def ubuntu_services(_):
    root = require_ufs()
    architecture = out("dpkg", "--print-architecture")
    require(architecture == "arm64", f"Unexpected Ubuntu architecture: {architecture}")
    services = {}
    for unit in ("ss7e-wifi.service", "systemd-networkd.service", "docker.service"):
        enabled = out("systemctl", "is-enabled", unit)
        active = out("systemctl", "is-active", unit)
        require(enabled == "enabled" and active == "active", f"{unit}: {enabled}, {active}")
        services[unit] = active
    for path in ("/var/lib/docker", "/var/lib/containerd"):
        require(out("findmnt", "-rn", "-T", path, "-o", "SOURCE") == root,
                f"{path} is outside the Ubuntu UFS root")
    return {"architecture": architecture, "services": services}


def wifi_state(_):
    require("active" == out("systemctl", "is-active", "ss7e-wifi"), "Wi-Fi service down")
    require("active" == out("systemctl", "is-active", "ss7e-wifi-recovery"), "Recovery service down")
    require(out("iw", "dev", "wlp1s0", "link").startswith("Connected"), "Wi-Fi not associated")
    addr = out("ip", "-4", "-o", "addr", "show", "dev", "wlp1s0", "scope", "global")
    require(" inet " in addr and "dynamic" in addr, "No DHCP IPv4 lease")
    require("wlp1s0" in out("ip", "route", "show", "default"), "No Wi-Fi default route")
    with open("/sys/bus/pci/devices/0000:01:00.0/config", "rb") as f:
        pci_id = f.read(4).hex()
    require(pci_id == "e4141544", "BCM4359 endpoint not responding")
    return {"ip": addr.split()[3], "pci_id": pci_id}


def cpu_state(_):
    require(read("/sys/devices/system/cpu/online") == "0-7", "Expected eight online cores")
    ram = int(re.search(r"^MemTotal:\s+(\d+)", read("/proc/meminfo"), re.M)[1])
    require(3_000_000 <= ram <= 4_000_000, f"Unexpected usable RAM {ram} KiB")
    clusters = {}
    for i in (0, 4):
        base = Path(f"/sys/devices/system/cpu/cpufreq/policy{i}")
        require(read(base / "scaling_governor") == "schedutil", f"Policy {i} governor")
        clusters[i] = {k: read(base / k) for k in ("scaling_cur_freq", "scaling_min_freq", "scaling_max_freq")}
    return {"mem_kib": ram, "clusters": clusters, "temperature_mc": temperatures()}


def temperatures():
    temps = {}
    for zone in Path("/sys/class/thermal").glob("thermal_zone*"):
        label = read(zone / "type")
        if label in ("apollo-cpu", "mngs-cpu"):
            temps[label] = int(read(zone / "temp"))
    require(len(temps) == 2 and all(0 < n < 90_000 for n in temps.values()),
            f"Missing sensors or thermal stop: {temps}")
    return temps


def c2_states():
    require_ufs()
    require(read("/sys/devices/system/cpu/online") == "0-7", "Expected all cores online")
    states = []
    for cpu in range(8):
        base = Path(f"/sys/devices/system/cpu/cpu{cpu}/cpuidle")
        deep = base / "state1"
        expected = "apollo-c2" if cpu < 4 else "mongoose-c2"
        require(read(base / "state0/name") == "WFI" and read(deep / "name") == expected,
                f"CPU{cpu} idle topology differs from the trial DTB")
        require(read(deep / "default_status") in ("enabled", "disabled"),
                f"CPU{cpu} has an invalid C2 default")
        states.append(deep)
    return states


def c2_sample(states):
    return [{key: int(read(state / key)) for key in ("time", "usage", "rejected", "disable")}
            for state in states]


def c2_status(_):
    return {"cores": c2_sample(c2_states()), "temperature_mc": temperatures()}


def c2_checkpoint(label):
    text = f"SS7E C2 {label}"
    send_line("@SS7E KMSG " + text)
    if Path("/dev/pmsg0").exists():
        Path("/dev/pmsg0").write_text(text + "\n")


def c2_verify_wake(cpu, expected):
    result = out("taskset", "-c", str(cpu), "sha256sum", "/usr/bin/python3", timeout=5)
    require(result.split()[0] == expected, f"CPU{cpu} checksum mismatch after C2")


def c2_window(states, cpus, seconds):
    def sample_awake():
        # A sleeping CPU posts its entire C2 duration on exit. Read on the
        # measured CPU itself to close that interval at each sample boundary.
        affinity = os.sched_getaffinity(0)
        readings = {}
        try:
            for cpu in cpus:
                os.sched_setaffinity(0, {cpu})
                row = c2_sample([states[cpu]])[0]
                require(row["disable"] == 0, f"CPU{cpu} C2 disabled")
                readings[cpu] = (time.monotonic_ns(), row)
        finally:
            os.sched_setaffinity(0, affinity)
        return readings

    before = sample_awake()
    time.sleep(seconds)
    after = sample_awake()
    rows = {}
    for cpu in cpus:
        start_ns, initial = before[cpu]
        end_ns, final = after[cpu]
        delta = {k: final[k] - initial[k] for k in ("time", "usage", "rejected")}
        delta["elapsed_us"] = (end_ns - start_ns) // 1000
        delta["percent"] = round(100 * delta["time"] / delta["elapsed_us"], 2)
        rows[cpu] = delta
        require(delta["time"] <= delta["elapsed_us"], f"CPU{cpu} invalid C2 time: {delta}")
        require(delta["time"] > 0 and delta["usage"] > 0, f"CPU{cpu} no C2 returns: {delta}")
    return rows


def c2_residency(_):
    states = c2_states()
    start = temperatures()
    cores = c2_window(states, range(8), 60)
    return {"cores": cores, "start_mc": start, "end_mc": temperatures()}


def c2_test(mode):
    states = c2_states()
    require(all(read(s / "disable") == "1" for s in states), "C2 already enabled")
    require(shutil.which("taskset"), "Missing taskset")
    expected = out("sha256sum", "/usr/bin/python3").split()[0]
    kernel_health(None)
    result = {"start_mc": temperatures()}
    keep = False
    try:
        if mode == "single":
            result["cores"] = {}
            for cpu in (4, 5, 6, 7, 0, 1, 2, 3):
                c2_checkpoint(f"enter CPU{cpu}")
                switch = states[cpu] / "disable"
                switch.write_text("0")
                row = c2_window(states, [cpu], 3)[cpu]
                c2_verify_wake(cpu, expected)
                switch.write_text("1")
                result["cores"][cpu] = row
                c2_checkpoint(f"awake CPU{cpu} {row}")
        else:
            c2_checkpoint("enter all")
            for state in states:
                (state / "disable").write_text("0")
            result["cores"] = c2_window(states, range(8), 60)
            for cpu in range(8):
                c2_verify_wake(cpu, expected)
            c2_checkpoint("all awake")
            result["wifi"] = wifi_state(None)
            result["usb"] = usb_gadget(None)
            require_ufs()
        result["end_mc"] = temperatures()
        require(read("/sys/devices/system/cpu/online") == "0-7", "CPU went offline")
        kernel_health(None)
        keep = mode == "enable"
        result["enabled_until_reboot"] = keep
        return result
    finally:
        if not keep:
            for state in states:
                (state / "disable").write_text("1")


def c2_disable(_):
    for state in c2_states():
        (state / "disable").write_text("1")
    return c2_status(None)


# Stock-style 7.3 trips and the earlier 70 C profile.
CPU_THERMAL_TRIPS = {
    "apollo-cpu": ((76000, 81000, 86000, 91000, 96000), (60000, 63000, 65000, 67000, 69000)),
    "mngs-cpu": ((76000, 81000, 86000), (60000, 64000, 68000)),
}


def thermal_policy(_):
    zones = {}
    for zone in Path("/sys/class/thermal").glob("thermal_zone*"):
        label = read(zone / "type")
        if label not in ("apollo-cpu", "mngs-cpu"):
            continue
        trips = []
        for path in sorted(zone.glob("trip_point_*_temp")):
            base = str(path)[:-4]
            trips.append({"type": read(base + "type"), "mc": int(read(path)),
                          "hyst_mc": int(read(base + "hyst"))})
        zones[label] = {"policy": read(zone / "policy"), "trips": trips}
    notes.append({"thermal_zones": zones})
    for name in ("apollo-cpu", "mngs-cpu"):
        require(name in zones and zones[name]["policy"] == "step_wise", f"{name} policy")
        trips = zones[name]["trips"]
        passive = [t for t in trips if t["type"] == "passive"]
        levels = [t["mc"] for t in passive]
        require(tuple(levels) in CPU_THERMAL_TRIPS[name],
                f"{name} unexpected cooling steps: {levels}")
        require(all(t["hyst_mc"] == 3000 for t in passive), f"{name} hysteresis")
        require(any(t["type"] == "critical" and t["mc"] == 105000 for t in trips),
                f"{name} critical trip")
    return zones


def cpu_limits():
    base = Path("/sys/devices/system/cpu/cpufreq")
    return [int(read(base / f"policy{i}/scaling_max_freq")) for i in (0, 4)]


def thermal_load(_):
    cpu_state(None)
    zones = thermal_policy(None)
    first_trip = {name: min(t["mc"] for t in zone["trips"] if t["type"] == "passive")
                  for name, zone in zones.items()}
    samples = []
    workers = []
    before = cpu_limits()
    start = time.monotonic()
    try:
        # Bound each child even if the serial agent exits mid-test.
        for _ in range(8):
            workers.append(subprocess.Popen(
                ["/usr/bin/busybox", "timeout", "110", "/usr/bin/busybox",
                 "sha256sum", "/dev/zero"], stdout=subprocess.DEVNULL, start_new_session=True))
        previous = core_counters({})
        while time.monotonic() - start < 90:
            time.sleep(.5)
            require(all(p.poll() is None for p in workers), "Worker stopped early")
            previous = core_counters(previous)
            require(len(previous) == 8, "A CPU went offline")
            sample = {"t": round(time.monotonic() - start, 2), "mc": temperatures(),
                      "max_khz": cpu_limits(), "khz": [v["khz"] for v in previous.values()],
                      "busy_pct": [v["busy_pct"] for v in previous.values()]}
            samples.append(sample)
            send_line("@SS7E PROGRESS cpu.thermal " + json.dumps(sample))
            require(max(sample["mc"].values()) < 85000, "Thermal test stopped at 85 C")
    finally:
        for worker in workers:
            worker.kill()
        for worker in workers:
            worker.wait()
        notes.append({"before_khz": before, "thermal_samples": samples})
    steady = [s for s in samples if s["t"] >= 30]
    require(len(steady) >= 60, "Insufficient data in the last minute")
    peaks = sorted(max(s["mc"].values()) for s in steady)
    p95 = peaks[(95 * len(peaks) - 1) // 100]
    busy = [sum(s["busy_pct"][i] or 0 for s in steady) / len(steady) for i in range(8)]
    minimum = [min(s["max_khz"][i] for s in samples) for i in (0, 1)]
    restored = []
    for _ in range(30):
        time.sleep(1)
        restored.append({"max_khz": cpu_limits(), "mc": temperatures()})
        if restored[-1]["max_khz"] == [1586000, 2288000]:
            break
    summary = {"steady_p95_mc": p95, "steady_peak_mc": peaks[-1],
               "peak_mc": max(max(s["mc"].values()) for s in samples),
               "mean_busy_pct": [round(x, 1) for x in busy], "min_caps_khz": minimum,
               "recovery": restored}
    notes.append({"thermal_result": summary})
    require(min(busy) >= 85, "Expected sustained load on every core")
    if max(first_trip.values()) == 60000:
        require(p95 <= 70000, f"Steady p95 exceeded 70 C: {p95} mC")
    for i, cluster in enumerate(("apollo-cpu", "mngs-cpu")):
        if max(s["mc"][cluster] for s in samples) >= first_trip[cluster]:
            require(minimum[i] < [1586000, 2288000][i], f"{cluster} failed to throttle")
            require(restored[-1]["max_khz"][i] > minimum[i], f"{cluster} cap did not recover")
    return summary


def display(_):
    require("tty0" in read("/sys/class/tty/console/active").split(), "tty0 console missing")
    require(read("/sys/class/graphics/fb0/virtual_size") == "1440,2560", "Unexpected framebuffer")
    require("fbcon=font:TER16x32" in read("/proc/cmdline"), "Unexpected console font")
    require(run("systemctl", "is-active", "getty@tty1", check=False).stdout.strip() != "active",
            "Login prompt is occupying the OLED")
    require("s6sa552" not in read("/proc/bus/input/devices").lower(), "Touch driver active")
    require(re.search(r"DECON handoff: .*frames=[1-9]\d*", out("dmesg", "--color=never")),
            "No DECON scanout evidence")
    return {"framebuffer": "1440x2560", "font": "16x32", "visual_confirmation": "manual"}


def headless_display(_):
    panel = Path("/sys/bus/platform/drivers/hero2lte-panel/13960000.panel-handoff")
    require(out("systemctl", "is-active", "ss7e-oled-idle.service") == "active",
            "Headless service inactive")
    frame = read(panel / "frame_id")
    for _ in range(2):
        time.sleep(1)
        require(read(panel / "pipeline_idle") == "1 0", "DECON is still running")
        require(read(panel / "dsim_ulps") == "1 15", "DSIM is not in ULPS")
        require(read(panel / "frame_id") == frame, "Frame counter advanced")
    return {"decon_run": 0, "dsim_ulps": "1 15", "frame": int(frame)}


def pstore(_):
    require(Path("/dev/pmsg0").is_char_device(), "Missing pmsg device")
    require(int(read("/sys/module/ramoops/parameters/record_size")) >= 16384, "Panic record too small")
    require("pstore" in out("findmnt", "-n", "-o", "FSTYPE", "/sys/fs/pstore"), "pstore not mounted")
    names = sorted(p.name for p in Path("/sys/fs/pstore").iterdir())
    require(not any(n.startswith("dmesg-ramoops") for n in names), "Unreviewed panic records present")
    return {"records": names, "record_size": int(read("/sys/module/ramoops/parameters/record_size")),
            "root": root_source()}


def file_probe(directory, size=4 << 20):
    require(Path(directory).is_dir(), "Probe directory not present")
    with tempfile.NamedTemporaryFile(prefix=".ss7e-test-", dir=directory) as f:
        payload = os.urandom(size)
        f.write(payload)
        f.flush()
        os.fsync(f.fileno())
        os.posix_fadvise(f.fileno(), 0, size, os.POSIX_FADV_DONTNEED)
        with open(f.name, "rb") as saved:
            require(hashlib.file_digest(saved, "sha256").digest() == hashlib.sha256(payload).digest(),
                    "Readback SHA-256 mismatch")
    return size


def require_ufs_write_path():
    root = require_ufs()
    if root == UFS + "[/ss7e-ubuntu2404]":
        require(out("blkid", "-s", "UUID", "-o", "value", UFS) == UFS_ID, "Unexpected USERDATA UUID")
    require(out("findmnt", "-rn", "-T", "/var/tmp", "-o", "SOURCE") == root,
            "Write probe is outside the Ubuntu UFS root")
    return root


def ufs_write(_):
    root = require_ufs_write_path()
    return {"bytes": file_probe("/var/tmp"), "readback": "sha256", "root": root}


def trim_state(_):
    require_ufs()
    maximum = int(read("/sys/class/block/sda/queue/discard_max_bytes"))
    timer = out("systemctl", "is-enabled", "fstrim.timer", check=False)
    require(maximum == 0 or timer == "enabled", "UFS supports discard but fstrim.timer is disabled")
    return {"discard_max_bytes": maximum, "fstrim_timer": timer}


def sd_write(_):
    require(out("blkid", "-s", "UUID", "-o", "value", SD) == SD_ID, "Unexpected SS7E_DATA UUID")
    require(out("blkid", "-s", "LABEL", "-o", "value", SD) == "SS7E_DATA", "Unexpected microSD label")
    require(read("/sys/class/block/mmcblk0/device/type") == "SD", "Unexpected microSD device type")
    require(run("findmnt", "-rn", "-S", SD, check=False).returncode == 1, "SS7E_DATA already mounted")
    with tempfile.TemporaryDirectory(prefix="ss7e-sd-", dir="/run") as d:
        run("mount", "-t", "ext4", "-o", "rw,nodiscard", SD, d)
        try:
            size = file_probe(d)
        finally:
            run("umount", d)
    return {"bytes": size, "target": "SS7E_DATA"}


def docker_ready(_):
    info = out("docker", "info", "--format",
               "{{.Driver}} {{.CgroupVersion}} {{.CgroupDriver}}")
    driver, version, manager = info.split()
    require(driver in ("overlay2", "overlayfs") and (version, manager) == ("2", "systemd"),
            f"Unexpected Docker runtime: {info}")
    release = os.uname().release
    require(Path(f"/lib/modules/{release}/modules.dep").is_file(), "Matching module tree missing")
    vermagic = out("modinfo", "-F", "vermagic", "xt_nat")
    require(vermagic.startswith(release + " "), "xt_nat vermagic differs")
    require(run("modprobe", "xt_nat").returncode == 0, "xt_nat load failed")
    if run("docker", "image", "inspect", IMAGE, check=False).returncode:
        with tempfile.TemporaryDirectory(prefix="ss7e-image-", dir="/run") as d:
            p = Path(d)
            (p / "bin").mkdir()
            shutil.copy2("/usr/bin/busybox", p / "bin/busybox")
            (p / "memory.awk").write_text(
                'BEGIN {\n'
                '  x = "0123456789abcdef"\n'
                '  while (length(x) < 65536) x = x x\n'
                '  for (i = 0; i < count; i++) a[i] = x i\n'
                '  print "ALLOCATED"; fflush()\n'
                '  while (spin) n++\n'
                '}\n'
            )
            run("tar", "-C", d, "-cf", str(p / "root.tar"), "bin", "memory.awk")
            run("docker", "import", str(p / "root.tar"), IMAGE, timeout=45)
    require(out("docker", "run", "--rm", "--network", "none", IMAGE,
                "/bin/busybox", "uname", "-m", timeout=25) == "aarch64",
            "Container did not run")
    return {"storage": driver, "cgroup": 2, "vermagic": vermagic}


def zram(_):
    states = read("/sys/power/state").split()
    require("disk" not in states, "Native RAM-only swap profile has hibernation enabled")
    require(re.search(r"^/dev/zram0\s", read("/proc/swaps"), re.M), "zram swap inactive")
    require("[lz4]" in read("/sys/block/zram0/comp_algorithm"), "Wrong zram compressor")
    size = int(read("/sys/block/zram0/disksize"))
    mm = read("/sys/block/zram0/mm_stat").split()
    require(0 < size <= 512 << 20 and 0 < int(mm[3]) <= 256 << 20, "zram bounds invalid")
    return {"logical_bytes": size, "physical_limit_bytes": int(mm[3]), "sleep_states": states}


def container_rm(name):
    run("docker", "rm", "-f", name, check=False, timeout=15)


def docker_limits(_):
    zram(None)
    name = "ss7e-test-" + uuid.uuid4().hex[:12]
    fields = ("cpu.max", "cpu.stat", "memory.max", "memory.swap.max", "memory.swap.current")
    try:
        run("docker", "run", "-d", "--name", name, "--network", "none", "--cpus=.5",
            "--memory=64m", "--memory-swap=160m", IMAGE, "/bin/busybox",
            "awk", "-v", "count=1550", "-v", "spin=1", "-f", "/memory.awk", timeout=25)
        wait_until(lambda: "ALLOCATED" in out("docker", "logs", name), 30, "Allocation timed out")
        time.sleep(2)
        result = {k: out("docker", "exec", name, "/bin/busybox", "cat", f"/sys/fs/cgroup/{k}")
                  for k in fields}
        require(result["cpu.max"] == "50000 100000", "Wrong CPU quota")
        require(int(dict(l.split() for l in result["cpu.stat"].splitlines())["nr_throttled"]) > 0,
                "CPU quota did not throttle")
        require(int(result["memory.max"]) == 64 << 20, "Wrong RAM ceiling")
        require(int(result["memory.swap.max"]) == 96 << 20, "Wrong swap ceiling")
        require(0 < int(result["memory.swap.current"]) <= 96 << 20, "No measured swap usage")
    finally:
        container_rm(name)
    return result


def docker_oom(_):
    name = "ss7e-test-" + uuid.uuid4().hex[:12]
    try:
        p = run("docker", "run", "--name", name, "--network", "none", "--memory=64m",
                "--memory-swap=80m", IMAGE, "/bin/busybox", "awk",
                "-v", "count=2300", "-f", "/memory.awk",
                check=False, timeout=45)
        require(p.returncode == 137 and out("docker", "inspect", "-f", "{{.State.OOMKilled}}", name) == "true",
                "Expected cgroup OOM at the combined limit")
    finally:
        container_rm(name)
    return {"exit": 137, "oom_killed": True}


def endpoint(a):
    url = urlsplit(a["url"])
    require(url.scheme == "http" and re.fullmatch(r"[0-9.]+", url.hostname or "")
            and url.port and re.fullmatch(r"/[a-f0-9]{32}", url.path), "Invalid test endpoint")
    return a["url"]


def transfer(a, container=False, directory="/run", expand=False, streams=1):
    url = endpoint(a)
    cmd = (["docker", "run", "--rm", IMAGE, "/bin/busybox"] if container else ["/usr/bin/busybox"])
    start = time.monotonic()
    with tempfile.TemporaryFile(dir=directory) as f:
        deadline = 30 + 2 * streams * ((a["size"] + (1 << 20) - 1) >> 20)
        try:
            p = subprocess.run(cmd + ["wget", "-q", "-T", "16", "-O", "-", url],
                               stdout=f, stderr=subprocess.PIPE, timeout=deadline)
            rc, detail = p.returncode, p.stderr.decode(errors="replace")
        except subprocess.TimeoutExpired:
            rc, detail = 124, f"Transfer exceeded {deadline} seconds"
        size = f.tell()
        if expand:
            f.flush()
            os.fsync(f.fileno())
            os.posix_fadvise(f.fileno(), 0, size, os.POSIX_FADV_DONTNEED)
        f.seek(0)
        sha = hashlib.file_digest(f, "sha256").hexdigest()
        if expand and rc == 0:
            require(sha == a["sha"], "UFS download SHA-256 mismatch")
            send_line("@SS7E PROGRESS wifi.ufs download verified, checking offline gzip")
            f.seek(0)
            with gzip.GzipFile(fileobj=f) as source:
                require(hashlib.file_digest(source, "sha256").hexdigest() == a["expanded_sha"],
                        "Offline decompression SHA-256 mismatch")
    return dict(bytes=size, sha256=sha, seconds=round(time.monotonic()-start, 3),
                rc=rc, stderr=detail)


def network_transfers(a, count, container=False):
    def one(_):
        return transfer(a, container, streams=count)
    with concurrent.futures.ThreadPoolExecutor(max_workers=count) as pool:
        rows = list(pool.map(one, range(count)))
    notes.append({"transfers": rows})
    require(all(r["rc"] == 0 and r["bytes"] == a["size"] and r.get("sha256") == a["sha"]
                for r in rows), f"{count} transfers did not all finish with matching SHA-256")
    return {"transfers": rows}


def tx_burst(a):
    wifi = wifi_state(None)
    url = urlsplit(endpoint(a))
    before = out("dmesg", "--color=never")

    def upload(priority):
        payload = os.urandom(65536)
        conn = http.client.HTTPConnection(url.hostname, url.port, timeout=12)
        try:
            conn.connect()
            conn.sock.setsockopt(socket.IPPROTO_IP, socket.IP_TOS, priority << 5)
            conn.request("POST", url.path, body=payload)
            response = conn.getresponse()
            require(response.status == 200 and response.read(65).decode() ==
                    hashlib.sha256(payload).hexdigest(), f"TX priority {priority}: bad digest")
            return len(payload)
        finally:
            conn.close()

    with concurrent.futures.ThreadPoolExecutor(max_workers=8) as pool:
        sent = sum(pool.map(upload, list(range(8)) * 2))
    after = out("dmesg", "--color=never")
    pattern = WIFI_FAILURES
    previous = set(line for line in before.splitlines() if re.search(pattern, line, re.I))
    errors = [line for line in after.splitlines() if line not in previous and re.search(pattern, line, re.I)]
    require(not errors, f"New TX ring warnings: {errors[-2:]}")
    require(wifi_state(None) == wifi, "Wi-Fi lease or endpoint changed")
    return {"bytes_sent": sent, "requests": 16, "prior_warnings": len(previous)}


def ufs_download(a):
    require_ufs_write_path()
    result = transfer(a, directory="/var/tmp", expand=True)
    notes.append(result)
    require(result["rc"] == 0 and result["bytes"] == a["size"], "UFS download incomplete")
    return result


def churn(network):
    start = time.monotonic()
    for n in range(30):
        out("docker", "run", "--rm", "--network", network, IMAGE,
            "/bin/busybox", "true", timeout=15)
        if (n + 1) % 5 == 0:
            send_line(f"@SS7E PROGRESS docker.churn.{network} {n + 1}/30")
    return {"network": network, "cycles": 30, "seconds": round(time.monotonic() - start, 2)}


def pull_image(image):
    args = ["docker", "pull", image]
    lines = []
    with subprocess.Popen(args, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                          text=True, errors="replace", bufsize=1) as process:
        def consume():
            for row in process.stdout:
                lines.append(row)
                send_line("@SS7E PROGRESS docker.pull " + row.rstrip())

        reader = threading.Thread(target=consume, daemon=True)
        reader.start()
        try:
            rc = process.wait(timeout=165)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()
            rc = 124
        reader.join(timeout=3)
    output = "".join(lines)
    notes.append({"argv": args, "rc": rc, "stdout": output})
    require(rc == 0, f"docker pull exited {rc}")
    return output


def image_pull(a):
    name = a["image"]
    require(name in ("alpine:3.20", "python:3.12-slim", "python:3.12", "node:22-bookworm",
                     "postgres:16"), "Unsupported regression-test image")
    image = "docker.io/library/" + name
    output = pull_image(image)
    require("Digest: sha256:" in output, "Docker did not report an image digest")
    fresh = "Downloaded newer image" in output
    if not fresh:
        raise TestSkip("Image already cached. Remove this test tag when safe to retest layer downloads.")
    return {"image": image, "downloaded": True}


def internet(_):
    dns = out("docker", "run", "--rm", IMAGE, "/bin/busybox", "nslookup", "deb.debian.org",
              timeout=25)
    require("Address" in dns, "Container DNS returned no address")
    run("docker", "run", "--rm", IMAGE, "/bin/busybox", "wget", "-q", "-T", "12", "-O", "/dev/null",
        "http://deb.debian.org/debian/dists/trixie/Release.gpg", timeout=30)
    return {"dns": "ok", "http": "ok"}


def core_counters(previous):
    counters = {}
    for row in read("/proc/stat").splitlines():
        name, *fields = row.split()
        if re.fullmatch(r"cpu[0-7]", name):
            freq = f"/sys/devices/system/cpu/{name}/cpufreq/scaling_cur_freq"
            ticks = list(map(int, fields[:8]))
            row = {"jiffies": ticks, "khz": int(read(freq))}
            if name in previous:
                old = previous[name]["jiffies"]
                total = sum(ticks) - sum(old)
                idle = sum(ticks[3:5]) - sum(old[3:5])
                row["busy_pct"] = round(100 * (total - idle) / total, 1) if total > 0 else None
            counters[name] = row
    return counters


INTERNET_ARTIFACT = {
    "url": "https://nodejs.org/dist/v22.14.0/node-v22.14.0-linux-arm64.tar.xz",
    "bytes": 28636440,
    "sha256": "08bfbf538bad0e8cbb0269f0173cca28d705874a67a22f60b57d99dc99e30050",
}
CURL_IMAGE = "curlimages/curl:8.12.1"


def internet_transfer(directory, started):
    path = directory / "artifact"
    size = INTERNET_ARTIFACT["bytes"]
    name = "ss7e-download-" + uuid.uuid4().hex[:12]
    args = ["docker", "run", "--rm", "--pull=never", "--name", name, "--network", "bridge",
            "--user", "0:0", "--cap-drop", "ALL", "--read-only",
            "--mount", f"type=bind,src={directory},dst=/download",
            CURL_IMAGE, "--fail", "--location", "--proto", "=https", "--proto-redir", "=https",
            "--connect-timeout", "20", "--max-time", "150", "--max-filesize", str(size),
            "--silent", "--show-error", "--write-out",
            "HTTP %{http_code} bytes=%{size_download} seconds=%{time_total}\n",
            "--output", "/download/artifact", INTERNET_ARTIFACT["url"]]
    begin = time.monotonic()
    first_byte = None
    last_report = 0
    result = {"source": INTERNET_ARTIFACT, "rc": None}
    try:
        with subprocess.Popen(args, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True) as process:
            while process.poll() is None and time.monotonic() - begin < 170:
                received = path.stat().st_size if path.exists() else 0
                if received and first_byte is None:
                    first_byte = time.monotonic()
                    started.set()
                if received - last_report >= 4 << 20:
                    send_line(f"@SS7E PROGRESS load.internet bytes={received}/{size}")
                    last_report = received
                time.sleep(.1)
            finished = time.monotonic()
            if process.poll() is None:
                process.kill()
            stdout, stderr = process.communicate(timeout=10)
            result.update(rc=process.returncode, stdout=stdout, stderr=stderr,
                          seconds=round(finished - begin, 3))
        if path.is_file():
            with path.open("rb") as stream:
                os.fsync(stream.fileno())
                result.update(bytes=path.stat().st_size,
                              sha256=hashlib.file_digest(stream, "sha256").hexdigest())
        require(result["rc"] == 0, f"Internet curl exited {result['rc']}: {stderr[-300:]}")
        require(result.get("bytes") == size and result.get("sha256") == INTERNET_ARTIFACT["sha256"],
                f"Internet artifact size or SHA-256 mismatch: {result}")
        require(first_byte is not None, "No download progress was observed")
        return result, first_byte, finished
    finally:
        notes.append({"internet_transfer": result})
        if result["rc"] != 0:
            container_rm(name)


def stress(a, external=False):
    require_ufs_write_path()
    if external:
        wifi_state(None)
        if run("docker", "image", "inspect", CURL_IMAGE, check=False).returncode:
            run("docker", "pull", CURL_IMAGE, timeout=90)
    name = "ss7e-test-" + uuid.uuid4().hex[:12]
    start = time.monotonic()
    samples = []
    with tempfile.TemporaryDirectory(prefix="ss7e-jobs-", dir="/run") as jobs, \
            tempfile.TemporaryDirectory(prefix="ss7e-download-", dir="/var/tmp" if external else "/run") as download:
        (Path(jobs) / "jobs").write_text("/dev/zero\n" * 8)
        return stress_workers(a, name, start, samples, jobs, Path(download), external)


def stress_without_c2(a):
    states = c2_states()
    original = [read(state / "disable") for state in states]
    require(all(value == "0" for value in original), "Expected C2 enabled for comparison")
    before = set(out("dmesg", "--color=never").splitlines())
    try:
        for state in states:
            (state / "disable").write_text("1")
        return stress(a)
    finally:
        for state, value in zip(states, original):
            (state / "disable").write_text(value)
        notes.append({"new_wifi_errors": [
            line for line in out("dmesg", "--color=never").splitlines()
            if line not in before and re.search(WIFI_FAILURES, line, re.I)
        ]})


def stress_workers(a, name, start, samples, jobs, download, external):
    try:
        run("docker", "run", "-d", "--network", "none", "--log-driver", "none", "--name", name,
            "--mount", f"type=bind,src={jobs},dst=/test,readonly", IMAGE,
            "/bin/busybox", "xargs", "-a", "/test/jobs", "-n", "1", "-P", "8",
            "/bin/busybox", "sha256sum", timeout=45)
        previous = core_counters({})
        with concurrent.futures.ThreadPoolExecutor(max_workers=2) as pool:
            download_started = threading.Event()
            net = (pool.submit(internet_transfer, download, download_started) if external
                   else pool.submit(network_transfers, a, 4, True))
            def storage():
                if external:
                    while not download_started.wait(.25):
                        if net.done():
                            net.result()
                            raise TestFailure("Internet transfer finished without observed progress")
                writes = []
                for _ in range(8):
                    before = time.monotonic()
                    size = file_probe("/var/tmp", 8 << 20)
                    writes.append((before, time.monotonic(), size))
                return writes
            disk = pool.submit(storage)
            for _ in range(18):
                temperatures()
                running = out("docker", "inspect", "-f", "{{.State.Running}}", name)
                require(running == "true", "Load container exited")
                pct = out("docker", "stats", "--no-stream", "--format", "{{.CPUPerc}}", name)
                previous = core_counters(previous)
                samples.append({"cpu": sum(float(s.rstrip("%")) for s in pct.splitlines()),
                                "temperature_mc": temperatures(), "cores": previous})
                case = "load.internet" if external else "load.combined"
                send_line(f"@SS7E PROGRESS {case} " + json.dumps(samples[-1]))
                time.sleep(3)
            writes = disk.result()
            net_result = net.result()
        if external:
            transfer, first_byte, finished = net_result
            overlapping = sum(1 for before, after, _ in writes if before < finished and after > first_byte)
            require(overlapping > 0, "No UFS write overlapped Internet transfer")
            net_result = {"internet_transfer": transfer, "overlapping_ufs_writes": overlapping}
        require(max(s["cpu"] for s in samples) >= 650, "Load did not fill eight cores")
        return {"seconds": round(time.monotonic()-start, 2), "samples": samples,
                "disk_bytes": sum(size for _, _, size in writes), **net_result}
    finally:
        notes.append({"stress_samples": samples})
        container_rm(name)


def collect(_):
    for p in sorted([*Path("/sys/fs/pstore").glob("*"), *Path("/var/lib/systemd/pstore").glob("*")]):
        if p.is_file():
            notes.append({"pstore": str(p), "data": p.read_text(errors="replace")[:65536]})
    run("dmesg", "--color=never", check=False)
    run("journalctl", "--list-boots", "--no-pager", check=False)
    run("journalctl", "-b", "-1", "-k", "--no-pager", "-n", "120", check=False, timeout=15)
    run("journalctl", "-b", "--no-pager", "-n", "250", check=False, timeout=25)
    run("journalctl", "-b", "-u", "docker", "-u", "ss7e-wifi-pcie", "-u", "ss7e-wifi",
        "-u", "ss7e-wifi-recovery", "-u", "systemd-networkd", "--no-pager", check=False, timeout=25)
    watchdog = Path("/sys/class/watchdog/watchdog0/bootstatus")
    return {"boot": read(BOOT), "cmdline": read("/proc/cmdline"),
            "watchdog_bootstatus": read(watchdog) if watchdog.exists() else None}


def dvfs_health(_):
    log = out("dmesg", "--color=never")
    events = [line for line in log.splitlines() if
              "CPU DVFS fault" in line or "Failed to change cpu frequency:" in line]
    notes.append({"dvfs_error_count": len(events), "first_errors": events[:6]})
    require(not events, f"{len(events)} DVFS errors since boot. First: {events[:2]}")
    return {"dvfs_error_count": 0}


def usb_gadget(_):
    service = "ss7e-usb-console.service"
    info = out("systemctl", "show", service, "-p", "MainPID", "-p", "ActiveState",
               "-p", "ExecMainStartTimestampMonotonic")
    fields = dict(line.split("=", 1) for line in info.splitlines())
    udcs = {udc.name: read(udc / "state") for udc in Path("/sys/class/udc").iterdir()}
    uptime = float(read("/proc/uptime").split()[0])
    require(fields.get("ActiveState") == "active" and "configured" in udcs.values(),
            f"Expected active USB console and configured UDC: {fields}, {udcs}")
    return {"uptime_s": uptime, "service_start_s": int(fields["ExecMainStartTimestampMonotonic"]) / 1e6,
            "service_pid": int(fields["MainPID"]), "udc_states": udcs}


def mngs_cycle(_):
    require_ufs()
    dvfs_health(None)
    policy = Path("/sys/devices/system/cpu/cpufreq/policy4")
    governor = policy / "scaling_governor"
    requested = policy / "scaling_setspeed"
    current = policy / "scaling_cur_freq"
    rate_high, rate_low = 1456000, 1040000
    original = read(governor)
    allowed = read(policy / "scaling_available_frequencies").split()
    if "userspace" not in read(policy / "scaling_available_governors").split():
        raise TestSkip("The userspace governor is unavailable")
    require(all(str(rate) in allowed for rate in (rate_high, rate_low)),
            "Expected Mongoose frequencies are unavailable")
    if int(read(policy / "scaling_max_freq")) < rate_high:
        raise TestSkip("The current cap is below the higher test frequency")
    samples = []
    try:
        governor.write_text("userspace\n")
        for cycle in range(24):
            for target in (rate_high, rate_low):
                cap = int(read(policy / "scaling_max_freq"))
                if cap < target:
                    raise TestSkip(f"Mongoose cap fell to {cap} kHz")
                sample = {"cycle": cycle + 1, "from_khz": int(read(current)),
                          "target_khz": target, "temperature_mc": temperatures()}
                samples.append(sample)
                try:
                    requested.write_text(f"{target}\n")
                finally:
                    sample["reported_khz"] = int(read(current))
                    send_line("@SS7E PROGRESS cpu.dvfs-cycle " + json.dumps(sample))
                if sample["reported_khz"] != target and int(read(policy / "scaling_max_freq")) < target:
                    raise TestSkip("Thermal cap changed during the request")
                require(sample["reported_khz"] == target, f"Mongoose did not reach {target} kHz")
                time.sleep(.1)
    finally:
        notes.append({"mngs_cycles": samples})
        governor.write_text(original + "\n")
    dvfs_health(None)
    return {"cycles": 24, "samples": samples}


WIFI_FAILURES = (r"invalid (?:TCM|DMA) index|Flowring creation failed|"
                 r"PCIe endpoint mailbox is unavailable|timed out waiting for txstatus")


def kernel_health(_):
    log = out("dmesg", "--color=never")
    serious = [l for l in log.splitlines() if re.search(
        r"Kernel panic|Internal error: Oops|soft lockup|hard LOCKUP|I/O error|"
        r"CPU DVFS fault|Failed to change cpu frequency:|rcu: .*detected stalls|"
        + WIFI_FAILURES, l, re.I)]
    boot = read(BOOT)
    notes.append({"boot_id": boot, "kernel_errors": serious})
    require(not serious, f"Kernel error detected: {serious[-3:]}")
    return {"panic": False}


def docker_publish(a):
    name = "ss7e-test-" + uuid.uuid4().hex[:12]
    token = a["token"]
    require(re.fullmatch("[a-f0-9]{32}", token), "Invalid publish token")
    bind = wifi_state(None)["ip"].split("/")[0]
    with tempfile.TemporaryDirectory(prefix="ss7e-http-", dir="/run") as d:
        (Path(d) / "index.html").write_text(token)
        try:
            run("docker", "run", "-d", "--name", name, "-p", f"{bind}:18080:8080",
                "--mount", f"type=bind,src={d},dst=/www,readonly", IMAGE,
                "/bin/busybox", "httpd", "-f", "-p", "8080", "-h", "/www", timeout=25)
            time.sleep(12)
            require(out("docker", "inspect", "-f", "{{.State.Running}}", name) == "true",
                    "Published test container exited")
        finally:
            container_rm(name)
    return {"bind": bind, "port": 18080}


def docker_volume(_):
    volume = "ss7e-test-" + uuid.uuid4().hex[:12]
    token = uuid.uuid4().hex
    run("docker", "volume", "create", volume)
    try:
        bind = ["--mount", f"type=volume,src={volume},dst=/data"]
        with tempfile.TemporaryDirectory(prefix="ss7e-volume-", dir="/run") as d:
            probe = Path(d) / "probe"
            probe.write_text(token)
            run("docker", "run", "--rm", "--network", "none", *bind,
                "--mount", f"type=bind,src={probe},dst=/probe,readonly", IMAGE,
                "/bin/busybox", "cp", "/probe", "/data/probe")
        require(out("docker", "run", "--rm", "--network", "none", *bind, IMAGE,
                    "/bin/busybox", "cat", "/data/probe") == token, "Volume contents differ")
    finally:
        run("docker", "volume", "rm", volume, check=False)
    return {"persisted_between_containers": True}


def docker_volume_prepare(_):
    require_ufs()
    state.mkdir(mode=0o700, exist_ok=True)
    receipt = state / "docker-volume.json"
    require(not receipt.exists(), "A reboot volume probe already exists")
    volume = "ss7e-test-reboot-" + uuid.uuid4().hex
    token = uuid.uuid4().hex
    run("docker", "volume", "create", volume)
    try:
        with tempfile.TemporaryDirectory(prefix="ss7e-volume-", dir="/run") as d:
            probe = Path(d) / "probe"
            probe.write_text(token)
            run("docker", "run", "--rm", "--network", "none", "--mount",
                f"type=volume,src={volume},dst=/data", "--mount",
                f"type=bind,src={probe},dst=/probe,readonly", IMAGE,
                "/bin/busybox", "cp", "/probe", "/data/probe")
        run("sync", "-f", "/var/lib/docker")
        with receipt.open("x") as f:
            json.dump({"volume": volume, "token": token, "boot": read(BOOT)}, f)
        run("sync", "-f", str(state))
    except Exception:
        receipt.unlink(missing_ok=True)
        run("docker", "volume", "rm", volume, check=False)
        raise
    return {"volume": volume}


def docker_volume_reboot(_):
    require_ufs()
    receipt = state / "docker-volume.json"
    if not receipt.is_file():
        raise TestSkip("Run docker.volume.prepare and reboot first")
    probe = json.loads(read(receipt))
    require(probe["boot"] != read(BOOT), "Boot ID did not change")
    volume = probe["volume"]
    require(re.fullmatch(r"ss7e-test-reboot-[a-f0-9]{32}", volume), "Unexpected test volume")
    run("docker", "volume", "inspect", volume)
    require(out("docker", "run", "--rm", "--network", "none", "--mount",
                f"type=volume,src={volume},dst=/data,readonly", IMAGE,
                "/bin/busybox", "cat", "/data/probe") == probe["token"], "Volume data changed")
    run("docker", "volume", "rm", volume)
    receipt.unlink()
    return {"volume": volume, "previous_boot": probe["boot"]}


def sd_boot(_):
    require(root_source() == "overlay", "Root is not microSD overlay")
    require("switch_root to Debian 13 on MMC2" in out("dmesg"), "microSD fallback not observed")
    return {"root": "microSD overlay"}


def bus_recovery(_):
    wifi = wifi_state(None)
    journal = out("journalctl", "-b", "-u", "ss7e-wifi-recovery", "--no-pager")
    reasons = re.findall(r"PCIe Wi-Fi recovery \d+/3 due to (\S+)", journal)
    if not reasons and "endpoint returned ffff:ffff" not in journal:
        raise TestSkip("No endpoint loss on this boot; check AP reconnect separately")
    results = re.findall(r"PCIe Wi-Fi config after recovery: (\S+)", journal)
    require(results and results[-1] == "e4141544", "PCIe did not recover its endpoint")
    return {"config_reads": results, "event_reasons": reasons, **wifi}


def bus_start(_):
    wifi = wifi_state(None)
    entries = out("journalctl", "-b", "-u", "ss7e-wifi-pcie", "--no-pager")
    wifi["retried"] = "Retrying Wi-Fi PCIe" in entries
    require(read("/proc/uptime").split()[0] != "0.00", "Invalid boot uptime")
    return wifi


def boot_probe(_):
    log = out("journalctl", "-b", "-k", "--no-pager", "-o", "short-monotonic")
    require("Linux version" in log, "Early boot log unavailable")
    failures = [row for row in log.splitlines()
                if "exynos-clkout" in row and ("cannot match parent" in row or "failed" in row)]
    require(not failures, f"Unsupported clock-output probe: {failures[-1:]}")
    return {"clkout_probe_errors": failures}


def first_link(_):
    journal = out("journalctl", "-b", "-k", "--no-pager", "-o", "short-monotonic")
    events = [row for row in journal.splitlines() if "157a0000.pcie" in row and
              ("Wi-Fi link training timed out" in row or "Wi-Fi PCIe link active" in row)]
    notes.append({"link_events": events})
    require("Wi-Fi PCIe probe requested" in journal and events, "Missing original PCIe probe log")
    require("link active" in events[0], f"First training failed: {events[0]}")
    return {"first_link": events[0], "attempts": len(events)}


def persistence_prepare(_):
    require_ufs()
    state.mkdir(mode=0o700, exist_ok=True)
    probe = state / "ufs-persistence.bin"
    receipt = state / "ufs-persistence.json"
    require(not probe.exists() and not receipt.exists(), "A persistence probe already exists")
    payload = os.urandom(1 << 20)
    with probe.open("xb") as f:
        f.write(payload)
        f.flush()
        os.fsync(f.fileno())
    meta = {"boot": read(BOOT), "sha256": hashlib.sha256(payload).hexdigest()}
    with receipt.open("x") as f:
        json.dump(meta, f)
        f.flush()
        os.fsync(f.fileno())
    run("sync", "-f", str(state))
    return meta


def persistence_check(_):
    require_ufs()
    probe = state / "ufs-persistence.bin"
    receipt = state / "ufs-persistence.json"
    if not receipt.is_file():
        raise TestSkip("Run ufs.persistence.prepare and reboot before checking")
    meta = json.loads(receipt.read_text())
    require(meta["boot"] != read(BOOT), "Reboot was not observed")
    with probe.open("rb") as f:
        require(hashlib.file_digest(f, "sha256").hexdigest() == meta["sha256"],
                "UFS contents changed across reboot")
    receipt.unlink()
    probe.unlink()
    run("sync", "-f", str(state))
    return {**meta, "after": read(BOOT)}


def fallback_marker(restore=False):
    require(out("blkid", "-s", "UUID", "-o", "value", UFS) == UFS_ID, "Wrong USERDATA")
    if not restore:
        require_ufs()
        return move_marker(Path("/etc"), False)
    sd_boot(None)
    require(run("findmnt", "-rn", "-S", UFS, check=False).returncode == 1, "USERDATA already mounted")
    require(Path("/dev/disk/by-partlabel/USERDATA").resolve() == Path(UFS), "Wrong UFS partition")
    with tempfile.TemporaryDirectory(prefix="ss7e-fallback-", dir="/run") as d:
        run("mount", "-t", "ext4", "-o", "rw,nodiscard", UFS, d)
        try:
            return move_marker(Path(d) / "ss7e-debian13/etc", True)
        finally:
            run("umount", d)


def move_marker(directory, restore):
    normal = directory / "ss7e-ufs-root"
    backup = directory / "ss7e-ufs-root.suite-fallback"
    src, dst = (backup, normal) if restore else (normal, backup)
    require(src.is_file() and not src.is_symlink() and read(src) == "ss7e-ufs-debian13-v1",
            "Invalid UFS root marker")
    require(not dst.exists() and not dst.is_symlink(), "Destination marker already exists")
    src.rename(dst)
    run("sync", "-f", str(directory))
    return {"boot_marker_restored": restore}


CASES = {
    "boot.ufs": identity, "ubuntu.services": ubuntu_services,
    "boot.clkout": boot_probe, "wifi.first-link": first_link,
    "ufs.persistence.prepare": persistence_prepare, "ufs.persistence": persistence_check,
    "boot.sd.prepare": lambda _: fallback_marker(False), "boot.sd.restore": lambda _: fallback_marker(True),
    "boot.sd": sd_boot,
    "cpu.info": cpu_state, "oled.console": display, "oled.headless": headless_display, "debug.pstore": pstore,
    "cpu.c2-status": c2_status, "cpu.c2-disable": c2_disable,
    "cpu.c2-residency": c2_residency,
    "cpu.c2-single": lambda _: c2_test("single"),
    "cpu.c2-all": lambda _: c2_test("all"),
    "cpu.c2-enable": lambda _: c2_test("enable"),
    "cpu.thermal": thermal_load, "cpu.policy": thermal_policy, "wifi.tx-burst": tx_burst,
    "ufs.write": ufs_write, "ufs.trim": trim_state, "sd.write": sd_write, "wifi.boot": wifi_state,
    "wifi.single": lambda a: network_transfers(a, 1),
    "wifi.parallel": lambda a: network_transfers(a, 4), "wifi.ufs": ufs_download,
    "docker.runtime": docker_ready, "docker.limits": docker_limits, "docker.oom": docker_oom,
    "docker.nat": lambda a: network_transfers(a, 1, True), "docker.internet": internet, "docker.publish": docker_publish,
    "docker.volume": docker_volume, "docker.volume.prepare": docker_volume_prepare,
    "docker.volume.reboot": docker_volume_reboot, "wifi.startup": bus_start, "wifi.pcie-recovery": bus_recovery,
    "docker.churn.none": lambda _: churn("none"), "docker.churn.bridge": lambda _: churn("bridge"),
    "docker.pull": image_pull,
    "swap.zram": zram, "load.combined": stress, "load.internet": lambda a: stress(a, external=True),
    "load.combined-no-c2": stress_without_c2,
    "debug.collect": collect,
    "debug.health": kernel_health, "cpu.dvfs": dvfs_health, "cpu.dvfs-cycle": mngs_cycle,
    "usb.gadget": usb_gadget,
}


def emit(obj):
    s = json.dumps(obj, ensure_ascii=True, separators=(",", ":"))
    for i in range(0, len(s), 900):
        send_line("@SS7E+ " + s[i:i+900])
    send_line("@SS7E.")


def main():
    if os.geteuid() != 0:
        raise SystemExit("Run the test agent via the USB root console.")
    require("hero2lte" in read("/sys/firmware/devicetree/base/compatible"), "Wrong device")
    require(read("/sys/class/block/sda5/ro") == "1", "BOOT must be read-only")
    with open("/dev/sda5", "rb") as image:
        candidate = hashlib.file_digest(image, "sha256").hexdigest()
    agent = hashlib.sha256(Path(__file__).read_bytes()).hexdigest()
    send_line("@SS7E READY 1")
    stop = threading.Event()
    watcher = threading.Thread(target=follow_kernel, args=(stop,), daemon=True)
    watcher.start()
    for line in sys.stdin:
        notes.clear()
        start = time.monotonic()
        boot = read(BOOT)
        try:
            q = json.loads(line)
        except (ValueError, TypeError):
            continue
        if not isinstance(q, dict):
            continue
        key = q.get("case")
        if key == "exit":
            break
        result = {"id": q.get("id"), "case": key, "boot_id": boot, "release": os.uname().release,
                  "candidate": candidate, "agent": agent}
        try:
            require(isinstance(key, str) and key in CASES, "Unknown test case")
            if key != "debug.collect" and Path("/dev/pmsg0").exists():
                with open("/dev/pmsg0", "w") as f:
                    f.write(f"SS7E_TEST BEGIN {key} {boot}\n")
            send_line(f"@SS7E BEGIN {key} {boot}")
            result.update(status="PASS", metrics=CASES[key](q.get("args", {})))
        except TestSkip as e:
            result.update(status="SKIP", message=str(e))
        except (TestFailure, OSError, ValueError, subprocess.SubprocessError) as e:
            result.update(status="FAIL", message=str(e))
        except Exception as e:
            result.update(status="ERROR", message=f"{type(e).__name__}: {e}")
        finally:
            if isinstance(key, str) and key in CASES and key != "debug.collect" and Path("/dev/pmsg0").exists():
                try:
                    with open("/dev/pmsg0", "w") as f:
                        f.write(f"SS7E_TEST END {key} {result.get('status')} {boot}\n")
                except OSError as e:
                    result.update(status="FAIL", message=f"pmsg write failed: {e}")
            result.update(seconds=round(time.monotonic()-start, 2), logs=notes)
            emit(result)
    stop.set()
    watcher.join(timeout=1)


if __name__ == "__main__":
    main()
