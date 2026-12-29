import { Preferences } from './settings'
import { Services, Snapshot, Summary } from './inventory'
import { useContext, useState } from 'react'
import { Panel, Status, Icon, Facts, Progress } from './ui'
import { Grid, Cores, Processes, Trend, Table, celsius, fmt, gib, time, minutes } from './live'
import type { Feed, Reading } from './live'
const native = import.meta.env.MODE === 'native'

const zoneNames: Record<string, string> = {
  'mngs-cpu': 'Mongoose M1',
  'apollo-cpu': 'Cortex-A53',
  'max77854-fuelgauge': 'Fuel gauge',
  ac: 'Charger IC',
  battery: 'Battery',
}

function units(bytes: number, bits = false, rate = false) {
  if (!Number.isFinite(bytes)) return '—'
  const value = bits ? bytes * 8 : bytes
  const i = Math.min(4, Math.floor(Math.log10(Math.max(1, value)) / 3))
  const suffix = (bits ? ['bit', 'Kbit', 'Mbit', 'Gbit', 'Tbit'] : ['B', 'KB', 'MB', 'GB', 'TB'])[i]
  return fmt(value / 1000 ** i, i ? 2 : 0, ' ' + suffix + (rate ? '/s' : ''))
}

function Logs({ r }: { r: Reading }) {
  const [query, set] = useState(''),
    [level, filter] = useState(7),
    [paused, pause] = useState<Reading>()
  const [source, choose] = useState('')
  const records = (paused ?? r).s.events
  const events = records
    .filter(([, name]) => !source || name === source)
    .filter(
      ([, name, n, msg]) => n <= level && (name + ' ' + msg).toLowerCase().includes(query.toLowerCase()),
    )
  const download = () => {
    const blob = new Blob(
      [events.map(([t, s, n, m]) => [new Date(t).toISOString(), s, n, m].join('\t')).join('\n')],
      { type: 'text/plain' },
    )
    const a = document.createElement('a')
    a.href = URL.createObjectURL(blob)
    a.download = 'ss7e-journal.txt'
    a.click()
    setTimeout(() => URL.revokeObjectURL(a.href), 1000)
  }
  return (
    <Panel
      title="System journal"
      note="Up to 90 recent records · Routine charging messages hidden"
      action={
        <button className="control" onClick={() => pause(paused ? undefined : r)}>
          {paused ? 'Resume' : 'Pause'}
        </button>
      }
    >
      <div className="toolbar flex-wrap">
        <input
          className="control"
          aria-label="Search log"
          value={query}
          placeholder="Filter by message or source"
          onChange={(e) => set(e.target.value)}
        />
        <select
          className="control"
          value={level}
          aria-label="Log severity"
          onChange={(e) => filter(+e.target.value)}
        >
          <option value="7">All priorities</option>
          <option value="4">Warnings &amp; errors</option>
          <option value="3">Errors only</option>
        </select>
        <select
          className="control"
          value={source}
          aria-label="Log source"
          onChange={(e) => choose(e.target.value)}
        >
          <option value="">All sources</option>
          {Array.from(new Set([source, ...records.map((row) => row[1])]))
            .filter(Boolean)
            .sort()
            .map((name) => (
              <option key={name}>{name}</option>
            ))}
        </select>
        <button className="control" disabled={!events.length} onClick={download}>
          <Icon name="download" /> Export {events.length}
        </button>
      </div>
      <Table
        layout="journal"
        columns={['Local time', 'Priority', 'Source', 'Message']}
        rows={events.map(([t, s, n, m]) => [
          time(t),
          <Status tone={n < 4 ? 'error' : n === 4 ? 'warn' : 'neutral'}>
            {['Emerg', 'Alert', 'Critical', 'Error', 'Warning', 'Notice', 'Info', 'Debug'][n]}
          </Status>,
          s,
          <div className="live-message">{m}</div>,
        ])}
      />
    </Panel>
  )
}

