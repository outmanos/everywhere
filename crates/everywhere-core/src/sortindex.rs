//! Bounded, incremental orderings for broad metadata searches. IDs survive ordinary updates;
//! callers invalidate the epoch on compaction/rescan and supply changed IDs after each update.
use crate::sort::{BROAD, kinds, pick};
use crate::{Index, NameOrder, SortKey};
use rayon::prelude::*;
use std::cmp::Ordering;
use std::io;
use std::path::Path;
use std::time::{Duration, Instant};

const KEYS: [SortKey; 8] = [
    SortKey::Size,
    SortKey::Extension,
    SortKey::Modified,
    SortKey::Created,
    SortKey::Accessed,
    SortKey::Changed,
    SortKey::Attributes,
    SortKey::RecentlyChanged,
];
const BUDGET: usize = 256 << 20;
/// So many changed entries are noted for an order without looking for repeats among them.
const TOUCHED: usize = 1 << 14;
#[derive(Debug)]
struct Entry {
    key: SortKey,
    epoch: u64,
    ids: Vec<u32>,
    /// What changed since `ids` was last put in order (`settle`): entries that may be elsewhere now. Those the index got
    /// since are the ones from `covers` on.
    touched: Vec<u32>,
    covers: usize,
    /// The index changed at all since then, a removal included.
    behind: bool,
    used: u64,
    /// When a search was last put in order by it.
    last: Instant,
    dirty: bool,
    stamp: Option<(u64, u128)>,
}
#[derive(Debug, Default)]
pub struct MetadataOrders {
    entries: Vec<Entry>,
    clock: u64,
    /// The version of the index the orders follow, for a caller whose searches may still look at an older one.
    pub version: u64,
    pub builds: u64,
    pub patches: u64,
    pub hits: u64,
}
/// What tells one writing of a file from another.
pub(crate) fn stamp(path: &Path) -> io::Result<(u64, u128)> {
    let metadata = path.metadata()?;
    Ok((
        metadata.len(),
        metadata.modified()?.duration_since(std::time::UNIX_EPOCH).unwrap_or_default().as_nanos(),
    ))
}
impl MetadataOrders {
    /// What the orders take in memory.
    pub fn bytes(&self) -> usize {
        self.entries.iter().map(|entry| (entry.ids.capacity() + entry.touched.capacity()) * 4).sum()
    }
    fn room(&mut self, bytes: usize) {
        while self.bytes().saturating_add(bytes) > BUDGET && !self.entries.is_empty() {
            let oldest =
                self.entries.iter().enumerate().min_by_key(|(_, entry)| entry.used).map(|(i, _)| i).unwrap();
            self.entries.swap_remove(oldest);
        }
    }
    /// Returns false without changing hits when a normal sort is preferable. `names`, when it is of this index, makes a
    /// missing order in a fraction of the time.
    #[allow(clippy::too_many_arguments)]
    pub fn order(
        &mut self,
        index: &Index,
        key: SortKey,
        descending: bool,
        epoch: u64,
        hits: &mut Vec<u32>,
        totals: Option<&crate::Sizes>,
        mix: bool,
        names: Option<&NameOrder>,
    ) -> bool {
        // An order by a field the index leaves out would be as old as the last look at the disk.
        if !KEYS.contains(&key) || index.leaves_out(key) || index.len().saturating_mul(4) > BUDGET {
            return false;
        }
        // The folders apart (in `files` with them otherwise), each in order.
        let apart = key == SortKey::Size || key == SortKey::Extension && !mix;
        // A small part of the entries is sorted by itself, not looked for in an order of all of them.
        let few = hits.len() < index.len() / 16 && !(hits.len() >= BROAD && self.ready(key, epoch));
        let (mut folders, files) = if few {
            let Some(names) = names.filter(|names| names.fits(index.len())) else { return false };
            let Some(mut ids) = names.by_field_of(index, key, hits.par_iter().copied()) else { return false };
            if ids.len() != hits.len() {
                return false;
            }
            if descending {
                ids.reverse();
            }
            ids.into_iter().partition(|&id| apart && index.is_dir(id))
        } else {
            let at = self.ensure(index, key, epoch, names);
            let entry = &mut self.entries[at];
            (entry.used, entry.last) = (self.clock, Instant::now());
            pick(&entry.ids, &kinds(index, index.len(), hits), descending, !apart)
        };
        if apart {
            // File sizes are shared metadata. Folder totals belong to the caller's visibility scope.
            if key == SortKey::Size {
                match (names.filter(|names| names.fits(index.len())), totals) {
                    (Some(names), Some(totals)) => names.sort_by_number(
                        &mut folders,
                        |id| index.shown_size(id, Some(totals)),
                        descending,
                    ),
                    _ => index.sort_hits_mixed(&mut folders, key, descending, &|_| None, totals, true),
                }
            }
            hits.clear();
            // A folder has no extension, so it comes before every file that has one, and here before those without.
            if !mix {
                if descending {
                    hits.extend(files);
                    hits.extend(folders);
                } else {
                    hits.extend(folders);
                    hits.extend(files);
                }
            } else {
                let (mut a, mut b) = (files.into_iter().peekable(), folders.into_iter().peekable());
                while let (Some(&file), Some(&folder)) = (a.peek(), b.peek()) {
                    let cmp = index.cached_compare(key, file, folder, totals);
                    if (if descending { cmp.reverse() } else { cmp }) != Ordering::Greater {
                        hits.push(a.next().unwrap());
                    } else {
                        hits.push(b.next().unwrap());
                    }
                }
                hits.extend(a);
                hits.extend(b);
            }
        } else {
            debug_assert_eq!(files.len(), hits.len());
            *hits = files;
        }
        self.hits += 1;
        true
    }
    /// The position of the ordering for `key` at `epoch`, built now when there is none.
    fn ensure(&mut self, index: &Index, key: SortKey, epoch: u64, names: Option<&NameOrder>) -> usize {
        self.entries.retain(|entry| entry.epoch == epoch);
        self.clock = self.clock.wrapping_add(1);
        if let Some(at) = self.entries.iter().position(|entry| entry.key == key) {
            self.settle(at, index);
            return at;
        }
        self.room(index.len() * 4);
        let ids = match names.filter(|names| names.fits(index.len())) {
            Some(names) => names.by_field(index, key),
            None => None,
        };
        let ids = ids.unwrap_or_else(|| {
            let mut ids = Vec::with_capacity(index.live_len());
            ids.extend((0..index.len() as u32).filter(|&id| !index.is_deleted(id)));
            index.sort_hits_mixed(&mut ids, key, false, &|_| None, None, true);
            ids
        });
        self.entries.push(Entry {
            key,
            epoch,
            ids,
            touched: Vec::new(),
            covers: index.len(),
            behind: false,
            used: self.clock,
            last: Instant::now(),
            dirty: true,
            stamp: None,
        });
        self.builds += 1;
        self.entries.len() - 1
    }

