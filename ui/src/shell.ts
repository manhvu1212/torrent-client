import type { Source } from './api'

// The desktop shell (desktop/) and the Android app (android/) show this page in a window. The page asks them for things a
// browser cannot do by navigating to tcshell: addresses, which they handle and cancel. They answer through window.shell.

/** '1' = desktop, 'android', or null in an ordinary browser. */
export const shellKind = sessionStorage.getItem('shell')
/** The desktop shell runs on the computer with the files. */
export const inShell = shellKind === '1'

/** `player` is the name of the media player that playOutside() starts; null = not chosen yet. */
export interface ShellInfo { autostart: boolean; player: string | null; updates?: boolean; update?: string | null }
export let shellInfo: ShellInfo | null = null

declare global {
  interface Window {
    shell: { open(sources: Source[]): void; folder(path: string | null): void; info(info: ShellInfo): void; updating(done: number, total: number | null): void; torrents(some: Source[], folder: string | null): void }
  }
}

let openHandler: ((sources: Source[]) => void) | null = null
let waiting: Source[] = []
let infoHandler: (() => void) | null = null
let torrentsHandler: ((chosen: { folder: string; sources: Source[] }) => void) | null = null
let torrents: Source[] = []
let folderHandler: ((path: string | null) => void) | null = null

window.shell = {
  // Can arrive before the page is ready.
  open: sources => { if (openHandler) openHandler(sources); else waiting.push(...sources) },
  folder: path => { folderHandler?.(path); folderHandler = null },
  // Comes in parts, because the files can be large. The last one names the folder; empty = cancelled.
  torrents: (some, folder) => {
    torrents.push(...some)
    if (folder === null) return
    if (folder) torrentsHandler?.({ folder, sources: torrents })
    torrentsHandler = null
    torrents = []
  },
  info: info => { shellInfo = info; infoHandler?.(); infoHandler = null; window.dispatchEvent(new Event('shellinfo')) },
  // done = -1: it failed
  updating: (done, total) => window.dispatchEvent(new CustomEvent('updating', { detail: { done, total } })),
}

export function onOpen(handler: (sources: Source[]) => void) {
  openHandler = handler
  if (waiting.length) { handler(waiting); waiting = [] }
  return () => { openHandler = null }
}

const ask = (command: string, argument: string) => { location.href = `tcshell:${command}?${encodeURIComponent(argument)}` }

/** Shows the file or folder in the file manager. */
export const reveal = (path: string) => ask('reveal', path)

const pick = (command: string, current: string) =>
  new Promise<string | null>(resolve => { folderHandler = resolve; ask(command, current) })
export const pickFolder = (current: string) => pick('pick-folder', current)
export const pickFile = (current: string) => pick('pick-file', current)

/** Lets the user choose a folder and reads all torrent files in it and below. Never ends when it is cancelled. */
export const pickTorrentFolder = () => new Promise<{ folder: string; sources: Source[] }>(resolve => { torrentsHandler = resolve; torrents = []; ask('pick-torrents', '') })

/** Opens an address of this server in VLC or another media player. */
export const playOutside = (url: string) => ask('play', url)
export const choosePlayer = () => new Promise<void>(resolve => { infoHandler = resolve; ask('choose-player', '') })

/** Only in the Android app: back to the screen where a computer is chosen. */
export const disconnect = () => ask('disconnect', '')

/** Downloads the waiting update, checks its signature and installs it; the application starts again. */
export const installUpdate = () => ask('update', '')

/** Start together with Windows, without a window. */
export function setAutostart(on: boolean) {
  if (shellInfo) shellInfo.autostart = on
  ask('autostart', on ? 'on' : 'off')
}
