//! Live updates: turns the kernel's file system change events into `Change`s
//! for the index.
//!
//! An event says "something happened to this name in this directory". What
//! happened is not taken from the event: the path is looked at as it is now, and
//! the change says "this exists with these properties" or "this is gone". Events
//! can therefore arrive merged, repeated or out of order without harm.
//!
//! btrfs does not allow a whole-file-system watch through a subvolume mount, so a
//! btrfs volume is watched through a mount of its top level and event paths are
//! translated from there to where each subvolume is mounted.

use std::cell::{OnceCell, RefCell};
use std::collections::{BTreeMap, BTreeSet, HashMap, HashSet};
use std::ffi::OsStr;
use std::fs::File;
use std::io;
use std::os::unix::ffi::OsStrExt;
use std::os::unix::fs::{DirEntryExt, MetadataExt};
use std::path::{Path, PathBuf};
use std::sync::Arc;
use std::sync::mpsc::{Receiver, RecvTimeoutError, channel};
use std::time::{Duration, Instant};

use everywhere_sys::{
    ATTRIB, CLOSE_WRITE, CREATE, DELETE, Event, Fanotify, MOVED_FROM, MOVED_TO, ON_DIR, OVERFLOW, RENAME,
    filesystem_id, folds_names, metadata_without_links, open_file_or_folder, open_handle, path_of_folder,
    read_folder, sync_filesystem,
};

use crate::filesystem::{Policies, ScanMethod};
use crate::index::omit;
use crate::machine::INDEXED;
use crate::mounts::{Away, parse_mountinfo, path_holds};
use crate::walk::{filetime, perm_of, stamps_of};
use crate::{Change, FLAG_DIR, FLAG_SYMLINK, Index, LONGEST_PATH, WalkOptions, walk};

/// One file system to watch.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct WatchTarget {
    /// A directory on the file system to place the watch through.
    pub watch_path: PathBuf,
    /// How paths seen through `watch_path` map to the paths the index uses:
    /// `(prefix as seen, prefix in the index)`.
    pub prefixes: Vec<(Vec<u8>, Vec<u8>)>,
    /// Those among them that the index has in that one place only, though a folder around it is in it as well: the
    /// btrfs subvolumes that are mounted by themselves.
    pub alone: BTreeSet<Vec<u8>>,
    /// How those are read, by the prefix in the index, that are not read like the others: the index has a subvolume once for
    /// each way (`way_of`).
    pub ways: BTreeMap<Vec<u8>, u8>,
    /// Names there are found whatever their case, so an event may carry a name as someone typed it.
    pub ignores_case: bool,
    /// They are in some folders of it, maybe: each says so itself.
    pub may_fold: bool,
}

/// Works out what to watch from the text of `/proc/self/mountinfo`.
/// `btrfs_top_level` returns where a btrfs device's top level (`subvolid=5`) is mounted.
pub fn watch_targets(mountinfo: &str, btrfs_top_level: &dyn Fn(&str) -> Option<PathBuf>) -> Vec<WatchTarget> {
    watch_targets_with_policies(mountinfo, btrfs_top_level, &Policies::default())
}

/// What makes the index read mounts of one device apart: owners mapped to others, and a scan of the folders asked for.
fn way_of(m: &crate::mounts::Mount, policies: &Policies) -> u8 {
    let walked = policies.for_mount(&m.fstype, &m.mount_point).scan == ScanMethod::Walk;
    u8::from(m.has_option("idmapped")) * 2 + u8::from(walked)
}

/// Watches only filesystems whose indexing and monitoring are enabled.
pub fn watch_targets_with_policies(
    mountinfo: &str,
    btrfs_top_level: &dyn Fn(&str) -> Option<PathBuf>,
    policies: &Policies,
) -> Vec<WatchTarget> {
    let mounts: Vec<_> = parse_mountinfo(mountinfo)
        .into_iter()
        .filter(|m| {
            INDEXED.contains(&m.fstype.as_str())
                && policies.includes_mount(&m.fstype, &m.mount_point)
                && policies.for_mount(&m.fstype, &m.mount_point).monitor
        })
        .collect();
    let mut targets: BTreeMap<(String, String), WatchTarget> = BTreeMap::new();
    for m in &mounts {
        let key = (m.fstype.clone(), m.source.clone());
        if m.fstype == "btrfs" {
            let Some(top) = btrfs_top_level(&m.source) else { continue };
            let mut seen = top.as_os_str().as_bytes().to_vec();
            if m.root != b"/" {
                seen.extend_from_slice(&m.root);
            }
            let t = targets.entry(key).or_insert_with(|| WatchTarget {
                watch_path: top,
                prefixes: Vec::new(),
                alone: BTreeSet::new(),
                ways: BTreeMap::new(),
                ignores_case: false,
                may_fold: false,
            });
            // A mount of a subvolume says which; of a folder in one (a bind mount), it names another path.
            if m.is_subvolume() {
                t.alone.insert(seen.clone());
            }
            t.prefixes.push((seen, m.mount_point.clone()));
            match way_of(m, policies) {
                0 => {}
                way => drop(t.ways.insert(m.mount_point.clone(), way)),
            }
        } else if m.root == b"/" {
            // The whole file system mounted here.
            let path = PathBuf::from(OsStr::from_bytes(&m.mount_point));
            let prefix = (m.mount_point.clone(), m.mount_point.clone());
            let ignores_case = matches!(m.fstype.as_str(), "vfat" | "msdos" | "exfat");
            targets.entry(key).or_insert_with(|| WatchTarget {
                watch_path: path,
                prefixes: vec![prefix],
                alone: BTreeSet::new(),
                ways: BTreeMap::new(),
                ignores_case,
                may_fold: matches!(m.fstype.as_str(), "ext4" | "f2fs"),
            });
        }
    }
    // The other places the same files are in: a folder of the file system mounted elsewhere, or all of it once more.
    for m in mounts.iter().filter(|m| m.fstype != "btrfs") {
        let Some(t) = targets.get_mut(&(m.fstype.clone(), m.source.clone())) else { continue };
        let whole = t.watch_path.as_os_str().as_bytes();
        if whole == m.mount_point {
            continue;
        }
        let mut seen = whole.strip_suffix(b"/").unwrap_or(whole).to_vec();
        if m.root != b"/" || seen.is_empty() {
            seen.extend_from_slice(&m.root);
        }
        t.prefixes.push((seen, m.mount_point.clone()));
    }
    targets.into_values().collect()
}

#[derive(Debug)]
struct Volume {
    /// Opened only while events are looked at: a folder that is kept open keeps the volume from being unmounted.
    watch_path: PathBuf,
    fsid: [u8; 8],
    prefixes: Vec<(Vec<u8>, Vec<u8>)>,
    alone: BTreeSet<Vec<u8>>,
    ways: BTreeMap<Vec<u8>, u8>,
    ignores_case: bool,
    may_fold: bool,
}

/// The names in a folder, none when it cannot be listed.
#[derive(Default)]
struct Names {
    /// By themselves and by their lowercase form.
    by_spelling: HashMap<Vec<u8>, Vec<u8>>,
    /// By the inode number, for when the letters do not tell: ext4 takes a letter and an accent behind it for the letter
    /// that has it, and `ss` for a sharp s.
    by_file: HashMap<u64, Vec<u8>>,
}

