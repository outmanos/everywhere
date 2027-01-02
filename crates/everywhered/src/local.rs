//! What the backend of one user's window (`standalone.rs`) adds to its folder index: file contents read when a
//! search asks (`content:`, the hashes, `file-signature:`, containers), and the run history (what was opened from
//! the program, how often and when). The Linux service has its own, per user and with access lists; this backend
//! runs as the user whose files it reads, so what the user may not open is simply not read.

use std::collections::HashMap;
use std::io::{self, BufReader, Read, Seek, SeekFrom, Write};
use std::path::{Path, PathBuf};
use std::sync::Mutex;
use std::sync::atomic::{AtomicBool, AtomicU8, AtomicU64, Ordering};
use std::time::{Duration, Instant};

use everywhere_core::Index;
use everywhere_core::content::{
    ContentSource, Digesting, Digests, Needle, container_entries, digest_reader, scan,
};
use everywhere_core::proto::{
    CANCELLED, JOURNAL_CREATED, JOURNAL_MOVED, JournalEntry, Response, write_frame,
};
use everywhere_core::query::Runs;
use everywhere_core::savefile;

use crate::further::Further;

const MB: u64 = 1024 * 1024;

/// How much one search may read: in all, for how long, and how much of a file `content:` and a pattern look at.
#[derive(Clone, Copy)]
pub(crate) struct Limits {
    pub budget: u64,
    pub time: Duration,
    pub file: u64,
    pub pattern: u64,
}

impl Default for Limits {
    fn default() -> Self {
        // As the Linux service's defaults.
        Self { budget: 2048 * MB, time: Duration::from_secs(15), file: 64 * MB, pattern: 16 * MB }
    }
}

impl Limits {
    /// What a client asks for (`Request::Limits`): 0 keeps the default, and nothing goes above a ceiling.
    pub(crate) fn asked(budget_mb: u32, seconds: u32, file_mb: u32, pattern_mb: u32) -> Self {
        let base = Self::default();
        let pick = |asked: u32, default: u64, ceiling: u64| {
            if asked == 0 { default } else { (u64::from(asked) * MB).min(ceiling) }
        };
        Self {
            budget: pick(budget_mb, base.budget, 16384 * MB),
            time: if seconds == 0 { base.time } else { Duration::from_secs(u64::from(seconds).min(120)) },
            file: pick(file_mb, base.file, 1024 * MB),
            pattern: pick(pattern_mb, base.pattern, 256 * MB),
        }
    }
}

/// An index path as a path to open.
pub(crate) fn fs_path(bytes: &[u8]) -> PathBuf {
    #[cfg(unix)]
    {
        use std::os::unix::ffi::OsStrExt;
        PathBuf::from(std::ffi::OsStr::from_bytes(bytes))
    }
    #[cfg(not(unix))]
    {
        PathBuf::from(String::from_utf8_lossy(bytes).into_owned())
    }
}

/// How a connection's search is stopped from another one (`Request::Cancel`), and how far it is.
#[derive(Default)]
pub(crate) struct Stop {
    /// What the client calls the connection (`Request::Progress`), 0 without a name.
    pub(crate) name: AtomicU64,
    pub(crate) asked: AtomicBool,
    /// The client asked for `Response::Progress` frames.
    pub(crate) progress: AtomicBool,
    pub(crate) done: AtomicU64,
    pub(crate) total: AtomicU64,
    pub(crate) phase: AtomicU8,
}

impl Stop {
    /// A step of the request begins that looks at `total` files.
    pub(crate) fn enter(&self, phase: u8, total: u64) {
        self.phase.store(phase, Ordering::Relaxed);
        self.done.store(0, Ordering::Relaxed);
        self.total.store(total, Ordering::Relaxed);
    }

    pub(crate) fn step(&self) {
        self.done.fetch_add(1, Ordering::Relaxed);
    }

    /// Until `finished`, tells the client how far its request is, a few times a second, once that has taken a quarter of
    /// a second. One that is gone needs no answer.
    pub(crate) fn tell(&self, output: &mut impl Write, finished: &AtomicBool) {
        let started = Instant::now();
        while !finished.load(Ordering::Acquire) {
            std::thread::park_timeout(Duration::from_millis(100));
            if finished.load(Ordering::Acquire) || started.elapsed() < Duration::from_millis(250) {
                continue;
            }
            let frame = Response::Progress {
                done: self.done.load(Ordering::Relaxed),
                total: self.total.load(Ordering::Relaxed),
                phase: self.phase.load(Ordering::Relaxed),
            };
            if write_frame(output, &frame.encode()).and_then(|()| output.flush()).is_err() {
                return self.asked.store(true, Ordering::Release);
            }
        }
    }
}

/// Reads files for one search, within its limits.
pub(crate) struct LocalReader<'a> {
    cancel: Option<&'a Stop>,
    index: &'a Index,
    limits: Limits,
    spent: AtomicU64,
    started: Instant,
    why: Mutex<Option<String>>,
    /// Account names already looked up in this search, by owner SID: a lookup can ask a domain controller.
    #[cfg(windows)]
    accounts: Mutex<std::collections::HashMap<Vec<u8>, Option<String>>>,
    /// Type names already asked for in this search, by folder flag and lowercase extension.
    #[cfg(windows)]
    types: Mutex<std::collections::HashMap<(bool, String), Option<String>>>,
    /// The running programs' paths (lowercase, `\`), listed once, when a search first asks.
    #[cfg(windows)]
    running: std::sync::OnceLock<std::collections::HashSet<String>>,
    /// What Windows Search answered for each `system-index:` query of this search (lowercase paths, `\`), asked once.
    #[cfg(windows)]
    system_index:
        Mutex<std::collections::HashMap<String, Option<std::sync::Arc<std::collections::HashSet<String>>>>>,
    /// Whether a file must still be the size the index has to be read (not for a file list's entries, whose sizes are
    /// what the list says).
    check_size: bool,
}

impl<'a> LocalReader<'a> {
    /// A reader for the entries of a file list: the listed files on this machine, as they are now.
    pub(crate) fn for_list(index: &'a Index, limits: Limits) -> Self {
        Self { check_size: false, ..Self::new(index, limits) }
    }

    /// The entry's properties read now (a file list's row with `filelist-properties`).
    pub(crate) fn props_now(&self, id: u32) -> Option<everywhere_core::props::Props> {
        everywhere_core::content::ContentSource::props(self, id)
    }

    pub(crate) fn new(index: &'a Index, limits: Limits) -> Self {
        Self {
            cancel: None,
            index,
            limits,
            spent: AtomicU64::new(0),
            started: Instant::now(),
            why: Mutex::new(None),
            #[cfg(windows)]
            accounts: Mutex::new(std::collections::HashMap::new()),
            #[cfg(windows)]
            types: Mutex::new(std::collections::HashMap::new()),
            #[cfg(windows)]
            running: std::sync::OnceLock::new(),
            #[cfg(windows)]
            system_index: Mutex::new(std::collections::HashMap::new()),
            check_size: true,
        }
    }

    /// Stops with `CANCELLED` once `stop` is asked for, and says there how far a search is.
    pub(crate) fn unless(self, stop: &'a Stop) -> Self {
        Self { cancel: Some(stop), ..self }
    }

    /// The answer to a request that was cancelled.
    pub(crate) fn cancelled(&self) -> Option<Response> {
        self.stopped().filter(|why| why == CANCELLED).map(Response::Error)
    }

    fn stop(&self, why: String) {
        self.why.lock().unwrap_or_else(|e| e.into_inner()).get_or_insert(why);
    }

    fn over(&self) -> bool {
        if self.why.lock().unwrap_or_else(|e| e.into_inner()).is_some() {
            return true;
        }
        if self.cancel.is_some_and(|stop| stop.asked.load(Ordering::Acquire)) {
            self.stop(CANCELLED.into());
            return true;
        }
        if self.started.elapsed() > self.limits.time {
            self.stop(format!(
                "reading file contents took longer than {} seconds; narrow the search, or search again to go on",
                self.limits.time.as_secs()
            ));
            return true;
        }
        false
    }

    /// Takes `bytes` from the budget; false when it is spent.
    fn charge(&self, bytes: u64) -> bool {
        if self.spent.fetch_add(bytes, Ordering::Relaxed) + bytes > self.limits.budget {
            self.stop(format!(
                "this search would read more than {} MiB of files; narrow it with other terms",
                self.limits.budget / MB
            ));
            return false;
        }
        !self.over()
    }

    /// The entry's file, if it is a file and still the size the index has.
    fn open(&self, id: u32) -> Option<std::fs::File> {
        if self.index.is_dir(id) {
            return None;
        }
        let file = std::fs::File::open(fs_path(&self.index.path_bytes(id))).ok()?;
        let meta = file.metadata().ok()?;
        (meta.is_file() && (!self.check_size || meta.len() == self.index.size(id))).then_some(file)
    }

    /// The entry's number, link count and size on disk, looked at without reading the file.
    #[cfg(windows)]
    fn info(&self, id: u32) -> Option<everywhere_sys::FileInfo> {
        if self.over() {
            return None;
        }
        everywhere_sys::file_info(&fs_path(&self.index.path_bytes(id))).ok()
    }

    #[cfg(not(windows))]
    fn info(&self, _id: u32) -> Option<Info> {
        None
    }
}

/// Stands for the Windows numbers where this backend does not read them.
#[cfg(not(windows))]
// The test build does not warn about it, so the expectation is only for the program itself.
#[cfg_attr(not(test), expect(dead_code, reason = "never made: nothing reads these numbers outside Windows"))]
struct Info {
    file_id: u64,
    links: u32,
    size_on_disk: u64,
}

/// By what a file is taken for the one that was read before: its size and dates.
type Stamp = (u64, std::time::SystemTime, Option<std::time::SystemTime>);

/// The values of a column that are known, by path.
type Cells = HashMap<Vec<u8>, Vec<u8>>;

/// What a connection keeps of files that were read, so that the next request goes on where the last one ran out of time.
#[cfg_attr(not(any(windows, test)), allow(dead_code))]
#[derive(Default)]
pub(crate) struct KeptHashes {
    done: HashMap<Vec<u8>, (Stamp, Digests)>,
    partial: Vec<(Vec<u8>, Stamp, Digesting)>,
    /// Numbers of the requests that are not finished, by which it is and the path.
    pub(crate) numbers: HashMap<(u8, Vec<u8>), Vec<u8>>,
    pub(crate) unread: Further,
    /// The same for the values of Windows properties, by the property's name.
    properties: HashMap<String, (Cells, Further)>,
}

impl KeptHashes {
    pub(crate) const MOST: usize = 16_384;

    /// The values `value` gives of the property `name` for `rows`, or `None` when the time was up (`stopped`) and the same
    /// request will get further: what was read is kept until then.
    pub(crate) fn cells(
        &mut self,
        name: &str,
        (offset, limit): (u32, u32),
        rows: impl Iterator<Item = (u32, Vec<u8>)>,
        mut value: impl FnMut(u32) -> Vec<u8>,
        stopped: impl Fn() -> bool,
    ) -> Option<Vec<Vec<u8>>> {
        const PROPERTIES: usize = 64;
        let (mut known, mut further) = self.properties.remove(name).unwrap_or_default();
        let (mut out, mut unread, mut began) = (Vec::new(), 0, false);
        for (id, path) in rows {
            if let Some(cell) = known.get(&path) {
                out.push(cell.clone());
                continue;
            }
            let cell = if stopped() { Vec::new() } else { value(id) };
            if cell.is_empty() && stopped() {
                unread += 1;
            } else if known.len() < Self::MOST {
                began = true;
                known.insert(path, cell.clone());
            }
            out.push(cell);
        }
        if unread == 0 || !further.gets_further((0, offset, limit), (unread, 0), began) {
            return Some(out);
        }
        if self.properties.len() >= PROPERTIES {
            self.properties.clear();
        }
        self.properties.insert(name.to_owned(), (known, further));
        None
    }
}

