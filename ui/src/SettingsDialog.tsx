import { useEffect, useState } from 'react'
import { api, getToken, type Adapter, type Remote, type Settings, type WatchFolder } from './api'
import { useLive } from './store'
import { chooseLanguage, languageChoice, t, type Key } from './i18n'
import { copy, Dialog, FolderInput } from './parts'
import { qr } from './qr'
import { Schedule } from './Schedule'
import { WatchFolders } from './WatchFolders'
import { choosePlayer, disconnect, inShell, pickFile, setAutostart, shellInfo, shellKind } from './shell'

const KB = new Set(['download_rate_limit', 'upload_rate_limit', 'alt_download_rate_limit', 'alt_upload_rate_limit']) // shown in KB/s, stored in bytes/s
const groups: { title: Key; keys: Key[] }[] = [
  { title: 'sDownloads', keys: ['download_dir', 'watch_folders'] },
  { title: 'sSpeed', keys: ['download_rate_limit', 'upload_rate_limit', 'alt_download_rate_limit', 'alt_upload_rate_limit', 'limit_local_peers', 'schedule_enabled', 'schedule'] },
  { title: 'sQueue', keys: ['active_downloads', 'active_seeds', 'active_limit', 'seed_ratio_limit', 'seed_time_limit'] },
  { title: 'sRss', keys: ['rss_interval'] },
  { title: 'sNetwork', keys: ['network_interface', 'listen_port', 'port_forwarding', 'listen_address', 'max_connections', 'encryption', 'dht', 'pex', 'lsd', 'utp', 'webtorrent', 'stun_server', 'ip_filter_file'] },
  { title: 'sProxy', keys: ['proxy_type', 'proxy_host', 'proxy_port', 'proxy_username', 'proxy_password', 'proxy_peers'] },
  { title: 'sRemote', keys: ['remote_enabled', 'remote_port'] },
  { title: 'sPrograms', keys: ['qbt_enabled', 'qbt_port', 'webhook_url'] },
]
const choices: Record<string, [string, string][]> = {
  encryption: [['preferred', t('preferred')], ['required', t('required')], ['disabled', t('disabled')]],
  proxy_type: [['none', t('none')], ['socks5', 'SOCKS5'], ['http', 'HTTP']],
}

function QrCode({ text }: { text: string }) {
  const m = qr(text), size = m.length + 8 // with the quiet zone
  return (
    <svg className="qr" viewBox={`-4 -4 ${size} ${size}`} role="img" aria-label="QR">
      <rect x="-4" y="-4" width={size} height={size} fill="#fff" />
      <path d={m.flatMap((row, y) => row.map((dark, x) => (dark ? `M${x} ${y}h1v1h-1z` : ''))).join('')} fill="#000" />
    </svg>
  )
}

