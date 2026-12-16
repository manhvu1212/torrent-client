import { useEffect, useRef, useState } from 'react'
import { api, fileToSource, type Inspection, type NewTorrent, type Source } from './api'
import { bytes, t } from './i18n'
import { Dialog } from './parts'
import { inShell, pickFolder } from './shell'

const label = (s: Source) => ('magnet' in s ? s.magnet : s.name)

interface Item { source: Source; info: Inspection | null; error: string | null }

export function AddDialog({ initial, onClose }: { initial: Source[]; onClose: () => void }) {
  const [links, setLinks] = useState(initial.filter(s => 'magnet' in s).map(label).join('\n'))
  const [files, setFiles] = useState<Source[]>(initial.filter(s => 'torrent' in s))
  const [items, setItems] = useState<Item[]>([])
  const [folder, setFolder] = useState('')
  const [paused, setPaused] = useState(false)
  const [sequential, setSequential] = useState(false)
  const [skipped, setSkipped] = useState<ReadonlySet<number>>(new Set())
  const [busy, setBusy] = useState(false)
  const picker = useRef<HTMLInputElement>(null)

  useEffect(() => { void api.settings().then(s => setFolder(f => f || String(s.download_dir))) }, [])

  // Look into every source shortly after the last change.
  useEffect(() => {
    let stale = false
    const timer = setTimeout(async () => {
      const magnets = [...new Set(links.split(/\n|\s+(?=magnet:)/).map(x => x.trim()).filter(Boolean))].map(magnet => ({ magnet }))
      const next = await Promise.all([...files, ...magnets].map(async (source): Promise<Item> => {
        try { return { source, info: await api.inspect(source), error: null } }
        catch (e) { return { source, info: null, error: (e as Error).message } }
      }))
      if (!stale) { setItems(next); setSkipped(new Set()) }
    }, 250)
    return () => { stale = true; clearTimeout(timer) }
  }, [links, files])

  const usable = items.filter(i => i.info && !i.info.duplicate)
  const single = items.length === 1 && usable.length === 1 && usable[0]!.info!.files.length ? usable[0]!.info! : null
  const chosen = single?.files.filter(f => !skipped.has(f.index)) ?? []
  const ready = usable.length > 0 && folder !== '' && (!single || chosen.length > 0)

  async function add() {
    setBusy(true)
    const options: NewTorrent = { save_path: folder, paused, sequential }
    if (single && skipped.size) {
      options.file_priorities = Array(Math.max(...single.files.map(f => f.index)) + 1).fill(4)
      for (const i of skipped) options.file_priorities![i] = 0
    }
    const failed: Item[] = []
    for (const i of usable) {
      try { await api.add(i.source, options) } catch (e) { failed.push({ ...i, info: null, error: (e as Error).message }) }
    }
    if (failed.length) { setItems(failed); setBusy(false) } else onClose()
  }

  async function take(list: FileList | null) {
    if (list?.length) { const more = await Promise.all([...list].map(fileToSource)); setFiles(f => [...f, ...more]) }
  }

  return (
    <Dialog title={t('addTitle')} onClose={onClose} wide>
      <form onSubmit={e => { e.preventDefault(); if (ready && !busy) void add() }}>
        <div className="dialog-body">
          <label>{t('links')}
            <textarea rows={3} value={links} data-autofocus spellCheck={false} onChange={e => setLinks(e.target.value)} placeholder="magnet:?xt=urn:btih:…" />
          </label>
          <input ref={picker} type="file" accept=".torrent" multiple hidden onChange={e => { void take(e.target.files); e.target.value = '' }} />
          <div><button type="button" onClick={() => picker.current!.click()}>{t('chooseFiles')}</button></div>

          {items.length > 0 && (
            <ul className="sources">
              {items.map((i, n) => (
                <li key={n}>
                  <span className="path">{i.info?.name || label(i.source)}</span>
                  <span className={i.error || i.info?.duplicate ? 'bad' : 'faint'}>
                    {i.error ?? (i.info!.duplicate ? t('duplicate') : i.info!.size === null ? t('magnetNoFiles') : bytes(i.info!.size))}
                  </span>
                </li>
              ))}
            </ul>
          )}

          {single && single.files.length > 1 && (
            <fieldset className="file-choice">
              <legend>{t('selectedFiles', { n: chosen.length, total: single.files.length, size: bytes(chosen.reduce((a, f) => a + f.size, 0)) })}</legend>
              <div className="links">
                <button type="button" className="link" onClick={() => setSkipped(new Set())}>{t('selectAll')}</button>
                <button type="button" className="link" onClick={() => setSkipped(new Set(single.files.map(f => f.index)))}>{t('selectNone')}</button>
              </div>
              <div className="file-list">
                {single.files.map(f => (
                  <label key={f.index} className="check">
                    <input type="checkbox" checked={!skipped.has(f.index)}
                      onChange={() => setSkipped(s => { const next = new Set(s); if (!next.delete(f.index)) next.add(f.index); return next })} />
                    <span className="path">{f.path}</span><span className="faint">{bytes(f.size)}</span>
                  </label>
                ))}
              </div>
            </fieldset>
          )}

          <label>{t('saveTo')}
            <span className="with-button">
              <input value={folder} spellCheck={false} onChange={e => setFolder(e.target.value)} />
              {inShell && <button type="button" onClick={() => void pickFolder(folder).then(p => { if (p) setFolder(p) })}>{t('browse')}</button>}
            </span>
          </label>
          <label className="check"><input type="checkbox" checked={paused} onChange={e => setPaused(e.target.checked)} />{t('startPaused')}</label>
          <label className="check"><input type="checkbox" checked={sequential} onChange={e => setSequential(e.target.checked)} />{t('sequential')}</label>
        </div>
        <footer>
          <button type="button" onClick={onClose}>{t('cancel')}</button>
          <button className="primary" disabled={!ready || busy}>{t('add')}{usable.length > 1 ? ` (${usable.length})` : ''}</button>
        </footer>
      </form>
    </Dialog>
  )
}
