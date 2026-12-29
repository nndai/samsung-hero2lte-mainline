# SS7E Server monitor
## USB Ethernet

On builds with the USB Ethernet gadget, open
`https://192.168.77.2:8443/#settings`. Windows receives `192.168.77.1`
through DHCP on the USB network. The USB socket and interface setup are
part of the [Ubuntu USB configuration](../usb-ethernet/README.md).

The Wi-Fi card in Settings uses the USB listener. Scan for access points,
select an open or WPA2 personal network, then connect. The helper restores
the previous configuration if association and DHCP fail. The serial
interface stays available on the same cable. Set `SS7E_PORT` to the COM
number assigned by Windows before running serial deployment tools.

### Wi-Fi roaming since Ubuntu #39

The USB picker groups access points by SSID bytes and security type. Choose
a network, then select a connection mode before connecting. The active band
and BSSID are snapshots taken when opening Settings or completing an action.

| Mode | BCM4359 policy |
| --- | --- |
| Auto roaming | Keep the supplicant's initial choice and the driver's default 8 dB 5 GHz bonus. |
| Prefer 5 GHz | Give 5 GHz a 16 dB bonus. Firmware may still use 2.4 GHz. |
| Prefer 2.4 GHz | Give 2.4 GHz a 16 dB bonus. Firmware may still use 5 GHz. |
| Lock BSSID | Pin the selected AP in wpa_supplicant and disable firmware roaming. No alternate BSSID is allowed. |

The 16 dB adjustment is a local policy choice. Samsung 3.18 bcmdhd4359 and
4.4 bcmdhd4361 set the driver defaults in dhd_linux.c and dhd.h. The SM-G935F
profile follows their −75 dBm trigger, 10 dB delta, 10 s roam scan period and
120 s full scan period. Actual scan timing and handoffs are firmware decisions.
The driver applies join_pref and roam_off at association, including reconnects.
The existing USB-only systemd socket starts the native wifi-control helper
on demand. It exits after five idle minutes and does no periodic checks.
The Wi-Fi unit reads id_str from the protected network profile once at startup.
On older kernels use Auto. Switch to Auto before downgrading.
The networkd drop-in retains the lease for carrier gaps of up to five seconds.
An explicit network change drops the old lease and waits for IPv4.

Run `node native/check-roaming.mjs` for a read-only USB scan. For hardware
testing, provide the dual-band WPA2 SSID as the first argument and the
passphrase on stdin. This changes Wi-Fi and finishes on that SSID in Auto.
The test uses the saved USB certificate and the ss7e-usb SSH alias to check
firmware values, active BSSID and gateway reachability.

Dashboard files install independently of the kernel. Keep authentication
files and TLS private keys on the device. For a fresh install, verify the
certificate fingerprint before trusting it on the client.


## Ubuntu on-device dashboard

Open `https://ss7e-ubuntu.local:8443/` on a trusted LAN with mDNS or use
the phone’s current Wi-Fi address. The serial installer saves the login in
`~/.ss7e/monitor.txt` on the host.
Compare the self-signed certificate's SHA-256 fingerprint with line 4 before entering
the username and password from lines 2 and 3. Keep this file private. The serial installer uses the USB console.
Reserve the phone's DHCP address if possible. Do not forward port 8443 to the Internet.

systemd starts separate instances of the C server for Wi-Fi and USB on demand.
Both workers use CPUs 0–3 at nice +10. Each browser tab opens a Server-Sent
Events (SSE) stream for its selected dashboard page. The stream stays open
when the browser tab loses focus. Switching dashboard pages closes the
previous page stream. Outside Overview, a lightweight /events/trend stream
keeps only the Overview chart metrics (total CPU, memory, CPU heat and battery
power) in browser memory for up to an hour. Overview supplies its own samples
while open. Settings uses one-off requests for Wi-Fi over USB.
Show processes adds a stream only while enabled on Services. The server runs
the collectors needed by connected viewers and shares cached samples.
Charts keep history only in the browser. Closing the last stream stops collection.
The server exits after 5 idle seconds and the container helper after 14 seconds
without a query. systemd starts the dashboard on the next request.
A sudden network loss can take longer to detect.

