//! Live changes to the index, and the exchange of the index for one just made.

use super::*;

/// What the paths of entries looked for in the next index may take together: one can have tens of thousands of bytes.
const MOST_PATH_BYTES: usize = 128 << 20;

/// The entries `ids` of `old` in `new`, by their paths, or `None` when those take more than `most` bytes.
pub(super) fn found_again(old: &Index, new: &Index, ids: &[u32], most: usize) -> Option<Vec<u32>> {
    let mut held = 0;
    let mut paths = Vec::with_capacity(ids.len());
    for &id in ids {
        let path = old.path_bytes(id);
        held += path.len();
        if held > most {
            return None;
        }
        paths.push(path);
    }
    let paths: Vec<&[u8]> = paths.iter().map(Vec::as_slice).collect();
    Some(new.find_paths(&paths).into_iter().flatten().collect())
}

impl State {
    /// Applies a batch of changes from the kernel's events.
    #[cfg(test)]
    pub(super) fn apply(&self, changes: &[Change]) {
        self.apply_moves(changes, &[]);
    }

    /// `apply`, told which removals and upserts are the two ends of a rename or move, (old, new) in the order they
    /// happened, so the Index Journal lists each once with where it was.
    pub(super) fn apply_moves(&self, changes: &[Change], moves: &[(Vec<u8>, Vec<u8>)]) {
        if self.fields.file_lists.iter().any(|list| {
            changes.iter().any(|c| {
                let (Change::Upsert { path, .. } | Change::Remove { path } | Change::Dates { path, .. }) = c;
                indexlists::concerns(list, path)
            })
        }) && let Some(look) = lock(&self.look_at_lists).as_ref()
        {
            let _ = look.send(());
        }
        let mut live = self.write();
        // What is excluded never gets in, and is not replayed onto a rescan either.
        let kept = self.excludes.filter_changes(changes);
        if kept.is_empty() {
            return;
        }
        let old_len = live.index.len();
        let mut sort_changed = Vec::new();
        {
            // A change to a path the index has is a modification, to one it lacks a creation.
            let upserts: Vec<&[u8]> = kept
                .iter()
                .filter_map(|c| match c {
                    Change::Upsert { path, .. } => Some(path.as_slice()),
                    Change::Remove { .. } | Change::Dates { .. } => None,
                })
                .collect();
            let known = live.index.find_paths(&upserts);
            sort_changed.extend(known.iter().flatten().copied());
            let mut known = known.into_iter();
            let paired = journal_moves(&kept, moves);
            let mut journal = lock(&self.journal);
            // A folder taken away and made again in one batch: the new one and what is in it were not there before.
            let mut taken: HashSet<&[u8]> = HashSet::new();
            for change in &kept {
                match change {
                    Change::Upsert { path, .. } => {
                        let was_known = known.next().flatten().is_some()
                            && (taken.is_empty()
                                || !path_and_folders(path).any(|folder| taken.contains(folder)));
                        if let Some(&old) = paired.to_old.get(path.as_slice()) {
                            journal.add_move(move_action(old, path), path, old);
                        } else if paired.inside_moved_folder(path) {
                            // Came along with its folder, which has its own entry.
                        } else {
                            journal.add(if was_known { JOURNAL_MODIFIED } else { JOURNAL_CREATED }, path);
                        }
                    }
                    Change::Remove { path } => {
                        taken.insert(path);
                        if !paired.olds.contains(path.as_slice()) {
                            journal.add(JOURNAL_DELETED, path);
                        }
                    }
                    Change::Dates { .. } => {}
                }
            }
        }
        // Folders with a new date: sorted again, but with nothing in them to read.
        let dated: Vec<&[u8]> = kept
            .iter()
            .filter_map(|c| match c {
                Change::Dates { path, .. } => Some(path.as_slice()),
                _ => None,
            })
            .collect();
        let dated = live.index.find_paths(&dated);
        let removed: Vec<&[u8]> = kept
            .iter()
            .filter_map(|c| match c {
                Change::Remove { path } => Some(path.as_slice()),
                _ => None,
            })
            .collect();
        let mut removed: Vec<u32> = live.index.find_paths(&removed).into_iter().flatten().collect();
        let (mut next, _) = live.own_index().apply_noting_recent(&kept, !self.fields.no_recent);
        #[cfg(target_os = "linux")]
        {
            // An entry whose access control list changed must not keep the old answer.
            let dirs = changed_entries(&kept);
            if !dirs.is_empty() {
                next.refresh_acls(&dirs);
            }
        }
        live.index = Arc::new(next);
        // What was read of files goes along with a folder that was moved (`follow_moves`).
        if !moves.is_empty() {
            let epoch = self.epoch.load(Ordering::Acquire);
            let mut moved = lock(&self.props_moved);
            if moved.0 != epoch {
                *moved = (epoch, Vec::new());
            }
            let new: Vec<&[u8]> = moves.iter().map(|(_, new)| new.as_slice()).collect();
            let folder = || live.index.find_paths(&new).into_iter().flatten().any(|id| live.index.is_dir(id));
            if moved.1.len() + moves.len() > PROPS_QUEUE_MAX {
                moved.1.clear();
            } else if !moved.1.is_empty() || folder() {
                moved.1.extend_from_slice(moves);
            }
        }
        // What the watch just added or changed goes to the property reader: a media file has its own properties read,
        // and any other may be a metadata file or be named by one.
        if live.props_queue.len() + sort_changed.len() + (live.index.len() - old_len) <= PROPS_QUEUE_MAX {
            live.props_queue.extend_from_slice(&sort_changed);
            let added = old_len as u32..live.index.len() as u32;
            live.props_queue.extend(added);
        } else {
            // Too many to list: every entry is looked at once instead.
            live.props_queue.clear();
            self.props_looked.store(u64::MAX, Ordering::Release);
            self.look_for_marks();
        }
        if live.index.len() > old_len {
            // New entries are appended with numbers past the order; a name-sorted search merges
            // them in when it needs the order.
            let mut order = self.name_order.write().unwrap_or_else(|error| error.into_inner());
            order.pending.extend(old_len as u32..live.index.len() as u32);
        }
        sort_changed.extend(dated.into_iter().flatten());
        lock(&self.sort_orders).update(&live.index, self.epoch.load(Ordering::Acquire), &sort_changed);
        for (_, log) in &mut live.recording {
            #[cfg(target_os = "linux")]
            everywhere_core::live::record(log, &kept);
            #[cfg(not(target_os = "linux"))]
            log.extend_from_slice(&kept);
        }
        // A file in the place of a folder, or the other way round, is a new entry, and the old one is gone.
        removed.extend(sort_changed.iter().filter(|&&id| live.index.is_deleted(id)));
        // (An entry added by this same batch may be gone again as well.)
        let added = old_len as u32..live.index.len() as u32;
        let gone = removed.iter().copied().chain(added.filter(|&id| live.index.is_deleted(id)));
        let folders: Vec<u32> = gone.filter(|&id| live.index.is_dir(id)).collect();
        removed.extend(live.index.removed_with(&folders));
        let batch = self.batches.fetch_add(1, Ordering::Release) + 1;
        lock(&self.changes).add(batch, Changed { modified: sort_changed, removed });
    }