fn lowercase(name: &[u8]) -> Vec<u8> {
    std::str::from_utf8(name).map_or_else(|_| name.to_ascii_lowercase(), |n| n.to_lowercase().into_bytes())
}

impl Names {
    fn new(names: Vec<(u64, Vec<u8>)>) -> Self {
        let mut by: HashMap<_, _> = names.iter().map(|(_, name)| (lowercase(name), name.clone())).collect();
        // A folder around one that ignores case can have both `a` and `A`.
        by.extend(names.iter().map(|(_, name)| (name.clone(), name.clone())));
        Self { by_spelling: by, by_file: names.into_iter().collect() }
    }

    fn within(folder: &[u8]) -> Self {
        let Ok(entries) = read_folder(Path::new(OsStr::from_bytes(folder))) else { return Self::default() };
        Self::new(entries.flatten().map(|e| (e.ino(), e.file_name().as_bytes().to_vec())).collect())
    }

    /// How what is found in `folder` as `typed` is spelled there.
    fn spelled(&self, folder: &[u8], typed: &[u8]) -> Option<&Vec<u8>> {
        self.by_spelling.get(typed).or_else(|| self.by_spelling.get(&lowercase(typed))).or_else(|| {
            let path = [folder.strip_suffix(b"/").unwrap_or(folder), b"/", typed].concat();
            self.by_file.get(&metadata_without_links(Path::new(OsStr::from_bytes(&path))).ok()?.ino())
        })
    }
}

/// `path`, below `root`, with every name spelled as it is on a volume that ignores case; `None` when something in it is
/// not there. `listed` keeps the folders already read.
fn as_spelled(root: &[u8], path: &[u8], listed: &mut HashMap<Vec<u8>, Names>) -> Option<Vec<u8>> {
    let mut real = root.strip_suffix(b"/").unwrap_or(root).to_vec();
    let rest = path.strip_prefix(real.as_slice())?;
    for name in rest.split(|&c| c == b'/').filter(|n| !n.is_empty()) {
        let at = if real.is_empty() { b"/".to_vec() } else { real.clone() };
        let names = listed.entry(at.clone()).or_insert_with_key(|at| Names::within(at));
        real.push(b'/');
        real.extend_from_slice(names.spelled(&at, name)?);
    }
    Some(if real.is_empty() { b"/".to_vec() } else { real })
}

/// The paths of one folder or file, each with the place in `Volume::prefixes` it is by.
type Places = Vec<(usize, Vec<u8>)>;

impl Volume {
    /// The folder it is watched through, unless the volume is not mounted there any more.
    fn open(&self) -> io::Result<File> {
        let dir = open_file_or_folder(&self.watch_path)?;
        if filesystem_id(&dir)? == self.fsid { Ok(dir) } else { Err(io::ErrorKind::NotFound.into()) }
    }

    /// Commits what is pending on it; nothing is on one that is gone.
    fn sync(&self) -> io::Result<()> {
        self.open().map_or(Ok(()), |dir| sync_filesystem(&dir))
    }

    /// The paths the index has for one seen through the watch directory, each with the place in `prefixes` it is by.
    fn translate(&self, seen: &[u8]) -> Places {
        let mut places: Vec<usize> =
            (0..self.prefixes.len()).filter(|&i| path_holds(&self.prefixes[i].0, seen)).collect();
        // The innermost first. What is around a subvolume that is mounted by itself does not have it, and of one that is
        // mounted twice the index has the first by name, of those that are read in one way.
        places.sort_by_key(|&i| (std::cmp::Reverse(self.prefixes[i].0.len()), &self.prefixes[i].1));
        if let Some(n) = places.iter().position(|&i| self.alone.contains(&self.prefixes[i].0)) {
            let way = |i: usize| self.ways.get(&self.prefixes[i].1).copied().unwrap_or(0);
            let others = places.split_off(n + 1);
            let mut ways = vec![way(places[n])];
            for i in others {
                if self.prefixes[i].0 == self.prefixes[places[n]].0 && !ways.contains(&way(i)) {
                    ways.push(way(i));
                    places.push(i);
                }
            }
        }
        let there = |i: usize| {
            let (from, to) = &self.prefixes[i];
            let rest = &seen[from.strip_suffix(b"/").unwrap_or(from).len()..];
            let mut out = to.strip_suffix(b"/").unwrap_or(to).to_vec();
            out.extend_from_slice(rest);
            if out.is_empty() {
                out.push(b'/');
            }
            (i, out)
        };
        places.into_iter().map(there).collect()
    }
}

/// What happened to one path since the last look.
#[derive(Default)]
struct Touched {
    /// A directory was moved in there, which needs its contents listed.
    moved_dir: bool,
    /// One was moved away from there or deleted: what is there now is another one, and nothing of the old one is in it.
    lost_dir: bool,
    /// The files that were written or changed there, by volume and handle.
    written: Vec<(usize, Vec<u8>)>,
}

/// What `LiveWatcher::poll` found.
#[derive(Debug, Default)]
pub struct Poll {
    /// Changes to pass to `Index::apply`, parents before children, then the new dates of the folders around them.
    pub changes: Vec<Change>,
    /// Kernel events these came from.
    pub events: usize,
    /// The kernel dropped events. The index can no longer be trusted and must be rebuilt.
    pub overflowed: bool,
    /// Renames and moves among them, (old path, new path), in the order they happened. `changes` already has each
    /// as a removal and an upsert; this only says the two belong together (for the Index Journal).
    pub moves: Vec<(Vec<u8>, Vec<u8>)>,
    /// The files among them that have more names than the one an event named (`other_names`).
    pub linked: Vec<Linked>,
    /// The names that are not in their folder as an event had them, where case is ignored, each as its removal: the index
    /// may have what it was under yet another spelling, which `recheck_folders` finds.
    pub misspelled: Vec<Change>,
    /// The folders that were moved in (`replaced`).
    pub moved_in: Vec<Vec<u8>>,
}

/// A file that has, or had, several names (hard links), by the one something happened to.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Linked {
    /// Empty when the folder of that name is gone.
    pub path: Vec<u8>,
    file: Found,
}

impl Linked {
    /// The file that is at `path` now.
    pub fn at(path: &[u8]) -> Option<Self> {
        look_at(path).1.map(|file| Self { path: path.to_vec(), file })
    }
}

/// Which file something is.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
struct Found {
    /// Device and inode number.
    id: (u64, u64),
    names: u64,
    /// As a FILETIME, 0 when unknown.
    created: i64,
}

impl Found {
    fn of(md: &std::fs::Metadata) -> Self {
        Found { id: (md.dev(), md.ino()), names: md.nlink(), created: stamps_of(md).created }
    }
}

/// Watches that are set up but not yet being read. Setting up needs root; reading
/// events afterwards needs only the right to look up directories
/// (`CAP_DAC_READ_SEARCH`), so a service can create this, drop privileges, then start it.
pub struct PreparedWatch {
    fan: Fanotify,
    volumes: Vec<Volume>,
    /// The mounts, as the index has them, that the kernel tells nothing of.
    pub unwatched: Vec<Vec<u8>>,
}

impl std::fmt::Debug for PreparedWatch {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.debug_struct("PreparedWatch").field("volumes", &self.volumes.len()).finish()
    }
}

