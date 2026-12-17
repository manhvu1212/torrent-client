//! Starts, finds and stops torrent-core.

use std::{
    fs,
    io::{self, Read, Write},
    net::TcpStream,
    path::{Path, PathBuf},
    process::{Child, Command, Stdio},
    time::{Duration, Instant},
};

#[derive(Clone)]
pub struct Api {
    pub url: String,
    pub token: String,
}

impl Api {
    /// What a running core wrote to its data directory.
    fn read(data_dir: &Path) -> Option<Api> {
        let v: serde_json::Value = serde_json::from_slice(&fs::read(data_dir.join("api.json")).ok()?).ok()?;
        Some(Api { url: v["url"].as_str()?.into(), token: v["token"].as_str()?.into() })
    }

    /// Reads a JSON resource.
    pub fn get(&self, path: &str) -> io::Result<serde_json::Value> {
        let mut stream = self.send("GET", path)?;
        let mut answer = Vec::new();
        stream.read_to_end(&mut answer)?; // the core closes the connection after the answer
        let body = answer.windows(4).position(|w| w == b"\r\n\r\n").map(|i| &answer[i + 4..]);
        if !answer.starts_with(b"HTTP/1.1 200") {
            return Err(io::Error::other("the core refused a request"));
        }
        serde_json::from_slice(body.unwrap_or_default()).map_err(io::Error::other)
    }

    /// Sends a request without a body and returns the HTTP status.
    pub fn request(&self, method: &str, path: &str) -> io::Result<u16> {
        let mut head = [0; 12]; // "HTTP/1.1 200"
        self.send(method, path)?.read_exact(&mut head)?;
        std::str::from_utf8(&head[9..]).ok().and_then(|s| s.parse().ok()).ok_or_else(|| io::Error::other("not HTTP"))
    }

    fn send(&self, method: &str, path: &str) -> io::Result<TcpStream> {
        let host = self.url.trim_start_matches("http://");
        let address = host.parse().map_err(|_| io::Error::other("bad address in api.json"))?;
        let mut stream = TcpStream::connect_timeout(&address, Duration::from_secs(2))?;
        stream.set_read_timeout(Some(Duration::from_secs(10)))?;
        write!(
            stream,
            "{method} /api/v1{path} HTTP/1.1\r\nHost: {host}\r\nAuthorization: Bearer {}\r\nContent-Length: 0\r\nConnection: close\r\n\r\n",
            self.token
        )?;
        Ok(stream)
    }

    fn is_alive(&self) -> bool {
        matches!(self.request("GET", "/status"), Ok(200))
    }
}

pub struct Paths {
    pub program: PathBuf,
    pub web_root: PathBuf,
    pub data_dir: PathBuf,
    pub download_dir: PathBuf,
}

/// Connects to the core that already uses the data directory, or starts one. The child is None when it was running.
pub fn start(paths: &Paths) -> io::Result<(Api, Option<Child>)> {
    fs::create_dir_all(&paths.data_dir)?;
    if let Some(api) = Api::read(&paths.data_dir).filter(Api::is_alive) {
        return Ok((api, None));
    }
    let _ = fs::remove_file(paths.data_dir.join("api.json"));

    let log = paths.data_dir.join("core.log");
    if fs::metadata(&log).is_ok_and(|m| m.len() > 5_000_000) {
        let _ = fs::rename(&log, paths.data_dir.join("core.old.log"));
    }
    let mut command = Command::new(&paths.program);
    command
        .arg("--data-dir").arg(&paths.data_dir)
        .arg("--download-dir").arg(&paths.download_dir)
        .arg("--web-root").arg(&paths.web_root)
        .args(["--listen", "127.0.0.1:0"])
        .stdin(Stdio::null())
        .stdout(Stdio::null())
        .stderr(fs::OpenOptions::new().create(true).append(true).open(&log)?);
    #[cfg(windows)]
    std::os::windows::process::CommandExt::creation_flags(&mut command, 0x0800_0000); // CREATE_NO_WINDOW
    let mut child = command.spawn()?;

    let deadline = Instant::now() + Duration::from_secs(60);
    while Instant::now() < deadline {
        if let Some(api) = Api::read(&paths.data_dir) {
            return Ok((api, Some(child)));
        }
        if let Some(status) = child.try_wait()? {
            let text = fs::read_to_string(&log).unwrap_or_default();
            let last = text.lines().last().unwrap_or_default();
            return Err(io::Error::other(format!("torrent-core stopped ({status})\n{last}")));
        }
        std::thread::sleep(Duration::from_millis(30));
    }
    let _ = child.kill();
    Err(io::Error::other("torrent-core did not become ready"))
}

/// Asks the core of this data directory to save everything, and waits until it has. Does nothing when none is running.
pub fn stop(data_dir: &Path) {
    let Some(api) = Api::read(data_dir) else { return };
    if api.request("POST", "/shutdown").is_err() {
        return;
    }
    // Removing this file is the last thing the core does.
    let deadline = Instant::now() + Duration::from_secs(40);
    while data_dir.join("api.json").exists() && Instant::now() < deadline {
        std::thread::sleep(Duration::from_millis(50));
    }
}
