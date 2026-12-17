import { memo, useEffect, useLayoutEffect, useRef, useState, type KeyboardEvent, type MouseEvent } from 'react'
import type { Torrent } from './api'
import { bytes, date, duration, rate, t, type Key } from './i18n'
import { Progress } from './parts'

const ROW = 34
const HEAD = 30 // the column titles stay at the top of the scrolled area

export type SortKey = 'name' | 'status' | 'size' | 'down' | 'up' | 'eta' | 'peers' | 'added'
export interface Sort { key: SortKey; descending: boolean }

const columns: { key: SortKey; label: Key; number?: boolean }[] = [
  { key: 'name', label: 'name' }, { key: 'status', label: 'status' }, { key: 'size', label: 'size', number: true },
  { key: 'down', label: 'down', number: true }, { key: 'up', label: 'up', number: true }, { key: 'eta', label: 'eta', number: true },
  { key: 'peers', label: 'peers', number: true }, { key: 'added', label: 'added', number: true },
]

const stateOrder = ['error', 'downloading', 'metadata', 'checking', 'queued', 'paused', 'finished', 'seeding']
const values: Record<SortKey, (x: Torrent) => number | string> = {
  name: x => x.name.toLowerCase(), status: x => stateOrder.indexOf(x.state) * 10 + x.progress, size: x => x.size, down: x => x.download_rate,
  up: x => x.upload_rate, eta: x => x.eta ?? Infinity, peers: x => x.peers, added: x => x.added_at,
}

export function sortTorrents(list: Torrent[], sort: Sort): Torrent[] {
  const value = values[sort.key], sign = sort.descending ? -1 : 1
  return list.map(x => [value(x), x] as const)
    .sort(([a, x], [b, y]) => (a < b ? -sign : a > b ? sign : x.id - y.id))
    .map(([, x]) => x)
}

const Row = memo(function Row({ torrent: x, index, selected }: { torrent: Torrent; index: number; selected: boolean }) {
  return (
    <div className="row" role="row" id={`row-${x.id}`} data-index={index} aria-rowindex={index + 2} aria-selected={selected}
      style={{ transform: `translateY(${index * ROW}px)` }}>
      <span role="gridcell" className="name" title={x.name}>{x.name}</span>
      <span role="gridcell"><Progress torrent={x} /></span>
      <span role="gridcell" className="number">{x.has_metadata ? bytes(x.size) : ''}</span>
      <span role="gridcell" className="number down">{rate(x.download_rate)}</span>
      <span role="gridcell" className="number up">{rate(x.upload_rate)}</span>
      <span role="gridcell" className="number">{duration(x.eta)}</span>
      <span role="gridcell" className="number">{x.peers || ''}</span>
      <span role="gridcell" className="number faint">{date(x.added_at)}</span>
    </div>
  )
})

interface Props {
  list: Torrent[]
  selection: ReadonlySet<number>
  onSelect: (selection: Set<number>) => void
  sort: Sort
  onSort: (sort: Sort) => void
  onMenu: (x: number, y: number) => void
  onRemove: () => void
  onToggle: () => void
}

export function TorrentTable({ list, selection, onSelect, sort, onSort, onMenu, onRemove, onToggle }: Props) {
  const view = useRef<HTMLDivElement>(null)
  const [range, setRange] = useState({ first: 0, count: 40 })
  const [cursor, setCursor] = useState<number | null>(null) // id of the row the keyboard is on
  const anchor = useRef<number | null>(null)

  const measure = () => {
    const v = view.current!
    const first = Math.max(0, Math.floor((v.scrollTop - HEAD) / ROW) - 4), count = Math.ceil(v.clientHeight / ROW) + 9
    setRange(r => (r.first === first && r.count === count ? r : { first, count }))
  }
  useLayoutEffect(measure, [list.length])
  useEffect(() => {
    const observer = new ResizeObserver(measure)
    observer.observe(view.current!)
    return () => observer.disconnect()
  }, [])

  const indexOf = (id: number | null) => (id === null ? -1 : list.findIndex(x => x.id === id))
  const span = (a: number, b: number) => new Set(list.slice(Math.min(a, b), Math.max(a, b) + 1).map(x => x.id))

  function choose(index: number, extend: boolean, toggle: boolean) {
    const id = list[index]?.id
    if (id === undefined) return
    const from = indexOf(anchor.current)
    if (extend && from >= 0) onSelect(span(from, index))
    else {
      if (toggle) {
        const next = new Set(selection)
        if (!next.delete(id)) next.add(id)
        onSelect(next)
      } else onSelect(new Set([id]))
      anchor.current = id
    }
    setCursor(id)
  }

  const rowOf = (e: MouseEvent) => {
    const row = (e.target as Element).closest<HTMLElement>('[data-index]')
    return row ? Number(row.dataset.index) : -1
  }

  function key(e: KeyboardEvent) {
    const v = view.current!, page = Math.max(1, Math.floor(v.clientHeight / ROW) - 2), now = indexOf(cursor)
    const step: Record<string, number> = { ArrowDown: now + 1, ArrowUp: now - 1, PageDown: now + page, PageUp: now - page, Home: 0, End: list.length - 1 }
    if (e.key in step) {
      const next = Math.min(Math.max(step[e.key]!, 0), list.length - 1)
      choose(next, e.shiftKey, false)
      if (next * ROW < v.scrollTop) v.scrollTop = next * ROW
      else if ((next + 1) * ROW + HEAD > v.scrollTop + v.clientHeight) v.scrollTop = (next + 1) * ROW + HEAD - v.clientHeight
    } else if (e.key === 'a' && (e.ctrlKey || e.metaKey)) onSelect(new Set(list.map(x => x.id)))
    else if (e.key === 'Delete' && selection.size) onRemove()
    else if (e.key === ' ' && selection.size) onToggle()
    else if (e.key === 'Escape') onSelect(new Set())
    else return
    e.preventDefault()
  }

  return (
    <div className="table">
      <div ref={view} className="rows" role="grid" aria-rowcount={list.length + 1} aria-multiselectable="true" tabIndex={0}
        aria-label={t('all')} aria-activedescendant={cursor !== null ? `row-${cursor}` : undefined}
        onScroll={measure} onKeyDown={key}
        onMouseDown={e => { if (e.button === 0 && !(e.target as Element).closest('.head')) { const i = rowOf(e); if (i >= 0) choose(i, e.shiftKey, e.ctrlKey || e.metaKey); else onSelect(new Set()) } }}
        onContextMenu={e => {
          e.preventDefault()
          const i = rowOf(e), x = list[i]
          if (!x) return
          if (!selection.has(x.id)) choose(i, false, false)
          onMenu(e.clientX, e.clientY)
        }}>
        <div className="row head" role="row">
          {columns.map(c => (
            <button key={c.key} role="columnheader" className={c.number ? 'number' : ''}
              aria-sort={sort.key === c.key ? (sort.descending ? 'descending' : 'ascending') : 'none'}
              onClick={() => onSort({ key: c.key, descending: sort.key === c.key ? !sort.descending : !!c.number })}>
              {t(c.label)}
            </button>
          ))}
        </div>
        <div className="rows-body" style={{ height: list.length * ROW }}>
          {list.slice(range.first, range.first + range.count).map((x, i) => (
            <Row key={x.id} torrent={x} index={range.first + i} selected={selection.has(x.id)} />
          ))}
        </div>
      </div>
    </div>
  )
}