#[cfg_attr(not(any(windows, test)), allow(dead_code))]
impl LocalReader<'_> {
    /// As `digests`, but a file that takes more than the limits of one request is read on from where the last one stopped, as
    /// long as nobody wrote to it. `Err` is how far it was read when the time was up.
    pub(crate) fn digests_in_parts(&self, id: u32, kept: &mut KeptHashes) -> Result<Option<Digests>, u64> {
        const PARTS: usize = 8;
        let path = self.index.path_bytes(id);
        let stamp = |file: &std::fs::File| -> Option<Stamp> {
            let meta = file.metadata().ok()?;
            Some((meta.len(), meta.modified().ok()?, meta.created().ok()))
        };
        if self.over() {
            return Err(0);
        }
        let Some(mut file) = self.open(id) else { return Ok(None) };
        let Some(state) = stamp(&file) else { return Ok(None) };
        if let Some((of, digests)) = kept.done.get(&path)
            && *of == state
        {
            return Ok(Some(*digests));
        }
        // One written to just now can be written to again without another date.
        let fine = Duration::from_millis(if cfg!(test) { 20 } else { 3000 });
        let datable = state.1.elapsed().is_ok_and(|since| since > fine);
        let at = kept.partial.iter().position(|(of, was, _)| *of == path && *was == state);
        let mut hashes = at.map_or_else(Digesting::default, |at| kept.partial.remove(at).2);
        let before = hashes.read();
        let room = self.limits.budget.saturating_sub(self.spent.load(Ordering::Relaxed));
        let part = file
            .seek(SeekFrom::Start(before))
            .and_then(|_| hashes.go_on(&mut (&file).take((state.0 - before).min(room)), &|| self.over()));
        if part.is_err() {
            return Ok(None);
        }
        if hashes.read() < state.0 {
            let read = if datable { hashes.read() } else { 1 };
            if datable {
                if kept.partial.len() >= PARTS {
                    kept.partial.remove(0);
                }
                kept.partial.push((path, state, hashes));
            }
            self.charge(state.0 - before); // more than there is room for, or the time is up: says so
            return Err(read);
        }
        self.charge(state.0 - before);
        // Parts of what was there at different times are the hashes of nothing.
        if stamp(&file) != Some(state) {
            return Ok(None);
        }
        let digests = hashes.finish();
        if datable {
            if kept.done.len() >= KeptHashes::MOST {
                kept.done.clear();
            }
            kept.done.insert(path, (state, digests));
        }
        Ok(Some(digests))
    }
}

impl ContentSource for LocalReader<'_> {
    fn begin(&self, total: u64) {
        if let Some(stop) = self.cancel {
            stop.total.fetch_add(total, Ordering::Relaxed);
        }
    }

    fn step(&self) {
        if let Some(stop) = self.cancel {
            stop.step();
        }
    }

    fn digests(&self, id: u32) -> Option<Digests> {
        if !self.charge(self.index.size(id)) {
            return None;
        }
        let mut file = self.open(id)?;
        digest_reader(&mut file, &|| self.over()).ok().flatten()
    }

    fn contains(&self, id: u32, needle: &Needle) -> Option<bool> {
        let limit =
            if needle.is_pattern() { self.limits.file.min(self.limits.pattern) } else { self.limits.file };
        if !self.charge(self.index.size(id).min(limit)) {
            return None;
        }
        let mut file = self.open(id)?;
        scan(&mut file, needle, limit, &|| self.over()).ok().flatten()
    }

    // What the file system numbers a file with, its links and its size on disk: asked of Windows for each file
    // (within the search's time limit). Elsewhere this backend does not read them and the functions find nothing.
    fn disk_size(&self, id: u32) -> Option<u64> {
        self.info(id).map(|info| info.size_on_disk)
    }

    fn hard_links(&self, id: u32) -> Option<u64> {
        self.info(id).map(|info| u64::from(info.links))
    }

    fn file_id(&self, id: u32) -> Option<u64> {
        self.info(id).map(|info| info.file_id)
    }

    fn parent_file_id(&self, id: u32) -> Option<u64> {
        self.info(self.index.parent(id)?).map(|info| info.file_id)
    }

    #[cfg(windows)]
    fn hard_link_paths(&self, id: u32) -> Option<Vec<Vec<u8>>> {
        let own = self.index.path_bytes(id);
        if self.info(id)?.links < 2 {
            return Some(vec![own]);
        }
        let names = everywhere_sys::hard_link_paths(&fs_path(&own)).ok()?;
        Some(names.iter().map(|name| name.to_string_lossy().into_owned().into_bytes()).collect())
    }

    #[cfg(not(windows))]
    fn hard_link_paths(&self, _id: u32) -> Option<Vec<Vec<u8>>> {
        None
    }

    // Read now, as the property reader reads it for the store (`from-disk:`).
    fn props(&self, id: u32) -> Option<everywhere_core::props::Props> {
        let ext = property_extension(self.index, id)?;
        let file = self.open(id)?;
        let len = file.metadata().ok()?.len();
        if !self.charge(len.min(MB)) {
            return None;
        }
        let mut props = everywhere_core::props::extract(&file, len, &ext)?;
        props.size = self.index.size(id);
        props.mtime = self.index.content_date(id);
        Some(props)
    }

    fn head(&self, id: u32, len: usize) -> Option<Vec<u8>> {
        if !self.charge(len as u64) {
            return None;
        }
        let file = self.open(id)?;
        let mut buf = Vec::with_capacity(len);
        file.take(len as u64).read_to_end(&mut buf).ok()?;
        Some(buf)
    }

    fn tail(&self, id: u32, len: usize) -> Option<Vec<u8>> {
        if !self.charge(len as u64) {
            return None;
        }
        let mut file = self.open(id)?;
        use std::io::{Read as _, Seek as _};
        let size = file.metadata().ok()?.len();
        file.seek(std::io::SeekFrom::Start(size.saturating_sub(len as u64))).ok()?;
        let mut buf = Vec::with_capacity(len);
        file.take(len as u64).read_to_end(&mut buf).ok()?;
        Some(buf)
    }

    fn text_facts(&self, id: u32) -> Option<everywhere_core::content::TextFacts> {
        let size = self.index.size(id);
        // Of part of a file neither answer is known.
        if size > self.limits.file || !self.charge(size) {
            return None;
        }
        let mut file = self.open(id)?;
        everywhere_core::content::text_facts(&mut file, &|| self.over()).ok().flatten()
    }

    fn container_count(&self, id: u32) -> Option<u64> {
        let file = self.open(id)?;
        let len = file.metadata().ok()?.len();
        if !self.charge(len.min(MB)) {
            return None;
        }
        container_entries(&file, len, false).map(|(count, _)| count)
    }

    fn container_names(&self, id: u32) -> Option<Vec<String>> {
        let file = self.open(id)?;
        let len = file.metadata().ok()?.len();
        if !self.charge(len.min(4 * MB)) {
            return None;
        }
        container_entries(&file, len, true).map(|(_, names)| names)
    }

    // Asked of Windows' property system for each entry the function applies to.
    #[cfg(windows)]
    fn shell(&self, id: u32, name: &str, fast: bool) -> Option<everywhere_core::content::ShellValue> {
        use everywhere_core::content::ShellValue as Value;
        if self.over() {
            return None;
        }
        // The shell parses only Windows' own separators.
        let path = String::from_utf8_lossy(&self.index.path_bytes(id)).replace('/', "\\");
        Some(match everywhere_sys::shell_property(Path::new(&path), name, fast)? {
            everywhere_sys::ShellValue::Bool(yes) => Value::Bool(yes),
            everywhere_sys::ShellValue::Time(at) => Value::Time(at),
            everywhere_sys::ShellValue::Text(text) => Value::Text(text),
            everywhere_sys::ShellValue::Number(n) => Value::Number(n),
        })
    }

    // Asked of Windows for each entry (within the search's time limit): the owner's SID, then its name once per SID.
    #[cfg(windows)]
    fn owner(&self, id: u32) -> Option<String> {
        if self.over() {
            return None;
        }
        let sid = everywhere_sys::file_owner_sid(&fs_path(&self.index.path_bytes(id))).ok()?;
        let mut accounts = self.accounts.lock().unwrap_or_else(|e| e.into_inner());
        accounts.entry(sid).or_insert_with_key(|sid| everywhere_sys::account_name(sid).ok()).clone()
    }

    // Asked of Windows once per extension: the file itself is not opened.
    #[cfg(windows)]
    fn type_name(&self, id: u32) -> Option<String> {
        let name = String::from_utf8_lossy(self.index.name(id)).into_owned();
        let folder = self.index.is_dir(id);
        let ext =
            Path::new(&name).extension().map(|e| e.to_string_lossy().to_lowercase()).unwrap_or_default();
        let mut types = self.types.lock().unwrap_or_else(|e| e.into_inner());
        types
            .entry((folder, ext))
            .or_insert_with(|| everywhere_sys::shell_type_name(Path::new(&name), folder))
            .clone()
    }

    // Windows Search is asked once per query and search, as the user this backend runs as; each entry is then a lookup.
    #[cfg(windows)]
    fn system_index(&self, id: u32, query: &str) -> Option<bool> {
        let found = {
            let mut asked = self.system_index.lock().unwrap_or_else(|e| e.into_inner());
            asked
                .entry(query.to_owned())
                .or_insert_with(|| match everywhere_sys::system_index_paths(query) {
                    Ok(paths) => Some(std::sync::Arc::new(paths.iter().map(|p| p.to_lowercase()).collect())),
                    Err(error) => {
                        self.stop(format!("`system-index:` could not ask Windows Search: {error}"));
                        None
                    }
                })
                .clone()?
        };
        let path = String::from_utf8_lossy(&self.index.path_bytes(id)).replace('/', "\\").to_lowercase();
        Some(found.contains(&path))
    }

    // The process list is read once per search; each file is then a lookup by path.
    #[cfg(windows)]
    fn running(&self, id: u32) -> bool {
        let key = |path: &str| path.replace('/', "\\").to_lowercase();
        let running = self.running.get_or_init(|| {
            everywhere_sys::running_program_paths()
                .unwrap_or_default()
                .iter()
                .map(|path| key(&path.to_string_lossy()))
                .collect()
        });
        !self.index.is_dir(id) && running.contains(&key(&String::from_utf8_lossy(&self.index.path_bytes(id))))
    }

    // Asked of Windows for each file; elsewhere there are no alternate data streams to list.
    #[cfg(windows)]
    fn streams(&self, id: u32) -> Option<Vec<String>> {
        if self.over() {
            return None;
        }
        everywhere_sys::stream_names(&fs_path(&self.index.path_bytes(id))).ok()
    }

    fn stopped(&self) -> Option<String> {
        self.why.lock().unwrap_or_else(|e| e.into_inner()).clone()
    }
}

/// Now, as a Windows FILETIME (the index's time format).
pub(crate) fn now_filetime() -> i64 {
    let since = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap_or_default();
    (since.as_secs() as i64 + 11_644_473_600) * 10_000_000 + i64::from(since.subsec_nanos() / 100)
}

