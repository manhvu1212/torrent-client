// The shapes are those of core/openapi.json.

export type State = 'checking' | 'metadata' | 'downloading' | 'finished' | 'seeding' | 'queued' | 'paused' | 'error'

export interface Torrent {
  id: number
  name: string
  state: State
  error: string | null
  info_hash_v1: string | null
  info_hash_v2: string | null
  save_path: string
  has_metadata: boolean
  progress: number
  size: number
  done: number
  downloaded: number
  uploaded: number
  download_rate: number
  upload_rate: number
  eta: number | null
  peers: number
  seeds: number
  queue_position: number
  sequential: boolean
  added_at: number
  completed_at: number | null
  download_limit?: number
  upload_limit?: number
}

export interface Status {
  version: string
  libtorrent: string
  torrents: number
  download_rate: number
  upload_rate: number
  dht_nodes: number
  listen_port: number
}

export interface TorrentFile { index: number; path: string; size: number; done: number; priority: number }
export interface Peer {
  address: string; client: string; progress: number; download_rate: number; upload_rate: number
  downloaded: number; uploaded: number; transport: 'tcp' | 'utp'; encrypted: boolean; incoming: boolean
}
export interface Tracker { url: string; tier: number; state: 'waiting' | 'updating' | 'working' | 'error'; message: string }
export interface Pieces { count: number; piece_size: number; have: string }
export interface Inspection { name: string; size: number | null; duplicate: boolean; files: { index: number; path: string; size: number }[] }
export type Settings = Record<string, string | number | boolean>

/** Where a new torrent comes from. `torrent` is the file as base64. */
export type Source = { magnet: string } | { torrent: string; name: string }

export interface NewTorrent { save_path?: string; paused?: boolean; sequential?: boolean; file_priorities?: number[] }

const TOKEN = 'token'

// The desktop shell passes the token in the fragment, which is never sent to a server and is removed at once.
const fragment = new URLSearchParams(location.hash.slice(1))
if (fragment.has('token')) {
  sessionStorage.setItem(TOKEN, fragment.get('token')!)
  if (fragment.has('shell')) sessionStorage.setItem('shell', '1')
  history.replaceState(null, '', location.pathname)
}

export const getToken = () => sessionStorage.getItem(TOKEN) ?? ''
export const setToken = (token: string) => sessionStorage.setItem(TOKEN, token)

export class ApiError extends Error {
  constructor(readonly status: number, readonly code: string, message: string) { super(message) }
}

async function call<T>(method: string, path: string, body?: unknown): Promise<T> {
  const response = await fetch('/api/v1' + path, {
    method,
    headers: { Authorization: `Bearer ${getToken()}` },
    body: body === undefined ? undefined : JSON.stringify(body),
  })
  const text = await response.text()
  const data = text ? JSON.parse(text) : undefined
  if (!response.ok) throw new ApiError(response.status, data?.error?.code ?? 'unknown', data?.error?.message ?? response.statusText)
  return data as T
}

const source = (s: Source) => ('magnet' in s ? { magnet: s.magnet } : { torrent: s.torrent })

export const api = {
  inspect: (s: Source) => call<Inspection>('POST', '/inspect', source(s)),
  add: (s: Source, options: NewTorrent) => call<Torrent>('POST', '/torrents', { ...source(s), ...options }),
  get: (id: number) => call<Torrent>('GET', `/torrents/${id}`),
  patch: (id: number, change: Record<string, unknown>) => call<Torrent>('PATCH', `/torrents/${id}`, change),
  remove: (id: number, files: boolean) => call<void>('DELETE', `/torrents/${id}?delete_files=${files}`),
  recheck: (id: number) => call<void>('POST', `/torrents/${id}/recheck`),
  reannounce: (id: number) => call<void>('POST', `/torrents/${id}/reannounce`),
  files: (id: number) => call<TorrentFile[]>('GET', `/torrents/${id}/files`),
  setPriorities: (id: number, priorities: Record<number, number>) => call<void>('PATCH', `/torrents/${id}/files`, { priorities }),
  peers: (id: number) => call<Peer[]>('GET', `/torrents/${id}/peers`),
  trackers: (id: number) => call<Tracker[]>('GET', `/torrents/${id}/trackers`),
  pieces: (id: number) => call<Pieces>('GET', `/torrents/${id}/pieces`),
  settings: () => call<Settings>('GET', '/settings'),
  patchSettings: (change: Settings) => call<Settings>('PATCH', '/settings', change),
}

export async function fileToSource(file: File): Promise<Source> {
  const bytes = new Uint8Array(await file.arrayBuffer())
  let binary = ''
  for (let i = 0; i < bytes.length; i += 0x8000) binary += String.fromCharCode(...bytes.subarray(i, i + 0x8000))
  return { torrent: btoa(binary), name: file.name }
}
