import { createContext, useEffect, useRef, useState } from 'react'
import { Panel } from './ui'

export const defaults = { interval: 0, limit: 10, bits: false, background: true, compact: false }
export type Options = typeof defaults
export const Preferences = createContext(defaults)
const key = 'ss7e-monitor-options'
const limits = [10, 20, 50, 100, 0]

export function loadSettings(): Options {
  try {
    const saved = JSON.parse(localStorage.getItem(key) || '{}')
    return {
      interval: [5, 10].includes(saved.interval) ? saved.interval : 0,
      limit: limits.includes(saved.limit) ? saved.limit : 10,
      bits: saved.bits === true,
      background: saved.background !== false,
      compact: saved.compact === true,
    }
  } catch {
    return defaults
  }
}

export function Limit({
  value,
  change,
  label,
}: {
  value: number
  change: (n: number) => void
  label: string
}) {
  return (
    <select className="control" aria-label={label} value={value} onChange={(e) => change(+e.target.value)}>
      {limits.map((n) => (
        <option key={n} value={n}>
          {n ? 'Top ' + n : 'All'}
        </option>
      ))}
    </select>
  )
}

type WifiNetwork = {
  id: string; name: string; signal: number; security: 'open' | 'wpa2' | 'unsupported'; flags: string
  bssid: string; frequency: number; channel: number | null
}
type WifiStatus = { phase: string; networks?: WifiNetwork[]; ip?: string; message?: string }
const usbOrigin = 'https://192.168.77.2:8443'

function WifiSettings() {
  const [status, setStatus] = useState<WifiStatus>({ phase: 'idle' })
  const [selected, select] = useState<WifiNetwork>()
  const [password, setPassword] = useState('')
  const [waiting, setWaiting] = useState(false)
  const dialog = useRef<HTMLDialogElement>(null)
  const usb = window.location.origin === usbOrigin
  const busy = waiting || status.phase === 'scanning' || status.phase === 'connecting'
  const needsPassword = selected?.security === 'wpa2'

  useEffect(() => {
    if (!usb) return
    const controller = new AbortController()
    let timer: number | undefined
    async function update() {
      try {
        const response = await fetch('/api/wifi', { signal: controller.signal })
        if (!response.ok) throw Error()
        const next = await response.json() as WifiStatus
        setStatus(next)
        if (next.phase === 'scanning' || next.phase === 'connecting') timer = window.setTimeout(update, 900)
      } catch {
        if (!controller.signal.aborted) setStatus({ phase: 'error', message: 'Wi-Fi control is unavailable.' })
      }
    }
    if (status.phase === 'idle' || status.phase === 'scanning' || status.phase === 'connecting') void update()
    return () => {
      controller.abort()
      window.clearTimeout(timer)
    }
  }, [usb, status.phase])

  async function request(action: 'scan' | 'connect') {
    setWaiting(true)
    try {
      const body = action === 'scan' ? { action } : {
        action, bssid: selected?.bssid, ...(needsPassword ? { password } : {}),
      }
      const response = await fetch('/api/wifi', {
        method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(body),
      })
      if (!response.ok) throw Error()
      setStatus(await response.json() as WifiStatus)
    } catch {
      setStatus({ phase: 'error', message: 'Wi-Fi control is unavailable.' })
    } finally {
      setWaiting(false)
    }
  }

  function scan() {
    select(undefined)
    setPassword('')
    void request('scan')
  }

  const networks = status.networks ?? []
  return (
    <Panel title="Wi-Fi" action={usb ? (
      <button className="control" disabled={busy && status.phase !== 'scanning'} onClick={() => {
        dialog.current?.showModal()
        if (status.phase !== 'scanning') scan()
      }}>Scan networks</button>
    ) : <a className="control" href={usbOrigin + '/#settings'}>Open via USB</a>}>
      <div className="wifi-settings-body">
      {usb ? (
        <>
          <dialog className="wifi-picker" ref={dialog} aria-labelledby="wifi-picker-title">
            <div className="wifi-picker-header">
              <h2 id="wifi-picker-title">Nearby Wi-Fi networks</h2>
              <div className="wifi-picker-actions">
                <button type="button" className="control" disabled={busy} onClick={scan}>Rescan</button>
                <button type="button" className="control" onClick={() => dialog.current?.close()}>Close</button>
              </div>
            </div>
            <div className="wifi-picker-scroll">
              {networks.length > 0 && <div className="wifi-picker-hint">
                <span>Select an access point</span>
                <span className="muted">{networks.length} found</span>
              </div>}
              {busy && <p className="wifi-picker-hint muted" role="status">Scanning…</p>}
              {networks.length > 0 && <table className="data-table">
                <thead><tr><th>Network / BSSID</th><th>Frequency</th><th>Channel</th><th>RSSI</th><th>Security</th><th></th></tr></thead>
                <tbody>{networks.map((network) => <tr key={network.bssid}>
                  <td><strong>{network.name}</strong><small className="muted mono">{network.bssid}</small></td>
                  <td>{network.frequency} MHz</td><td>{network.channel ?? '—'}</td>
                  <td>{network.signal} dBm</td>
                  <td title={network.flags}>{network.security === 'open' ? 'Open' :
                    network.security === 'wpa2' ? 'WPA2 Personal' : 'Unsupported'}</td>
                  <td><button type="button" className="control" disabled={network.security === 'unsupported'}
                    aria-label={`Select ${network.name} (${network.bssid})`}
                    onClick={() => {
                      select(network)
                      setPassword('')
                      dialog.current?.close()
                    }}>Select</button></td>
                </tr>)}</tbody>
              </table>}
              {!busy && !networks.length && <p className="wifi-picker-hint muted">{status.message ?? 'No access points found.'}</p>}
            </div>
          </dialog>
          {selected && <form className="wifi-connect" onSubmit={(event) => {
            event.preventDefault()
            void request('connect')
            setPassword('')
          }}>
            <div className="wifi-connect-summary">
              <div><strong>{selected.name}</strong>
                <p className="muted">{selected.frequency} MHz · Channel {selected.channel ?? '—'} · {selected.signal} dBm</p>
              </div>
              <span className="wifi-security">{needsPassword ? 'WPA2 Personal' : 'Open network'}</span>
            </div>
            <div className="wifi-connect-actions">
              {needsPassword && <label className="wifi-password">
                <span>Wi-Fi password</span>
                <input className="control" type="password" autoComplete="off" value={password}
                  placeholder="Enter network password" minLength={8} maxLength={63} required disabled={busy}
                  onChange={(event) => setPassword(event.target.value)} />
              </label>}
              <button className="control wifi-connect-button" type="submit"
                disabled={busy || (needsPassword && password.length < 8) || status.phase !== 'scanned'}>
                {status.phase === 'connecting' ? 'Connecting…' : 'Connect'}
              </button>
            </div>
          </form>}
          <p className="wifi-status" data-phase={status.phase} role="status">
            {status.message ?? ({
              idle: 'Scan for nearby Wi-Fi networks.',
              scanning: 'Scanning for nearby networks…',
              scanned: '',
              connecting: 'Connecting and waiting for an IP address…',
              connected: 'Wi-Fi connected · ' + status.ip,
              busy: 'Another request is in progress. Open Settings again to check its status.',
            }[status.phase] ?? '')}
          </p>
        </>
      ) : <p className="wifi-status">Connect the USB cable and open Settings over USB to change Wi-Fi.</p>}
      </div>
    </Panel>
  )
}

