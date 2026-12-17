import { useCallback, useDeferredValue, useEffect, useMemo, useRef, useState } from 'react'
import { AddDialog } from './AddDialog'
import { api, droppedTorrents, linksIn, setToken, type Source, type Torrent, type TorrentFile } from './api'
import { CreateDialog } from './CreateDialog'
import { Details } from './Details'
import { folderTree, isInside } from './folders'
import { rate, t, type Key } from './i18n'
import { copy, Dialog, Icon, LabelInput } from './parts'
import { mainFile, Player } from './Player'
import { Rss } from './Rss'
import { SettingsDialog } from './SettingsDialog'
import { inShell, installUpdate, onOpen, reveal, shellInfo } from './shell'
import { connect, useLive } from './store'
import { sortTorrents, TorrentTable, type Sort } from './TorrentTable'

const filters: { key: Key; test: (x: Torrent) => boolean }[] = [
  { key: 'all', test: () => true },
  { key: 'downloading', test: x => ['downloading', 'metadata', 'checking'].includes(x.state) },
  { key: 'completed', test: x => x.progress >= 1 && x.has_metadata },
  { key: 'active', test: x => x.download_rate > 0 || x.upload_rate > 0 },
  { key: 'queued', test: x => x.state === 'queued' },
  { key: 'paused', test: x => x.state === 'paused' },
  { key: 'error', test: x => x.state === 'error' },
]

const magnetOf = (x: Torrent) => 'magnet:?' + [
  x.info_hash_v1 && `xt=urn:btih:${x.info_hash_v1}`, x.info_hash_v2 && `xt=urn:btmh:1220${x.info_hash_v2}`, `dn=${encodeURIComponent(x.name)}`,
].filter(Boolean).join('&')

/** At most `limit` requests at a time; the first error is thrown after all are done. */
async function forEach(ids: number[], action: (id: number) => Promise<unknown>, limit = 8) {
  let error: unknown, next = 0
  await Promise.all(Array.from({ length: limit }, async () => {
    while (next < ids.length) { try { await action(ids[next++]!) } catch (e) { error ??= e } }
  }))
  if (error) throw error
}

export function App() {
  const live = useLive()
  if (live.connection === 'unauthorized') return <TokenGate />
  if (!live.status) return <main className="center faint">{t('connecting')}</main>
  return <Main />
}

function TokenGate() {
  const [value, setValue] = useState('')
  const [tried, setTried] = useState(false)
  return (
    <main className="center">
      <form className="gate" onSubmit={e => { e.preventDefault(); setToken(value.trim()); setTried(true); connect() }}>
        <h1>{t('tokenTitle')}</h1>
        <p>{t('tokenText')}</p>
        <label>{t('token')}<input type="password" value={value} autoFocus onChange={e => setValue(e.target.value)} /></label>
        {tried && <p className="bad" role="alert">{t('tokenWrong')}</p>}
        <button className="primary" disabled={!value.trim()}>{t('connect')}</button>
      </form>
    </main>
  )
}

/** A note in the status bar when a signed update is waiting; a click installs it. */
function UpdateButton() {
  const [version, setVersion] = useState(shellInfo?.update ?? null)
  const [progress, setProgress] = useState<number | null>(null)
  useEffect(() => {
    const info = () => setVersion(shellInfo?.update ?? null)
    const step = (e: Event) => { const { done, total } = (e as CustomEvent).detail; setProgress(done < 0 ? null : total ? done / total : 0) }
    window.addEventListener('shellinfo', info)
    window.addEventListener('updating', step)
    return () => { window.removeEventListener('shellinfo', info); window.removeEventListener('updating', step) }
  }, [])
  if (!version) return null
  return (
    <button className="update" disabled={progress !== null} onClick={() => { setProgress(0); installUpdate() }}>
      {progress === null ? t('updateReady', { version }) : t('updateProgress', { n: Math.round(progress * 100) })}
    </button>
  )
}

