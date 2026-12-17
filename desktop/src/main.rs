//! The desktop shell: starts torrent-core, shows its user interface in a window, and keeps an icon in the tray.
//!
//! The window only exists while it is open. Closing it frees the memory of the web view; downloads go on in the core.
//! The page is ordinary web content from 127.0.0.1 without access to Tauri. What it needs from the shell it asks for
//! by navigating to a tcshell: address (see ui/src/shell.ts); the shell answers by calling window.shell.

#![cfg_attr(not(debug_assertions), windows_subsystem = "windows")]

mod core;
mod player;
mod torrents;
mod update;

use serde_json::json;
use std::{
    path::{Path, PathBuf},
    process::{Child, Command},
    sync::{
        atomic::{AtomicBool, Ordering},
        Mutex,
    },
    time::{Duration, Instant},
};
use tauri::{
    menu::{Menu, MenuItem},
    tray::{MouseButton, MouseButtonState, TrayIconBuilder, TrayIconEvent},
    webview::PageLoadEvent,
    AppHandle, Manager, RunEvent, Url, WebviewUrl, WebviewWindow, WebviewWindowBuilder,
};
use tauri_plugin_autostart::ManagerExt;
use tauri_plugin_dialog::{DialogExt, MessageDialogKind};
use tauri_plugin_notification::NotificationExt;

struct State {
    paths: core::Paths,
    api: Mutex<core::Api>,
    /// Torrents and links from the command line that the page has not received yet.
    pending: Mutex<Vec<serde_json::Value>>,
    page_ready: AtomicBool,
    quitting: AtomicBool,
}

const IDENTIFIER: &str = "io.github.manhvu1212.torrentclient"; // as in tauri.conf.json

fn main() {
    if std::env::args().nth(1).as_deref() == Some("--quit") {
        // For the installer. The shell ends by itself when its core has stopped.
        if let Some(dir) = data_dir() {
            core::stop(&dir);
            std::thread::sleep(Duration::from_millis(1500));
        }
        return;
    }
    let mut builder = tauri::Builder::default()
        // Must be the first plugin. A second start hands its arguments to the first one and ends.
        .plugin(tauri_plugin_single_instance::init(|app, args, directory| {
            // For scripts, and for systems where the window cannot show: installs the update that is waiting.
            if args.iter().any(|a| a == "--install-update") {
                start_update(app);
                return;
            }
            take_arguments(app, &args[1..], Path::new(&directory));
            show_window(app);
        }))
        .plugin(tauri_plugin_dialog::init())
        .plugin(tauri_plugin_notification::init())
        .plugin(tauri_plugin_autostart::init(tauri_plugin_autostart::MacosLauncher::LaunchAgent, Some(vec!["--hidden"])));
    if update::ENABLED {
        builder = builder.plugin(tauri_plugin_updater::Builder::new().build());
    }
    builder
        .setup(|app| {
            let app = app.handle();
            let paths = paths(app)?;
            let (api, child) = match core::start(&paths) {
                Ok(started) => started,
                Err(e) => {
                    app.dialog().message(e.to_string()).title("Torrent Client").kind(MessageDialogKind::Error).blocking_show();
                    std::process::exit(1);
                }
            };
            app.manage(State {
                paths,
                api: Mutex::new(api),
                pending: Mutex::default(),
                page_ready: AtomicBool::new(false),
                quitting: AtomicBool::new(false),
            });
            if let Some(child) = child {
                watch(app.clone(), child);
            }
            announce(app.clone());
            update::watch(app.clone(), |app, version, _notes| {
                let title = if is_vietnamese() { "Có bản mới" } else { "An update is ready" };
                let _ = app.notification().builder().title(title).body(format!("Torrent Client {version}")).show();
                if let Some(w) = app.get_webview_window("main") {
                    send_info(&w, &w.state::<State>());
                }
                let _ = build_tray_menu(app, Some(version));
            });
            build_tray(app)?;
            let args: Vec<String> = std::env::args().skip(1).collect();
            take_arguments(app, &args, &std::env::current_dir().unwrap_or_default());
            // --hidden is for starting together with Windows.
            if !args.iter().any(|a| a == "--hidden") {
                show_window(app);
            }
            Ok(())
        })
        .build(tauri::generate_context!())
        .expect("cannot start the application")
        .run(|_, event| {
            // Closing the last window is not the end: the tray icon stays. app.exit() comes with a code.
            if let RunEvent::ExitRequested { code: None, api, .. } = event {
                api.prevent_exit();
            }
        });
}

