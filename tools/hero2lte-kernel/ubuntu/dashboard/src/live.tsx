import { defaults, Limit, Preferences } from './settings'
import { useContext, useEffect, useState, useId, useRef } from 'react'
import type { ReactNode } from 'react'
import { Panel, Facts, Icon, Progress, Status, Empty } from './ui'
export { Grid, Cores, Processes, Trend, Table, celsius, fmt, gib, time, minutes }
export type { Feed, Reading }

type Sample = {
  boot: string
  uptime: number
  kernel: string
  hostname: string
  os: string
  cpu: Record<string, number[]>
  temp: Record<string, number>
  thermal?: Record<string, number | null>
  cores: number[][]
  residency?: Record<string, number>[]
  idle?: [number | null, number | null][]
  idleSampleUs?: number
  load: string
  mem: Record<string, number>
  mifMHz?: number | null
  intClock?: {
    bus0?: number | null
    cur_freq: number | null
    min_freq: number | null
    max_freq: number | null
    governor: string
  }
  cpuPolicy?: {
    scaling_governor: string
    scaling_driver: string
    affected_cpus: string
    cpuinfo_min_freq: number | null
    cpuinfo_max_freq: number | null
  }[]
  onlineCPU?: string
  idleDriver?: string
  idleGovernor?: string
  ps: [number, string, string, string, number, number, string, number?, number?, number?][]
  units?: [string, string, string, string][]
  psTime?: number
  diskTime?: number
  netTime?: number
  hz: number
  root: number[]
  source: string
  disks: Record<string, [number, string[]]>
  zram: string
  swap: string
  zramAlgorithm?: string
  zramCapacity?: number | null
  storageInfo?: Record<string, string>
  net: Record<string, number[]>
  dev: string
  link: string
  ip: string
  route: string
  battery: Record<string, string>
  coilAdc?: number | null
  services: Record<string, string>
  containers: string | null
  events: [number, string, number, string][]
  oled: string
  powerlog: string[]
}
const fmt = (v: number, n = 1, s = '') => (Number.isFinite(v) ? v.toFixed(n) + s : '—')
const gib = (v: number) => fmt(v / 2 ** 30, 2, ' GiB')
const celsius = (v: number) => fmt(v, 1, ' °C')
const time = (ms: number) => new Date(ms).toLocaleTimeString('en-GB')
const minutes = (s: number) => Math.floor(s / 3600) + 'h ' + (Math.floor(s / 60) % 60) + 'm'
type IdleValue = { percent: number; held: boolean }

