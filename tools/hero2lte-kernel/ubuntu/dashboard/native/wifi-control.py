#!/usr/bin/env python3
"""Socket-activated, USB dashboard Wi-Fi control."""

import hashlib
import json
import logging
import os
from pathlib import Path
import re
import socket
import subprocess
import tempfile
import threading
import time

CONFIG = Path("/etc/ss7e/wifi.conf")
BACKUP = CONFIG.with_name("wifi.conf.dashboard-rollback")
IFACE = "wlp1s0"
STATE = {"phase": "idle"}
LOCK = threading.Lock()
ESCAPE = re.compile(rb'\\(?:x([0-9a-fA-F]{2})|([\\"nrt]))')
ESCAPES = {b"\\": b"\\", b'"': b'"', b"n": b"\n", b"r": b"\r", b"t": b"\t"}


def run(*args, timeout=6):
    return subprocess.run(args, capture_output=True, check=True, timeout=timeout).stdout


def wpa(*args):
    return run("/usr/sbin/wpa_cli", "-s", "/run/ss7e-wifi-client", "-i", IFACE, *args)


def ssid_bytes(value):
    return ESCAPE.sub(lambda m: bytes.fromhex(m[1].decode()) if m[1] else ESCAPES[m[2]], value)


def wifi_channel(frequency):
    if frequency == 2484:
        return 14
    if 2412 <= frequency <= 2472:
        return (frequency - 2407) // 5
    if 5000 <= frequency < 5925:
        return (frequency - 5000) // 5
    return None


def scan():
    if wpa("scan").strip() not in (b"OK", b"FAIL-BUSY"):
        raise RuntimeError("Wi-Fi scan unavailable")
    time.sleep(3)
    networks = {}
    for line in wpa("scan_results").splitlines()[1:]:
        columns = line.split(b"\t", 4)
        if len(columns) != 5 or not columns[4]:
            continue
        bssid, frequency, signal, flags, ssid = columns
        raw = ssid_bytes(ssid)
        if not 1 <= len(raw) <= 32:
            continue
        flags = flags.decode("ascii", errors="replace")
        security = ("open" if flags == "[ESS]" else
                    "wpa2" if "WPA2-PSK" in flags else "unsupported")
        frequency, signal = int(frequency), int(signal)
        bssid = bssid.decode("ascii")
        entry = {"id": raw.hex(), "name": raw.decode("utf-8", errors="replace"), "signal": signal,
                 "bssid": bssid, "frequency": frequency, "channel": wifi_channel(frequency),
                 "security": security, "flags": flags}
        networks[bssid] = entry
    return sorted(networks.values(), key=lambda item: item["signal"], reverse=True)[:48]


def write_config(path, data):
    fd, name = tempfile.mkstemp(dir=path.parent, prefix=".ss7e-wifi-")
    try:
        with os.fdopen(fd, "wb") as stream:
            stream.write(data)
            stream.flush()
            os.fsync(stream.fileno())
        os.replace(name, path)
    finally:
        Path(name).unlink(missing_ok=True)


def restart_wifi():
    run("/usr/bin/systemctl", "restart", "ss7e-wifi.service", timeout=12)


