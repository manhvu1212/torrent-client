// Builds a signed release with updates and, with --publish, puts it on the releases page of the GitHub repository.
//
//   node release.mjs [--publish] [--notes "text"]
//
// Needs, once: a key pair from `npx tauri signer generate -w <file>`, its public half in updater.json ("pubkey"), and these
// environment variables while this runs: TAURI_SIGNING_PRIVATE_KEY_PATH (the file) and TAURI_SIGNING_PRIVATE_KEY_PASSWORD.
// The private key must never be committed; without it no installed copy can be updated again.
// For a test with a local server: TC_UPDATE_ENDPOINT and TC_UPDATE_BASE replace the addresses, TC_UPDATER_PUBKEY the key, TC_VERSION the version.
import { execFileSync } from 'node:child_process'
import { existsSync, readFileSync, writeFileSync } from 'node:fs'
import { basename, join } from 'node:path'

const here = import.meta.dirname, args = process.argv.slice(2)
const publish = args.includes('--publish'), notes = args.includes('--notes') ? args[args.indexOf('--notes') + 1] : ''
const repo = 'manhvu1212/torrent-client'
const config = JSON.parse(readFileSync(join(here, 'updater.json'), 'utf8'))
const version = JSON.parse(readFileSync(join(here, 'tauri.conf.json'), 'utf8')).version
const fail = text => { console.error(text); process.exit(1) }

if (process.env.TC_UPDATER_PUBKEY) config.plugins.updater.pubkey = process.env.TC_UPDATER_PUBKEY // for tests
if (!config.plugins.updater.pubkey) fail('updater.json has no public key yet; see the top of this file.')
const keyFile = process.env.TAURI_SIGNING_PRIVATE_KEY_PATH
if (!keyFile || !existsSync(keyFile)) fail('TAURI_SIGNING_PRIVATE_KEY_PATH must name the private key.')
if (process.env.TC_UPDATE_ENDPOINT) {
  config.plugins.updater.endpoints = [process.env.TC_UPDATE_ENDPOINT]
  config.plugins.updater.dangerousInsecureTransportProtocol = process.env.TC_UPDATE_ENDPOINT.startsWith('http:')
}
if (process.env.TC_VERSION) config.version = process.env.TC_VERSION // for tests

const merged = join(here, '..', 'build', 'updater.json')
writeFileSync(merged, JSON.stringify(config))
const env = { ...process.env, TC_UPDATES: '1', TAURI_SIGNING_PRIVATE_KEY: readFileSync(keyFile, 'utf8'), CARGO_TARGET_DIR: join(here, '..', 'build', 'desktop') }
execFileSync('npm', ['run', 'build', '--', '--config', merged], { cwd: here, env, stdio: 'inherit', shell: true })

const out = join(here, '..', 'build', 'desktop', 'release', 'bundle', 'nsis')
const shipped = config.version ?? version
const installer = join(out, `Torrent Client_${shipped}_x64-setup.exe`)
const base = process.env.TC_UPDATE_BASE ?? `https://github.com/${repo}/releases/download/v${shipped}`
const latest = {
  version: shipped, notes, pub_date: new Date().toISOString(),
  platforms: { 'windows-x86_64': { signature: readFileSync(installer + '.sig', 'utf8'), url: `${base}/${encodeURIComponent(basename(installer))}` } },
}
writeFileSync(join(out, 'latest.json'), JSON.stringify(latest, null, 2))
console.log(`built ${installer} and latest.json`)

if (publish) {
  execFileSync('gh', ['release', 'create', `v${shipped}`, installer, join(out, 'latest.json'), '--repo', repo, '--title', `Torrent Client ${shipped}`, '--notes', notes || '-'],
    { stdio: 'inherit', env: { ...process.env, GH_TOKEN: execFileSync('gh', ['auth', 'token', '--user', 'manhvu1212'], { encoding: 'utf8' }).trim() } })
}