/// Where the backend keeps its files and what it journals, from `everywhered.conf` (Options > Indexes writes them):
/// `database-location = FOLDER`, `multi-user-database = yes` (a file name per user, as Everything's
/// `Everything-%username%.db`), `journal = no`, `journal-max-size = KB`.
#[derive(Debug, Clone, PartialEq)]
pub(crate) struct StoreConfig {
    pub folder: Option<PathBuf>,
    pub per_user: bool,
    pub journal: bool,
    pub journal_max_bytes: usize,
    /// `recent-changes = no` (Everything's "Index recent changes" off): live changes do not mark when an entry changed,
    /// so `rc:` and Date Recently Changed see nothing, and no USN journal is loaded into them.
    pub recent_changes: bool,
    /// `filelist-properties = yes` (Everything's `filelist_properties`): in a file list, properties the list does not
    /// give (Width, SHA256...) and contents are read from the listed files on this machine.
    pub filelist_properties: bool,
    /// `index-date-created = no`, `index-date-accessed = no`, `index-attributes = no`, `index-size = no`,
    /// `index-date-modified = no` (Options > Indexes, Everything's smallest memory recipe): the fields
    /// the index leaves out and reads from the disk when asked (`everywhere_core::omit`).
    pub omit: u8,
    /// `fast-sort = size, date-modified, ...`: the orderings kept ready for sorting, as Everything's fast sorts; those two
    /// without a line, and none with `none`.
    pub fast_sorts: Vec<everywhere_core::SortKey>,
    /// Options > Indexes > Folders: `folder = PATH [| no-monitor] [| rescan MINUTES]`, indexed beside the drives or
    /// the chosen folder.
    pub folders: Vec<FolderSetting>,
    /// Options > Indexes > File Lists: `file-list = PATH`, whose entries are in the index too.
    pub file_lists: Vec<PathBuf>,
    /// Options > Indexes > NTFS, ReFS, FAT and Network Drives: `volume = C: [| exclude] [| only C:\A;C:\B]
    /// [| no-monitor]`.
    pub volumes: Vec<VolumeSetting>,
    /// `auto-include-fixed = refs, fat` and `auto-include-removable = ntfs, refs, fat`: the volumes of those file
    /// systems the drive modes index beside the fixed NTFS ones; `auto-include-network = yes` the mapped drives.
    pub auto_fixed: Vec<String>,
    pub auto_removable: Vec<String>,
    pub auto_network: bool,
    /// `auto-include-ntfs = no`: the fixed NTFS volumes are indexed only when a `volume` line includes them, as
    /// Everything's -no-auto-index and -choose-volumes have it (yes when not given).
    pub auto_ntfs: bool,
    /// `auto-remove-offline = ntfs, refs, fat, network`: the kinds of volume whose entries leave the index when the
    /// volume is not there; the others' stay until it is back (Everything's "Automatically remove offline volumes",
    /// on for NTFS only by default).
    pub auto_remove_offline: Vec<String>,
    /// Options > Indexes > Network Indexes: other computers' indexes, read over ETP.
    pub network_indexes: Vec<crate::netindex::NetworkIndex>,
    /// Options > Indexes > Properties: which files the background reader reads properties from.
    pub props: PropSettings,
    /// Options > Indexes > NTFS and ReFS: `usn = X: | max KB | delta KB [| recent]`, a volume whose USN journal is on.
    pub usn: Vec<UsnSetting>,
}

/// A volume's USN journal as the NTFS and ReFS pages set it.
#[derive(Debug, Clone, PartialEq, Eq)]
pub(crate) struct UsnSetting {
    /// The drive, as `c:`.
    pub drive: String,
    pub max_kb: u64,
    pub delta_kb: u64,
    /// Load what the journal holds into the recent changes.
    pub recent: bool,
}

/// Options > Indexes > Properties: `properties-only-folders`, `properties-exclude-folders`, `properties-only-files`,
/// `properties-exclude-files` (patterns separated by `;`), `properties-skip-not-indexed`, `properties-skip-recall` (on
/// unless `no`: a file kept online is not downloaded to read its tags) and `properties-max-size` (MB, 0 for none).
#[derive(Debug, Clone, PartialEq, Eq)]
pub(crate) struct PropSettings {
    pub only_folders: Vec<String>,
    pub exclude_folders: String,
    pub only_files: String,
    pub exclude_files: String,
    pub skip_not_indexed: bool,
    pub skip_recall: bool,
    pub max_mb: u64,
    /// `indexed-properties`: the properties kept, as Everything's list on the Properties page; `None` (no line) keeps
    /// every property Everywhere reads, for files and folders.
    pub indexed: Option<Vec<everywhere_core::props::Field>>,
    /// `property-folders`: indexed properties kept for folders too; `property-no-files`: ones not kept for files.
    pub folders: Vec<everywhere_core::props::Field>,
    pub no_files: Vec<everywhere_core::props::Field>,
    /// `property-fast-sort`: properties whose order is kept ready, as names `SortKey::from_name` reads.
    pub fast_sort: Vec<everywhere_core::SortKey>,
    /// `property-user-values = PATH;PATH`: lists of full paths and values (Everything's `property_user_values`), over
    /// every other source.
    pub user_values: Vec<PathBuf>,
    /// `property-alternate-data-stream-utf8 = Comment=Comment;Tags=My tags` (and `-ansi`, `-wchar`): a property's value
    /// is the text of the named stream of the file (NTFS), as Everything's `property_alternate_data_stream_*`.
    pub streams: Vec<(everywhere_core::props::sources::StreamText, everywhere_core::props::Field, String)>,
    /// `property-summary-information = yes`: values from the `\005SummaryInformation` stream (off by default: it is a
    /// look at every file).
    pub summary_information: bool,
    /// `property-desktop-ini = no`: a folder's `desktop.ini` is not read for its title, subject, author, tags and
    /// comment.
    pub desktop_ini: bool,
}

impl Default for PropSettings {
    fn default() -> Self {
        Self {
            only_folders: Vec::new(),
            exclude_folders: String::new(),
            only_files: String::new(),
            exclude_files: String::new(),
            skip_not_indexed: false,
            skip_recall: true,
            max_mb: 0,
            indexed: None,
            folders: Vec::new(),
            no_files: Vec::new(),
            user_values: Vec::new(),
            streams: Vec::new(),
            summary_information: false,
            desktop_ini: true,
            fast_sort: Vec::new(),
        }
    }
}

impl PropSettings {
    /// Whether property `field` is kept for an entry that is a folder or a file.
    pub fn kept(&self, field: everywhere_core::props::Field, folder: bool) -> bool {
        match &self.indexed {
            None => true,
            Some(list) => {
                list.contains(&field)
                    && if folder { self.folders.contains(&field) } else { !self.no_files.contains(&field) }
            }
        }
    }

    /// Whether any property is kept for folders.
    pub fn wants_folders(&self) -> bool {
        self.indexed.is_none() || !self.folders.is_empty()
    }

    /// The folder and file rules as exclusions, for `Excludes::excludes_path`.
    pub fn excludes(&self) -> Result<everywhere_core::exclude::Excludes, String> {
        let mut text = String::new();
        if !self.exclude_folders.is_empty() {
            text.push_str(&format!("exclude-folder = {}\n", self.exclude_folders));
        }
        if !self.only_files.is_empty() {
            text.push_str(&format!("include-only-files = {}\n", self.only_files));
        }
        if !self.exclude_files.is_empty() {
            text.push_str(&format!("exclude-files = {}\n", self.exclude_files));
        }
        everywhere_core::exclude::Excludes::parse(&text)
    }
}

/// One volume's settings: in the index or not, only some of its folders, followed or not.
#[derive(Debug, Clone, PartialEq, Eq)]
pub(crate) struct VolumeSetting {
    /// The drive, as `c:`.
    pub drive: String,
    pub include: bool,
    pub only: Vec<PathBuf>,
    pub monitor: bool,
    pub watch: WatchSetting,
    /// The FAT and Network Drives pages' "Update": read it again every so many minutes (0: never).
    pub update_minutes: u32,
    /// Read it again at a day and an hour.
    pub schedule: Option<Schedule>,
}

/// How a folder or volume is followed: the change buffer's size, whether a full buffer reads it again, and whether a
/// scheduled rescan reads only the folders whose date changed (Everything's Buffer size, Rescan on full buffer and
/// Fast rescan). Written `| buffer KB`, `| no-rescan-on-full`, `| fast-rescan`.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub(crate) struct WatchSetting {
    pub buffer_kb: u32,
    pub rescan_on_full: bool,
    pub fast_rescan: bool,
}

impl Default for WatchSetting {
    fn default() -> Self {
        Self { buffer_kb: 64, rescan_on_full: true, fast_rescan: false }
    }
}

impl WatchSetting {
    /// Takes one `|` part if it is a watch setting; says whether it was.
    fn take(&mut self, part: &str) -> Result<bool, String> {
        if let Some(kb) = part.strip_prefix("buffer ") {
            self.buffer_kb = kb
                .trim()
                .parse::<u32>()
                .ok()
                .filter(|k| (1..=64 * 1024).contains(k))
                .ok_or_else(|| format!("`{kb}` is not a buffer size in KB"))?;
        } else if part == "no-rescan-on-full" {
            self.rescan_on_full = false;
        } else if part == "fast-rescan" {
            self.fast_rescan = true;
        } else {
            return Ok(false);
        }
        Ok(true)
    }
}

/// `rescan N` and `update N`: minutes, at most a week.
fn minutes(text: &str) -> Result<u32, String> {
    text.trim()
        .parse::<u32>()
        .ok()
        .filter(|&m| (1..=7 * 24 * 60).contains(&m))
        .ok_or_else(|| format!("`{text}` is not a number of minutes"))
}

/// "Every day at 03:00", "Every Sunday at 03:00": a folder or volume is read again then. Written `| at day 03:00`,
/// `| at sunday 03:00`.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub(crate) struct Schedule {
    /// 0 is Sunday; None is every day.
    pub weekday: Option<u32>,
    /// Minutes after midnight, by the clock of this computer.
    pub minute: u32,
}

impl Schedule {
    const DAYS: [&str; 7] = ["sunday", "monday", "tuesday", "wednesday", "thursday", "friday", "saturday"];

    fn parse(text: &str) -> Result<Self, String> {
        let wrong = || format!("`{text}` is not a day and an hour, such as day 03:00 or sunday 03:00");
        let (day, time) = text.trim().split_once(' ').ok_or_else(wrong)?;
        let day = day.to_ascii_lowercase();
        let weekday = match Self::DAYS.iter().position(|d| *d == day) {
            Some(day) => Some(day as u32),
            None if day == "day" => None,
            None => return Err(wrong()),
        };
        let (hour, minute) = time.trim().split_once(':').ok_or_else(wrong)?;
        match (hour.parse::<u32>(), minute.parse::<u32>()) {
            (Ok(hour @ 0..=23), Ok(minute @ 0..=59)) => Ok(Self { weekday, minute: hour * 60 + minute }),
            _ => Err(wrong()),
        }
    }

    /// The last time it was due at `now`; both in seconds since 1970 by the local clock.
    #[cfg_attr(not(windows), allow(dead_code))]
    pub(crate) fn last_due(self, now: i64) -> i64 {
        const DAY: i64 = 24 * 60 * 60;
        let time = i64::from(self.minute) * 60;
        let mut day = now.div_euclid(DAY);
        if day * DAY + time > now {
            day -= 1;
        }
        if let Some(weekday) = self.weekday {
            // 1970-01-01 was a Thursday.
            day -= (day + 4 - i64::from(weekday)).rem_euclid(7);
        }
        day * DAY + time
    }
}

/// The file system kinds the volume pages name: `ntfs`, `refs`, `fat` (FAT, FAT32 and exFAT).
pub(crate) fn filesystem_kind(filesystem: &str) -> &'static str {
    let fs = filesystem.to_ascii_lowercase();
    if fs == "ntfs" {
        "ntfs"
    } else if fs == "refs" {
        "refs"
    } else if fs.contains("fat") {
        "fat"
    } else {
        ""
    }
}

/// One folder of Options > Indexes > Folders.
#[derive(Debug, Clone, PartialEq, Eq)]
pub(crate) struct FolderSetting {
    pub path: PathBuf,
    /// Follow its changes as they happen (on by default).
    pub monitor: bool,
    /// What is in its folders too (on by default); off, only what is directly in it (`| no-subfolders`).
    pub subfolders: bool,
    /// Read it again every so many minutes (0: never).
    pub rescan_minutes: u32,
    /// Read it again at a day and an hour.
    pub schedule: Option<Schedule>,
    pub watch: WatchSetting,
}

impl Default for StoreConfig {
    fn default() -> Self {
        Self {
            folder: None,
            per_user: false,
            journal: true,
            journal_max_bytes: 64 << 20,
            recent_changes: true,
            filelist_properties: false,
            omit: 0,
            // As in Everything.
            fast_sorts: vec![everywhere_core::SortKey::Size, everywhere_core::SortKey::Modified],
            folders: Vec::new(),
            file_lists: Vec::new(),
            volumes: Vec::new(),
            auto_fixed: Vec::new(),
            auto_removable: Vec::new(),
            auto_network: false,
            auto_ntfs: true,
            auto_remove_offline: vec!["ntfs".to_owned()],
            network_indexes: Vec::new(),
            props: PropSettings::default(),
            usn: Vec::new(),
        }
    }
}

