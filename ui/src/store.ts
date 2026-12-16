import { useSyncExternalStore } from 'react'
import { getToken, type Status, type Torrent } from './api'

export interface LiveState {
  connection: 'connecting' | 'open' | 'unauthorized'
  status: Status | null
  torrents: ReadonlyMap<number, Torrent>
}

type Message =
  | { type: 'snapshot'; status: Status; torrents: Torrent[] }
  | { type: 'update'; status: Status; changed: Torrent[]; removed: number[] }

let state: LiveState = { connection: getToken() ? 'connecting' : 'unauthorized', status: null, torrents: new Map() }
const listeners = new Set<() => void>()
let socket: WebSocket | null = null
let retry = 0

function set(change: Partial<LiveState>) {
  state = { ...state, ...change }
  listeners.forEach(l => l())
}

function receive(m: Message) {
  if (m.type === 'snapshot') {
    retry = 0
    set({ connection: 'open', status: m.status, torrents: new Map(m.torrents.map(t => [t.id, t])) })
    return
  }
  if (!m.changed.length && !m.removed.length) return set({ status: m.status })
  const torrents = new Map(state.torrents)
  for (const t of m.changed) torrents.set(t.id, t)
  for (const id of m.removed) torrents.delete(id)
  set({ status: m.status, torrents })
}

export function connect() {
  socket?.close()
  set({ connection: 'connecting' })
  const ws = new WebSocket(`${location.protocol === 'https:' ? 'wss' : 'ws'}://${location.host}/api/v1/events`)
  socket = ws
  ws.onopen = () => ws.send(JSON.stringify({ token: getToken() }))
  ws.onmessage = e => receive(JSON.parse(e.data))
  ws.onclose = e => {
    if (socket !== ws) return
    if (e.code === 1008) return set({ connection: 'unauthorized' })
    set({ connection: 'connecting' })
    setTimeout(() => { if (socket === ws) connect() }, Math.min(500 * 2 ** retry++, 5000))
  }
}

if (getToken()) connect()

const subscribe = (l: () => void) => { listeners.add(l); return () => { listeners.delete(l) } }
export const useLive = () => useSyncExternalStore(subscribe, () => state)
