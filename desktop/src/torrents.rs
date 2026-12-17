//! Finds torrent files in a folder.

use std::{
    fs,
    path::{Path, PathBuf},
};

const LARGEST: u64 = 24 << 20; // what the core accepts as base64

#[derive(Debug, PartialEq)]
pub struct Found {
    pub path: PathBuf,
    pub name: String,
    /// Where it is below the folder that was searched, with "/"; empty = directly in it.
    pub folder: String,
}

/// All torrent files in the folder and its subfolders, sorted. Links to other folders are not followed.
pub fn below(root: &Path) -> Vec<Found> {
    let mut found = Vec::new();
    visit(root, &mut Vec::new(), &mut found);
    found
}

fn visit(folder: &Path, above: &mut Vec<String>, found: &mut Vec<Found>) {
    let Ok(entries) = fs::read_dir(folder) else { return };
    let mut entries: Vec<_> = entries.flatten().collect();
    entries.sort_by_key(|e| e.file_name().to_string_lossy().to_lowercase());
    let mut folders = Vec::new();
    for e in entries {
        let Ok(kind) = e.file_type() else { continue };
        let name = e.file_name().to_string_lossy().into_owned();
        if kind.is_dir() {
            folders.push((e.path(), name));
        } else if name.to_lowercase().ends_with(".torrent") && fs::metadata(e.path()).is_ok_and(|m| m.is_file() && m.len() <= LARGEST) {
            found.push(Found { path: e.path(), name, folder: above.join("/") });
        }
    }
    for (path, name) in folders {
        above.push(name);
        visit(&path, above, found);
        above.pop();
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn finds_torrents_in_subfolders() {
        let root = std::env::temp_dir().join(format!("tc-torrents-{}", std::process::id()));
        fs::create_dir_all(root.join("phim/hài")).unwrap();
        for f in ["b.torrent", "A.TORRENT", "x.txt", "phim/c.torrent", "phim/hài/đ.torrent"] {
            fs::write(root.join(f), "").unwrap();
        }
        let list: Vec<_> = below(&root).into_iter().map(|f| (f.folder, f.name)).collect();
        let want = [("", "A.TORRENT"), ("", "b.torrent"), ("phim", "c.torrent"), ("phim/hài", "đ.torrent")];
        assert_eq!(list, want.map(|(a, b)| (a.to_string(), b.to_string())));
        assert_eq!(below(&root.join("nothing")), []);
        fs::remove_dir_all(&root).unwrap();
    }
}
