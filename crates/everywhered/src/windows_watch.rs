//! Live updates for a Windows folder index that this process owns.
//!
//! `ReadDirectoryChangesW` reports every change below the indexed root, so the backend can apply
//! what happened instead of reading the whole tree again. A snapshot fetched from the service or a
//! helper is not watched: that process holds the scan, and its protocol carries whole snapshots only.
//!
//! A whole volume whose USN journal this process may read (one running as administrator, or through the service in the
//! Service mode) is followed through the journal instead, as Everything does: it does not overflow, and it holds what changed while the backend was not
//! running, so a restart replays that instead of reading the drive again.

use std::collections::HashMap;
use std::os::windows::fs::MetadataExt;
use std::path::{Path, PathBuf};
use std::sync::Arc;
use std::sync::atomic::{AtomicUsize, Ordering};
use std::time::Duration;

use everywhere_core::{Change, FLAG_DIR, FLAG_SYMLINK, Perm, Stamps, WalkOptions};
use everywhere_sys::{
    ADDED, DriveRoot, MODIFIED, REMOVED, RENAMED_FROM, RENAMED_TO, RecursiveWatch, list_folder, open_in,
};

use crate::standalone::{FolderIndex, parent_is_listable};
use crate::usn::Position;

/// One watch per indexed root, so changes are found however soon they happen.
#[cfg_attr(not(test), allow(dead_code))]
pub(crate) fn start(state: &Arc<FolderIndex>) {
    start_from(state, None);
}

/// The same, with the journal positions a restart replays from (`FolderIndex::resume_positions`); a followed volume
/// without one starts at the journal's end.
pub(crate) fn start_from(
    state: &Arc<FolderIndex>,
    resume: Option<&std::collections::BTreeMap<String, Position>>,
) {
    for root in state.watch_roots() {
        let state = Arc::clone(state);
        let followed = crate::usn::drive_of_root(&root).and_then(|drive| {
            let journal = state.journal_query(&drive).ok()??;
            let from = resume
                .and_then(|r| r.get(&drive))
                .filter(|p| p.id == journal.id)
                .map_or(journal.next_usn, |p| p.next);
            Some((drive, Position { id: journal.id, next: from }))
        });
        let spawned =
            std::thread::Builder::new().name("everywhere-watch".into()).spawn(move || match followed {
                Some((drive, from)) => follow(state, root, drive, from),
                None => run(state, root),
            });
        if let Err(error) = spawned {
            eprintln!("everywhere: live updates are off: {error}");
        }
    }
}

/// How many changes may wait to be looked at, some 200 bytes each.
const MOST_WAITING: usize = 500_000;

/// When the drives are read again after changes were lost: at once the first time, then ever less often while it goes on
/// happening. Each time takes as much memory again as the index, and keeps the disks busy.
#[derive(Default)]
struct Lost {
    noted: bool,
    last: Option<std::time::Instant>,
    gap: Duration,
}

impl Lost {
    fn note(&mut self) {
        self.noted = true;
    }

    fn due(&mut self, now: std::time::Instant) -> bool {
        let since = self.last.map(|last| now.saturating_duration_since(last));
        if !self.noted || since.is_some_and(|since| since < self.gap) {
            return false;
        }
        let calm = since.is_none_or(|since| since > self.gap * 4);
        self.gap = if calm { Duration::from_secs(60) } else { (self.gap * 2).min(Duration::from_secs(1800)) };
        self.last = Some(now);
        self.noted = false;
        true
    }
}

