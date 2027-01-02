//! Reads the drives again, follows the mounts, and keeps the network mounts.

use super::*;

/// A rescan is not started again sooner than this after the last one asked for.
pub(super) const RESCAN_GAP: Duration = Duration::from_secs(30);

/// How often the mount table is read again, for mounts made or taken away after the service started.
pub(super) const MOUNT_CHECK: Duration = Duration::from_secs(3);

/// How often a mount made after the service started is read again when its file system's policy sets no
/// schedule: it has no watch (see the rescan thread).
pub(super) const UNWATCHED_RESCAN_SECONDS: u32 = 300;

/// How much was written to a device, and the blocks and files its file system has room for.
pub(super) type Written = (u64, (u64, u64));

/// How much was written to every disk and part of one since the start, in sectors, by its number (`8:1`) and by its name.
fn written_to_disks() -> HashMap<String, u64> {
    let mut out = HashMap::new();
    for line in std::fs::read_to_string("/proc/diskstats").unwrap_or_default().lines() {
        let fields: Vec<&str> = line.split_whitespace().collect();
        if let Some(written) = fields.get(9).and_then(|written| written.parse().ok()) {
            out.insert(format!("{}:{}", fields[0], fields[1]), written);
            out.insert(fields[2].to_owned(), written);
        }
    }
    out
}

/// Which of the mounts no watch follows were written to since they were read.
#[derive(Default)]
pub(super) struct Writes(HashMap<Vec<u8>, Write>);

struct Write {
    when_read: Written,
    last: Written,
    /// Since when it is another than when it was read.
    since: Option<Instant>,
    /// It is not read again before this.
    rest: Instant,
}

impl Writes {
    /// Reading a drive again takes at most this part of the time while something goes on writing to it.
    const REST: u32 = 30;
    /// A drive is read when nothing was written between two looks: one is often taken out right after the last file is on
    /// it, and cannot be while it is read. One that is written to all the time does not wait longer than this.
    const LONGEST: Duration = Duration::from_secs(30);

    /// Those to read again now. One that is new here was read just before, or is about to be.
    pub(super) fn changed(&mut self, now: &HashMap<Vec<u8>, Written>) -> Vec<Vec<u8>> {
        self.0.retain(|mount, _| now.contains_key(mount));
        let mut changed = Vec::new();
        for (mount, &written) in now {
            let write = self.0.entry(mount.clone()).or_insert_with(|| Write {
                when_read: written,
                last: written,
                since: None,
                rest: Instant::now(),
            });
            let quiet = std::mem::replace(&mut write.last, written) == written;
            if write.when_read == written {
                write.since = None;
                continue;
            }
            let since = *write.since.get_or_insert_with(Instant::now);
            if (quiet || since.elapsed() >= Self::LONGEST) && Instant::now() >= write.rest {
                changed.push(mount.clone());
            }
        }
        changed.sort();
        changed
    }

    /// These were read, or could not be, which took so long.
    pub(super) fn read(&mut self, mounts: &[Vec<u8>], now: &HashMap<Vec<u8>, Written>, took: Duration) {
        for mount in mounts {
            if let Some(&written) = now.get(mount) {
                let rest = Instant::now() + took * Self::REST;
                self.0.insert(mount.clone(), Write { when_read: written, last: written, since: None, rest });
            }
        }
    }
}

/// `old` with `fresh` in place of what it has of the mount at `mount_point`, or nothing, and its name order made from
/// `before`. The rest of the index stays as it is and keeps its order: the mount's entries are sorted and merged in.
pub(super) fn with_mount(
    old: &Index,
    before: Option<NameOrder>,
    mount_point: &[u8],
    fresh: Option<Index>,
) -> (Index, NameOrder) {
    with_mounts(old, before, &[mount_point], fresh.into_iter().collect())
}

/// Mounts in the order in which the first start reads them: one with few files does not wait for one with many.
pub(super) fn smallest_first(points: &[Vec<u8>]) -> Vec<Vec<u8>> {
    let mut points = points.to_vec();
    points.sort_by_cached_key(|point| {
        everywhere_sys::files_in_use(Path::new(std::ffi::OsStr::from_bytes(point))).unwrap_or(u64::MAX)
    });
    points
}