/** Shows the speed mode with its limits; a click switches the alternative limits on or off. */
function ModeButton({ mode, act }: { mode: 'normal' | 'limited' | 'stopped'; act: (action: () => Promise<unknown>) => Promise<boolean> }) {
  const [limits, setLimits] = useState<{ down: number; up: number; alt: boolean } | null>(null)
  const busy = useRef(false) // a double click would switch it off and on again
  const load = () => api.settings().then(s => {
    const alt = mode === 'limited'
    setLimits({ down: Number(s[alt ? 'alt_download_rate_limit' : 'download_rate_limit']), up: Number(s[alt ? 'alt_upload_rate_limit' : 'upload_rate_limit']), alt: Boolean(s.alt_speed) })
  }).catch(() => {})
  useEffect(() => { void load() }, [mode])
  const amount = (v: number) => (v > 0 ? rate(v) : '∞')
  const text = mode === 'stopped' ? t('mode_stopped')
    : limits && (mode === 'limited' || limits.down > 0 || limits.up > 0) ? t(`mode_${mode}_with`, { down: amount(limits.down), up: amount(limits.up) }) : t(`mode_${mode}`)
  return (
    <button className={`mode is-${mode}`} title={t(limits?.alt ? 'modeOff' : 'modeOn')}
      onClick={e => {
        if (e.detail > 1 || busy.current) return
        busy.current = true
        void act(async () => { await api.patchSettings({ alt_speed: !(await api.settings()).alt_speed }); await load() })
          .finally(() => setTimeout(() => { busy.current = false }, 500))
      }}>
      {text}
    </button>
  )
}