function measure(s: Sample, prev?: Sample, idle?: (IdleValue | undefined)[][]) {
  const dt = prev ? s.uptime - prev.uptime : 0
  const clocks = s.residency?.map((ticks, cluster) => {
    const previous = prev?.residency?.[cluster]
    if (!previous || dt <= 0 || dt > 18) return
    const deltas = Object.entries(ticks).map(([khz, count]) => [Number(khz) / 1000, count - previous[khz]])
    const total = deltas.reduce((sum, [, n]) => sum + n, 0)
    if (!(total > 0) || deltas.some(([, n]) => n < 0)) return
    const max = s.cores[cluster * 4][2]
    return {
      mean: deltas.reduce((sum, [mhz, n]) => sum + mhz * n, 0) / total,
      atMax: (100 * deltas.reduce((sum, [mhz, n]) => sum + (mhz >= max ? n : 0), 0)) / total,
    }
  })
  const load = (id: string) => {
    const a = s.cpu[id],
      b = prev?.cpu[id]
    if (!a || !b || a[0] <= b[0]) return NaN
    return Math.min(100, Math.max(0, 100 * (1 - (a[1] - b[1]) / (a[0] - b[0]))))
  }
  const b = s.battery
  const ma = b.current_now ? +b.current_now / 1000 : NaN
  const volts = b.voltage_now ? +b.voltage_now / 1e6 : NaN
  const watts = (ma * volts) / 1000
  const ram = 100 * (1 - s.mem.MemAvailable / s.mem.MemTotal)
  const peak = Math.max(...['mngs-cpu', 'apollo-cpu'].map((k) => s.temp[k]).filter(Number.isFinite))
  const old = new Map(prev?.ps.map((row) => [row[0], row]))
  const psDt = (s.psTime ?? s.uptime) - (prev?.psTime ?? prev?.uptime ?? NaN)
  const processes = s.ps.map(([pid, name, user, state, rss, ticks, start, parent, threads, nice]) => {
    const p = old.get(pid)
    return {
      pid,
      parent,
      threads,
      nice,
      start,
      age: s.uptime - Number(start) / s.hz,
      seconds: ticks / s.hz,
      name,
      user,
      state,
      rss,
      cpu: p && p[6] === start && psDt > 0 ? (100 * (ticks - p[5])) / s.hz / psDt : NaN,
    }
  })
  function speed(now: number, before: number, seconds: number) {
    return seconds > 0 && now >= before ? (now - before) / seconds : NaN
  }
  const netDt = (s.netTime ?? s.uptime) - (prev?.netTime ?? prev?.uptime ?? NaN)
  const diskDt = (s.diskTime ?? s.uptime) - (prev?.diskTime ?? prev?.uptime ?? NaN)
  const rate = (dev: string, i: number) => speed(s.net[dev]?.[i], Number(prev?.net[dev]?.[i]), netDt)
  const diskRate = (dev: string, i: number) =>
    speed(+s.disks[dev][1][i], Number(prev?.disks?.[dev]?.[1][i]), diskDt)
  return {
    s,
    clocks,
    idle,
    load,
    ram,
    peak,
    volts,
    ma,
    watts,
    processes,
    rate,
    diskRate,
    point: {
      t: s.uptime, CPU: load('cpu'), RAM: ram, Heat: peak, Battery: watts,
      MIF: s.mifMHz ?? NaN, BUS0: s.intClock?.bus0 ?? NaN, 'INT OPP': s.intClock?.cur_freq ?? NaN,
    },
  }
}
type Reading = ReturnType<typeof measure>
type Point = Reading['point']
type Feed = ReturnType<typeof useTelemetry>
function parseSample(data: string): Sample {
  return {
    cpu: {},
    temp: {},
    cores: [],
    mem: {},
    load: '',
    ps: [],
    root: [],
    source: '',
    net: {},
    link: '',
    battery: {},
    services: {},
    events: [],
    ...JSON.parse(data),
  }
}

type History = { previous?: Sample; points: Point[] }
function appendOverview(history: History, s: Sample) {
  const prev = history.previous
  const same = prev?.boot === s.boot && s.uptime >= prev.uptime
  if (same && prev.uptime === s.uptime) return history.points
  const point = measure(s, same ? prev : undefined).point
  const points = same ? history.points.filter((x) => s.uptime - x.t < 3600) : []
  points.push(point)
  history.previous = s
  history.points = points
  return points
}