/// `with_mount` for several, at the cost of one: `fresh` has what is there now of those that are still there.
pub(super) fn with_mounts(
    old: &Index,
    before: Option<NameOrder>,
    points: &[&[u8]],
    fresh: Vec<Index>,
) -> (Index, NameOrder) {
    let (mut index, map) = old.without_paths(points);
    let kept = index.len();
    for fresh in fresh {
        index = index.joined(&fresh).unwrap_or_else(|rest| {
            eprintln!("everywhered: the index has no room for the {} entries of a drive", fresh.len());
            *rest
        });
    }
    ordered(index, before, &map, kept)
}

/// `index` ready to be the live one, with its name order: from the order `before` of the index it was made from (see
/// `NameOrder::replaced`), or a new one.
pub(super) fn ordered(
    mut index: Index,
    before: Option<NameOrder>,
    map: &[u32],
    kept: usize,
) -> (Index, NameOrder) {
    index.keep_children();
    let order = match before {
        Some(before) => before.replaced(&index, map, kept),
        None => index.name_order(),
    };
    (index, order)
}

/// The mount points of the drives these files are on: all names of a file are on one drive, which can be mounted at several
/// places. None when one of the files is on no drive
/// or its path is not known any more (`Linked::path`).
pub(super) fn mounts_of_the_drives<'a>(
    files: impl Iterator<Item = &'a [u8]>,
    mountinfo: &str,
) -> HashSet<Vec<u8>> {
    let mounts = parse_mountinfo(mountinfo);
    let holds = |point: &[u8], file: &[u8]| {
        point == b"/" && file.starts_with(b"/")
            || file.strip_prefix(point).is_some_and(|rest| rest.is_empty() || rest[0] == b'/')
    };
    let mut sources: HashSet<&str> = HashSet::new();
    for file in files {
        // The longest that holds it; the last of those at the same place is the one seen.
        let Some(mount) =
            mounts.iter().filter(|m| holds(&m.mount_point, file)).max_by_key(|m| m.mount_point.len())
        else {
            return HashSet::new();
        };
        sources.insert(&mount.source);
    }
    mounts.iter().filter(|m| sources.contains(m.source.as_str())).map(|m| m.mount_point.clone()).collect()
}

/// `work`, with a panic in it as an error: the thread that reads the drives goes on with the next one.
pub(super) fn attempt<T>(work: impl FnOnce() -> io::Result<T>) -> io::Result<T> {
    contained(work)
        .unwrap_or_else(|| Err(io::Error::other("it failed on what it read (a bug: see the line above)")))
}

/// How often the thread of a network mount looks whether there is something to do.
pub(super) const NETWORK_LOOK: Duration = Duration::from_millis(if cfg!(test) { 20 } else { 2000 });

/// A mount that could not be read is tried again after this.
pub(super) const NETWORK_RETRY: Duration = Duration::from_secs(300);

/// A mount is not read again before this many times what reading it took have passed.
pub(super) const NETWORK_REST: u32 = 5;

/// What all network mounts may take together.
pub(super) const NETWORK_ROOM: Room = Room { entries: 4_000_000, text: 1 << 30 };

/// Takes the folders that network mounts in `index` are on out of an index read anew, where the mounts themselves
/// are put beside it.
pub(super) fn network_folders(index: &Index) -> Vec<Change> {
    index.network_trees().into_iter().map(|(path, ..)| Change::Remove { path }).collect()
}

