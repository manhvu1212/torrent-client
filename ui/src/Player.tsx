import { useEffect, useRef, useState } from 'react'
import { api, type TorrentFile } from './api'
import { bytes, percent, rate, t } from './i18n'
import { copy, Dialog } from './parts'
import { playOutside, shellKind } from './shell'
import { useLive } from './store'

const media = /\.(mp4|m4v|mkv|webm|avi|mov|wmv|flv|mpe?g|m?2?ts|ogv|mp3|m4a|aac|flac|ogg|opus|wav|wma)$/i
const audio = /\.(mp3|m4a|aac|flac|ogg|opus|wav|wma)$/i
export const isPlayable = (f: TorrentFile) => media.test(f.path) && f.size > 0
export const baseName = (path: string) => path.slice(Math.max(path.lastIndexOf('/'), path.lastIndexOf('\\')) + 1)

/** The film itself, not the sample or a song that comes with it. */
export const mainFile = (files: TorrentFile[]) => files.filter(isPlayable).sort((a, b) => b.size - a.size)[0]

const address = async (id: number, index: number) => new URL((await api.play(id, index)).path, location.origin).href

/** Browsers only know WebVTT. */
export const toVtt = (text: string) => (/^\uFEFF?WEBVTT/.test(text) ? text
  : 'WEBVTT\n\n' + text.replace(/^\uFEFF/, '').replace(/\r\n?/g, '\n').replace(/(\d\d:\d\d:\d\d),(\d{3})/g, '$1.$2'))

function decode(data: ArrayBuffer) {
  const start = new Uint8Array(data, 0, Math.min(2, data.byteLength))
  if (start[0] === 0xff && start[1] === 0xfe) return new TextDecoder('utf-16le').decode(data)
  if (start[0] === 0xfe && start[1] === 0xff) return new TextDecoder('utf-16be').decode(data)
  try { return new TextDecoder('utf-8', { fatal: true }).decode(data) } catch { return new TextDecoder('windows-1258').decode(data) }
}

export function Player({ id, file, files, onClose, onError }: {
  id: number; file: TorrentFile; files: TorrentFile[]; onClose: () => void; onError: (text: string) => void
}) {
  const torrent = useLive().torrents.get(id)
  const video = useRef<HTMLVideoElement>(null)
  const [url, setUrl] = useState('')
  const [waiting, setWaiting] = useState(true)
  const [failed, setFailed] = useState(false)
  const [subtitles, setSubtitles] = useState('') // address of the converted text
  const captions = files.filter(f => /\.(srt|vtt)$/i.test(f.path))
  const place = `position-${torrent?.info_hash_v1 ?? torrent?.info_hash_v2}-${file.index}`

  useEffect(() => {
    let gone = false
    address(id, file.index).then(u => { if (!gone) setUrl(u) }, e => { onClose(); onError((e as Error).message) })
    return () => { gone = true }
  }, [id, file.index])
  useEffect(() => () => { if (subtitles) URL.revokeObjectURL(subtitles) }, [subtitles])
  useEffect(() => {
    // Taking the address away ends the connection, so that the torrent stops fetching for this position.
    const v = video.current
    return () => { v?.removeAttribute('src'); v?.load() }
  }, [url])
  useEffect(() => { if (!torrent) onClose() }, [torrent])

  async function chooseSubtitles(index: string) {
    if (!index) return setSubtitles('')
    try {
      const data = await (await fetch(await address(id, Number(index)))).arrayBuffer()
      setSubtitles(URL.createObjectURL(new Blob([toVtt(decode(data))], { type: 'text/vtt' })))
    } catch (e) { onError((e as Error).message) }
  }
  function savePlaylist() {
    const a = document.createElement('a')
    a.href = URL.createObjectURL(new Blob([`#EXTM3U\n#EXTINF:-1,${baseName(file.path)}\n${url}\n`], { type: 'audio/x-mpegurl' }))
    a.download = baseName(file.path) + '.m3u'
    a.click()
    setTimeout(() => URL.revokeObjectURL(a.href), 10000)
  }
  const outside = () => {
    video.current?.pause()
    if (shellKind) { playOutside(url); onClose() } else savePlaylist()
  }

  if (!torrent) return null
  return (
    <Dialog title={baseName(file.path)} onClose={onClose} className="player">
      <div className={`screen ${audio.test(file.path) ? 'is-audio' : ''}`}>
        {url && !failed && (
          <video ref={video} src={url} controls autoPlay data-autofocus
            onWaiting={() => setWaiting(true)} onPlaying={() => setWaiting(false)} onCanPlay={() => setWaiting(false)}
            onLoadedMetadata={e => {
              const saved = Number(localStorage.getItem(place))
              if (saved > 30 && saved < e.currentTarget.duration - 60) e.currentTarget.currentTime = saved
            }}
            onTimeUpdate={e => {
              const v = e.currentTarget
              if (v.currentTime > v.duration - 60) localStorage.removeItem(place)
              else if (v.currentTime > 30) localStorage.setItem(place, String(Math.floor(v.currentTime)))
            }}
            onEnded={() => localStorage.removeItem(place)}
            onError={() => setFailed(true)}>
            {subtitles && <track key={subtitles} default kind="subtitles" src={subtitles} label={t('subtitles')} />}
          </video>
        )}
        {failed && <div className="center"><p>{t('cannotPlay')}</p><p className="faint">{t('cannotPlayHelp')}</p></div>}
        {waiting && !failed && torrent.progress < 1 && <p className="buffering" role="status">{t('buffering')} {rate(torrent.download_rate)}</p>}
      </div>
      <footer>
        <span className="faint grow">{torrent.progress < 1 ? `${percent(torrent.progress)} · ${rate(torrent.download_rate) || '0 B/s'}` : bytes(file.size)}</span>
        {captions.length > 0 && !failed && (
          <select aria-label={t('subtitles')} defaultValue="" onChange={e => void chooseSubtitles(e.target.value)}>
            <option value="">{t('noSubtitles')}</option>
            {captions.map(c => <option key={c.index} value={c.index}>{baseName(c.path)}</option>)}
          </select>
        )}
        <button type="button" disabled={!url} onClick={() => void copy(url)}>{t('copyAddress')}</button>
        <button type="button" className={failed ? 'primary' : ''} disabled={!url} onClick={outside}>{t(shellKind ? 'playOutside' : 'savePlaylist')}</button>
      </footer>
    </Dialog>
  )
}