export function useTelemetry(enabled: boolean, page: string, prefs = defaults, keepOverview = false) {
  const history = useRef<History>({ points: [] })
  // Only the app-level feed owns history. Keep one subscription across detail pages.
  const background = keepOverview && page !== 'overview'
  useEffect(() => {
    if (!background) return
    let stream: EventSource | undefined
    const stop = () => {
      stream?.close()
      stream = undefined
    }
    const start = () => {
      if (stream) return
      const src = new EventSource('/events/trend' + (prefs.interval ? '?min=' + prefs.interval : ''))
      stream = src
      src.onmessage = (event) => {
        if (stream === src) appendOverview(history.current, parseSample(event.data))
      }
    }
    start()
    window.addEventListener('pagehide', stop)
    window.addEventListener('pageshow', start)
    return () => {
      stop()
      window.removeEventListener('pagehide', stop)
      window.removeEventListener('pageshow', start)
    }
  }, [background, prefs.interval])

  const [data, set] = useState<{ reading?: Reading; points: Point[]; last?: Date; page?: string }>({
    points: [],
  })
  const [error, fail] = useState(page ? 'Connecting to the S7 edge…' : 'Connecting to the USB console…')
  const [nonce, reload] = useState(0)
  useEffect(() => {
    if (!enabled) return
    if (page) {
      let stream: EventSource | undefined
      let idleSamples: Sample[] = []
      const lastIdle = new Map<string, { percent: number; stamp: number }>()
      let idleBoot: string | undefined
      const stop = () => {
        stream?.close()
        stream = undefined
        idleSamples = []
        lastIdle.clear()
      }
      const start = () => {
        if (stream) return
        const src = new EventSource(
          '/events/' + page + (prefs.interval && page !== 'logs' ? '?min=' + prefs.interval : ''),
        )
        stream = src
        src.onerror = () => {
          if (stream === src) fail('Connection interrupted. Retrying…')
        }
        src.onmessage = (event) => {
          if (stream !== src) return
          const s = parseSample(event.data)
          const overview = page === 'overview' ? appendOverview(history.current, s) : undefined
          const stamp = s.idleSampleUs
          if (idleBoot !== s.boot) {
            idleBoot = s.boot
            lastIdle.clear()
            idleSamples = []
          }
          if (stamp !== undefined) {
            idleSamples = idleSamples.filter(
              (sample) => sample.boot === s.boot && stamp - sample.idleSampleUs! <= 15e6,
            )
          }
          const idle =
            stamp === undefined
              ? undefined
              : s.idle?.map((states, cpu) =>
                  states.map((now, index) => {
                    const key = cpu + ':' + index
                    if (now == null) {
                      lastIdle.delete(key)
                      return
                    }
                    for (const start of idleSamples) {
                      const window = stamp - start.idleSampleUs!
                      const before = start.idle?.[cpu]?.[index]
                      if (window < 5e6 || before == null || now < before) continue
                      const percent = Math.min(100, (100 * (now - before)) / window)
                      lastIdle.set(key, { percent, stamp })
                      return { percent, held: false }
                    }
                    const cached = lastIdle.get(key)
                    if (cached && stamp - cached.stamp <= 30e6) return { percent: cached.percent, held: true }
                  }),
                )
          if (stamp !== undefined && idleSamples.at(-1)?.idleSampleUs !== stamp) idleSamples.push(s)
          fail('')
          set((old) => {
            const prev = old.page === page ? old.reading?.s : undefined
            const same = prev?.boot === s.boot && s.uptime > prev.uptime
            const reading = measure(s, same ? prev : undefined, idle)
            if (overview) return { page, reading, points: overview, last: new Date() }
            const points = same ? old.points.filter((x) => s.uptime - x.t < 3600) : []
            if (page === 'power' || page === 'ram') points.push(reading.point)
            return { page, reading, points, last: new Date() }
          })
        }
      }
      start()
      window.addEventListener('pagehide', stop)
      window.addEventListener('pageshow', start)
      return () => {
        stop()
        window.removeEventListener('pagehide', stop)
        window.removeEventListener('pageshow', start)
      }
    }
    let done = false,
      timer: number
    async function update() {
      try {
        const response = await fetch('/api/snapshot', {
          cache: 'no-store',
          signal: AbortSignal.timeout(4500),
        })
        const {
          sample: s,
          error,
          age,
        }: { sample: Sample | null; error: string; age: number } = await response.json()
        if (done) return
        fail(error || (!s || age > 14 ? 'No fresh telemetry. Check the USB connection.' : ''))
        if (s)
          set((old) => {
            const p = old.reading?.s
            const same = p?.boot === s.boot
            if (same && p.uptime >= s.uptime) return old
            const reading = measure(s, same ? p : undefined)
            const points = same ? old.points.filter((x) => s.uptime - x.t < 3600) : []
            return { reading, points: [...points, reading.point], last: new Date(Date.now() - age * 1000) }
          })
      } catch {
        if (!done) fail('Monitor unavailable. Start the local server on this PC.')
      }
      if (!done) timer = window.setTimeout(update, 2500)
    }
    update()
    return () => {
      done = true
      clearTimeout(timer)
    }
  }, [enabled, nonce, page, prefs.interval])
  if (page && data.page !== page)
    return {
      points: [] as Point[],
      reading: undefined,
      last: undefined,
      error: 'Connecting to the S7 edge…',
      refresh: () => reload((x) => x + 1),
    }
  return { ...data, error, refresh: () => reload((x) => x + 1) }
}

type Metric = Exclude<keyof Point, 't'>
const units = { CPU: '%', RAM: '%', Heat: ' °C', Battery: ' W', MIF: ' MHz', BUS0: ' MHz', 'INT OPP': ' MHz' }

