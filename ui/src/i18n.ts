const en = {
  add: 'Add', resume: 'Resume', pause: 'Pause', remove: 'Remove', settings: 'Settings', search: 'Search by name',
  all: 'All', downloading: 'Downloading', seeding: 'Seeding', finished: 'Finished', paused: 'Paused', queued: 'Queued',
  checking: 'Checking', metadata: 'Getting info', error: 'Error', active: 'Active', completed: 'Completed',
  name: 'Name', status: 'Status', size: 'Size', down: 'Down', up: 'Up', eta: 'Time left', peers: 'Peers', added: 'Added',
  ratio: 'Ratio', general: 'General', files: 'Files', trackers: 'Trackers', connecting: 'Connecting to the core…',
  emptyTitle: 'No torrents yet', emptyText: 'Drop a .torrent file here, or add a magnet link.', noMatch: 'Nothing matches this filter.',
  addTitle: 'Add torrents', links: 'Magnet links or addresses of .torrent files, one per line', chooseFiles: 'Choose .torrent files', saveTo: 'Save to', browse: 'Browse…',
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
  labels: 'Labels', label: 'Label', setLabel: 'Set label…', labelHelp: 'Leave it empty to remove the label.', create: 'Create',
  mode_normal: 'Normal speed', mode_limited: 'Limited speed', mode_normal_with: 'Limits ↓{down} ↑{up}', mode_limited_with: 'Limited ↓{down} ↑{up}',
  modeOn: 'Click to switch on the alternative limits (Settings, Speed)', modeOff: 'The alternative limits are on; click to switch them off', mode_stopped: 'Stopped by the schedule', modeHelp: 'Switch the alternative limits on or off',
  superSeeding: 'Super seeding', superSeedingHelp: 'For the first seeder: hands out every piece as few times as possible',
  feedUrl: 'Address of a feed', rules: 'Download rules…', rule: 'Rule', checkedAt: 'Read {when}', refresh: 'Read now', itemAdded: 'added', noItems: 'No items.',
  noFeeds: 'No feeds yet', noFeedsText: 'Enter the address of an RSS or Atom feed on the left.', filter: 'Title contains',
  filterHelp: 'All words must occur. a|b is either of two, -word must not occur, * and ? stand for any characters.', matches: '{n} known items match',
  onlyFeeds: 'Feeds', saveToOptional: 'Save to (empty = default folder)', oncePerEpisode: 'Take every episode only once (S01E02, 1x02, 2026-12-16)',
  ruleEnabled: 'This rule is active', removeRule: 'Delete rule',
  createTitle: 'Create a torrent', createPath: 'File or folder', browseFile: 'File…', trackersPerLine: 'Trackers, one per line', kind: 'Format', pieceSize: 'Piece size',
  automatic: 'automatic', comment: 'Comment', private: 'Private: peers only from the trackers', seedNow: 'Add it to the list and share it at once',
  createHint: 'You can close this window, it goes on.', created: 'The torrent is ready.', createAnother: 'Create another', saveTorrent: 'Save the .torrent file',
  sRss: 'RSS', sRemote: 'Other devices', watch_folders: 'Folders whose torrent files are added by themselves', watchPath: 'Folder with torrent files', alsoSubfolders: 'Also its subfolders', done: 'Done', stopWatching: 'No longer watch',
  addWatchFolder: 'Add a folder…', watchHelp: 'Looked through every few seconds. The torrent files stay as they are. Files that are there already are added too.', watchLater: 'Also add files by themselves that appear in {folder} later',
  alt_download_rate_limit: 'Alternative download limit (KB/s)', alt_upload_rate_limit: 'Alternative upload limit (KB/s)', limit_local_peers: 'Limits also count in the local network',
  schedule_enabled: 'Change the speed by the hour', schedule: 'Schedule', seed_ratio_limit: 'Stop sharing at this ratio (%, 0 = never)', seed_time_limit: 'Stop sharing after (minutes, 0 = never)',
  rss_interval: 'Read feeds every (minutes, 0 = only by hand)', ip_filter_file: 'Block the addresses in this file (empty = off)',
  remote_enabled: 'Let phones and computers in my home network use this client', remote_port: 'Port for other devices',
  remoteHelp: 'The connection is not encrypted. Whoever has the link controls the client, so do not pass it on.', copyLink: 'Copy link with access token',
  autostart: 'Start together with Windows',
  play: 'Play', playOutside: 'Open in a media player', savePlaylist: 'Save playlist for a media player', copyAddress: 'Copy address', subtitles: 'Subtitles', noSubtitles: 'No subtitles',
  buffering: 'Waiting for data…', cannotPlay: 'This window cannot play the format of this file.', cannotPlayHelp: 'A media player such as VLC can. It also works while the file is still downloading.',
  nothingToPlay: 'There is no video or music in this torrent.', player: 'Media player', notChosen: 'automatic (VLC, mpv)',
  stopAtRatio: 'Stop sharing at ratio', stopAfter: 'Stop sharing after', minutes: 'minutes', asInSettings: 'as in settings', seedLimitHelp: 'Empty = as in the settings, 0 = never',
  network_interface: 'Network adapter, for example that of a VPN', allAdapters: 'All', notConnected: 'not connected', offline: 'waiting for the network adapter',
  adapterHelp: 'Nothing goes through any other adapter. When this one disconnects, everything stops until it is back.',
  webtorrent: 'Also exchange data with browsers (WebTorrent)', stun_server: 'STUN server for WebTorrent (empty = none)',
  sPrograms: 'Other programs', qbt_enabled: 'Offer the qBittorrent interface for Sonarr, Radarr and others', qbt_port: 'Port for these programs', webhook_url: 'Report finished downloads to this address (webhook, empty = off)',
  qbtHelp: 'In the other program choose qBittorrent, host 127.0.0.1, port {port}, any user name, and the access token as password.', copyPassword: 'Copy password',
  qrCode: 'QR code', qrHelp: 'Scan it with the camera of the phone. The code contains the access token, so do not show it to others.', openInApp: 'Open in the app', otherServer: 'Connect this app to another computer',
  updateReady: 'Version {version} is ready, install it', updateProgress: 'Updating… {n}%',
  folders: 'Folders', chooseFolder: 'Choose a folder with torrent files', noTorrentsInFolder: 'There are no .torrent files in this folder.', keepFolders: 'Keep the subfolders', andMore: 'and {n} more',
  adding: 'Adding {n} of {total}',
  crashTitle: 'This page has run into an error', crashText: 'Downloads go on. Loading the page again usually helps.', reload: 'Load again',
}
type Key = keyof typeof en