fn data_dir() -> Option<PathBuf> {
    if let Some(d) = std::env::var_os("TC_DATA_DIR") {
        return Some(d.into());
    }
    let base = if cfg!(windows) {
        PathBuf::from(std::env::var_os("LOCALAPPDATA")?)
    } else {
        std::env::var_os("XDG_DATA_HOME").map(PathBuf::from).or_else(|| Some(PathBuf::from(std::env::var_os("HOME")?).join(".local/share")))?
    };
    Some(base.join(IDENTIFIER))
}

fn paths(app: &AppHandle) -> tauri::Result<core::Paths> {
    let resources = app.path().resource_dir()?;
    let data_dir = data_dir().ok_or(tauri::Error::UnknownPath)?;
    Ok(core::Paths {
        program: resources.join(if cfg!(windows) { "torrent-core.exe" } else { "torrent-core" }),
        web_root: resources.join("ui"),
        download_dir: app.path().download_dir().unwrap_or_else(|_| data_dir.join("downloads")),
        data_dir,
    })
}

/// Starts the core again when it ends on its own. Its state is on the disk, so nothing is lost.
fn watch(app: AppHandle, mut child: Child) {
    std::thread::spawn(move || {
        let mut crashes: Vec<Instant> = Vec::new();
        loop {
            let ended = child.wait();
            let state = app.state::<State>();
            if state.quitting.load(Ordering::SeqCst) {
                return;
            }
            if ended.is_ok_and(|status| status.success()) {
                // It was told to stop, for example because Windows is shutting down.
                app.exit(0);
                return;
            }
            crashes.retain(|t| t.elapsed() < Duration::from_secs(300));
            crashes.push(Instant::now());
            let restarted = if crashes.len() > 3 { None } else { core::start(&state.paths).ok() };
            let Some((api, Some(next))) = restarted else {
                app.dialog()
                    .message(format!("torrent-core keeps stopping. Its log is in {}", state.paths.data_dir.display()))
                    .title("Torrent Client")
                    .kind(MessageDialogKind::Error)
                    .blocking_show();
                app.exit(1);
                return;
            };
            child = next;
            *state.api.lock().unwrap() = api;
            if let Some(w) = app.get_webview_window("main") {
                state.page_ready.store(false, Ordering::SeqCst);
                let _ = w.navigate(page_url(&state)); // the port and perhaps the token are new
            }
        }
    });
}

fn page_url(state: &State) -> Url {
    let api = state.api.lock().unwrap();
    // The query is ignored; it makes the address differ, so that navigate() loads the page again.
    format!("{}/?{}#token={}&shell=1", api.url, std::process::id(), api.token).parse().expect("valid URL")
}

