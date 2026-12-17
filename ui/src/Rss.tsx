import { useEffect, useMemo, useState } from 'react'
import { api, type Feed, type Rule, type Source } from './api'
import { date, t } from './i18n'
import { Dialog, FolderInput, Icon, LabelInput, usePolling } from './parts'

type Act = (action: () => Promise<unknown>) => Promise<boolean>

export function Rss({ act, onAdd }: { act: Act; onAdd: (sources: Source[]) => void }) {
  const [feeds, refreshFeeds] = usePolling(api.feeds, 'feeds', 2000)
  const [chosen, setChosen] = useState<number | null>(null)
  const [url, setUrl] = useState('')
  const [search, setSearch] = useState('')
  const [rules, setRules] = useState(false)
  const feed = feeds?.find(f => f.id === chosen) ?? feeds?.[0] ?? null
  const [items, refreshItems] = usePolling(() => (feed ? api.feedItems(feed.id) : Promise.resolve([])), `items-${feed?.id}`, 5000)
  const checked = feed?.checked_at
  useEffect(() => { refreshItems() }, [checked]) // the feed has just been read
  const shown = useMemo(() => {
    const words = search.toLowerCase().split(/\s+/).filter(Boolean)
    return (items ?? []).filter(i => words.every(w => i.title.toLowerCase().includes(w))).slice(0, 300)
  }, [items, search])

  return (
    <div className="rss">
      <aside>
        <form onSubmit={e => {
          e.preventDefault()
          void act(async () => { const f = await api.addFeed(url.trim()); setUrl(''); setChosen(f.id) }).then(refreshFeeds)
        }}>
          <input type="url" required value={url} placeholder={t('feedUrl')} aria-label={t('feedUrl')} onChange={e => setUrl(e.target.value)} />
          <button aria-label={t('add')} title={t('add')}><Icon name="add" /></button>
        </form>
        {feeds?.map(f => (
          <button key={f.id} aria-current={f.id === feed?.id} onClick={() => setChosen(f.id)}>
            <span className={f.error ? 'bad' : ''}>{f.title}</span>{f.updating && <span className="faint">…</span>}
          </button>
        ))}
        <button className="rules-button" onClick={() => setRules(true)}>{t('rules')}</button>
      </aside>
      <section>
        {feed
          ? <>
              <header>
                <div className="grow">
                  <h2>{feed.title}</h2>
                  <p className="faint path">{feed.url}</p>
                  {feed.error ? <p className="bad">{feed.error}</p> : feed.checked_at > 0 && <p className="faint">{t('checkedAt', { when: date(feed.checked_at) })}</p>}
                </div>
                <button onClick={() => void act(() => api.refreshFeed(feed.id)).then(refreshFeeds)} disabled={feed.updating}>{t('refresh')}</button>
                <button onClick={() => void act(() => api.removeFeed(feed.id)).then(refreshFeeds)}>{t('remove')}</button>
              </header>
              <input type="search" value={search} placeholder={t('search')} aria-label={t('search')} onChange={e => setSearch(e.target.value)} />
              <div className="items">
                {shown.map(i => (
                  <div key={i.id}>
                    <span className="path">{i.title}{i.error && <em className="bad"> {i.error}</em>}</span>
                    <span className="faint number">{date(i.published)}</span>
                    {i.added ? <span className="faint">{t('itemAdded')}</span> : <button onClick={() => onAdd([{ url: i.url }])}>{t('add')}</button>}
                  </div>
                ))}
                {items && !shown.length && <p className="faint">{t('noItems')}</p>}
              </div>
            </>
          : feeds && <div className="center empty"><h1>{t('noFeeds')}</h1><p className="faint">{t('noFeedsText')}</p></div>}
      </section>
      {rules && feeds && <RulesDialog feeds={feeds} onClose={() => setRules(false)} />}
    </div>
  )
}

const blank = (name: string): Rule => ({ name, enabled: true, filter: '', feeds: [], label: '', save_path: '', paused: false, once_per_episode: false })