    /// Writes what the service's memory holds to the log.
    pub(super) fn log_memory(&self, when: &str) {
        let mb = |bytes: usize| bytes as f64 / 1048576.0;
        let index = self.read().index.heap_bytes();
        let (props, records) = {
            let props = self.props.read().unwrap_or_else(|e| e.into_inner());
            (props.heap_bytes(), props.held())
        };
        let names = self.name_order.read().unwrap_or_else(|e| e.into_inner()).order.heap_bytes();
        let orders = lock(&self.sort_orders).bytes();
        // With what each entry takes beside its path.
        let journal = {
            let journal = lock(&self.journal);
            journal.bytes + journal.entries.len() * size_of::<JournalEntry>()
        };
        let answers = { lock(&self.content).found.capacity() * size_of::<(FoundKey, (u64, i64, bool))>() };
        // What the caller may see and the sizes of folders, a byte and a number an entry: a list has the same ones for
        // as long as nothing changes.
        let lists = self.accounts.bytes();
        let seen = lock(&self.visibility).len() + 8 * lock(&self.totals).len();
        let callers = seen * self.read().index.len();
        let resident = everywhere_sys::resident_bytes()
            .map(|bytes| format!("; {:.0} MB resident", mb(bytes)))
            .unwrap_or_default();
        let from_system = everywhere_sys::allocated_bytes()
            .map(|used| format!("; {:.0} MB in use", mb(used)))
            .unwrap_or_default();
        eprintln!(
            "everywhered: memory {when}: index {:.0} MB, name order {:.0} MB, other orders {:.0} MB, properties \
             {:.0} MB ({records} records), journal {:.0} MB, lists of \
             connections {:.0} MB, for each account {:.0} MB, answers about contents {:.0} MB\
             {from_system}{resident}",
            mb(index),
            mb(names),
            mb(orders),
            mb(props),
            mb(journal),
            mb(lists),
            mb(callers),
            mb(answers)
        );
    }

