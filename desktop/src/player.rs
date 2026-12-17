//! Finds and starts the media player of the user.

use std::{
    ffi::OsString,
    fs, io,
    path::{Path, PathBuf},
    process::{Command, Stdio},
};

const FILE: &str = "player.txt";

/// The program that the user picked, while it exists.
pub fn chosen(data_dir: &Path) -> Option<PathBuf> {
    let path = PathBuf::from(fs::read_to_string(data_dir.join(FILE)).ok()?.trim());
    (path.is_absolute() && path.is_file()).then_some(path)
}

pub fn choose(data_dir: &Path, program: &Path) -> io::Result<()> {
    let text = program.to_str().ok_or_else(|| io::Error::other("this path cannot be saved"))?;
    fs::write(data_dir.join(FILE), text)
}

/// The chosen player, otherwise VLC or mpv where they are usually installed.
pub fn find(data_dir: &Path) -> Option<PathBuf> {
    chosen(data_dir).or_else(|| candidates().into_iter().find(|p| p.is_file()))
}

fn candidates() -> Vec<PathBuf> {
    let mut list = Vec::new();
    let mut add = |base: Option<OsString>, rest: &str| list.extend(base.map(|b| Path::new(&b).join(rest)));
    if cfg!(windows) {
        for base in ["ProgramW6432", "ProgramFiles", "ProgramFiles(x86)"] {
            add(std::env::var_os(base), r"VideoLAN\VLC\vlc.exe");
            add(std::env::var_os(base), r"mpv\mpv.exe");
            add(std::env::var_os(base), r"MPC-HC\mpc-hc64.exe");
        }
        add(std::env::var_os("LOCALAPPDATA"), r"Programs\mpv\mpv.exe");
        add(std::env::var_os("USERPROFILE"), r"scoop\apps\mpv\current\mpv.exe");
    }
    for folder in std::env::split_paths(&std::env::var_os("PATH").unwrap_or_default()).filter(|p| p.is_absolute()) {
        for name in if cfg!(windows) { ["vlc.exe", "mpv.exe"] } else { ["vlc", "mpv"] } {
            list.push(folder.join(name));
        }
    }
    list
}

/// `address` must begin with http, so that the player cannot take it for an option.
pub fn start(program: &Path, address: &str) -> io::Result<()> {
    Command::new(program).arg(address).stdin(Stdio::null()).stdout(Stdio::null()).stderr(Stdio::null()).spawn().map(|_| ())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_chosen_player_is_remembered_while_it_exists() {
        let dir = std::env::temp_dir().join(format!("tc-player-{}", std::process::id()));
        fs::create_dir_all(&dir).unwrap();
        let program = dir.join("phát nhạc.exe");
        assert_eq!(chosen(&dir), None);
        choose(&dir, &program).unwrap();
        assert_eq!(chosen(&dir), None);
        fs::write(&program, "").unwrap();
        assert_eq!(find(&dir), Some(program));
        fs::write(dir.join(FILE), "relative.exe").unwrap();
        assert_eq!(chosen(&dir), None);
        fs::remove_dir_all(&dir).unwrap();
    }
}
