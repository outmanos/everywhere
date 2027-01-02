//! The service on Linux: one index of the machine for everybody, each answered with what they may see.

use std::collections::{HashMap, HashSet};
use std::io::{self, BufReader, BufWriter, Read, Seek, SeekFrom};
use std::os::unix::ffi::OsStrExt;
use std::os::unix::fs::{MetadataExt, PermissionsExt};
use std::os::unix::net::{UnixListener, UnixStream};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, AtomicU8, AtomicU64, AtomicUsize, Ordering};
use std::sync::mpsc::{Sender, channel};
use std::sync::{Arc, Mutex, MutexGuard, RwLock, RwLockReadGuard, RwLockWriteGuard};
use std::time::{Duration, Instant};

use crate::facts::{self, Fact, Facts};
use everywhere_core::contained;
use everywhere_core::content::{Algo, ContentSource, Digesting, Digests, Needle, digest_reader, scan};
use everywhere_core::exclude::Excludes;
use everywhere_core::fields::{self, FieldSettings};
use everywhere_core::filelist;
use everywhere_core::filesystem::Policies;
use everywhere_core::listdiff::{list_diff, moved, put_in, ranges_of, take_out};
use everywhere_core::live::{Linked, LiveWatcher, PreparedWatch, watch_targets_with_policies};
use everywhere_core::machine::{
    Method, NetworkMount, RawDevices, VolumeReport, configured_mount_points, filter_saved_mounts,
    index_mounts_with_policies, mounts_without_acls, network_mounts, open_raw_devices, reach_of,
};
#[cfg(test)]
use everywhere_core::machine::{index_machine_with, indexed_mount_points};
use everywhere_core::mounts::{Away, on_demand, parse_mountinfo};
use everywhere_core::props::marks::Marks;
use everywhere_core::props::rules::{self, PropRules};
use everywhere_core::props::{PropSource, PropStore, Props, SidecarIo, Sidecars, extract, is_candidate};
use everywhere_core::proto::{
    CANCELLED, DATE_RUN, DEFAULT_SOCKET, DESCENDING, DISK_SIZE, FILE_ID, FRESH, HARD_LINKS, JOURNAL_CREATED,
    JOURNAL_DELETED, JOURNAL_MODIFIED, JOURNAL_MOVED, JOURNAL_RENAMED, JournalEntry, KEEP_SELECTION,
    MATCH_CASE, MATCH_PATH, MAX_HASH_ROWS, MAX_JOURNAL_ROWS, MAX_REQUEST, MAX_ROW_BYTES, MAX_ROWS,
    MAX_THEN_KEYS, OPT_AND_OVER_OR, OPT_DIACRITICS, OPT_IGNORE_PUNCTUATION, OPT_IGNORE_WHITESPACE,
    OPT_OPERATOR_WORDS, OPT_PREFIX, OPT_SUFFIX, OPT_WILDCARDS_ANYWHERE, PARENT_FILE_ID, PHASE_QUERYING,
    PHASE_READING, PHASE_SORTING, PROPS, REGEX, RUN_COUNT, Request, Response, Row, SORT_NONE, TOTAL_SIZE,
    WHOLE_WORD, read_frame, run_page, write_frame,
};
use everywhere_core::query::result_options;
use everywhere_core::savefile;
use everywhere_core::sortindex::MetadataOrders;
use rayon::prelude::*;

use crate::accounts::{Accounts, CONNECTIONS, Who};
use crate::background::in_background;
use crate::indexlists::{self, Follower, Most, Step};
use crate::mountreader::{MountReader, Owner, Patience, Reading, Room};
use crate::{etp, http};
use everywhere_core::{
    Beside, Change, FLAG_DELETED, FLAG_DIR, FLAG_SYMLINK, Index, NameOrder, QueryOptions, Runs, SortKey,
    Visibility,
};
use everywhere_sys::{
    CAP_DAC_READ_SEARCH, block_termination_signals, drop_privileges, enter_private_mounts, hung_up, is_root,
    metadata_without_links, mount_read_only, open_file_or_folder, open_regular_file, peer_credentials,
    wait_for_termination,
};

mod changes;
mod journal;
mod properties;
mod reader;
mod rescan;
mod saved;
mod search;
mod serve;
mod settings;
#[cfg(test)]
mod tests;
mod update;

use crate::changelog::{ChangeLog, Changed};
use journal::*;
use properties::*;
use reader::*;
use rescan::*;
use saved::*;
use search::*;
use serve::*;
use settings::*;

const DEFAULT_STATE_DIR: &str = "/var/lib/everywhere";

/// The time between two looks at what is to be saved.
const SAVE_MINUTES: u64 = 5;

/// How long the live watch waits after a batch of changes before it takes the next.
const BATCH_GAP: Duration = Duration::from_millis(30);
/// It is as long as the batch took, up to this: the update takes about half of a processor's time at most, whatever an
/// account does to its files (63 % with batches that take longer than this), and so does what comes after each batch (the
/// lists that follow, the properties).
const LONGEST_GAP: Duration = Duration::from_secs(1);

const LIST_EPOCH: u64 = u64::MAX - 1;

/// Who a caller is: user id and group ids.
type Caller = (u32, Vec<u32>);

fn lock<T>(m: &Mutex<T>) -> MutexGuard<'_, T> {
    m.lock().unwrap_or_else(|e| e.into_inner())
}

/// Runs the work of a thread the service cannot do without until it returns; when it panics, it begins again after a pause.
fn keep_running(name: &str, mut work: impl FnMut()) {
    const PAUSE: Duration = Duration::from_millis(if cfg!(test) { 10 } else { 10_000 });
    while contained(&mut work).is_none() {
        eprintln!("everywhered: {name} failed (a bug: see the line above); it goes on in a moment");
        std::thread::sleep(PAUSE);
    }
}

/// Folder totals and the `batches` count they were made at.
type Totals = (u64, Arc<everywhere_core::Sizes>);

/// The time now as a Windows FILETIME.
fn now_filetime() -> i64 {
    let d = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap_or_default();
    (d.as_secs() as i64 + 11_644_473_600) * 10_000_000 + i64::from(d.subsec_nanos() / 100)
}

/// The index, plus the changes applied to it while a rescan is running.
struct Live {
    /// Shared with the searches that read files, which look at the index as it was when they began
    /// (`State::lend`): a change made meanwhile goes to a copy (`own_index`).
    index: Arc<Index>,
    /// For each index that is being made (a rescan reading the disks, a file list being put in): what was applied to
    /// this one since, to be replayed on the new one before it takes this one's place.
    recording: Vec<(u64, Vec<Change>)>,
    /// Entries the live watch added or changed, whose properties are read (`read_properties`).
    /// Kept with the index, so a swap that renumbers entries throws them away with it.
    props_queue: Vec<u32>,
}

