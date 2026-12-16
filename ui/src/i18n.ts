const en = {
  add: 'Add', resume: 'Resume', pause: 'Pause', remove: 'Remove', settings: 'Settings', search: 'Search by name',
  all: 'All', downloading: 'Downloading', seeding: 'Seeding', finished: 'Finished', paused: 'Paused', queued: 'Queued',
  checking: 'Checking', metadata: 'Getting info', error: 'Error', active: 'Active', completed: 'Completed',
  name: 'Name', status: 'Status', size: 'Size', down: 'Down', up: 'Up', eta: 'Time left', peers: 'Peers', added: 'Added',
  ratio: 'Ratio', general: 'General', files: 'Files', trackers: 'Trackers', connecting: 'Connecting to the core…',
  emptyTitle: 'No torrents yet', emptyText: 'Drop a .torrent file here, or add a magnet link.', noMatch: 'Nothing matches this filter.',
  addTitle: 'Add torrents', links: 'Magnet links, one per line', chooseFiles: 'Choose .torrent files', saveTo: 'Save to', browse: 'Browse…',
  startPaused: 'Add without starting', sequential: 'Download in order', cancel: 'Cancel', close: 'Close', save: 'Save',
  duplicate: 'already in the list', magnetNoFiles: 'The file list is known after the torrent has started.',
  selectedFiles: '{n} of {total} files, {size}', selectAll: 'Select all', selectNone: 'Select none',
  removeTitle: 'Remove {n} torrent(s)?', removeFiles: 'Also delete the downloaded files',
  removeWarning: 'The files cannot be restored.', keepFiles: 'The downloaded files stay on the disk.',
  recheck: 'Check files again', reannounce: 'Ask trackers for peers', copyMagnet: 'Copy magnet link', openFolder: 'Open folder',
  queueTop: 'Move to the top of the queue', queueBottom: 'Move to the end of the queue', copied: 'Copied',
  folder: 'Folder', downloaded: 'Downloaded', uploaded: 'Uploaded', pieces: 'Pieces', infoHash: 'Info-hash', completedAt: 'Completed',
  downloadLimit: 'Download limit', uploadLimit: 'Upload limit', unlimited: 'unlimited', moveHint: 'Press Enter to move the files',
  skip: 'Skip', low: 'Low', normal: 'Normal', high: 'High', priority: 'Priority', progress: 'Progress',
  address: 'Address', client: 'Client', connection: 'Connection', encrypted: 'encrypted', incoming: 'incoming', noPeers: 'No peers connected.',
  noFiles: 'The file list is not known yet.', noTrackers: 'This torrent has no trackers.',
  waiting: 'Waiting', updating: 'Updating', working: 'Working', message: 'Message',
  tokenTitle: 'Connect to the core', tokenText: 'Enter the access token. It is in the file api.json in the data directory of the core.',
  token: 'Access token', connect: 'Connect', tokenWrong: 'The core did not accept this token.',
  sDownloads: 'Downloads', sSpeed: 'Speed', sQueue: 'Queue', sNetwork: 'Network', sProxy: 'Proxy',
  download_dir: 'Default folder', download_rate_limit: 'Download limit (KB/s, 0 = unlimited)', upload_rate_limit: 'Upload limit (KB/s, 0 = unlimited)',
  active_downloads: 'Active downloads (-1 = unlimited)', active_seeds: 'Active seeds (-1 = unlimited)', active_limit: 'Active torrents in total (-1 = unlimited)',
  listen_port: 'Port for peers', listen_address: 'Use only this IP address (empty = all)', max_connections: 'Maximum connections',
  dht: 'Find peers without trackers (DHT)', pex: 'Exchange peers (PEX)', lsd: 'Find peers in the local network', utp: 'Use µTP',
  port_forwarding: 'Open the port on the router (UPnP, NAT-PMP)', encryption: 'Encryption', preferred: 'Preferred', required: 'Required', disabled: 'Off',
  proxy_type: 'Type', none: 'None', proxy_host: 'Server', proxy_port: 'Port', proxy_username: 'User name', proxy_password: 'Password',
  passwordSet: 'saved, leave empty to keep it', proxy_peers: 'Also connect to peers through the proxy',
  portClosed: 'no port open', dhtNodes: '{n} DHT nodes', port: 'port {n}', torrentsSelected: '{n} selected',
  sAppearance: 'Display', language: 'Language', system: 'Same as the system',
}
type Key = keyof typeof en

