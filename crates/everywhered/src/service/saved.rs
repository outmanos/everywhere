//! What the service writes to its state folder besides the index: hashes, run history, properties, orders.

use super::*;

/// The most a file of hashes or of run history may hold: far more than either is kept to.
pub(super) const SAVED_MAX: u64 = 2 << 30;

/// Entries kept per cache before it is emptied.
pub(super) const CACHE_MAX: usize = 300_000;

/// The longest text searched for whose answers are kept, in bytes.
pub(super) const FOUND_TEXT: usize = 256;

/// A caller's run history matched to the index: the `batches` count and `RunStore::version` it was made at.
pub(super) type RunView = (u64, u64, Arc<Runs>);

/// A digest of what was searched for (see `Needle::id`) and the path of the file: with the two themselves the answers of
/// a day took more memory than the index of a small drive.
pub(super) type FoundKey = [u8; 16];

pub(super) fn found_key(asked: &[u8], path: &[u8]) -> FoundKey {
    use sha2::Digest;
    let all = sha2::Sha256::new().chain_update((asked.len() as u64).to_le_bytes()).chain_update(asked);
    let all: [u8; 32] = all.chain_update(path).finalize().into();
    std::array::from_fn(|at| all[at])
}

/// Answers already worked out, valid while the file keeps its size and date in the index.
#[derive(Default)]
pub(super) struct ContentCache {
    pub(super) digests: HashMap<Vec<u8>, (u64, i64, Digests)>,
    /// The bytes of the long paths among them, at most (`keep`).
    pub(super) long: usize,
    /// Hashes were added since they were last written to disk. Text matches are not kept on disk.
    pub(super) dirty: bool,
    /// By `found_key`.
    pub(super) found: HashMap<FoundKey, (u64, i64, bool)>,
    /// The hard link table and the version of the index (`State::batches`) it was made for.
    pub(super) links: Option<(u64, Arc<LinkTable>)>,
    /// What the file system said about the entries of the index with this `State::epoch`, and when it was last used.
    pub(super) facts: Option<(u64, Instant, Arc<Facts>)>,
}

/// Names of the same file: each file with more than one, and the group it is in.
#[derive(Default)]
pub(super) struct LinkTable {
    pub(super) groups: Vec<Vec<u32>>,
    pub(super) of: HashMap<u32, u32>,
}

pub(super) const HASH_MAGIC: [u8; 8] = *b"EVWHSH\0\0";

pub(super) const HASH_VERSION: u32 = 2;

impl ContentCache {
    /// Keeps the hashes of a file: of so many files, and of those with paths longer than the kernel takes itself only as
    /// many as do not take much memory.
    pub(super) fn keep(&mut self, path: Vec<u8>, hashes: (u64, i64, Digests)) {
        const LONG: usize = 4096;
        const LONG_BYTES: usize = 64 << 20;
        if self.digests.len() >= CACHE_MAX {
            self.digests.clear();
            self.long = 0;
        }
        if path.len() >= LONG {
            if self.long + path.len() > LONG_BYTES {
                self.digests.retain(|path, _| path.len() < LONG);
                self.long = 0;
            }
            self.long += path.len();
        }
        self.digests.insert(path, hashes);
        self.dirty = true;
    }

    /// Writes the hashes to `path`, through a temporary file so a crash leaves the old one whole.
    pub(super) fn save(&self, path: &Path) -> io::Result<()> {
        savefile::save(path, |out| {
            out.write_all(&HASH_MAGIC)?;
            out.write_all(&HASH_VERSION.to_le_bytes())?;
            out.write_all(&(self.digests.len() as u32).to_le_bytes())?;
            for (p, (size, mtime, d)) in &self.digests {
                out.write_all(&(p.len() as u32).to_le_bytes())?;
                out.write_all(p)?;
                out.write_all(&size.to_le_bytes())?;
                out.write_all(&mtime.to_le_bytes())?;
                for a in [Algo::Md5, Algo::Sha1, Algo::Sha256, Algo::Crc32, Algo::Crc64] {
                    out.write_all(d.get(a))?;
                }
            }
            Ok(())
        })
    }