fn run(state: Arc<FolderIndex>, root: PathBuf) {
    let setting = state.watch_setting(&root);
    let watch = match RecursiveWatch::with_buffer(&root, setting.buffer_kb as usize * 1024) {
        Ok(watch) => watch,
        Err(error) => {
            eprintln!("everywhere: no live updates for {}: {error}", root.display());
            return;
        }
    };
    // Read in a thread of its own: while a batch is looked at and applied, the system goes on filling the buffer, and one
    // that is full costs a scan of everything.
    let waiting = Arc::new(AtomicUsize::new(0));
    let (sender, batches) = std::sync::mpsc::channel();
    let reader = {
        let waiting = Arc::clone(&waiting);
        move || {
            loop {
                let mut batch = watch.next();
                let failed = batch.is_err();
                if let Ok(changes) = &mut batch {
                    // Too many to keep: as a full buffer.
                    if waiting.load(Ordering::Relaxed) > MOST_WAITING {
                        changes.clear();
                    }
                    waiting.fetch_add(changes.len(), Ordering::Relaxed);
                }
                if sender.send(batch).is_err() {
                    return;
                }
                if failed {
                    std::thread::sleep(Duration::from_secs(2));
                }
            }
        }
    };
    if let Err(error) = std::thread::Builder::new().name("everywhere-changes".into()).spawn(reader) {
        eprintln!("everywhere: no live updates for {}: {error}", root.display());
        return;
    }
    follow_batches(&state, &root, setting.rescan_on_full, &batches, &waiting);
}

type Batch = std::io::Result<Vec<(u32, PathBuf)>>;

/// Applies what a watch reports until it ends. An empty batch is a buffer that was full.
pub(crate) fn follow_batches(
    state: &Arc<FolderIndex>,
    root: &Path,
    rescan_on_full: bool,
    batches: &std::sync::mpsc::Receiver<Batch>,
    waiting: &AtomicUsize,
) {
    // Removals of the last moments: a move to another folder is reported as a removal and an addition, often in two
    // batches.
    let mut removed: Vec<(std::time::Instant, PathBuf)> = Vec::new();
    let mut lost = Lost::default();
    // What ended the gathering of a batch: it comes next.
    let mut next: Option<Batch> = None;
    loop {
        if lost.due(std::time::Instant::now()) {
            state.rescan();
        }
        let mut batch = match next.take().map_or_else(|| batches.recv_timeout(Duration::from_secs(1)), Ok) {
            Ok(batch) => batch,
            Err(std::sync::mpsc::RecvTimeoutError::Timeout) => continue,
            Err(std::sync::mpsc::RecvTimeoutError::Disconnected) => return,
        };
        // All that came meanwhile goes in at once: the system reports files made one after the other in batches of one or
        // two, and each batch costs a copy of the index while something searches.
        if let Ok(changes) = &mut batch
            && !changes.is_empty()
        {
            // No more than that at once: in a flood it would never end.
            while changes.len() < MOST_WAITING {
                match batches.try_recv() {
                    Err(_) => break,
                    Ok(Ok(more)) if !more.is_empty() => changes.extend(more),
                    Ok(other) => {
                        next = Some(other);
                        break;
                    }
                }
            }
            waiting.fetch_sub(changes.len(), Ordering::Relaxed);
        }
        match batch {
            // The buffer filled before it was read: what changed is not known. Read the tree again, or (Rescan on full
            // buffer off) say so and go on.
            Ok(batch) if batch.is_empty() => {
                if rescan_on_full {
                    eprintln!(
                        "everywhere: the change buffer of {} was full; reading it again",
                        root.display()
                    );
                    lost.note();
                } else {
                    eprintln!(
                        "everywhere: the change buffer of {} was full; some changes were missed",
                        root.display()
                    );
                }
            }
            Ok(batch) => {
                let mut changes = Vec::new();
                // One listability test per folder for the whole batch.
                let mut listed = HashMap::new();
                // A rename comes as the old name, then at once the new one; a move to another folder as the removal of
                // the old path and, a moment later (after changes to the folders, maybe in the next batch), the
                // addition of the same name elsewhere. Either pair is one entry in the journal.
                let mut renames = Vec::new();
                let mut from: Option<PathBuf> = None;
                removed.retain(|(when, _)| when.elapsed() < Duration::from_secs(2));
                for (action, path) in batch {
                    match action {
                        RENAMED_FROM => from = Some(path.clone()),
                        RENAMED_TO => {
                            if let Some(old) = from.take() {
                                renames.push((index_path(&old), index_path(&path)));
                            }
                        }
                        REMOVED => removed.push((std::time::Instant::now(), path.clone())),
                        ADDED => {
                            if let Some(at) = removed.iter().rposition(|(_, old)| {
                                old.file_name() == path.file_name() && old.parent() != path.parent()
                            }) {
                                renames.push((index_path(&removed.remove(at).1), index_path(&path)));
                            }
                        }
                        _ => {}
                    }
                    changes.extend(changes_for(action, &path, &mut listed));
                }
                if !changes.is_empty() {
                    state.apply_live_moved(changes, renames);
                }
            }
            Err(error) => {
                // A failure or an overflowed buffer means the index can no longer be trusted.
                eprintln!(
                    "everywhere: change notifications for {} stopped: {error}; reading the tree again",
                    root.display()
                );
                lost.note();
            }
        }
    }
}

