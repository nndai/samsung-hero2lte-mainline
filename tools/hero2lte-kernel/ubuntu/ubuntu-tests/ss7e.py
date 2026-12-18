#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Run reusable hero2lte tests and archive each run on the PC."""
import argparse
import concurrent.futures
import hashlib
import gzip
import http.server
import ipaddress
import json
import os
import re
import subprocess
import sys
import threading
import time
import urllib.request
import uuid
from pathlib import Path

GROUPS = {
    "hardware": ["usb.ready", "usb.gadget", "boot.ufs", "boot.clkout", "cpu.info", "cpu.policy", "oled.console",
                 "oled.headless", "debug.pstore", "debug.health"],
    "thermal": ["cpu.policy", "cpu.thermal", "cpu.dvfs", "debug.health"],
    "ubuntu": ["boot.ufs", "wifi.startup", "docker.runtime", "ubuntu.services"],
    "storage": ["ufs.write", "sd.write", "ufs.trim"],
    "wifi": ["wifi.boot", "wifi.startup", "wifi.first-link", "wifi.tx-burst",
             "wifi.single", "wifi.parallel", "wifi.ufs"],
    "docker": ["docker.runtime", "swap.zram", "docker.limits", "docker.oom",
               "docker.volume", "docker.nat", "docker.internet", "docker.publish"],
    "stress": ["docker.churn.none", "docker.churn.bridge", "docker.pull", "load.combined",
               "load.internet", "debug.health"],
    "physical": ["oled.visual", "wifi.cold", "wifi.ap-cycle", "wifi.pcie-recovery", "boot.sd", "ufs.persistence", "docker.volume.reboot"],
}
NETWORK = {"wifi.single", "wifi.parallel", "wifi.ufs", "wifi.tx-burst", "docker.nat",
           "load.combined", "load.combined-no-c2"}
DOCKER = {"docker.limits", "docker.oom", "docker.volume", "docker.nat",
          "docker.internet", "docker.publish", "load.combined", "docker.churn.none", "docker.churn.bridge",
          "docker.pull", "docker.volume.prepare", "docker.volume.reboot", "load.internet",
          "load.combined-no-c2"}
PHYSICAL = {"oled.visual", "wifi.cold", "wifi.ap-cycle"}
OPT_IN = {"ufs.persistence.prepare",
          "docker.volume.prepare", "cpu.dvfs-cycle", "cpu.c2-single", "cpu.c2-all",
          "cpu.c2-enable", "cpu.c2-disable", "load.combined-no-c2"}
AGENT = "/usr/local/lib/ss7e-test/device.py"
TERMINAL_ESCAPE = re.compile(r"\x1b\[[0-?]*[ -/]*[@-~]")


def serial_line(raw):
    return TERMINAL_ESCAPE.sub("", raw.decode(errors="replace")).rsplit("\r", 1)[-1]


class Usb:
    def __init__(self, port, raw):
        import serial
        self.port_name, self.raw = port, raw
        self.ser = serial.Serial(port, 115200, timeout=.2, write_timeout=4)

    def send(self, data):
        self.ser.write((data + "\n").encode())

    def wait(self, consume, timeout):
        deadline = time.monotonic() + timeout
        buf = b""
        nudge_at = time.monotonic() + 1
        while time.monotonic() < deadline:
            chunk = self.ser.read(self.ser.in_waiting or 1)
            if not chunk:
                if time.monotonic() >= nudge_at:
                    self.ser.write(b"\n")
                    nudge_at = time.monotonic() + 1
                continue
            self.raw.write(chunk)
            self.raw.flush()
            buf += chunk
            while b"\n" in buf:
                line, buf = buf.split(b"\n", 1)
                answer = consume(serial_line(line.rstrip(b"\r")))
                if answer is not None:
                    return answer
        raise TimeoutError(f"No matching response from {self.port_name}")

    def start(self):
        self.send(f"stty -echo; python3 {AGENT}; stty echo")
        self.wait(lambda l: True if l.removeprefix("# ") == "@SS7E READY 1" else None, 12)

    def ask(self, case, args=None, timeout=80):
        tag = uuid.uuid4().hex
        self.send(json.dumps({"id": tag, "case": case, "args": args or {}},
                             separators=(",", ":")))
        chunks = []

        def get(line):
            if line.startswith("@SS7E+ "):
                chunks.append(line[7:])
            elif line == "@SS7E." and chunks:
                result = json.loads("".join(chunks))
                chunks.clear()
                if result.get("id") == tag:
                    return result
            return None

        return self.wait(get, timeout)

    def close(self):
        try:
            self.send('{"case":"exit"}')
        except OSError:
            pass
        self.ser.close()