const vi: Record<Key, string> = {
  add: 'Thêm', resume: 'Chạy', pause: 'Tạm dừng', remove: 'Xoá', settings: 'Cài đặt', search: 'Tìm theo tên',
  all: 'Tất cả', downloading: 'Đang tải', seeding: 'Đang chia sẻ', finished: 'Đã tải xong', paused: 'Tạm dừng', queued: 'Đang chờ',
  checking: 'Đang kiểm tra', metadata: 'Đang lấy thông tin', error: 'Lỗi', active: 'Đang hoạt động', completed: 'Hoàn tất',
  name: 'Tên', status: 'Trạng thái', size: 'Dung lượng', down: 'Tải', up: 'Gửi', eta: 'Còn lại', peers: 'Peer', added: 'Ngày thêm',
  ratio: 'Tỉ lệ', general: 'Chung', files: 'File', trackers: 'Tracker', connecting: 'Đang kết nối với lõi…',
  emptyTitle: 'Chưa có torrent nào', emptyText: 'Kéo file .torrent vào đây, hoặc thêm link magnet.', noMatch: 'Không có torrent nào khớp bộ lọc.',
  addTitle: 'Thêm torrent', links: 'Link magnet hoặc địa chỉ file .torrent, mỗi dòng một link', chooseFiles: 'Chọn file .torrent', saveTo: 'Lưu vào', browse: 'Chọn…',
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
  labels: 'Nhãn', label: 'Nhãn', setLabel: 'Đặt nhãn…', labelHelp: 'Để trống để bỏ nhãn.', create: 'Tạo',
  mode_normal: 'Tốc độ thường', mode_limited: 'Đang giới hạn', mode_normal_with: 'Giới hạn ↓{down} ↑{up}', mode_limited_with: 'Đang giới hạn ↓{down} ↑{up}',
  modeOn: 'Bấm để bật giới hạn tốc độ phụ (Cài đặt, mục Tốc độ)', modeOff: 'Giới hạn tốc độ phụ đang bật; bấm để tắt', mode_stopped: 'Đang nghỉ theo lịch', modeHelp: 'Bật hoặc tắt giới hạn tốc độ phụ',
  superSeeding: 'Super seeding', superSeedingHelp: 'Cho người chia sẻ đầu tiên: gửi mỗi piece ít lần nhất có thể',
  feedUrl: 'Địa chỉ feed', rules: 'Luật tải…', rule: 'Luật', checkedAt: 'Đọc lúc {when}', refresh: 'Đọc ngay', itemAdded: 'đã thêm', noItems: 'Không có mục nào.',
  noFeeds: 'Chưa có feed nào', noFeedsText: 'Nhập địa chỉ RSS hoặc Atom ở bên trái.', filter: 'Tên có chứa',
  filterHelp: 'Phải có đủ mọi từ. a|b là một trong hai, -từ là không được có, * và ? thay cho ký tự bất kỳ.', matches: '{n} mục đã biết khớp',
  onlyFeeds: 'Feed', saveToOptional: 'Lưu vào (trống = thư mục mặc định)', oncePerEpisode: 'Mỗi tập chỉ lấy một lần (S01E02, 1x02, 2026-12-16)',
  ruleEnabled: 'Luật này đang bật', removeRule: 'Xoá luật',
  createTitle: 'Tạo torrent', createPath: 'File hoặc thư mục', browseFile: 'File…', trackersPerLine: 'Tracker, mỗi dòng một địa chỉ', kind: 'Định dạng', pieceSize: 'Cỡ piece',
  automatic: 'tự động', comment: 'Ghi chú', private: 'Riêng tư: chỉ lấy peer từ tracker', seedNow: 'Thêm vào danh sách và chia sẻ ngay',
  createHint: 'Có thể đóng cửa sổ này, việc tạo vẫn chạy tiếp.', created: 'Torrent đã sẵn sàng.', createAnother: 'Tạo cái khác', saveTorrent: 'Lưu file .torrent',
  sRss: 'RSS', sRemote: 'Thiết bị khác', watch_folders: 'Thư mục tự thêm file torrent', watchPath: 'Thư mục chứa file torrent', alsoSubfolders: 'Gồm cả thư mục con', done: 'Xong', stopWatching: 'Ngừng theo dõi',
  addWatchFolder: 'Thêm thư mục…', watchHelp: 'Vài giây xem lại một lần. File torrent được giữ nguyên. File đã có sẵn cũng được thêm.', watchLater: 'Tự thêm cả file copy vào {folder} về sau',
  alt_download_rate_limit: 'Giới hạn tải phụ (KB/s)', alt_upload_rate_limit: 'Giới hạn gửi phụ (KB/s)', limit_local_peers: 'Áp giới hạn cả trong mạng nội bộ',
  schedule_enabled: 'Đổi tốc độ theo giờ', schedule: 'Lịch', seed_ratio_limit: 'Ngừng chia sẻ khi đạt tỉ lệ (%, 0 = không bao giờ)', seed_time_limit: 'Ngừng chia sẻ sau (phút, 0 = không bao giờ)',
  rss_interval: 'Đọc feed mỗi (phút, 0 = chỉ đọc tay)', ip_filter_file: 'Chặn các địa chỉ trong file này (trống = tắt)',
  remote_enabled: 'Cho điện thoại và máy khác trong mạng nhà dùng client này', remote_port: 'Cổng cho thiết bị khác',
  remoteHelp: 'Kết nối không mã hoá. Ai có link đều điều khiển được client, nên đừng chuyển link cho người khác.', copyLink: 'Sao chép link kèm mã truy cập',
  autostart: 'Chạy cùng Windows',
  play: 'Xem', playOutside: 'Mở bằng trình phát ngoài', savePlaylist: 'Lưu danh sách phát cho trình phát', copyAddress: 'Sao chép địa chỉ', subtitles: 'Phụ đề', noSubtitles: 'Không phụ đề',
  buffering: 'Đang chờ dữ liệu…', cannotPlay: 'Cửa sổ này không phát được định dạng của file.', cannotPlayHelp: 'Trình phát như VLC thì phát được, kể cả khi file còn đang tải.',
  nothingToPlay: 'Torrent này không có phim hay nhạc.', player: 'Trình phát ngoài', notChosen: 'tự tìm (VLC, mpv)',
  stopAtRatio: 'Ngừng chia sẻ ở tỉ lệ', stopAfter: 'Ngừng chia sẻ sau', minutes: 'phút', asInSettings: 'theo cài đặt', seedLimitHelp: 'Trống = theo cài đặt chung, 0 = không bao giờ',
  network_interface: 'Card mạng, ví dụ card của VPN', allAdapters: 'Tất cả', notConnected: 'không kết nối', offline: 'đang chờ card mạng',
  adapterHelp: 'Không có gì đi qua card khác. Khi card này mất kết nối, mọi thứ dừng lại cho tới khi nó trở lại.',
  webtorrent: 'Trao đổi cả với trình duyệt (WebTorrent)', stun_server: 'Máy chủ STUN cho WebTorrent (trống = không dùng)',
  sPrograms: 'Phần mềm khác', qbt_enabled: 'Mở giao diện kiểu qBittorrent cho Sonarr, Radarr…', qbt_port: 'Cổng cho các phần mềm này', webhook_url: 'Báo khi tải xong tới địa chỉ này (webhook, trống = tắt)',
  qbtHelp: 'Trong phần mềm kia chọn qBittorrent, máy chủ 127.0.0.1, cổng {port}, tên đăng nhập tuỳ ý, mật khẩu là mã truy cập.', copyPassword: 'Sao chép mật khẩu',
  qrCode: 'Mã QR', qrHelp: 'Quét bằng camera của điện thoại. Mã này chứa mã truy cập, nên đừng cho người khác thấy.', openInApp: 'Mở trong app', otherServer: 'Kết nối app này với máy khác',
  updateReady: 'Có bản {version}, bấm để cài', updateProgress: 'Đang cập nhật… {n}%',
  folders: 'Thư mục', chooseFolder: 'Chọn thư mục chứa file torrent', noTorrentsInFolder: 'Thư mục này không có file .torrent nào.', keepFolders: 'Giữ cấu trúc thư mục con', andMore: 'và {n} mục nữa',
  adding: 'Đang thêm {n} / {total}',
  crashTitle: 'Giao diện gặp lỗi', crashText: 'Việc tải vẫn chạy bình thường. Tải lại trang thường là đủ.', reload: 'Tải lại trang',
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
