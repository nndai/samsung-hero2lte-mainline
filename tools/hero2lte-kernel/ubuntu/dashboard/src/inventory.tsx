import { useContext, useEffect, useRef, useState } from 'react'
import { Panel, Status, Facts } from './ui'
import { Preferences, Limit } from './settings'
import { Table, Processes, useTelemetry } from './live'
import type { Reading } from './live'

export function Summary({ items }: { items: [string, string][] }) {
  return (
    <div className="device-strip summary">
      {items.map(([name, value]) => (
        <div key={name}>
          <span>{name}</span>
          <strong>{value}</strong>
        </div>
      ))}
    </div>
  )
}

function Inventory({ r, containers }: { r: Reading; containers?: string }) {
  const [limit, setLimit] = useState(useContext(Preferences).limit)
  const [search, setSearch] = useState('')
  const [filter, setFilter] = useState('')
  const [selected, select] = useState('')
  const [order, sort] = useState('Priority')
  const docker = containers !== undefined
  const units = r.s.units ?? Object.keys(r.s.services).map((name) => [name, '', '', ''])
  const entries = docker
    ? containers
        .split('\n')
        .filter(Boolean)
        .map((line) => {
          const [name, image = '', status = ''] = line.split('\t')
          return { name, state: status.split(' ')[0], description: image, sub: status, load: '' }
        })
    : units.map(([name, load, sub, description]) => ({
        name,
        load,
        sub,
        description,
        state: r.s.services[name],
      }))
  const rank = (state: string) => (state === 'failed' ? 0 : ['active', 'Up'].includes(state) ? 1 : 2)
  const rows = entries
    .filter(
      (item) =>
        (!filter || item.state === filter) &&
        Object.values(item).join(' ').toLowerCase().includes(search.trim().toLowerCase()),
    )
    .sort(
      (a, b) => (order === 'Priority' ? rank(a.state) - rank(b.state) : 0) || a.name.localeCompare(b.name),
    )
  const visible = rows.slice(0, limit || undefined)
  const detail = rows.find((item) => item.name === selected)
  const label = docker ? 'Container' : 'Service'
  return (
    <Panel
      title={docker ? 'Docker containers' : 'System services'}
      note={
        docker
          ? 'Last requested snapshot · Up to 128 containers'
          : 'Loaded systemd units · Failed first by default · Updated every 15 s'
      }
      action={
        <span className="muted text-xs">
          {visible.length} of {rows.length}
        </span>
      }
    >
      <div className="toolbar">
        <input
          className="control grow"
          aria-label={label + ' search'}
          placeholder={docker ? 'Find name or image' : 'Find service or description'}
          value={search}
          onChange={(e) => setSearch(e.target.value)}
        />
        <select
          className="control"
          aria-label={label + ' state'}
          value={filter}
          onChange={(e) => setFilter(e.target.value)}
        >
          <option value="">All states</option>
          {Array.from(new Set([...entries.map((item) => item.state), filter]))
            .filter(Boolean)
            .sort()
            .map((state) => (
              <option key={state}>{state}</option>
            ))}
        </select>
        <select
          className="control"
          aria-label={label + ' order'}
          value={order}
          onChange={(e) => sort(e.target.value)}
        >
          <option>Priority</option>
          <option>Name</option>
        </select>
        <Limit label={label + ' limit'} value={limit} change={setLimit} />
      </div>
      {detail && (
        <Facts
          rows={
            docker
              ? [
                  ['Name', detail.name],
                  ['Image', detail.description],
                  ['Status', detail.sub],
                ]
              : [
                  ['Unit', detail.name + '.service'],
                  ['Description', detail.description],
                  ['Load state', detail.load],
                  ['Runtime', detail.state + ' · ' + detail.sub],
                ]
          }
        />
      )}
      <Table
        layout={docker ? 'metrics' : 'services'}
        columns={docker ? ['Container', 'Image', 'Status'] : ['Service', 'State', 'Substate', 'Description']}
        rows={visible.map((item) => {
          const name = (
            <button
              className="inline-link"
              aria-expanded={item === detail}
              onClick={() => select(item === detail ? '' : item.name)}
            >
              {item.name}
            </button>
          )
          return docker
            ? [name, item.description, item.sub]
            : [
                name,
                <Status tone={item.state === 'active' ? 'ok' : item.state === 'failed' ? 'error' : 'neutral'}>
                  {item.state}
                </Status>,
                item.sub,
                <div className="live-message">{item.description}</div>,
              ]
        })}
      />
    </Panel>
  )
}

export function Snapshot({ r, power = false }: { r: Reading; power?: boolean }) {
  const [data, set] = useState<string>()
  const [busy, loading] = useState(false)
  const [error, fail] = useState(false)
  const request = useRef<AbortController | null>(null)
  useEffect(() => () => request.current?.abort(), [])

  async function read() {
    if (request.current) return
    const controller = new AbortController()
    request.current = controller
    loading(true)
    fail(false)
    try {
      const response = await fetch(power ? '/api/power-events' : '/api/containers', {
        signal: AbortSignal.any([controller.signal, AbortSignal.timeout(5000)]),
      })
      if (!response.ok) throw Error()
      const result = await response.json()
      const text = power ? result.powerlog.join('\n') : result.containers
      if (typeof text !== 'string') throw Error()
      if (!controller.signal.aborted) set(text)
    } catch {
      if (!controller.signal.aborted) fail(true)
    } finally {
      request.current = null
      if (!controller.signal.aborted) loading(false)
    }
  }
  return (
    <>
      <div className="preference panel">
        <span>
          {power ? 'Power events' : 'Docker inventory'}
          <small>
            {error ? 'Read failed. Previous results may be stale.' : 'On demand · Cached for 5 seconds'}
          </small>
        </span>
        <button className="control" disabled={busy} onClick={read}>
          {busy ? 'Loading…' : power ? 'Read events' : 'List containers'}
        </button>
      </div>
      {data !== undefined &&
        (power ? (
          <pre className="panel live-pre">{data || 'No recent events'}</pre>
        ) : (
          <Inventory containers={data} r={r} />
        ))}
    </>
  )
}

export function Services({ r }: { r: Reading }) {
  const [watch, toggle] = useState(false)
  const prefs = useContext(Preferences)
  const feed = useTelemetry(watch, 'processes', prefs)
  const states = Object.values(r.s.services)
  const count = (state: string) => String(states.filter((v) => v === state).length)
  return (
    <>
      <Summary
        items={[
          ['Loaded services', String(states.length)],
          ['Active', count('active')],
          ['Failed', count('failed')],
          ['Docker', r.s.services.docker ?? 'Unknown'],
        ]}
      />
      <div className="preference panel">
        <span>
          Process monitor
          <small>
            Scans /proc every {Math.max(3, prefs.interval)} s while open. Select a name for details.
          </small>
        </span>
        <button className="control" aria-pressed={watch} onClick={() => toggle(!watch)}>
          {watch ? 'Stop monitoring' : 'Show processes'}
        </button>
      </div>
      {watch && feed.error && <p className="live-warning">{feed.error}</p>}
      {watch && feed.reading && <Processes r={feed.reading} />}
      <Snapshot r={r} />
      {!states.length && <p className="live-warning">System service inventory unavailable.</p>}
      <Inventory r={r} />
    </>
  )
}
