export const device = {
  name: 'Galaxy S7 edge',
  model: 'SM-G935F',
  board: 'hero2lte',
  hostname: 'ss7e-ubuntu',
  os: 'Ubuntu 24.04 LTS',
  arch: 'ARM64',
  kernel: '7.3.0-hero2lte-native-docker+',
  soc: 'Samsung Exynos 8890',
  uptime: '2h 14m',
}

export const cores = [
  { id: 0, load: 8, mhz: 442 },
  { id: 1, load: 6, mhz: 442 },
  { id: 2, load: 11, mhz: 728 },
  { id: 3, load: 7, mhz: 442 },
  { id: 4, load: 19, mhz: 1040 },
  { id: 5, load: 14, mhz: 728 },
  { id: 6, load: 17, mhz: 728 },
  { id: 7, load: 14, mhz: 728 },
]

export const processes = [
  { id: 1482, name: 'node', group: 'dashboard.service', user: 'dashboard', cpu: 9.2, ram: 64, state: 'S' },
  { id: 471, name: 'dockerd', group: 'docker.service', user: 'root', cpu: 1.2, ram: 82, state: 'S' },
  { id: 317, name: 'containerd', group: 'containerd.service', user: 'root', cpu: 0.8, ram: 39, state: 'S' },
  { id: 442, name: 'wpa_supplicant', group: 'ss7e-wifi.service', user: 'root', cpu: 0.3, ram: 9, state: 'S' },
  { id: 318, name: 'systemd-networkd', group: 'systemd-networkd.service', user: 'systemd-network', cpu: 0.2, ram: 7, state: 'S' },
  { id: 292, name: 'systemd-resolved', group: 'systemd-resolved.service', user: 'systemd-resolve', cpu: 0.2, ram: 8, state: 'S' },
  { id: 1, name: 'systemd', group: 'init.scope', user: 'root', cpu: 0.1, ram: 17, state: 'S' },
]

export type Severity = 'INFO' | 'WARN' | 'ERROR'
export type Source = 'Kernel' | 'Wi-Fi' | 'Docker' | 'systemd' | 'pstore'
export type Boot = 'current' | 'previous'

export type LogEntry = {
  id: string
  time: string
  level: Severity
  source: Source
  boot: Boot
  title: string
  detail: string
}

export const logs: LogEntry[] = [
  { id: 'c1', time: '14:42:18', level: 'INFO', source: 'systemd', boot: 'current', title: 'OLED blanked after console idle', detail: 'ss7e-oled-idle.service: OLED off: console idle\nNo kernel messages at the console log level for 60 seconds.' },
  { id: 'c2', time: '14:37:09', level: 'INFO', source: 'Wi-Fi', boot: 'current', title: 'DHCP address recovered', detail: 'wlp1s0: DHCPv4 address 192.168.1.83/24, gateway 192.168.1.1' },
  { id: 'c3', time: '14:37:04', level: 'WARN', source: 'Wi-Fi', boot: 'current', title: 'Wi-Fi link lost, reconnecting', detail: 'wpa_supplicant[442]: wlp1s0: CTRL-EVENT-DISCONNECTED reason=4 locally_generated=1\nThe next connection was recorded at 14:37:09.' },
  { id: 'c4', time: '14:21:56', level: 'INFO', source: 'Docker', boot: 'current', title: 'Container status-web started', detail: 'name=status-web image=nginx:alpine network=bridge publish=127.0.0.1:8080->80/tcp' },
  { id: 'c5', time: '13:03:22', level: 'WARN', source: 'Kernel', boot: 'current', title: 'Mongoose cluster throttled', detail: 'thermal thermal_zone1: mngs-cpu entered passive cooling\nCooling cap: 1872 MHz. Sample temperature: 62.4 °C.' },
  { id: 'c6', time: '12:28:32', level: 'INFO', source: 'Kernel', boot: 'current', title: 'ZRAM swap activated', detail: 'zram0: compressor=lz4 size=512 MiB memory limit=256 MiB' },
  { id: 'c7', time: '12:28:19', level: 'INFO', source: 'systemd', boot: 'current', title: 'Ubuntu booted from UFS USERDATA', detail: 'systemd[1]: Running in system mode\nRoot filesystem: /dev/sda18[/ss7e-ubuntu2404], ext4 rw.' },
  { id: 'p1', time: '12:24:47', level: 'ERROR', source: 'pstore', boot: 'previous', title: 'Previous boot ended unexpectedly', detail: 'Sample recovery record\nRST_STAT=0x20000000, watchdog bootstatus=0\nNo complete panic record. Reset cause is unknown.' },
  { id: 'p2', time: '12:24:43', level: 'WARN', source: 'Kernel', boot: 'previous', title: 'Wi-Fi reported an invalid TCM ring index', detail: 'brcmfmac 0000:01:00.0: ring 4: Invalid TCM index (depth 8)' },
  { id: 'p3', time: '12:16:02', level: 'ERROR', source: 'Docker', boot: 'previous', title: 'Test container exceeded its memory limit', detail: 'name=memcg-check OOMKilled=true exit=137 memory.max=64 MiB' },
  { id: 'p4', time: '11:58:51', level: 'WARN', source: 'Kernel', boot: 'previous', title: 'CPU frequency change returned error -5', detail: 'cpufreq: __target_index: Failed to change cpu frequency: -5' },
  { id: 'p5', time: '11:48:32', level: 'INFO', source: 'systemd', boot: 'previous', title: 'System journal started receiving events', detail: 'systemd-journald.service: Journal started.' },
]