/// Follows a volume's journal from `from`, turning what it records into changes. When the journal goes away or is made
/// again, the folders are watched instead; when it lost records not yet read, the drive is read again.
fn follow(state: Arc<FolderIndex>, root: PathBuf, drive: String, from: Position) {
    let mut next = from.next;
    let mut said = false;
    loop {
        let journal = match state.journal_query(&drive) {
            Ok(Some(journal)) if journal.id == from.id => journal,
            // The service may be restarting (an update): wait for it rather than read the drive again.
            Err(error) if state.journal_via_service() => {
                if !said {
                    eprintln!(
                        "everywhere: the USN journal of {drive} could not be asked of the service: {error}"
                    );
                    said = true;
                }
                std::thread::sleep(Duration::from_secs(2));
                continue;
            }
            // It ended: what it read stays, and what this process may see goes on being followed.
            Err(error) if state.has_helper() => {
                eprintln!(
                    "everywhere: the indexing process does not answer for {drive}: {error}; watching the folders instead"
                );
                return run(state, root);
            }
            other => {
                eprintln!(
                    "everywhere: the USN journal of {drive} changed ({other:?}); watching the folders instead"
                );
                state.rescan();
                return run(state, root);
            }
        };
        said = false;
        if next < journal.first_usn {
            eprintln!(
                "everywhere: the USN journal of {drive} dropped changes not yet read; reading the drive again"
            );
            state.rescan();
            next = journal.next_usn;
        }
        if next >= journal.next_usn {
            std::thread::sleep(Duration::from_millis(250));
            continue;
        }
        match state.journal_read(&drive, &journal, next, 50_000) {
            Ok(batch) => {
                let mut changes = Vec::new();
                changes.extend(batch.found);
                changes.extend(changes_of(&batch.changes));
                let renames =
                    batch.renames.iter().map(|(old, new)| (index_path(old), index_path(new))).collect();
                let changed = !changes.is_empty();
                if changed {
                    state.apply_live_moved(changes, renames);
                }
                next = batch.after;
                // After the batch is applied, so a save never keeps a position ahead of the index.
                state.usn_applied(&drive, Position { id: journal.id, next }, changed);
                if !batch.read_any {
                    std::thread::sleep(Duration::from_millis(250));
                }
            }
            // A folder with more in it than an answer holds was moved: the drive is read again.
            Err(error) if error.to_string() == crate::windows_index::TOO_MANY_CHANGES => {
                state.rescan();
                next = journal.next_usn;
            }
            Err(error) => {
                eprintln!("everywhere: the USN journal of {drive} could not be read: {error}");
                std::thread::sleep(Duration::from_secs(2));
            }
        }
    }
}

