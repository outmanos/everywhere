//! Reads files for a search, with the rights and within the limits of the caller.

use super::*;

/// What a connection's running search tells the outside, and what the outside tells it: how far it is (for the
/// progress frames), and a request to stop.
#[derive(Default)]
pub(super) struct Ctl {
    pub(super) cancel: Arc<AtomicBool>,
    /// A search is running (so a cancel means something).
    pub(super) busy: AtomicBool,
    pub(super) done: AtomicU64,
    pub(super) total: AtomicU64,
    pub(super) phase: AtomicU8,
    /// What the client calls the connection, for a cancel that is meant for it; 0 without a name.
    pub(super) name: AtomicU64,
    /// The files that requests for hashes had to stop in: the next one goes on from there (`Reader::digests_in_parts`).
    partial: Mutex<Vec<(FileState, Digesting)>>,
}

/// Device, inode, size, and the dates of the contents and of any change: the same as long as nobody wrote to the file.
type FileState = (u64, u64, u64, (i64, i64), (i64, i64));

fn state_of(file: &std::fs::File) -> Option<FileState> {
    let m = file.metadata().ok()?;
    Some((m.dev(), m.ino(), m.len(), (m.mtime(), m.mtime_nsec()), (m.ctime(), m.ctime_nsec())))
}

impl Ctl {
    pub(super) fn start(&self) {
        self.cancel.store(false, Ordering::Release);
        self.done.store(0, Ordering::Relaxed);
        self.total.store(0, Ordering::Relaxed);
        self.phase.store(PHASE_QUERYING, Ordering::Relaxed);
        self.busy.store(true, Ordering::Release);
    }
    pub(super) fn finish(&self) {
        self.busy.store(false, Ordering::Release);
    }
    /// Marks the search as running until the guard is dropped.
    pub(super) fn running(self: &Arc<Self>) -> impl Drop {
        struct Busy(Arc<Ctl>);
        impl Drop for Busy {
            fn drop(&mut self) {
                self.0.finish();
            }
        }
        self.start();
        Busy(self.clone())
    }
    /// The step the search is in, with this many files to go through.
    pub(super) fn enter(&self, phase: u8, total: u64) {
        self.phase.store(phase, Ordering::Relaxed);
        self.done.store(0, Ordering::Relaxed);
        self.total.store(total, Ordering::Relaxed);
    }
}

/// Whether another write from now on would give the file another date: those are only as fine as the clock of the file
/// system, two seconds with FAT.
fn is_datable(state: &FileState) -> bool {
    const FINE: Duration = if cfg!(test) { Duration::from_millis(20) } else { Duration::from_secs(3) };
    let (seconds, nanos) = state.3.max(state.4);
    let written = Duration::new(u64::try_from(seconds).unwrap_or(0), u32::try_from(nanos).unwrap_or(0));
    std::time::UNIX_EPOCH.elapsed().is_ok_and(|now| now > written + FINE)
}

/// Reads files for one search.
pub(super) struct Reader<'a> {
    pub(super) ctl: Arc<Ctl>,
    pub(super) index: &'a Index,
    pub(super) cache: &'a Mutex<ContentCache>,
    /// The version of the index this reader looks at: what `State::batches` was.
    pub(super) version: u64,
    /// Who the search is for: a file the caller's access list refuses is not read for them.
    pub(super) caller: Option<Caller>,
    /// What that caller may see, once something asks.
    pub(super) visible: std::sync::OnceLock<Visibility>,
    /// `State::epoch` of the index, when its entries' `facts` may be kept.
    pub(super) epoch: Option<u64>,
    pub(super) facts: std::sync::OnceLock<Option<Arc<Facts>>>,
    pub(super) limits: Limits,
    pub(super) spent: AtomicU64,
    /// Files hashed anew whose hashes are kept: the same request gets further when it is made again.
    pub(super) hashed: AtomicU64,
    /// How far the file was read that `digests_in_parts` had to stop in.
    pub(super) stopped_at: AtomicU64,
    pub(super) started: Instant,
    pub(super) why: Mutex<Option<String>>,
}