fn show_window(app: &AppHandle) {
    if let Some(w) = app.get_webview_window("main") {
        let _ = w.unminimize();
        let _ = w.show();
        let _ = w.set_focus();
        return;
    }
    let state = app.state::<State>();
    state.page_ready.store(false, Ordering::SeqCst);
    let url = page_url(&state);
    let origin = url.origin();
    let handle = app.clone();
    let result = WebviewWindowBuilder::new(app, "main", WebviewUrl::External(url))
        .title("Torrent Client")
        .inner_size(1180.0, 720.0)
        .min_inner_size(520.0, 360.0)
        .disable_drag_drop_handler() // the page handles dropped files itself
        .on_navigation(move |target| {
            if target.scheme() == "tcshell" {
                serve_page(&handle, target);
                return false;
            }
            // The window shows the user interface and nothing else.
            target.origin() == origin || target.origin() == page_url(&handle.state::<State>()).origin()
        })
        .on_page_load(|window, load| {
            if load.event() == PageLoadEvent::Finished {
                let state = window.state::<State>();
                state.page_ready.store(true, Ordering::SeqCst);
                send_info(&window, &state);
                deliver(&window, &state);
            }
        })
        .build();
    if let Err(e) = result {
        app.dialog().message(e.to_string()).title("Torrent Client").kind(MessageDialogKind::Error).show(|_| {});
        return;
    }
    // A damaged WebView2 installation does not report an error, it only leaves the window empty.
    let app = app.clone();
    std::thread::spawn(move || {
        std::thread::sleep(Duration::from_secs(30));
        if app.get_webview_window("main").is_some() && !app.state::<State>().page_ready.load(Ordering::SeqCst) {
            app.dialog()
                .message("The window stays empty because Microsoft Edge WebView2 does not start. Repair \"Microsoft Edge WebView2 Runtime\" in the Windows settings under Installed apps. Downloads are running.")
                .title("Torrent Client")
                .kind(MessageDialogKind::Warning)
                .show(|_| {});
        }
    });
}

fn send_info(window: &WebviewWindow, state: &State) {
    let autostart = window.autolaunch().is_enabled().unwrap_or(false);
    let player = player::chosen(&state.paths.data_dir).and_then(|p| p.file_stem().map(|n| n.to_string_lossy().into_owned()));
    let update = update::waiting(window.app_handle());
    let _ = window.eval(format!("window.shell.info({})", json!({ "autostart": autostart, "player": player, "updates": update::ENABLED, "update": update })));
}

/// Starts the media player. The page names only the address, never the program.
fn play(app: &AppHandle, address: &str) {
    let state = app.state::<State>();
    let ours = format!("{}/stream/", state.api.lock().unwrap().url);
    if !address.starts_with(&ours) {
        return;
    }
    let problem = match player::find(&state.paths.data_dir) {
        Some(program) => match player::start(&program, address) {
            Ok(()) => return,
            Err(e) => format!("{}\n{e}", program.display()),
        },
        None if is_vietnamese() => "Không tìm thấy VLC hay mpv. Hãy chọn trình phát trong Cài đặt, mục Hiển thị.".into(),
        None => "Neither VLC nor mpv was found. Choose a media player in the settings under Display.".into(),
    };
    app.dialog().message(problem).title("Torrent Client").kind(MessageDialogKind::Warning).show(|_| {});
}

fn choose_player(app: &AppHandle) {
    let mut dialog = app.dialog().file();
    if cfg!(windows) {
        dialog = dialog.add_filter("*.exe", &["exe"]);
        if let Some(folder) = std::env::var_os("ProgramFiles") {
            dialog = dialog.set_directory(folder);
        }
    }
    if let Some(w) = app.get_webview_window("main") {
        dialog = dialog.set_parent(&w);
    }
    let app = app.clone();
    dialog.pick_file(move |chosen| {
        let state = app.state::<State>();
        if let Some(path) = chosen.and_then(|f| f.into_path().ok()) {
            if let Err(e) = player::choose(&state.paths.data_dir, &path) {
                app.dialog().message(e.to_string()).title("Torrent Client").kind(MessageDialogKind::Error).show(|_| {});
            }
        }
        if let Some(w) = app.get_webview_window("main") {
            send_info(&w, &state);
        }
    });
}