impl StoreConfig {
    /// Reads its lines of the config file; the other lines are other readers'. A mistake names its line.
    pub(crate) fn parse(text: &str) -> Result<Self, String> {
        let mut out = Self::default();
        for (n, line) in text.lines().enumerate() {
            let line = everywhere_core::without_comment(line);
            let Some((key, value)) = line.split_once('=') else { continue };
            let (key, value) = (key.trim(), value.trim());
            let at = |what: String| format!("line {}: {what}", n + 1);
            let yes = || match value.to_ascii_lowercase().as_str() {
                "yes" | "true" | "1" | "on" => Ok(true),
                "no" | "false" | "0" | "off" => Ok(false),
                other => Err(at(format!("`{other}` is not yes or no"))),
            };
            match key {
                "database-location" if !value.is_empty() => {
                    let folder = PathBuf::from(value);
                    if !folder.is_absolute() {
                        return Err(at(format!("`{value}` is not an absolute folder")));
                    }
                    out.folder = Some(folder);
                }
                "multi-user-database" => out.per_user = yes()?,
                "journal" => out.journal = yes()?,
                "recent-changes" => out.recent_changes = yes()?,
                "filelist-properties" => out.filelist_properties = yes()?,
                "index-date-created"
                | "index-date-accessed"
                | "index-attributes"
                | "index-size"
                | "index-date-modified" => {
                    let field = match key {
                        "index-date-created" => everywhere_core::omit::CREATED,
                        "index-date-accessed" => everywhere_core::omit::ACCESSED,
                        "index-size" => everywhere_core::omit::SIZE,
                        "index-date-modified" => everywhere_core::omit::MODIFIED,
                        _ => everywhere_core::omit::ATTRIBUTES,
                    };
                    if yes()? {
                        out.omit &= !field;
                    } else {
                        out.omit |= field;
                    }
                }
                "folder" if !value.is_empty() => {
                    let mut parts = value.split('|').map(str::trim);
                    let path = PathBuf::from(parts.next().unwrap_or(""));
                    if !path.is_absolute() {
                        return Err(at(format!("`{}` is not a full folder path", path.display())));
                    }
                    let mut setting = FolderSetting {
                        path,
                        monitor: true,
                        subfolders: true,
                        rescan_minutes: 0,
                        schedule: None,
                        watch: WatchSetting::default(),
                    };
                    for part in parts {
                        if part == "no-monitor" {
                            setting.monitor = false;
                        } else if let Some(text) = part.strip_prefix("rescan ") {
                            setting.rescan_minutes = minutes(text).map_err(at)?;
                        } else if let Some(text) = part.strip_prefix("at ") {
                            setting.schedule = Some(Schedule::parse(text).map_err(at)?);
                        } else if part == "no-subfolders" {
                            setting.subfolders = false;
                        } else if setting.watch.take(part).map_err(at)? {
                        } else {
                            return Err(at(format!("`{part}` is not a folder setting")));
                        }
                    }
                    out.folders.push(setting);
                }
                "volume" if !value.is_empty() => {
                    let mut parts = value.split('|').map(str::trim);
                    let drive = parts.next().unwrap_or("").trim_end_matches(['\\', '/']).to_ascii_lowercase();
                    if drive.len() != 2 || !drive.as_bytes()[0].is_ascii_alphabetic() || !drive.ends_with(':')
                    {
                        return Err(at(format!("`{drive}` is not a drive such as C:")));
                    }
                    let mut setting = VolumeSetting {
                        drive,
                        include: true,
                        only: Vec::new(),
                        monitor: true,
                        watch: WatchSetting::default(),
                        update_minutes: 0,
                        schedule: None,
                    };
                    for part in parts {
                        if let Some(text) = part.strip_prefix("update ") {
                            setting.update_minutes = minutes(text).map_err(at)?;
                        } else if let Some(text) = part.strip_prefix("at ") {
                            setting.schedule = Some(Schedule::parse(text).map_err(at)?);
                        } else if setting.watch.take(part).map_err(at)? {
                        } else if part == "exclude" {
                            setting.include = false;
                        } else if part == "no-monitor" {
                            setting.monitor = false;
                        } else if let Some(folders) = part.strip_prefix("only ") {
                            for folder in folders.split(';').map(str::trim).filter(|f| !f.is_empty()) {
                                let folder = PathBuf::from(folder);
                                if !folder.is_absolute() {
                                    return Err(at(format!(
                                        "`{}` is not a full folder path",
                                        folder.display()
                                    )));
                                }
                                setting.only.push(folder);
                            }
                        } else {
                            return Err(at(format!("`{part}` is not a volume setting")));
                        }
                    }
                    out.volumes.retain(|v| v.drive != setting.drive);
                    out.volumes.push(setting);
                }
                "auto-include-fixed" | "auto-include-removable" => {
                    let mut kinds = Vec::new();
                    for name in value.split([',', ';']).map(str::trim).filter(|n| !n.is_empty()) {
                        if !["ntfs", "refs", "fat"].contains(&name) {
                            return Err(at(format!("`{name}` is not ntfs, refs or fat")));
                        }
                        kinds.push(name.to_owned());
                    }
                    if key == "auto-include-fixed" {
                        out.auto_fixed = kinds;
                    } else {
                        out.auto_removable = kinds;
                    }
                }
                "auto-include-network" => out.auto_network = yes()?,
                "auto-include-ntfs" => out.auto_ntfs = yes()?,
                "auto-remove-offline" => {
                    let mut kinds = Vec::new();
                    for name in value.split([',', ';']).map(str::trim).filter(|n| !n.is_empty()) {
                        if !["ntfs", "refs", "fat", "network"].contains(&name) {
                            return Err(at(format!("`{name}` is not ntfs, refs, fat or network")));
                        }
                        kinds.push(name.to_owned());
                    }
                    out.auto_remove_offline = kinds;
                }
                "usn" if !value.is_empty() => {
                    let mut parts = value.split('|').map(str::trim);
                    let drive = parts.next().unwrap_or("").trim_end_matches(['\\', '/']).to_ascii_lowercase();
                    if drive.len() != 2 || !drive.as_bytes()[0].is_ascii_alphabetic() || !drive.ends_with(':')
                    {
                        return Err(at(format!("`{drive}` is not a drive such as C:")));
                    }
                    // Everything's defaults: 32 MB, growing by 8 MB.
                    let mut setting = UsnSetting { drive, max_kb: 32768, delta_kb: 8192, recent: false };
                    for part in parts {
                        let (key, number) = part.split_once(' ').map_or((part, ""), |(k, n)| (k, n.trim()));
                        let kb = || {
                            number
                                .parse::<u64>()
                                .ok()
                                .filter(|&k| k > 0)
                                .ok_or_else(|| at(format!("`{number}` is not a size in KB")))
                        };
                        match key {
                            "max" => setting.max_kb = kb()?,
                            "delta" => setting.delta_kb = kb()?,
                            "recent" => setting.recent = true,
                            _ => return Err(at(format!("`{part}` is not a USN journal setting"))),
                        }
                    }
                    out.usn.retain(|u| u.drive != setting.drive);
                    out.usn.push(setting);
                }
                "properties-only-folders" => {
                    out.props.only_folders =
                        value.split(';').map(str::trim).filter(|f| !f.is_empty()).map(str::to_owned).collect()
                }
                "properties-exclude-folders" => out.props.exclude_folders = value.to_owned(),
                "properties-only-files" => out.props.only_files = value.to_owned(),
                "properties-exclude-files" => out.props.exclude_files = value.to_owned(),
                "properties-skip-not-indexed" => out.props.skip_not_indexed = yes()?,
                "properties-skip-recall" => out.props.skip_recall = yes()?,
                "indexed-properties" => out.props.indexed = Some(property_names(value)),
                "property-folders" => out.props.folders = property_names(value),
                "property-user-values" => {
                    out.props.user_values = Vec::new();
                    for path in value.split(';').map(str::trim).filter(|p| !p.is_empty()) {
                        let path = PathBuf::from(path.trim_matches('"'));
                        if !path.is_absolute() {
                            return Err(at(format!("`{}` is not a full file path", path.display())));
                        }
                        out.props.user_values.push(path);
                    }
                }
                "property-alternate-data-stream-utf8"
                | "property-alternate-data-stream-ansi"
                | "property-alternate-data-stream-wchar" => {
                    use everywhere_core::props::sources::{StreamText, stream_map};
                    let how = match key {
                        "property-alternate-data-stream-utf8" => StreamText::Utf8,
                        "property-alternate-data-stream-ansi" => StreamText::Ansi,
                        _ => StreamText::Wide,
                    };
                    out.props.streams.retain(|(h, _, _)| *h != how);
                    out.props
                        .streams
                        .extend(stream_map(value).into_iter().map(|(field, stream)| (how, field, stream)));
                }
                "property-summary-information" => out.props.summary_information = yes()?,
                "property-desktop-ini" => out.props.desktop_ini = yes()?,
                "property-no-files" => out.props.no_files = property_names(value),
                "property-fast-sort" => {
                    out.props.fast_sort = value
                        .split([';', ','])
                        .map(str::trim)
                        .filter(|n| !n.is_empty())
                        .filter_map(|name| {
                            let dashed = name.to_lowercase().replace(' ', "-");
                            let key = everywhere_core::SortKey::from_name(&dashed)
                                .or_else(|| everywhere_core::SortKey::from_name(&dashed.replace('-', "")));
                            if key.is_none() {
                                eprintln!("everywhered.conf: `{name}` has no fast sort");
                            }
                            key
                        })
                        .collect()
                }
                "properties-max-size" => {
                    out.props.max_mb =
                        value.parse().map_err(|_| at(format!("`{value}` is not a size in MB")))?
                }
                "network-index" if !value.is_empty() => {
                    out.network_indexes.push(crate::netindex::NetworkIndex::parse(value).map_err(at)?)
                }
                "file-list" if !value.is_empty() => {
                    let path = PathBuf::from(value);
                    if !path.is_absolute() {
                        return Err(at(format!("`{value}` is not a full path")));
                    }
                    out.file_lists.push(path);
                }
                "fast-sort" => {
                    use everywhere_core::SortKey;
                    out.fast_sorts.clear();
                    for name in value.split([',', ';']).map(str::trim).filter(|n| !n.is_empty()) {
                        let key = match name {
                            "none" => continue,
                            "size" => SortKey::Size,
                            "extension" => SortKey::Extension,
                            "date-modified" => SortKey::Modified,
                            "date-created" => SortKey::Created,
                            "date-accessed" => SortKey::Accessed,
                            "attributes" => SortKey::Attributes,
                            other => return Err(at(format!("`{other}` is not a fast sort"))),
                        };
                        if !out.fast_sorts.contains(&key) {
                            out.fast_sorts.push(key);
                        }
                    }
                }
                "journal-max-size" => {
                    let kb: usize =
                        value.parse().map_err(|_| at(format!("`{value}` is not a size in KB")))?;
                    if !(64..=(1 << 20)).contains(&kb) {
                        return Err(at(format!("`{value}` KB is not between 64 KB and 1 GB")));
                    }
                    out.journal_max_bytes = kb << 10;
                }
                _ => {}
            }
        }
        Ok(out)
    }

    /// The file the index of this kind is kept in: in the configured folder or `default_folder`, with the user's name
    /// in it when each user has a file of their own.
    pub(crate) fn database_file(&self, default_folder: &Path, kind: &str, user: &str) -> PathBuf {
        let folder = self.folder.as_deref().unwrap_or(default_folder);
        let safe: String =
            user.chars().filter(|c| c.is_alphanumeric() || matches!(c, '-' | '_' | '.')).collect();
        if self.per_user && !safe.is_empty() {
            folder.join(format!("index-{kind}-{safe}.db"))
        } else {
            folder.join(format!("index-{kind}.db"))
        }
    }
}

/// What the index saw change, newest last; bounded by both serialized bytes and entry count.
pub(crate) struct Journal {
    next: u64,
    pub(crate) entries: std::collections::VecDeque<JournalEntry>,
    bytes: usize,
    max_bytes: usize,
    enabled: bool,
    dirty: bool,
    file: Option<PathBuf>,
}

impl Default for Journal {
    fn default() -> Self {
        Self {
            next: 0,
            entries: Default::default(),
            bytes: 0,
            max_bytes: 64 << 20,
            enabled: true,
            dirty: false,
            file: None,
        }
    }
}

impl Journal {
    const KEEP: usize = 100_000;

