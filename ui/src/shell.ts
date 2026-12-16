import type { Source } from './api'

// The desktop shell (desktop/) shows this page in a window. The page asks it for things a browser cannot do by
// navigating to tcshell: addresses, which the shell handles and cancels. The shell answers through window.shell.

export const inShell = sessionStorage.getItem('shell') === '1'

declare global {
  interface Window {
    shell: { open(sources: Source[]): void; folder(path: string | null): void }
  }
}

let openHandler: ((sources: Source[]) => void) | null = null
let waiting: Source[] = []
let folderHandler: ((path: string | null) => void) | null = null

window.shell = {
  // Can arrive before the page is ready.
  open: sources => { if (openHandler) openHandler(sources); else waiting.push(...sources) },
  folder: path => { folderHandler?.(path); folderHandler = null },
}

export function onOpen(handler: (sources: Source[]) => void) {
  openHandler = handler
  if (waiting.length) { handler(waiting); waiting = [] }
  return () => { openHandler = null }
}

const ask = (command: string, argument: string) => { location.href = `tcshell:${command}?${encodeURIComponent(argument)}` }

/** Shows the file or folder in the file manager. */
export const reveal = (path: string) => ask('reveal', path)

export function pickFolder(current: string): Promise<string | null> {
  return new Promise(resolve => { folderHandler = resolve; ask('pick-folder', current) })
}
