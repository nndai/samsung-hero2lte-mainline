import { useId, useState } from 'react'
import type { ReactNode } from 'react'
import { chartValues, cores, number, ranges, series } from './data'
import type { Metric, Range, Severity } from './data'

export function Icon({ name, className = '' }: { name: string; className?: string }) {
  return (
    <svg className={`icon ${className}`} aria-hidden="true" fill="none" stroke="currentColor" strokeWidth="1.75" strokeLinecap="round" strokeLinejoin="round">
      <use href={`${import.meta.env.BASE_URL}icons.svg#${name}`} />
    </svg>
  )
}

export function Status({ children, tone = 'ok' }: { children: ReactNode; tone?: 'ok' | 'warn' | 'error' | 'neutral' }) {
  return <span className={`status status--${tone}`}><span aria-hidden="true" />{children}</span>
}

export function SeverityLabel({ level }: { level: Severity }) {
  const tone = { INFO: 'neutral', WARN: 'warn', ERROR: 'error' }[level] as 'neutral' | 'warn' | 'error'
  return <Status tone={tone}>{level}</Status>
}

export function Panel({ title, note, action, children, className = '' }: {
  title: string; note?: string; action?: ReactNode; children: ReactNode; className?: string
}) {
  const titleId = useId()
  return (
    <section className={`panel min-w-0 ${className}`} aria-labelledby={titleId}>
      <div className="panel-head">
        <div><h2 id={titleId}>{title}</h2>{note && <p className="panel-note">{note}</p>}</div>
        {action}
      </div>
      {children}
    </section>
  )
}

export function Facts({ rows }: { rows: Array<[string, ReactNode]> }) {
  return <dl className="facts">{rows.map(([label, value]) => <div key={label}><dt>{label}</dt><dd>{value}</dd></div>)}</dl>
}

export function Progress({ value, tone = 'green' }: { value: number; tone?: 'green' | 'blue' | 'violet' | 'amber' }) {
  return <span className={`progress progress--${tone}`} aria-hidden="true"><span style={{ width: `${Math.min(100, Math.max(0, value))}%` }} /></span>
}

export function CoreGrid({ detailed = false }: { detailed?: boolean }) {
  return (
    <div className="core-grid">
      {[0, 1].map((cluster) => {
        const large = cluster === 1
        return (
          <div className="core-group" key={cluster}>
            <div className="core-title">
              <div><span className={`cluster-dot ${large ? 'cluster-dot--violet' : ''}`} /><h3>{large ? 'Mongoose M1' : 'Cortex-A53'}</h3></div>
              <span className="tabular-nums">{large ? '47.5' : '42.0'} °C</span>
            </div>
            {cores.slice(cluster * 4, cluster * 4 + 4).map((core) => (
              <div className="core-row" key={core.id}>
                <span>CPU {core.id}</span>
                <Progress value={core.load} tone={large ? 'violet' : 'green'} />
                <b className="tabular-nums">{core.load}%</b>
                <span className="core-freq tabular-nums">{number.format(core.mhz)} MHz</span>
              </div>
            ))}
            {detailed && <div className="core-foot">schedutil <span>{large ? '728–2.288 MHz' : '442–1.586 MHz'}</span></div>}
          </div>
        )
      })}
    </div>
  )
}

export function ActivityChart() {
  const [metric, setMetric] = useState<Metric>('cpu')
  const [range, setRange] = useState<Range>('15 min')
  const [sample, setSample] = useState<number | null>(null)
  const gradient = useId()
  const selected = series[metric]
  const data = chartValues(metric, range)
  const x = (i: number) => 39 + i * (670 / (data.length - 1))
  const y = (value: number) => 138 - value / selected.maximum * 125
  const line = data.map((v, i) => `${i === 0 ? 'M' : 'L'}${x(i)} ${y(v)}`).join(' ')
  const area = `${line} L${x(data.length - 1)} 138 L39 138 Z`
  const labels = range === '15 min' ? ['14:28', '14:33', '14:38', '14:43']
    : range === '1 hour' ? ['13:43', '14:03', '14:23', '14:43'] : ['Yesterday 14:43', '22:43', '06:43', '14:43']
  const active = sample ?? data.length - 1
  const metricClasses = { cpu: 'chart--green', ram: 'chart--blue', temperature: 'chart--violet' }
  return (
    <Panel title="System activity" action={
      <select aria-label="Chart time range" className="control chart-range" value={range}
        onChange={(event) => { setRange(event.target.value as Range); setSample(null) }}>
        {ranges.map((name) => <option key={name}>{name}</option>)}
      </select>
    }>
      <div className={`chart-body ${metricClasses[metric]}`}>
        <div className="flex flex-wrap items-center justify-between gap-3">
          <div className="segmented" aria-label="Chart metric">
            {([['cpu', 'CPU'], ['ram', 'RAM'], ['temperature', 'Temperature']] as const).map(([key, label]) => (
              <button key={key} aria-pressed={metric === key}
                onClick={() => { setMetric(key); setSample(null) }}>{label}</button>
            ))}
          </div>
          <div className="chart-reading tabular-nums">
            <span className="chart-dot" />{sample === null ? selected.current : number.format(data[active])}
            <small>{selected.unit}</small><small className="chart-current">{sample === null ? 'Latest' : 'Selected sample'}</small>
          </div>
        </div>
        <svg className="chart-svg" viewBox="0 0 724 160" preserveAspectRatio="none" role="img"
          aria-label={`Chart of ${selected.title} over ${range}`}
          onPointerMove={(event) => {
            if (event.pointerType === 'touch') return
            const bounds = event.currentTarget.getBoundingClientRect()
            const position = ((event.clientX - bounds.left) / bounds.width * 724 - 39) / 670
            setSample(Math.round(Math.min(1, Math.max(0, position)) * (data.length - 1)))
          }}
          onPointerLeave={() => setSample(null)}>
          <defs><linearGradient id={gradient} x1="0" y1="0" x2="0" y2="1">
            <stop offset="0%" stopColor="currentColor" stopOpacity=".18"/>
            <stop offset="100%" stopColor="currentColor" stopOpacity=".025"/>
          </linearGradient></defs>
          {[1, .75, .5, .25, 0].map((tick) => {
            const value = tick * selected.maximum
            return <g key={tick}>
              <line className="chart-rule" x1="39" x2="709" y1={y(value)} y2={y(value)} />
              <text className="chart-text" x="27" y={y(value) + 3} textAnchor="end">{number.format(value)}</text>
            </g>
          })}
          {labels.map((label, index) => <text key={label} className="chart-text chart-time"
            x={39 + index * 670 / 3} y="157" textAnchor={index === 0 ? 'start' : index === 3 ? 'end' : 'middle'}>{label}</text>)}
          <path d={area} fill={`url(#${gradient})`} />
          <path d={line} fill="none" stroke="currentColor" strokeWidth="2.25" strokeLinejoin="round" vectorEffect="non-scaling-stroke" />
          {sample !== null && <line className="chart-guide" x1={x(active)} x2={x(active)} y1="13" y2="138" />}
          <circle className="chart-marker" cx={x(active)} cy={y(data[active])} r="3.5" fill="currentColor" strokeWidth="1.7" />
        </svg>
      </div>
    </Panel>
  )
}

export function Empty({ children }: { children: ReactNode }) {
  return <div className="empty"><Icon name="search" />{children}</div>
}
