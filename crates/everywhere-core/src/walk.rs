//! Generic parallel directory walker: the fallback indexer for any file system.
//!
//! Each directory is one task. A task reads its entries, reserves a contiguous
//! block of ids for them from a shared counter, and spawns a task per
//! subdirectory. Blocks are stitched together in id order at the end, so a
//! parent always has a smaller id than its children.

use std::collections::HashMap;
#[cfg(not(target_os = "linux"))]
use std::fs;
use std::fs::Metadata;
use std::io;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, AtomicU64, AtomicUsize, Ordering};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

use crate::index::{LONG_PATH, LONG_PATHS, left_out};
use crate::mounts::Away;
use crate::{FLAG_DIR, FLAG_SYMLINK, Index, IndexBuilder, NO_PARENT, Perm, Stamps};

/// Windows path with the `\\?\` prefix, so directories whose full path is longer than `MAX_PATH`
/// can be read. Everything reads the MFT and sees those files; a directory walk needs the prefix.
#[cfg(windows)]
fn long_path(path: &Path) -> PathBuf {
    use std::ffi::OsString;
    use std::os::windows::ffi::{OsStrExt, OsStringExt};
    let wide: Vec<u16> = path.as_os_str().encode_wide().collect();
    const PREFIX: &[u8] = br"\\?\";
    const UNC: &[u8] = br"UNC\";
    if wide.starts_with(&PREFIX.iter().map(|&b| u16::from(b)).collect::<Vec<_>>()) {
        return path.to_path_buf();
    }
    let mut out: Vec<u16> = PREFIX.iter().map(|&b| u16::from(b)).collect();
    if wide.starts_with(&[b'\\'.into(), b'\\'.into()]) {
        out.extend(UNC.iter().map(|&b| u16::from(b)));
        out.extend_from_slice(&wide[2..]);
    } else {
        out.extend_from_slice(&wide);
    }
    PathBuf::from(OsString::from_wide(&out))
}

#[derive(Debug, Clone)]
pub struct WalkOptions {
    /// Do not descend into directories on another device (Unix only). On by default,
    /// which keeps `/proc`, `/sys` and network mounts out of a walk of `/`.
    pub same_device: bool,
    /// Worker threads. `None` uses one per CPU.
    pub threads: Option<usize>,
    /// Root control directories to omit without traversing them (for example ZFS's .zfs).
    pub skip_root_names: Vec<Vec<u8>>,
    /// Mount points that are listed as folders without being looked at.
    pub away: Away,
    /// Leaves the access control lists unread.
    pub no_acls: bool,
    /// Lists the folders in the root without what is in them ("Index subfolders" off).
    pub no_subfolders: bool,
    /// Counts up as folders and entries are read, for whoever wants to know that something still happens.
    pub progress: Option<Arc<AtomicU64>>,
    /// Set by whoever no longer wants the answer: `walk_current_thread` ends at the next folder.
    pub stop: Option<Arc<AtomicBool>>,
}

impl Default for WalkOptions {
    fn default() -> Self {
        Self {
            same_device: true,
            threads: None,
            skip_root_names: Vec::new(),
            away: Away::default(),
            no_acls: false,
            no_subfolders: false,
            progress: None,
            stop: None,
        }
    }
}

#[derive(Debug, Clone, Copy, Default)]
pub struct WalkStats {
    pub entries: u64,
    pub dirs: u64,
    /// Directories that could not be read and entries that could not be examined.
    pub errors: u64,
    /// Those of `errors` where the disk or server failed, rather than refused or had the entry no more.
    pub failures: u64,
    pub elapsed: Duration,
}

/// What keeps the walk of a damaged volume from going on for ever: one whose folders contain themselves has a way through
/// them for every order they can be gone in, and the kernel shows each.
#[derive(Default)]
struct Bounds {
    /// How often each folder was gone into, by device and number, where the file system keeps such numbers itself.
    seen: Option<Mutex<HashMap<(u64, u64), u8>>>,
    /// The most entries there can be, where that is known.
    most_entries: Option<u64>,
}

impl Bounds {
    /// A folder can be in more than one place without any damage: `mount --bind` puts it there.
    const VISITS: u8 = 8;
    /// Of a volume without numbers of its own for files. One with more is read by its reader, unless that refuses it.
    #[cfg(target_os = "linux")]
    const MOST_ENTRIES: u64 = 4_000_000;

    #[cfg(target_os = "linux")]
    fn of(root: &Path) -> Self {
        everywhere_sys::filesystem_kind(root)
            .map_or_else(|_| Self::default(), |(kind, size)| Self::new(kind, size))
    }