/// What is now at the paths a journal says changed (`usn::changed_paths`), with this process's rights.
pub(crate) fn changes_of(paths: &[(bool, PathBuf)]) -> Vec<Change> {
    let mut listed = HashMap::new();
    let look =
        |(made, path): &(bool, PathBuf)| changes_for(if *made { ADDED } else { MODIFIED }, path, &mut listed);
    paths.iter().flat_map(look).collect()
}

/// The same for a process with more rights than those it answers, the service or an administrator's: no link is followed
/// anywhere in a path, since an account can turn a folder of its own into one between the change and this look. What is
/// behind one is gone from where it was. `most` is how many bytes one of them may take in an answer: a folder moved in with
/// more in it is an error at once.
pub(crate) fn changes_without_links(
    letter: char,
    paths: &[(bool, PathBuf)],
    most: u64,
) -> std::io::Result<Vec<Change>> {
    let drive = DriveRoot::open(letter)?;
    let mut listable = HashMap::new();
    let mut out = Vec::new();
    for (made, path) in paths {
        let Ok(inside) = path.strip_prefix(format!("{letter}:\\")) else { continue };
        let mut in_listed = |inside: &Path| {
            let Some(parent) = inside.parent() else { return true };
            *listable.entry(parent.to_path_buf()).or_insert_with(|| drive.look(parent, true).is_ok())
        };
        match drive.look(inside, false).and_then(|file| file.metadata()) {
            // As in `changes_for`: a name in a folder that cannot be listed stays as the index has it.
            Ok(_) if !in_listed(inside) => {}
            Err(error) if error.kind() == std::io::ErrorKind::PermissionDenied && !in_listed(inside) => {}
            Err(_) => out.push(Change::Remove { path: index_path(path) }),
            Ok(metadata) => {
                let whole = *made && metadata.file_attributes() & (0x10 | 0x400) == 0x10;
                let tree = if whole { tree_without_links(&drive, inside, path, most)? } else { Vec::new() };
                // `mklink /J` makes a folder and then makes it a junction: taken as it is now.
                let now = if whole {
                    drive.look(inside, false).and_then(|file| file.metadata()).ok()
                } else {
                    None
                };
                let now = now.unwrap_or(metadata);
                out.push(upsert(path, &now));
                if now.file_attributes() & 0x400 == 0 {
                    out.extend(tree);
                }
            }
        }
    }
    Ok(out)
}

/// All that is in the folder `inside` the drive, whose whole path is `path`, a folder before what is in it.
fn tree_without_links(
    drive: &DriveRoot,
    inside: &Path,
    path: &Path,
    most: u64,
) -> std::io::Result<Vec<Change>> {
    let mut out = Vec::new();
    let mut bytes = 0;
    let Ok(top) = drive.look(inside, true) else { return Ok(out) };
    let mut folders = vec![(top, index_path(path))];
    while let Some((folder, path)) = folders.pop() {
        for entry in list_folder(&folder).unwrap_or_default() {
            let mut path = path.clone();
            path.push(b'/');
            path.extend_from_slice(entry.name.as_encoded_bytes());
            bytes += path.len() as u64 + 50;
            if bytes > most {
                return Err(std::io::Error::other(crate::windows_index::TOO_MANY_CHANGES));
            }
            let (mut mtime, mut accessed) = (entry.written, entry.accessed);
            let (directory, link) = (entry.attributes & 0x10 != 0, entry.attributes & 0x400 != 0);
            if directory
                && !link
                && let Ok(below) = open_in(&folder, &entry.name, true)
            {
                // The list of a folder can be behind with the dates of the folders in it.
                if let Ok(metadata) = below.metadata() {
                    mtime = metadata.last_write_time() as i64;
                    accessed = metadata.last_access_time() as i64;
                }
                folders.push((below, path.clone()));
            }
            out.push(Change::Upsert {
                path,
                size: if directory { 0 } else { entry.size },
                mtime,
                flags: if directory { FLAG_DIR } else { 0 } | if link { FLAG_SYMLINK } else { 0 },
                perm: Perm::OPEN,
                stamps: Stamps {
                    created: entry.created,
                    accessed,
                    changed: 0,
                    attrs: entry.attributes,
                    recent: 0,
                },
            });
        }
    }
    Ok(out)
}

