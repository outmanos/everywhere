//! The Index Journal, and which entries each batch of changes touched.

use super::*;

/// Persistent index journal, bounded by both serialized bytes and entry count.
/// What live changes did to the entries, by the `batches` count after each batch, so that `Request::Update` can tell
/// which rows of a held list to send again. Bounded: an update reaching past what is kept is refused.
#[derive(Default)]
pub(super) struct ChangeLog {
    pub(super) batches: std::collections::VecDeque<(u64, Changed)>,
    pub(super) ids: usize,
    /// Batches up to this one are no longer kept.
    pub(super) floor: u64,
}

/// The entries some batches changed; those they added are known by their numbers.
#[derive(Default, Clone)]
pub(super) struct Changed {
    pub(super) modified: Vec<u32>,
    pub(super) removed: Vec<u32>,
}

impl ChangeLog {
    pub(super) const MAX_BATCHES: usize = 4096;
    pub(super) const MAX_IDS: usize = 1 << 20;

    pub(super) fn add(&mut self, batch: u64, changed: Changed) {
        self.ids += changed.modified.len() + changed.removed.len();
        self.batches.push_back((batch, changed));
        while self.batches.len() > Self::MAX_BATCHES || self.ids > Self::MAX_IDS {
            let Some((gone, changed)) = self.batches.pop_front() else { break };
            self.ids -= changed.modified.len() + changed.removed.len();
            self.floor = gone;
        }
    }

    /// What changed after batch `since`, or `None` when that is no longer known.
    pub(super) fn since(&self, since: u64) -> Option<Changed> {
        if since < self.floor {
            return None;
        }
        let mut all = Changed::default();
        for (_, changed) in self.batches.iter().rev().take_while(|(batch, _)| *batch > since) {
            all.modified.extend_from_slice(&changed.modified);
            all.removed.extend_from_slice(&changed.removed);
        }
        for ids in [&mut all.modified, &mut all.removed] {
            ids.sort_unstable();
            ids.dedup();
        }
        Some(all)
    }
}

pub(super) struct Journal {
    pub(super) next: u64,
    pub(super) entries: std::collections::VecDeque<JournalEntry>,
    pub(super) bytes: usize,
    pub(super) max_bytes: usize,
    /// `journal = no`: nothing is added, and asking for it says so.
    pub(super) off: bool,
    pub(super) dirty: bool,
}

impl Default for Journal {
    fn default() -> Self {
        Self { next: 0, entries: Default::default(), bytes: 0, max_bytes: 64 << 20, off: false, dirty: false }
    }
}