function Usage({ used, total, label, format }: {
  used: number; total: number; label: string; format: (n: number) => string
}) {
  if (!Number.isFinite(used) || !(total > 0)) return null
  const percent = 100 * used / total
  return (
    <div className="usage">
      <div>
        <span><strong>{format(used)}</strong> of {format(total)} {label}</span>
        <strong>{fmt(percent, 1, '%')}</strong>
      </div>
      <Progress value={percent} tone="blue" />
    </div>
  )
}

export function Monitor({ page, feed }: { page: string; feed: Feed }) {
  const prefs = useContext(Preferences)
  const r = feed.reading
  const warning = feed.error && (
    <div role="status" className="live-warning">
      {feed.error}{' '}
      {r ? 'Showing the last snapshot.' : native ? '' : 'Keep the S7 edge connected. Retrying automatically.'}
    </div>
  )
  if (!r) return warning
  const { s, ma, volts, watts, peak, ram } = r
  const b = s.battery,
    m = s.mem,
    mb = (kb: number) => fmt(kb / 1024, 0, ' MiB')
  const field = (name: string) =>
    s.link
      .split('\n')
      .map((x) => x.trim())
      .find((x) => x.startsWith(name + ':'))
      ?.split(': ')
      .slice(1)
      .join(': ') || '—'
  const wifi = s.link.startsWith('Connected')
  const docker = s.services.docker === 'active'
  const dev = s.dev
  const root = s.root
  const speed = (value: number) => units(value, prefs.bits, true)
  const [original, compressed, physical, zramLimit, zramPeak, samePages, compactedPages, hugePages] =
    (s.zram || '').trim().split(/\s+/).filter(Boolean).map(Number)
  const mhz = (value?: number | null) => fmt(value ?? NaN, 0, ' MHz')
  const fieldValue = (value?: string) => value || '—'
  const storageInfo = s.storageInfo ?? {}
  const [mount, fsType, options] = s.source.trim().split(/\s+/)
  const [device, directory] = mount.replace(/\]$/, '').split('[')
  const sdPresent = storageInfo.sdName || s.disks?.mmcblk0 || s.disks?.mmcblk1
  const addresses = (s.ip ?? '').trim().split('\n').filter(Boolean).map((row) => row.trim().split(/\s+/))
  const address = (iface: string) => addresses.find(([name]) => name === iface)?.at(-1)
  const usbIP = address('usb0')
  const swapRows = (s.swap ?? '').trim().split('\n').slice(1).filter(Boolean).map((line) => {
    const [path, type, size, used, priority] = line.trim().split(/\s+/)
    return [path, type, mb(+size), mb(+used), priority]
  })
  const cluster = (start: number) => {
    const loads = Array.from({ length: 4 }, (_, i) => r.load('cpu' + (start + i))).filter(Number.isFinite)
    return fmt(loads.reduce((a, b) => a + b, 0) / loads.length, 2, '%')
  }
  const source =
    (
      {
        '1': 'Battery',
        '3': 'AC adapter',
        '4': 'USB · SDP',
        '5': 'USB · DCP',
        '6': 'USB · CDP',
        '24': 'High voltage',
        '26': 'Negotiating',
      } as Record<string, string>
    )[b.batt_charging_source] ||
    b.batt_charging_source ||
    '—'
  const limit = b.charge_limit?.match(/^(\d+)\s+(\d+)$/)
  const battery = (
    <Panel
      title="Battery & charging"
      action={
        <a href="#power" className="inline-link">
          {b.capacity ? b.capacity + '%' : '—'} <Icon name="battery" />
        </a>
      }
    >
      <Facts
        rows={[
          ['Source', source],
          ['Charger status', b.status || '—'],
          [
            'Charge limit',
            !limit ? '—' : limit[2] === '0' ? 'Off' : (
              <span title={`Resume at ${limit[1]}% · Stop at ${limit[2]}%`}>
                {limit[1]}% – {limit[2]}%
              </span>
            ),
          ],
          [
            'Net battery flow',
            <span className={ma < 0 ? 'outflow' : 'inflow'}>
              {ma > 0 ? '+' : ''}
              {fmt(ma, 0, ' mA')} · {fmt(watts, 2, ' W')}
            </span>,
          ],
          ['Cell voltage', fmt(volts, 3, ' V')],
          [
            'Battery / charger IC',
            celsius(b.temp ? +b.temp / 10 : NaN) + ' / ' + celsius(b.chg_temp ? +b.chg_temp / 10 : NaN),
          ],
          [
            'Slate mode',
            b.batt_slate_mode === '1' ? 'On · USB data only' : b.batt_slate_mode === '0' ? 'Off' : '—',
          ],
        ]}
      />
    </Panel>
  )
  const tiles = [
    [
      'CPU usage',
      fmt(r.load('cpu'), 2),
      '%',
      s.load.split(' ').slice(0, 3).join(' / ') + ' load',
      'cpu',
      'green',
      r.load('cpu'),
      'cpu',
    ],
    [
      'Memory used',
      fmt((m.MemTotal - m.MemAvailable) / 1048576, 2),
      'GiB',
      gib(m.MemAvailable * 1024) + ' available',
      'memory',
      'blue',
      ram,
      'ram',
    ],
    [
      'Root free',
      fmt(root[2] / 2 ** 30, 1),
      'GiB',
      'of ' + gib(root[0]) + ' on ' + s.source.split('[')[0],
      'disk',
      'green',
      (100 * root[2]) / root[0],
      'storage',
    ],
    [
      'Hottest CPU',
      fmt(peak, 1),
      '°C',
      s.temp['mngs-cpu'] >= s.temp['apollo-cpu'] ? 'Mongoose M1' : 'Cortex-A53',
      'temp',
      'amber',
      peak,
      'cpu',
    ],
  ] as const
  const health = (
    <Panel title="Device health">
      <div className="health-list">
        {(
          [
            [
              'wifi',
              'Wi-Fi',
              wifi ? [field('SSID'), address(dev), field('signal')].filter(Boolean).join(' · ') : dev || 'No interface',
              wifi ? 'Connected' : 'Offline',
              'network',
              wifi,
            ],
            [
              'box',
              'Docker',
              docker
                ? s.containers?.split('\n').filter(Boolean).length + ' containers'
                : 'Engine unavailable',
              docker ? 'Active' : 'Inactive',
              'services',
              docker,
            ],
            [
              'disk',
              'Root filesystem',
              [device, fsType].filter(Boolean).join(' · '),
              device === '/dev/sda19' || device === '/dev/sda18' ? 'UFS' : 'Mounted',
              'storage',
              true,
            ],
            ['usb', 'USB network', usbIP ?? 'No IPv4 address', usbIP ? 'Online' : 'Offline', 'network', !!usbIP],
            [
              'screen',
              'Framebuffer',
              'OLED console',
              s.oled === '0' ? 'Unblanked' : s.oled ? 'Blanked' : 'Unknown',
              'cpu',
              null,
            ],
          ] as const
        )
          .filter(([icon]) => (icon !== 'screen' || !!s.oled) && (!native || icon !== 'box'))
          .map(([icon, name, detail, state, path, ok]) => (
            <a key={name} href={'#' + path} className="health-row">
              <span className="health-icon">
                <Icon name={icon} />
              </span>
              <span className="health-copy">
                <strong>{name}</strong>
                <small>{detail}</small>
              </span>
              <Status tone={ok === null ? 'neutral' : ok ? 'ok' : 'warn'}>{state}</Status>
            </a>
          ))}
      </div>
    </Panel>
  )
  const content = () => {
    switch (page) {
      case 'overview':
        return (
          <>
            <div className="device-strip">
              {[
                ['Device', 'Galaxy S7 edge'],
                ['Operating system', s.os],
                ['Kernel', s.kernel],
                ['Uptime', minutes(s.uptime)],
              ].map(([k, v]) => (
                <div key={k}>
                  <span>{k}</span>
                  <strong>{v}</strong>
                </div>
              ))}
            </div>
            <div className="metric-grid">
              {tiles.map(([label, v, unit, note, icon, tone, ratio, link]) => (
                <a className="metric-tile" href={'#' + link} key={label}>
                  <div className="metric-top">
                    <span className={'tinted-icon tinted-icon--' + tone}>
                      <Icon name={icon} />
                    </span>
                    {label}
                    <Icon name="chevron" className="metric-chevron" />
                  </div>
                  <div className="metric-value">
                    {v}
                    <span>{unit}</span>
                  </div>
                  <Progress value={ratio || 0} tone={tone} />
                  <p>{note}</p>
                </a>
              ))}
            </div>
            <div className="grid gap-4 xl:grid-cols-[minmax(0,1.65fr)_minmax(0,1fr)]">
              <Trend points={feed.points} />
              {battery}
            </div>
            <div className="grid gap-4 xl:grid-cols-[minmax(0,1.65fr)_minmax(0,1fr)]">
              <Cores r={r} />
              {health}
            </div>
            {!native && <Processes r={r} short />}
          </>
        )
      case 'cpu':
        return (
          <>
            <Summary
              items={[
                ['Total CPU', fmt(r.load('cpu'), 2, '%')],
                ['Cortex-A53', cluster(0)],
                ['Mongoose M1', cluster(4)],
                ['INT bus (BUS0)', mhz(s.intClock?.bus0)],
              ]}
            />
            <Cores r={r} />
            <Grid>
              <Panel title="Clock and idle policy">
                <Facts
                  rows={[
                    ['Online CPUs', fieldValue(s.onlineCPU)],
                    ['Idle driver', fieldValue(s.idleDriver)],
                    ['Idle governor', fieldValue(s.idleGovernor)],
                    ['INT governor', fieldValue(s.intClock?.governor)],
                    ['INT policy min', mhz(s.intClock?.min_freq)],
                    ['INT policy max', mhz(s.intClock?.max_freq)],
                  ]}
                />
                {s.cpuPolicy && (
                  <Table
                    layout="metrics"
                    columns={['CPUs', 'Governor', 'Driver', 'Hardware min', 'Hardware max']}
                    rows={s.cpuPolicy.map((policy) => [
                      policy.affected_cpus || '—',
                      policy.scaling_governor || '—',
                      policy.scaling_driver || '—',
                      mhz(policy.cpuinfo_min_freq),
                      mhz(policy.cpuinfo_max_freq),
                    ])}
                  />
                )}
              </Panel>
              <Panel title="Thermal zones" note="Current readings from the kernel">
                <Table
                  layout="sensors"
                  columns={['Sensor', 'Kernel zone', 'Temperature']}
                  rows={Object.entries({ ...s.temp, ...s.thermal }).map(([name, value]) => [
                    zoneNames[name] ?? 'Sensor',
                    <code>{name}</code>,
                    <strong>{celsius(value ?? NaN)}</strong>,
                  ])}
                />
              </Panel>
            </Grid>
            <Grid>
              <Panel title="System">
                <Facts
                  rows={[
                    ['Host', s.hostname],
                    ['OS', s.os],
                    ['Kernel', s.kernel],
                    ['Boot ID', s.boot],
                    ['Uptime', minutes(s.uptime)],
                    ['Load average', s.load.split(' ').slice(0, 3).join(' · ')],
                  ]}
                />
              </Panel>
              {native ? (
                <Panel title="CPU scheduling">
                  <Facts
                    rows={[
                      ['Architecture', 'ARM64'],
                      ['SoC', 'Exynos 8890'],
                      ['Frequency groups', 'CPU 0–3 · CPU 4–7'],
                      ['Runnable / total tasks', s.load.split(' ')[3]],
                      ['Sampling interval', (prefs.interval || 1) + ' s'],
                    ]}
                  />
                </Panel>
              ) : (
                health
              )}
            </Grid>
          </>
        )
      case 'ram':
        return (
          <>
            <Summary items={[
              ['RAM used', mb(m.MemTotal - m.MemAvailable)],
              ['RAM available', mb(m.MemAvailable)],
              ['RAM (MIF)', mhz(s.mifMHz)],
              ['INT bus (BUS0)', mhz(s.intClock?.bus0)],
            ]} />
            {native && (
              <Grid>
                <Trend points={feed.points} clocks />
                <Panel title="Memory clocks" note="BUS0 is the bus clock. INT OPP is the selected operating point.">
                  <Facts rows={[
                    ['RAM (MIF)', mhz(s.mifMHz)],
                    ['INT bus (BUS0)', mhz(s.intClock?.bus0)],
                    ['INT domain OPP', mhz(s.intClock?.cur_freq)],
                    ['INT policy range', mhz(s.intClock?.min_freq) + ' – ' + mhz(s.intClock?.max_freq)],
                    ['INT governor', fieldValue(s.intClock?.governor)],
                  ]} />
                </Panel>
              </Grid>
            )}
            <Grid>
              <Panel title="Physical memory">
                <Usage used={m.MemTotal - m.MemAvailable} total={m.MemTotal} label="used" format={mb} />
                <Facts rows={[
                  ['Available', mb(m.MemAvailable)], ['Free', mb(m.MemFree)],
                  ['Cached', mb(m.Cached)], ['Buffers', mb(m.Buffers)],
                  ['Active', mb(m.Active)], ['Inactive', mb(m.Inactive)],
                ]} />
              </Panel>
              <Panel title="Swap and ZRAM">
                <Usage used={m.SwapTotal - m.SwapFree} total={m.SwapTotal} label="used" format={mb} />
                <Facts rows={[
                  ['Swap free', mb(m.SwapFree)],
                  ['ZRAM device size', mb((s.zramCapacity ?? NaN) / 1024)],
                  ['Compression', fieldValue(s.zramAlgorithm?.match(/\[([^\]]+)\]/)?.[1])],
                  ['Original data', units(original)], ['Compressed data', units(compressed)],
                  ['Physical memory', units(physical)],
                ]} />
              </Panel>
            </Grid>
            <details className="panel extra">
              <summary>Swap devices and ZRAM statistics</summary>
              {swapRows.length ? (
                <Table layout="metrics" columns={['Device', 'Type', 'Size', 'Used', 'Priority']} rows={swapRows} />
              ) : <p className="p-4 muted">No active swap devices</p>}
              <Facts rows={[
                ['Memory limit', zramLimit === 0 ? 'Unlimited' : units(zramLimit)],
                ['Peak physical memory', units(zramPeak)], ['Identical pages', samePages ?? '—'],
                ['Compacted pages', compactedPages ?? '—'], ['Incompressible pages', hugePages ?? '—'],
              ]} />
            </details>
            <details className="panel extra">
              <summary>Memory counters <small>/proc/meminfo</small></summary>
              <Table columns={['Counter', 'Value']} rows={Object.entries(m).map(([key, value]) => [
                <code>{key}</code>, <strong>{fmt(value, 0, ' KiB')}</strong>,
              ])} />
            </details>
          </>
        )
      case 'power':
        return (
          <>
            <Summary
              items={[
                ['Charge', b.capacity ? b.capacity + '%' : '—'],
                ['Battery flow', fmt(watts, 2, ' W')],
                ['Battery', celsius(+b.temp / 10)],
                ['Charger IC', celsius(+b.chg_temp / 10)],
              ]}
            />
            <Grid>
              {battery}
              <Panel title="MAX77854" note="Signed readings at the battery terminals">
                <Facts
                  rows={[
                    ['Health', b.health || '—'],
                    ['Technology', b.technology || '—'],
                    ['Average current', fmt(b.current_avg ? +b.current_avg / 1000 : NaN, 0, ' mA')],
                    [
                      'USB / AC online',
                      [b.usb, b.ac].map((x) => (x === '1' ? 'Yes' : x === '0' ? 'No' : '—')).join(' / '),
                    ],
                    ['High-voltage flag', b.hv_charger_status || '—'],
                    [
                      'Battery role',
                      ma < 0
                        ? 'Supplying the system'
                        : ma > 0
                          ? 'Receiving charge'
                          : ma === 0
                            ? 'Balanced'
                            : 'Unknown',
                    ],
                    ['USB input power', 'Not measured'],
                  ]}
                />
              </Panel>
            </Grid>
            <div className={s.coilAdc != null ? 'grid gap-4 lg:grid-cols-[minmax(0,1.5fr)_minmax(0,1fr)]' : ''}>
              <Trend points={feed.points} power />
              {s.coilAdc != null && (
                <Panel title="Wireless coil thermistor" note="Raw ADC signal · Temperature calibration unavailable">
                  <Usage used={s.coilAdc} total={4095} label="counts" format={(n) => fmt(n, 0)} />
                  <Facts rows={[
                    ['ADC channel', '4'],
                    ['Signal', s.coilAdc >= 3900 ? 'Near full scale' : 'Reading available'],
                  ]} />
                </Panel>
              )}
            </div>
            {native ? (
              <Snapshot r={r} power />
            ) : (
              <Panel
                title="Power events"
                note="Latest driver messages · Tbat and Tchg in tenths of °C · Imax is a limit"
              >
                <pre className="live-pre">{s.powerlog.join('\n') || 'No recent records'}</pre>
              </Panel>
            )}
          </>
        )
      case 'storage':
        return (
          <>
            <Summary
              items={[
                ['Root used', fmt((100 * root[1]) / root[0], 2, '%')],
                ['Free', gib(root[2])],
                ['UFS read', s.disks.sda ? units(r.diskRate('sda', 2) * 512, false, true) : '—'],
                ['UFS write', s.disks.sda ? units(r.diskRate('sda', 6) * 512, false, true) : '—'],
              ]}
            />
            <Grid>
              <div className="grid content-start gap-4 min-w-0">
                <Panel title="Root filesystem" action={fsType && <Status tone="neutral">{fsType}</Status>}>
                  <Usage used={root[1]} total={root[0]} label="used" format={gib} />
                  <Facts rows={[
                    ['Device', fieldValue(device)],
                    ['Root directory', fieldValue(directory)],
                    ['Mount options', fieldValue(options)],
                    ['Available', gib(root[2])],
                  ]} />
                </Panel>
                <Panel title="Block device properties">
                  <Facts rows={[
                    ['UFS logical sector size', storageInfo.ufsSectorSize ? storageInfo.ufsSectorSize + ' B' : '—'],
                    ['UFS maximum discard', storageInfo.ufsDiscardMax ? units(Number(storageInfo.ufsDiscardMax)) : '—'],
                    ['microSD', sdPresent ? storageInfo.sdName || 'Present' : 'Not detected'],
                  ]} />
                  {sdPresent && <Facts rows={[
                    ['microSD type', fieldValue(storageInfo.sdType)],
                    ['microSD read-only', storageInfo.sdReadOnly === '1' ? 'Yes' : storageInfo.sdReadOnly === '0' ? 'No' : '—'],
                  ]} />}
                </Panel>
              </div>
              <Panel title="UFS link and power">
                <Facts
                  rows={[
                    ['Model', fieldValue(storageInfo.ufsModel)],
                    ['Vendor', fieldValue(storageInfo.ufsVendor)],
                    ['Revision', fieldValue(storageInfo.ufsRevision)],
                    ['Device state', fieldValue(storageInfo.ufsState)],
                    ['Link state', fieldValue(storageInfo.ufsLink)],
                    ['Runtime power', fieldValue(storageInfo.ufsRuntime)],
                    ['Link mode', fieldValue(storageInfo.ufsMode)],
                    ['Gear', fieldValue(storageInfo.ufsGear)],
                    ['Lanes', fieldValue(storageInfo.ufsLanes)],
                    ['Link rate series', fieldValue(storageInfo.ufsRate)],
                    ['Device power mode', fieldValue(storageInfo.ufsDevicePower)],
                  ]}
                />
              </Panel>
            </Grid>
            <Panel title="Block devices" note="Cumulative I/O since boot">
              <Table
                layout="metrics"
                columns={[
                  'Device',
                  'Capacity',
                  'Read / s',
                  'Write / s',
                  'Read total',
                  'Written total',
                  'Read IOPS',
                  'Write IOPS',
                  'In flight',
                ]}
                rows={Object.entries(s.disks).map(([k, [n, a]]) => [
                  k,
                  gib(n * 512),
                  units(r.diskRate(k, 2) * 512, false, true),
                  units(r.diskRate(k, 6) * 512, false, true),
                  units(+a[2] * 512),
                  units(+a[6] * 512),
                  fmt(r.diskRate(k, 0)),
                  fmt(r.diskRate(k, 4)),
                  a[8],
                ])}
              />
            </Panel>
            <a className="inline-link justify-self-start" href="#ram">
              Swap and ZRAM details <Icon name="chevron" />
            </a>
          </>
        )
      case 'network':
        return (
          <>
            <Summary
              items={[
                ['Wi-Fi download', speed(r.rate(dev, 0))],
                ['Wi-Fi upload', speed(r.rate(dev, 1))],
                ['Received', units(s.net[dev]?.[0])],
                ['Sent', units(s.net[dev]?.[1])],
              ]}
            />
            <Grid>
              <Panel
                title="Wireless link"
                action={<Status tone={wifi ? 'ok' : 'warn'}>{wifi ? 'Connected' : 'Offline'}</Status>}
              >
                <Facts
                  rows={[
                    ['Interface', dev || '—'],
                    ['SSID', field('SSID')],
                    ['Signal', field('signal')],
                    ['Frequency', fmt(+field('freq'), 0, ' MHz')],
                    ['RX bitrate', field('rx bitrate')],
                    ['TX bitrate', field('tx bitrate')],
                  ]}
                />
              </Panel>
              <Panel title="IPv4 addresses & routes">
                {native ? (
                  <Facts rows={[
                    ...addresses.map(([name, ip]): [string, string] => [name, ip]),
                    ['Default route', s.route || '—'],
                  ]} />
                ) : <pre className="live-pre">{s.ip + '\n\n' + s.route}</pre>}
              </Panel>
            </Grid>
            <Panel title="Interface traffic">
              <Table
                layout="metrics"
                columns={[
                  'Interface',
                  'Down',
                  'Up',
                  'Received',
                  'Sent',
                  'RX / TX packets',
                  'Errors ↓ / ↑',
                  'Drops ↓ / ↑',
                ]}
                rows={Object.entries(s.net).map(([k, [rx, tx, pi, po, ei, eo, di, dout]]) => [
                  k,
                  speed(r.rate(k, 0)),
                  speed(r.rate(k, 1)),
                  units(rx),
                  units(tx),
                  ...[
                    [pi, po],
                    [ei, eo],
                    [di, dout],
                  ].map((pair) => pair.map((v) => v?.toLocaleString() ?? '—').join(' / ')),
                ])}
              />
            </Panel>
          </>
        )
      case 'services':
        if (native) return <Services r={r} />
        return (
          <>
            <Grid>
              <Panel title="System services">
                <Facts
                  rows={Object.entries(s.services).map(([k, v]) => [
                    k,
                    <Status tone={v === 'active' ? 'ok' : v === 'failed' ? 'error' : 'neutral'}>{v}</Status>,
                  ])}
                />
              </Panel>
              <Panel title="Docker containers">
                {s.containers ? (
                  <Table
                    columns={['Name', 'Image', 'Status']}
                    rows={s.containers.split('\n').map((l) => l.split('\t'))}
                  />
                ) : (
                  <p className="p-4 muted">
                    {docker && s.containers !== null ? 'No containers reported' : 'Docker data unavailable'}
                  </p>
                )}
              </Panel>
            </Grid>
            <Processes r={r} />
          </>
        )
      case 'logs':
        return <Logs r={r} />
    }
  }
  return (
    <div className={prefs.compact ? 'page-stack tabular-nums dense' : 'page-stack tabular-nums'}>
      {warning}
      {content()}
    </div>
  )
}