/// Sends all torrent files of a folder that the user chooses to the page, in parts.
fn pick_torrents(app: &AppHandle) {
    let mut dialog = app.dialog().file();
    if let Some(w) = app.get_webview_window("main") {
        dialog = dialog.set_parent(&w);
    }
    let app = app.clone();
    dialog.pick_folder(move |chosen| {
        std::thread::spawn(move || {
            // The last part names the folder, or is empty when the user has cancelled.
            let send = |part: &[serde_json::Value], folder: Option<&str>| {
                if let Some(w) = app.get_webview_window("main") {
                    let _ = w.eval(format!("window.shell.torrents({}, {})", json!(part), json!(folder)));
                }
            };
            let (mut part, mut size) = (Vec::new(), 0);
            let chosen = chosen.and_then(|f| f.into_path().ok());
            if let Some(folder) = &chosen {
                for file in torrents::below(folder) {
                    let Ok(bytes) = std::fs::read(&file.path) else { continue };
                    size += bytes.len();
                    part.push(json!({ "torrent": base64(&bytes), "name": file.name, "folder": file.folder }));
                    if size > 2_000_000 {
                        send(&part, None);
                        part.clear();
                        size = 0;
                    }
                }
            }
            send(&part, Some(&chosen.map(|f| f.to_string_lossy().into_owned()).unwrap_or_default()));
        });
    });
}

/// Downloads the waiting update, checks its signature and installs it. The installer ends this application and starts the new one.
fn start_update(app: &AppHandle) {
    if update::waiting(app).is_none() {
        update::note(app, "asked to install, but there is no update");
        return;
    }
        let app = app.clone();
        tauri::async_runtime::spawn(async move {
            let tell = app.clone();
            let progress = move |done: u64, total: Option<u64>| {
                if let Some(w) = tell.get_webview_window("main") {
                    let _ = w.eval(format!("window.shell.updating({done}, {})", json!(total)));
                }
            };
            let data_dir = app.state::<State>().paths.data_dir.clone();
            let quitting = app.clone();
            let stopped = std::sync::Arc::new(AtomicBool::new(false));
            let stopped_here = stopped.clone();
            let before = move || {
                stopped_here.store(true, Ordering::SeqCst);
                // The installer would stop the core as well; this way it has saved everything first.
                quitting.state::<State>().quitting.store(true, Ordering::SeqCst);
                core::stop(&data_dir);
            };
            if let Err(e) = update::install(&app, progress, before).await {
                if stopped.load(Ordering::SeqCst) {
                    // The core is down already; a new start brings everything back.
                    app.restart();
                }
                app.state::<State>().quitting.store(false, Ordering::SeqCst);
                app.dialog().message(e).title("Torrent Client").kind(MessageDialogKind::Error).show(|_| {});
                if let Some(w) = app.get_webview_window("main") {
                    let _ = w.eval("window.shell.updating(-1, null)");
                }
            }
        });
}

/// A request of the page: tcshell:<command>?<argument>
fn serve_page(app: &AppHandle, request: &Url) {
    let argument = percent_decode(request.query().unwrap_or_default());
    match request.path() {
        "reveal" => reveal(Path::new(&argument)),
        "play" => play(app, &argument),
        "choose-player" => choose_player(app),
        "pick-torrents" => pick_torrents(app),
        "update" => start_update(app),
        "autostart" => {
            let autolaunch = app.autolaunch();
            if let Err(e) = if argument == "on" { autolaunch.enable() } else { autolaunch.disable() } {
                app.dialog().message(e.to_string()).title("Torrent Client").kind(MessageDialogKind::Error).show(|_| {});
            }
        }
        command @ ("pick-folder" | "pick-file") => {
            let app = app.clone();
            let mut dialog = app.dialog().file();
            // Begin where the current value is.
            if let Some(folder) = Path::new(&argument).ancestors().find(|p| p.is_dir()) {
                dialog = dialog.set_directory(folder);
            }
            if let Some(w) = app.get_webview_window("main") {
                dialog = dialog.set_parent(&w);
            }
            let answer = move |chosen: Option<tauri_plugin_dialog::FilePath>| {
                let path = chosen.and_then(|f| f.into_path().ok()).map(|p| p.to_string_lossy().into_owned());
                if let Some(w) = app.get_webview_window("main") {
                    let _ = w.eval(format!("window.shell.folder({})", json!(path)));
                }
            };
            if command == "pick-file" {
                dialog.pick_file(answer);
            } else {
                dialog.pick_folder(answer);
            }
        }
        _ => {}
    }
}

