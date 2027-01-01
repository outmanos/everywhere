//! Reads the properties of files in the background, and what the desktop keeps of them (tags, ratings, comments).

use super::*;
use everywhere_core::props::metadata::Metadata;

/// Most live-added media entries kept for the property reader; anything beyond is found by its
/// ordinary scan.
pub(super) const PROPS_QUEUE_MAX: usize = 64 * 1024;

/// Looks at `.metadata.efu` files with the service's own rights (what the caller may see of them is decided when
/// they ask: `Index::can_read_props`). Only a plain file counts, and a file is read to a bound.
pub(super) struct SidecarFiles;

impl SidecarIo for SidecarFiles {
    fn stamp(&self, path: &[u8]) -> Option<(u64, i64)> {
        let meta = metadata_without_links(Path::new(std::ffi::OsStr::from_bytes(path))).ok()?;
        let mtime = meta.modified().ok()?.duration_since(std::time::UNIX_EPOCH).ok()?;
        meta.is_file().then_some((meta.len(), mtime.as_nanos() as i64))
    }

    fn read(&self, path: &[u8]) -> Option<Vec<u8>> {
        use std::io::Read;
        let file = open_regular_file(Path::new(std::ffi::OsStr::from_bytes(path))).ok()?;
        let mut bytes = Vec::new();
        file.take(everywhere_core::props::metadata::MAX_BYTES as u64 + 1).read_to_end(&mut bytes).ok()?;
        Some(bytes)
    }
}

/// The stamp of a metadata file, and what it says when that was not known.
type Looked = (Option<(u64, i64)>, Option<Metadata>);

/// The metadata files as they were looked at before the index was held: anyone can make any number of them, on a drive as
/// slow as they like, and changes wait while the index is held.
#[derive(Default)]
struct LookedAt {
    /// By path.
    files: std::cell::RefCell<HashMap<Vec<u8>, Looked>>,
}

impl SidecarIo for LookedAt {
    fn stamp(&self, path: &[u8]) -> Option<(u64, i64)> {
        // (One that came since.)
        self.files.borrow().get(path).map_or_else(|| SidecarFiles.stamp(path), |(stamp, _)| *stamp)
    }

    fn read(&self, path: &[u8]) -> Option<Vec<u8>> {
        SidecarFiles.read(path)
    }

    fn metadata(&self, path: &[u8]) -> Metadata {
        let looked = self.files.borrow_mut().get_mut(path).and_then(|(_, metadata)| metadata.take());
        looked.unwrap_or_else(|| SidecarFiles.metadata(path))
    }
}

/// What the desktop gave the file or folder at `path`: tags, a rating, a comment. Nearly nothing has any, so this asks
/// for the names of the attributes first, which opens nothing; `names` is room to be used again.
pub(super) fn marks_of(path: &[u8], names: &mut Vec<u8>) -> Marks {
    let path = Path::new(std::ffi::OsStr::from_bytes(path));
    if !everywhere_sys::list_xattrs(path, names).is_ok_and(Marks::among) {
        return Marks::default();
    }
    open_file_or_folder(path).map(|file| marks_in(&file)).unwrap_or_default()
}

pub(super) fn marks_in(file: &std::fs::File) -> Marks {
    Marks::read(|name| everywhere_sys::read_file_xattr(file, name).ok().flatten())
}

/// A file whose properties are to be read, and what the index has of it.
struct Work {
    id: u32,
    path: Vec<u8>,
    size: u64,
    mtime: i64,
    perm: everywhere_core::Perm,
    /// Empty when only a `.metadata.efu` or the desktop gives it properties.
    ext: Vec<u8>,
    may_have_marks: bool,
}

impl Work {
    fn of(index: &Index, id: u32, ext: Vec<u8>) -> Self {
        Self {
            id,
            path: index.path_bytes(id),
            size: index.size(id),
            mtime: index.content_date(id),
            perm: index.perm(id),
            ext,
            may_have_marks: State::may_have_marks(index, id),
        }
    }

