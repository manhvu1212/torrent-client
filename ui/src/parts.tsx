import { Component, useEffect, useRef, useState, type ReactNode } from 'react'
import type { State, Torrent } from './api'
import { percent, t } from './i18n'
import { inShell, pickFolder } from './shell'
import { useLive } from './store'

const paths = {
  add: 'M12 5v14M5 12h14', resume: 'M8 5.5v13l10.5-6.5z', pause: 'M8.5 5.5v13M15.5 5.5v13',
  remove: 'M5 7h14M10 4h4M7 7l1 13h8l1-13', search: 'M10.5 17a6.5 6.5 0 1 0 0-13 6.5 6.5 0 0 0 0 13zM15.5 15.5 20 20',
  settings: 'M4 7h9M19 7h1M4 17h1M11 17h9M16 9.5a2.5 2.5 0 1 0 0-5 2.5 2.5 0 0 0 0 5zM8 19.5a2.5 2.5 0 1 0 0-5 2.5 2.5 0 0 0 0 5z',
  create: 'M6 3h8l4 4v14H6zM12 10v7M8.5 13.5h7', rss: 'M5 5a14 14 0 0 1 14 14M5 11a8 8 0 0 1 8 8M6 18h.01', tag: 'M4 4h8l8 8-8 8-8-8zM8 8h.01',
  close: 'M6 6l12 12M18 6 6 18', folder: 'M3 6h6l2 2h10v11H3z', chevron: 'M9 6l6 6-6 6', play: 'M8 5.5v13l10.5-6.5z', down: 'M12 5v13M6.5 12.5 12 18l5.5-5.5', up: 'M12 19V6M6.5 11.5 12 6l5.5 5.5',
}
export const Icon = ({ name }: { name: keyof typeof paths }) => (
  <svg className={`icon icon-${name}`} viewBox="0 0 24 24" aria-hidden="true"><path d={paths[name]} /></svg>
)

export const stateText = (s: State) => t(s)

export const Progress = ({ torrent }: { torrent: Torrent }) => (
  <span className={`progress is-${torrent.state}`}>
    <span className="progress-track"><span style={{ width: `${torrent.progress * 100}%` }} /></span>
    <span className="progress-text">
      {torrent.progress < 1 && torrent.has_metadata ? `${percent(torrent.progress)} · ` : ''}{torrent.error ?? stateText(torrent.state)}
    </span>
  </span>
)

export function Dialog({ title, onClose, children, wide, className = '' }: { title: string; onClose: () => void; children: ReactNode; wide?: boolean; className?: string }) {
  const ref = useRef<HTMLDialogElement>(null)
  useEffect(() => {
    const d = ref.current!
    d.showModal()
    // The browser would pick the close button, and React's autoFocus runs before the dialog is open.
    d.querySelector<HTMLElement>('[data-autofocus]')?.focus()
    return () => d.close()
  }, [])
  return (
    <dialog ref={ref} className={wide ? 'wide' : className} aria-labelledby="dialog-title" onCancel={e => { e.preventDefault(); onClose() }}>
      <header>
        <h2 id="dialog-title">{title}</h2>
        <button type="button" className="quiet" onClick={onClose} aria-label={t('close')}><Icon name="close" /></button>
      </header>
      {children}
    </dialog>
  )
}

/** Shows a message instead of an empty window when the page itself has an error. */
export class ErrorBoundary extends Component<{ children: ReactNode }, { error: Error | null }> {
  state = { error: null as Error | null }
  static getDerivedStateFromError(error: Error) { return { error } }
  render() {
    if (!this.state.error) return this.props.children
    return (
      <main className="center">
        <h1>{t('crashTitle')}</h1>
        <p className="faint">{t('crashText')}</p>
        <p className="faint hash">{String(this.state.error)}</p>
        <button className="primary" onClick={() => location.reload()}>{t('reload')}</button>
      </main>
    )
  }
}

/** Works on plain http too, where browsers offer no navigator.clipboard. */
export async function copy(text: string) {
  if (navigator.clipboard) return navigator.clipboard.writeText(text)
  const area = document.createElement('textarea')
  area.value = text
  ;(document.querySelector('dialog[open]') ?? document.body).append(area)
  area.select()
  document.execCommand('copy')
  area.remove()
}

/** A text field with the labels that are in use as suggestions. */
export function LabelInput({ value, onChange, autoFocus }: { value: string; onChange: (value: string) => void; autoFocus?: boolean }) {
  const { torrents } = useLive()
  const labels = [...new Set([...torrents.values()].map(x => x.label).filter(Boolean))].sort()
  return <>
    <input value={value} list="labels" data-autofocus={autoFocus || undefined} onChange={e => onChange(e.target.value)} />
    <datalist id="labels">{labels.map(l => <option key={l} value={l} />)}</datalist>
  </>
}

export function FolderInput({ value, onChange, autoFocus, children }: { value: string; onChange: (value: string) => void; autoFocus?: boolean; children?: ReactNode }) {
  return (
    <span className="with-button">
      <input value={value} spellCheck={false} data-autofocus={autoFocus || undefined} onChange={e => onChange(e.target.value)} />
      {children}
      {inShell && <button type="button" onClick={() => void pickFolder(value).then(p => { if (p) onChange(p) })}>{t('browse')}</button>}
    </span>
  )
}

/** Calls `load` now and then every `interval` ms; the result is dropped when `key` changes. */
export function usePolling<T>(load: () => Promise<T>, key: string, interval = 1500) {
  const [result, setResult] = useState<{ key: string; value: T } | null>(null)
  const latest = useRef(load)
  latest.current = load
  const refresh = useRef<() => unknown>(() => {})
  useEffect(() => {
    let stopped = false, timer = 0
    const run = async () => {
      clearTimeout(timer)
      try {
        const value = await latest.current()
        if (!stopped) setResult({ key, value })
      } catch { /* shown by the connection state, or the torrent is gone */ }
      if (!stopped) timer = window.setTimeout(run, interval)
    }
    refresh.current = run
    void run()
    return () => { stopped = true; clearTimeout(timer) }
  }, [key, interval])
  return [result?.key === key ? result.value : null, () => { void refresh.current() }] as const
}
