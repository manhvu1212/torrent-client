import type { Source } from './api'

// The desktop shell (desktop/) shows this page in a window. The page asks it for things a browser cannot do by
// navigating to tcshell: addresses, which the shell handles and cancels. The shell answers through window.shell.

export const inShell = sessionStorage.getItem('shell') === '1'

export interface ShellInfo { autostart: boolean }
export let shellInfo: ShellInfo | null = null

declare global {
  interface Window {
    shell: { open(sources: Source[]): void; folder(path: string | null): void; info(info: ShellInfo): void }
  }
}

let openHandler: ((sources: Source[]) => void) | null = null
let waiting: Source[] = []
let folderHandler: ((path: string | null) => void) | null = null

window.shell = {
  // Can arrive before the page is ready.
  open: sources => { if (openHandler) openHandler(sources); else waiting.push(...sources) },
  folder: path => { folderHandler?.(path); folderHandler = null },
  info: info => { shellInfo = info },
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

/** Start together with Windows, without a window. */
export function setAutostart(on: boolean) {
  if (shellInfo) shellInfo.autostart = on
  ask('autostart', on ? 'on' : 'off')
}