    /// Reads what `save` wrote. Anything that does not fit is an error, and the file is not used.
    pub(super) fn load(path: &Path) -> io::Result<Self> {
        let bad = || io::Error::new(io::ErrorKind::InvalidData, "damaged hash file");
        let data = savefile::load(path, SAVED_MAX)?;
        let mut at = 0usize;
        let mut take = |n: usize| -> io::Result<&[u8]> {
            let part = data.get(at..at.checked_add(n).ok_or_else(bad)?).ok_or_else(bad)?;
            at += n;
            Ok(part)
        };
        if take(8)? != HASH_MAGIC || take(4)? != HASH_VERSION.to_le_bytes() {
            return Err(bad());
        }
        let count = u32::from_le_bytes(take(4)?.try_into().map_err(|_| bad())?) as usize;
        let mut cache = Self::default();
        for _ in 0..count {
            let len = u32::from_le_bytes(take(4)?.try_into().map_err(|_| bad())?) as usize;
            let path = take(len)?.to_vec();
            let size = u64::from_le_bytes(take(8)?.try_into().map_err(|_| bad())?);
            let mtime = i64::from_le_bytes(take(8)?.try_into().map_err(|_| bad())?);
            let d = Digests {
                md5: take(16)?.try_into().map_err(|_| bad())?,
                sha1: take(20)?.try_into().map_err(|_| bad())?,
                sha256: take(32)?.try_into().map_err(|_| bad())?,
                crc32: take(4)?.try_into().map_err(|_| bad())?,
                crc64: take(8)?.try_into().map_err(|_| bad())?,
            };
            cache.keep(path, (size, mtime, d));
        }
        cache.dirty = false;
        if at != data.len() {
            return Err(bad());
        }
        Ok(cache)
    }
}

/// What each user opened from the program: by user id, then path, how often and when last (a FILETIME).
/// Kept by path because entry numbers change; one user never sees another's.
#[derive(Default)]
pub(super) struct RunStore {
    pub(super) users: HashMap<u32, HashMap<Vec<u8>, (u32, i64)>>,
    pub(super) retention: HashMap<u32, u32>,
    /// Changes with every record, so views made from it can tell they are out of date.
    pub(super) version: u64,
    pub(super) dirty: bool,
}

pub(super) const RUN_MAGIC: [u8; 8] = *b"EVWHRN\0\0";

pub(super) const RUN_VERSION: u32 = 2;

/// Records kept per user; past it the least recently opened go.
pub(super) const RUN_MAX: usize = 50_000;

/// Keeps one user's records to `RUN_MAX`: the least recently opened go, and of equal dates the last by path. A tenth
/// goes at once, so an account at the limit does not have them sorted for every record.
pub(super) fn trim_runs(user: &mut HashMap<Vec<u8>, (u32, i64)>) {
    if user.len() <= RUN_MAX {
        return;
    }
    let mut all: Vec<(Vec<u8>, (u32, i64))> = user.drain().collect();
    all.sort_unstable_by(|a, b| b.1.1.cmp(&a.1.1).then_with(|| a.0.cmp(&b.0)));
    all.truncate(RUN_MAX - RUN_MAX / 10);
    user.extend(all);
}

impl RunStore {
    pub(super) fn prune(&mut self, now: i64) {
        let mut changed = false;
        for (&uid, &days) in &self.retention {
            let cutoff = now.saturating_sub(i64::from(days) * 86400 * 10_000_000);
            if let Some(user) = self.users.get_mut(&uid) {
                let before = user.len();
                user.retain(|_, entry| entry.1 >= cutoff);
                changed |= before != user.len();
            }
        }
        if changed {
            self.version += 1;
            self.dirty = true;
        }
    }
    pub(super) fn set_retention(&mut self, uid: u32, days: u32, now: i64) {
        if days == 0 {
            self.retention.remove(&uid);
        } else {
            self.retention.insert(uid, days);
        }
        self.dirty = true;
        self.prune(now);
    }

    pub(super) fn note(&mut self, uid: u32, path: Vec<u8>, filetime: i64) {
        let user = self.users.entry(uid).or_default();
        let e = user.entry(path).or_insert((0, 0));
        e.0 = e.0.saturating_add(1);
        e.1 = filetime;
        trim_runs(user);
        self.version += 1;
        self.dirty = true;
    }

    /// Adds history from elsewhere: the larger count and the later date win, so it can be done twice.
    pub(super) fn import(&mut self, uid: u32, items: Vec<(Vec<u8>, u32, i64)>) {
        let user = self.users.entry(uid).or_default();
        for (path, count, date) in items {
            if path.is_empty() || path.len() > 4096 {
                continue;
            }
            let e = user.entry(path).or_insert((0, 0));
            e.0 = e.0.max(count);
            e.1 = e.1.max(date);
        }
        trim_runs(user);
        self.version += 1;
        self.dirty = true;
    }