    #[cfg(target_os = "linux")]
    fn new(kind: u32, size: u64) -> Self {
        let numbered = || Some(Mutex::default());
        match kind {
            // FAT and exFAT: the kernel makes the numbers up, another for each entry that leads to a folder, and may give
            // a new one later. An entry takes 32 bytes at least.
            0x4D44 | 0x2011_BAB0 => {
                Self { seen: numbered(), most_entries: Some((size / 32).min(Self::MOST_ENTRIES)) }
            }
            // ext2 to ext4, XFS, btrfs, F2FS, NTFS. Others, such as FUSE and network drives, may give all the same.
            0xEF53 | 0x5846_5342 | 0x9123_683E | 0xF2F5_2010 | 0x7366_746E => {
                Self { seen: numbered(), most_entries: None }
            }
            _ => Self::default(),
        }
    }

    /// Whether to go into this folder, the `entries`th found.
    fn allow(&self, folder: Option<(u64, u64)>, entries: u64) -> bool {
        if self.most_entries.is_some_and(|most| entries > most) {
            return false;
        }
        let (Some(seen), Some(folder)) = (&self.seen, folder) else { return true };
        let mut seen = seen.lock().unwrap_or_else(|e| e.into_inner());
        let times = seen.entry(folder).or_insert(0);
        let allowed = *times < Self::VISITS;
        *times += u8::from(allowed);
        allowed
    }
}

/// The entries of one folder, packed: every folder of the drive is kept until the last one is read.
struct Batch {
    base: u32,
    parent: u32,
    entries: Box<[u8]>,
}

/// An entry's size, date modified, flags, rights and the other dates.
type Meta = (u64, i64, u8, Perm, Stamps);

/// Adds an entry to a folder's: the name and a zero, then numbers in groups of seven bits, lowest first, the high bit saying
/// that another group follows. Most dates are near the date modified, so they are kept as the distance from it.
fn pack(out: &mut Vec<u8>, name: &[u8], (size, mtime, flags, perm, stamps): Meta) {
    let mut put = |mut n: u64| {
        while n >= 0x80 {
            out.push(n as u8 | 0x80);
            n >>= 7;
        }
        out.push(n as u8);
    };
    let from = |date: i64| {
        let far = date.wrapping_sub(mtime);
        ((far << 1) ^ (far >> 63)) as u64
    };
    for n in [
        size,
        mtime as u64,
        u64::from(flags),
        u64::from(perm.uid),
        u64::from(perm.gid),
        u64::from(perm.mode),
        from(stamps.created),
        from(stamps.accessed),
        from(stamps.changed),
        u64::from(stamps.attrs),
    ] {
        put(n);
    }
    out.extend_from_slice(name);
    out.push(0);
}

/// The first of the entries in `rest`, which is moved past it. Only ever reads what `pack` wrote.
fn unpack<'a>(rest: &mut &'a [u8]) -> Option<(&'a [u8], Meta)> {
    let mut get = || {
        let (mut n, mut shift) = (0u64, 0);
        loop {
            let (&byte, after) = rest.split_first()?;
            *rest = after;
            n |= u64::from(byte & 0x7f) << shift;
            if byte < 0x80 {
                return Some(n);
            }
            shift += 7;
        }
    };
    let (size, mtime, flags) = (get()?, get()? as i64, get()? as u8);
    let perm = Perm { uid: get()? as u32, gid: get()? as u32, mode: get()? as u16 };
    let mut date = || get().map(|far| mtime.wrapping_add((far >> 1) as i64 ^ -((far & 1) as i64)));
    let (created, accessed, changed) = (date()?, date()?, date()?);
    let stamps = Stamps { created, accessed, changed, attrs: get()? as u32, recent: 0 };
    let end = rest.iter().position(|&c| c == 0)?;
    let name = &rest[..end];
    *rest = &rest[end + 1..];
    Some((name, (size, mtime, flags, perm, stamps)))
}

struct Ctx {
    next_id: AtomicU64,
    /// What the names take together, with a byte after each.
    name_bytes: AtomicU64,
    batches: Mutex<Vec<Batch>>,
    errors: AtomicU64,
    failures: AtomicU64,
    dirs: AtomicU64,
    full: AtomicBool,
    remaining_bytes: Option<AtomicU64>,
    root_dev: Option<u64>,
    skip_root_names: Vec<Vec<u8>>,
    away: Away,
    progress: Option<Arc<AtomicU64>>,
    no_subfolders: bool,
    bounds: Bounds,
    /// What the long paths of the folders take together.
    long_paths: AtomicUsize,
}

impl Ctx {
    fn failed(&self, error: &io::Error) {
        self.errors.fetch_add(1, Ordering::Relaxed);
        if !matches!(error.kind(), io::ErrorKind::PermissionDenied | io::ErrorKind::NotFound) {
            self.failures.fetch_add(1, Ordering::Relaxed);
        }
    }

    /// Whether the index takes a folder whose path is so long.
    fn has_room_for(&self, length: usize) -> bool {
        length <= LONG_PATH
            || length <= crate::LONGEST_PATH
                && self.long_paths.fetch_add(length, Ordering::Relaxed) + length <= LONG_PATHS
    }

