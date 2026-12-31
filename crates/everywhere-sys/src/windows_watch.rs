//! Recursive change notifications from `ReadDirectoryChangesW`, for one directory tree.

use std::ffi::c_void;
use std::io;
use std::mem::size_of;
use std::os::windows::ffi::{OsStrExt, OsStringExt};
use std::os::windows::io::{AsRawHandle, FromRawHandle, OwnedHandle, RawHandle};
use std::path::{Path, PathBuf};

const FILE_LIST_DIRECTORY: u32 = 0x0001;
const FILE_SHARE_READ: u32 = 0x0000_0001;
const FILE_SHARE_WRITE: u32 = 0x0000_0002;
const FILE_SHARE_DELETE: u32 = 0x0000_0004;
const OPEN_EXISTING: u32 = 3;
const FILE_FLAG_BACKUP_SEMANTICS: u32 = 0x0200_0000;
const FILE_NOTIFY_CHANGE_FILE_NAME: u32 = 0x0000_0001;
const FILE_NOTIFY_CHANGE_DIR_NAME: u32 = 0x0000_0002;
const FILE_NOTIFY_CHANGE_ATTRIBUTES: u32 = 0x0000_0004;
const FILE_NOTIFY_CHANGE_SIZE: u32 = 0x0000_0008;
const FILE_NOTIFY_CHANGE_LAST_WRITE: u32 = 0x0000_0010;
const FILE_NOTIFY_CHANGE_CREATION: u32 = 0x0000_0040;
const FILTER: u32 = FILE_NOTIFY_CHANGE_FILE_NAME
    | FILE_NOTIFY_CHANGE_DIR_NAME
    | FILE_NOTIFY_CHANGE_ATTRIBUTES
    | FILE_NOTIFY_CHANGE_SIZE
    | FILE_NOTIFY_CHANGE_LAST_WRITE
    | FILE_NOTIFY_CHANGE_CREATION;
const INVALID_HANDLE_VALUE: RawHandle = -1isize as RawHandle;
/// The kernel needs room for its records; 64 KiB holds several hundred changes.
const BUFFER_BYTES: usize = 64 * 1024;

/// `FILE_ACTION_ADDED`: something came into being under the root.
pub const ADDED: u32 = 1;
/// `FILE_ACTION_REMOVED`: something is gone.
pub const REMOVED: u32 = 2;
/// `FILE_ACTION_MODIFIED`: contents, times, size or attributes changed.
pub const MODIFIED: u32 = 3;
/// `FILE_ACTION_RENAMED_OLD_NAME`: the name something had (it is gone there now).
pub const RENAMED_FROM: u32 = 4;
/// `FILE_ACTION_RENAMED_NEW_NAME`: the name something has now.
pub const RENAMED_TO: u32 = 5;

#[link(name = "kernel32")]
unsafe extern "system" {
    fn CreateFileW(
        file_name: *const u16,
        desired_access: u32,
        share_mode: u32,
        security_attributes: *const c_void,
        creation_disposition: u32,
        flags_and_attributes: u32,
        template_file: RawHandle,
    ) -> RawHandle;
    fn ReadDirectoryChangesW(
        directory: RawHandle,
        buffer: *mut c_void,
        buffer_length: u32,
        watch_subtree: i32,
        filter: u32,
        bytes_returned: *mut u32,
        overlapped: *mut c_void,
        completion_routine: *mut c_void,
    ) -> i32;
}

/// One open, recursive watch on a directory tree. Dropping it stops the watch.
#[derive(Debug)]
pub struct RecursiveWatch {
    handle: OwnedHandle,
    root: PathBuf,
    buffer: usize,
}

impl RecursiveWatch {
    /// Opens a watch on `root` and everything below it. Needs the right to list the directory.
    pub fn new(root: &Path) -> io::Result<Self> {
        Self::with_buffer(root, BUFFER_BYTES)
    }

