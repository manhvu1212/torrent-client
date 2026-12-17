// A small QR code encoder: bytes, error correction M, versions 1 to 10 (up to 213 bytes). Enough for a link.

const eccPerBlock = [10, 16, 26, 18, 24, 16, 18, 22, 22, 26]
const blockCount = [1, 1, 1, 2, 2, 4, 4, 4, 5, 5]
const codewords = [26, 44, 70, 100, 134, 172, 196, 242, 292, 346]
const alignment = [[], [6, 18], [6, 22], [6, 26], [6, 30], [6, 34], [6, 22, 38], [6, 24, 42], [6, 26, 46], [6, 28, 50]]

// The field GF(256) with the polynomial of QR codes.
const exp = new Uint8Array(512), log = new Uint8Array(256)
for (let i = 0, x = 1; i < 255; ++i) {
  exp[i] = exp[i + 255] = x
  log[x] = i
  x = x << 1 ^ (x & 0x80 ? 0x11d : 0)
}
const times = (a: number, b: number) => (a && b ? exp[log[a]! + log[b]!]! : 0)

function correction(data: number[], length: number): number[] {
  let generator = [1]
  for (let i = 0; i < length; ++i) {
    const next = [...generator, 0]
    generator.forEach((g, j) => { next[j + 1]! ^= times(g, exp[i]!) })
    generator = next
  }
  const rest: number[] = Array(length).fill(0)
  for (const byte of data) {
    const factor = byte ^ rest.shift()!
    rest.push(0)
    for (let i = 0; i < length; ++i) rest[i]! ^= times(generator[i + 1]!, factor)
  }
  return rest
}

const masks: ((x: number, y: number) => boolean)[] = [
  (x, y) => (x + y) % 2 === 0, (_, y) => y % 2 === 0, x => x % 3 === 0, (x, y) => (x + y) % 3 === 0,
  (x, y) => (Math.floor(x / 3) + Math.floor(y / 2)) % 2 === 0, (x, y) => x * y % 2 + x * y % 3 === 0,
  (x, y) => (x * y % 2 + x * y % 3) % 2 === 0, (x, y) => ((x + y) % 2 + x * y % 3) % 2 === 0,
]

/** Divides by `polynomial` and returns value and remainder together, as format and version information want it. */
function withRemainder(value: number, bits: number, polynomial: number) {
  let rest = value
  for (let i = 0; i < bits; ++i) rest = rest << 1 ^ (rest >> bits - 1 ? polynomial : 0)
  return value << bits | rest
}

function penalty(m: boolean[][]): number {
  const n = m.length
  let total = 0, dark = 0
  for (const turned of [false, true]) {
    for (let a = 0; a < n; ++a) {
      const at = (b: number) => (turned ? m[b]![a]! : m[a]![b]!)
      let run = 0, line = ''
      for (let b = 0; b < n; ++b) {
        run = b > 0 && at(b) === at(b - 1) ? run + 1 : 1
        if (run === 5) total += 3
        else if (run > 5) ++total
        line += at(b) ? '1' : '0'
      }
      for (let b = 0; b + 11 <= n; ++b) if (line.startsWith('10111010000', b) || line.startsWith('00001011101', b)) total += 40
    }
  }
  for (let y = 0; y < n; ++y) {
    for (let x = 0; x < n; ++x) {
      if (m[y]![x]) ++dark
      if (x && y && m[y]![x] === m[y]![x - 1] && m[y]![x] === m[y - 1]![x] && m[y]![x] === m[y - 1]![x - 1]) total += 3
    }
  }
  return total + Math.floor(Math.abs(dark * 20 - n * n * 10) / (n * n)) * 10
}

