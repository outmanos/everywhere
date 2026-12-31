//! File download for the HTTP page and the ETP server (`http-allow-file-download`, `etp-allow-file-download`).
//!
//! Only a backend that runs as the user offers it: on Windows the window's own backend, which can read only what the
//! user can. The Linux service reads files as a privileged account and never sends their bytes (decisions 0002 and
//! 0007), so the setting is refused there. A file is sent only when the index lists it at that exact path and it is a
//! file on the disk now.

use std::path::PathBuf;

use everywhere_core::proto::{FRESH, Request, Response};

use crate::http::Answer;

/// Whether this build may send files at all: only the per-user backend (Windows).
pub(crate) const OFFERED: bool = cfg!(windows);

/// Why the setting is refused where it is not offered.
pub(crate) const NOT_OFFERED: &str =
    "file download is offered only by a backend that runs as the user, never by the service";

/// The file at `path` (`C:\folder\name`, `C:/folder/name` or with a leading `/`), when the index lists it there and
/// it is a file now: what may be sent.
pub(crate) fn indexed_file(answer: &mut Answer, path: &str) -> Option<PathBuf> {
    if !OFFERED {
        return None;
    }
    let path = path.trim_start_matches('/').replace('/', "\\");
    let bytes = path.as_bytes();
    // A full path on a drive, nothing relative, no stream names, nothing that a search term would read as syntax.
    if bytes.len() < 4
        || !bytes[0].is_ascii_alphabetic()
        || &bytes[1..3] != b":\\"
        || path[2..].contains(':')
        || path.contains(['"', '<', '>', '|', '*', '?'])
        || path.split('\\').skip(1).any(|part| part.is_empty() || part == "." || part == "..")
    {
        return None;
    }
    let (folder, name) = path.rsplit_once('\\')?;
    let folder = if folder.len() == 2 { format!("{folder}\\") } else { folder.to_owned() };
    let request = Request::Search {
        query: format!("parent:\"{folder}\" wfn:\"{name}\""),
        flags: FRESH,
        sort: everywhere_core::SortKey::Name.code(),
        utc_offset: 0,
        offset: 0,
        limit: 64,
        match_options: 0,
    };
    let Response::Results { rows, .. } = answer(request) else { return None };
    let wanted = path.to_lowercase();
    let listed = rows.iter().any(|row| {
        row.flags & everywhere_core::FLAG_DIR == 0
            && String::from_utf8_lossy(&row.path).replace('/', "\\").to_lowercase() == wanted
    });
    let file = PathBuf::from(&path);
    (listed && std::fs::symlink_metadata(&file).is_ok_and(|m| m.is_file())).then_some(file)
}

#[cfg(all(test, windows))]
mod tests {
    use super::*;
    use everywhere_core::proto::Row;

    fn row(path: &str, dir: bool) -> Row {
        Row {
            path: path.as_bytes().to_vec(),
            size: 0,
            mtime: 0,
            created: 0,
            accessed: 0,
            changed: 0,
            recent: 0,
            attrs: 0,
            props: None,
            flags: if dir { everywhere_core::FLAG_DIR } else { 0 },
        }
    }

    #[test]
    fn only_a_file_the_index_lists_at_that_path_is_sent() {
        let dir = std::env::temp_dir().join(format!("everywhere-download-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        std::fs::write(dir.join("a.txt"), b"hello").unwrap();
        std::fs::write(dir.join("unlisted.txt"), b"x").unwrap();
        let listed = dir.join("a.txt").to_string_lossy().into_owned();
        let folder = dir.to_string_lossy().into_owned();
        let asked = std::sync::Arc::new(std::sync::Mutex::new(Vec::new()));
        let seen = asked.clone();
        let (listed_row, folder_row) = (listed.clone(), folder.clone());
        let mut answer: Box<Answer> = Box::new(move |request| {
            if let Request::Search { query, .. } = &request {
                seen.lock().unwrap().push(query.clone());
            }
            Response::Results {
                total: 2,
                version: 0,
                selection: Vec::new(),
                rows: vec![row(&listed_row.replace('\\', "/"), false), row(&folder_row, true)],
            }
        });
        assert_eq!(indexed_file(&mut *answer, &listed), Some(PathBuf::from(&listed)));
        assert!(asked.lock().unwrap()[0].starts_with("parent:\""), "{:?}", asked.lock().unwrap());
        // The URL's way of writing it.
        assert_eq!(
            indexed_file(&mut *answer, &format!("/{}", listed.replace('\\', "/"))),
            Some(PathBuf::from(&listed))
        );
        // Not listed, a folder, relative, climbing out, a stream, or syntax: nothing.
        for bad in [
            dir.join("unlisted.txt").to_string_lossy().into_owned(),
            folder.clone(),
            "a.txt".to_owned(),
            format!("{folder}\\..\\a.txt"),
            format!("{listed}:secret"),
            format!("{folder}\\a*.txt"),
            "C:".to_owned(),
        ] {
            assert_eq!(indexed_file(&mut *answer, &bad), None, "{bad}");
        }
        std::fs::remove_dir_all(&dir).unwrap();
    }
}