function Main() {
  const { torrents, status, connection } = useLive()
  const [filter, setFilter] = useState<Key>('all')
  const [label, setLabel] = useState<string | null>(null) // instead of the filter
  const [folder, setFolder] = useState<string | null>(null) // key of a folder, instead of the filter
  const [closedFolders, setClosedFolders] = useState<ReadonlySet<string>>(new Set())
  const [rss, setRss] = useState(false) // the feeds instead of the list
  const [creating, setCreating] = useState(false)
  const [labelling, setLabelling] = useState(false)
  const [search, setSearch] = useState('')
  const [sort, setSort] = useState<Sort>({ key: 'added', descending: true })
  const [selected, setSelected] = useState<ReadonlySet<number>>(new Set())
  const [adding, setAdding] = useState<Source[] | null>(null)
  const [removing, setRemoving] = useState(false)
  const [settings, setSettings] = useState(false)
  const [playing, setPlaying] = useState<{ id: number; file: TorrentFile; files: TorrentFile[] } | null>(null)
  const [menu, setMenu] = useState<{ x: number; y: number } | null>(null)
  const [toast, setToast] = useState<{ text: string; bad: boolean } | null>(null)
  const [dragging, setDragging] = useState(false)

  const query = useDeferredValue(search.trim().toLowerCase())
  const all = useMemo(() => [...torrents.values()], [torrents])
  const counts = useMemo(() => Object.fromEntries(filters.map(f => [f.key, all.filter(f.test).length])), [all])
  const labels = useMemo(() => {
    const n = new Map<string, number>()
    for (const x of all) if (x.label) n.set(x.label, (n.get(x.label) ?? 0) + 1)
    return [...n].sort(([a], [b]) => a.localeCompare(b))
  }, [all])
  // Rates change every second, places do not.
  const places = all.map(x => x.save_path).sort().join('\n')
  const folders = useMemo(() => folderTree(all, closedFolders), [places, closedFolders])
  const show = (next: { filter?: Key; label?: string; folder?: string }) => {
    setRss(false); setFilter(next.filter ?? 'all'); setLabel(next.label ?? null); setFolder(next.folder ?? null); setSelected(new Set())
  }
  const list = useMemo(() => {
    const test = folder !== null ? (x: Torrent) => isInside(x.save_path, folder) : label !== null ? (x: Torrent) => x.label === label : filters.find(f => f.key === filter)!.test
    return sortTorrents(all.filter(x => test(x) && (!query || x.name.toLowerCase().includes(query))), sort)
  }, [all, filter, label, folder, query, sort])
  const selection = useMemo(() => new Set([...selected].filter(id => torrents.has(id))), [selected, torrents])
  const chosen = useMemo(() => [...selection].map(id => torrents.get(id)!), [selection, torrents])
  const first = chosen.length === 1 ? chosen[0]! : null

  useEffect(() => {
    if (!toast) return
    const timer = setTimeout(() => setToast(null), toast.bad ? 8000 : 2500)
    return () => clearTimeout(timer)
  }, [toast])

  const act = useCallback(async (action: () => Promise<unknown>) => {
    try { await action(); return true } catch (e) { setToast({ text: (e as Error).message, bad: true }); return false }
  }, [])
  const each = (action: (id: number) => Promise<unknown>) => act(() => forEach([...selection], action))
  const pause = (paused: boolean) => each(id => api.patch(id, { paused }))
  const canResume = chosen.some(x => x.state === 'paused' || x.state === 'error')
  const canPause = chosen.some(x => x.state !== 'paused')

  // Sources arrive from the shell, by drag and drop, and by pasting a magnet link anywhere.
  const open = useCallback((sources: Source[]) => { if (sources.length) setAdding(now => [...(now ?? []), ...sources]) }, [])
  useEffect(() => onOpen(open), [open])
  useEffect(() => {
    const paste = (e: ClipboardEvent) => {
      if ((e.target as Element).closest?.('input, textarea, dialog')) return
      open(linksIn(e.clipboardData?.getData('text') ?? '').filter(s => 'magnet' in s && s.magnet.startsWith('magnet:')))
    }
    document.addEventListener('paste', paste)
    return () => document.removeEventListener('paste', paste)
  }, [open])
  const depth = useRef(0)
  const drop = {
    onDragEnter: (e: React.DragEvent) => { e.preventDefault(); if (++depth.current === 1) setDragging(true) },
    onDragOver: (e: React.DragEvent) => e.preventDefault(),
    onDragLeave: () => { if (--depth.current === 0) setDragging(false) },
    onDrop: async (e: React.DragEvent) => {
      e.preventDefault()
      depth.current = 0
      setDragging(false)
      const text = e.dataTransfer.getData('text')
      if (text.startsWith('magnet:')) return open([{ magnet: text }])
      await act(async () => open(await droppedTorrents(e.dataTransfer)))
    },
  }

  const play = (id: number) => void act(async () => {
    const files = await api.files(id), file = mainFile(files)
    if (!file) throw new Error(t('nothingToPlay'))
    setPlaying({ id, file, files })
  })
  const menuItems: ([string, () => void] | null)[] = [
    first?.has_metadata ? [t('play'), () => play(first.id)] : null,
    canResume ? [t('resume'), () => void pause(false)] : null,
    canPause ? [t('pause'), () => void pause(true)] : null,
    inShell && first ? [t('openFolder'), () => reveal(`${first.save_path}/${first.has_metadata ? first.name : ''}`)] : null,
    first ? [t('copyMagnet'), () => void copy(magnetOf(first)).then(() => setToast({ text: t('copied'), bad: false }))] : null,
    [t('setLabel'), () => setLabelling(true)],
    [t('queueTop'), () => void each(id => api.patch(id, { queue: 'top' }))],
    [t('queueBottom'), () => void each(id => api.patch(id, { queue: 'bottom' }))],
    [t('reannounce'), () => void each(api.reannounce)],
    [t('recheck'), () => void each(api.recheck)],
    [t('remove'), () => setRemoving(true)],
  ]

  return (
    <div className="app" {...drop}>
      <header className="toolbar">
        <button className="primary" onClick={() => setAdding([])}><Icon name="add" />{t('add')}</button>
        <button disabled={!canResume} onClick={() => void pause(false)}><Icon name="resume" />{t('resume')}</button>
        <button disabled={!canPause} onClick={() => void pause(true)}><Icon name="pause" />{t('pause')}</button>
        <button disabled={!selection.size} onClick={() => setRemoving(true)}><Icon name="remove" />{t('remove')}</button>
        <button onClick={() => setCreating(true)}><Icon name="create" />{t('create')}</button>
        <label className="search"><Icon name="search" />
          <input type="search" value={search} placeholder={t('search')} aria-label={t('search')} onChange={e => setSearch(e.target.value)} />
        </label>
        <button className="quiet" onClick={() => setSettings(true)} aria-label={t('settings')} title={t('settings')}><Icon name="settings" /></button>
      </header>

      <nav aria-label={t('status')}>
        {filters.map(f => (
          <button key={f.key} aria-current={!rss && label === null && folder === null && filter === f.key} onClick={() => show({ filter: f.key })}>
            <span>{t(f.key)}</span><span className="count">{counts[f.key] || ''}</span>
          </button>
        ))}
        {labels.length > 0 && <h2>{t('labels')}</h2>}
        {labels.map(([name, n]) => (
          <button key={name} aria-current={!rss && label === name} onClick={() => show({ label: name })}>
            <span className="nav-label"><Icon name="tag" />{name}</span><span className="count">{n}</span>
          </button>
        ))}
        {folders.length > 0 && <h2>{t('folders')}</h2>}
        {folders.map(f => (
          <div key={f.key} className="nav-folder" style={{ paddingLeft: Math.min(f.depth, 5) * 12 }}>
            <button className="toggle" disabled={!f.hasChildren} aria-expanded={f.hasChildren ? !closedFolders.has(f.key) : undefined} aria-label={f.name}
              onClick={() => setClosedFolders(s => { const next = new Set(s); if (!next.delete(f.key)) next.add(f.key); return next })}>
              {f.hasChildren && <Icon name="chevron" />}
            </button>
            <button title={f.path} aria-current={!rss && folder === f.key} onClick={() => show({ folder: f.key })}>
              <span className="nav-label"><Icon name="folder" />{f.name}</span><span className="count">{f.count}</span>
            </button>
          </div>
        ))}
        <button className="nav-rss" aria-current={rss} onClick={() => { setRss(true); setSelected(new Set()) }}>
          <span className="nav-label"><Icon name="rss" />RSS</span>
        </button>
      </nav>

      <main>
        {rss ? <Rss act={act} onAdd={open} /> : list.length > 0
          ? <TorrentTable list={list} selection={selection} onSelect={setSelected} sort={sort} onSort={setSort}
              onMenu={(x, y) => setMenu({ x, y })} onRemove={() => setRemoving(true)} onToggle={() => void pause(!canResume)} />
          : <div className="center empty">{all.length
              ? <p className="faint">{t('noMatch')}</p>
              : <><h1>{t('emptyTitle')}</h1><p className="faint">{t('emptyText')}</p></>}
            </div>}
        {!rss && first && <Details torrent={first} act={act} onPlay={(id, file, files) => setPlaying({ id, file, files })} />}
      </main>

      <footer className="statusbar">
        {connection === 'open'
          ? <>
              <span className="rate"><Icon name="down" />{rate(status!.download_rate) || '0 B/s'}</span>
              <span className="rate"><Icon name="up" />{rate(status!.upload_rate) || '0 B/s'}</span>
              {selection.size > 1 && <span>{t('torrentsSelected', { n: selection.size })}</span>}
              <ModeButton mode={status!.mode} act={act} />
              <span className="spacer" />
              <UpdateButton />
              <span className="faint">{t('dhtNodes', { n: status!.dht_nodes })}</span>
              <span className={status!.listen_port ? 'faint' : 'bad'}>{status!.offline ? t('offline') : status!.listen_port ? t('port', { n: status!.listen_port }) : t('portClosed')}</span>
            </>
          : <span className="bad" role="status">{t('connecting')}</span>}
      </footer>

      {menu && <>
        <div className="menu-back" onMouseDown={() => setMenu(null)} onContextMenu={e => { e.preventDefault(); setMenu(null) }} />
        <Menu at={menu} items={menuItems.filter(i => i !== null)} onClose={() => setMenu(null)} />
      </>}
      {dragging && <div className="drop-target">{t('emptyText')}</div>}
      {toast && <div className={`toast ${toast.bad ? 'bad' : ''}`} role="status">{toast.text}</div>}
      {adding && <AddDialog key={adding.length} initial={adding} onClose={() => setAdding(null)} />}
      {creating && <CreateDialog onClose={() => setCreating(false)} />}
      {labelling && selection.size > 0 && <LabelDialog initial={chosen[0]!.label} onClose={() => setLabelling(false)}
        onSave={text => { setLabelling(false); void each(id => api.patch(id, { label: text })) }} />}
      {playing && <Player {...playing} onClose={() => setPlaying(null)} onError={text => setToast({ text, bad: true })} />}
      {settings && <SettingsDialog onClose={() => setSettings(false)} />}
      {removing && selection.size > 0 && (
        <RemoveDialog torrents={chosen} onClose={() => setRemoving(false)}
          onRemove={files => { setRemoving(false); void each(id => api.remove(id, files)) }} />
      )}
    </div>
  )
}