/// What a rescan of `root` finds different from `index`, as changes: entries made, changed (size, date or
/// attributes) or gone. A folder not in the index is read whole. With `fast`, a folder whose date is the one the index
/// has is not read again (its own entries are kept as they are), though the folders inside it are still looked at.
pub(crate) fn rescan_changes(
    root: &Path,
    index: &everywhere_core::Index,
    fast: bool,
    subfolders: bool,
) -> Vec<Change> {
    let mut key = index_path(root);
    if key.len() > 3 && key.ends_with(b"/") {
        key.pop();
    }
    if key.len() == 2 {
        key.push(b'/');
    }
    let mut changes = Vec::new();
    let mut listed = HashMap::new();
    let Some(top) = index.find_paths(&[key.as_slice()]).pop().flatten() else {
        return changes_for(ADDED, root, &mut listed);
    };
    let mut children: HashMap<u32, Vec<u32>> = HashMap::new();
    for id in 0..index.len() as u32 {
        if !index.is_deleted(id)
            && let Some(parent) = index.parent(id)
        {
            children.entry(parent).or_default().push(id);
        }
    }
    let followed = |id: u32| index.is_dir(id) && index.flags(id) & FLAG_SYMLINK == 0;
    let mut folders = vec![top];
    while let Some(folder) = folders.pop() {
        let path = PathBuf::from(String::from_utf8_lossy(&index.path_bytes(folder)).replace('/', "\\"));
        let kids = children.remove(&folder).unwrap_or_default();
        let metadata = std::fs::symlink_metadata(&path);
        if fast && metadata.as_ref().is_ok_and(|m| m.last_write_time() as i64 == index.mtime(folder)) {
            folders.extend(kids.into_iter().filter(|&k| subfolders && followed(k)));
            continue;
        }
        let Ok(entries) = std::fs::read_dir(&path) else {
            // Not one that is only denied to this user: the service has it in its snapshot.
            if metadata.is_err_and(|error| matches!(error.raw_os_error(), Some(2 | 3))) {
                changes.push(Change::Remove { path: slashed(index.path_bytes(folder)) });
            }
            continue;
        };
        // The folder itself, for its new date.
        if let Ok(m) = &metadata
            && m.last_write_time() as i64 != index.mtime(folder)
        {
            changes.push(upsert(&path, m));
        }
        let mut known: HashMap<String, u32> =
            kids.iter().map(|&k| (String::from_utf8_lossy(index.name(k)).to_lowercase(), k)).collect();
        for entry in entries.flatten() {
            let name = entry.file_name().to_string_lossy().to_lowercase();
            let path = entry.path();
            match known.remove(&name) {
                Some(id) => {
                    let Ok(m) = std::fs::symlink_metadata(&path) else { continue };
                    let size = if m.file_attributes() & 0x10 != 0 { 0 } else { m.len() };
                    if size != index.size(id)
                        || m.last_write_time() as i64 != index.mtime(id)
                        || m.file_attributes() != index.attributes(id)
                    {
                        changes.push(upsert(&path, &m));
                    }
                    if subfolders && followed(id) {
                        folders.push(id);
                    }
                }
                None => {
                    let action = if subfolders { ADDED } else { MODIFIED };
                    changes.extend(changes_for(action, &path, &mut listed));
                }
            }
        }
        changes.extend(known.into_values().map(|id| Change::Remove { path: slashed(index.path_bytes(id)) }));
    }
    changes
}