class Fixture:
    def __init__(self, bind, peer, directory):
        self.token = uuid.uuid4().hex
        self.data = b""
        self.peer = peer
        self.directory = directory
        this = self

        class Handler(http.server.BaseHTTPRequestHandler):
            def do_POST(self):
                if self.client_address[0] != this.peer or self.path != "/" + this.token:
                    self.send_error(404)
                    return
                if self.headers.get("Content-Length") != "65536":
                    self.send_error(400)
                    return
                self.connection.settimeout(15)
                data = self.rfile.read(65536)
                digest = hashlib.sha256(data).hexdigest().encode()
                self.send_response(200)
                self.send_header("Content-Length", str(len(digest)))
                self.end_headers()
                self.wfile.write(digest)
                self.log_message("received=%d sha256=%s", len(data), digest.decode())

            def do_GET(self):
                if self.client_address[0] != this.peer or self.path != "/" + this.token:
                    self.send_error(404)
                    return
                data = this.data
                sent = 0
                try:
                    self.connection.settimeout(20)
                    self.send_response(200)
                    self.send_header("Content-Length", str(len(data)))
                    self.end_headers()
                    for start in range(0, len(data), 65536):
                        c = data[start:start+65536]
                        self.wfile.write(c)
                        sent += len(c)
                    self.log_message("bytes_queued=%d", sent)
                except OSError as e:
                    self.log_message("bytes_queued=%d error=%s", sent, e)

            def log_message(self, fmt, *args):
                with (directory / "http.log").open("a", encoding="utf-8") as f:
                    print(time.time(), self.client_address[0], fmt % args, file=f)

        self.server = http.server.ThreadingHTTPServer((bind, 0), Handler)
        self.start()

    def start(self):
        self.thread = threading.Thread(target=self.server.serve_forever, daemon=True)
        self.thread.start()

    def prepare(self, payload):
        self.token = uuid.uuid4().hex
        self.data = payload
        addr, port = self.server.server_address
        return {"url": f"http://{addr}:{port}/{self.token}", "size": len(payload),
                "sha": hashlib.sha256(payload).hexdigest()}

    def close(self):
        self.server.shutdown()
        self.server.server_close()


def run_dir(base):
    path = Path(base) / (time.strftime("%Y%m%d-%H%M%S") + "-" + uuid.uuid4().hex[:6])
    path.mkdir(parents=True)
    return path


def archive(directory, name, data):
    (directory / name).write_text(json.dumps(data, ensure_ascii=False, indent=2),
                                  encoding="utf-8")


def passed(result):
    return result.get("status") == "PASS"


def local_result(case, status, reason, **meta):
    return dict(case=case, status=status, message=reason, **meta)


def open_ready_usb(port, wire, wait_seconds, notes):
    start = time.monotonic()
    while True:
        usb = None
        phase = "open"
        try:
            usb = Usb(port, wire)
            phase = "blank_write"
            usb.send("")
            return usb
        except OSError as error:
            if usb is not None:
                usb.ser.close()
            notes.append({"phase": phase, "seconds": round(time.monotonic() - start, 2),
                          "error": str(error)})
            remaining = wait_seconds - (time.monotonic() - start)
            if remaining <= 0:
                raise
            time.sleep(min(1, remaining))


def recovery_decisions(pstore):
    pattern = re.compile(
        r"HERO73_WDT rst_stat=(\S+) bootstatus=(-?\d+) previous-probe=([01]) "
        r"decision=(continue|interrupted-probe\+cardreset|interrupted-probe|cardreset)\b"
    )
    return [
        {"file": path.name, "rst_stat": match[1], "bootstatus": int(match[2]),
         "previous_probe": match[3] == "1", "decision": match[4]}
        for path in sorted(pstore.glob("pmsg-ramoops-*")) if path.is_file()
        for match in pattern.finditer(path.read_text(encoding="utf-8", errors="replace"))
    ]