function Trend({ points, power = false, clocks = false }: { points: Point[]; power?: boolean; clocks?: boolean }) {
  const tabs: Metric[] = clocks ? ['MIF', 'BUS0', 'INT OPP'] : ['CPU', 'RAM', 'Heat', 'Battery']
  const [metric, select] = useState<Metric>(power ? 'Battery' : tabs[0])
  const [span, range] = useState(300)
  const [hover, focus] = useState<number>()
  const id = useId()
  const plot = useRef<HTMLDivElement>(null)
  const [width, resize] = useState(700)
  useEffect(() => {
    const obs = new ResizeObserver(([entry]) => resize(Math.max(250, entry.contentRect.width)))
    obs.observe(plot.current!)
    return () => obs.disconnect()
  }, [])
  const right = width - 22
  const end = points.at(-1)!.t
  const data = points.filter((p) => end - p.t <= span && Number.isFinite(p[metric]))
  const values = data.map((p) => p[metric])
  const low = metric === 'Battery' ? Math.min(0, Math.floor(Math.min(...values))) : 0
  const peak = Math.max(...values)
  const high = metric === 'Battery' ? Math.max(1, Math.ceil(peak))
    : clocks ? Math.max(metric === 'MIF' ? 2000 : 800, Math.ceil(peak / 400) * 400)
    : metric === 'CPU' ? [10, 20, 40, 60, 80, 100].find((limit) => peak <= limit) ?? 100
    : Math.max(100, peak)
  const start = data[0]?.t ?? end
  const x = (p: Point) => 44 + ((right - 44) * (p.t - start)) / Math.max(1, end - start)
  const y = (v: number) => 135 - (121 * (v - low)) / (high - low)
  const unit = units[metric]
  const current = data[hover ?? -1] ?? data.at(-1)
  const line = data
    .map((p, i) => (i && p.t - data[i - 1].t < 18 ? 'L' : 'M') + x(p) + ' ' + y(p[metric]))
    .join(' ')
  return (
    <Panel
      title={clocks ? 'Clock history' : power ? 'Net battery power' : 'System activity'}
      action={
        <select
          className="control"
          aria-label="History window"
          value={span}
          onChange={(e) => {
            range(+e.target.value)
            focus(undefined)
          }}
        >
          {[60, 300, 900, 3600].map((n) => (
            <option key={n} value={n}>
              Last {n / 60} min
            </option>
          ))}
        </select>
      }
    >
      <div
        ref={plot}
        className={
          'chart-body ' + (metric === 'RAM' || metric === 'MIF' ? 'chart--blue'
            : metric === 'Heat' || metric === 'BUS0' ? 'chart--violet' : '')
        }
      >
        <div className="flex flex-wrap items-center justify-between gap-2">
          {power ? (
            <span className="muted">Positive into cell · Negative out</span>
          ) : (
            <div className="segmented">
              {tabs.map((m) => (
                <button
                  key={m}
                  aria-pressed={metric === m}
                  onClick={() => {
                    select(m)
                    focus(undefined)
                  }}
                >
                  {m}
                </button>
              ))}
            </div>
          )}
          <strong className="chart-reading">
            <span className="chart-dot" />
            {current ? fmt(current[metric], clocks ? 0 : metric === 'Battery' ? 2 : 1, unit) : '—'}
          </strong>
        </div>
        {data.length < 2 ? (
          <div className="h-[155px] grid place-items-center muted">{data.length ? 'Waiting for the next sample…' : 'Waiting for data…'}</div>
        ) : (
          <svg
            className="chart-svg"
            viewBox={'0 0 ' + width + ' 158'}
            role="img"
            aria-label={metric + ' trend'}
            onPointerLeave={() => focus(undefined)}
            onPointerMove={(e) => {
              const rect = e.currentTarget.getBoundingClientRect(),
                cursor = ((e.clientX - rect.left) * width) / rect.width
              focus(
                data.reduce(
                  (best, p, i) => (Math.abs(x(p) - cursor) < Math.abs(x(data[best]) - cursor) ? i : best),
                  0,
                ),
              )
            }}
          >
            <defs>
              <linearGradient id={id} x2="0" y2="1">
                <stop stopColor="currentColor" stopOpacity=".21" />
                <stop offset="1" stopColor="currentColor" stopOpacity=".02" />
              </linearGradient>
            </defs>
            {[0, 0.25, 0.5, 0.75, 1].map((f) => {
              const v = low + (high - low) * f
              return (
                <g key={f}>
                  <line x1="44" x2={right} y1={y(v)} y2={y(v)} className="chart-rule" />
                  <text x="36" y={y(v) + 4} textAnchor="end" className="chart-text">
                    {+v.toFixed(2)}
                  </text>
                  {(f % 0.5 === 0 || (end - start >= 4 && width > 360)) && (
                    <text x={44 + (right - 44) * f} y="154" className="chart-text" textAnchor="middle">
                      {f === 1 ? 'Now' : '−' + Math.round((end - start) * (1 - f)) + 's'}
                    </text>
                  )}
                </g>
              )
            })}
            {low < 0 && <path d={'M44 ' + y(0) + 'H' + right} className="chart-guide" />}
            {!line.slice(1).includes('M') && (
              <path d={line + ' L' + right + ' 135 L44 135 Z'} fill={'url(#' + id + ')'} />
            )}
            <path d={line} fill="none" stroke="currentColor" strokeWidth="2.4" strokeLinejoin="round" />
            {current && (
              <g>
                <line x1={x(current)} x2={x(current)} y1="14" y2="135" className="chart-guide" />
                <circle cx={x(current)} cy={y(current[metric])} r="4" fill="currentColor" />
              </g>
            )}
          </svg>
        )}
        <div className="flex justify-between muted text-xs">
          <span>{data.length} {data.length === 1 ? 'sample' : 'samples'} · This session</span>
          <span>
            {current && hover != null
              ? Math.round(end - current.t) + 's ago'
              : 'Peak ' + fmt(peak, clocks ? 0 : 2, unit)}
          </span>
        </div>
      </div>
    </Panel>
  )
}

