import { useEffect, useRef, useState } from 'react'
import { containers, cores, device, logs, number, processes, services, storage } from './data'
import type { Boot, LogEntry, Severity, Source } from './data'
import { ActivityChart, CoreGrid, Empty, Facts, Icon, Panel, Progress, SeverityLabel, Status } from './ui'

const currentLogs = logs.filter((entry) => entry.boot === 'current')

function MetricTiles() {
  const items = [
    { title: 'CPU load', value: '12', unit: '%', note: '8 / 8 cores online', icon: 'cpu', tone: 'green', page: 'cpu', ratio: 12 },
    { title: 'Memory used', value: '1.26', unit: 'GiB', note: '2.34 GiB available', icon: 'memory', tone: 'blue', page: 'ram', ratio: 35 },
    { title: 'UFS free', value: '16.8', unit: 'GiB', note: 'of 25.2 GiB USERDATA', icon: 'disk', tone: 'green', page: 'storage', ratio: 67 },
    { title: 'Peak temperature', value: '47.5', unit: '°C', note: 'Mongoose M1 cluster', icon: 'temp', tone: 'amber', page: 'cpu', ratio: 59.4 },
  ] as const
  return (
    <div className="metric-grid">
      {items.map((item) => (
        <a className="metric-tile" href={`#${item.page}`} key={item.title}>
          <div className="metric-top">
            <span className={`tinted-icon tinted-icon--${item.tone}`}><Icon name={item.icon} /></span>
            <span>{item.title}</span>
            <Icon className="metric-chevron" name="chevron" />
          </div>
          <div className="metric-value tabular-nums">{item.value}<span>{item.unit}</span></div>
          <Progress value={item.ratio} tone={item.tone} />
          <p>{item.note}</p>
        </a>
      ))}
    </div>
  )
}

function HealthPanel() {
  const items = [
    { icon: 'wifi', name: 'Wi-Fi', detail: 'wlp1s0 / −53 dBm', state: 'Connected', page: 'network' },
    { icon: 'box', name: 'Docker', detail: '1 container running', state: 'Running', page: 'services' },
    { icon: 'disk', name: 'Root filesystem', detail: '/dev/sda18 / ext4', state: 'UFS', page: 'storage' },
    { icon: 'usb', name: 'USB console', detail: 'CDC ACM / ttyGS0', state: 'Ready', page: 'cpu' },
    { icon: 'screen', name: 'OLED', detail: '60-second console idle timer', state: 'Blanked', page: 'cpu' },
  ]
  return (
    <Panel title="Device health">
      <div className="health-list">
        {items.map((item) => <a key={item.name} className="health-row" href={`#${item.page}`}>
          <span className="health-icon"><Icon name={item.icon} /></span>
          <span className="health-copy"><strong>{item.name}</strong><small>{item.detail}</small></span>
          <Status tone={item.icon === 'screen' ? 'neutral' : 'ok'}>{item.state}</Status>
        </a>)}
      </div>
    </Panel>
  )
}