    /// Builds the ordering for `key` ahead of a search that needs it (Everything's "fast sort" settings). False for a
    /// key without one or an index too large for the budget.
    pub fn prepare(&mut self, index: &Index, key: SortKey, epoch: u64, names: Option<&NameOrder>) -> bool {
        if !KEYS.contains(&key) || index.leaves_out(key) || index.len().saturating_mul(4) > BUDGET {
            return false;
        }
        self.ensure(index, key, epoch, names);
        true
    }

    /// Lets go of the orderings no search was put in order by for `unused`, but for those `keep` names: each takes four
    /// bytes an entry, and is made again in less than a second.
    pub fn let_go(&mut self, unused: Duration, keep: impl Fn(SortKey) -> bool) {
        self.entries.retain(|entry| keep(entry.key) || entry.last.elapsed() < unused);
    }

    /// Keeps only the orderings `keep` names.
    pub fn retain(&mut self, keep: impl Fn(SortKey) -> bool) {
        self.entries.retain(|entry| keep(entry.key));
    }

    /// Whether the ordering for `key` is ready for `epoch`.
    pub fn ready(&self, key: SortKey, epoch: u64) -> bool {
        self.entries.iter().any(|entry| entry.key == key && entry.epoch == epoch)
    }

    /// Notes what a batch of changes touched. An order is put right when it is next needed (`settle`): that is a pass over
    /// all of it, too much for every batch while nobody sorts by it.
    pub fn update(&mut self, index: &Index, epoch: u64, changed: &[u32]) {
        self.entries.retain_mut(|entry| {
            if entry.epoch != epoch {
                return false;
            }
            entry.touched.extend_from_slice(changed);
            entry.behind = true;
            // The same few files change over and over.
            if entry.touched.len() > TOUCHED {
                entry.touched.sort_unstable();
                entry.touched.dedup();
            }
            // With so much of it out of place, sorting again when it is needed is as good.
            entry.touched.len() <= TOUCHED.max(index.len() / 4)
        });
    }