/// What a saved index has of network mounts, as far as it may still be shown: not a mount that is not read any more,
/// nor one whose entries were saved when more accounts saw them.
pub(super) fn without_others_mounts(
    index: Index,
    network: &[NetworkMount],
    owners: &HashMap<Vec<u8>, Owner>,
) -> Index {
    let stays = |root: u32| {
        let point = index.name(root);
        network.iter().any(|m| m.mount.mount_point == point && m.refused().is_none())
            && owners.get(point).is_some_and(|owner| owner.agrees(index.perm(root)))
    };
    let gone: Vec<u32> = (0..index.len() as u32)
        .filter(|&id| index.parent(id).is_none() && index.is_network(id) && !stays(id))
        .collect();
    if gone.is_empty() { index } else { index.without(&|id| gone.contains(&id)) }
}

/// Whose the entries of each network mount in the settings are, with the process that reads it. Called while root,
/// before anything is open. One that cannot be read is left out, and the log says why.
pub(super) fn network_readers(
    policies: &Policies,
    local: &[Vec<u8>],
    service: Option<(u32, u32)>,
) -> Vec<(Vec<u8>, Owner, MountReader)> {
    let this = Path::new("/proc/self/exe");
    let mut out = Vec::new();
    for (point, values) in policies.volume_overrides() {
        // The same setting includes a local file system that is left out by its kind.
        if values.get("include").is_none_or(|on| on != "true") || local.iter().any(|m| m == point.as_bytes())
        {
            continue;
        }
        let started = match policies.read_as(point.as_bytes()) {
            Some(name) => identity(name).and_then(|(uid, gids)| {
                if uid == 0 {
                    return Err(io::Error::other("it is not read as root"));
                }
                let reader = MountReader::start(this, Path::new(point), (uid, &gids), false, false)?;
                Ok((Owner::Only { uid, gid: gids[0] }, reader))
            }),
            None => {
                let (uid, gid) = service.unwrap_or((0, 0));
                MountReader::start(this, Path::new(point), (uid, &[gid]), true, true)
                    .map(|reader| (Owner::Shown, reader))
            }
        };
        match started {
            Ok((owner, reader)) => out.push((point.as_bytes().to_vec(), owner, reader)),
            Err(why) => eprintln!("everywhered: {point}: not indexed: {why}"),
        }
    }
    out
}

/// A mount the rescan thread reads on a schedule: its mount point, every so many seconds, when it last did.
pub(super) type Schedule = (Vec<u8>, u32, Instant);

impl State {
    /// Reads the disks again and swaps the result in.
    pub(super) fn rescan(&self, mountinfo: &str, devices: &RawDevices) -> io::Result<()> {
        let recorder = self.record();
        let outcome = attempt(|| {
            // Commit pending writes first, so raw reads see everything that already happened.
            let pending = lock(&self.watcher).as_ref().map(|watcher| watcher.pending_writes());
            if let Some(pending) = pending {
                pending.commit()?;
            }
            let started = Instant::now();
            let (fresh, reports) = in_background(|| {
                index_mounts_with_policies(mountinfo, devices, None, &self.filesystem_policies)
            })?;
            eprintln!(
                "everywhered: rescanned {} entries in {:.2} s ({} volumes, {} read from the device)",
                fresh.len(),
                started.elapsed().as_secs_f64(),
                reports.len(),
                reports.iter().filter(|r| r.method == Method::Raw).count()
            );
            // What the readers held (more than the index itself) goes back before the new index is worked on.
            everywhere_sys::release_freed_memory();
            let mut fresh = fresh.into_filtered(&self.excludes);
            fresh.omit(self.fields.omit);
            fresh.keep_children();
            Ok::<_, io::Error>(fresh)
        });
        let fresh = match outcome {
            Ok(fresh) => fresh,
            Err(error) => {
                self.stop_recording(recorder);
                return Err(error);
            }
        };
        self.replace_index(recorder, |old, _, mut log| {
            log.extend(network_folders(old));
            // What changed while the disks were being read was applied to the old index only.
            let (fresh, stats) = self.replay(fresh, &log);
            let fresh = self.rechecked(fresh, &log, mountinfo);
            eprintln!(
                "everywhered: replayed {} changes that arrived during the rescan ({} added, {} removed)",
                log.len(),
                stats.added,
                stats.removed
            );
            // The fresh index knows nothing of what changed while the service ran; the old one does.
            let mut fresh = fresh.with_recent_from(old);
            // Looked at since the reading began.
            if let Some(reach) = old.reach() {
                fresh.set_reach(reach.clone());
            }
            let fresh = fresh.with_lists_of(old).unwrap_or_else(|fresh| {
                eprintln!("everywhered: the index has no room for the file lists");
                *fresh
            });
            Some(ordered(fresh, None, &[], 0))
        });
        self.look_for_marks();
        Ok(())
    }

