//! Signed updates from the releases of the GitHub repository. Only in builds made by release.mjs: they carry the public
//! key and the address in their configuration (TC_UPDATES is set while they are compiled). Other builds never ask.

use std::{io::Write, sync::Mutex, time::Duration};
use tauri::{AppHandle, Manager};
use tauri_plugin_updater::{Update, UpdaterExt};

pub const ENABLED: bool = option_env!("TC_UPDATES").is_some();

/// The shell has no console. What happens with updates is written to shell.log beside core.log.
pub fn note(app: &AppHandle, text: &str) {
    let Some(dir) = crate::data_dir() else { return };
    if let Ok(mut f) = std::fs::OpenOptions::new().create(true).append(true).open(dir.join("shell.log")) {
        let now = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map(|d| d.as_secs()).unwrap_or(0);
        let _ = writeln!(f, "{now} {} {text}", app.package_info().version);
    }
}

#[derive(Default)]
pub struct Pending(pub Mutex<Option<Update>>);

/// Asks a minute after the start and then every six hours. `found` gets the new version and its notes.
pub fn watch(app: AppHandle, found: impl Fn(&AppHandle, &str, &str) + Send + 'static) {
    if !ENABLED {
        return;
    }
    app.manage(Pending::default());
    tauri::async_runtime::spawn(async move {
        tokio_sleep(Duration::from_secs(60)).await;
        loop {
            match app.updater().map(|u| async move { u.check().await }) {
                Ok(check) => match check.await {
                    Ok(Some(update)) => {
                        let (version, notes) = (update.version.clone(), update.body.clone().unwrap_or_default());
                        note(&app, &format!("update {version} found"));
                        let known = app.state::<Pending>().0.lock().unwrap().replace(update).map(|u| u.version);
                        if known.as_deref() != Some(version.as_str()) {
                            found(&app, &version, &notes);
                        }
                    }
                    Ok(None) => note(&app, "no update"),
                    Err(e) => note(&app, &format!("update check failed: {e}")),
                },
                Err(e) => note(&app, &format!("updater: {e}")),
            }
            tokio_sleep(Duration::from_secs(6 * 3600)).await;
        }
    });
}

/// The version that is waiting, if any.
pub fn waiting(app: &AppHandle) -> Option<String> {
    app.try_state::<Pending>()?.0.lock().unwrap().as_ref().map(|u| u.version.clone())
}

/// Downloads, checks the signature and starts the installer, which ends this application and starts the new one.
/// `before` runs once the download is complete and checked, to save the state of the core.
pub async fn install(app: &AppHandle, progress: impl Fn(u64, Option<u64>) + Send + 'static, before: impl FnOnce()) -> Result<(), String> {
    let update = app.try_state::<Pending>().and_then(|p| p.0.lock().unwrap().clone()).ok_or("there is no update")?;
    note(app, &format!("downloading {}", update.version));
    let mut received = 0u64;
    let bytes = update
        .download(move |chunk, total| {
            received += chunk as u64;
            progress(received, total);
        }, || {})
        .await
        .map_err(|e| { note(app, &format!("download failed: {e}")); e.to_string() })?;
    note(app, "signature is right, saving the state of the core");
    before();
    note(app, "starting the installer");
    update.install(bytes).map_err(|e| { note(app, &format!("install failed: {e}")); e.to_string() })
}

async fn tokio_sleep(d: Duration) {
    let (tx, rx) = std::sync::mpsc::channel::<()>();
    std::thread::spawn(move || {
        std::thread::sleep(d);
        let _ = tx.send(());
    });
    let _ = tauri::async_runtime::spawn_blocking(move || rx.recv()).await;
}