    /// Puts an order right with a sorted merge.
    fn settle(&mut self, at: usize, index: &Index) {
        let entry = &mut self.entries[at];
        if !std::mem::take(&mut entry.behind) {
            return;
        }
        let there = |id: u32| (id as usize) < index.len() && !index.is_deleted(id);
        let mut added = std::mem::take(&mut entry.touched);
        added.extend(entry.covers as u32..index.len() as u32);
        added.sort_unstable();
        added.dedup();
        let mut moved = vec![false; index.len()];
        added.iter().filter(|&&id| (id as usize) < index.len()).for_each(|&id| moved[id as usize] = true);
        entry.covers = index.len();
        entry.ids.retain(|&id| there(id) && !moved[id as usize]);
        added.retain(|&id| there(id));
        added.par_sort_unstable_by(|&a, &b| index.cached_compare(entry.key, a, b, None));
        // Where each goes is found by a search, and what lies between is copied.
        let mut merged = Vec::with_capacity(entry.ids.len() + added.len());
        let mut rest = &entry.ids[..];
        for id in added {
            let before = rest
                .partition_point(|&old| index.cached_compare(entry.key, old, id, None) != Ordering::Greater);
            merged.extend_from_slice(&rest[..before]);
            merged.push(id);
            rest = &rest[before..];
        }
        merged.extend_from_slice(rest);
        entry.ids = merged;
        entry.dirty = true;
        self.patches += 1;
    }

