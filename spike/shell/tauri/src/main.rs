// Minimal Tauri window: shell-tauri.exe <url> <user-data-dir>
#![windows_subsystem = "windows"]

fn main() {
    let mut args = std::env::args().skip(1);
    let url = args.next().expect("url").parse().expect("valid url");
    let data = args.next().expect("user data dir");
    tauri::Builder::default()
        .setup(move |app| {
            tauri::WebviewWindowBuilder::new(app, "main", tauri::WebviewUrl::External(url))
                .title("shell-tauri")
                .inner_size(1184.0, 761.0)
                .data_directory(data.into())
                .build()?;
            Ok(())
        })
        .run(tauri::generate_context!())
        .expect("tauri");
}