export function SettingsDialog({ onClose }: { onClose: () => void }) {
  const [saved, setSaved] = useState<Settings | null>(null)
  const [draft, setDraft] = useState<Settings>({})
  const [error, setError] = useState('')
  const [player, setPlayer] = useState(shellInfo?.player ?? null)
  const [autostart, setAutostartDraft] = useState(shellInfo?.autostart ?? false)
  const [remote, setRemote] = useState<Remote | null>(null)
  const { status } = useLive()
  const [adapters, setAdapters] = useState<Adapter[]>([])
  const [code, setCode] = useState('') // the link that is shown as a QR code
  const [chosenLanguage, setChosenLanguage] = useState(languageChoice)
  useEffect(() => { void api.settings().then(setSaved); void api.remote().then(setRemote); void api.interfaces().then(setAdapters) }, [])
  if (!saved) return null

  const shown = (key: string): string | boolean => {
    const v = draft[key] ?? saved[key] ?? ''
    return typeof v === 'number' ? String(KB.has(key) ? Math.round(v / 1024) : v) : v as string | boolean
  }
  const set = (key: string, value: string | boolean | WatchFolder[]) => setDraft(d => ({ ...d, [key]: value }))

  async function save() {
    const change: Settings = {}
    for (const [key, value] of Object.entries(draft)) {
      if (key === 'proxy_password') { if (value) change[key] = value }
      else if (typeof saved![key] === 'number') {
        if (!/^-?\d+$/.test(String(value).trim())) return setError(`${t(key as Key)}: ${value}`)
        change[key] = Number(value) * (KB.has(key) ? 1024 : 1)
      } else if (Array.isArray(value)) change[key] = value.filter(f => f.path.trim())
      else change[key] = value
    }
    try {
      if (Object.keys(change).length) await api.patchSettings(change)
      if (shellInfo && autostart !== shellInfo.autostart) setAutostart(autostart)
      if (change.remote_enabled || (saved!.remote_enabled && change.remote_port) || change.qbt_enabled || (saved!.qbt_enabled && change.qbt_port)) {
        // Stay open: now there are addresses to show.
        setSaved(await api.settings())
        setDraft({})
        setError('')
        setRemote(await api.remote())
        return
      }
      onClose()
      chooseLanguage(chosenLanguage)
    } catch (e) { setError((e as Error).message) }
  }

  const hidden = (key: string) => (key.startsWith('proxy_') && key !== 'proxy_type' && shown('proxy_type') === 'none')
    || (key === 'schedule' && !shown('schedule_enabled')) || (key === 'remote_port' && !shown('remote_enabled'))
    || (key === 'qbt_port' && !shown('qbt_enabled')) || (key === 'stun_server' && !shown('webtorrent'))
    || (['listen_address', 'webtorrent', 'stun_server'].includes(key) && !!shown('network_interface'))

  return (
    <Dialog title={t('settings')} onClose={onClose} wide>
      <form onSubmit={e => { e.preventDefault(); void save() }}>
        <div className="dialog-body">
          {groups.map(g => (
            <fieldset key={g.title}>
              <legend>{t(g.title)}</legend>
              {g.keys.filter(k => !hidden(k)).map(key => {
                const value = shown(key)
                if (key === 'network_interface') {
                  const known = adapters.some(a => a.name === value)
                  return (
                    <label key={key}>{t(key)}
                      <select value={String(value)} onChange={e => set(key, e.target.value)}>
                        <option value="">{t('allAdapters')}</option>
                        {value && !known && <option value={String(value)}>{value} ({t('notConnected')})</option>}
                        {[...adapters].sort((a, b) => Number(b.up) - Number(a.up)).map(a => <option key={a.name} value={a.name}>{a.name} ({a.up ? a.addresses[0] : t('notConnected')})</option>)}
                      </select>
                      {value && <span className="faint">{t('adapterHelp')}</span>}
                    </label>
                  )
                }
                if (key === 'schedule') return <Schedule key={key} value={String(value)} onChange={v => set(key, v)} />
                if (key === 'watch_folders')
                  return <WatchFolders key={key} value={(draft[key] ?? saved[key]) as WatchFolder[]} onChange={v => set(key, v)} defaultFolder={String(shown('download_dir'))} />
                if (key === 'download_dir')
                  return <label key={key}>{t(key)}<FolderInput value={String(value)} onChange={v => set(key, v)} /></label>
                if (key === 'ip_filter_file')
                  return <label key={key}>{t(key)}<span className="with-button">
                    <input value={String(value)} spellCheck={false} onChange={e => set(key, e.target.value)} />
                    {inShell && <button type="button" onClick={() => void pickFile(String(value)).then(p => { if (p) set(key, p) })}>{t('browse')}</button>}
                  </span></label>
                if (typeof value === 'boolean')
                  return <label key={key} className="check"><input type="checkbox" checked={value} onChange={e => set(key, e.target.checked)} />{t(key)}</label>
                return (
                  <label key={key} className="side">{t(key)}
                    {choices[key]
                      ? <select value={value} onChange={e => set(key, e.target.value)}>{choices[key].map(([v, text]) => <option key={v} value={v}>{text}</option>)}</select>
                      : <span className="with-button">
                          <input value={value} spellCheck={false} type={key === 'proxy_password' ? 'password' : 'text'} autoComplete="off"
                            placeholder={key === 'proxy_password' && saved.proxy_password_set ? t('passwordSet') : ''} onChange={e => set(key, e.target.value)} />
                        </span>}
                  </label>
                )
              })}
              {g.title === 'sRemote' && <>
                <p className="faint">{t('remoteHelp')}</p>
                {remote?.error && <p className="bad">{remote.error}</p>}
                {remote?.open && <ul className="sources">{remote.addresses.map(a => (
                  <li key={a}><span>{a}</span>
                    <span className="links">
                      <button type="button" className="link" onClick={() => setCode(code.startsWith(a + '/') ? '' : `${a}/#token=${getToken()}`)}>{t('qrCode')}</button>
                      <button type="button" className="link" onClick={() => void copy(`${a}/#token=${getToken()}`)}>{t('copyLink')}</button>
                    </span></li>
                ))}</ul>}
                {code && <div className="qr-box"><QrCode text={code} /><p className="faint">{t('qrHelp')}</p></div>}
                {!shellKind && /Android/.test(navigator.userAgent) && <a href={`tcremote://connect?link=${encodeURIComponent(`${location.origin}/#token=${getToken()}`)}`}>{t('openInApp')}</a>}
              </>}
              {g.title === 'sPrograms' && <>
                {remote?.qbt_error && <p className="bad">{remote.qbt_error}</p>}
                {remote?.qbt_open && <p className="faint">{t('qbtHelp', { port: String(saved.qbt_port) })} <button type="button" className="link" onClick={() => void copy(getToken())}>{t('copyPassword')}</button></p>}
              </>}
            </fieldset>
          ))}
          <fieldset>
            <legend>{t('sAppearance')}</legend>
            {status && <p className="faint">Torrent Client {status.version} · libtorrent {status.libtorrent}</p>}
            {shellInfo && <label className="check"><input type="checkbox" checked={autostart} onChange={e => setAutostartDraft(e.target.checked)} />{t('autostart')}</label>}
            {inShell && <label className="side">{t('player')}
              <span className="with-button"><span className="grow">{player ?? t('notChosen')}</span><button type="button" onClick={() => void choosePlayer().then(() => setPlayer(shellInfo?.player ?? null))}>{t('browse')}</button></span>
            </label>}
            {shellKind === 'android' && <button type="button" onClick={disconnect}>{t('otherServer')}</button>}
            <label className="side">{t('language')}
              <select value={chosenLanguage} onChange={e => setChosenLanguage(e.target.value)}>
                <option value="">{t('system')}</option><option value="vi">Tiếng Việt</option><option value="en">English</option>
              </select>
            </label>
          </fieldset>
        </div>
        <footer>
          <span className="bad grow" role="alert">{error}</span>
          <button type="button" onClick={onClose}>{t('cancel')}</button>
          <button className="primary">{t('save')}</button>
        </footer>
      </form>
    </Dialog>
  )
}