    fn step(&self) {
        if let Some(progress) = &self.progress {
            progress.fetch_add(1, Ordering::Relaxed);
        }
    }
}

/// Seconds between 1601-01-01 and 1970-01-01, in 100 ns ticks.
#[cfg(unix)]
const UNIX_EPOCH_FILETIME: i64 = 116_444_736_000_000_000;

#[cfg(unix)]
pub(crate) fn filetime(md: &Metadata) -> i64 {
    use std::os::unix::fs::MetadataExt;
    md.mtime()
        .saturating_mul(10_000_000)
        .saturating_add(md.mtime_nsec() / 100)
        .saturating_add(UNIX_EPOCH_FILETIME)
}

#[cfg(windows)]
pub(crate) fn filetime(md: &Metadata) -> i64 {
    use std::os::windows::fs::MetadataExt;
    md.last_write_time() as i64
}

/// A `SystemTime` as a FILETIME, or 0 when the file system does not say.
#[cfg(unix)]
fn systime(t: io::Result<std::time::SystemTime>) -> i64 {
    use std::time::UNIX_EPOCH;
    match t.map(|t| t.duration_since(UNIX_EPOCH)) {
        Ok(Ok(d)) => ((d.as_secs() as i64).saturating_mul(10_000_000) + i64::from(d.subsec_nanos()) / 100)
            .saturating_add(UNIX_EPOCH_FILETIME),
        _ => 0,
    }
}

/// When the file itself last changed (its ctime), as the index has it.
#[cfg(unix)]
pub fn change_date(md: &Metadata) -> i64 {
    stamps_of(md).changed
}

/// Date created, accessed and changed, and attributes where the platform has real ones.
#[cfg(unix)]
pub(crate) fn stamps_of(md: &Metadata) -> Stamps {
    use std::os::unix::fs::MetadataExt;
    let changed = md
        .ctime()
        .saturating_mul(10_000_000)
        .saturating_add(md.ctime_nsec() / 100)
        .saturating_add(UNIX_EPOCH_FILETIME);
    Stamps { created: systime(md.created()), accessed: systime(md.accessed()), changed, attrs: 0, recent: 0 }
}

#[cfg(windows)]
pub(crate) fn stamps_of(md: &Metadata) -> Stamps {
    use std::os::windows::fs::MetadataExt;
    Stamps {
        created: md.creation_time() as i64,
        accessed: md.last_access_time() as i64,
        changed: 0,
        attrs: md.file_attributes(),
        recent: 0,
    }
}

/// Owner and permission bits of a file.
#[cfg(unix)]
pub(crate) fn perm_of(md: &Metadata) -> Perm {
    use std::os::unix::fs::MetadataExt;
    Perm { uid: md.uid(), gid: md.gid(), mode: (md.mode() & 0o7777) as u16 }
}

#[cfg(not(unix))]
pub(crate) fn perm_of(_: &Metadata) -> Perm {
    Perm::OPEN
}

#[cfg(unix)]
fn device(md: &Metadata) -> Option<u64> {
    use std::os::unix::fs::MetadataExt;
    Some(md.dev())
}

#[cfg(not(unix))]
fn device(_: &Metadata) -> Option<u64> {
    None
}

/// The device and number of a folder.
#[cfg(unix)]
fn identity(md: &Metadata) -> Option<(u64, u64)> {
    use std::os::unix::fs::MetadataExt;
    Some((md.dev(), md.ino()))
}

#[cfg(not(unix))]
fn identity(_: &Metadata) -> Option<(u64, u64)> {
    None
}