impl<'a> Reader<'a> {
    pub(super) fn new(
        index: &'a Index,
        cache: &'a Mutex<ContentCache>,
        limits: Limits,
        version: u64,
        caller: Option<Caller>,
        ctl: Arc<Ctl>,
    ) -> Self {
        Self {
            visible: std::sync::OnceLock::new(),
            epoch: None,
            facts: std::sync::OnceLock::new(),
            ctl,
            index,
            cache,
            version,
            caller,
            limits,
            spent: AtomicU64::new(0),
            hashed: AtomicU64::new(0),
            stopped_at: AtomicU64::new(0),
            started: Instant::now(),
            why: Mutex::new(None),
        }
    }

    /// Has the reader use and fill what is known of the entries of the index with this `State::epoch`.
    pub(super) fn knowing(self, epoch: u64) -> Self {
        Self { epoch: Some(epoch), ..self }
    }

    pub(super) fn facts(&self) -> Option<&Facts> {
        let facts = self.facts.get_or_init(|| {
            let epoch = self.epoch.filter(|_| self.index.len() <= facts::MOST)?;
            let mut cache = lock(self.cache);
            match &mut cache.facts {
                Some((of, used, facts)) if *of == epoch => {
                    *used = Instant::now();
                    return Some(Arc::clone(facts));
                }
                // An older index, still looked at by a long search, does not take the place of the newer one.
                Some((of, ..)) if *of > epoch => return None,
                _ => {}
            }
            let facts = Arc::new(Facts::new(self.index.len()));
            cache.facts = Some((epoch, Instant::now(), Arc::clone(&facts)));
            Some(facts)
        });
        facts.as_deref()
    }

    /// The number, the links and the size on disk of entry `id`: what is known, or what the file system says now.
    pub(super) fn fact(&self, id: u32) -> Option<Fact> {
        let changed = self.index.stamps(id).changed;
        let facts = self.facts();
        if let Some(fact) = facts.and_then(|f| f.get(id, changed)) {
            return Some(fact);
        }
        let meta = self.stat(id)?;
        let fact = Fact { inode: meta.ino(), blocks: meta.blocks(), links: meta.nlink() };
        if let Some(facts) = facts
            && everywhere_core::change_date(&meta) == changed
            && facts::is_settled(changed)
        {
            facts.put(id, changed, self.index.is_dir(id), fact);
        }
        Some(fact)
    }

    pub(super) fn stop(&self, why: String) {
        lock(&self.why).get_or_insert(why);
    }

    /// Whether the search has used up its time or already stopped.
    pub(super) fn over(&self) -> bool {
        if self.ctl.cancel.load(Ordering::Acquire) {
            self.stop(CANCELLED.into());
        }
        if lock(&self.why).is_some() {
            return true;
        }
        if self.started.elapsed() > self.limits.time {
            self.stop(format!(
                "reading file contents took longer than {} seconds; narrow the search, or search again to go on (what was read is kept)",
                self.limits.time.as_secs()
            ));
            return true;
        }
        false
    }

    /// Takes `bytes` from the budget; false when it is spent.
    pub(super) fn charge(&self, bytes: u64) -> bool {
        if self.spent.fetch_add(bytes, Ordering::Relaxed) + bytes > self.limits.budget {
            self.stop(format!(
                "this search would read more than {} MiB of files; narrow it with other terms, or search again to go on (what was read is kept)",
                self.limits.budget / MB
            ));
            return false;
        }
        !self.over()
    }