impl PreparedWatch {
    /// Places the watches. The kernel queues events from this moment on. Starts no thread.
    pub fn new(targets: &[WatchTarget]) -> io::Result<Self> {
        let fan = Fanotify::new()?;
        let (mut volumes, mut unwatched) = (Vec::new(), Vec::new());
        for t in targets {
            if let Err(error) = fan.watch_filesystem(&t.watch_path) {
                if error.kind() == io::ErrorKind::Unsupported
                    || matches!(error.raw_os_error(), Some(19 | 22 | 95))
                {
                    eprintln!(
                        "everywhere: notifications unavailable for {}: {error}; periodic rescans must keep it current",
                        t.watch_path.display()
                    );
                    unwatched.extend(t.prefixes.iter().map(|(_, to)| to.clone()));
                    continue;
                }
                return Err(error);
            }
            let dir = File::open(&t.watch_path)?;
            volumes.push(Volume {
                fsid: filesystem_id(&dir)?,
                watch_path: t.watch_path.clone(),
                prefixes: t.prefixes.clone(),
                alone: t.alone.clone(),
                ways: t.ways.clone(),
                ignores_case: t.ignores_case,
                may_fold: t.may_fold,
            });
        }
        Ok(Self { fan, volumes, unwatched })
    }

    /// Starts reading the queued and future events.
    pub fn start(self) -> io::Result<LiveWatcher> {
        let Self { mut fan, volumes, .. } = self;
        let (tx, events) = channel();
        std::thread::Builder::new().name("everywhere-fanotify".into()).spawn(move || {
            loop {
                let batch = fan.read_events();
                let failed = batch.is_err();
                if tx.send(batch).is_err() || failed {
                    break;
                }
            }
        })?;
        Ok(LiveWatcher { events, volumes: volumes.into(), away: Away::default() })
    }
}

/// Watched file systems whose pending writes are to be committed. That can take a minute on a busy disk, so it is done
/// without the watcher, which others wait for.
#[derive(Debug)]
pub struct PendingWrites {
    volumes: Arc<[Volume]>,
    /// Which of them.
    of: Vec<usize>,
}

impl PendingWrites {
    pub fn commit(&self) -> io::Result<()> {
        self.of.iter().try_for_each(|&i| self.volumes[i].sync())
    }
}

/// Watches file systems for changes.
pub struct LiveWatcher {
    events: Receiver<io::Result<Vec<Event>>>,
    volumes: Arc<[Volume]>,
    away: Away,
}

impl std::fmt::Debug for LiveWatcher {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.debug_struct("LiveWatcher").field("volumes", &self.volumes.len()).finish()
    }
}

/// What the changes under paths the kernel itself does not take may cost at a time: each has its whole path, and anyone can
/// make folders as deep as they like and any number of files in the last. Those left out are found by the next rescan.
struct Deep {
    /// How many bytes of such paths may still be kept.
    bytes: usize,
    /// How many entries of folders may still be read to find what such a folder is called.
    entries: usize,
    /// Something was left out.
    short: bool,
}

impl Default for Deep {
    fn default() -> Self {
        Self { bytes: Self::BYTES, entries: 200_000, short: false }
    }
}

/// How many bytes of paths of 4096 and more are in `changes`.
fn deep_bytes(changes: &[Change]) -> usize {
    changes.iter().map(|change| change.path().len()).filter(|&length| length >= 4096).sum()
}

/// Adds `changes` to the `log` of what happens while an index is read, which can take long: without those in very deep
/// folders once they are too many.
pub fn record(log: &mut Vec<Change>, changes: &[Change]) {
    let more = deep_bytes(changes);
    if more == 0 || deep_bytes(log) + more <= Deep::BYTES {
        log.extend_from_slice(changes);
    } else {
        log.extend(changes.iter().filter(|change| change.path().len() < 4096).cloned());
    }
}

impl Deep {
    /// Applying a change takes a few times its path.
    const BYTES: usize = 32 << 20;

    fn allows(&mut self, length: usize) -> bool {
        if length < 4096 {
            return true;
        }
        let left = self.bytes.checked_sub(length);
        self.bytes = left.unwrap_or(self.bytes);
        self.short |= left.is_none();
        left.is_some()
    }

    fn path_of(&mut self, folder: &File) -> io::Result<PathBuf> {
        let path = path_of_folder(folder, LONGEST_PATH, &mut self.entries);
        self.short |= self.entries == 0;
        path
    }
}

/// The current state of `path` as a change: what is there now, or that nothing is.
fn state_of(path: &[u8]) -> Change {
    look_at(path).0
}

/// The same, and which file it is unless it is a folder (whose names are counted otherwise).
fn look_at(path: &[u8]) -> (Change, Option<Found>) {
    // Not through a link: the size and dates would be those of a file its folder's owner may not see.
    match metadata_without_links(Path::new(OsStr::from_bytes(path))) {
        Ok(md) => {
            let flags =
                if md.is_dir() { FLAG_DIR } else { 0 } | if md.is_symlink() { FLAG_SYMLINK } else { 0 };
            let size = if md.is_dir() { 0 } else { md.len() };
            let change = Change::Upsert {
                path: path.to_vec(),
                size,
                mtime: filetime(&md),
                flags,
                perm: perm_of(&md),
                stamps: stamps_of(&md),
            };
            (change, (!md.is_dir()).then(|| Found::of(&md)))
        }
        Err(_) => (Change::Remove { path: path.to_vec() }, None),
    }
}

/// The changes to the other names of the files in `linked`: the kernel reports a change only for the name it was made
/// through. The index keeps no inode numbers, so the names are looked for among the files made at the same moment, which
/// all names of a file share and few other files do (without that date: among those last changed at the same moment).
/// `moves` are the renames of the same time (`Poll::moves`): the index has a file by its old name yet. Also says whether there
/// were too many to ask about them all (a tree of links changed at once): a rescan finds the rest.
///
/// It takes a few seconds at most: on a slow disk each name may be a folder to read, and no other change is followed
/// meanwhile.
pub fn other_names(index: &Index, linked: &[Linked], moves: &[(Vec<u8>, Vec<u8>)]) -> (Vec<Change>, bool) {
    other_names_within(index, linked, moves, Duration::from_secs(5))
}