impl Journal {
    pub(super) const KEEP: usize = 100_000;
    /// The saved journal under the settings: the oldest entries past the largest size go, and with the journal off
    /// all of them do, with the file.
    pub(super) fn under(mut self, settings: &FieldSettings, file: &Path) -> Self {
        if settings.no_journal {
            match std::fs::remove_file(file) {
                Ok(()) => eprintln!("everywhered: the index journal is off: its file is removed"),
                Err(error) if error.kind() == io::ErrorKind::NotFound => {}
                Err(error) => eprintln!("everywhered: could not remove the index journal: {error}"),
            }
            return Self { off: true, ..Self::default() };
        }
        self.max_bytes = settings.journal_max.unwrap_or(self.max_bytes);
        while self.bytes > self.max_bytes {
            let Some(gone) = self.entries.pop_front() else { break };
            self.bytes -= 21 + gone.path.len() + gone.old.len();
            self.dirty = true;
        }
        self
    }
    pub(super) fn add(&mut self, action: u8, path: &[u8]) {
        self.add_move(action, path, b"");
    }
    /// An entry with where the item was before: `old` is empty except for renames and moves.
    pub(super) fn add_move(&mut self, action: u8, path: &[u8], old: &[u8]) {
        let size = 21 + path.len() + old.len();
        if self.off || size > self.max_bytes || path.len() > 4096 || old.len() > 4096 {
            return;
        }
        self.next = self.next.saturating_add(1);
        while self.entries.len() >= Self::KEEP || self.bytes + size > self.max_bytes {
            if let Some(gone) = self.entries.pop_front() {
                self.bytes -= 21 + gone.path.len() + gone.old.len();
            } else {
                break;
            }
        }
        self.entries.push_back(JournalEntry {
            id: self.next,
            time: now_filetime(),
            action,
            path: path.to_vec(),
            old: old.to_vec(),
        });
        self.bytes += size;
        self.dirty = true;
    }
    /// Entries looked at without letting go of the journal, which live changes wait for.
    pub(super) const AT_ONCE: usize = 4096;
    /// Puts those of the `AT_ONCE` entries before `before` (newest first) into `out` that are newer than `after`, of
    /// `action` and have `wanted`, in lower case, in their path. Where to go on, or `None` when that was all.
    pub(super) fn look(
        &self,
        before: u64,
        after: u64,
        action: u8,
        wanted: &str,
        out: &mut Vec<JournalEntry>,
    ) -> Option<u64> {
        let has = |path: &[u8]| {
            if path.is_ascii() {
                let mut places = path.windows(wanted.len().max(1));
                return wanted.is_empty() || places.any(|part| part.eq_ignore_ascii_case(wanted.as_bytes()));
            }
            String::from_utf8_lossy(path).to_lowercase().contains(wanted)
        };
        let from = self.entries.partition_point(|e| e.id <= after);
        let to = self.entries.partition_point(|e| e.id < before).max(from);
        let here = to.saturating_sub(Self::AT_ONCE).max(from);
        let some = self.entries.range(here..to).rev();
        out.extend(some.filter(|e| (action == 0 || e.action == action) && has(&e.path)).cloned());
        (here > from).then(|| self.entries[here].id)
    }
    pub(super) fn save(&mut self, path: &Path) -> io::Result<()> {
        if !self.dirty {
            return Ok(());
        }
        savefile::save(path, |out| {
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
        })?;
        self.dirty = false;
        Ok(())
    }
    pub(super) fn load(path: &Path) -> io::Result<Self> {
        let bad = || io::Error::new(io::ErrorKind::InvalidData, "damaged index journal");
        // Version 2 adds each entry's old path (and its 4-byte length) to version 1's layout.
        // The largest `journal-max-size` there is, whatever is set now: `under` cuts it to that.
        const MOST: usize = (1 << 30) + 20 + 4 * Journal::KEEP;
        let data = savefile::load(path, MOST as u64)?;
        let mut rest = data.as_slice();
        let mut take = |n: usize| -> io::Result<&[u8]> {
            if n > rest.len() {
                return Err(bad());
            }
            let (a, b) = rest.split_at(n);
            rest = b;
            Ok(a)
        };
        let with_old = match take(8)? {
            b"EVWHJR01" => false,
            b"EVWHJR02" => true,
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
            let kinds: &[u8] = if with_old {
                &[JOURNAL_CREATED, JOURNAL_MODIFIED, JOURNAL_DELETED, JOURNAL_RENAMED, JOURNAL_MOVED]
            } else {
                &[JOURNAL_CREATED, JOURNAL_MODIFIED, JOURNAL_DELETED]
            };
            if len > 4096 || id <= previous || id > next || time < 0 || !kinds.contains(&action) {
                return Err(bad());
            }
            let path = take(len)?.to_vec();
            let old = if with_old {
                let old_len = u32::from_le_bytes(take(4)?.try_into().map_err(|_| bad())?) as usize;
                if old_len > 4096 {
                    return Err(bad());
                }
                take(old_len)?.to_vec()
            } else {
                Vec::new()
            };
            // A rename or move says where it came from; nothing else does.
            let is_move = [JOURNAL_RENAMED, JOURNAL_MOVED].contains(&action);
            if path.contains(&0) || old.contains(&0) || old.is_empty() == is_move {
                return Err(bad());
            }
            journal.bytes += 21 + len + old.len();
            journal.entries.push_back(JournalEntry { id, time, action, path, old });
            previous = id;
        }
        if !rest.is_empty() {
            return Err(bad());
        }
        Ok(journal)
    }
}