    /// The same with a change buffer of `bytes` (Everything's Buffer size): more changes fit between two reads before
    /// the buffer is full and the tree must be read again. Rounded up to a multiple of 8, at least 4 KiB.
    pub fn with_buffer(root: &Path, bytes: usize) -> io::Result<Self> {
        let buffer = bytes.clamp(4096, 64 << 20).next_multiple_of(8);
        let mut wide: Vec<u16> = root.as_os_str().encode_wide().collect();
        wide.push(0);
        // SAFETY: `wide` is a NUL-terminated UTF-16 path that outlives the call; the security pointer
        // and template handle are null, which CreateFileW allows for a directory with backup semantics.
        let handle = unsafe {
            CreateFileW(
                wide.as_ptr(),
                FILE_LIST_DIRECTORY,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                std::ptr::null(),
                OPEN_EXISTING,
                FILE_FLAG_BACKUP_SEMANTICS,
                INVALID_HANDLE_VALUE,
            )
        };
        if handle == INVALID_HANDLE_VALUE {
            return Err(io::Error::last_os_error());
        }
        // SAFETY: the handle came from CreateFileW and nothing else owns it.
        let handle = unsafe { OwnedHandle::from_raw_handle(handle) };
        Ok(Self { handle, root: root.to_path_buf(), buffer })
    }

    /// Blocks until something under the root changes, then answers the `(FILE_ACTION_*, path)`
    /// pairs the system reported. An empty answer means the kernel's buffer overflowed and the tree
    /// must be read again; the watch keeps working.
    pub fn next(&self) -> io::Result<Vec<(u32, PathBuf)>> {
        // `ReadDirectoryChangesW` wants a DWORD-aligned buffer; a `Vec<u64>` is.
        let mut buffer = vec![0u64; self.buffer / size_of::<u64>()];
        let mut returned = 0u32;
        // SAFETY: the handle stays open for the call; `buffer` is valid for `self.buffer` bytes and
        // aligned; both out pointers are valid; no overlapped I/O or completion routine is used.
        let ok = unsafe {
            ReadDirectoryChangesW(
                self.handle.as_raw_handle(),
                buffer.as_mut_ptr().cast(),
                self.buffer as u32,
                1,
                FILTER,
                &mut returned,
                std::ptr::null_mut(),
                std::ptr::null_mut(),
            )
        };
        if ok == 0 {
            return Err(io::Error::last_os_error());
        }
        if returned == 0 {
            return Ok(Vec::new());
        }
        let mut changes = Vec::new();
        // SAFETY: the call wrote `returned` bytes into `buffer`; the records are laid out as
        // FILE_NOTIFY_INFORMATION (next offset, action, name length in bytes, UTF-16 name), which is
        // read below within those bounds.
        let bytes = unsafe { std::slice::from_raw_parts(buffer.as_ptr().cast::<u8>(), returned as usize) };
        let mut offset = 0;
        while offset + 12 <= bytes.len() {
            let record = &bytes[offset..];
            let next = u32::from_ne_bytes([record[0], record[1], record[2], record[3]]) as usize;
            let action = u32::from_ne_bytes([record[4], record[5], record[6], record[7]]);
            let name_length = u32::from_ne_bytes([record[8], record[9], record[10], record[11]]) as usize;
            if !name_length.is_multiple_of(2) || 12 + name_length > record.len() {
                break;
            }
            let name: Vec<u16> = record[12..12 + name_length]
                .as_chunks::<2>()
                .0
                .iter()
                .map(|pair| u16::from_ne_bytes(*pair))
                .collect();
            if !name.is_empty() {
                changes.push((action, self.root.join(std::ffi::OsString::from_wide(&name))));
            }
            if next == 0 {
                break;
            }
            offset = offset.checked_add(next).unwrap_or(bytes.len());
        }
        Ok(changes)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::time::Duration;

    fn unique(name: &str) -> PathBuf {
        std::env::temp_dir().join(format!("everywhere-watch-{}-{name}", std::process::id()))
    }

    #[test]
    fn a_new_file_and_its_folder_are_reported() {
        let root = unique("new");
        let _ = std::fs::remove_dir_all(&root);
        std::fs::create_dir_all(&root).unwrap();
        let watch = RecursiveWatch::new(&root).unwrap();
        let (sender, receiver) = std::sync::mpsc::channel();
        std::thread::spawn(move || {
            let batch = watch.next();
            let _ = sender.send(batch);
        });
        // Give the watch a moment to be reading, then change something.
        std::thread::sleep(Duration::from_millis(150));
        std::fs::create_dir(root.join("folder")).unwrap();
        std::fs::write(root.join("folder").join("new.txt"), b"x").unwrap();
        let batch =
            receiver.recv_timeout(Duration::from_secs(10)).expect("a notification").expect("no error");
        std::fs::remove_dir_all(&root).unwrap();
        assert!(
            batch.iter().any(|(_, path)| path.ends_with("folder") || path.ends_with("new.txt")),
            "the batch names what changed: {batch:?}"
        );
        assert!(batch.iter().all(|(action, _)| (1..=5).contains(action)));
    }
}
