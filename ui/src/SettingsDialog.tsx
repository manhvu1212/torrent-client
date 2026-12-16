import { useEffect, useState } from 'react'
import { api, type Settings } from './api'
import { chooseLanguage, languageChoice, t, type Key } from './i18n'
import { Dialog } from './parts'
import { inShell, pickFolder } from './shell'

const KB = new Set(['download_rate_limit', 'upload_rate_limit']) // shown in KB/s, stored in bytes/s
const groups: { title: Key; keys: Key[] }[] = [
  { title: 'sDownloads', keys: ['download_dir'] },
  { title: 'sSpeed', keys: ['download_rate_limit', 'upload_rate_limit'] },
  { title: 'sQueue', keys: ['active_downloads', 'active_seeds', 'active_limit'] },
  { title: 'sNetwork', keys: ['listen_port', 'port_forwarding', 'listen_address', 'max_connections', 'encryption', 'dht', 'pex', 'lsd', 'utp'] },
  { title: 'sProxy', keys: ['proxy_type', 'proxy_host', 'proxy_port', 'proxy_username', 'proxy_password', 'proxy_peers'] },
]
const choices: Record<string, [string, string][]> = {
  encryption: [['preferred', t('preferred')], ['required', t('required')], ['disabled', t('disabled')]],
  proxy_type: [['none', t('none')], ['socks5', 'SOCKS5'], ['http', 'HTTP']],
}

export function SettingsDialog({ onClose }: { onClose: () => void }) {
  const [saved, setSaved] = useState<Settings | null>(null)
  const [draft, setDraft] = useState<Record<string, string | boolean>>({})
  const [error, setError] = useState('')
  const [chosenLanguage, setChosenLanguage] = useState(languageChoice)
  useEffect(() => { void api.settings().then(setSaved) }, [])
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
      onClose()
      chooseLanguage(chosenLanguage)
    } catch (e) { setError((e as Error).message) }
  }

  const hidden = (key: string) => key.startsWith('proxy_') && key !== 'proxy_type' && shown('proxy_type') === 'none'

  return (
    <Dialog title={t('settings')} onClose={onClose} wide>
      <form onSubmit={e => { e.preventDefault(); void save() }}>
        <div className="dialog-body">
          {groups.map(g => (
            <fieldset key={g.title}>
              <legend>{t(g.title)}</legend>
              {g.keys.filter(k => !hidden(k)).map(key => {
                const value = shown(key)
                if (typeof value === 'boolean')
                  return <label key={key} className="check"><input type="checkbox" checked={value} onChange={e => set(key, e.target.checked)} />{t(key)}</label>
                return (
                  <label key={key} className="side">{t(key)}
                    {choices[key]
                      ? <select value={value} onChange={e => set(key, e.target.value)}>{choices[key].map(([v, text]) => <option key={v} value={v}>{text}</option>)}</select>
                      : <span className="with-button">
                          <input value={value} spellCheck={false} type={key === 'proxy_password' ? 'password' : 'text'} autoComplete="off"
                            placeholder={key === 'proxy_password' && saved.proxy_password_set ? t('passwordSet') : ''} onChange={e => set(key, e.target.value)} />
                          {key === 'download_dir' && inShell &&
                            <button type="button" onClick={() => void pickFolder(value).then(p => { if (p) set(key, p) })}>{t('browse')}</button>}
                        </span>}
                  </label>
                )
              })}
            </fieldset>
          ))}
          <fieldset>
            <legend>{t('sAppearance')}</legend>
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