    /// The properties, and the stamp of what the desktop gave the file. A file that cannot be read or understood has none,
    /// so it is not tried again until it changes.
    fn read(&self, names: &mut Vec<u8>) -> Option<(u32, Props, u32)> {
        let mut props = if self.ext.is_empty() {
            Props::default()
        } else {
            let file = open_regular_file(Path::new(std::ffi::OsStr::from_bytes(&self.path))).ok();
            if file.as_ref().is_some_and(|f| !everywhere_core::acl::as_open_as(f, self.perm)) {
                // Others may read it than the index says: it was closed since, which the watch tells of and has it
                // read again, or it is not the file the entry is of.
                return None;
            }
            file.and_then(|f| {
                let len = f.metadata().ok()?.len();
                extract(&f, len, &self.ext)
            })
            .unwrap_or_default()
        };
        // A metadata file may name a folder a network mount is on, whose server may not answer.
        let marks = if self.may_have_marks { marks_of(&self.path, names) } else { Marks::default() };
        marks.lay_over(&mut props);
        (props.size, props.mtime) = (self.size, self.mtime);
        Some((self.id, props, marks.stamp()))
    }
}

/// How far a look for what the desktop gave the files has come.
pub(super) struct MarksLook {
    /// The numbering of the entries that `from`, the next one, is of.
    epoch: u64,
    from: u32,
    /// The drives looked at, by mount point; none of them for all there are.
    under: Vec<Vec<u8>>,
}

impl Default for MarksLook {
    fn default() -> Self {
        Self { epoch: u64::MAX, from: 0, under: Vec::new() }
    }
}

impl State {
    /// The extension of entry `id` when its contents can hold properties; a folder, a link or a
    /// removed entry has none.
    /// What the property reader does with entry `id`: its extension when the file may hold properties itself, an empty
    /// one when only a `.metadata.efu` gives it some (a text file, a folder), and `None` when there is nothing to read.
    pub(super) fn property_work(index: &Index, side: &Sidecars, id: u32) -> Option<Vec<u8>> {
        if let Some(ext) = Self::property_extension(index, id) {
            return Some(ext);
        }
        (side.covers(id) && index.flags(id) & (FLAG_DELETED | FLAG_SYMLINK) == 0).then(Vec::new)
    }

    pub(super) fn property_extension(index: &Index, id: u32) -> Option<Vec<u8>> {
        let flags = index.flags(id);
        if flags & (FLAG_DELETED | FLAG_DIR | FLAG_SYMLINK) != 0 || index.is_untouched(id) {
            return None;
        }
        let name = index.name(id);
        let dot = name.iter().rposition(|&c| c == b'.')?;
        let ext = name[dot + 1..].to_ascii_lowercase();
        is_candidate(&ext).then_some(ext)
    }

    /// Has every entry looked at for what the desktop gave it (`look_at_marks`).
    pub(super) fn look_for_marks(&self) {
        self.look_for_marks_under(Vec::new());
    }

    /// The same for the entries of these drives, or all for none, beside what is still to be looked at.
    pub(super) fn look_for_marks_under(&self, mut under: Vec<Vec<u8>>) {
        let mut look = lock(&self.marks_look);
        if let Some(due) = look.take() {
            if due.under.is_empty() || under.is_empty() {
                under.clear();
            } else {
                under.extend(due.under);
                under.sort_unstable();
                under.dedup();
            }
        }
        *look = Some(MarksLook { under, ..MarksLook::default() });
    }

    /// Looks at the metadata files of the index, without holding it.
    fn look_at_sidecars(&self) -> LookedAt {
        let paths: Vec<Vec<u8>> = {
            let live = self.read();
            if lock(&self.sidecars).version() == Some(self.batches.load(Ordering::Acquire)) {
                return LookedAt::default();
            }
            Sidecars::files(&live.index)
        };
        let mut files = HashMap::with_capacity(paths.len());
        let (mut held, limit) = (0, lock(&self.sidecars).limit());
        for path in paths {
            let stamp = SidecarFiles.stamp(&path);
            let news = stamp.is_some_and(|stamp| !lock(&self.sidecars).has_seen(&path, stamp));
            let metadata =
                news.then(|| if held > limit { Metadata::default() } else { SidecarFiles.metadata(&path) });
            held += metadata.as_ref().map_or(0, Metadata::heap_bytes);
            files.insert(path, (stamp, metadata));
        }
        LookedAt { files: files.into() }
    }