const vi: Record<Key, string> = {
  add: 'Thêm', resume: 'Chạy', pause: 'Tạm dừng', remove: 'Xoá', settings: 'Cài đặt', search: 'Tìm theo tên',
  all: 'Tất cả', downloading: 'Đang tải', seeding: 'Đang chia sẻ', finished: 'Đã tải xong', paused: 'Tạm dừng', queued: 'Đang chờ',
  checking: 'Đang kiểm tra', metadata: 'Đang lấy thông tin', error: 'Lỗi', active: 'Đang hoạt động', completed: 'Hoàn tất',
  name: 'Tên', status: 'Trạng thái', size: 'Dung lượng', down: 'Tải', up: 'Gửi', eta: 'Còn lại', peers: 'Peer', added: 'Ngày thêm',
  ratio: 'Tỉ lệ', general: 'Chung', files: 'File', trackers: 'Tracker', connecting: 'Đang kết nối với lõi…',
  emptyTitle: 'Chưa có torrent nào', emptyText: 'Kéo file .torrent vào đây, hoặc thêm link magnet.', noMatch: 'Không có torrent nào khớp bộ lọc.',
  addTitle: 'Thêm torrent', links: 'Link magnet, mỗi dòng một link', chooseFiles: 'Chọn file .torrent', saveTo: 'Lưu vào', browse: 'Chọn…',
  startPaused: 'Thêm nhưng chưa tải', sequential: 'Tải theo thứ tự', cancel: 'Huỷ', close: 'Đóng', save: 'Lưu',
  duplicate: 'đã có trong danh sách', magnetNoFiles: 'Danh sách file sẽ có sau khi torrent bắt đầu chạy.',
  selectedFiles: '{n} / {total} file, {size}', selectAll: 'Chọn hết', selectNone: 'Bỏ chọn hết',
  removeTitle: 'Xoá {n} torrent?', removeFiles: 'Xoá cả file đã tải',
  removeWarning: 'File đã xoá không khôi phục được.', keepFiles: 'File đã tải vẫn được giữ trên ổ đĩa.',
  recheck: 'Kiểm tra lại file', reannounce: 'Hỏi tracker tìm peer', copyMagnet: 'Sao chép link magnet', openFolder: 'Mở thư mục',
  queueTop: 'Đưa lên đầu hàng đợi', queueBottom: 'Đưa xuống cuối hàng đợi', copied: 'Đã sao chép',
  folder: 'Thư mục', downloaded: 'Đã tải', uploaded: 'Đã gửi', pieces: 'Piece', infoHash: 'Info-hash', completedAt: 'Tải xong lúc',
  downloadLimit: 'Giới hạn tải', uploadLimit: 'Giới hạn gửi', unlimited: 'không giới hạn', moveHint: 'Nhấn Enter để chuyển file',
  skip: 'Bỏ qua', low: 'Thấp', normal: 'Thường', high: 'Cao', priority: 'Ưu tiên', progress: 'Tiến độ',
  address: 'Địa chỉ', client: 'Phần mềm', connection: 'Kết nối', encrypted: 'mã hoá', incoming: 'gọi đến', noPeers: 'Chưa kết nối với peer nào.',
  noFiles: 'Chưa có danh sách file.', noTrackers: 'Torrent này không có tracker.',
  waiting: 'Đang chờ', updating: 'Đang hỏi', working: 'Hoạt động', message: 'Thông báo',
  tokenTitle: 'Kết nối với lõi', tokenText: 'Nhập mã truy cập. Mã nằm trong file api.json ở thư mục dữ liệu của lõi.',
  token: 'Mã truy cập', connect: 'Kết nối', tokenWrong: 'Lõi không chấp nhận mã này.',
  sDownloads: 'Tải về', sSpeed: 'Tốc độ', sQueue: 'Hàng đợi', sNetwork: 'Mạng', sProxy: 'Proxy',
  download_dir: 'Thư mục mặc định', download_rate_limit: 'Giới hạn tải (KB/s, 0 = không giới hạn)', upload_rate_limit: 'Giới hạn gửi (KB/s, 0 = không giới hạn)',
  active_downloads: 'Số torrent tải cùng lúc (-1 = không giới hạn)', active_seeds: 'Số torrent chia sẻ cùng lúc (-1 = không giới hạn)', active_limit: 'Tổng số torrent hoạt động (-1 = không giới hạn)',
  listen_port: 'Cổng cho peer', listen_address: 'Chỉ dùng địa chỉ IP này (trống = tất cả)', max_connections: 'Số kết nối tối đa',
  dht: 'Tìm peer không cần tracker (DHT)', pex: 'Trao đổi peer (PEX)', lsd: 'Tìm peer trong mạng nội bộ', utp: 'Dùng µTP',
  port_forwarding: 'Tự mở cổng trên router (UPnP, NAT-PMP)', encryption: 'Mã hoá', preferred: 'Ưu tiên', required: 'Bắt buộc', disabled: 'Tắt',
  proxy_type: 'Loại', none: 'Không dùng', proxy_host: 'Máy chủ', proxy_port: 'Cổng', proxy_username: 'Tên đăng nhập', proxy_password: 'Mật khẩu',
  passwordSet: 'đã lưu, để trống nếu không đổi', proxy_peers: 'Kết nối với peer cũng qua proxy',
  portClosed: 'chưa mở cổng', dhtNodes: '{n} nút DHT', port: 'cổng {n}', torrentsSelected: 'đã chọn {n}',
  sAppearance: 'Hiển thị', language: 'Ngôn ngữ', system: 'Theo hệ thống',
}