fn visit(ctx: &Ctx, dir: PathBuf, id: u32, mut enqueue: impl FnMut(PathBuf, u32)) {
    #[cfg(target_os = "linux")]
    if crate::source::still_reading().is_err() {
        return;
    }
    ctx.dirs.fetch_add(1, Ordering::Relaxed);
    // The service reads with rights no account has: a folder that was turned into a link meanwhile is not followed.
    #[cfg(target_os = "linux")]
    let listed = everywhere_sys::read_folder(&dir);
    #[cfg(not(target_os = "linux"))]
    let listed = fs::read_dir(&dir);
    let rd = match listed {
        Ok(rd) => rd,
        Err(error) => return ctx.failed(&error),
    };
    ctx.step();
    let away = ctx.away.names_in(dir.as_os_str().as_encoded_bytes());
    let mut entries = Vec::new();
    let (mut count, mut name_bytes) = (0usize, 0u64);
    let mut subdirs: Vec<(usize, PathBuf)> = Vec::new();
    for entry in rd {
        if ctx.full.load(Ordering::Relaxed) {
            return;
        }
        ctx.step();
        let entry = match entry {
            Ok(entry) => entry,
            Err(error) => {
                ctx.failed(&error);
                continue;
            }
        };
        let name = entry.file_name();
        if id == 0 && ctx.skip_root_names.iter().any(|skip| skip == name.as_encoded_bytes()) {
            continue;
        }
        let bytes = 59 + name.as_encoded_bytes().len() as u64 + 1;
        if let Some(remaining) = &ctx.remaining_bytes
            && remaining
                .try_update(Ordering::Relaxed, Ordering::Relaxed, |left| left.checked_sub(bytes))
                .is_err()
        {
            ctx.full.store(true, Ordering::Relaxed);
            return;
        }
        if away.contains(&name.as_encoded_bytes()) {
            // Even its details would be asked of the server.
            let closed = Perm { uid: 0, gid: 0, mode: 0 };
            pack(&mut entries, name.as_encoded_bytes(), (0, 0, FLAG_DIR, closed, Stamps::default()));
            count += 1;
            name_bytes += name.len() as u64 + 1;
            continue;
        }
        // `DirEntry::metadata` does not follow symlinks and is relative to the open directory.
        let md = entry.metadata();
        // On Windows that is the folder's listing, which keeps size 0 for a file another program has open for writing
        // until it is closed (#97). The file's own record has the current size; asking it costs one call, made only
        // for files the listing says are empty.
        #[cfg(windows)]
        let md = match md {
            Ok(m) if m.is_file() && m.len() == 0 => {
                Ok(std::fs::symlink_metadata(entry.path()).ok().filter(Metadata::is_file).unwrap_or(m))
            }
            other => other,
        };
        let ft = md.as_ref().map(Metadata::file_type).or_else(|_| entry.file_type());
        let (is_dir, is_link) = ft.map(|t| (t.is_dir(), t.is_symlink())).unwrap_or((false, false));
        // A Windows directory junction or mount point is a reparse point whose target is a directory.
        // Rust's `FileType` reports every reparse point as a symlink and not as a directory, so the
        // DIRECTORY attribute is what tells it apart: Everything counts it as a folder, and it is
        // given the size of a folder. `is_link` below still keeps the walk from entering it.
        #[cfg(windows)]
        let is_dir = is_dir
            || md.as_ref().is_ok_and(|m| {
                use std::os::windows::fs::MetadataExt;
                m.file_attributes() & crate::attr::DIRECTORY != 0
            });
        // An entry that cannot be examined is recorded as closed to everyone but root.
        let mut perm = Perm { uid: 0, gid: 0, mode: 0 };
        let mut stamps = Stamps::default();
        let (size, mtime, dev) = match &md {
            Ok(m) => {
                perm = perm_of(m);
                stamps = stamps_of(m);
                (if is_dir { 0 } else { m.len() }, filetime(m), device(m))
            }
            Err(error) => {
                ctx.failed(error);
                (0, 0, None)
            }
        };
        // Windows junctions and mount points can otherwise escape the selected tree or form a cycle.
        #[cfg(windows)]
        let is_link = {
            use std::os::windows::fs::MetadataExt;
            is_link || md.as_ref().is_ok_and(|m| m.file_attributes() & 0x400 != 0)
        };
        // The index takes none with a longer path (`push_full`), and has the entries by their number here.
        if is_dir && !ctx.has_room_for(dir.as_os_str().len() + 1 + name.len()) {
            left_out(dir.as_os_str().as_encoded_bytes());
            ctx.errors.fetch_add(1, Ordering::Relaxed);
            continue;
        }
        if is_dir && !is_link && !ctx.no_subfolders && (ctx.root_dev.is_none() || dev == ctx.root_dev) {
            let found = ctx.next_id.load(Ordering::Relaxed);
            if ctx.bounds.allow(md.as_ref().ok().and_then(identity), found) {
                subdirs.push((count, dir.join(&name)));
            } else {
                ctx.failed(&io::Error::other("the folder is in too many places"));
            }
        }
        let flags = if is_dir { FLAG_DIR } else { 0 } | if is_link { FLAG_SYMLINK } else { 0 };
        pack(&mut entries, name.as_encoded_bytes(), (size, mtime, flags, perm, stamps));
        count += 1;
        name_bytes += name.len() as u64 + 1;
    }
    if count == 0 {
        return;
    }
    ctx.name_bytes.fetch_add(name_bytes, Ordering::Relaxed);
    let base = ctx.next_id.fetch_add(count as u64, Ordering::Relaxed);
    if base + count as u64 >= u64::from(u32::MAX) {
        ctx.full.store(true, Ordering::Relaxed);
        return;
    }
    let base = base as u32;
    ctx.batches.lock().unwrap_or_else(|e| e.into_inner()).push(Batch {
        base,
        parent: id,
        entries: entries.into(),
    });
    for (k, path) in subdirs {
        let child = base + k as u32;
        enqueue(path, child);
    }
}

