// Drives the built application: node test/e2e.mjs <folder with torrent-client.exe> <tc.exe>
// Opens real windows. Uses a temporary data directory and only 127.0.0.1. Windows only.
import { execFileSync, spawn } from 'node:child_process'
import { copyFileSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync, existsSync } from 'node:fs'
import { Agent, request } from 'node:http'
import { tmpdir } from 'node:os'
import { join, resolve } from 'node:path'
import assert from 'node:assert/strict'

const [folder, tc] = process.argv.slice(2).map(p => resolve(p))
const root = mkdtempSync(join(tmpdir(), 'tc-desktop-')), data = join(root, 'data'), CDP = 9333
const env = { ...process.env, TC_DATA_DIR: data, WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS: `--remote-debugging-port=${CDP}` }
const sleep = ms => new Promise(r => setTimeout(r, ms))
const started = new Set()
const api = () => JSON.parse(readFileSync(join(data, 'api.json'), 'utf8'))

async function until(what, f, timeout = 20000) {
  const end = Date.now() + timeout
  while (Date.now() < end) { try { const v = await f(); if (v) return v } catch { /* not yet */ } await sleep(50) }
  throw new Error('timeout: ' + what)
}
const agent = new Agent({ keepAlive: true, maxSockets: 8 })
const call = (method, path, body) => new Promise((done, fail) => {
  const { url, token } = api()
  const r = request(`${url}/api/v1${path}`, { method, agent, headers: { Authorization: `Bearer ${token}` } }, res => {
    let text = ''
    res.on('data', d => { text += d }).on('end', () => (res.statusCode < 300 ? done(text && JSON.parse(text)) : fail(new Error(text))))
  })
  r.on('error', fail).end(body && JSON.stringify(body))
})
function start(program, args) {
  const p = spawn(join(folder, program), args, { env, stdio: 'ignore' })
  started.add(p)
  p.on('exit', code => { p.code = code ?? -1; started.delete(p) })
  return p
}
const pages = async () => (await (await fetch(`http://127.0.0.1:${CDP}/json`)).json()).filter(t => t.type === 'page')
async function page() {
  const target = await until('window', async () => (await pages()).find(t => t.url.startsWith(api().url)), 30000)
  const ws = new WebSocket(target.webSocketDebuggerUrl)
  await new Promise((r, f) => { ws.onopen = r; ws.onerror = f })
  let id = 0
  const waiting = new Map()
  ws.onmessage = m => { const d = JSON.parse(m.data); waiting.get(d.id)?.(d); waiting.delete(d.id) }
  const send = (method, params = {}) => new Promise(r => { waiting.set(++id, r); ws.send(JSON.stringify({ id, method, params })) })
  return {
    send,
    close: () => ws.close(),
    async js(expression) {
      const r = await send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true })
      if (r.result.exceptionDetails) throw new Error(JSON.stringify(r.result.exceptionDetails))
      return r.result.result.value
    },
  }
}
const ps = script => execFileSync('powershell', ['-NoProfile', '-Command', script], { encoding: 'utf8' }).trim()
const corePid = () => Number(ps(`(Get-CimInstance Win32_Process -Filter "Name='torrent-core.exe'" | Where-Object CommandLine -like '*${root.split('\\').pop()}*').ProcessId`))
const step = text => console.log('ok  ' + text)

// The application allows one copy: a second one hands its arguments to the first and ends. A copy that is in use would
// receive the test's links and files.
const running = ps(`(Get-Process torrent-client -ErrorAction SilentlyContinue | Where-Object Path -notlike '${folder}*').Count`)
if (running !== '0') {
  console.error('FAILED Torrent Client is running; quit it first. This test does not stop it.')
  process.exit(2)
}