def wifi_ready(usb, case):
    # The kernel exposes USB while PCIe retry and DHCP are still in flight.
    start = time.monotonic()
    attempts = []
    while True:
        result = usb.ask(case)
        waited = round(time.monotonic() - start, 2)
        if passed(result) or result["status"] != "FAIL" or waited >= 75:
            result.update(waited_s=waited, startup_attempts=attempts)
            return result
        attempts.append(result)
        time.sleep(2)


def selected(names):
    if "all" in names:
        names = list(GROUPS)
    quick = GROUPS["hardware"] + ["wifi.boot", "swap.zram", "docker.runtime"]
    expanded = (quick if name == "quick" else GROUPS.get(name, [name]) for name in names)
    cases = list(dict.fromkeys(case for group in expanded for case in group))
    if "debug.health" in cases:
        cases.remove("debug.health")
        cases.append("debug.health")
    return cases


def collect_recovery(a, directory):
    require_serial = a.recovery_serial
    if not require_serial or not re.fullmatch(r"[A-Za-z0-9._-]+", require_serial):
        return local_result("debug.recovery", "SKIP", "Supply --recovery-serial for TWRP collection")
    dev = ["adb", "-s", require_serial]
    try:
        inventory = subprocess.check_output(["adb", "devices", "-l"], text=True, timeout=8)
        lines = [line.split() for line in inventory.splitlines()]
        if not any(len(line) >= 2 and line[:2] == [require_serial, "recovery"]
                   and "device:hero2lte" in line for line in lines):
            return local_result("debug.recovery", "SKIP", "Expected S7 edge TWRP not connected")
        out = directory / "recovery"
        out.mkdir(exist_ok=True)
        commands = [dev + ["pull", "/sys/fs/pstore", str(out / "pstore")],
                    dev + ["shell", "cat", "/proc/cmdline"],
                    dev + ["pull", "/proc/last_kmsg", str(out / "last_kmsg")]]
        rows = []
        for cmd in commands:
            p = subprocess.run(cmd, text=True, capture_output=True, timeout=20)
            rows.append(dict(argv=cmd, rc=p.returncode, stdout=p.stdout, stderr=p.stderr))
        archive(out, "adb.json", rows)
        decisions = recovery_decisions(out / "pstore")
        return local_result("debug.recovery", "PASS" if rows[0]["rc"] == 0 else "FAIL",
                            "TWRP collection attempted", boot_decisions=decisions)
    except (OSError, subprocess.SubprocessError) as e:
        return local_result("debug.recovery", "ERROR", str(e))


def published(usb, target):
    token = uuid.uuid4().hex
    with concurrent.futures.ThreadPoolExecutor(max_workers=1) as pool:
        job = pool.submit(usb.ask, "docker.publish", {"token": token}, 65)
        seen = False
        stop = time.monotonic() + 27
        while time.monotonic() < stop and not job.done():
            try:
                with urllib.request.urlopen(f"http://{target}:18080/", timeout=2) as reply:
                    if reply.status == 200 and reply.read(128).decode() == token:
                        seen = True
                        break
            except (OSError, ValueError):
                time.sleep(.5)
        result = job.result()
    if not seen and passed(result):
        result.update(status="FAIL", message="PC did not receive the published container response")
    else:
        result["host_http200"] = seen
    return result


def install(a, directory, wire):
    fixture = Fixture(a.bind, a.target, directory)
    try:
        meta = fixture.prepare(Path(__file__).with_name("device.py").read_bytes())
        with UsbInstall(a.port, wire) as usb:
            usb.send("")
            usb.send('umask 077; p=$(mktemp /run/ss7e-agent.XXXXXX) && '
                     f'/usr/lib/apt/apt-helper -o Acquire::http::Timeout=25 download-file {meta["url"]} "$p" SHA256:{meta["sha"]} && '
                     'install -D -m 0755 "$p" /usr/local/lib/ss7e-test/device.py && rm -f "$p" '
                     '&& command -v python3 >/dev/null && echo SS7E_INSTALL_OK')
            usb.wait(lambda l: True if l.removeprefix("# ") == "SS7E_INSTALL_OK" else None, 47)
    finally:
        fixture.close()