    /// Puts what the reader took from the queue back, by path since the entries have other numbers now.
    fn queue_again(&self, paths: &[Vec<u8>]) {
        let paths: Vec<&[u8]> = paths.iter().map(Vec::as_slice).collect();
        let mut live = self.write();
        let found = live.index.find_paths(&paths);
        live.props_queue.extend(found.into_iter().flatten());
    }

    /// The next entries of that look: those whose tags, rating or comment are not the ones of their record, with the
    /// stamp of what they have now. Asks the file system without holding any lock on the index.
    pub(super) fn look_at_marks(&self) -> Vec<(u32, Vec<u8>, u32)> {
        const ENTRIES: u32 = 16 * 1024;
        let Some(MarksLook { epoch, from, under }) = lock(&self.marks_look).take() else { return Vec::new() };
        let (now, from, end, paths) = {
            let live = self.read();
            let now = self.epoch.load(Ordering::Acquire);
            // From the first again when the entries were renumbered.
            let from = if now == epoch { from } else { 0 };
            let len = live.index.len() as u32;
            let to = from.saturating_add(ENTRIES).min(len);
            let mounts: Vec<&[u8]> = under.iter().map(Vec::as_slice).collect();
            let mounts: Vec<u32> = live.index.find_paths(&mounts).into_iter().flatten().collect();
            let inside = |id: u32| {
                under.is_empty()
                    || std::iter::successors(Some(id), |&at| live.index.parent(at))
                        .any(|at| mounts.contains(&at))
            };
            let paths: Vec<(u32, Vec<u8>)> = (from..to)
                .filter(|&id| Self::may_have_marks(&live.index, id) && inside(id))
                .map(|id| (id, live.index.path_bytes(id)))
                .filter(|(_, path)| path.len() < 4096) // the kernel answers for no other
                .collect();
            (now, from, to == len, paths)
        };
        let mut names = Vec::new();
        let stamped = paths.into_iter().map(|(id, path)| {
            let stamp = marks_of(&path, &mut names).stamp();
            (id, path, stamp)
        });
        let stamps: Vec<(u32, Vec<u8>, u32)> = stamped.collect();
        let live = self.read();
        // Renumbered meanwhile: what was seen says nothing.
        if self.epoch.load(Ordering::Acquire) != now {
            self.look_for_marks_under(under);
            return Vec::new();
        }
        let mut look = lock(&self.marks_look);
        if look.is_none() && !end {
            *look = Some(MarksLook { epoch: now, from: from.saturating_add(ENTRIES), under });
        }
        drop(look);
        let store = self.props_for(&live.index, now);
        stamps.into_iter().filter(|&(id, _, stamp)| store.marks(id) != stamp).collect()
    }

    /// Whether the disk may be asked what the desktop gave the entry: not for one that only a file list names, nor for a
    /// folder that something is mounted on whose server may not answer.
    pub(super) fn may_have_marks(index: &Index, id: u32) -> bool {
        index.flags(id) & (FLAG_DELETED | FLAG_SYMLINK) == 0 && !index.is_away(id)
    }