| Page | Data | Update interval |
| --- | --- | --- |
| Overview | CPU, RAM, temperatures, battery, Wi-Fi, OLED and root usage | 2 s, slower for Wi-Fi, OLED and root |
| CPU | Eight cores, idle residency, cluster clocks, temperature and policies | 1 s for cores, 5 s for temperature, up to 15 s for policies |
| RAM | Memory use, MIF, BUS0, INT operating point, swap and ZRAM | 3–5 s |
| Power | Battery and charger telemetry, raw coil ADC, recent power messages | 2 s, messages on demand |
| Storage | Disk counters, UFS link, microSD and root filesystem | 2–30 s |
| Network | Addresses, traffic and wireless link | 1–5 s |
| Services | Loaded systemd services, optional processes and Docker | 15 s, processes every 3 s when enabled, containers on demand |
| Logs | Latest 90 matching journal records from this boot | Journal events, 15 s heartbeat |

Clock history starts when the RAM page opens. Each point is a sample.
Brief changes between samples can be missed. BUS0 shows the measured bus
clock and INT OPP shows the selected operating point. The two can differ.
Storage reads mount options from PID 1 because systemd gives the dashboard
a read-only filesystem view. If PID 1 is inaccessible, the options are omitted.

Settings stores the row limit, table density, throughput units and minimum
interval locally. The fastest connected viewer sets the shared pace
for each page. Network units are decimal. Rate fields need two samples.
Top limits apply after filtering and sorting in the browser. All includes up to
1024 user processes and 128 containers. Power event logs and Docker snapshots are cached
for five seconds. Overview and Power show the kernel charge limits or Off. Select service and process names for details.

The web user has journal read access. A separate local helper in the privileged
docker group performs only the fixed container list request. Protect dashboard
credentials as logs may contain sensitive information.

### Build and verify

Use Ubuntu 24.04 or Ubuntu under WSL with gcc-aarch64-linux-gnu and the Ubuntu archive keyring.
Run these from the dashboard directory.

```bash
bash native/sysroot.sh
make -C native
```

Rebuild both the native server and the frontend before deployment. The
ignored build products can be older than the checked-out source.

On a Linux PC with Playwright Chromium installed, run the browser checks
against the USB listener using the saved login and certificate. The optional
`--scan` flag scans without changing the active Wi-Fi connection.

```bash
SS7E_MONITOR_FILE="$HOME/.ss7e/monitor-usb.txt" \
SS7E_MONITOR_CERT="$HOME/.ss7e/monitor-usb-cert.pem" \
node native/check.mjs --chromium --scan
```

For Wi-Fi, set `SS7E_MONITOR_URL` to the device's Wi-Fi HTTPS URL and
`SS7E_MONITOR_CERT` to the corresponding trusted certificate.

### Open SSH

The button beside the connection indicator opens the local terminal after
one-time registration on that computer. The browser may prompt for permission
to open the application the first time. Re-register after updating the launcher.
The USB dashboard opens SSH only through the USB link. The Wi-Fi dashboard
prefers Wi-Fi and can fall back to USB. Separate registered protocols keep the
destination fixed on the PC.
The phone advertises `ss7e-ubuntu.local` over Wi-Fi using systemd-resolved.
The PC and phone need multicast DNS on the same LAN. Both launchers require
the verified SSH host key even when DHCP assigns a different address.

On Linux, configure the `ss7e` and `ss7e-usb` SSH aliases with the verified
device host key and a working client identity. Run `sh native/register-terminal.sh`
from the dashboard directory on the desktop PC. The launcher tries mDNS, then a distinct configured host, then USB. For direct `ssh ss7e`, set `HostName ss7e-ubuntu.local` and add that name to the device's verified known_hosts entry.