    /// The journal kept in `file`, or an empty one (a missing or unreadable file starts afresh).
    pub(crate) fn open(file: Option<PathBuf>) -> Self {
        let mut journal = Self { file, ..Self::default() };
        if let Some(path) = journal.file.clone()
            && let Ok(loaded) = Self::load(&path)
        {
            journal.next = loaded.next;
            journal.bytes = loaded.bytes;
            journal.entries = loaded.entries;
        }
        journal
    }

    /// Options > Indexes: whether changes are logged at all, and the journal's largest size; older entries go to fit.
    pub(crate) fn configure(&mut self, enabled: bool, max_bytes: usize) {
        self.enabled = enabled;
        self.max_bytes = max_bytes;
        while self.bytes > self.max_bytes {
            let Some(old) = self.entries.pop_front() else { break };
            self.bytes -= Self::size(&old);
            self.dirty = true;
        }
    }

    pub(crate) fn add(&mut self, action: u8, path: &[u8]) {
        self.add_at(action, path, now_filetime());
    }

    /// A change that happened at `time` (a FILETIME), as the USN journal recorded it.
    pub(crate) fn add_at(&mut self, action: u8, path: &[u8], time: i64) {
        self.push(action, path, &[], time);
    }

    /// A rename or move (`JOURNAL_RENAMED`, `JOURNAL_MOVED`): `path` is where it is now, `old` where it was.
    pub(crate) fn add_move(&mut self, action: u8, path: &[u8], old: &[u8]) {
        self.push(action, path, old, now_filetime());
    }

    /// Takes back the deletion of `path` among the last entries, when it is there: the move it was part of is journaled
    /// as one entry instead.
    pub(crate) fn forget_deleted(&mut self, path: &[u8]) -> bool {
        let start = self.entries.len().saturating_sub(256);
        if let Some(at) = (start..self.entries.len()).rev().find(|&at| {
            self.entries[at].action == everywhere_core::proto::JOURNAL_DELETED
                && self.entries[at].path == path
        }) && let Some(gone) = self.entries.remove(at)
        {
            self.bytes -= Self::size(&gone);
            self.dirty = true;
            return true;
        }
        false
    }

    /// What an entry takes in the file.
    fn size(entry: &JournalEntry) -> usize {
        25 + entry.path.len() + entry.old.len()
    }

    fn push(&mut self, action: u8, path: &[u8], old: &[u8], time: i64) {
        let size = 25 + path.len() + old.len();
        if !self.enabled || size > self.max_bytes || path.len() > 4096 || old.len() > 4096 {
            return;
        }
        self.next = self.next.saturating_add(1);
        while self.entries.len() >= Self::KEEP || self.bytes + size > self.max_bytes {
            if let Some(gone) = self.entries.pop_front() {
                self.bytes -= Self::size(&gone);
            } else {
                break;
            }
        }
        self.entries.push_back(JournalEntry {
            id: self.next,
            time,
            action,
            path: path.to_vec(),
            old: old.to_vec(),
        });
        self.bytes += size;
        self.dirty = true;
    }

    /// Writes the journal when it changed since the last time.
    /// Saves it when that was not done for a while (`savefile::due`).
    #[cfg(windows)]
    pub(crate) fn save_if_due(&mut self) {
        if self.dirty
            && self.file.as_deref().is_some_and(|path| savefile::due(path, Duration::from_secs(300)))
        {
            self.save();
        }
    }

    pub(crate) fn save(&mut self) {
        if !self.dirty {
            return;
        }
        let Some(path) = self.file.clone() else { return };
        let write = || -> io::Result<()> {
            if let Some(folder) = path.parent() {
                std::fs::create_dir_all(folder)?;
            }
            savefile::save(&path, |out| {
                out.write_all(b"EVWHJR02")?;
                out.write_all(&self.next.to_le_bytes())?;
                out.write_all(&(self.entries.len() as u32).to_le_bytes())?;
                for entry in &self.entries {
                    out.write_all(&entry.id.to_le_bytes())?;
                    out.write_all(&entry.time.to_le_bytes())?;
                    out.write_all(&[entry.action])?;
                    out.write_all(&(entry.path.len() as u32).to_le_bytes())?;
                    out.write_all(&entry.path)?;
                    out.write_all(&(entry.old.len() as u32).to_le_bytes())?;
                    out.write_all(&entry.old)?;
                }
                Ok(())
            })
        };
        match write() {
            Ok(()) => self.dirty = false,
            Err(error) => eprintln!("everywhere: could not save the index journal: {error}"),
        }
    }

    fn load(path: &Path) -> io::Result<Self> {
        let bad = || io::Error::new(io::ErrorKind::InvalidData, "damaged index journal");
        let data = savefile::load(path, (64 << 20) + 20)?;
        let mut rest = data.as_slice();
        let mut take = |n: usize| -> io::Result<&[u8]> {
            if n > rest.len() {
                return Err(bad());
            }
            let (a, b) = rest.split_at(n);
            rest = b;
            Ok(a)
        };
        // Version 1 had no old paths (and no renames or moves).
        let version = match take(8)? {
            b"EVWHJR01" => 1,
            b"EVWHJR02" => 2,
            _ => return Err(bad()),
        };
        let next = u64::from_le_bytes(take(8)?.try_into().map_err(|_| bad())?);
        let count = u32::from_le_bytes(take(4)?.try_into().map_err(|_| bad())?) as usize;
        if count > Self::KEEP {
            return Err(bad());
        }
        let mut journal = Self { next, ..Self::default() };
        let mut previous = 0;
        for _ in 0..count {
            let id = u64::from_le_bytes(take(8)?.try_into().map_err(|_| bad())?);
            let time = i64::from_le_bytes(take(8)?.try_into().map_err(|_| bad())?);
            let action = take(1)?[0];
            let len = u32::from_le_bytes(take(4)?.try_into().map_err(|_| bad())?) as usize;
            let highest = if version == 1 { JOURNAL_CREATED + 2 } else { JOURNAL_MOVED };
            if len > 4096
                || id <= previous
                || id > next
                || time < 0
                || !(JOURNAL_CREATED..=highest).contains(&action)
            {
                return Err(bad());
            }
            let path = take(len)?.to_vec();
            let old = if version == 1 {
                Vec::new()
            } else {
                let len = u32::from_le_bytes(take(4)?.try_into().map_err(|_| bad())?) as usize;
                if len > 4096 {
                    return Err(bad());
                }
                take(len)?.to_vec()
            };
            if path.contains(&0) || old.contains(&0) {
                return Err(bad());
            }
            let entry = JournalEntry { id, time, action, path, old };
            journal.bytes += Self::size(&entry);
            journal.entries.push_back(entry);
            previous = id;
        }
        if !rest.is_empty() {
            return Err(bad());
        }
        Ok(journal)
    }
}

/// A path as the run history keys it: with `/`, as `Index::find_paths` looks paths up.
fn key_of(path: &[u8]) -> Vec<u8> {
    let sep = std::path::MAIN_SEPARATOR as u8;
    path.iter().map(|&b| if b == sep { b'/' } else { b }).collect()
}

const RUN_MAGIC: [u8; 8] = *b"EVWHLRN\0";
const RUN_VERSION: u32 = 1;
/// Records kept; past it the least recently opened go.
const RUN_MAX: usize = 50_000;

/// What the user opened from the program: by path (entry numbers change), how often and when last. Saved after
/// each change, which is rare (an open, an import, a count set by hand).
#[derive(Default)]
pub(crate) struct RunBook {
    entries: HashMap<Vec<u8>, (u32, i64)>,
    retention_days: u32,
    /// Changes with every record, so a view made from it can tell it is out of date.
    pub(crate) version: u64,
    file: Option<PathBuf>,
    /// The entries matched to an index: (index version, book version, runs).
    view: Option<(u64, u64, std::sync::Arc<Runs>)>,
}

impl RunBook {
    /// The history kept in `file`, or an empty one (a missing or unreadable file starts afresh).
    pub(crate) fn open(file: Option<PathBuf>) -> Self {
        let mut book = Self { file, ..Self::default() };
        if let Some(path) = book.file.clone()
            && let Ok(entries) = Self::load(&path)
        {
            book.entries = entries;
        }
        book
    }

    /// What `Request::Runs` asks for.
    pub(crate) fn page(&self, offset: u32, limit: u32) -> (u32, Vec<everywhere_core::proto::RunEntry>) {
        everywhere_core::proto::run_page(self.entries.iter(), offset, limit)
    }

    fn load(path: &Path) -> io::Result<HashMap<Vec<u8>, (u32, i64)>> {
        savefile::load_with(path, |input, _| Self::read(&mut BufReader::new(input)))
    }

    fn read(input: &mut impl Read) -> io::Result<HashMap<Vec<u8>, (u32, i64)>> {
        let bad = || io::Error::new(io::ErrorKind::InvalidData, "not a run history");
        let mut head = [0u8; 16];
        input.read_exact(&mut head)?;
        if head[..8] != RUN_MAGIC || u32::from_le_bytes(head[8..12].try_into().unwrap()) != RUN_VERSION {
            return Err(bad());
        }
        let count = u32::from_le_bytes(head[12..16].try_into().unwrap()) as usize;
        if count > RUN_MAX {
            return Err(bad());
        }
        let mut entries = HashMap::with_capacity(count);
        for _ in 0..count {
            let mut len = [0u8; 4];
            input.read_exact(&mut len)?;
            let len = u32::from_le_bytes(len) as usize;
            if len == 0 || len > 4096 {
                return Err(bad());
            }
            let mut path = vec![0u8; len];
            input.read_exact(&mut path)?;
            let mut rest = [0u8; 12];
            input.read_exact(&mut rest)?;
            let runs = u32::from_le_bytes(rest[..4].try_into().unwrap());
            let date = i64::from_le_bytes(rest[4..].try_into().unwrap());
            entries.insert(path, (runs, date));
        }
        Ok(entries)
    }

    fn save(&self) {
        let Some(path) = &self.file else { return };
        let write = || -> io::Result<()> {
            if let Some(folder) = path.parent() {
                std::fs::create_dir_all(folder)?;
            }
            savefile::save(path, |out| {
                out.write_all(&RUN_MAGIC)?;
                out.write_all(&RUN_VERSION.to_le_bytes())?;
                out.write_all(&(self.entries.len() as u32).to_le_bytes())?;
                for (p, (count, date)) in &self.entries {
                    out.write_all(&(p.len() as u32).to_le_bytes())?;
                    out.write_all(p)?;
                    out.write_all(&count.to_le_bytes())?;
                    out.write_all(&date.to_le_bytes())?;
                }
                Ok(())
            })
        };
        if let Err(error) = write() {
            eprintln!("everywhere: could not save the run history: {error}");
        }
    }

    /// After changes: keeps the history within its limits, marks it changed and saves it.
    pub(crate) fn changed(&mut self) {
        if self.entries.len() > RUN_MAX {
            let mut dates: Vec<i64> = self.entries.values().map(|v| v.1).collect();
            dates.sort_unstable();
            let cut = dates[dates.len() - RUN_MAX];
            self.entries.retain(|_, v| v.1 >= cut);
        }
        if self.retention_days > 0 {
            let cutoff = now_filetime().saturating_sub(i64::from(self.retention_days) * 86_400 * 10_000_000);
            self.entries.retain(|_, v| v.1 >= cutoff);
        }
        self.version += 1;
        self.save();
    }

    /// The entry at `path` (as the index writes it) was opened now. Several are noted, then `changed` once.
    pub(crate) fn note(&mut self, path: &[u8]) {
        let e = self.entries.entry(key_of(path)).or_insert((0, 0));
        e.0 = e.0.saturating_add(1);
        e.1 = now_filetime();
    }

    /// History from elsewhere: the larger count and the later date win, so importing twice changes nothing.
    pub(crate) fn import(&mut self, items: Vec<(Vec<u8>, u32, i64)>) {
        for (path, count, date) in items {
            if path.is_empty() || path.len() > 4096 {
                continue;
            }
            let e = self.entries.entry(key_of(&path)).or_insert((0, 0));
            e.0 = e.0.max(count);
            e.1 = e.1.max(date);
        }
        self.changed();
    }

    /// One file's count (0 forgets it), keeping the date it was last opened.
    pub(crate) fn set(&mut self, path: &[u8], count: u32) {
        if (path.is_empty() && count != 0) || path.len() > 4096 {
            return;
        }
        if path.is_empty() {
            self.entries.clear();
        } else if count == 0 {
            self.entries.remove(&key_of(path));
        } else {
            self.entries.entry(key_of(path)).or_insert((0, 0)).0 = count;
        }
        self.changed();
    }

