import { Fragment, StrictMode, useEffect, useRef, useState } from 'react'
import { createRoot } from 'react-dom/client'
import { device } from './data'
import { Hardware, Memory, LogPage, Network, Overview, Services, Storage } from './pages'
import { Icon } from './ui'
import './style.css'
import { useTelemetry } from './live'
import { Preferences, Settings, defaults, loadSettings, usbDashboard } from './settings'
import { Monitor } from './monitor'

const native = import.meta.env.MODE === 'native'
const live = native || import.meta.env.MODE === 'live'
const desktopTerminal = native && /Windows|Linux/.test(navigator.userAgent) &&
  !/Android/.test(navigator.userAgent)
const connection = native && !usbDashboard ? 'Wi-Fi' : 'USB'

const pages = [
  {
    id: 'overview',
    label: 'Overview',
    icon: 'layout',
    description: 'Resource usage, connectivity and battery status.',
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
    description: 'Memory usage, clock history, swap and ZRAM.',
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
        <Fragment key={item.id}>
          {!compact && item.id === 'cpu' && <span className="nav-group">Hardware</span>}
          {!compact && item.id === 'network' && <span className="nav-group">System</span>}
          <a
            href={'#' + item.id}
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
        </Fragment>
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
  const feed = useTelemetry(live && !settings, native ? route.page.id : '', prefs, native)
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
              <span className={'demo-badge ' + (settings ? 'local' : live && !feed.error ? 'online' : '')}>
                <span aria-hidden="true" />
                {settings ? 'Local settings' : !live ? 'Demo data' : feed.error
                  ? 'Connecting' : 'Live · ' + connection}
              </span>
              {native && <span className="host-address">{location.hostname}</span>}
              {desktopTerminal && (
                <a className="control open-ssh" href={usbDashboard ? 'ss7e-terminal-usb:open' : 'ss7e-terminal:open'}
                  title={usbDashboard ? 'Open SSH via USB' : 'Open SSH via Wi-Fi'} aria-label="Open SSH">
                  <Icon name="terminal" /> <span>Open SSH</span>
                </a>
              )}
            </div>
            <div className="topbar-actions">
              {!settings && (
                <>
                  <span className="refresh-status">
                    {live
                      ? feed.last && 'Updated ' + feed.last.toLocaleTimeString('en-GB')
                      : refreshed && 'Reloaded ' + refreshed.toLocaleTimeString('en-GB')}
                  </span>
                  <button
                    className="control refresh-button"
                    aria-label={live ? 'Refresh' : 'Reload sample'}
                    onClick={() => (live ? feed.refresh() : setRefreshed(new Date()))}
                  >
                    <Icon name="refresh" /> <span>{live ? 'Refresh' : 'Reload sample'}</span>
                  </button>
                </>
              )}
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
