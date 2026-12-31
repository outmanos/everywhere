//! Private protocol between a standard user's search backend and the Windows indexer.

use std::ffi::OsString;
use std::fs::File;
use std::io::{self, Read, Write};
use std::os::windows::ffi::{OsStrExt, OsStringExt};
use std::path::{Component, Path, PathBuf, Prefix};
use std::sync::Arc;
use std::sync::atomic::{AtomicBool, Ordering};
use std::time::{Duration, Instant};

use everywhere_core::{Index, IndexBuilder, NO_PARENT, WalkOptions, walk_current_thread};
use everywhere_sys::{
    LocalPipe, as_pipe_client, fixed_ntfs_roots, index_service_pid, index_service_stopping,
    open_index_broker, process_is_elevated, run_index_service, set_pipe_nonblocking,
};

const SERVICE_PIPE: &str = "everywhere-index-service-v1";
const MAX_PATH_BYTES: usize = 65534;
const MAX_ERROR_BYTES: usize = 4096;
const MAX_INDEX_BYTES: u64 = 512 * 1024 * 1024;

pub(crate) enum Source {
    Folder,
    Administrator,
    Service,
    Helper { name: String, pid: u32, connection: Option<File> },
}

impl Source {
    pub(crate) fn scan(&mut self, folder: Option<&Path>) -> io::Result<Index> {
        match self {
            Self::Folder => scan(folder, everywhere_core::walk, u64::MAX),
            Self::Administrator => scan(folder, everywhere_core::walk, u64::MAX),
            Self::Service => {
                // The service reads one tree at a time and turns the others away; a second window (or the tray app)
                // starting at the same moment waits for its turn instead of showing an empty index.
                let start = Instant::now();
                loop {
                    let pipe = open_broker(SERVICE_PIPE, index_service_pid()?, Duration::from_secs(2));
                    match pipe.and_then(|mut pipe| fetch(&mut pipe, folder)) {
                        Err(error) if error.to_string() == SERVICE_BUSY && start.elapsed() < SERVICE_WAIT => {
                            std::thread::sleep(Duration::from_secs(1));
                        }
                        result => return result,
                    }
                }
            }
            Self::Helper { name, pid, connection } => {
                if connection.is_none() {
                    *connection = Some(open_broker(name, *pid, Duration::from_secs(15))?);
                }
                fetch(connection.as_mut().unwrap(), folder)
            }
        }
    }
}

type Walk = fn(&Path, &WalkOptions) -> io::Result<(Index, everywhere_core::WalkStats)>;

fn scan_root(root: &Path, walk: Walk) -> io::Result<Index> {
    // Check that the root can be listed. The walker can skip unreadable descendants.
    std::fs::read_dir(root)?;
    walk(root, &WalkOptions::default()).map(|(index, _)| index)
}

fn scan_broker_root(root: &Path, options: &WalkOptions) -> io::Result<(Index, everywhere_core::WalkStats)> {
    walk_current_thread(root, options, MAX_INDEX_BYTES)
}

fn scan(folder: Option<&Path>, walk: Walk, max_bytes: u64) -> io::Result<Index> {
    if let Some(root) = folder {
        return scan_root(root, walk)
            .map_err(|error| io::Error::other(format!("Cannot index {}: {error}", root.display())));
    }
    let mut roots = fixed_ntfs_roots()?.into_iter();
    let Some(first) = roots.next() else {
        return Err(io::Error::other(
            "No fixed NTFS drives found. Choose an indexed folder from the Index menu.",
        ));
    };
    if roots.len() == 0 {
        return scan_root(&first, walk);
    }
    let mut parts = Vec::new();
    let mut bytes = 0u64;
    for root in std::iter::once(first).chain(roots) {
        let index = match scan_root(&root, walk) {
            Ok(index) => index,
            Err(error) if error.kind() == io::ErrorKind::PermissionDenied => continue,
            Err(error) => return Err(error),
        };
        bytes = bytes.saturating_add(index.index_bytes());
        if bytes > max_bytes {
            return Err(io::Error::other("The index is too large. Choose a smaller indexed folder."));
        }
        parts.push(index);
    }
    combine(parts)
}