function Menu({ at, items, onClose }: { at: { x: number; y: number }; items: [string, () => void][]; onClose: () => void }) {
  const ref = useRef<HTMLDivElement>(null)
  const [place, setPlace] = useState(at)
  useEffect(() => {
    const r = ref.current!.getBoundingClientRect()
    setPlace({ x: Math.min(at.x, innerWidth - r.width - 8), y: Math.min(at.y, innerHeight - r.height - 8) })
    ref.current!.querySelector('button')?.focus()
  }, [at])
  return (
    <div ref={ref} className="menu" role="menu" style={{ left: place.x, top: place.y }}
      onKeyDown={e => {
        if (e.key === 'Escape') return onClose()
        const step = e.key === 'ArrowDown' ? 1 : e.key === 'ArrowUp' ? -1 : 0
        if (!step) return
        e.preventDefault()
        const all = [...ref.current!.querySelectorAll('button')], now = all.indexOf(document.activeElement as HTMLButtonElement)
        all[(now + step + all.length) % all.length]!.focus()
      }}>
      {items.map(([text, action]) => <button key={text} role="menuitem" onClick={() => { onClose(); action() }}>{text}</button>)}
    </div>
  )
}

function LabelDialog({ initial, onClose, onSave }: { initial: string; onClose: () => void; onSave: (label: string) => void }) {
  const [value, setValue] = useState(initial)
  return (
    <Dialog title={t('setLabel')} onClose={onClose}>
      <form onSubmit={e => { e.preventDefault(); onSave(value.trim()) }}>
        <div className="dialog-body"><label>{t('label')}<LabelInput value={value} onChange={setValue} autoFocus /></label><p className="faint">{t('labelHelp')}</p></div>
        <footer><button type="button" onClick={onClose}>{t('cancel')}</button><button className="primary">{t('save')}</button></footer>
      </form>
    </Dialog>
  )
}

function RemoveDialog({ torrents, onClose, onRemove }: { torrents: Torrent[]; onClose: () => void; onRemove: (files: boolean) => void }) {
  const [files, setFiles] = useState(false)
  return (
    <Dialog title={t('removeTitle', { n: torrents.length })} onClose={onClose}>
      <form onSubmit={e => { e.preventDefault(); onRemove(files) }}>
        <div className="dialog-body">
          <ul className="sources">{torrents.slice(0, 5).map(x => <li key={x.id}><span className="path">{x.name}</span></li>)}{torrents.length > 5 && <li>…</li>}</ul>
          <label className="check"><input type="checkbox" checked={files} onChange={e => setFiles(e.target.checked)} />{t('removeFiles')}</label>
          <p className={files ? 'bad' : 'faint'}>{t(files ? 'removeWarning' : 'keepFiles')}</p>
        </div>
        <footer>
          <button type="button" data-autofocus onClick={onClose}>{t('cancel')}</button>
          <button className="danger">{t('remove')}</button>
        </footer>
      </form>
    </Dialog>
  )
}