fn other_names_within(
    index: &Index,
    linked: &[Linked],
    moves: &[(Vec<u8>, Vec<u8>)],
    longest: Duration,
) -> (Vec<Change>, bool) {
    let began = Instant::now();
    if linked.is_empty() {
        return (Vec::new(), false);
    }
    let files: HashMap<(u64, u64), u64> = linked.iter().map(|l| (l.file.id, l.file.names)).collect();
    let most = most_asked(files.values().copied());
    let by_creation = index.omitted() & omit::CREATED == 0;
    let mut moments: HashSet<i64> = HashSet::new();
    if by_creation {
        moments.extend(linked.iter().map(|l| l.file.created));
    } else {
        let paths: Vec<&[u8]> = linked.iter().map(|l| l.path.as_slice()).collect();
        moments.extend(index.find_paths(&paths).into_iter().flatten().map(|id| index.stamps(id).changed));
    }
    moments.remove(&0);
    let ids = if moments.is_empty() { Vec::new() } else { index.of_moments(&moments, by_creation) };
    let (dateless, all_dateless) =
        if by_creation { without_creation(index, linked, moves) } else { Default::default() };
    if ids.is_empty() && dateless.is_empty() && all_dateless.is_empty() {
        return (Vec::new(), false);
    }
    let told: HashSet<&[u8]> = linked.iter().map(|l| l.path.as_slice()).collect();
    // How many names of each file without a date of creation are not found yet.
    let mut missing: HashMap<(u64, u64), u64> = HashMap::new();
    let mut counted: HashSet<&[u8]> = HashSet::new();
    for l in linked.iter().filter(|l| l.file.created == 0) {
        let left = missing.entry(l.file.id).or_insert(l.file.names);
        if counted.insert(&l.path) && look_at(&l.path).1.is_some_and(|now| now.id == l.file.id) {
            *left = left.saturating_sub(1);
        }
    }
    let mut looked: HashSet<u32> = HashSet::new();
    let ids = ids.into_iter().chain(dateless).map(|id| (id, false));
    let (mut left, mut short) = (most, false);
    let changes = ids
        .chain(all_dateless.into_iter().map(|id| (id, true)))
        .filter(|&(id, _)| !index.is_dir(id) && !index.is_deleted(id) && !index.is_away(id))
        .filter(|&(_, last_try)| {
            if left > 0 && began.elapsed() >= longest {
                left = 0;
            }
            let asked = left > 0;
            short |= !asked && !last_try;
            left = left.saturating_sub(1);
            asked
        })
        .filter_map(|(id, last_try)| {
            if last_try && missing.values().all(|&left| left == 0) || !looked.insert(id) {
                return None;
            }
            let path = index.path_bytes(id);
            if told.contains(path.as_slice()) {
                return None;
            }
            let (change, same) = look_at(&path);
            let file = same.filter(|file| files.contains_key(&file.id))?;
            if let Some(left) = missing.get_mut(&file.id) {
                *left = left.saturating_sub(1);
            }
            let Change::Upsert { size, mtime, perm, stamps, .. } = &change else { return None };
            let known = index.omitted() & omit::SIZE != 0 || index.size(id) == *size;
            let known = known && (index.omitted() & omit::MODIFIED != 0 || index.mtime(id) == *mtime);
            (!known || index.perm(id) != *perm || index.stamps(id).changed != stamps.changed)
                .then_some(change)
        })
        .collect();
    (changes, short)
}

/// How many names are asked about at most for files with so many of them. A rescan reads every drive, which costs far more
/// than asking about a few more names; others may be of the same moment, so there is room for four times as many.
fn most_asked(names: impl Iterator<Item = u64>) -> usize {
    let names = names.fold(0u64, u64::saturating_add);
    usize::try_from(names.saturating_mul(4)).unwrap_or(usize::MAX).clamp(50_000, 400_000)
}

/// The files that may be the same as those in `linked` a file system keeps no date of creation for (ext2, F2FS, NILFS2, JFS):
/// the ones the index has with the same date modified, which a new name or a lost one does not change. Then all without
/// such a date, for a name that is new itself, unless they are too many to be asked about.
fn without_creation(index: &Index, linked: &[Linked], moves: &[(Vec<u8>, Vec<u8>)]) -> (Vec<u32>, Vec<u32>) {
    const MOST: usize = 20_000;
    let mut paths: HashSet<&[u8]> =
        linked.iter().filter(|l| l.file.created == 0).map(|l| l.path.as_slice()).collect();
    if paths.is_empty() {
        return Default::default();
    }
    for (old, new) in moves.iter().rev() {
        if paths.contains(new.as_slice()) {
            paths.insert(old);
        }
    }
    let by_date = index.omitted() & omit::MODIFIED == 0;
    let moment = |id: u32| if by_date { index.mtime(id) } else { index.stamps(id).changed };
    let paths: Vec<&[u8]> = paths.into_iter().collect();
    let moments: HashSet<i64> = index.find_paths(&paths).into_iter().flatten().map(moment).collect();
    let mut all: Vec<u32> = (0..index.len() as u32)
        .filter(|&id| index.stamps(id).created == 0 && !index.is_dir(id) && !index.is_deleted(id))
        .collect();
    let same = all.iter().copied().filter(|&id| moments.contains(&moment(id))).collect();
    if all.len() > MOST {
        all.clear();
    }
    (same, all)
}

/// The removal of what `index` has in the folders `moved_in` that is not among `changes`, which list all that is in them now.
/// A folder can be moved onto an empty one, which is gone then without a word of the kernel's; what was taken out of that
/// one just before is told of by its handle only, which leads nowhere any more.
pub fn replaced(index: &Index, moved_in: &[Vec<u8>], changes: &[Change]) -> Vec<Change> {
    let paths: Vec<&[u8]> = moved_in.iter().map(Vec::as_slice).collect();
    let known: Vec<u32> = index.find_paths(&paths).into_iter().flatten().collect();
    if known.is_empty() {
        return Vec::new();
    }
    let there: HashSet<&[u8]> = changes
        .iter()
        .filter_map(|change| match change {
            Change::Upsert { path, .. } => Some(path.as_slice()),
            Change::Remove { .. } | Change::Dates { .. } => None,
        })
        .collect();
    let mut inside = vec![false; index.len()];
    known.iter().for_each(|&id| inside[id as usize] = true);
    let mut gone = Vec::new();
    let mut deep = Deep::default();
    // Every folder comes before what is in it.
    for id in 0..index.len() as u32 {
        if !index.parent(id).is_some_and(|parent| inside[parent as usize]) || index.is_deleted(id) {
            continue;
        }
        let path = index.path_bytes(id);
        if there.contains(path.as_slice()) {
            inside[id as usize] = true;
        } else if deep.allows(path.len()) {
            gone.push(Change::Remove { path });
        }
    }
    gone
}

/// Adds what is at `path` now to `changes`, and with `contents` what is in it when it is a directory. Returns which file
/// it is.
fn as_it_is(
    path: &[u8],
    contents: bool,
    inside: &WalkOptions,
    deep: &mut Deep,
    changes: &mut Vec<Change>,
) -> Option<Found> {
    let (change, file) = look_at(path);
    let is_dir = matches!(change, Change::Upsert { flags, .. } if flags & FLAG_DIR != 0);
    changes.push(change);
    if !contents || !is_dir {
        return file;
    }
    let Ok((tree, _)) = walk(Path::new(OsStr::from_bytes(path)), inside) else { return None };
    for id in 1..tree.len() as u32 {
        let path = tree.path_bytes(id);
        if !deep.allows(path.len()) {
            continue;
        }
        changes.push(Change::Upsert {
            path,
            size: tree.size(id),
            mtime: tree.mtime(id),
            flags: tree.flags(id),
            perm: tree.perm(id),
            stamps: tree.stamps(id),
        });
    }
    None
}