    /// Every file with more than one name, grouped by what the file system numbers it with. Looks at the
    /// whole index, so it is made once per version of the index and kept; `None` when time ran out.
    pub(super) fn link_table(&self) -> Option<Arc<LinkTable>> {
        if let Some((version, table)) = &lock(self.cache).links
            && *version == self.version
        {
            return Some(table.clone());
        }
        let ids: Vec<u32> = (0..self.index.len() as u32)
            .filter(|&id| {
                self.index.flags(id) & (FLAG_DIR | FLAG_DELETED) == 0 && !self.index.is_untouched(id)
            })
            .collect();
        let threads = std::thread::available_parallelism().map_or(4, usize::from).min(16);
        let facts = self.facts();
        let found: Vec<Vec<(u32, (u64, u64))>> = std::thread::scope(|scope| {
            let handles: Vec<_> = ids
                .chunks(ids.len().div_ceil(threads).max(1))
                .map(|chunk| {
                    scope.spawn(move || {
                        let mut out = Vec::new();
                        for (n, &id) in chunk.iter().enumerate() {
                            if n % 256 == 0 && self.over() {
                                break;
                            }
                            let changed = self.index.stamps(id).changed;
                            if facts.and_then(|f| f.get(id, changed)).is_some_and(|f| f.links == 1) {
                                continue;
                            }
                            let path = self.index.path_bytes(id);
                            if let Ok(m) =
                                metadata_without_links(Path::new(std::ffi::OsStr::from_bytes(&path)))
                                && m.nlink() > 1
                            {
                                out.push((id, (m.dev(), m.ino())));
                            }
                        }
                        out
                    })
                })
                .collect();
            handles.into_iter().map(|h| h.join().unwrap_or_default()).collect()
        });
        if self.over() {
            return None;
        }
        let mut by_file: HashMap<(u64, u64), Vec<u32>> = HashMap::new();
        for (id, key) in found.into_iter().flatten() {
            by_file.entry(key).or_default().push(id);
        }
        let mut table = LinkTable::default();
        for ids in by_file.into_values().filter(|g| g.len() > 1) {
            let group = table.groups.len() as u32;
            ids.iter().for_each(|&id| {
                table.of.insert(id, group);
            });
            table.groups.push(ids);
        }
        let table = Arc::new(table);
        lock(self.cache).links = Some((self.version, table.clone()));
        Some(table)
    }

    /// What the file system says about the entry itself (a symlink is not followed), unless the time is up.
    pub(super) fn stat(&self, id: u32) -> Option<std::fs::Metadata> {
        if self.over() || self.index.is_away(id) {
            return None;
        }
        let path = self.index.path_bytes(id);
        metadata_without_links(Path::new(std::ffi::OsStr::from_bytes(&path))).ok()
    }

    /// Whether the file's access control list, if it has one, lets the caller read it. The index holds mode
    /// bits only, and an ACL can take a file away (`user:bob:---`) that they would allow; this is asked
    /// before anything is read or served from a cache, so a refused caller gets nothing of the contents.
    /// Without a caller, or without an ACL, the mode bits stand.
    pub(super) fn acl_allows(&self, id: u32) -> bool {
        if self.index.is_untouched(id) {
            return false; // a list is never a reason to open what it names, and a server may not answer
        }
        let Some((uid, gids)) = &self.caller else { return true };
        let path = self.index.path_bytes(id);
        let path = Path::new(std::ffi::OsStr::from_bytes(&path));
        let acl = match everywhere_sys::read_xattr(path, everywhere_core::acl::ACL_ATTRIBUTE) {
            Ok(Some(acl)) => acl,
            Ok(None) => return true,
            Err(_) => return false,
        };
        let Ok(meta) = metadata_without_links(path) else { return false };
        everywhere_core::acl::allows_read(&acl, (meta.uid(), meta.gid()), *uid, gids).unwrap_or(true)
    }

    /// The properties read from the entry's file now, within the search's reading budget.
    pub(super) fn tags(&self, id: u32) -> Option<everywhere_core::props::Props> {
        if !self.acl_allows(id) {
            return None;
        }
        let path = self.index.path_bytes(id);
        let file = self.open(id, &path)?;
        let len = file.metadata().ok()?.len();
        if !self.charge(len.min(4 << 20)) {
            return None;
        }
        let name = self.index.name(id);
        let ext = name.iter().rposition(|&b| b == b'.').map_or(&[][..], |at| &name[at + 1..]);
        let mut props = everywhere_core::props::extract(&file, len, &ext.to_ascii_lowercase())?;
        marks_in(&file).lay_over(&mut props);
        Some(props)
    }