def request_recovery(a, directory, wire):
    with UsbInstall(a.port, wire) as usb:
        usb.send("")
        usb.start()
        probe = usb.ask("boot.ufs")
        archive(directory, "before-recovery.json", probe)
        if not passed(probe) or probe["candidate"] != a.expect_boot:
            usb.send('{"case":"exit"}')
            raise ValueError("Expected hero2lte Ubuntu UFS boot and matching full BOOT SHA-256")
        usb.send('{"case":"exit"}')
        time.sleep(1)
        usb.send("systemctl reboot --reboot-argument=recovery")
        usb.ser.flush()
    print(f"Requested recovery. Verify TWRP via ADB. Log: {directory.resolve()}")


class UsbInstall(Usb):
    def __enter__(self):
        return self

    def __exit__(self, *args):
        self.ser.close()


def local_observation(usb, case, a):
    if not a.interactive:
        return local_result(case, "SKIP", "Requires --interactive and the physical procedure in README")
    if case == "oled.visual":
        result = usb.ask("oled.console")
        if passed(result) and input("OLED đang hiện chữ log kernel? [y/N] ").strip().lower() != "y":
            result.update(status="FAIL", message="Visible log not confirmed")
        result["case"] = case
        return result
    if case == "wifi.cold":
        if a.before_boot and a.before_boot == usb.ask("debug.pstore")["boot_id"]:
            return local_result(case, "FAIL", "Boot ID did not change")
        if not a.before_boot or input("Máy vừa được tắt hẳn rồi bật bằng nút nguồn? [y/N] ").strip().lower() != "y":
            return local_result(case, "SKIP", "Requires --before-boot and a confirmed cold boot")
        result = wifi_ready(usb, "wifi.startup")
        result["case"] = case
        return result
    if case == "wifi.ap-cycle":
        first = usb.ask("wifi.boot")
        input("Tắt điểm phát và giữ tắt. Nhấn Enter khi đã tắt: ")
        lost = usb.ask("wifi.boot")
        until = time.monotonic() + 25
        while passed(lost) and time.monotonic() < until:
            time.sleep(2)
            lost = usb.ask("wifi.boot")
        input("Bật lại cùng điểm phát. Nhấn Enter khi router đã phát Wi-Fi: ")
        until = time.monotonic()+60
        restored = lost
        while time.monotonic() < until:
            restored = usb.ask("wifi.boot")
            if passed(restored):
                break
            time.sleep(2)
        ok = passed(first) and not passed(lost) and passed(restored) and first["boot_id"] == restored["boot_id"]
        return local_result(case, "PASS" if ok else "FAIL", "AP link and DHCP transition",
                            phases=[first, lost, restored])
    raise ValueError(case)