impl Live {
    /// The index to change: itself, or a copy when a search still looks at it. `index` is empty until it is put back.
    fn own_index(&mut self) -> Index {
        Arc::try_unwrap(std::mem::take(&mut self.index)).unwrap_or_else(|shared| (*shared).clone())
    }

    /// What was applied since the last call, or since the recording began.
    fn recorded(&mut self, recorder: u64) -> Vec<Change> {
        let log = self.recording.iter_mut().find(|(n, _)| *n == recorder);
        log.map(|(_, log)| std::mem::take(log)).unwrap_or_default()
    }
}

/// The index and its properties as one search that reads files found them.
struct Lent {
    index: Arc<Index>,
    props: Arc<PropStore>,
}

/// Most states of the index kept at once for searches that read files, besides the current one. Each may take as much
/// memory as the index and the properties; past this a search holds changes up instead.
const LENT_MAX: usize = 2;

/// What one request looks at: the index, and which one it is.
#[derive(Clone, Copy)]
struct View<'a> {
    index: &'a Index,
    /// `State::batches` and `State::epoch` of this index.
    version: u64,
    epoch: u64,
    /// The properties of the same moment, for a request that does not hold the live index (`State::lend`).
    props: Option<&'a PropStore>,
}

/// The name order of the current index, and the entries added since it was built. A name-sorted
/// search merges the new entries in (one pass) rather than rebuilding the order from nothing;
/// a rescan or a compaction rebuilds it.
#[derive(Default)]
struct NameOrderState {
    order: NameOrder,
    pending: Vec<u32>,
}

/// Where a service begins to count the versions of its index: at the time. A window that still has the list of a service
/// that was started again meanwhile knows by the number that the list is old, so no two may use the same ones.
fn first_version() -> u64 {
    std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .map_or(0, |since| since.as_micros() as u64)
}

/// The old and the new path of what was renamed or moved.
type PathMove = (Vec<u8>, Vec<u8>);

struct State {
    live: RwLock<Live>,
    /// `None` only in tests, which have no kernel to watch.
    watcher: Mutex<Option<LiveWatcher>>,
    /// Change batches applied or index swaps made, counted from `first_version`; also identifies the index a cached
    /// visibility belongs to.
    batches: AtomicU64,
    /// Bumped whenever entries are renumbered (compaction, a rescan swapping the index in), which
    /// makes every result list held by a connection stale.
    epoch: AtomicU64,
    /// The value of `batches` when the index was last written to disk.
    saved: AtomicU64,
    visibility: Mutex<HashMap<Caller, (u64, Arc<Visibility>)>>,
    index_file: PathBuf,
    /// Tags, lengths, dimensions and the like read from media files, filled in the background.
    /// Lock order: `live`, then `props`.
    props: RwLock<Arc<PropStore>>,
    /// The `.metadata.efu` files of the index, whose values go over what the files hold (`read_properties`).
    /// Lock order: `live`, then `props`, then `sidecars`.
    sidecars: Mutex<Sidecars>,
    /// The epoch the records in `props` were matched to entries of; they are matched again when it changes.
    props_epoch: AtomicU64,
    /// The epoch in which every entry was looked at for properties to read (`u64::MAX`: none yet). From then on only
    /// `Live::props_queue` is. Written while `live` is held.
    props_looked: AtomicU64,
    /// The look for tags, ratings and comments of the desktop; `None` when none is due, or while a part is looked at. One
    /// is due at the start, after a rescan, and when changes were lost count of.
    marks_look: Mutex<Option<MarksLook>>,
    /// Properties were added since they were last written to disk.
    props_dirty: AtomicBool,
    /// How often properties were read for a search (`read_properties_for`): a list from before may lack files.
    props_asked: AtomicU64,
    /// Renames and moves (old, new) since the records last followed them, in this epoch (`follow_moves`).
    props_moved: Mutex<(u64, Vec<PathMove>)>,
    props_file: PathBuf,
    hashes_file: PathBuf,
    /// What a search may read from files, by default and at most.
    limit_config: LimitConfig,
    /// What is kept out of the index (the config file's `exclude-` lines).
    excludes: Excludes,
    /// Which properties are kept and of which files (`indexed-properties = ...`, `properties-max-size = ...`).
    prop_rules: PropRules,
    /// Properties read to show a row, for those not kept, by path with the size and write time they were read at.
    shown_props: Mutex<HashMap<Vec<u8>, (u64, i64, Props)>>,
    /// The fields the index leaves out and the orders kept ready (`index-size = no`, `fast-sort = ...`).
    fields: FieldSettings,
    filesystem_policies: Policies,
    /// What users opened from the program, and the file it is saved in.
    runs: Mutex<RunStore>,
    runs_file: PathBuf,
    /// A caller's history matched to entry numbers, with the `batches` and store `version` it was made at.
    runs_view: Mutex<HashMap<Caller, RunView>>,
    /// Hashes and text matches worked out by searches that read file contents.
    content: Mutex<ContentCache>,
    /// Folder sizes as each caller sees them, and the `batches` count they were made at.
    totals: Mutex<HashMap<Caller, Totals>>,
    /// The running searches of connections, by the user's id, so that `Request::Cancel` can stop them.
    searches: Mutex<Vec<(u32, Arc<Ctl>)>>,
    /// What each account has open and running.
    accounts: Arc<Accounts>,
    /// The owners of files the log already says of that there is no room for all their properties.
    props_full: Mutex<HashSet<u32>>,
    /// Asks the rescan thread for a rescan, and when one was last asked for (they are not started closer than
    /// `RESCAN_GAP`).
    rescan: Mutex<Option<(Sender<()>, Option<Instant>)>>,
    /// Set when the next wake of the rescan thread is to read every volume; otherwise it reads the mounts below.
    rescan_all: AtomicBool,
    /// The same, since changes were lost. An account can bring that about as often as it likes, so these are paced.
    changes_lost: AtomicBool,
    /// Where they were lost, when that is known: the mounts of these drives are read again, not all.
    lost_on: Mutex<HashSet<Vec<u8>>>,
    /// How many of how many mounts the first start has read; as many as there are, it is over.
    drives_read: (AtomicUsize, AtomicUsize),
    /// Mount points asked for by `Request::RescanMount` and not read yet.
    rescan_mounts: Mutex<Vec<Vec<u8>>>,
    /// The network mounts to index, of those mounted now; and whose the entries of each one that may be are (one
    /// whose account does not exist is not here).
    network: Mutex<Vec<NetworkMount>>,
    network_owners: HashMap<Vec<u8>, Owner>,
    /// Those somebody asked to have read again now.
    network_asked: Mutex<HashSet<Vec<u8>>>,
    /// Tells the thread that follows the file lists that one may have changed.
    look_at_lists: Mutex<Option<Sender<()>>>,
    /// `filelist-properties = yes`: a file list's searches read the listed files the caller may read.
    list_props: bool,
    /// The mount points the index is made of, for the same request to check against; mounts made after the
    /// service started are added (and taken away when unmounted) by the rescan thread.
    indexed_mounts: Mutex<Vec<Vec<u8>>>,
    /// The kernel's number of each: a drive that was away for a moment is mounted at the same place, by the same
    /// name, and is another mount.
    mount_numbers: Mutex<HashMap<Vec<u8>, u64>>,
    /// Those mounted after the service started: sticks and the like, which somebody will want to eject.
    later_mounts: Mutex<HashSet<Vec<u8>>>,
    /// What changed, for the Index Journal.
    journal: Mutex<Journal>,
    journal_file: PathBuf,
    /// The entries each batch of live changes modified, for `Request::Update`.
    changes: Mutex<ChangeLog>,
    sort_orders: Mutex<MetadataOrders>,
    /// The name order of the current index (see `NameOrderState`). Lock order: `live`, then this.
    name_order: RwLock<NameOrderState>,
    save_lock: Mutex<()>,
    /// The service is about to end: nothing is begun that the end would wait for.
    stopping: AtomicBool,
    /// Held while an index is made that takes the live one's place, and by what changes who may see what, so that
    /// neither is lost to the other. Lock order: this, then `live`.
    rebuilding: Mutex<()>,
    recorders: AtomicU64,
    /// Files with several names that something happened to while other indexes were being made, with the last of those
    /// (`changed_by_other_names`).
    linked_later: Mutex<Vec<(u64, Linked)>>,
    lent: Mutex<Vec<std::sync::Weak<Lent>>>,
    /// What the connections have selected in the index.
    selections: Mutex<Vec<std::sync::Weak<Mutex<Selected>>>>,
    service_uid: u32,
}