/// The changes one notification stands for: what the path is now, or that it is gone. A directory
/// that was created or moved in gets its contents read too, since nothing described them.
fn changes_for(action: u32, path: &Path, listed: &mut HashMap<PathBuf, bool>) -> Vec<Change> {
    let mut changes = Vec::new();
    let metadata = std::fs::symlink_metadata(path);
    let mut read_tree = false;
    match &metadata {
        Ok(metadata) => {
            // The system reports every change on the volume; a name whose folder this user cannot
            // list was not in the index and must not enter it.
            if !parent_listed(path, listed) {
                return changes;
            }
            changes.push(upsert(path, metadata));
            let reparse = metadata.file_attributes() & 0x400 != 0;
            read_tree = metadata.is_dir() && !reparse && matches!(action, ADDED | RENAMED_TO);
        }
        // In a folder this user cannot list: the index may have it from the file table, and it is not known to be gone.
        Err(error)
            if error.kind() == std::io::ErrorKind::PermissionDenied
                && !matches!(action, REMOVED | RENAMED_FROM)
                && !parent_listed(path, listed) => {}
        Err(_) => changes.push(Change::Remove { path: index_path(path) }),
    }
    if read_tree && let Ok((tree, _)) = everywhere_core::walk(path, &WalkOptions::default()) {
        // `mklink /J` makes a folder and then makes it a junction: one that became a reparse point while it was read
        // was read through, so what was read is dropped and the junction is taken as it is now.
        if let Ok(now) = std::fs::symlink_metadata(path)
            && now.file_attributes() & 0x400 != 0
        {
            changes.clear();
            changes.push(upsert(path, &now));
            return changes;
        }
        for id in 1..tree.len() as u32 {
            changes.push(Change::Upsert {
                path: tree
                    .path_bytes(id)
                    .into_iter()
                    .map(|byte| if byte == b'\\' { b'/' } else { byte })
                    .collect(),
                size: tree.size(id),
                mtime: tree.mtime(id),
                flags: tree.flags(id),
                perm: tree.perm(id),
                stamps: tree.stamps(id),
            });
        }
    }
    changes
}

/// Whether the folder holding `path` can be listed, remembered for the rest of the batch.
fn parent_listed(path: &Path, cache: &mut HashMap<PathBuf, bool>) -> bool {
    match path.parent() {
        Some(parent) => *cache.entry(parent.to_path_buf()).or_insert_with(|| parent_is_listable(path)),
        None => true,
    }
}

/// The index keeps paths separated by `/`, with the root written that way too; the system reports
/// backslashes, and a Windows name cannot contain one, so the swap is safe.
fn index_path(path: &Path) -> Vec<u8> {
    path.as_os_str().as_encoded_bytes().iter().map(|&byte| if byte == b'\\' { b'/' } else { byte }).collect()
}

fn upsert(path: &Path, metadata: &std::fs::Metadata) -> Change {
    let mut flags = 0;
    // A junction or mount point is a reparse point; Rust calls it a symlink and not a directory, but
    // the DIRECTORY attribute is what Everything and `folder:` use. It is not entered below.
    let directory = metadata.file_attributes() & 0x10 != 0;
    if directory {
        flags |= FLAG_DIR;
    }
    if metadata.file_type().is_symlink() || metadata.file_attributes() & 0x400 != 0 {
        flags |= FLAG_SYMLINK;
    }
    Change::Upsert {
        path: index_path(path),
        size: if directory { 0 } else { metadata.len() },
        mtime: metadata.last_write_time() as i64,
        flags,
        perm: Perm::OPEN,
        stamps: Stamps {
            created: metadata.creation_time() as i64,
            accessed: metadata.last_access_time() as i64,
            changed: 0,
            attrs: metadata.file_attributes(),
            recent: 0,
        },
    }
}

