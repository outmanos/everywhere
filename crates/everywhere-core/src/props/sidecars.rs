//! The `.metadata.efu` files of an index: found, read once and again when they change, and put over what a file's own
//! contents gave. The service finds the entries a metadata file names (`covers`), has their properties read again when it
//! changes (`refresh` says which), and puts the values in (`overlay`). Who may see them is `Index::can_read_props`.

use std::collections::{HashMap, HashSet};
use std::sync::Arc;

use super::Props;
use super::metadata::{Metadata, overlay};
use crate::Index;

/// How the files are looked at: the service does it with the rights it has, and refuses what is not a plain file.
pub trait SidecarIo {
    /// The file's size and write time (nanoseconds), or `None` when it is not a plain file or cannot be looked at.
    fn stamp(&self, path: &[u8]) -> Option<(u64, i64)>;
    /// At most `metadata::MAX_BYTES` of the file.
    fn read(&self, path: &[u8]) -> Option<Vec<u8>>;
    /// What the file says.
    fn metadata(&self, path: &[u8]) -> Metadata {
        Metadata::parse(&self.read(path).unwrap_or_default())
    }
}

/// What the rows of all the metadata files may take in memory at once; the rest are left out (anyone may make them, and
/// short rows take many times their length).
const MAX_HELD_BYTES: usize = 256 << 20;

/// What the paths of the metadata files and of their folders may take together; the files after that are left out. A
/// folder's path can have tens of thousands of bytes, and an empty file in each of many folders costs nothing.
const MAX_PATH_BYTES: usize = 64 << 20;

#[derive(Debug)]
struct Seen {
    stamp: (u64, i64),
    metadata: Arc<Metadata>,
    /// What its rows take in memory, for the budget.
    bytes: usize,
    /// The folder as `Index::find_paths` looks it up, to find the entries again in the next index.
    folder: Vec<u8>,
}

#[derive(Debug)]
pub struct Sidecars {
    /// The most their rows may take together.
    limit: usize,
    version: Option<u64>,
    /// Each metadata file's path.
    seen: HashMap<Vec<u8>, Seen>,
    /// Folder entry to its metadata file.
    folders: HashMap<u32, Arc<Metadata>>,
    /// The entries some metadata file names.
    covered: HashSet<u32>,
}

/// How much of paths is looked up at once: each row's holds the whole path of its folder.
const MAX_LOOKUP: usize = 32 << 20;

/// The entries the rows of each metadata file name, one list per file given as (its folder as a lookup path, its rows).
/// One search of the index for as many paths as `most` bytes hold.
fn named(index: &Index, jobs: &[(&[u8], &Metadata)], most: usize) -> Vec<Vec<u32>> {
    let mut out = vec![Vec::new(); jobs.len()];
    let mut look = |paths: &mut Vec<(usize, Vec<u8>)>| {
        let refs: Vec<&[u8]> = paths.iter().map(|(_, path)| path.as_slice()).collect();
        for ((job, _), id) in paths.iter().zip(index.find_paths(&refs)) {
            out[*job].extend(id.filter(|&id| !index.is_deleted(id)));
        }
        paths.clear();
    };
    let mut paths: Vec<(usize, Vec<u8>)> = Vec::new();
    let mut held = 0;
    for (job, (folder, metadata)) in jobs.iter().enumerate() {
        for name in metadata.written() {
            let Some(relative) = super::metadata::key(name) else { continue };
            let mut path = folder.to_vec();
            if path.last() != Some(&b'/') {
                path.push(b'/');
            }
            path.extend_from_slice(relative.as_bytes());
            held += path.len();
            paths.push((job, path));
            if held > most {
                look(&mut paths);
                held = 0;
            }
        }
    }
    if !paths.is_empty() {
        look(&mut paths);
    }
    out
}

/// Each folder with a metadata file and that file's path, in the order of the index: as many as `most` bytes hold.
fn metadata_paths(index: &Index, most: usize) -> Vec<(u32, Vec<u8>)> {
    let mut files: Vec<(u32, u32)> = index.metadata_files().iter().map(|(&d, &f)| (d, f)).collect();
    files.sort_unstable_by_key(|&(_, file)| file);
    let mut held = 0;
    files
        .into_iter()
        .map(|(folder, file)| (folder, index.path_bytes(file)))
        .take_while(|(_, path)| {
            held += 2 * path.len(); // and its folder's
            held <= most
        })
        .collect()
}