/// The directories in a batch of changes, whose access control list must be read again.
#[cfg(target_os = "linux")]
/// The renames and moves of one batch that the batch's changes show both ends of: a removal of the old path and an
/// upsert of the new one.
pub(super) struct JournalMoves<'a> {
    /// New path -> old path.
    pub(super) to_old: HashMap<&'a [u8], &'a [u8]>,
    pub(super) olds: HashSet<&'a [u8]>,
    /// New paths of folders among them: what is inside came along and is not journaled item by item.
    pub(super) folders: Vec<&'a [u8]>,
}

impl JournalMoves<'_> {
    pub(super) fn inside_moved_folder(&self, path: &[u8]) -> bool {
        self.folders.iter().any(|f| path.len() > f.len() && path.starts_with(f) && path[f.len()] == b'/')
    }
}

pub(super) fn journal_moves<'a>(changes: &'a [Change], moves: &'a [(Vec<u8>, Vec<u8>)]) -> JournalMoves<'a> {
    // A chain in one batch (a to b, then b to c) is one move, a to c.
    let mut chains: Vec<(&[u8], &[u8])> = Vec::new();
    for (old, new) in moves {
        match chains.iter_mut().find(|(_, to)| *to == old.as_slice()) {
            Some(chain) => chain.1 = new,
            None => chains.push((old, new)),
        }
    }
    let removed: HashSet<&[u8]> = changes
        .iter()
        .filter_map(|c| match c {
            Change::Remove { path } => Some(path.as_slice()),
            Change::Upsert { .. } | Change::Dates { .. } => None,
        })
        .collect();
    let ends: HashSet<&[u8]> = chains.iter().map(|&(_, new)| new).collect();
    let upserted: HashMap<&[u8], u8> = changes
        .iter()
        .filter_map(|c| match c {
            Change::Upsert { path, flags, .. } if ends.contains(path.as_slice()) => {
                Some((path.as_slice(), *flags))
            }
            Change::Upsert { .. } | Change::Remove { .. } | Change::Dates { .. } => None,
        })
        .collect();
    let mut out = JournalMoves { to_old: HashMap::new(), olds: HashSet::new(), folders: Vec::new() };
    for (old, new) in chains {
        if old == new || !removed.contains(old) {
            continue;
        }
        let Some(&flags) = upserted.get(new) else { continue };
        out.to_old.insert(new, old);
        out.olds.insert(old);
        if flags & everywhere_core::FLAG_DIR != 0 {
            out.folders.push(new);
        }
    }
    out
}

/// The path and every folder it is in.
pub(super) fn path_and_folders(path: &[u8]) -> impl Iterator<Item = &[u8]> {
    std::iter::successors(Some(path), |p| p.iter().rposition(|&c| c == b'/').map(|cut| &p[..cut]))
}

/// Renamed when it stayed in its folder, moved when it went to another.
pub(super) fn move_action(old: &[u8], new: &[u8]) -> u8 {
    let parent = |p: &[u8]| p.iter().rposition(|&b| b == b'/').unwrap_or(0);
    if old[..parent(old)] == new[..parent(new)] { JOURNAL_RENAMED } else { JOURNAL_MOVED }
}

pub(super) fn changed_entries(changes: &[Change]) -> Vec<&[u8]> {
    // Every entry added or changed, folders and files: a file's list gates its properties and contents too.
    changes
        .iter()
        .filter_map(|change| match change {
            Change::Upsert { path, .. } => Some(path.as_slice()),
            Change::Remove { .. } | Change::Dates { .. } => None,
        })
        .collect()
}