/// One index of several: each part's roots stay roots, side by side.
pub(crate) fn combine(parts: Vec<Index>) -> io::Result<Index> {
    let mut combined = IndexBuilder::new();
    for index in &parts {
        let base = combined.len() as u32;
        for id in 0..index.len() as u32 {
            let (size, mtime) = index.stored_size_mtime(id);
            combined
                .push_full(
                    index.name(id),
                    index.parent(id).map_or(NO_PARENT, |parent| parent + base),
                    size,
                    mtime,
                    index.flags(id),
                    index.perm(id),
                    index.stamps(id),
                )
                .map_err(io::Error::other)?;
        }
    }
    Ok(combined.build())
}

/// A folder of Options > Indexes > Folders, read as the window's backend reads the chosen folder.
pub(crate) fn scan_folder(root: &Path) -> io::Result<Index> {
    scan_root(root, everywhere_core::walk)
}

fn open_broker(name: &str, pid: u32, timeout: Duration) -> io::Result<File> {
    let start = Instant::now();
    loop {
        match open_index_broker(name, pid) {
            Ok(pipe) => return Ok(pipe),
            Err(error) if matches!(error.raw_os_error(), Some(2 | 231)) && start.elapsed() < timeout => {
                std::thread::sleep(Duration::from_millis(50));
            }
            Err(error) => {
                return Err(io::Error::other(format!(
                    "Could not connect to the Everywhere indexer: {error}"
                )));
            }
        }
    }
}

/// What the service answers while it reads a tree for another client.
const SERVICE_BUSY: &str = "The Everywhere Service is indexing another folder. Retry from the Index menu.";
/// How long a client waits for its turn: a whole drive takes the service well under a minute.
const SERVICE_WAIT: Duration = Duration::from_secs(300);

fn fetch(pipe: &mut File, folder: Option<&Path>) -> io::Result<Index> {
    let path: Vec<u8> = folder
        .into_iter()
        .flat_map(|path| path.as_os_str().encode_wide())
        .flat_map(u16::to_le_bytes)
        .collect();
    if path.len() > MAX_PATH_BYTES {
        return Err(io::Error::new(io::ErrorKind::InvalidInput, "indexed folder path is too long"));
    }
    let mut request = Vec::with_capacity(4 + path.len());
    request.extend_from_slice(&(path.len() as u32).to_le_bytes());
    request.extend_from_slice(&path);
    pipe.write_all(&request)?;
    let size = read_size(pipe)?;
    if size == 0 {
        let size = read_size(pipe)?;
        if size > MAX_ERROR_BYTES as u64 {
            return Err(io::Error::new(io::ErrorKind::InvalidData, "invalid indexer error length"));
        }
        let mut message = vec![0; size as usize];
        pipe.read_exact(&mut message)?;
        return Err(io::Error::other(String::from_utf8_lossy(&message).into_owned()));
    }
    if size > MAX_INDEX_BYTES {
        return Err(io::Error::new(io::ErrorKind::InvalidData, "indexer snapshot is too large"));
    }
    Index::read_index(pipe.take(size), size)
}

/// The first word of a request for a journal's recent changes, in place of a folder path's length (none is this long):
/// then the drive letter (one byte) and the most records wanted (four).
const RECENT_REQUEST: u32 = u32::MAX;
const MAX_RECENT: u32 = 100_000;
const MAX_RECENT_BYTES: u64 = 64 * 1024 * 1024;

/// The recent changes the service reads from `volume`'s USN journal (`X:`): those in folders this user can list.
pub(crate) fn service_recent_changes(volume: &Path, max: usize) -> io::Result<Vec<crate::usn::RecentChange>> {
    fetch_recent(&mut open_broker(SERVICE_PIPE, index_service_pid()?, Duration::from_secs(2))?, volume, max)
}