    /// Sets one file's count (0 forgets it), keeping the date it was last opened.
    pub(super) fn set(&mut self, uid: u32, path: Vec<u8>, count: u32) {
        if (path.is_empty() && count != 0) || path.len() > 4096 {
            return;
        }
        let user = self.users.entry(uid).or_default();
        if path.is_empty() {
            user.clear();
        } else if count == 0 {
            user.remove(&path);
        } else {
            user.entry(path).or_insert((0, 0)).0 = count;
            trim_runs(user);
        }
        self.version += 1;
        self.dirty = true;
    }

    pub(super) fn save(&self, path: &Path) -> io::Result<()> {
        savefile::save(path, |out| {
            out.write_all(&RUN_MAGIC)?;
            out.write_all(&RUN_VERSION.to_le_bytes())?;
            let total: usize = self.users.values().map(HashMap::len).sum();
            out.write_all(&(total as u32).to_le_bytes())?;
            for (uid, user) in &self.users {
                for (p, (count, date)) in user {
                    out.write_all(&uid.to_le_bytes())?;
                    out.write_all(&(p.len() as u32).to_le_bytes())?;
                    out.write_all(p)?;
                    out.write_all(&count.to_le_bytes())?;
                    out.write_all(&date.to_le_bytes())?;
                }
            }
            out.write_all(&(self.retention.len() as u32).to_le_bytes())?;
            for (uid, days) in &self.retention {
                out.write_all(&uid.to_le_bytes())?;
                out.write_all(&days.to_le_bytes())?;
            }
            Ok(())
        })
    }

    pub(super) fn load(path: &Path) -> io::Result<Self> {
        let bad = || io::Error::new(io::ErrorKind::InvalidData, "damaged run history");
        let data = savefile::load(path, SAVED_MAX)?;
        let mut at = 0usize;
        let mut take = |n: usize| -> io::Result<&[u8]> {
            let part = data.get(at..at.checked_add(n).ok_or_else(bad)?).ok_or_else(bad)?;
            at += n;
            Ok(part)
        };
        if take(8)? != RUN_MAGIC {
            return Err(bad());
        }
        let version = u32::from_le_bytes(take(4)?.try_into().map_err(|_| bad())?);
        if version != 1 && version != RUN_VERSION {
            return Err(bad());
        }
        let count = u32::from_le_bytes(take(4)?.try_into().map_err(|_| bad())?);
        let mut store = Self::default();
        for _ in 0..count {
            let uid = u32::from_le_bytes(take(4)?.try_into().map_err(|_| bad())?);
            let len = u32::from_le_bytes(take(4)?.try_into().map_err(|_| bad())?) as usize;
            let p = take(len)?.to_vec();
            let runs = u32::from_le_bytes(take(4)?.try_into().map_err(|_| bad())?);
            let date = i64::from_le_bytes(take(8)?.try_into().map_err(|_| bad())?);
            store.users.entry(uid).or_default().insert(p, (runs, date));
        }
        if version >= 2 {
            let count = u32::from_le_bytes(take(4)?.try_into().map_err(|_| bad())?);
            for _ in 0..count {
                let uid = u32::from_le_bytes(take(4)?.try_into().map_err(|_| bad())?);
                let days = u32::from_le_bytes(take(4)?.try_into().map_err(|_| bad())?);
                if days == 0 || days > 36500 {
                    return Err(bad());
                }
                store.retention.insert(uid, days);
            }
        }
        if at != data.len() {
            return Err(bad());
        }
        Ok(store)
    }
}

/// One result for several files, naming those that could not be written.
pub(super) fn all_saved<const N: usize>(files: [(&str, io::Result<()>); N]) -> io::Result<()> {
    let mut kind = None;
    let mut failed = Vec::new();
    for (what, result) in files {
        if let Err(error) = result {
            kind.get_or_insert(error.kind());
            failed.push(if what.is_empty() { error.to_string() } else { format!("{what}: {error}") });
        }
    }
    kind.map_or(Ok(()), |kind| Err(io::Error::new(kind, failed.join("; "))))
}

/// What an earlier run saved. Each file counts for itself: without one, or with one that cannot be used, the service
/// starts without what it held, and says so for the latter.
pub(super) struct Saved {
    pub(super) index: Option<Index>,
    pub(super) props: PropStore,
    pub(super) journal: Journal,
    pub(super) runs: RunStore,
    pub(super) hashes: ContentCache,
}

impl Saved {
    pub(super) const INDEX: &str = "index.db";
    pub(super) const PROPS: &str = "properties.db";
    pub(super) const JOURNAL: &str = "journal.db";
    pub(super) const RUNS: &str = "runs.db";
    pub(super) const HASHES: &str = "hashes.db";
    /// The property settings `PROPS` was read under (`PropRules::text`).
    pub(super) const PROP_RULES: &str = "properties.rules";