/// Tells the log when something the live changes wait for took long, so that a list that lags behind the disk can be
/// explained.
struct Late {
    what: &'static str,
    since: Instant,
}

impl Late {
    fn new(what: &'static str) -> Self {
        Self { what, since: Instant::now() }
    }
}

impl Drop for Late {
    fn drop(&mut self) {
        let took = self.since.elapsed().as_secs();
        if took >= 5 {
            eprintln!("everywhered: {} {took} s", self.what);
        }
    }
}

/// How long the service waits at most before it reads all drives again for changes that were lost since the last time.
const LONGEST_REST: Duration = Duration::from_secs(600);

impl State {
    /// Changes happened that nobody will tell of: the drives are read again, soon.
    fn lost_changes(&self, why: &str, rescans: &Sender<()>) {
        // One line for each rescan, however often it happens until then.
        if !self.changes_lost.swap(true, Ordering::AcqRel) {
            eprintln!("everywhered: {why}; rescanning");
        }
        let _ = rescans.send(());
    }

    /// The same, when it is known which files they were of: only the drives with them are read again.
    fn lost_changes_of<'a>(
        &self,
        why: &str,
        files: impl Iterator<Item = &'a [u8]>,
        mountinfo: &str,
        rescans: &Sender<()>,
    ) {
        let drives = rescan::mounts_of_the_drives(files, mountinfo);
        if drives.is_empty() {
            return self.lost_changes(why, rescans);
        }
        let mut lost_on = lock(&self.lost_on);
        if lost_on.is_empty() && !self.changes_lost.load(Ordering::Acquire) {
            eprintln!(
                "everywhered: {why}; rescanning {}",
                drives.iter().map(|d| String::from_utf8_lossy(d)).collect::<Vec<_>>().join(", ")
            );
        }
        lost_on.extend(drives);
        drop(lost_on);
        let _ = rescans.send(());
    }

    fn read(&self) -> RwLockReadGuard<'_, Live> {
        self.live.read().unwrap_or_else(|e| e.into_inner())
    }

    /// Takes the index for writing without queueing as a writer: a queued writer stops every new
    /// search from starting, and a search that reads file contents can hold the index for many
    /// seconds. Tries again until the readers are done; after 30 seconds it queues after all.
    /// A search that looks at the index without holding it (`lend`) makes the change go to a copy, so one that
    /// is soon over is waited for.
    fn write(&self) -> RwLockWriteGuard<'_, Live> {
        let _late = Late::new("a change waited for the index");
        for tries in 0..6000 {
            match self.live.try_write() {
                Ok(guard) if tries >= 40 || Arc::strong_count(&guard.index) == 1 => return guard,
                Ok(guard) => {
                    drop(guard);
                    std::thread::sleep(Duration::from_millis(5));
                }
                Err(std::sync::TryLockError::Poisoned(e)) => return e.into_inner(),
                Err(std::sync::TryLockError::WouldBlock) => std::thread::sleep(Duration::from_millis(5)),
            }
        }
        self.live.write().unwrap_or_else(|e| e.into_inner())
    }

    /// The index and its properties for a search, which may take many seconds: it looks at them as
    /// they are now without holding anything up. `None` when enough older states are in use already.
    fn lend(&self, index: &Arc<Index>, epoch: u64) -> Option<Arc<Lent>> {
        let now = Lent { index: Arc::clone(index), props: Arc::clone(&self.props_for(index, epoch)) };
        let mut lent = lock(&self.lent);
        lent.retain(|l| l.strong_count() > 0);
        let state = |l: &Lent| (Arc::as_ptr(&l.index), Arc::as_ptr(&l.props));
        let mut older: Vec<_> = lent.iter().filter_map(|l| l.upgrade()).map(|l| state(&l)).collect();
        older.retain(|l| *l != state(&now));
        older.sort_unstable();
        older.dedup();
        if older.len() >= LENT_MAX {
            return None;
        }
        let now = Arc::new(now);
        lent.push(Arc::downgrade(&now));
        Some(now)
    }

    /// What this caller may see in `index`, reusing the last answer if nothing changed.
    fn visibility(&self, caller: &Caller, index: &Index, now: u64) -> Arc<Visibility> {
        let mut cache = lock(&self.visibility);
        if let Some((made, v)) = cache.get(caller)
            && *made == now
        {
            return v.clone();
        }
        if cache.len() >= 64 {
            cache.clear();
        }
        let v = Arc::new(index.visible_to(caller.0, &caller.1));
        cache.insert(caller.clone(), (now, v.clone()));
        v
    }

    /// For each entry its size, or for a folder the total of the files below it, counting only what
    /// this caller can see. Reused until the index changes.
    fn totals_for(&self, caller: &Caller, index: &Index, now: u64) -> Arc<everywhere_core::Sizes> {
        if let Some((made, t)) = lock(&self.totals).get(caller)
            && *made == now
        {
            return t.clone();
        }
        let visible = self.visibility(caller, index, now);
        let t = Arc::new(index.folder_totals_for(Some(&visible)));
        let mut cache = lock(&self.totals);
        if cache.len() >= 16 {
            cache.clear();
        }
        cache.insert(caller.clone(), (now, t.clone()));
        t
    }

    /// The name order with every entry of the live index in it, if there is one yet.
    fn ready_name_order(&self, index: &Index) -> RwLockWriteGuard<'_, NameOrderState> {
        let mut state = self.name_order.write().unwrap_or_else(|error| error.into_inner());
        if !state.pending.is_empty() {
            let added = std::mem::take(&mut state.pending);
            state.order.insert(index, &added);
        }
        state
    }

    /// What this caller opened from the program, matched to the entries of the current index.
    fn runs_for(&self, caller: &Caller, index: &Index, now: u64) -> Arc<Runs> {
        let store = lock(&self.runs);
        if let Some((made, version, r)) = lock(&self.runs_view).get(caller)
            && (*made, *version) == (now, store.version)
        {
            return r.clone();
        }
        let mut runs = Runs::new();
        if let Some(user) = store.users.get(&caller.0) {
            let paths: Vec<&[u8]> = user.keys().map(Vec::as_slice).collect();
            let visible = self.visibility(caller, index, now);
            for (id, value) in index.find_paths(&paths).into_iter().zip(user.values()) {
                if let Some(id) = id.filter(|&id| index.is_visible(&visible, id)) {
                    runs.insert(id, *value);
                }
            }
        }
        let runs = Arc::new(runs);
        let mut views = lock(&self.runs_view);
        if views.len() >= 16 {
            views.clear();
        }
        views.insert(caller.clone(), (now, store.version, runs.clone()));
        runs
    }

    /// The properties, matched to the entries of the current index.
    fn props_for(&self, index: &Index, epoch: u64) -> RwLockReadGuard<'_, Arc<PropStore>> {
        if self.props_epoch.load(Ordering::Acquire) != epoch {
            let mut store = self.props.write().unwrap_or_else(|e| e.into_inner());
            if self.props_epoch.load(Ordering::Acquire) != epoch {
                Arc::make_mut(&mut store).attach(index);
                self.props_epoch.store(epoch, Ordering::Release);
            }
        }
        self.props.read().unwrap_or_else(|e| e.into_inner())
    }
}