/// Indexes everything under `root`. Entry 0 is `root` itself, named by its absolute path. On Linux no part of `root` may
/// be a symbolic link.
pub fn walk(root: &Path, opts: &WalkOptions) -> io::Result<(Index, WalkStats)> {
    walk_with(root, opts, u64::MAX, |ctx, root| {
        let threads = opts.threads.unwrap_or(0);
        let pool = rayon::ThreadPoolBuilder::new().num_threads(threads).build().map_err(io::Error::other)?;
        pool.scope(|scope| visit_parallel(scope, ctx, root, 0));
        Ok(())
    })
}

fn visit_parallel<'s>(scope: &rayon::Scope<'s>, ctx: &'s Ctx, dir: PathBuf, id: u32) {
    visit(ctx, dir, id, |path, child| scope.spawn(move |s| visit_parallel(s, ctx, path, child)));
}

/// Walks on the calling thread, preserving its Windows impersonation token.
#[cfg(windows)]
pub fn walk_current_thread(root: &Path, opts: &WalkOptions, budget: u64) -> io::Result<(Index, WalkStats)> {
    walk_with(root, opts, budget, |ctx, root| {
        let mut pending = vec![(root, 0)];
        while let Some((dir, id)) = pending.pop() {
            if ctx.full.load(Ordering::Relaxed) {
                break;
            }
            if opts.stop.as_ref().is_some_and(|stop| stop.load(Ordering::Relaxed)) {
                return Err(io::Error::new(
                    io::ErrorKind::Interrupted,
                    "nobody waits for the index any more",
                ));
            }
            visit(ctx, dir, id, |path, child| pending.push((path, child)));
        }
        Ok(())
    })
}