def connect(ssid, psk):
    old = CONFIG.read_bytes()
    data = b"ctrl_interface=/run/wpa_supplicant\n"
    country = re.search(rb"(?m)^country=[A-Z]{2}$", old)
    if country:
        data += country[0] + b"\n"
    auth = f"psk={psk}\n    key_mgmt=WPA-PSK" if psk else "key_mgmt=NONE"
    data += f"network={{\n    ssid={ssid.hex()}\n    {auth}\n}}\n".encode()
    write_config(BACKUP, old)
    try:
        write_config(CONFIG, data)
        run("/usr/bin/systemctl", "stop", "ss7e-wifi.service", timeout=12)
        run("/usr/sbin/ip", "-4", "addr", "flush", "dev", IFACE, "scope", "global")
        restart_wifi()
        deadline = time.monotonic() + 40
        renew = True
        while time.monotonic() < deadline:
            try:
                status = dict(line.split(b"=", 1) for line in wpa("status").splitlines() if b"=" in line)
                if status.get(b"wpa_state") == b"COMPLETED" and ssid_bytes(status.get(b"ssid", b"")) == ssid:
                    if renew:
                        run("/usr/bin/networkctl", "renew", IFACE)
                        renew = False
                    addresses = json.loads(run("/usr/sbin/ip", "-j", "-4", "addr", "show", "dev", IFACE))
                    for address in addresses[0]["addr_info"] if addresses else []:
                        if address["scope"] == "global" and address.get("dynamic"):
                            BACKUP.unlink()
                            return {"phase": "connected", "ip": address["local"]}
            except (subprocess.SubprocessError, KeyError, ValueError):
                pass
            time.sleep(1)
        raise RuntimeError("Wi-Fi association or DHCP timed out")
    except (OSError, RuntimeError, subprocess.SubprocessError):
        os.replace(BACKUP, CONFIG)
        restart_wifi()
        return {"phase": "error", "message": "Connection failed. Previous Wi-Fi settings restored."}


def worker(operation, args):
    try:
        result = {"phase": "scanned", "networks": scan()} if operation == "scan" else connect(*args)
    except (OSError, RuntimeError, subprocess.SubprocessError, ValueError) as exc:
        logging.error("Wi-Fi %s failed (%s)", operation, type(exc).__name__)
        result = {"phase": "error", "message": "Wi-Fi control failed. Check the USB console."}
    with LOCK:
        STATE.clear()
        STATE.update(result)


def dispatch(request):
    operation = request.get("action")
    if operation == "status":
        with LOCK:
            return dict(STATE)
    if operation not in ("scan", "connect"):
        return {"phase": "error", "message": "Unknown Wi-Fi action."}
    with LOCK:
        if STATE["phase"] in ("scanning", "connecting"):
            return {"phase": "busy"}
        args = ()
        if operation == "connect":
            password = request.get("password")
            selected = next((item for item in STATE.get("networks", [])
                             if item["bssid"] == request.get("bssid")), None)
            if not selected or selected["security"] == "unsupported":
                return {"phase": "error", "message": "Scan and select an open or WPA2 personal network first."}
            ssid = bytes.fromhex(selected["id"])
            psk = None
            if selected["security"] == "wpa2":
                if not isinstance(password, str) or not 8 <= len(password) <= 63 or not password.isascii() or not password.isprintable():
                    return {"phase": "error", "message": "Enter a WPA2 password of 8–63 printable ASCII characters."}
                psk = hashlib.pbkdf2_hmac("sha1", password.encode("ascii"), ssid, 4096, 32).hex()
            elif password is not None:
                return {"phase": "error", "message": "Open networks do not take a password."}
            args = (ssid, psk)
        phase = "scanning" if operation == "scan" else "connecting"
        STATE.clear()
        STATE["phase"] = phase
        threading.Thread(target=worker, args=(operation, args)).start()
        return {"phase": phase}


def serve():
    if BACKUP.exists():
        os.replace(BACKUP, CONFIG)
        restart_wifi()
    with socket.socket(fileno=3) as listener:
        while True:
            client, _ = listener.accept()
            with client:
                client.settimeout(2)
                try:
                    with client.makefile("rb") as stream:
                        raw = stream.readline(1025)
                    data = json.loads(raw)
                    if len(raw) > 1024 or not isinstance(data, dict):
                        raise ValueError
                    response = dispatch(data)
                except (OSError, ValueError):
                    response = {"phase": "error", "message": "Invalid Wi-Fi request."}
                try:
                    client.sendall(json.dumps(response, ensure_ascii=False).encode())
                except OSError:
                    pass


if __name__ == "__main__":
    serve()
