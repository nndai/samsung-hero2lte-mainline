import { chromium } from 'playwright-core'
import { readFileSync } from 'node:fs'
import { homedir } from 'node:os'
import { execFileSync } from 'node:child_process'
import assert from 'node:assert/strict'
import { get } from 'node:https'
import { createHash, X509Certificate } from 'node:crypto'
const credentials = process.env.SS7E_MONITOR_FILE || homedir() + '/.ss7e/monitor.txt'
const [savedUrl, username, password, savedPin] = readFileSync(credentials, 'utf8')
  .trim()
  .split(/\r?\n/)
const url = process.env.SS7E_MONITOR_URL || savedUrl
const usb = new URL(url).origin === 'https://192.168.77.2:8443'
const pin = process.env.SS7E_MONITOR_CERT
  ? 'SHA256 ' + new X509Certificate(readFileSync(process.env.SS7E_MONITOR_CERT)).fingerprint256
  : savedPin
function workerStatus() {
  if (!process.argv.includes('--ssh'))
    return execFileSync('python', ['native/deploy.py', 'status'], { encoding: 'utf8' })
  return execFileSync('ssh', [
    '-o', 'StrictHostKeyChecking=yes', '-o', 'BatchMode=yes',
    '-o', 'UserKnownHostsFile='+homedir()+'/.ss7e/known_hosts',
    'ss7e@'+new URL(url).hostname, 'systemctl', 'show', 'ss7e-monitor.service', 'ss7e-docker.service',
    '-p', 'MainPID', '-p', 'ActiveState', '-p', 'CPUUsageNSec', '-p', 'MemoryCurrent',
  ], {encoding:'utf8',timeout:8000})
}
const key = await new Promise((resolve, reject) => {
  const req = get(url, { rejectUnauthorized: false, timeout: 8000 }, (res) => {
    try {
      const cert = new X509Certificate(res.socket.getPeerCertificate().raw)
      assert.equal('SHA256 ' + cert.fingerprint256, pin)
      assert.equal(res.statusCode, 401)
      resolve(
        createHash('sha256')
          .update(cert.publicKey.export({ type: 'spki', format: 'der' }))
          .digest('base64'),
      )
    } catch (e) {
      reject(e)
    }
    res.resume()
  })
  req.on('timeout', () => req.destroy(Error('TLS timeout'))).on('error', reject)
})
console.log('PASS TLS pin and access control')
const browser = await chromium.launch({
  channel: process.argv.includes('--chromium') ? undefined : 'chrome',
  args: ['--ignore-certificate-errors-spki-list=' + key],
})
try {
  const p = await browser.newPage({ httpCredentials: { username, password, origin: new URL(url).origin } })
  const errors = []
  p.on('pageerror', (e) => {
    errors.push(e.message)
    console.log(e.message)
  })
  p.on('response', (r) => {
    if (r.status() >= 400) console.log(r.status(), r.url())
  })
  await p.addInitScript(() => {
    window.streams = new Set()
    window.framesSeen = {}
    window.EventSource = class extends EventSource {
      constructor(path) {
        super(path)
        this.path = path
        window.streams.add(this)
        this.addEventListener('message', (e) => {
          window.framesSeen[path] = JSON.parse(e.data)
        })
      }
      close() {
        window.streams.delete(this)
        super.close()
      }
    }
  })
  await p.goto(url)
  const header = p.locator('header.topbar')
  const terminal = header.getByRole('link', { name: 'Open SSH' })
  const desktop = await p.evaluate(() =>
    /Windows|Linux/.test(navigator.userAgent) && !/Android/.test(navigator.userAgent),
  )
  assert.equal(await terminal.count(), desktop ? 1 : 0)
  if (desktop) assert.equal(await terminal.getAttribute('href'), usb ? 'ss7e-terminal-usb:open' : 'ss7e-terminal:open')
  await header.getByText(usb ? 'Live · USB' : 'Live · Wi-Fi').waitFor({ timeout: 8000 })
  await p.setViewportSize({ width: 360, height: 800 })
  if (desktop) assert.ok(await terminal.isVisible())
  await p.getByLabel('Open menu').click()
  const menu = p.getByRole('dialog', { name: 'Dashboard menu' })
  assert.equal(await menu.locator('nav a').count(), 9)
  await menu.getByLabel('Close menu').click()
  assert.ok(await header.evaluate((el) => el.scrollWidth <= el.clientWidth))
  await p.setViewportSize({ width: 1280, height: 800 })
  async function checkMobile(name) {
    await p.setViewportSize({ width: 360, height: 800 })
    const fits = await p.evaluate(() =>
      [document.documentElement, ...document.querySelectorAll('.table-scroll, .wifi-picker-scroll')]
        .every((el) => el.scrollWidth <= el.clientWidth + 1),
    )
    assert.ok(fits, name + ' overflows on mobile')
    await p.setViewportSize({ width: 1280, height: 800 })
  }
  const sidebar = p.locator('aside.sidebar')
  await sidebar.getByLabel('Collapse sidebar').click()
  await sidebar.getByLabel('Expand sidebar').click()
  assert.equal(await header.getByLabel('Collapse sidebar').count(), 0)
  const detailPages = { idle: 'cpu', cpuPolicy: 'cpu', swap: 'ram', mifMHz: 'ram',
    storageInfo: 'storage', disks: 'storage', coilAdc: 'power', net: 'network',
    units: 'services', events: 'logs' }
  for (const [name, field] of Object.entries({
    overview: 'cpu',
    cpu: 'cores',
    ram: 'mifMHz',
    power: 'battery',
    storage: 'root',
    network: 'net',
    services: 'units',
    logs: 'events',
  })) {
    const path = '/events/' + name
    await p.evaluate((n) => (location.hash = n), name)
    await p.waitForFunction((x) => window.framesSeen[x], path, { timeout: 9500 })
    await p.waitForTimeout(400)
    if (name === 'overview' && process.argv.includes('--measure')) {
      const read = () => {
        const output = workerStatus()
        const values = Object.fromEntries(
          [...output.matchAll(/^(MainPID|CPUUsageNSec|MemoryCurrent)=(\d+)\r?$/gm)]
            .slice(0, 3)
            .map((m) => [m[1], Number(m[2])]),
        )
        return { ...values, time: performance.now() }
      }
      const start = read()
      const t = await p.evaluate(() => window.framesSeen['/events/overview'].uptime)
      await p.waitForTimeout(15000)
      const end = read()
      assert.ok(start.MainPID && start.MainPID === end.MainPID)
      assert.ok((await p.evaluate(() => window.framesSeen['/events/overview'].uptime)) > t + 10)
      console.log(
        'Overview CPU % of one core',
        ((end.CPUUsageNSec - start.CPUUsageNSec) / (end.time - start.time) / 10000).toFixed(3),
        'cgroup MiB',
        (end.MemoryCurrent / 1048576).toFixed(2),
      )
    }
    const info = await p.evaluate((x) => {
      const s = window.framesSeen[x]
      return {
        fields: Object.keys(s),
        active: [...window.streams].map((i) => i.path),
        cores: s.cores?.length,
        ps: s.ps?.length,
        logs: s.events?.length,
        link: !!s.link,
        units: s.services && Object.keys(s.services).length,
        body: document.body.innerText.length,
      }
    }, path)
    if (process.argv.includes('--screens')) await p.screenshot({ path: 'native/' + name + '.png' })
    console.log(name, JSON.stringify(info))
    await checkMobile(name)
    assert.deepEqual(info.active.sort(), name === 'overview' ? [path] : [path, '/events/trend'].sort())
    assert.ok(info.fields.includes(field) && info.body > 200)
    for (const [key, owner] of Object.entries(detailPages)) {
      assert.equal(info.fields.includes(key), name === owner, name + ' stream field ' + key)
    }
    assert.ok(
      !info.fields.includes('ps') && !info.fields.includes('containers') && !info.fields.includes('powerlog'),
    )
    if (name === 'network') {
      await p.waitForFunction(() => document.querySelector('.summary')?.innerText.includes('B/s'))
    }
    if (name === 'overview' || name === 'power') {
      const raw = await p.evaluate((x) => window.framesSeen[x].battery.charge_limit, path)
      const expected = !raw ? '—' : raw === '0 0' ? 'Off' : raw.split(' ').join('% – ') + '%'
      const row = p.locator('dt').filter({ hasText: /^Charge limit$/ }).locator('..')
      assert.equal(await row.locator('dd').innerText(), expected)
      console.log('PASS charge limit', name, expected)
    }
    if (name === 'power') {
      await p.getByText('Read events').click()
      await p.locator('.live-pre').waitFor({ timeout: 5000 })
    }
    if (name === 'overview') assert.ok(!info.fields.includes('idle'))
    if (name === 'ram') {
      const clocks = await p.evaluate((x) => window.framesSeen[x], path)
      assert.ok(clocks.mifMHz > 0 && clocks.intClock.cur_freq > 0)
      assert.ok(clocks.mem.MemTotal > 0)
      for (const metric of ['MIF', 'BUS0', 'INT OPP']) {
        await p.getByRole('button', { name: metric, exact: true }).click()
        await p.getByRole('img', { name: metric + ' trend' }).waitFor({ timeout: 8500 })
        assert.match(await p.locator('.chart-reading').innerText(), /\d+ MHz/)
      }
      await p.getByText('Swap devices and ZRAM statistics').click()
      if (clocks.swap.includes('/dev/zram0')) await p.getByText('/dev/zram0', { exact: true }).waitFor()
      console.log('PASS live memory clocks and swap details')
      assert.ok(!info.fields.includes('cores') && !info.fields.includes('disks'))
      await p.getByRole('region', { name: 'Memory clocks' }).getByText('RAM (MIF)', { exact: true }).waitFor()
    }
    if (name === 'storage') {
      assert.ok(info.fields.includes('storageInfo') && !info.fields.includes('mem'))
      const source = await p.evaluate((x) => window.framesSeen[x].source, path)
      console.log('Root mount', source)
      if (process.env.SS7E_EXPECT_ROOT) assert.equal(source, process.env.SS7E_EXPECT_ROOT)
      await p.getByRole('region', { name: 'UFS link and power' }).waitFor()
      assert.equal(await p.getByRole('link', { name: 'Swap and ZRAM details' }).getAttribute('href'), '#ram')
    }
    if (name === 'cpu') {
      assert.ok(info.fields.includes('cpuPolicy') && !info.fields.includes('mem'))
      assert.equal(info.cores, 8)
      const panel = p.getByRole('region', { name: 'Thermal zones' })
      for (const zone of ['mngs-cpu', 'apollo-cpu', 'max77854-fuelgauge', 'ac', 'battery']) {
        const row = panel.getByRole('row').filter({ has: p.getByText(zone, { exact: true }) })
        assert.match(await row.innerText(), /\d+\.\d °C/)
      }
      console.log('PASS five thermal zones')
      const available = await p.evaluate(() => window.framesSeen['/events/cpu'].idle)
      assert.equal(available.length, 8)
      assert.equal(await p.locator('.core-idle').count(), 8)
      if (available.some((core) => core.some((state) => state !== null))) {
        await p.waitForFunction(
          () => [...document.querySelectorAll('.core-idle b')].some((v) => v.textContent.includes('%')),
          null,
          { timeout: 14000 },
        )
        console.log('PASS live WFI/C2 fields')
        await p.waitForFunction(
          () =>
            [...document.querySelectorAll('.core-idle span:nth-child(2) b')].some((v) =>
              v.textContent.includes('%'),
            ),
          null,
          { timeout: 14000 },
        )
        await p.evaluate(() => {
          const stream = [...window.streams].find((item) => item.path === '/events/cpu')
          const sample = structuredClone(window.framesSeen['/events/cpu'])
          sample.uptime += 0.01
          sample.idleSampleUs += 10000
          for (const row of sample.idle) {
            if (row[1] !== null) row[1] += 60e6
          }
          stream.dispatchEvent(new MessageEvent('message', { data: JSON.stringify(sample) }))
        })
        await p.waitForFunction(
          () =>
            [...document.querySelectorAll('.core-idle span:nth-child(2) b')].some(
              (v) => v.textContent === '100.00%',
            ),
          null,
          { timeout: 3000 },
        )
        console.log('PASS idle capped at 100% during a counter jump')
        const labels = await p.locator('.core-row b').allTextContents()
        assert.ok(labels.some((label) => /^\d+\.\d{2}%$/.test(label)))
        assert.ok(labels.every((label) => label === '—' || /^\d+\.\d{2}%$/.test(label)))
      }
    }
    if (name === 'services') {
      assert.ok(info.units > 10)
      await p.getByLabel('Service limit').selectOption('0')
      assert.equal(await p.locator('tbody tr').count(), info.units)
      await p.getByLabel('Service search').fill('docker')
      assert.ok((await p.locator('tbody tr').count()) < info.units)
      await p.getByText('List containers').click()
      await p.getByLabel('Container limit').waitFor({ timeout: 5000 })
      await p.getByText('Show processes').click()
      await p.waitForFunction(() => window.framesSeen['/events/processes']?.ps.length > 0)
      await checkMobile('processes')
      await p.getByLabel('Process limit').selectOption('20')
      await p
        .getByText('User-space processes')
        .locator('xpath=ancestor::section')
        .locator('tbody button')
        .first()
        .click()
      await p.getByText('Parent PID').waitFor()
      await p.getByText('Stop monitoring').click()
      await p.waitForFunction(() => window.streams.size === 2)
      await p.getByText('Show processes').click()
      await p.waitForFunction(() => window.streams.size === 3)
    }
    assert.deepEqual(errors, [])
  }
  await p.evaluate(() => {
    location.hash = 'hardware'
  })
  await p.waitForFunction(() =>
    window.streams.size === 2 && [...window.streams].some((s) => s.path === '/events/cpu') && window.framesSeen['/events/trend'],
  )
  const before = await p.evaluate(() => {
    Object.defineProperty(document, 'hidden', { configurable: true, value: true })
    document.dispatchEvent(new Event('visibilitychange'))
    return window.framesSeen['/events/cpu'].uptime
  })
  await p.waitForFunction((uptime) => window.framesSeen['/events/cpu'].uptime > uptime + 1, before)
  assert.equal(await p.evaluate(() => window.streams.size), 2)
  const chart = await p.evaluate(() => window.framesSeen['/events/trend'])
  assert.deepEqual(Object.keys(chart).sort(), ['battery', 'boot', 'cpu', 'mem', 'temp', 'uptime'])
  assert.deepEqual(Object.keys(chart.cpu), ['cpu'])
  assert.deepEqual(Object.keys(chart.battery).sort(), ['current_now', 'voltage_now'])
  await p.waitForFunction((t) => window.framesSeen['/events/trend'].uptime > t + 3, chart.uptime)
  await p.evaluate(() => (location.hash = 'overview'))
  await p.waitForFunction((t) => window.framesSeen['/events/overview'].uptime > t, chart.uptime)
  const points = await p.locator('path[stroke-width="2.4"]').first().getAttribute('d')
  assert.ok((points.match(/[ML]/g) || []).length >= 3, 'Overview history survived navigation')
  assert.equal(await p.evaluate(() => window.streams.size), 1)
  console.log('PASS Overview kept history while hidden and across page changes')
  const wifiResponse = usb ? p.waitForResponse((r) => new URL(r.url()).pathname === '/api/wifi') : null
  await p.evaluate(() => (location.hash = 'settings'))
  await p.waitForFunction(() => window.streams.size === 1 && [...window.streams][0].path === '/events/trend')
  if (wifiResponse) {
    assert.equal((await wifiResponse).status(), 200)
    const scan = p.getByRole('button', { name: 'Scan networks' })
    await scan.waitFor()
    if (process.argv.includes('--scan')) {
      await scan.click()
      // The service may still have results from an earlier scan.
      const phase = (value) => p.locator('.wifi-status[data-phase="' + value + '"]')
        .waitFor({ state: 'attached', timeout: 16000 })
      await phase('scanning')
      await phase('scanned')
      const found = await p.locator('.wifi-picker tbody tr').count()
      assert.ok(found > 0, 'No access points available to check the picker')
      await checkMobile('Wi-Fi scan')
      console.log('PASS Wi-Fi scan', found, 'networks')
      const first = p.locator('.wifi-picker tbody tr button:enabled').first()
      if (await first.count()) {
        await first.click()
        const mode = p.getByLabel('Connection mode')
        assert.deepEqual(await mode.locator('option').evaluateAll(opts => opts.map(o => o.value)),
          ['auto', 'prefer5', 'prefer24', 'lock'])
        await mode.selectOption('lock')
        assert.ok(await p.getByLabel('Access point').locator('option').count())
        await checkMobile('Wi-Fi BSSID picker')
        await mode.selectOption('auto')
        assert.equal(await p.getByLabel('Access point').count(), 0)
      } else {
        await p.getByRole('button', { name: 'Close', exact: true }).click()
      }
    }
  } else {
    await p.getByRole('link', { name: 'Open via USB' }).waitFor()
  }
  await checkMobile('settings')
  await p.getByLabel('Sampling interval').selectOption('5')
  await p.reload()
  assert.equal(await p.getByLabel('Sampling interval').inputValue(), '5')
  await p.evaluate(() => (location.hash = 'network'))
  await p.waitForFunction(() => window.framesSeen['/events/network?min=5'])
  await p.evaluate(() => window.dispatchEvent(new PageTransitionEvent('pagehide')))
  assert.equal(await p.evaluate(() => window.streams.size), 0)
  await p.evaluate(() => window.dispatchEvent(new PageTransitionEvent('pageshow')))
  assert.deepEqual(await p.evaluate(() => [...window.streams].map((stream) => stream.path)),
    ['/events/trend?min=5', '/events/network?min=5'])
  assert.deepEqual(errors, [])
  console.log('PASS filters, on-demand collectors, saved preferences and page leave/restore')
  await p.close()
  if (process.argv.includes('--idle')) {
    await new Promise((resolve) => setTimeout(resolve, 18000))
    const status = workerStatus()
    console.log(status.match(/^(?:MainPID|ActiveState|CPUUsageNSec|MemoryCurrent)=.+/gm))
    assert.equal(status.match(/^MainPID=0\s*$/gm)?.length, 2)
    console.log('PASS both workers stopped after closing the last tab')
  }
} finally {
  await browser.close()
}