/// Compares the folders of `log` in `index` with the disk. `index` was read from a device while `log` happened: a folder
/// that grew meanwhile may have been read half before and half after, with a name twice or not at all, and no change
/// tells of that name. Returns the changes that put it right, and the entries that are there a second time.
///
/// `mounts` are the mount points: `index` has each as a tree of its own, or not at all. `wanted` says whether a name that
/// is missing belongs in the index.
pub fn recheck_folders(
    index: &Index,
    log: &[Change],
    away: &Away,
    mounts: &HashSet<Vec<u8>>,
    wanted: impl Fn(&Change) -> bool,
) -> (Vec<Change>, Vec<u32>) {
    let mut folders: Vec<&[u8]> = log
        .iter()
        .filter_map(|change| match change {
            Change::Dates { path, .. } => Some(path.as_slice()),
            Change::Upsert { path, .. } | Change::Remove { path } => {
                let cut = path.iter().rposition(|&c| c == b'/')?;
                Some(if cut == 0 { b"/" } else { &path[..cut] })
            }
        })
        .filter(|path| !away.holds(path))
        .collect();
    folders.sort_unstable();
    folders.dedup();
    let known = index.find_paths(&folders);
    let mut held: HashMap<u32, HashMap<&[u8], u32>> =
        known.iter().flatten().map(|&id| (id, HashMap::new())).collect();
    let (mut changes, mut twice) = (Vec::new(), Vec::new());
    for id in 0..index.len() as u32 {
        if let Some(parent) = index.parent(id).filter(|_| !index.is_deleted(id))
            && let Some(names) = held.get_mut(&parent)
            && names.insert(index.name(id), id).is_some()
        {
            twice.push(id);
        }
    }
    let inside = WalkOptions { away: away.clone(), ..WalkOptions::default() };
    let mut deep = Deep::default();
    for (folder, id) in folders.iter().zip(known) {
        let Some(names) = id.and_then(|id| held.get_mut(&id)) else { continue };
        // One that cannot be listed is gone, which its own folder says.
        let Ok(entries) = read_folder(Path::new(OsStr::from_bytes(folder))) else { continue };
        let within = |name: &[u8]| [folder.strip_suffix(b"/").unwrap_or(folder), b"/", name].concat();
        for entry in entries.flatten() {
            let name = entry.file_name();
            if names.remove(name.as_bytes()).is_some() {
                continue;
            }
            let path = within(name.as_bytes());
            if !deep.allows(path.len()) {
                continue;
            }
            // Asking about one that is away would wait for its server.
            if !mounts.contains(&path) && !away.holds(&path) && wanted(&state_of(&path)) {
                as_it_is(&path, true, &inside, &mut deep, &mut changes);
            }
        }
        let gone = names.keys().map(|name| within(name)).filter(|path| deep.allows(path.len()));
        changes.extend(gone.map(|path| Change::Remove { path }));
    }
    (changes, twice)
}

/// Whether `events` end between the parts of a move: the kernel reports it as `RENAME`, then `MOVED_FROM` and `MOVED_TO`.
fn half_moved(events: &[Event]) -> bool {
    let mut open: HashSet<(&[u8], &[u8])> = HashSet::new();
    for e in events {
        if e.mask & RENAME != 0 {
            open.insert((&e.dir_handle, &e.name));
        } else if e.mask & MOVED_TO != 0 {
            open.remove(&(&e.dir_handle[..], &e.name[..]));
        }
    }
    !open.is_empty()
}

impl LiveWatcher {
    /// Starts watching. Events are collected from this moment, so start before scanning.
    pub fn start(targets: &[WatchTarget]) -> io::Result<Self> {
        PreparedWatch::new(targets)?.start()
    }

    /// Says which paths are not to be looked at. What is reported of them happened to the folder a mount hides.
    pub fn set_away(&mut self, away: Away) {
        self.away = away;
    }

    /// The pending writes of every watched file system. Once they are committed a raw read sees everything that
    /// happened before the watch started.
    pub fn pending_writes(&self) -> PendingWrites {
        PendingWrites { volumes: Arc::clone(&self.volumes), of: (0..self.volumes.len()).collect() }
    }

    /// Like `pending_writes`, but only the file systems that hold `mount_points`: re-reading one mount does not need
    /// every other file system flushed. All of them when one is on none.
    pub fn pending_writes_of(&self, mount_points: &[&[u8]]) -> PendingWrites {
        let holds =
            |i: usize, point: &[u8]| self.volumes[i].prefixes.iter().any(|(_, to)| path_holds(to, point));
        let all = 0..self.volumes.len();
        if mount_points.iter().any(|point| !all.clone().any(|i| holds(i, point))) {
            return self.pending_writes();
        }
        let of = all.filter(|&i| mount_points.iter().any(|point| holds(i, point))).collect();
        PendingWrites { volumes: Arc::clone(&self.volumes), of }
    }

