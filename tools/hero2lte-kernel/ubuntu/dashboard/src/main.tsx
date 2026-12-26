import { Fragment, StrictMode, useEffect, useRef, useState } from 'react'
import { createRoot } from 'react-dom/client'
import { device } from './data'
import { Hardware, Memory, LogPage, Network, Overview, Services, Storage } from './pages'
import { Icon } from './ui'
import './style.css'
import { useTelemetry } from './live'
import { Preferences, Settings, defaults, loadSettings } from './settings'
import { Monitor } from './monitor'

const native = import.meta.env.MODE === 'native'
const live = native || import.meta.env.MODE === 'live'

const pages = [
  {
    id: 'overview',
    label: 'Overview',
    icon: 'layout',
    description: 'Resource usage, connectivity and service health.',
  },
  {
    id: 'cpu',
    label: 'CPU',
    icon: 'cpu',
    description: 'Core clocks, frequency policies and temperatures.',
  },
  {
    id: 'ram',
    label: 'RAM',
    icon: 'memory',
    description: 'Memory, MIF and INT clocks, swap and ZRAM.',
  },
  {
    id: 'storage',
    label: 'Storage',
    icon: 'disk',
    description: 'UFS, microSD, root filesystem and I/O statistics.',
  },
  ...(live
    ? [
        {
          id: 'power',
          label: 'Power',
          icon: 'battery',
          description: 'Battery flow, USB charging and MAX77854 events.',
        } as const,
      ]
    : []),
  { id: 'network', label: 'Network', icon: 'wifi', description: 'Wi-Fi, interfaces and traffic counters.' },
  {
    id: 'services',
    label: 'Services',
    icon: 'layers',
    description: 'Docker, systemd units and Ubuntu processes.',
  },
  {
    id: 'logs',
    label: 'Logs',
    icon: 'logs',
    description: live
      ? 'Recent kernel and service events from this boot.'
      : 'Kernel and service events from sample boots.',
  },
  ...(native
    ? [
        {
          id: 'settings',
          label: 'Settings',
          icon: 'settings',
          description: 'Dashboard preferences saved in this browser.',
        } as const,
      ]
    : []),
] as const
type Page = (typeof pages)[number]['id']

function locationState() {
  const [path, query = ''] = window.location.hash.slice(1).split('?', 2)
  return {
    page: pages.find((item) => item.id === (path === 'hardware' ? 'cpu' : path)) ?? pages[0],
    params: new URLSearchParams(query),
    key: window.location.hash,
  }
}

function Navigation({
  current,
  compact,
  onClick,
}: {
  current: Page
  compact?: boolean
  onClick?: () => void
}) {
  return (
    <nav className="nav" aria-label="Dashboard navigation">
      {pages.map((item) => (
        <a
          key={item.id}
          href={`#${item.id}`}
          className="nav-link"
          aria-current={item.id === current ? 'page' : undefined}
          aria-label={compact ? item.label : undefined}
          title={compact ? item.label : undefined}
          onClick={onClick}
        >
          <Icon name={item.icon} />
          <span>{item.label}</span>
          {item.id === current && <Icon name="chevron" className="nav-chevron" />}
        </a>
      ))}
    </nav>
  )
}

function Brand({ compact, onClick }: { compact?: boolean; onClick?: () => void }) {
  return (
    <a
      href="#overview"
      className="brand"
      title={compact ? 'SS7E Server' : undefined}
      aria-label={compact ? 'SS7E Server' : undefined}
      onClick={onClick}
    >
      <img width="34" height="34" src={`${import.meta.env.BASE_URL}device.svg`} alt="" />
      <div className="brand-text">
        <strong>SS7E Server</strong>
        <span>System dashboard</span>
      </div>
    </a>
  )
}

function DeviceFooter({ collapsed = false, onToggle }: { collapsed?: boolean; onToggle?: () => void }) {
  const toggleLabel = collapsed ? 'Expand sidebar' : 'Collapse sidebar'
  return (
    <div className="side-footer">
      {(!collapsed || !onToggle) && (
        <div className="side-device">
          <span className="side-device-icon">
            <Icon name="terminal" />
          </span>
          <div className="side-device-text">
            <strong>{device.hostname}</strong>
            <small>{device.model} / ARM64</small>
          </div>
        </div>
      )}
      {onToggle && (
        <button
          type="button"
          className="control icon-button sidebar-toggle"
          onClick={onToggle}
          aria-label={toggleLabel}
          title={toggleLabel}
          aria-expanded={!collapsed}
        >
          <Icon name="collapse" className={collapsed ? 'rotate-180' : ''} />
        </button>
      )}
    </div>
  )
}

function MobileNav({ current, onClose }: { current: Page; onClose: () => void }) {
  const dialog = useRef<HTMLDialogElement>(null)
  useEffect(() => {
    dialog.current?.showModal()
  }, [])
  return (
    <dialog
      ref={dialog}
      className="mobile-nav"
      aria-label="Dashboard menu"
      onClose={onClose}
      onClick={(event) => {
        if (event.target === event.currentTarget) event.currentTarget.close()
      }}
    >
      <div className="drawer-inner">
        <div className="drawer-head">
          <Brand onClick={() => dialog.current?.close()} />
          <button
            className="control icon-button"
            aria-label="Close menu"
            onClick={() => dialog.current?.close()}
          >
            <Icon name="close" />
          </button>
        </div>
        <Navigation current={current} onClick={() => dialog.current?.close()} />
        <DeviceFooter />
      </div>
    </dialog>
  )
}