    /// Which of these are other mounts than the last time this was asked, though at the same place.
    pub(super) fn other_mounts(&self, mounts: &[Vec<u8>], mountinfo: &str) -> Vec<Vec<u8>> {
        let on_demand = on_demand(mountinfo);
        let numbered = mounts.iter().filter_map(|m| {
            let number = match on_demand.get(m) {
                // The kernel gives this one to another mount later, but asking for the other would keep it mounted.
                Some((number, _)) => *number,
                None => everywhere_sys::mount_number(Path::new(std::ffi::OsStr::from_bytes(m)))?,
            };
            Some((m.clone(), number))
        });
        let now: HashMap<Vec<u8>, u64> = numbered.collect();
        let mut before = lock(&self.mount_numbers);
        let other = now.iter().filter(|(m, number)| before.get(*m).is_some_and(|had| had != *number));
        let other = other.map(|(m, _)| m.clone()).collect();
        *before = now;
        other
    }

    /// Of the mounts made by somebody's visit, how much was ever written to the device of each: as long as that stays, there is
    /// nothing to read again, and reading would keep it mounted.
    pub(super) fn written_on_demand(mountinfo: &str) -> HashMap<Vec<u8>, u64> {
        let on_demand = on_demand(mountinfo);
        if on_demand.is_empty() {
            return HashMap::new();
        }
        let written = written_to_disks();
        on_demand
            .into_iter()
            .filter_map(|(point, (_, device))| Some((point, *written.get(&device)?)))
            .collect()
    }

    /// What tells of changes on the mounts no watch follows: how much was written to the device of each, which comes some
    /// seconds after the change, and the room that is left, which comes at once. Nothing is read from the drive for it. Those
    /// made by a visit are left out (a look would be one), and so are what another program or computer answers for and
    /// another mount of a drive that is followed: something is written to the system's drive all the time.
    pub(super) fn written_unwatched(
        &self,
        mountinfo: &str,
        unwatched: &[Vec<u8>],
    ) -> HashMap<Vec<u8>, Written> {
        let later = lock(&self.later_mounts).clone();
        let visited = on_demand(mountinfo);
        let (mut mounts, others): (Vec<_>, Vec<_>) = parse_mountinfo(mountinfo)
            .into_iter()
            .partition(|m| later.contains(&m.mount_point) || unwatched.contains(&m.mount_point));
        let followed: HashSet<&str> = others.iter().map(|m| m.source.as_str()).collect();
        mounts.retain(|m| {
            !visited.contains_key(&m.mount_point)
                && !everywhere_core::mounts::is_network(&m.fstype)
                && !followed.contains(m.source.as_str())
        });
        if mounts.is_empty() {
            return HashMap::new();
        }
        let disks = written_to_disks();
        let of = |m: everywhere_core::mounts::Mount| {
            // By its name: btrfs has a number of its own. (`/dev/mapper/...` is a link.)
            let device = std::fs::canonicalize(&m.source).ok();
            let name = device.as_ref().and_then(|device| device.file_name()?.to_str());
            let written = name.and_then(|name| disks.get(name)).copied().unwrap_or(0);
            let room = everywhere_sys::room_left(Path::new(std::ffi::OsStr::from_bytes(&m.mount_point)));
            (m.mount_point, (written, room.unwrap_or_default()))
        };
        mounts.into_iter().map(of).collect()
    }