export function Settings({ value, change }: { value: Options; change: (v: Options) => void }) {
  function save(update: Partial<Options>) {
    const next = { ...value, ...update }
    localStorage.setItem(key, JSON.stringify(next))
    change(next)
  }
  return (
    <div className="page-stack">
      <WifiSettings />
      <Panel
        title="Live updates"
        action={
          <button className="control" onClick={() => save(defaults)}>
            Restore defaults
          </button>
        }
      >
        <label className="preference">
          <span>
            Sampling interval
            <small>
              Minimum per stream. Shared streams follow the fastest viewer. Logs follow journal events.
            </small>
          </span>
          <select
            className="control"
            value={value.interval}
            onChange={(e) => save({ interval: +e.target.value })}
          >
            <option value={0}>Automatic</option>
            <option value={5}>5 seconds</option>
            <option value={10}>10 seconds</option>
          </select>
        </label>
        <label className="preference">
          <span>
            Update in background<small>Keep live streams connected when this browser tab is hidden.</small>
          </span>
          <input
            type="checkbox"
            checked={value.background}
            onChange={(e) => save({ background: e.target.checked })}
          />
        </label>
      </Panel>
      <Panel title="Display">
        <div className="preference">
          <span>
            Default row limit<small>Applies to services, processes and containers after filtering.</small>
          </span>
          <Limit label="Default row limit" value={value.limit} change={(limit) => save({ limit })} />
        </div>
        <label className="preference">
          <span>
            Network throughput<small>Link bitrates always use bits per second.</small>
          </span>
          <select
            className="control"
            value={Number(value.bits)}
            onChange={(e) => save({ bits: !!+e.target.value })}
          >
            <option value={0}>Bytes / s</option>
            <option value={1}>Bits / s</option>
          </select>
        </label>
        <label className="preference">
          <span>
            Compact tables<small>Use smaller row spacing for long lists.</small>
          </span>
          <input
            type="checkbox"
            checked={value.compact}
            onChange={(e) => save({ compact: e.target.checked })}
          />
        </label>
      </Panel>
    </div>
  )
}