    /// Call while the index read lock still identifies the on-disk source snapshot.
    pub fn save(&mut self, directory: &Path, source: &Path, index: &Index, epoch: u64) -> io::Result<()> {
        let (size, modified) = stamp(source)?;
        for at in 0..self.entries.len() {
            if self.entries[at].epoch == epoch {
                self.settle(at, index);
            }
        }
        for entry in &mut self.entries {
            if (!entry.dirty && entry.stamp == Some((size, modified))) || entry.epoch != epoch {
                continue;
            }
            let path = directory.join(format!("sort-{}.db", entry.key.code()));
            crate::savefile::save(&path, |file| {
                file.write_all(b"EVWHSO02")?;
                file.write_all(&size.to_le_bytes())?;
                file.write_all(&modified.to_le_bytes())?;
                file.write_all(&[entry.key.code()])?;
                file.write_all(&(entry.ids.len() as u32).to_le_bytes())?;
                entry.ids.iter().try_for_each(|id| file.write_all(&id.to_le_bytes()))
            })?;
            entry.dirty = false;
            entry.stamp = Some((size, modified));
        }
        Ok(())
    }
    /// Malformed/stale snapshots are ignored. Validate coverage and ordering, not just file timestamps.
    pub fn load(&mut self, directory: &Path, source: &Path, index: &Index, epoch: u64) {
        self.entries.clear();
        let Ok((size, modified)) = stamp(source) else {
            return;
        };
        let live = index.live_len();
        if index.len().saturating_mul(4) > BUDGET {
            return;
        }
        for key in KEYS.into_iter().filter(|&key| !index.leaves_out(key)) {
            let path = directory.join(format!("sort-{}.db", key.code()));
            let Ok(data) = crate::savefile::load(&path, (BUDGET + 37) as u64) else {
                continue;
            };
            if data.len() != 37 + live * 4 {
                continue;
            }
            if &data[..8] != b"EVWHSO02"
                || data[8..16] != size.to_le_bytes()
                || data[16..32] != modified.to_le_bytes()
                || data[32] != key.code()
                || data[33..37] != (live as u32).to_le_bytes()
            {
                continue;
            }
            let ids: Vec<u32> =
                data[37..].as_chunks::<4>().0.iter().map(|bytes| u32::from_le_bytes(*bytes)).collect();
            let mut seen = vec![false; index.len()];
            let mut valid = true;
            for &id in &ids {
                if (id as usize) >= index.len() || index.is_deleted(id) || seen[id as usize] {
                    valid = false;
                    break;
                }
                seen[id as usize] = true;
            }
            if !valid
                || !ids
                    .windows(2)
                    .all(|pair| index.cached_compare(key, pair[0], pair[1], None) != Ordering::Greater)
            {
                continue;
            }
            self.room(ids.len() * 4);
            self.clock = self.clock.wrapping_add(1);
            self.entries.push(Entry {
                key,
                epoch,
                ids,
                touched: Vec::new(),
                covers: index.len(),
                behind: false,
                used: self.clock,
                last: Instant::now(),
                dirty: false,
                stamp: Some((size, modified)),
            });
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::{Change, FLAG_DIR, IndexBuilder, NO_PARENT, Perm, SearchOptions, Stamps};
    fn sample(count: usize) -> Index {
        let mut builder = IndexBuilder::new();
        let root = builder.push(b"/sort", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
        for n in 0..count {
            let name = format!("file{n}.{}", if n % 2 == 0 { "txt" } else { "bin" });
            builder
                .push_full(
                    name.as_bytes(),
                    root,
                    (n % 17) as u64,
                    (n % 11) as i64,
                    0,
                    Perm::OPEN,
                    Stamps {
                        created: (n % 7) as i64,
                        accessed: (n % 5) as i64,
                        attrs: (n % 4) as u32,
                        ..Default::default()
                    },
                )
                .unwrap();
        }
        let folder = builder.push(b"z.docs", root, 0, 0, FLAG_DIR).unwrap();
        builder.push(b"child", folder, 100, 1, 0).unwrap();
        builder.push(b"a.docs", root, 1, 0, 0).unwrap();
        let private = builder
            .push_full(
                b"private",
                root,
                0,
                0,
                FLAG_DIR,
                Perm { uid: 2000, gid: 2000, mode: 0o700 },
                Stamps::default(),
            )
            .unwrap();
        builder.push(b"secret", private, 90000, 0, 0).unwrap();
        builder.build()
    }
    fn compare(cache: &mut MetadataOrders, index: &Index, epoch: u64) {
        compare_with(cache, index, epoch, None);
    }
    fn compare_with(cache: &mut MetadataOrders, index: &Index, epoch: u64, names: Option<&NameOrder>) {
        let visible = index.visible_to(1001, &[1001]);
        let totals = index.folder_totals_for(Some(&visible));
        for key in KEYS {
            for descending in [false, true] {
                for mix in [false, true] {
                    let mut expected = index.search("", SearchOptions::default());
                    expected.retain(|&id| index.is_visible(&visible, id));
                    if expected.len() > 4 {
                        expected.remove(2);
                    } // an entry hidden by the caller's query/permissions
                    let mut actual = expected.clone();
                    index.sort_hits_mixed(&mut expected, key, descending, &|_| None, Some(&totals), mix);
                    assert!(cache.order(
                        index,
                        key,
                        descending,
                        epoch,
                        &mut actual,
                        Some(&totals),
                        mix,
                        names
                    ));
                    assert_eq!(actual, expected, "{key:?} descending={descending} mix={mix}");
                }
            }
        }
    }
    #[test]
    fn incremental_orders_match_normal_sorts_and_survive_restart() {
        let mut index = sample(30);
        let mut cache = MetadataOrders::default();
        compare(&mut cache, &index, 0);
        let builds = cache.builds;
        let changed = index.find_paths(&[b"/sort/file4.txt"])[0].unwrap();
        let edits = [
            Change::Upsert {
                path: b"/sort/file4.txt".to_vec(),
                size: 999,
                mtime: 999,
                flags: 0,
                perm: Perm::OPEN,
                stamps: Default::default(),
            },
            Change::Upsert {
                path: b"/sort/new.txt".to_vec(),
                size: 3,
                mtime: 2,
                flags: 0,
                perm: Perm::OPEN,
                stamps: Default::default(),
            },
            Change::Remove { path: b"/sort/file8.txt".to_vec() },
        ];
        index = index.apply(&edits).0;
        cache.update(&index, 0, &[changed]);
        compare(&mut cache, &index, 0);
        assert_eq!(cache.builds, builds);
        assert_eq!(cache.patches, KEYS.len() as u64, "each order is put right once, when it is needed");
        let directory = std::env::temp_dir().join(format!("ev-sort-orders-{}", std::process::id()));
        std::fs::create_dir_all(&directory).unwrap();
        let source = directory.join("index");
        std::fs::write(&source, b"source fingerprint").unwrap();
        // A failed optional snapshot must not leave disk space occupied by its temporary file.
        let blocked = directory.join(format!("sort-{}.db", cache.entries[0].key.code()));
        std::fs::create_dir(&blocked).unwrap();
        assert!(cache.save(&directory, &source, &index, 0).is_err());
        assert!(!crate::savefile::temporary(&blocked).exists());
        std::fs::remove_dir(&blocked).unwrap();
        cache.save(&directory, &source, &index, 0).unwrap();
        let mut restored = MetadataOrders::default();
        restored.load(&directory, &source, &index, 0);
        compare(&mut restored, &index, 0);
        assert_eq!(restored.builds, 0);
        std::fs::write(directory.join("sort-8.db"), b"broken").unwrap();
        let mut damaged = MetadataOrders::default();
        damaged.load(&directory, &source, &index, 0);
        compare(&mut damaged, &index, 0);
        assert_eq!(damaged.builds, 1);
        let compacted = index.compact();
        compare(&mut cache, &compacted, 1);
        assert_eq!(cache.builds, builds + KEYS.len() as u64);
        let _ = std::fs::remove_dir_all(directory);
    }
    /// An order made from the name order is the one a full sort gives.
    #[test]
    fn orders_made_from_the_name_order_match_normal_sorts() {
        let mut builder = IndexBuilder::new();
        let root = builder.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
        for n in 0..300usize {
            let name = format!(
                "{}{}{}",
                ["b", "A", "é", "10 "][n % 4],
                n % 13,
                ["", ".txt", ".TXT", ".é", "."][n % 5]
            );
            let stamps = Stamps {
                created: n as i64 % 7 - 3,
                accessed: if n % 9 == 0 { i64::MIN } else { n as i64 % 5 },
                attrs: (n % 4) as u32,
                ..Default::default()
            };
            let size = if n % 50 == 0 { u64::MAX >> 1 } else { n as u64 % 6 };
            let flags = if n % 11 == 0 { FLAG_DIR } else { 0 };
            builder
                .push_full(name.as_bytes(), root, size, n as i64 % 3 - 1, flags, Perm::OPEN, stamps)
                .unwrap();
        }
        let index = builder.build().apply(&[Change::Remove { path: b"/b0".to_vec() }]).0;
        let names = index.name_order();
        for key in KEYS {
            let mut plain: Vec<u32> = (0..index.len() as u32).filter(|&id| !index.is_deleted(id)).collect();
            index.sort_hits_mixed(&mut plain, key, false, &|_| None, None, true);
            assert_eq!(names.by_field(&index, key).unwrap(), plain, "{key:?}");
        }
        assert!(names.by_field(&index, SortKey::Name).is_none());
        compare_with(&mut MetadataOrders::default(), &index, 0, Some(&names));
    }

    /// Batches that come while nobody sorts are only noted; the order is right again when it is next asked for, and when
    /// it is saved.
    #[test]
    fn orders_nobody_asks_for_cost_nothing_until_they_are_needed() {
        let mut index = sample(400);
        let mut cache = MetadataOrders::default();
        compare(&mut cache, &index, 0);
        let builds = cache.builds;
        for round in 0..200u64 {
            let paths: Vec<Vec<u8>> = (0..5)
                .map(|n| format!("/sort/file{}.txt", (round * 7 + n * 13) % 420 * 2).into_bytes())
                .collect();
            let edits: Vec<Change> = paths
                .iter()
                .enumerate()
                .map(|(n, path)| {
                    if (round as usize + n).is_multiple_of(4) {
                        return Change::Remove { path: path.clone() };
                    }
                    Change::Upsert {
                        path: path.clone(),
                        size: round * 31 % 23,
                        mtime: (round * 17 % 13) as i64,
                        flags: 0,
                        perm: Perm::OPEN,
                        stamps: Default::default(),
                    }
                })
                .collect();
            let known = index.find_paths(&paths.iter().map(Vec::as_slice).collect::<Vec<_>>());
            index = index.apply(&edits).0;
            cache.update(&index, 0, &known.into_iter().flatten().collect::<Vec<_>>());
        }
        assert_eq!(cache.patches, 0);
        compare(&mut cache, &index, 0);
        assert_eq!((cache.builds, cache.patches), (builds, KEYS.len() as u64));
        // Half of it changed: sorted again when it is needed.
        let mut large = sample(80_000);
        let mut hits = large.search("", SearchOptions::default());
        assert!(cache.order(&large, SortKey::Size, false, 1, &mut hits, None, true, None));
        let half: Vec<u32> = (0..40_000).collect();
        large = large.apply(&[Change::Remove { path: b"/sort/file8.txt".to_vec() }]).0;
        cache.update(&large, 1, &half);
        assert!(cache.entries.is_empty());
    }

    #[test]
    #[ignore = "manual broad-search/update benchmark"]
    fn benchmark_incremental_orders() {
        let mut index = sample(1_000_000);
        let mut cache = MetadataOrders::default();
        let mut hits = index.search("", SearchOptions::default());
        let start = std::time::Instant::now();
        index.sort_hits(&mut hits, SortKey::Attributes, false);
        let normal = start.elapsed();
        cache.order(&index, SortKey::Attributes, false, 0, &mut hits, None, true, None);
        let start = std::time::Instant::now();
        cache.order(&index, SortKey::Attributes, false, 0, &mut hits, None, true, None);
        let warm = start.elapsed();
        let changed = index.find_paths(&[b"/sort/file4.txt"])[0].unwrap();
        index = index
            .apply(&[Change::Upsert {
                path: b"/sort/file4.txt".to_vec(),
                size: 4,
                mtime: 44,
                flags: 0,
                perm: Perm::OPEN,
                stamps: Stamps { attrs: 8, ..Default::default() },
            }])
            .0;
        let start = std::time::Instant::now();
        cache.update(&index, 0, &[changed]);
        let patch = start.elapsed();
        let start = std::time::Instant::now();
        cache.order(&index, SortKey::Attributes, false, 0, &mut hits, None, true, None);
        let updated = start.elapsed();
        let mut expected = hits.clone();
        index.sort_hits(&mut expected, SortKey::Attributes, false);
        assert_eq!(hits, expected);
        println!(
            "normal={normal:?} warm={warm:?} patch={patch:?} after_update={updated:?} builds={} patches={}",
            cache.builds, cache.patches
        );
    }
}