function Grid({ children }: { children: ReactNode }) {
  return <div className="grid min-w-0 gap-4 lg:grid-cols-2">{children}</div>
}
function Table({ columns, rows, layout = 'plain' }: {
  columns: string[]
  rows: ReactNode[][]
  layout?: 'plain' | 'metrics' | 'journal' | 'services' | 'sensors'
}) {
  return rows.length ? (
    <div className={`table-scroll table-${layout}`}>
      <table className="data-table">
        <thead>
          <tr>
            {columns.map((c) => (
              <th key={c}>{c}</th>
            ))}
          </tr>
        </thead>
        <tbody>
          {rows.map((r, i) => (
            <tr key={i}>
              {r.map((v, j) => (
                <td key={j} data-label={columns[j]}>{v}</td>
              ))}
            </tr>
          ))}
        </tbody>
      </table>
    </div>
  ) : (
    <Empty>No records available.</Empty>
  )
}

function Cores({ r }: { r: Reading }) {
  return (
    <Panel
      title="CPU cores"
      note={
        r.s.idle
          ? 'Instant clock · Idle states use the last 5–15 s'
          : 'Load over the interval · Clock at sample time'
      }
      action={<Status>{Object.keys(r.s.cpu).length - 1} / 8 online</Status>}
    >
      <div className="core-grid">
        {['Cortex-A53', 'Mongoose M1'].map((name, c) => (
          <div className="core-group" key={name}>
            <div className="core-title">
              <div>
                <span className={'cluster-dot ' + (c ? 'cluster-dot--violet' : '')} />
                <h3>{name}</h3>
              </div>
              <span>{celsius(r.s.temp[c ? 'mngs-cpu' : 'apollo-cpu'])}</span>
            </div>
            {r.s.cores.slice(c * 4, c * 4 + 4).map(([freq], i) => {
              const n = c * 4 + i,
                v = r.load('cpu' + n)
              return (
                <div key={n} className="core-row">
                  <span>CPU {n}</span>
                  <Progress value={v || 0} tone={c ? 'violet' : 'green'} />
                  <b>{fmt(v, 2, '%')}</b>
                  <span className="core-freq">{fmt(freq, 0, ' MHz')}</span>
                  {r.s.idle && (
                    <div className="core-idle">
                      {['WFI', 'C2'].map((label, index) => {
                        const value = r.idle?.[n]?.[index]
                        return (
                          <span key={label} title={value?.held ? 'Last valid sample' : undefined}>
                            {label} <b>{fmt(value?.percent ?? NaN, 2, '%')}</b>
                            {value?.held && <span aria-label="last valid sample"> *</span>}
                          </span>
                        )
                      })}
                    </div>
                  )}
                </div>
              )
            })}
            <div className="core-foot">
              <span>Policy range</span>
              <span>{r.s.cores[c * 4].slice(1).join(' – ')} MHz</span>
            </div>
            <div className="core-foot">
              <span>Avg {fmt(r.clocks?.[c]?.mean ?? NaN, 0, ' MHz')}</span>
              <span>At max {fmt(r.clocks?.[c]?.atMax ?? NaN, 1, '%')}</span>
            </div>
          </div>
        ))}
      </div>
    </Panel>
  )
}