/** The modules of the code, true = dark. `forced` picks the mask, for tests. */
export function qr(text: string, forced?: number): boolean[][] {
  const bytes = [...new TextEncoder().encode(text)]
  const version = codewords.findIndex((total, i) => total - eccPerBlock[i]! * blockCount[i]! >= bytes.length + (i < 9 ? 2 : 3)) + 1
  if (!version) throw new Error('too long for a QR code')
  const i = version - 1, blocks = blockCount[i]!, capacity = codewords[i]! - eccPerBlock[i]! * blocks, size = 17 + 4 * version

  // Mode, length, data, end, padding.
  let bits = '0100' + bytes.length.toString(2).padStart(version < 10 ? 8 : 16, '0') + bytes.map(b => b.toString(2).padStart(8, '0')).join('')
  bits += '0'.repeat(Math.min(4, capacity * 8 - bits.length))
  bits += '0'.repeat((8 - bits.length % 8) % 8)
  const data = bits.match(/.{8}/g)!.map(b => parseInt(b, 2))
  for (let pad = 0xec; data.length < capacity; pad ^= 0xec ^ 0x11) data.push(pad)

  // The last blocks are one longer when it does not divide evenly. All are interleaved.
  const short = Math.floor(capacity / blocks), longer = capacity % blocks
  const parts: number[][] = []
  for (let b = 0, at = 0; b < blocks; ++b) { const n = short + (b >= blocks - longer ? 1 : 0); parts.push(data.slice(at, at + n)); at += n }
  const corrections = parts.map(p => correction(p, eccPerBlock[i]!))
  const stream: number[] = []
  for (let k = 0; k <= short; ++k) for (const p of parts) if (k < p.length) stream.push(p[k]!)
  for (let k = 0; k < eccPerBlock[i]!; ++k) for (const c of corrections) stream.push(c[k]!)

  const m: boolean[][] = Array.from({ length: size }, () => Array(size).fill(false))
  const fixed: boolean[][] = Array.from({ length: size }, () => Array(size).fill(false))
  const set = (x: number, y: number, dark: boolean) => { if (m[y]?.[x] !== undefined) { m[y]![x] = dark; fixed[y]![x] = true } }
  for (let k = 0; k < size; ++k) { set(6, k, k % 2 === 0); set(k, 6, k % 2 === 0) }
  for (const [cx, cy] of [[3, 3], [size - 4, 3], [3, size - 4]] as const)
    for (let y = -4; y <= 4; ++y) for (let x = -4; x <= 4; ++x) { const d = Math.max(Math.abs(x), Math.abs(y)); set(cx + x, cy + y, d !== 2 && d !== 4) }
  const centers = alignment[i]!
  for (const cy of centers) for (const cx of centers) {
    if ((cx === 6 && cy === 6) || (cx === 6 && cy === size - 7) || (cx === size - 7 && cy === 6)) continue
    for (let y = -2; y <= 2; ++y) for (let x = -2; x <= 2; ++x) set(cx + x, cy + y, Math.max(Math.abs(x), Math.abs(y)) !== 1)
  }
  const information = (mask: number) => {
    const format = withRemainder(mask, 10, 0x537) ^ 0x5412 // level M is 00
    const bit = (k: number) => (format >> k & 1) === 1
    for (let k = 0; k < 6; ++k) set(8, k, bit(k))
    set(8, 7, bit(6)); set(8, 8, bit(7)); set(7, 8, bit(8))
    for (let k = 9; k < 15; ++k) set(14 - k, 8, bit(k))
    for (let k = 0; k < 8; ++k) set(size - 1 - k, 8, bit(k))
    for (let k = 8; k < 15; ++k) set(8, size - 15 + k, bit(k))
    set(8, size - 8, true)
    if (version < 7) return
    const v = withRemainder(version, 12, 0x1f25)
    for (let k = 0; k < 18; ++k) { const a = size - 11 + k % 3, b = Math.floor(k / 3); set(a, b, (v >> k & 1) === 1); set(b, a, (v >> k & 1) === 1) }
  }
  information(0)

  let n = 0
  for (let right = size - 1; right >= 1; right -= 2) {
    if (right === 6) right = 5
    for (let k = 0; k < size; ++k) {
      const y = (right + 1 & 2) === 0 ? size - 1 - k : k
      for (const x of [right, right - 1]) {
        if (fixed[y]![x] || n >= stream.length * 8) continue
        m[y]![x] = (stream[n >> 3]! >> 7 - (n & 7) & 1) === 1
        ++n
      }
    }
  }

  const apply = (mask: number) => { for (let y = 0; y < size; ++y) for (let x = 0; x < size; ++x) if (!fixed[y]![x] && masks[mask]!(x, y)) m[y]![x] = !m[y]![x] }
  let best = forced ?? 0
  if (forced === undefined) {
    let lowest = Infinity
    for (let mask = 0; mask < 8; ++mask) {
      apply(mask); information(mask)
      const p = penalty(m)
      if (p < lowest) { lowest = p; best = mask }
      apply(mask)
    }
  }
  apply(best)
  information(best)
  return m
}
