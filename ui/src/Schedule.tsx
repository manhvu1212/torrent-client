import { useRef, useState, type KeyboardEvent } from 'react'
import { language, t } from './i18n'

const modes = ['normal', 'limited', 'stopped'] as const
// 2026-12-14 is a Monday.
const days = Array.from({ length: 7 }, (_, d) => new Intl.DateTimeFormat(language, { weekday: 'short', timeZone: 'UTC' }).format(Date.UTC(2026, 11, 14 + d)))

/** One cell per hour of the week: choose a mode, then drag over the hours. The value is the setting `schedule`. */
export function Schedule({ value, onChange }: { value: string; onChange: (value: string) => void }) {
  const [brush, setBrush] = useState<0 | 1 | 2>(1)
  const [cursor, setCursor] = useState(0)
  const start = useRef<number | null>(null)
  const grid = useRef<HTMLDivElement>(null)

  // Paints the rectangle between two cells.
  const paint = (a: number, b: number) => {
    const [d1, d2] = [Math.floor(a / 24), Math.floor(b / 24)].sort((x, y) => x - y) as [number, number]
    const [h1, h2] = [a % 24, b % 24].sort((x, y) => x - y) as [number, number]
    const next = [...value]
    for (let d = d1; d <= d2; ++d) for (let h = h1; h <= h2; ++h) next[d * 24 + h] = String(brush)
    onChange(next.join(''))
  }
  const cellAt = (e: React.PointerEvent) => {
    const cell = (document.elementFromPoint(e.clientX, e.clientY) as HTMLElement | null)?.dataset.hour
    return cell === undefined ? null : Number(cell)
  }
  const key = (e: KeyboardEvent) => {
    const step: Record<string, number> = { ArrowLeft: -1, ArrowRight: 1, ArrowUp: -24, ArrowDown: 24 }
    if (e.key === ' ' || e.key === 'Enter') paint(cursor, cursor)
    else if (e.key in step) {
      const next = cursor + step[e.key]!
      if (next < 0 || next > 167) return
      setCursor(next)
      grid.current!.querySelector<HTMLElement>(`[data-hour="${next}"]`)!.focus()
    } else return
    e.preventDefault()
  }

  return (
    <div className="schedule">
      <div className="brushes" role="radiogroup" aria-label={t('schedule')}>
        {modes.map((m, i) => (
          <button key={m} type="button" role="radio" aria-checked={brush === i} onClick={() => setBrush(i as 0 | 1 | 2)}>
            <i className={`mode-${i}`} />{t(`mode_${m}`)}
          </button>
        ))}
      </div>
      <div ref={grid} className="hours" onKeyDown={key}
        onPointerDown={e => { const c = cellAt(e); if (c !== null) { start.current = c; setCursor(c); e.currentTarget.setPointerCapture(e.pointerId); paint(c, c) } }}
        onPointerMove={e => { const c = cellAt(e); if (start.current !== null && c !== null) paint(start.current, c) }}
        onPointerUp={() => { start.current = null }}>
        <span />{Array.from({ length: 24 }, (_, h) => <span key={h} className="faint">{h % 3 ? '' : h}</span>)}
        {days.map((day, d) => [
          <span key={day} className="faint">{day}</span>,
          ...Array.from({ length: 24 }, (_, h) => {
            const i = d * 24 + h
            return <button key={i} type="button" data-hour={i} tabIndex={i === cursor ? 0 : -1} className={`mode-${value[i]}`}
              aria-label={`${day} ${h}:00, ${t(`mode_${modes[Number(value[i])]!}`)}`} />
          }),
        ])}
      </div>
    </div>
  )
}