    /// Brings the indexed mounts in line with a mount table read again: a mount gone is taken out of the index
    /// and its schedule; a new one the policies include gets a schedule that is due now (so the rescan thread
    /// reads it at once, by walking it). Returns the new mounts with their schedules' seconds.
    pub(super) fn follow_mounts(
        &self,
        mountinfo: &str,
        schedules: &mut Vec<Schedule>,
    ) -> Vec<(Vec<u8>, u32)> {
        let wanted = configured_mount_points(mountinfo, &self.filesystem_policies);
        let mut known = std::mem::replace(&mut *lock(&self.indexed_mounts), wanted.clone());
        let another = self.other_mounts(&wanted, mountinfo);
        let gone: Vec<Vec<u8>> =
            known.iter().filter(|m| !wanted.contains(m) || another.contains(m)).cloned().collect();
        self.drop_mounts(&gone);
        for gone in gone {
            lock(&self.later_mounts).remove(&gone);
            schedules.retain(|(m, _, _)| *m != gone);
            eprintln!("everywhered: {} was unmounted", String::from_utf8_lossy(&gone));
        }
        known.retain(|m| !another.contains(m));
        let mut added = Vec::new();
        for m in parse_mountinfo(mountinfo) {
            if !wanted.contains(&m.mount_point)
                || known.contains(&m.mount_point)
                || added.iter().any(|(a, _)| *a == m.mount_point)
            {
                continue;
            }
            let p = self.filesystem_policies.for_mount(&m.fstype, &m.mount_point);
            let seconds = if p.rescan_seconds > 0 { p.rescan_seconds } else { UNWATCHED_RESCAN_SECONDS };
            let due = Instant::now()
                .checked_sub(Duration::from_secs(u64::from(seconds)))
                .unwrap_or_else(Instant::now);
            schedules.push((m.mount_point.clone(), seconds, due));
            lock(&self.later_mounts).insert(m.mount_point.clone());
            added.push((m.mount_point, seconds));
        }
        added
    }

    /// A copy of the name order of `index` (the live one, which the caller holds the write lock on), with the entries the live
    /// watch added since it was made merged in; `None` when it is not the order of this index (it is then made again).
    pub(super) fn settled_name_order(&self, index: &Index) -> Option<NameOrder> {
        let mut state = self.name_order.write().unwrap_or_else(|error| error.into_inner());
        let pending = std::mem::take(&mut state.pending);
        state.order.insert(index, &pending);
        state.order.fits(index.len()).then(|| state.order.clone())
    }

    /// Makes the name order of an index that has none: one loaded at the start whose rescan failed.
    pub(super) fn order_names(&self) {
        let missing = self.settled_name_order(&self.write().index).is_none();
        if missing {
            self.replace_index(self.record(), |old, _, _| Some(ordered(old.clone(), None, &[], 0)));
        }
    }

    /// Puts what became of a file list (`file-list`) into the index. The rest of the index stays as it is.
    pub(super) fn take_list(&self, step: Step) {
        let put = match step {
            Step::Rights { source, rights } => {
                let _one = lock(&self.rebuilding);
                let mut live = self.write();
                Arc::make_mut(&mut live.index).set_list_rights(source, rights);
                self.drop_results();
                return;
            }
            Step::Gone { source } => (source, None),
            Step::Put { source, entries, rights } => (source, Some((entries, rights))),
        };
        self.replace_index(self.record(), |old, before, _| {
            let (rest, map) = old.without_list(put.0);
            let kept = rest.len();
            let index = match put {
                (source, Some((entries, rights))) => {
                    rest.with_list(source, &entries, rights).unwrap_or_else(|rest| {
                        eprintln!("everywhered: the index has no room for the file list");
                        *rest
                    })
                }
                (_, None) => rest,
            };
            Some(ordered(index, before, &map, kept))
        });
    }

    /// Takes the entries of unmounted mounts out of the index (the folders they were mounted on go with them; the
    /// next scan of the volume below finds those again if they are still there).
    pub(super) fn drop_mounts(&self, points: &[Vec<u8>]) {
        if !points.is_empty() {
            self.replace_index(self.record(), |old, before, _| {
                let points: Vec<&[u8]> = points.iter().map(|point| &point[..]).collect();
                Some(with_mounts(old, before, &points, Vec::new()))
            });
        }
    }

