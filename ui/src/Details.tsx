import { useEffect, useRef, useState } from 'react'
import { api, type Pieces, type Torrent, type TorrentFile } from './api'
import { bytes, date, decimal, percent, rate, t } from './i18n'
import { Icon, Progress, usePolling } from './parts'
import { isPlayable } from './Player'

type Tab = 'general' | 'files' | 'peers' | 'trackers'
type Act = (action: () => Promise<unknown>) => Promise<boolean>
export type Play = (id: number, file: TorrentFile, files: TorrentFile[]) => void

export function Details({ torrent, act, onPlay }: { torrent: Torrent; act: Act; onPlay: Play }) {
  const [tab, setTab] = useState<Tab>('general')
  return (
    <section className="details" aria-label={torrent.name}>
      <div role="tablist">
        {(['general', 'files', 'peers', 'trackers'] as const).map(x => (
          <button key={x} role="tab" aria-selected={tab === x} onClick={() => setTab(x)}>{t(x)}</button>
        ))}
        <span className="details-name" title={torrent.name}>{torrent.name}</span>
      </div>
      <div className="details-body" role="tabpanel">
        {tab === 'general' && <General key={torrent.id} torrent={torrent} act={act} />}
        {tab === 'files' && <Files torrent={torrent} act={act} onPlay={onPlay} />}
        {tab === 'peers' && <Peers id={torrent.id} />}
        {tab === 'trackers' && <Trackers id={torrent.id} />}
      </div>
    </section>
  )
}

function PieceMap({ pieces }: { pieces: Pieces }) {
  const canvas = useRef<HTMLCanvasElement>(null)
  useEffect(() => {
    const c = canvas.current!
    const draw = () => {
      const width = (c.width = Math.max(1, Math.round(c.clientWidth * devicePixelRatio)))
      c.height = 1
      const context = c.getContext('2d')!, style = getComputedStyle(c)
      context.fillStyle = style.getPropertyValue('--track')
      context.fillRect(0, 0, width, 1)
      context.fillStyle = style.getPropertyValue('--accent')
      const bits = atob(pieces.have), has = (i: number) => (bits.charCodeAt(i >> 3) >> (7 - (i & 7))) & 1
      if (!bits) return
      // One pixel can stand for many pieces: its strength is the share that is complete.
      for (let x = 0; x < width; ++x) {
        const from = Math.floor((x * pieces.count) / width), to = Math.max(from + 1, Math.floor(((x + 1) * pieces.count) / width))
        let n = 0
        for (let i = from; i < to; ++i) n += has(i)
        context.globalAlpha = n / (to - from)
        context.fillRect(x, 0, 1, 1)
      }
    }
    draw()
    const observer = new ResizeObserver(draw)
    observer.observe(c)
    return () => observer.disconnect()
  }, [pieces])
  return <canvas ref={canvas} className="pieces" />
}

/** A number field in KB/s that is saved with Enter or when it loses the focus. */
function Limit({ label, value, onSave }: { label: string; value: number; onSave: (bytesPerSecond: number) => void }) {
  const shown = value ? String(Math.round(value / 1024)) : ''
  const [text, setText] = useState(shown)
  useEffect(() => setText(shown), [shown])
  const save = () => {
    const n = Math.min(Math.max(0, Math.round(Number(text) || 0)), 2_000_000)
    if (n !== Math.round(value / 1024)) onSave(n * 1024)
    else setText(shown)
  }
  return (
    <label>{label}
      <span className="with-unit">
        <input inputMode="numeric" value={text} placeholder={t('unlimited')} onChange={e => setText(e.target.value)} onBlur={save}
          onKeyDown={e => { if (e.key === 'Enter') e.currentTarget.blur() }} /> KB/s
      </span>
    </label>
  )
}

/** When this torrent stops sharing. Empty = as in the settings, 0 = never. */
function SeedLimit({ label, value, unit, onSave }: { label: string; value: number; unit: string; onSave: (value: number) => void }) {
  const shown = value === -2 ? '' : String(Math.max(value, 0))
  const [text, setText] = useState(shown)
  useEffect(() => setText(shown), [shown])
  const save = () => {
    const n = text.trim() ? Math.min(Math.max(0, Math.round(Number(text) || 0)), 1_000_000) : -2
    if (n !== (value === -1 ? 0 : value)) onSave(n)
    else setText(shown)
  }
  return (
    <label title={t('seedLimitHelp')}>{label}
      <span className="with-unit">
        <input inputMode="numeric" value={text} placeholder={t('asInSettings')} onChange={e => setText(e.target.value)} onBlur={save}
          onKeyDown={e => { if (e.key === 'Enter') e.currentTarget.blur() }} /> {unit}
      </span>
    </label>
  )
}