export const storage = [
  { id: 'ufs', name: 'UFS USERDATA', device: '/dev/sda18', mount: '/', fs: 'ext4', mode: 'rw', used: 8.4, free: 16.8, total: 25.2 },
  { id: 'sd', name: 'microSD · SS7E_DATA', device: '/dev/mmcblk0p1', mount: 'Not mounted', fs: 'ext4', mode: '—', used: null, free: null, total: 3.7 },
]

export const services = [
  { name: 'docker.service', title: 'Docker Engine', state: 'Running', boot: 'Enabled', restarts: 0 },
  { name: 'containerd.service', title: 'Container runtime', state: 'Running', boot: 'Enabled', restarts: 0 },
  { name: 'ss7e-wifi.service', title: 'Wi-Fi connection', state: 'Running', boot: 'Enabled', restarts: 0 },
  { name: 'ss7e-wifi-pcie.service', title: 'PCIe initialization', state: 'Completed', boot: 'Via Wi-Fi service', restarts: 0 },
  { name: 'ss7e-wifi-recovery.service', title: 'Wi-Fi PCIe recovery', state: 'Running', boot: 'Via Wi-Fi service', restarts: 0 },
  { name: 'systemd-networkd.service', title: 'DHCP and routing', state: 'Running', boot: 'Enabled', restarts: 0 },
  { name: 'systemd-resolved.service', title: 'DNS resolver', state: 'Running', boot: 'Enabled', restarts: 0 },
  { name: 'ss7e-usb-console.service', title: 'USB console', state: 'Running', boot: 'Enabled', restarts: 0 },
  { name: 'ss7e-oled-idle.service', title: 'OLED management', state: 'Running', boot: 'Enabled', restarts: 0 },
  { name: 'ssh.service', title: 'OpenSSH', state: 'Not installed', boot: '—', restarts: null },
  { name: 'cloudflared.service', title: 'Cloudflare Tunnel', state: 'Not installed', boot: '—', restarts: null },
]

export const containers = [
  { name: 'status-web', image: 'nginx:alpine', state: 'Running', bind: '127.0.0.1:8080 → 80/tcp', cpu: '0.4%', ram: '9 / 64 MiB', restarts: 0 },
  { name: 'worker-demo', image: 'busybox:1.37', state: 'Stopped', bind: '—', cpu: '—', ram: '—', restarts: 0 },
]

export const series = {
  cpu: {
    title: 'CPU load',
    unit: '%',
    current: '12',
    maximum: 100,
    points: [9, 13, 10, 25, 18, 17, 20, 17, 51, 56, 47, 61, 42, 38, 43, 22, 23, 18, 19, 31, 25, 19, 18, 12],
  },
  ram: {
    title: 'Memory used',
    unit: 'GiB',
    current: '1.26',
    maximum: 4,
    points: [0.91, 1.06, 1.05, 1.12, 1.28, 1.21, 1.21, 1.38, 1.53, 1.54, 1.79, 1.65, 1.65, 1.83, 1.48, 1.37, 1.36, 1.33, 1.4, 1.4, 1.43, 1.31, 1.3, 1.26],
  },
  temperature: {
    title: 'Peak CPU temperature',
    unit: '°C',
    current: '47.5',
    maximum: 80,
    points: [41, 41, 40, 42, 43, 43, 45, 49, 52, 56, 59, 61, 62, 59, 56, 54, 52, 51, 52, 52, 50, 49, 48, 47.5],
  },
}

export type Metric = keyof typeof series
export const ranges = ['15 min', '1 hour', '24 hours'] as const
export type Range = (typeof ranges)[number]

export function chartValues(metric: Metric, range: Range) {
  const { points, maximum } = series[metric]
  const spread = range === '24 hours' ? 0.14 : range === '1 hour' ? 0.075 : 0
  return points.map((value, index) => {
    if (index === points.length - 1) return value
    const variation = Math.sin(index * 1.2) * maximum * spread
    return Math.max(0, Math.min(maximum, value + variation))
  })
}

export const number = new Intl.NumberFormat('en-US', { maximumFractionDigits: 2 })