function RulesDialog({ feeds, onClose }: { feeds: Feed[]; onClose: () => void }) {
  const [rules, setRules] = useState<Rule[] | null>(null)
  const [index, setIndex] = useState(0)
  const [matches, setMatches] = useState<string[]>([])
  const [error, setError] = useState('')
  useEffect(() => { void api.rules().then(r => setRules(r.length ? r : [blank(`${t('rule')} 1`)])) }, [])
  const rule = rules?.[index]
  const filter = rule?.filter ?? ''
  useEffect(() => {
    let stale = false
    const timer = setTimeout(() => void api.testFilter(filter).then(m => { if (!stale) setMatches(m) }), 200)
    return () => { stale = true; clearTimeout(timer) }
  }, [filter])
  if (!rules) return null

  const change = (c: Partial<Rule>) => setRules(rules.map((r, i) => (i === index ? { ...r, ...c } : r)))
  const newName = () => { for (let n = rules.length + 1; ; ++n) if (!rules.some(r => r.name === `${t('rule')} ${n}`)) return `${t('rule')} ${n}` }

  return (
    <Dialog title={t('rules').replace('…', '')} onClose={onClose} wide>
      <form onSubmit={async e => {
        e.preventDefault()
        try { await api.setRules(rules); onClose() } catch (x) { setError((x as Error).message) }
      }}>
        <div className="dialog-body">
          <div className="rule-tabs">
            {rules.map((r, i) => <button key={i} type="button" aria-current={i === index} className={r.enabled ? '' : 'faint'} onClick={() => setIndex(i)}>{r.name || '–'}</button>)}
            <button type="button" aria-label={t('add')} title={t('add')} onClick={() => { setRules([...rules, blank(newName())]); setIndex(rules.length) }}><Icon name="add" /></button>
          </div>
          {rule && <>
            <label>{t('name')}<input required value={rule.name} onChange={e => change({ name: e.target.value })} /></label>
            <label>{t('filter')}<input value={filter} spellCheck={false} data-autofocus placeholder="show name 1080p|720p -hevc" onChange={e => change({ filter: e.target.value })} /></label>
            <p className="faint">{t('filterHelp')}</p>
            <div className="matches">
              <strong>{t('matches', { n: matches.length })}</strong>
              {matches.slice(0, 6).map((m, i) => <div key={i} className="path">{m}</div>)}
            </div>
            {feeds.length > 1 && (
              <fieldset>
                <legend>{t('onlyFeeds')}</legend>
                {feeds.map(f => (
                  <label key={f.id} className="check">
                    <input type="checkbox" checked={!rule.feeds.length || rule.feeds.includes(f.id)} onChange={e => {
                      const now = new Set(rule.feeds.length ? rule.feeds : feeds.map(x => x.id))
                      if (e.target.checked) now.add(f.id); else now.delete(f.id)
                      change({ feeds: now.size === feeds.length ? [] : [...now] })
                    }} />{f.title}
                  </label>
                ))}
              </fieldset>
            )}
            <label>{t('label')}<LabelInput value={rule.label} onChange={label => change({ label })} /></label>
            <label>{t('saveToOptional')}<FolderInput value={rule.save_path} onChange={save_path => change({ save_path })} /></label>
            <label className="check"><input type="checkbox" checked={rule.once_per_episode} onChange={e => change({ once_per_episode: e.target.checked })} />{t('oncePerEpisode')}</label>
            <label className="check"><input type="checkbox" checked={rule.paused} onChange={e => change({ paused: e.target.checked })} />{t('startPaused')}</label>
            <label className="check"><input type="checkbox" checked={rule.enabled} onChange={e => change({ enabled: e.target.checked })} />{t('ruleEnabled')}</label>
          </>}
        </div>
        <footer>
          <button type="button" disabled={!rule} onClick={() => { setRules(rules.filter((_, i) => i !== index)); setIndex(Math.max(0, index - 1)) }}>{t('removeRule')}</button>
          <span className="bad grow" role="alert">{error}</span>
          <button type="button" onClick={onClose}>{t('cancel')}</button>
          <button className="primary">{t('save')}</button>
        </footer>
      </form>
    </Dialog>
  )
}