fn percent_decode(s: &str) -> String {
    let (bytes, mut out, mut i) = (s.as_bytes(), Vec::new(), 0);
    while i < bytes.len() {
        let code = (bytes[i] == b'%').then(|| s.get(i + 1..i + 3)).flatten().and_then(|h| u8::from_str_radix(h, 16).ok());
        out.push(code.unwrap_or(bytes[i]));
        i += if code.is_some() { 3 } else { 1 };
    }
    String::from_utf8_lossy(&out).into_owned()
}

/// Shows a file or folder in the file manager. It is only shown, never opened or started.
fn reveal(path: &Path) {
    // The name may not exist yet; then show the folder it will be in.
    let Some(existing) = path.ancestors().find(|p| p.exists()) else { return };
    #[cfg(windows)]
    {
        use std::os::windows::process::CommandExt;
        let name = existing.to_string_lossy().replace('/', "\\");
        let name = name.trim_end_matches('\\');
        // explorer.exe has its own rules for quotes, so the argument is passed as it is. A path cannot contain quotes.
        let _ = Command::new("explorer.exe").raw_arg(format!("/select,\"{name}\"")).spawn();
    }
    #[cfg(not(windows))]
    {
        let folder = if existing.is_dir() { existing } else { existing.parent().unwrap_or(existing) };
        let _ = Command::new("xdg-open").arg(folder).spawn();
    }
}

/// Magnet links and .torrent files: from the command line, or from Windows when the user opens one.
fn take_arguments(app: &AppHandle, args: &[String], directory: &Path) {
    let state = app.state::<State>();
    for a in args {
        if a.to_lowercase().starts_with("magnet:") {
            state.pending.lock().unwrap().push(json!({ "magnet": a }));
        } else if a.to_lowercase().ends_with(".torrent") {
            let path = directory.join(a);
            let name = path.file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_default();
            match std::fs::read(&path) {
                Ok(bytes) => state.pending.lock().unwrap().push(json!({ "torrent": base64(&bytes), "name": name })),
                Err(e) => app.dialog().message(format!("{}\n{e}", path.display())).title("Torrent Client").kind(MessageDialogKind::Error).show(|_| {}),
            }
        }
    }
    if state.page_ready.load(Ordering::SeqCst) {
        if let Some(w) = app.get_webview_window("main") {
            deliver(&w, &state);
        }
    }
}

fn deliver(window: &WebviewWindow, state: &State) {
    let sources = std::mem::take(&mut *state.pending.lock().unwrap());
    if !sources.is_empty() {
        let _ = window.eval(format!("window.shell.open({})", json!(sources)));
    }
}

fn base64(bytes: &[u8]) -> String {
    const DIGITS: &[u8; 64] = b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    let mut out = String::with_capacity(bytes.len().div_ceil(3) * 4);
    for chunk in bytes.chunks(3) {
        let v = (0..3).fold(0u32, |v, i| v << 8 | u32::from(*chunk.get(i).unwrap_or(&0)));
        for i in 0..4 {
            out.push(if i <= chunk.len() { DIGITS[(v >> (18 - 6 * i)) as usize & 63] as char } else { '=' });
        }
    }
    out
}

fn is_vietnamese() -> bool {
    sys_locale::get_locale().is_some_and(|l| l.to_lowercase().starts_with("vi"))
}

