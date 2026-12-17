import { useEffect, useState } from 'react'
import { api, type Creation } from './api'
import { bytes, percent, t } from './i18n'
import { Dialog, FolderInput } from './parts'
import { inShell, pickFile } from './shell'

const lines = (s: string) => s.split('\n').map(x => x.trim()).filter(Boolean)
const sizes = [0, ...Array.from({ length: 11 }, (_, i) => 2 ** (14 + i))]

export function CreateDialog({ onClose }: { onClose: () => void }) {
  const [job, setJob] = useState<Creation | null>(null)
  const [path, setPath] = useState('')
  const [kind, setKind] = useState('hybrid')
  const [trackers, setTrackers] = useState('')
  const [comment, setComment] = useState('')
  const [pieceSize, setPieceSize] = useState(0)
  const [isPrivate, setPrivate] = useState(false)
  const [seed, setSeed] = useState(true)
  const [error, setError] = useState('')

  useEffect(() => {
    const load = () => void api.creation().then(setJob).catch(() => {})
    load()
    const timer = setInterval(load, 500)
    return () => clearInterval(timer)
  }, [])
  if (!job) return null

  async function start() {
    setError('')
    try { setJob(await api.create({ path: path.trim(), kind, trackers: lines(trackers), comment, piece_size: pieceSize, private: isPrivate, seed })) }
    catch (e) { setError((e as Error).message) }
  }

  function saveFile() {
    const data = Uint8Array.from(atob(job!.torrent!), c => c.charCodeAt(0))
    const a = document.createElement('a')
    a.href = URL.createObjectURL(new Blob([data], { type: 'application/x-bittorrent' }))
    a.download = `${job!.name}.torrent`
    a.click()
    setTimeout(() => URL.revokeObjectURL(a.href), 10000)
  }

  const reset = () => void api.cancelCreation().then(() => setJob({ ...job!, state: 'idle' }))

  return (
    <Dialog title={t('createTitle')} onClose={onClose} wide>
      {job.state === 'running' || job.state === 'done'
        ? <>
            <div className="dialog-body">
              <p className="path">{job.name}</p>
              {job.state === 'running'
                ? <><progress value={job.progress ?? 0} /><p className="faint">{percent(Math.min(job.progress ?? 0, 0.999))} · {t('createHint')}</p></>
                : <p>{t('created')}</p>}
            </div>
            <footer>
              <button type="button" onClick={reset}>{t(job.state === 'running' ? 'cancel' : 'createAnother')}</button>
              {job.state === 'running' ? <button type="button" onClick={onClose}>{t('close')}</button>
                : <button type="button" className="primary" onClick={saveFile}>{t('saveTorrent')}</button>}
            </footer>
          </>
        : <form onSubmit={e => { e.preventDefault(); void start() }}>
            <div className="dialog-body">
              <label>{t('createPath')}
                <FolderInput value={path} onChange={setPath} autoFocus>
                  {inShell && <button type="button" onClick={() => void pickFile(path).then(p => { if (p) setPath(p) })}>{t('browseFile')}</button>}
                </FolderInput>
              </label>
              <label>{t('trackersPerLine')}<textarea rows={3} value={trackers} spellCheck={false} onChange={e => setTrackers(e.target.value)} /></label>
              <label className="side">{t('kind')}
                <select value={kind} onChange={e => setKind(e.target.value)}>
                  <option value="hybrid">v1 + v2</option><option value="v1">v1</option><option value="v2">v2</option>
                </select>
              </label>
              <label className="side">{t('pieceSize')}
                <select value={pieceSize} onChange={e => setPieceSize(Number(e.target.value))}>
                  {sizes.map(s => <option key={s} value={s}>{s ? bytes(s) : t('automatic')}</option>)}
                </select>
              </label>
              <label>{t('comment')}<input value={comment} onChange={e => setComment(e.target.value)} /></label>
              <label className="check"><input type="checkbox" checked={isPrivate} onChange={e => setPrivate(e.target.checked)} />{t('private')}</label>
              <label className="check"><input type="checkbox" checked={seed} onChange={e => setSeed(e.target.checked)} />{t('seedNow')}</label>
            </div>
            <footer>
              <span className="bad grow" role="alert">{error || (job.state === 'failed' ? job.error : '')}</span>
              <button type="button" onClick={onClose}>{t('cancel')}</button>
              <button className="primary" disabled={!path.trim()}>{t('create')}</button>
            </footer>
          </form>}
    </Dialog>
  )
}