def execute(a, directory, wire):
    cases = selected(a.cases)
    known = set(selected(["all"])) | {"debug.collect", "debug.recovery", "cpu.c2-status",
                                      "cpu.c2-residency"} | OPT_IN
    if not set(cases) <= known:
        raise ValueError(f"Unknown cases: {sorted(set(cases)-known)}")
    results = []
    fixture = None
    usb = None
    archive(directory, "plan.json", {"cases": cases, "port": a.port, "mib": a.mib,
                    "target": a.target, "bind": a.bind, "image": a.image, "started": time.time()})
    active = "usb.ready"
    candidate = {}
    usb_start = time.monotonic()
    usb_attempts = []
    usb_phases = {}
    usb_phase = "open_or_blank_write"
    try:
        usb = open_ready_usb(a.port, wire, a.usb_wait, usb_attempts)
        usb_phases["blank_written_s"] = round(time.monotonic() - usb_start, 2)
        usb_phase = "agent_ready"
        usb.start()
        usb_phases["agent_ready_s"] = round(time.monotonic() - usb_start, 2)
        usb_phase = "agent_probe"
        probe = usb.ask("debug.pstore")
        initial = probe["boot_id"]
        usb_seconds = round(time.monotonic() - usb_start, 2)
        usb_phases["agent_probe_s"] = usb_seconds
        usb_phase = None
        candidate = {k: probe[k] for k in ("candidate", "agent", "release")}
        archive(directory, "device-start.json", probe)
        if NETWORK.intersection(cases) and a.bind and a.target:
            fixture = Fixture(a.bind, a.target, directory)
        docker = None
        root = probe.get("metrics", {}).get("root")
        for i, case in enumerate(cases, 1):
            active = case
            if case in DOCKER and docker is None:
                docker = usb.ask("docker.runtime", timeout=100)
                archive(directory, "docker-prerequisite.json", docker)
            if case == "usb.ready":
                result = local_result(case, "PASS", "Agent round trip completed", seconds=usb_seconds,
                                      usb_attempts=usb_attempts)
            elif case in DOCKER and not passed(docker):
                result = local_result(case, "SKIP", "Docker prerequisite failed")
            elif "all" in a.cases and case == "boot.sd" and root != "overlay":
                result = local_result(case, "SKIP", "Run boot.sd on the microSD fallback boot")
            elif case in OPT_IN and not a.disruptive:
                result = local_result(case, "SKIP", "Requires --disruptive")
            elif case in PHYSICAL:
                result = local_observation(usb, case, a)
            elif case in ("wifi.boot", "wifi.startup"):
                result = wifi_ready(usb, case)
            elif case in NETWORK:
                if not fixture:
                    result = local_result(case, "SKIP", "Specify --bind and --target IPv4 addresses")
                elif case == "wifi.tx-burst":
                    result = usb.ask(case, fixture.prepare(b""))
                else:
                    size = a.mib << 20
                    payload = os.urandom(size)
                    if case == "wifi.ufs":
                        meta = fixture.prepare(gzip.compress(payload, compresslevel=1))
                        meta["expanded_sha"] = hashlib.sha256(payload).hexdigest()
                    else:
                        meta = fixture.prepare(payload)
                    streams = 4 if case in ("wifi.parallel", "load.combined", "load.combined-no-c2") else 1
                    result = usb.ask(case, meta, 150 + 2 * streams * (a.mib + 1))
            elif case == "cpu.thermal":
                result = usb.ask(case, timeout=155)
            elif case in ("cpu.c2-all", "cpu.c2-enable"):
                result = usb.ask(case, timeout=145)
            elif case == "load.internet":
                result = usb.ask(case, timeout=380)
            elif case == "docker.pull":
                result = usb.ask(case, {"image": a.image}, timeout=190)
            elif case == "docker.publish":
                result = published(usb, a.target) if a.target else local_result(
                    case, "SKIP", "Specify --target IPv4")
            elif case == "debug.recovery":
                result = local_result(case, "SKIP", "Use collect with TWRP connected")
            else:
                result = usb.ask(case, timeout=210 if case.startswith("docker.churn.") else 100)
            result = {**candidate, "boot_id": initial, **result}
            if case == "usb.gadget":
                result["host_elapsed_s"] = round(time.monotonic() - usb_start, 2)
            if result["boot_id"] != initial:
                result.update(status="FAIL", message="Boot ID changed during test")
            archive(directory, f"{i:02d}-{case}.json", result)
            results.append(result)
            if case == "docker.runtime":
                docker = result
            print(f'{result["status"]:5} {case} {result.get("message", "")}', flush=True)
        if "debug.collect" not in cases:
            archive(directory, "device-logs.json", usb.ask("debug.collect", timeout=75))
    except (OSError, TimeoutError, ValueError, KeyError, ImportError, KeyboardInterrupt) as e:
        result = local_result(active or "usb", "ERROR", str(e) or "Interrupted", **candidate)
        if usb_phase is not None:
            result["usb_phase"] = usb_phase
        archive(directory, "failure.json", result)
        results.append(result)
        print(f"ERROR {active or 'usb'}: {e}", flush=True)
        recovery = collect_recovery(a, directory)
        archive(directory, "recovery-attempt.json", recovery)
    finally:
        if usb:
            try:
                usb.close()
            except OSError as e:
                archive(directory, "serial-close.json", {"error": str(e)})
        if fixture:
            fixture.close()
        archive(directory, "usb-startup.json", usb_attempts)
        archive(directory, "usb-phases.json", usb_phases)
        exit_code = 0 if results and all(map(passed, results)) else 1
        archive(directory, "summary.json", {"exit": exit_code,
                "results": [{k:v for k,v in r.items() if k != "logs"} for r in results]})
        print(f"Log: {directory.resolve()}", flush=True)
    return exit_code