    /// Forget what was last opened more than `days` ago, now and from now on (0: keep everything).
    pub(crate) fn set_retention(&mut self, days: u32) {
        self.retention_days = days;
        self.changed();
    }

    /// The history matched to the entries of `index` (whose version is `version`), kept until either changes.
    pub(crate) fn runs_for(&mut self, index: &Index, version: u64) -> std::sync::Arc<Runs> {
        if let Some((at, book, runs)) = &self.view
            && (*at, *book) == (version, self.version)
        {
            return runs.clone();
        }
        let paths: Vec<&[u8]> = self.entries.keys().map(Vec::as_slice).collect();
        let mut runs = Runs::new();
        for (id, value) in index.find_paths(&paths).into_iter().zip(self.entries.values()) {
            if let Some(id) = id {
                runs.insert(id, *value);
            }
        }
        let runs = std::sync::Arc::new(runs);
        self.view = Some((version, self.version, runs.clone()));
        runs
    }
}

/// The extension of an entry whose properties can be read (lower case), or `None`.
pub(crate) struct Seen {
    size: u64,
    mtime: i64,
    metadata: std::sync::Arc<everywhere_core::props::metadata::Metadata>,
    folder: Vec<u8>,
}

/// The properties a list of names says (`;` or `,` between them); a name that is not one is said and left out.
fn property_names(value: &str) -> Vec<everywhere_core::props::Field> {
    everywhere_core::props::rules::fields_named(value, |name| {
        eprintln!("everywhered.conf: `{name}` is not a property")
    })
}

/// Where property values come from besides the file's contents and the `.metadata.efu` files: the user values lists,
/// named streams, the summary information stream and folders' `desktop.ini`, as the Properties settings say.
#[derive(Debug, Default)]
pub(crate) struct PropSources {
    user_values: Vec<everywhere_core::props::metadata::Metadata>,
    /// Lowest priority first (UTF-8, ANSI, then UTF-16), so a later one replaces an earlier one's value.
    streams: Vec<(everywhere_core::props::sources::StreamText, everywhere_core::props::Field, String)>,
    summary: bool,
    desktop_ini: bool,
}

impl PropSources {
    /// Whether a user values list names entries by their paths, which any new entry may have.
    pub(crate) fn names_entries(&self) -> bool {
        !self.user_values.is_empty()
    }

    /// Reads the user values lists the settings name; one that cannot be read gives nothing.
    pub(crate) fn load(settings: &PropSettings) -> Self {
        use everywhere_core::props::sources::StreamText;
        let user_values = settings
            .user_values
            .iter()
            .map(|path| {
                let bytes = std::fs::File::open(path)
                    .and_then(|f| {
                        let mut bytes = Vec::new();
                        f.take(everywhere_core::props::metadata::MAX_BYTES as u64 + 1)
                            .read_to_end(&mut bytes)?;
                        Ok(bytes)
                    })
                    .unwrap_or_else(|error| {
                        eprintln!("everywhered.conf: property-user-values: {}: {error}", path.display());
                        Vec::new()
                    });
                everywhere_core::props::metadata::Metadata::parse_full_paths(&bytes)
            })
            .collect();
        let rank = |how: &StreamText| match how {
            StreamText::Utf8 => 0,
            StreamText::Ansi => 1,
            StreamText::Wide => 2,
        };
        let mut streams = if cfg!(windows) { settings.streams.clone() } else { Vec::new() };
        streams.sort_by_key(|(how, _, _)| rank(how));
        Self {
            user_values,
            streams,
            summary: cfg!(windows) && settings.summary_information,
            desktop_ini: settings.desktop_ini,
        }
    }

    /// Whether any file may have values of its own here (a stream is looked at in every file).
    pub(crate) fn reads_every_file(&self) -> bool {
        self.summary || !self.streams.is_empty()
    }

    /// What the settings and the user values files were when read, to tell when the records are to be read again.
    pub(crate) fn signature(settings: &PropSettings) -> String {
        settings
            .user_values
            .iter()
            .map(|path| {
                let stamp = std::fs::metadata(path).ok().map(|m| {
                    let mtime = m.modified().ok().and_then(|t| t.duration_since(std::time::UNIX_EPOCH).ok());
                    (m.len(), mtime.map_or(0, |d| d.as_nanos()))
                });
                format!(" {stamp:?}")
            })
            .collect()
    }

    /// Puts what these sources give for entry `id` into `props`, over what was read from the file, in Everything's
    /// order: the summary information, a folder's `desktop.ini`, the named streams, the `.metadata.efu` files, then the
    /// user values.
    pub(crate) fn gather(
        &self,
        metadata: &MetadataFiles,
        index: &Index,
        id: u32,
        props: &mut everywhere_core::props::Props,
    ) {
        use everywhere_core::props::{merge, metadata::set, sources};
        let path = index.path_bytes(id);
        if self.summary
            && let Some(found) =
                read_stream(&path, sources::SUMMARY_STREAM).and_then(|b| sources::summary_information(&b))
        {
            merge(props, &found);
        }
        if self.desktop_ini && index.is_dir(id) && metadata.has_desktop_ini(id) {
            let mut ini = path.clone();
            ini.push(std::path::MAIN_SEPARATOR as u8);
            ini.extend_from_slice(b"desktop.ini");
            if let Some(bytes) = read_bounded(&fs_path(&ini), sources::MAX_BYTES) {
                merge(props, &sources::desktop_ini(&bytes));
            }
        }
        for (how, field, stream) in &self.streams {
            if let Some(bytes) = read_stream(&path, stream) {
                let text = sources::stream_text(&bytes, *how);
                if !text.is_empty() {
                    set(props, *field, &text);
                }
            }
        }
        metadata.overlay(index, id, props);
        if !self.user_values.is_empty() {
            let text = String::from_utf8_lossy(&path);
            for list in &self.user_values {
                for (field, value) in list.get_path(&text).unwrap_or_default() {
                    set(props, *field, value);
                }
            }
        }
    }
}

/// Up to `max` bytes of a file; `None` when it cannot be opened or is longer.
fn read_bounded(path: &Path, max: usize) -> Option<Vec<u8>> {
    let file = std::fs::File::open(path).ok()?;
    let mut bytes = Vec::new();
    file.take(max as u64 + 1).read_to_end(&mut bytes).ok()?;
    (bytes.len() <= max).then_some(bytes)
}

/// The named stream `name` of the file at `path` (NTFS); none elsewhere.
fn read_stream(path: &[u8], name: &str) -> Option<Vec<u8>> {
    if !cfg!(windows) {
        return None;
    }
    let mut full = path.to_vec();
    full.push(b':');
    full.extend_from_slice(name.as_bytes());
    read_bounded(&fs_path(&full), everywhere_core::props::sources::MAX_BYTES)
}

/// The `.metadata.efu` files of the index (Everything's sidecar property lists), read and kept until they change.
#[derive(Default)]
pub(crate) struct MetadataFiles {
    /// Folders with a `desktop.ini`, and each one's path with its size and write time when last looked at.
    ini_folders: std::collections::HashSet<u32>,
    ini_seen: HashMap<Vec<u8>, (u64, i64)>,
    /// The entries a user values list names (by the path as it is written there).
    user_entries: std::collections::HashSet<u32>,
    /// The snapshot `folders` is about.
    version: Option<u64>,
    /// Folder entry to its metadata file, read.
    folders: HashMap<u32, std::sync::Arc<everywhere_core::props::metadata::Metadata>>,
    /// Each metadata file's path: its size and write time when it was read, what it gave, and its folder as
    /// `Index::find_paths` looks it up.
    seen: HashMap<Vec<u8>, Seen>,
}

impl MetadataFiles {
    /// Whether what `refresh` found last still holds after `changed` changed, and what was added since: no metadata file is
    /// among them, by its name.
    pub(crate) fn untouched(&self, index: &Index, changed: &[u32], sources: &PropSources) -> bool {
        let name = everywhere_core::props::metadata::FILE_NAME.as_bytes();
        let one = |id: u32| {
            let entry = index.name(id);
            entry.eq_ignore_ascii_case(name)
                || sources.desktop_ini && entry.eq_ignore_ascii_case(b"desktop.ini")
        };
        self.version.is_some() && !sources.names_entries() && !changed.iter().any(|&id| one(id))
    }

    /// Finds the metadata files of `index` (snapshot `version`) again when it is another snapshot. Returns the folders
    /// whose metadata file is new, changed or gone since the last look: what is in them is to be read again.
    pub(crate) fn refresh(
        &mut self,
        index: &Index,
        version: u64,
        sources: &PropSources,
    ) -> (Vec<u32>, Vec<u32>) {
        if self.version == Some(version) {
            return (Vec::new(), Vec::new());
        }
        self.version = Some(version);
        let name = everywhere_core::props::metadata::FILE_NAME.as_bytes();
        let mut found: HashMap<Vec<u8>, u32> = HashMap::new();
        let mut inis: Vec<(Vec<u8>, u32)> = Vec::new();
        for id in 0..index.len() as u32 {
            let entry = index.name(id);
            let same = if cfg!(windows) { entry.eq_ignore_ascii_case(name) } else { entry == name };
            let ini = sources.desktop_ini && entry.eq_ignore_ascii_case(b"desktop.ini");
            if (same || ini)
                && !index.is_dir(id)
                && !index.is_deleted(id)
                && let Some(folder) = index.parent(id)
            {
                if same {
                    found.insert(index.path_bytes(id), folder);
                } else {
                    inis.push((index.path_bytes(id), folder));
                }
            }
        }
        // A folder whose desktop.ini is new, changed or gone is read again (only the folder).
        let mut ini_changed = Vec::new();
        let mut ini_seen = HashMap::new();
        self.ini_folders.clear();
        for (path, folder) in inis {
            let stamp = std::fs::metadata(fs_path(&path)).ok().map(|m| {
                let mtime = m.modified().ok().and_then(|t| t.duration_since(std::time::UNIX_EPOCH).ok());
                (m.len(), mtime.map_or(0, |d| d.as_nanos() as i64))
            });
            let Some(stamp) = stamp else { continue };
            if self.ini_seen.remove(&path) != Some(stamp) {
                ini_changed.push(folder);
            }
            self.ini_folders.insert(folder);
            ini_seen.insert(path, stamp);
        }
        let gone: Vec<Vec<u8>> = self
            .ini_seen
            .keys()
            .filter_map(|path| {
                let at = path.iter().rposition(|&b| b == b'/' || b == b'\\')?;
                let mut folder = path[..at].to_vec();
                folder.iter_mut().filter(|b| **b == b'\\').for_each(|b| *b = b'/');
                Some(folder)
            })
            .collect();
        let gone: Vec<&[u8]> = gone.iter().map(Vec::as_slice).collect();
        ini_changed.extend(index.find_paths(&gone).into_iter().flatten());
        self.ini_seen = ini_seen;
        // The entries the user values lists name.
        let written: Vec<&[u8]> =
            sources.user_values.iter().flat_map(|list| list.written().iter().map(|p| p.as_bytes())).collect();
        self.user_entries = index.find_paths(&written).into_iter().flatten().collect();
        let mut changed = Vec::new();
        self.folders.clear();
        let mut seen = HashMap::new();
        for (path, folder) in found {
            let stamp = std::fs::metadata(fs_path(&path)).ok().map(|m| {
                let mtime = m.modified().ok().and_then(|t| t.duration_since(std::time::UNIX_EPOCH).ok());
                (m.len(), mtime.map_or(0, |d| d.as_nanos() as i64))
            });
            let Some((size, mtime)) = stamp else { continue };
            let metadata = match self.seen.remove(&path) {
                Some(seen) if seen.size == size && seen.mtime == mtime => seen.metadata,
                _ => {
                    changed.push(folder);
                    let bytes = std::fs::File::open(fs_path(&path))
                        .and_then(|f| {
                            let mut bytes = Vec::new();
                            f.take(everywhere_core::props::metadata::MAX_BYTES as u64 + 1)
                                .read_to_end(&mut bytes)?;
                            Ok(bytes)
                        })
                        .unwrap_or_default();
                    std::sync::Arc::new(everywhere_core::props::metadata::Metadata::parse(&bytes))
                }
            };
            self.folders.insert(folder, std::sync::Arc::clone(&metadata));
            seen.insert(path, Seen { size, mtime, metadata, folder: index.lookup_path(folder) });
        }
        // A metadata file that is gone: what it gave is to go too.
        let gone: Vec<&[u8]> = self.seen.values().map(|seen| seen.folder.as_slice()).collect();
        changed.extend(index.find_paths(&gone).into_iter().flatten());
        self.seen = seen;
        (changed, ini_changed)
    }