    /// Opens the entry's file if it is still the size the index has, and the file itself says that the caller may read it:
    /// what the index has may be old, or wrong.
    pub(super) fn open(&self, id: u32, path: &[u8]) -> Option<std::fs::File> {
        if self.index.is_untouched(id) {
            return None;
        }
        let file = open_regular_file(Path::new(std::ffi::OsStr::from_bytes(path))).ok()?;
        let may_read =
            self.caller.as_ref().is_none_or(|(uid, gids)| everywhere_core::acl::may_read(&file, *uid, gids));
        (may_read && file.metadata().ok()?.len() == self.index.size(id)).then_some(file)
    }

    /// The hashes kept of a file that has not changed since. Whether the caller may read it was asked before.
    fn kept_digests(&self, id: u32, path: &[u8]) -> Option<Digests> {
        let &(size, date, digests) = lock(self.cache).digests.get(path)?;
        ((size, date) == (self.index.size(id), self.index.content_date(id))).then_some(digests)
    }

    fn keep_digests(&self, id: u32, path: Vec<u8>, digests: Digests) {
        lock(self.cache).keep(path, (self.index.size(id), self.index.content_date(id), digests));
        self.hashed.fetch_add(1, Ordering::Relaxed);
    }

    /// As `digests`, for a request that is made again and again: a file that takes more than the limits of one is read on
    /// from where the last one on this connection stopped, as long as nobody wrote to it.
    pub(super) fn digests_in_parts(&self, id: u32) -> Option<Digests> {
        const PARTS: usize = 8;
        if !self.acl_allows(id) {
            return None;
        }
        let path = self.index.path_bytes(id);
        if let Some(kept) = self.kept_digests(id, &path) {
            return Some(kept);
        }
        if self.over() {
            return None;
        }
        let mut file = self.open(id, &path)?;
        let state = state_of(&file)?;
        let datable = is_datable(&state);
        let mut hashes = {
            let mut partial = lock(&self.ctl.partial);
            let at = partial.iter().position(|(of, _)| *of == state);
            at.map_or_else(Digesting::default, |at| partial.remove(at).1)
        };
        let before = hashes.read();
        file.seek(SeekFrom::Start(before)).ok()?;
        let left = state.2 - before;
        let room = self.limits.budget.saturating_sub(self.spent.load(Ordering::Relaxed));
        hashes.go_on(&mut (&file).take(left.min(room)), &|| self.over()).ok()?;
        let read = hashes.read() - before;
        // (An empty file is whole as it is.)
        if hashes.read() < state.2 {
            // (One written to just now is begun again by the next request, and that is further than this one.)
            self.stopped_at.store(if datable { hashes.read() } else { 1 }, Ordering::Relaxed);
            if datable {
                let mut partial = lock(&self.ctl.partial);
                if partial.len() >= PARTS {
                    partial.remove(0);
                }
                partial.push((state, hashes));
            }
            self.charge(left); // more than there is room for, or the time is up: says so
            return None;
        }
        self.charge(read);
        // Parts of what was there at different times are the hashes of nothing.
        if before > 0 && state_of(&file)? != state {
            return None;
        }
        let digests = hashes.finish();
        self.keep_digests(id, path, digests);
        Some(digests)
    }
}