fn fetch_recent(pipe: &mut File, volume: &Path, max: usize) -> io::Result<Vec<crate::usn::RecentChange>> {
    let letter = volume
        .to_string_lossy()
        .bytes()
        .next()
        .filter(u8::is_ascii_alphabetic)
        .ok_or_else(|| io::Error::new(io::ErrorKind::InvalidInput, "expected a volume such as C:"))?;
    let mut request = RECENT_REQUEST.to_le_bytes().to_vec();
    request.push(letter.to_ascii_uppercase());
    request.extend_from_slice(&(max.min(MAX_RECENT as usize) as u32).to_le_bytes());
    pipe.write_all(&request)?;
    let size = read_size(pipe)?;
    if size == 0 {
        let size = read_size(pipe)?;
        if size > MAX_ERROR_BYTES as u64 {
            return Err(io::Error::new(io::ErrorKind::InvalidData, "invalid indexer error length"));
        }
        let mut message = vec![0; size as usize];
        pipe.read_exact(&mut message)?;
        // No message: the journal holds nothing this user may see.
        if message.is_empty() {
            return Ok(Vec::new());
        }
        return Err(io::Error::other(String::from_utf8_lossy(&message).into_owned()));
    }
    if size > MAX_RECENT_BYTES {
        return Err(io::Error::new(io::ErrorKind::InvalidData, "too many recent changes"));
    }
    let mut body = vec![0; size as usize];
    pipe.read_exact(&mut body)?;
    decode_recent(&body)
}

/// A request to follow a volume's USN journal, in place of a folder path's length: then the drive letter (one byte), the
/// journal id the client follows (eight), the record number to read from (eight) and the most records to read (four;
/// none asks only for the journal's state).
const JOURNAL_REQUEST: u32 = u32::MAX - 1;
const MAX_JOURNAL_RECORDS: u32 = 50_000;

/// A batch of a journal as a client applies it: the journal's state, the paths changed (whether each may be a folder
/// made or moved in), the renames (old path, new path), where the next read starts and whether any record was read.
#[derive(Debug, Default, PartialEq)]
pub(crate) struct JournalBatch {
    pub(crate) journal: Option<everywhere_sys::UsnJournal>,
    pub(crate) changes: Vec<(bool, PathBuf)>,
    pub(crate) renames: Vec<(PathBuf, PathBuf)>,
    pub(crate) after: i64,
    pub(crate) read_any: bool,
}

/// The Service mode's journal: the service reads `volume`'s journal from `from` (when `id` is still its id) and sends
/// what changed in folders this user can list.
pub(crate) fn service_journal(volume: &Path, id: u64, from: i64, max: u32) -> io::Result<JournalBatch> {
    let mut pipe = open_broker(SERVICE_PIPE, index_service_pid()?, Duration::from_secs(2))?;
    let letter = drive_letter(volume)?;
    let mut request = JOURNAL_REQUEST.to_le_bytes().to_vec();
    request.push(letter);
    request.extend_from_slice(&id.to_le_bytes());
    request.extend_from_slice(&from.to_le_bytes());
    request.extend_from_slice(&max.min(MAX_JOURNAL_RECORDS).to_le_bytes());
    pipe.write_all(&request)?;
    let size = read_size(&mut pipe)?;
    if size == 0 {
        let size = read_size(&mut pipe)?;
        if size > MAX_ERROR_BYTES as u64 {
            return Err(io::Error::new(io::ErrorKind::InvalidData, "invalid indexer error length"));
        }
        let mut message = vec![0; size as usize];
        pipe.read_exact(&mut message)?;
        return Err(io::Error::other(String::from_utf8_lossy(&message).into_owned()));
    }
    if size > MAX_RECENT_BYTES {
        return Err(io::Error::new(io::ErrorKind::InvalidData, "too many journal changes"));
    }
    let mut body = vec![0; size as usize];
    pipe.read_exact(&mut body)?;
    decode_journal(&body)
}

fn drive_letter(volume: &Path) -> io::Result<u8> {
    volume
        .to_string_lossy()
        .bytes()
        .next()
        .filter(u8::is_ascii_alphabetic)
        .map(|letter| letter.to_ascii_uppercase())
        .ok_or_else(|| io::Error::new(io::ErrorKind::InvalidInput, "expected a volume such as C:"))
}

fn put_path(out: &mut Vec<u8>, path: &Path) {
    let path = path.to_string_lossy();
    out.extend_from_slice(&(path.len() as u32).to_le_bytes());
    out.extend_from_slice(path.as_bytes());
}