    /// Whether folder `id` has a `desktop.ini` (when they are read).
    pub(crate) fn has_desktop_ini(&self, id: u32) -> bool {
        self.ini_folders.contains(&id)
    }

    /// Whether the other sources may give entry `id` values: a user values list names it, a folder has a
    /// `desktop.ini`, or streams are read from every file.
    pub(crate) fn sources_cover(&self, sources: &PropSources, index: &Index, id: u32) -> bool {
        self.user_entries.contains(&id)
            || (index.is_dir(id) && self.has_desktop_ini(id))
            || (sources.reads_every_file() && !index.is_dir(id))
    }

    /// Whether a metadata file is in a folder above entry `id`.
    pub(crate) fn covers(&self, index: &Index, id: u32) -> bool {
        !self.folders.is_empty() && self.above(index, id).next().is_some()
    }

    /// Whether a metadata file is, or was when they were last looked at, in a folder above this path (`/` between names).
    pub(crate) fn covers_path(&self, path: &[u8]) -> bool {
        self.seen
            .values()
            .any(|seen| path.starts_with(&seen.folder) && matches!(path.get(seen.folder.len()), Some(b'/')))
    }

    /// The metadata files above entry `id`, nearest first, with the entry's name relative to each one's folder.
    fn above<'a>(
        &'a self,
        index: &'a Index,
        id: u32,
    ) -> impl Iterator<Item = (&'a everywhere_core::props::metadata::Metadata, String)> + 'a {
        let mut names: Vec<String> = vec![String::from_utf8_lossy(index.name(id)).into_owned()];
        let mut at = index.parent(id);
        std::iter::from_fn(move || {
            while let Some(folder) = at {
                at = index.parent(folder);
                let relative = names.iter().rev().cloned().collect::<Vec<_>>().join("/");
                names.push(String::from_utf8_lossy(index.name(folder)).into_owned());
                if let Some(metadata) = self.folders.get(&folder) {
                    return Some((metadata.as_ref(), relative));
                }
            }
            None
        })
    }

    /// Puts the values the metadata files above entry `id` give into `props`.
    pub(crate) fn overlay(&self, index: &Index, id: u32, props: &mut everywhere_core::props::Props) -> bool {
        if self.folders.is_empty() {
            return false;
        }
        let found: Vec<_> = self.above(index, id).collect();
        everywhere_core::props::metadata::overlay(props, found.iter().map(|(m, name)| (*m, name.as_str())))
    }

    /// Whether entry `id` is under folder `folder` (or is it).
    pub(crate) fn within(index: &Index, id: u32, folder: u32) -> bool {
        let mut at = Some(id);
        while let Some(entry) = at {
            if entry == folder {
                return true;
            }
            at = index.parent(entry);
        }
        false
    }
}

pub(crate) fn property_extension(index: &Index, id: u32) -> Option<Vec<u8>> {
    if index.is_dir(id) || index.is_deleted(id) {
        return None;
    }
    let name = index.name(id);
    let dot = name.iter().rposition(|&b| b == b'.')?;
    let ext = name[dot + 1..].to_ascii_lowercase();
    everywhere_core::props::is_candidate(&ext).then_some(ext)
}

#[cfg(test)]
mod tests {
    use super::*;
    use everywhere_core::{FLAG_DIR, IndexBuilder, NO_PARENT};

    /// A page of Windows properties that takes longer than one request may take goes on where the last one stopped (#404).
    #[test]
    fn a_page_of_property_values_is_read_in_parts() {
        let mut kept = KeptHashes::default();
        let rows = || (0..10u32).map(|id| (id, vec![id as u8]));
        // Time for four files a request; the third has no value.
        let mut read = Vec::new();
        let mut ask = |name: &str, read: &mut Vec<u32>, room: usize| {
            let used = std::cell::Cell::new(0);
            let value = |id: u32| {
                used.set(used.get() + 1);
                read.push(id);
                if id == 2 { Vec::new() } else { vec![1, id as u8] }
            };
            kept.cells(name, (0, 10), rows(), value, || used.get() >= room)
        };
        assert_eq!(ask("A", &mut read, 4), None);
        assert_eq!(ask("B", &mut Vec::new(), 4), None, "another column in between");
        assert_eq!(ask("A", &mut read, 4), None);
        let cells = ask("A", &mut read, 4).expect("the third request has the rest");
        assert_eq!(read, (0..10).collect::<Vec<_>>(), "each is read once");
        assert_eq!(cells.len(), 10);
        assert!(cells.iter().enumerate().all(|(id, cell)| cell.is_empty() == (id == 2)), "{cells:?}");
        // What gets no further is not asked for without end.
        let cells = ask("C", &mut Vec::new(), 0).expect("an answer");
        assert!(cells.iter().all(Vec::is_empty));
    }

    /// Every property column of the window, by its title, is a property the list takes and has a fast sort.
    #[test]
    fn the_window_property_titles_are_properties() {
        let titles = "Title;Artist;Album;Genre;Track;Year;Length;Bit Rate;Width;Height;ISO Speed;F-stop;Focal Length;Exposure Time;Lens Model;Latitude;Longitude;Altitude;Video Format;Frame Rate;Frame Count;Video Track Count;Audio Track Count;Authors;Last Author;Company;Page Count;Slide Count;Word Count;Line Count;Orientation;Subject;Keywords;Category;Video Bitrate;Album Artist;Comment;Camera Maker;Camera Model;Audio Format;Audio Sample Rate;Audio Channels;Audio Bits Per Sample;Bit Depth;Date Taken;Composer;Conductor;Copyright;Description;Encoded By;Publisher";
        let c =
            StoreConfig::parse(&format!("indexed-properties = {titles}\nproperty-fast-sort = {titles}\n"))
                .unwrap()
                .props;
        let n = titles.split(';').count();
        assert_eq!(c.indexed.map(|list| list.len()), Some(n));
        assert_eq!(c.fast_sort.len(), n);
        assert!(
            StoreConfig::parse("indexed-properties = Bit Rate\n").unwrap().props.indexed
                == Some(vec![everywhere_core::props::Field::Num(
                    everywhere_core::props::PropNum::AudioBitrate
                )]),
            "the Bit Rate column is the audio bitrate"
        );
        // With the columns appended for the reader's other properties, every property it keeps is listed and has a
        // fast sort.
        let others = "Total Bitrate;Aspect Ratio;Horizontal Resolution;Vertical Resolution;35mm Focal Length;Brightness;Exposure Bias;Max Aperture;Subject Distance;Beats Per Minute;Total Editing Time;Contrast;Saturation;Exposure Program;Flash Mode;Light Source;Metering Mode;White Balance;EXIF Version;Software;Initial Key;Mood;Period;Parental Rating;Part Of Set;Director;Writer;Producer;Content Status;Document Content Type;Product Name;Product Version;Version;Trademarks;Digital Signature Name;From;To;Subtitle Track Count;Rating";
        let every = StoreConfig::parse(&format!(
            "indexed-properties = {titles};{others}\nproperty-fast-sort = {titles};{others}\n"
        ))
        .unwrap()
        .props;
        let all = everywhere_core::props::ALL_TEXT.len() + everywhere_core::props::ALL_NUM.len();
        assert_eq!(every.indexed.map(|list| list.len()), Some(all));
        assert_eq!(every.fast_sort.len(), all);
    }

    /// The Properties page's list: names as columns and searches spell them, per property for files and folders.
    /// Options > Properties sources: user values lists, streams per encoding, summary information and desktop.ini.
    #[test]
    fn property_sources_are_read_from_the_config() {
        use everywhere_core::props::sources::StreamText;
        use everywhere_core::props::{Field, PropText};
        let default = StoreConfig::parse("").unwrap().props;
        assert!(default.user_values.is_empty() && default.streams.is_empty());
        assert!(!default.summary_information && default.desktop_ini);
        let root = if cfg!(windows) { "C:\\Lists" } else { "/lists" };
        let c = StoreConfig::parse(&format!(
            "property-user-values = {root}/a.csv; \"{root}/b c.csv\"\nproperty-alternate-data-stream-utf8 = Comment=Comment;Tags=My tags\nproperty-alternate-data-stream-wchar = Title=T\nproperty-alternate-data-stream-utf8 = Comment=Notes\nproperty-summary-information = yes\nproperty-desktop-ini = no\n"
        ))
        .unwrap()
        .props;
        assert_eq!(
            c.user_values,
            [PathBuf::from(format!("{root}/a.csv")), PathBuf::from(format!("{root}/b c.csv"))]
        );
        assert_eq!(
            c.streams,
            [
                (StreamText::Wide, Field::Text(PropText::Title), "T".to_string()),
                (StreamText::Utf8, Field::Text(PropText::Comment), "Notes".to_string()),
            ],
            "a setting given again replaces its encoding's list"
        );
        assert!(c.summary_information && !c.desktop_ini);
        assert!(StoreConfig::parse("property-user-values = relative.csv").is_err());
    }

    #[test]
    fn indexed_properties_read_names_and_say_what_is_kept() {
        use everywhere_core::props::{Field, PropNum, PropText};
        let none = StoreConfig::parse("").unwrap().props;
        assert!(
            none.kept(Field::Num(PropNum::Width), false) && none.kept(Field::Text(PropText::Title), true)
        );
        let c = StoreConfig::parse(
            "indexed-properties = Album Artist; width,TITLE;no-such;title\nproperty-folders = title\nproperty-no-files = width\nproperty-fast-sort = Width; date taken, nothing\n",
        )
        .unwrap()
        .props;
        assert_eq!(
            c.indexed,
            Some(vec![
                Field::Text(PropText::AlbumArtist),
                Field::Num(PropNum::Width),
                Field::Text(PropText::Title)
            ])
        );
        assert!(c.kept(Field::Text(PropText::Title), false) && c.kept(Field::Text(PropText::Title), true));
        assert!(!c.kept(Field::Num(PropNum::Width), false) && !c.kept(Field::Num(PropNum::Width), true));
        assert!(
            c.kept(Field::Text(PropText::AlbumArtist), false)
                && !c.kept(Field::Text(PropText::AlbumArtist), true)
        );
        assert!(!c.kept(Field::Text(PropText::Genre), false), "one not listed");
        assert!(c.wants_folders());
        assert_eq!(c.fast_sort, [everywhere_core::SortKey::Width, everywhere_core::SortKey::DateTaken]);
        let empty = StoreConfig::parse("indexed-properties =\n").unwrap().props;
        assert_eq!(empty.indexed, Some(Vec::new()));
        assert!(!empty.wants_folders() && !empty.kept(Field::Text(PropText::Title), false));
    }

    #[test]
    fn the_run_history_counts_imports_sets_and_is_kept() {
        let folder = std::env::temp_dir().join(format!("everywhere-runs-{}", std::process::id()));
        let file = folder.join("runs.db");
        let mut b = IndexBuilder::new();
        let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
        let a = b.push(b"a.txt", root, 1, 0, 0).unwrap();
        let other = b.push(b"b.txt", root, 1, 0, 0).unwrap();
        let index = b.build();
        {
            let mut book = RunBook::open(Some(file.clone()));
            book.note(&index.path_bytes(a));
            book.note(&index.path_bytes(a));
            book.changed();
            book.import(vec![(b"/b.txt".to_vec(), 5, 7)]);
            book.import(vec![(b"/b.txt".to_vec(), 2, 3)]); // the larger count and later date stay
            let runs = book.runs_for(&index, 1);
            assert_eq!(runs.get(&a).map(|r| r.0), Some(2));
            assert_eq!(runs.get(&other), Some(&(5, 7)));
            book.set(b"/a.txt", 9);
            assert_eq!(
                book.runs_for(&index, 1).get(&a).map(|r| r.0),
                Some(9),
                "a changed book is matched again"
            );
        }
        // A new start reads what was kept; 0 forgets a file.
        let mut again = RunBook::open(Some(file.clone()));
        assert_eq!(again.runs_for(&index, 1).get(&a).map(|r| r.0), Some(9));
        again.set(b"/a.txt", 0);
        assert!(!again.runs_for(&index, 1).contains_key(&a));
        let _ = std::fs::remove_dir_all(&folder);
    }