try {
  // Settings that keep the test inside this computer, saved before the application starts.
  writeFileSync(join(root, 's.json'), JSON.stringify({ listen_address: '127.0.0.1' }))
  const prepare = start('torrent-core.exe', ['--data-dir', data, '--listen', '127.0.0.1:0', '--settings', join(root, 's.json')])
  await until('core', () => call('GET', '/status'))
  await call('PATCH', '/settings', { listen_address: '127.0.0.1', listen_port: 46881, dht: false, lsd: false, port_forwarding: false })
  await call('POST', '/shutdown')
  await until('core stop', () => prepare.code === 0)

  let t = Date.now()
  const app = start('torrent-client.exe', [])
  let w = await page()
  await until('page', () => w.js(`!!document.querySelector('.toolbar')`))
  step(`window ready after ${Date.now() - t} ms`)
  // "Start together with Windows": on, seen in the registry, and off again.
  const run = () => ps(`(Get-ItemProperty 'HKCU:\\Software\\Microsoft\\Windows\\CurrentVersion\\Run').'Torrent Client'`)
  const runBefore = run()
  if (!runBefore) {
    await w.js(`void (location.href = 'tcshell:autostart?on')`)
    await until('autostart on', () => run().includes('torrent-client.exe') && run().includes('--hidden'))
    await w.js(`void (location.href = 'tcshell:autostart?off')`)
    await until('autostart off', () => !run())
    step('start together with Windows can be switched on and off')
  }
  assert.equal(await w.js('location.hash'), '')

  const magnet = 'magnet:?xt=urn:btih:0123456789abcdef0123456789abcdef01234567&dn=From%20Windows'
  const second = start('torrent-client.exe', [magnet])
  await until('second start ends', () => second.code === 0)
  await until('magnet in the dialog', () => w.js(`document.querySelector('dialog textarea')?.value === ${JSON.stringify(magnet)}`))
  step('a second start passes its magnet link to the first')
  await w.js(`document.querySelector('dialog header button').click()`)

  const name = 'Phim đỏ (2026)'
  writeFileSync(join(root, name), Buffer.alloc(300000, 7))
  execFileSync(tc, ['make', 'v1', join(root, name), join(root, name + '.torrent'), 'http://127.0.0.1:9/announce'])
  start('torrent-client.exe', [join(root, name + '.torrent')])
  await until('file in the dialog', () => w.js(`document.querySelector('dialog .sources')?.textContent.includes(${JSON.stringify(name)})`))
  await until('add button', () => w.js(`!document.querySelector('dialog .primary').disabled && (document.querySelector('dialog .primary').click(), true)`))
  await until('added', async () => (await call('GET', '/torrents')).some(x => x.name === name))
  step('a .torrent file with a Vietnamese name is opened and added')

  // A stand-in for the media player writes down what it was started with.
  const player = join(root, 'player.cmd'), heard = join(root, 'heard.txt')
  writeFileSync(player, `@echo %1>>"${heard}"\r\n`)
  writeFileSync(join(data, 'player.txt'), player)
  const added = (await call('GET', '/torrents')).find(x => x.name === name)
  const { path } = await call('POST', `/torrents/${added.id}/files/0/play`), film = api().url + path.replace(/[^/]*$/, 'film.mkv')
  const play = url => w.js(`void (location.href = 'tcshell:play?' + encodeURIComponent(${JSON.stringify(url)}))`)
  for (const foreign of ['http://127.0.0.1:1/stream/x', 'calc.exe', api().url + '/api/v1/status']) await play(foreign)
  await play(film)
  await until('player', () => readFileSync(heard, 'utf8').includes('film.mkv'))
  assert.equal(readFileSync(heard, 'utf8').trim().split(/\s+/).length, 1)
  step('the media player is started with addresses of this core only')

  // A whole folder, through the real dialog of Windows.
  const store = join(root, 'kho torrent'), target = join(root, 'out')
  for (const [n, sub] of [['one', '.'], ['two', 'Phim'], ['three', 'Phim/Hài']]) {
    mkdirSync(join(store, sub), { recursive: true })
    writeFileSync(join(root, n), n)
    execFileSync(tc, ['make', 'v1', join(root, n), join(store, sub, n + '.torrent'), 'http://127.0.0.1:9/announce'])
  }
  await w.js(`document.querySelector('.toolbar .primary').click()`)
  await until('dialog', () => w.js(`document.querySelectorAll('dialog .links button').length === 2`))
  await w.js(`document.querySelectorAll('dialog .links button')[1].click()`)
  execFileSync('powershell', ['-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', join(import.meta.dirname, 'pick-folder.ps1'), String(app.pid), store], { encoding: 'utf8' })
  await until('three torrents', () => w.js(`document.querySelectorAll('dialog .sources li').length === 3`), 10000)
  const type = value => w.js(`(() => { const i = [...document.querySelectorAll('dialog .with-button input')].find(i => /[\\\\/]/.test(i.value))
    Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, 'value').set.call(i, ${JSON.stringify(value)}); i.dispatchEvent(new Event('input', { bubbles: true })) })()`)
  await type(target)
  await w.js(`[...document.querySelectorAll('dialog label.check input')].slice(0, 2).forEach(i => i.click())`) // keep the subfolders, watch from now on
  await until('add', () => w.js(`!document.querySelector('dialog footer .primary').disabled && (document.querySelector('dialog footer .primary').click(), true)`))
  await until('places', async () => JSON.stringify((await call('GET', '/torrents')).filter(x => ['one', 'two', 'three'].includes(x.name)).map(x => x.save_path).sort())
    === JSON.stringify([target, join(target, 'Phim'), join(target, 'Phim', 'Hài')]))
  await until('folders', () => w.js(`[...document.querySelectorAll('.nav-folder')].map(f => f.textContent).join().includes('out3,Phim2,Hài1')`))
  step('all torrents of a folder are added below one folder, and the list is divided by folder')
  // A file that is copied into it later.
  writeFileSync(join(root, 'four'), 'four')
  execFileSync(tc, ['make', 'v1', join(root, 'four'), join(root, 'four.torrent'), 'http://127.0.0.1:9/announce'])
  mkdirSync(join(store, 'Nhạc'))
  copyFileSync(join(root, 'four.torrent'), join(store, 'Nhạc', 'four.torrent'))
  t = Date.now()
  await until('the later file', () => w.js(`[...document.querySelectorAll('.nav-folder')].map(f => f.textContent).join().includes('out4,Nhạc1,Phim2,Hài1')`))
  assert.equal((await call('GET', '/torrents')).find(x => x.name === 'four').save_path, join(target, 'Nhạc'))
  step(`a torrent file that is copied into the folder later is added by itself, after ${Date.now() - t} ms`)

  await Promise.all(Array.from({ length: 10000 }, (_, i) =>
    call('POST', '/torrents', { magnet: `magnet:?xt=urn:btih:${(i + 1).toString(16).padStart(40, '0')}&dn=Torrent ${i}`, paused: true })))
  await until('10 005 rows', () => w.js(`document.querySelector('.rows').getAttribute('aria-rowcount') === '10006'`), 30000)
  const scroll = await w.js(`(async () => {
    const v = document.querySelector('.rows'), frame = () => new Promise(requestAnimationFrame), gaps = []
    let last = await frame()
    for (let i = 0; i < 300; ++i) { v.scrollTop += 900; const now = await frame(); gaps.push(now - last); last = now }
    gaps.sort((a, b) => a - b)
    return { visible: document.visibilityState, p50: gaps[150], p95: gaps[285], max: gaps[299] }
  })()`)
  step(`scrolling 10 005 torrents: ${JSON.stringify(scroll)}`)

  const before = corePid()
  process.kill(before)
  await until('core restarted', () => { const now = corePid(); return now && now !== before }, 30000)
  w.close()
  w = await page()
  await until('page is back', () => w.js(`document.querySelector('.rows')?.getAttribute('aria-rowcount') === '10006'`), 30000)
  step('a killed core is started again and the window shows the list again')

  const memory = () => ps(`$all = Get-CimInstance Win32_Process; $ids = @(${app.pid}); do { $n = $ids.Count; $ids += @($all | Where-Object { $_.ParentProcessId -in $ids -and $_.ProcessId -notin $ids } | ForEach-Object ProcessId) } while ($ids.Count -gt $n); ` +
    `Get-CimInstance Win32_PerfFormattedData_PerfProc_Process | Where-Object { $_.IDProcess -in $ids } | Group-Object { $_.Name -replace '#.*' } | ForEach-Object { '{0} {1:N0} MB' -f $_.Name, (($_.Group | Measure-Object WorkingSetPrivate -Sum).Sum / 1MB) }`).replace(/\r?\n/g, ', ')
  step('memory with the window open: ' + memory())
  assert.equal(ps(`(Get-Process -Id ${app.pid}).CloseMainWindow()`), 'True') // what the X button does
  await until('window closed', async () => { try { return (await pages()).length === 0 } catch { return true } })
  await sleep(3000)
  assert.equal(app.code, undefined)
  assert.equal((await call('GET', '/status')).torrents, 10005)
  step('memory with the window closed, core still running: ' + memory())

  t = Date.now()
  start('torrent-client.exe', [])
  w = await page()
  await until('reopened', () => w.js(`document.querySelector('.rows')?.getAttribute('aria-rowcount') === '10006'`))
  step(`window opened again after ${Date.now() - t} ms`)

  // What Windows sends when the user shuts the computer down.
  execFileSync('powershell', ['-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', join(import.meta.dirname, 'end-session.ps1'), String(corePid())])
  await until('application ends', () => app.code === 0)
  const log = readFileSync(join(data, 'core.log'), 'utf8').trim().split('\n')
  assert.match(log.at(-1), /engine stopped/)
  assert.ok(!existsSync(join(data, 'api.json')))
  step('end of the Windows session: the core saves its state and the application ends')

  const again = start('torrent-client.exe', ['--hidden'])
  await until('core', () => call('GET', '/status'))
  assert.equal((await pages().catch(() => [])).length, 0)
  const quit = start('torrent-client.exe', ['--quit'])
  await until('quit', () => quit.code === 0 && again.code === 0)
  assert.match(readFileSync(join(data, 'core.log'), 'utf8').trim().split('\n').at(-1), /engine stopped/)
  step('--hidden opens no window, --quit stops everything')
  console.log('all passed')
} catch (e) {
  console.error('FAILED', e)
  if (existsSync(join(data, 'core.log'))) console.error(readFileSync(join(data, 'core.log'), 'utf8').split('\n').slice(-6).join('\n'))
  process.exitCode = 1
} finally {
  for (const p of started) try { execFileSync('taskkill', ['/T', '/F', '/PID', String(p.pid)], { stdio: 'ignore' }) } catch { /* gone */ }
  await sleep(1000)
  rmSync(root, { recursive: true, force: true, maxRetries: 5 })
  process.exit()
}