    /// One pass of the property reader: finds media files without up-to-date properties, reads a batch of them, and
    /// records what was found. Returns whether there may be more. Every entry is looked at once after the index was
    /// made or its entries were renumbered, and after that only what the watch says changed.
    pub(super) fn read_properties(&self) -> bool {
        const BATCH: usize = 256;
        /// Of the queue at a time: the files of each are asked for.
        const QUEUED: usize = 2048;
        // Before what is new is looked at: it may be known from another place.
        self.follow_moves();
        // What the desktop gave the entries looked at in this pass, and the entries where that is news.
        let looked_at = self.epoch.load(Ordering::Acquire);
        let news = self.look_at_marks();
        let mut stamps: HashMap<u32, u32> = news.iter().map(|&(id, _, stamp)| (id, stamp)).collect();
        // The paths of all that is dealt with here, should the entries be renumbered before it is done.
        let mut taken: Vec<Vec<u8>> = news.into_iter().map(|(_, path, _)| path).collect();
        let (mut queued, later, paths, taken_at) = {
            let mut live = self.write();
            if self.epoch.load(Ordering::Acquire) != looked_at {
                drop(live);
                self.queue_again(&taken);
                return true;
            }
            let mut queued = std::mem::take(&mut live.props_queue);
            queued.sort_unstable();
            queued.dedup();
            let later = queued.split_off(queued.len().min(QUEUED));
            live.props_queue.clone_from(&later);
            let there = queued.iter().filter(|&&id| (id as usize) < live.index.len());
            taken.extend(there.map(|&id| live.index.path_bytes(id)));
            let paths: Vec<(u32, Vec<u8>)> = queued
                .iter()
                .filter(|&&id| (id as usize) < live.index.len() && Self::may_have_marks(&live.index, id))
                .map(|&id| (id, live.index.path_bytes(id)))
                .collect();
            (queued, !later.is_empty(), paths, self.epoch.load(Ordering::Acquire))
        };
        queued.extend(stamps.keys());
        let mut names = Vec::new();
        stamps.extend(paths.into_iter().map(|(id, path)| (id, marks_of(&path, &mut names).stamp())));
        queued.sort_unstable();
        queued.dedup();
        // The metadata files: what a new, changed or removed one names has its properties read again.
        let sidecar_files = self.look_at_sidecars();
        {
            let live = self.read();
            let epoch = self.epoch.load(Ordering::Acquire);
            let version = self.batches.load(Ordering::Acquire);
            let mut sidecars = lock(&self.sidecars);
            let is_metadata = |&id: &u32| {
                (id as usize) < live.index.len()
                    && live.index.name(id) == everywhere_core::props::metadata::FILE_NAME.as_bytes()
            };
            let look = !sidecars.is_empty()
                || self.props_looked.load(Ordering::Acquire) != epoch
                || queued.iter().any(is_metadata);
            let stale =
                if look { sidecars.refresh(&live.index, version, &sidecar_files) } else { Vec::new() };
            drop(sidecars);
            if !stale.is_empty() {
                drop(self.props_for(&live.index, epoch));
                let mut store = self.props.write().unwrap_or_else(|e| e.into_inner());
                let store = Arc::make_mut(&mut store);
                for &id in &stale {
                    store.forget(id);
                }
                queued.extend(stale);
                queued.sort_unstable();
                queued.dedup();
                self.props_dirty.store(true, Ordering::Release);
            }
        }
        // Look for work with the index locked, but do the reading without any lock.
        let (epoch, work, mut leftover) = {
            let live = self.read();
            let epoch = self.epoch.load(Ordering::Acquire);
            if epoch != taken_at {
                drop(live);
                self.queue_again(&taken);
                return true; // entries were renumbered meanwhile; look again
            }
            let index = &live.index;
            let props = self.props_for(index, epoch);
            let side = lock(&self.sidecars);
            let mut work = Vec::new();
            let mut from_queue = Vec::new();
            let mut leftover = Vec::new();
            // An entry the settings keep out: what an earlier look recorded of it (it grew, or was moved) is emptied.
            let mut emptied = Vec::new();
            let mut unwanted = |id: u32| {
                let out = !self.prop_rules.wants(index, id);
                if out && props.get(id).is_some_and(|p| !p.is_empty()) {
                    emptied.push(id);
                }
                out
            };
            for (n, id) in queued.iter().copied().enumerate() {
                if work.len() == BATCH {
                    leftover.extend_from_slice(&queued[n..]);
                    break;
                }
                if (id as usize) >= index.len() {
                    continue;
                }
                let marked =
                    stamps.get(&id).is_some_and(|&stamp| stamp != props.marks(id)) && props.takes(index, id);
                let ext = match Self::property_work(index, &side, id) {
                    Some(ext) => ext,
                    None if marked && Self::may_have_marks(index, id) => Vec::new(),
                    None => continue,
                };
                if unwanted(id) {
                    continue;
                }
                if marked || props.is_stale(index, id) {
                    work.push(Work::of(index, id, ext));
                    from_queue.push(id);
                }
            }
            // Then every entry, once for each numbering of them.
            if work.len() < BATCH && self.props_looked.load(Ordering::Acquire) != epoch {
                for id in 0..index.len() as u32 {
                    if from_queue.binary_search(&id).is_ok() {
                        continue;
                    }
                    let Some(ext) = Self::property_work(index, &side, id) else { continue };
                    if unwanted(id) || !props.is_stale(index, id) {
                        continue;
                    }
                    work.push(Work::of(index, id, ext));
                    if work.len() == BATCH {
                        break;
                    }
                }
                if work.len() < BATCH {
                    self.props_looked.store(epoch, Ordering::Release);
                }
            }
            drop((props, side));
            if !emptied.is_empty() {
                let mut store = self.props.write().unwrap_or_else(|e| e.into_inner());
                let store = Arc::make_mut(&mut store);
                for id in emptied {
                    let (size, mtime) = (index.size(id), index.content_date(id));
                    store.insert(index, id, Props { size, mtime, ..Props::default() });
                }
                self.props_dirty.store(true, Ordering::Release);
            }
            (epoch, work, leftover)
        };
        if !leftover.is_empty() {
            let mut live = self.write();
            leftover.extend(std::mem::take(&mut live.props_queue));
            live.props_queue = leftover;
        }
        // A full batch may have left entries, queued or not yet looked at.
        let more = work.len() == BATCH || later || lock(&self.marks_look).is_some();
        if work.is_empty() {
            return more;
        }
        let mut found = Vec::with_capacity(work.len());
        let ejectable = lock(&self.later_mounts).clone();
        let mut reading = Duration::ZERO;
        for (n, work) in work.into_iter().enumerate() {
            let started = Instant::now();
            let Some(read) = work.read(&mut names) else { continue };
            found.push(read);
            let path = work.path;
            // A drive cannot be unmounted while a file of it is open. One that may be is left alone most of the time, or a
            // stick full of pictures could not be ejected until all of them were read.
            if ejectable
                .iter()
                .any(|mount| path.strip_prefix(&mount[..]).is_some_and(|rest| rest.starts_with(b"/")))
            {
                reading += started.elapsed();
                if reading >= Duration::from_millis(20) {
                    std::thread::sleep((reading * 4).min(Duration::from_secs(1)));
                    reading = Duration::ZERO;
                }
            }
            if n % 16 == 15 {
                std::thread::sleep(Duration::from_millis(5)); // reading is not urgent
            }
        }
        let live = self.read();
        if self.epoch.load(Ordering::Acquire) != epoch {
            drop(live);
            self.queue_again(&taken);
            return true; // entries were renumbered while reading; look again
        }
        self.keep_properties(&live.index, found);
        more
    }