/// A flag (one byte: whether the volume has a journal), its id, first and next record numbers (eight each), where the
/// next read starts (eight), whether a record was read (one), then the changes (a count, then each one's flag and
/// path) and the renames (a count, then each old and new path); a path is its length (four) and UTF-8.
fn encode_journal(batch: &JournalBatch) -> Vec<u8> {
    let mut out = Vec::new();
    let journal = batch.journal.unwrap_or(everywhere_sys::UsnJournal {
        id: 0,
        first_usn: 0,
        next_usn: 0,
        maximum_size: 0,
        allocation_delta: 0,
    });
    out.push(u8::from(batch.journal.is_some()));
    out.extend_from_slice(&journal.id.to_le_bytes());
    out.extend_from_slice(&journal.first_usn.to_le_bytes());
    out.extend_from_slice(&journal.next_usn.to_le_bytes());
    out.extend_from_slice(&batch.after.to_le_bytes());
    out.push(u8::from(batch.read_any));
    out.extend_from_slice(&(batch.changes.len() as u32).to_le_bytes());
    for (made, path) in &batch.changes {
        out.push(u8::from(*made));
        put_path(&mut out, path);
    }
    out.extend_from_slice(&(batch.renames.len() as u32).to_le_bytes());
    for (old, new) in &batch.renames {
        put_path(&mut out, old);
        put_path(&mut out, new);
    }
    out
}

fn decode_journal(mut body: &[u8]) -> io::Result<JournalBatch> {
    let bad = || io::Error::new(io::ErrorKind::InvalidData, "invalid journal changes");
    fn take<'a>(body: &mut &'a [u8], n: usize) -> Option<&'a [u8]> {
        let (head, rest) = body.split_at_checked(n)?;
        *body = rest;
        Some(head)
    }
    let u64_of = |body: &mut &[u8]| take(body, 8).map(|b| u64::from_le_bytes(b.try_into().unwrap()));
    let u32_of = |body: &mut &[u8]| take(body, 4).map(|b| u32::from_le_bytes(b.try_into().unwrap()));
    let path_of = |body: &mut &[u8]| -> io::Result<PathBuf> {
        let length = u32_of(body).ok_or_else(bad)? as usize;
        if length > MAX_PATH_BYTES {
            return Err(bad());
        }
        let bytes = take(body, length).ok_or_else(bad)?;
        Ok(PathBuf::from(std::str::from_utf8(bytes).map_err(|_| bad())?))
    };
    let present = take(&mut body, 1).ok_or_else(bad)?[0] != 0;
    let id = u64_of(&mut body).ok_or_else(bad)?;
    let first_usn = u64_of(&mut body).ok_or_else(bad)? as i64;
    let next_usn = u64_of(&mut body).ok_or_else(bad)? as i64;
    let after = u64_of(&mut body).ok_or_else(bad)? as i64;
    let read_any = take(&mut body, 1).ok_or_else(bad)?[0] != 0;
    let journal = present.then_some(everywhere_sys::UsnJournal {
        id,
        first_usn,
        next_usn,
        maximum_size: 0,
        allocation_delta: 0,
    });
    let count = u32_of(&mut body).ok_or_else(bad)?;
    let mut changes = Vec::new();
    for _ in 0..count {
        let made = take(&mut body, 1).ok_or_else(bad)?[0] != 0;
        changes.push((made, path_of(&mut body)?));
    }
    let count = u32_of(&mut body).ok_or_else(bad)?;
    let mut renames = Vec::new();
    for _ in 0..count {
        renames.push((path_of(&mut body)?, path_of(&mut body)?));
    }
    if !body.is_empty() {
        return Err(bad());
    }
    Ok(JournalBatch { journal, changes, renames, after, read_any })
}

