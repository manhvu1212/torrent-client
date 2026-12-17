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
  super_seeding: boolean
  label: string
  added_at: number
  completed_at: number | null
  seed_ratio_limit: number
  seed_time_limit: number
  seeding_time: number
  last_activity: number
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
  mode: 'normal' | 'limited' | 'stopped'
  ip_filter_rules: number
  offline: boolean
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
export interface Feed { id: number; url: string; title: string; checked_at: number; error: string | null; updating: boolean }
export interface FeedItem { id: number; title: string; url: string; published: number; added: boolean; error: string | null }
export interface Rule {
  name: string; enabled: boolean; filter: string; feeds: number[]; label: string; save_path: string; paused: boolean; once_per_episode: boolean
}
export interface Creation { state: 'idle' | 'running' | 'done' | 'failed'; name: string | null; progress: number | null; error: string | null; torrent: string | null }
export interface Remote { open: boolean; error: string | null; addresses: string[]; qbt_open: boolean; qbt_error: string | null }
export interface Adapter { name: string; up: boolean; addresses: string[] }

/** Where a new torrent comes from. `torrent` is the file as base64. */
export type Source = { magnet: string } | { url: string } | { torrent: string; name: string }

export interface NewTorrent { save_path?: string; paused?: boolean; sequential?: boolean; file_priorities?: number[]; label?: string }

const TOKEN = 'token'

// The desktop shell passes the token in the fragment, which is never sent to a server and is removed at once.
const fragment = new URLSearchParams(location.hash.slice(1))
if (fragment.has('token')) {
  sessionStorage.setItem(TOKEN, fragment.get('token')!)
  if (fragment.has('shell')) sessionStorage.setItem('shell', fragment.get('shell')!)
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

const source = (s: Source) => ('torrent' in s ? { torrent: s.torrent } : s)

/** Magnet links and web addresses in a text, one per line or separated by spaces. */
export const linksIn = (text: string): Source[] =>
  [...new Set(text.split(/\n|\s+(?=magnet:|https?:\/\/)/).map(x => x.trim()).filter(Boolean))]
    .map(x => (/^https?:\/\//i.test(x) ? { url: x } : { magnet: x }))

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
  feeds: () => call<Feed[]>('GET', '/feeds'),
  addFeed: (url: string) => call<Feed>('POST', '/feeds', { url }),
  removeFeed: (id: number) => call<void>('DELETE', `/feeds/${id}`),
  refreshFeed: (id: number) => call<void>('POST', `/feeds/${id}/refresh`),
  feedItems: (id: number) => call<FeedItem[]>('GET', `/feeds/${id}/items`),
  rules: () => call<Rule[]>('GET', '/rules'),
  setRules: (rules: Rule[]) => call<Rule[]>('PUT', '/rules', rules),
  testFilter: (filter: string) => call<string[]>('POST', '/rules/test', { filter }),
  creation: () => call<Creation>('GET', '/create'),
  create: (request: Record<string, unknown>) => call<Creation>('POST', '/create', request),
  cancelCreation: () => call<void>('DELETE', '/create'),
  play: (id: number, index: number) => call<{ path: string; name: string; size: number; type: string }>('POST', `/torrents/${id}/files/${index}/play`),
  interfaces: () => call<Adapter[]>('GET', '/interfaces'),
  remote: () => call<Remote>('GET', '/remote'),
  settings: () => call<Settings>('GET', '/settings'),
  patchSettings: (change: Settings) => call<Settings>('PATCH', '/settings', change),
}

export async function fileToSource(file: File): Promise<Source> {
  const bytes = new Uint8Array(await file.arrayBuffer())
  let binary = ''
  for (let i = 0; i < bytes.length; i += 0x8000) binary += String.fromCharCode(...bytes.subarray(i, i + 0x8000))
  return { torrent: btoa(binary), name: file.name }
}