/// Runs `work`, and what it does in parallel, on threads no other request uses at the time, so that the system
/// shares the processors between a search that takes long and the others: on common threads a quick one would wait
/// behind all the pieces of the slow one.
fn on_own_threads<T: Send>(work: impl FnOnce() -> T + Send) -> T {
    /// Kept for the next request; more are made while more requests run at once.
    const KEPT: usize = 2;
    static IDLE: Mutex<Vec<rayon::ThreadPool>> = Mutex::new(Vec::new());
    let ready = lock(&IDLE).pop();
    let pool = ready.or_else(|| {
        let threads = std::thread::available_parallelism().map_or(1, usize::from);
        let named = |n| format!("everywhere-s{n}");
        rayon::ThreadPoolBuilder::new().num_threads(threads).thread_name(named).build().ok()
    });
    let Some(pool) = pool else { return work() };
    let done = pool.install(work);
    let mut idle = lock(&IDLE);
    if idle.len() < KEPT {
        idle.push(pool);
    }
    done
}

/// Blocks of this size or more go back to the system as soon as they are freed (`return_large_blocks`). Large
/// enough that a search over a million entries (4 bytes each) keeps its memory for the next one: taking it anew
/// costs a broad search one or two milliseconds.
const LARGE_BLOCK: i32 = 8 << 20;

/// How much the service may grow before the memory it freed is given back to the system, looked at each minute.
const KEPT_MEMORY: usize = 32 << 20;

const HELP: &str = "\
Usage: everywhered [switches...]

The Everywhere file search service; systemd starts it as root.

Options:
  --config FILE        the settings (default /etc/everywhere/everywhered.conf)
  --socket PATH        where programs ask (default /run/everywhere/everywhere.sock)
  --state FOLDER       where the index is saved (default /var/lib/everywhere)
  --user NAME          the account it works as (default everywhere)
  -h, --help           print this list and exit
";