/// A journal batch for the client of `pipe`: read with this process's rights (the service's), then only the paths whose
/// folder the client can list, checked as the client (decision 0002), and the renames whose both folders it can.
fn reply_journal(pipe: &File, transport: &mut BrokerTransport<'_>, service: bool) -> io::Result<()> {
    let mut args = [0u8; 21];
    transport.read_exact(&mut args)?;
    let letter = args[0];
    let id = u64::from_le_bytes(args[1..9].try_into().unwrap());
    let from = i64::from_le_bytes(args[9..17].try_into().unwrap());
    let max = u32::from_le_bytes(args[17..21].try_into().unwrap()).min(MAX_JOURNAL_RECORDS) as usize;
    let result = if letter.is_ascii_uppercase() {
        let volume = PathBuf::from(format!("{}:", letter as char));
        everywhere_sys::usn_query(&volume).and_then(|journal| {
            let mut batch = JournalBatch { journal, after: from, ..Default::default() };
            if let Some(journal) = journal.filter(|j| max > 0 && j.id == id && from >= j.first_usn) {
                let (records, after) = everywhere_sys::usn_read(&volume, &journal, from, max)?;
                let changes = crate::usn::changed_paths(&volume, &records);
                let renames = crate::usn::renames(&volume, &records);
                let listable = |path: &Path| crate::standalone::parent_is_listable(path);
                as_pipe_client(pipe, || {
                    batch.changes = changes.into_iter().filter(|(_, path)| listable(path)).collect();
                    batch.renames =
                        renames.into_iter().filter(|(old, new)| listable(old) && listable(new)).collect();
                    Ok(())
                })?;
                batch.after = after;
                batch.read_any = !records.is_empty();
            }
            Ok(batch)
        })
    } else {
        Err(io::Error::new(io::ErrorKind::InvalidInput, "expected a volume such as C:"))
    };
    transport.deadline = service.then(|| Instant::now() + Duration::from_secs(30));
    let error = match result.map(|batch| encode_journal(&batch)) {
        Ok(body) if (body.len() as u64) <= MAX_RECENT_BYTES => {
            transport.write_all(&(body.len() as u64).to_le_bytes())?;
            return transport.write_all(&body);
        }
        Ok(_) => "too many journal changes".to_owned(),
        Err(error) => error.to_string(),
    };
    let bytes = error.as_bytes();
    let bytes = &bytes[..bytes.len().min(MAX_ERROR_BYTES)];
    transport.write_all(&0u64.to_le_bytes())?;
    transport.write_all(&(bytes.len() as u64).to_le_bytes())?;
    transport.write_all(bytes)
}

/// Each change as its action (one byte), its time (eight), its path's length (four) and the path (UTF-8).
fn encode_recent(changes: &[crate::usn::RecentChange]) -> Vec<u8> {
    let mut out = Vec::new();
    for (action, time, path) in changes {
        let path = path.to_string_lossy();
        out.push(*action);
        out.extend_from_slice(&time.to_le_bytes());
        out.extend_from_slice(&(path.len() as u32).to_le_bytes());
        out.extend_from_slice(path.as_bytes());
    }
    out
}

fn decode_recent(mut body: &[u8]) -> io::Result<Vec<crate::usn::RecentChange>> {
    let bad = || io::Error::new(io::ErrorKind::InvalidData, "invalid recent changes");
    let mut out = Vec::new();
    while !body.is_empty() {
        let (head, rest) = body.split_at_checked(13).ok_or_else(bad)?;
        let time = i64::from_le_bytes(head[1..9].try_into().unwrap());
        let length = u32::from_le_bytes(head[9..13].try_into().unwrap()) as usize;
        if length > MAX_PATH_BYTES {
            return Err(bad());
        }
        let (path, rest) = rest.split_at_checked(length).ok_or_else(bad)?;
        out.push((head[0], time, PathBuf::from(std::str::from_utf8(path).map_err(|_| bad())?)));
        body = rest;
    }
    Ok(out)
}