    /// Begins to keep what is applied to the live index, for one that will take its place.
    pub(super) fn record(&self) -> u64 {
        let recorder = self.recorders.fetch_add(1, Ordering::Relaxed);
        self.write().recording.push((recorder, Vec::new()));
        recorder
    }

    pub(super) fn stop_recording(&self, recorder: u64) {
        self.write().recording.retain(|(n, _)| *n != recorder);
    }

    /// `index` with `log` applied to it, as the watch's changes are.
    pub(super) fn replay(&self, index: Index, log: &[Change]) -> (Index, everywhere_core::ApplyStats) {
        #[cfg_attr(not(target_os = "linux"), allow(unused_mut))]
        let (mut index, stats) = index.apply_noting_recent(log, !self.fields.no_recent);
        #[cfg(target_os = "linux")]
        {
            let dirs = changed_entries(log);
            if !dirs.is_empty() {
                index.refresh_acls(&dirs);
            }
        }
        (index, stats)
    }

    /// What changed under the other names of the files in `linked`, and those of which not all names could be asked about.
    ///
    /// The names are looked for in the index, but one that is being read to take its place may have names this one lacks (a
    /// drive that was just mounted), read before the change: those files are looked for again when it is there.
    #[cfg(target_os = "linux")]
    pub(super) fn changed_by_other_names(
        &self,
        linked: Vec<Linked>,
        moves: &[(Vec<u8>, Vec<u8>)],
    ) -> (Vec<Change>, Vec<Linked>) {
        /// How many bytes of paths, and files, are kept until then.
        const MOST: (usize, usize) = (16 << 20, 50_000);
        let mut later = lock(&self.linked_later);
        if linked.is_empty() && later.is_empty() {
            return Default::default();
        }
        let (index, first, last) = {
            let live = self.read();
            let reads = || live.recording.iter().map(|(n, _)| *n);
            (Arc::clone(&live.index), reads().min(), reads().max())
        };
        // Those noted while reads went on of which none does any more.
        let (ready, waiting): (Vec<_>, Vec<_>) = std::mem::take(&mut *later)
            .into_iter()
            .partition(|(read, _)| first.is_none_or(|first| first > *read));
        *later = waiting;
        let ready: Vec<Linked> = ready.into_iter().map(|(_, file)| file).collect();
        let mut lost = Vec::new();
        if let Some(last) = last {
            let mut bytes: usize = later.iter().map(|(_, file)| file.path.len()).sum();
            for file in &linked {
                bytes += file.path.len();
                if bytes > MOST.0 || later.len() >= MOST.1 {
                    lost.push(file.clone());
                } else {
                    later.push((last, file.clone()));
                }
            }
        }
        drop(later);
        let mut changes = Vec::new();
        for (files, moves) in [(ready, &[][..]), (linked, moves)] {
            let (more, short) = everywhere_core::live::other_names(&index, &files, moves);
            changes.extend(more);
            if short {
                lost.extend(files);
            }
        }
        (changes, lost)
    }

    /// The changes that make the folders of `misspelled` what they are on a disk that ignores case.
    #[cfg(target_os = "linux")]
    pub(super) fn spelled_right(&self, index: &Index, misspelled: &[Change]) -> Vec<Change> {
        let mountinfo = std::fs::read_to_string("/proc/self/mountinfo").unwrap_or_default();
        let mounts = parse_mountinfo(&mountinfo).into_iter().map(|m| m.mount_point).collect();
        let wanted = |change: &Change| !self.excludes.filter_changes(std::slice::from_ref(change)).is_empty();
        everywhere_core::live::recheck_folders(index, misspelled, index.away(), &mounts, wanted).0
    }