    /// Waits up to `wait` for events, then returns the changes for everything queued.
    pub fn poll(&self, wait: Duration) -> io::Result<Poll> {
        let mut raw = match self.events.recv_timeout(wait) {
            Ok(batch) => batch?,
            Err(RecvTimeoutError::Timeout) => return Ok(Poll::default()),
            Err(RecvTimeoutError::Disconnected) => return Err(io::Error::other("the event reader stopped")),
        };
        while let Ok(batch) = self.events.try_recv() {
            raw.extend(batch?);
        }
        // The rest of a move comes right behind its start; taken apart, it would be a removal and a new file.
        for _ in 0..4 {
            if !half_moved(&raw) {
                break;
            }
            if let Ok(batch) = self.events.recv_timeout(Duration::from_millis(5)) {
                raw.extend(batch?);
            }
        }
        // Each opened when first needed, and closed again at the end.
        let opened: Vec<OnceCell<Option<File>>> = self.volumes.iter().map(|_| OnceCell::new()).collect();
        let open_in = |v: usize, handle: &[u8]| {
            let dir = opened[v].get_or_init(|| self.volumes[v].open().ok());
            open_handle(dir.as_ref().ok_or(io::ErrorKind::NotFound)?, handle)
        };
        let mut poll = Poll { events: raw.len(), ..Poll::default() };
        let mut touched: BTreeMap<Vec<u8>, Touched> = BTreeMap::new();
        // Folders something was put in or taken out of: the kernel reports what is inside, not that the folder's own
        // date changed.
        let mut around: BTreeSet<Vec<u8>> = BTreeSet::new();
        // Names that are not spelled so on a volume that ignores case: asking for them would find the file under its
        // real name, so a file renamed from a.txt to A.txt would stay under both.
        let mut misspelled: BTreeSet<Vec<u8>> = BTreeSet::new();
        let mut listed = HashMap::new();
        let (mut deep, mut named) = (Deep::default(), Deep::default());
        // `None` for one that is gone.
        let mut dirs: HashMap<(usize, Vec<u8>), Option<Places>> = HashMap::new();
        // Those of a volume that ignores case in some folders that are such ones.
        let folding: RefCell<HashSet<(usize, Vec<u8>)>> = RefCell::default();
        // The files that were written in a folder that is gone since: they may have names in others.
        let mut orphans: HashSet<(usize, Vec<u8>)> = HashSet::new();
        for e in raw {
            if e.mask & OVERFLOW != 0 {
                poll.overflowed = true;
                continue;
            }
            let Some(v) = self.volumes.iter().position(|v| v.fsid == e.fsid) else { continue };
            let vol = &self.volumes[v];
            // Every path of a name in a folder, since a folder can be mounted in several places. A handle that no longer
            // opens means the directory is gone; its own removal is reported as an event in its parent.
            let mut paths_in = |handle: &[u8], name: &[u8]| {
                let dir = dirs.entry((v, handle.to_vec())).or_insert_with(|| {
                    let seen = open_in(v, handle).and_then(|d| {
                        if vol.may_fold && folds_names(&d).unwrap_or(false) {
                            folding.borrow_mut().insert((v, handle.to_vec()));
                        }
                        deep.path_of(&d)
                    });
                    seen.ok().map(|seen| vol.translate(seen.as_os_str().as_bytes()))
                });
                let mut paths = dir.clone()?;
                if name != b"." && !name.is_empty() {
                    for (_, path) in &mut paths {
                        if path.last() != Some(&b'/') {
                            path.push(b'/');
                        }
                        path.extend_from_slice(name);
                    }
                }
                Some(paths)
            };
            if e.mask & RENAME != 0 {
                // The same move also arrives as `MOVED_FROM` and `MOVED_TO`, which update the index.
                let new = paths_in(&e.dir_handle, &e.name).unwrap_or_default();
                for (place, old) in paths_in(&e.old_dir_handle, &e.old_name).unwrap_or_default() {
                    if let Some((_, new)) = new.iter().find(|(p, _)| *p == place) {
                        poll.moves.push((old, new.clone()));
                    }
                }
                continue;
            }
            let written =
                e.mask & (CLOSE_WRITE | ATTRIB) != 0 && e.mask & ON_DIR == 0 && !e.handle.is_empty();
            let Some(places) = paths_in(&e.dir_handle, &e.name) else {
                if written {
                    orphans.insert((v, e.handle.clone()));
                }
                continue;
            };
            let ignores_case =
                vol.ignores_case || vol.may_fold && folding.borrow().contains(&(v, e.dir_handle.clone()));
            for (place, path) in places {
                let mut spelled = |path: Vec<u8>| {
                    if !ignores_case || self.away.holds(&path) {
                        return Some(path);
                    }
                    let root = &vol.prefixes[place].1;
                    if path == *root {
                        return Some(path);
                    }
                    // The folder first: it may have been opened by another spelling than its own as well.
                    let cut = path.iter().rposition(|&c| c == b'/')?;
                    let folder = as_spelled(root, if cut == 0 { b"/" } else { &path[..cut] }, &mut listed)?;
                    let mut typed = folder.strip_suffix(b"/").unwrap_or(&folder).to_vec();
                    typed.extend_from_slice(&path[cut..]);
                    let real = as_spelled(root, &typed, &mut listed);
                    if real.as_ref() != Some(&typed) {
                        misspelled.insert(typed);
                    }
                    real
                };
                if e.mask & (CREATE | DELETE | MOVED_FROM | MOVED_TO) != 0
                    && let Some((_, folder)) =
                        paths_in(&e.dir_handle, b".").into_iter().flatten().find(|(p, _)| *p == place)
                    && let Some(folder) = spelled(folder)
                {
                    around.insert(folder);
                }
                let Some(path) = spelled(path) else { continue };
                if !touched.contains_key(&path) && !named.allows(path.len()) {
                    continue;
                }
                let of_path = touched.entry(path).or_default();
                of_path.moved_dir |= e.mask & MOVED_TO != 0 && e.mask & ON_DIR != 0;
                of_path.lost_dir |= e.mask & (MOVED_FROM | DELETE) != 0 && e.mask & ON_DIR != 0;
                if written {
                    let file = (v, e.handle.clone());
                    if !of_path.written.contains(&file) {
                        of_path.written.push(file);
                    }
                }
            }
        }
        let inside = WalkOptions { away: self.away.clone(), ..WalkOptions::default() };
        poll.misspelled = misspelled.into_iter().map(|path| Change::Remove { path }).collect();
        poll.changes.extend(poll.misspelled.iter().cloned());
        around.retain(|folder| !touched.contains_key(folder) && !self.away.holds(folder));
        // Sorted paths put every directory before what is inside it.
        for (path, Touched { moved_dir, lost_dir, written }) in touched {
            if self.away.holds(&path) {
                continue;
            }
            let first = poll.changes.len();
            // A directory that was moved in arrives with contents no event described; and of one that took the place of
            // another, some events may have been for the one before.
            let now = as_it_is(&path, moved_dir || lost_dir, &inside, &mut deep, &mut poll.changes);
            if matches!(poll.changes[first], Change::Upsert { flags, .. } if flags & FLAG_DIR != 0) {
                if lost_dir {
                    poll.changes.insert(first, Change::Remove { path: path.clone() });
                } else if moved_dir {
                    poll.moved_in.push(path.clone());
                }
            }
            if let Some(file) = now.filter(|file| file.names > 1) {
                poll.linked.push(Linked { path: path.clone(), file });
            }
            // A file that was written by this name and has lost it since: its other names would never be told of.
            for (v, handle) in written {
                let Ok(md) = open_in(v, &handle).and_then(|f| f.metadata()) else {
                    continue;
                };
                let file = Found::of(&md);
                if file.names > 0 && now.is_none_or(|now| now.id != file.id) {
                    poll.linked.push(Linked { path: path.clone(), file });
                }
            }
        }
        for (v, handle) in orphans {
            let Ok(md) = open_in(v, &handle).and_then(|f| f.metadata()) else {
                continue;
            };
            let file = Found::of(&md);
            if file.names > 0 {
                poll.linked.push(Linked { path: Vec::new(), file });
            }
        }
        for folder in around {
            // One that is gone is told of by the folder around it.
            if let Change::Upsert { path, mtime, stamps, .. } = state_of(&folder) {
                poll.changes.push(Change::Dates { path, mtime, stamps });
            }
        }
        if deep.short || named.short {
            static ONCE: std::sync::Once = std::sync::Once::new();
            ONCE.call_once(|| {
                eprintln!("everywhere: too many changes in folders with paths over 4096 bytes; a rescan finds the rest");
            });
        }
        Ok(poll)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::Stamps;
    use std::fs;

    #[test]
    fn the_names_asked_about_follow_how_many_there_are() {
        assert_eq!(most_asked([2, 3].into_iter()), 50_000);
        assert_eq!(most_asked(std::iter::repeat_n(101, 1000)), 400_000);
        assert_eq!(most_asked(std::iter::repeat_n(101, 200)), 80_800);
        assert_eq!(most_asked([u64::MAX, 5].into_iter()), 400_000);
    }

    #[test]
    fn a_directory_holds_itself_and_what_is_inside() {
        assert!(path_holds(b"/boot", b"/boot"));
        assert!(path_holds(b"/boot/", b"/boot/efi"));
        assert!(path_holds(b"/", b"/boot"));
        assert!(!path_holds(b"/boot", b"/bootx"));
        assert!(!path_holds(b"/home", b"/boot"));
    }

    #[test]
    fn targets_from_the_mount_table() {
        let text = "41 1 0:34 /@ / rw - btrfs /dev/vda3 rw\n\
                    73 41 0:34 /@home /home rw - btrfs /dev/vda3 rw\n\
                    90 41 0:40 / /boot rw - vfat /dev/vda2 rw\n\
                    91 41 8:1 / /data rw - ext4 /dev/sda1 rw\n\
                    92 41 8:1 /sub /mnt/bind rw - ext4 /dev/sda1 rw\n\
                    94 41 8:1 / /again rw - ext4 /dev/sda1 rw\n\
                    95 41 0:34 /@home/x /mnt/x rw - btrfs /dev/vda3 rw,subvol=/@home/x\n\
                    96 41 0:34 /@home/y /mnt/y rw - btrfs /dev/vda3 rw,subvol=/@home\n\
                    93 41 0:5 / /proc rw - proc proc rw\n";
        let t = watch_targets(text, &|dev| (dev == "/dev/vda3").then(|| PathBuf::from("/run/top")));
        let paths: Vec<&str> = t.iter().map(|t| t.watch_path.to_str().unwrap()).collect();
        assert_eq!(paths, ["/run/top", "/data", "/boot"]);
        assert_eq!(
            t[0].prefixes,
            [
                (b"/run/top/@".to_vec(), b"/".to_vec()),
                (b"/run/top/@home".to_vec(), b"/home".to_vec()),
                (b"/run/top/@home/x".to_vec(), b"/mnt/x".to_vec()),
                (b"/run/top/@home/y".to_vec(), b"/mnt/y".to_vec()),
            ]
        );
        // The last is a folder of a subvolume, the one before a subvolume of its own.
        assert_eq!(t[0].alone, BTreeSet::from([b"/run/top/@home/x".to_vec()]));
        assert_eq!(
            t[1].prefixes,
            [("/data", "/data"), ("/data/sub", "/mnt/bind"), ("/data", "/again")]
                .map(|(from, to)| (from.as_bytes().to_vec(), to.as_bytes().to_vec()))
        );
        // Without a top-level mount a btrfs volume cannot be watched.
        assert_eq!(watch_targets(text, &|_| None).len(), 2);
    }

    #[test]
    fn path_translation() {
        let of = |text: &str| text.as_bytes().to_vec();
        let vol = Volume {
            watch_path: PathBuf::from("/"),
            fsid: [0; 8],
            ignores_case: false,
            may_fold: false,
            prefixes: [
                ("/run/top/@", "/"),
                ("/run/top/@home", "/home"),
                ("/run/top/@/srv/big", "/mnt/big"),
                ("/run/top/@/own", "/mnt/z"),
                ("/run/top/@/own", "/mnt/own"),
                ("/run/top/@/own", "/mnt/p-mapped"),
                ("/run/top/@/own", "/mnt/q-mapped"),
            ]
            .map(|(from, to)| (of(from), of(to)))
            .to_vec(),
            alone: BTreeSet::from([of("/run/top/@"), of("/run/top/@/own")]),
            ways: BTreeMap::from([(of("/mnt/p-mapped"), 2), (of("/mnt/q-mapped"), 2)]),
        };
        let paths = |seen: &str| {
            let there = vol.translate(seen.as_bytes()).into_iter();
            there.map(|(_, path)| String::from_utf8(path).unwrap()).collect::<Vec<_>>()
        };
        assert_eq!(paths("/run/top/@/etc/hosts"), ["/etc/hosts"]);
        assert_eq!(paths("/run/top/@"), ["/"]);
        assert_eq!(paths("/run/top/@home/user/a b"), ["/home/user/a b"]);
        assert_eq!(paths("/run/top/@home"), ["/home"]);
        // A folder that is mounted elsewhere as well is in both places, a subvolume where it is mounted, and once.
        assert_eq!(paths("/run/top/@/srv/big/f"), ["/mnt/big/f", "/srv/big/f"]);
        assert_eq!(paths("/run/top/@/own/f"), ["/mnt/own/f", "/mnt/p-mapped/f"]);
        // A subvolume that is not mounted anywhere, and a name that only shares a prefix.
        assert!(paths("/run/top/@snapshots/1/x").is_empty());
        assert!(paths("/run/top/@homework").is_empty());
    }

    #[test]
    fn names_are_taken_as_they_are_spelled() {
        let names =
            |n: &[&str]| Names::new(n.iter().zip(1..).map(|(n, id)| (id, n.as_bytes().to_vec())).collect());
        let mut listed = HashMap::from([
            (b"/boot".to_vec(), names(&["EFI", "É33.txt"])),
            (b"/boot/EFI".to_vec(), names(&["b.cfg", "a", "A"])),
        ]);
        let mut real = |path: &str| as_spelled(b"/boot", path.as_bytes(), &mut listed);
        assert_eq!(real("/boot/EFI/b.cfg").unwrap(), b"/boot/EFI/b.cfg");
        assert_eq!(real("/boot/efi/B.CFG").unwrap(), b"/boot/EFI/b.cfg");
        assert_eq!(real("/boot/é33.TXT").unwrap(), "/boot/É33.txt".as_bytes());
        assert_eq!(real("/boot").unwrap(), b"/boot");
        assert_eq!(real("/boot/EFI/a").unwrap(), b"/boot/EFI/a");
        assert_eq!(real("/boot/EFI/A").unwrap(), b"/boot/EFI/A");
        assert_eq!(real("/boot/efi/none"), None);
    }

    #[test]
    fn a_folder_read_while_it_changed_is_put_right() {
        use crate::{IndexBuilder, NO_PARENT};
        let dir = std::env::temp_dir().join(format!("everywhere-recheck-{}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(dir.join("new")).unwrap();
        for folder in ["mounted", "unwanted"] {
            fs::create_dir(dir.join(folder)).unwrap();
            fs::write(dir.join(folder).join("x"), b"x").unwrap();
        }
        for file in ["twice", "missed", "new/inside"] {
            fs::write(dir.join(file), b"x").unwrap();
        }
        let base = dir.as_os_str().as_bytes();
        let mut b = IndexBuilder::new();
        let root = b.push(base, NO_PARENT, 0, 0, FLAG_DIR).unwrap();
        let first = b.push(b"twice", root, 1, 0, 0).unwrap();
        b.push(b"gone", root, 1, 0, 0).unwrap();
        let second = b.push(b"twice", root, 1, 0, 0).unwrap();
        let mut index = b.build();
        let at = |name: &str| [base, b"/", name.as_bytes()].concat();
        let log = [Change::Remove { path: at("any") }, Change::Remove { path: b"/none/such".to_vec() }];
        let mounts = HashSet::from([at("mounted")]);
        let wanted = |c: &Change| !matches!(c, Change::Upsert { path, .. } if path.ends_with(b"unwanted"));
        let (changes, twice) = recheck_folders(&index, &log, &Away::default(), &mounts, wanted);
        assert_eq!(twice, [second]);
        assert!(!changes.iter().any(|c| matches!(c, Change::Upsert { path, .. }
            if path.starts_with(&at("mounted")) || path.starts_with(&at("unwanted")))));
        index.remove_entries(&twice);
        let (index, _) = index.apply(&changes);
        let paths: Vec<Vec<u8>> =
            ["twice", "missed", "new", "new/inside", "gone"].iter().map(|n| at(n)).collect();
        let found = index.find_paths(&paths.iter().map(Vec::as_slice).collect::<Vec<_>>());
        assert_eq!(found[0], Some(first));
        assert_eq!(found.iter().map(Option::is_some).collect::<Vec<_>>(), [true, true, true, true, false]);
        assert_eq!(index.live_len(), 5);
        fs::remove_dir_all(&dir).unwrap();
    }

    #[test]
    fn a_folder_moved_onto_an_empty_one_has_nothing_of_it() {
        let dir = std::env::temp_dir().join(format!("everywhere-onto-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        let at = |name: &str| dir.join(name);
        std::fs::create_dir_all(at("a/deep")).unwrap();
        std::fs::write(at("a/deep/old.txt"), "").unwrap();
        std::fs::write(at("a/old.txt"), "").unwrap();
        std::fs::create_dir_all(at("b/deep")).unwrap();
        std::fs::write(at("b/deep/new.txt"), "").unwrap();
        let (index, _) = walk(&dir, &WalkOptions::default()).unwrap();
        std::fs::remove_dir_all(at("a")).unwrap();
        std::fs::create_dir(at("a")).unwrap();
        std::fs::rename(at("b"), at("a")).unwrap();
        // What the kernel tells: the one folder was moved in where the other was.
        let path = |name: &str| at(name).as_os_str().as_bytes().to_vec();
        let mut changes = vec![Change::Remove { path: path("b") }];
        as_it_is(&path("a"), true, &WalkOptions::default(), &mut Deep::default(), &mut changes);
        let gone = replaced(&index, &[path("a")], &changes);
        changes.extend(gone);
        let (index, _) = index.apply(&changes);
        let found = |name: &str| index.find_paths(&[&path(name)])[0].is_some();
        assert!(found("a/deep/new.txt") && found("a/deep") && !found("b"));
        assert!(!found("a/old.txt") && !found("a/deep/old.txt"));
        // Moved to where nothing was, nothing is taken away.
        assert_eq!(replaced(&index, &[path("c")], &changes), Vec::new());
        std::fs::remove_dir_all(&dir).unwrap();
    }

    #[test]
    fn a_move_is_half_there_until_its_last_part() {
        let event = |mask: u64, dir: &[u8], name: &[u8]| Event {
            mask,
            fsid: [0; 8],
            dir_handle: dir.to_vec(),
            name: name.to_vec(),
            old_dir_handle: Vec::new(),
            old_name: Vec::new(),
            handle: Vec::new(),
        };
        let parts = [
            event(CREATE, b"1", b"b"),
            event(RENAME, b"2", b"b"),
            event(CLOSE_WRITE, b"1", b"c"),
            event(MOVED_FROM, b"1", b"a"),
            event(MOVED_TO, b"2", b"b"),
        ];
        let half: Vec<bool> = (0..=parts.len()).map(|n| half_moved(&parts[..n])).collect();
        assert_eq!(half, [false, false, true, true, true, false]);
        assert!(half_moved(&[&parts[..], &parts[1..2]].concat()));
    }

    #[test]
    fn a_change_through_one_name_reaches_the_others() {
        let dir = std::env::temp_dir().join(format!("everywhere-links-{}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(dir.join("sub")).unwrap();
        fs::write(dir.join("one"), b"1").unwrap();
        fs::write(dir.join("alone"), b"1").unwrap();
        fs::hard_link(dir.join("one"), dir.join("two")).unwrap();
        fs::hard_link(dir.join("one"), dir.join("sub/three")).unwrap();
        let path = |name: &str| dir.join(name).as_os_str().as_bytes().to_vec();
        let paths = |changes: &[Change]| {
            let mut paths: Vec<Vec<u8>> = changes
                .iter()
                .map(|c| match c {
                    Change::Upsert { path, size: 5, .. } => path.clone(),
                    other => panic!("{other:?}"),
                })
                .collect();
            paths.sort();
            paths
        };
        for omitted in [0, omit::CREATED] {
            fs::write(dir.join("one"), b"1").unwrap();
            let (mut index, _) = walk(&dir, &WalkOptions::default()).unwrap();
            index.omit(omitted);
            // Long enough that the clock of the file dates has moved on.
            std::thread::sleep(Duration::from_millis(20));
            fs::write(dir.join("one"), b"12345").unwrap();
            let file = look_at(&path("one")).1.unwrap();
            assert_eq!(file.names, 3);
            let linked = [Linked { path: path("one"), file }];
            let changes = other_names(&index, &linked, &[]).0;
            assert_eq!(paths(&changes), [path("sub/three"), path("two")], "without {omitted}");
            // Without the time to ask, the drive is to be read again.
            assert_eq!(other_names_within(&index, &linked, &[], Duration::ZERO), (Vec::new(), true));
            let index = index.apply(&[changes, vec![state_of(&path("one"))]].concat()).0;
            // Nothing more to say once they are right.
            assert_eq!(other_names(&index, &linked, &[]).0, []);
            // Written by a name that another file has by now.
            fs::write(dir.join("one"), b"123").unwrap();
            let file = look_at(&path("one")).1.unwrap();
            fs::remove_file(dir.join("one")).unwrap();
            fs::write(dir.join("one"), b"another").unwrap();
            let changes = other_names(&index, &[Linked { path: path("one"), file }], &[]).0;
            assert_eq!(changes.len(), 2, "{changes:?}");
            // By a name whose folder is gone, when the dates of creation are there to find the others by.
            let changes = other_names(&index, &[Linked { path: Vec::new(), file }], &[]).0;
            assert_eq!(changes.len(), if omitted == 0 { 2 } else { 0 }, "{changes:?}");
            fs::remove_file(dir.join("one")).unwrap();
            fs::hard_link(dir.join("two"), dir.join("one")).unwrap();
        }
        // On a file system without dates of creation, renamed since.
        fs::write(dir.join("one"), b"1").unwrap();
        let bare = |change: Change| match change {
            Change::Upsert { path, size, mtime, flags, perm, stamps } => {
                Change::Upsert { path, size, mtime, flags, perm, stamps: Stamps { created: 0, ..stamps } }
            }
            other => other,
        };
        let (index, _) = walk(&dir, &WalkOptions::default()).unwrap();
        let all = ["one", "two", "sub/three", "alone"].map(|name| bare(state_of(&path(name))));
        let index = index.apply(&all).0;
        std::thread::sleep(Duration::from_millis(20));
        fs::write(dir.join("one"), b"12345").unwrap();
        fs::rename(dir.join("one"), dir.join("new")).unwrap();
        let file = Found { created: 0, ..look_at(&path("new")).1.unwrap() };
        let linked = [Linked { path: path("new"), file }];
        for moves in [&[][..], &[(path("one"), path("new"))]] {
            let changes = other_names(&index, &linked, moves).0;
            assert_eq!(paths(&changes), [path("sub/three"), path("two")], "{} moves", moves.len());
        }
        let (same, all) = without_creation(&index, &linked, &[]);
        assert_eq!((same.len(), all.len()), (0, 4));
        let (same, _) = without_creation(&index, &linked, &[(path("one"), path("new"))]);
        assert!(same.len() >= 3);
        assert_eq!(look_at(&path("alone")).1.unwrap().names, 1);
        assert_eq!(look_at(dir.as_os_str().as_bytes()).1, None);
        fs::remove_dir_all(&dir).unwrap();
    }

    #[test]
    fn state_of_a_path() {
        let dir = std::env::temp_dir().join(format!("everywhere-live-{}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).unwrap();
        fs::write(dir.join("f"), b"12345").unwrap();
        let p = |name: &str| dir.join(name).as_os_str().as_bytes().to_vec();
        assert!(matches!(state_of(&p("f")), Change::Upsert { size: 5, flags: 0, .. }));
        assert!(matches!(
            state_of(dir.as_os_str().as_bytes()),
            Change::Upsert { size: 0, flags: FLAG_DIR, .. }
        ));
        assert!(matches!(state_of(&p("missing")), Change::Remove { .. }));
        // A folder that was turned into a link says nothing of what the link leads to.
        fs::create_dir(dir.join("private")).unwrap();
        fs::write(dir.join("private/f"), b"secret").unwrap();
        std::os::unix::fs::symlink(dir.join("private"), dir.join("mine")).unwrap();
        assert!(matches!(state_of(&p("mine")), Change::Upsert { flags: FLAG_SYMLINK, .. }));
        assert!(matches!(state_of(&p("mine/f")), Change::Remove { .. }));
        assert!(Names::within(&p("mine")).by_file.is_empty());
        assert!(walk(&dir.join("mine"), &WalkOptions::default()).is_err());
        fs::remove_dir_all(&dir).unwrap();
    }
}
