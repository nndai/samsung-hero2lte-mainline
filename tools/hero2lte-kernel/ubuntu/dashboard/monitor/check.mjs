import { chromium } from 'playwright-core'
import assert from 'node:assert/strict'
import os from 'node:os'
import path from 'node:path'
const browser = await chromium.launch({ channel: 'chrome', headless: true })
try {
  const p = await browser.newPage()
  const errors = []
  p.on('pageerror', (e) => errors.push(e.message))
  await p.goto('http://127.0.0.1:4187/')
  await p.getByText('Live · USB').waitFor({ timeout: 35000 })
  await p.locator('.chart-svg').waitFor({ timeout: 26000 })
  const clocks = await p.locator('.core-foot').allTextContents()
  console.log(clocks)
  assert.equal(clocks.filter(x => /Avg \d+ MHzAt max \d+\.\d%/.test(x)).length, 2)
  const boot = (await (await p.request.get('http://127.0.0.1:4187/api/snapshot')).json()).sample.boot
  for (const [width, height] of [
    [1440, 980],
    [390, 844],
  ]) {
    await p.setViewportSize({ width, height })
    for (const name of ['overview', 'hardware', 'power', 'network', 'services', 'storage', 'logs']) {
      await p.goto('http://127.0.0.1:4187/#' + name)
      await p.waitForFunction((id) => document.querySelector('h1')?.innerText.toLowerCase() === id, name, {
        timeout: 5000,
      })
      const overflow = await p.evaluate(() => document.documentElement.scrollWidth - innerWidth)
      console.log(width, name, overflow)
      assert.equal(overflow, 0)
      assert.equal(await p.getByText('Demo data').count(), 0)
      if (name === 'overview') {
        await p.screenshot({ path: path.join(os.tmpdir(), 'ss7e-live-' + width + '.png') })
        await p.getByRole('button', { name: 'RAM', exact: true }).first().click()
        await p.locator('select').first().selectOption('60')
      }
      if (name === 'services') {
        await p.getByLabel('Find process').fill('systemd')
        assert.ok(await p.locator('tbody th').count())
      }
      if (name === 'logs') {
        await p.getByText('Pause', { exact: true }).click()
        await p.getByLabel('Search log').fill('kernel')
        const download = p.waitForEvent('download', { timeout: 4000 })
        await p.getByRole('button', { name: /Export/ }).click({ timeout: 3000 })
        assert.equal((await download).suggestedFilename(), 'ss7e-journal.txt')
      }
    }
  }
  assert.deepEqual(errors, [])
  assert.equal((await (await p.request.get('http://127.0.0.1:4187/api/snapshot')).json()).sample.boot, boot)
  console.log('PASS')
} finally {
  await browser.close()
}