    pub(super) fn load(state_dir: &Path) -> Self {
        fn read<T>(what: &str, file: &Path, load: impl FnOnce(&Path) -> io::Result<T>) -> Option<T> {
            load(file)
                .inspect_err(|error| {
                    if error.kind() != io::ErrorKind::NotFound {
                        eprintln!("everywhered: ignoring the saved {what}: {error}");
                    }
                })
                .ok()
        }
        Self::remove_unfinished(state_dir);
        let runs_file = state_dir.join(Self::RUNS);
        let runs = read("run history", &runs_file, RunStore::load);
        if runs.is_none() && runs_file.exists() {
            // The only one of these that cannot be made again: the next save must not take its place.
            let kept = runs_file.with_extension("db.damaged");
            match std::fs::rename(&runs_file, &kept) {
                Ok(()) => eprintln!("everywhered: the damaged run history is kept as {}", kept.display()),
                Err(error) => eprintln!("everywhered: could not keep the damaged run history: {error}"),
            }
        }
        Self {
            index: read("index", &state_dir.join(Self::INDEX), Index::load),
            props: read("properties", &state_dir.join(Self::PROPS), PropStore::load).unwrap_or_default(),
            journal: read("journal", &state_dir.join(Self::JOURNAL), Journal::load).unwrap_or_default(),
            runs: runs.unwrap_or_default(),
            hashes: read("hashes", &state_dir.join(Self::HASHES), ContentCache::load).unwrap_or_default(),
        }
    }

    /// Takes away what a save that was cut off left beside the files (`index.db.tmp`, or `runs.tmp` from an older
    /// version). Only the service's own names: the folder may be one the administrator chose (`--state`).
    pub(super) fn remove_unfinished(state_dir: &Path) {
        for entry in std::fs::read_dir(state_dir).into_iter().flatten().flatten() {
            let name = entry.file_name();
            let Some(stem) = name.to_str().and_then(|name| name.strip_suffix(".tmp")) else { continue };
            let stem = stem.strip_suffix(".db").unwrap_or(stem);
            if ["index", "properties", "journal", "runs", "hashes", Self::PROP_RULES].contains(&stem)
                || stem.strip_prefix("sort-").is_some_and(|key| key.parse::<u8>().is_ok())
            {
                let _ = std::fs::remove_file(entry.path());
            }
        }
    }
}

/// The saved properties, when they were read under the settings there are now. Otherwise none: they hold properties
/// that are not to be kept any more, or lack ones that are, so they are read again.
pub(super) fn props_under(state_dir: &Path, rules: &PropRules, saved: PropStore) -> PropStore {
    let file = state_dir.join(Saved::PROP_RULES);
    let before = match savefile::load(&file, 1 << 20) {
        Ok(text) => Some(text),
        Err(error) if error.kind() == io::ErrorKind::NotFound => Some(Vec::new()),
        Err(_) => None,
    };
    if before.is_some_and(|text| text == rules.text().as_bytes()) {
        return saved;
    }
    eprintln!("everywhered: the property settings changed: the properties are read again");
    // The records first: without them, whichever settings the file names are right.
    let gone = match std::fs::remove_file(state_dir.join(Saved::PROPS)) {
        Err(error) if error.kind() != io::ErrorKind::NotFound => Err(error),
        _ => savefile::save(&file, |out| out.write_all(rules.text().as_bytes())),
    };
    if let Err(error) = gone {
        eprintln!("everywhered: could not save the property settings: {error}");
    }
    PropStore::new()
}

impl State {
    /// Writes the index to the state directory. Drops removed entries first when there
    /// are many of them.
    pub(super) fn save(&self) -> io::Result<()> {
        let _saving = lock(&self.save_lock);
        if self.stopping.load(Ordering::Acquire) {
            return Ok(()); // `save_and_stop` does it
        }
        self.clear_out(|removed, there| removed * 19 > there);
        self.save_as_it_is()
    }

    /// What is done now and then while there are changes: each file is written when that is due (`savefile::due`).
    pub(super) fn save_what_is_due(&self) -> io::Result<()> {
        let least = Duration::from_secs(60 * SAVE_MINUTES);
        let changed = self.saved.load(Ordering::Acquire) != self.batches.load(Ordering::Acquire);
        if changed && savefile::due(&self.index_file, least) {
            return self.save();
        }
        let _saving = lock(&self.save_lock);
        if self.stopping.load(Ordering::Acquire) {
            return Ok(());
        }
        self.clear_out(|removed, there| removed * 19 > there);
        self.save_others(&|path| savefile::due(path, least))
    }