impl ContentSource for Reader<'_> {
    fn digests(&self, id: u32) -> Option<Digests> {
        if !self.acl_allows(id) {
            return None;
        }
        let path = self.index.path_bytes(id);
        if let Some(kept) = self.kept_digests(id, &path) {
            return Some(kept);
        }
        if !self.charge(self.index.size(id)) {
            return None;
        }
        let mut file = self.open(id, &path)?;
        let d = digest_reader(&mut file, &|| self.over()).ok().flatten()?;
        self.keep_digests(id, path, d);
        Some(d)
    }

    fn contains(&self, id: u32, needle: &Needle) -> Option<bool> {
        if !self.acl_allows(id) {
            return None;
        }
        let (size, mtime) = (self.index.size(id), self.index.content_date(id));
        let path = self.index.path_bytes(id);
        // How much is read decides the answer, so it is part of what was asked.
        let limit =
            if needle.is_pattern() { self.limits.file.min(self.limits.pattern) } else { self.limits.file };
        let mut asked = needle.id().to_vec();
        asked.extend_from_slice(&limit.to_le_bytes());
        // For a long text it takes long to make the key for every file it is searched in, so those are looked for again.
        let key = (asked.len() <= FOUND_TEXT).then(|| found_key(&asked, &path));
        if let Some(key) = &key
            && let Some(&(s, m, hit)) = lock(self.cache).found.get(key)
            && (s, m) == (size, mtime)
        {
            return Some(hit);
        }
        if !self.charge(size.min(limit)) {
            return None;
        }
        let mut file = self.open(id, &path)?;
        let hit = scan(&mut file, needle, limit, &|| self.over()).ok().flatten()?;
        if let Some(key) = key {
            let mut cache = lock(self.cache);
            if cache.found.len() >= CACHE_MAX {
                cache.found.clear();
            }
            cache.found.insert(key, (size, mtime, hit));
        }
        Some(hit)
    }

    fn disk_size(&self, id: u32) -> Option<u64> {
        // `blocks` counts 512-byte units whatever the file system's own block size is.
        Some(self.fact(id)?.blocks * 512)
    }

    fn hard_links(&self, id: u32) -> Option<u64> {
        Some(self.fact(id)?.links)
    }

    fn file_id(&self, id: u32) -> Option<u64> {
        Some(self.fact(id)?.inode)
    }

    fn hard_link_paths(&self, id: u32) -> Option<Vec<Vec<u8>>> {
        let own = self.index.path_bytes(id);
        if self.fact(id)?.links < 2 {
            return Some(vec![own]);
        }
        // The other names are found in a table of every file that has more than one, made once and kept.
        let table = self.link_table()?;
        Some(match table.of.get(&id) {
            Some(&group) => {
                // Not the names in folders this caller may not look into.
                let visible = self
                    .caller
                    .as_ref()
                    .map(|(uid, gids)| self.visible.get_or_init(|| self.index.visible_to(*uid, gids)));
                let names = table.groups[group as usize].iter().copied();
                names
                    .filter(|&other| visible.is_none_or(|v| self.index.is_visible(v, other)))
                    .map(|other| self.index.path_bytes(other))
                    .collect()
            }
            None => vec![own],
        })
    }

    fn parent_file_id(&self, id: u32) -> Option<u64> {
        Some(self.fact(self.index.parent(id)?)?.inode)
    }

    fn head(&self, id: u32, len: usize) -> Option<Vec<u8>> {
        if !self.acl_allows(id) {
            return None;
        }
        let path = self.index.path_bytes(id);
        if !self.charge(len as u64) {
            return None;
        }
        let mut file = self.open(id, &path)?;
        use std::io::Read as _;
        let mut buf = vec![0u8; len];
        let mut read = 0;
        while read < len {
            match file.read(&mut buf[read..]) {
                Ok(0) => break,
                Ok(n) => read += n,
                Err(e) if e.kind() == std::io::ErrorKind::Interrupted => continue,
                Err(_) => break,
            }
        }
        buf.truncate(read);
        Some(buf)
    }

    fn tail(&self, id: u32, len: usize) -> Option<Vec<u8>> {
        if !self.acl_allows(id) {
            return None;
        }
        if !self.charge(len as u64) {
            return None;
        }
        let mut file = self.open(id, &self.index.path_bytes(id))?;
        use std::io::{Read as _, Seek as _};
        let size = file.metadata().ok()?.len();
        file.seek(std::io::SeekFrom::Start(size.saturating_sub(len as u64))).ok()?;
        let mut buf = Vec::with_capacity(len);
        file.take(len as u64).read_to_end(&mut buf).ok()?;
        Some(buf)
    }

    fn text_facts(&self, id: u32) -> Option<everywhere_core::content::TextFacts> {
        if !self.acl_allows(id) {
            return None;
        }
        let size = self.index.size(id);
        // Of part of a file neither answer is known.
        if size > self.limits.file || !self.charge(size) {
            return None;
        }
        use std::io::Read as _;
        let file = self.open(id, &self.index.path_bytes(id))?;
        // It may have grown since the index saw it, and go on growing.
        if file.metadata().ok()?.len() > self.limits.file {
            return None;
        }
        let mut file = file.take(self.limits.file);
        everywhere_core::content::text_facts(&mut file, &|| self.over()).ok().flatten()
    }

    fn container_count(&self, id: u32) -> Option<u64> {
        if !self.acl_allows(id) {
            return None;
        }
        let path = self.index.path_bytes(id);
        let file = self.open(id, &path)?;
        let len = file.metadata().ok()?.len();
        if !self.charge(len.min(1 << 20)) {
            return None;
        }
        everywhere_core::content::container_entries(&file, len, false).map(|(count, _)| count)
    }

    fn container_names(&self, id: u32) -> Option<Vec<String>> {
        if !self.acl_allows(id) {
            return None;
        }
        let path = self.index.path_bytes(id);
        let file = self.open(id, &path)?;
        let len = file.metadata().ok()?.len();
        if !self.charge(len.min(4 << 20)) {
            return None;
        }
        everywhere_core::content::container_entries(&file, len, true).map(|(_, names)| names)
    }

    // `type:`: the shared MIME database's name for the entry's type, by its name alone.
    fn type_name(&self, id: u32) -> Option<String> {
        Some(crate::mimetypes::type_name(self.index.name(id), self.index.is_dir(id)))
    }

    // The property functions Linux answers (the query engine's `LINUX_SHELL`): the machine's name, and media tags
    // read from the file now.
    fn shell(&self, id: u32, name: &str, _fast: bool) -> Option<everywhere_core::content::ShellValue> {
        use everywhere_core::content::ShellValue;
        match name {
            "System.ComputerName" => {
                static HOST: std::sync::OnceLock<Option<String>> = std::sync::OnceLock::new();
                let host = HOST.get_or_init(|| {
                    let name = std::fs::read_to_string("/proc/sys/kernel/hostname").ok()?;
                    Some(name.trim().to_owned()).filter(|n| !n.is_empty())
                });
                host.clone().map(ShellValue::Text)
            }
            "System.Media.SubTitle" => self.tags(id)?.subtitle.map(|t| ShellValue::Text(t.into())),
            "System.Music.IsCompilation" => Some(ShellValue::Bool(self.tags(id)?.compilation)),
            _ => None,
        }
    }

    fn over(&self) -> bool {
        Reader::over(self)
    }

    fn stopped(&self) -> Option<String> {
        // A cancel that came after the last file was looked at still stops the search.
        if self.ctl.cancel.load(Ordering::Acquire) {
            self.stop(CANCELLED.into());
        }
        lock(&self.why).clone()
    }

    fn begin(&self, total: u64) {
        self.ctl.total.fetch_add(total, Ordering::Relaxed);
    }

    fn step(&self) {
        self.ctl.done.fetch_add(1, Ordering::Relaxed);
    }
}