/// A journal's recent changes for the client of `pipe`: read with this process's rights (the service's), then only
/// those whose folder the client can list, checked as the client (decision 0002: a user sees only what they could).
fn reply_recent(pipe: &File, transport: &mut BrokerTransport<'_>, service: bool) -> io::Result<()> {
    let mut args = [0u8; 5];
    transport.read_exact(&mut args)?;
    let letter = args[0];
    let max = u32::from_le_bytes(args[1..5].try_into().unwrap()).min(MAX_RECENT) as usize;
    let result = if letter.is_ascii_uppercase() {
        let volume = PathBuf::from(format!("{}:", letter as char));
        crate::usn::recent_changes(&volume, max).and_then(|changes| {
            as_pipe_client(pipe, || {
                Ok(changes
                    .into_iter()
                    .filter(|(_, _, path)| crate::standalone::parent_is_listable(path))
                    .collect::<Vec<_>>())
            })
        })
    } else {
        Err(io::Error::new(io::ErrorKind::InvalidInput, "expected a volume such as C:"))
    };
    transport.deadline = service.then(|| Instant::now() + Duration::from_secs(30));
    let error = match result.map(|changes| encode_recent(&changes)) {
        Ok(body) if (body.len() as u64) <= MAX_RECENT_BYTES && !body.is_empty() => {
            transport.write_all(&(body.len() as u64).to_le_bytes())?;
            return transport.write_all(&body);
        }
        // No changes: the error form with no message.
        Ok(body) if body.is_empty() => String::new(),
        Ok(_) => "too many recent changes".to_owned(),
        Err(error) => error.to_string(),
    };
    let bytes = error.as_bytes();
    let bytes = &bytes[..bytes.len().min(MAX_ERROR_BYTES)];
    transport.write_all(&0u64.to_le_bytes())?;
    transport.write_all(&(bytes.len() as u64).to_le_bytes())?;
    transport.write_all(bytes)
}

fn read_size(input: &mut File) -> io::Result<u64> {
    let mut size = [0; 8];
    input.read_exact(&mut size)?;
    Ok(u64::from_le_bytes(size))
}

fn reply(mut pipe: impl Write, result: io::Result<Index>) -> io::Result<()> {
    let error = match result {
        Ok(index) if index.index_bytes() <= MAX_INDEX_BYTES => {
            pipe.write_all(&index.index_bytes().to_le_bytes())?;
            return index.write_index(pipe);
        }
        Ok(_) => "The index is too large. Choose a smaller indexed folder.".to_owned(),
        Err(error) => error.to_string(),
    };
    let bytes = error.as_bytes();
    let bytes = &bytes[..bytes.len().min(MAX_ERROR_BYTES)];
    pipe.write_all(&0u64.to_le_bytes())?;
    pipe.write_all(&(bytes.len() as u64).to_le_bytes())?;
    pipe.write_all(bytes)
}

struct BrokerTransport<'a> {
    pipe: &'a File,
    deadline: Option<Instant>,
}

impl BrokerTransport<'_> {
    fn transfer(&mut self, mut io: impl FnMut(&mut &File) -> io::Result<usize>) -> io::Result<usize> {
        let Some(deadline) = self.deadline else { return io(&mut self.pipe) };
        while Instant::now() < deadline {
            match io(&mut self.pipe) {
                Ok(0) => (),
                Err(error) if error.raw_os_error() == Some(232) => (), // ERROR_NO_DATA
                result => return result,
            }
            std::thread::sleep(Duration::from_millis(20));
        }
        Err(io::Error::new(io::ErrorKind::TimedOut, "index pipe transfer timed out"))
    }
}

impl Read for BrokerTransport<'_> {
    fn read(&mut self, bytes: &mut [u8]) -> io::Result<usize> {
        self.transfer(|pipe| pipe.read(bytes))
    }
}

impl Write for BrokerTransport<'_> {
    fn write(&mut self, bytes: &[u8]) -> io::Result<usize> {
        self.transfer(|pipe| pipe.write(bytes))
    }

    fn flush(&mut self) -> io::Result<()> {
        Ok(())
    }
}

