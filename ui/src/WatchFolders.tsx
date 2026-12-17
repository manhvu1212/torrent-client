import { useState } from 'react'
import type { WatchFolder } from './api'
import { t } from './i18n'
import { FolderInput, LabelInput } from './parts'

export const newWatchFolder = (path: string): WatchFolder => ({ path, save_path: '', label: '', subfolders: true, keep_folders: false, paused: false })

/** The folders whose torrent files are added by themselves, with the rules for each. One is open for editing at a time. */
export function WatchFolders({ value, onChange, defaultFolder }: { value: WatchFolder[]; onChange: (value: WatchFolder[]) => void; defaultFolder: string }) {
  const [open, setOpen] = useState<number | null>(null)
  const change = (index: number, part: Partial<WatchFolder>) => onChange(value.map((f, i) => (i === index ? { ...f, ...part } : f)))
  return (
    <div className="watch">
      <span>{t('watch_folders')}</span>
      {value.map((f, i) => open === i
        ? (
          <div key={i} className="watch-edit">
            <label>{t('watchPath')}<FolderInput value={f.path} onChange={path => change(i, { path })} autoFocus={!f.path} /></label>
            <label>{t('saveToOptional')}<FolderInput value={f.save_path} onChange={save_path => change(i, { save_path })} /></label>
            <label>{t('label')}<LabelInput value={f.label} onChange={label => change(i, { label })} /></label>
            {(['subfolders', 'keep_folders', 'paused'] as const).map(k => (k !== 'keep_folders' || f.subfolders) && (
              <label key={k} className="check"><input type="checkbox" checked={f[k]} onChange={e => change(i, { [k]: e.target.checked })} />
                {t(k === 'subfolders' ? 'alsoSubfolders' : k === 'keep_folders' ? 'keepFolders' : 'startPaused')}</label>
            ))}
            <div className="links">
              <button type="button" onClick={() => setOpen(null)}>{t('done')}</button>
              <button type="button" onClick={() => { setOpen(null); onChange(value.filter((_, n) => n !== i)) }}>{t('stopWatching')}</button>
            </div>
          </div>
        ) : (
          <button key={i} type="button" className="watch-row" onClick={() => setOpen(i)}>
            <span className="path">{f.path || '…'}</span>
            <span className="faint path">→ {f.save_path || defaultFolder}{f.label && ` · ${f.label}`}</span>
          </button>
        ))}
      <div><button type="button" onClick={() => { onChange([...value, newWatchFolder('')]); setOpen(value.length) }}>{t('addWatchFolder')}</button></div>
      {value.length > 0 && <p className="faint">{t('watchHelp')}</p>}
    </div>
  )
}