fn walk_with(
    root: &Path,
    opts: &WalkOptions,
    budget: u64,
    scan: impl FnOnce(&Ctx, PathBuf) -> io::Result<()>,
) -> io::Result<(Index, WalkStats)> {
    let started = Instant::now();
    let root = std::path::absolute(root)?;
    #[cfg(target_os = "linux")]
    let root_md = everywhere_sys::metadata_without_links(&root)?;
    #[cfg(not(target_os = "linux"))]
    let root_md = fs::metadata(&root)?;
    if !root_md.is_dir() {
        return Err(io::Error::new(io::ErrorKind::NotADirectory, "walk root is not a directory"));
    }
    let ctx = Ctx {
        next_id: AtomicU64::new(1),
        name_bytes: AtomicU64::new(0),
        batches: Mutex::new(Vec::new()),
        errors: AtomicU64::new(0),
        failures: AtomicU64::new(0),
        dirs: AtomicU64::new(0),
        full: AtomicBool::new(false),
        remaining_bytes: (budget != u64::MAX).then(|| AtomicU64::new(budget)),
        root_dev: if opts.same_device { device(&root_md) } else { None },
        skip_root_names: opts.skip_root_names.clone(),
        away: opts.away.clone(),
        progress: opts.progress.clone(),
        no_subfolders: opts.no_subfolders,
        long_paths: AtomicUsize::new(0),
        #[cfg(target_os = "linux")]
        bounds: Bounds::of(&root),
        #[cfg(not(target_os = "linux"))]
        bounds: Bounds::default(),
    };
    // A directory walk on Windows needs the verbatim prefix to reach paths over MAX_PATH; the
    // index keeps the ordinary root name, and only the directory reads use the prefixed path.
    #[cfg(windows)]
    let walk_root = long_path(&root);
    #[cfg(not(windows))]
    let walk_root = root.clone();
    scan(&ctx, walk_root)?;
    #[cfg(target_os = "linux")]
    crate::source::still_reading()?;
    if ctx.full.load(Ordering::Relaxed) {
        return Err(io::Error::other("The index is too large. Choose a smaller indexed folder."));
    }

    let mut batches = ctx.batches.into_inner().unwrap_or_else(|e| e.into_inner());
    batches.sort_unstable_by_key(|b| b.base);
    let total = ctx.next_id.load(Ordering::Relaxed) as usize;
    let name_bytes = ctx.name_bytes.load(Ordering::Relaxed) as usize;
    let long_paths = ctx.long_paths.into_inner();
    let mut b =
        IndexBuilder::with_capacity(total, name_bytes + root.as_os_str().len() + 1).checked(long_paths);
    let push_err = |e| io::Error::other(format!("building index: {e}"));
    let name = root.as_os_str().as_encoded_bytes();
    // Query paths use forward slashes, including the chosen Windows root.
    #[cfg(windows)]
    let normalized: Vec<_> =
        name.iter().map(|&byte| if byte == std::path::MAIN_SEPARATOR as u8 { b'/' } else { byte }).collect();
    #[cfg(windows)]
    let name = normalized.as_slice();
    b.push_full(name, NO_PARENT, 0, filetime(&root_md), FLAG_DIR, perm_of(&root_md), stamps_of(&root_md))
        .map_err(push_err)?;
    // Each folder's entries are freed once they are in the index.
    for batch in batches {
        let mut rest = &*batch.entries;
        while let Some((name, (size, mtime, flags, perm, stamps))) = unpack(&mut rest) {
            b.push_full(name, batch.parent, size, mtime, flags, perm, stamps).map_err(push_err)?;
        }
    }
    let index = b.build();
    // Who may enter each directory can depend on its access control list, which the walker reads
    // (Linux only; elsewhere mode bits are all there is).
    #[cfg(target_os = "linux")]
    let index = {
        let mut index = index;
        index.set_away(opts.away.clone().into());
        if opts.no_acls { index } else { index.attach_acls(&[]) }
    };
    let stats = WalkStats {
        entries: index.len() as u64,
        dirs: ctx.dirs.load(Ordering::Relaxed),
        errors: ctx.errors.load(Ordering::Relaxed),
        failures: ctx.failures.load(Ordering::Relaxed),
        elapsed: started.elapsed(),
    };
    Ok((index, stats))
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::SearchOptions;
    #[cfg(target_os = "linux")]
    use std::fs;

    #[test]
    fn packed_entries_come_out_as_they_went_in() {
        let perm = |uid, gid, mode| Perm { uid, gid, mode };
        let dates =
            |created, accessed, changed, attrs| Stamps { created, accessed, changed, attrs, recent: 0 };
        let entries: [(&[u8], Meta); 4] = [
            (b"a file.txt", (1234, 133_000_000_000_000_000, 0, perm(1000, 1000, 0o644), dates(1, 2, 3, 32))),
            (b"", (0, 0, FLAG_DIR, perm(0, 0, 0), Stamps::default())),
            (
                b"\xff\x80",
                (u64::MAX, i64::MIN, 255, perm(u32::MAX, 7, u16::MAX), dates(i64::MAX, -1, 0, u32::MAX)),
            ),
            (b"last", (5, -1, FLAG_SYMLINK, perm(1, u32::MAX, 1), dates(i64::MIN, i64::MAX, 1, 0))),
        ];
        let mut packed = Vec::new();
        for &(name, meta) in &entries {
            pack(&mut packed, name, meta);
        }
        let mut rest = &*packed;
        for expected in entries {
            assert_eq!(unpack(&mut rest), Some(expected));
        }
        assert_eq!(unpack(&mut rest), None);
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn a_folder_is_gone_into_a_few_times_at_most() {
        let times = |bounds: &Bounds, folder| (0..100).filter(|_| bounds.allow(Some(folder), 1)).count();
        let ext4 = Bounds::new(0xEF53, 1 << 20);
        assert_eq!((times(&ext4, (1, 2)), times(&ext4, (1, 3)), times(&ext4, (2, 2))), (8, 8, 8));
        assert!(ext4.allow(Some((1, 4)), u64::MAX));
        // A FUSE file system may give all its folders one number.
        assert_eq!(times(&Bounds::new(0x6573_5546, 1 << 20), (1, 1)), 100);
        // 2 MB of FAT have room for 65,536 entries, and a large volume is not believed without end.
        let fat = Bounds::new(0x4D44, 2 << 20);
        assert!(fat.allow(Some((1, 1)), 65_536) && !fat.allow(Some((1, 2)), 65_537));
        assert!(!Bounds::new(0x2011_BAB0, u64::MAX).allow(Some((1, 1)), 4_000_001));
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn lists_of_a_very_deep_tree_are_asked_for_quickly() {
        let mut b = IndexBuilder::with_capacity(2_001, 20_001);
        let mut parent = NO_PARENT;
        for id in 0..=2_000 {
            let name: &[u8] = if id == 0 { b"/nowhere-at-all" } else { b"folder" };
            b.push_full(name, parent, 0, 0, FLAG_DIR, Perm::OPEN, Stamps::default()).unwrap();
            parent = id;
        }
        let started = Instant::now();
        let index = b.build().attach_acls(&[]);
        assert!(index.acl(2_000).is_none() && started.elapsed() < Duration::from_secs(5));
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn walks_as_deep_as_an_index_goes() {
        let top = std::env::temp_dir().join(format!("everywhere-depth-{}", std::process::id()));
        fs::create_dir(&top).unwrap();
        let name = "d".repeat(99);
        // Each made in the one before: no path that long can be given.
        let made = std::process::Command::new("python3")
            .args(["-c", "import os,sys\nos.chdir(sys.argv[1])\nfor _ in range(200): os.mkdir(sys.argv[2]); os.chdir(sys.argv[2]); open('f', 'w').close()"])
            .args([top.as_os_str(), name.as_ref()])
            .status();
        let walked = walk(&top, &WalkOptions::default());
        fs::remove_dir_all(&top).unwrap();
        if !made.is_ok_and(|status| status.success()) {
            return; // no Python here
        }
        let (index, stats) = walked.unwrap();
        let deep = (crate::LONGEST_PATH - top.as_os_str().len()) / 100;
        assert_eq!((index.len(), stats.errors, stats.failures), (1 + deep * 2, 1, 0));
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn a_direct_read_at_the_end_of_all_numbers_is_refused() {
        use crate::source::{DirectFile, ReadAt};
        let file = std::env::temp_dir().join(format!("everywhere-direct-{}", std::process::id()));
        fs::write(&file, b"x").unwrap();
        let opened = DirectFile::open(&file);
        fs::remove_file(&file).unwrap();
        // Some file systems in memory have no direct reads.
        let Ok(direct) = opened else { return };
        assert!(direct.read_exact_at(&mut [0; 8], u64::MAX - 20).is_err());
    }

    #[test]
    fn walks_a_tree() {
        let root = std::env::temp_dir().join(format!("everywhere-walk-{}", std::process::id()));
        let _ = fs::remove_dir_all(&root);
        fs::create_dir_all(root.join("a/b")).unwrap();
        fs::create_dir_all(root.join("empty")).unwrap();
        fs::write(root.join("top.txt"), b"12345").unwrap();
        fs::write(root.join("a/b/Deep File.bin"), b"xyz").unwrap();

        let (idx, stats) = walk(&root, &WalkOptions::default()).unwrap();
        fs::remove_dir_all(&root).unwrap();

        assert_eq!(stats.entries, 6); // root, a, b, empty, top.txt, Deep File.bin
        assert_eq!((stats.dirs, stats.errors), (4, 0));
        let hit = idx.search("deep file", SearchOptions::default());
        assert_eq!(hit.len(), 1);
        let sep = std::path::MAIN_SEPARATOR;
        // The chosen root is stored with forward slashes on Windows (see `walk`); the names under it join with the
        // native separator.
        let root_text = if cfg!(windows) {
            root.display().to_string().replace('\\', "/")
        } else {
            root.display().to_string()
        };
        let want = format!("{root_text}{sep}a{sep}b{sep}Deep File.bin");
        assert_eq!(idx.path_lossy(hit[0]), want);
        assert_eq!(idx.size(hit[0]), 3);
        assert!(idx.mtime(hit[0]) > 131_000_000_000_000_000); // after 2016 as a FILETIME
        let top = idx.search("top.txt", SearchOptions::default())[0];
        assert_eq!((idx.size(top), idx.parent(top), idx.is_dir(top)), (5, Some(0), false));
        for id in 1..idx.len() as u32 {
            assert!(idx.parent(id).unwrap() < id);
        }
    }

    // #97: a file another program holds open while writing keeps size 0 in its folder's listing until it is closed;
    // Everything reads the current size from the MFT.
    #[cfg(windows)]
    #[test]
    fn a_file_open_for_writing_has_its_current_size() {
        use std::io::Write;
        let root = std::env::temp_dir().join(format!("everywhere-walk-open-{}", std::process::id()));
        let _ = fs::remove_dir_all(&root);
        fs::create_dir_all(&root).unwrap();
        let mut open = fs::File::create(root.join("growing.log")).unwrap();
        open.write_all(&[b'x'; 100_000]).unwrap();
        open.flush().unwrap();
        fs::write(root.join("empty.txt"), b"").unwrap();
        let listed = fs::read_dir(&root).unwrap().flatten().find(|e| e.file_name() == "growing.log").unwrap();
        let (idx, _) = walk(&root, &WalkOptions::default()).unwrap();
        let id = |name: &str| (0..idx.len() as u32).find(|&id| idx.name(id) == name.as_bytes()).unwrap();
        let (growing, empty) = (idx.size(id("growing.log")), idx.size(id("empty.txt")));
        drop(open);
        fs::remove_dir_all(&root).unwrap();
        eprintln!("listing says {}, index says {growing}", listed.metadata().unwrap().len());
        assert_eq!(growing, 100_000);
        assert_eq!(empty, 0);
    }

    #[test]
    fn rejects_a_file_root() {
        let f = std::env::temp_dir().join(format!("everywhere-walk-file-{}", std::process::id()));
        fs::write(&f, b"").unwrap();
        assert!(walk(&f, &WalkOptions::default()).is_err());
        fs::remove_file(&f).unwrap();
    }

    /// Paths over MAX_PATH are what Everything's MFT read sees and a plain directory walk misses.
    #[cfg(windows)]
    #[test]
    fn walks_directories_over_max_path() {
        let base = std::env::temp_dir().join(format!("everywhere-walk-long-{}", std::process::id()));
        let _ = fs::remove_dir_all(long_path(&base));
        let mut deep = base.clone();
        while deep.as_os_str().len() < 300 {
            deep.push("deep_folder_0123456789");
        }
        fs::create_dir_all(long_path(&deep)).unwrap();
        fs::write(long_path(&deep.join("found.txt")), b"x").unwrap();
        let (index, stats) = walk(&base, &WalkOptions::default()).unwrap();
        let _ = fs::remove_dir_all(long_path(&base));

        assert_eq!(stats.errors, 0, "errors from a path over MAX_PATH");
        assert!(index.search("found.txt", SearchOptions::default()).len() == 1);
        // The index keeps the ordinary root name, without the verbatim prefix.
        assert!(!index.name(0).starts_with(br"\\?\"));
    }

    /// A directory junction or mount point is a reparse point. Rust reports it as a symlink and not a
    /// directory, but its DIRECTORY attribute makes it a folder, the way Everything and `folder:` count
    /// it; a broken junction still is one. The walk does not enter it, so the target is read once.
    #[cfg(windows)]
    #[test]
    fn junctions_are_folders_and_are_not_entered() {
        let root = std::env::temp_dir().join(format!("everywhere-walk-junction-{}", std::process::id()));
        let _ = fs::remove_dir_all(&root);
        fs::create_dir_all(root.join("real")).unwrap();
        fs::write(root.join("real").join("inside.txt"), b"x").unwrap();
        // `mklink /J` needs no privilege, unlike a file or directory symbolic link, and it creates the
        // junction even when its target does not exist, which is the broken case.
        let junction = |link: &str, target: &str| {
            let status = std::process::Command::new("cmd")
                .arg("/c")
                .arg("mklink")
                .arg("/J")
                .arg(root.join(link))
                .arg(root.join(target))
                .output()
                .expect("run cmd")
                .status;
            assert!(status.success(), "mklink /J {link} failed");
        };
        junction("junction", "real");
        junction("broken", "missing");

        let (index, stats) = walk(&root, &WalkOptions::default()).unwrap();
        // Remove the reparse points themselves first; a recursive delete is not needed for them.
        let _ = fs::remove_dir(root.join("junction"));
        let _ = fs::remove_dir(root.join("broken"));
        let _ = fs::remove_dir_all(&root);

        let find =
            |name: &str| (0..index.len() as u32).find(|&id| index.name(id) == name.as_bytes()).unwrap();
        for name in ["junction", "broken"] {
            let id = find(name);
            assert!(index.is_dir(id), "{name} must be a folder");
            assert_ne!(index.flags(id) & FLAG_SYMLINK, 0, "{name} stays a reparse point");
            assert_eq!(index.size(id), 0, "{name} has no size of its own");
        }
        // The junction's target is not walked a second time.
        assert_eq!(index.search("inside.txt", SearchOptions::default()).len(), 1);
        assert_eq!(stats.entries, 5); // root, real, inside.txt, junction, broken
        assert_eq!(stats.errors, 0);
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn a_folder_list_on_disk_decides_who_gets_in() {
        use std::os::unix::fs::PermissionsExt;
        use std::process::Command;
        // The `setfacl` tool comes from the acl package, which a minimal image may not have.
        if Command::new("setfacl").arg("--version").output().is_err() {
            eprintln!("skipping: setfacl is not installed");
            return;
        }
        let root = std::env::temp_dir().join(format!("everywhere-walk-acl-{}", std::process::id()));
        let _ = fs::remove_dir_all(&root);
        for (name, mode) in [("granted", 0o700), ("denied", 0o777)] {
            let dir = root.join(name);
            fs::create_dir_all(&dir).unwrap();
            fs::write(dir.join(format!("{name}.txt")), b"x").unwrap();
            fs::set_permissions(&dir, fs::Permissions::from_mode(mode)).unwrap();
        }
        // 12345 may enter the closed folder and is barred from the open one; 54321 gets the reverse.
        let acl = |dir: &str, entry: &str| {
            let status = Command::new("setfacl").args(["-m", entry]).arg(root.join(dir)).status().unwrap();
            assert!(status.success(), "setfacl failed");
        };
        acl("granted", "u:12345:rwx");
        acl("denied", "u:12345:---");
        let (idx, _) = walk(&root, &WalkOptions::default()).unwrap();
        fs::remove_dir_all(&root).unwrap();

        let find = |name: &str| (0..idx.len() as u32).find(|&id| idx.name(id) == name.as_bytes()).unwrap();
        let granted = find("granted");
        let denied = find("denied");
        let granted_file = find("granted.txt");
        let denied_file = find("denied.txt");
        assert!(idx.acl(granted).is_some(), "the walker stores the list it found");
        assert!(idx.acl(denied).is_some());
        let visible = |uid: u32, id: u32| idx.is_visible(&idx.visible_to(uid, &[uid]), id);
        // A folder's own name is listed in its parent; the list decides what is inside it.
        assert!(visible(12345, granted_file), "the list opens a folder the mode bits close");
        assert!(!visible(12345, denied_file), "the list closes a folder the mode bits open");
        assert!(!visible(54321, granted_file));
        assert!(visible(54321, denied_file));
        assert!(visible(0, granted_file) && visible(0, denied_file));
    }
}