/// An index path as the changes carry it: `/` between names (the index joins them with `\` on Windows).
fn slashed(mut path: Vec<u8>) -> Vec<u8> {
    for byte in &mut path {
        if *byte == b'\\' {
            *byte = b'/';
        }
    }
    path
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_service_looks_at_what_changed_and_follows_no_link() {
        use std::fs;
        // Its real name: the temporary folder can come with a short one.
        let base = fs::canonicalize(std::env::temp_dir()).unwrap();
        let base = base.to_string_lossy().trim_start_matches(r"\\?\").to_owned();
        let base = PathBuf::from(base).join(format!("everywhere-no-links-{}", std::process::id()));
        let letter = base.to_string_lossy().chars().next().unwrap().to_ascii_uppercase();
        let (real, other) = (base.join("real"), base.join("other"));
        for folder in [&real.join("deep"), &other.join("deep")] {
            fs::create_dir_all(folder).unwrap();
        }
        for file in [real.join("in.txt"), real.join("deep").join("further.txt")] {
            fs::write(file, b"xyz").unwrap();
        }
        for file in [other.join("in.txt"), other.join("secret.txt"), other.join("deep").join("further.txt")] {
            fs::write(file, b"not to be told").unwrap();
        }
        let paths = [
            (true, real.clone()),
            (false, real.join("in.txt")),
            (false, real.join("deep").join("further.txt")),
        ];
        let look = |most| changes_without_links(letter, &paths, most);
        // The time of access moves with each look.
        let told = |changes: &[Change]| {
            let one = |change: &Change| match change {
                Change::Upsert { path, size, mtime, flags, stamps, .. } => (
                    String::from_utf8_lossy(path).into_owned(),
                    Some((*size, *mtime, *flags, stamps.created, stamps.attrs)),
                ),
                other => (String::from_utf8_lossy(other.path()).into_owned(), None),
            };
            let mut all: Vec<_> = changes.iter().map(one).collect();
            all.sort();
            all
        };
        let found = look(u64::MAX).unwrap();
        assert_eq!(found.len(), 6, "{found:?}");
        assert_eq!(told(&found), told(&changes_of(&paths)), "the same as a look by path");
        assert_eq!(look(200).unwrap_err().to_string(), crate::windows_index::TOO_MANY_CHANGES);
        // Between the change and the look the folder becomes a junction.
        fs::remove_dir_all(&real).unwrap();
        let made =
            std::process::Command::new("cmd").args(["/c", "mklink", "/J"]).args([&real, &other]).output();
        assert!(made.unwrap().status.success());
        assert!(fs::read(real.join("secret.txt")).is_ok(), "the junction leads there");
        let found = told(&look(u64::MAX).unwrap());
        let state = |path: &Path| {
            let path = path.to_string_lossy().replace('\\', "/");
            found
                .iter()
                .filter(|(at, _)| *at == path)
                .map(|(_, state)| state.map(|s| s.2))
                .collect::<Vec<_>>()
        };
        assert_eq!(found.len(), 3, "nothing behind it: {found:?}");
        assert_eq!(state(&real), [Some(FLAG_DIR | FLAG_SYMLINK)]);
        assert_eq!(state(&real.join("in.txt")), [None]);
        assert_eq!(state(&real.join("deep").join("further.txt")), [None]);
        fs::remove_dir(&real).unwrap();
        fs::remove_dir_all(&base).unwrap();
    }

    #[test]
    fn lost_changes_are_made_up_for_ever_less_often() {
        let start = std::time::Instant::now();
        let at = |seconds| start + Duration::from_secs(seconds);
        let mut lost = Lost::default();
        assert!(!lost.due(at(0)));
        lost.note();
        assert!(lost.due(at(1)), "at once");
        assert!(!lost.due(at(200)), "and once for each time");
        lost.note();
        assert!(lost.due(at(201)));
        lost.note();
        assert!(!lost.due(at(250)));
        assert!(lost.due(at(322)), "what waited is not forgotten");
        lost.note();
        assert!(!lost.due(at(500)));
        assert!(lost.due(at(570)));
        lost.note();
        assert!(lost.due(at(10_000)));
        lost.note();
        assert!(lost.due(at(10_061)), "after a calm time it starts over");
    }
}