function ProcessTable({ compact = false }: { compact?: boolean }) {
  const [query, setQuery] = useState('')
  const [sort, setSort] = useState<'cpu' | 'ram'>('cpu')
  const [descending, setDescending] = useState(true)
  const search = query.trim().toLowerCase()
  const matching = processes.filter((item) => [item.id, item.name, item.user, item.group].join(' ').toLowerCase().includes(search))
    .sort((a, b) => (descending ? b[sort] - a[sort] : a[sort] - b[sort]) || a.id - b.id)
  const visible = compact ? matching.slice(0, 5) : matching
  function changeSort(column: typeof sort) {
    setDescending(column === sort ? !descending : true)
    setSort(column)
  }
  return (
    <Panel title={compact ? 'Top processes' : 'System processes'}
      note={compact ? undefined : 'CPU is measured per core. 100% is one fully utilized core.'}
      action={compact ? <a href="#services" className="inline-link">View details <Icon name="chevron" /></a> : undefined}>
      {!compact && <div className="toolbar">
        <label className="search control"><Icon name="search" />
          <input value={query} onChange={(event) => setQuery(event.target.value)} placeholder="Search name, PID, user or service" aria-label="Search processes" />
        </label>
        <span className="muted">{matching.length} sample processes</span>
      </div>}
      {visible.length ? <div className="table-scroll"><table className="data-table">
        <thead><tr><th scope="col">Process</th><th scope="col">PID</th>{!compact && <th scope="col">User</th>}
          {(['cpu', 'ram'] as const).map((key) => <th scope="col" key={key} className="numeric" aria-sort={sort === key ? descending ? 'descending' : 'ascending' : 'none'}>
            <button className="table-sort" onClick={() => changeSort(key)}>
              {key.toUpperCase()}<Icon name={sort === key ? descending ? 'arrowdown' : 'arrowup' : 'sort'} />
            </button>
          </th>)}
          {!compact && <th scope="col">Status</th>}
        </tr></thead>
        <tbody>{visible.map((item) => <tr key={item.id}>
          <th scope="row"><strong>{item.name}</strong>{!compact && <small className="table-sub">{item.group}</small>}</th>
          <td className="tabular-nums">{item.id}</td>{!compact && <td>{item.user}</td>}
          <td className="numeric tabular-nums">{number.format(item.cpu)}%</td>
          <td className="numeric tabular-nums">{item.ram} MiB</td>
          {!compact && <td>Sleeping ({item.state})</td>}
        </tr>)}</tbody>
      </table></div> : <Empty>No processes match your search.</Empty>}
    </Panel>
  )
}

export function Overview() {
  return (
    <div className="page-stack">
      <div className="device-strip">
        <div><span>Device</span><strong>{device.name}</strong></div>
        <div><span>Operating system</span><strong>{device.os}</strong></div>
        <div><span>Kernel</span><strong>7.3 <small>hero2lte</small></strong></div>
        <div><span>Uptime</span><strong>{device.uptime}</strong></div>
      </div>
      <MetricTiles />
      <div className="grid min-w-0 gap-4 xl:grid-cols-[minmax(0,1.75fr)_minmax(0,1fr)]">
        <ActivityChart />
        <HealthPanel />
      </div>
      <div className="grid min-w-0 gap-4 xl:grid-cols-[minmax(0,1.35fr)_minmax(0,1fr)]">
        <Panel title="CPU cores" action={<Status>8 cores online</Status>}><CoreGrid /></Panel>
        <Panel title="Recent events" action={<a className="inline-link" href="#logs">View logs <Icon name="chevron" /></a>}>
          <div className="recent-list">{currentLogs.slice(0, 3).map((entry) => <a href={`#logs?entry=${entry.id}`} key={entry.id}>
            <span className={`event-icon ${entry.level === 'WARN' ? 'event-icon--warn' : ''}`}><Icon name={entry.level === 'WARN' ? 'alert' : 'info'} /></span>
            <span><strong>{entry.title}</strong><small>{entry.source} · {entry.time}</small></span>
            <Icon name="chevron" className="event-chevron" />
          </a>)}</div>
        </Panel>
      </div>
      <ProcessTable compact />
    </div>
  )
}

export function Hardware() {
  return (
    <div className="page-stack">
      <Panel title="CPU and DVFS" note="4 Cortex-A53 and 4 Mongoose M1 cores" action={<Status>{cores.length} / 8 cores online</Status>}>
        <CoreGrid detailed />
      </Panel>
      <div className="grid gap-4 lg:grid-cols-2">
        <Panel title="Thermals and clock policy">
          <Facts rows={[
            ['Cortex-A53 cluster', '42.0 °C'], ['Mongoose M1 cluster', '47.5 °C'],
            ['Battery temperature', '34.0 °C'], ['Charger IC temperature', 'Unavailable'],
            ['Thermal governor', 'step_wise'], ['Thermal throttling', <Status tone="neutral">Inactive</Status>],
            ['Sample software shutdown threshold', '105 °C'], ['Spectre v2 · Mongoose', <Status tone="warn">Vulnerable</Status>],
          ]}/>
        </Panel>
        <Panel title="Power, OLED and USB">
          <Facts rows={[
            ['Battery', '78%'], ['Battery voltage', '4.03 V'], ['Net battery current', 'Unavailable'], ['Power source', 'USB online'],
            ['Display', '1440 × 2560 · tty1'], ['OLED', 'Blank after 60 seconds of console idle'], ['Wake', 'Power button'],
            ['USB gadget', 'CDC ACM / ttyGS0'],
          ]}/>
        </Panel>
        <Panel title="Device information">
          <Facts rows={[
            ['Device', `${device.name} (${device.model})`], ['Board', device.board], ['SoC', device.soc],
            ['Operating system', device.os], ['Architecture', device.arch], ['Hostname', device.hostname],
            ['Kernel', device.kernel], ['Uptime', device.uptime], ['PID 1', 'systemd'],
          ]}/>
        </Panel>
      </div>
    </div>
  )
}