impl Default for Sidecars {
    fn default() -> Self {
        Sidecars::with_limit(MAX_HELD_BYTES)
    }
}

impl Sidecars {
    /// Metadata files whose rows take no more than `limit` bytes together.
    pub fn with_limit(limit: usize) -> Self {
        Sidecars {
            limit,
            version: None,
            seen: HashMap::new(),
            folders: HashMap::new(),
            covered: HashSet::new(),
        }
    }

    /// Looks for the metadata files of `index` (snapshot `version`) again when it is another snapshot. Returns the
    /// entries whose values are new, changed or gone since the last look: their properties are to be read again.
    pub fn refresh(&mut self, index: &Index, version: u64, io: &dyn SidecarIo) -> Vec<u32> {
        if self.version == Some(version) {
            return Vec::new();
        }
        self.version = Some(version);
        // Each metadata file now: where, what it says, and whether that is new or changed.
        struct Now {
            path: Vec<u8>,
            folder_id: u32,
            folder: Vec<u8>,
            stamp: (u64, i64),
            metadata: Arc<Metadata>,
            bytes: usize,
            changed: bool,
        }
        let mut now: Vec<Now> = Vec::new();
        let mut held = 0usize;
        let mut old_of_changed: Vec<(Vec<u8>, Arc<Metadata>)> = Vec::new();
        // In the order of the index, so what a full budget leaves out does not change from one look to the next.
        for (folder_id, path) in metadata_paths(index, MAX_PATH_BYTES) {
            let Some(stamp) = io.stamp(&path) else { continue };
            let folder = index.lookup_path(folder_id);
            let (metadata, bytes, changed) = match self.seen.remove(&path) {
                Some(old) if old.stamp == stamp => {
                    held += old.bytes;
                    (old.metadata, old.bytes, false)
                }
                old => {
                    if let Some(old) = old {
                        old_of_changed.push((old.folder, old.metadata));
                    }
                    let mut metadata = io.metadata(&path);
                    // Anyone can put a metadata file in their folders: what all of them take together is bounded.
                    if held + metadata.heap_bytes() > self.limit {
                        metadata = Metadata::default();
                    }
                    let bytes = metadata.heap_bytes();
                    held += bytes;
                    (Arc::new(metadata), bytes, true)
                }
            };
            now.push(Now { path, folder_id, folder, stamp, metadata, bytes, changed });
        }
        // What was seen and is not there now is gone.
        let gone: Vec<(Vec<u8>, Arc<Metadata>)> =
            self.seen.drain().map(|(_, old)| (old.folder, old.metadata)).collect();
        let current: Vec<(&[u8], &Metadata)> =
            now.iter().map(|n| (n.folder.as_slice(), n.metadata.as_ref())).collect();
        let current_named = named(index, &current, MAX_LOOKUP);
        let before: Vec<(&[u8], &Metadata)> =
            old_of_changed.iter().chain(gone.iter()).map(|(f, m)| (f.as_slice(), m.as_ref())).collect();
        let mut changed: HashSet<u32> = named(index, &before, MAX_LOOKUP).into_iter().flatten().collect();
        self.folders.clear();
        self.covered.clear();
        for (n, ids) in now.iter().zip(current_named) {
            self.covered.extend(ids.iter().copied());
            if n.changed {
                changed.extend(ids);
            }
            self.folders.insert(n.folder_id, Arc::clone(&n.metadata));
        }
        self.seen = now
            .into_iter()
            .map(|n| {
                (n.path, Seen { stamp: n.stamp, metadata: n.metadata, bytes: n.bytes, folder: n.folder })
            })
            .collect();
        let mut changed: Vec<u32> = changed.into_iter().collect();
        changed.sort_unstable();
        changed
    }

    /// The metadata files `refresh` looks at, in its order.
    pub fn files(index: &Index) -> Vec<Vec<u8>> {
        metadata_paths(index, MAX_PATH_BYTES).into_iter().map(|(_, path)| path).collect()
    }