    /// Reads these mounts again and puts them in place of what the index has of them, many at once: that takes a pass
    /// over the whole index, too much for each of hundreds. Those of one device are read together, and each device is
    /// tried, whatever became of the one before; the error is that of the first that failed.
    pub(super) fn rescan_mounts(
        &self,
        mountinfo: &str,
        devices: &RawDevices,
        points: &[Vec<u8>],
    ) -> io::Result<()> {
        let mounts = parse_mountinfo(mountinfo);
        // In the order they were asked for.
        let mut of_device: Vec<(&str, Vec<&[u8]>)> = Vec::new();
        let mut place: HashMap<&str, usize> = HashMap::new();
        for point in points {
            // The last of those at the same place is the one seen.
            let source = mounts.iter().rfind(|m| m.mount_point == *point).map_or("", |m| &m.source);
            let at = *place.entry(source).or_insert_with(|| {
                of_device.push((source, Vec::new()));
                of_device.len() - 1
            });
            of_device[at].1.push(point);
        }
        let mut of_device = of_device.into_iter();
        let mut outcome = Ok(());
        while of_device.len() > 0 {
            let recorder = self.record();
            let (mut read, mut fresh) = (Vec::new(), Vec::new());
            let started = Instant::now();
            let mut tried = 0;
            for (source, together) in of_device.by_ref() {
                let count = together.len();
                match self.read_mounts(mountinfo, devices, source, &together) {
                    Ok(index) => {
                        fresh.push(index);
                        read.extend(together);
                    }
                    Err(error) => outcome = outcome.and(Err(error)),
                }
                tried += count;
                // What is read does not wait for a slow drive that comes after it.
                if started.elapsed() >= Duration::from_secs(2) {
                    break;
                }
            }
            if fresh.is_empty() {
                self.stop_recording(recorder);
                self.have_read(tried);
                continue;
            }
            self.replace_index(recorder, |old, before, mut log| {
                log.extend(network_folders(old));
                let fresh = fresh.into_iter().map(|fresh| {
                    let mut fresh = fresh.into_filtered(&self.excludes);
                    fresh.omit(self.fields.omit);
                    // What changed while the mount was being read was applied to the old index only.
                    let fresh = self.rechecked(self.replay(fresh, &log).0, &log, mountinfo);
                    fresh.with_recent_from(old)
                });
                let fresh = fresh.collect();
                Some(with_mounts(old, before, &read, fresh))
            });
            self.look_for_marks_under(read.into_iter().map(<[u8]>::to_vec).collect());
            self.have_read(tried);
        }
        outcome
    }

    /// The first start, with nothing saved: these mounts are put into the empty index as they are read.
    pub(super) fn read_first(&self, mountinfo: &str, devices: &RawDevices, points: &[Vec<u8>]) {
        let started = Instant::now();
        let outcome = attempt(|| self.rescan_mounts(mountinfo, devices, points));
        if self.stopping.load(Ordering::Acquire) {
            return;
        }
        if let Err(e) = outcome {
            eprintln!("everywhered: not every drive could be read: {e}");
        }
        self.have_read(points.len());
        eprintln!(
            "everywhered: indexed {} entries in {:.2} s",
            self.read().index.len(),
            started.elapsed().as_secs_f64()
        );
        if let Err(e) = self.save() {
            eprintln!("everywhered: could not save {e}");
        }
        everywhere_sys::release_freed_memory();
        self.log_memory("with every drive read");
    }

    /// So many more mounts of the first start are in the index, or cannot be read.
    fn have_read(&self, more: usize) {
        let (read, all) = &self.drives_read;
        let all = all.load(Ordering::Acquire);
        read.store(all.min(read.load(Ordering::Acquire) + more), Ordering::Release);
    }

