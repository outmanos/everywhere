//! The file an export is written to. It is written beside the one that is there and takes its place when it is whole, so a full
//! disk or Ctrl+C leaves the old one, not half of a new one.

use std::fs::{File, Metadata};
use std::io;
use std::path::{Path, PathBuf};
use std::sync::{Mutex, PoisonError};

/// What is being written, and the file it becomes.
static UNDER_WAY: Mutex<Option<(PathBuf, PathBuf)>> = Mutex::new(None);

/// Opens the file to write an export for `path` to. `finish` puts it there.
pub fn create(path: &Path) -> io::Result<File> {
    let there = std::fs::symlink_metadata(path);
    let beside = match &there {
        Ok(there) => can_be_replaced(there),
        Err(error) => error.kind() == io::ErrorKind::NotFound,
    };
    if beside && let Some(name) = path.file_name() {
        let mut hidden = std::ffi::OsString::from(".");
        hidden.push(name);
        hidden.push(format!(".{}", std::process::id()));
        let part = path.with_file_name(hidden);
        if let Ok(file) = File::options().write(true).create_new(true).open(&part) {
            let same = there.map_or(Ok(()), |there| file.set_permissions(there.permissions()));
            *UNDER_WAY.lock().unwrap_or_else(PoisonError::into_inner) = Some((part, path.to_owned()));
            if same.is_ok() {
                remove_when_ended();
                return Ok(file);
            }
            let _ = finish(false);
        }
    }
    // A device, a pipe, a link, somebody else's file, or a folder nothing can be put in: written as it is.
    File::create(path)
}

/// A file of this account that has no other name.
#[cfg(unix)]
fn can_be_replaced(there: &Metadata) -> bool {
    use std::os::unix::fs::MetadataExt as _;
    let own = std::fs::metadata("/proc/self").is_ok_and(|own| own.uid() == there.uid());
    there.is_file() && there.nlink() == 1 && own && there.mode() & 0o200 != 0
}

#[cfg(not(unix))]
fn can_be_replaced(there: &Metadata) -> bool {
    there.is_file() && !there.permissions().readonly()
}

/// Puts what was written in its place when it is `whole`, or takes it away.
pub fn finish(whole: bool) -> io::Result<()> {
    let mut under_way = UNDER_WAY.lock().unwrap_or_else(PoisonError::into_inner);
    let Some((part, path)) = under_way.take() else { return Ok(()) };
    let placed = if whole { std::fs::rename(&part, &path) } else { Ok(()) };
    if !whole || placed.is_err() {
        let _ = std::fs::remove_file(&part);
    }
    placed
}

/// Ctrl+C and the like take away what was written so far.
fn remove_when_ended() {
    #[cfg(target_os = "linux")]
    if everywhere_sys::block_termination_signals().is_ok() {
        std::thread::spawn(|| {
            if everywhere_sys::wait_for_termination().is_ok() {
                let _ = finish(false);
                std::process::exit(130);
            }
        });
    }
}