/// Reads the files a file list names, for `filelist-properties = yes` (Everything's `filelist_properties`): a
/// listed path is read only when the machine's index has it and the caller may see it and read it (the same
/// rule as a search of the machine; the file's own access list is asked again by `Reader`). Anything else in the
/// list has only what the list itself says.
pub(super) struct ListReader<'a> {
    pub(super) list: &'a Index,
    pub(super) machine: &'a Index,
    pub(super) visible: &'a Visibility,
    pub(super) caller: &'a Caller,
    pub(super) reader: Reader<'a>,
    /// List entry to the machine's entry this caller may read; worked out at the first read, for the whole list.
    pub(super) to_machine: std::sync::OnceLock<Vec<Option<u32>>>,
}

impl<'a> ListReader<'a> {
    pub(super) fn new(
        list: &'a Index,
        machine: &'a Index,
        visible: &'a Visibility,
        caller: &'a Caller,
        reader: Reader<'a>,
    ) -> Self {
        Self { list, machine, visible, caller, reader, to_machine: std::sync::OnceLock::new() }
    }

    pub(super) fn machine_id(&self, id: u32) -> Option<u32> {
        let map = self.to_machine.get_or_init(|| {
            let paths: Vec<Vec<u8>> =
                (0..self.list.len() as u32).map(|id| self.list.path_bytes(id)).collect();
            let refs: Vec<&[u8]> = paths.iter().map(Vec::as_slice).collect();
            self.machine
                .find_paths(&refs)
                .into_iter()
                .map(|found| {
                    found.filter(|&m| {
                        !self.machine.is_dir(m)
                            && self.machine.is_visible(self.visible, m)
                            && self.machine.can_read(m, self.caller.0, &self.caller.1)
                    })
                })
                .collect()
        });
        map.get(id as usize).copied().flatten()
    }
}