export function Memory() {
  return (
    <div className="page-stack">
      <div className="grid gap-4 lg:grid-cols-2">
        <Panel title="Memory clocks" note="Demo readings">
          <Facts rows={[['RAM (MIF)', '845 MHz'], ['Internal bus (INT)', '528 MHz']]} />
        </Panel>
        <Panel title="Memory and ZRAM">
          <Facts rows={[
            ['Total detected RAM', '3.60 GiB'], ['Available RAM', '2.34 GiB'],
            ['Page cache', '706 MiB'], ['Swap free', '474 MiB'], ['Swap total', '512 MiB'],
            ['Physical RAM used by ZRAM', '15 MiB'], ['Compression', 'LZ4'],
          ]} />
        </Panel>
      </div>
    </div>
  )
}

export function Storage() {
  return (
    <div className="page-stack">
      <Panel title="Storage devices" note="Capacity reported by the operating system">
        <div className="volume-grid">
          {storage.map((volume) => <article className="volume" key={volume.id}>
            <div className="volume-head">
              <span className="tinted-icon"><Icon name="disk" /></span>
              <div><h3>{volume.name}</h3><small className="mono">{volume.device}</small></div>
              <Status tone={volume.id === 'ufs' ? 'ok' : 'neutral'}>{volume.id === 'ufs' ? 'Active root' : 'Fallback'}</Status>
            </div>
            <div className="volume-body">
              <div className="volume-value tabular-nums">{number.format(volume.total)} GiB</div>
              {volume.used !== null && <Progress value={volume.used / volume.total * 100} />}
              <p>{volume.used === null ? 'Not mounted. Free space is unavailable.'
                : `${number.format(volume.used)} GiB used · ${number.format(volume.free!)} GiB free`}</p>
            </div>
            <Facts rows={[[ 'Filesystem', volume.fs ], ['Mount point', volume.mount], ['Mode', volume.mode]]} />
          </article>)}
        </div>
      </Panel>
      <div className="grid gap-4 lg:grid-cols-2">
        <Panel title="Boot order and fallback">
          <Facts rows={[
            ['Priority 1', 'Ubuntu 24.04 on UFS'], ['Priority 2', 'Debian 13 on UFS'],
            ['Priority 3', 'Debian 13 on microSD'], ['Ubuntu directory', '/ss7e-ubuntu2404'],
            ['Debian directory', '/ss7e-debian13'], ['Docker data', '/var/lib/docker'],
            ['containerd data', '/var/lib/containerd'],
          ]}/>
        </Panel>
        <Panel title="I/O and maintenance" action={<a href="#logs?q=UFS" className="inline-link">UFS logs <Icon name="chevron" /></a>}>
          <Facts rows={[
            ['UFS read / write', '380 / 126 KiB/s'], ['I/O errors in sample boot', '0'],
            ['Discard supported', 'Yes'], ['fstrim.timer', 'Enabled'],
            ['Last TRIM', 'No sample record'], ['SMART / wear', 'Unavailable'],
          ]}/>
        </Panel>
      </div>
    </div>
  )
}

