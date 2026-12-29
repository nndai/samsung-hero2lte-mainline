// Opt-in USB hardware test. The supplied WPA2 network must have both bands.
// Password is read from stdin. Leaves the tested SSID in auto mode on success.
import assert from 'node:assert/strict'
import { X509Certificate } from 'node:crypto'
import { readFileSync } from 'node:fs'
import { homedir } from 'node:os'
import { request } from 'node:https'
import { execFileSync } from 'node:child_process'
import { setTimeout as sleep } from 'node:timers/promises'

const home = homedir() + '/.ss7e/'
const [, user, secret] = readFileSync(home + 'monitor-usb.txt', 'utf8').trim().split(/\r?\n/)
const cert = readFileSync(home + 'monitor-usb-cert.pem')
const origin = 'https://192.168.77.2:8443'
const name = process.argv[2]
const password = name && readFileSync(0, 'utf8').replace(/\r?\n$/, '')
function api(body) {
  return new Promise((resolve, reject) => {
    const req = request(origin + '/api/wifi', {
      method: body ? 'POST' : 'GET', ca: cert, timeout: 6000,
      checkServerIdentity(_, peer) {
        if (peer.fingerprint256 !== new X509Certificate(cert).fingerprint256)
          return new Error('USB certificate mismatch')
      },
      headers: { Origin: origin, 'Content-Type': 'application/json' },
      auth: user + ':' + secret,
    }, res => {
      let text = ''
      res.on('data', chunk => { text += chunk })
      res.on('end', () => {
        if (res.statusCode !== 200) return reject(new Error('HTTP ' + res.statusCode))
        try { resolve(JSON.parse(text)) } catch (err) { reject(err) }
      })
    })
    req.on('error', reject).on('timeout', () => req.destroy(new Error('timeout')))
    req.end(body ? JSON.stringify(body) : undefined)
  })
}
async function run(body) {
  let status = await api(body)
  for (let i = 0; i < 65 && ['scanning', 'connecting'].includes(status.phase); i++) {
    await sleep(1000)
    status = await api()
  }
  return status
}
function firmware(variable) {
  // brcmfmac vendor.h DCMD GET_VAR on the USB test fixture.
  const data = Buffer.alloc(68)
  data.writeUInt32LE(262)
  data.writeUInt32LE(48, 4)
  data.writeUInt32LE(20, 8)
  data.write(variable, 20)
  const out = execFileSync('ssh', ['-o', 'BatchMode=yes', 'ss7e-usb', 'sudo', '-n',
    'iw', 'dev', 'wlp1s0', 'vendor', 'recvbin', '0x001018', '0x1', '-'], { input: data })
  assert.equal(out.readUInt16LE(2), 2)
  return out.subarray(4)
}
if (!name) {
  const { networks, ...info } = await run({ action: 'scan' })
  console.log(info, networks?.length)
  process.exit(info.phase === 'scanned' ? 0 : 1)
}
assert.ok(password?.length >= 8)
const modes = process.argv.slice(3)
let lockedHigh = false
for (const mode of modes.length ? modes : ['prefer5', 'prefer24', 'lock', 'lock', 'auto']) {
  const scan = await run({ action: 'scan' })
  assert.equal(scan.phase, 'scanned', scan.message)
  const candidates = scan.networks.filter(n => n.name === name && n.security === 'wpa2')
  const low = candidates.find(n => n.frequency < 3000)
  const high = candidates.find(n => n.frequency > 5000)
  assert.ok(low && high, 'Both bands must be visible')
  // Pass the opposite BSSID for preferences. Only lock may pin it.
  const target = mode === 'prefer5' || (mode === 'lock' && lockedHigh) ? low : high
  if (mode === 'lock') lockedHigh = !lockedHigh
  const status = await run({ action: 'connect', mode, bssid: target.bssid, password })
  console.log(new Date().toISOString(), mode, low.signal, high.signal, status)
  assert.equal(status.phase, 'connected', status.message)
  assert.equal(status.mode, mode)
  assert.ok(status.ip)
  assert.ok(candidates.some(n => n.bssid === status.activeBssid))
  const off = firmware('roam_off').readUInt32LE()
  const pref = firmware('join_pref').subarray(4, 12)
  console.log('roam_off', off, 'join_pref', pref.toString('hex'))
  assert.equal(off, Number(mode === 'lock'))
  assert.equal(pref[6], mode.startsWith('prefer') ? 16 : 8)
  if (mode === 'lock') assert.equal(status.activeBssid, target.bssid)
  const link = execFileSync('ssh', ['ss7e-usb', 'iw dev wlp1s0 link; gw=$(ip -4 route show default dev wlp1s0 | head -1 | cut -d" " -f3); test -n "$gw" && sudo -n busybox ping -I wlp1s0 -c 3 -W 2 "$gw" | tail -2'], {encoding:'utf8'})
  console.log(link)
  assert.match(link, /[1-3] packets received/)
  if (mode.startsWith('prefer')) {
    const five = mode === 'prefer5'
    assert.ok(pref.includes(Buffer.from([4, 2, 16, five ? 1 : 2])))
    console.log('preferred band at association', status.activeBssid === (five ? high.bssid : low.bssid))
  }
}