/** What the user chose in the settings; empty = the language of the system. */
export const languageChoice = localStorage.getItem('language') ?? ''
export const language = (languageChoice || navigator.language.toLowerCase()).startsWith('vi') ? 'vi' : 'en'

export function chooseLanguage(choice: string) {
  if (choice === languageChoice) return
  localStorage.setItem('language', choice)
  location.reload()
}
document.documentElement.lang = language
const texts = language === 'vi' ? vi : en

export function t(key: Key, values?: Record<string, string | number>): string {
  const text = texts[key]
  return values ? text.replace(/\{(\w+)\}/g, (_, k: string) => String(values[k] ?? '')) : text
}
export type { Key }

const number = (digits: number) => new Intl.NumberFormat(language, { maximumFractionDigits: digits, minimumFractionDigits: digits })
const formats = [number(0), number(1), number(2)]
export const decimal = (v: number, digits: 0 | 1 | 2) => formats[digits]!.format(v)

export function bytes(v: number): string {
  if (v < 1024) return `${v} B`
  let unit = -1
  do { v /= 1024; ++unit } while (v >= 1023.5 && unit < 4)
  return `${decimal(v, v >= 100 ? 0 : v >= 10 ? 1 : 2)} ${['KB', 'MB', 'GB', 'TB', 'PB'][unit]}`
}
export const rate = (v: number) => (v > 0 ? `${bytes(v)}/s` : '')
/** Never rounds up to 100 % before the end. */
export const percent = (v: number) => `${decimal(v >= 1 ? 100 : Math.min(Math.floor(v * 1000) / 10, 99.9), v >= 1 ? 0 : 1)}%`

const units = language === 'vi' ? ['ngày', 'giờ', 'phút', 'giây'] : ['d', 'h', 'min', 's']
export function duration(seconds: number | null): string {
  if (seconds === null) return ''
  if (seconds > 100 * 86400) return '∞'
  const parts = [Math.floor(seconds / 86400), Math.floor(seconds / 3600) % 24, Math.floor(seconds / 60) % 60, seconds % 60]
  const first = parts.findIndex(p => p > 0)
  if (first < 0) return `0 ${units[3]}`
  return parts.slice(first, first + 2).map((p, i) => (p ? `${p} ${units[first + i]}` : '')).join(' ').trim()
}
const dates = new Intl.DateTimeFormat(language, { dateStyle: 'short', timeStyle: 'short' })
export const date = (seconds: number | null) => (seconds ? dates.format(seconds * 1000) : '')