On Windows 11, enroll the Windows public key for the `ss7e` user and run
`native\register-terminal.ps1` in PowerShell. Pass the verified device public
host key as `-HostKey` (the first two fields of the device's
`/etc/ssh/ssh_host_ed25519_key.pub`). Optionally supply `-WifiAddress` as a fallback
and `-IdentityFile` to the Windows client private key if it differs from
`~/.ssh/id_rsa`. Registration checks that at least one route can log in.

On Windows use Node 22.12+, Chrome, Python with pyserial and the trusted
ss7e-ubuntu USB console. Close any other serial tool before deployment.

```powershell
npm ci
npm run build:native
python native/deploy.py install
node native/check.mjs --measure --idle
python native/deploy.py status
```

The installer verifies the archive over USB and preserves existing credentials.
Use `python native/deploy.py login` to retrieve them again. Run
`node native/check.mjs` for a Wi-Fi-only browser check. Close other clients for measurement and idle checks. Use COM12 or add
`--ssh` for the pinned Wi-Fi login in `~/.ss7e/known_hosts`.
The browser check verifies continued sampling while hidden. The idle check
closes the dashboard tab and checks both service PIDs after 18 s.
On the phone, disable the listener before stopping the workers if retiring the service.

```bash
systemctl disable --now ss7e-monitor.socket ss7e-docker.socket
systemctl stop ss7e-monitor.service ss7e-docker.service
```

## Legacy PC dashboard over USB serial

Connect the S7 edge running Ubuntu to the Windows PC. Use an existing trusted
USB console with the ss7e-ubuntu shell prompt. Close any other COM12 client.
The desktop requires Node.js 22.12+ and Python 3.11+ with pyserial.

```powershell
python -m pip install pyserial
npm ci
npm run monitor
```

Open [Live monitor](http://127.0.0.1:4187/). To reuse an existing live build
run `python monitor/server.py`. Override COM12 with the SS7E_PORT environment
variable if the USB serial port changes. Ctrl+C stops the foreground server.
Close dashboard tabs and allow about 20 seconds for the COM port to release
before using other device tools.

The server listens on PC loopback. It uses the existing privileged USB shell
to run a fixed Python collector in a temporary directory in /run. A normal
disconnect after dashboard inactivity removes it. An interrupted session may
leave a temporary file until reboot. No login or public endpoint is provided.
Do not forward this service to a LAN or tunnel. Local processes can read the
API. Logs, addresses and process names may be sensitive even after filtering.

The dashboard polls every 2.5 seconds. Each new collection starts about
4 seconds after the last one finishes. Browser history covers up to one hour
since opening the page and resets on reload or phone reboot. CPU and traffic
rates require two samples. CPU clocks are instantaneous samples during collection.
Process memory is RSS. Root free space excludes reserved blocks.

The Power view shows net battery current and signed cell power. Negative means
the battery is supplying power even if the charging controller is active.
The driver reports input limits, not measured USB watts. The monitor does not
change charging or Slate Mode. Logs displays up to 90 recent journal records
and exports the filtered selection. Pause freezes only the log view.

To check both viewport sizes against a live device with Chrome installed, run
`node monitor/check.mjs` while the local server is running. Overview screenshots
are written to the PC temporary directory.

## Offline demo

An English-language, read-only UI prototype for Ubuntu on the Galaxy S7 edge. The six views use fixtures from `src/data.ts`. They do not query a phone, a tunnel, Docker, or an external service.

```powershell
npm ci
npm run dev -- --port 4188
```

Open [the local demo](http://127.0.0.1:4188). The icon sprite is in `public/icons.svg`.

To verify and build the static demo, run `npm run build`. To view that build locally, run `npm run preview -- --port 4188`.
