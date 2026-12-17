import { useEffect, useState } from 'react'
import { api, getToken, type Remote, type Settings } from './api'
import { chooseLanguage, languageChoice, t, type Key } from './i18n'
import { copy, Dialog, FolderInput } from './parts'
import { Schedule } from './Schedule'
import { inShell, pickFile, setAutostart, shellInfo } from './shell'

const KB = new Set(['download_rate_limit', 'upload_rate_limit', 'alt_download_rate_limit', 'alt_upload_rate_limit']) // shown in KB/s, stored in bytes/s
const groups: { title: Key; keys: Key[] }[] = [
  { title: 'sDownloads', keys: ['download_dir', 'watch_dir'] },
  { title: 'sSpeed', keys: ['download_rate_limit', 'upload_rate_limit', 'alt_download_rate_limit', 'alt_upload_rate_limit', 'limit_local_peers', 'schedule_enabled', 'schedule'] },
  { title: 'sQueue', keys: ['active_downloads', 'active_seeds', 'active_limit', 'seed_ratio_limit', 'seed_time_limit'] },
  { title: 'sRss', keys: ['rss_interval'] },
  { title: 'sNetwork', keys: ['listen_port', 'port_forwarding', 'listen_address', 'max_connections', 'encryption', 'dht', 'pex', 'lsd', 'utp', 'ip_filter_file'] },
  { title: 'sProxy', keys: ['proxy_type', 'proxy_host', 'proxy_port', 'proxy_username', 'proxy_password', 'proxy_peers'] },
  { title: 'sRemote', keys: ['remote_enabled', 'remote_port'] },
]
const choices: Record<string, [string, string][]> = {
  encryption: [['preferred', t('preferred')], ['required', t('required')], ['disabled', t('disabled')]],
  proxy_type: [['none', t('none')], ['socks5', 'SOCKS5'], ['http', 'HTTP']],
}

export function SettingsDialog({ onClose }: { onClose: () => void }) {
  const [saved, setSaved] = useState<Settings | null>(null)
  const [draft, setDraft] = useState<Record<string, string | boolean>>({})
  const [error, setError] = useState('')
  const [autostart, setAutostartDraft] = useState(shellInfo?.autostart ?? false)
  const [remote, setRemote] = useState<Remote | null>(null)
  const [chosenLanguage, setChosenLanguage] = useState(languageChoice)
  useEffect(() => { void api.settings().then(setSaved); void api.remote().then(setRemote) }, [])
  if (!saved) return null

  const shown = (key: string): string | boolean => {
    const v = draft[key] ?? saved[key] ?? ''
    return typeof v === 'number' ? String(KB.has(key) ? Math.round(v / 1024) : v) : v
  }
  const set = (key: string, value: string | boolean) => setDraft(d => ({ ...d, [key]: value }))

  async function save() {
    const change: Settings = {}
    for (const [key, value] of Object.entries(draft)) {
      if (key === 'proxy_password') { if (value) change[key] = value }
      else if (typeof saved![key] === 'number') {
        if (!/^-?\d+$/.test(String(value).trim())) return setError(`${t(key as Key)}: ${value}`)
        change[key] = Number(value) * (KB.has(key) ? 1024 : 1)
      } else change[key] = value
    }
    try {
      if (Object.keys(change).length) await api.patchSettings(change)
      if (shellInfo && autostart !== shellInfo.autostart) setAutostart(autostart)
      if (change.remote_enabled || (saved!.remote_enabled && change.remote_port)) {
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

  return (
    <Dialog title={t('settings')} onClose={onClose} wide>
      <form onSubmit={e => { e.preventDefault(); void save() }}>
        <div className="dialog-body">
          {groups.map(g => (
            <fieldset key={g.title}>
              <legend>{t(g.title)}</legend>
              {g.keys.filter(k => !hidden(k)).map(key => {
                const value = shown(key)
                if (key === 'schedule') return <Schedule key={key} value={String(value)} onChange={v => set(key, v)} />
                if (key === 'download_dir' || key === 'watch_dir')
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
                    <button type="button" className="link" onClick={() => void copy(`${a}/#token=${getToken()}`)}>{t('copyLink')}</button></li>
                ))}</ul>}
              </>}
            </fieldset>
          ))}
          <fieldset>
            <legend>{t('sAppearance')}</legend>
            {shellInfo && <label className="check"><input type="checkbox" checked={autostart} onChange={e => setAutostartDraft(e.target.checked)} />{t('autostart')}</label>}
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