fn request(pipe: &File, service: bool) -> io::Result<()> {
    let deadline = service.then(|| Instant::now() + Duration::from_secs(5));
    let mut transport = BrokerTransport { pipe, deadline };
    let mut len = [0; 4];
    transport.read_exact(&mut len)?;
    if u32::from_le_bytes(len) == RECENT_REQUEST {
        return reply_recent(pipe, &mut transport, service);
    }
    if u32::from_le_bytes(len) == JOURNAL_REQUEST {
        return reply_journal(pipe, &mut transport, service);
    }
    let len = u32::from_le_bytes(len) as usize;
    if len > MAX_PATH_BYTES || !len.is_multiple_of(2) {
        return Err(io::Error::new(io::ErrorKind::InvalidData, "invalid indexed folder path length"));
    }
    let mut bytes = vec![0; len];
    transport.read_exact(&mut bytes)?;
    let folder = if bytes.is_empty() {
        None
    } else {
        let units: Vec<_> = bytes.as_chunks::<2>().0.iter().copied().map(u16::from_le_bytes).collect();
        let path = PathBuf::from(OsString::from_wide(&units));
        // Privileged brokers accept drive-letter paths. Manual mode can index UNC folders.
        if !path.is_absolute()
            || !matches!(path.components().next(), Some(Component::Prefix(prefix)) if matches!(prefix.kind(), Prefix::Disk(_)))
            || units.contains(&0)
        {
            return reply(
                &mut transport,
                Err(io::Error::new(io::ErrorKind::InvalidInput, "choose an indexed folder on a local drive")),
            );
        }
        Some(path)
    };
    static SERVICE_SCAN: std::sync::Mutex<()> = std::sync::Mutex::new(());
    let _slot = if service {
        match SERVICE_SCAN.try_lock() {
            Ok(slot) => Some(slot),
            Err(_) => {
                return reply(&mut transport, Err(io::Error::other(SERVICE_BUSY)));
            }
        }
    } else {
        None
    };
    // The Windows service indexes as LocalSystem, the way Everything's service does, so the whole
    // machine appears; the helper keeps the caller's token.
    let result = if service {
        scan(folder.as_deref(), scan_broker_root, MAX_INDEX_BYTES)
    } else {
        as_pipe_client(pipe, || scan(folder.as_deref(), scan_broker_root, MAX_INDEX_BYTES))
    };
    transport.deadline = service.then(|| Instant::now() + Duration::from_secs(30));
    reply(&mut transport, result)
}

pub(crate) fn service() -> io::Result<()> {
    run_index_service(|ready| {
        // LocalSystem holds the backup privilege: with it on, folders whose access list leaves the system account
        // out are listed too, as Everything's service lists them. Without it the scan goes on as before.
        let _ = everywhere_sys::enable_backup_privilege();
        let pipe = LocalPipe::broker(SERVICE_PIPE)?;
        let mut listener = Some(pipe.listen(true)?);
        set_pipe_nonblocking(listener.as_ref().unwrap())?;
        ready()?;
        while !index_service_stopping() {
            if listener.is_none() {
                match pipe.listen(false) {
                    Ok(file) => {
                        set_pipe_nonblocking(&file)?;
                        listener = Some(file);
                    }
                    Err(error) if LocalPipe::at_capacity(&error) => {}
                    Err(error) => return Err(error),
                }
            }
            if let Some(instance) = listener.as_ref() {
                match LocalPipe::connect(instance) {
                    Ok(()) => {
                        let instance = listener.take().unwrap();
                        std::thread::spawn(move || {
                            let _ = request(&instance, true);
                        });
                        continue;
                    }
                    Err(error) if LocalPipe::awaiting_client(&error) => {}
                    Err(error) if error.raw_os_error() == Some(232) => drop(listener.take()), // Client closed.
                    Err(error) => return Err(error),
                }
            }
            std::thread::sleep(Duration::from_millis(25));
        }
        Ok(())
    })
}