def qualify(base, runs):
    root = Path(base)
    paths = ([root / name / "summary.json" for name in runs] if runs
             else sorted(root.glob("*/summary.json")))
    identity = None
    cases = {}
    for path in paths:
        if not path.is_file():
            print(f"ERROR summary not found: {path}", file=sys.stderr)
            return 1
        for row in json.loads(path.read_text(encoding="utf-8")).get("results", []):
            if not row.get("candidate") or not row.get("agent"):
                continue
            pair = row["candidate"], row["agent"]
            if pair != identity:
                identity = pair
                cases.clear()
            if row.get("status") != "SKIP":
                cases[row["case"]] = {"status": row["status"], "run": path.parent.name}
    gate = {case: cases.get(case, {"status": "MISSING"}) for case in selected(["all"])}
    ok = all(passed(row) for row in gate.values())
    directory = run_dir(base)
    archive(directory, "qualification.json", {"passed": ok, "identity": identity, "cases": gate})
    for case, row in gate.items():
        print(f'{row["status"]:7} {case}')
    print(f"Log: {directory.resolve()}")
    return 0 if ok else 1


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("action", choices=("list", "install", "test", "collect", "qualify", "recovery"))
    p.add_argument("cases", nargs="*")
    p.add_argument("--port", default="COM12")
    p.add_argument("--usb-wait", type=int, choices=range(61), metavar="SECONDS", default=0,
                   help="Retry opening USB and writing an empty line for up to 60 seconds")
    p.add_argument("--bind", type=str, help="PC IPv4 on the same LAN")
    p.add_argument("--target", type=str, help="S7 edge IPv4")
    p.add_argument("--mib", type=int, default=16, choices=(1, 4, 8, 16, 32))
    p.add_argument("--image", default="alpine:3.20", choices=("alpine:3.20", "python:3.12-slim",
                   "python:3.12", "node:22-bookworm", "postgres:16"))
    p.add_argument("--out", default="ss7e-test-results")
    p.add_argument("--recovery-serial")
    p.add_argument("--interactive", action="store_true")
    p.add_argument("--disruptive", action="store_true")
    p.add_argument("--before-boot")
    p.add_argument("--expect-boot", help="Full BOOT SHA-256 for an explicit recovery reboot")
    a = p.parse_intermixed_args()
    for address in (a.bind, a.target):
        if address:
            ipaddress.IPv4Address(address)
    if a.action == "list":
        for group, cases in GROUPS.items():
            print(group, ", ".join(cases))
        print("all, quick, debug.collect, cpu.c2-status, cpu.c2-residency, " + ", ".join(sorted(OPT_IN)))
        return 0
    if a.action == "qualify":
        return qualify(a.out, a.cases)
    directory = run_dir(a.out)
    with (directory / "serial.log").open("wb") as wire:
        if a.action == "recovery":
            if not a.disruptive or not re.fullmatch(r"[0-9a-f]{64}", a.expect_boot or ""):
                p.error("recovery requires --disruptive --expect-boot SHA256")
            try:
                request_recovery(a, directory, wire)
                return 0
            except (OSError, ValueError) as e:
                print(f"ERROR recovery: {e}. Log: {directory.resolve()}", file=sys.stderr)
                return 1
        if a.action == "install":
            if not a.target or not a.bind:
                p.error("install requires --bind and --target")
            try:
                install(a, directory, wire)
                print(f"PASS install. Log: {directory.resolve()}")
                return 0
            except (OSError, TimeoutError) as e:
                print(f"ERROR install: {e}. Log: {directory.resolve()}", file=sys.stderr)
                return 1
        if a.action == "collect":
            a.cases = ["debug.collect"]
            r = collect_recovery(a, directory)
            if r["status"] != "SKIP":
                archive(directory, "summary.json", r)
                print(f'{r["status"]} TWRP. Log: {directory.resolve()}')
                return 0 if passed(r) else 1
        a.cases = a.cases or ["quick"]
        return execute(a, directory, wire)


if __name__ == "__main__":
    sys.exit(main())