export function Network() {
  return (
    <div className="page-stack">
      <div className="grid gap-4 lg:grid-cols-2">
        <Panel title="Wi-Fi" action={<Status>Connected</Status>}>
          <Facts rows={[
            ['Interface', 'wlp1s0'], ['Wi-Fi chipset', 'BCM4359 / PCIe'], ['SSID', 'SS7E-LAB'], ['Band', '2.4 GHz · channel 6'],
            ['Signal', '−53 dBm'], ['Link RX / TX', '144 / 130 Mbit/s'], ['Traffic RX / TX', '0.82 / 0.16 Mbit/s'],
            ['Received / sent since boot', '540 / 126 MiB'], ['Wi-Fi power save', 'Off'],
          ]}/>
        </Panel>
        <Panel title="Addresses and routing">
          <Facts rows={[
            ['IPv4 LAN', '192.168.1.83/24'], ['IPv6', 'Link-local only'], ['Gateway', '192.168.1.1'], ['DNS', '192.168.1.1'],
            ['Address assignment', 'DHCP'], ['Default route', 'wlp1s0'],
            ['Docker bridge', '172.17.0.1/16'], ['Public IP', 'Not checked'], ['Cloudflare Tunnel', <Status tone="neutral">Not installed</Status>],
          ]}/>
        </Panel>
      </div>
      <Panel title="Connection history" action={<a href="#logs?source=Wi-Fi" className="inline-link">Wi-Fi logs <Icon name="chevron" /></a>}>
        <Facts rows={[
          ['Last disconnect', '14:37:04'],
          ['DHCP restored', '14:37:09'],
          ['Sample recovery time', '5 seconds'],
          ['PCIe recoveries in sample boot', '0'],
        ]}/>
      </Panel>
    </div>
  )
}

export function Services() {
  return (
    <div className="page-stack">
      <Panel title="Container" note="Docker Engine 29.1.3 / overlayfs / cgroup v2" action={<Status>1 running</Status>}>
        <div className="table-scroll"><table className="data-table">
          <thead><tr>{['Container', 'Status', 'Published ports', 'CPU', 'RAM / limit', 'Restart'].map((label) => <th scope="col" key={label}>{label}</th>)}</tr></thead>
          <tbody>{containers.map((container) => <tr key={container.name}>
            <th scope="row"><strong>{container.name}</strong><small className="table-sub">{container.image}</small></th>
            <td><Status tone={container.state === 'Running' ? 'ok' : 'neutral'}>{container.state}</Status></td>
            <td className="mono">{container.bind}</td><td>{container.cpu}</td><td>{container.ram}</td><td>{container.restarts}</td>
          </tr>)}</tbody>
        </table></div>
      </Panel>
      <Panel title="systemd services">
        <div className="table-scroll"><table className="data-table">
          <thead><tr>{['Services', 'Status', 'Startup', 'Restart'].map((label) => <th scope="col" key={label}>{label}</th>)}</tr></thead>
          <tbody>{services.map((service) => <tr key={service.name}>
            <th scope="row"><strong>{service.title}</strong><small className="table-sub mono">{service.name}</small></th>
            <td><Status tone={service.state === 'Not installed' ? 'neutral' : 'ok'}>{service.state}</Status></td>
            <td>{service.boot}</td><td>{service.restarts ?? '—'}</td>
          </tr>)}</tbody>
        </table></div>
      </Panel>
      <ProcessTable />
    </div>
  )
}

function formatLog(entry: LogEntry) {
  return `[${entry.time}] [${entry.level}] [${entry.source}] ${entry.title}\n${entry.detail}`
}

function downloadLogs(entries: LogEntry[]) {
  const file = new Blob([entries.map(formatLog).join('\n\n')], { type: 'text/plain;charset=utf-8' })
  const url = URL.createObjectURL(file)
  const link = document.createElement('a')
  link.href = url
  link.download = 'ss7e-sample-logs.log'
  link.click()
  window.setTimeout(() => URL.revokeObjectURL(url), 1000)
}