    /// A letter of a name that changed on the disk is another name: neither file is believed then. One from before the
    /// checksum still is.
    #[test]
    fn a_damaged_run_history_or_journal_is_not_believed() {
        let folder = std::env::temp_dir().join(format!("everywhere-own-files-{}", std::process::id()));
        let (runs, journal) = (folder.join("runs.db"), folder.join("journal.db"));
        let mut book = RunBook::open(Some(runs.clone()));
        book.set(b"/first.txt", 3);
        let mut kept = Journal::open(Some(journal.clone()));
        kept.push(JOURNAL_CREATED, b"/first.txt", b"", 5);
        kept.save();
        let counted = || RunBook::open(Some(runs.clone())).entries.len();
        let listed = || Journal::open(Some(journal.clone())).entries.len();
        assert_eq!((counted(), listed()), (1, 1));
        for file in [&runs, &journal] {
            let whole = std::fs::read(file).unwrap();
            let mut other = whole.clone();
            let at = other.windows(5).position(|part| part == b"first").unwrap();
            other[at] = b'g';
            std::fs::write(file, other).unwrap();
            assert_eq!(if *file == runs { counted() } else { listed() }, 0, "{}", file.display());
            std::fs::write(file, &whole[..whole.len() - savefile::END_LEN]).unwrap();
            assert_eq!(if *file == runs { counted() } else { listed() }, 1, "{}", file.display());
        }
        let names = std::fs::read_dir(&folder).unwrap().count();
        assert_eq!(names, 2, "nothing is left of the writing");
        std::fs::remove_dir_all(&folder).unwrap();
    }

    /// Options > Indexes: the database's folder and per-user name, and the journal's switch and size, from the config.
    #[test]
    fn the_store_settings_place_the_database_and_bound_the_journal() {
        let config = StoreConfig::parse(
            "http-port = 1\ndatabase-location = C:\\Data\\Everywhere\nmulti-user-database = yes\njournal = no\njournal-max-size = 128\nrecent-changes = no\nindex-date-created = no\nindex-attributes = no\nindex-date-accessed = yes\nfilelist-properties = yes",
        );
        #[cfg(windows)]
        {
            let c = config.clone().unwrap();
            assert_eq!(c.folder.as_deref(), Some(Path::new("C:\\Data\\Everywhere")));
            assert_eq!(
                c.database_file(Path::new("D:\\x"), "drives", "ann b"),
                Path::new("C:\\Data\\Everywhere").join("index-drives-annb.db")
            );
            assert!(!c.journal && c.journal_max_bytes == 128 << 10);
            assert!(!c.recent_changes && StoreConfig::default().recent_changes);
            assert_eq!(c.omit, everywhere_core::omit::CREATED | everywhere_core::omit::ATTRIBUTES);
            assert_eq!(StoreConfig::default().omit, 0);
            assert!(c.filelist_properties && !StoreConfig::default().filelist_properties);
        }
        #[cfg(not(windows))]
        assert!(config.is_err(), "a Windows path is not absolute elsewhere");
        let v = StoreConfig::parse(
            "volume = D: | exclude\nvolume = c:\\ | only C:\\Data; C:\\Users | no-monitor\nauto-include-fixed = refs, fat\nauto-include-removable = fat\nauto-include-network = yes",
        );
        #[cfg(windows)]
        {
            let v = v.unwrap();
            assert_eq!(v.volumes.len(), 2);
            assert!(v.volumes[0].drive == "d:" && !v.volumes[0].include && v.volumes[0].monitor);
            assert!(
                v.volumes[1].drive == "c:"
                    && v.volumes[1].include
                    && !v.volumes[1].monitor
                    && v.volumes[1].only.len() == 2
            );
            assert!(v.auto_fixed == ["refs", "fat"] && v.auto_removable == ["fat"] && v.auto_network);
            assert!(v.auto_ntfs, "fixed NTFS volumes are included unless the file says no");
            assert!(!StoreConfig::parse("auto-include-ntfs = no").unwrap().auto_ntfs);
            assert_eq!(StoreConfig::default().auto_remove_offline, ["ntfs"]);
            assert_eq!(
                StoreConfig::parse("auto-remove-offline = fat, network").unwrap().auto_remove_offline,
                ["fat", "network"]
            );
            assert!(StoreConfig::parse("auto-remove-offline =").unwrap().auto_remove_offline.is_empty());
            assert!(StoreConfig::parse("auto-remove-offline = ext4").is_err());
        }
        #[cfg(not(windows))]
        assert!(v.is_err(), "a Windows folder is not a full path elsewhere");
        for bad in ["volume = CD", "volume = C: | maybe", "auto-include-fixed = hfs"] {
            assert!(StoreConfig::parse(bad).is_err(), "{bad}");
        }
        assert_eq!(
            (
                filesystem_kind("FAT32"),
                filesystem_kind("exFAT"),
                filesystem_kind("NTFS"),
                filesystem_kind("ReFS"),
                filesystem_kind("")
            ),
            ("fat", "fat", "ntfs", "refs", "")
        );
        let u = StoreConfig::parse("usn = E: | max 65536 | delta 4096 | recent\nusn = f:").unwrap();
        assert_eq!(
            u.usn,
            [
                UsnSetting { drive: "e:".into(), max_kb: 65536, delta_kb: 4096, recent: true },
                UsnSetting { drive: "f:".into(), max_kb: 32768, delta_kb: 8192, recent: false }
            ]
        );
        for bad in ["usn = E", "usn = E: | max 0", "usn = E: | later"] {
            assert!(StoreConfig::parse(bad).is_err(), "{bad}");
        }
        let fast = StoreConfig::parse("fast-sort = size, date-modified;attributes").unwrap();
        assert_eq!(
            fast.fast_sorts,
            [
                everywhere_core::SortKey::Size,
                everywhere_core::SortKey::Modified,
                everywhere_core::SortKey::Attributes
            ]
        );
        assert!(StoreConfig::parse("fast-sort = none").unwrap().fast_sorts.is_empty());
        assert!(StoreConfig::parse("fast-sort = name").is_err());
        #[cfg(windows)]
        {
            let c = StoreConfig::parse("folder = C:\\Data\nfolder = D:\\Music | no-monitor | rescan 60 | buffer 256 | no-rescan-on-full | fast-rescan\nfile-list = C:\\lists\\a.efu").unwrap();
            assert_eq!(
                c.folders,
                [
                    FolderSetting {
                        path: "C:\\Data".into(),
                        monitor: true,
                        subfolders: true,
                        rescan_minutes: 0,
                        schedule: None,
                        watch: WatchSetting::default()
                    },
                    FolderSetting {
                        path: "D:\\Music".into(),
                        monitor: false,
                        subfolders: true,
                        rescan_minutes: 60,
                        schedule: None,
                        watch: WatchSetting { buffer_kb: 256, rescan_on_full: false, fast_rescan: true }
                    }
                ]
            );
            let v = StoreConfig::parse("volume = E: | buffer 32 | update 30 | no-rescan-on-full").unwrap();
            assert!(
                v.volumes[0].update_minutes == 30
                    && v.volumes[0].watch
                        == WatchSetting { buffer_kb: 32, rescan_on_full: false, fast_rescan: false }
            );
            let at = StoreConfig::parse(
                "folder = C:\\x | no-subfolders | at sunday 03:00\nvolume = E: | at Day 23:05",
            )
            .unwrap();
            assert!(!at.folders[0].subfolders);
            assert_eq!(at.folders[0].schedule, Some(Schedule { weekday: Some(0), minute: 180 }));
            assert_eq!(at.volumes[0].schedule, Some(Schedule { weekday: None, minute: 23 * 60 + 5 }));
            for bad in [
                "volume = E: | buffer 0",
                "volume = E: | update never",
                "volume = E: | at noon",
                "volume = E: | at day 24:00",
                "folder = C:\\x | at someday 03:00",
                "folder = C:\\x | buffer lots",
            ] {
                assert!(StoreConfig::parse(bad).is_err(), "{bad}");
            }
            assert_eq!(c.file_lists, [PathBuf::from("C:\\lists\\a.efu")]);
        }
        for bad in
            ["folder = relative", "folder = /x | rescan soon", "folder = /x | maybe", "file-list = a.efu"]
        {
            let bad = if cfg!(windows) { bad.replace("/x", "C:\\x") } else { bad.to_owned() };
            assert!(StoreConfig::parse(&bad).is_err(), "{bad}");
        }
        let plain = StoreConfig::parse("").unwrap();
        assert_eq!(plain, StoreConfig::default());
        assert_eq!(
            plain.database_file(Path::new("/d"), "folder", "ann"),
            Path::new("/d").join("index-folder.db")
        );
        for (bad, line) in
            [("journal = maybe", 1), ("\njournal-max-size = 3", 2), ("\n\ndatabase-location = relative", 3)]
        {
            let e = StoreConfig::parse(bad).unwrap_err();
            assert!(e.starts_with(&format!("line {line}:")), "{bad}: {e}");
        }
        // The journal: off logs nothing; a smaller size drops the oldest entries.
        let mut journal = Journal::default();
        journal.configure(false, 64 << 20);
        journal.add(JOURNAL_CREATED, b"/a");
        assert!(journal.entries.is_empty());
        journal.configure(true, 64 << 20);
        for i in 0..100 {
            journal.add(JOURNAL_CREATED, format!("/{i:040}").as_bytes());
        }
        journal.configure(true, 30 * 66); // 25 bytes and a 41-byte path each
        assert_eq!(journal.entries.len(), 30);
        assert_eq!(journal.entries.back().unwrap().path, format!("/{:040}", 99).into_bytes());
    }

    /// Options > History "keep run history for N days": what was opened longer ago is forgotten, now and later.
    #[test]
    fn runs_older_than_the_days_kept_are_forgotten() {
        let mut b = IndexBuilder::new();
        let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
        let old = b.push(b"old.txt", root, 1, 0, 0).unwrap();
        let new = b.push(b"new.txt", root, 1, 0, 0).unwrap();
        let index = b.build();
        let day = 86_400 * 10_000_000;
        let mut book = RunBook::open(None);
        book.import(vec![
            (b"/old.txt".to_vec(), 3, now_filetime() - 100 * day),
            (b"/new.txt".to_vec(), 2, now_filetime() - day),
        ]);
        assert_eq!(book.runs_for(&index, 1).len(), 2, "kept without a limit");
        book.set_retention(30);
        let runs = book.runs_for(&index, 1);
        assert!(!runs.contains_key(&old) && runs.get(&new).map(|r| r.0) == Some(2));
        book.import(vec![(b"/old.txt".to_vec(), 3, now_filetime() - 100 * day)]);
        assert!(!book.runs_for(&index, 1).contains_key(&old), "and from then on");
    }

    /// "Rescan ... at": the time it was last due, whatever the time is now.
    #[test]
    fn a_schedule_knows_when_it_was_last_due() {
        const HOUR: i64 = 3600;
        const DAY: i64 = 24 * HOUR;
        let daily = Schedule { weekday: None, minute: 180 };
        // Day 3 after 1970-01-01, a Thursday, is a Sunday.
        assert_eq!(daily.last_due(3 * DAY + 3 * HOUR - 1), 2 * DAY + 3 * HOUR);
        assert_eq!(daily.last_due(3 * DAY + 3 * HOUR), 3 * DAY + 3 * HOUR);
        let sunday = Schedule { weekday: Some(0), minute: 180 };
        assert_eq!(sunday.last_due(3 * DAY + 3 * HOUR), 3 * DAY + 3 * HOUR);
        assert_eq!(sunday.last_due(10 * DAY + 3 * HOUR - 1), 3 * DAY + 3 * HOUR);
        assert_eq!(sunday.last_due(10 * DAY + 4 * HOUR), 10 * DAY + 3 * HOUR);
        assert_eq!(sunday.last_due(9 * DAY + 23 * HOUR), 3 * DAY + 3 * HOUR);
    }
}