    /// Files made and removed by the million would take memory until the next save: what is gone is dropped once there is
    /// more of it than of what is there.
    pub(super) fn clear_out_early(&self) {
        let _saving = lock(&self.save_lock);
        if !self.stopping.load(Ordering::Acquire) {
            self.clear_out(|removed, there| removed > there.max(200_000));
        }
    }

    /// Drops the removed entries from the index when there are `many`, said of how many are removed and how many there.
    fn clear_out(&self, many: impl Fn(usize, usize) -> bool) {
        let (len, there) = {
            let live = self.read();
            (live.index.len(), live.index.live_len())
        };
        if many(len - there, there) {
            self.replace_index(self.record(), |old, before, _| {
                let (index, map) = old.compact_with_map();
                let kept = index.len();
                Some(ordered(index, before, &map, kept))
            });
        }
    }

    /// The last save. Whatever takes long is ended or left out: the system waits only so long before it kills the
    /// service, and at its start the service reads the disks again anyway.
    pub(super) fn save_and_stop(&self) -> io::Result<()> {
        self.stopping.store(true, Ordering::Release);
        for (_, ctl) in lock(&self.searches).iter() {
            ctl.cancel.store(true, Ordering::Release);
        }
        #[cfg(target_os = "linux")]
        everywhere_core::stop_reading();
        let before = self.saved.load(Ordering::Acquire);
        let (_saving, waited) = match self.save_lock.try_lock() {
            Ok(guard) => (guard, false),
            Err(_) => (lock(&self.save_lock), true),
        };
        let saved = self.saved.load(Ordering::Acquire);
        // The index is on the disk as it is, or as it was when the save that was under way began.
        if saved == self.batches.load(Ordering::Acquire) || waited && saved != before {
            return self.save_props_inner();
        }
        self.save_as_it_is()
    }

    /// Writes the index and the rest, with `save_lock` held.
    pub(super) fn save_as_it_is(&self) -> io::Result<()> {
        // With some of the drives only: the next start reads them all again.
        if self.drives_left().is_some() {
            return self.save_props_inner();
        }
        // Batches are only counted while holding the write lock, so this is the count that matches the index being
        // written.
        let (at, index) = {
            let live = self.read();
            (self.batches.load(Ordering::Acquire), Arc::clone(&live.index))
        };
        let index = index.save(&self.index_file);
        if index.is_ok() {
            self.saved.store(at, Ordering::Release);
        }
        // The index is the largest: when there is no room for it, there may still be for what cannot be made again.
        all_saved([("the index", index), ("", self.save_props_inner())])
    }

    pub(super) fn save_props_inner(&self) -> io::Result<()> {
        self.save_others(&|_| true)
    }

    /// Writes those of the files beside the index that changed and that `due` says are to be written.
    fn save_others(&self, due: &dyn Fn(&Path) -> bool) -> io::Result<()> {
        {
            let live = self.read();
            // The saved index leaves the file lists out, so its entries have other numbers than these orders.
            if !live.index.has_lists()
                && self.saved.load(Ordering::Acquire) == self.batches.load(Ordering::Acquire)
                && self.index_file.exists()
                && let Err(error) = lock(&self.sort_orders).save(
                    self.index_file.parent().unwrap_or(Path::new(".")),
                    &self.index_file,
                    &live.index,
                    self.epoch.load(Ordering::Acquire),
                )
            {
                eprintln!("everywhered: could not save sort indexes: {error}");
            }
        }
        // One that cannot be written does not keep the others from it.
        let journal =
            if due(&self.journal_file) { lock(&self.journal).save(&self.journal_file) } else { Ok(()) };
        let hashes = {
            let mut cache = lock(&self.content);
            let written = due(&self.hashes_file);
            let saved = if cache.dirty && written { cache.save(&self.hashes_file) } else { Ok(()) };
            cache.dirty &= saved.is_err() || !written;
            saved
        };
        let runs = {
            let mut runs = lock(&self.runs);
            runs.prune(now_filetime());
            let saved = if runs.dirty { runs.save(&self.runs_file) } else { Ok(()) };
            runs.dirty &= saved.is_err();
            saved
        };
        let props = if due(&self.props_file) && self.props_dirty.swap(false, Ordering::AcqRel) {
            let store = self.props.read().unwrap_or_else(|e| e.into_inner());
            store.save(&self.props_file).inspect_err(|_| self.props_dirty.store(true, Ordering::Release))
        } else {
            Ok(())
        };
        all_saved([
            ("the journal", journal),
            ("hashes", hashes),
            ("the run history", runs),
            ("properties", props),
        ])
    }
}