    /// Records what was read of entries of `index`, the live one.
    fn keep_properties(&self, index: &Index, found: Vec<(u32, Props, u32)>) {
        let mut store = self.props.write().unwrap_or_else(|e| e.into_inner());
        let store = Arc::make_mut(&mut store);
        let side = lock(&self.sidecars);
        for (id, mut props, marks) in found {
            // The entry may have changed again while it was being read.
            if (id as usize) < index.len()
                && index.size(id) == props.size
                && index.content_date(id) == props.mtime
            {
                side.overlay(index, id, &mut props);
                let props = self.prop_rules.trim(props, index.is_dir(id));
                store.insert_marked(index, id, props, marks);
            }
        }
        for owner in store.full() {
            if lock(&self.props_full).insert(owner) {
                eprintln!(
                    "everywhered: the properties of the files of user {owner} take all the memory one account has for them; the rest of them are not searched by properties"
                );
            }
        }
        self.props_dirty.store(true, Ordering::Release);
    }

    /// Gives what was read of files to the places they have since a folder above them was moved, so they are not read
    /// again. Not where metadata files give values by the folder: there they are.
    fn follow_moves(&self) {
        if lock(&self.props_moved).1.is_empty() {
            return;
        }
        let live = self.read();
        let epoch = self.epoch.load(Ordering::Acquire);
        let (of, moves) = std::mem::take(&mut *lock(&self.props_moved));
        if of != epoch || !live.index.metadata_files().is_empty() {
            return;
        }
        drop(self.props_for(&live.index, epoch));
        let mut store = self.props.write().unwrap_or_else(|e| e.into_inner());
        if !lock(&self.sidecars).is_empty() {
            return;
        }
        let store = Arc::make_mut(&mut store);
        store.follow(&live.index);
        if store.follow_moves(&live.index, &moves, |_, _| true) > 0 {
            self.props_dirty.store(true, Ordering::Release);
        }
    }