    /// How many of how many mounts are read while the first start has not read them all.
    pub(super) fn drives_left(&self) -> Option<(usize, usize)> {
        let (read, all) = &self.drives_read;
        let (read, all) = (read.load(Ordering::Acquire), all.load(Ordering::Acquire));
        (read < all).then_some((read, all))
    }

    #[cfg(test)]
    pub(super) fn rescan_mount(
        &self,
        mountinfo: &str,
        devices: &RawDevices,
        mount_point: &[u8],
    ) -> io::Result<()> {
        self.rescan_mounts(mountinfo, devices, &[mount_point.to_vec()])
    }

    /// Mounts of the device `source` as they are now.
    fn read_mounts(
        &self,
        mountinfo: &str,
        devices: &RawDevices,
        source: &str,
        points: &[&[u8]],
    ) -> io::Result<Index> {
        attempt(|| {
            // Only what is read around the kernel needs it, from a device opened at the start; the readers of a drive that
            // was mounted later see to it themselves, and flushing the others for its sake can take many seconds.
            if devices.contains_key(source) {
                let pending = lock(&self.watcher).as_ref().map(|watcher| watcher.pending_writes_of(points));
                if let Some(pending) = pending {
                    pending.commit()?;
                }
            }
            let started = Instant::now();
            let (fresh, reports) = in_background(|| {
                index_mounts_with_policies(mountinfo, devices, Some(points), &self.filesystem_policies)
            })?;
            let how = match reports.iter().find(|r| r.entries > 0) {
                Some(r) if r.method == Method::Raw => ", from the device".to_owned(),
                Some(VolumeReport { note: Some(note), .. }) => format!(", by walking: {note}"),
                _ => String::new(),
            };
            let others = match points.len() {
                1 => String::new(),
                n => format!(" and {} more of its device", n - 1),
            };
            eprintln!(
                "everywhered: rescanned {}{others} ({} entries in {:.2} s{how})",
                String::from_utf8_lossy(points[0]),
                fresh.len(),
                started.elapsed().as_secs_f64(),
            );
            Ok::<_, io::Error>(fresh)
        })
    }

    /// The network mounts to index in a mount table: those included whose entries have an owner.
    pub(super) fn network_in(&self, mountinfo: &str) -> Vec<NetworkMount> {
        let mut found = network_mounts(mountinfo, &self.filesystem_policies);
        found.retain(|m| self.network_owners.contains_key(&m.mount.mount_point));
        found
    }

    /// Looks again at the folders above each mount, which decide who sees it. They may be on file systems that are not
    /// watched (`/run/media`), so this is done every few seconds, and before a new mount is read.
    pub(super) fn follow_reach(&self, mountinfo: &str) {
        let away = Away::of(&parse_mountinfo(mountinfo));
        let reach = reach_of(mountinfo, &self.filesystem_policies, &away);
        if self.read().index.reach().is_some_and(|had| **had == reach) {
            return;
        }
        let _one = lock(&self.rebuilding);
        let mut live = self.write();
        Arc::make_mut(&mut live.index).set_reach(Arc::new(reach));
        self.drop_results();
    }

    /// Takes in a mount table read again, as far as servers have to answer for what is in it.
    pub(super) fn follow_network(&self, mountinfo: &str) {
        let away = Arc::new(Away::of(&parse_mountinfo(mountinfo)));
        if let Some(watcher) = lock(&self.watcher).as_mut() {
            watcher.set_away((*away).clone());
        }
        {
            let _one = lock(&self.rebuilding);
            Arc::make_mut(&mut self.write().index).set_away(away);
        }
        let now = self.network_in(mountinfo);
        // First what is wanted, then what is taken out: a reading that ends in between is thrown away.
        let before = std::mem::replace(&mut *lock(&self.network), now.clone());
        // A mount that came back may have been away for less time than its thread looks away.
        let new = now.iter().filter(|m| !before.contains(m)).map(|m| m.mount.mount_point.clone());
        lock(&self.network_asked).extend(new);
        for gone in before.iter().filter(|m| !now.contains(m)) {
            eprintln!("everywhered: {} was unmounted", String::from_utf8_lossy(&gone.mount.mount_point));
            self.put_network(&gone.mount.mount_point, None);
        }
    }