    /// Whether `refresh` saw this file as it is now, and need not read it.
    pub fn has_seen(&self, path: &[u8], stamp: (u64, i64)) -> bool {
        self.seen.get(path).is_some_and(|seen| seen.stamp == stamp)
    }

    /// What the rows of all the files may take in memory.
    pub fn limit(&self) -> usize {
        self.limit
    }

    /// The snapshot `refresh` last looked at.
    pub fn version(&self) -> Option<u64> {
        self.version
    }

    /// Whether no metadata file was found when `refresh` last looked.
    pub fn is_empty(&self) -> bool {
        self.seen.is_empty()
    }

    /// Whether some metadata file names entry `id`.
    pub fn covers(&self, id: u32) -> bool {
        self.covered.contains(&id)
    }

    /// Puts the values the metadata files above entry `id` give into `props`, nearest first. Returns whether any was set.
    pub fn overlay(&self, index: &Index, id: u32, props: &mut Props) -> bool {
        if self.folders.is_empty() {
            return false;
        }
        // Most entries have no metadata file above them: find that out without building any names.
        let mut above = index.parent(id);
        let mut any = false;
        while let Some(folder) = above {
            if self.folders.contains_key(&folder) {
                any = true;
                break;
            }
            above = index.parent(folder);
        }
        if !any {
            return false;
        }
        let mut names = vec![String::from_utf8_lossy(index.name(id)).into_owned()];
        let mut found: Vec<(&Metadata, String)> = Vec::new();
        let mut at = index.parent(id);
        while let Some(folder) = at {
            at = index.parent(folder);
            let relative = names.iter().rev().cloned().collect::<Vec<_>>().join("/");
            names.push(String::from_utf8_lossy(index.name(folder)).into_owned());
            if let Some(metadata) = self.folders.get(&folder) {
                found.push((metadata.as_ref(), relative));
            }
        }
        overlay(props, found.iter().map(|(m, name)| (*m, name.as_str())))
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::{FLAG_DIR, IndexBuilder, NO_PARENT};
    use std::cell::RefCell;

    /// Files held in memory: path to (stamp, text).
    #[derive(Default)]
    struct Fake(RefCell<HashMap<Vec<u8>, Held>>);

    /// A file's stamp and text.
    type Held = ((u64, i64), String);

    /// The key of a path: Windows joins names with `\`.
    fn slashed(path: &[u8]) -> Vec<u8> {
        path.iter().map(|&byte| if byte == b'\\' { b'/' } else { byte }).collect()
    }

    impl SidecarIo for Fake {
        fn stamp(&self, path: &[u8]) -> Option<(u64, i64)> {
            self.0.borrow().get(&slashed(path)).map(|f| f.0)
        }
        fn read(&self, path: &[u8]) -> Option<Vec<u8>> {
            self.0.borrow().get(&slashed(path)).map(|f| f.1.clone().into_bytes())
        }
    }

    fn sample() -> Index {
        let mut b = IndexBuilder::new();
        let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap(); // 0
        let music = b.push(b"music", root, 0, 0, FLAG_DIR).unwrap(); // 1
        b.push(b".metadata.efu", music, 5, 1, 0).unwrap(); // 2
        b.push(b"song.txt", music, 5, 1, 0).unwrap(); // 3
        b.push(b"other.txt", music, 5, 1, 0).unwrap(); // 4
        let deep = b.push(b"deep", music, 0, 0, FLAG_DIR).unwrap(); // 5
        b.push(b"track.txt", deep, 5, 1, 0).unwrap(); // 6
        b.build()
    }

    #[cfg(unix)] // spells paths with `/`
    #[test]
    fn many_metadata_files_in_deep_folders_are_left_out_past_a_limit() {
        let mut b = IndexBuilder::new();
        let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
        for i in 0..100 {
            let folder = b.push(format!("{i:0100}").as_bytes(), root, 0, 0, FLAG_DIR).unwrap();
            b.push(b".metadata.efu", folder, 0, 1, 0).unwrap();
        }
        let index = b.build();
        let some = metadata_paths(&index, 10 * 2 * 115);
        assert_eq!(some.len(), 10);
        assert_eq!(some[0], (1, [b"/".as_slice(), &[b'0'; 100], b"/.metadata.efu"].concat()));
        assert_eq!(Sidecars::files(&index).len(), 100);
    }

    #[test]
    fn values_come_from_the_nearest_file_and_changes_say_what_to_read_again() {
        let index = sample();
        let io = Fake::default();
        let file = b"/music/.metadata.efu".to_vec();
        io.0.borrow_mut().insert(
            file.clone(),
            ((10, 1), "Filename,Title\nsong.txt,First\ndeep/track.txt,Far\ndeep,Shelf\n".into()),
        );
        let mut sidecars = Sidecars::default();
        let first = sidecars.refresh(&index, 1, &io);
        assert_eq!(first, vec![3, 5, 6]);
        assert!(sidecars.covers(3) && sidecars.covers(6) && sidecars.covers(5) && !sidecars.covers(4));
        fn title(sidecars: &Sidecars, index: &Index, id: u32) -> Option<String> {
            let mut props = Props::default();
            sidecars.overlay(index, id, &mut props);
            props.title.map(|t| t.to_string())
        }
        assert_eq!(title(&sidecars, &index, 3).as_deref(), Some("First"));
        assert_eq!(title(&sidecars, &index, 6).as_deref(), Some("Far"));
        assert_eq!(title(&sidecars, &index, 5).as_deref(), Some("Shelf"));
        assert_eq!(title(&sidecars, &index, 4), None);
        // The same snapshot, or the same file again: nothing to read again.
        assert!(sidecars.refresh(&index, 1, &io).is_empty());
        assert!(sidecars.refresh(&index, 2, &io).is_empty());
        // Edited: what the old and the new file name is read again.
        io.0.borrow_mut().insert(file.clone(), ((12, 2), "Filename,Title\nother.txt,Second\n".into()));
        assert_eq!(sidecars.refresh(&index, 3, &io), vec![3, 4, 5, 6]);
        assert_eq!(title(&sidecars, &index, 4).as_deref(), Some("Second"));
        assert_eq!(title(&sidecars, &index, 3), None);
        // Gone: what it gave is read again, and nothing covers.
        io.0.borrow_mut().remove(&file);
        assert_eq!(sidecars.refresh(&index, 4, &io), vec![4]);
        assert!(!sidecars.covers(4));
    }

    #[test]
    fn metadata_files_past_the_budget_are_left_out() {
        let index = sample();
        let io = Fake::default();
        io.0.borrow_mut()
            .insert(b"/music/.metadata.efu".to_vec(), ((10, 1), "Filename,Title\nsong.txt,First\n".into()));
        let mut small = Sidecars::with_limit(10);
        assert!(
            small.refresh(&index, 1, &io).is_empty(),
            "nothing is read again for a file too big for the budget"
        );
        assert!(!small.covers(3));
        let mut enough = Sidecars::with_limit(1000);
        assert_eq!(enough.refresh(&index, 1, &io), vec![3]);
        // It is the memory that counts: a file of a kilobyte with 300 rows takes fifty times that.
        let rows: String = (0..300).map(|n| format!("{n:x}\n")).collect();
        io.0.borrow_mut()
            .insert(b"/music/.metadata.efu".to_vec(), ((10, 2), format!("Filename\nsong.txt\n{rows}")));
        assert!(enough.refresh(&index, 2, &io).contains(&3), "what the old one named");
        assert!(!enough.covers(3));
    }

    /// Looked up a few at a time, the rows still find their entries, each for its own file.
    #[test]
    fn many_rows_are_looked_up_in_parts() {
        let index = sample();
        let near = Metadata::parse(b"Filename\nsong.txt\nnothing\nother.txt\ndeep\n");
        let far = Metadata::parse(b"Filename\nmusic/deep/track.txt\nmusic\n");
        let jobs: [(&[u8], &Metadata); 2] = [(b"/music", &near), (b"/", &far)];
        for most in [0, 20, 1 << 20] {
            assert_eq!(named(&index, &jobs, most), [vec![3, 4, 5], vec![6, 1]]);
        }
        assert_eq!(named(&index, &[], 0), Vec::<Vec<u32>>::new());
    }
}
