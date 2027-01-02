//! A folder index owned by the same standard-user session as the Windows GUI.

use std::io::{self, Read, Write};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, AtomicU32, AtomicU64, AtomicUsize, Ordering};
use std::sync::{Arc, Mutex, RwLock};
use std::time::{Duration, Instant};

use crate::background::{as_scan, in_background};
use everywhere_core::content::{Algo, ContentSource, ShellValue};
use everywhere_core::exclude::Excludes;
use everywhere_core::filelist::{self, FileList};
use everywhere_core::listdiff::{list_diff, moved, put_in, ranges_of, take_out};
use everywhere_core::props::{PropSource, PropStore, extract};
use everywhere_core::proto::{
    DATE_RUN, DESCENDING, DISK_SIZE, FILE_ID, FRESH, HARD_LINKS, JOURNAL_CREATED, JOURNAL_DELETED,
    JOURNAL_MODIFIED, JOURNAL_MOVED, JOURNAL_RENAMED, KEEP_SELECTION, MATCH_CASE, MATCH_PATH, MAX_HASH_ROWS,
    MAX_JOURNAL_ROWS, MAX_REQUEST, MAX_RESPONSE, MAX_ROWS, MAX_THEN_KEYS, NOT_ALL_READ, OPT_AND_OVER_OR,
    OPT_DIACRITICS, OPT_IGNORE_PUNCTUATION, OPT_IGNORE_WHITESPACE, OPT_OPERATOR_WORDS, OPT_PREFIX,
    OPT_SUFFIX, OPT_WILDCARDS_ANYWHERE, PARENT_FILE_ID, PHASE_QUERYING, PHASE_READING, PHASE_SORTING,
    PROPERTY_FLAG, PROPERTY_NUMBER, PROPERTY_TEXT, PROPERTY_TIME, PROPS, REGEX, RUN_COUNT, Request, Response,
    Row, SORT_NONE, SORT_PROPERTY, TOTAL_SIZE, WHOLE_WORD, read_frame, write_frame,
};
use everywhere_core::query::{ResultOptions, result_options};
use everywhere_core::savefile;
use everywhere_core::{Beside, Change, Index, NameOrder, QueryOptions, SortKey};
use rayon::prelude::*;

use crate::changelog::{ChangeLog, Changed};
use crate::local::{self, Journal, KeptHashes, Limits, LocalReader, RunBook, Stop};
#[cfg(not(windows))]
use everywhere_core::{WalkOptions, walk};

/// A version of the index, and the old and the new path of what was renamed or moved by then.
type Moved = (u64, Vec<u8>, Vec<u8>);

#[derive(Default)]
struct Snapshot {
    index: Option<Index>,
    totals: Arc<everywhere_core::Sizes>,
    /// Worked out when the index is made, so sorting a broad search by name is a sort of numbers.
    /// Entries that came since have no place in it until somebody sorts by name (`Snapshot::names`).
    name_order: RwLock<NameOrder>,
    version: u64,
    /// Counts the scans that made an index: entries keep their numbers through live changes, not through a scan.
    scan: u64,
    /// Counts the changes made to a copy of the index because a search still looked at it (`change_current`).
    copies: u64,
    error: Option<String>,
}

impl Snapshot {
    /// The snapshot of an index that was just made or read, to be changed in place from here on.
    fn of(index: Index) -> Self {
        Self::with_order(index, None)
    }

    /// The same with the name order that was kept of this index, when there is one: making it is most of the work.
    fn with_order(mut index: Index, kept: Option<NameOrder>) -> Self {
        index.keep_children();
        Self {
            totals: Arc::new(index.folder_totals()),
            name_order: RwLock::new(kept.unwrap_or_else(|| index.name_order())),
            index: Some(index),
            ..Self::default()
        }
    }

    /// The name order with every entry of `index`, which is this snapshot's, in it.
    fn names(&self, index: &Index) -> std::sync::RwLockReadGuard<'_, NameOrder> {
        {
            let names = self.name_order.read().unwrap_or_else(|e| e.into_inner());
            if names.fits(index.len()) {
                return names;
            }
        }
        {
            let mut names = self.name_order.write().unwrap_or_else(|e| e.into_inner());
            let added: Vec<u32> = (names.entries() as u32..index.len() as u32).collect();
            if !added.is_empty() {
                names.insert(index, &added);
            }
        }
        self.name_order.read().unwrap_or_else(|e| e.into_inner())
    }
}

/// Where the name order of the saved index `path` is kept.
fn names_file(path: &Path) -> PathBuf {
    path.with_extension("names")
}

/// Saves the index of `snapshot` and, for the next start, its name order. (File lists are left out of a saved index, so
/// what comes back has other numbers.) Without the order the next start makes it again, so that it fails is only said.
fn save_with_names(snapshot: &Snapshot, index: &Index, path: &Path) -> io::Result<()> {
    index.save(path)?;
    let names = names_file(path);
    if index.has_lists() {
        let _ = std::fs::remove_file(names);
    } else if let Err(error) = snapshot.names(index).save(&names, path) {
        eprintln!("everywhere: could not save the name order for the next start: {error}");
    }
    Ok(())
}

/// Which index a connection's list is of. The list keeps numbers of entries and not the index itself, which would stay
/// in memory with it: live changes keep the numbers, and after another scan the list is searched again.
#[derive(Clone, Copy)]
struct Searched {
    version: u64,
    scan: u64,
    /// How many entries the index had.
    entries: u32,
    /// When the search was made (Unix seconds): `dm:today` is of that day.
    made: i64,
}

/// The index a scan replaced, and since when.
type Replaced = (Instant, Arc<Snapshot>);

/// How long the index from before a scan stays for the lists shown from it.
const REPLACED_KEPT: Duration = Duration::from_secs(if cfg!(test) { 5 } else { 20 });

/// A property's fast sort: the records' generation and the snapshot version it was made at, and the order.
type PropOrder = (u64, u64, Vec<u32>);

/// The window's -db, -no-db, -read-only and -load-delay, handed down in the environment: which file the saved index
/// is, whether it is loaded and saved, and how long a start waits for it to be there.
#[derive(Clone, Debug, Default, PartialEq)]
pub(crate) struct DatabaseUse {
    pub(crate) file: Option<PathBuf>,
    pub(crate) no_db: bool,
    pub(crate) read_only: bool,
    pub(crate) load_delay: Duration,
}

impl DatabaseUse {
    #[cfg_attr(not(windows), allow(dead_code))]
    fn from_env() -> Self {
        Self::from_vars(|name| std::env::var_os(name))
    }

    fn from_vars(get: impl Fn(&str) -> Option<std::ffi::OsString>) -> Self {
        let on = |name: &str| get(name).is_some_and(|value| value == "1");
        Self {
            file: get("EVERYWHERE_DB").filter(|value| !value.is_empty()).map(PathBuf::from),
            no_db: on("EVERYWHERE_NO_DB"),
            read_only: on("EVERYWHERE_DB_READ_ONLY"),
            load_delay: get("EVERYWHERE_LOAD_DELAY")
                .and_then(|value| value.to_str().and_then(|text| text.trim().parse::<u64>().ok()))
                .map(Duration::from_millis)
                .unwrap_or_default(),
        }
    }
}

pub(crate) struct FolderIndex {
    root: Option<PathBuf>,
    #[cfg(windows)]
    source: std::sync::Mutex<crate::windows_index::Source>,
    current: RwLock<Arc<Snapshot>>,
    /// The index a scan replaced, and since when, for the lists still shown from it: the window sends its selection by
    /// places in them before it searches again, which it does within seconds (`REPLACED_KEPT`).
    replaced: Arc<Mutex<Option<Replaced>>>,
    /// The connections there are, for `Request::Cancel`.
    connections: Mutex<Vec<std::sync::Weak<Stop>>>,
    scanning: AtomicBool,
    /// A rescan was asked for while one ran: the settings it is for may be newer than those the running one has read.
    scan_again: AtomicBool,
    /// How many drives the first scan has read, and of how many: until then the window says so (`Response::Progress`).
    drives_read: Mutex<Option<(usize, usize)>>,
    /// The drives (`d:`) that could not be read: their journal positions are not kept, so a restart reads them, and how
    /// often in a row a scan was tried again for them.
    #[cfg(windows)]
    unread: Mutex<std::collections::BTreeSet<String>>,
    #[cfg(windows)]
    retries: AtomicU32,
    /// Where the index is kept between runs, so the first search after a start does not wait for a scan.
    cache: Option<PathBuf>,
    /// False with -no-db or -read-only: the saved index, its properties and journal positions are not written.
    save_db: bool,
    /// Changes a watch found and the index does not show yet: applied when no scan is running.
    pending: Mutex<Vec<Change>>,
    /// Paths of the waiting changes that were journaled when they came, against the index from before the scan: the
    /// fresh index may already have them, which would turn a creation into a modification.
    journaled_early: Mutex<std::collections::HashSet<Vec<u8>>>,
    /// Renames and moves the watcher saw, as (old path, new path), until the batch that holds them is journaled.
    renames: Mutex<Vec<(Vec<u8>, Vec<u8>)>>,
    /// One writer at a time: a scan that swaps the index in, or a batch of watch changes on top of it.
    live_lock: Mutex<()>,
    /// The entries each batch of live changes touched, for `Request::Update` and the property reader.
    changes: Mutex<ChangeLog>,
    /// Up to where every file was looked at for its properties: the scan, the version and the number of entries.
    props_looked: Mutex<Option<(u64, u64, u32)>>,
    /// Until when the next batch of changes waits after the last one.
    rest_until: Mutex<Option<Instant>>,
    /// Media and document properties read from the files (`album:`, `width:` ...), matched to the snapshot whose
    /// version is `props_version`; gathered in the background by `read_properties`, kept in `props_file`.
    props: RwLock<PropStore>,
    props_version: AtomicU64,
    /// The scan of that snapshot: within one scan, entry numbers do not change.
    props_scan: AtomicU64,
    props_file: Option<PathBuf>,
    props_dirty: AtomicBool,
    /// Where the property reader goes on from: it walks the index a batch at a time.
    props_cursor: AtomicU32,
    /// Renames and moves the watcher saw whose properties have not followed yet (`follow_moves`), each with the version
    /// that has it.
    props_moved: Mutex<Vec<Moved>>,
    /// Searches that read properties themselves now (`read_properties_for`): the property reader waits for them.
    props_asked: AtomicUsize,
    /// The `.metadata.efu` files whose values the property reader puts over what it reads.
    metadata_files: Mutex<local::MetadataFiles>,
    /// The other places property values come from (user values, streams, desktop.ini), as the settings say.
    prop_sources: RwLock<Arc<local::PropSources>>,
    /// The property settings the kept records were read under (also in `<props file>.rules`): when they change, the
    /// records are dropped and read again.
    prop_signature: Mutex<Option<String>>,
    /// Counts changes to the property records, so a property's fast sort knows when it is out of date.
    props_generation: AtomicU64,
    /// Fast sorts of properties: (property, descending, folders mixed) to the order of every entry, and the records'
    /// generation and the snapshot version it was made at. `prop_order_builds` counts the orders made.
    prop_orders: Mutex<std::collections::HashMap<(SortKey, bool, bool), PropOrder>>,
    prop_order_builds: AtomicU64,
    /// Properties read when a row is shown, for those the Properties page does not keep: path to size, write time and
    /// what was read. `on_demand_reads` counts the files read so.
    on_demand: Mutex<std::collections::HashMap<Vec<u8>, (u64, i64, everywhere_core::props::Props)>>,
    on_demand_reads: AtomicU64,
    /// What was opened from the program (`run-count:`, `date-run:`, Run History).
    runs: Mutex<RunBook>,
    /// What the index saw change, kept in `journal.db` beside the saved index.
    journal: Mutex<Journal>,
    /// Options > Indexes "Index recent changes": whether a live change marks when the entry changed (`rc:`).
    recent: AtomicBool,
    /// `filelist-properties`: a file list's searches read the listed files for what the list does not give.
    list_props: AtomicBool,
    /// The fields the index leaves out (`everywhere_core::omit`).
    omit: std::sync::atomic::AtomicU8,
    /// The config file (`everywhered.conf`) whose `exclude-` lines say what is kept out; read again at each scan.
    config: Option<PathBuf>,
    /// What is kept out of the index, as the config file said when the last scan started.
    excludes: RwLock<Excludes>,
    /// Options > Indexes "fast sorts": the orderings kept ready, and the orderings themselves (per snapshot).
    fast_sorts: RwLock<Vec<SortKey>>,
    orders: Mutex<everywhere_core::sortindex::MetadataOrders>,
    /// Options > Indexes > Folders and File Lists: what each scan adds to the drives or the chosen folder (Windows).
    #[cfg_attr(not(windows), allow(dead_code))]
    extra_folders: RwLock<Vec<local::FolderSetting>>,
    /// The folders and volumes that are read again just now (`rescan_folder`).
    #[cfg(windows)]
    rescans: Mutex<std::collections::HashSet<PathBuf>>,
    /// When each place with a day and an hour was last read again, by the local clock (`rescan_due`).
    #[cfg(windows)]
    schedule_times: Mutex<Option<std::collections::BTreeMap<String, i64>>>,
    #[cfg_attr(not(windows), allow(dead_code))]
    file_lists: RwLock<Vec<PathBuf>>,
    /// Options > Indexes > Properties: which files the background reader reads, and its rules as exclusions.
    prop_rules: RwLock<(local::PropSettings, Excludes)>,
    /// Options > Indexes' volume pages: per-volume settings and the volumes included automatically.
    #[cfg_attr(not(windows), allow(dead_code))]
    volumes: RwLock<local::StoreConfig>,
    /// How far each followed volume's USN journal is in the index, and whether that moved since it was kept.
    #[cfg(windows)]
    usn: Mutex<crate::usn::Positions>,
    #[cfg(windows)]
    usn_dirty: AtomicBool,
    /// Fast reindexing: the drives whose part of the saved index the next scan keeps (their settings did not change
    /// and their journals hold every change since), with the journal positions it was saved at.
    #[cfg(windows)]
    reuse: Mutex<std::collections::BTreeMap<String, crate::usn::Position>>,
    /// The Service mode reads the journals through the service (this process may not open a volume).
    #[cfg(windows)]
    journal_via_service: bool,
    /// In the Helper mode the process that reads the drives and their journals.
    #[cfg(windows)]
    helper: Option<Arc<crate::windows_index::Helper>>,
}

impl FolderIndex {
    /// The index with the default database use (the tests' way in).
    #[cfg(test)]
    fn new(
        root: Option<PathBuf>,
        #[cfg(windows)] source: crate::windows_index::Source,
        cache: Option<PathBuf>,
        config: Option<PathBuf>,
    ) -> Arc<Self> {
        Self::with_database(
            root,
            #[cfg(windows)]
            source,
            cache,
            config,
            &DatabaseUse::default(),
        )
    }

    fn with_database(
        root: Option<PathBuf>,
        #[cfg(windows)] source: crate::windows_index::Source,
        cache: Option<PathBuf>,
        config: Option<PathBuf>,
        db: &DatabaseUse,
    ) -> Arc<Self> {
        // -load-delay: the saved index may not be there yet (a drive that comes up late); wait for it that long at most.
        if let Some(path) = cache.as_deref().filter(|_| !db.no_db && !db.load_delay.is_zero()) {
            let until = std::time::Instant::now() + db.load_delay;
            while !path.exists() && std::time::Instant::now() < until {
                std::thread::sleep(Duration::from_millis(20));
            }
        }
        // The properties and the run history sit beside the saved index (none for an index that is not kept).
        let props_file = cache.as_ref().map(|path| path.with_extension("props"));
        let runs_file = cache.as_ref().and_then(|path| path.parent()).map(|folder| folder.join("runs.db"));
        let journal_file =
            cache.as_ref().and_then(|path| path.parent()).map(|folder| folder.join("journal.db"));
        let props = props_file.as_deref().and_then(|path| PropStore::load(path).ok()).unwrap_or_default();
        // A saved index answers at once; the scan that follows replaces it when it finishes.
        let saved = cache
            .as_deref()
            .filter(|_| !db.no_db)
            .and_then(|path| Index::load(path).ok())
            .filter(|index| cache_fits(index, root.as_deref()))
            // A label may have changed since the index was saved.
            .map(refresh_volume_labels)
            .map(|index| {
                let kept =
                    cache.as_deref().and_then(|path| NameOrder::load(&names_file(path), path, index.len()));
                Arc::new(Snapshot { version: 1, ..Snapshot::with_order(index, kept) })
            })
            .unwrap_or_default();
        Arc::new(Self {
            root,
            #[cfg(windows)]
            journal_via_service: matches!(source, crate::windows_index::Source::Service),
            #[cfg(windows)]
            helper: match &source {
                crate::windows_index::Source::Helper(helper) => Some(Arc::clone(helper)),
                _ => None,
            },
            #[cfg(windows)]
            source: source.into(),
            current: RwLock::new(saved),
            connections: Mutex::default(),
            scanning: AtomicBool::new(false),
            scan_again: AtomicBool::new(false),
            drives_read: Mutex::new(None),
            #[cfg(windows)]
            unread: Mutex::default(),
            #[cfg(windows)]
            retries: AtomicU32::new(0),
            cache,
            save_db: !db.no_db && !db.read_only,
            pending: Mutex::new(Vec::new()),
            journaled_early: Mutex::new(std::collections::HashSet::new()),
            renames: Mutex::new(Vec::new()),
            live_lock: Mutex::new(()),
            replaced: Arc::default(),
            changes: Mutex::new(ChangeLog::default()),
            props_looked: Mutex::new(None),
            rest_until: Mutex::new(None),
            props: RwLock::new(props),
            props_version: AtomicU64::new(u64::MAX),
            props_scan: AtomicU64::new(u64::MAX),
            props_file,
            props_dirty: AtomicBool::new(false),
            props_cursor: AtomicU32::new(0),
            props_moved: Mutex::default(),
            props_asked: AtomicUsize::new(0),
            metadata_files: Mutex::new(local::MetadataFiles::default()),
            prop_sources: RwLock::new(Arc::default()),
            prop_signature: Mutex::new(None),
            props_generation: AtomicU64::new(0),
            prop_orders: Mutex::new(std::collections::HashMap::new()),
            prop_order_builds: AtomicU64::new(0),
            on_demand: Mutex::new(std::collections::HashMap::new()),
            on_demand_reads: AtomicU64::new(0),
            runs: Mutex::new(RunBook::open(runs_file)),
            journal: Mutex::new(Journal::open(journal_file)),
            recent: AtomicBool::new(true),
            list_props: AtomicBool::new(false),
            omit: std::sync::atomic::AtomicU8::new(0),
            config,
            excludes: RwLock::new(Excludes::default()),
            fast_sorts: RwLock::new(Vec::new()),
            orders: Mutex::new(Default::default()),
            extra_folders: RwLock::new(Vec::new()),
            #[cfg(windows)]
            rescans: Mutex::new(Default::default()),
            #[cfg(windows)]
            schedule_times: Mutex::new(None),
            file_lists: RwLock::new(Vec::new()),
            volumes: RwLock::new(local::StoreConfig::default()),
            #[cfg(windows)]
            usn: Mutex::new(Default::default()),
            #[cfg(windows)]
            usn_dirty: AtomicBool::new(false),
            #[cfg(windows)]
            reuse: Mutex::new(Default::default()),
            prop_rules: RwLock::new((local::PropSettings::default(), Excludes::default())),
        })
    }

    /// The extra folders and file lists, given from the config file.
    #[cfg_attr(not(windows), allow(dead_code))]
    pub(crate) fn set_extra(&self, folders: Vec<local::FolderSetting>, file_lists: Vec<PathBuf>) {
        *self.extra_folders.write().unwrap_or_else(|e| e.into_inner()) = folders;
        *self.file_lists.write().unwrap_or_else(|e| e.into_inner()) = file_lists;
    }

    /// The Properties page's settings, from the config file; rules that cannot be read leave the defaults.
    pub(crate) fn set_property_rules(&self, settings: local::PropSettings) {
        let excludes = settings.excludes().unwrap_or_else(|why| {
            eprintln!("everywhered.conf: properties: {why}");
            Excludes::default()
        });
        // Other settings than the records were read under (other properties, files or folders): they are read again.
        let signature = format!("{settings:?}{}", local::PropSources::signature(&settings));
        let rules_file = self.props_file.as_ref().map(|file| {
            let mut name = file.as_os_str().to_owned();
            name.push(".rules");
            PathBuf::from(name)
        });
        let mut kept = self.prop_signature.lock().unwrap_or_else(|e| e.into_inner());
        let before = kept
            .clone()
            .or_else(|| rules_file.as_deref().and_then(read_own))
            .unwrap_or_else(|| format!("{:?}", local::PropSettings::default()));
        if before != signature {
            *self.props.write().unwrap_or_else(|e| e.into_inner()) = PropStore::new();
            *self.props_looked.lock().unwrap_or_else(|e| e.into_inner()) = None;
            self.props_version.store(u64::MAX, Ordering::Release);
            self.props_scan.store(u64::MAX, Ordering::Release);
            self.props_generation.fetch_add(1, Ordering::AcqRel);
            self.props_dirty.store(true, Ordering::Release);
        }
        if before != signature
            && self.save_db
            && let Some(file) = &self.props_file
        {
            let _ = std::fs::remove_file(file);
        }
        if let Some(file) = rules_file.as_ref().filter(|_| self.save_db) {
            // At the very first start nothing has made the folder yet.
            if let Some(folder) = file.parent() {
                let _ = std::fs::create_dir_all(folder);
            }
            if let Err(error) = savefile::save(file, |out| out.write_all(signature.as_bytes())) {
                eprintln!("everywhere: could not save the property settings: {error}");
            }
        }
        *kept = Some(signature);
        *self.prop_sources.write().unwrap_or_else(|e| e.into_inner()) =
            Arc::new(local::PropSources::load(&settings));
        // The metadata files are looked at again with the new sources.
        *self.metadata_files.lock().unwrap_or_else(|e| e.into_inner()) = local::MetadataFiles::default();
        *self.prop_rules.write().unwrap_or_else(|e| e.into_inner()) = (settings, excludes);
    }

    /// Whether the background reader reads this entry's properties, as the Properties page says.
    fn property_wanted(&self, index: &Index, id: u32, path: &[u8]) -> bool {
        // FILE_ATTRIBUTE_NOT_CONTENT_INDEXED; RECALL_ON_DATA_ACCESS and RECALL_ON_OPEN (a file kept online).
        const NOT_INDEXED: u32 = 0x2000;
        const RECALL: u32 = 0x0040_0000 | 0x0004_0000;
        let rules = self.prop_rules.read().unwrap_or_else(|e| e.into_inner());
        let (settings, excludes) = &*rules;
        let attrs = index.attributes(id);
        if (settings.skip_recall && attrs & RECALL != 0)
            || (settings.skip_not_indexed && attrs & NOT_INDEXED != 0)
        {
            return false;
        }
        if settings.max_mb > 0 && index.size(id) > settings.max_mb << 20 {
            return false;
        }
        let text = normalized(&String::from_utf8_lossy(path));
        if !settings.only_folders.is_empty()
            && !settings
                .only_folders
                .iter()
                .map(|f| normalized(f))
                .any(|f| text == f || text.starts_with(&format!("{f}/")))
        {
            return false;
        }
        // The rules see a path as live changes spell it: `/` between folders.
        let slashed: Vec<u8> = path.iter().map(|&b| if b == b'\\' { b'/' } else { b }).collect();
        excludes.is_empty() || !excludes.excludes_path(&slashed, false, 0)
    }

    /// The volume pages' settings, from the config file.
    #[cfg_attr(not(windows), allow(dead_code))]
    pub(crate) fn set_volumes(&self, store: &local::StoreConfig) {
        *self.volumes.write().unwrap_or_else(|e| e.into_inner()) = store.clone();
    }

    /// The setting of the volume a path is on (`c:/...`), if it has one.
    #[cfg_attr(not(windows), allow(dead_code))]
    fn volume_of(&self, path: &str) -> Option<local::VolumeSetting> {
        let drive = path.split('/').next().unwrap_or("");
        self.volumes
            .read()
            .unwrap_or_else(|e| e.into_inner())
            .volumes
            .iter()
            .find(|v| v.drive == drive)
            .cloned()
    }

    /// The volumes the drive modes index beside the fixed NTFS ones: those Options > Indexes includes automatically
    /// (other file systems, removable volumes, mapped network drives), and not left out by their own setting.
    #[cfg(windows)]
    fn automatic_volumes(&self) -> Vec<PathBuf> {
        if self.root.is_some() {
            return Vec::new();
        }
        let store = self.volumes.read().unwrap_or_else(|e| e.into_inner()).clone();
        let Ok(volumes) = everywhere_sys::volume_roots() else { return Vec::new() };
        volumes
            .into_iter()
            .filter(|v| {
                auto_included(
                    v.kind,
                    local::filesystem_kind(&v.filesystem),
                    &normalized(&v.root.to_string_lossy()),
                    &store,
                )
            })
            .map(|v| v.root)
            .filter(|root| self.volume_of(&normalized(&root.to_string_lossy())).is_none_or(|s| s.include))
            .collect()
    }

    /// The index without the volumes left out of it and, on a volume with "include only", without what is outside its
    /// folders (the folders above them stay, to hold them).
    #[cfg_attr(not(windows), allow(dead_code))]
    fn volume_filtered(&self, index: Index) -> Index {
        let store = self.volumes.read().unwrap_or_else(|e| e.into_inner()).clone();
        let left_out = self.ntfs_left_out(&store);
        self.volume_filtered_with(index, &store, &left_out)
    }

    /// The fixed NTFS drives (`c:`) the drive modes leave out: none, unless automatic inclusion of them is off
    /// (`auto-include-ntfs = no`), and then those no `volume` line includes. A chosen folder is indexed as it is.
    #[cfg_attr(not(windows), allow(dead_code))]
    fn ntfs_left_out(&self, store: &local::StoreConfig) -> Vec<String> {
        if store.auto_ntfs || self.root.is_some() {
            return Vec::new();
        }
        #[cfg(windows)]
        let fixed: Vec<String> = everywhere_sys::fixed_ntfs_roots()
            .unwrap_or_default()
            .iter()
            .map(|root| normalized(&root.to_string_lossy()))
            .collect();
        #[cfg(not(windows))]
        let fixed: Vec<String> = Vec::new();
        unlisted_drives(&fixed, store)
    }

    /// Whether the settings of its volume keep a path, and with what is in it.
    #[cfg_attr(not(windows), allow(dead_code))]
    fn volume_keeps(&self, path: &str, left_out: &[String]) -> Keep {
        if left_out.iter().any(|drive| path == drive || path.starts_with(&format!("{drive}/"))) {
            return Keep::Nothing;
        }
        let Some(setting) = self.volume_of(path) else { return Keep::All };
        if !setting.include {
            return Keep::Nothing;
        }
        if setting.only.is_empty() {
            return Keep::All;
        }
        let only: Vec<String> = setting.only.iter().map(|f| normalized(&f.to_string_lossy())).collect();
        if only.iter().any(|o| path == o || path.starts_with(&format!("{o}/"))) {
            Keep::All
        } else if only.iter().any(|o| o.starts_with(&format!("{path}/"))) {
            Keep::Some
        } else {
            Keep::Nothing
        }
    }

    #[cfg_attr(not(windows), allow(dead_code))]
    fn volume_filtered_with(&self, index: Index, store: &local::StoreConfig, left_out: &[String]) -> Index {
        if left_out.is_empty() && store.volumes.iter().all(|v| v.include && v.only.is_empty()) {
            return index;
        }
        // Parents come before what is in them, so each entry is judged from its parent's verdict.
        let mut verdict = vec![Keep::All; index.len()];
        for id in 0..index.len() as u32 {
            verdict[id as usize] = match index.parent(id).map(|p| verdict[p as usize]) {
                Some(Keep::All) => Keep::All,
                Some(Keep::Nothing) => Keep::Nothing,
                None | Some(Keep::Some) => self.volume_keeps(&normalized(&index.path_lossy(id)), left_out),
            };
        }
        index.without(&|id| verdict[id as usize] == Keep::Nothing)
    }

    /// The extra folders that are not inside what `roots` already holds (a folder of an indexed drive is in its index).
    #[cfg_attr(not(windows), allow(dead_code))]
    /// How a watched root is followed: its folder's settings, or its volume's for a whole volume, or the defaults.
    #[cfg(windows)]
    pub(crate) fn watch_setting(&self, root: &Path) -> local::WatchSetting {
        let text = normalized(&root.to_string_lossy());
        if let Some(folder) = self
            .extra_folders
            .read()
            .unwrap_or_else(|e| e.into_inner())
            .iter()
            .find(|f| normalized(&f.path.to_string_lossy()) == text)
        {
            return folder.watch;
        }
        if text.len() == 2 && text.ends_with(':') {
            return self.volume_of(&text).map(|v| v.watch).unwrap_or_default();
        }
        local::WatchSetting::default()
    }

    /// The extra folder with this path.
    #[cfg(windows)]
    fn extra_folder(&self, path: &str) -> Option<local::FolderSetting> {
        let folders = self.extra_folders.read().unwrap_or_else(|e| e.into_inner());
        folders.iter().find(|f| normalized(&f.path.to_string_lossy()) == path).cloned()
    }

    /// False for a folder of the Folders page with Index subfolders off. A folder of a drive that is in the index is
    /// indexed with the drive, whatever its own setting is.
    #[cfg(windows)]
    fn has_subfolders(&self, root: &Path, index: &Index) -> bool {
        let text = normalized(&root.to_string_lossy());
        self.extra_folder(&text).is_none_or(|f| f.subfolders)
            || !index.live_roots().iter().any(|&id| normalized(&index.path_lossy(id)) == text)
    }

    /// Rescan Now on the FAT, Network Drives and Folders pages: reads that place again in the background. None when
    /// the path is not such a place.
    #[cfg(windows)]
    fn rescan_now(self: &Arc<Self>, path: &Path) -> Option<Response> {
        let text = normalized(&path.to_string_lossy());
        let volume = text.len() == 2 && text.ends_with(':');
        let folder = self.extra_folder(&text);
        if !volume && folder.is_none() {
            return None;
        }
        let there = {
            let current = Arc::clone(&self.current.read().unwrap_or_else(|e| e.into_inner()));
            current.index.as_ref().is_some_and(|index| {
                let key = if volume {
                    format!("{}/", text.to_uppercase())
                } else {
                    path.to_string_lossy().replace('\\', "/")
                };
                index.find_paths(&[key.as_bytes()]).pop().flatten().is_some()
            })
        };
        if !there && volume {
            return Some(Response::Error(format!("{} is not in the index", path.display())));
        }
        // A folder that was not there at the last scan has no place in the index yet: only a scan gives it one.
        if !there {
            return Some(self.rescan());
        }
        let fast = folder
            .map(|f| f.watch)
            .or_else(|| self.volume_of(&text).map(|v| v.watch))
            .is_some_and(|watch| watch.fast_rescan);
        let (state, root) = (
            Arc::clone(self),
            if volume { PathBuf::from(format!("{}\\", text.to_uppercase())) } else { path.to_path_buf() },
        );
        std::thread::spawn(move || state.rescan_folder(&root, fast));
        Some(Response::Done)
    }

    /// The changes to what is in the index by the settings of its places: what a folder without Index subfolders holds
    /// deeper down, and what a volume's Include only leaves out, does not come in with a change either.
    #[cfg(windows)]
    fn within_settings(&self, index: &Index, changes: Vec<Change>) -> Vec<Change> {
        let store = self.volumes.read().unwrap_or_else(|e| e.into_inner()).clone();
        let extra: Vec<(String, bool)> = self
            .extra_folders
            .read()
            .unwrap_or_else(|e| e.into_inner())
            .iter()
            .map(|f| (normalized(&f.path.to_string_lossy()), f.subfolders))
            .collect();
        let by_volume = store.volumes.iter().any(|v| !v.include || !v.only.is_empty());
        if !by_volume && extra.iter().all(|(_, subfolders)| *subfolders) {
            return changes;
        }
        let roots: Vec<String> =
            index.live_roots().iter().map(|&id| normalized(&index.path_lossy(id))).collect();
        let left_out = self.ntfs_left_out(&store);
        let inside = |path: &[u8]| {
            let path = normalized(&String::from_utf8_lossy(path));
            let below = |root: &str| path.strip_prefix(root).and_then(|rest| rest.strip_prefix('/'));
            let Some(root) =
                roots.iter().filter(|r| path == **r || below(r).is_some()).max_by_key(|r| r.len())
            else {
                return true;
            };
            match extra.iter().find(|(folder, _)| folder == root) {
                Some((_, true)) => true,
                Some((_, false)) => !below(root).is_some_and(|rest| rest.contains('/')),
                None => self.volume_keeps(&path, &left_out) != Keep::Nothing,
            }
        };
        changes
            .into_iter()
            .map(|change| match change {
                Change::Upsert { path, .. } if !inside(&path) => Change::Remove { path },
                change => change,
            })
            .collect()
    }

    #[cfg(not(windows))]
    fn within_settings(&self, _index: &Index, changes: Vec<Change>) -> Vec<Change> {
        changes
    }

    /// Reads one folder (or volume) of the index again and applies what differs, without a rescan of the rest: the
    /// Folders page's "Rescan every", the FAT and Network Drives pages' "Update". With `fast`, only the folders whose
    /// date changed are read (Fast rescan).
    #[cfg(windows)]
    pub(crate) fn rescan_folder(&self, root: &Path, fast: bool) {
        // A drive that is not there now is not a drive that was emptied: whether its files stay is for the next scan
        // (Automatically remove offline volumes).
        if root.ancestors().last().is_some_and(|drive| std::fs::symlink_metadata(drive).is_err()) {
            return;
        }
        // One at a time for each place: a second asked for meanwhile would find the same.
        if !self.rescans.lock().unwrap_or_else(|e| e.into_inner()).insert(root.to_path_buf()) {
            return;
        }
        let current = Arc::clone(&self.current.read().unwrap_or_else(|e| e.into_inner()));
        let changes = current.index.as_ref().map_or_else(Vec::new, |index| {
            crate::windows_watch::rescan_changes(root, index, fast, self.has_subfolders(root, index))
        });
        self.rescans.lock().unwrap_or_else(|e| e.into_inner()).remove(root);
        drop(current);
        if !changes.is_empty() {
            self.apply_live(changes);
        }
    }

    /// The new index with the volumes that are not there now (not mounted) kept as the last index had them, when their
    /// kind's offline volumes are not removed (`auto-remove-offline`) and their settings still include them. Each
    /// volume's kind is remembered beside the saved index, as it cannot be asked of a volume that is gone.
    #[cfg(windows)]
    fn with_offline_volumes(&self, index: Index) -> io::Result<Index> {
        if self.root.is_some() {
            return Ok(index);
        }
        let mounted = everywhere_sys::volume_roots().unwrap_or_default();
        let kinds_file = self.cache.as_ref().map(|path| path.with_extension("volumes"));
        let mut kinds: std::collections::BTreeMap<String, String> = kinds_file
            .as_deref()
            .and_then(read_own)
            .map(|text| parse_volume_kinds(&text))
            .unwrap_or_default();
        for volume in &mounted {
            let kind = if volume.kind == everywhere_sys::DriveKind::Network {
                "network"
            } else {
                local::filesystem_kind(&volume.filesystem)
            };
            if !kind.is_empty() {
                kinds.insert(normalized(&volume.root.to_string_lossy()), kind.to_owned());
            }
        }
        if let Some(path) = &kinds_file {
            let text: String = kinds.iter().map(|(drive, kind)| format!("{drive} {kind}\n")).collect();
            let _ = savefile::save(path, |out| out.write_all(text.as_bytes()));
        }
        let mounted: Vec<String> = mounted.iter().map(|v| normalized(&v.root.to_string_lossy())).collect();
        let store = self.volumes.read().unwrap_or_else(|e| e.into_inner()).clone();
        let current = Arc::clone(&self.current.read().unwrap_or_else(|e| e.into_inner()));
        let Some(previous) = current.index.as_ref() else { return Ok(index) };
        let kept = offline_volumes(previous, &index, &mounted, &kinds, &store.auto_remove_offline);
        if kept.is_empty() {
            return Ok(index);
        }
        // Leaving out a root leaves out all below it.
        let kept = self.volume_filtered(previous.without(&|id| {
            previous.parent(id).is_none() && !kept.contains(&normalized(&previous.path_lossy(id)))
        }));
        crate::windows_index::combine(vec![index, kept])
    }

    #[cfg_attr(not(windows), allow(dead_code))]
    fn extra_not_in(&self, roots: &[String]) -> Vec<local::FolderSetting> {
        let inside = |path: &Path| {
            let text = normalized(&path.to_string_lossy());
            roots.iter().any(|root| text == *root || text.starts_with(&format!("{root}/")))
        };
        self.extra_folders
            .read()
            .unwrap_or_else(|e| e.into_inner())
            .iter()
            .filter(|f| !inside(&f.path))
            .cloned()
            .collect()
    }

    /// The index with the extra folders and the file lists' entries beside what the scan found. A folder or list that
    /// cannot be read is left out and said on the error output; the rest of the index stands.
    #[cfg(windows)]
    fn with_extra(&self, index: Index) -> io::Result<Index> {
        let roots: Vec<String> = (0..index.len() as u32)
            .filter(|&id| index.parent(id).is_none())
            .map(|id| normalized(&index.path_lossy(id)))
            .collect();
        let folders = self.extra_not_in(&roots);
        let lists = self.file_lists.read().unwrap_or_else(|e| e.into_inner()).clone();
        let volumes = self.automatic_volumes();
        let networks = self.volumes.read().unwrap_or_else(|e| e.into_inner()).network_indexes.clone();
        let index = self.volume_filtered(index);
        if folders.is_empty() && lists.is_empty() && volumes.is_empty() && networks.is_empty() {
            return Ok(index);
        }
        let mut parts = vec![index];
        // Which parts came from a network index, and its host, for `network-index-host:`.
        let mut hosts: Vec<(usize, String)> = Vec::new();
        for network in networks {
            match network.fetch() {
                Ok(part) => {
                    hosts.push((parts.len(), network.host.clone()));
                    parts.push(part)
                }
                Err(error) => {
                    eprintln!("everywhere: cannot read the network index of {}: {error}", network.host)
                }
            }
        }
        for volume in volumes {
            match crate::windows_index::scan_folder(&volume, true) {
                Ok(part) => parts.push(self.volume_filtered(part)),
                Err(error) => eprintln!("everywhere: cannot index {}: {error}", volume.display()),
            }
        }
        for folder in folders {
            match crate::windows_index::scan_folder(&folder.path, folder.subfolders) {
                Ok(part) => parts.push(part),
                Err(error) => eprintln!("everywhere: cannot index {}: {error}", folder.path.display()),
            }
        }
        for list in lists {
            let read = std::fs::read(&list)
                .map_err(|e| e.to_string())
                .and_then(|bytes| filelist::parse(&list.to_string_lossy(), &bytes));
            match read {
                Ok(parsed) => parts.push(parsed.index),
                Err(error) => eprintln!("everywhere: cannot read the file list {}: {error}", list.display()),
            }
        }
        // `combine` puts the parts one after another, each keeping its roots.
        let mut roots = Vec::new();
        let mut base = 0u32;
        for (at, part) in parts.iter().enumerate() {
            if let Some((_, host)) = hosts.iter().find(|(part_at, _)| *part_at == at) {
                for id in (0..part.len() as u32).filter(|&id| part.parent(id).is_none()) {
                    roots.push((base + id, host.clone()));
                }
            }
            base += part.len() as u32;
        }
        let mut index = crate::windows_index::combine(parts)?;
        for (root, host) in roots {
            index.set_network_host(root, &host);
        }
        Ok(index)
    }

    /// What identifies an index for the orderings, which follow its live changes (`apply_to`): entries keep their numbers
    /// until the next scan, also in a copy. A search that still looks at an older version leaves them alone (`order_by`).
    fn epoch(snapshot: &Snapshot) -> u64 {
        snapshot.scan
    }

    /// Puts a broad list in order by one of the kept orderings; false when sorting it is as good.
    fn order_by(
        &self,
        snapshot: &Snapshot,
        index: &Index,
        key: SortKey,
        descending: bool,
        mix: bool,
        hits: &mut Vec<u32>,
    ) -> bool {
        let (epoch, totals, names) = (Self::epoch(snapshot), Some(&*snapshot.totals), snapshot.names(index));
        let mut orders = self.orders.lock().unwrap_or_else(|e| e.into_inner());
        if snapshot.version < orders.version {
            // Changes were made to a copy meanwhile, and the orderings are the copy's: one for this list alone.
            drop(orders);
            return everywhere_core::sortindex::MetadataOrders::default().order(
                index,
                key,
                descending,
                epoch,
                hits,
                totals,
                mix,
                Some(&names),
            );
        }
        orders.version = snapshot.version;
        orders.order(index, key, descending, epoch, hits, totals, mix, Some(&names))
    }

    /// Lets go of the orders nobody sorted by for `unused`, but for the fast sorts, and of those of properties that are out
    /// of date: the next sort makes them anew.
    fn let_orders_go(&self, unused: Duration) {
        let fast = self.fast_sorts.read().unwrap_or_else(|e| e.into_inner()).clone();
        self.orders.lock().unwrap_or_else(|e| e.into_inner()).let_go(unused, |key| fast.contains(&key));
        let version = self.current.read().unwrap_or_else(|e| e.into_inner()).version;
        let generation = self.props_generation.load(Ordering::Acquire);
        let mut orders = self.prop_orders.lock().unwrap_or_else(|e| e.into_inner());
        orders.retain(|_, order| (order.0, order.1) == (generation, version));
    }

    /// Builds the fast sorts' orderings for the current snapshot when they are not ready; true when any was built.
    pub(crate) fn prepare_fast_sorts(&self) -> bool {
        let keys = self.fast_sorts.read().unwrap_or_else(|e| e.into_inner()).clone();
        if keys.is_empty() {
            return false;
        }
        let mut built = false;
        // One at a time: a sort somebody waits for goes in between, and a change of the index too.
        for key in keys {
            let snapshot = Arc::clone(&self.current.read().unwrap_or_else(|e| e.into_inner()));
            let Some(index) = snapshot.index.as_ref() else { return built };
            let (epoch, names) = (Self::epoch(&snapshot), &*snapshot.names(index));
            let mut orders = self.orders.lock().unwrap_or_else(|e| e.into_inner());
            if snapshot.version >= orders.version && !orders.ready(key, epoch) {
                orders.version = snapshot.version;
                let orders = &mut *orders;
                built |= in_background(|| orders.prepare(index, key, epoch, Some(names)));
            }
        }
        built
    }

    /// Reads the exclusions from the config file again, for the scan that starts. A file that is missing has none; one
    /// with a mistake is reported and excludes nothing, so the index stays whole rather than empty.
    fn read_excludes(&self) -> Excludes {
        let text = self.config.as_deref().and_then(|path| config_text_of(path).ok()).unwrap_or_default();
        let excludes = Excludes::parse(&text).unwrap_or_else(|why| {
            eprintln!("everywhered.conf: {why}; nothing is excluded");
            Excludes::default()
        });
        *self.excludes.write().unwrap_or_else(|error| error.into_inner()) = excludes.clone();
        excludes
    }

    /// The properties matched to the entries of `snapshot`.
    fn props_for(&self, snapshot: &Snapshot) -> std::sync::RwLockReadGuard<'_, PropStore> {
        if self.props_version.load(Ordering::Acquire) != snapshot.version
            && let Some(index) = snapshot.index.as_ref()
        {
            let mut store = self.props.write().unwrap_or_else(|e| e.into_inner());
            let attached = self.props_version.load(Ordering::Acquire);
            // Within one scan, versions differ only by live changes, which keep the entries' numbers: a later version is
            // followed cheaply, and an earlier one (a list a window still holds, the property reader's snapshot) is
            // served as it is, its entries being the first ones of the later version. A new scan is matched by path,
            // which takes seconds on a whole drive, so it is not done on every search while files change.
            let same_scan = attached != u64::MAX && self.props_scan.load(Ordering::Acquire) == snapshot.scan;
            if !same_scan {
                store.attach(index);
                self.props_scan.store(snapshot.scan, Ordering::Release);
                self.props_version.store(snapshot.version, Ordering::Release);
            } else if snapshot.version > attached {
                store.follow(index);
                self.props_version.store(snapshot.version, Ordering::Release);
            }
        }
        self.props.read().unwrap_or_else(|e| e.into_inner())
    }

    /// The run history matched to the entries of `snapshot`.
    fn runs_for(&self, snapshot: &Snapshot) -> Arc<everywhere_core::Runs> {
        match snapshot.index.as_ref() {
            Some(index) => {
                self.runs.lock().unwrap_or_else(|e| e.into_inner()).runs_for(index, snapshot.version)
            }
            None => Arc::default(),
        }
    }

    /// Reads the properties of these entries that are not read yet, for a search that asks about them: the property reader
    /// may come to them only in hours. What was read stays when the search is stopped. Returns whether anything was read.
    fn read_properties_for(&self, snapshot: &Snapshot, mut ids: Vec<u32>, stop: &Stop) -> bool {
        /// Read side by side, and kept together.
        const PART: usize = 64;
        let Some(index) = snapshot.index.as_ref() else { return false };
        let unread = |ids: &mut Vec<u32>| {
            let props = self.props_for(snapshot);
            ids.retain(|&id| {
                local::property_extension(index, id).is_some()
                    && props.is_stale(index, id)
                    && self.property_wanted(index, id, &index.path_bytes(id))
            });
            ids.is_empty()
        };
        if unread(&mut ids) {
            return false;
        }
        struct Asked<'a>(&'a AtomicUsize);
        impl Drop for Asked<'_> {
            fn drop(&mut self) {
                self.0.fetch_sub(1, Ordering::AcqRel);
            }
        }
        self.props_asked.fetch_add(1, Ordering::AcqRel);
        let _asked = Asked(&self.props_asked);
        let settings = self.prop_rules.read().unwrap_or_else(|e| e.into_inner()).0.clone();
        let sources = Arc::clone(&self.prop_sources.read().unwrap_or_else(|e| e.into_inner()));
        let metadata = self.metadata_files.lock().unwrap_or_else(|e| e.into_inner());
        let mut any = self.follow_moves(snapshot, &metadata);
        if any && unread(&mut ids) {
            return true;
        }
        stop.enter(PHASE_QUERYING, ids.len() as u64);
        for part in ids.chunks(PART) {
            if stop.asked.load(Ordering::Acquire) {
                break;
            }
            let read: Vec<_> = part
                .par_iter()
                .map(|&id| {
                    let props = local::property_extension(index, id).and_then(|ext| {
                        let file = std::fs::File::open(local::fs_path(&index.path_bytes(id))).ok()?;
                        extract(&file, file.metadata().ok()?.len(), &ext)
                    });
                    stop.step();
                    (id, props.unwrap_or_default())
                })
                .collect();
            drop(self.props_for(snapshot));
            let mut store = self.props.write().unwrap_or_else(|e| e.into_inner());
            // After a scan the numbers mean other entries.
            if self.props_scan.load(Ordering::Acquire) != snapshot.scan {
                break;
            }
            for (id, mut props) in read {
                sources.gather(&metadata, index, id, &mut props);
                if settings.indexed.is_some() {
                    props = everywhere_core::props::keep(&props, |field| settings.kept(field, false));
                }
                (props.size, props.mtime) = (index.size(id), index.content_date(id));
                store.insert(index, id, props);
            }
            any = true;
        }
        if any {
            self.props_dirty.store(true, Ordering::Release);
            self.props_generation.fetch_add(1, Ordering::AcqRel);
        }
        any
    }

    /// One pass of the property reader: a batch of media and document files whose properties are missing or out of
    /// date is read and recorded. Returns whether there may be more. After a scan the index is walked from where the last
    /// pass stopped; once all of it was looked at, only what changed since is.
    pub(crate) fn read_properties(&self) -> bool {
        const BATCH: usize = 256;
        /// With more changed entries than this the index is walked again.
        const FEW: usize = 4096;
        if self.props_asked.load(Ordering::Acquire) > 0 {
            return true;
        }
        let current = || Arc::clone(&self.current.read().unwrap_or_else(|e| e.into_inner()));
        let snapshot = current();
        let Some(index) = snapshot.index.as_ref() else { return false };
        let (n, scan, version) = (index.len() as u32, snapshot.scan, snapshot.version);
        if n == 0 {
            return false;
        }
        let settings = self.prop_rules.read().unwrap_or_else(|e| e.into_inner()).0.clone();
        let sources = Arc::clone(&self.prop_sources.read().unwrap_or_else(|e| e.into_inner()));
        let folders_wanted = settings.wants_folders();
        // What changed since every entry was looked at; None when that is too much or was not done yet.
        let looked = *self.props_looked.lock().unwrap_or_else(|e| e.into_inner());
        let mut few: Option<Vec<u32>> = looked.filter(|&(of, ..)| of == scan).and_then(|(_, since, had)| {
            if since == version {
                return Some(Vec::new());
            }
            let changed = self.changes.lock().unwrap_or_else(|e| e.into_inner()).since(since)?;
            let mut ids = changed.modified;
            ids.extend(changed.removed);
            ids.retain(|&id| id < had);
            ids.extend(had..n);
            (ids.len() <= FEW).then_some(ids)
        });
        if few.as_ref().is_some_and(Vec::is_empty) && looked == Some((scan, version, n)) {
            return false;
        }
        let mut metadata = self.metadata_files.lock().unwrap_or_else(|e| e.into_inner());
        // Before what is new is looked at: it may be known from another place.
        self.follow_moves(&snapshot, &metadata);
        // Finding the metadata files is a pass over every name and a look at each on the disk: only when one of them may
        // have changed.
        let same = few.as_ref().is_some_and(|ids| metadata.untouched(index, ids, &sources));
        let (changed, ini_changed) =
            if same { Default::default() } else { metadata.refresh(index, version, &sources) };
        if !changed.is_empty() || !ini_changed.is_empty() || sources.names_entries() {
            few = None;
        }
        if !ini_changed.is_empty() {
            drop(self.props_for(&snapshot));
            let mut store = self.props.write().unwrap_or_else(|e| e.into_inner());
            for &folder in &ini_changed {
                store.forget(folder);
            }
            self.props_generation.fetch_add(1, Ordering::AcqRel);
        }
        if !changed.is_empty() {
            // What is under a metadata file that is new, changed or gone is read again.
            drop(self.props_for(&snapshot));
            let mut store = self.props.write().unwrap_or_else(|e| e.into_inner());
            for id in 0..n {
                if changed.iter().any(|&folder| local::MetadataFiles::within(index, id, folder)) {
                    store.forget(id);
                }
            }
            self.props_generation.fetch_add(1, Ordering::AcqRel);
        }
        struct Work {
            id: u32,
            path: Vec<u8>,
            ext: Vec<u8>,
            folder: bool,
            stamp: (u64, i64),
        }
        let (work, mut more) = {
            let props = self.props_for(&snapshot);
            let mut work = Vec::new();
            let mut look = |id: u32| {
                // A file of a kind that is read, or any file or folder a metadata file gives values for.
                let ext = local::property_extension(index, id).or_else(|| {
                    let wanted = !index.is_dir(id) || folders_wanted;
                    (wanted
                        && !index.is_deleted(id)
                        && (metadata.covers(index, id) || metadata.sources_cover(&sources, index, id)))
                    .then(Vec::new)
                });
                if let Some(ext) = ext
                    && props.is_stale(index, id)
                {
                    let path = index.path_bytes(id);
                    if self.property_wanted(index, id, &path) {
                        let stamp = (index.size(id), index.content_date(id));
                        work.push(Work { id, path, ext, folder: index.is_dir(id), stamp });
                    }
                }
                work.len()
            };
            if let Some(ids) = few {
                for id in ids {
                    look(id);
                }
                (work, false)
            } else {
                let mut id = self.props_cursor.load(Ordering::Relaxed) % n;
                let (mut seen, mut found) = (0u32, 0);
                while seen < n && found < BATCH {
                    found = look(id);
                    id = (id + 1) % n;
                    seen += 1;
                }
                self.props_cursor.store(id, Ordering::Relaxed);
                (work, seen < n)
            }
        };
        // Not kept while the files are read: changes go into the index meanwhile, and would have to copy it.
        drop(snapshot);
        let mut found = Vec::with_capacity(work.len());
        for Work { id, path, ext, folder, stamp } in work {
            // A search reads what it needs itself, first. The rest of these is found again.
            if self.props_asked.load(Ordering::Acquire) > 0 {
                more = true;
                break;
            }
            let began = Instant::now();
            // A file that cannot be read or understood is recorded as empty, so it is not tried again until it changes.
            let mut props = (!ext.is_empty())
                .then(|| std::fs::File::open(local::fs_path(&path)).ok())
                .flatten()
                .and_then(|file| {
                    #[cfg(windows)]
                    everywhere_sys::read_when_idle(&file);
                    let len = file.metadata().ok()?.len();
                    extract(&file, len, &ext)
                })
                .unwrap_or_default();
            {
                // Numbers mean the same entries until the next scan.
                let snapshot = current();
                let Some(index) = snapshot.index.as_ref().filter(|_| snapshot.scan == scan) else {
                    return true;
                };
                sources.gather(&metadata, index, id, &mut props);
            }
            // Only the properties the Properties page keeps, for files or for folders.
            if settings.indexed.is_some() {
                props = everywhere_core::props::keep(&props, |field| settings.kept(field, folder));
            }
            // As the index had it before the reading: a file that changed meanwhile is read again.
            (props.size, props.mtime) = stamp;
            found.push((id, props));
            // Reading is not urgent: the drive is left alone for three times as long as it was read.
            if !cfg!(test) {
                std::thread::sleep(
                    (began.elapsed() * 3).clamp(Duration::from_millis(1), Duration::from_secs(1)),
                );
            }
        }
        if !found.is_empty() {
            let snapshot = current();
            let Some(index) = snapshot.index.as_ref().filter(|_| snapshot.scan == scan) else { return true };
            drop(self.props_for(&snapshot));
            let mut store = self.props.write().unwrap_or_else(|e| e.into_inner());
            for (id, props) in found {
                if !index.is_deleted(id) {
                    store.insert(index, id, props);
                }
            }
            self.props_dirty.store(true, Ordering::Release);
            self.props_generation.fetch_add(1, Ordering::AcqRel);
        }
        if !more {
            *self.props_looked.lock().unwrap_or_else(|e| e.into_inner()) = Some((scan, version, n));
        }
        more
    }

    /// A shown row's properties when the Properties page keeps only some: what is kept, with the rest read from the file
    /// now (and remembered until it changes), as Everything gathers a property it does not index. A file kept online is
    /// not downloaded for it, unless the page says to.
    fn props_on_demand(
        &self,
        index: &Index,
        id: u32,
        stored: Option<&everywhere_core::props::Props>,
    ) -> Option<everywhere_core::props::Props> {
        const RECALL: u32 = 0x0040_0000 | 0x0004_0000;
        let settings = self.prop_rules.read().unwrap_or_else(|e| e.into_inner()).0.clone();
        let Some(ext) = local::property_extension(index, id) else { return stored.cloned() };
        if index.is_deleted(id) || settings.skip_recall && index.attributes(id) & RECALL != 0 {
            return stored.cloned();
        }
        let path = index.path_bytes(id);
        let (size, mtime) = (index.size(id), index.mtime(id));
        let mut cache = self.on_demand.lock().unwrap_or_else(|e| e.into_inner());
        let read = match cache.get(&path) {
            Some((s, m, props)) if *s == size && *m == mtime => props.clone(),
            _ => {
                let props = std::fs::File::open(local::fs_path(&path))
                    .ok()
                    .and_then(|file| {
                        let len = file.metadata().ok()?.len();
                        extract(&file, len, &ext)
                    })
                    .unwrap_or_default();
                self.on_demand_reads.fetch_add(1, Ordering::Relaxed);
                if cache.len() >= 4096 {
                    cache.clear();
                }
                cache.insert(path, (size, mtime, props.clone()));
                props
            }
        };
        let folder = index.is_dir(id);
        let mut out = everywhere_core::props::keep(&read, |field| !settings.kept(field, folder));
        if let Some(kept) = stored {
            let kept = everywhere_core::props::keep(kept, |field| settings.kept(field, folder));
            everywhere_core::props::merge(&mut out, &kept);
        }
        out.size = size;
        out.mtime = mtime;
        Some(out)
    }

    /// Sorts `hits` by property `key` from the order kept for it, when the Properties page has a fast sort for it and the
    /// search is broad (a quarter of the index or more). The order is made when it is first needed and again after the
    /// records or the index changed. False when the normal sort is to be used.
    fn prop_fast_sort(
        &self,
        snapshot: &Snapshot,
        key: SortKey,
        descending: bool,
        mix: bool,
        hits: &mut Vec<u32>,
    ) -> bool {
        let Some(index) = snapshot.index.as_ref() else { return false };
        let fast = self.prop_rules.read().unwrap_or_else(|e| e.into_inner()).0.fast_sort.contains(&key);
        if !fast || hits.len() < index.len() / 4 {
            return false;
        }
        let props = self.props_for(snapshot);
        let generation = self.props_generation.load(Ordering::Acquire);
        let mut orders = self.prop_orders.lock().unwrap_or_else(|e| e.into_inner());
        let entry = orders.entry((key, descending, mix)).or_default();
        if entry.0 != generation || entry.1 != snapshot.version || entry.2.is_empty() {
            let mut ids: Vec<u32> = (0..index.len() as u32).filter(|&id| !index.is_deleted(id)).collect();
            index.sort_hits_mixed(
                &mut ids,
                key,
                descending,
                &|id| props.get(id),
                Some(&snapshot.totals),
                mix,
            );
            *entry = (generation, snapshot.version, ids);
            self.prop_order_builds.fetch_add(1, Ordering::Relaxed);
        }
        let mut wanted = vec![false; index.len()];
        for &id in hits.iter() {
            wanted[id as usize] = true;
        }
        let before = hits.len();
        hits.clear();
        hits.extend(entry.2.iter().copied().filter(|&id| wanted[id as usize]));
        debug_assert_eq!(hits.len(), before);
        true
    }

    /// Writes the properties to their file when they changed since the last time.
    pub(crate) fn save_properties(&self) {
        if !self.props_dirty.swap(false, Ordering::AcqRel) || !self.save_db {
            return;
        }
        if let Some(path) = &self.props_file {
            let store = self.props.read().unwrap_or_else(|e| e.into_inner());
            if let Err(error) = store.save(path) {
                eprintln!("everywhere: could not save the properties: {error}");
            }
        }
    }

    /// What this backend writes, as a watch names paths (`/`): the folder it keeps its files in, and the start of
    /// each file's path up to its extension (the saved index and its properties `index-<kind>.`, the run history
    /// `runs.`, the journal `journal.`), which also covers the `.tmp` copies they are written through.
    fn own_files(&self) -> (Vec<u8>, Vec<Vec<u8>>) {
        let Some(cache) = self.cache.as_ref() else { return (Vec::new(), Vec::new()) };
        let folder = cache.parent().map(Path::to_path_buf).unwrap_or_default();
        let slashed = |path: &Path| path.to_string_lossy().replace('\\', "/").into_bytes();
        let stem = cache.file_stem().map(|s| s.to_string_lossy().into_owned()).unwrap_or_default();
        let starts = [stem.as_str(), "runs", "journal"]
            .iter()
            .map(|name| {
                let mut start = slashed(&folder.join(name));
                start.push(b'.');
                start
            })
            .collect();
        (slashed(&folder), starts)
    }

    #[cfg_attr(not(windows), allow(dead_code))]
    /// Options > Indexes "Index recent changes". Off, live changes are not marked and what the saved index had marked is
    /// forgotten (called before the index is shared).
    pub(crate) fn set_recent_changes(&self, on: bool) {
        self.recent.store(on, Ordering::Relaxed);
        if !on {
            let mut current = self.current.write().unwrap_or_else(|e| e.into_inner());
            if let Some(index) = Arc::get_mut(&mut current).and_then(|snapshot| snapshot.index.as_mut()) {
                index.clear_recent();
            }
        }
    }

    #[cfg_attr(not(windows), allow(dead_code))]
    /// Options > Indexes "Index date created", "Index date accessed", "Index attributes" off: the index leaves those
    /// fields out from here on (called before the index is shared; a field turned back on comes with the next scan).
    pub(crate) fn set_omitted(&self, fields: u8) {
        self.omit.store(fields, Ordering::Relaxed);
        let mut current = self.current.write().unwrap_or_else(|e| e.into_inner());
        if let Some(index) = Arc::get_mut(&mut current).and_then(|snapshot| snapshot.index.as_mut()) {
            index.omit(fields);
        }
    }

    /// Writes the journal to its file when it changed since the last time.
    pub(crate) fn save_journal(&self) {
        self.journal.lock().unwrap_or_else(|e| e.into_inner()).save();
    }

    /// The directory trees a watch covers: the chosen folder, or the fixed NTFS drives when none is
    /// chosen. Every mode watches: the snapshot from the service or a helper was built as this user,
    /// and the same user's process follows the changes from there.
    #[cfg(windows)]
    pub(crate) fn watch_roots(&self) -> Vec<PathBuf> {
        let mut roots = match self.root.clone() {
            Some(root) => vec![root],
            None => everywhere_sys::fixed_ntfs_roots().unwrap_or_default(),
        };
        roots.extend(self.automatic_volumes());
        // A volume set not to be monitored is not watched, nor one left out of the index.
        let left_out = self.ntfs_left_out(&self.volumes.read().unwrap_or_else(|e| e.into_inner()));
        roots.retain(|root| {
            let drive = normalized(&root.to_string_lossy());
            !left_out.contains(&drive) && self.volume_of(&drive).is_none_or(|v| v.monitor && v.include)
        });
        // The extra folders that are monitored, where the roots above do not cover them already.
        let covered: Vec<String> = roots.iter().map(|root| normalized(&root.to_string_lossy())).collect();
        roots.extend(self.extra_not_in(&covered).into_iter().filter(|f| f.monitor).map(|f| f.path));
        roots
    }

    /// Where the USN journal positions are kept: beside the saved index.
    #[cfg(windows)]
    fn usn_file(&self) -> Option<PathBuf> {
        self.cache.as_ref().map(|path| path.with_extension("usn"))
    }

    #[cfg(windows)]
    pub(crate) fn journal_via_service(&self) -> bool {
        self.journal_via_service
    }

    #[cfg(windows)]
    pub(crate) fn has_helper(&self) -> bool {
        self.helper.is_some()
    }

    /// A volume's USN journal as it is now: read here, or asked of the service or the helper in their modes.
    #[cfg(windows)]
    pub(crate) fn journal_query(&self, drive: &str) -> io::Result<Option<everywhere_sys::UsnJournal>> {
        if self.journal_via_service {
            crate::windows_index::service_journal(Path::new(drive), 0, 0, 0).map(|batch| batch.journal)
        } else if let Some(helper) = &self.helper {
            helper.journal(Path::new(drive), 0, 0, 0).map(|batch| batch.journal)
        } else {
            everywhere_sys::usn_query(Path::new(drive))
        }
    }

    /// What a volume's journal changed from `from` on (at most `max` records): the paths, the renames, and where the
    /// next read starts. In the Service and Helper modes the other process reads it and sends what is at those paths.
    #[cfg(windows)]
    pub(crate) fn journal_read(
        &self,
        drive: &str,
        journal: &everywhere_sys::UsnJournal,
        from: i64,
        max: u32,
    ) -> io::Result<crate::windows_index::JournalBatch> {
        let volume = Path::new(drive);
        let asked = match &self.helper {
            _ if self.journal_via_service => {
                Some(crate::windows_index::service_journal(volume, journal.id, from, max)?)
            }
            Some(helper) => Some(helper.journal(volume, journal.id, from, max)?),
            None => None,
        };
        if let Some(batch) = asked {
            return match batch.journal {
                Some(now) if now.id == journal.id => Ok(batch),
                _ => Err(io::Error::other("the journal changed")),
            };
        }
        let (records, after) = everywhere_sys::usn_read(volume, journal, from, max as usize)?;
        Ok(crate::windows_index::JournalBatch {
            journal: Some(*journal),
            changes: crate::usn::changed_paths(volume, &records),
            found: Vec::new(),
            renames: crate::usn::renames(volume, &records),
            after,
            read_any: !records.is_empty(),
        })
    }

    #[cfg(windows)]
    fn config_text(&self) -> String {
        self.config.as_deref().and_then(|path| config_text_of(path).ok()).unwrap_or_default()
    }

    #[cfg(windows)]
    fn config_hash(&self) -> u64 {
        crate::usn::config_hash(&self.config_text())
    }

    /// The journals of the watched volumes as they are now: where a scan that starts now leaves off.
    #[cfg(windows)]
    fn usn_marks(&self) -> std::collections::BTreeMap<String, crate::usn::Position> {
        let mut marks = std::collections::BTreeMap::new();
        for root in self.watch_roots() {
            if let Some(drive) = crate::usn::drive_of_root(&root)
                && let Ok(Some(journal)) = self.journal_query(&drive)
            {
                marks.insert(drive, crate::usn::Position { id: journal.id, next: journal.next_usn });
            }
        }
        marks
    }

    /// A journal's batch is in the index (or waits for the scan that runs): a later save keeps the position.
    #[cfg(windows)]
    pub(crate) fn usn_applied(&self, drive: &str, position: crate::usn::Position, changed: bool) {
        if self.unread.lock().unwrap_or_else(|e| e.into_inner()).contains(drive) {
            return;
        }
        self.usn.lock().unwrap_or_else(|e| e.into_inner()).volumes.insert(drive.to_owned(), position);
        if changed {
            self.usn_dirty.store(true, Ordering::Release);
        }
    }

    #[cfg(windows)]
    fn save_usn(&self, volumes: std::collections::BTreeMap<String, crate::usn::Position>) {
        let Some(path) = self.usn_file().filter(|_| self.save_db) else { return };
        let config = self.config_text();
        let positions = crate::usn::Positions {
            config: crate::usn::config_hash(&config),
            drives: crate::usn::drives_hash(&config),
            volumes,
        };
        if let Err(error) = positions.save(&path) {
            eprintln!("everywhere: could not keep the USN journal positions: {error}");
        }
    }

    /// Saves the index as it is now, with how far the journals are in it (Everything's save-db): a restart replays only
    /// what changed after. Not while a scan runs or changes wait for one; the scan saves its own.
    #[cfg(windows)]
    pub(crate) fn save_index(&self) {
        let _writer = self.live_lock.lock().unwrap_or_else(|error| error.into_inner());
        if self.scanning.load(Ordering::Acquire)
            || !self.pending.lock().unwrap_or_else(|e| e.into_inner()).is_empty()
        {
            return;
        }
        let current = Arc::clone(&self.current.read().unwrap_or_else(|e| e.into_inner()));
        let (Some(path), Some(index), true) = (&self.cache, current.index.as_ref(), self.save_db) else {
            return;
        };
        self.usn_dirty.store(false, Ordering::Release);
        match save_with_names(&current, index, path) {
            Ok(()) => self.save_usn(self.usn.lock().unwrap_or_else(|e| e.into_inner()).volumes.clone()),
            Err(error) => eprintln!("everywhere: could not save the index: {error}"),
        }
    }

    /// Saves the index when a journal moved it since it was last kept.
    #[cfg(windows)]
    pub(crate) fn save_index_if_followed(&self) {
        if self.usn_dirty.load(Ordering::Acquire) {
            self.save_index();
        }
    }

    /// The kept journal positions, when the saved index can be brought up to date from them alone: every watched root is
    /// a volume whose journal still holds the records from there, there are no file lists, and the settings are those
    /// the positions were kept under. Otherwise None, and the drives are read again.
    #[cfg(windows)]
    pub(crate) fn resume_positions(
        &self,
    ) -> Option<std::collections::BTreeMap<String, crate::usn::Position>> {
        if self.current.read().unwrap_or_else(|e| e.into_inner()).index.is_none()
            || !self.file_lists.read().unwrap_or_else(|e| e.into_inner()).is_empty()
        {
            return None;
        }
        let saved = crate::usn::Positions::load(&self.usn_file()?)?;
        if saved.config != self.config_hash() {
            return None;
        }
        let roots = self.watch_roots();
        if roots.is_empty() {
            return None;
        }
        for root in &roots {
            let drive = crate::usn::drive_of_root(root)?;
            let position = saved.volumes.get(&drive)?;
            let journal = self.journal_query(&drive).ok()??;
            if journal.id != position.id
                || position.next < journal.first_usn
                || position.next > journal.next_usn
            {
                return None;
            }
        }
        *self.usn.lock().unwrap_or_else(|e| e.into_inner()) = saved.clone();
        Some(saved.volumes)
    }

    /// Fast reindexing, when the saved index cannot be brought up to date as a whole (`resume_positions` is None): the
    /// fixed drives whose settings did not change and whose journals still hold every change since it was saved keep
    /// their part of it; the next scan reads only the other drives, folders and lists. The positions to follow those
    /// drives' journals from; None when no drive qualifies.
    #[cfg(windows)]
    pub(crate) fn reuse_positions(&self) -> Option<std::collections::BTreeMap<String, crate::usn::Position>> {
        if self.root.is_some() || self.current.read().unwrap_or_else(|e| e.into_inner()).index.is_none() {
            return None;
        }
        let saved = crate::usn::Positions::load(&self.usn_file()?)?;
        if saved.drives == 0 || saved.drives != crate::usn::drives_hash(&self.config_text()) {
            return None;
        }
        let mut reuse = std::collections::BTreeMap::new();
        for root in everywhere_sys::fixed_ntfs_roots().unwrap_or_default() {
            let Some(drive) = crate::usn::drive_of_root(&root) else { continue };
            let Some(&position) = saved.volumes.get(&drive) else { continue };
            let Ok(Some(journal)) = self.journal_query(&drive) else { continue };
            if journal.id == position.id
                && position.next >= journal.first_usn
                && position.next <= journal.next_usn
            {
                reuse.insert(drive, position);
            }
        }
        if reuse.is_empty() {
            return None;
        }
        self.usn.lock().unwrap_or_else(|e| e.into_inner()).volumes = reuse.clone();
        *self.reuse.lock().unwrap_or_else(|e| e.into_inner()) = reuse.clone();
        Some(reuse)
    }

    /// The chosen folder, or the fixed NTFS drives, each read on its own (a drive in `reuse` keeps its part of the index
    /// being served, the saved one brought up to date by its journal). While there is no index yet, what is read already
    /// is served after each drive. A drive that cannot be read keeps the part it had, if any, is said on the error output
    /// and does not take the others with it. Also whether it is worth trying again by itself.
    #[cfg(windows)]
    fn scan_drives(
        &self,
        reuse: &std::collections::BTreeMap<String, crate::usn::Position>,
        excludes: &Excludes,
    ) -> (io::Result<Index>, bool) {
        self.unread.lock().unwrap_or_else(|e| e.into_inner()).clear();
        let read =
            |root: &Path| self.source.lock().unwrap_or_else(|error| error.into_inner()).scan(Some(root));
        // The service may be about to start (at the start of Windows) or to be updated; the other modes read by themselves.
        let passes = |error: &io::Error| {
            self.journal_via_service && !error.to_string().ends_with(crate::windows_index::TOO_LARGE)
        };
        let current = Arc::clone(&self.current.read().unwrap_or_else(|e| e.into_inner()));
        let first = current.index.is_none();
        let progress = |done: usize, of: usize| {
            if first {
                *self.drives_read.lock().unwrap_or_else(|e| e.into_inner()) = Some((done, of));
            }
        };
        if let Some(root) = &self.root {
            progress(0, 1);
            let result = read(root);
            let again = result.as_ref().is_err_and(passes);
            return (result, again);
        }
        let roots = match everywhere_sys::fixed_ntfs_roots() {
            Ok(roots) if roots.is_empty() => {
                return (Err(io::Error::other(crate::windows_index::NO_DRIVES)), false);
            }
            Ok(roots) => system_drive_first(roots),
            Err(error) => return (Err(error), false),
        };
        progress(0, roots.len());
        let served = std::cell::Cell::new(None::<Instant>);
        let result = keep_or_read(
            current.index.as_ref(),
            &roots,
            reuse,
            &mut |root| read(root),
            &mut |done, parts| {
                progress(done, roots.len());
                let wanted = worth_serving(served.get().map(|at| at.elapsed()));
                if first && done < roots.len() && !parts.is_empty() && wanted {
                    self.serve_so_far(parts, excludes);
                    served.set(Some(Instant::now()));
                }
            },
        );
        let (parts, failed) = result;
        let again = failed.iter().any(|(_, error)| passes(error));
        let mut unread = self.unread.lock().unwrap_or_else(|e| e.into_inner());
        for (root, error) in &failed {
            eprintln!("everywhere: cannot index {}: {error}", root.display());
            unread.extend(crate::usn::drive_of_root(root));
        }
        drop(unread);
        if !again {
            self.retries.store(0, Ordering::Relaxed);
        }
        if parts.is_empty() {
            let error =
                failed.into_iter().next().map_or_else(|| io::Error::other("no drive was read"), |f| f.1);
            return (Err(error), again);
        }
        (crate::windows_index::combine(parts), again)
    }

    /// Serves the drives read so far while the first scan goes on, with what changed on them meanwhile. The scan's
    /// result takes its place whole, and only that is saved.
    #[cfg(windows)]
    fn serve_so_far(&self, parts: &[Index], excludes: &Excludes) {
        let Ok(index) = everywhere_core::IndexBuilder::join_copied(parts) else { return };
        let index = self.volume_filtered(index);
        let index = if excludes.is_empty() { index } else { index.filtered(excludes) };
        let mut index = with_volume_labels(index);
        index.omit(self.omit.load(Ordering::Relaxed));
        let mut snapshot = Snapshot::of(index);
        let _writer = self.live_lock.lock().unwrap_or_else(|error| error.into_inner());
        let mut current = self.current.write().unwrap_or_else(|e| e.into_inner());
        snapshot.version = current.version.wrapping_add(1);
        snapshot.scan = current.scan.wrapping_add(1);
        // They stay waiting for the whole index too.
        let mut changes = self.pending.lock().unwrap_or_else(|e| e.into_inner()).clone();
        changes.sort_by_key(|change| change_path(change).len());
        if let Some(index) = snapshot.index.take() {
            let changes = self.within_settings(&index, changes);
            self.apply_to(&mut snapshot, index, &changes);
        }
        let old = std::mem::replace(&mut *current, Arc::new(snapshot));
        drop(current);
        self.keep_replaced(old);
    }

    /// Scans again after a while for the drives that could not be read; the others keep their part. After half a minute
    /// first, then ever less often.
    #[cfg(windows)]
    fn scan_later(self: &Arc<Self>) {
        let tries = self.retries.fetch_add(1, Ordering::Relaxed);
        let scan = self.current.read().unwrap_or_else(|e| e.into_inner()).scan;
        let state = Arc::clone(self);
        std::thread::spawn(move || {
            std::thread::sleep(retry_after(tries));
            let current = Arc::clone(&state.current.read().unwrap_or_else(|e| e.into_inner()));
            // Another scan was made meanwhile, or is.
            if current.scan != scan || state.scanning.load(Ordering::Acquire) {
                return;
            }
            if current.index.is_some() && state.root.is_none() {
                let mut kept = state.usn.lock().unwrap_or_else(|e| e.into_inner()).volumes.clone();
                kept.retain(|drive, _| {
                    !state.unread.lock().unwrap_or_else(|e| e.into_inner()).contains(drive)
                });
                *state.reuse.lock().unwrap_or_else(|e| e.into_inner()) = kept;
            }
            state.rescan();
        });
    }

    /// Applies what a watch found, without reading the tree again. Changes that arrive while a scan
    /// runs are applied to the index being served, so they are found at once, and kept to be applied
    /// again to the fresh index when the scan is done (it may have read the tree before them).
    /// `apply_live`, with the renames and moves among the changes (old path, new path): each is journaled as one
    /// entry that keeps where the item was, instead of a deletion and a creation.
    #[cfg_attr(not(windows), allow(dead_code))]
    pub(crate) fn apply_live_moved(&self, mut changes: Vec<Change>, renames: Vec<(Vec<u8>, Vec<u8>)>) {
        /// More than this are not worth following; what they moved is read again.
        const MOST: usize = 100_000;
        if renames.is_empty() {
            return self.apply_live(changes);
        }
        self.keep_change_dates(&mut changes, &renames);
        self.renames.lock().unwrap_or_else(|error| error.into_inner()).extend(renames.iter().cloned());
        self.apply_live(changes);
        let version = self.current.read().unwrap_or_else(|error| error.into_inner()).version;
        let mut moved = self.props_moved.lock().unwrap_or_else(|error| error.into_inner());
        if moved.len() < MOST {
            moved.extend(renames.into_iter().map(|(old, new)| (version, old, new)));
        }
    }

    /// The date a file changed is not looked up for live changes. In a folder that was moved it is the one it was, for
    /// files that are as they were: with it they are known to be the same ones, and their properties follow them.
    fn keep_change_dates(&self, changes: &mut [Change], renames: &[(Vec<u8>, Vec<u8>)]) {
        let current = Arc::clone(&self.current.read().unwrap_or_else(|error| error.into_inner()));
        let Some(index) = current.index.as_ref() else { return };
        let olds: std::collections::HashMap<&[u8], &[u8]> =
            renames.iter().map(|(old, new)| (new.as_slice(), old.as_slice())).collect();
        let mut of = Vec::new();
        for (n, change) in changes.iter().enumerate() {
            let Change::Upsert { path, flags, stamps, .. } = change else { continue };
            if stamps.changed != 0 || flags & everywhere_core::FLAG_DIR != 0 {
                continue;
            }
            let ends = (1..path.len()).filter(|&end| path[end] == b'/');
            if let Some(old) =
                ends.rev().find_map(|end| olds.get(&path[..end]).map(|old| [old, &path[end..]].concat()))
            {
                of.push((n, old));
            }
        }
        let paths: Vec<&[u8]> = of.iter().map(|(_, old)| old.as_slice()).collect();
        for (id, &(n, _)) in index.find_paths(&paths).into_iter().zip(&of) {
            if let (Some(id), Change::Upsert { size, mtime, stamps, .. }) = (id, &mut changes[n])
                && (*size, *mtime) == (index.size(id), index.mtime(id))
            {
                stamps.changed = index.changed(id);
            }
        }
    }

    /// Gives what was read of files to the places they have since a folder above them was moved. Where metadata files
    /// give values by the folder, it is read again.
    fn follow_moves(&self, snapshot: &Snapshot, metadata: &local::MetadataFiles) -> bool {
        let Some(index) = snapshot.index.as_ref() else { return false };
        let moves: Vec<_> = {
            let mut moved = self.props_moved.lock().unwrap_or_else(|error| error.into_inner());
            // A later index has the rest.
            moved
                .extract_if(.., |(version, ..)| *version <= snapshot.version)
                .map(|(_, old, new)| (old, new))
                .collect()
        };
        if moves.is_empty() {
            return false;
        }
        drop(self.props_for(snapshot));
        let mut store = self.props.write().unwrap_or_else(|error| error.into_inner());
        if self.props_scan.load(Ordering::Acquire) != snapshot.scan {
            return false;
        }
        let keep =
            |old: &[u8], id: u32| !metadata.covers_path(old) && !metadata.covers_path(&index.lookup_path(id));
        let found = store.follow_moves(index, &moves, keep) > 0;
        if found {
            self.props_dirty.store(true, Ordering::Release);
            self.props_generation.fetch_add(1, Ordering::AcqRel);
        }
        found
    }

    /// Reads again the places whose day and hour came since they were last read so, and keeps when. One seen for the
    /// first time waits for its next time.
    #[cfg(windows)]
    fn rescan_due(self: &Arc<Self>, places: &[(PathBuf, local::Schedule, bool)], now: i64) {
        let mut last = self.schedule_times.lock().unwrap_or_else(|e| e.into_inner());
        let file = self.cache.as_ref().filter(|_| self.save_db).map(|path| path.with_extension("rescans"));
        let last = last.get_or_insert_with(|| {
            let text = file.as_deref().and_then(read_own).unwrap_or_default();
            text.lines()
                .filter_map(|line| line.split_once(' '))
                .filter_map(|(time, path)| Some((path.to_owned(), time.parse().ok()?)))
                .collect()
        });
        let mut changed = false;
        for (root, schedule, fast) in places {
            let key = normalized(&root.to_string_lossy());
            // A time still to come was written by a clock that was wrong.
            let before = last.get(&key).copied().filter(|&time| time <= now + 24 * 60 * 60);
            if before.is_some_and(|time| time >= schedule.last_due(now)) {
                continue;
            }
            last.insert(key, now);
            changed = true;
            if before.is_some() {
                let (state, root, fast) = (Arc::clone(self), root.clone(), *fast);
                std::thread::spawn(move || state.rescan_folder(&root, fast));
            }
        }
        if changed && let Some(file) = file {
            let text: String = last.iter().map(|(path, time)| format!("{time} {path}\n")).collect();
            if let Err(error) = savefile::save(&file, |out| out.write_all(text.as_bytes())) {
                eprintln!("everywhere: could not keep when folders were read again: {error}");
            }
        }
    }

    /// The renames waiting that this batch holds (its removal of the old path and its upsert of the new one).
    fn moves_in(&self, changes: &[Change]) -> Moves {
        let waiting = std::mem::take(&mut *self.renames.lock().unwrap_or_else(|error| error.into_inner()));
        let mut moves = Moves::default();
        if waiting.is_empty() {
            return moves;
        }
        let mut removed = std::collections::HashSet::new();
        let mut upserted = std::collections::HashMap::new();
        for change in changes {
            match change {
                Change::Remove { path } => {
                    removed.insert(path.as_slice());
                }
                Change::Upsert { path, flags, .. } => {
                    upserted.insert(path.as_slice(), flags & everywhere_core::FLAG_DIR != 0);
                }
                Change::Dates { .. } => {}
            }
        }
        let mut later = Vec::new();
        for (old, new) in waiting {
            // Its new path comes in a later batch: kept for it (a few, the newest).
            let Some(&folder) = upserted.get(new.as_slice()) else {
                later.push((old, new));
                continue;
            };
            if folder {
                moves.folders.push((old.clone(), new.clone()));
            }
            // Its old path went in an earlier batch, journaled as a deletion then: that entry is taken back.
            if !removed.contains(old.as_slice()) {
                moves.earlier.insert(old.clone());
            }
            moves.olds.insert(old.clone());
            moves.by_new.insert(new, old);
        }
        if !later.is_empty() {
            let mut waiting = self.renames.lock().unwrap_or_else(|error| error.into_inner());
            waiting.splice(0..0, later);
            let excess = waiting.len().saturating_sub(256);
            waiting.drain(..excess);
        }
        moves
    }

    #[cfg_attr(not(windows), allow(dead_code))]
    pub(crate) fn apply_live(&self, changes: Vec<Change>) {
        let arrived: Vec<Change>;
        {
            let mut pending = self.pending.lock().unwrap_or_else(|error| error.into_inner());
            let start = pending.len();
            // The backend's own files (the saved index, the journal, the properties) and their folder are left out:
            // each save would be a change, which is journaled and saved again, so the index never stopped changing and
            // the window kept following it.
            let (folder, own) = self.own_files();
            let excludes = self.excludes.read().unwrap_or_else(|error| error.into_inner());
            pending.extend(changes.into_iter().filter_map(|change| {
                let path = change_path(&change);
                let is_folder = !folder.is_empty() && path.eq_ignore_ascii_case(&folder);
                if is_folder || own.iter().any(|start| is_own_file(path, start)) {
                    return None;
                }
                // What the rules keep out never gets in, as on Linux; and what is in and now falls under a rule (a
                // file made hidden, say) goes out. Taking out what is not there does nothing.
                match change {
                    Change::Upsert { path, flags, stamps, .. }
                        if excludes.excludes_path(
                            &path,
                            flags & everywhere_core::FLAG_DIR != 0,
                            stamps.attrs,
                        ) =>
                    {
                        Some(Change::Remove { path })
                    }
                    change => Some(change),
                }
            }));
            drop(excludes);
            if pending.is_empty() {
                return;
            }
            arrived = pending[start..].to_vec();
        }
        // On a big index each batch takes long, and on Windows something changes all the time: those of a while go in
        // together, so that this does not keep a processor busy.
        let rest = *self.rest_until.lock().unwrap_or_else(|error| error.into_inner());
        if let Some(rest) = rest.and_then(|until| until.checked_duration_since(Instant::now())) {
            std::thread::sleep(rest);
        }
        let _writer = self.live_lock.lock().unwrap_or_else(|error| error.into_inner());
        let began = Instant::now();
        if self.scanning.load(Ordering::Acquire) {
            // Journaled now, as the index stood before the scan.
            let snapshot = Arc::clone(&self.current.read().unwrap_or_else(|error| error.into_inner()));
            let mut arrived = arrived;
            if let Some(index) = snapshot.index.as_ref() {
                arrived = self.within_settings(index, arrived);
                // On a drive the first scan has not read yet nothing is known: it waits for the whole index.
                let roots: Vec<Vec<u8>> = index.live_roots().iter().map(|&id| index.path_bytes(id)).collect();
                arrived.retain(|change| roots.iter().any(|root| is_below(change_path(change), root)));
                let mut early = self.journaled_early.lock().unwrap_or_else(|error| error.into_inner());
                let known = index.find_paths(&arrived.iter().map(change_path).collect::<Vec<_>>());
                let moves = self.moves_in(&arrived);
                let mut journal = self.journal.lock().unwrap_or_else(|error| error.into_inner());
                for (change, known) in arrived.iter().zip(known) {
                    let path = change_path(change);
                    let seen = known.is_some() || early.contains(path);
                    match change {
                        Change::Upsert { .. } => {
                            // Paired with a deletion journaled earlier only when that entry is still there.
                            if let Some(old) = moves.by_new.get(path)
                                && (!moves.earlier.contains(old) || journal.forget_deleted(old))
                            {
                                journal.add_move(Moves::action(old, path), path, old);
                            } else if !moves.inside_new(path) {
                                journal.add(if seen { JOURNAL_MODIFIED } else { JOURNAL_CREATED }, path);
                            }
                        }
                        Change::Remove { .. } if moves.covers_old(path) => {}
                        Change::Remove { .. } if seen => journal.add(JOURNAL_DELETED, path),
                        Change::Remove { .. } | Change::Dates { .. } => continue,
                    }
                    early.insert(path.to_vec());
                }
            }
            drop(snapshot);
            // And applied to the index being served now; they stay waiting for the fresh one too.
            let mut changes = arrived;
            changes.sort_by_key(|change| change_path(change).len());
            if !changes.is_empty() {
                self.change_current(|snapshot| {
                    if let Some(index) = snapshot.index.take() {
                        self.apply_to(snapshot, index, &changes);
                    }
                });
            }
        } else if !self.pending.lock().unwrap_or_else(|error| error.into_inner()).is_empty() {
            self.change_current(|snapshot| self.replay_pending(snapshot));
        }
        *self.rest_until.lock().unwrap_or_else(|error| error.into_inner()) =
            Some(Instant::now() + (began.elapsed() * 3).min(Duration::from_secs(2)));
    }

    /// Journals the waiting changes and puts them into `snapshot`, which is about to be the current one. The caller holds
    /// `live_lock`.
    fn replay_pending(&self, snapshot: &mut Snapshot) {
        if self.pending.lock().unwrap_or_else(|error| error.into_inner()).is_empty() {
            return;
        }
        let early =
            std::mem::take(&mut *self.journaled_early.lock().unwrap_or_else(|error| error.into_inner()));
        {
            let Some(index) = snapshot.index.take() else {
                // Nothing to update (the last scan failed): events are not kept for later, the next
                // successful scan is what puts them in the index.
                self.pending.lock().unwrap_or_else(|error| error.into_inner()).clear();
                return;
            };
            let mut pending = self.pending.lock().unwrap_or_else(|error| error.into_inner());
            // Parents before what is inside them, so a change can resolve the folder it lands in.
            pending.sort_by_key(|change| change_path(change).len());
            let changes = std::mem::take(&mut *pending);
            drop(pending);
            let changes = self.within_settings(&index, changes);
            {
                // A change to a path the index has is a modification, to one it lacks a creation. Recorded
                // before the changes reach the index.
                // A removal is journaled only for what the index has: a path kept out by the rules was never in it.
                let paths: Vec<&[u8]> = changes.iter().map(change_path).collect();
                let known = index.find_paths(&paths);
                let mut known = known.into_iter();
                let moves = self.moves_in(&changes);
                let mut journal = self.journal.lock().unwrap_or_else(|error| error.into_inner());
                // Made earlier in this batch: in the index by the time its removal comes.
                let mut made: std::collections::HashSet<&[u8]> = std::collections::HashSet::new();
                for change in &changes {
                    // Journaled when it came, during the scan.
                    if early.contains(change_path(change)) {
                        let _ = known.next();
                        if let Change::Upsert { path, .. } = change {
                            made.insert(path.as_slice());
                        }
                        continue;
                    }
                    match change {
                        Change::Upsert { path, .. } => {
                            made.insert(path.as_slice());
                            let action = if known.next().flatten().is_some() {
                                JOURNAL_MODIFIED
                            } else {
                                JOURNAL_CREATED
                            };
                            // Paired with a deletion journaled earlier only when that entry is still there.
                            if let Some(old) = moves.by_new.get(path.as_slice())
                                && (!moves.earlier.contains(old) || journal.forget_deleted(old))
                            {
                                journal.add_move(Moves::action(old, path), path, old);
                            } else if !moves.inside_new(path) {
                                journal.add(action, path);
                            }
                        }
                        Change::Remove { path } => {
                            let there = known.next().flatten().is_some() || made.contains(path.as_slice());
                            if there && !moves.covers_old(path) {
                                journal.add(JOURNAL_DELETED, path);
                            }
                        }
                        Change::Dates { .. } => {
                            let _ = known.next();
                        }
                    }
                }
            }
            self.apply_to(snapshot, index, &changes);
        }
    }

    /// Keeps the index a scan replaced for a while, so that the lists shown from it can move on. It goes by itself: a
    /// backend whose window is in the tray may not be asked anything for hours.
    fn keep_replaced(&self, old: Arc<Snapshot>) {
        if old.index.is_none() {
            return;
        }
        *self.replaced.lock().unwrap_or_else(|e| e.into_inner()) = Some((Instant::now(), old));
        let replaced = Arc::clone(&self.replaced);
        std::thread::spawn(move || {
            std::thread::sleep(REPLACED_KEPT);
            // Not one that was put there since, which has a thread of its own.
            let gone = replaced
                .lock()
                .unwrap_or_else(|e| e.into_inner())
                .take_if(|(since, _)| since.elapsed() >= REPLACED_KEPT);
            if gone.is_some() {
                drop(gone);
                // What the scan took beside the index goes back with it.
                everywhere_sys::release_freed_memory();
            }
        });
    }

    /// Changes the current snapshot. In place, once no search looks at it: that takes milliseconds, and there is one index
    /// in memory. A search that takes longer (one that reads files) keeps the index it began with, and a copy is changed
    /// and takes its place, which takes a second and as much memory again with millions of files. The caller holds `live_lock`, so nobody else changes it meanwhile.
    fn change_current(&self, change: impl FnOnce(&mut Snapshot)) {
        const PATIENCE: Duration = Duration::from_secs(1);
        let began = Instant::now();
        while began.elapsed() < PATIENCE {
            {
                let mut current = self.current.write().unwrap_or_else(|error| error.into_inner());
                if let Some(snapshot) = Arc::get_mut(&mut current) {
                    change(snapshot);
                    return;
                }
            }
            std::thread::sleep(Duration::from_millis(3));
        }
        let current = Arc::clone(&self.current.read().unwrap_or_else(|error| error.into_inner()));
        let mut next = Snapshot {
            index: current.index.clone(),
            totals: Arc::new((*current.totals).clone()),
            name_order: RwLock::new(current.name_order.read().unwrap_or_else(|e| e.into_inner()).clone()),
            version: current.version,
            scan: current.scan,
            copies: current.copies.wrapping_add(1),
            error: current.error.clone(),
        };
        drop(current);
        change(&mut next);
        let next = Arc::new(next);
        let old =
            std::mem::replace(&mut *self.current.write().unwrap_or_else(|error| error.into_inner()), next);
        // Freed after the lock is given back.
        drop(old);
    }

    /// Puts `changes` (parents first) into `index` and makes it the snapshot's, as a new version.
    fn apply_to(&self, snapshot: &mut Snapshot, index: Index, changes: &[Change]) {
        let before = index.len() as u32;
        let (mut modified, mut removed) = (Vec::new(), Vec::new());
        for change in changes {
            match change {
                Change::Upsert { path, .. } | Change::Dates { path, .. } => modified.push(path.as_slice()),
                Change::Remove { path } => removed.push(path.as_slice()),
            }
        }
        let known = |paths: &[&[u8]]| -> Vec<u32> { index.find_paths(paths).into_iter().flatten().collect() };
        let (mut modified, mut removed) = (known(&modified), known(&removed));
        let (mut next, _) = index.apply_noting_recent(changes, self.recent.load(Ordering::Relaxed));
        next.omit(self.omit.load(Ordering::Relaxed));
        // A file in the place of a folder, or the other way round, is a new entry, and the old one is gone; one added by
        // these changes may be gone again as well.
        removed.extend(modified.iter().copied().filter(|&id| next.is_deleted(id)));
        let gone =
            removed.iter().copied().chain((before..next.len() as u32).filter(|&id| next.is_deleted(id)));
        let folders: Vec<u32> = gone.filter(|&id| next.is_dir(id)).collect();
        snapshot.version = snapshot.version.wrapping_add(1);
        // New entries have no place in the name order yet: they get it when somebody sorts by name.
        let epoch = Self::epoch(snapshot);
        {
            let mut orders = self.orders.lock().unwrap_or_else(|e| e.into_inner());
            orders.update(&next, epoch, &modified);
            orders.version = snapshot.version;
        }
        // The folders whose size changed with what is in them are told of as well.
        if folders.is_empty() {
            let touched: Vec<u32> = modified.iter().chain(&removed).copied().collect();
            modified.extend(next.follow_totals(Arc::make_mut(&mut snapshot.totals), None, &touched));
        } else {
            removed.extend(next.removed_with(&folders));
            let totals = next.folder_totals();
            let differs =
                |&id: &u32| next.is_dir(id) && snapshot.totals.at(id as usize) != totals.at(id as usize);
            modified.extend((0..before).filter(differs));
            snapshot.totals = Arc::new(totals);
        }
        snapshot.index = Some(next);
        let changed = Changed { modified, removed };
        self.changes.lock().unwrap_or_else(|e| e.into_inner()).add(snapshot.version, changed);
    }

    pub(crate) fn rescan(self: &Arc<Self>) -> Response {
        // Noted before the look at the running one, which looks for the note after it has said that it is done.
        self.scan_again.store(true, Ordering::SeqCst);
        if self.scanning.swap(true, Ordering::SeqCst) {
            return Response::Done;
        }
        self.scan_again.store(false, Ordering::SeqCst);
        #[cfg(not(windows))]
        let Some(root) = self.root.clone() else {
            self.scanning.store(false, Ordering::Release);
            return Response::Done;
        };
        let state = Arc::clone(self);
        std::thread::spawn(move || {
            let first = state.current.read().unwrap_or_else(|e| e.into_inner()).index.is_none();
            // The rules are read before the tree, so changes the watch reports meanwhile meet the same ones.
            let excludes = state.read_excludes();
            // And the journals' positions: what changes from here on is replayed on top, so the tree holds all before.
            #[cfg(windows)]
            let mut marks = state.usn_marks();
            // Fast reindexing: the drives that keep their part (taken once, by the first scan after the start).
            #[cfg(windows)]
            let reuse = std::mem::take(&mut *state.reuse.lock().unwrap_or_else(|error| error.into_inner()));
            let read = || {
                #[cfg(windows)]
                let (result, again) = state.scan_drives(&reuse, &excludes);
                #[cfg(not(windows))]
                let result = std::fs::read_dir(&root)
                    .and_then(|_| walk(&root, &WalkOptions::default()).map(|(index, _)| index));
                #[cfg(windows)]
                let result = result.and_then(|index| state.with_extra(index));
                let result =
                    result.map(|index| if excludes.is_empty() { index } else { index.filtered(&excludes) });
                // A volume that is not there keeps its entries from the last index, unless its kind's are removed.
                #[cfg(windows)]
                let result = result.and_then(|index| state.with_offline_volumes(index));
                #[cfg(windows)]
                let result = result.map(with_volume_labels);
                let result = result.map(|mut index| {
                    index.omit(state.omit.load(Ordering::Relaxed));
                    index
                });
                #[cfg(not(windows))]
                let again = false;
                let snapshot = match result {
                    Ok(index) => Snapshot::of(index),
                    Err(error) => Snapshot { error: Some(error.to_string()), ..Snapshot::default() },
                };
                (snapshot, again)
            };
            // The very first list is waited for: all threads make it. Later the last one is searched meanwhile.
            // The version and scan are given when it is served: live changes made new versions meanwhile.
            #[cfg_attr(not(windows), allow(unused_variables))]
            let (mut snapshot, again) = if first { read() } else { as_scan(read) };
            #[cfg(windows)]
            for drive in state.unread.lock().unwrap_or_else(|e| e.into_inner()).iter() {
                marks.remove(drive);
            }
            // Keep what the scan found for the next start, before it is served. A scan that kept drives' parts is kept
            // later instead (`save_index`, once the changes meanwhile are in): the journals of those drives are not
            // read up to `marks` yet.
            #[cfg(not(windows))]
            let fresh = true;
            #[cfg(windows)]
            let fresh = reuse.is_empty();
            if let (Some(path), Some(index), true, true) =
                (&state.cache, snapshot.index.as_ref(), state.save_db, fresh)
            {
                if let Some(folder) = path.parent() {
                    let _ = std::fs::create_dir_all(folder);
                }
                match save_with_names(&snapshot, index, path) {
                    Err(error) => {
                        eprintln!("everywhere: could not save the index for the next start: {error}")
                    }
                    #[cfg(windows)]
                    Ok(()) => {
                        state.save_usn(marks.clone());
                        state.usn.lock().unwrap_or_else(|e| e.into_inner()).volumes = marks.clone();
                    }
                    #[cfg(not(windows))]
                    Ok(()) => {}
                }
            }
            {
                let _writer = state.live_lock.lock().unwrap_or_else(|error| error.into_inner());
                {
                    let current = state.current.read().unwrap_or_else(|e| e.into_inner());
                    snapshot.version = current.version.wrapping_add(1);
                    snapshot.scan = current.scan.wrapping_add(1);
                }
                // What a watch saw while the tree was being read belongs on top of it, before anyone searches the new
                // index: those files were found in the old one meanwhile.
                state.replay_pending(&mut snapshot);
                let old = std::mem::replace(
                    &mut *state.current.write().unwrap_or_else(|e| e.into_inner()),
                    Arc::new(snapshot),
                );
                state.keep_replaced(old);
                state.scanning.store(false, Ordering::SeqCst);
                *state.drives_read.lock().unwrap_or_else(|e| e.into_inner()) = None;
                // The drives read again follow their journals from where the scan started; the kept ones from where
                // their watch is. Saved at the next chance.
                #[cfg(windows)]
                if !reuse.is_empty() {
                    let mut usn = state.usn.lock().unwrap_or_else(|e| e.into_inner());
                    for (drive, mark) in &marks {
                        if !reuse.contains_key(drive) {
                            usn.volumes.insert(drive.clone(), *mark);
                        }
                    }
                    state.usn_dirty.store(true, Ordering::Release);
                }
            }
            everywhere_sys::release_freed_memory();
            if state.scan_again.load(Ordering::SeqCst) {
                state.rescan();
            } else {
                #[cfg(windows)]
                if again {
                    state.scan_later();
                }
            }
        });
        Response::Done
    }
}

/// Whether the first scan shows the drives it has read so far, by how long ago it did so before. Each time copies them all
/// and sorts their names, on every processor: after each of eight drives that took four times the memory of the index. So
/// the first drive is shown, and then all of them, unless they take long.
#[cfg_attr(not(windows), allow(dead_code))]
fn worth_serving(before: Option<Duration>) -> bool {
    before.is_none_or(|ago| ago >= Duration::from_secs(60))
}

/// Whether a saved index is for the tree this backend answers for: the chosen folder is one of its
/// roots (a path inside it is not enough), or with no folder chosen, it holds a drive root.
fn cache_fits(index: &Index, root: Option<&Path>) -> bool {
    fn trimmed(name: &[u8]) -> &[u8] {
        name.strip_suffix(b"/").unwrap_or(name)
    }
    let is_root = |id: u32| index.parent(id).is_none();
    match root {
        Some(root) => {
            #[cfg(windows)]
            let path: Vec<u8> = root
                .as_os_str()
                .as_encoded_bytes()
                .iter()
                .map(|&byte| if byte == b'\\' { b'/' } else { byte })
                .collect();
            #[cfg(not(windows))]
            let path = root.as_os_str().as_encoded_bytes().to_vec();
            let path = trimmed(&path);
            (0..index.len() as u32).any(|id| is_root(id) && trimmed(index.name(id)) == path)
        }
        None => (0..index.len() as u32).any(|id| {
            let name = index.name(id);
            is_root(id)
                && index.is_dir(id)
                && (!cfg!(windows) || (name.len() == 3 && name[1] == b':' && name[2] == b'/'))
        }),
    }
}

/// Whether the folder that holds `path` can be listed. A name belongs to the index only when its
/// folder can be listed, so a watched event that names something inside a folder the caller may
/// enter but not list is not an entry (the walk never reaches such a name either).
pub(crate) fn parent_is_listable(path: &Path) -> bool {
    path.parent().is_none_or(|parent| std::fs::read_dir(parent).is_ok())
}

/// What the settings of a volume keep: an entry with all that is in it, neither, or the entry to hold a chosen folder.
#[derive(Clone, Copy, PartialEq)]
enum Keep {
    All,
    Nothing,
    Some,
}

/// A path as roots are compared: `/` for each separator, no trailing one, lower case (Windows paths ignore case).
fn normalized(path: &str) -> String {
    path.replace('\\', "/").trim_end_matches('/').to_lowercase()
}

/// Whether `path` is `root` or inside it.
fn is_below(path: &[u8], root: &[u8]) -> bool {
    let root = root.strip_suffix(b"/").unwrap_or(root);
    path.starts_with(root) && matches!(path.get(root.len()), None | Some(b'/'))
}

/// How long to wait before a scan that failed is tried again, the `tries`th time in a row.
#[cfg(windows)]
fn retry_after(tries: u32) -> Duration {
    Duration::from_secs(30 << tries.min(6))
}

/// The drive Windows is on first, as it holds most of what is searched for, then the others by letter.
#[cfg(windows)]
fn system_drive_first(mut roots: Vec<PathBuf>) -> Vec<PathBuf> {
    let system = std::env::var("SystemDrive").unwrap_or_default().to_lowercase();
    roots.sort_by_key(|root| normalized(&root.to_string_lossy()) != system);
    roots
}

/// The drives `roots`, each kept from `previous` when `reuse` names it (its tree, as it is there) or else `read`; one
/// that cannot be read keeps what `previous` has of it and is named with the reason, unless it turns the reader away.
/// `step` is told after each drive how many are done and what there is of them.
#[cfg(windows)]
fn keep_or_read<P>(
    previous: Option<&Index>,
    roots: &[PathBuf],
    reuse: &std::collections::BTreeMap<String, P>,
    read: &mut dyn FnMut(&Path) -> io::Result<Index>,
    step: &mut dyn FnMut(usize, &[Index]),
) -> (Vec<Index>, Vec<(PathBuf, io::Error)>) {
    let kept = |root: &Path| {
        let (previous, drive) = (previous?, normalized(&root.to_string_lossy()));
        let has = |id: &u32| normalized(&previous.path_lossy(*id)) == drive;
        previous.live_roots().iter().any(has).then(|| {
            previous
                .without(&|id| previous.parent(id).is_none() && normalized(&previous.path_lossy(id)) != drive)
        })
    };
    let (mut parts, mut failed) = (Vec::new(), Vec::new());
    for (done, root) in roots.iter().enumerate() {
        let reused = crate::usn::drive_of_root(root).filter(|drive| reuse.contains_key(drive));
        if let Some(part) = reused.and_then(|_| kept(root)) {
            parts.push(part);
        } else {
            match read(root) {
                Ok(index) => parts.push(index),
                Err(error) if error.kind() == io::ErrorKind::PermissionDenied => {}
                Err(error) => {
                    parts.extend(kept(root));
                    failed.push((root.clone(), error));
                }
            }
        }
        step(done + 1, &parts);
    }
    (parts, failed)
}

/// The text of `everywhered.conf`, without the byte order mark some editors (and the installer of 1.0.0) put first.
#[cfg_attr(not(windows), allow(dead_code))]
fn config_text_of(path: &Path) -> io::Result<String> {
    let text = std::fs::read_to_string(path)?;
    Ok(text.strip_prefix('\u{feff}').map(str::to_owned).unwrap_or(text))
}

/// The text of a small file `savefile` wrote; none when it is damaged.
fn read_own(path: &Path) -> Option<String> {
    String::from_utf8(savefile::load(path, 16 << 20).ok()?).ok()
}

/// The remembered kinds of volume, one `c: ntfs` line each.
#[cfg_attr(not(windows), allow(dead_code))]
fn parse_volume_kinds(text: &str) -> std::collections::BTreeMap<String, String> {
    text.lines()
        .filter_map(|line| line.split_once(' '))
        .map(|(drive, kind)| (drive.trim().to_owned(), kind.trim().to_owned()))
        .collect()
}

/// The drive roots (`d:`) of `previous` to keep in the new index: not in it, not mounted now, and of a kind whose
/// offline volumes stay (a drive of unknown kind is removed).
#[cfg_attr(not(windows), allow(dead_code))]
fn offline_volumes(
    previous: &Index,
    new: &Index,
    mounted: &[String],
    kinds: &std::collections::BTreeMap<String, String>,
    remove: &[String],
) -> Vec<String> {
    let roots = |index: &Index| -> Vec<String> {
        (0..index.len() as u32)
            .filter(|&id| index.parent(id).is_none() && !index.is_deleted(id))
            .map(|id| normalized(&index.path_lossy(id)))
            .collect()
    };
    let now = roots(new);
    roots(previous)
        .into_iter()
        .filter(|root| root.len() == 2 && root.ends_with(':'))
        .filter(|root| !now.contains(root) && !mounted.contains(root))
        .filter(|root| kinds.get(root).is_some_and(|kind| !remove.contains(kind)))
        .collect()
}

/// Of these drives (`c:`), those no `volume` line includes.
#[cfg_attr(not(windows), allow(dead_code))]
fn unlisted_drives(drives: &[String], store: &local::StoreConfig) -> Vec<String> {
    drives.iter().filter(|d| !store.volumes.iter().any(|v| v.include && &v.drive == *d)).cloned().collect()
}

/// The saved index for one way of indexing, in the user's own profile. One per mode, like a small
/// database of its own: a folder index was made under that account and shows what it could read, so
/// an elevated mode's file must not answer a standard-user one. Which tree it holds is checked when
/// it is loaded. It is in `%LOCALAPPDATA%\Everywhere`, or where Options > Indexes put the database.
#[cfg(windows)]
fn cache_path(kind: &str, store: &local::StoreConfig) -> Option<PathBuf> {
    let folder = std::env::var_os("LOCALAPPDATA").map(PathBuf::from)?.join("Everywhere");
    let user = std::env::var("USERNAME").unwrap_or_default();
    Some(store.database_file(&folder, kind, &user))
}

/// One row of a result list as the window gets it.
fn wire_row(index: &Index, snapshot: &Snapshot, props: Option<&PropStore>, id: u32) -> Row {
    let (size, mtime, created, accessed) = index.shown_values(id, Some(&snapshot.totals));
    Row {
        path: wire_path(index, id),
        size,
        mtime,
        created,
        accessed,
        changed: index.changed(id),
        recent: index.recently_changed(id),
        attrs: index.attributes(id),
        flags: index.flags(id),
        props: props.and_then(|p| p.get(id)).filter(|p| !p.is_empty()).map(|p| p.to_props()),
    }
}

/// Whether `path` is a file in the folder `start` names whose name begins as `start` says (`.../journal.` for
/// `journal.db` and `journal.tmp`); names compare without case.
fn is_own_file(path: &[u8], file: &[u8]) -> bool {
    path.len() >= file.len()
        && path[..file.len()].eq_ignore_ascii_case(file)
        && !path[file.len()..].contains(&b'/')
}

#[derive(PartialEq, Eq)]
struct SearchKey {
    query: String,
    flags: u8,
    sort: u8,
    utc_offset: i32,
    match_options: u8,
    version: u64,
}

impl SearchKey {
    /// The same request on another index snapshot: pages of the list the window already shows, rather
    /// than a new search. A page must not replace that list just because a file changed elsewhere.
    fn same_search(&self, other: &Self) -> bool {
        self.query == other.query
            && self.flags == other.flags
            && self.sort == other.sort
            && self.utc_offset == other.utc_offset
            && self.match_options == other.match_options
    }
}

#[derive(Default)]
struct Session {
    /// The last search: what was asked, the hits, and whether they have been put in order yet (a request for only the
    /// count does not need them in order, and sorting is most of what a broad search costs).
    results: Option<(SearchKey, Vec<u32>, bool)>,
    /// The keys after the search's own (`Request::SortOptions`); `None` is a Windows property (`SORT_PROPERTY`).
    then: Vec<(Option<SortKey>, bool)>,
    /// The connection's own keys while those of a search's text are in `then`.
    own_then: Option<Vec<(Option<SortKey>, bool)>>,
    mix: bool,
    /// How others stop what this connection is doing, once `FolderIndex::connections` has it (`known`).
    stop: Arc<Stop>,
    known: bool,
    /// What this connection's searches may read from files (`Request::Limits`).
    limits: Limits,
    /// How dates in a search are read (`Request::Dates`): the day before the month, the first day of the week.
    dates: Option<(bool, u8)>,
    /// The selected entries of the last search, by number and by path: a scan makes a new index whose entries are numbered
    /// anew, so a search that keeps the selection finds them again by path then (`Index::lookup_path`).
    selected: Vec<(u32, Vec<u8>)>,
    /// The scan their numbers are of.
    selected_scan: u64,
    /// What was read for requests for hashes and numbers that ran out of time.
    hashes: KeptHashes,
    /// How many of the last search's hits are in their final order (a partial order covers the pages asked for).
    ordered: usize,
    /// The index the last search's hits are numbered in: a selection names rows of that search even when the
    /// index has moved on since (on a whole drive it does all the time).
    searched: Option<Searched>,
    /// The run history that search was made with.
    runs: Arc<everywhere_core::Runs>,
    /// The list this connection searches instead of the folder index, and the text of one being sent.
    list: Option<Arc<FileList>>,
    building: Option<(String, Vec<u8>)>,
    /// Set while `Request::Update` runs: a search puts all its hits in order, not only the pages asked for.
    order_all: bool,
    /// What the last search's `count:` and `folders-first:` functions ask of its list.
    shaping: ResultOptions,
    /// The Windows properties a search orders by (`Request::SortProperty`, one name per line): the first for the
    /// search's own key when it is `SORT_PROPERTY`, then one per key of `then`, empty where that key is not a property.
    sort_property: Vec<String>,
}

/// How a Windows property's values order: missing first (`None`), then by kind, then by value; text without case.
#[derive(PartialEq, Eq, PartialOrd, Ord)]
enum PropertyOrder {
    Flag(bool),
    Number(u64),
    Time(i64),
    Text(String),
}

fn property_order(value: Option<ShellValue>) -> Option<PropertyOrder> {
    Some(match value? {
        ShellValue::Bool(yes) => PropertyOrder::Flag(yes),
        ShellValue::Number(n) => PropertyOrder::Number(n),
        ShellValue::Time(at) => PropertyOrder::Time(at),
        ShellValue::Text(text) => PropertyOrder::Text(text.to_lowercase()),
    })
}

/// A Windows property's value as one `Request::PropertyValues` answer carries it.
fn property_cell(value: Option<ShellValue>) -> Vec<u8> {
    let Some(value) = value else { return Vec::new() };
    match value {
        ShellValue::Bool(yes) => vec![PROPERTY_FLAG, u8::from(yes)],
        ShellValue::Number(n) => [&[PROPERTY_NUMBER][..], &n.to_le_bytes()].concat(),
        ShellValue::Time(at) => [&[PROPERTY_TIME][..], &at.to_le_bytes()].concat(),
        ShellValue::Text(text) => {
            // An answer's value is at most 255 bytes, the kind included.
            let mut end = text.len().min(254);
            while !text.is_char_boundary(end) {
                end -= 1;
            }
            [&[PROPERTY_TEXT][..], &text.as_bytes()[..end]].concat()
        }
    }
}

fn refinement_domain(
    old_query: &str,
    new_query: &str,
    old_hits: &[u32],
    entries: usize,
) -> Option<Arc<Vec<bool>>> {
    if !everywhere_core::query::refines(old_query, new_query) {
        return None;
    }
    let mut domain = vec![false; entries];
    for &id in old_hits {
        if let Some(slot) = domain.get_mut(id as usize) {
            *slot = true;
        }
    }
    Some(Arc::new(domain))
}

impl Session {
    /// A list by name is put in order only as far as rows were asked for: a request that names files by their places in
    /// it further down needs it in order there too, or it means other files. The rows that were shown stay where they are.
    fn order_to(&mut self, state: &FolderIndex, need: usize) {
        let searched = self.listed(state);
        let (Some((key, hits, sorted)), Some(searched), None) = (&mut self.results, &searched, &self.list)
        else {
            return;
        };
        if *sorted || self.ordered == 0 || need.min(hits.len()) <= self.ordered {
            return;
        }
        if let Some(index) = searched.index.as_ref() {
            *sorted =
                searched.names(index).sort_top(index, hits, key.flags & DESCENDING != 0, self.mix, None);
            self.ordered = hits.len();
        }
    }

    /// Where in `hits` the selected entries are, as ranges of places.
    fn places_of_selected(&self, index: &Index, scan: u64, hits: &[u32]) -> Vec<(u32, u32)> {
        let mut wanted = vec![false; index.len()];
        // What was deleted may be there again under another number.
        let mut by_path: Vec<&[u8]> = Vec::new();
        for (id, path) in &self.selected {
            if scan == self.selected_scan && !index.is_deleted(*id) {
                wanted[*id as usize] = true;
            } else {
                by_path.push(path);
            }
        }
        for id in index.find_paths(&by_path).into_iter().flatten() {
            wanted[id as usize] = true;
        }
        let places: Vec<u32> =
            (0..hits.len() as u32).into_par_iter().filter(|&at| wanted[hits[at as usize] as usize]).collect();
        ranges_of(&places)
    }

    /// The last list, when it is what `key` finds in another order, with what changed since: the files it has are then
    /// put in the new order and not looked for again. Whether it is.
    fn has_in_other_order(&mut self, state: &FolderIndex, snapshot: &Snapshot, key: &SearchKey) -> bool {
        const ORDER: u8 = DESCENDING | KEEP_SELECTION;
        let (Some((old, ..)), Some(searched), None) = (&self.results, self.searched, &self.list) else {
            return false;
        };
        if old.query != key.query
            || (old.flags ^ key.flags) & !ORDER != 0
            || old.utc_offset != key.utc_offset
            || old.match_options != key.match_options
            // The same again is a refresh, which looks for the files anew.
            || (old.sort == key.sort && (old.flags ^ key.flags) & DESCENDING == 0)
            || old.sort == SORT_NONE
            || SortKey::from_code(key.sort).is_none()
            || !self.then.is_empty()
            || self.shaping.any()
            || searched.scan != snapshot.scan
        {
            return false;
        }
        if searched.version == snapshot.version {
            return true;
        }
        let changed = state.changes.lock().unwrap_or_else(|e| e.into_inner()).since(searched.version);
        changed.is_some_and(|changed| self.quick_update(state, snapshot, searched, &changed).is_some())
    }

    /// When a search only adds conjunctive terms to the last one, its hits are a subset of the last hits.
    fn refinement(
        &self,
        query: &str,
        flags: u8,
        utc_offset: i32,
        match_options: u8,
        version: u64,
        entries: usize,
    ) -> Option<Arc<Vec<bool>>> {
        let (old, hits, _) = self.results.as_ref()?;
        if old.version != version
            || old.flags != flags & !FRESH
            || old.utc_offset != utc_offset
            || old.match_options != match_options
        {
            return None;
        }
        refinement_domain(&old.query, query, hits, entries)
    }

    /// A search in the file list this connection opened: the same query language over the list's own index.
    #[allow(clippy::too_many_arguments)]
    fn search_list(
        &mut self,
        list: &FileList,
        read_files: bool,
        query: String,
        flags: u8,
        sort: u8,
        utc_offset: i32,
        offset: u32,
        limit: u32,
        match_options: u8,
        version: u64,
    ) -> Response {
        let key = SearchKey {
            query: query.clone(),
            flags: flags & !FRESH,
            sort,
            utc_offset,
            match_options,
            version,
        };
        // The list does not follow the index: its pages stay of the same version while files change elsewhere.
        if flags & FRESH != 0 || self.results.as_ref().is_none_or(|(old, _, _)| !old.same_search(&key)) {
            let domain = self
                .refinement(&query, flags, utc_offset, match_options, version, list.index.len())
                .unwrap_or_else(|| Arc::clone(&list.listed));
            let options = QueryOptions {
                match_case: flags & MATCH_CASE != 0,
                match_path: flags & MATCH_PATH != 0,
                whole_word: flags & WHOLE_WORD != 0,
                regex: flags & REGEX != 0,
                utc_offset: i64::from(utc_offset),
                zone: crate::http::zone(utc_offset),
                week_start: self.dates.map_or_else(week_start, |d| d.1),
                day_first: self.dates.map_or_else(day_first, |d| d.0),
                date_text: date_text(),
                content_type: content_type(),
                diacritics: match_options & OPT_DIACRITICS != 0,
                prefix: match_options & OPT_PREFIX != 0,
                suffix: match_options & OPT_SUFFIX != 0,
                ignore_punctuation: match_options & OPT_IGNORE_PUNCTUATION != 0,
                ignore_whitespace: match_options & OPT_IGNORE_WHITESPACE != 0,
                and_over_or: match_options & OPT_AND_OVER_OR != 0,
                operator_words: match_options & OPT_OPERATOR_WORDS != 0,
                wildcards_anywhere: match_options & OPT_WILDCARDS_ANYWHERE != 0,
                folder_totals: Some(Arc::clone(&list.totals)),
                file_list: Some(list.name.clone()),
                domain: Some(domain),
                props_from_disk: read_files,
                ..QueryOptions::default()
            };
            // With `filelist-properties`, what the list does not give is read from the listed files.
            let reader =
                read_files.then(|| LocalReader::for_list(&list.index, self.limits).unless(&self.stop));
            let content = reader.as_ref().map(|r| r as &dyn everywhere_core::content::ContentSource);
            let hits = match list.index.query_full(&query, &options, None, content) {
                Ok(hits) => hits,
                Err(error) => return Response::Error(error.0),
            };
            self.results = Some((key, hits, false));
            self.ordered = 0;
            self.searched = None;
        }
        if limit > 0 {
            let (_, hits, sorted) = self.results.as_mut().expect("results for this search");
            if !*sorted {
                if sort == SORT_NONE {
                    if flags & DESCENDING != 0 {
                        hits.reverse();
                    }
                } else if let Some(column) = SortKey::from_code(sort) {
                    let Some(then) =
                        self.then.iter().map(|&(k, d)| k.map(|k| (k, d))).collect::<Option<Vec<_>>>()
                    else {
                        return Response::Error("a file list does not sort by Windows properties".into());
                    };
                    if then.is_empty() {
                        list.index.sort_hits_mixed(
                            hits,
                            column,
                            flags & DESCENDING != 0,
                            &|_| None,
                            Some(&list.totals),
                            self.mix,
                        );
                    } else {
                        let mut keys = vec![(column, flags & DESCENDING != 0)];
                        keys.extend_from_slice(&then);
                        if let Err(key) =
                            list.index.sort_hits_multi(hits, &keys, self.mix, Some(&list.totals))
                        {
                            return Response::Error(format!("unsupported sort {}", key.code()));
                        }
                    }
                } else {
                    return Response::Error(format!("unknown sort {sort}"));
                }
                *sorted = true;
            }
        }
        let (held, hits, _) = self.results.as_ref().expect("results for this search");
        let version = held.version;
        let rows = hits
            .iter()
            .skip(offset as usize)
            .take(limit.min(MAX_ROWS) as usize)
            .map(|&id| Row {
                props: (read_files && flags & PROPS != 0)
                    .then(|| LocalReader::for_list(&list.index, self.limits).unless(&self.stop).props_now(id))
                    .flatten(),
                path: wire_path(&list.index, id),
                size: list.totals.at(id as usize),
                mtime: list.index.mtime(id),
                created: list.index.created(id),
                accessed: list.index.accessed(id),
                changed: list.index.changed(id),
                recent: 0,
                attrs: list.index.attributes(id),
                flags: list.index.flags(id),
            })
            .collect();
        Response::Results { total: hits.len() as u64, version, selection: Vec::new(), rows }
    }

    /// What the search `key` is made with on `snapshot`.
    fn query_options(&self, state: &FolderIndex, snapshot: &Snapshot, key: &SearchKey) -> QueryOptions {
        let &SearchKey { flags, utc_offset, match_options, .. } = key;
        QueryOptions {
            match_case: flags & MATCH_CASE != 0,
            match_path: flags & MATCH_PATH != 0,
            whole_word: flags & WHOLE_WORD != 0,
            regex: flags & REGEX != 0,
            utc_offset: i64::from(utc_offset),
            zone: crate::http::zone(utc_offset),
            week_start: self.dates.map_or_else(week_start, |d| d.1),
            day_first: self.dates.map_or_else(day_first, |d| d.0),
            date_text: date_text(),
            content_type: content_type(),
            diacritics: match_options & OPT_DIACRITICS != 0,
            prefix: match_options & OPT_PREFIX != 0,
            suffix: match_options & OPT_SUFFIX != 0,
            ignore_punctuation: match_options & OPT_IGNORE_PUNCTUATION != 0,
            ignore_whitespace: match_options & OPT_IGNORE_WHITESPACE != 0,
            and_over_or: match_options & OPT_AND_OVER_OR != 0,
            operator_words: match_options & OPT_OPERATOR_WORDS != 0,
            wildcards_anywhere: match_options & OPT_WILDCARDS_ANYWHERE != 0,
            folder_totals: Some(Arc::clone(&snapshot.totals)),
            runs: Some(state.runs_for(snapshot)),
            ..QueryOptions::default()
        }
    }

    /// `update` for a search and an order that look at each entry by itself (`Index::follows`, `Index::orders_by`), by
    /// looking at the entries that changed and no others, as the service on Linux does: on Windows something changes each
    /// second, and a new search of everything each time kept every processor busy. `None`, with the list as it was, when
    /// that is not enough.
    fn quick_update(
        &mut self,
        state: &FolderIndex,
        snapshot: &Snapshot,
        old: Searched,
        changed: &Changed,
    ) -> Option<Response> {
        /// With more than this a search is as quick; by path, where each comparison writes two paths, sooner.
        const FEW: usize = 4096;
        const FEW_BY_PATH: usize = 512;
        let index = snapshot.index.as_ref()?;
        let entries = index.len() as u32;
        let (key, ..) = self.results.as_ref()?;
        let by_runs = |key| matches!(key, SortKey::RunCount | SortKey::DateRun);
        let sort = SortKey::from_code(key.sort).filter(|&sort| index.orders_by(sort) || by_runs(sort))?;
        let touched = changed.modified.len() + changed.removed.len() + (entries - old.entries) as usize;
        let few = if sort == SortKey::Path { FEW_BY_PATH } else { FEW };
        if touched > few || !self.then.is_empty() || self.shaping.any() {
            return None;
        }
        let search = index.follows(&key.query, &self.query_options(state, snapshot, key), old.made)?;
        // The list in its whole order: the rows the window has keep theirs, and by name it does not change.
        self.order_to(state, usize::MAX);
        let (mix, runs) = (self.mix, state.runs_for(snapshot));
        let (key, hits, sorted) = self.results.as_mut()?;
        if !*sorted {
            return None;
        }
        let mut ids: Vec<u32> = changed.modified.iter().chain(&changed.removed).copied().collect();
        ids.extend(old.entries..entries);
        // What was opened since, and what took the place of something that had been.
        if !Arc::ptr_eq(&runs, &self.runs) {
            ids.extend(runs.iter().filter(|(id, run)| self.runs.get(id) != Some(run)).map(|(&id, _)| id));
            ids.extend(self.runs.keys().filter(|id| !runs.contains_key(id)));
        }
        if search.counts_children() {
            let around: Vec<u32> = ids.iter().filter_map(|&id| index.parent(id)).collect();
            ids.extend(around);
        }
        ids.sort_unstable();
        ids.dedup();
        // All of them go out of the list, and those the search finds now come in at their places.
        let totals: &everywhere_core::Sizes = &snapshot.totals;
        let descending = key.flags & DESCENDING != 0;
        let run = |id: u32| {
            let (count, last) = runs.get(&id).copied().unwrap_or_default();
            if sort == SortKey::RunCount { u64::from(count) } else { last as u64 }
        };
        let order = |a: u32, b: u32| {
            if !by_runs(sort) {
                return index.list_cmp((sort, descending, mix), totals, a, b);
            }
            let by_name = || index.list_cmp((SortKey::Name, false, false), totals, a, b);
            let order = run(a).cmp(&run(b)).then_with(by_name);
            if descending { order.reverse() } else { order }
        };
        let mut wanted = vec![false; index.len()];
        ids.iter().for_each(|&id| wanted[id as usize] = true);
        let places = hits.iter().enumerate().filter(|&(_, &id)| wanted[id as usize]);
        let out: Vec<u32> = places.map(|(at, _)| at as u32).collect();
        let gone: Vec<u32> = out.iter().map(|&at| hits[at as usize]).collect();
        take_out(hits, &out);
        let mut come = search.among(index, &ids, Beside { totals, visible: None, runs: &runs });
        come.sort_unstable_by(|&a, &b| order(a, b));
        let into = put_in(hits, &come, |a, b| order(a, b).is_lt());
        let diff = moved(&gone, &out, &come, &into);
        key.version = snapshot.version;
        let (total, props_wanted) = (hits.len() as u64, key.flags & PROPS != 0);
        self.runs = runs;
        self.searched = Some(Searched { version: snapshot.version, entries, ..old });
        let props = props_wanted.then(|| state.props_for(snapshot));
        Some(Response::Update {
            total,
            version: snapshot.version,
            removed: ranges_of(&diff.removed),
            inserted: ranges_of(&diff.inserted),
            updated: ranges_of(&diff.updated),
            rows: come.iter().map(|&id| wire_row(index, snapshot, props.as_deref(), id)).collect(),
        })
    }

    /// `Request::Update`: the last search again on the index as it is now, answered with what moved in its list.
    fn update(&mut self, state: &Arc<FolderIndex>) -> Response {
        if self.list.is_some() {
            return Response::Error("a file list does not change".into());
        }
        let (Some((_, hits, _)), Some(old)) = (self.results.as_ref(), self.searched) else {
            return Response::Error("no results".into());
        };
        let renumbered = || Response::Error("the index was read again; search again".into());
        let current = Arc::clone(&state.current.read().unwrap_or_else(|e| e.into_inner()));
        if current.scan != old.scan {
            return renumbered();
        }
        if current.version == old.version {
            return Response::Update {
                total: hits.len() as u64,
                version: old.version,
                removed: Vec::new(),
                inserted: Vec::new(),
                updated: Vec::new(),
                rows: Vec::new(),
            };
        }
        let changed = state.changes.lock().unwrap_or_else(|e| e.into_inner()).since(old.version);
        if let Some(update) = changed.and_then(|changed| self.quick_update(state, &current, old, &changed)) {
            return update;
        }
        let Some((key, ..)) = self.results.as_ref() else { return Response::Error("no results".into()) };
        drop(current);
        let search = |fresh: u8| Request::Search {
            query: key.query.clone(),
            flags: key.flags | fresh,
            sort: key.sort,
            utc_offset: key.utc_offset,
            offset: 0,
            limit: 0,
            match_options: key.match_options,
        };
        let (again, fresh) = (search(0), search(FRESH));
        let props_wanted = key.flags & PROPS != 0;
        // The old list in its whole order, on the index it was made on; then the same search on the index of now. The
        // kept selection stays as it is (finding it in the new list is the window's business: its rows move with it).
        self.order_all = true;
        let mut answer = self.answer(state, again);
        let before = self.results.as_ref().map(|(_, hits, _)| hits.clone()).unwrap_or_default();
        if matches!(answer, Response::Results { .. }) {
            let selected = std::mem::take(&mut self.selected);
            answer = self.answer(state, fresh);
            self.selected = selected;
        }
        self.order_all = false;
        let Response::Results { total, version, .. } = answer else { return answer };
        // Another scan meanwhile numbered the entries anew.
        if self.searched.is_none_or(|new| new.scan != old.scan) {
            return renumbered();
        }
        let (Some((_, after, _)), Some(new)) = (self.results.as_ref(), self.listed(state)) else {
            return renumbered();
        };
        let Some(new_index) = new.index.as_ref() else { return Response::Error("no results".into()) };
        // An entry in both lists that changed since the old one: its row is sent again.
        let Some(changed) = state.changes.lock().unwrap_or_else(|e| e.into_inner()).since(old.version) else {
            return Response::Error("too many changes; search again".into());
        };
        let differs = |id: u32| changed.modified.binary_search(&id).is_ok();
        let diff = list_diff(&before, after, new_index.len(), &differs);
        if diff.inserted.len() + diff.updated.len() > MAX_ROWS as usize {
            return Response::Error("too many rows changed; search again".into());
        }
        let props = props_wanted.then(|| state.props_for(&new));
        let mut positions: Vec<u32> = diff.inserted.iter().chain(&diff.updated).copied().collect();
        positions.sort_unstable();
        let rows = positions
            .iter()
            .map(|&j| wire_row(new_index, &new, props.as_deref(), after[j as usize]))
            .collect();
        Response::Update {
            total,
            version,
            removed: ranges_of(&diff.removed),
            inserted: ranges_of(&diff.inserted),
            updated: ranges_of(&diff.updated),
            rows,
        }
    }

    /// The index the numbers in the last search's list (not one of a file list) are of: as it is now, or for a short time
    /// after a scan the one from before.
    fn listed(&self, state: &FolderIndex) -> Option<Arc<Snapshot>> {
        let searched = self.searched.filter(|_| self.list.is_none())?;
        let current = Arc::clone(&state.current.read().unwrap_or_else(|e| e.into_inner()));
        if current.scan == searched.scan {
            return current.index.is_some().then_some(current);
        }
        let replaced = state.replaced.lock().unwrap_or_else(|e| e.into_inner());
        replaced.as_ref().filter(|(_, old)| old.scan == searched.scan).map(|(_, old)| Arc::clone(old))
    }

    fn answer(&mut self, state: &Arc<FolderIndex>, request: Request) -> Response {
        // A cancel is for what was under way when it came.
        self.stop.asked.store(false, Ordering::Release);
        self.stop.enter(PHASE_QUERYING, 0);
        if !self.known {
            self.known = true;
            let mut connections = state.connections.lock().unwrap_or_else(|e| e.into_inner());
            connections.retain(|other| other.strong_count() > 0);
            connections.push(Arc::downgrade(&self.stop));
        }
        let snapshot = Arc::clone(&state.current.read().unwrap_or_else(|e| e.into_inner()));
        let version = snapshot.version;
        let index = snapshot.index.as_ref();
        let (request, then) = match request.with_sort_terms() {
            Ok(found) => found,
            Err(why) => return Response::Error(why),
        };
        match request {
            // Its own keys order this search; without any, those of the connection do again.
            Request::Search { .. } => {
                let own = self.own_then.take().unwrap_or_else(|| self.then.clone());
                let mut keys = own.clone();
                if !then.is_empty() {
                    keys = then.into_iter().map(|(key, descending)| (Some(key), descending)).collect();
                    self.own_then = Some(own);
                }
                if keys != self.then {
                    self.then = keys;
                    self.results = None;
                }
            }
            Request::SortOptions { .. } => self.own_then = None,
            _ => {}
        }
        match request {
            Request::FileList { step, data } => match step {
                0 => {
                    self.building = Some((String::from_utf8_lossy(&data).into_owned(), Vec::new()));
                    self.list = None;
                    self.results = None;
                    Response::Done
                }
                1 => {
                    let Some((_, text)) = self.building.as_mut() else {
                        return Response::Error("the file list was not started".into());
                    };
                    if text.len() + data.len() > filelist::MAX_BYTES {
                        self.building = None;
                        return Response::Error("the file list is too large".into());
                    }
                    text.extend_from_slice(&data);
                    Response::Done
                }
                2 => {
                    let Some((name, text)) = self.building.take() else {
                        return Response::Error("the file list was not started".into());
                    };
                    match filelist::parse(&name, &text) {
                        Ok(list) => {
                            self.list = Some(Arc::new(list));
                            self.results = None;
                            Response::Done
                        }
                        Err(error) => Response::Error(error),
                    }
                }
                3 => {
                    self.list = None;
                    self.results = None;
                    Response::Done
                }
                _ => Response::Error("unknown file list step".into()),
            },
            Request::Progress { name } => {
                self.stop.progress.store(true, Ordering::Release);
                self.stop.name.store(name, Ordering::Release);
                Response::Done
            }
            Request::Cancel { name } => {
                let connections = state.connections.lock().unwrap_or_else(|e| e.into_inner());
                for stop in connections.iter().filter_map(std::sync::Weak::upgrade) {
                    if name == 0 || stop.name.load(Ordering::Acquire) == name {
                        stop.asked.store(true, Ordering::Release);
                    }
                }
                Response::Done
            }
            Request::Selection { ranges } => {
                self.order_to(state, ranges.iter().map(|r| r.1 as usize + 1).max().unwrap_or(0));
                self.selected.clear();
                // Positions in the last search's list, which must still be of this index for its numbers to mean anything.
                // In a file list the numbers are the list's own, not the folder index's.
                if let (Some((_, hits, _)), Some(searched), None) =
                    (&self.results, &self.listed(state), &self.list)
                    && let Some(index) = searched.index.as_ref()
                    && !hits.is_empty()
                {
                    for (first, last) in ranges {
                        let end = (last as usize).min(hits.len() - 1);
                        if (first as usize) <= end {
                            self.selected.par_extend(
                                hits[first as usize..=end].par_iter().map(|&id| (id, index.lookup_path(id))),
                            );
                        }
                    }
                    self.selected_scan = searched.scan;
                }
                Response::Done
            }
            Request::Status => Response::Status {
                entries: index.map_or(0, |index| index.live_len() as u64),
                batches: version,
            },
            Request::Rescan => state.rescan(),
            // What is kept in memory is written out now (Everything_SaveDB): the properties and the journal. The index
            // is written after each scan and the run history at each change.
            Request::FlushState => {
                state.save_properties();
                state.save_journal();
                #[cfg(windows)]
                state.save_index();
                Response::Done
            }
            Request::SortOptions { mix, then } => {
                let Some(keys) = then
                    .into_iter()
                    .take(MAX_THEN_KEYS)
                    .map(|(code, descending)| match code {
                        SORT_PROPERTY => Some((None, descending)),
                        code => SortKey::from_code(code).map(|key| (Some(key), descending)),
                    })
                    .collect::<Option<Vec<_>>>()
                else {
                    return Response::Error("unknown sort column".into());
                };
                if self.then != keys || self.mix != mix {
                    self.results = None;
                    self.then = keys;
                    self.mix = mix;
                }
                Response::Done
            }
            Request::Search { query, flags, sort, utc_offset, offset, limit, match_options } => {
                if let Some(list) = self.list.clone() {
                    return self.search_list(
                        &list,
                        state.list_props.load(Ordering::Relaxed),
                        query,
                        flags,
                        sort,
                        utc_offset,
                        offset,
                        limit,
                        match_options,
                        version,
                    );
                }
                if let Some(error) = &snapshot.error {
                    return Response::Error(error.clone());
                }
                let key =
                    SearchKey { query, flags: flags & !FRESH, sort, utc_offset, match_options, version };
                // A page of the list the window holds stays on that list, even when a file changed
                // elsewhere and made a new index snapshot. Replacing it here would clear the
                // selection and make the positions the window sends next mean other files.
                let same = flags & FRESH == 0
                    && self.results.as_ref().is_some_and(|(old, _, _)| old.same_search(&key));
                let held = self.searched.filter(|_| same).zip(self.listed(state));
                let reuse = held.is_some();
                let (snapshot, version) =
                    held.map_or((snapshot, version), |(searched, index)| (index, searched.version));
                let index = snapshot.index.as_ref();
                if let Some(index) = index {
                    let mut fresh = false;
                    if flags & FRESH != 0 || !reuse {
                        // A new list keeps the selection only when asked to (a refresh); another search starts without one.
                        if flags & KEEP_SELECTION == 0 {
                            self.selected.clear();
                        }
                        fresh = true;
                    }
                    if fresh && self.has_in_other_order(state, &snapshot, &key) {
                        let (old, hits, sorted) = self.results.as_mut().expect("the last list");
                        let column = SortKey::from_code(sort);
                        let whole = column.is_some_and(|column| index.orders_by(column));
                        if *sorted && whole && old.sort == sort {
                            hits.reverse(); // the other way round
                        } else {
                            // What the order leaves to chance is as a search would have it.
                            if !whole {
                                hits.par_sort_unstable();
                            }
                            *sorted = false;
                            self.ordered = 0;
                        }
                        *old = key;
                    } else if fresh {
                        let domain = self.refinement(
                            &key.query,
                            flags,
                            utc_offset,
                            match_options,
                            version,
                            index.len(),
                        );
                        let mut options =
                            QueryOptions { domain, ..self.query_options(state, &snapshot, &key) };
                        // Properties are read in the background; those this search asks about and that are not read yet
                        // are read first, and file contents when it comes to them.
                        if let Ok(Some(ids)) = index.property_candidates(&key.query, &options)
                            && state.read_properties_for(&snapshot, ids, &self.stop)
                        {
                            options.domain = None;
                        }
                        let props = state.props_for(&snapshot);
                        let reader = LocalReader::new(index, self.limits).unless(&self.stop);
                        let made = std::time::SystemTime::now()
                            .duration_since(std::time::UNIX_EPOCH)
                            .map_or(0, |d| d.as_secs() as i64);
                        let hits = match index.query_full(&key.query, &options, Some(&*props), Some(&reader))
                        {
                            Ok(hits) => hits,
                            Err(error) => return Response::Error(error.0),
                        };
                        drop(props);
                        self.shaping = result_options(&key.query, &options).unwrap_or_default();
                        self.results = Some((key, hits, false));
                        self.ordered = 0;
                        self.runs = state.runs_for(&snapshot);
                        self.searched = Some(Searched {
                            version: snapshot.version,
                            scan: snapshot.scan,
                            entries: index.len() as u32,
                            made,
                        });
                    }
                    // Where the kept selection is needs the whole list in order, not only the page asked for; so do
                    // `count:` (the first so many) and the `folders-first:` functions (folders before or after the rest).
                    let locate = fresh && !self.selected.is_empty();
                    let shape = self.shaping.any();
                    if limit > 0 || locate || self.order_all || shape {
                        let descending = flags & DESCENDING != 0;
                        let (_, hits, sorted) = self.results.as_mut().expect("results for this search");
                        let need = if locate || self.order_all || shape {
                            usize::MAX
                        } else {
                            (offset as usize).saturating_add(limit.min(MAX_ROWS) as usize)
                        };
                        // Ordered again only further than before: ordering a shorter prefix after a longer one
                        // reshuffled the rows past it, which the window had already shown (and may have selected).
                        if !*sorted && need > self.ordered {
                            self.stop.enter(PHASE_SORTING, 0);
                            let complete = if sort == SORT_NONE {
                                if descending {
                                    hits.reverse();
                                }
                                true
                            } else if (sort == SORT_PROPERTY && !self.then.is_empty())
                                || self.then.iter().any(|(k, _)| k.is_none())
                            {
                                // Windows properties among several keys, each asked of the shell once per hit.
                                let mut keys = vec![(SortKey::from_code(sort), descending)];
                                keys.extend_from_slice(&self.then);
                                let reader = LocalReader::new(index, self.limits).unless(&self.stop);
                                let names: Vec<&str> = keys
                                    .iter()
                                    .enumerate()
                                    .filter(|(_, (k, _))| k.is_none())
                                    .map(|(n, _)| self.sort_property.get(n).map_or("", String::as_str))
                                    .collect();
                                self.stop.enter(PHASE_SORTING, (hits.len() * names.len()) as u64);
                                let reader = &reader;
                                let values: Vec<Box<dyn Fn(u32) -> Option<PropertyOrder> + Sync + '_>> =
                                    names
                                        .iter()
                                        .map(|&name| {
                                            Box::new(move |id: u32| {
                                                reader.step();
                                                property_order(reader.shell(id, name, true))
                                            })
                                                as Box<dyn Fn(u32) -> Option<PropertyOrder> + Sync>
                                        })
                                        .collect();
                                let values: Vec<&(dyn Fn(u32) -> Option<PropertyOrder> + Sync)> =
                                    values.iter().map(|v| &**v).collect();
                                if let Err(key) = index.sort_hits_multi_values(
                                    hits,
                                    &keys,
                                    &values,
                                    self.mix,
                                    Some(&snapshot.totals),
                                ) {
                                    return Response::Error(format!("unsupported sort {}", key.code()));
                                }
                                if let Some(why) = reader.stopped() {
                                    return Response::Error(why);
                                }
                                true
                            } else if sort == SORT_PROPERTY {
                                // A Windows property, asked of the shell once per hit within the read limits.
                                let reader = LocalReader::new(index, self.limits).unless(&self.stop);
                                let name = self.sort_property.first().map_or("", String::as_str);
                                self.stop.enter(PHASE_SORTING, hits.len() as u64);
                                let value = |id: u32| {
                                    reader.step();
                                    property_order(reader.shell(id, name, true))
                                };
                                index.sort_hits_by_key(hits, &value, descending, Some(&snapshot.totals));
                                if let Some(why) = reader.stopped() {
                                    return Response::Error(why);
                                }
                                true
                            } else if let Some(column) = SortKey::from_code(sort)
                                && matches!(column, SortKey::RunCount | SortKey::DateRun)
                            {
                                // The run history's numbers, looked up once per hit.
                                let runs = state.runs_for(&snapshot);
                                let value = |id: u32| {
                                    runs.get(&id)
                                        .map(|r| {
                                            if column == SortKey::RunCount {
                                                u64::from(r.0)
                                            } else {
                                                r.1 as u64
                                            }
                                        })
                                        .unwrap_or(0)
                                };
                                index.sort_hits_by_value(hits, &value, descending, Some(&snapshot.totals));
                                true
                            } else if let Some(column) = SortKey::from_code(sort)
                                && matches!(
                                    column,
                                    SortKey::SizeOnDisk
                                        | SortKey::FileId
                                        | SortKey::ParentFileId
                                        | SortKey::HardLinkCount
                                )
                            {
                                // Numbers the file system gives: looked up once per hit, within the read limits.
                                let reader = LocalReader::new(index, self.limits).unless(&self.stop);
                                self.stop.enter(PHASE_SORTING, hits.len() as u64);
                                let value = |id: u32| {
                                    reader.step();
                                    match column {
                                        SortKey::FileId => reader.file_id(id),
                                        SortKey::ParentFileId => reader.parent_file_id(id),
                                        _ if index.is_dir(id) => None,
                                        SortKey::SizeOnDisk => reader.disk_size(id),
                                        _ => reader.hard_links(id),
                                    }
                                    .unwrap_or(0)
                                };
                                index.sort_hits_by_value(hits, &value, descending, Some(&snapshot.totals));
                                if let Some(why) = reader.stopped() {
                                    return Response::Error(why);
                                }
                                true
                            } else if let Some(column) = SortKey::from_code(sort) {
                                if self.then.is_empty() {
                                    if column == SortKey::Name {
                                        snapshot.names(index).sort_top(
                                            index,
                                            hits,
                                            descending,
                                            self.mix,
                                            Some(need),
                                        )
                                    } else if column == SortKey::Path {
                                        snapshot.names(index).sort_by_path(index, hits, descending, self.mix);
                                        true
                                    } else if state
                                        .order_by(&snapshot, index, column, descending, self.mix, hits)
                                    {
                                        // The ordering kept for broad searches: the chosen fast sorts are ready before
                                        // anybody asks (`prepare_fast_sorts`), the others from the first time on.
                                        true
                                    } else if state
                                        .prop_fast_sort(&snapshot, column, descending, self.mix, hits)
                                    {
                                        // A property's fast sort: its order kept ready (Options > Properties).
                                        true
                                    } else {
                                        // A property sort orders by what the property reader found.
                                        let props = state.props_for(&snapshot);
                                        index.sort_hits_mixed(
                                            hits,
                                            column,
                                            descending,
                                            &|id| props.get(id),
                                            Some(&snapshot.totals),
                                            self.mix,
                                        );
                                        true
                                    }
                                } else {
                                    let mut keys = vec![(column, descending)];
                                    keys.extend(self.then.iter().filter_map(|&(k, d)| k.map(|k| (k, d))));
                                    if let Err(key) =
                                        index.sort_hits_multi(hits, &keys, self.mix, Some(&snapshot.totals))
                                    {
                                        return Response::Error(format!("unsupported sort {}", key.code()));
                                    }
                                    true
                                }
                            } else {
                                return Response::Error(format!("unknown sort {sort}"));
                            };
                            if complete && shape {
                                if let Some(folders) = self.shaping.folders {
                                    index.place_folders(hits, folders.first(descending));
                                }
                                if let Some(count) = self.shaping.count {
                                    hits.truncate(count);
                                }
                            }
                            *sorted = complete;
                            self.ordered = need;
                        }
                    }
                    let hits = &self.results.as_ref().expect("results for this search").1;
                    // The kept selection's places in the new list, as ranges of positions (as the service answers).
                    let selection =
                        if locate { self.places_of_selected(index, snapshot.scan, hits) } else { Vec::new() };
                    // The properties of each row, when the window shows a property column (`PROPS`).
                    let props = (flags & PROPS != 0).then(|| state.props_for(&snapshot));
                    let mut budget = MAX_RESPONSE - 128;
                    let mut rows: Vec<Row> = hits
                        .iter()
                        .skip(offset as usize)
                        .take(limit.min(MAX_ROWS) as usize)
                        .map_while(|&id| {
                            let row = wire_row(index, &snapshot, props.as_deref(), id);
                            budget = budget.checked_sub(row.path.len() + 80)?;
                            Some(row)
                        })
                        .collect();
                    // With only some properties kept, the others of the rows shown are read from their files.
                    if let Some(store) = props
                        && state.prop_rules.read().unwrap_or_else(|e| e.into_inner()).0.indexed.is_some()
                    {
                        let ids: Vec<u32> =
                            hits.iter().skip(offset as usize).take(rows.len()).copied().collect();
                        let stored: Vec<Option<everywhere_core::props::Props>> =
                            ids.iter().map(|&id| store.get(id).map(|p| p.to_props())).collect();
                        drop(store);
                        for ((row, &id), stored) in rows.iter_mut().zip(&ids).zip(&stored) {
                            row.props =
                                state.props_on_demand(index, id, stored.as_ref()).filter(|p| !p.is_empty());
                        }
                    }
                    Response::Results { total: hits.len() as u64, version, selection, rows }
                } else {
                    Response::Results { total: 0, version, selection: Vec::new(), rows: Vec::new() }
                }
            }
            // The entries at these positions of the last search were opened from the program.
            Request::Ran { ranges } => {
                self.order_to(state, ranges.iter().map(|r| r.1 as usize + 1).max().unwrap_or(0));
                let (Some((_, hits, _)), Some(searched)) = (&self.results, &self.listed(state)) else {
                    return Response::Error("no results".into());
                };
                let Some(index) = searched.index.as_ref() else {
                    return Response::Error("no results".into());
                };
                let mut book = state.runs.lock().unwrap_or_else(|e| e.into_inner());
                let mut left = 10_000usize;
                for (first, last) in ranges {
                    for position in (first as usize)..=(last as usize).min(hits.len().saturating_sub(1)) {
                        if left == 0 || hits.is_empty() {
                            break;
                        }
                        left -= 1;
                        book.note(&index.path_bytes(hits[position]));
                    }
                }
                book.changed();
                Response::Done
            }
            Request::ImportRuns { items } => {
                state.runs.lock().unwrap_or_else(|e| e.into_inner()).import(items);
                Response::Done
            }
            Request::SetRunCount { path, count } => {
                state.runs.lock().unwrap_or_else(|e| e.into_inner()).set(&path, count);
                Response::Done
            }
            Request::Runs { offset, limit } => {
                let (total, mut entries) =
                    state.runs.lock().unwrap_or_else(|e| e.into_inner()).page(offset, limit);
                if let Some(index) = snapshot.index.as_ref() {
                    let paths: Vec<&[u8]> = entries.iter().map(|e| e.path.as_slice()).collect();
                    let found = index.find_paths(&paths);
                    entries.iter_mut().zip(found).for_each(|(e, found)| e.found = found.is_some());
                }
                Response::Runs { total, entries }
            }
            Request::SetRunRetention { days } => {
                if days > 36_500 {
                    return Response::Error("retention exceeds 36500 days".into());
                }
                state.runs.lock().unwrap_or_else(|e| e.into_inner()).set_retention(days);
                Response::Done
            }
            Request::Update => self.update(state),
            // This backend runs as the caller, whose locale it asks at each search, unless told (its own servers do).
            Request::Hint { query } => Request::answer_hint(&query),
            Request::Dates { day_first, week_start } => {
                self.dates = Some((day_first, week_start));
                self.results = None;
                Response::Done
            }
            Request::SortProperty { name } => {
                let names: Vec<String> = name.split('\n').map(str::to_owned).collect();
                if self.sort_property != names {
                    self.results = None;
                    self.sort_property = names;
                }
                Response::Done
            }
            Request::PropertyValues { name, offset, limit } => {
                let limit = limit.min(MAX_HASH_ROWS);
                self.order_to(state, (offset as usize).saturating_add(limit as usize));
                let listed = self.listed(state);
                let same = listed.is_some();
                let snapshot = listed.unwrap_or(snapshot);
                let (Some((key, hits, _)), Some(index)) = (&self.results, snapshot.index.as_ref()) else {
                    return Response::Error("no results".into());
                };
                if !same && key.version != snapshot.version {
                    return Response::Error("the results changed; search again".into());
                }
                let reader = LocalReader::new(index, self.limits).unless(&self.stop);
                let rows = hits.iter().skip(offset as usize).take(limit as usize);
                let cells = self.hashes.cells(
                    &name,
                    (offset, limit),
                    rows.map(|&id| (id, index.path_bytes(id))),
                    |id| property_cell(reader.shell(id, &name, true)),
                    || reader.stopped().is_some(),
                );
                if let Some(cancelled) = reader.cancelled() {
                    return cancelled;
                }
                match cells {
                    Some(cells) => Response::Hashes(cells),
                    None => Response::Error(NOT_ALL_READ.into()),
                }
            }
            Request::Journal { action, query, before, after, limit } => {
                let wanted = query.to_lowercase();
                let limit = limit.min(MAX_JOURNAL_ROWS) as usize;
                let journal = state.journal.lock().unwrap_or_else(|e| e.into_inner());
                let out = journal
                    .entries
                    .iter()
                    .rev()
                    .filter(|entry| {
                        (before == 0 || entry.id < before)
                            && entry.id > after
                            && (action == 0 || entry.action == action)
                            && (wanted.is_empty()
                                || String::from_utf8_lossy(&entry.path).to_lowercase().contains(&wanted))
                    })
                    .take(limit)
                    .cloned()
                    .collect();
                Response::Journal(out)
            }
            Request::Limits { budget_mb, seconds, file_mb, pattern_mb } => {
                self.limits = Limits::asked(budget_mb, seconds, file_mb, pattern_mb);
                Response::Done
            }
            // Numbers and hashes for the rows of the last search: run counts and dates from the history, hashes read
            // from the files (within the read limits).
            Request::Hashes { algo, offset, limit } if algo != TOTAL_SIZE => {
                self.order_to(state, offset as usize + limit.min(MAX_HASH_ROWS) as usize);
                // The rows are entries of the snapshot the search ran on, which is kept: a file changed elsewhere
                // since (all the time on a whole drive) does not make them mean other files.
                let listed = self.listed(state);
                let same = listed.is_some();
                let snapshot = listed.unwrap_or(snapshot);
                let (Some((key, hits, _)), Some(index)) = (&self.results, snapshot.index.as_ref()) else {
                    return Response::Error("no results".into());
                };
                if !same && key.version != snapshot.version {
                    return Response::Error("the results changed; search again".into());
                }
                let rows = hits.iter().skip(offset as usize).take(limit.min(MAX_HASH_ROWS) as usize);
                let answer: Vec<Vec<u8>> = match algo {
                    RUN_COUNT | DATE_RUN => {
                        let runs = state.runs_for(&snapshot);
                        rows.map(|id| {
                            runs.get(id)
                                .map(|r| if algo == RUN_COUNT { u64::from(r.0) } else { r.1 as u64 })
                                .map_or_else(Vec::new, |n| n.to_le_bytes().to_vec())
                        })
                        .collect()
                    }
                    DISK_SIZE | FILE_ID | PARENT_FILE_ID | HARD_LINKS => {
                        // A folder has a file number but no size on disk or link count of the kind a file has.
                        let reader = LocalReader::new(index, self.limits).unless(&self.stop);
                        let (mut out, mut unread, mut found) = (Vec::new(), 0, 0u64);
                        for &id in rows {
                            let known = (algo, index.path_bytes(id));
                            if let Some(number) = self.hashes.numbers.get(&known) {
                                out.push(number.clone());
                                continue;
                            }
                            if reader.stopped().is_some() {
                                unread += 1;
                                out.push(Vec::new());
                                continue;
                            }
                            let number = match algo {
                                FILE_ID => reader.file_id(id),
                                PARENT_FILE_ID => reader.parent_file_id(id),
                                _ if index.is_dir(id) => None,
                                DISK_SIZE => reader.disk_size(id),
                                _ => reader.hard_links(id),
                            }
                            .map_or_else(Vec::new, |n| n.to_le_bytes().to_vec());
                            if number.is_empty() && reader.stopped().is_some() {
                                unread += 1;
                            } else if self.hashes.numbers.len() < KeptHashes::MOST {
                                found += 1;
                                self.hashes.numbers.insert(known, number.clone());
                            }
                            out.push(number);
                        }
                        if let Some(cancelled) = reader.cancelled() {
                            return cancelled;
                        }
                        let request = (algo, offset, limit);
                        if unread > 0 && self.hashes.unread.gets_further(request, (unread, 0), found > 0) {
                            return Response::Error(NOT_ALL_READ.into());
                        }
                        self.hashes.unread.remove(&request);
                        self.hashes.numbers.retain(|(which, _), _| *which != algo);
                        out
                    }
                    _ => {
                        let request = (algo, offset, limit);
                        let Some(algo) = Algo::from_code(algo) else {
                            return Response::Error(format!("unknown hash {algo}"));
                        };
                        let reader = LocalReader::new(index, self.limits).unless(&self.stop);
                        let asked: Vec<u32> = rows.copied().collect();
                        // The small ones first: one that takes longer than there is time must not keep the others from being read.
                        let mut turns: Vec<usize> = (0..asked.len()).collect();
                        turns.sort_by_key(|&at| index.size(asked[at]));
                        let mut out = vec![Vec::new(); asked.len()];
                        let (mut unread, mut stopped_at, mut began) = (0, 0, false);
                        for at in turns.into_iter().filter(|&at| !index.is_dir(asked[at])) {
                            match reader.digests_in_parts(asked[at], &mut self.hashes) {
                                Ok(found) => {
                                    began = began || found.is_some();
                                    out[at] = found.map_or_else(Vec::new, |d| d.get(algo).to_vec());
                                }
                                Err(read) => {
                                    unread += 1;
                                    stopped_at = stopped_at.max(read);
                                }
                            }
                        }
                        if let Some(cancelled) = reader.cancelled() {
                            return cancelled;
                        }
                        began = began || stopped_at > 0;
                        if unread > 0 && self.hashes.unread.gets_further(request, (unread, stopped_at), began)
                        {
                            return Response::Error(NOT_ALL_READ.into());
                        }
                        self.hashes.unread.remove(&request);
                        out
                    }
                };
                Response::Hashes(answer)
            }
            Request::Hashes { algo: TOTAL_SIZE, offset, limit } => {
                // All of it is the same in any order.
                let whole = offset == 0 && self.results.as_ref().is_some_and(|r| limit as usize >= r.1.len());
                if !whole {
                    self.order_to(state, (offset as usize).saturating_add(limit as usize));
                }
                let listed = self.listed(state);
                let same = listed.is_some();
                let snapshot = listed.unwrap_or(snapshot);
                let sum = match (&self.results, snapshot.index.as_ref()) {
                    (Some((key, hits, sorted)), Some(index))
                        if (same || key.version == snapshot.version)
                            && (whole || *sorted || self.ordered > 0) =>
                    {
                        hits.iter()
                            .skip(offset as usize)
                            .take(limit as usize)
                            .filter(|&&id| !index.is_dir(id))
                            .fold(0u64, |sum, &id| sum.saturating_add(index.size(id)))
                    }
                    _ => 0,
                };
                Response::Hashes(vec![sum.to_le_bytes().to_vec()])
            }
            // Here the window names a shown path the file system says is gone. The service leaves out of the journal
            // what happens in a folder the user cannot list (a package removed from WindowsApps), so such an entry can
            // outlive its file. It is removed when the system agrees it is not there.
            #[cfg(windows)]
            Request::RescanMount { mount_point } => {
                let path = PathBuf::from(String::from_utf8_lossy(&mount_point).into_owned());
                if let Some(answer) = state.rescan_now(&path) {
                    return answer;
                }
                let gone = std::fs::symlink_metadata(&path).is_err_and(|error| {
                    matches!(error.raw_os_error(), Some(2 | 3)) // file or path not found
                });
                if gone && path.is_absolute() {
                    let key: Vec<u8> =
                        mount_point.iter().map(|&byte| if byte == b'\\' { b'/' } else { byte }).collect();
                    state.apply_live(vec![Change::Remove { path: key }]);
                }
                Response::Done
            }
            _ => Response::Error("This request is unavailable in standalone folder search".into()),
        }
    }
}

/// The path a change is about.
/// The renames and moves of one batch of changes (`FolderIndex::moves_in`).
#[derive(Default)]
struct Moves {
    /// New path to old path.
    by_new: std::collections::HashMap<Vec<u8>, Vec<u8>>,
    olds: std::collections::HashSet<Vec<u8>>,
    /// Old paths removed in an earlier batch (journaled as deleted then).
    earlier: std::collections::HashSet<Vec<u8>>,
    /// Folders among them, (old, new): what is inside came along and is not journaled item by item.
    folders: Vec<(Vec<u8>, Vec<u8>)>,
}

impl Moves {
    fn under(path: &[u8], folder: &[u8]) -> bool {
        path.len() > folder.len() && path.starts_with(folder) && path[folder.len()] == b'/'
    }

    /// Renamed when it stayed in its folder, moved when it went to another.
    fn action(old: &[u8], new: &[u8]) -> u8 {
        let parent = |p: &[u8]| p.iter().rposition(|&b| b == b'/').unwrap_or(0);
        if old[..parent(old)].eq_ignore_ascii_case(&new[..parent(new)]) {
            JOURNAL_RENAMED
        } else {
            JOURNAL_MOVED
        }
    }

    fn inside_new(&self, path: &[u8]) -> bool {
        self.folders.iter().any(|(_, new)| Self::under(path, new))
    }

    fn covers_old(&self, path: &[u8]) -> bool {
        self.olds.contains(path) || self.folders.iter().any(|(old, _)| Self::under(path, old))
    }
}

fn change_path(change: &Change) -> &[u8] {
    match change {
        Change::Upsert { path, .. } | Change::Remove { path } | Change::Dates { path, .. } => path,
    }
}

/// A test-only check of the refinement rule.
#[cfg(test)]
mod refinement_tests {
    use super::refinement_domain;

    #[test]
    fn a_refinement_domain_contains_only_the_old_hits() {
        let domain = refinement_domain("regex:.*", "regex:.* ext:jpg", &[1, 4], 6).unwrap();
        assert_eq!(&*domain, &[false, true, false, false, true, false]);
        assert!(refinement_domain("big", "audio: big", &[2], 3).is_some());
        assert!(refinement_domain("big", "big | small", &[2], 3).is_none());
        assert!(refinement_domain("big", "small big", &[2], 3).is_some());
        assert!(refinement_domain("", "big", &[2], 3).is_none());
        assert!(refinement_domain("big", "big OR small", &[2], 3).is_none());
        assert!(refinement_domain("big count:5", "big count:5 ext:jpg", &[2], 3).is_none());
    }

    #[test]
    fn a_narrower_filter_searches_only_the_first_filters_hits() {
        // The window sends "<filter> <search>": switching to a filter that adds terms to the first one is a refinement.
        let domain =
            refinement_domain("ext:jpg;png photo", "ext:jpg;png size:>1mb photo", &[0, 3], 5).unwrap();
        assert_eq!(&*domain, &[true, false, false, true, false]);
        assert!(refinement_domain("audio: song", "audio: !ext:wav song", &[1], 3).is_some());
        // A different filter, or one that is wider, is a fresh search.
        assert!(refinement_domain("ext:jpg photo", "ext:png photo", &[1], 3).is_none());
        assert!(refinement_domain("ext:jpg photo", "ext:jpg | ext:png photo", &[1], 3).is_none());
        assert!(refinement_domain("<a | b> photo", "<a | b> c photo", &[1], 3).is_none());
        assert!(refinement_domain("a b", "a OR c b", &[1], 3).is_none());
        assert!(refinement_domain("\"a b\" c", "\"a x b\" c", &[1], 3).is_none());
        assert!(refinement_domain("ab c", "a x b c", &[1], 3).is_none());
    }
}

fn wire_path(index: &Index, id: u32) -> Vec<u8> {
    let path = index.path_bytes(id);
    #[cfg(windows)]
    let path = path
        .into_iter()
        .map(|byte| if byte == std::path::MAIN_SEPARATOR as u8 { b'/' } else { byte })
        .collect();
    path
}

/// Ends what tells the client how far its request is.
struct Finished<'a>(&'a AtomicBool, &'a std::thread::Thread);

impl Drop for Finished<'_> {
    fn drop(&mut self) {
        self.0.store(true, Ordering::Release);
        self.1.unpark();
    }
}

fn serve(state: &Arc<FolderIndex>, mut input: impl Read, mut output: impl Write + Send) -> io::Result<()> {
    let mut session = Session::default();
    while let Some(frame) = read_frame(&mut input, MAX_REQUEST)? {
        let response = match Request::decode(&frame) {
            Some(request)
                if session.stop.progress.load(Ordering::Acquire)
                    && matches!(
                        request,
                        Request::Search { .. }
                            | Request::Update
                            | Request::Hashes { .. }
                            | Request::PropertyValues { .. }
                    ) =>
            {
                let (stop, finished) = (Arc::clone(&session.stop), AtomicBool::new(false));
                std::thread::scope(|scope| {
                    let teller = scope.spawn(|| stop.tell(&mut output, &finished));
                    // Also when the answer panics, or the scope would wait for ever.
                    let _over = Finished(&finished, teller.thread());
                    session.answer(state, request)
                })
            }
            Some(request) => {
                // While the first scan reads the drives, a client that asked for progress is told so with each look at the
                // status, as the Linux service tells it.
                if request == Request::Status
                    && session.stop.progress.load(Ordering::Acquire)
                    && let Some((done, total)) = *state.drives_read.lock().unwrap_or_else(|e| e.into_inner())
                {
                    let frame =
                        Response::Progress { done: done as u64, total: total as u64, phase: PHASE_READING };
                    write_frame(&mut output, &frame.encode())?;
                }
                session.answer(state, request)
            }
            None => Response::Error("invalid request".into()),
        };
        write_frame(&mut output, &response.encode())?;
        output.flush()?;
    }
    Ok(())
}

/// The HTTP page and the ETP server, when the config file asks for them, answering from this index as
/// the window does. Returns what kept either from starting.
pub(crate) fn start_servers(state: &Arc<FolderIndex>, config: &str) -> Vec<String> {
    use crate::{etp, http};
    // A session per connection, as the window's own connection has, so the pages of a list come from it.
    let answer: Arc<http::Sessions> = {
        let state = Arc::clone(state);
        Arc::new(move || {
            let (state, mut session) = (Arc::clone(&state), Session::default());
            Box::new(move |request| session.answer(&state, request))
        })
    };
    let mut problems = Vec::new();
    match http::HttpConfig::parse(config) {
        Ok(Some(c)) => match http::listen("HTTP", c.bind, c.port) {
            Ok(listener) => http::serve(Arc::clone(&answer), listener, c),
            Err(why) => problems.push(why),
        },
        Ok(None) => {}
        Err(why) => problems.push(format!("everywhered.conf: {why}")),
    }
    match etp::EtpConfig::parse(config) {
        Ok(Some(c)) => match http::listen("ETP", c.bind, c.port) {
            Ok(listener) => etp::serve(answer, listener, c),
            Err(why) => problems.push(why),
        },
        Ok(None) => {}
        Err(why) => problems.push(format!("everywhered.conf: {why}")),
    }
    problems
}

/// Seconds since 1970 by the clock of this computer.
#[cfg(windows)]
fn local_now() -> i64 {
    let now = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .map_or(0, |d| i64::try_from(d.as_secs()).unwrap_or(0));
    now + i64::from(everywhere_sys::local_utc_offset(now))
}

#[cfg(windows)]
pub(crate) fn run(mode: &str, mut args: impl Iterator<Item = std::ffi::OsString>) -> io::Result<()> {
    use everywhere_sys::LocalPipe;

    use crate::windows_index::Source;
    let invalid = || io::Error::new(io::ErrorKind::InvalidInput, "invalid Windows indexing arguments");
    let name = args.next().and_then(|name| name.into_string().ok()).ok_or_else(invalid)?;
    let (source, kind) = match mode {
        "--standalone" => (Source::Folder, "manual"),
        "--administrator" => (Source::Administrator, "administrator"),
        "--service-client" => (Source::Service, "service"),
        "--helper-client" => (
            Source::Helper(Arc::new(crate::windows_index::Helper::new(
                args.next().and_then(|name| name.into_string().ok()).ok_or_else(invalid)?,
                args.next().and_then(|pid| pid.to_str()?.parse().ok()).ok_or_else(invalid)?,
            ))),
            "helper",
        ),
        _ => return Err(invalid()),
    };
    let root = args.next().map(PathBuf::from);
    if args.next().is_some() || root.as_ref().is_some_and(|path| !path.is_absolute()) {
        return Err(invalid());
    }

    if matches!(source, Source::Folder | Source::Administrator)
        && everywhere_sys::process_is_elevated().unwrap_or(false)
    {
        // The drives are read from their file tables: what changed in a folder closed to administrators is looked up too.
        let _ = everywhere_sys::enable_backup_privilege();
    }
    let pipe = if matches!(source, Source::Administrator) {
        LocalPipe::elevated(&name)?
    } else {
        LocalPipe::new(&name)?
    };
    let first = pipe.listen(true)?;
    let config = std::env::var_os("LOCALAPPDATA")
        .map(|folder| PathBuf::from(folder).join("Everywhere").join("everywhered.conf"));
    // Options > Indexes: where the database is kept and what the journal keeps; read once, at the start.
    let store = config
        .as_deref()
        .and_then(|path| config_text_of(path).ok())
        .map(|text| {
            local::StoreConfig::parse(&text).unwrap_or_else(|why| {
                eprintln!("everywhered.conf: {why}; the database settings are the defaults");
                local::StoreConfig::default()
            })
        })
        .unwrap_or_default();
    let db = DatabaseUse::from_env();
    let cache = db.file.clone().or_else(|| cache_path(kind, &store));
    let state = FolderIndex::with_database(root, source, cache, config.clone(), &db);
    state.journal.lock().unwrap_or_else(|e| e.into_inner()).configure(store.journal, store.journal_max_bytes);
    state.set_recent_changes(store.recent_changes);
    state.set_omitted(store.omit);
    state.list_props.store(store.filelist_properties, Ordering::Relaxed);
    // A field left out has no fast sort (Everything greys the box out): sorting by it reads the disk.
    let omitted = |key: &SortKey| match key {
        SortKey::Created => store.omit & everywhere_core::omit::CREATED != 0,
        SortKey::Accessed => store.omit & everywhere_core::omit::ACCESSED != 0,
        SortKey::Attributes => store.omit & everywhere_core::omit::ATTRIBUTES != 0,
        SortKey::Size => store.omit & everywhere_core::omit::SIZE != 0,
        SortKey::Modified => store.omit & everywhere_core::omit::MODIFIED != 0,
        _ => false,
    };
    *state.fast_sorts.write().unwrap_or_else(|e| e.into_inner()) =
        store.fast_sorts.iter().filter(|key| !omitted(key)).cloned().collect();
    state.set_extra(store.folders.clone(), store.file_lists.clone());
    state.set_volumes(&store);
    state.set_property_rules(store.props.clone());
    // What the USN journals of the volumes set so hold goes into the recent changes. A backend running as administrator
    // reads the volume itself; in the Service mode the service reads it; otherwise
    // it is said on the error output.
    let recent: Vec<PathBuf> = store
        .usn
        .iter()
        .filter(|u| u.recent && store.recent_changes)
        .map(|u| PathBuf::from(u.drive.to_uppercase()))
        .collect();
    if !recent.is_empty() {
        let state = Arc::clone(&state);
        let through_service = kind == "service";
        std::thread::spawn(move || {
            for volume in recent {
                let changes = if through_service {
                    crate::windows_index::service_recent_changes(&volume, 100_000)
                } else {
                    crate::usn::recent_changes(&volume, 100_000)
                };
                match changes {
                    Ok(changes) => crate::usn::add_recent(
                        &mut state.journal.lock().unwrap_or_else(|e| e.into_inner()),
                        &changes,
                    ),
                    Err(error) => eprintln!(
                        "everywhere: the USN journal of {} could not be read: {error}",
                        volume.display()
                    ),
                }
            }
        });
    }
    // Folders and volumes read again every so many minutes, each on its own; Fast rescan reads only the folders whose
    // date changed.
    let scheduled = store
        .folders
        .iter()
        .filter(|f| f.rescan_minutes > 0)
        .map(|f| (f.path.clone(), f.rescan_minutes, f.watch.fast_rescan))
        .chain(store.volumes.iter().filter(|v| v.include && v.update_minutes > 0).map(|v| {
            (PathBuf::from(format!("{}\\", v.drive.to_uppercase())), v.update_minutes, v.watch.fast_rescan)
        }));
    for (root, minutes, fast) in scheduled {
        let state = Arc::clone(&state);
        std::thread::spawn(move || {
            loop {
                std::thread::sleep(Duration::from_secs(u64::from(minutes) * 60));
                state.rescan_folder(&root, fast);
            }
        });
    }
    // And those read again at a day and an hour. A time that passed while Everywhere did not run, or the computer slept,
    // is made up for: when each was last read so is kept beside the database.
    let at_times: Vec<(PathBuf, local::Schedule, bool)> = store
        .folders
        .iter()
        .filter_map(|f| Some((f.path.clone(), f.schedule?, f.watch.fast_rescan)))
        .chain(store.volumes.iter().filter(|v| v.include).filter_map(|v| {
            Some((PathBuf::from(format!("{}\\", v.drive.to_uppercase())), v.schedule?, v.watch.fast_rescan))
        }))
        .collect();
    if !at_times.is_empty() {
        let state = Arc::clone(&state);
        std::thread::spawn(move || {
            loop {
                // Not beside a scan of everything, which reads them too.
                if !state.scanning.load(Ordering::Acquire) {
                    state.rescan_due(&at_times, local_now());
                }
                std::thread::sleep(Duration::from_secs(20));
            }
        });
    }
    // Network indexes are fetched whole again, with the rest of the index, at the shortest of their intervals.
    let intervals = store.network_indexes.iter().map(|n| n.refresh_minutes);
    if let Some(minutes) = intervals.filter(|&m| m > 0).min() {
        let state = Arc::clone(&state);
        std::thread::spawn(move || {
            loop {
                std::thread::sleep(Duration::from_secs(u64::from(minutes) * 60));
                let _ = state.rescan();
            }
        });
    }
    // The fast sorts' orderings are made ready after each scan and change, in the background, a few seconds apart.
    if !store.fast_sorts.is_empty() {
        let state = Arc::clone(&state);
        std::thread::spawn(move || {
            loop {
                state.prepare_fast_sorts();
                std::thread::sleep(Duration::from_secs(2));
            }
        });
    }
    {
        let state = Arc::clone(&state);
        std::thread::spawn(move || {
            loop {
                std::thread::sleep(Duration::from_secs(60));
                state.let_orders_go(Duration::from_secs(300));
            }
        });
    }
    // The GUI owns the child's stdin. Closing it releases the index even after an abrupt GUI exit.
    {
        let state = Arc::clone(&state);
        std::thread::spawn(move || {
            let _ = io::stdin().read_exact(&mut [0]);
            // What cannot be saved is said on the error output, and saying it panics when the window that read it is
            // gone. The process ends all the same.
            let _ = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| state.save_journal()));
            let _ = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| state.save_properties()));
            let _ = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| state.save_index_if_followed()));
            std::process::exit(0);
        });
    }
    // The watch starts before the first scan, so what changes while it runs is replayed on top. Where the USN journals
    // still hold every change since the saved index, they are replayed instead of reading the drives again.
    let resume = state.resume_positions();
    // Otherwise the drives whose settings did not change keep their part (fast reindexing).
    let reuse = if resume.is_some() { None } else { state.reuse_positions() };
    crate::windows_watch::start_from(&state, resume.as_ref().or(reuse.as_ref()));
    if resume.is_some() {
        state.read_excludes();
        eprintln!("everywhere: the saved index is brought up to date from the USN journals");
    } else {
        if let Some(reuse) = &reuse {
            let drives: Vec<&str> = reuse.keys().map(String::as_str).collect();
            eprintln!("everywhere: fast reindexing keeps {}", drives.join(", "));
        }
        state.rescan();
    }
    // What the journals changed is kept when the window closes and now and then (`savefile::due`): all of the index is
    // written, and a start after a crash reads the rest from the journals.
    {
        let state = Arc::clone(&state);
        std::thread::spawn(move || {
            loop {
                std::thread::sleep(Duration::from_secs(600));
                if state.cache.as_deref().is_some_and(|path| savefile::due(path, Duration::from_secs(1800))) {
                    state.save_index_if_followed();
                }
            }
        });
    }
    // Media and document properties are read in the background, a batch at a time. All of them are written each time: every
    // ten minutes while there are many to read, once they are read, and then now and then.
    {
        let state = Arc::clone(&state);
        std::thread::spawn(move || {
            let mut saved = std::time::Instant::now();
            // How many times in a row there was more to read.
            let mut reading = 0u32;
            loop {
                let more = state.read_properties();
                let many = reading >= 100;
                let due = || {
                    state
                        .props_file
                        .as_deref()
                        .is_some_and(|path| savefile::due(path, Duration::from_secs(600)))
                };
                if if more { saved.elapsed() > Duration::from_secs(600) } else { many || due() } {
                    state.save_properties();
                    saved = std::time::Instant::now();
                    if many {
                        everywhere_sys::release_freed_memory();
                    }
                }
                reading = if more { reading.saturating_add(1) } else { 0 };
                std::thread::sleep(if more { Duration::from_millis(20) } else { Duration::from_secs(10) });
            }
        });
    }
    // The journal changes with every live update; all of it is written now and then, and when the window closes.
    {
        let state = Arc::clone(&state);
        std::thread::spawn(move || {
            loop {
                std::thread::sleep(Duration::from_secs(60));
                state.journal.lock().unwrap_or_else(|e| e.into_inner()).save_if_due();
            }
        });
    }
    // The HTTP page and the ETP server run while the window does, as Everything's do.
    if let Some(text) = config.and_then(|path| config_text_of(&path).ok()) {
        for problem in start_servers(&state, &text) {
            eprintln!("everywhered: {problem}");
        }
    }
    println!("ready");
    io::stdout().flush()?;
    let mut instance = Some(first);
    loop {
        let current = match instance.take().map_or_else(|| pipe.listen(false), Ok) {
            Ok(file) => file,
            Err(error) if LocalPipe::at_capacity(&error) => {
                std::thread::sleep(std::time::Duration::from_millis(10));
                continue;
            }
            Err(error) => {
                state.save_journal();
                return Err(error);
            }
        };
        if LocalPipe::connect(&current).is_ok() {
            let state = Arc::clone(&state);
            std::thread::spawn(move || {
                let _ = serve(&state, &current, &current);
            });
        }
    }
}

/// How `to-string:` writes dates: as this account's locale writes a short date and a time, the way the window shows
/// them; ISO where there is no locale to ask.
fn date_text() -> Option<fn(i64) -> Option<String>> {
    #[cfg(windows)]
    {
        Some(everywhere_sys::locale_date_time)
    }
    #[cfg(not(windows))]
    {
        None
    }
}

/// `with_volume_labels` where there are drive letters.
fn refresh_volume_labels(index: Index) -> Index {
    #[cfg(windows)]
    let index = with_volume_labels(index);
    index
}

/// Whether the drive modes index a volume beside the fixed NTFS ones (which the drive scan has already): one a
/// `volume` line includes, whatever its kind (-add-volume, -volumes); otherwise by Options > Indexes' "automatically
/// include new fixed / removable volumes" for its file system, or "mapped network drives". A volume that is not there
/// is not asked about, so an offline one drops out at the next scan.
#[cfg(windows)]
fn auto_included(
    kind: everywhere_sys::DriveKind,
    filesystem: &str,
    drive: &str,
    store: &local::StoreConfig,
) -> bool {
    let fixed_ntfs = kind == everywhere_sys::DriveKind::Fixed && filesystem == "ntfs";
    if !fixed_ntfs && store.volumes.iter().any(|s| s.include && s.drive == drive) {
        return true;
    }
    match kind {
        everywhere_sys::DriveKind::Fixed => {
            filesystem != "ntfs" && store.auto_fixed.iter().any(|k| k == filesystem)
        }
        everywhere_sys::DriveKind::Removable => {
            !filesystem.is_empty() && store.auto_removable.iter().any(|k| k == filesystem)
        }
        everywhere_sys::DriveKind::Network => store.auto_network,
        everywhere_sys::DriveKind::Other => false,
    }
}

/// The index with each drive root's volume label, for `volume-label:`.
#[cfg(windows)]
fn with_volume_labels(mut index: Index) -> Index {
    let volumes = everywhere_sys::volume_roots().unwrap_or_default();
    let drive = |path: &str| path.trim_end_matches(['/', '\\']).to_ascii_uppercase();
    let labels = (0..index.len() as u32)
        .filter(|&id| index.parent(id).is_none())
        .filter_map(|id| {
            let root = drive(&String::from_utf8_lossy(&index.path_bytes(id)));
            let volume = volumes.iter().find(|v| drive(&v.root.to_string_lossy()) == root)?;
            (!volume.label.is_empty()).then(|| (id, volume.label.clone().into_boxed_str()))
        })
        .collect();
    index.set_volume_labels(labels);
    index
}

/// The content types Windows registers, for `content-type:`; the engine's own table elsewhere.
fn content_type() -> Option<everywhere_core::ContentTypeOf> {
    #[cfg(windows)]
    {
        Some(everywhere_sys::registered_content_type)
    }
    #[cfg(not(windows))]
    {
        None
    }
}

/// Whether this account's locale writes the day before the month (`dd/MM/yyyy`); the month first where there is no
/// locale to ask.
fn day_first() -> bool {
    #[cfg(windows)]
    {
        everywhere_sys::locale_day_first().unwrap_or(false)
    }
    #[cfg(not(windows))]
    {
        false
    }
}

/// The first day of the week in this account's locale, asked at each search (0 for Monday to 6 for Sunday); Monday
/// where there is no locale to ask.
fn week_start() -> u8 {
    #[cfg(windows)]
    {
        everywhere_sys::locale_first_day_of_week().unwrap_or(0)
    }
    #[cfg(not(windows))]
    {
        0
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn folder_index(root: Option<PathBuf>, cache: Option<PathBuf>) -> Arc<FolderIndex> {
        FolderIndex::new(
            root,
            #[cfg(windows)]
            crate::windows_index::Source::Folder,
            cache,
            None,
        )
    }

    fn wait_for_scan(state: &FolderIndex) {
        let started = std::time::Instant::now();
        while state.scanning.load(Ordering::Acquire) {
            assert!(started.elapsed() < std::time::Duration::from_secs(20), "the scan did not finish");
            std::thread::sleep(std::time::Duration::from_millis(10));
        }
    }

    fn search_paths(state: &Arc<FolderIndex>, query: &str) -> Vec<String> {
        let request = Request::Search {
            query: query.into(),
            flags: FRESH,
            sort: SortKey::Name.code(),
            utc_offset: 0,
            offset: 0,
            limit: 10,
            match_options: 0,
        };
        let mut input = Vec::new();
        write_frame(&mut input, &request.encode()).unwrap();
        let mut output = Vec::new();
        serve(state, input.as_slice(), &mut output).unwrap();
        let response =
            read_frame(&mut output.as_slice(), everywhere_core::proto::MAX_RESPONSE).unwrap().unwrap();
        let Some(Response::Results { rows, .. }) = Response::decode(&response) else {
            panic!("expected search results");
        };
        rows.into_iter().map(|row| String::from_utf8_lossy(&row.path).into_owned()).collect()
    }

    /// A rescan asked for while one runs is not lost: what the settings say by then holds in the end.
    #[test]
    fn a_rescan_asked_for_during_a_scan_follows_it() {
        let base = std::env::temp_dir().join(format!("everywhere-again-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&base);
        let root = base.join("tree");
        std::fs::create_dir_all(&root).unwrap();
        std::fs::write(root.join("again-probe.log"), b"x").unwrap();
        let config = base.join("everywhered.conf");
        std::fs::write(&config, "").unwrap();
        let state = FolderIndex::new(
            Some(root),
            #[cfg(windows)]
            crate::windows_index::Source::Folder,
            None,
            Some(config.clone()),
        );
        {
            // The first scan cannot end while this is held, and has read the settings long before.
            let _held = state.live_lock.lock().unwrap();
            state.rescan();
            std::thread::sleep(Duration::from_millis(300));
            std::fs::write(&config, "exclude-files = *.log\n").unwrap();
            assert_eq!(state.rescan(), Response::Done);
            assert!(state.scanning.load(Ordering::Acquire));
        }
        let started = std::time::Instant::now();
        while state.current.read().unwrap().scan < 2 {
            assert!(started.elapsed() < Duration::from_secs(20), "the second scan did not come");
            std::thread::sleep(Duration::from_millis(10));
        }
        assert!(search_paths(&state, "again-probe").is_empty());
        std::thread::sleep(Duration::from_millis(100));
        assert_eq!(state.current.read().unwrap().scan, 2, "and one is enough");
        let _ = std::fs::remove_dir_all(&base);
    }

    /// `.metadata.efu` files give property values to the files below them, nearest first, over what the files hold,
    /// and a changed metadata file is read again.
    #[test]
    fn metadata_files_give_properties_to_what_is_below_them() {
        let root = std::env::temp_dir().join(format!("everywhere-metadata-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        std::fs::create_dir_all(root.join("sub")).unwrap();
        std::fs::write(root.join("notes.txt"), b"a list").unwrap();
        std::fs::write(root.join("sub").join("deep.txt"), b"deeper").unwrap();
        std::fs::write(root.join("sub").join("plain.txt"), b"nothing given").unwrap();
        std::fs::write(
            root.join(".metadata.efu"),
            "Filename,Title,Tags,Width\r\n\"notes.txt\",Shopping,errands;home,640\r\n\"sub\\deep.txt\",From the top,far,\r\n\"../outside.txt\",Outside,,\r\n",
        )
        .unwrap();
        std::fs::write(root.join("sub").join(".metadata.efu"), "Filename,Title\ndeep.txt,Nearer\n").unwrap();
        let state = folder_index(Some(root.clone()), None);
        assert_eq!(state.rescan(), Response::Done);
        wait_for_scan(&state);
        let names = |query: &str| -> Vec<String> {
            search_paths(&state, query)
                .iter()
                .map(|p| p.rsplit(['/', '\\']).next().unwrap_or(p).to_owned())
                .collect()
        };
        while state.read_properties() {}
        assert_eq!(
            names("title:shopping"),
            ["notes.txt"],
            "a file of a kind no reader knows gets the values"
        );
        assert_eq!(names("tags:home width:640"), ["notes.txt"]);
        assert_eq!(names("title:nearer"), ["deep.txt"], "the nearer metadata file wins");
        assert_eq!(names("tags:far"), ["deep.txt"], "and a property it does not give comes from above");
        assert!(names("title:\"from the top\"").is_empty());
        assert!(names("title:outside").is_empty(), "a name that leaves the folder is not taken");
        assert!(names("plain.txt title:").is_empty());
        // Edited, the metadata file is read again at the next look at a new snapshot.
        std::fs::write(root.join("sub").join(".metadata.efu"), "Filename,Title\ndeep.txt,Changed title\n")
            .unwrap();
        assert_eq!(state.rescan(), Response::Done);
        wait_for_scan(&state);
        while state.read_properties() {}
        assert_eq!(names("title:\"changed title\""), ["deep.txt"]);
        assert!(names("title:nearer").is_empty());
        let _ = std::fs::remove_dir_all(&root);
    }

    /// #93: a `.metadata.efu` edited while the index is watched is read again with no rescan and no refresh key (Everything
    /// keeps it until F5): the edit changes the index, and a new snapshot looks at the metadata files again.
    #[cfg(windows)]
    #[test]
    fn a_metadata_file_edited_live_is_read_again() {
        let root = std::env::temp_dir().join(format!(
            "everywhere-metadata-live-{}-{}",
            std::process::id(),
            std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_nanos()
        ));
        std::fs::create_dir_all(&root).unwrap();
        std::fs::write(root.join("song.txt"), b"x").unwrap();
        std::fs::write(root.join(".metadata.efu"), "Filename,Title\nsong.txt,First title\n").unwrap();
        let state = folder_index(Some(root.clone()), None);
        state.rescan();
        wait_for_scan(&state);
        while state.read_properties() {}
        assert_eq!(search_paths(&state, "title:\"first title\"").len(), 1);
        crate::windows_watch::start(&state);
        std::thread::sleep(Duration::from_millis(300));
        std::fs::write(root.join(".metadata.efu"), "Filename,Title\nsong.txt,Second title\n").unwrap();
        let started = std::time::Instant::now();
        loop {
            while state.read_properties() {}
            if search_paths(&state, "title:\"second title\"").len() == 1 {
                break;
            }
            assert!(
                started.elapsed() < Duration::from_secs(15),
                "the edited metadata file was not read again"
            );
            std::thread::sleep(Duration::from_millis(100));
        }
        assert!(search_paths(&state, "title:\"first title\"").is_empty());
        let _ = std::fs::remove_dir_all(&root);
    }

    /// The other property sources, in Everything's order: user values over `.metadata.efu` over named streams over a
    /// folder's `desktop.ini` and the summary information stream, over what the file holds.
    #[cfg(windows)]
    #[test]
    fn user_values_streams_desktop_ini_and_summary_information_give_properties() {
        use everywhere_core::props::sources::{StreamText, stream_map};
        let root = std::env::temp_dir().join(format!("everywhere-sources-{}", std::process::id()));
        let lists = std::env::temp_dir().join(format!("everywhere-sources-lists-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        let _ = std::fs::remove_dir_all(&lists);
        std::fs::create_dir_all(root.join("album")).unwrap();
        std::fs::create_dir_all(&lists).unwrap();
        for name in ["a.txt", "b.txt", "c.txt", "d.txt"] {
            std::fs::write(root.join(name), b"x").unwrap();
        }
        // a: the user values list and the metadata file both give a title; the list wins.
        let a = root.join("a.txt").to_string_lossy().into_owned();
        std::fs::write(
            lists.join("tags.csv"),
            format!("Filename,Title,Tags\r\n\"{a}\",From the list,listed\r\n"),
        )
        .unwrap();
        std::fs::write(
            root.join(".metadata.efu"),
            "Filename,Title,Comment\r\na.txt,From efu,\r\nc.txt,,efu wins\r\n",
        )
        .unwrap();
        // b and c: a comment in a named stream; for c the metadata file's wins.
        std::fs::write(format!("{}:Comment", root.join("b.txt").display()), "from the stream\r\n").unwrap();
        std::fs::write(format!("{}:Comment", root.join("c.txt").display()), "stream loses").unwrap();
        // d: a summary information stream with a title.
        let mut set = vec![0xFE, 0xFF, 0, 0, 5, 1, 2, 0];
        set.extend_from_slice(&[0; 16]);
        set.extend_from_slice(&1u32.to_le_bytes());
        set.extend_from_slice(&[
            0xE0, 0x85, 0x9F, 0xF2, 0xF9, 0x4F, 0x68, 0x10, 0xAB, 0x91, 0x08, 0x00, 0x2B, 0x27, 0xB3, 0xD9,
        ]);
        set.extend_from_slice(&48u32.to_le_bytes());
        let title = b"Summary title\0";
        let size = 8 + 8 + 8 + title.len() as u32;
        set.extend_from_slice(&size.to_le_bytes());
        set.extend_from_slice(&1u32.to_le_bytes());
        set.extend_from_slice(&2u32.to_le_bytes());
        set.extend_from_slice(&16u32.to_le_bytes());
        set.extend_from_slice(&30u16.to_le_bytes());
        set.extend_from_slice(&[0, 0]);
        set.extend_from_slice(&(title.len() as u32).to_le_bytes());
        set.extend_from_slice(title);
        std::fs::write(format!("{}:\u{5}SummaryInformation", root.join("d.txt").display()), &set).unwrap();
        // album: a desktop.ini with a title and tags.
        std::fs::write(
            root.join("album").join("desktop.ini"),
            "[{F29F85E0-4FF9-1068-AB91-08002B27B3D9}]\r\nProp2 = 31,Folder title\r\nProp5 = 31,trips;family\r\n",
        )
        .unwrap();
        let state = folder_index(Some(root.clone()), None);
        let mut settings = local::PropSettings {
            user_values: vec![lists.join("tags.csv")],
            summary_information: true,
            ..local::PropSettings::default()
        };
        settings.streams = stream_map("Comment=Comment")
            .into_iter()
            .map(|(field, stream)| (StreamText::Utf8, field, stream))
            .collect();
        state.set_property_rules(settings);
        assert_eq!(state.rescan(), Response::Done);
        wait_for_scan(&state);
        while state.read_properties() {}
        let names = |query: &str| -> Vec<String> {
            search_paths(&state, query)
                .iter()
                .map(|p| p.rsplit(['/', '\\']).next().unwrap_or(p).to_owned())
                .collect()
        };
        assert_eq!(names("title:\"from the list\" tags:listed"), ["a.txt"], "user values over everything");
        assert!(names("title:\"from efu\"").is_empty());
        assert_eq!(names("comment:\"from the stream\""), ["b.txt"]);
        assert_eq!(names("comment:\"efu wins\""), ["c.txt"], "a metadata file over a stream");
        assert!(names("comment:\"stream loses\"").is_empty());
        assert_eq!(names("title:\"summary title\""), ["d.txt"]);
        assert_eq!(names("folder: title:\"folder title\" tags:family"), ["album"]);
        let _ = std::fs::remove_dir_all(&root);
        let _ = std::fs::remove_dir_all(&lists);
    }

    /// A file list is not the index: files that change on the computer do not make another list of it. A window that was
    /// told so refused to copy, cut or export what was selected.
    #[test]
    fn a_file_list_stays_the_same_list_while_files_change() {
        let root = std::env::temp_dir().join(format!("everywhere-list-stays-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        std::fs::create_dir_all(&root).unwrap();
        std::fs::write(root.join("one.txt"), b"1").unwrap();
        let state = folder_index(Some(root.clone()), None);
        assert_eq!(state.rescan(), Response::Done);
        wait_for_scan(&state);
        let mut session = Session::default();
        for (step, data) in [
            (0u8, b"some.efu".to_vec()),
            (1, b"Filename,Size\r\n\"C:\\x\\a.txt\",1\r\n\"C:\\x\\b.txt\",2\r\n".to_vec()),
            (2, Vec::new()),
        ] {
            assert_eq!(session.answer(&state, Request::FileList { step, data }), Response::Done);
        }
        let mut ask = |flags: u8, offset: u32| {
            let request = Request::Search {
                query: String::new(),
                flags,
                sort: SortKey::Name.code(),
                utc_offset: 0,
                offset,
                limit: 1,
                match_options: 0,
            };
            match session.answer(&state, request) {
                Response::Results { version, rows, .. } => (version, rows[0].path.clone()),
                other => panic!("unexpected {other:?}"),
            }
        };
        let (first, _) = ask(FRESH, 0);
        let before = state.current.read().unwrap().version;
        state.apply_live(vec![Change::Upsert {
            path: root.join("two.txt").to_string_lossy().replace('\\', "/").into_bytes(),
            size: 1,
            mtime: 1,
            flags: 0,
            perm: everywhere_core::Perm::OPEN,
            stamps: Default::default(),
        }]);
        assert_ne!(state.current.read().unwrap().version, before, "the index changed");
        let (later, row) = ask(0, 1);
        assert!(row.ends_with(b"b.txt"));
        assert_eq!(later, first, "a page is still of the list the window has");
        let _ = std::fs::remove_dir_all(&root);
    }

    /// `filelist-properties`: in a file list, a property the list does not give and the contents are read from the
    /// listed files on this machine, whatever size the list says; without it a list answers only from its own columns.
    #[test]
    fn file_list_properties_are_read_from_the_listed_files_when_asked() {
        let root = std::env::temp_dir().join(format!("everywhere-list-props-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        std::fs::create_dir_all(&root).unwrap();
        // A WAV header: 8000 Hz, one channel.
        let mut wav = Vec::new();
        wav.extend_from_slice(b"RIFF");
        wav.extend_from_slice(&36u32.to_le_bytes());
        wav.extend_from_slice(b"WAVEfmt ");
        wav.extend_from_slice(&16u32.to_le_bytes());
        wav.extend_from_slice(&1u16.to_le_bytes());
        wav.extend_from_slice(&1u16.to_le_bytes());
        wav.extend_from_slice(&8000u32.to_le_bytes());
        wav.extend_from_slice(&8000u32.to_le_bytes());
        wav.extend_from_slice(&1u16.to_le_bytes());
        wav.extend_from_slice(&8u16.to_le_bytes());
        wav.extend_from_slice(b"data");
        wav.extend_from_slice(&0u32.to_le_bytes());
        std::fs::write(root.join("tone.wav"), &wav).unwrap();
        std::fs::write(root.join("note.txt"), b"hello there").unwrap();
        // The list gives sizes that are not the files' own.
        let list = format!(
            "Filename,Size\r\n\"{}\",1\r\n\"{}\",2\r\n",
            root.join("tone.wav").display(),
            root.join("note.txt").display()
        );
        let state = folder_index(Some(root.clone()), None);
        let search = |session: &mut Session, query: &str, flags: u8| {
            let request = Request::Search {
                query: query.into(),
                flags: FRESH | flags,
                sort: SortKey::Name.code(),
                utc_offset: 0,
                offset: 0,
                limit: 10,
                match_options: 0,
            };
            match session.answer(&state, request) {
                Response::Results { rows, .. } => Ok(rows),
                Response::Error(error) => Err(error),
                other => panic!("unexpected {other:?}"),
            }
        };
        let names = |rows: &[Row]| -> Vec<String> {
            rows.iter()
                .map(|row| {
                    let path = String::from_utf8_lossy(&row.path).into_owned();
                    path.rsplit(['/', '\\']).next().unwrap_or("").to_owned()
                })
                .collect()
        };
        for on in [false, true] {
            state.list_props.store(on, Ordering::Relaxed);
            let mut session = Session::default();
            for (step, data) in
                [(0u8, b"sounds.efu".to_vec()), (1, list.clone().into_bytes()), (2, Vec::new())]
            {
                assert_eq!(session.answer(&state, Request::FileList { step, data }), Response::Done);
            }
            let rate = search(&mut session, "audio-sample-rate:8000", 0).unwrap();
            let content = search(&mut session, "content:\"hello there\"", 0);
            if on {
                assert_eq!(names(&rate), ["tone.wav"]);
                assert_eq!(names(&content.unwrap()), ["note.txt"]);
                let rows = search(&mut session, "tone.wav", PROPS).unwrap();
                assert_eq!(rows[0].props.as_ref().map(|p| p.sample_rate), Some(8000), "the row shows it too");
            } else {
                assert!(rate.is_empty(), "off, a list has only its own columns");
                assert!(content.is_err(), "and its contents are not read");
            }
        }
        let _ = std::fs::remove_dir_all(&root);
    }

    /// File contents, media properties and the run history answer searches, as the Linux service's do.
    #[test]
    fn contents_properties_and_runs_answer_searches() {
        let root = std::env::temp_dir().join(format!("everywhere-local-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        std::fs::create_dir(&root).unwrap();
        std::fs::write(root.join("note.txt"), b"hello there").unwrap();
        std::fs::write(root.join("other.txt"), b"nothing here").unwrap();
        // A WAV header: 8000 Hz, one channel.
        let mut wav = Vec::new();
        wav.extend_from_slice(b"RIFF");
        wav.extend_from_slice(&36u32.to_le_bytes());
        wav.extend_from_slice(b"WAVEfmt ");
        wav.extend_from_slice(&16u32.to_le_bytes());
        wav.extend_from_slice(&1u16.to_le_bytes());
        wav.extend_from_slice(&1u16.to_le_bytes());
        wav.extend_from_slice(&8000u32.to_le_bytes());
        wav.extend_from_slice(&8000u32.to_le_bytes());
        wav.extend_from_slice(&1u16.to_le_bytes());
        wav.extend_from_slice(&8u16.to_le_bytes());
        wav.extend_from_slice(b"data");
        wav.extend_from_slice(&0u32.to_le_bytes());
        std::fs::write(root.join("tone.wav"), &wav).unwrap();
        let kept = std::env::temp_dir().join(format!("everywhere-local-kept-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&kept);
        let state = folder_index(Some(root.clone()), Some(kept.join("index.db")));
        assert_eq!(state.rescan(), Response::Done);
        wait_for_scan(&state);
        let names = |query: &str| -> Vec<String> {
            search_paths(&state, query)
                .iter()
                .map(|p| p.rsplit(['/', '\\']).next().unwrap_or(p).to_owned())
                .collect()
        };
        // Contents are read when the search asks.
        assert_eq!(names("content:\"hello there\""), ["note.txt"]);
        assert_eq!(names("ext:txt crc32:6d12e950"), ["note.txt"]);
        // Properties are gathered in the background; those a search asks about are read for it when they are not yet.
        let read = || state.props.read().unwrap().held();
        assert!(names("tone audio-sample-rate:9000").is_empty() && read() == 1);
        state.props.write().unwrap().forget(
            (0..)
                .find(|&id| state.current.read().unwrap().index.as_ref().unwrap().name(id) == b"tone.wav")
                .unwrap(),
        );
        assert!(names("note audio-sample-rate:8000").is_empty(), "the name says it is not that one");
        assert_eq!(names("tone.wav !audio-sample-rate:9000"), ["tone.wav"]);
        assert_eq!(names("audio-sample-rate:8000"), ["tone.wav"], "before the property reader runs");
        while state.read_properties() {}
        assert_eq!(names("audio-sample-rate:8000 audio-channels:1"), ["tone.wav"]);
        // They are kept: a backend started again answers from them before its own reader has run.
        state.save_properties();
        let again = folder_index(Some(root.clone()), Some(kept.join("index.db")));
        let found: Vec<String> = search_paths(&again, "audio-sample-rate:8000")
            .iter()
            .map(|p| p.rsplit(['/', '\\']).next().unwrap_or(p).to_owned())
            .collect();
        assert_eq!(found, ["tone.wav"], "the properties were read back at the start");
        // What was opened from the program: one row of a search is recorded, counted and dated.
        let mut session = Session::default();
        let search = |flags| Request::Search {
            query: "ext:txt".into(),
            flags,
            sort: SortKey::Name.code(),
            utc_offset: 0,
            offset: 0,
            limit: 10,
            match_options: 0,
        };
        assert!(matches!(session.answer(&state, search(FRESH)), Response::Results { .. }));
        assert_eq!(session.answer(&state, Request::Ran { ranges: vec![(0, 0)] }), Response::Done);
        assert_eq!(names("run-count:1"), ["note.txt"]);
        assert!(names("date-run:today").contains(&"note.txt".to_owned()));
        assert!(matches!(session.answer(&state, search(FRESH)), Response::Results { .. }));
        let Response::Hashes(counts) =
            session.answer(&state, Request::Hashes { algo: RUN_COUNT, offset: 0, limit: 2 })
        else {
            panic!("expected run counts");
        };
        assert_eq!(counts[0], 1u64.to_le_bytes().to_vec(), "the first row's count");
        assert!(counts[1].is_empty(), "a file never opened has none");
        assert_eq!(
            session.answer(&state, Request::SetRunCount { path: wire_path_of(&state, "note.txt"), count: 0 }),
            Response::Done
        );
        assert!(names("run-count:>=1").is_empty(), "a count of 0 forgets the file");
        for (path, count) in [(wire_path_of(&state, "note.txt"), 3), (Vec::new(), 0)] {
            assert_eq!(session.answer(&state, Request::SetRunCount { path, count }), Response::Done);
        }
        assert!(names("run-count:>=1").is_empty(), "no path and a count of 0 forget everything");
        std::fs::remove_dir_all(root).unwrap();
        let _ = std::fs::remove_dir_all(kept);
    }

    /// Files that take more than one request may read are gone on with by the next one, and each is right in the end (#400).
    #[test]
    fn hashes_that_take_several_requests_are_gone_on_with() {
        let root = std::env::temp_dir().join(format!(
            "everywhere-parts-{}-{}",
            std::process::id(),
            std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_nanos()
        ));
        std::fs::create_dir_all(&root).unwrap();
        let sizes = [5 << 20, 700_000, 10, 0, 700_000, 3 << 20];
        for (n, size) in sizes.into_iter().enumerate() {
            let bytes: Vec<u8> = (0..size).map(|at| (at * (n + 3) / 7) as u8).collect();
            std::fs::write(root.join(format!("{n}.part")), bytes).unwrap();
        }
        std::thread::sleep(Duration::from_millis(60));
        let state = folder_index(Some(root.clone()), None);
        assert_eq!(state.rescan(), Response::Done);
        wait_for_scan(&state);
        let mut session = Session::default();
        let search = Request::Search {
            query: ".part".into(),
            flags: FRESH,
            sort: SortKey::Name.code(),
            utc_offset: 0,
            offset: 0,
            limit: 10,
            match_options: 0,
        };
        assert!(matches!(session.answer(&state, search), Response::Results { total: 6, .. }));
        session.limits.budget = 1 << 20;
        let ask = |session: &mut Session| {
            session.answer(&state, Request::Hashes { algo: Algo::Sha256.code(), offset: 0, limit: 10 })
        };
        let mut times = 1;
        let mut answer = ask(&mut session);
        // One is written to while a part of it was read. It is begun again, which is no further than before: that request ends
        // without it, and it is there when it is asked for anew, as the window does once it hears of the change.
        let mut ended = 0;
        while answer == Response::Error(NOT_ALL_READ.into())
            || matches!(&answer, Response::Hashes(list) if list.iter().any(Vec::is_empty))
        {
            ended += usize::from(matches!(answer, Response::Hashes(_)));
            if times == 4 {
                std::fs::write(root.join("5.part"), vec![7u8; 3 << 20]).unwrap();
                std::thread::sleep(Duration::from_millis(60));
            }
            times += 1;
            assert!(times < 40, "it ends");
            answer = ask(&mut session);
        }
        assert!(times > 8 && ended <= 1, "{times} requests for ten MiB, one at a time, {ended} ended early");
        let whole = |n: usize| {
            let mut file = std::fs::File::open(root.join(format!("{n}.part"))).unwrap();
            let made = everywhere_core::content::digest_reader(&mut file, &|| false).unwrap().unwrap();
            made.get(Algo::Sha256).to_vec()
        };
        assert_eq!(answer, Response::Hashes((0..6).map(whole).collect()));
        // What was read is not read again, and one that cannot be read at all ends it.
        assert_eq!(ask(&mut session), answer);
        session.limits.time = Duration::ZERO;
        assert!(matches!(ask(&mut session), Response::Hashes(_)), "no request gets further");
        std::fs::remove_dir_all(root).unwrap();
    }

    /// A cancel stops what the connections of its name are reading, and nothing else (#406).
    #[test]
    fn a_cancel_stops_the_connection_it_names() {
        let root = std::env::temp_dir().join(format!("everywhere-cancel-{}", std::process::id()));
        std::fs::create_dir_all(&root).unwrap();
        for i in 0..40 {
            std::fs::File::create(root.join(format!("{i}.big"))).unwrap().set_len(60 << 20).unwrap();
        }
        let state = folder_index(Some(root.clone()), None);
        assert_eq!(state.rescan(), Response::Done);
        wait_for_scan(&state);
        let search = |query: &str| Request::Search {
            query: query.into(),
            flags: FRESH,
            sort: SortKey::Name.code(),
            utc_offset: 0,
            offset: 0,
            limit: 10,
            match_options: 0,
        };
        let hash = Request::Hashes { algo: Algo::Sha256.code(), offset: 0, limit: 40 };
        for request in [search("content:\"not in there\""), hash] {
            let (tell, told) = std::sync::mpsc::channel();
            let running = {
                let (state, request, first) = (Arc::clone(&state), request, search("ext:big"));
                std::thread::spawn(move || {
                    let mut session = Session::default();
                    session.answer(&state, Request::Progress { name: 7 });
                    session.answer(&state, first.clone());
                    tell.send(()).unwrap();
                    let answer = session.answer(&state, request);
                    (answer, session.answer(&state, first))
                })
            };
            told.recv().unwrap();
            let mut other = Session::default();
            let started = std::time::Instant::now();
            while !running.is_finished() {
                assert!(started.elapsed() < Duration::from_secs(10), "it was not stopped");
                // One meant for another connection says nothing to this one.
                let name = if started.elapsed() < Duration::from_millis(100) { 8 } else { 7 };
                assert_eq!(other.answer(&state, Request::Cancel { name }), Response::Done);
                std::thread::sleep(Duration::from_millis(5));
            }
            assert!(started.elapsed() > Duration::from_millis(100), "the name of another stopped it");
            let (answer, after) = running.join().unwrap();
            assert_eq!(answer, Response::Error(everywhere_core::proto::CANCELLED.into()));
            assert!(matches!(after, Response::Results { total: 40, .. }), "the next search is not cancelled");
        }
        let _ = std::fs::remove_dir_all(root);
    }

    /// A client that asked for it is told how far a slow search is, and one that is gone ends its search (#409).
    #[test]
    fn a_slow_search_says_how_far_it_is() {
        /// Takes `room` frames, as a client that hangs up then.
        struct Client(Vec<u8>, usize);
        impl Write for Client {
            fn write(&mut self, bytes: &[u8]) -> io::Result<usize> {
                self.0.write(bytes)
            }
            fn flush(&mut self) -> io::Result<()> {
                self.1 = self.1.checked_sub(1).ok_or(io::ErrorKind::BrokenPipe)?;
                Ok(())
            }
        }
        let root = std::env::temp_dir().join(format!("everywhere-progress-{}", std::process::id()));
        std::fs::create_dir_all(&root).unwrap();
        for i in 0..2000 {
            std::fs::File::create(root.join(format!("{i}.big"))).unwrap().set_len(8 << 20).unwrap();
        }
        let state = folder_index(Some(root.clone()), None);
        assert_eq!(state.rescan(), Response::Done);
        wait_for_scan(&state);
        let ask = |progress: bool, room: usize| {
            let mut input = Vec::new();
            if progress {
                write_frame(&mut input, &Request::Progress { name: 0 }.encode()).unwrap();
            }
            let limits = Request::Limits { budget_mb: 16384, seconds: 1, file_mb: 0, pattern_mb: 0 };
            write_frame(&mut input, &limits.encode()).unwrap();
            let search = Request::Search {
                query: "content:\"not in there\"".into(),
                flags: FRESH,
                sort: SortKey::Name.code(),
                utc_offset: 0,
                offset: 0,
                limit: 10,
                match_options: 0,
            };
            write_frame(&mut input, &search.encode()).unwrap();
            let mut client = Client(Vec::new(), room);
            let started = std::time::Instant::now();
            let served = serve(&state, input.as_slice(), &mut client);
            let (mut frames, mut bytes) = (Vec::new(), client.0.as_slice());
            while let Some(frame) = read_frame(&mut bytes, MAX_RESPONSE).unwrap() {
                frames.push(Response::decode(&frame).unwrap());
            }
            (served, frames, started.elapsed())
        };
        let far = |frames: &[Response]| -> Vec<(u64, u64)> {
            let told = frames.iter().filter_map(|frame| match frame {
                Response::Progress { done, total, phase: PHASE_QUERYING } => Some((*done, *total)),
                _ => None,
            });
            told.collect()
        };
        let (served, frames, took) = ask(true, usize::MAX);
        served.unwrap();
        let told = far(&frames);
        assert!(told.len() > 1 && told.iter().all(|t| t.1 == 2000 && t.0 <= 2000), "{told:?} in {took:?}");
        assert!(told.is_sorted() && told[0].0 < told[told.len() - 1].0, "{told:?}");
        assert!(!matches!(frames.last(), Some(Response::Progress { .. })), "the answer comes last");
        assert_eq!(far(&ask(false, usize::MAX).1), [], "nobody asked");
        // Two answers and one frame, then nobody is there.
        let (served, _, gone) = ask(true, 3);
        assert!(served.is_err() && gone < took, "{gone:?}, {took:?}");
        let _ = std::fs::remove_dir_all(root);
    }

    /// As on Linux (#346): a request that names files by places further down than rows were asked for means those that
    /// will be shown there (#349).
    #[test]
    fn places_beyond_the_rows_that_were_shown_are_those_that_come_there() {
        const FILES: usize = 600;
        let root = std::env::temp_dir().join(format!(
            "everywhere-places-{}-{}",
            std::process::id(),
            std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_nanos()
        ));
        std::fs::create_dir_all(&root).unwrap();
        // Larger ones first by name, so that the order by size is the other way round.
        for i in 0..FILES {
            let n = i * 337 % FILES;
            std::fs::write(root.join(format!("{n:03}.place")), vec![b'x'; FILES - n]).unwrap();
        }
        let state = folder_index(Some(root.clone()), None);
        assert_eq!(state.rescan(), Response::Done);
        wait_for_scan(&state);
        let search = |sort: SortKey, flags: u8| Request::Search {
            query: ".place".into(),
            flags,
            sort: sort.code(),
            utc_offset: 0,
            offset: 0,
            limit: 10,
            match_options: 0,
        };
        // Asked of a list of which ten rows were shown.
        let ask = |request: Request| {
            let mut session = Session::default();
            let Response::Results { total, .. } = session.answer(&state, search(SortKey::Name, FRESH)) else {
                panic!("no results")
            };
            assert_eq!(total, FILES as u64);
            (session.answer(&state, request), session)
        };
        let last = FILES as u32 - 1;
        for (chosen, then) in [
            (vec![(400, 450)], vec![(last - 450, last - 400)]),
            (vec![(5, 5), (300, 300)], vec![(last - 300, last - 300), (last - 5, last - 5)]),
            (vec![(100, last)], vec![(0, last - 100)]),
        ] {
            let (answer, mut session) = ask(Request::Selection { ranges: chosen });
            assert_eq!(answer, Response::Done);
            let answer = session.answer(&state, search(SortKey::Size, FRESH | KEEP_SELECTION));
            let Response::Results { selection, .. } = answer else { panic!("no results") };
            assert_eq!(selection, then);
        }
        let asked = Request::PropertyValues { name: "System.Size".into(), offset: 400, limit: 50 };
        assert_eq!(ask(asked).1.ordered, FILES, "the property column's rows are those that are there");
        let number = |n: u64| Response::Hashes(vec![n.to_le_bytes().to_vec()]);
        let sum = |rows: std::ops::Range<u64>| rows.map(|n| FILES as u64 - n).sum::<u64>();
        assert_eq!(
            ask(Request::Hashes { algo: TOTAL_SIZE, offset: 400, limit: 50 }).0,
            number(sum(400..450))
        );
        assert_eq!(
            ask(Request::Hashes { algo: TOTAL_SIZE, offset: 0, limit: u32::MAX }).0,
            number(sum(0..FILES as u64))
        );
        // What is opened far down is what is counted.
        assert_eq!(ask(Request::Ran { ranges: vec![(500, 500)] }).0, Response::Done);
        let (answer, _) = ask(Request::Hashes { algo: RUN_COUNT, offset: 500, limit: 1 });
        assert_eq!(answer, number(1));
        let mut session = Session::default();
        let opened = Request::Search {
            query: "run-count:1 .place".into(),
            flags: FRESH,
            sort: SortKey::Name.code(),
            utc_offset: 0,
            offset: 0,
            limit: 10,
            match_options: 0,
        };
        let Response::Results { rows, .. } = session.answer(&state, opened) else { panic!("no results") };
        assert_eq!(rows.len(), 1);
        assert!(rows[0].path.ends_with(b"500.place"));
        std::fs::remove_dir_all(root).unwrap();
    }

    #[test]
    fn count_and_folders_first_shape_the_list() {
        let root = std::env::temp_dir().join(format!(
            "everywhere-shape-{}-{}",
            std::process::id(),
            std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_nanos()
        ));
        std::fs::create_dir_all(root.join("m-folder")).unwrap();
        std::fs::create_dir_all(root.join("z-folder")).unwrap();
        for name in ["a.txt", "b.txt", "c.txt", "n.txt"] {
            std::fs::write(root.join(name), b"x").unwrap();
        }
        let state = folder_index(Some(root.clone()), None);
        assert_eq!(state.rescan(), Response::Done);
        wait_for_scan(&state);
        let mut session = Session::default();
        let mut list = |query: &str, descending: bool| -> (u64, Vec<String>) {
            let response = session.answer(
                &state,
                Request::Search {
                    query: query.into(),
                    flags: FRESH | if descending { DESCENDING } else { 0 },
                    sort: SortKey::Name.code(),
                    utc_offset: 0,
                    offset: 0,
                    limit: 20,
                    match_options: 0,
                },
            );
            let Response::Results { total, rows, .. } = response else { panic!("{response:?}") };
            let names = rows
                .iter()
                .map(|row| String::from_utf8_lossy(&row.path).rsplit(['/', '\\']).next().unwrap().to_owned())
                .collect();
            (total, names)
        };
        let inside = |names: Vec<String>| -> Vec<String> {
            names.into_iter().filter(|n| n.contains('.') || n.ends_with("-folder")).collect()
        };
        // As before: folders first when ascending, last when descending.
        assert_eq!(inside(list("", false).1), ["m-folder", "z-folder", "a.txt", "b.txt", "c.txt", "n.txt"]);
        assert_eq!(inside(list("", true).1), ["n.txt", "c.txt", "b.txt", "a.txt", "z-folder", "m-folder"]);
        assert_eq!(
            inside(list("folders-first:", true).1),
            ["z-folder", "m-folder", "n.txt", "c.txt", "b.txt", "a.txt"]
        );
        assert_eq!(
            inside(list("no-folders-first:", false).1),
            ["a.txt", "b.txt", "c.txt", "n.txt", "m-folder", "z-folder"]
        );
        assert_eq!(
            inside(list("folders-first-descending:", false).1),
            ["a.txt", "b.txt", "c.txt", "n.txt", "m-folder", "z-folder"]
        );
        assert_eq!(
            inside(list("folders-first-descending:", true).1),
            ["z-folder", "m-folder", "n.txt", "c.txt", "b.txt", "a.txt"]
        );
        assert_eq!(
            inside(list("folders-first-ascending:", true).1),
            ["n.txt", "c.txt", "b.txt", "a.txt", "z-folder", "m-folder"]
        );
        // count: the first so many in the order, and the total says so.
        assert_eq!(list("*.txt count:2", false), (2, vec!["a.txt".to_owned(), "b.txt".to_owned()]));
        assert_eq!(
            list("count:3 *.txt", true),
            (3, vec!["n.txt".to_owned(), "c.txt".to_owned(), "b.txt".to_owned()])
        );
        // max-threads: is taken and does not change what is found.
        assert_eq!(list("*.txt max-threads:2", false), list("*.txt", false));
        std::fs::remove_dir_all(root).unwrap();
    }

    #[test]
    fn an_update_says_what_moved_in_the_list() {
        let root = std::env::temp_dir().join(format!(
            "everywhere-update-{}-{}",
            std::process::id(),
            std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_nanos()
        ));
        std::fs::create_dir_all(&root).unwrap();
        for name in ["a.txt", "b.txt", "d.txt", "other.bin"] {
            std::fs::write(root.join(name), b"x").unwrap();
        }
        let state = folder_index(Some(root.clone()), None);
        assert_eq!(state.rescan(), Response::Done);
        wait_for_scan(&state);
        let path =
            |name: &str| -> Vec<u8> { root.join(name).to_string_lossy().replace('\\', "/").into_bytes() };
        let upsert = |name: &str, size: u64| Change::Upsert {
            path: path(name),
            size,
            mtime: 1,
            flags: 0,
            perm: everywhere_core::Perm::OPEN,
            stamps: Default::default(),
        };
        let mut session = Session::default();
        let search = |flags, offset, limit| Request::Search {
            query: "*.txt".into(),
            flags,
            sort: SortKey::Name.code(),
            utc_offset: 0,
            offset,
            limit,
            match_options: 0,
        };
        let names = |rows: &[Row]| -> Vec<String> {
            rows.iter()
                .map(|row| String::from_utf8_lossy(&row.path).rsplit(['/', '\\']).next().unwrap().to_owned())
                .collect()
        };
        let Response::Results { rows, .. } = session.answer(&state, search(FRESH, 0, 10)) else { panic!() };
        assert_eq!(names(&rows), ["a.txt", "b.txt", "d.txt"]);
        // Nothing changed yet: nothing moves.
        let Response::Update { total, removed, inserted, updated, .. } =
            session.answer(&state, Request::Update)
        else {
            panic!()
        };
        assert_eq!((total, removed.len(), inserted.len(), updated.len()), (3, 0, 0, 0));
        // A file changed elsewhere (all the time on a whole drive) makes a new snapshot: the numbers of the rows
        // still come from the list the window holds, instead of an error.
        state.apply_live(vec![upsert("other.bin", 3)]);
        let response = session.answer(&state, Request::Hashes { algo: RUN_COUNT, offset: 0, limit: 3 });
        assert_eq!(response, Response::Hashes(vec![Vec::new(); 3]), "no run counts, and no error");

        // a.txt goes, c.txt comes between b and d, b.txt grows, and a file the search does not find changes too.
        state.apply_live(vec![Change::Remove { path: path("a.txt") }]);
        state.apply_live(vec![upsert("c.txt", 1), upsert("b.txt", 50), upsert("other.bin", 9)]);
        let response = session.answer(&state, Request::Update);
        let Response::Update { total, version, removed, inserted, updated, rows } = response else {
            panic!("{response:?}")
        };
        assert_eq!(total, 3);
        assert_eq!(version, state.current.read().unwrap().version);
        assert_eq!(removed, [(0, 0)], "a.txt was first");
        assert_eq!(inserted, [(1, 1)], "c.txt is second in the new list");
        assert_eq!(updated, [(0, 0)], "b.txt is first now, with its new size");
        assert_eq!(names(&rows), ["b.txt", "c.txt"], "in the order of their positions");
        assert_eq!(rows[0].size, 50);
        // The connection's list is the new one: its pages come from it, and a second update finds nothing more.
        let Response::Results { rows, .. } = session.answer(&state, search(0, 0, 10)) else { panic!() };
        assert_eq!(names(&rows), ["b.txt", "c.txt", "d.txt"]);
        let Response::Update { removed, inserted, updated, .. } = session.answer(&state, Request::Update)
        else {
            panic!()
        };
        assert!(removed.is_empty() && inserted.is_empty() && updated.is_empty());
        // After a scan the entries are numbered anew: the window searches again instead.
        assert_eq!(state.rescan(), Response::Done);
        wait_for_scan(&state);
        assert!(matches!(session.answer(&state, Request::Update), Response::Error(_)));
        std::fs::remove_dir_all(root).unwrap();
    }

    #[cfg(windows)]
    #[test]
    fn file_numbers_links_and_size_on_disk_are_asked_of_windows() {
        let root = std::env::temp_dir().join(format!("everywhere-numbers-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        std::fs::create_dir_all(root.join("sub")).unwrap();
        std::fs::write(root.join("big.bin"), vec![1u8; 300_000]).unwrap();
        std::fs::write(root.join("sub").join("small.txt"), b"x").unwrap();
        std::fs::hard_link(root.join("big.bin"), root.join("sub").join("twin.bin")).unwrap();
        let state = folder_index(Some(root.clone()), None);
        assert_eq!(state.rescan(), Response::Done);
        wait_for_scan(&state);
        let names = |query: &str| -> Vec<String> {
            let mut found: Vec<String> = search_paths(&state, query)
                .iter()
                .map(|p| p.rsplit(['/', '\\']).next().unwrap_or(p).to_owned())
                .collect();
            found.sort();
            found
        };
        assert_eq!(names("hard-link-count:2"), ["big.bin", "twin.bin"]);
        assert_eq!(names("size-on-disk:>200kb"), ["big.bin", "twin.bin"]);
        assert_eq!(names("hard-link-filenames:twin.bin"), ["big.bin", "twin.bin"]);
        assert_eq!(names("hard-link-filenames:\\sub\\twin"), ["big.bin", "twin.bin"]);
        let big = everywhere_sys::file_info(&root.join("big.bin")).unwrap().file_id;
        assert_eq!(names(&format!("file-id:{big}")), ["big.bin", "twin.bin"]);
        let sub = everywhere_sys::file_info(&root.join("sub")).unwrap().file_id;
        assert_eq!(names(&format!("parent-file-id:{sub}")), ["small.txt", "twin.bin"]);

        // The columns and the sort.
        let mut session = Session::default();
        let response = session.answer(
            &state,
            Request::Search {
                query: "file:".into(),
                flags: FRESH | DESCENDING,
                sort: SortKey::SizeOnDisk.code(),
                utc_offset: 0,
                offset: 0,
                limit: 10,
                match_options: 0,
            },
        );
        let Response::Results { rows, .. } = response else { panic!("{response:?}") };
        let order: Vec<String> = rows
            .iter()
            .map(|row| String::from_utf8_lossy(&row.path).rsplit(['/', '\\']).next().unwrap().to_owned())
            .collect();
        assert_eq!(order[2], "small.txt", "the largest on disk first: {order:?}");
        for (algo, want) in [(DISK_SIZE, None), (HARD_LINKS, Some(2u64)), (FILE_ID, Some(big))] {
            let Response::Hashes(values) =
                session.answer(&state, Request::Hashes { algo, offset: 0, limit: 3 })
            else {
                panic!("expected numbers");
            };
            assert_eq!(values.len(), 3);
            let first = u64::from_le_bytes(values[0].as_slice().try_into().unwrap());
            match want {
                Some(want) => assert_eq!(first, want, "algo {algo}"),
                None => assert!(first >= 300_000, "size on disk {first}"),
            }
        }
        let Response::Hashes(parents) =
            session.answer(&state, Request::Hashes { algo: PARENT_FILE_ID, offset: 2, limit: 1 })
        else {
            panic!("expected numbers");
        };
        assert_eq!(parents, [sub.to_le_bytes().to_vec()], "small.txt is in sub");
        std::fs::remove_dir_all(root).unwrap();
    }

    #[cfg(windows)]
    #[test]
    fn owner_names_the_account_that_owns_each_file() {
        let root = std::env::temp_dir().join(format!("everywhere-owner-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        std::fs::create_dir_all(&root).unwrap();
        std::fs::write(root.join("mine.txt"), b"x").unwrap();
        let state = folder_index(Some(root.clone()), None);
        assert_eq!(state.rescan(), Response::Done);
        wait_for_scan(&state);
        let mine = |query: &str| search_paths(&state, query).iter().any(|p| p.ends_with("mine.txt"));
        let owner =
            everywhere_sys::account_name(&everywhere_sys::file_owner_sid(&root.join("mine.txt")).unwrap())
                .unwrap();
        let user = owner.rsplit('\\').next().unwrap().to_owned();
        assert!(mine(&format!("owner:{user}")), "{owner}");
        assert!(mine(&format!("owner:\"{}\"", owner.to_uppercase())), "{owner}");
        assert!(!mine(&format!("case:owner:\"{}\"", owner.to_uppercase())) || owner == owner.to_uppercase());
        assert!(!mine("owner:\"NT SERVICE\\TrustedInstaller\""));
        assert!(!mine("owner:everywhere-nobody"));
        std::fs::remove_dir_all(root).unwrap();
    }

    #[cfg(windows)]
    #[test]
    fn type_and_is_running_are_asked_of_windows() {
        let root = std::env::temp_dir().join(format!("everywhere-type-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        std::fs::create_dir_all(root.join("sub")).unwrap();
        std::fs::write(root.join("note.txt"), b"x").unwrap();
        std::fs::write(root.join("odd.everywhere-none"), b"x").unwrap();
        let system = std::env::var("SystemRoot").unwrap();
        std::fs::copy(Path::new(&system).join("System32").join("PING.EXE"), root.join("busy.exe")).unwrap();
        std::fs::copy(Path::new(&system).join("System32").join("PING.EXE"), root.join("idle.exe")).unwrap();
        let mut busy = std::process::Command::new(root.join("busy.exe"))
            .args(["-n", "60", "127.0.0.1"])
            .stdout(std::process::Stdio::null())
            .spawn()
            .unwrap();
        let state = folder_index(Some(root.clone()), None);
        assert_eq!(state.rescan(), Response::Done);
        wait_for_scan(&state);
        let names = |query: &str| -> Vec<String> {
            let mut found: Vec<String> = search_paths(&state, query)
                .iter()
                .map(|p| p.rsplit(['/', '\\']).next().unwrap_or(p).to_owned())
                .collect();
            found.sort();
            found
        };
        let text = everywhere_sys::shell_type_name(Path::new("note.txt"), false).unwrap();
        assert_eq!(names(&format!("type:\"{text}\"")), ["note.txt"]);
        assert_eq!(names("type:\"file folder\" sub"), ["sub"]);
        assert_eq!(names("type:\"file folder\" file:"), Vec::<String>::new());
        assert_eq!(names("type:\"EVERYWHERE-NONE File\""), ["odd.everywhere-none"]);
        assert_eq!(names("case:type:\"everywhere-none file\""), Vec::<String>::new());
        assert_eq!(names("is-running:"), ["busy.exe"]);
        assert_eq!(names("isrunning: ext:exe"), ["busy.exe"]);
        let _ = busy.kill();
        let _ = busy.wait();
        std::fs::remove_dir_all(root).unwrap();
    }

    /// `system-index:` matches what Windows Search returns for the query, within the index (the Start menu's programs,
    /// which Windows indexes by default).
    #[cfg(windows)]
    #[test]
    fn system_index_asks_windows_search() {
        let links = match everywhere_sys::system_index_paths("kind:link") {
            // The service is disabled, as on GitHub's machines.
            Err(error) if error.to_string().contains("0x80070422") => return println!("skipped: {error}"),
            links => links.unwrap(),
        };
        let root = PathBuf::from(std::env::var("ProgramData").unwrap())
            .join(r"Microsoft\Windows\Start Menu\Programs");
        let state = folder_index(Some(root.clone()), None);
        assert_eq!(state.rescan(), Response::Done);
        wait_for_scan(&state);
        let prefix = format!("{}\\", root.display()).to_lowercase();
        let mut want: Vec<String> =
            links.into_iter().map(|p| p.to_lowercase()).filter(|p| p.starts_with(&prefix)).collect();
        want.sort();
        assert!(!want.is_empty(), "Windows Search has no links in {}", root.display());
        // The helper answers 10 at most: compare within one folder whose links Windows Search has.
        let folder = want[0].rsplit_once('\\').map(|(dir, _)| dir.to_owned()).unwrap();
        want.retain(|p| p.rsplit_once('\\').is_some_and(|(dir, _)| dir == folder));
        want.truncate(10);
        let only = format!(" parent:\"{folder}\"");
        let found = |query: &str| -> Vec<String> {
            let mut found: Vec<String> =
                search_paths(&state, query).iter().map(|p| p.replace('/', "\\").to_lowercase()).collect();
            found.sort();
            found
        };
        assert_eq!(found(&format!("system-index:kind:link{only}")), want);
        assert_eq!(found(&format!("si:kind:link{only}")), want);
        assert_eq!(found("si:kind:link !si:kind:link"), Vec::<String>::new());
        assert_eq!(found("si:everywhereneverindexedword"), Vec::<String>::new());
        assert_eq!(found("si*:\"kind:link\""), Vec::<String>::new(), "the quotes go to Windows Search");
    }

    /// The path the window would send for the entry with this name.
    /// The window names a shown path it found gone: the entry is removed when the file system agrees, and kept when
    /// the file is there.
    #[cfg(windows)]
    #[test]
    fn a_path_the_window_found_gone_is_removed() {
        let root = std::env::temp_dir().join(format!("everywhere-gone-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        std::fs::create_dir_all(root.join("sub")).unwrap();
        std::fs::write(root.join("keep.txt"), b"x").unwrap();
        std::fs::write(root.join("sub").join("gone.txt"), b"x").unwrap();
        let state = folder_index(Some(root.clone()), None);
        assert_eq!(state.rescan(), Response::Done);
        wait_for_scan(&state);
        let keep = wire_path_of(&state, "keep.txt");
        let gone = wire_path_of(&state, "gone.txt");
        let sub = wire_path_of(&state, "sub");
        std::fs::remove_dir_all(root.join("sub")).unwrap();
        let mut session = Session::default();
        for path in [&keep, &gone] {
            assert_eq!(
                session.answer(&state, Request::RescanMount { mount_point: path.clone() }),
                Response::Done
            );
        }
        let found = search_paths(&state, "");
        assert!(found.iter().any(|p| p.ends_with("keep.txt")), "a file that is there stays: {found:?}");
        assert!(!found.iter().any(|p| p.ends_with("gone.txt")), "the gone file is removed: {found:?}");
        assert!(found.iter().any(|p| p.as_bytes() == sub.as_slice()), "only the path named: {found:?}");
        std::fs::remove_dir_all(root).unwrap();
    }

    fn wire_path_of(state: &Arc<FolderIndex>, name: &str) -> Vec<u8> {
        search_paths(state, name)
            .into_iter()
            .find(|p| p.ends_with(name))
            .map(String::into_bytes)
            .expect("the entry is found")
    }

    #[test]
    fn folder_search_and_paging_use_the_existing_wire_protocol() {
        let root = std::env::temp_dir().join(format!(
            "everywhere-standalone-{}-{}",
            std::process::id(),
            std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_nanos()
        ));
        std::fs::create_dir(&root).unwrap();
        std::fs::write(root.join("café test.txt"), b"one").unwrap();
        std::fs::write(root.join("second.txt"), b"two").unwrap();
        let state = folder_index(Some(root.clone()), None);
        assert_eq!(state.rescan(), Response::Done);
        wait_for_scan(&state);
        let mut requests = Vec::new();
        for (flags, offset) in [(FRESH, 0), (0, 1)] {
            let search = Request::Search {
                query: format!("parent:\"{}\" ext:txt", root.display()),
                flags,
                sort: SortKey::Name.code(),
                utc_offset: 0,
                offset,
                limit: 1,
                match_options: 0,
            };
            write_frame(&mut requests, &search.encode()).unwrap();
        }
        let mut output = Vec::new();
        serve(&state, requests.as_slice(), &mut output).unwrap();
        let mut replies = output.as_slice();
        for name in ["café test.txt", "second.txt"] {
            let response = read_frame(&mut replies, everywhere_core::proto::MAX_RESPONSE).unwrap().unwrap();
            let Some(Response::Results { total, version, rows, .. }) = Response::decode(&response) else {
                panic!("expected search results");
            };
            assert_eq!((total, version, rows.len()), (2, 1, 1));
            assert!(rows[0].path.ends_with(name.as_bytes()));
        }
        std::fs::remove_dir_all(root).unwrap();
    }

    /// Options > Indexes > Folders and File Lists: an extra folder and a file list's entries are in the index beside the
    /// chosen folder; a folder inside it is not there twice; the monitored ones are watched.
    #[test]
    #[cfg(windows)]
    fn extra_folders_and_file_lists_join_the_index() {
        let base = std::env::temp_dir().join(format!(
            "everywhere-extra-{}-{}",
            std::process::id(),
            std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_nanos()
        ));
        let (main, extra, quiet) = (base.join("main"), base.join("extra"), base.join("quiet"));
        std::fs::create_dir_all(main.join("inner")).unwrap();
        std::fs::create_dir_all(&extra).unwrap();
        std::fs::create_dir_all(&quiet).unwrap();
        std::fs::write(main.join("a.txt"), b"a").unwrap();
        std::fs::write(main.join("inner").join("i.txt"), b"i").unwrap();
        std::fs::write(extra.join("e.txt"), b"e").unwrap();
        std::fs::write(quiet.join("q.txt"), b"q").unwrap();
        let list = base.join("list.efu");
        std::fs::write(&list, "Filename,Size\r\n\"X:\\Listed\\listed-only.txt\",5\r\n").unwrap();
        let config = format!(
            "folder = {}\nfolder = {} | no-monitor | rescan 60\nfolder = {}\nfile-list = {}\n",
            extra.display(),
            quiet.display(),
            main.join("inner").display(),
            list.display()
        );
        let store = local::StoreConfig::parse(&config).unwrap();
        let state = folder_index(Some(main.clone()), None);
        state.set_extra(store.folders, store.file_lists);
        state.rescan();
        wait_for_scan(&state);
        for name in ["a.txt", "e.txt", "q.txt", "listed-only.txt"] {
            assert_eq!(search_paths(&state, name).len(), 1, "{name}");
        }
        assert_eq!(search_paths(&state, "i.txt").len(), 1, "a folder inside the chosen one is there once");
        // The folders the list implies hold the path and are not results, as in Everything.
        assert!(
            search_paths(&state, "Listed folder:").is_empty(),
            "{:?}",
            search_paths(&state, "Listed folder:")
        );
        let listed = search_paths(&state, "listed-only.txt");
        assert!(listed[0].replace('/', "\\").ends_with("X:\\Listed\\listed-only.txt"), "{listed:?}");
        let watched = state.watch_roots();
        assert!(
            watched.contains(&main) && watched.contains(&extra) && !watched.contains(&quiet),
            "{watched:?}"
        );
        assert!(!watched.contains(&main.join("inner")));
        std::fs::remove_dir_all(base).unwrap();
    }

    /// Options > Indexes > Folders: with Index subfolders off only what is directly in the folder is in the index, by the
    /// scan, a change and a rescan alike; Rescan Now and a day and an hour read a folder again that is not followed.
    #[test]
    #[cfg(windows)]
    fn a_folder_without_subfolders_and_its_rescans() {
        let base = std::env::temp_dir().join(format!(
            "everywhere-flat-{}-{}",
            std::process::id(),
            std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_nanos()
        ));
        let (main, flat) = (base.join("main"), base.join("flat"));
        std::fs::create_dir_all(&main).unwrap();
        std::fs::create_dir_all(flat.join("inner")).unwrap();
        std::fs::write(flat.join("top.txt"), b"t").unwrap();
        std::fs::write(flat.join("inner").join("deep.txt"), b"d").unwrap();
        let config = format!("folder = {} | no-monitor | no-subfolders | at sunday 03:00\n", flat.display());
        let folders = local::StoreConfig::parse(&config).unwrap().folders;
        let places = [(flat.clone(), folders[0].schedule.unwrap(), false)];
        let state = folder_index(Some(main.clone()), None);
        state.set_extra(folders, Vec::new());
        state.rescan();
        wait_for_scan(&state);
        let has = |name: &str| search_paths(&state, name).len();
        assert_eq!((has("top.txt"), has("inner"), has("deep.txt")), (1, 1, 0), "the scan");
        // As the watch of a followed folder tells it.
        let wire = |path: &Path| path.to_string_lossy().replace('\\', "/").into_bytes();
        let upsert = |path: &Path| Change::Upsert {
            path: wire(path),
            size: 1,
            mtime: 1,
            flags: 0,
            perm: everywhere_core::Perm { uid: 0, gid: 0, mode: 0 },
            stamps: Default::default(),
        };
        state
            .apply_live(vec![upsert(&flat.join("inner").join("deeper.txt")), upsert(&flat.join("told.txt"))]);
        assert_eq!((has("deeper.txt"), has("told.txt")), (0, 1), "a change");
        let settles = |name: &str, count: usize| {
            let started = std::time::Instant::now();
            while has(name) != count && started.elapsed() < Duration::from_secs(10) {
                std::thread::sleep(Duration::from_millis(20));
            }
            has(name) == count
        };
        std::fs::write(flat.join("new.txt"), b"n").unwrap();
        std::fs::create_dir(flat.join("other")).unwrap();
        std::fs::write(flat.join("other").join("low.txt"), b"l").unwrap();
        let mut session = Session::default();
        let ask = Request::RescanMount { mount_point: wire(&flat) };
        assert_eq!(session.answer(&state, ask), Response::Done);
        assert!(settles("new.txt", 1) && settles("told.txt", 0), "Rescan Now");
        assert_eq!(
            (has("other"), has("low.txt"), has("deep.txt")),
            (1, 0, 0),
            "and it stays without subfolders"
        );
        // A drive that is not in the index is said so.
        let ask = Request::RescanMount { mount_point: b"Q:/".to_vec() };
        assert!(matches!(session.answer(&state, ask), Response::Error(_)));
        // Seen first on a Saturday, it waits for Sunday at three, and is read once then.
        const HOUR: i64 = 3600;
        let saturday = (2 * 24 + 12) * HOUR;
        std::fs::write(flat.join("later.txt"), b"l").unwrap();
        state.rescan_due(&places, saturday);
        state.rescan_due(&places, saturday + 14 * HOUR);
        std::thread::sleep(Duration::from_millis(300));
        assert_eq!(has("later.txt"), 0, "not before its time");
        state.rescan_due(&places, saturday + 16 * HOUR);
        assert!(settles("later.txt", 1), "at its time");
        std::fs::write(flat.join("after.txt"), b"a").unwrap();
        state.rescan_due(&places, saturday + 17 * HOUR);
        std::thread::sleep(Duration::from_millis(300));
        assert_eq!(has("after.txt"), 0, "once");
        std::fs::remove_dir_all(base).unwrap();
    }

    /// What a volume's Include only leaves out of the scan does not come in with a change either.
    #[test]
    #[cfg(windows)]
    fn changes_outside_include_only_stay_out() {
        let base = std::env::temp_dir().join(format!(
            "everywhere-only-{}-{}",
            std::process::id(),
            std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_nanos()
        ));
        std::fs::create_dir_all(base.join("in")).unwrap();
        let drive = &base.to_string_lossy()[..2];
        let store =
            local::StoreConfig::parse(&format!("volume = {drive} | only {}", base.join("in").display()))
                .unwrap();
        let state = folder_index(Some(base.clone()), None);
        state.set_volumes(&store);
        state.rescan();
        wait_for_scan(&state);
        for name in ["in/kept.txt", "left.txt"] {
            state.apply_live(vec![Change::Upsert {
                path: format!("{}/{name}", base.to_string_lossy().replace('\\', "/")).into_bytes(),
                size: 1,
                mtime: 1,
                flags: 0,
                perm: everywhere_core::Perm { uid: 0, gid: 0, mode: 0 },
                stamps: Default::default(),
            }]);
        }
        assert_eq!(search_paths(&state, "kept.txt").len(), 1);
        assert_eq!(search_paths(&state, "left.txt").len(), 0);
        std::fs::remove_dir_all(base).unwrap();
    }

    /// Options > Indexes' volume pages: "Include only" keeps a volume's chosen folders (and the folders holding them),
    /// "Automatically remove offline volumes": a drive the new scan did not find and that is not mounted keeps its
    /// entries from the last index when its kind's offline volumes stay (ReFS, FAT and network by default, as in
    /// Everything); an NTFS one, one of unknown kind, or one that is there but was left out are not kept.
    #[test]
    fn offline_volumes_stay_unless_their_kind_is_removed() {
        let drives = |names: &[&str]| {
            let mut b = everywhere_core::IndexBuilder::new();
            for name in names {
                let root = b
                    .push(name.as_bytes(), everywhere_core::NO_PARENT, 0, 0, everywhere_core::FLAG_DIR)
                    .unwrap();
                b.push(b"a.txt", root, 1, 0, 0).unwrap();
            }
            b.build()
        };
        let previous = drives(&["C:", "D:", "E:", "F:", "G:"]);
        let new = drives(&["C:"]);
        let kinds = parse_volume_kinds(
            "c: ntfs
d: refs
e: ntfs
f: network
",
        );
        let mounted = ["c:".to_owned(), "g:".to_owned()];
        let remove = local::StoreConfig::default().auto_remove_offline;
        // D: (ReFS) and F: (network) stay; E: is NTFS; G: is mounted (left out by its settings); H: is unknown.
        assert_eq!(offline_volumes(&previous, &new, &mounted, &kinds, &remove), ["d:", "f:"]);
        assert_eq!(
            offline_volumes(&previous, &new, &mounted, &kinds, &["refs".into(), "network".into()]),
            ["e:"]
        );
        assert!(offline_volumes(&previous, &previous, &[], &kinds, &[]).is_empty(), "nothing is missing");
    }

    /// Options > Indexes' automatic inclusion, per file system and drive kind, and a `volume` line that includes one.
    #[test]
    #[cfg(windows)]
    fn new_volumes_are_included_by_kind() {
        use everywhere_sys::DriveKind::{Fixed, Network, Other, Removable};
        let store = local::StoreConfig::parse(
            "volume = q:\nauto-include-fixed = refs\nauto-include-removable = fat, ntfs\nauto-include-network = yes",
        )
        .unwrap();
        let none = local::StoreConfig::parse("").unwrap();
        let yes =
            |kind, fs: &str, drive: &str, store: &local::StoreConfig| auto_included(kind, fs, drive, store);
        assert!(yes(Fixed, "refs", "e:", &store) && !yes(Fixed, "refs", "e:", &none));
        assert!(!yes(Fixed, "fat", "e:", &store), "fixed FAT is not chosen");
        assert!(!yes(Fixed, "ntfs", "c:", &store), "fixed NTFS is in the drive scan already");
        assert!(yes(Removable, "fat", "f:", &store) && yes(Removable, "ntfs", "f:", &store));
        assert!(!yes(Removable, "refs", "f:", &store) && !yes(Removable, "", "f:", &store));
        assert!(yes(Network, "", "z:", &store) && !yes(Network, "", "z:", &none));
        assert!(!yes(Other, "fat", "g:", &store));
        assert!(yes(Fixed, "fat", "q:", &store), "a volume line includes it whatever its kind");
    }

    /// Each drive root of a scan carries its volume's label, for `volume-label:`; a root that is no drive has none.
    #[test]
    #[cfg(windows)]
    fn drive_roots_carry_their_volume_labels() {
        let volumes = everywhere_sys::volume_roots().unwrap();
        let mut b = everywhere_core::IndexBuilder::new();
        for v in &volumes {
            b.push(
                v.root.to_string_lossy().as_bytes(),
                everywhere_core::NO_PARENT,
                0,
                0,
                everywhere_core::FLAG_DIR,
            )
            .unwrap();
        }
        b.push(b"Z:\nowhere", everywhere_core::NO_PARENT, 0, 0, everywhere_core::FLAG_DIR).unwrap();
        let index = with_volume_labels(b.build());
        for (id, v) in volumes.iter().enumerate() {
            let want = (!v.label.is_empty()).then_some(v.label.as_str());
            assert_eq!(index.volume_label(id as u32), want, "{}", v.root.display());
        }
        assert_eq!(index.volume_label(volumes.len() as u32), None);
        assert!(volumes.iter().any(|v| !v.label.is_empty()), "no volume here has a label");
    }

    /// "Include in database" off leaves the volume out, and an unmonitored volume is not watched.
    #[test]
    #[cfg(windows)]
    fn volume_settings_shape_the_index() {
        let base = std::env::temp_dir().join(format!(
            "everywhere-volumes-{}-{}",
            std::process::id(),
            std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_nanos()
        ));
        std::fs::create_dir_all(base.join("keep").join("deep")).unwrap();
        std::fs::create_dir_all(base.join("drop")).unwrap();
        std::fs::write(base.join("keep").join("deep").join("kept.txt"), b"k").unwrap();
        std::fs::write(base.join("drop").join("dropped.txt"), b"d").unwrap();
        std::fs::write(base.join("beside.txt"), b"b").unwrap();
        let drive: String = base.to_string_lossy().chars().take(2).collect();
        let state = folder_index(Some(base.clone()), None);
        let only =
            local::StoreConfig::parse(&format!("volume = {drive} | only {}", base.join("keep").display()))
                .unwrap();
        state.set_volumes(&only);
        state.rescan();
        wait_for_scan(&state);
        assert_eq!(search_paths(&state, "kept.txt").len(), 1, "what is in an included folder stays");
        assert_eq!(search_paths(&state, "deep").len(), 1);
        assert!(
            search_paths(&state, "dropped.txt").is_empty() && search_paths(&state, "beside.txt").is_empty(),
            "the rest of the volume goes"
        );
        let out = local::StoreConfig::parse(&format!("volume = {drive} | exclude")).unwrap();
        state.set_volumes(&out);
        state.rescan();
        wait_for_scan(&state);
        assert!(
            search_paths(&state, "kept.txt").is_empty(),
            "a volume left out of the database is not in it"
        );
        let quiet = local::StoreConfig::parse(&format!("volume = {drive} | no-monitor")).unwrap();
        state.set_volumes(&quiet);
        assert!(state.watch_roots().is_empty(), "an unmonitored volume is not watched");
        // auto-include-ntfs = no: a fixed NTFS drive no `volume` line includes is left out, a listed one stays. (The
        // drive modes find the fixed drives; here the list is given, and the index is this folder's.)
        let lower = drive.to_lowercase();
        let choose = local::StoreConfig::parse(&format!("auto-include-ntfs = no\nvolume = {drive}")).unwrap();
        assert_eq!(unlisted_drives(&[lower.clone(), "q:".into()], &choose), ["q:"]);
        let none = local::StoreConfig::parse("auto-include-ntfs = no").unwrap();
        assert_eq!(unlisted_drives(std::slice::from_ref(&lower), &none), std::slice::from_ref(&lower));
        assert!(state.ntfs_left_out(&none).is_empty(), "a chosen folder is indexed as it is");
        state.set_volumes(&local::StoreConfig::default());
        state.rescan();
        wait_for_scan(&state);
        let snapshot = Arc::clone(&state.current.read().unwrap());
        let index = snapshot.index.as_ref().unwrap();
        let kept = state.volume_filtered_with(index.without(&|_| false), &choose, &[]);
        let dropped =
            state.volume_filtered_with(index.without(&|_| false), &none, std::slice::from_ref(&lower));
        assert!(
            kept.len() == index.len() && dropped.is_empty(),
            "the drives left out go from the index, the others stay"
        );
        std::fs::remove_dir_all(base).unwrap();
    }

    /// Options > Indexes > Properties: the background reader reads only the files the page lets it: by folder, by name,
    /// by size, and not a file kept online.
    /// A WAV header with this sample rate and number of channels.
    fn wav(rate: u32, channels: u16) -> Vec<u8> {
        let mut wav = Vec::new();
        wav.extend_from_slice(b"RIFF");
        wav.extend_from_slice(&36u32.to_le_bytes());
        wav.extend_from_slice(b"WAVEfmt ");
        wav.extend_from_slice(&16u32.to_le_bytes());
        wav.extend_from_slice(&1u16.to_le_bytes());
        wav.extend_from_slice(&channels.to_le_bytes());
        wav.extend_from_slice(&rate.to_le_bytes());
        wav.extend_from_slice(&(rate * u32::from(channels)).to_le_bytes());
        wav.extend_from_slice(&channels.to_le_bytes());
        wav.extend_from_slice(&8u16.to_le_bytes());
        wav.extend_from_slice(b"data");
        wav.extend_from_slice(&0u32.to_le_bytes());
        wav
    }

    /// Options > Properties: only the listed properties are kept and searched, the others of a shown row are read from
    /// its file, a fast sort keeps a property's order ready, and another list reads everything again.
    #[test]
    fn the_indexed_properties_are_the_ones_kept() {
        let base = std::env::temp_dir().join(format!(
            "everywhere-indexed-props-{}-{}",
            std::process::id(),
            std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_nanos()
        ));
        std::fs::create_dir_all(base.join("folder")).unwrap();
        std::fs::write(base.join("low.wav"), wav(8000, 1)).unwrap();
        std::fs::write(base.join("high.wav"), wav(16000, 2)).unwrap();
        std::fs::write(base.join("mid.wav"), wav(11025, 2)).unwrap();
        std::fs::write(base.join(".metadata.efu"), "Filename,Title\nfolder,Shelf\nlow.wav,Quiet\n").unwrap();
        let kept = base.join("db");
        let state = folder_index(Some(base.clone()), Some(kept.join("index.db")));
        let rules = |text: &str| local::StoreConfig::parse(text).unwrap().props;
        state.set_property_rules(rules("indexed-properties = Audio Sample Rate; title\nproperty-folders = title\nproperty-no-files = title\nproperty-fast-sort = audio-sample-rate\n",
        ));
        assert_eq!(state.rescan(), Response::Done);
        wait_for_scan(&state);
        while state.read_properties() {}
        let run = |query: &str, sort: SortKey, flags: u8| -> Vec<Row> {
            let request = Request::Search {
                query: query.into(),
                flags: FRESH | flags,
                sort: sort.code(),
                utc_offset: 0,
                offset: 0,
                limit: 100,
                match_options: 0,
            };
            let mut input = Vec::new();
            write_frame(&mut input, &request.encode()).unwrap();
            let mut output = Vec::new();
            serve(&state, input.as_slice(), &mut output).unwrap();
            let response =
                read_frame(&mut output.as_slice(), everywhere_core::proto::MAX_RESPONSE).unwrap().unwrap();
            let Some(Response::Results { rows, .. }) = Response::decode(&response) else { panic!("results") };
            rows
        };
        let name =
            |row: &Row| String::from_utf8_lossy(&row.path).rsplit(['/', '\\']).next().unwrap().to_owned();
        let names = |query: &str| run(query, SortKey::Name, 0).iter().map(name).collect::<Vec<_>>();
        assert_eq!(names("audio-sample-rate:8000"), ["low.wav"], "a listed property is searched");
        assert!(names("audio-channels:2").is_empty(), "one not listed is not kept");
        assert_eq!(names("title:shelf"), ["folder"], "a property kept for folders");
        assert!(names("title:quiet").is_empty(), "and not for files");
        // A shown row has the properties not kept too, read from its file then.
        let before = state.on_demand_reads.load(Ordering::Relaxed);
        let rows = run("ext:wav", SortKey::Name, PROPS);
        let high = rows.iter().find(|row| name(row) == "high.wav").unwrap();
        assert_eq!(high.props.as_ref().map(|p| (p.sample_rate, p.channels)), Some((16000, 2)));
        assert_eq!(state.on_demand_reads.load(Ordering::Relaxed), before + 3);
        run("ext:wav", SortKey::Name, PROPS);
        assert_eq!(
            state.on_demand_reads.load(Ordering::Relaxed),
            before + 3,
            "and remembered while it is the same"
        );
        // The fast sort: made once, used again while nothing changes.
        let by_rate = || {
            run("", SortKey::SampleRate, 0)
                .iter()
                .map(name)
                .filter(|n| n.ends_with(".wav"))
                .collect::<Vec<_>>()
        };
        assert_eq!(by_rate(), ["low.wav", "mid.wav", "high.wav"]);
        assert_eq!(state.prop_order_builds.load(Ordering::Relaxed), 1);
        assert_eq!(by_rate(), ["low.wav", "mid.wav", "high.wav"]);
        assert_eq!(state.prop_order_builds.load(Ordering::Relaxed), 1, "the order kept ready is used");
        // Another list: what was kept is dropped and read again, here every property.
        state.set_property_rules(rules(""));
        assert_eq!(state.props.read().unwrap().held(), 0, "dropped with the settings it was read under");
        while state.read_properties() {}
        assert_eq!(names("audio-channels:2"), ["high.wav", "mid.wav"]);
        assert_eq!(names("title:quiet"), ["low.wav"]);
        // A backend started again with the same settings keeps what it has.
        state.save_properties();
        let again = folder_index(Some(base.clone()), Some(kept.join("index.db")));
        again.set_property_rules(rules(""));
        assert_eq!(search_paths(&again, "audio-channels:2").len(), 2);
        // A file that changes is read again (Everything's "update indexed properties" is not needed for it).
        std::thread::sleep(std::time::Duration::from_millis(20));
        std::fs::write(base.join("low.wav"), wav(22050, 1)).unwrap();
        assert_eq!(state.rescan(), Response::Done);
        wait_for_scan(&state);
        while state.read_properties() {}
        assert_eq!(names("audio-sample-rate:22050"), ["low.wav"], "a changed file is read again");
        assert!(names("audio-sample-rate:8000").is_empty());
        let _ = std::fs::remove_dir_all(&base);
    }

    /// What was read of the files in a folder comes along when it is renamed or moved. The new places are not on the disk
    /// here, so nothing can be read there.
    #[test]
    fn properties_follow_a_moved_folder() {
        let base = std::env::temp_dir().join(format!("everywhere-props-moved-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&base);
        std::fs::create_dir_all(base.join("album")).unwrap();
        std::fs::write(base.join("album").join("one.wav"), wav(8000, 1)).unwrap();
        std::fs::write(base.join("album").join("two.wav"), wav(8000, 1)).unwrap();
        let state = folder_index(Some(base.clone()), None);
        assert_eq!(state.rescan(), Response::Done);
        wait_for_scan(&state);
        while state.read_properties() {}
        let at = |name: &str| base.join(name).to_string_lossy().replace('\\', "/").into_bytes();
        let move_to = |from: &str, to: &str, two: u64| {
            let current = Arc::clone(&state.current.read().unwrap());
            let index = current.index.as_ref().unwrap();
            let mut changes = vec![Change::Remove { path: at(from) }];
            for name in ["", "/one.wav", "/two.wav"] {
                let id = index.find_paths(&[&at(&format!("{from}{name}"))])[0].unwrap();
                changes.push(Change::Upsert {
                    path: at(&format!("{to}{name}")),
                    size: index.size(id) + if name == "/two.wav" { two } else { 0 },
                    mtime: index.mtime(id),
                    flags: index.flags(id),
                    perm: index.perm(id),
                    // As a watch has it.
                    stamps: everywhere_core::Stamps { changed: 0, ..index.stamps(id) },
                });
            }
            drop(current);
            state.apply_live_moved(changes, vec![(at(from), at(to))]);
        };
        // Whether the property reader or a search comes first.
        move_to("album", "other", 0);
        while state.read_properties() {}
        assert_eq!(search_paths(&state, "audio-sample-rate:8000").len(), 2);
        move_to("other", "third", 0);
        let found = search_paths(&state, "audio-sample-rate:8000");
        assert!(found.len() == 2 && found.iter().all(|path| path.contains("third")), "{found:?}");
        // One that is not the same any more is read where it is now.
        move_to("third", "last", 1);
        assert_eq!(search_paths(&state, "audio-sample-rate:8000").len(), 1);
        let _ = std::fs::remove_dir_all(&base);
    }

    /// Not a test but a measurement: a search for a tag in one folder among many whose files are not read yet.
    #[test]
    #[ignore = "a measurement"]
    fn how_long_a_search_for_unread_tags_takes() {
        let base = std::env::temp_dir().join(format!("everywhere-unread-tags-{}", std::process::id()));
        for folder in 0..100 {
            let folder = base.join(format!("album {folder:03}"));
            std::fs::create_dir_all(&folder).unwrap();
            for n in 0..100 {
                std::fs::write(folder.join(format!("{n}.wav")), wav(8000, 1)).unwrap();
            }
        }
        let state = folder_index(Some(base.clone()), None);
        assert_eq!(state.rescan(), Response::Done);
        wait_for_scan(&state);
        let folder = format!("\"{}{}\"", base.join("album 050").display(), std::path::MAIN_SEPARATOR);
        for query in [format!("{folder} audio-sample-rate:8000"), "audio-sample-rate:8000".into()] {
            for again in ["first", "again"] {
                let began = Instant::now();
                let found = search_paths(&state, &query).len();
                let held = state.props.read().unwrap().held();
                println!("{query}, {again}: {:?}, {found} rows, {held} files read so far", began.elapsed());
            }
        }
        let _ = std::fs::remove_dir_all(&base);
    }

    #[test]
    fn the_first_start_saves_the_property_settings() {
        let base = std::env::temp_dir().join(format!("everywhere-props-first-{}", std::process::id()));
        std::fs::create_dir_all(&base).unwrap();
        let data = base.join("not").join("there");
        let state = folder_index(Some(base.clone()), Some(data.join("index-test")));
        state.set_property_rules(local::PropSettings::default());
        let saved = std::fs::read_dir(&data)
            .unwrap()
            .any(|file| file.unwrap().file_name().to_string_lossy().ends_with(".rules"));
        assert!(saved, "in a folder that was not there");
        std::fs::remove_dir_all(base).unwrap();
    }

    #[test]
    fn the_property_reader_keeps_to_the_properties_page() {
        let base = std::env::temp_dir().join(format!(
            "everywhere-props-rules-{}-{}",
            std::process::id(),
            std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_nanos()
        ));
        std::fs::create_dir_all(base.join("music")).unwrap();
        std::fs::create_dir_all(base.join("skip")).unwrap();
        std::fs::write(base.join("music").join("a.mp3"), vec![0u8; 10]).unwrap();
        std::fs::write(base.join("music").join("big.mp3"), vec![0u8; 3 << 20]).unwrap();
        std::fs::write(base.join("music").join("b.flac"), vec![0u8; 10]).unwrap();
        std::fs::write(base.join("skip").join("c.mp3"), vec![0u8; 10]).unwrap();
        std::fs::write(base.join("outside.mp3"), vec![0u8; 10]).unwrap();
        let state = folder_index(Some(base.clone()), None);
        state.rescan();
        wait_for_scan(&state);
        let wanted = |name: &str| {
            let snapshot = Arc::clone(&state.current.read().unwrap());
            let index = snapshot.index.as_ref().unwrap();
            let id = (0..index.len() as u32).find(|&id| index.name(id) == name.as_bytes()).unwrap();
            state.property_wanted(index, id, &index.path_bytes(id))
        };
        assert!(
            wanted("a.mp3") && wanted("b.flac") && wanted("c.mp3") && wanted("big.mp3"),
            "everything without rules"
        );
        let settings = local::StoreConfig::parse(&format!(
            "properties-only-folders = {}\nproperties-exclude-folders = {}\nproperties-only-files = *.mp3\nproperties-max-size = 2\n",
            base.display(),
            base.join("skip").display()
        ))
        .unwrap()
        .props;
        state.set_property_rules(settings);
        assert!(wanted("a.mp3"), "a file the rules let in");
        assert!(!wanted("b.flac") && !wanted("c.mp3") && !wanted("big.mp3"), "by name, by folder, by size");
        let only_music = local::StoreConfig::parse(&format!(
            "properties-only-folders = {}\n",
            base.join("music").display()
        ))
        .unwrap()
        .props;
        state.set_property_rules(only_music);
        assert!(wanted("a.mp3") && !wanted("outside.mp3"), "only the folders named");
        assert!(
            local::PropSettings::default().skip_recall,
            "a file kept online is not downloaded by default"
        );
        std::fs::remove_dir_all(base).unwrap();
    }

    /// Making the name order is most of what a start takes: the one kept with the index is used, and made anew when it is not
    /// that index's.
    #[test]
    fn the_name_order_is_kept_with_the_index() {
        let base = std::env::temp_dir().join(format!("everywhere-kept-names-{}", std::process::id()));
        let (tree, cache) = (base.join("tree"), base.join("index-test.db"));
        std::fs::create_dir_all(&tree).unwrap();
        for name in ["b.txt", "a.txt", "C.txt"] {
            std::fs::write(tree.join(name), b"x").unwrap();
        }
        let state = folder_index(Some(tree.clone()), Some(cache.clone()));
        state.rescan();
        wait_for_scan(&state);
        let kept = names_file(&cache);
        let order_of = |state: &FolderIndex| {
            let snapshot = Arc::clone(&state.current.read().unwrap());
            snapshot.names(snapshot.index.as_ref().unwrap()).clone()
        };
        let entries = Index::load(&cache).unwrap().len();
        assert_eq!(NameOrder::load(&kept, &cache, entries).as_ref(), Some(&order_of(&state)));
        drop(state);
        assert_eq!(order_of(&folder_index(Some(tree.clone()), Some(cache.clone()))).entries(), entries);
        std::fs::write(&kept, b"damaged").unwrap();
        assert_eq!(order_of(&folder_index(Some(tree), Some(cache))).entries(), entries);
        std::fs::remove_dir_all(base).unwrap();
    }

    /// Options > Indexes "fast size sort": the ordering is made ready after the scan and used for a broad size sort,
    /// which then gives the same order a sort without it does.
    #[test]
    fn a_fast_sort_is_kept_ready_and_used() {
        let base = std::env::temp_dir().join(format!(
            "everywhere-fast-sort-{}-{}",
            std::process::id(),
            std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_nanos()
        ));
        std::fs::create_dir_all(&base).unwrap();
        for (name, size) in [("b.txt", 30), ("a.txt", 10), ("c.txt", 20), ("d.txt", 0)] {
            std::fs::write(base.join(name), vec![b'x'; size]).unwrap();
        }
        let state = folder_index(Some(base.clone()), None);
        *state.fast_sorts.write().unwrap() =
            local::StoreConfig::parse("fast-sort = size").unwrap().fast_sorts;
        state.rescan();
        wait_for_scan(&state);
        assert!(state.prepare_fast_sorts(), "the ordering is built once the scan is in");
        assert!(!state.prepare_fast_sorts(), "and not again while nothing changed");
        let sorted = |state: &Arc<FolderIndex>| {
            let request = Request::Search {
                query: "".into(),
                flags: FRESH,
                sort: SortKey::Size.code(),
                utc_offset: 0,
                offset: 0,
                limit: 100,
                match_options: 0,
            };
            let mut input = Vec::new();
            write_frame(&mut input, &request.encode()).unwrap();
            let mut output = Vec::new();
            serve(state, input.as_slice(), &mut output).unwrap();
            let response =
                read_frame(&mut output.as_slice(), everywhere_core::proto::MAX_RESPONSE).unwrap().unwrap();
            let Some(Response::Results { rows, .. }) = Response::decode(&response) else { panic!("results") };
            rows.into_iter()
                .filter(|row| row.flags & everywhere_core::FLAG_DIR == 0)
                .map(|row| String::from_utf8_lossy(&row.path).rsplit(['/', '\\']).next().unwrap().to_owned())
                .collect::<Vec<_>>()
        };
        let hits_before = state.orders.lock().unwrap().hits;
        assert_eq!(sorted(&state), ["d.txt", "a.txt", "c.txt", "b.txt"]);
        assert_eq!(
            state.orders.lock().unwrap().hits,
            hits_before + 1,
            "the sort used the ordering kept ready"
        );
        let index = Arc::clone(&state.current.read().unwrap());
        let epoch = FolderIndex::epoch(&index);
        let ready = |key| state.orders.lock().unwrap().ready(key, epoch);
        let names = index.names(index.index.as_ref().unwrap());
        state.orders.lock().unwrap().prepare(
            index.index.as_ref().unwrap(),
            SortKey::Created,
            epoch,
            Some(&*names),
        );
        state.let_orders_go(Duration::from_secs(60));
        assert!(ready(SortKey::Created) && ready(SortKey::Size), "an order used a moment ago stays");
        state.let_orders_go(Duration::ZERO);
        assert!(!ready(SortKey::Created) && ready(SortKey::Size), "then only the fast sorts do");
        std::fs::remove_dir_all(base).unwrap();
    }

    /// Another order of the last list, which is not searched for again, is the one a new search gives, and the selection
    /// is found in it; also with changes in between, and after another scan.
    #[test]
    fn a_list_in_another_order_is_what_a_search_finds() {
        let mut seed = 11u64;
        let mut next = move |below: u64| {
            seed = seed.wrapping_mul(6364136223846793005).wrapping_add(1442695040888963407);
            (seed >> 33) % below
        };
        let built = |next: &mut dyn FnMut(u64) -> u64| {
            let mut b = everywhere_core::IndexBuilder::new();
            let dir = everywhere_core::FLAG_DIR;
            let root = b.push(b"/made", everywhere_core::NO_PARENT, 0, 1, dir).unwrap();
            // Every entry has another number in the next one, and the same path.
            for i in 0..=next(5) {
                b.push(format!("new {i}").as_bytes(), root, 0, 1, dir).unwrap();
            }
            for d in 0..8usize {
                let folder = b.push(format!("a{d}").as_bytes(), root, 0, next(5) as i64, dir).unwrap();
                for f in 0..60usize {
                    let ext = ["txt", "jpg", "a", ""][(d * 7 + f) % 4];
                    let name = format!("a{}{f}.{ext}", ["", "b", "Z", "é"][(d + f / 3) % 4]);
                    b.push(name.as_bytes(), folder, next(9), next(7) as i64, 0).unwrap();
                }
            }
            Snapshot::of(b.build())
        };
        let state = folder_index(Some(PathBuf::from("/made")), None);
        *state.current.write().unwrap() = Arc::new(Snapshot { version: 1, scan: 1, ..built(&mut next) });
        let sorts = [
            SortKey::Name,
            SortKey::Path,
            SortKey::Size,
            SortKey::Extension,
            SortKey::Modified,
            SortKey::Attributes,
            SortKey::NameLength,
            SortKey::RunCount,
            SortKey::Length,
        ];
        let mut found_again = 0;
        for (query, mix) in
            [("", false), ("", true), ("ext:txt", false), ("a1", true), ("size:>3", false), ("file:", false)]
        {
            let mut session = Session::default();
            let options = Request::SortOptions { mix, then: Vec::new() };
            session.answer(&state, options.clone());
            for step in 0..60u64 {
                if next(5) == 0 {
                    *state.rest_until.lock().unwrap() = None;
                    let (folder, file) = (next(8), next(60));
                    let changes = vec![Change::Upsert {
                        path: format!("/made/a{folder}/a{file}.txt").into_bytes(),
                        size: next(9),
                        mtime: next(7) as i64,
                        flags: 0,
                        perm: everywhere_core::Perm::OPEN,
                        stamps: everywhere_core::Stamps::default(),
                    }];
                    state.apply_live(changes);
                }
                if step == 40 {
                    let current = state.current.read().unwrap();
                    let (version, scan) = (current.version + 1, current.scan + 1);
                    drop(current);
                    *state.current.write().unwrap() =
                        Arc::new(Snapshot { version, scan, ..built(&mut next) });
                }
                let before = session.results.as_ref().map_or(0, |(_, hits, _)| hits.len() as u64);
                if before > 0 && step != 40 && (step == 39 || next(2) == 0) {
                    let first = next(before) as u32;
                    session
                        .answer(&state, Request::Selection { ranges: vec![(first, first + next(4) as u32)] });
                }
                let search = Request::Search {
                    query: query.into(),
                    flags: FRESH | KEEP_SELECTION | if next(2) == 0 { DESCENDING } else { 0 },
                    sort: sorts[next(sorts.len() as u64) as usize].code(),
                    utc_offset: 0,
                    offset: 0,
                    limit: [3, 1000][next(2) as usize],
                    match_options: 0,
                };
                let mut fresh = Session { selected: session.selected.clone(), ..Session::default() };
                fresh.selected_scan = session.selected_scan;
                fresh.answer(&state, options.clone());
                let (got, want) =
                    (session.answer(&state, search.clone()), fresh.answer(&state, search.clone()));
                assert_eq!(got, want, "{query} mix {mix} step {step} {search:?}");
                let Response::Results { selection, .. } = got else { panic!("no results") };
                let snapshot = Arc::clone(&state.current.read().unwrap());
                let index = snapshot.index.as_ref().unwrap();
                let hits = &session.results.as_ref().unwrap().1;
                let wanted: std::collections::HashSet<_> =
                    session.selected.iter().map(|(_, path)| path.clone()).collect();
                let places: Vec<u32> = (0..hits.len() as u32)
                    .filter(|&at| wanted.contains(&index.lookup_path(hits[at as usize])))
                    .collect();
                found_again += usize::from(step == 40 && !places.is_empty());
                assert_eq!(selection, ranges_of(&places));
            }
        }
        assert!(found_again >= 4, "{found_again}");
    }

    /// A change that came while a search looked at the index goes into a copy, and the orderings go on with that one; the
    /// search with the older index has its own list in order all the same, and leaves them alone.
    #[test]
    fn the_orderings_outlive_a_copy_of_the_index() {
        let mut b = everywhere_core::IndexBuilder::new();
        let root = b.push(b"/made", everywhere_core::NO_PARENT, 0, 1, everywhere_core::FLAG_DIR).unwrap();
        for i in 0..1000u64 {
            b.push(format!("f{i}").as_bytes(), root, i * 7919 % 1000, 1, 0).unwrap();
        }
        let state = folder_index(Some(PathBuf::from("/made")), None);
        *state.current.write().unwrap() =
            Arc::new(Snapshot { version: 1, scan: 1, ..Snapshot::of(b.build()) });
        let in_order = |snapshot: &Snapshot| {
            let index = snapshot.index.as_ref().unwrap();
            let mut hits = index.search("", everywhere_core::SearchOptions::default());
            let mut want = hits.clone();
            index.sort_hits_mixed(&mut want, SortKey::Size, true, &|_| None, Some(&snapshot.totals), false);
            assert!(state.order_by(snapshot, index, SortKey::Size, true, false, &mut hits));
            assert_eq!(hits, want);
        };
        let current = || Arc::clone(&state.current.read().unwrap());
        in_order(&current());
        let before = current();
        *state.rest_until.lock().unwrap() = None;
        state.apply_live(vec![
            Change::Upsert {
                path: b"/made/f5".to_vec(),
                size: 5000,
                mtime: 1,
                flags: 0,
                perm: everywhere_core::Perm::OPEN,
                stamps: everywhere_core::Stamps::default(),
            },
            Change::Remove { path: b"/made/f6".to_vec() },
        ]);
        assert_eq!((current().copies, current().version), (1, before.version + 1));
        in_order(&before);
        in_order(&current());
        in_order(&before);
        assert_eq!(state.orders.lock().unwrap().builds, 1, "nothing was sorted again");
    }

    #[test]
    #[cfg(windows)]
    fn the_saved_index_goes_where_the_database_settings_say() {
        let Some(default) = cache_path("manual", &local::StoreConfig::default()) else { return };
        assert!(
            default.ends_with("Everywhere/index-manual.db")
                || default.ends_with("Everywhere\\index-manual.db")
        );
        let folder = std::env::temp_dir().join("everywhere-db-location");
        let moved = local::StoreConfig {
            folder: Some(folder.clone()),
            per_user: true,
            ..local::StoreConfig::default()
        };
        let user: String = std::env::var("USERNAME")
            .unwrap_or_default()
            .chars()
            .filter(|c| c.is_alphanumeric() || matches!(c, '-' | '_' | '.'))
            .collect();
        let expected =
            if user.is_empty() { "index-manual.db".to_string() } else { format!("index-manual-{user}.db") };
        assert_eq!(cache_path("manual", &moved), Some(folder.join(expected)));
    }

    #[test]
    fn a_saved_index_answers_before_the_next_scan() {
        let base = std::env::temp_dir().join(format!(
            "everywhere-standalone-cache-{}-{}",
            std::process::id(),
            std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_nanos()
        ));
        let root = base.join("tree");
        std::fs::create_dir_all(root.join("sub")).unwrap();
        std::fs::write(root.join("remembered.txt"), b"x").unwrap();
        std::fs::write(root.join("sub").join("deep.txt"), b"y").unwrap();
        let cache = base.join("index.db");
        // One run scans the tree and leaves the index behind.
        let first = folder_index(Some(root.clone()), Some(cache.clone()));
        assert_eq!(first.rescan(), Response::Done);
        wait_for_scan(&first);
        assert!(cache.exists(), "the scan saved the index");
        // The next start answers from it at once; no scan is started here.
        let second = folder_index(Some(root.clone()), Some(cache.clone()));
        assert!(second.current.read().unwrap().index.is_some(), "the saved index was loaded");
        assert!(search_paths(&second, "remembered").iter().any(|path| path.ends_with("remembered.txt")));
        // A saved index of another tree is not used.
        let other = base.join("other");
        std::fs::create_dir_all(&other).unwrap();
        let third = folder_index(Some(other.clone()), Some(cache.clone()));
        assert!(third.current.read().unwrap().index.is_none(), "a cache of another tree is ignored");
        // A folder inside the saved tree is a different root, even though the file names it.
        let inside = folder_index(Some(root.join("sub")), Some(cache.clone()));
        assert!(
            inside.current.read().unwrap().index.is_none(),
            "a cache of the parent tree is not used for a subfolder"
        );
        std::fs::remove_dir_all(base).unwrap();
    }

    #[test]
    fn the_database_switches_choose_the_file_and_whether_it_is_loaded_and_saved() {
        let vars = |pairs: &'static [(&'static str, &'static str)]| {
            DatabaseUse::from_vars(|name| {
                pairs.iter().find(|(key, _)| *key == name).map(|(_, value)| std::ffi::OsString::from(value))
            })
        };
        assert_eq!(vars(&[]), DatabaseUse::default());
        let all = vars(&[
            ("EVERYWHERE_DB", "D:/x/mine.db"),
            ("EVERYWHERE_NO_DB", "1"),
            ("EVERYWHERE_DB_READ_ONLY", "1"),
            ("EVERYWHERE_LOAD_DELAY", "250"),
        ]);
        assert_eq!(all.file, Some(PathBuf::from("D:/x/mine.db")));
        assert!(all.no_db && all.read_only);
        assert_eq!(all.load_delay, Duration::from_millis(250));

        let base = std::env::temp_dir().join(format!(
            "everywhere-standalone-dbuse-{}-{}",
            std::process::id(),
            std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_nanos()
        ));
        let root = base.join("tree");
        std::fs::create_dir_all(&root).unwrap();
        std::fs::write(root.join("kept.txt"), b"x").unwrap();
        let open = |cache: &Path, db: DatabaseUse| {
            FolderIndex::with_database(
                Some(root.clone()),
                #[cfg(windows)]
                crate::windows_index::Source::Folder,
                Some(cache.to_path_buf()),
                None,
                &db,
            )
        };
        // -db: the index is kept in the file named, and loaded from it next time.
        let named = base.join("elsewhere").join("named.db");
        let first = open(&named, DatabaseUse { file: Some(named.clone()), ..DatabaseUse::default() });
        assert_eq!(first.rescan(), Response::Done);
        wait_for_scan(&first);
        assert!(named.exists(), "-db saves the index to the file named");
        let modified = std::fs::metadata(&named).unwrap().modified().unwrap();
        // -read-only: loaded, but a scan does not write it.
        let read_only = open(&named, DatabaseUse { read_only: true, ..DatabaseUse::default() });
        assert!(read_only.current.read().unwrap().index.is_some(), "-read-only loads the database");
        std::thread::sleep(Duration::from_millis(50));
        std::fs::write(root.join("new.txt"), b"y").unwrap();
        assert_eq!(read_only.rescan(), Response::Done);
        wait_for_scan(&read_only);
        assert!(search_paths(&read_only, "new.txt").iter().any(|p| p.ends_with("new.txt")));
        assert_eq!(
            std::fs::metadata(&named).unwrap().modified().unwrap(),
            modified,
            "-read-only leaves the file alone"
        );
        // -no-db: neither loaded nor saved.
        let none = open(&named, DatabaseUse { no_db: true, ..DatabaseUse::default() });
        assert!(none.current.read().unwrap().index.is_none(), "-no-db does not load the database");
        assert_eq!(none.rescan(), Response::Done);
        wait_for_scan(&none);
        assert_eq!(
            std::fs::metadata(&named).unwrap().modified().unwrap(),
            modified,
            "-no-db does not save it"
        );
        // -load-delay: a database that appears while the start waits is loaded.
        let late = base.join("late.db");
        let source = named.clone();
        let copy = late.clone();
        let writer = std::thread::spawn(move || {
            std::thread::sleep(Duration::from_millis(300));
            let part = copy.with_extension("part");
            std::fs::copy(source, &part).unwrap();
            std::fs::rename(part, copy).unwrap();
        });
        let waited =
            open(&late, DatabaseUse { load_delay: Duration::from_secs(10), ..DatabaseUse::default() });
        writer.join().unwrap();
        assert!(
            waited.current.read().unwrap().index.is_some(),
            "-load-delay waits for the database to be there"
        );
        let missing = base.join("never.db");
        let started = std::time::Instant::now();
        let gave_up =
            open(&missing, DatabaseUse { load_delay: Duration::from_millis(200), ..DatabaseUse::default() });
        assert!(
            gave_up.current.read().unwrap().index.is_none() && started.elapsed() < Duration::from_secs(5)
        );
        std::fs::remove_dir_all(base).unwrap();
    }

    /// The saved index is a database file of its own per mode, not an opaque hash: the modes are the
    /// four ways the installer can index, and a file made while elevated must not answer a normal one.
    #[cfg(windows)]
    #[test]
    fn the_saved_index_is_a_recognizable_database_file() {
        for kind in ["manual", "administrator", "service", "helper"] {
            let path = cache_path(kind, &local::StoreConfig::default()).unwrap();
            assert!(path.ends_with(format!("Everywhere\\index-{kind}.db")), "{}", path.display());
        }
    }

    /// What a big index with open lists takes while files change, by hand:
    /// `ENTRIES=3000000 cargo test --release -p everywhered lists_and_changes -- --ignored --nocapture`.
    #[cfg(target_os = "linux")]
    #[test]
    #[ignore = "a measurement"]
    fn lists_and_changes_of_a_big_index() {
        let entries: u32 = std::env::var("ENTRIES").ok().and_then(|n| n.parse().ok()).unwrap_or(300_000);
        let memory = |what: &str| {
            let text = std::fs::read_to_string("/proc/self/status").unwrap();
            let of = |name: &str| {
                let line = text.lines().find(|l| l.starts_with(name)).unwrap();
                line.split_whitespace().nth(1).unwrap().parse::<u64>().unwrap() / 1024
            };
            println!("{what}: {} MB now, {} MB at most", of("VmRSS:"), of("VmHWM:"));
        };
        let mut b = everywhere_core::IndexBuilder::new();
        let perm = everywhere_core::Perm::OPEN;
        let stamps = everywhere_core::Stamps { created: 1, accessed: 1, changed: 1, ..Default::default() };
        let dir = everywhere_core::FLAG_DIR;
        let root = b.push_full(b"/made", everywhere_core::NO_PARENT, 0, 1, dir, perm, stamps).unwrap();
        let mut folder = root;
        for n in 1..entries {
            if n % 20 == 1 {
                folder =
                    b.push_full(format!("folder {n}").as_bytes(), root, 0, 1, dir, perm, stamps).unwrap();
            } else {
                let name = format!("some file {:08x}.txt", n.wrapping_mul(2_654_435_761));
                b.push_full(name.as_bytes(), folder, u64::from(n), 1, 0, perm, stamps).unwrap();
            }
        }
        let index = b.build();
        let state = folder_index(Some(PathBuf::from("/made")), None);
        *state.current.write().unwrap() = Arc::new(Snapshot { version: 1, scan: 1, ..Snapshot::of(index) });
        memory("the index");
        let search = |query: &str, sort: SortKey| Request::Search {
            query: query.into(),
            flags: FRESH,
            sort: sort.code(),
            utc_offset: 0,
            offset: 0,
            limit: 50,
            match_options: 0,
        };
        let change = |n: u32| {
            state.apply_live(vec![Change::Upsert {
                path: format!("/made/folder 1/new {n}.txt").into_bytes(),
                size: 5,
                mtime: 2,
                flags: 0,
                perm,
                stamps,
            }]);
        };
        let mut sessions: Vec<Session> = (0..6).map(|_| Session::default()).collect();
        for (n, session) in sessions.iter_mut().enumerate() {
            session.answer(&state, search(&format!("file {n:x}"), SortKey::Name));
            change(n as u32);
        }
        memory("six lists");
        let (mut changed, mut updated, mut searched) = (Duration::ZERO, Duration::ZERO, Duration::ZERO);
        for n in 10..20 {
            *state.rest_until.lock().unwrap() = None;
            let began = Instant::now();
            change(n);
            changed += began.elapsed();
            let began = Instant::now();
            assert!(matches!(sessions[0].answer(&state, Request::Update), Response::Update { .. }));
            updated += began.elapsed();
            let began = Instant::now();
            sessions[1].answer(&state, search("new", SortKey::Name));
            searched += began.elapsed();
        }
        println!("a change {:?}, an update {:?}, a search {:?}", changed / 10, updated / 10, searched / 10);
        memory("after more changes");
        // Every file listed, as a window shows it when nothing is searched, and a click on a row meanwhile.
        for sort in [SortKey::Name, SortKey::Path, SortKey::Size, SortKey::Modified] {
            let mut session = Session::default();
            let mut timed = |request: Request| {
                let began = Instant::now();
                let answer = session.answer(&state, request);
                assert!(!matches!(answer, Response::Error(_)), "{answer:?}");
                began.elapsed()
            };
            let first = timed(search("", sort));
            let click = timed(Request::Selection { ranges: vec![(0, 0)] });
            let size = timed(Request::Hashes { algo: TOTAL_SIZE, offset: 0, limit: 1 });
            *state.rest_until.lock().unwrap() = None;
            change(100 + u32::from(sort.code()));
            let update = timed(Request::Update);
            *state.rest_until.lock().unwrap() = None;
            change(200 + u32::from(sort.code()));
            let again = timed(Request::Update);
            println!("{sort:?}: search {first:?}, click {click:?} + {size:?}, update {update:?}, {again:?}");
        }
        memory("after all files listed");
    }

    /// A batch of changes goes into the one index there is; while a search that takes long looks at it, into a copy that
    /// takes its place, and no search waits for that.
    #[test]
    fn a_change_copies_the_index_only_while_a_search_looks_at_it() {
        let state = folder_index(Some(std::env::temp_dir()), None);
        let at = |state: &FolderIndex| Arc::as_ptr(&state.current.read().unwrap()) as usize;
        let before = at(&state);
        state.change_current(|snapshot| snapshot.version += 1);
        assert_eq!((at(&state), state.current.read().unwrap().copies), (before, 0));
        let looking = Arc::clone(&state.current.read().unwrap());
        state.change_current(|snapshot| {
            assert!(state.current.try_read().is_ok(), "nobody waits for the copy");
            snapshot.version += 1;
        });
        assert_ne!(at(&state), before);
        assert_eq!((looking.version + 1, 1), {
            let now = state.current.read().unwrap();
            (now.version, now.copies)
        });
    }

    /// A list open in a window does not keep an index of its own, and is followed by what changed.
    #[test]
    fn an_open_list_keeps_no_index() {
        let mut b = everywhere_core::IndexBuilder::new();
        let perm = everywhere_core::Perm::OPEN;
        let none = everywhere_core::Stamps::default;
        let dir = everywhere_core::FLAG_DIR;
        let root = b.push_full(b"/made", everywhere_core::NO_PARENT, 0, 1, dir, perm, none()).unwrap();
        let folder = b.push_full(b"a folder", root, 0, 1, dir, perm, none()).unwrap();
        b.push_full(b"a1", folder, 10, 1, 0, perm, none()).unwrap();
        b.push_full(b"a2", root, 20, 1, 0, perm, none()).unwrap();
        let state = folder_index(Some(PathBuf::from("/made")), None);
        *state.current.write().unwrap() =
            Arc::new(Snapshot { version: 1, scan: 1, ..Snapshot::of(b.build()) });
        let upsert = |path: &str, size: u64| Change::Upsert {
            path: path.into(),
            size,
            mtime: 1,
            flags: 0,
            perm,
            stamps: none(),
        };
        for sort in [SortKey::Name, SortKey::Size, SortKey::Path] {
            let mut session = Session::default();
            let search = Request::Search {
                query: "a".into(),
                flags: FRESH,
                sort: sort.code(),
                utc_offset: 0,
                offset: 0,
                limit: 50,
                match_options: 0,
            };
            assert!(matches!(session.answer(&state, search.clone()), Response::Results { .. }));
            assert_eq!(Arc::strong_count(&state.current.read().unwrap()), 1);
            *state.rest_until.lock().unwrap() = None;
            let size = 100 + u64::from(sort.code());
            state.apply_live(vec![
                upsert("/made/a folder/a1", size),
                upsert(&format!("/made/a folder/a new {size}"), 1),
                Change::Remove { path: b"/made/a2".to_vec() },
            ]);
            assert_eq!(state.current.read().unwrap().copies, 0);
            let Response::Update { rows, .. } = session.answer(&state, Request::Update) else {
                panic!("no update")
            };
            let snapshot = Arc::clone(&state.current.read().unwrap());
            let index = snapshot.index.as_ref().unwrap();
            assert_eq!(*snapshot.totals, index.folder_totals());
            // The file with another size, its folder and those above it, and the new one.
            let sent = |name: &str| rows.iter().any(|row| row.path.ends_with(name.as_bytes()));
            assert!(sent("/a1") && sent("/a folder") && sent(&format!("a new {size}")), "{rows:?}");
            let followed = session.results.as_ref().unwrap().1.clone();
            let mut other = Session::default();
            other.answer(&state, search);
            assert_eq!(followed, other.results.as_ref().unwrap().1);
            drop(snapshot);
            // A folder that goes takes what is in it along.
            *state.rest_until.lock().unwrap() = None;
            state.apply_live(vec![Change::Remove { path: b"/made/a folder".to_vec() }]);
            assert!(matches!(session.answer(&state, Request::Update), Response::Update { total: 1, .. }));
            let snapshot = Arc::clone(&state.current.read().unwrap());
            assert_eq!(*snapshot.totals, snapshot.index.as_ref().unwrap().folder_totals());
            drop(snapshot);
            *state.rest_until.lock().unwrap() = None;
            let folder = Change::Upsert {
                path: b"/made/a folder".to_vec(),
                size: 0,
                mtime: 1,
                flags: dir,
                perm,
                stamps: none(),
            };
            state.apply_live(vec![folder, upsert("/made/a folder/a1", 10), upsert("/made/a2", 20)]);
        }
    }

    /// Lists that follow random changes are what a new search finds, in every order, and the rows a window is not told of
    /// are the ones it has.
    #[test]
    fn followed_lists_agree_with_a_new_search_after_random_changes() {
        let mut seed = 0x9e37_79b9_7f4a_7c15u64;
        let mut random = move |below: u64| {
            seed ^= seed << 13;
            seed ^= seed >> 7;
            seed ^= seed << 17;
            seed % below
        };
        let (perm, dir) = (everywhere_core::Perm::OPEN, everywhere_core::FLAG_DIR);
        let mut b = everywhere_core::IndexBuilder::new();
        b.push_full(b"/top", everywhere_core::NO_PARENT, 0, 1, dir, perm, Default::default()).unwrap();
        let state = folder_index(Some(PathBuf::from("/top")), None);
        *state.current.write().unwrap() =
            Arc::new(Snapshot { version: 1, scan: 1, ..Snapshot::of(b.build()) });
        state.set_recent_changes(false);
        let sorts = [SortKey::Name, SortKey::Size, SortKey::Path, SortKey::Modified, SortKey::Extension];
        *state.fast_sorts.write().unwrap() = vec![SortKey::Size, SortKey::Modified];
        let search = |query: &str, sort: SortKey, descending: bool| Request::Search {
            query: query.into(),
            flags: FRESH | MATCH_PATH | if descending { DESCENDING } else { 0 },
            sort: sort.code(),
            utc_offset: 0,
            offset: 0,
            limit: 1000,
            match_options: 0,
        };
        type Shown = Vec<(Vec<u8>, u64, i64)>;
        let shown =
            |rows: &[Row]| -> Shown { rows.iter().map(|r| (r.path.clone(), r.size, r.mtime)).collect() };
        let find = |session: &mut Session, query, sort, descending| {
            let Response::Results { rows, .. } = session.answer(&state, search(query, sort, descending))
            else {
                panic!("no results")
            };
            shown(&rows)
        };
        let mut lists: Vec<_> = sorts
            .iter()
            .flat_map(|&sort| [(sort, false), (sort, true)])
            .flat_map(|(sort, descending)| {
                // By path and name, by the size of files and folders, by what is in a folder, by two at once, and one that
                // is searched anew each time.
                ["top", "size:>60", "child-count:>2", "file: !f1", "f1 | folder:", "count:5 f"]
                    .map(|query| (query, sort, descending))
            })
            .map(|(query, sort, descending)| {
                let mut session = Session::default();
                let rows = find(&mut session, query, sort, descending);
                (query, sort, descending, session, rows)
            })
            .collect();
        for round in 0..150 {
            let changes = (0..=random(6))
                .map(|_| {
                    let folder = format!("/top/d{}", random(5));
                    let file = format!("{folder}/f{}.e{}", random(12), random(3));
                    let of = |path: String, flags: u8, size: u64, mtime: i64| Change::Upsert {
                        path: path.into(),
                        size,
                        mtime,
                        flags,
                        perm,
                        stamps: Default::default(),
                    };
                    match random(10) {
                        0 => Change::Remove { path: folder.into() },
                        1 | 2 => Change::Remove { path: file.into() },
                        3 | 4 => of(folder, dir, 0, random(9) as i64),
                        _ => of(file, 0, random(50), random(9) as i64),
                    }
                })
                .collect();
            *state.rest_until.lock().unwrap() = None;
            state.apply_live(changes);
            let snapshot = Arc::clone(&state.current.read().unwrap());
            assert_eq!(*snapshot.totals, snapshot.index.as_ref().unwrap().folder_totals());
            drop(snapshot);
            for (n, (query, sort, descending, session, had)) in lists.iter_mut().enumerate() {
                // Some fall behind by several changes.
                if random(3) == 0 {
                    continue;
                }
                let Response::Update { total, removed, inserted, updated, rows, .. } =
                    session.answer(&state, Request::Update)
                else {
                    panic!("round {round}: no update")
                };
                // As the window does it: out with the removed, in with the inserted, then the rows sent in order.
                let places = |ranges: &[(u32, u32)]| -> Vec<usize> {
                    ranges.iter().flat_map(|&(first, last)| first as usize..=last as usize).collect()
                };
                for at in places(&removed).into_iter().rev() {
                    had.remove(at);
                }
                let mut at: Vec<(usize, bool)> = places(&inserted).into_iter().map(|p| (p, true)).collect();
                at.extend(places(&updated).into_iter().map(|p| (p, false)));
                at.sort_unstable();
                for ((at, new), row) in at.into_iter().zip(shown(&rows)) {
                    if new {
                        had.insert(at, row);
                    } else {
                        had[at] = row;
                    }
                }
                assert_eq!(had.len() as u64, total);
                let fresh = find(&mut Session::default(), query, *sort, *descending);
                assert_eq!(*had, fresh, "round {round}, list {n}: {query} {sort:?} {descending}");
            }
        }
        assert_eq!(state.current.read().unwrap().copies, 0);
    }

    /// What the property reader read is kept though the index changed meanwhile, and once every file was looked at only
    /// what changed is.
    #[test]
    fn properties_are_read_once_while_files_change() {
        let root = std::env::temp_dir().join(format!("everywhere-props-once-{}", std::process::id()));
        std::fs::create_dir_all(&root).unwrap();
        std::fs::write(root.join("a.wav"), wav(8000, 1)).unwrap();
        let state = folder_index(Some(root.clone()), None);
        state.rescan();
        wait_for_scan(&state);
        while state.read_properties() {}
        let looked = || state.props_looked.lock().unwrap().unwrap();
        let first = looked();
        let generation = || state.props_generation.load(Ordering::Acquire);
        let made = generation();
        assert!(!state.read_properties() && generation() == made && looked() == first);
        std::fs::write(root.join("b.wav"), wav(16000, 1)).unwrap();
        state.apply_live(vec![Change::Upsert {
            path: root.join("b.wav").to_string_lossy().replace('\\', "/").into_bytes(),
            size: 44,
            mtime: 1,
            flags: 0,
            perm: everywhere_core::Perm::OPEN,
            stamps: Default::default(),
        }]);
        assert!(!state.read_properties());
        assert!(generation() > made && looked().1 > first.1);
        assert_eq!(search_paths(&state, "audio-sample-rate:16000").len(), 1);
        std::fs::remove_dir_all(root).unwrap();
    }

    #[test]
    fn live_changes_reach_the_index_without_a_scan() {
        let root = std::env::temp_dir().join(format!(
            "everywhere-standalone-live-{}-{}",
            std::process::id(),
            std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_nanos()
        ));
        std::fs::create_dir_all(&root).unwrap();
        std::fs::write(root.join("first.txt"), b"one").unwrap();
        let state = folder_index(Some(root.clone()), None);
        state.rescan();
        wait_for_scan(&state);
        let before = state.current.read().unwrap().version;

        // What the watch would report for a file written after the scan.
        let index_path = |name: &str| -> Vec<u8> {
            root.join(name)
                .as_os_str()
                .as_encoded_bytes()
                .iter()
                .map(|&byte| if byte == b'\\' { b'/' } else { byte })
                .collect()
        };
        std::fs::write(root.join("second.txt"), b"new").unwrap();
        state.apply_live(vec![Change::Upsert {
            path: index_path("second.txt"),
            size: 3,
            mtime: 1,
            flags: 0,
            perm: everywhere_core::Perm::OPEN,
            stamps: Default::default(),
        }]);
        assert!(
            search_paths(&state, "second").iter().any(|path| path.ends_with("second.txt")),
            "a file added after the scan is found"
        );
        assert!(state.current.read().unwrap().version > before, "the version moves for the next poll");

        std::fs::remove_file(root.join("second.txt")).unwrap();
        state.apply_live(vec![Change::Remove { path: index_path("second.txt") }]);
        assert!(search_paths(&state, "second").is_empty(), "a removal is applied the same way");
        std::fs::remove_dir_all(root).unwrap();
    }

    /// With exclude-hidden on, `attrib +h` on an indexed file takes it out of the index at once, through the folder watch;
    /// `attrib -h` brings it back.
    #[cfg(windows)]
    #[test]
    fn a_file_made_hidden_leaves_the_index_at_once() {
        let base = std::env::temp_dir().join(format!(
            "everywhere-standalone-hide-{}-{}",
            std::process::id(),
            std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_nanos()
        ));
        let root = base.join("tree");
        std::fs::create_dir_all(&root).unwrap();
        std::fs::write(root.join("plain.txt"), b"x").unwrap();
        let config = base.join("everywhered.conf");
        std::fs::write(&config, "http-port = 0\nexclude-hidden = yes\n").unwrap();
        let state = FolderIndex::new(
            Some(root.clone()),
            crate::windows_index::Source::Folder,
            None,
            Some(config.clone()),
        );
        crate::windows_watch::start(&state);
        state.rescan();
        wait_for_scan(&state);
        let found = |state: &Arc<FolderIndex>| !search_paths(state, "plain.txt").is_empty();
        let until = |state: &Arc<FolderIndex>, want: bool| {
            let started = std::time::Instant::now();
            while found(state) != want && started.elapsed() < Duration::from_secs(5) {
                std::thread::sleep(Duration::from_millis(50));
            }
            found(state) == want
        };
        assert!(until(&state, true), "the scan has plain.txt");
        let attrib = |flag: &str| {
            let status =
                std::process::Command::new("attrib").arg(flag).arg(root.join("plain.txt")).status().unwrap();
            assert!(status.success());
        };
        let scans = state.current.read().unwrap().scan;
        attrib("+h");
        assert!(until(&state, false), "made hidden, it leaves the index");
        attrib("-h");
        assert!(until(&state, true), "shown again, it is back");
        assert_eq!(state.current.read().unwrap().scan, scans, "through live changes, not a scan");
        let _ = std::fs::remove_dir_all(base);
    }

    /// A junction made or renamed under a watched folder is a folder, as the scan makes it, and the folder it points at
    /// is not read through it.
    #[cfg(windows)]
    #[test]
    fn a_junction_made_or_renamed_live_is_a_folder() {
        let base = std::env::temp_dir().join(format!(
            "everywhere-standalone-junction-{}-{}",
            std::process::id(),
            std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_nanos()
        ));
        let root = base.join("tree");
        std::fs::create_dir_all(root.join("real")).unwrap();
        std::fs::write(root.join("real").join("inside.txt"), b"x").unwrap();
        let config = base.join("everywhered.conf");
        std::fs::write(&config, "http-port = 0\n").unwrap();
        let state =
            FolderIndex::new(Some(root.clone()), crate::windows_index::Source::Folder, None, Some(config));
        crate::windows_watch::start(&state);
        state.rescan();
        wait_for_scan(&state);
        let until = |query: &str, want: usize| {
            let started = std::time::Instant::now();
            while search_paths(&state, query).len() != want && started.elapsed() < Duration::from_secs(5) {
                std::thread::sleep(Duration::from_millis(50));
            }
            search_paths(&state, query)
        };
        assert_eq!(until("inside.txt", 1).len(), 1, "the scan has the file");
        let scans = state.current.read().unwrap().scan;
        // `mklink /J` needs no privilege.
        let status = std::process::Command::new("cmd")
            .arg("/c")
            .arg("mklink")
            .arg("/J")
            .arg(root.join("link"))
            .arg(root.join("real"))
            .output()
            .unwrap()
            .status;
        assert!(status.success(), "mklink /J failed");
        assert_eq!(until("folder: wfn:link", 1).len(), 1, "a junction made live is a folder");
        assert_eq!(until("inside.txt", 1).len(), 1, "and what it points at is not read through it");
        std::fs::rename(root.join("link"), root.join("moved")).unwrap();
        assert_eq!(until("folder: wfn:moved", 1).len(), 1, "renamed, it is still a folder");
        assert!(until("wfn:link", 0).is_empty(), "under its new name only");
        assert_eq!(until("inside.txt", 1).len(), 1, "and its target is still read once");
        assert_eq!(state.current.read().unwrap().scan, scans, "through live changes, not a scan");
        let _ = std::fs::remove_dir(root.join("moved"));
        let _ = std::fs::remove_dir_all(base);
    }

    /// The config file's `exclude-` lines keep folders, files, hidden and system entries out of every scan and every
    /// live change; a changed file is read again at the next scan.
    #[test]
    fn excluded_paths_stay_out_of_scans_and_live_changes() {
        let base = std::env::temp_dir().join(format!(
            "everywhere-standalone-exclude-{}-{}",
            std::process::id(),
            std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_nanos()
        ));
        let root = base.join("tree");
        std::fs::create_dir_all(root.join("skip")).unwrap();
        std::fs::write(root.join("skip").join("inside.txt"), b"x").unwrap();
        std::fs::write(root.join("keep.txt"), b"x").unwrap();
        std::fs::write(root.join("noise.log"), b"x").unwrap();
        // Hidden is the attribute on Windows, a leading dot elsewhere; system is only the attribute.
        let hidden = if cfg!(windows) { "veiled.txt" } else { ".veiled.txt" };
        std::fs::write(root.join(hidden), b"x").unwrap();
        #[cfg(windows)]
        {
            std::fs::write(root.join("sysfile.txt"), b"x").unwrap();
            let attrib = |flag: &str, name: &str| {
                let status =
                    std::process::Command::new("attrib").arg(flag).arg(root.join(name)).status().unwrap();
                assert!(status.success());
            };
            attrib("+h", hidden);
            attrib("+s", "sysfile.txt");
        }
        // A Windows folder pattern in another case and with the other slash.
        let skip = root.join("skip").to_string_lossy().into_owned();
        let skip = if cfg!(windows) { skip.to_uppercase().replace('\\', "/") } else { skip };
        let config = base.join("everywhered.conf");
        let rules = format!(
            "http-port = 0\nexclude-folder = {skip}\nexclude-files = *.log\nexclude-hidden = yes\nexclude-system = yes\n"
        );
        std::fs::write(&config, &rules).unwrap();
        let state = FolderIndex::new(
            Some(root.clone()),
            #[cfg(windows)]
            crate::windows_index::Source::Folder,
            None,
            Some(config.clone()),
        );
        state.rescan();
        wait_for_scan(&state);
        let names = |state: &Arc<FolderIndex>| -> Vec<String> {
            let mut out: Vec<String> = search_paths(state, "")
                .iter()
                .filter_map(|path| path.rsplit(['/', '\\']).next().map(str::to_owned))
                .collect();
            out.sort();
            out
        };
        assert_eq!(names(&state), ["keep.txt", "tree"], "the scan leaves out what the rules name");

        // Live changes: in the excluded folder, an excluded name, a hidden or system entry; and one that is kept.
        let index_path = |name: &str| -> Vec<u8> {
            root.join(name)
                .as_os_str()
                .as_encoded_bytes()
                .iter()
                .map(|&byte| if byte == b'\\' { b'/' } else { byte })
                .collect()
        };
        let upsert = |name: &str, attrs: u32| Change::Upsert {
            path: index_path(name),
            size: 1,
            mtime: 1,
            flags: 0,
            perm: everywhere_core::Perm::OPEN,
            stamps: everywhere_core::Stamps { attrs, ..Default::default() },
        };
        use everywhere_core::attr;
        state.apply_live(vec![
            upsert("skip/new.txt", attr::ARCHIVE),
            upsert("more.log", attr::ARCHIVE),
            upsert(if cfg!(windows) { "shy.txt" } else { ".shy.txt" }, attr::HIDDEN),
            upsert("added.txt", attr::ARCHIVE),
        ]);
        #[cfg(windows)]
        state.apply_live(vec![upsert("boot.txt", attr::SYSTEM)]);
        assert_eq!(names(&state), ["added.txt", "keep.txt", "tree"], "live changes meet the same rules");
        // The writes kept out were never in the index: no deletion is journaled for them.
        let deleted = |state: &Arc<FolderIndex>| {
            let journal = state.journal.lock().unwrap();
            journal.entries.iter().filter(|e| e.action == everywhere_core::proto::JOURNAL_DELETED).count()
        };
        assert_eq!(deleted(&state), 0, "an excluded write is not a deletion");
        // What is in and then falls under a rule goes out: a file made hidden, and it is journaled as gone.
        #[cfg(windows)]
        {
            state.apply_live(vec![upsert("keep.txt", attr::HIDDEN)]);
            assert_eq!(names(&state), ["added.txt", "tree"], "a file made hidden leaves the index");
            assert_eq!(deleted(&state), 1);
        }

        // Without the rules, the next scan has everything.
        std::fs::write(&config, "http-port = 0\n").unwrap();
        state.rescan();
        wait_for_scan(&state);
        let all = names(&state);
        for name in ["inside.txt", "noise.log", hidden, "skip"] {
            assert!(all.iter().any(|n| n == name), "{name} is back after the rules are gone: {all:?}");
        }
        #[cfg(windows)]
        assert!(all.iter().any(|n| n == "sysfile.txt"));
        std::fs::remove_dir_all(base).unwrap();
    }

    /// A name belongs to the index only when its folder can be listed; a folder that can be entered
    /// but not listed contributes nothing, and a name under a missing folder is not judged.
    #[test]
    fn a_folder_that_cannot_be_listed_shows_no_names() {
        let base = std::env::temp_dir().join(format!(
            "everywhere-listable-{}-{}",
            std::process::id(),
            std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_nanos()
        ));
        let shut = base.join("shut");
        std::fs::create_dir_all(&shut).unwrap();
        std::fs::write(shut.join("b.txt"), b"b").unwrap();
        #[cfg(unix)]
        {
            use std::os::unix::fs::PermissionsExt;
            std::fs::set_permissions(&shut, std::fs::Permissions::from_mode(0o111)).unwrap();
            // root can list anything; on a normal account this is the case the guard exists for.
            if std::fs::read_dir(&shut).is_err() {
                assert!(!parent_is_listable(&shut.join("b.txt")));
            }
            std::fs::set_permissions(&shut, std::fs::Permissions::from_mode(0o755)).unwrap();
        }
        assert!(parent_is_listable(&shut.join("b.txt")));
        assert!(!parent_is_listable(&base.join("missing").join("x.txt")));
        std::fs::remove_dir_all(base).unwrap();
    }

    /// Every indexing mode follows changes: the service and helper modes take the snapshot from
    /// another process, but the same user's process is the one that watches from then on.
    #[cfg(windows)]
    #[test]
    fn every_mode_watches_the_tree_it_indexes() {
        let root = std::env::temp_dir().join(format!(
            "everywhere-watch-roots-{}-{}",
            std::process::id(),
            std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_nanos()
        ));
        std::fs::create_dir_all(&root).unwrap();
        let modes = [
            crate::windows_index::Source::Folder,
            crate::windows_index::Source::Administrator,
            crate::windows_index::Source::Service,
            crate::windows_index::Source::Helper(Arc::new(crate::windows_index::Helper::new(
                "test".into(),
                1,
            ))),
        ];
        for source in modes {
            let state = FolderIndex::new(Some(root.clone()), source, None, None);
            assert_eq!(state.watch_roots(), vec![root.clone()]);
        }
        std::fs::remove_dir_all(root).unwrap();
    }

    /// A page of the list the window holds must not adopt a newer index snapshot: the window sends
    /// the selection as positions of the list it shows, and a new snapshot gives those positions
    /// other files. The refresh that follows a change asks for the new list explicitly.
    #[test]
    fn the_first_scan_does_not_show_every_drive_as_it_comes() {
        assert!(worth_serving(None), "the first drive at once");
        assert!(!worth_serving(Some(Duration::from_secs(5))), "not each of the next ones");
        assert!(worth_serving(Some(Duration::from_secs(90))), "but those of a long scan");
    }

    #[test]
    fn a_replaced_index_goes_without_being_asked_anything() {
        let root =
            std::env::temp_dir().join(format!("everywhere-standalone-replaced-{}", std::process::id()));
        std::fs::create_dir_all(&root).unwrap();
        std::fs::write(root.join("a.txt"), b"x").unwrap();
        let state = folder_index(Some(root.clone()), None);
        state.rescan();
        wait_for_scan(&state);
        let first = Arc::downgrade(&state.current.read().unwrap());
        state.rescan();
        wait_for_scan(&state);
        assert!(first.upgrade().is_some(), "kept for the lists shown from it");
        let started = Instant::now();
        while first.upgrade().is_some() {
            assert!(started.elapsed() < REPLACED_KEPT * 3, "and gone after a while");
            std::thread::sleep(Duration::from_millis(100));
        }
        std::fs::remove_dir_all(root).unwrap();
    }

    #[test]
    fn a_page_keeps_the_list_a_selection_was_made_on() {
        let root = std::env::temp_dir().join(format!(
            "everywhere-standalone-selection-{}-{}",
            std::process::id(),
            std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_nanos()
        ));
        std::fs::create_dir(&root).unwrap();
        for i in 0..100 {
            std::fs::write(root.join(format!("a{i:03}.txt")), b"x").unwrap();
        }
        let state = folder_index(Some(root.clone()), None);
        assert_eq!(state.rescan(), Response::Done);
        wait_for_scan(&state);
        let search = |flags, offset, limit| Request::Search {
            query: "ext:txt".into(),
            flags,
            sort: SortKey::Name.code(),
            utc_offset: 0,
            offset,
            limit,
            match_options: 0,
        };
        let mut session = Session::default();
        let Response::Results { rows, .. } = session.answer(&state, search(FRESH, 0, 100)) else {
            panic!("expected search results");
        };
        let chosen: Vec<Vec<u8>> = rows[90..100].iter().map(|row| row.path.clone()).collect();
        assert_eq!(session.answer(&state, Request::Selection { ranges: vec![(90, 99)] }), Response::Done);
        // A file appears before the selected rows and the index makes a new snapshot.
        std::fs::write(root.join("a050x.txt"), b"x").unwrap();
        assert_eq!(state.rescan(), Response::Done);
        wait_for_scan(&state);
        // The window still shows the old list and asks for a page of it.
        assert!(matches!(session.answer(&state, search(0, 0, 10)), Response::Results { .. }));
        // The refresh sends the same positions first, then asks for the list with the change kept.
        assert_eq!(session.answer(&state, Request::Selection { ranges: vec![(90, 99)] }), Response::Done);
        let Response::Results { selection, rows, .. } =
            session.answer(&state, search(FRESH | KEEP_SELECTION, 0, 101))
        else {
            panic!("expected search results");
        };
        assert_eq!(selection, vec![(91, 100)], "the same ten files, one place later");
        let after: Vec<Vec<u8>> = rows[91..101].iter().map(|row| row.path.clone()).collect();
        assert_eq!(after, chosen);
        std::fs::remove_dir_all(root).unwrap();
    }

    /// The window's steps on a long list with many repeated names: the first page, the pages up to
    /// the last selected row, the selection in three places, then a refresh that keeps it.
    #[test]
    fn a_kept_selection_names_the_same_files_in_a_long_list() {
        let root = std::env::temp_dir().join(format!(
            "everywhere-standalone-long-selection-{}-{}",
            std::process::id(),
            std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_nanos()
        ));
        let names = [
            "aarch64.rs",
            "accel.rs",
            "acl.rs",
            "core_api.rs",
            "lib.rs",
            "mod.rs",
            "main.rs",
            "x86.rs",
            "Build.rs",
            "util.rs",
            "error.rs",
            "tests.rs",
        ];
        for folder in 0..100 {
            let dir =
                root.join(format!("crate{folder:03}")).join(if folder % 2 == 0 { "src" } else { "SRC" });
            std::fs::create_dir_all(&dir).unwrap();
            for name in names {
                std::fs::write(dir.join(name), b"x").unwrap();
            }
        }
        let state = folder_index(Some(root.clone()), None);
        assert_eq!(state.rescan(), Response::Done);
        wait_for_scan(&state);
        let search = |flags, offset, limit| Request::Search {
            query: "ext:rs".into(),
            flags,
            sort: SortKey::Name.code(),
            utc_offset: 0,
            offset,
            limit,
            match_options: 0,
        };
        let mut session = Session::default();
        let mut shown: Vec<Vec<u8>> = Vec::new();
        let Response::Results { rows, total, .. } = session.answer(&state, search(FRESH, 0, 256)) else {
            panic!("expected search results");
        };
        assert_eq!(total, 1200);
        shown.extend(rows.into_iter().map(|row| row.path));
        for page in 1..4 {
            let Response::Results { rows, .. } = session.answer(&state, search(0, page * 256, 256)) else {
                panic!("expected a page");
            };
            shown.extend(rows.into_iter().map(|row| row.path));
        }
        let ranges = vec![(5, 9), (400, 400), (900, 940)];
        let chosen: std::collections::BTreeSet<Vec<u8>> =
            ranges.iter().flat_map(|&(a, b)| shown[a as usize..=b as usize].iter().cloned()).collect();
        assert_eq!(chosen.len(), 47);
        for _ in 0..2 {
            assert_eq!(session.answer(&state, Request::Selection { ranges: ranges.clone() }), Response::Done);
            let Response::Results { selection, rows, .. } =
                session.answer(&state, search(FRESH | KEEP_SELECTION, 0, 256))
            else {
                panic!("expected search results");
            };
            let mut list: Vec<Vec<u8>> = rows.into_iter().map(|row| row.path).collect();
            for page in 1..4 {
                let Response::Results { rows, .. } = session.answer(&state, search(0, page * 256, 256))
                else {
                    panic!("expected a page");
                };
                list.extend(rows.into_iter().map(|row| row.path));
            }
            let after: std::collections::BTreeSet<Vec<u8>> =
                selection.iter().flat_map(|&(a, b)| list[a as usize..=b as usize].iter().cloned()).collect();
            assert_eq!(after, chosen);
            assert_eq!(list, shown, "the same list in the same order");
        }
        std::fs::remove_dir_all(root).unwrap();
    }

    /// Without diacritics an accented search finds the plain name too, as the engine does.
    #[test]
    fn an_accented_search_finds_the_plain_name() {
        let root = std::env::temp_dir().join(format!(
            "everywhere-standalone-accents-{}-{}",
            std::process::id(),
            std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_nanos()
        ));
        std::fs::create_dir(&root).unwrap();
        for name in ["café.txt", "cafe.txt"] {
            std::fs::write(root.join(name), b"x").unwrap();
        }
        let state = folder_index(Some(root.clone()), None);
        assert_eq!(state.rescan(), Response::Done);
        wait_for_scan(&state);
        // Two more that come after the scan, as live changes.
        let index_path = |name: &str| -> Vec<u8> {
            root.join(name)
                .as_os_str()
                .as_encoded_bytes()
                .iter()
                .map(|&byte| if byte == b'\\' { b'/' } else { byte })
                .collect()
        };
        let mut changes = Vec::new();
        for name in ["late-café.txt", "late-cafe.txt"] {
            std::fs::write(root.join(name), b"x").unwrap();
            changes.push(Change::Upsert {
                path: index_path(name),
                size: 1,
                mtime: 1,
                flags: 0,
                perm: everywhere_core::Perm::OPEN,
                stamps: Default::default(),
            });
        }
        state.apply_live(changes);
        let mut session = Session::default();
        for (query, found) in [("café", 4), ("cafe", 4), ("late-café", 2), ("late-cafe", 2)] {
            let Response::Results { total, .. } = session.answer(
                &state,
                Request::Search {
                    query: query.into(),
                    flags: FRESH,
                    sort: SortKey::Name.code(),
                    utc_offset: 0,
                    offset: 0,
                    limit: 10,
                    match_options: 0,
                },
            ) else {
                panic!("expected search results");
            };
            assert_eq!(total, found, "{query}");
        }
        std::fs::remove_dir_all(root).unwrap();
    }

    /// Mix Files and Folders reaches the search on the connection that asked for it.
    #[test]
    fn sort_options_mix_folders_among_files() {
        let root = std::env::temp_dir().join(format!(
            "everywhere-standalone-mix-{}-{}",
            std::process::id(),
            std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_nanos()
        ));
        std::fs::create_dir(&root).unwrap();
        for name in ["a_folder", "b.txt", "m_folder", "n.txt", "z.txt"] {
            if name.ends_with(".txt") {
                std::fs::write(root.join(name), b"x").unwrap();
            } else {
                std::fs::create_dir(root.join(name)).unwrap();
            }
        }
        let state = folder_index(Some(root.clone()), None);
        state.rescan();
        wait_for_scan(&state);
        let search = Request::Search {
            query: String::new(),
            flags: FRESH,
            sort: SortKey::Name.code(),
            utc_offset: 0,
            offset: 0,
            limit: 100,
            match_options: 0,
        };
        let late = |rows: &[Row]| {
            let mut file = false;
            let mut late = 0;
            for row in rows {
                if row.flags & everywhere_core::FLAG_DIR == 0 {
                    file = true;
                } else if file {
                    late += 1;
                }
            }
            late
        };
        let mut session = Session::default();
        assert_eq!(
            session.answer(&state, Request::SortOptions { mix: true, then: Vec::new() }),
            Response::Done
        );
        let Response::Results { rows, .. } = session.answer(&state, search.clone()) else {
            panic!("expected search results");
        };
        assert!(late(&rows) > 0, "a folder comes after a file when they are mixed");
        assert_eq!(
            session.answer(&state, Request::SortOptions { mix: false, then: Vec::new() }),
            Response::Done
        );
        let Response::Results { rows, .. } = session.answer(&state, search) else {
            panic!("expected search results");
        };
        assert_eq!(late(&rows), 0, "without mixing every folder comes first");
        std::fs::remove_dir_all(root).unwrap();
    }

    fn journal_page(
        state: &Arc<FolderIndex>,
        action: u8,
        query: &str,
        before: u64,
        limit: u32,
    ) -> Vec<everywhere_core::proto::JournalEntry> {
        let request = Request::Journal { action, query: query.into(), before, after: 0, limit };
        let mut input = Vec::new();
        write_frame(&mut input, &request.encode()).unwrap();
        let mut output = Vec::new();
        serve(state, input.as_slice(), &mut output).unwrap();
        let response =
            read_frame(&mut output.as_slice(), everywhere_core::proto::MAX_RESPONSE).unwrap().unwrap();
        let Some(Response::Journal(entries)) = Response::decode(&response) else {
            panic!("expected journal entries");
        };
        entries
    }

    /// A file made while a scan runs is a creation, though the fresh index the waiting change lands on already has it.
    #[test]
    fn a_file_made_during_a_scan_is_journaled_as_created() {
        use everywhere_core::proto::{JOURNAL_CREATED, JOURNAL_MODIFIED};
        let root = std::env::temp_dir().join(format!(
            "everywhere-journal-scan-{}-{}",
            std::process::id(),
            std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_nanos()
        ));
        std::fs::create_dir_all(&root).unwrap();
        std::fs::write(root.join("old.txt"), b"one").unwrap();
        let state = folder_index(Some(root.clone()), None);
        assert_eq!(state.rescan(), Response::Done);
        wait_for_scan(&state);
        let path: Vec<u8> = root.join("made.txt").to_string_lossy().replace('\\', "/").into_bytes();
        std::fs::write(root.join("made.txt"), b"two").unwrap();
        let upsert = || Change::Upsert {
            path: path.clone(),
            size: 3,
            mtime: 1,
            flags: 0,
            perm: everywhere_core::Perm::OPEN,
            stamps: Default::default(),
        };
        // Made and written again while a scan runs: the changes wait for it.
        state.scanning.store(true, Ordering::Release);
        state.apply_live(vec![upsert()]);
        state.apply_live(vec![upsert()]);
        state.scanning.store(false, Ordering::Release);
        // The scan that ends reads the file itself, then the waiting changes are applied on top.
        assert_eq!(state.rescan(), Response::Done);
        wait_for_scan(&state);
        state.apply_live(Vec::new());
        let actions: Vec<u8> =
            journal_page(&state, 0, "made.txt", 0, 100).iter().map(|entry| entry.action).collect();
        assert_eq!(actions, [JOURNAL_MODIFIED, JOURNAL_CREATED], "newest first, journaled once each");
        assert_eq!(search_paths(&state, "made.txt").len(), 1);
        std::fs::remove_dir_all(root).unwrap();
    }

    /// A file made while a scan runs is found at once, in the index being served, and still after the scan, which may
    /// have read the folder before it was made: the change is applied again to the fresh index before it is served.
    #[test]
    fn a_file_made_during_a_scan_is_found_at_once_and_after_it() {
        let root = std::env::temp_dir().join(format!(
            "everywhere-live-scan-{}-{}",
            std::process::id(),
            std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_nanos()
        ));
        std::fs::create_dir_all(&root).unwrap();
        std::fs::write(root.join("old.txt"), b"one").unwrap();
        let state = folder_index(Some(root.clone()), None);
        assert_eq!(state.rescan(), Response::Done);
        wait_for_scan(&state);
        let version = || state.current.read().unwrap().version;
        // Not on disk: only the change says it is there, as when the scan read the folder before the file was made.
        let path: Vec<u8> = root.join("made.txt").to_string_lossy().replace('\\', "/").into_bytes();
        let made = Change::Upsert {
            path,
            size: 3,
            mtime: 1,
            flags: 0,
            perm: everywhere_core::Perm::OPEN,
            stamps: Default::default(),
        };
        let before = version();
        state.scanning.store(true, Ordering::Release);
        state.apply_live(vec![made]);
        assert_eq!(search_paths(&state, "made.txt").len(), 1, "found while the scan runs");
        let during = version();
        assert!(during > before, "a new version for the window to follow");
        state.scanning.store(false, Ordering::Release);
        assert_eq!(state.rescan(), Response::Done);
        wait_for_scan(&state);
        assert_eq!(search_paths(&state, "made.txt").len(), 1, "applied again to the fresh index");
        assert_eq!(search_paths(&state, "old.txt").len(), 1);
        assert!(version() > during, "the fresh index comes after the live versions");
        std::fs::remove_dir_all(root).unwrap();
    }

    /// A rename or a move is one entry that keeps where the item was; a folder's contents come along without entries.
    #[test]
    fn renames_and_moves_are_journaled_with_the_old_path() {
        use everywhere_core::proto::{JOURNAL_MOVED, JOURNAL_RENAMED};
        let base = std::env::temp_dir().join(format!(
            "everywhere-journal-moves-{}-{}",
            std::process::id(),
            std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_nanos()
        ));
        let root = base.join("tree");
        std::fs::create_dir_all(root.join("sub")).unwrap();
        std::fs::create_dir_all(root.join("box")).unwrap();
        std::fs::write(root.join("a.txt"), b"one").unwrap();
        std::fs::write(root.join("box").join("in.txt"), b"two").unwrap();
        let cache = base.join("index.db");
        let state = folder_index(Some(root.clone()), Some(cache.clone()));
        assert_eq!(state.rescan(), Response::Done);
        wait_for_scan(&state);
        let at = |name: &str| -> Vec<u8> {
            root.join(name)
                .as_os_str()
                .as_encoded_bytes()
                .iter()
                .map(|&b| if b == b'\\' { b'/' } else { b })
                .collect()
        };
        let upsert = |name: &str, flags: u8| Change::Upsert {
            path: at(name),
            size: 3,
            mtime: 1,
            flags,
            perm: everywhere_core::Perm::OPEN,
            stamps: Default::default(),
        };
        let remove = |name: &str| Change::Remove { path: at(name) };
        state.apply_live_moved(vec![remove("a.txt"), upsert("b.txt", 0)], vec![(at("a.txt"), at("b.txt"))]);
        state.apply_live_moved(
            vec![remove("b.txt"), upsert("sub/b.txt", 0)],
            vec![(at("b.txt"), at("sub/b.txt"))],
        );
        state.apply_live_moved(
            vec![remove("box"), upsert("crate", everywhere_core::FLAG_DIR), upsert("crate/in.txt", 0)],
            vec![(at("box"), at("crate"))],
        );
        let all = journal_page(&state, 0, "", 0, 100);
        let seen: Vec<(u8, Vec<u8>, Vec<u8>)> =
            all.iter().map(|e| (e.action, e.path.clone(), e.old.clone())).collect();
        assert_eq!(
            seen,
            [
                (JOURNAL_RENAMED, at("crate"), at("box")),
                (JOURNAL_MOVED, at("sub/b.txt"), at("b.txt")),
                (JOURNAL_RENAMED, at("b.txt"), at("a.txt")),
            ],
            "newest first, one entry each"
        );
        assert_eq!(journal_page(&state, JOURNAL_MOVED, "", 0, 100).len(), 1);
        // The index followed: the old names are gone, the new ones there.
        assert!(
            state
                .current
                .read()
                .unwrap()
                .index
                .as_ref()
                .unwrap()
                .find_paths(&[at("crate/in.txt").as_slice()])[0]
                .is_some()
        );
        // A move whose removal came in the batch before: the deletion journaled then becomes the move.
        state.apply_live(vec![remove("sub/b.txt")]);
        assert_eq!(journal_page(&state, 0, "", 0, 1)[0].action, everywhere_core::proto::JOURNAL_DELETED);
        state.apply_live_moved(vec![upsert("crate/b.txt", 0)], vec![(at("sub/b.txt"), at("crate/b.txt"))]);
        let newest = journal_page(&state, 0, "", 0, 2);
        assert_eq!((newest[0].action, newest[0].old.clone()), (JOURNAL_MOVED, at("sub/b.txt")));
        assert_eq!(newest[1].action, JOURNAL_RENAMED, "the deletion is gone");
        // A rename that is not in the batch is journaled as before.
        state.apply_live_moved(vec![upsert("c.txt", 0)], vec![(at("x.txt"), at("c.txt"))]);
        assert_eq!(journal_page(&state, 0, "", 0, 1)[0].action, everywhere_core::proto::JOURNAL_CREATED);
        // Kept across a restart.
        state.save_journal();
        let all = journal_page(&state, 0, "", 0, 100);
        let again = folder_index(Some(root.clone()), Some(cache));
        assert_eq!(journal_page(&again, 0, "", 0, 100), all);
        std::fs::remove_dir_all(base).unwrap();
    }

    /// Live changes are recorded with the action the index sees, newest first, and kept in `journal.db`.
    #[test]
    fn the_journal_lists_live_changes_and_is_kept() {
        use everywhere_core::proto::{JOURNAL_CREATED, JOURNAL_DELETED, JOURNAL_MODIFIED};
        let base = std::env::temp_dir().join(format!(
            "everywhere-journal-{}-{}",
            std::process::id(),
            std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_nanos()
        ));
        let root = base.join("tree");
        std::fs::create_dir_all(&root).unwrap();
        std::fs::write(root.join("kept.txt"), b"one").unwrap();
        std::fs::write(root.join("gone.txt"), b"two").unwrap();
        let cache = base.join("index.db");
        let state = folder_index(Some(root.clone()), Some(cache.clone()));
        assert_eq!(state.rescan(), Response::Done);
        wait_for_scan(&state);
        let index_path = |name: &str| -> Vec<u8> {
            root.join(name)
                .as_os_str()
                .as_encoded_bytes()
                .iter()
                .map(|&byte| if byte == b'\\' { b'/' } else { byte })
                .collect()
        };
        let upsert = |name: &str, size: u64| Change::Upsert {
            path: index_path(name),
            size,
            mtime: 1,
            flags: 0,
            perm: everywhere_core::Perm::OPEN,
            stamps: Default::default(),
        };
        // A new file, an existing one written again, and a file removed: one batch each, so their order is known.
        state.apply_live(vec![upsert("new.txt", 3)]);
        state.apply_live(vec![upsert("kept.txt", 4)]);
        state.apply_live(vec![Change::Remove { path: index_path("gone.txt") }]);

        let all = journal_page(&state, 0, "", 0, 100);
        let actions: Vec<u8> = all.iter().map(|entry| entry.action).collect();
        assert_eq!(actions, [JOURNAL_DELETED, JOURNAL_MODIFIED, JOURNAL_CREATED], "newest first");
        assert!(all[0].path.ends_with(b"gone.txt"));
        assert!(all[1].path.ends_with(b"kept.txt"));
        assert!(all[2].path.ends_with(b"new.txt"));
        assert!(all.windows(2).all(|pair| pair[0].id > pair[1].id));

        let created = journal_page(&state, JOURNAL_CREATED, "", 0, 100);
        assert_eq!(created.len(), 1);
        assert!(created[0].path.ends_with(b"new.txt"));
        let kept = journal_page(&state, 0, "KEPT", 0, 100);
        assert_eq!(kept.len(), 1);
        assert_eq!(kept[0].action, JOURNAL_MODIFIED);
        assert!(kept[0].path.ends_with(b"kept.txt"));

        // Older than the second entry: only the creation is left.
        let first_page = journal_page(&state, 0, "", 0, 2);
        assert_eq!(first_page.len(), 2);
        let older = journal_page(&state, 0, "", first_page[1].id, 100);
        assert_eq!(older.len(), 1);
        assert_eq!(older[0].action, JOURNAL_CREATED);
        assert!(older[0].path.ends_with(b"new.txt"));

        // A backend started again with the same cache reads the journal back.
        state.save_journal();
        // Its own files writing are not changes: they would be journaled and saved again, for ever.
        let version = state.current.read().unwrap().version;
        let own =
            |path: &Path| Change::Remove { path: path.to_string_lossy().replace('\\', "/").into_bytes() };
        let mut temporary = cache.as_os_str().to_owned();
        temporary.push(".tmp");
        state.apply_live(vec![
            own(&base.join("JOURNAL.db")),
            own(&base.join("journal.tmp")),
            own(&base.join("journal.db.tmp")),
            own(&base.join("runs.tmp")),
            own(&base.join("runs.db.tmp")),
            own(Path::new(&temporary)),
            own(&base),
        ]);
        assert_eq!(state.current.read().unwrap().version, version, "the index did not change");
        assert_eq!(journal_page(&state, 0, "", 0, 100), all);
        let again = folder_index(Some(root.clone()), Some(cache));
        assert_eq!(journal_page(&again, 0, "", 0, 100), all);
        std::fs::remove_dir_all(base).unwrap();
    }

    /// The whole path on Windows: the system reports a new file, the backend applies it, a search
    /// finds it, with no scan in between.
    #[cfg(windows)]
    #[test]
    fn the_watch_brings_a_new_file_into_the_index() {
        let root = std::env::temp_dir().join(format!(
            "everywhere-standalone-watched-{}-{}",
            std::process::id(),
            std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_nanos()
        ));
        std::fs::create_dir_all(&root).unwrap();
        std::fs::write(root.join("before.txt"), b"x").unwrap();
        let state = folder_index(Some(root.clone()), None);
        state.rescan();
        wait_for_scan(&state);
        crate::windows_watch::start(&state);
        // Give the watch a moment to open before changing anything.
        std::thread::sleep(Duration::from_millis(300));
        std::fs::write(root.join("watched.txt"), b"y").unwrap();
        let started = std::time::Instant::now();
        loop {
            if search_paths(&state, "watched").iter().any(|path| path.ends_with("watched.txt")) {
                break;
            }
            assert!(
                started.elapsed() < Duration::from_secs(10),
                "the watch brought the new file into the index"
            );
            std::thread::sleep(Duration::from_millis(50));
        }
        std::fs::remove_dir_all(root).unwrap();
    }

    /// #97: a file another program keeps open and writes to has its current size when the folders are read. (Live, a
    /// folder watch is not told until the file is closed, as with Everything's folder indexes; the journal is, see
    /// `usn_replays_a_restart_and_follows_live_changes`.)
    #[cfg(windows)]
    #[test]
    fn a_file_kept_open_has_its_size_when_read() {
        use std::io::Write;
        let root = std::env::temp_dir().join(format!(
            "everywhere-standalone-growing-{}-{}",
            std::process::id(),
            std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_nanos()
        ));
        std::fs::create_dir_all(&root).unwrap();
        let mut open = std::fs::File::create(root.join("growing.log")).unwrap();
        open.write_all(&[b'x'; 100_000]).unwrap();
        open.flush().unwrap();
        let state = folder_index(Some(root.clone()), None);
        state.rescan();
        wait_for_scan(&state);
        let found = search_paths(&state, "growing.log size:100000").len();
        drop(open);
        std::fs::remove_dir_all(root).unwrap();
        assert_eq!(found, 1, "the scan read the open file's size");
    }

    /// A live change reaches the index and the journal while a window's session keeps the list it showed; that list
    /// stays as it was until the session searches again.
    #[test]
    fn a_live_change_lands_while_a_session_keeps_its_list() {
        let root = std::env::temp_dir().join(format!(
            "everywhere-standalone-held-{}-{}",
            std::process::id(),
            std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_nanos()
        ));
        std::fs::create_dir_all(&root).unwrap();
        std::fs::write(root.join("a.txt"), b"x").unwrap();
        let state = folder_index(Some(root.clone()), None);
        state.rescan();
        wait_for_scan(&state);
        let search = |flags| Request::Search {
            query: "ext:txt".into(),
            flags,
            sort: SortKey::Name.code(),
            utc_offset: 0,
            offset: 0,
            limit: 100,
            match_options: 0,
        };
        let mut session = Session::default();
        let Response::Results { total, .. } = session.answer(&state, search(FRESH)) else {
            panic!("results")
        };
        assert_eq!(total, 1);
        let new = root.join("b.txt");
        std::fs::write(&new, b"y").unwrap();
        let path: Vec<u8> = new.to_string_lossy().replace('\\', "/").into_bytes();
        state.apply_live(vec![Change::Upsert {
            path: path.clone(),
            size: 1,
            mtime: 0,
            flags: 0,
            perm: everywhere_core::Perm::OPEN,
            stamps: everywhere_core::Stamps::default(),
        }]);
        let Response::Results { total, .. } = session.answer(&state, search(0)) else { panic!("results") };
        assert_eq!(total, 1, "a page of the list the session holds is unchanged");
        let Response::Results { total, .. } = session.answer(&state, search(FRESH)) else {
            panic!("results")
        };
        assert_eq!(total, 2, "the change reached the index while the session held its list");
        assert!(journal_page(&state, JOURNAL_CREATED, "b.txt", 0, 10).iter().any(|e| e.path == path));
        std::fs::remove_dir_all(root).unwrap();
    }

    #[cfg(windows)]
    fn watched_folder(name: &str) -> (Arc<FolderIndex>, PathBuf) {
        let root = std::env::temp_dir().join(format!(
            "everywhere-standalone-{name}-{}-{}",
            std::process::id(),
            std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_nanos()
        ));
        std::fs::create_dir_all(&root).unwrap();
        let state = folder_index(Some(root.clone()), None);
        (state, root)
    }

    /// Changes that come while the backend is busy wait outside the system's buffer: none is lost, and nothing is
    /// scanned again for them.
    #[cfg(windows)]
    #[test]
    fn a_burst_while_the_backend_is_busy_needs_no_scan() {
        let (state, root) = watched_folder("burst");
        crate::windows_watch::start(&state);
        state.rescan();
        wait_for_scan(&state);
        std::thread::sleep(Duration::from_millis(300));
        let before = state.current.read().unwrap().scan;
        {
            // The first batch waits on this lock; the names of the rest take several times the buffer.
            let _held = state.live_lock.lock().unwrap();
            std::fs::write(root.join("first.txt"), b"x").unwrap();
            std::thread::sleep(Duration::from_millis(300));
            for i in 0..1500 {
                std::fs::write(root.join(format!("burst-file-with-a-long-name-{i:05}.txt")), b"x").unwrap();
            }
        }
        let started = std::time::Instant::now();
        loop {
            let current = Arc::clone(&state.current.read().unwrap());
            let index = current.index.as_ref().unwrap();
            let found = index.search("burst-file-with-a-long-name", Default::default()).len();
            assert_eq!(current.scan, before, "nothing is scanned again");
            if found == 1500 {
                break;
            }
            assert!(started.elapsed() < Duration::from_secs(15), "only {found} of 1500 were found");
            drop(current);
            std::thread::sleep(Duration::from_millis(50));
        }
        let _ = std::fs::remove_dir_all(&root);
    }

    /// Files made one after the other come in a batch each: what waits goes in together, as one version of the
    /// index (each can cost a copy of it), and a full buffer among them is still seen.
    #[cfg(windows)]
    #[test]
    fn batches_that_wait_go_in_together() {
        let (state, root) = watched_folder("together");
        state.rescan();
        wait_for_scan(&state);
        let follow = |told: Vec<Vec<(u32, PathBuf)>>| {
            let (sender, batches) = std::sync::mpsc::channel();
            let waiting = told.iter().map(Vec::len).sum::<usize>().into();
            told.into_iter().for_each(|batch| sender.send(Ok(batch)).unwrap());
            drop(sender);
            crate::windows_watch::follow_batches(&state, &root, true, &batches, &waiting);
            assert_eq!(waiting.into_inner(), 0);
        };
        let made = |i: usize| {
            let path = root.join(format!("waiting-{i:03}.txt"));
            std::fs::write(&path, b"x").unwrap();
            vec![(everywhere_sys::ADDED, path)]
        };
        let before = state.current.read().unwrap().version;
        follow((0..200).map(made).collect());
        let current = Arc::clone(&state.current.read().unwrap());
        let found = current.index.as_ref().unwrap().search("waiting-", Default::default()).len();
        assert_eq!((found, current.version - before), (200, 1));
        follow(vec![made(200), Vec::new(), made(201)]);
        wait_for_scan(&state);
        assert!(state.current.read().unwrap().scan > current.scan);
        let _ = std::fs::remove_dir_all(&root);
    }

    /// A change buffer that was full all the same: with Rescan on full buffer the tree is read again, without it the
    /// backend only says so.
    #[cfg(windows)]
    #[test]
    fn a_full_change_buffer_rescans_only_when_asked() {
        for rescan_on_full in [true, false] {
            let (state, root) = watched_folder("full");
            state.rescan();
            wait_for_scan(&state);
            let before = state.current.read().unwrap().scan;
            let (sender, batches) = std::sync::mpsc::channel();
            let follower = {
                let (state, root) = (Arc::clone(&state), root.clone());
                std::thread::spawn(move || {
                    crate::windows_watch::follow_batches(
                        &state,
                        &root,
                        rescan_on_full,
                        &batches,
                        &Default::default(),
                    )
                })
            };
            sender.send(Ok(Vec::new())).unwrap();
            // Longer than the follower waits for the next batch, after which it looks for what was lost.
            std::thread::sleep(Duration::from_millis(1500));
            drop(sender);
            follower.join().unwrap();
            wait_for_scan(&state);
            let rescanned = state.current.read().unwrap().scan > before;
            assert_eq!(rescanned, rescan_on_full, "rescan on full buffer {rescan_on_full}");
            let _ = std::fs::remove_dir_all(&root);
        }
    }

    /// "Index date created", "Index date accessed" and "Index attributes" off: the index has no such arrays, and
    /// `dc:`, `attrib:` and the shown rows read them from the disk, after a scan and after a live change.
    /// Any Windows Property System property by its canonical name is asked of Windows for the entries searched (#35).
    #[cfg(windows)]
    #[test]
    fn windows_property_system_properties_are_searched_by_canonical_name() {
        let root = std::env::temp_dir().join(format!("everywhere-standalone-propsys-{}", std::process::id()));
        std::fs::create_dir_all(&root).unwrap();
        std::fs::write(root.join("quarterly.txt"), b"x").unwrap();
        std::fs::write(root.join("other.bin"), b"x").unwrap();
        let state = folder_index(Some(root.clone()), None);
        state.rescan();
        wait_for_scan(&state);
        let found = search_paths(&state, "System.ItemTypeText:text");
        assert!(found.iter().any(|p| p.ends_with("quarterly.txt")), "{found:?}");
        assert!(!found.iter().any(|p| p.ends_with("other.bin")), "{found:?}");
        assert_eq!(search_paths(&state, "System.NoSuchThing:x"), Vec::<String>::new());
        let _ = std::fs::remove_dir_all(&root);
    }

    /// Windows properties as result columns (#35): their values come per page of results, and the results sort by
    /// one named on the connection, missing values first.
    #[cfg(windows)]
    #[test]
    fn windows_properties_are_shown_and_sorted_as_columns() {
        let root = std::env::temp_dir().join(format!("everywhere-standalone-propcol-{}", std::process::id()));
        std::fs::create_dir_all(&root).unwrap();
        // Name order is the opposite of size order.
        for (name, size) in [("a-big.dat", 300usize), ("b-mid.dat", 200), ("c-small.dat", 100)] {
            std::fs::write(root.join(name), vec![b'x'; size]).unwrap();
        }
        let state = folder_index(Some(root.clone()), None);
        state.rescan();
        wait_for_scan(&state);
        let mut session = Session::default();
        let search = |session: &mut Session, sort: u8, flags: u8| {
            let Response::Results { rows, .. } = session.answer(
                &state,
                Request::Search {
                    query: "ext:dat".into(),
                    flags: FRESH | flags,
                    sort,
                    utc_offset: 0,
                    offset: 0,
                    limit: 10,
                    match_options: 0,
                },
            ) else {
                panic!("expected search results");
            };
            rows.iter()
                .map(|r| String::from_utf8_lossy(&r.path).rsplit(['/', '\\']).next().unwrap().to_owned())
                .collect::<Vec<_>>()
        };
        assert_eq!(
            session.answer(&state, Request::SortProperty { name: "System.Size".into() }),
            Response::Done
        );
        assert_eq!(search(&mut session, SORT_PROPERTY, 0), ["c-small.dat", "b-mid.dat", "a-big.dat"]);
        assert_eq!(
            search(&mut session, SORT_PROPERTY, DESCENDING),
            ["a-big.dat", "b-mid.dat", "c-small.dat"]
        );
        let Response::Hashes(values) = session
            .answer(&state, Request::PropertyValues { name: "System.Size".into(), offset: 0, limit: 10 })
        else {
            panic!("expected values");
        };
        assert_eq!(values.len(), 3);
        assert_eq!(values[0], [&[PROPERTY_NUMBER][..], &300u64.to_le_bytes()].concat());
        let Response::Hashes(values) = session.answer(
            &state,
            Request::PropertyValues { name: "System.ItemNameDisplay".into(), offset: 1, limit: 1 },
        ) else {
            panic!("expected values");
        };
        assert_eq!(values, [[&[PROPERTY_TEXT][..], b"b-mid.dat"].concat()]);
        let Response::Hashes(values) = session.answer(
            &state,
            Request::PropertyValues { name: "System.NoSuchThing".into(), offset: 0, limit: 10 },
        ) else {
            panic!("expected values");
        };
        assert!(values.iter().all(Vec::is_empty));
        let _ = std::fs::remove_dir_all(&root);
    }

    /// A Windows property as a "then by" key, after an index key or after another property (one name per key).
    #[cfg(windows)]
    #[test]
    fn windows_properties_sort_as_then_by_keys() {
        let root =
            std::env::temp_dir().join(format!("everywhere-standalone-propthen-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        std::fs::create_dir_all(&root).unwrap();
        // Two of each size, and name order unlike size order.
        for (name, size) in [("a.log", 300usize), ("b.dat", 100), ("c.log", 100), ("d.dat", 300)] {
            std::fs::write(root.join(name), vec![b'x'; size]).unwrap();
        }
        let state = folder_index(Some(root.clone()), None);
        state.rescan();
        wait_for_scan(&state);
        let mut session = Session::default();
        let mut search = |properties: &str, sort: u8, flags: u8, then: Vec<(u8, bool)>| {
            assert_eq!(
                session.answer(&state, Request::SortProperty { name: properties.into() }),
                Response::Done
            );
            assert_eq!(session.answer(&state, Request::SortOptions { mix: true, then }), Response::Done);
            let Response::Results { rows, .. } = session.answer(
                &state,
                Request::Search {
                    query: "file:".into(),
                    flags: FRESH | flags,
                    sort,
                    utc_offset: 0,
                    offset: 0,
                    limit: 10,
                    match_options: 0,
                },
            ) else {
                panic!("expected search results");
            };
            rows.iter()
                .map(|r| String::from_utf8_lossy(&r.path).rsplit(['/', '\\']).next().unwrap().to_owned())
                .collect::<Vec<_>>()
        };
        // Extension, then size.
        assert_eq!(
            search("\nSystem.Size", SortKey::Extension.code(), 0, vec![(SORT_PROPERTY, false)]),
            ["b.dat", "d.dat", "c.log", "a.log"]
        );
        assert_eq!(
            search("\nSystem.Size", SortKey::Extension.code(), 0, vec![(SORT_PROPERTY, true)]),
            ["d.dat", "b.dat", "a.log", "c.log"]
        );
        // Size (a property), then name descending.
        assert_eq!(
            search("System.Size", SORT_PROPERTY, 0, vec![(SortKey::Name.code(), true)]),
            ["c.log", "b.dat", "d.dat", "a.log"]
        );
        // Size, then the file type Windows shows (another property).
        assert_eq!(
            search(
                "System.Size\nSystem.FileExtension",
                SORT_PROPERTY,
                DESCENDING,
                vec![(SORT_PROPERTY, false)]
            ),
            ["d.dat", "a.log", "b.dat", "c.log"]
        );
        let _ = std::fs::remove_dir_all(&root);
    }

    /// An index of the drive `X:` with a file of each name in its root.
    #[cfg(windows)]
    fn drive_with(letter: &str, files: &[&str]) -> Index {
        use everywhere_core::{FLAG_DIR, IndexBuilder, NO_PARENT};
        let mut b = IndexBuilder::new();
        let root = b.push(format!("{letter}:/").as_bytes(), NO_PARENT, 0, 0, FLAG_DIR).unwrap();
        for file in files {
            b.push(file.as_bytes(), root, 1, 0, 0).unwrap();
        }
        b.build()
    }

    #[cfg(windows)]
    fn paths_in(index: &Index) -> Vec<String> {
        let mut paths: Vec<String> = (0..index.len() as u32)
            .filter(|&id| !index.is_deleted(id))
            .map(|id| index.path_lossy(id))
            .collect();
        paths.sort();
        paths
    }

    /// 1.0.1: a drive that fails or is too large does not take the others with it, and keeps what was known of it; how
    /// far the scan is is told after each drive.
    #[cfg(windows)]
    #[test]
    fn a_drive_that_cannot_be_read_does_not_take_the_others_with_it() {
        let roots: Vec<PathBuf> = ["C:\\", "D:\\", "E:\\", "F:\\"].map(PathBuf::from).into();
        let scan = |previous: Option<&Index>| {
            let mut told = Vec::new();
            let (parts, failed) = keep_or_read::<()>(
                previous,
                &roots,
                &std::collections::BTreeMap::new(),
                &mut |root| match &*root.to_string_lossy() {
                    "C:\\" => Ok(drive_with("C", &["c.txt"])),
                    "D:\\" => Err(io::Error::other("the drive does not answer")),
                    "E:\\" => Err(io::Error::other(crate::windows_index::TOO_LARGE)),
                    _ => Ok(drive_with("F", &["f.txt"])),
                },
                &mut |done, parts| told.push((done, parts.len())),
            );
            let failed: Vec<String> = failed.iter().map(|(root, _)| root.display().to_string()).collect();
            (paths_in(&crate::windows_index::combine(parts).unwrap()), failed, told)
        };
        let (paths, failed, told) = scan(None);
        assert_eq!(paths, ["C:/", "C:/c.txt", "F:/", "F:/f.txt"]);
        assert_eq!(failed, ["D:\\", "E:\\"]);
        assert_eq!(told, [(1, 1), (2, 1), (3, 1), (4, 2)]);
        let (paths, failed, _) = scan(Some(&drive_with("D", &["known.txt"])));
        assert_eq!(paths, ["C:/", "C:/c.txt", "D:/", "D:/known.txt", "F:/", "F:/f.txt"]);
        assert_eq!(failed.len(), 2, "it is still to be read");
        assert!(retry_after(0) <= Duration::from_secs(30) && retry_after(50) <= Duration::from_secs(3600));
    }

    /// 1.0.1: while the first scan goes on, the drives read so far are searched, with what changed on them, and a window
    /// that asks for progress is told how many drives are read; nothing of it is saved as if it were the whole.
    #[cfg(windows)]
    #[test]
    fn the_first_scan_serves_the_drives_it_has_read() {
        let folder = std::env::temp_dir().join(format!("everywhere-so-far-{}", std::process::id()));
        std::fs::create_dir_all(&folder).unwrap();
        let cache = folder.join("index.db");
        let state = FolderIndex::new(None, crate::windows_index::Source::Folder, Some(cache.clone()), None);
        state.scanning.store(true, Ordering::Release);
        *state.drives_read.lock().unwrap() = Some((1, 3));
        let added = |path: &str| Change::Upsert {
            path: path.into(),
            size: 1,
            mtime: 0,
            flags: 0,
            perm: everywhere_core::Perm::OPEN,
            stamps: everywhere_core::Stamps::default(),
        };
        state.apply_live(vec![
            added("C:/new.txt"),
            added("D:/later.txt"),
            Change::Remove { path: "C:/gone.txt".into() },
        ]);
        state.serve_so_far(&[drive_with("C", &["c.txt", "gone.txt"])], &Excludes::default());
        let current = || Arc::clone(&state.current.read().unwrap());
        let first = current();
        assert_eq!(paths_in(first.index.as_ref().unwrap()), ["C:/", "C:/c.txt", "C:/new.txt"]);
        // One on a drive that is not read yet waits, and is not taken for a new file.
        let journaled = state.journal.lock().unwrap().entries.len();
        state.apply_live(vec![added("D:/known-later.txt")]);
        assert_eq!(state.journal.lock().unwrap().entries.len(), journaled);
        state.serve_so_far(
            &[drive_with("C", &["c.txt", "gone.txt"]), drive_with("D", &["d.txt"])],
            &Excludes::default(),
        );
        let second = current();
        assert_eq!(
            paths_in(second.index.as_ref().unwrap()),
            ["C:/", "C:/c.txt", "C:/new.txt", "D:/", "D:/d.txt", "D:/known-later.txt", "D:/later.txt"]
        );
        assert!(second.version != first.version && second.scan != first.scan);
        state.save_index();
        assert!(!cache.exists(), "a part is not saved for the whole");
        let ask = |progress: bool| {
            let mut input = Vec::new();
            if progress {
                write_frame(&mut input, &Request::Progress { name: 0 }.encode()).unwrap();
            }
            write_frame(&mut input, &Request::Status.encode()).unwrap();
            let mut output = Vec::new();
            serve(&state, input.as_slice(), &mut output).unwrap();
            let (mut frames, mut bytes) = (Vec::new(), output.as_slice());
            while let Some(frame) = read_frame(&mut bytes, MAX_RESPONSE).unwrap() {
                frames.push(Response::decode(&frame).unwrap());
            }
            frames
        };
        let told = |frames: &[Response]| {
            frames.contains(&Response::Progress { done: 1, total: 3, phase: PHASE_READING })
        };
        assert!(told(&ask(true)) && matches!(ask(true).last(), Some(Response::Status { entries: 7, .. })));
        assert!(!told(&ask(false)), "only one that asked");
        *state.drives_read.lock().unwrap() = None;
        assert!(!told(&ask(true)), "and not once all are read");
        drop(state);
        std::fs::remove_dir_all(&folder).unwrap();
    }

    /// 1.0.1: the installer of 1.0.0 put a byte order mark before the first line of everywhered.conf.
    #[test]
    fn a_byte_order_mark_in_the_config_file_is_skipped() {
        let file = std::env::temp_dir().join(format!("everywhere-mark-{}.conf", std::process::id()));
        for mark in ["", "\u{feff}"] {
            std::fs::write(&file, format!("{mark}auto-include-fixed = fat\r\n")).unwrap();
            let store = local::StoreConfig::parse(&config_text_of(&file).unwrap()).unwrap();
            assert_eq!(store.auto_fixed, ["fat"]);
        }
        std::fs::remove_file(&file).unwrap();
    }

    /// Fast reindexing: a drive whose settings did not change keeps its part of the last index, the others are read
    /// again; the settings it depends on leave out folders, file lists, properties and the like.
    #[cfg(windows)]
    #[test]
    fn fast_reindexing_keeps_unchanged_drives_and_reads_the_rest() {
        use everywhere_core::{FLAG_DIR, IndexBuilder, NO_PARENT};
        let mut b = IndexBuilder::new();
        let c = b.push(b"C:", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
        b.push(b"kept.txt", c, 1, 0, 0).unwrap();
        let d = b.push(b"D:", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
        b.push(b"stale.txt", d, 1, 0, 0).unwrap();
        let x = b.push(b"X:\\Extra", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
        b.push(b"old-folder.txt", x, 1, 0, 0).unwrap();
        let previous = b.build();
        let reuse: std::collections::BTreeMap<String, ()> = [("c:".to_owned(), ())].into();
        let mut read = Vec::new();
        let roots = [PathBuf::from("C:\\"), PathBuf::from("D:\\")];
        let (parts, failed) = keep_or_read(
            Some(&previous),
            &roots,
            &reuse,
            &mut |root| {
                read.push(root.to_path_buf());
                let mut b = IndexBuilder::new();
                let d = b.push(b"D:", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
                b.push(b"fresh.txt", d, 1, 0, 0).unwrap();
                Ok(b.build())
            },
            &mut |_, _| {},
        );
        assert!(failed.is_empty());
        let index = crate::windows_index::combine(parts).unwrap();
        assert_eq!(read, [PathBuf::from("D:\\")], "only the changed drive is read");
        let mut names: Vec<String> =
            (0..index.len() as u32).map(|id| index.path_lossy(id).replace('\\', "/")).collect();
        names.sort();
        assert_eq!(names, ["C:", "C:/kept.txt", "D:", "D:/fresh.txt"]);
        // What the drives depend on: not the folders, lists, properties or journal, but the exclusions.
        let base = "auto-include-fixed = refs\nexclude-folders = C:\\tmp\n";
        let hash = crate::usn::drives_hash(base);
        assert_eq!(
            crate::usn::drives_hash(&format!(
                "{base}folder = D:\\Music\nfile-list = C:\\a.efu\nproperty-desktop-ini = yes\njournal = no\n# note\n"
            )),
            hash
        );
        assert_ne!(crate::usn::drives_hash("auto-include-fixed = refs\nexclude-folders = C:\\other\n"), hash);
        // And it is kept with the journal positions.
        let file = std::env::temp_dir().join(format!("everywhere-fast-reindex-{}.usn", std::process::id()));
        let positions = crate::usn::Positions {
            config: 7,
            drives: hash,
            volumes: [("c:".to_owned(), crate::usn::Position { id: 1, next: 2 })].into(),
        };
        positions.save(&file).unwrap();
        assert_eq!(crate::usn::Positions::load(&file), Some(positions));
        std::fs::remove_file(&file).unwrap();
    }

    #[cfg(windows)]
    #[test]
    fn left_out_fields_are_read_from_the_disk() {
        use std::os::windows::fs::FileTimesExt;
        let root = std::env::temp_dir().join(format!(
            "everywhere-standalone-omit-{}-{}",
            std::process::id(),
            std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_nanos()
        ));
        std::fs::create_dir_all(&root).unwrap();
        let old = root.join("old.txt");
        std::fs::write(&old, b"x").unwrap();
        let year_2001 = std::time::UNIX_EPOCH + Duration::from_secs(978_307_200 + 86_400 * 40);
        std::fs::File::options()
            .write(true)
            .open(&old)
            .unwrap()
            .set_times(std::fs::FileTimes::new().set_created(year_2001).set_modified(year_2001))
            .unwrap();
        std::fs::write(root.join("big.bin"), vec![7u8; 5000]).unwrap();
        std::fs::write(root.join("hidden.txt"), b"x").unwrap();
        let status =
            std::process::Command::new("attrib").arg("+h").arg(root.join("hidden.txt")).status().unwrap();
        assert!(status.success());
        let state = folder_index(Some(root.clone()), None);
        state.set_omitted(everywhere_core::omit::ALL);
        state.rescan();
        wait_for_scan(&state);
        let names = |query: &str| {
            let request = Request::Search {
                query: query.into(),
                flags: FRESH,
                sort: SortKey::Name.code(),
                utc_offset: 0,
                offset: 0,
                limit: 100,
                match_options: 0,
            };
            let Response::Results { rows, .. } = Session::default().answer(&state, request) else {
                panic!("expected search results");
            };
            rows.iter()
                .map(|row| {
                    let path = String::from_utf8_lossy(&row.path).replace('\\', "/");
                    (path.rsplit('/').next().unwrap_or("").to_string(), row.created)
                })
                .collect::<Vec<_>>()
        };
        let check = |when: &str| {
            let snapshot = Arc::clone(&state.current.read().unwrap());
            assert_eq!(snapshot.index.as_ref().unwrap().omitted(), everywhere_core::omit::ALL, "{when}");
            let found = names("dc:2001");
            assert_eq!(found.len(), 1, "{when}: {found:?}");
            assert_eq!(found[0].0, "old.txt");
            assert_eq!(
                found[0].1,
                (978_307_200 + 86_400 * 40 + 11_644_473_600) * 10_000_000,
                "{when}: the row shows the disk's date"
            );
            assert_eq!(
                names("attrib:H file:").iter().map(|r| r.0.as_str()).collect::<Vec<_>>(),
                ["hidden.txt"],
                "{when}"
            );
            // Size and date modified left out too (Everything's smallest memory recipe): read from the disk.
            assert_eq!(
                names("size:5000").iter().map(|r| r.0.as_str()).collect::<Vec<_>>(),
                ["big.bin"],
                "{when}: size from the disk"
            );
            assert_eq!(
                names("dm:2001").iter().map(|r| r.0.as_str()).collect::<Vec<_>>(),
                ["old.txt"],
                "{when}: date modified from the disk"
            );
        };
        check("after the scan");
        std::fs::write(root.join("new.txt"), b"x").unwrap();
        state.rescan_folder(&root, false);
        check("after a live change");
        let _ = std::process::Command::new("attrib").arg("-h").arg(root.join("hidden.txt")).status();
        let _ = std::fs::remove_dir_all(&root);
    }

    /// "Index recent changes": on, a file a live change brings in has the time it changed (`rc:`); off, it has none,
    /// and turning it off forgets what was marked.
    #[cfg(windows)]
    #[test]
    fn index_recent_changes_off_leaves_live_changes_unmarked() {
        for on in [true, false] {
            let root = std::env::temp_dir().join(format!(
                "everywhere-standalone-recent-{on}-{}-{}",
                std::process::id(),
                std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_nanos()
            ));
            std::fs::create_dir_all(&root).unwrap();
            let state = folder_index(Some(root.clone()), None);
            state.set_recent_changes(on);
            state.rescan();
            wait_for_scan(&state);
            std::fs::write(root.join("new.txt"), b"x").unwrap();
            state.rescan_folder(&root, false);
            let key = format!("{}/new.txt", root.to_string_lossy().replace('\\', "/"));
            let marked = || {
                let snapshot = Arc::clone(&state.current.read().unwrap());
                let index = snapshot.index.as_ref().unwrap();
                let id =
                    index.find_paths(&[key.as_bytes()]).pop().flatten().expect("new.txt is in the index");
                index.recently_changed(id) != 0
            };
            assert_eq!(marked(), on, "Index recent changes {on}");
            if on {
                state.set_recent_changes(false);
                assert!(!marked(), "turned off, what was marked is forgotten");
            }
            let _ = std::fs::remove_dir_all(&root);
        }
    }

    /// A rescan of one folder finds what changed; a fast one skips a folder whose date did not change, so a file
    /// rewritten there is not seen, while a file made in another folder is.
    #[cfg(windows)]
    #[test]
    fn a_fast_rescan_skips_a_folder_whose_date_did_not_change() {
        let root = std::env::temp_dir().join(format!(
            "everywhere-standalone-fast-rescan-{}-{}",
            std::process::id(),
            std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_nanos()
        ));
        std::fs::create_dir_all(root.join("changed")).unwrap();
        std::fs::create_dir_all(root.join("same")).unwrap();
        std::fs::write(root.join("same").join("kept.txt"), b"x").unwrap();
        std::fs::write(root.join("changed").join("gone.txt"), b"x").unwrap();
        let state = folder_index(Some(root.clone()), None);
        state.rescan();
        wait_for_scan(&state);
        // A folder's date in its parent's listing (what the walk reads) can lag the folder's own; a first rescan puts
        // the folders' own dates in the index, which later fast rescans compare with.
        state.rescan_folder(&root, false);
        std::thread::sleep(Duration::from_millis(50));
        std::fs::write(root.join("changed").join("new.txt"), b"x").unwrap();
        std::fs::remove_file(root.join("changed").join("gone.txt")).unwrap();
        // Rewriting a file leaves its folder's date as it was.
        std::fs::write(root.join("same").join("kept.txt"), b"longer now").unwrap();
        let paths = |changes: &[Change]| -> Vec<String> {
            changes
                .iter()
                .map(|c| match c {
                    Change::Upsert { path, .. } => format!("+{}", String::from_utf8_lossy(path)),
                    Change::Remove { path } => format!("-{}", String::from_utf8_lossy(path)),
                    Change::Dates { .. } => String::new(),
                })
                .collect()
        };
        let current = Arc::clone(&state.current.read().unwrap());
        let index = current.index.as_ref().unwrap();
        let fast = paths(&crate::windows_watch::rescan_changes(&root, index, true, true));
        let full = paths(&crate::windows_watch::rescan_changes(&root, index, false, true));
        drop(current);
        let has = |list: &[String], end: &str| list.iter().any(|p| p.ends_with(end));
        assert!(has(&fast, "changed/new.txt") && has(&fast, "changed/gone.txt"), "{fast:?}");
        assert!(!has(&fast, "same/kept.txt"), "a folder whose date did not change is not read: {fast:?}");
        assert!(has(&full, "same/kept.txt") && has(&full, "changed/new.txt"), "{full:?}");
        assert!(!fast.iter().any(|p| p.ends_with("/same")), "nothing else: {fast:?}");
        // Applied, the index has them.
        state.rescan_folder(&root, false);
        assert_eq!(search_paths(&state, "new.txt").len(), 1);
        assert!(search_paths(&state, "gone.txt").is_empty());
        std::fs::remove_dir_all(root).unwrap();
    }

    /// What the system reports reaches the Index Journal: a file made in a new folder, then removed.
    #[cfg(windows)]
    #[test]
    fn the_watch_fills_the_journal() {
        let root = std::env::temp_dir().join(format!(
            "everywhere-standalone-journal-watch-{}-{}",
            std::process::id(),
            std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_nanos()
        ));
        std::fs::create_dir_all(&root).unwrap();
        // With a saved index and in the order `run` does it: the watch first, then the scan.
        let cache = root.with_extension("db");
        let state = folder_index(Some(root.clone()), Some(cache.clone()));
        state.rescan();
        wait_for_scan(&state);
        drop(state);
        let state = folder_index(Some(root.clone()), Some(cache.clone()));
        crate::windows_watch::start(&state);
        state.rescan();
        wait_for_scan(&state);
        std::thread::sleep(Duration::from_millis(300));
        let folder = root.join("journal-test-x");
        std::fs::create_dir(&folder).unwrap();
        let file = folder.join("made.txt");
        std::fs::write(&file, b"x").unwrap();
        let wanted = |action: u8| {
            let started = std::time::Instant::now();
            loop {
                let entries = journal_page(&state, 0, "journal-test-x", 0, 100);
                if entries.iter().any(|e| e.action == action && e.path.ends_with(b"journal-test-x/made.txt"))
                {
                    return;
                }
                let listed: Vec<_> = entries
                    .iter()
                    .map(|e| (e.action, String::from_utf8_lossy(&e.path).into_owned()))
                    .collect();
                assert!(
                    started.elapsed() < Duration::from_secs(10),
                    "action {action} in the journal: {listed:?}"
                );
                std::thread::sleep(Duration::from_millis(50));
            }
        };
        wanted(JOURNAL_CREATED);
        std::fs::remove_file(&file).unwrap();
        wanted(JOURNAL_DELETED);
        std::fs::remove_dir_all(root).unwrap();
    }

    /// On the test volume (tools/usn-test.ps1, as administrator): what changed while no backend ran is replayed from the
    /// journal at the next start, with no scan; then the journal, not a directory watch, brings in what changes live.
    #[cfg(windows)]
    #[test]
    #[ignore = "needs an administrator and a test volume: tools/usn-test.ps1"]
    fn usn_replays_a_restart_and_follows_live_changes() {
        let Ok(volume) = std::env::var("EVERYWHERE_USN_TEST_VOLUME") else {
            eprintln!("no EVERYWHERE_USN_TEST_VOLUME: skipped");
            return;
        };
        let had_journal = everywhere_sys::usn_query(Path::new(&volume)).unwrap().is_some();
        everywhere_sys::usn_create(Path::new(&volume), 64 << 20, 16 << 20).unwrap();
        let root = PathBuf::from(format!("{volume}\\"));
        let base = std::env::temp_dir().join(format!("everywhere-usn-follow-{}", std::process::id()));
        std::fs::create_dir_all(&base).unwrap();
        let cache = base.join("index.db");
        let folder = root.join(format!("follow-{}", std::process::id()));
        std::fs::create_dir_all(&folder).unwrap();
        std::fs::write(folder.join("before.txt"), b"x").unwrap();
        let until = |what: &str, done: &dyn Fn() -> bool| {
            let started = std::time::Instant::now();
            while !done() {
                assert!(started.elapsed() < Duration::from_secs(15), "{what}");
                std::thread::sleep(Duration::from_millis(50));
            }
        };
        // A first run: the scan keeps the index and where the journal was.
        let state = folder_index(Some(root.clone()), Some(cache.clone()));
        state.rescan();
        wait_for_scan(&state);
        assert!(cache.with_extension("usn").exists(), "the journal position is kept with the index");
        assert_eq!(search_paths(&state, "before.txt").len(), 1);
        drop(state);
        // Changes with no backend running.
        std::fs::write(folder.join("while-off.txt"), b"x").unwrap();
        std::fs::remove_file(folder.join("before.txt")).unwrap();
        let state = folder_index(Some(root.clone()), Some(cache.clone()));
        let resume =
            state.resume_positions().expect("the saved index can be brought up to date from the journal");
        crate::windows_watch::start_from(&state, Some(&resume));
        until("the restart replays what changed meanwhile", &|| {
            search_paths(&state, "while-off.txt").len() == 1 && search_paths(&state, "before.txt").is_empty()
        });
        assert_eq!(state.current.read().unwrap().scan, 0, "replayed, not read again");
        // Live, through the journal: a file made, then renamed, and a folder moved in with its contents.
        std::fs::write(folder.join("live.txt"), b"x").unwrap();
        until("a file made is found", &|| search_paths(&state, "live.txt").len() == 1);
        std::fs::rename(folder.join("live.txt"), folder.join("renamed.txt")).unwrap();
        until("a rename takes the old name out and puts the new one in", &|| {
            search_paths(&state, "live.txt").is_empty() && search_paths(&state, "renamed.txt").len() == 1
        });
        let outside = root.join(format!("outside-{}", std::process::id()));
        std::fs::create_dir_all(outside.join("inner")).unwrap();
        std::fs::write(outside.join("inner").join("deep.txt"), b"x").unwrap();
        std::thread::sleep(Duration::from_millis(500));
        std::fs::rename(&outside, folder.join("moved")).unwrap();
        until("a folder moved in brings its contents", &|| {
            search_paths(&state, "deep.txt").iter().any(|p| p.contains("moved"))
        });
        // A file kept open and written to has its size while it is still open (#97).
        let mut open = std::fs::File::create(folder.join("growing.log")).unwrap();
        open.write_all(&[b'x'; 100_000]).unwrap();
        open.flush().unwrap();
        until("a file kept open shows the size written to it", &|| {
            search_paths(&state, "growing.log size:100000").len() == 1
        });
        drop(open);
        // Kept, and a second restart has the live changes without replaying them.
        state.save_index();
        let again = folder_index(Some(root.clone()), Some(cache.clone()));
        assert!(again.resume_positions().is_some());
        assert_eq!(
            search_paths(&again, "renamed.txt").len(),
            1,
            "the saved index has what the journal brought in"
        );
        std::fs::remove_dir_all(&folder).unwrap();
        std::fs::remove_dir_all(&base).unwrap();
        if !had_journal {
            everywhere_sys::usn_delete(Path::new(&volume)).unwrap();
        }
    }

    /// On a test volume (tools/usn-test.ps1, as administrator, which attaches it as a fixed volume and names its file in
    /// EVERYWHERE_TEST_VHD): the drive modes include the volume (fixed NTFS always, ReFS and FAT by
    /// `auto-include-fixed`); once it is detached, the next scan removes its entries when `auto-remove-offline` names its
    /// kind and keeps them otherwise (#6). The test detaches the volume itself: the script runs it after the journal tests.
    #[cfg(windows)]
    #[test]
    #[ignore = "needs an administrator and a test volume: tools/usn-test.ps1"]
    fn auto_volume_an_attached_volume_is_included_and_removed_when_offline() {
        let (Ok(volume), Ok(vhd)) =
            (std::env::var("EVERYWHERE_USN_TEST_VOLUME"), std::env::var("EVERYWHERE_TEST_VHD"))
        else {
            eprintln!("no EVERYWHERE_USN_TEST_VOLUME or EVERYWHERE_TEST_VHD: skipped");
            return;
        };
        let drive = volume.trim_end_matches(['\\', '/']).to_ascii_lowercase();
        let kind = everywhere_sys::volume_roots()
            .unwrap()
            .into_iter()
            .find(|v| normalized(&v.root.to_string_lossy()) == drive)
            .map(|v| (v.kind, local::filesystem_kind(&v.filesystem).to_owned()))
            .expect("the test volume is mounted");
        assert_eq!(kind.0, everywhere_sys::DriveKind::Fixed, "an attached virtual disk is a fixed volume");
        let fs = kind.1;
        let id = std::process::id();
        let base = std::env::temp_dir().join(format!("everywhere-auto-volume-{id}"));
        std::fs::create_dir_all(&base).unwrap();
        let folder = PathBuf::from(format!("{volume}\\auto-{id}"));
        std::fs::create_dir_all(&folder).unwrap();
        std::fs::write(folder.join(format!("auto-probe-{id}.txt")), b"x").unwrap();
        let probe = format!("auto-probe-{id}");
        let scan = |state: &Arc<FolderIndex>| {
            state.rescan();
            let started = std::time::Instant::now();
            while state.scanning.load(Ordering::Acquire) {
                assert!(started.elapsed() < Duration::from_secs(300), "the scan did not finish");
                std::thread::sleep(Duration::from_millis(50));
            }
        };
        let state = folder_index(None, Some(base.join("index.db")));
        state.set_volumes(&local::StoreConfig::parse("auto-include-fixed = refs, fat").unwrap());
        scan(&state);
        assert_eq!(search_paths(&state, &probe).len(), 1, "the drive modes include a new fixed {fs} volume");
        // Detached: the volume is offline.
        let script = base.join("detach.txt");
        std::fs::write(&script, format!("select vdisk file=\"{vhd}\"\r\ndetach vdisk\r\n")).unwrap();
        let out = std::process::Command::new("diskpart").arg("/s").arg(&script).output().unwrap();
        assert!(
            !Path::new(&format!("{volume}\\")).exists(),
            "detached: {}",
            String::from_utf8_lossy(&out.stdout)
        );
        scan(&state);
        let kept = search_paths(&state, &probe).len();
        if fs == "ntfs" {
            assert_eq!(kept, 0, "an offline NTFS volume leaves the index by default");
        } else {
            assert_eq!(kept, 1, "an offline {fs} volume stays by default");
            state.set_volumes(
                &local::StoreConfig::parse(&format!(
                    "auto-include-fixed = refs, fat\nauto-remove-offline = ntfs, {fs}"
                ))
                .unwrap(),
            );
            scan(&state);
            assert!(
                search_paths(&state, &probe).is_empty(),
                "with {fs} in auto-remove-offline it leaves the index"
            );
        }
        drop(state);
        let _ = std::fs::remove_dir_all(&base);
    }

    /// One exchange with a server over TCP: a line sent (or none), then the reply up to its last line,
    /// which has a space after the code (`200 End.`), or to the end of the connection.
    fn exchange(stream: &mut std::net::TcpStream, line: Option<&str>) -> String {
        use std::io::BufRead;
        if let Some(line) = line {
            stream.write_all(format!("{line}\r\n").as_bytes()).unwrap();
        }
        let mut reader = io::BufReader::new(stream);
        let mut all = String::new();
        loop {
            let mut next = String::new();
            if reader.read_line(&mut next).unwrap() == 0 {
                return all;
            }
            all.push_str(&next);
            let b = next.as_bytes();
            if b.len() >= 4 && b[3] == b' ' && b[..3].iter().all(u8::is_ascii_digit) {
                return all;
            }
        }
    }

    fn free_port() -> u16 {
        std::net::TcpListener::bind(("127.0.0.1", 0)).unwrap().local_addr().unwrap().port()
    }

    /// `http-allow-file-download` and `etp-allow-file-download`: this backend, which runs as the user, sends a file of
    /// its index over HTTP (the result's name links to it) and over ETP (`PASV`, `SIZE`, `RETR`); a file the index
    /// does not list, or a folder, is not sent; with the setting off, nothing is (decision 0007).
    #[cfg(windows)]
    #[test]
    fn file_download_sends_files_of_this_index_over_http_and_etp() {
        use sha2::Digest as _;
        let root = std::env::temp_dir().join(format!("everywhere-download-servers-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        std::fs::create_dir_all(root.join("open")).unwrap();
        std::fs::write(root.join("open").join("alpha.txt"), b"alpha body").unwrap();
        let state = folder_index(Some(root.clone()), None);
        assert_eq!(state.rescan(), Response::Done);
        wait_for_scan(&state);
        // Made after the scan: not in the index.
        std::fs::write(root.join("open").join("later.txt"), b"later").unwrap();
        let hash: String = sha2::Sha256::digest(b"pw").iter().map(|b| format!("{b:02x}")).collect();
        let config = |what: &str, port: u16, download: &str| {
            format!(
                "{what}-port = {port}\n{what}-user = ann\n{what}-password-sha256 = {hash}\n{what}-allow-file-download = {download}\n"
            )
        };
        let (http_port, etp_port, http_off) = (free_port(), free_port(), free_port());
        let problems = start_servers(
            &state,
            &format!("{}{}", config("http", http_port, "yes"), config("etp", etp_port, "yes")),
        );
        assert!(problems.is_empty(), "{problems:?}");
        assert!(start_servers(&state, &config("http", http_off, "no")).is_empty());
        let get = |port: u16, path: &str| {
            let mut s = std::net::TcpStream::connect(("127.0.0.1", port)).unwrap();
            s.set_read_timeout(Some(Duration::from_secs(10))).unwrap();
            s.write_all(format!("GET {path} HTTP/1.1\r\nAuthorization: Basic YW5uOnB3\r\n\r\n").as_bytes())
                .unwrap();
            let mut out = Vec::new();
            let _ = s.read_to_end(&mut out);
            String::from_utf8_lossy(&out).into_owned()
        };
        let url = |name: &str| {
            let path = root.join("open").join(name).to_string_lossy().replace('\\', "/");
            format!("/{}", path.replace(' ', "%20"))
        };
        let page = get(http_port, "/?search=alpha");
        assert!(page.contains("<a href=\"/") && page.contains("alpha.txt</a>"), "{page}");
        let r = get(http_port, &url("alpha.txt"));
        assert!(r.starts_with("HTTP/1.1 200") && r.ends_with("\r\n\r\nalpha body"), "{r}");
        assert!(r.contains("Content-Disposition: attachment; filename=\"alpha.txt\""), "{r}");
        assert!(get(http_port, &url("later.txt")).starts_with("HTTP/1.1 404"), "not in the index");
        assert!(get(http_port, &url("")).starts_with("HTTP/1.1 404"), "a folder");
        assert!(get(http_off, &url("alpha.txt")).starts_with("HTTP/1.1 404"), "off");
        assert!(!get(http_off, "/?search=alpha").contains("<a href=\"/C"), "no links when off");

        let mut c = std::net::TcpStream::connect(("127.0.0.1", etp_port)).unwrap();
        c.set_read_timeout(Some(Duration::from_secs(10))).unwrap();
        assert!(exchange(&mut c, None).starts_with("220 "));
        assert!(exchange(&mut c, Some("PASV")).starts_with("530"), "after the login only");
        assert!(exchange(&mut c, Some("USER ann")).starts_with("331"));
        assert!(exchange(&mut c, Some("PASS pw")).starts_with("230"));
        let alpha = root.join("open").join("alpha.txt").to_string_lossy().into_owned();
        assert_eq!(exchange(&mut c, Some(&format!("SIZE {alpha}"))), "213 10\r\n");
        assert!(exchange(&mut c, Some(&format!("RETR {alpha}"))).starts_with("425"), "PASV first");
        let r = exchange(&mut c, Some("PASV"));
        let numbers: Vec<u16> = r
            .split(['(', ')'])
            .nth(1)
            .unwrap_or_else(|| panic!("{r}"))
            .split(',')
            .map(|n| n.trim().parse().unwrap())
            .collect();
        let data_port = numbers[4] * 256 + numbers[5];
        let mut data = std::net::TcpStream::connect(("127.0.0.1", data_port)).unwrap();
        assert!(exchange(&mut c, Some(&format!("RETR /{}", alpha.replace('\\', "/")))).starts_with("150"));
        let mut body = Vec::new();
        data.read_to_end(&mut body).unwrap();
        assert_eq!(body, b"alpha body");
        let mut done = String::new();
        while !done.ends_with("\r\n") {
            let mut byte = [0u8; 1];
            c.read_exact(&mut byte).unwrap();
            done.push(byte[0] as char);
        }
        assert!(done.starts_with("226"), "{done}");
        let later = root.join("open").join("later.txt").to_string_lossy().into_owned();
        assert!(exchange(&mut c, Some(&format!("RETR {later}"))).starts_with("550"));
        let _ = std::fs::remove_dir_all(&root);
    }

    /// The config file turns on the HTTP page and the ETP server, which search this index as the window
    /// does, with the platform's own paths; a port in use is reported as Everything reports it.
    #[test]
    fn the_search_page_and_the_etp_server_answer_from_this_index() {
        use sha2::Digest as _;
        let root = std::env::temp_dir().join(format!("everywhere-servers-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        std::fs::create_dir_all(root.join("open")).unwrap();
        std::fs::write(root.join("open").join("alpha.txt"), [b'a'; 10]).unwrap();
        std::fs::write(root.join("open").join("beta.txt"), [b'b'; 20]).unwrap();
        let state = folder_index(Some(root.clone()), None);
        assert_eq!(state.rescan(), Response::Done);
        wait_for_scan(&state);
        let hash: String = sha2::Sha256::digest(b"pw").iter().map(|b| format!("{b:02x}")).collect();
        let config = |what: &str, port: u16| {
            format!(
                "{what}-bind = 127.0.0.1\n{what}-port = {port}\n{what}-user = ann\n{what}-password-sha256 = {hash}\n"
            )
        };

        let taken = std::net::TcpListener::bind(("127.0.0.1", 0)).unwrap();
        let port = taken.local_addr().unwrap().port();
        let problems = start_servers(&state, &format!("{}{}", config("http", port), config("etp", port)));
        assert_eq!(problems.len(), 2, "{problems:?}");
        assert!(problems[0].starts_with("Unable to start HTTP server: bind failed "), "{problems:?}");
        assert!(problems[1].starts_with("Unable to start ETP server: bind failed "), "{problems:?}");
        #[cfg(windows)]
        assert!(problems.iter().all(|p| p.ends_with(" 10048")), "{problems:?}");
        drop(taken);
        let (http_port, etp_port) = (free_port(), free_port());
        let problems =
            start_servers(&state, &format!("{}{}", config("http", http_port), config("etp", etp_port)));
        assert!(problems.is_empty(), "{problems:?}");
        // The folder as this platform writes it: `...\open` on Windows, `.../open` elsewhere.
        let (folder_end, json_folder_end) =
            if cfg!(windows) { ("\\open", "\\\\open\"") } else { ("/open", "/open\"") };

        let get = |request: &str| {
            let mut s = std::net::TcpStream::connect(("127.0.0.1", http_port)).unwrap();
            s.set_read_timeout(Some(Duration::from_secs(10))).unwrap();
            s.write_all(request.as_bytes()).unwrap();
            let mut out = Vec::new();
            let _ = s.read_to_end(&mut out);
            String::from_utf8_lossy(&out).into_owned()
        };
        let auth = "Authorization: Basic YW5uOnB3\r\n"; // ann:pw
        let r = get("GET /?search=txt HTTP/1.1\r\n\r\n");
        assert!(r.starts_with("HTTP/1.1 401") && !r.contains("alpha"), "{r}");
        let r = get(&format!(
            "GET /?s=txt&j=1&sort=size&ascending=0&path_column=1&size_column=1 HTTP/1.1\r\n{auth}\r\n"
        ));
        assert!(r.starts_with("HTTP/1.1 200") && r.contains("\"totalResults\":2"), "{r}");
        assert!(r.find("beta.txt").unwrap() < r.find("alpha.txt").unwrap(), "largest first: {r}");
        assert!(r.contains("\"size\":\"20\"") && r.contains(json_folder_end), "{r}");
        let r = get(&format!("GET /?search=alpha HTTP/1.1\r\n{auth}\r\n"));
        assert!(r.contains("<td>alpha.txt</td>") && r.contains(&format!("{folder_end}</td>")), "{r}");
        // Prefix: the text must start a word of the name.
        let total = |query: &str| {
            let r = get(&format!("GET /?j=1&count=0&{query} HTTP/1.1\r\n{auth}\r\n"));
            r.split("\"totalResults\":").nth(1).and_then(|t| t.split(',').next()).unwrap_or("?").to_owned()
        };
        assert_eq!(
            (total("s=lpha"), total("s=lpha&prefix=1"), total("s=alp&prefix=1")),
            ("1".into(), "0".into(), "1".into())
        );

        let mut c = std::net::TcpStream::connect(("127.0.0.1", etp_port)).unwrap();
        c.set_read_timeout(Some(Duration::from_secs(10))).unwrap();
        assert!(exchange(&mut c, None).starts_with("220 "));
        assert!(exchange(&mut c, Some("SITE EVERYTHING SEARCH txt")).starts_with("530"));
        assert!(exchange(&mut c, Some("USER ann")).starts_with("331"));
        assert!(exchange(&mut c, Some("PASS pw")).starts_with("230"));
        for line in [
            "SITE EVERYTHING SEARCH txt",
            "SITE EVERYTHING SORT SIZE_DESCENDING",
            "SITE EVERYTHING COUNT 10",
            "SITE EVERYTHING PATH_COLUMN 1",
            "SITE EVERYTHING SIZE_COLUMN 1",
        ] {
            assert!(exchange(&mut c, Some(line)).starts_with("200 OK"), "{line}");
        }
        let r = exchange(&mut c, Some("SITE EVERYTHING QUERY"));
        assert!(r.starts_with("200-Query results\r\n RESULT_COUNT 2\r\n PATH "), "{r}");
        assert!(r.contains(&format!("{folder_end}\r\n SIZE 20\r\n FILE beta.txt\r\n")), "{r}");
        assert!(r.ends_with(" SIZE 10\r\n FILE alpha.txt\r\n200 End.\r\n"), "{r}");
        // The secondary search keeps its own rules: a case-sensitive search for `txt` with a secondary
        // search for `ALPHA` that ignores case finds alpha.txt; with case in the secondary search too, nothing.
        let count = |c: &mut std::net::TcpStream, lines: &[&str]| {
            for line in lines {
                assert!(exchange(c, Some(line)).starts_with("200 OK"), "{line}");
            }
            let r = exchange(c, Some("SITE EVERYTHING QUERY"));
            r.lines().find_map(|l| l.trim().strip_prefix("RESULT_COUNT ").map(str::to_owned)).unwrap_or(r)
        };
        let base =
            ["SITE EVERYTHING SEARCH txt", "SITE EVERYTHING CASE 1", "SITE EVERYTHING FILTER_SEARCH ALPHA"];
        assert_eq!(count(&mut c, &[&base[..], &["SITE EVERYTHING FILTER_CASE 0"]].concat()), "1");
        assert_eq!(count(&mut c, &["SITE EVERYTHING FILTER_CASE 1"]), "0");
        assert_eq!(count(&mut c, &["SITE EVERYTHING FILTER_SEARCH ", "SITE EVERYTHING SEARCH TXT"]), "0");
        assert!(exchange(&mut c, Some("RETR alpha.txt")).starts_with("502"));
        // FILE_LIST_FILENAME_COLUMN is taken and adds nothing: results here never come from a searched file list
        // (indexed file lists join the index without a list name per entry), and clients reject unknown fields.
        let base =
            ["SITE EVERYTHING SEARCH alpha", "SITE EVERYTHING FILTER_SEARCH ", "SITE EVERYTHING CASE 0"];
        assert_eq!(count(&mut c, &base), "1");
        assert!(exchange(&mut c, Some("SITE EVERYTHING FILE_LIST_FILENAME_COLUMN 1")).starts_with("200 OK"));
        let r = exchange(&mut c, Some("SITE EVERYTHING QUERY"));
        assert!(r.contains(" FILE alpha.txt\r\n") && !r.contains("FILE_LIST"), "{r}");
        // No results are returned for files the server's index does not hold: a file beside the indexed folder.
        let outside = root.with_extension("outside");
        std::fs::create_dir_all(&outside).unwrap();
        std::fs::write(outside.join("outside-gamma.txt"), b"g").unwrap();
        assert_eq!(count(&mut c, &["SITE EVERYTHING SEARCH outside-gamma"]), "0");
        assert_eq!(total("s=outside-gamma"), "0");
        assert!(exchange(&mut c, Some("QUIT")).starts_with("221"));
        // The client cannot connect when the server is off, or on another port than the one it listens on.
        let (off_http, off_etp) = (free_port(), free_port());
        let off = format!(
            "{}http-enabled = no\n{}etp-enabled = no\n",
            config("http", off_http),
            config("etp", off_etp)
        );
        assert!(start_servers(&state, &off).is_empty());
        for port in [off_http, off_etp] {
            assert!(std::net::TcpStream::connect(("127.0.0.1", port)).is_err(), "port {port} is not served");
        }
        std::fs::remove_dir_all(outside).unwrap();
        std::fs::remove_dir_all(root).unwrap();
    }
}