/// Windows notifications for finished downloads and errors, also while the window is closed.
fn announce(app: AppHandle) {
    std::thread::spawn(move || {
        let mut last: Option<i64> = None; // None = do not repeat what an already running core has to say
        loop {
            std::thread::sleep(Duration::from_secs(3));
            let api = app.state::<State>().api.lock().unwrap().clone();
            let Ok(news) = api.get(&format!("/notices?after={}", last.unwrap_or(0))) else { continue };
            let newest = news["last"].as_i64().unwrap_or(0);
            let Some(before) = last.replace(newest) else { continue };
            if newest < before {
                last = Some(0); // the core is a new one and counts from the beginning
                continue;
            }
            let items = news["items"].as_array().cloned().unwrap_or_default();
            for (kind, title) in [
                ("finished", if is_vietnamese() { "Đã tải xong" } else { "Download finished" }),
                ("error", if is_vietnamese() { "Torrent gặp lỗi" } else { "A torrent has an error" }),
            ] {
                let names: Vec<&str> = items.iter().filter(|i| i["kind"] == kind).filter_map(|i| i["name"].as_str()).collect();
                if !names.is_empty() {
                    let more = if names.len() > 3 { format!("\n+ {}", names.len() - 3) } else { String::new() };
                    let body = names.iter().take(3).copied().collect::<Vec<_>>().join("\n") + &more;
                    let _ = app.notification().builder().title(title).body(body).show();
                }
            }
        }
    });
}

fn tray_menu(app: &AppHandle, update: Option<&str>) -> tauri::Result<Menu<tauri::Wry>> {
    let (open, quit) = if is_vietnamese() { ("Mở", "Thoát") } else { ("Open", "Quit") };
    let open = MenuItem::with_id(app, "open", open, true, None::<&str>)?;
    let quit = MenuItem::with_id(app, "quit", quit, true, None::<&str>)?;
    let Some(version) = update else { return Menu::with_items(app, &[&open, &quit]) };
    let text = if is_vietnamese() { format!("Cài bản {version}") } else { format!("Install version {version}") };
    let install = MenuItem::with_id(app, "update", text, true, None::<&str>)?;
    Menu::with_items(app, &[&open, &install, &quit])
}

fn build_tray_menu(app: &AppHandle, update: Option<&str>) -> tauri::Result<()> {
    if let Some(tray) = app.tray_by_id("main") {
        tray.set_menu(Some(tray_menu(app, update)?))?;
    }
    Ok(())
}

fn build_tray(app: &AppHandle) -> tauri::Result<()> {
    TrayIconBuilder::with_id("main")
        .icon(app.default_window_icon().expect("the bundle has an icon").clone())
        .tooltip(format!("Torrent Client {}", app.package_info().version))
        .menu(&tray_menu(app, None)?)
        .show_menu_on_left_click(false)
        .on_menu_event(|app, event| match event.id().as_ref() {
            "open" => show_window(app),
            "update" => start_update(app),
            "quit" => leave(app),
            _ => {}
        })
        .on_tray_icon_event(|tray, event| {
            if let TrayIconEvent::Click { button: MouseButton::Left, button_state: MouseButtonState::Up, .. } = event {
                show_window(tray.app_handle());
            }
        })
        .build(app)?;
    Ok(())
}

fn leave(app: &AppHandle) {
    let state = app.state::<State>();
    if state.quitting.swap(true, Ordering::SeqCst) {
        return;
    }
    if let Some(w) = app.get_webview_window("main") {
        let _ = w.close();
    }
    let app = app.clone();
    std::thread::spawn(move || {
        core::stop(&app.state::<State>().paths.data_dir);
        app.exit(0);
    });
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn base64_matches_known_values() {
        for (text, code) in [("", ""), ("f", "Zg=="), ("fo", "Zm8="), ("foo", "Zm9v"), ("foobar", "Zm9vYmFy")] {
            assert_eq!(base64(text.as_bytes()), code);
        }
        assert_eq!(base64(&[0xff, 0xfe, 0xfd]), "//79");
    }

    #[test]
    fn percent_decoding() {
        assert_eq!(percent_decode("C%3A%5CPhim%20%C4%91%E1%BB%8F"), "C:\\Phim đỏ");
        assert_eq!(percent_decode("100%"), "100%");
        assert_eq!(percent_decode("%zz%é"), "%zz%é");
    }
}