function LogDetail({ entry, onClose }: { entry: LogEntry; onClose: () => void }) {
  const dialog = useRef<HTMLDialogElement>(null)
  const [notice, setNotice] = useState('')
  useEffect(() => { dialog.current?.showModal() }, [])
  return <dialog ref={dialog} className="log-dialog" aria-labelledby="log-detail-title" onClose={onClose}
    onClick={(event) => { if (event.target === event.currentTarget) event.currentTarget.close() }}>
    <div className="dialog-inner">
      <header><div className="dialog-title">
        <SeverityLabel level={entry.level} />
        <h2 id="log-detail-title">{entry.title}</h2>
        <p>{entry.time} · {entry.source} · {entry.boot === 'current' ? 'Current boot' : 'Previous boot'}</p>
      </div><button className="control icon-button" type="button" aria-label="Close log details" onClick={() => dialog.current?.close()}><Icon name="close" /></button></header>
      <pre>{entry.detail}</pre>
      <footer>
        <span className="muted" role="status">{notice}</span>
        <button className="control" onClick={async () => {
          try {
            await navigator.clipboard.writeText(formatLog(entry))
            setNotice('Log copied')
          } catch {
            setNotice('Clipboard access was denied by the browser')
          }
        }}><Icon name="copy" /> Copy</button>
      </footer>
    </div>
  </dialog>
}

export function LogPage({ params }: { params: URLSearchParams }) {
  const initialEntry = logs.find((item) => item.id === params.get('entry'))
  const [selected, setSelected] = useState<LogEntry | undefined>(initialEntry)
  const [boot, setBoot] = useState<Boot>(initialEntry?.boot ?? 'current')
  const [level, setLevel] = useState<Severity | ''>('')
  const [source, setSource] = useState(params.get('source') ?? '')
  const [query, setQuery] = useState(params.get('q') ?? '')
  const search = query.trim().toLowerCase()
  const matches = logs.filter((entry) => entry.boot === boot
    && (!level || entry.level === level) && (!source || entry.source === source)
    && [entry.title, entry.detail, entry.source].join(' ').toLowerCase().includes(search))
  const sources: Source[] = ['Kernel', 'Wi-Fi', 'Docker', 'systemd', 'pstore']
  return (
    <div className="page-stack">
      {boot === 'previous' && <div className="notice"><Icon name="alert" />
        <span><strong>The previous sample boot ended unexpectedly.</strong> The surviving records do not identify the reset cause.</span>
      </div>}
      <Panel title="System logs" action={
        <button className="control" disabled={!matches.length} onClick={() => downloadLogs(matches)}>
          <Icon name="download" /> Download logs
        </button>
      }>
        <div className="toolbar log-toolbar">
          <label className="search control"><Icon name="search" />
            <input aria-label="Search logs" placeholder="Search messages, e.g. PCIe or UFS" value={query} onChange={(event) => setQuery(event.target.value)} />
          </label>
          <select className="control" aria-label="Boot session" value={boot} onChange={(event) => setBoot(event.target.value as Boot)}>
            <option value="current">Current boot</option><option value="previous">Previous boot</option>
          </select>
          <select className="control" aria-label="Log source" value={source} onChange={(event) => setSource(event.target.value)}>
            <option value="">All sources</option>{sources.map((name) => <option key={name}>{name}</option>)}
          </select>
          <select className="control" aria-label="Severity" value={level} onChange={(event) => setLevel(event.target.value as Severity | '')}>
            <option value="">All levels</option>{['INFO', 'WARN', 'ERROR'].map((name) => <option key={name}>{name}</option>)}
          </select>
        </div>
        {matches.length ? <div className="table-scroll"><table className="data-table log-table">
          <thead><tr>{['Time', 'Level', 'Source', 'Message'].map((label) => <th scope="col" key={label}>{label}</th>)}</tr></thead>
          <tbody>{matches.map((entry) => <tr key={entry.id}>
            <td className="tabular-nums">{entry.time}</td><td><SeverityLabel level={entry.level} /></td><td>{entry.source}</td>
            <td><button className="log-open" onClick={() => setSelected(entry)}><span>{entry.title}</span><Icon name="chevron" /></button></td>
          </tr>)}</tbody>
        </table></div> : <Empty>No logs match these filters.</Empty>}
        <p className="table-foot" aria-live="polite">{matches.length} sample events</p>
      </Panel>
      {selected && <LogDetail key={selected.id} entry={selected} onClose={() => setSelected(undefined)} />}
    </div>
  )
}