function General({ torrent: x, act }: { torrent: Torrent; act: Act }) {
  const [pieces] = usePolling(() => api.pieces(x.id), `pieces-${x.id}-${x.has_metadata}`, x.progress < 1 ? 1500 : 30000)
  const [full, refresh] = usePolling(() => api.get(x.id), `get-${x.id}`, 5000)
  const [path, setPath] = useState(x.save_path)
  useEffect(() => setPath(x.save_path), [x.save_path])
  const change = (c: Record<string, unknown>) => void act(() => api.patch(x.id, c)).then(refresh)
  return (
    <div className="general">
      <Progress torrent={x} />
      {pieces && pieces.count > 0 && <>
        <PieceMap pieces={pieces} />
        <p className="faint">{decimal(pieces.count, 0)} × {bytes(pieces.piece_size)}</p>
      </>}
      <dl>
        <div><dt>{t('size')}</dt><dd>{x.has_metadata ? `${bytes(x.done)} / ${bytes(x.size)}` : ''}</dd></div>
        <div><dt>{t('downloaded')}</dt><dd>{bytes(x.downloaded)}</dd></div>
        <div><dt>{t('uploaded')}</dt><dd>{bytes(x.uploaded)}</dd></div>
        <div><dt>{t('ratio')}</dt><dd>{decimal(x.downloaded || x.size ? x.uploaded / (x.downloaded || x.size) : 0, 2)}</dd></div>
        {x.label && <div><dt>{t('label')}</dt><dd>{x.label}</dd></div>}
        <div><dt>{t('added')}</dt><dd>{date(x.added_at)}</dd></div>
        <div><dt>{t('completedAt')}</dt><dd>{date(x.completed_at) || '–'}</dd></div>
      </dl>
      <div className="fields">
        <label className="grow">{t('folder')}
          <input value={path} title={t('moveHint')} spellCheck={false} onChange={e => setPath(e.target.value)} onBlur={() => setPath(x.save_path)}
            onKeyDown={e => { if (e.key === 'Enter' && path !== x.save_path) change({ save_path: path }) }} />
        </label>
        <Limit label={t('downloadLimit')} value={full?.download_limit ?? 0} onSave={v => change({ download_limit: v })} />
        <Limit label={t('uploadLimit')} value={full?.upload_limit ?? 0} onSave={v => change({ upload_limit: v })} />
        <SeedLimit label={t('stopAtRatio')} unit="%" value={x.seed_ratio_limit} onSave={v => change({ seed_ratio_limit: v })} />
        <SeedLimit label={t('stopAfter')} unit={t('minutes')} value={x.seed_time_limit} onSave={v => change({ seed_time_limit: v })} />
        <label className="check"><input type="checkbox" checked={x.sequential} onChange={e => change({ sequential: e.target.checked })} />{t('sequential')}</label>
        {x.progress >= 1 && <label className="check" title={t('superSeedingHelp')}><input type="checkbox" checked={x.super_seeding} onChange={e => change({ super_seeding: e.target.checked })} />{t('superSeeding')}</label>}
      </div>
      <p className="faint hash">{t('infoHash')}: {[x.info_hash_v1, x.info_hash_v2].filter(Boolean).join('  ·  ')}</p>
    </div>
  )
}

const levels = [[0, 'skip'], [1, 'low'], [4, 'normal'], [7, 'high']] as const
const level = (p: number) => (p === 0 ? 0 : p < 4 ? 1 : p === 4 ? 4 : 7)

function Files({ torrent: x, act, onPlay }: { torrent: Torrent; act: Act; onPlay: Play }) {
  const [files, refresh] = usePolling(() => api.files(x.id), `files-${x.id}-${x.has_metadata}`)
  if (!files) return null
  if (!files.length) return <p className="faint">{t('noFiles')}</p>
  return (
    <table>
      <thead><tr><th>{t('name')}</th><th className="number">{t('size')}</th><th className="number">{t('progress')}</th><th>{t('priority')}</th></tr></thead>
      <tbody>
        {files.map(f => (
          <tr key={f.index} className={f.priority ? '' : 'faint'}>
            <td className="path">
              {isPlayable(f) && <button className="quiet play" aria-label={`${t('play')}: ${f.path}`} title={t('play')} onClick={() => onPlay(x.id, f, files)}><Icon name="play" /></button>}
              {f.path}
            </td>
            <td className="number">{bytes(f.size)}</td>
            <td className="number">{percent(f.size ? f.done / f.size : 1)}</td>
            <td>
              <select value={level(f.priority)} aria-label={`${t('priority')}: ${f.path}`}
                onChange={e => { const p = Number(e.target.value); void act(() => api.setPriorities(x.id, { [f.index]: p })).then(refresh) }}>
                {levels.map(([p, key]) => <option key={p} value={p}>{t(key)}</option>)}
              </select>
            </td>
          </tr>
        ))}
      </tbody>
    </table>
  )
}

function Peers({ id }: { id: number }) {
  const [peers] = usePolling(() => api.peers(id), `peers-${id}`)
  if (!peers) return null
  if (!peers.length) return <p className="faint">{t('noPeers')}</p>
  return (
    <table>
      <thead><tr><th>{t('address')}</th><th>{t('client')}</th><th>{t('connection')}</th><th className="number">{t('progress')}</th>
        <th className="number">{t('down')}</th><th className="number">{t('up')}</th></tr></thead>
      <tbody>
        {peers.map(p => (
          <tr key={p.address}>
            <td>{p.address}</td><td className="path">{p.client}</td>
            <td>{[p.transport === 'utp' ? 'µTP' : 'TCP', p.encrypted && t('encrypted'), p.incoming && t('incoming')].filter(Boolean).join(', ')}</td>
            <td className="number">{percent(p.progress)}</td><td className="number">{rate(p.download_rate)}</td><td className="number">{rate(p.upload_rate)}</td>
          </tr>
        ))}
      </tbody>
    </table>
  )
}

function Trackers({ id }: { id: number }) {
  const [trackers] = usePolling(() => api.trackers(id), `trackers-${id}`, 3000)
  if (!trackers) return null
  if (!trackers.length) return <p className="faint">{t('noTrackers')}</p>
  return (
    <table>
      <thead><tr><th>URL</th><th>{t('status')}</th><th>{t('message')}</th></tr></thead>
      <tbody>
        {trackers.map(x => (
          <tr key={x.url}><td className="path">{x.url}</td><td className={x.state === 'error' ? 'bad' : ''}>{t(x.state)}</td><td className="path">{x.message}</td></tr>
        ))}
      </tbody>
    </table>
  )
}