pub fn run() -> io::Result<()> {
    everywhere_sys::return_large_blocks(LARGE_BLOCK);
    let mut args = std::env::args_os().skip(1).map(|a| a.to_string_lossy().into_owned());
    let mut socket = PathBuf::from(DEFAULT_SOCKET);
    let mut state_dir = PathBuf::from(DEFAULT_STATE_DIR);
    let mut user = String::from("everywhere");
    let mut config = PathBuf::from(CONFIG_FILE);
    while let Some(arg) = args.next() {
        let mut value =
            |what: &str| args.next().ok_or_else(|| io::Error::other(format!("{what} needs a value")));
        match arg.as_str() {
            "--socket" => socket = PathBuf::from(value("--socket")?),
            "--state" => state_dir = PathBuf::from(value("--state")?),
            "--user" => user = value("--user")?,
            "--config" => config = PathBuf::from(value("--config")?),
            "-h" | "--help" => {
                print!("{HELP}");
                return Ok(());
            }
            other => return Err(io::Error::other(format!("unknown argument {other}"))),
        }
    }
    if !is_root() {
        return Err(io::Error::other("must be started as root; it switches to the service user itself"));
    }
    // Limits on what searches read from files: built in, unless the administrator's file changes them.
    let config_text = match std::fs::read_to_string(&config) {
        Ok(text) => Some(text),
        Err(e) if e.kind() == io::ErrorKind::NotFound => None,
        Err(e) => return Err(io::Error::other(format!("{}: {e}", config.display()))),
    };
    // The servers' password hashes are in a file beside it that only root reads (read now, before the privileges
    // go); lines there count as lines of the first file.
    let config_text = match (config_text, std::fs::read_to_string(config.with_file_name("secrets.conf"))) {
        (text, Ok(secrets)) => Some(format!("{}\n{secrets}", text.unwrap_or_default())),
        (text, Err(_)) => text,
    };
    // A server whose settings cannot be used is left off, and the log says why: searching does not stop over it.
    let server_off = |which: &str, why: &dyn std::fmt::Display| {
        eprintln!("everywhered: the {which} is off: {}: {why}", config.display());
    };
    let (limit_config, http_config, etp_config, excludes, fields, prop_rules) = match &config_text {
        Some(text) => {
            let bad = |e: String| io::Error::other(format!("{}: {e}", config.display()));
            (
                LimitConfig::parse(text).map_err(bad)?,
                http::HttpConfig::parse(text).unwrap_or_else(|why| {
                    server_off("search page (HTTP server)", &why);
                    None
                }),
                etp::EtpConfig::parse(text).unwrap_or_else(|why| {
                    server_off("ETP server", &why);
                    None
                }),
                Excludes::parse(text).map_err(bad)?,
                FieldSettings::parse(text).map_err(bad)?,
                PropRules::parse(text).map_err(bad)?,
            )
        }
        None => (
            LimitConfig::BUILT_IN,
            None,
            None,
            Excludes::default(),
            FieldSettings::default(),
            PropRules::default(),
        ),
    };
    let filesystem_policies =
        Policies::parse(config_text.as_deref().unwrap_or("")).map_err(io::Error::other)?;
    // The ETP server, when asked for: bound now, while root, answering as one account.
    let etp_listener = match &etp_config {
        Some(c) => 'etp: {
            let (who, listener) = match identity(&c.user)
                .and_then(|who| Ok((who, std::net::TcpListener::bind((c.bind, c.port))?)))
            {
                Ok(both) => both,
                Err(why) => {
                    server_off("ETP server", &why);
                    break 'etp None;
                }
            };
            if !c.bind.is_loopback() {
                eprintln!(
                    "everywhered: WARNING: the ETP server on {} sends its login in clear text to anyone on the network",
                    c.bind
                );
            }
            Some((listener, who))
        }
        None => None,
    };
    // The search page, when asked for: its port is bound now, while root, and it answers as one account.
    let http_listener = match &http_config {
        Some(c) => 'http: {
            let (who, listener) = match identity(&c.user)
                .and_then(|who| Ok((who, std::net::TcpListener::bind((c.bind, c.port))?)))
            {
                Ok(both) => both,
                Err(why) => {
                    server_off("search page (HTTP server)", &why);
                    break 'http None;
                }
            };
            if !c.bind.is_loopback() {
                eprintln!(
                    "everywhered: WARNING: the search page on {} is plain HTTP, readable by anyone on the network",
                    c.bind
                );
            }
            Some((listener, who))
        }
        None => None,
    };
    let service_account = if user == "root" { None } else { Some(account(&user)?) };

    // ---- As root. Nothing in this part reads file system data, and no thread exists yet.

    // The mount table as the rest of the system sees it: process 1's view. This process's
    // own view can differ, because a service manager may give it a private one, and it is
    // about to add mounts of its own.
    let mountinfo = std::fs::read_to_string("/proc/1/mountinfo")
        .or_else(|_| std::fs::read_to_string("/proc/self/mountinfo"))?;

    // First, while nothing is open that another account must not have, and signals still end what is started.
    let network_readers = network_readers(
        &filesystem_policies,
        &configured_mount_points(&mountinfo, &filesystem_policies),
        service_account,
    );

    // Termination signals are collected by a thread started later, so every thread must
    // have them blocked from the start.
    block_termination_signals()?;

    // The saved index lists every file name on the machine: only the service user may read it.
    std::fs::create_dir_all(&state_dir)?;
    std::fs::set_permissions(&state_dir, std::fs::Permissions::from_mode(0o700))?;
    if let Some((uid, gid)) = service_account {
        std::os::unix::fs::chown(&state_dir, Some(uid), Some(gid))?;
        // A file left behind by an older run as root would be unreadable once root is gone.
        for entry in std::fs::read_dir(&state_dir)?.flatten() {
            std::os::unix::fs::lchown(entry.path(), Some(uid), Some(gid))?;
        }
    }
    let index_file = state_dir.join(Saved::INDEX);

    // btrfs can only be watched through a mount of its top level. Mount those in a private
    // namespace: invisible to everyone else, and gone when this process exits.
    enter_private_mounts()?;
    let mut tops: Vec<(String, PathBuf)> = Vec::new();
    for m in parse_mountinfo(&mountinfo) {
        if m.fstype == "btrfs" && !tops.iter().any(|(dev, _)| *dev == m.source) {
            let dir = PathBuf::from(format!("/run/everywhere/top-{}", tops.len()));
            std::fs::create_dir_all(&dir)?;
            mount_read_only(Path::new(&m.source), &dir, "btrfs", "subvolid=5")?;
            tops.push((m.source, dir));
        }
    }
    let targets = watch_targets_with_policies(
        &mountinfo,
        &|dev| tops.iter().find(|(d, _)| d == dev).map(|(_, p)| p.clone()),
        &filesystem_policies,
    );

    // Watches are placed before the scan, so nothing can fall between the two.
    let watch = PreparedWatch::new(&targets)?;
    let unwatched = watch.unwatched.clone();
    let devices = open_raw_devices(&mountinfo);

    // Anyone may connect; what they get back depends on who they are. Connections made
    // before anything can be answered simply wait.
    if let Some(dir) = socket.parent() {
        std::fs::create_dir_all(dir)?;
    }
    let _ = std::fs::remove_file(&socket);
    let listener = UnixListener::bind(&socket)?;
    std::fs::set_permissions(&socket, std::fs::Permissions::from_mode(0o666))?;

    match service_account {
        Some((uid, gid)) => {
            drop_privileges(uid, gid, &[CAP_DAC_READ_SEARCH])?;
            eprintln!("everywhered: now running as {user} (uid {uid})");
        }
        None => eprintln!("everywhered: WARNING: staying root, as asked"),
    }

    // ---- As the service user from here on.

    let mut watcher = watch.start()?;
    let away = Away::of(&parse_mountinfo(&mountinfo));
    watcher.set_away(away.clone());
    let network_owners: HashMap<Vec<u8>, Owner> =
        network_readers.iter().map(|(point, owner, _)| (point.clone(), *owner)).collect();
    let mut network = network_mounts(&mountinfo, &filesystem_policies);
    let network_points: Vec<Vec<u8>> = network.iter().map(|m| m.mount.mount_point.clone()).collect();
    network.retain(|m| network_owners.contains_key(&m.mount.mount_point));
    let Saved {
        index: saved,
        props: saved_props,
        journal: saved_journal,
        runs: saved_runs,
        hashes: saved_hashes,
    } = Saved::load(&state_dir);
    let saved_props = props_under(&state_dir, &prop_rules, saved_props);
    let saved_journal = saved_journal.under(&fields, &state_dir.join(Saved::JOURNAL));
    if !saved_props.is_empty() {
        eprintln!("everywhered: loaded properties of {} files", saved_props.len());
    }
    if !saved_runs.users.is_empty() {
        eprintln!("everywhered: loaded the run history of {} users", saved_runs.users.len());
    }
    if !saved_hashes.digests.is_empty() {
        eprintln!("everywhered: loaded hashes of {} files", saved_hashes.digests.len());
    }
    let saved = saved.map(|mut index| {
        eprintln!("everywhered: loaded {} entries from {}", index.len(), index_file.display());
        // The lists are read again: a list may have changed while the service was stopped, and an index saved
        // before files' lists were read has them for folders only.
        index.set_reach(Arc::new(reach_of(&mountinfo, &filesystem_policies, &away)));
        index.set_away(away.into());
        index.mark_network(&network_points);
        index.attach_acls(&mounts_without_acls(&mountinfo))
    });
    let loaded = saved.is_some();
    let index = match saved {
        // The saved index may have been made under other rules.
        Some(index) if excludes.is_empty() => index,
        Some(index) => index.filtered(&excludes),
        None => {
            // Empty: the drives are read below, while those that are read already can be searched.
            index_mounts_with_policies(&mountinfo, &devices, Some(&[]), &filesystem_policies)?.0
        }
    };
    let index = filter_saved_mounts(index, &mountinfo, &filesystem_policies);
    let mut index = without_others_mounts(index, &network, &network_owners);
    // One the saved index left out and that is wanted again comes with the rescan below.
    index.omit(fields.omit);
    if fields.no_recent {
        index.clear_recent();
    }
    index.keep_children();
    let indexed_mounts = configured_mount_points(&mountinfo, &filesystem_policies);
    let first = if loaded { Vec::new() } else { smallest_first(&indexed_mounts) };
    let mut saved_orders = MetadataOrders::default();
    saved_orders.load(&state_dir, &index_file, &index, 0);
    saved_orders
        .retain(|key| fields.keeps_order(key) && !(fields.no_recent && key == SortKey::RecentlyChanged));
    // A second and a half for a million files. The rescan that follows a loaded index makes the order of its own.
    let order = if loaded { NameOrder::default() } else { index.name_order() };
    let name_order = RwLock::new(NameOrderState { order, pending: Vec::new() });
    let state = Arc::new(State {
        live: RwLock::new(Live { index: Arc::new(index), recording: Vec::new(), props_queue: Vec::new() }),
        rebuilding: Mutex::new(()),
        recorders: AtomicU64::new(0),
        linked_later: Mutex::default(),
        lent: Mutex::new(Vec::new()),
        selections: Mutex::default(),
        watcher: Mutex::new(Some(watcher)),
        batches: AtomicU64::new(first_version()),
        epoch: AtomicU64::new(0),
        saved: AtomicU64::new(u64::MAX),
        visibility: Mutex::new(HashMap::new()),
        index_file,
        props: RwLock::new(Arc::new(saved_props)),
        sidecars: Mutex::new(Sidecars::default()),
        props_epoch: AtomicU64::new(u64::MAX),
        props_looked: AtomicU64::new(u64::MAX),
        marks_look: Mutex::new(Some(MarksLook::default())),
        props_dirty: AtomicBool::new(false),
        props_asked: AtomicU64::new(0),
        props_moved: Mutex::default(),
        props_file: state_dir.join(Saved::PROPS),
        hashes_file: state_dir.join(Saved::HASHES),
        limit_config,
        excludes: excludes.clone(),
        prop_rules,
        shown_props: Mutex::new(HashMap::new()),
        fields,
        filesystem_policies,
        runs: Mutex::new(saved_runs),
        runs_file: state_dir.join(Saved::RUNS),
        runs_view: Mutex::new(HashMap::new()),
        content: Mutex::new(saved_hashes),
        totals: Mutex::new(HashMap::new()),
        searches: Mutex::new(Vec::new()),
        accounts: Arc::default(),
        props_full: Mutex::default(),
        rescan: Mutex::new(None),
        rescan_all: AtomicBool::new(false),
        changes_lost: AtomicBool::new(false),
        lost_on: Mutex::default(),
        drives_read: (AtomicUsize::new(0), AtomicUsize::new(first.len())),
        rescan_mounts: Mutex::new(Vec::new()),
        network: Mutex::new(network),
        network_owners,
        network_asked: Mutex::new(HashSet::new()),
        look_at_lists: Mutex::new(None),
        indexed_mounts: Mutex::new(indexed_mounts),
        mount_numbers: Mutex::default(),
        later_mounts: Mutex::default(),
        list_props: list_props_setting(config_text.as_deref().unwrap_or("")),
        journal: Mutex::new(saved_journal),
        journal_file: state_dir.join(Saved::JOURNAL),
        changes: Mutex::new(ChangeLog::default()),
        sort_orders: Mutex::new(saved_orders),
        name_order,
        save_lock: Mutex::new(()),
        stopping: AtomicBool::new(false),
        service_uid: service_account.map_or(0, |(uid, _)| uid),
    });
    state.log_memory("at start");

    // Rescans are requested through this channel: once at start when the index came from
    // disk, and whenever the kernel says it dropped events.
    let (rescan_tx, rescan_rx) = channel::<()>();
    *lock(&state.rescan) = Some((rescan_tx.clone(), None));
    if loaded {
        state.rescan_all.store(true, Ordering::Release);
        let _ = rescan_tx.send(());
    }
    let worker = state.clone();
    let mut first = Some(first).filter(|first| !first.is_empty());
    let rescans = move || {
        if let Some(first) = first.take() {
            worker.read_first(&mountinfo, &devices, &first);
        }
        let mut mountinfo = mountinfo.clone();
        let mut mounts_read = Instant::now();
        worker.other_mounts(&lock(&worker.indexed_mounts).clone(), &mountinfo);
        let mut written_when_read: HashMap<Vec<u8>, u64> = HashMap::new();
        let mut writes = Writes::default();
        // Since when, and for how long, nothing is read again because changes were lost.
        let mut resting = None;
        let mut schedules: Vec<Schedule> = parse_mountinfo(&mountinfo)
            .into_iter()
            .filter_map(|m| {
                let p = worker.filesystem_policies.for_mount(&m.fstype, &m.mount_point);
                // One the kernel tells nothing of is read again as often as one that is mounted later.
                let seconds = match p.rescan_seconds {
                    0 if unwatched.contains(&m.mount_point) => UNWATCHED_RESCAN_SECONDS,
                    seconds => seconds,
                };
                (worker.filesystem_policies.includes_mount(&m.fstype, &m.mount_point) && seconds > 0)
                    .then_some((m.mount_point, seconds, Instant::now()))
            })
            .collect();
        let mut orders_looked = Instant::now();
        loop {
            if matches!(
                rescan_rx.recv_timeout(Duration::from_secs(1)),
                Err(std::sync::mpsc::RecvTimeoutError::Disconnected)
            ) {
                break;
            }
            while rescan_rx.try_recv().is_ok() {} // one rescan answers all requests so far
            if orders_looked.elapsed() >= Duration::from_secs(60) {
                orders_looked = Instant::now();
                lock(&worker.sort_orders).let_go(Duration::from_secs(300), |_| false);
            }
            // Mounts made or taken away since: the mount table is read again every few seconds. A new mount is
            // read by walking it, but for FAT and exFAT (the other raw devices and the watches were set up as
            // root, before the privileges were dropped), and it is not followed live: it is read again when something was
            // written to it, and on its schedule.
            if mounts_read.elapsed() >= MOUNT_CHECK {
                mounts_read = Instant::now();
                let now = std::fs::read_to_string("/proc/1/mountinfo");
                worker.follow_reach(now.as_ref().unwrap_or(&mountinfo));
                if let Ok(now) = now {
                    if now != mountinfo {
                        mountinfo = now;
                        worker.follow_network(&mountinfo);
                    }
                    // Whatever the table says: a drive that was put in again since can be in it as it was.
                    let mut new = Vec::new();
                    for (mount, seconds) in worker.follow_mounts(&mountinfo, &mut schedules) {
                        written_when_read.remove(&mount);
                        new.push(mount.clone());
                        eprintln!(
                            "everywhered: {} was mounted: read now, when it is written to and every {seconds} s, not followed live",
                            String::from_utf8_lossy(&mount)
                        );
                    }
                    // Looked at before the reading, which can miss what is written meanwhile.
                    let looked = worker.written_unwatched(&mountinfo, &unwatched);
                    for mount in writes.changed(&looked) {
                        if !new.contains(&mount) {
                            new.push(mount);
                        }
                    }
                    let began = Instant::now();
                    // Before whatever else is due, which can be all the drives: somebody has just put it in. One that
                    // cannot be read stays due.
                    let written =
                        if new.is_empty() { HashMap::new() } else { State::written_on_demand(&mountinfo) };
                    if !new.is_empty() && attempt(|| worker.rescan_mounts(&mountinfo, &devices, &new)).is_ok()
                    {
                        for (_, _, last) in schedules.iter_mut().filter(|(mount, ..)| new.contains(mount)) {
                            *last = Instant::now();
                        }
                        written_when_read
                            .extend(written.into_iter().filter(|(mount, _)| new.contains(mount)));
                    }
                    writes.read(&new, &looked, began.elapsed());
                }
            }
            let mut mounts = std::mem::take(&mut *lock(&worker.rescan_mounts));
            let rested = resting.is_none_or(|(since, rest): (Instant, Duration)| since.elapsed() >= rest);
            let lost = rested && worker.changes_lost.load(Ordering::Acquire);
            // The drives changes were lost on, when it is known which.
            let lost_on = if rested { std::mem::take(&mut *lock(&worker.lost_on)) } else { HashSet::new() };
            let some_lost = !lost_on.is_empty();
            let indexed = if some_lost { lock(&worker.indexed_mounts).clone() } else { Vec::new() };
            for mount in lost_on {
                if indexed.contains(&mount) && !mounts.contains(&mount) {
                    mounts.push(mount);
                }
            }
            let all = worker.rescan_all.swap(false, Ordering::AcqRel) || lost;
            if all {
                worker.changes_lost.store(false, Ordering::Release);
            }
            let due =
                |seconds: u32, last: &Instant| last.elapsed() >= Duration::from_secs(u64::from(seconds));
            let written = match schedules.iter().any(|(_, seconds, last)| due(*seconds, last)) {
                true => State::written_on_demand(&mountinfo),
                false => HashMap::new(),
            };
            for (mount, seconds, last) in &mut schedules {
                if all || due(*seconds, last) {
                    if let Some(&written) = written.get(mount)
                        && written_when_read.insert(mount.clone(), written) == Some(written)
                        && !all
                    {
                        *last = Instant::now();
                        continue;
                    }
                    if !mounts.contains(mount) {
                        mounts.push(mount.clone());
                    }
                    *last = Instant::now();
                }
            }
            if !all && mounts.is_empty() {
                continue;
            }
            if !all {
                // Those that would be read soon come along, so that they stay together.
                for (mount, seconds, last) in &mut schedules {
                    if last.elapsed() >= Duration::from_secs(u64::from(*seconds) * 4 / 5)
                        && !mounts.contains(mount)
                        // One mounted on demand waits for its own time, when it is known whether it was written to.
                        && !written.contains_key(mount)
                    {
                        mounts.push(mount.clone());
                        *last = Instant::now();
                    }
                }
            }
            let began = Instant::now();
            let outcome = if all {
                attempt(|| worker.rescan(&mountinfo, &devices))
            } else {
                attempt(|| worker.rescan_mounts(&mountinfo, &devices, &mounts))
            };
            match outcome {
                Ok(()) => {
                    // A drive that is read again every few minutes is no reason to write all of the index as often.
                    if let Err(e) = if all { worker.save() } else { worker.save_what_is_due() } {
                        eprintln!("everywhered: could not save {e}");
                    }
                    everywhere_sys::release_freed_memory();
                    if all {
                        worker.log_memory("after a rescan");
                    }
                }
                Err(_) if worker.stopping.load(Ordering::Acquire) => return,
                Err(e) => {
                    eprintln!("everywhered: rescan failed, keeping the current index: {e}");
                    worker.order_names();
                }
            }
            if all || some_lost {
                resting = Some((Instant::now(), (began.elapsed() * 4).min(LONGEST_REST)));
            }
        }
    };
    std::thread::Builder::new()
        .name("everywhere-rescan".into())
        .spawn(move || keep_running("reading the drives again", rescans))?;

    let updater = state.clone();
    std::thread::Builder::new().name("everywhere-updates".into()).spawn(move || {
        let overflow_tx: Sender<()> = rescan_tx;
        // False when there is nothing more to follow.
        let follow = || {
            let late = Late::new("following changes waited for the watch");
            let mut watcher = lock(&updater.watcher);
            drop(late);
            let late = Late::new("looking at what changed took");
            let Some(polled) = watcher.as_mut().map(|w| w.poll(Duration::from_millis(200))) else {
                return false;
            };
            drop(watcher);
            drop(late);
            let mut poll = match polled {
                Ok(poll) => poll,
                Err(e) => {
                    eprintln!("everywhered: live updates stopped: {e}");
                    return false;
                }
            };
            let began = Instant::now();
            if poll.overflowed {
                updater.lost_changes("the kernel dropped events", &overflow_tx);
            }
            let (changes, short) =
                updater.changed_by_other_names(std::mem::take(&mut poll.linked), &poll.moves);
            poll.changes.extend(changes);
            if !short.is_empty() {
                let mountinfo = std::fs::read_to_string("/proc/1/mountinfo").unwrap_or_default();
                updater.lost_changes_of(
                    "files with very many names changed at once",
                    short.iter().map(|l| l.path.as_slice()),
                    &mountinfo,
                    &overflow_tx,
                );
            }
            if !poll.misspelled.is_empty() {
                let index = Arc::clone(&updater.read().index);
                poll.changes.extend(updater.spelled_right(&index, &poll.misspelled));
            }
            if !poll.moved_in.is_empty() {
                let index = Arc::clone(&updater.read().index);
                poll.changes.extend(everywhere_core::live::replaced(&index, &poll.moved_in, &poll.changes));
            }
            if !poll.changes.is_empty() {
                let late = Late::new("putting changes in the index took");
                updater.apply_moves(&poll.changes, &poll.moves);
                drop(late);
                // What happens in this time comes as one batch: a build or an unpacked archive makes thousands of
                // changes a second, and each batch has a cost of its own.
                std::thread::sleep(began.elapsed().clamp(BATCH_GAP, LONGEST_GAP));
            }
            true
        };
        loop {
            match contained(follow) {
                Some(true) => {}
                Some(false) => return,
                None => {
                    // What was in that batch is not in the index.
                    updater
                        .lost_changes("following a change failed (a bug: see the line above)", &overflow_tx);
                    std::thread::sleep(Duration::from_secs(1));
                }
            }
        }
    })?;

    for (point, _, reader) in network_readers {
        let keeper = state.clone();
        std::thread::Builder::new()
            .name("everywhere-net".into())
            .spawn(move || {
                if contained(|| keeper.keep_network(&point, reader, Patience::DEFAULT)).is_none() {
                    let point = String::from_utf8_lossy(&point);
                    eprintln!("everywhered: {point}: reading it failed (a bug: see the line above); it is not read again until the service restarts");
                }
            })?;
    }

    // The file lists of the settings: read now, and again as they change.
    if !state.fields.file_lists.is_empty() {
        let (look, looked) = channel::<()>();
        *lock(&state.look_at_lists) = Some(look);
        let keeper = state.clone();
        let lists = move || {
            let mut follower = Follower::new(&keeper.fields.file_lists, Most::DEFAULT);
            loop {
                let mut changed = false;
                follower.check(&mut |step| {
                    keeper.take_list(step);
                    changed = true;
                });
                if changed {
                    everywhere_sys::release_freed_memory();
                    std::thread::sleep(indexlists::PAUSE);
                }
                let _ = looked.recv_timeout(indexlists::LOOK_EVERY);
                while looked.try_recv().is_ok() {} // one look answers all
            }
        };
        std::thread::Builder::new()
            .name("everywhere-lists".into())
            .spawn(move || keep_running("reading the file lists", lists))?;
    }

    // Media properties are read in the background, a batch at a time, whenever the index has
    // changed or the last pass found more to do.
    let reader = state.clone();
    let properties = move || {
        #[cfg(target_os = "linux")]
        if let Err(error) = everywhere_sys::read_when_idle() {
            eprintln!("everywhered: properties are read like anything else: {error}");
        }
        let mut seen = u64::MAX;
        let mut more = false;
        loop {
            std::thread::sleep(Duration::from_secs(if more { 0 } else { 3 }));
            if reader.drives_left().is_some() {
                continue;
            }
            let version = reader.batches.load(Ordering::Acquire);
            if !more && version == seen && lock(&reader.marks_look).is_none() {
                continue;
            }
            seen = version;
            more = reader.read_properties();
        }
    };
    std::thread::Builder::new()
        .name("everywhere-props".into())
        .spawn(move || keep_running("reading the properties of files", properties))?;

    // Save now and then while there are unsaved changes.
    let saver = state.clone();
    let saves = move || {
        let (mut left, mut minute) = (0usize, 0);
        let mut said = everywhere_sys::allocated_bytes().unwrap_or(0);
        loop {
            minute += 1;
            std::thread::sleep(Duration::from_secs(60));
            // What searches and changes left behind in the threads' heaps since the last time.
            let resident = || everywhere_sys::resident_bytes().unwrap_or(0);
            if resident() > left + KEPT_MEMORY {
                everywhere_sys::release_freed_memory();
                left = resident();
            }
            left = left.min(resident());
            if minute % SAVE_MINUTES != 0 {
                saver.clear_out_early();
                continue;
            }
            if let Err(e) = saver.save_what_is_due() {
                eprintln!("everywhered: could not save {e}");
            }
            // What it has when it grew by a fifth, so that the log tells what a long day fills it with.
            let has = everywhere_sys::allocated_bytes().unwrap_or(0);
            if has > said + said / 5 {
                saver.log_memory("after a save");
                said = has;
            }
            lock(&saver.content).facts.take_if(|(_, used, _)| used.elapsed() > facts::KEPT);
        }
    };
    std::thread::Builder::new()
        .name("everywhere-save".into())
        .spawn(move || keep_running("saving", saves))?;

    // Save once more on the way out.
    let closer = state.clone();
    std::thread::Builder::new().name("everywhere-stop".into()).spawn(move || {
        if let Err(error) = wait_for_termination() {
            eprintln!("everywhered: could not wait for termination: {error}");
            std::process::exit(1);
        }
        eprintln!("everywhered: stopping");
        let began = Instant::now();
        if let Err(error) = closer.save_and_stop() {
            eprintln!("everywhered: could not save state before shutdown: {error}");
            std::process::exit(1);
        }
        eprintln!("everywhered: saved in {:.1} s", began.elapsed().as_secs_f64());
        std::process::exit(0);
    })?;

    if let (Some((listener, who)), Some(c)) = (etp_listener, etp_config) {
        eprintln!("everywhered: ETP server on {}:{} as {}", c.bind, c.port, c.user);
        once_read(&state, move |state| etp::serve(answer_as(state, who), listener, c))?;
    }
    if let (Some((listener, who)), Some(c)) = (http_listener, http_config) {
        eprintln!("everywhered: search page on http://{}:{}/ as {}", c.bind, c.port, c.user);
        once_read(&state, move |state| http::serve(answer_as(state, who), listener, c))?;
    }
    eprintln!("everywhered: listening on {}", socket.display());
    for stream in listener.incoming() {
        let Ok(stream) = stream else {
            // Out of file descriptors, most likely: trying again at once would only keep a processor busy.
            std::thread::sleep(Duration::from_millis(50));
            continue;
        };
        let state = state.clone();
        // Without a thread for it the connection is closed.
        let _ = std::thread::Builder::new().spawn(move || {
            // A client that misbehaves or disconnects only ends its own connection.
            let _ = serve(&state, stream);
        });
    }
    Ok(())
}
