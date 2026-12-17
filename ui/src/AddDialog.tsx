import { useEffect, useRef, useState } from 'react'
import { api, ApiError, fileToSource, isTorrentFile, linksIn, type Inspection, type NewTorrent, type Source, type WatchFolder } from './api'
import { bytes, t } from './i18n'
import { Dialog, FolderInput, LabelInput } from './parts'
import { inShell, pickTorrentFolder, shellKind } from './shell'
import { newWatchFolder } from './WatchFolders'

const folderOf = (s: Source) => ('torrent' in s && s.folder) || ''
/** "D:\\Films" and "a/b" become "D:\\Films\\a\\b". */
const below = (folder: string, sub: string) => {
  const separator = folder.includes('\\') ? '\\' : '/'
  return folder.replace(/[\\/]+$/, '') + separator + sub.split('/').join(separator)
}
const SHOWN = 200

const label = (s: Source) => ('magnet' in s ? s.magnet : 'url' in s ? s.url : s.name)

interface Item { source: Source; info: Inspection | null; error: string | null }

export function AddDialog({ initial, onClose }: { initial: Source[]; onClose: () => void }) {
  const [links, setLinks] = useState(initial.filter(s => !('torrent' in s)).map(label).join('\n'))
  const [files, setFiles] = useState<Source[]>(initial.filter(s => 'torrent' in s))
  const [items, setItems] = useState<Item[]>([])
  const [folder, setFolder] = useState('')
  const [label_, setLabel] = useState('')
  const [paused, setPaused] = useState(false)
  const [sequential, setSequential] = useState(false)
  const [skipped, setSkipped] = useState<ReadonlySet<number>>(new Set())
  const [keepFolders, setKeepFolders] = useState(false)
  const [done, setDone] = useState<number | null>(null) // how many have been added; null = not adding
  const [nothing, setNothing] = useState(false) // the chosen folder had no torrents
  const [watchable, setWatchable] = useState('') // the chosen folder; only the desktop shell can tell where it is
  const [watch, setWatch] = useState(false)
  const busy = done !== null
  const picker = useRef<HTMLInputElement>(null), folderPicker = useRef<HTMLInputElement>(null)
  const known = useRef(new Map<Source, Item>()) // files are only looked into once
  const closed = useRef(false)
  useEffect(() => { closed.current = false; return () => { closed.current = true } }, [])

  useEffect(() => { void api.settings().then(s => setFolder(f => f || String(s.download_dir))) }, [])

  // Look into every source shortly after the last change.
  useEffect(() => {
    let stale = false
    const timer = setTimeout(async () => {
      const next = await Promise.all([...files, ...linksIn(links)].map(async (source): Promise<Item> => {
        const before = known.current.get(source)
        if (before) return before
        let item: Item
        try { item = { source, info: await api.inspect(source), error: null } }
        catch (e) { item = { source, info: null, error: (e as Error).message } }
        if ('torrent' in source) known.current.set(source, item)
        return item
      }))
      if (!stale) { setItems(next); setSkipped(new Set()) }
    }, 400)
    return () => { stale = true; clearTimeout(timer) }
  }, [links, files])

  const usable = items.filter(i => i.info && !i.info.duplicate)
  const single = items.length === 1 && usable.length === 1 && usable[0]!.info!.files.length ? usable[0]!.info! : null
  const chosen = single?.files.filter(f => !skipped.has(f.index)) ?? []
  const ready = folder !== '' && (usable.length > 0 ? !single || chosen.length > 0 : watch && watchable !== '')

  async function add() {
    setDone(0)
    const options: NewTorrent = { save_path: folder, paused, sequential, label: label_.trim() }
    if (single && skipped.size) {
      options.file_priorities = Array(Math.max(...single.files.map(f => f.index)) + 1).fill(4)
      for (const i of skipped) options.file_priorities![i] = 0
    }
    const failed: Item[] = []
    for (const i of usable) {
      if (closed.current) return
      const sub = keepFolders ? folderOf(i.source) : ''
      try { await api.add(i.source, sub ? { ...options, save_path: below(folder, sub) } : options) }
      catch (e) {
        // A folder can hold the same torrent twice.
        if (!(e instanceof ApiError && e.code === 'duplicate' && usable.length > 1)) failed.push({ ...i, info: null, error: (e as Error).message })
      }
      setDone(n => (n ?? 0) + 1)
    }
    if (watch && watchable) {
      const same = (f: WatchFolder) => f.path.toLowerCase() === watchable.toLowerCase()
      try {
        const now = (await api.settings()).watch_folders as WatchFolder[]
        await api.patchSettings({ watch_folders: [...now.filter(f => !same(f)),
          { ...newWatchFolder(watchable), save_path: folder, label: options.label!, keep_folders: keepFolders, paused }] })
      } catch (e) { failed.push({ source: { torrent: '', name: watchable }, info: null, error: (e as Error).message }) }
    }
    if (failed.length) { setItems(failed); setDone(null) } else onClose()
  }

  async function take(list: FileList | null) {
    if (list?.length) more(await Promise.all([...list].filter(isTorrentFile).map(fileToSource)))
  }
  const more = (sources: Source[]) => { setNothing(!sources.length); setFiles(f => [...f, ...sources]) }
  const chooseFolder = () => { if (inShell) void pickTorrentFolder().then(c => { setWatchable(c.folder); more(c.sources) }); else folderPicker.current!.click() }

  return (
    <Dialog title={t('addTitle')} onClose={onClose} wide>
      <form onSubmit={e => { e.preventDefault(); if (ready && !busy) void add() }}>
        <div className="dialog-body">
          <label>{t('links')}
            <textarea rows={3} value={links} data-autofocus spellCheck={false} onChange={e => setLinks(e.target.value)} placeholder="magnet:?xt=urn:btih:…" />
          </label>
          <input ref={picker} type="file" accept=".torrent" multiple hidden onChange={e => { void take(e.target.files); e.target.value = '' }} />
          <input ref={e => { folderPicker.current = e; e?.setAttribute('webkitdirectory', '') }} type="file" hidden
            onChange={e => { void take(e.target.files); e.target.value = '' }} />
          <div className="links">
            <button type="button" onClick={() => picker.current!.click()}>{t('chooseFiles')}</button>
            {shellKind !== 'android' && <button type="button" onClick={chooseFolder}>{t('chooseFolder')}</button>}
          </div>
          {nothing && <p className="bad" role="alert">{t('noTorrentsInFolder')}</p>}

          {items.length > 0 && (
            <ul className="sources">
              {[...items].sort((a, b) => Number(!!b.error) - Number(!!a.error)).slice(0, SHOWN).map((i, n) => (
                <li key={n}>
                  <span className="path">{folderOf(i.source) && <span className="faint">{folderOf(i.source)}/ </span>}{i.info?.name || label(i.source)}</span>
                  <span className={i.error || i.info?.duplicate ? 'bad' : 'faint'}>
                    {i.error ?? (i.info!.duplicate ? t('duplicate') : i.info!.size === null ? t('magnetNoFiles') : bytes(i.info!.size))}
                  </span>
                </li>
              ))}
              {items.length > SHOWN && <li className="faint">{t('andMore', { n: items.length - SHOWN })}</li>}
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
            <FolderInput value={folder} onChange={setFolder} />
          </label>
          {items.some(i => folderOf(i.source)) && <label className="check"><input type="checkbox" checked={keepFolders} onChange={e => setKeepFolders(e.target.checked)} />{t('keepFolders')}</label>}
          {watchable && <label className="check"><input type="checkbox" checked={watch} onChange={e => setWatch(e.target.checked)} />{t('watchLater', { folder: watchable })}</label>}
          <label>{t('label')}<LabelInput value={label_} onChange={setLabel} /></label>
          <label className="check"><input type="checkbox" checked={paused} onChange={e => setPaused(e.target.checked)} />{t('startPaused')}</label>
          <label className="check"><input type="checkbox" checked={sequential} onChange={e => setSequential(e.target.checked)} />{t('sequential')}</label>
        </div>
        <footer>
          <button type="button" onClick={onClose}>{t('cancel')}</button>
          <button className="primary" disabled={!ready || busy}>{busy ? t('adding', { n: done, total: usable.length }) : t('add') + (usable.length > 1 ? ` (${usable.length})` : '')}</button>
        </footer>
      </form>
    </Dialog>
  )
}