    /// Reads the properties a search asks about of files that the caller may read and that are not read yet: the property
    /// reader may come to them only in hours. Nothing is held while files are read. Takes no longer than a search may
    /// read files; what was read until then is kept, and the search finds that much.
    pub(super) fn read_properties_for(
        &self,
        request: &Request,
        caller: &Caller,
        held: Option<&Held>,
        limits: &Limits,
        ctl: &Arc<Ctl>,
    ) {
        /// Read side by side, and kept together.
        const PART: usize = 256;
        let Request::Search { query, flags, sort, utc_offset, match_options, .. } = request else { return };
        let key = (query.clone(), flags & !(FRESH | KEEP_SELECTION), *sort, *utc_offset, *match_options);
        // More rows of the list there is.
        if flags & FRESH == 0
            && held.is_some_and(|h| h.key == key && h.epoch == self.epoch.load(Ordering::Acquire))
            || self.drives_left().is_some()
            || !Index::asks_properties(query, &options_of(&key, limits))
        {
            return;
        }
        let started = Instant::now();
        let over = || ctl.cancel.load(Ordering::Acquire) || started.elapsed() > limits.time;
        // Those of `ids` (all that can match without them) that are to be read.
        let unread = |index: &Index, epoch: u64, ids: &mut Vec<u32>| {
            let props = self.props_for(index, epoch);
            let side = lock(&self.sidecars);
            ids.retain(|&id| {
                Self::property_work(index, &side, id).is_some()
                    && props.is_stale(index, id)
                    && self.prop_rules.wants(index, id)
                    && index.can_read_props(id, caller.0, &caller.1)
            });
        };
        let (epoch, mut ids) = {
            // As `answer_once`: changes do not wait for it.
            let live = self.read();
            let version = self.batches.load(Ordering::Acquire);
            let epoch = self.epoch.load(Ordering::Acquire);
            let lent = self.lend(&live.index, epoch);
            let live = lent.is_none().then_some(live);
            let index: &Index = match (&lent, &live) {
                (Some(lent), _) => &lent.index,
                (None, Some(live)) => &live.index,
                (None, None) => unreachable!("one of them holds the index"),
            };
            let opts = QueryOptions {
                caller: Some(caller.clone()),
                visible: Some(self.visibility(caller, index, version)),
                folder_totals: Some(self.totals_for(caller, index, version)),
                runs: Some(self.runs_for(caller, index, version)),
                stop: Some(Arc::clone(&ctl.cancel)),
                ..options_of(&key, limits)
            };
            // (A mistake in the search is told by the search.)
            let Ok(Some(mut ids)) = index.property_candidates(query, &opts) else { return };
            let visible = self.visibility(caller, index, version);
            ids.retain(|&id| index.is_visible(&visible, id));
            drop((live, lent));
            let live = self.read();
            if self.epoch.load(Ordering::Acquire) != epoch {
                return;
            }
            unread(&live.index, epoch, &mut ids);
            (epoch, ids)
        };
        if ids.is_empty() {
            return;
        }
        self.follow_moves();
        ctl.enter(PHASE_QUERYING, ids.len() as u64);
        while !ids.is_empty() && !over() {
            let mut part = ids.split_off(ids.len().saturating_sub(PART));
            let asked = part.len() as u64;
            let work: Vec<Work> = {
                let live = self.read();
                // After that the numbers mean other entries.
                if self.epoch.load(Ordering::Acquire) != epoch {
                    return;
                }
                unread(&live.index, epoch, &mut part);
                let side = lock(&self.sidecars);
                let work =
                    |&id: &u32| Some(Work::of(&live.index, id, Self::property_work(&live.index, &side, id)?));
                part.iter().filter_map(work).collect()
            };
            let found: Vec<_> = work
                .par_iter()
                .filter_map(|work| if over() { None } else { work.read(&mut Vec::new()) })
                .collect();
            ctl.done.fetch_add(asked, Ordering::Relaxed);
            let live = self.read();
            if self.epoch.load(Ordering::Acquire) != epoch {
                return;
            }
            if !found.is_empty() {
                self.keep_properties(&live.index, found);
                self.props_asked.fetch_add(1, Ordering::AcqRel);
            }
        }
        ctl.enter(PHASE_QUERYING, 0);
    }
}