impl ContentSource for ListReader<'_> {
    fn digests(&self, id: u32) -> Option<Digests> {
        self.reader.digests(self.machine_id(id)?)
    }
    fn contains(&self, id: u32, needle: &Needle) -> Option<bool> {
        self.reader.contains(self.machine_id(id)?, needle)
    }
    fn disk_size(&self, id: u32) -> Option<u64> {
        self.reader.disk_size(self.machine_id(id)?)
    }
    fn hard_links(&self, id: u32) -> Option<u64> {
        self.reader.hard_links(self.machine_id(id)?)
    }
    fn file_id(&self, id: u32) -> Option<u64> {
        self.reader.file_id(self.machine_id(id)?)
    }
    fn parent_file_id(&self, id: u32) -> Option<u64> {
        self.reader.parent_file_id(self.machine_id(id)?)
    }
    fn hard_link_paths(&self, id: u32) -> Option<Vec<Vec<u8>>> {
        self.reader.hard_link_paths(self.machine_id(id)?)
    }
    fn head(&self, id: u32, len: usize) -> Option<Vec<u8>> {
        self.reader.head(self.machine_id(id)?, len)
    }
    fn tail(&self, id: u32, len: usize) -> Option<Vec<u8>> {
        self.reader.tail(self.machine_id(id)?, len)
    }
    fn text_facts(&self, id: u32) -> Option<everywhere_core::content::TextFacts> {
        self.reader.text_facts(self.machine_id(id)?)
    }
    fn container_count(&self, id: u32) -> Option<u64> {
        self.reader.container_count(self.machine_id(id)?)
    }
    fn container_names(&self, id: u32) -> Option<Vec<String>> {
        self.reader.container_names(self.machine_id(id)?)
    }
    fn type_name(&self, id: u32) -> Option<String> {
        Some(crate::mimetypes::type_name(self.list.name(id), self.list.is_dir(id)))
    }
    fn shell(&self, id: u32, name: &str, fast: bool) -> Option<everywhere_core::content::ShellValue> {
        self.reader.shell(self.machine_id(id)?, name, fast)
    }
    fn props(&self, id: u32) -> Option<everywhere_core::props::Props> {
        self.reader.tags(self.machine_id(id)?)
    }
    fn stopped(&self) -> Option<String> {
        self.reader.stopped()
    }
    fn begin(&self, total: u64) {
        self.reader.begin(total);
    }
    fn step(&self) {
        self.reader.step();
    }
}