    /// Puts right what a volume read while it changed may have wrong in the folders that changed.
    #[cfg_attr(not(target_os = "linux"), allow(unused_mut, unused_variables))]
    pub(super) fn rechecked(&self, mut index: Index, log: &[Change], mountinfo: &str) -> Index {
        #[cfg(target_os = "linux")]
        {
            index.keep_children();
            let away = index.away().clone();
            let mounts = parse_mountinfo(mountinfo).into_iter().map(|m| m.mount_point).collect();
            let wanted =
                |change: &Change| !self.excludes.filter_changes(std::slice::from_ref(change)).is_empty();
            let (changes, twice) =
                everywhere_core::live::recheck_folders(&index, log, &away, &mounts, wanted);
            if !changes.is_empty() || !twice.is_empty() {
                eprintln!(
                    "everywhered: put {} entries right in folders that changed while they were read",
                    changes.len() + twice.len()
                );
            }
            index.remove_entries(&twice);
            index = self.replay(index, &self.excludes.filter_changes(&changes)).0;
        }
        index
    }

    /// Finds what the connections have selected in `new`, which takes the place of `old`, by its paths. Searches wait
    /// meanwhile, so one that selected very much loses it.
    fn renumber_selections(&self, old: &Index, new: &Index) {
        const MOST: usize = 100_000;
        let epoch = self.epoch.load(Ordering::Acquire);
        for selected in lock(&self.selections).iter().filter_map(std::sync::Weak::upgrade) {
            let mut selected = lock(&selected);
            let ids = std::mem::take(&mut selected.ids);
            if selected.epoch == epoch && ids.len() <= MOST {
                // One of the same name made since a file was deleted is another file.
                let ids: Vec<u32> = ids.into_iter().filter(|&id| !old.is_deleted(id)).collect();
                selected.ids =
                    found_again(old, new, &ids, MOST_PATH_BYTES).unwrap_or_default().into_iter().collect();
            }
            selected.epoch = epoch + 1;
        }
    }

    /// The entries keep their numbers, but results held from before may have some that are not for their caller any more.
    pub(super) fn drop_results(&self) {
        let epoch = self.epoch.fetch_add(1, Ordering::Release);
        for selected in lock(&self.selections).iter().filter_map(std::sync::Weak::upgrade) {
            let mut selected = lock(&selected);
            if selected.epoch == epoch {
                selected.epoch += 1;
            }
        }
        self.batches.fetch_add(1, Ordering::Release);
    }

    /// Puts the index `build` makes from the live one in its place, with its name order. Searches go on in the live
    /// one while it is made; they wait only while the last changes are replayed. `build` gets the live index, its name
    /// order if that is ready, and what `recorder` kept so far (all of it is in the live index). With `None` from it
    /// nothing changes.
    pub(super) fn replace_index(
        &self,
        recorder: u64,
        build: impl FnOnce(&Index, Option<NameOrder>, Vec<Change>) -> Option<(Index, NameOrder)> + Send,
    ) {
        /// Few enough changes to replay while searches wait.
        const FEW: usize = 256;
        let _one = lock(&self.rebuilding);
        let built = {
            let (old, before, log) = {
                let mut live = self.write();
                let log = live.recorded(recorder);
                (Arc::clone(&live.index), self.settled_name_order(&live.index), log)
            };
            contained(|| in_background(|| build(&old, before, log))).flatten()
        };
        let Some((mut index, order)) = built else { return self.stop_recording(recorder) };
        let entries = index.len() as u32;
        for round in 0.. {
            let mut live = self.write();
            let log = live.recorded(recorder);
            if log.len() > FEW && round < 4 {
                drop(live);
                index = self.replay(index, &log).0;
                index.keep_recent_of(&self.read().index, &log);
                continue;
            }
            if !log.is_empty() {
                index = self.replay(index, &log).0;
                index.keep_recent_of(&live.index, &log);
            }
            live.recording.retain(|(n, _)| *n != recorder);
            self.renumber_selections(&live.index, &index);
            let pending = (entries..index.len() as u32).collect();
            let old = std::mem::replace(&mut live.index, Arc::new(index));
            if !live.props_queue.is_empty() {
                let mut waiting = std::mem::take(&mut live.props_queue);
                waiting.retain(|&id| (id as usize) < old.len());
                // (Without them the reader finds what is out of date when it goes through the new index.)
                live.props_queue =
                    found_again(&old, &live.index, &waiting, MOST_PATH_BYTES).unwrap_or_default();
            }
            *self.name_order.write().unwrap_or_else(|error| error.into_inner()) =
                NameOrderState { order, pending };
            self.epoch.fetch_add(1, Ordering::Release);
            self.batches.fetch_add(1, Ordering::Release);
            drop(live);
            drop(old); // freeing it takes a while too
            return;
        }
    }
}