    /// Puts a reading of the network mount at `point` into the index, or takes the mount out of it.
    pub(super) fn put_network(&self, point: &[u8], fresh: Option<(&NetworkMount, Index)>) {
        let fresh = fresh.map(|(mount, fresh)| {
            let mut fresh = fresh.into_filtered(&self.excludes);
            fresh.omit(self.fields.omit);
            (mount, fresh)
        });
        self.replace_index(self.record(), |old, before, _| {
            let fresh = match fresh {
                // Without its entries, the folder it is on is this machine's own, and stays.
                None if !old.network_trees().iter().any(|(at, ..)| at == point) => return None,
                None => None,
                // Unmounted, or another one by now.
                Some((mount, _)) if !lock(&self.network).contains(mount) => return None,
                Some((_, fresh)) => Some(fresh.with_recent_from(old)),
            };
            Some(with_mount(old, before, point, fresh))
        });
    }

    /// Reads the network mount at `point` when it is mounted, every so often, and when somebody asks.
    pub(super) fn keep_network(&self, point: &[u8], mut reader: MountReader, patience: Patience) {
        let Some(&owner) = self.network_owners.get(point) else { return };
        let shown = String::from_utf8_lossy(point).into_owned();
        let mut said = String::new();
        let mut say = |what: String| {
            if said != what {
                eprintln!("everywhered: {shown}: {what}");
                said = what;
            }
        };
        let (mut seen, mut due, mut rested) = (None, Instant::now(), Instant::now());
        loop {
            std::thread::sleep(NETWORK_LOOK);
            let now = lock(&self.network).iter().find(|m| m.mount.mount_point == point).cloned();
            if now != seen {
                (seen, due) = (now, Instant::now());
            }
            let Some(mount) = &seen else { continue };
            if let Some(why) = mount.refused() {
                say(format!("not indexed: {why}"));
                continue;
            }
            let asked = lock(&self.network_asked).contains(point);
            if Instant::now() < rested || !asked && Instant::now() < due {
                continue;
            }
            lock(&self.network_asked).remove(point);
            let started = Instant::now();
            let others = self.read().index.network_trees();
            let others = others.iter().filter(|(at, ..)| at != point);
            let (entries, text) =
                others.fold((0, 0), |(n, size), (_, entries, names)| (n + entries, size + names));
            let room = Room {
                entries: NETWORK_ROOM.entries.saturating_sub(entries),
                text: NETWORK_ROOM.text.saturating_sub(text),
            };
            let reading = reader.read(point, owner, room, patience);
            let mut wait = Duration::from_secs(u64::from(mount.rescan_seconds));
            match reading {
                Reading::Done(index, unread) => {
                    let (entries, took) = (index.len(), started.elapsed().as_secs_f64());
                    self.put_network(point, Some((mount, *index)));
                    everywhere_sys::release_freed_memory();
                    say(match unread {
                        0 => "indexed".to_owned(),
                        n => format!("indexed; {n} folders or entries could not be read"),
                    });
                    eprintln!("everywhered: read {shown} ({entries} entries in {took:.2} s)");
                }
                Reading::Refused(why) => {
                    self.put_network(point, None);
                    say(format!("not indexed: {why}; the account to read it as can be chosen"));
                }
                Reading::TooLarge => {
                    self.put_network(point, None);
                    say("not indexed: the network mounts would be too large together".into());
                }
                Reading::Failed(why) => {
                    say(format!("could not be read: {why}"));
                    wait = wait.min(NETWORK_RETRY);
                }
                Reading::Stuck => {
                    say("does not answer; it is read again once it does".into());
                    wait = wait.min(NETWORK_RETRY);
                }
                Reading::Lost => {
                    say("the process that reads it ended; it is not read again until the service restarts"
                        .into());
                    return;
                }
            }
            due = started + wait;
            rested = Instant::now() + started.elapsed() * NETWORK_REST;
        }
    }
}