function App() {
  const [route, setRoute] = useState(locationState)
  const [prefs, setPrefs] = useState(native ? loadSettings : () => defaults)
  const settings = route.page.id === 'settings'
  const feed = useTelemetry(live && !settings, native ? route.page.id : '', prefs)
  const [collapsed, setCollapsed] = useState(false)
  const [mobileOpen, setMobileOpen] = useState(false)
  const [dark, setDark] = useState(() => window.localStorage.getItem('ss7e-demo-theme') === 'dark')
  const [refreshed, setRefreshed] = useState<Date>()
  const main = useRef<HTMLElement>(null)
  useEffect(() => {
    const onHashChange = () => {
      setRoute(locationState())
      window.scrollTo(0, 0)
    }
    window.addEventListener('hashchange', onHashChange)
    return () => window.removeEventListener('hashchange', onHashChange)
  }, [])
  useEffect(() => {
    document.documentElement.dataset.theme = dark ? 'dark' : 'light'
    window.localStorage.setItem('ss7e-demo-theme', dark ? 'dark' : 'light')
  }, [dark])
  useEffect(() => {
    document.title = `${route.page.label} · SS7E Server`
  }, [route.page.label])
  const current = route.page.id
  const content = settings ? (
    <Settings value={prefs} change={setPrefs} />
  ) : live ? (
    <Preferences.Provider value={prefs}>
      <Monitor key={current} page={current} feed={feed} />
    </Preferences.Provider>
  ) : (
    {
      power: null,
      settings: null,
      overview: <Overview />,
      cpu: <Hardware />,
      ram: <Memory />,
      storage: <Storage />,
      network: <Network />,
      services: <Services />,
      logs: <LogPage key={route.key} params={route.params} />,
    }[current]
  )
  return (
    <div className={`app-shell ${collapsed ? 'app-shell--compact' : ''}`}>
      <a
        href="#main-dashboard"
        className="skip-link"
        onClick={(event) => {
          event.preventDefault()
          main.current?.focus()
        }}
      >
        Skip to content
      </a>
      <aside className="sidebar">
        <Brand compact={collapsed} />
        <Navigation current={current} compact={collapsed} />
        <DeviceFooter collapsed={collapsed} onToggle={() => setCollapsed((value) => !value)} />
      </aside>
      <div className="workspace min-w-0">
        <header className="topbar">
          <div className="topbar-inner">
            <div className="topbar-tools">
              <button
                className="control icon-button mobile-menu"
                aria-label="Open menu"
                aria-expanded={mobileOpen}
                onClick={() => setMobileOpen(true)}
              >
                <Icon name="menu" />
              </button>
              {native && (
                <a className="control" href="ss7e-terminal:open" title="Open SSH in Windows Terminal">
                  <Icon name="terminal" /> Open SSH
                </a>
              )}
            </div>
            <div className="topbar-actions">
              <span className={'demo-badge ' + (live && !feed.error ? 'online' : '')}>
                <span aria-hidden="true" />
                {settings
                  ? 'Local settings'
                  : native
                    ? feed.error
                      ? 'Connecting'
                      : 'Live · Wi-Fi'
                    : live
                      ? feed.error
                        ? 'Waiting for USB'
                        : 'Live · USB'
                      : 'Demo data'}
              </span>
              <button
                className="control icon-button"
                onClick={() => setDark(!dark)}
                aria-label={dark ? 'Switch to light theme' : 'Switch to dark theme'}
                title={dark ? 'Light theme' : 'Dark theme'}
              >
                <Icon name={dark ? 'sun' : 'moon'} />
              </button>
            </div>
          </div>
        </header>
        <main id="main-dashboard" className="page" ref={main} tabIndex={-1}>
          <div className="page-head">
            <div>
              <h1>{route.page.label}</h1>
              <p>{route.page.description}</p>
            </div>
            {!settings && (
              <div className="page-actions">
                <span className="refresh-status" role="status">
                  {live
                    ? feed.last && 'Updated ' + feed.last.toLocaleTimeString('en-US')
                    : refreshed && `Sample reloaded at ${refreshed.toLocaleTimeString('en-US')}`}
                </span>
                <button
                  className="control refresh-button"
                  onClick={() => (live ? feed.refresh() : setRefreshed(new Date()))}
                >
                  <Icon name="refresh" /> {live ? 'Refresh' : 'Reload sample'}
                </button>
              </div>
            )}
          </div>
          <Fragment key={refreshed?.getTime() ?? 0}>{content}</Fragment>
        </main>
      </div>
      {mobileOpen && <MobileNav current={current} onClose={() => setMobileOpen(false)} />}
    </div>
  )
}

createRoot(document.getElementById('root')!).render(
  <StrictMode>
    <App />
  </StrictMode>,
)