pub(crate) fn helper(name: &str) -> io::Result<()> {
    if !process_is_elevated()? {
        return Err(io::Error::new(
            io::ErrorKind::PermissionDenied,
            "the indexing helper must run as administrator",
        ));
    }
    let pipe = LocalPipe::broker(name)?;
    let instance = pipe.listen(true)?;
    let connected = Arc::new(AtomicBool::new(false));
    let waiting = Arc::clone(&connected);
    std::thread::spawn(move || {
        std::thread::sleep(Duration::from_secs(20));
        if !waiting.load(Ordering::Acquire) {
            std::process::exit(0);
        }
    });
    LocalPipe::connect(&instance)?;
    connected.store(true, Ordering::Release);
    while request(&instance, false).is_ok() {}
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn journal_batches_cross_the_pipe_whole() {
        let batch = JournalBatch {
            journal: Some(everywhere_sys::UsnJournal {
                id: 0x01d9_0000_1234,
                first_usn: 4096,
                next_usn: 987_654_321,
                maximum_size: 0,
                allocation_delta: 0,
            }),
            changes: vec![
                (true, PathBuf::from("C:/Users/ann/new folder")),
                (false, PathBuf::from("C:/x/caf\u{e9}.txt")),
            ],
            renames: vec![(PathBuf::from("C:/a.txt"), PathBuf::from("C:/b/a.txt"))],
            after: 987_000_000,
            read_any: true,
        };
        assert_eq!(decode_journal(&encode_journal(&batch)).unwrap(), batch);
        let none = JournalBatch { after: 7, ..Default::default() };
        assert_eq!(decode_journal(&encode_journal(&none)).unwrap(), none);
        let mut cut = encode_journal(&batch);
        cut.pop();
        assert!(decode_journal(&cut).is_err());
    }

    #[test]
    fn recent_changes_cross_the_pipe_whole() {
        let changes = vec![
            (1u8, 133_000_000_000_000_000i64, PathBuf::from("C:\\Users\\ann\\caf\u{e9}.txt")),
            (3, -1, PathBuf::from("D:\\x")),
        ];
        assert_eq!(decode_recent(&encode_recent(&changes)).unwrap(), changes);
        assert!(decode_recent(&[1, 2, 3]).is_err(), "a short record");
        let mut long = encode_recent(&changes[..1]);
        long[9..13].copy_from_slice(&u32::MAX.to_le_bytes());
        assert!(decode_recent(&long).is_err(), "a path longer than the body");
    }

    /// On the test volume (tools/usn-test.ps1, as administrator): a broker answers a client with what the journal holds,
    /// and leaves out a change in a folder the client cannot list. The broker runs in this process and the client is
    /// this process's user, denied listing that one folder.
    #[test]
    #[ignore = "needs an administrator and a test volume: tools/usn-test.ps1"]
    fn usn_recent_changes_through_the_broker_leave_out_what_the_caller_cannot_list() {
        let Ok(volume) = std::env::var("EVERYWHERE_USN_TEST_VOLUME") else {
            eprintln!("no EVERYWHERE_USN_TEST_VOLUME: skipped");
            return;
        };
        let had_journal = everywhere_sys::usn_query(Path::new(&volume)).unwrap().is_some();
        everywhere_sys::usn_create(Path::new(&volume), 64 << 20, 16 << 20).unwrap();
        let open = PathBuf::from(format!("{volume}\\recent-open-{}", std::process::id()));
        let shut = PathBuf::from(format!("{volume}\\recent-shut-{}", std::process::id()));
        std::fs::create_dir_all(&open).unwrap();
        std::fs::create_dir_all(&shut).unwrap();
        std::fs::write(open.join("seen.txt"), b"x").unwrap();
        std::fs::write(shut.join("hidden.txt"), b"x").unwrap();
        // Listing the shut folder denied to this user (only on the test volume).
        let user =
            format!("{}\\{}", std::env::var("USERDOMAIN").unwrap(), std::env::var("USERNAME").unwrap());
        let icacls = |args: &[&str]| {
            let status = std::process::Command::new("icacls").arg(&shut).args(args).output().unwrap().status;
            assert!(status.success(), "icacls {args:?}");
        };
        icacls(&["/deny", &format!("{user}:(RD)")]);
        assert!(std::fs::read_dir(&shut).is_err(), "the folder cannot be listed");
        let name = format!("everywhere-usn-test-{}", std::process::id());
        let pipe = LocalPipe::broker(&name).unwrap();
        let instance = pipe.listen(true).unwrap();
        let server = std::thread::spawn(move || {
            LocalPipe::connect(&instance).unwrap();
            request(&instance, false)
        });
        let mut client = open_broker(&name, std::process::id(), Duration::from_secs(5)).unwrap();
        let changes = fetch_recent(&mut client, Path::new(&volume), 10_000);
        server.join().unwrap().unwrap();
        icacls(&["/remove:d", &user]);
        let paths: Vec<String> =
            changes.unwrap().iter().map(|(_, _, p)| p.to_string_lossy().to_lowercase()).collect();
        let has = |path: PathBuf| paths.contains(&path.to_string_lossy().to_lowercase());
        assert!(has(open.join("seen.txt")), "the change in the open folder: {paths:?}");
        assert!(!has(shut.join("hidden.txt")), "not the one in the folder the client cannot list");
        std::fs::remove_dir_all(&open).unwrap();
        std::fs::remove_dir_all(&shut).unwrap();
        if !had_journal {
            everywhere_sys::usn_delete(Path::new(&volume)).unwrap();
        }
    }
}
