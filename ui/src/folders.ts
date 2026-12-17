import type { Torrent } from './api'

export interface Folder {
  /** Identifies the folder; the same for different spellings of one path. */
  key: string
  name: string
  path: string
  depth: number
  /** Torrents in it and below. */
  count: number
  hasChildren: boolean
}

const split = (path: string) => path.split(/[\\/]+/).filter(Boolean)
const isWindows = (path: string) => /^[a-z]:|^\\\\/i.test(path)
const join = (parts: string[], like: string) => (isWindows(like) ? (like.startsWith('\\\\') ? '\\\\' : '') + parts.join('\\') : '/' + parts.join('/'))

/** Windows does not distinguish upper and lower case. */
export const folderKey = (path: string) => { const key = split(path).join('/') + '/'; return isWindows(path) ? key.toLowerCase() : key }
export const isInside = (path: string, key: string) => folderKey(path).startsWith(key)

interface Node { name: string; path: string; own: number; children: Map<string, Node> }

/**
 * The folders that torrents are saved in, as a tree from top to bottom. Folders that hold no torrent themselves are only
 * shown where several others branch off. `closed` are keys of folders whose children are left out.
 */
export function folderTree(torrents: Iterable<Torrent>, closed: ReadonlySet<string>): Folder[] {
  const counts = new Map<string, number>()
  for (const x of torrents) counts.set(x.save_path, (counts.get(x.save_path) ?? 0) + 1)
  const root: Node = { name: '', path: '', own: 0, children: new Map() }
  for (const [path, n] of counts) {
    const parts = split(path)
    let node = root
    parts.forEach((part, i) => {
      const key = isWindows(path) ? part.toLowerCase() : part
      let next = node.children.get(key)
      if (!next) node.children.set(key, next = { name: part, path: join(parts.slice(0, i + 1), path), own: 0, children: new Map() })
      node = next
    })
    node.own += n
  }
  const list: Folder[] = []
  const total = (n: Node): number => n.own + [...n.children.values()].reduce((sum, c) => sum + total(c), 0)
  const visit = (start: Node, depth: number) => {
    let node = start
    while (!node.own && node.children.size === 1) node = [...node.children.values()][0]!
    const key = folderKey(node.path), hasChildren = node.children.size > 0
    list.push({ key, name: node.name, path: node.path, depth, count: total(node), hasChildren })
    if (hasChildren && !closed.has(key)) children(node, depth + 1)
  }
  const children = (node: Node, depth: number) => {
    for (const c of [...node.children.values()].sort((a, b) => a.name.localeCompare(b.name, undefined, { numeric: true }))) visit(c, depth)
  }
  children(root, 0)
  return list
}