function Processes({ r, short = false }: { r: Reading; short?: boolean }) {
  const labels: Record<string, string> = {
    S: 'Sleeping',
    R: 'Running',
    D: 'I/O wait',
    Z: 'Zombie',
    T: 'Stopped',
    I: 'Idle',
  }
  const [limit, setLimit] = useState(useContext(Preferences).limit)
  const [state, setState] = useState('')
  const [selected, select] = useState('')
  const [q, search] = useState(''),
    [order, sort] = useState<'cpu' | 'rss'>('cpu'),
    [desc, reverse] = useState(true)
  const rows = r.processes
    .filter((p) => !state || state === p.state)
    .filter((p) => [p.name, p.pid, p.user].join(' ').toLowerCase().includes(q.toLowerCase()))
    .sort((a, b) => ((b[order] || 0) - (a[order] || 0)) * (desc ? 1 : -1) || a.pid - b.pid)
  const key = (p: (typeof rows)[number]) => p.pid + '/' + p.start
  const visible = rows.slice(0, short ? 5 : limit || undefined)
  const detail = rows.find((p) => key(p) === selected)
  const button = (field: 'cpu' | 'rss', label: string) => (
    <button
      className="table-sort"
      onClick={() => {
        sort(field)
        reverse(order !== field || !desc)
      }}
    >
      {label}
      <Icon name={field === order ? (desc ? 'arrowdown' : 'arrowup') : 'sort'} />
    </button>
  )
  return (
    <Panel
      title={short ? 'Top processes' : 'User-space processes'}
      note={short ? undefined : '100% = one core · Memory shows resident size'}
      action={
        short ? (
          <a href="#services" className="inline-link">
            View all <Icon name="chevron" />
          </a>
        ) : (
          <span>
            {visible.length} of {rows.length}
          </span>
        )
      }
    >
      {!short && (
        <div className="toolbar">
          <input
            className="control"
            placeholder="Find process, user or PID"
            aria-label="Find process"
            value={q}
            onChange={(e) => search(e.target.value)}
          />
          <select
            className="control"
            aria-label="Process state"
            value={state}
            onChange={(e) => setState(e.target.value)}
          >
            <option value="">All states</option>
            {Array.from(new Set(r.processes.map((p) => p.state)))
              .sort()
              .map((v) => (
                <option key={v} value={v}>
                  {labels[v] || v}
                </option>
              ))}
          </select>
          <Limit label="Process limit" value={limit} change={setLimit} />
        </div>
      )}
      {detail && (
        <Facts
          rows={[
            ['Process', detail.name + ' · PID ' + detail.pid],
            ['Parent PID', detail.parent],
            ['Threads', detail.threads],
            ['Nice', detail.nice],
            ['Elapsed', minutes(detail.age)],
            ['CPU time', fmt(detail.seconds, 2, ' s')],
          ]}
        />
      )}
      <div className="table-scroll table-processes">
        <table className="data-table">
          <thead>
            <tr>
              <th>Process</th>
              <th>PID</th>
              <th>User</th>
              <th>{button('cpu', 'CPU')}</th>
              <th>{button('rss', 'RAM')}</th>
              <th>State</th>
            </tr>
          </thead>
          <tbody>
            {!visible.length && (
              <tr>
                <td colSpan={6}>No matching processes</td>
              </tr>
            )}
            {visible.map((p) => (
              <tr key={p.pid}>
                <th>
                  {short ? (
                    p.name
                  ) : (
                    <button
                      className="inline-link"
                      aria-expanded={detail === p}
                      onClick={() => select(detail === p ? '' : key(p))}
                    >
                      {p.name}
                    </button>
                  )}
                </th>
                <td>{p.pid}</td>
                <td>{p.user}</td>
                <td>{fmt(p.cpu, 2, '%')}</td>
                <td>{p.rss} MiB</td>
                <td>{labels[p.state] || p.state}</td>
              </tr>
            ))}
          </tbody>
        </table>
      </div>
    </Panel>
  )
}
