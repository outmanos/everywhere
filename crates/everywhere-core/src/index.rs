//! The in-memory index: one contiguous pool of names plus parallel arrays of
//! fixed-size fields. An entry is identified by its position (`u32`).
//!
//! Names are stored as the platform's encoded bytes (raw bytes on Unix, WTF-8 on
//! Windows), each followed by a NUL, so one substring scan can run over the whole pool.

use std::collections::{HashMap, HashSet};
use std::ops::Range;

use rayon::prelude::*;

use crate::mounts::{Away, Reach};

/// Parent value of an entry that has no parent (an indexed root).
pub const NO_PARENT: u32 = u32::MAX;
/// The entry is a directory.
/// The fields an index may leave out (Options > Indexes "Index date created" and the like, off): their arrays are
/// empty and the values are read from the disk when asked for, as Everything does.
pub mod omit {
    pub const CREATED: u8 = 1;
    pub const ACCESSED: u8 = 2;
    pub const ATTRIBUTES: u8 = 4;
    /// File size (Everything's smallest memory recipe); folder totals are then not kept.
    pub const SIZE: u8 = 8;
    pub const MODIFIED: u8 = 16;
    pub const ALL: u8 = CREATED | ACCESSED | ATTRIBUTES | SIZE | MODIFIED;
}

pub const FLAG_DIR: u8 = 1;
/// The entry is a symbolic link (never followed).
pub const FLAG_SYMLINK: u8 = 2;
/// A folder a file list or network index implies but does not list (`X:` and `X:\Listed` for `X:\Listed\a.txt`). It
/// holds its entries' paths and is never found by a search, as in Everything.
pub const FLAG_IMPLIED: u8 = 0x40;
/// The entry was removed after the index was built. It is skipped by searches and
/// dropped by `Index::compact`.
pub const FLAG_DELETED: u8 = 0x80;

/// Windows file attribute bits, which `attributes:` matches. Sources without them get
/// the closest equivalents derived from the name, mode and kind (see `Index::attributes`).
pub mod attr {
    pub const READONLY: u32 = 0x1;
    pub const HIDDEN: u32 = 0x2;
    pub const SYSTEM: u32 = 0x4;
    pub const DIRECTORY: u32 = 0x10;
    pub const ARCHIVE: u32 = 0x20;
    pub const NORMAL: u32 = 0x80;
    pub const TEMPORARY: u32 = 0x100;
    pub const SPARSE: u32 = 0x200;
    pub const REPARSE_POINT: u32 = 0x400;
    pub const COMPRESSED: u32 = 0x800;
    pub const OFFLINE: u32 = 0x1000;
    pub const NOT_CONTENT_INDEXED: u32 = 0x2000;
    pub const ENCRYPTED: u32 = 0x4000;
    pub const INTEGRITY_STREAM: u32 = 0x8000;
    pub const NO_SCRUB_DATA: u32 = 0x20000;
    pub const RECALL_ON_OPEN: u32 = 0x40000;
    pub const PINNED: u32 = 0x80000;
    pub const UNPINNED: u32 = 0x100000;
    pub const RECALL_ON_DATA_ACCESS: u32 = 0x400000;
}

/// The times and attributes beyond last-write that a file system may know. A time of 0
/// means unknown, as for last-write; attributes of 0 mean "derive them" (see `Index::attributes`).
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub struct Stamps {
    /// Date created (birth time), as a FILETIME.
    pub created: i64,
    pub accessed: i64,
    /// Date changed: when the entry's metadata last changed (Unix ctime, NTFS MFT change time).
    pub changed: i64,
    pub attrs: u32,
    /// When this index last added or changed the entry, in seconds since 1970; 0 if it has not
    /// since it was read. Set by `Index::apply`, never by the readers.
    pub recent: u32,
}

/// Who owns an entry and its Unix permission bits (the low 12 bits of the mode).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub struct Perm {
    pub uid: u32,
    pub gid: u32,
    pub mode: u16,
}

impl Perm {
    /// Readable and searchable by everyone: for sources with no Unix permissions.
    pub const OPEN: Perm = Perm { uid: 0, gid: 0, mode: 0o777 };

    /// Whether a caller may both list and enter a directory with these permissions.
    fn lets_in(&self, uid: u32, gids: &[u32]) -> bool {
        let bits = if uid == self.uid {
            self.mode >> 6
        } else if gids.contains(&self.gid) {
            self.mode >> 3
        } else {
            self.mode
        };
        uid == 0 || bits & 0o5 == 0o5
    }
}

/// Who may read a file list, as its file and the folders above it say. The entries of a list have no owner or mode of
/// their own, so these stand in for them (docs/decisions/0018).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ListRights {
    /// Every folder above the list file, with its access control list if it has one.
    pub folders: Vec<crate::acl::Rights>,
    /// The list file itself.
    pub file: crate::acl::Rights,
}

impl ListRights {
    /// Whether the caller may enter every folder above the list and read it.
    pub fn lets_read(&self, uid: u32, gids: &[u32]) -> bool {
        let allowed = |rights: &crate::acl::Rights, need| crate::acl::grants(rights, uid, gids, need);
        self.folders.iter().all(|folder| allowed(folder, crate::acl::LIST_AND_ENTER))
            && allowed(&self.file, crate::acl::READ)
    }
}

/// The entries of one file list in an index: a tree of its own, with a `/` that is not the machine's. They keep
/// following one another, as nothing is ever added to the tree.
#[derive(Debug, Clone)]
pub(crate) struct ListTree {
    /// Which list it is, by the number whoever added it gave.
    pub(crate) source: u32,
    pub(crate) ids: std::ops::Range<u32>,
    pub(crate) rights: std::sync::Arc<ListRights>,
}

/// Which entries one caller is allowed to see: those inside directories the caller
/// can list and reach. Built by `Index::visible_to`; valid for that index only.
#[derive(Debug, Default)]
pub struct Visibility {
    /// For each entry: it is a directory the caller can list, and so can every ancestor.
    open: Vec<bool>,
    /// The top folders of the mounts the caller cannot get to.
    out_of_reach: Vec<u32>,
}

impl Visibility {
    /// Whether this says of every entry `before` knows what `before` does.
    pub fn extends(&self, before: &Visibility) -> bool {
        self.open.starts_with(&before.open) && self.out_of_reach == before.out_of_reach
    }
}

/// A change to apply to a built index.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Change {
    /// The path exists now with these properties: created, modified or moved in.
    Upsert { path: Vec<u8>, size: u64, mtime: i64, flags: u8, perm: Perm, stamps: Stamps },
    /// The path no longer exists.
    Remove { path: Vec<u8> },
    /// Something was put in this folder or taken out, which gave the folder itself a new date. Not a change of its own:
    /// it is not journaled and does not count as a recent one. Ignored for a folder that is not in the index.
    Dates { path: Vec<u8>, mtime: i64, stamps: Stamps },
}

impl Change {
    /// What it is about.
    pub fn path(&self) -> &[u8] {
        let (Self::Upsert { path, .. } | Self::Remove { path } | Self::Dates { path, .. }) = self;
        path
    }
}

#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub struct ApplyStats {
    pub added: u64,
    pub updated: u64,
    /// Entries removed, counting everything below a removed directory.
    pub removed: u64,
    /// Changes whose parent directory is not in the index.
    pub unresolved: u64,
}

/// Marks an entry of the volume labels that holds a network index host rather than a label.
const NETWORK_HOST_MARK: char = '\u{1}';

#[derive(Debug, Default)]
pub struct Index {
    pub(crate) names: Vec<u8>,
    /// `names` with ASCII letters lowercased; same offsets. Not persisted.
    pub(crate) names_folded: Vec<u8>,
    /// Start of each name in `names_folded`, when folding changed any name's length;
    /// otherwise the folded names sit at the same offsets as `name_off`. Not persisted.
    pub(crate) fold_off: Option<Vec<u32>>,
    /// Start of each name in `names`; one extra entry at the end.
    pub(crate) name_off: Vec<u32>,
    pub(crate) parent: Vec<u32>,
    /// What the long paths of folders take together (`LONG_PATHS`), those removed since the last rescan included.
    pub(crate) long_paths: usize,
    pub(crate) size: Vec<u64>,
    /// Last write time as a Windows FILETIME (100 ns ticks since 1601-01-01 UTC).
    pub(crate) mtime: Vec<i64>,
    pub(crate) created: Vec<i64>,
    pub(crate) accessed: Vec<i64>,
    pub(crate) changed: Vec<i64>,
    /// Stored Windows attributes; 0 where the source has none.
    pub(crate) attrs: Vec<u32>,
    /// Seconds since 1970 of the last change this index saw; 0 when none.
    pub(crate) recent: Vec<u32>,
    /// The fields left out (`omit`): `created`, `accessed` or `attrs` is then empty.
    pub(crate) omitted: u8,
    pub(crate) flags: Vec<u8>,
    /// Index into `perms` for each entry.
    pub(crate) perm: Vec<u16>,
    /// The distinct owner and permission combinations in use.
    pub(crate) perms: Vec<Perm>,
    /// Index into `acls` for each entry; 0 when no access control list was read for it.
    pub(crate) acl: Vec<u32>,
    /// The distinct access control lists, as the bytes of `system.posix_acl_access`; a value `n` in
    /// `acl` means `acls[n - 1]`.
    pub(crate) acls: Vec<Vec<u8>>,
    /// Per root entry (an indexed mount point) the file system label, when one could be read.
    pub(crate) volume_labels: Vec<(u32, Box<str>)>,
    /// The entries that came from file lists. What they name may be on this machine under the same path, so they are
    /// never found by path, never changed by what happens on the disk, and never a reason to look at the disk.
    /// Not persisted: saving leaves these entries out.
    pub(crate) lists: Vec<ListTree>,
    /// The trees of network mounts: found by path as any other, but a server answers for them, so their files are never
    /// a reason to look at the disk (docs/decisions/0019). Not persisted (`mark_network`).
    pub(crate) network: Vec<Range<u32>>,
    /// The paths that must not be looked at, whether or not what is there is in the index. Not persisted.
    pub(crate) away: std::sync::Arc<Away>,
    /// Who may get to each mount; `None` in an index of anything else, whose trees are open to all as far as their own
    /// entries say. Not persisted.
    pub(crate) reach: Option<std::sync::Arc<Reach>>,
    /// Worked out from the above on first use and kept (see `query::Derived`). Not persisted.
    pub(crate) derived: crate::query::Derived,
    /// Entries by folder and name, for an index that keeps them (`keep_children`). Not persisted.
    pub(crate) children: Option<Box<crate::children::Children>>,
}

/// A copy of the entries; what was worked out from them (`derived`) is worked out again when the copy needs it.
impl Clone for Index {
    fn clone(&self) -> Self {
        Self {
            names: self.names.clone(),
            names_folded: self.names_folded.clone(),
            fold_off: self.fold_off.clone(),
            name_off: self.name_off.clone(),
            parent: self.parent.clone(),
            size: self.size.clone(),
            mtime: self.mtime.clone(),
            created: self.created.clone(),
            accessed: self.accessed.clone(),
            changed: self.changed.clone(),
            attrs: self.attrs.clone(),
            recent: self.recent.clone(),
            omitted: self.omitted,
            flags: self.flags.clone(),
            perm: self.perm.clone(),
            perms: self.perms.clone(),
            acl: self.acl.clone(),
            acls: self.acls.clone(),
            volume_labels: self.volume_labels.clone(),
            lists: self.lists.clone(),
            network: self.network.clone(),
            away: self.away.clone(),
            reach: self.reach.clone(),
            derived: Default::default(),
            children: self.children.clone(),
            long_paths: self.long_paths,
        }
    }
}

impl Index {
    pub fn len(&self) -> usize {
        self.parent.len()
    }

    /// Bytes the names take, each with the byte that ends it.
    #[cfg(target_os = "linux")]
    pub(crate) fn name_bytes(&self) -> usize {
        self.names.len()
    }

    /// Whether the entry came from a file list (`with_list`) and not from this machine's disks.
    pub fn is_listed(&self, id: u32) -> bool {
        self.lists.iter().any(|list| list.ids.contains(&id))
    }

    /// Whether the entry is on a network mount in the index.
    pub fn is_network(&self, id: u32) -> bool {
        self.network.iter().any(|ids| ids.contains(&id))
    }

    /// Whether the entry's path is never to be looked at for what it is an entry of: a file list names it, or a server
    /// would have to answer.
    pub fn is_untouched(&self, id: u32) -> bool {
        self.is_listed(id) || self.is_network(id)
    }

    /// The same, for a folder on this machine's disks too: another network mount may be on it.
    pub fn is_away(&self, id: u32) -> bool {
        self.is_untouched(id)
            || !self.away.is_empty() && self.is_dir(id) && self.away.holds(&self.path_bytes(id))
    }

    /// The paths nothing is to be asked of.
    pub fn away(&self) -> &Away {
        &self.away
    }

    /// Says which paths are not to be looked at.
    pub fn set_away(&mut self, away: std::sync::Arc<Away>) {
        self.away = away;
    }

    /// Says who may get to each mount. A mount it does not know is shown to root only.
    pub fn set_reach(&mut self, reach: std::sync::Arc<Reach>) {
        self.reach = Some(reach);
    }

    pub fn reach(&self) -> Option<&std::sync::Arc<Reach>> {
        self.reach.as_ref()
    }

    /// Marks the trees whose roots are at these mount points as those of network mounts.
    pub fn mark_network(&mut self, points: &[Vec<u8>]) {
        self.network.clear();
        for root in (0..self.len() as u32).filter(|&id| self.parent[id as usize] == NO_PARENT) {
            if self.is_deleted(root) || !points.iter().any(|point| point == self.name(root)) {
                continue;
            }
            // Such a tree is put in whole and never changed, so its entries follow one another.
            let end = (root + 1..self.len() as u32)
                .find(|&id| !(root..id).contains(&self.parent[id as usize]))
                .unwrap_or(self.len() as u32);
            self.network.push(root..end);
        }
    }

    /// The network mounts in the index: mount point, number of entries, and size of the names.
    pub fn network_trees(&self) -> Vec<(Vec<u8>, usize, usize)> {
        let size = |ids: &Range<u32>| ids.clone().map(|id| self.name(id).len() + 1).sum();
        self.network.iter().map(|ids| (self.name(ids.start).to_vec(), ids.len(), size(ids))).collect()
    }

    /// The index with the entries of file list `source` beside its own, shown to those `rights` lets read the list.
    /// Without room for them the index comes back as it was.
    pub fn with_list(self, source: u32, list: &Index, rights: ListRights) -> Result<Index, Box<Index>> {
        let mut index = self.joined(list)?;
        let ids = (index.len() - list.len()) as u32..index.len() as u32;
        index.lists.push(ListTree { source, ids, rights: std::sync::Arc::new(rights) });
        Ok(index)
    }

    /// The index with the file lists and network mounts of `old` beside its own entries: what a rescan of the disks
    /// keeps of the index it replaces. Without room for them the index comes back as it was.
    pub fn with_lists_of(self, old: &Index) -> Result<Index, Box<Index>> {
        if old.lists.is_empty() && old.network.is_empty() {
            return Ok(self);
        }
        self.joined(&old.without(&|id| !old.is_untouched(id)))
    }

    /// The index with every tree of `other` beside its own. Without room for them the index comes back as it was.
    pub fn joined(self, other: &Index) -> Result<Index, Box<Index>> {
        // What `push_full_acl` can refuse of entries that are in an index already.
        if self.len() + other.len() >= u32::MAX as usize - 1
            || self.names.len() + other.names.len() > u32::MAX as usize
        {
            return Err(Box::new(self));
        }
        let mut builder = IndexBuilder::edit(self);
        let whole = builder.append(other);
        debug_assert!(whole.is_ok(), "{whole:?}");
        Ok(builder.build())
    }

    /// The index without file list `source` and without removed entries, and where each entry went (as
    /// `compact_with_map`).
    pub fn without_list(&self, source: u32) -> (Index, Vec<u32>) {
        let gone = self.lists.iter().find(|list| list.source == source).map(|list| list.ids.clone());
        self.rebuild(&|id| gone.as_ref().is_some_and(|ids| ids.contains(&id)))
    }

    /// Says anew who may see the entries of file list `source`.
    pub fn set_list_rights(&mut self, source: u32, rights: ListRights) {
        let rights = std::sync::Arc::new(rights);
        self.lists.iter_mut().filter(|l| l.source == source).for_each(|l| l.rights = rights.clone());
    }

    pub fn has_lists(&self) -> bool {
        !self.lists.is_empty()
    }

    /// The index with only what is on this machine.
    pub fn without_lists(&self) -> Index {
        self.rebuild(&|id| self.is_listed(id)).0
    }

    /// The file system label of the volume entry `id` is on, when one was read.
    pub fn volume_label(&self, id: u32) -> Option<&str> {
        let mut cur = id;
        loop {
            let parent = self.parent[cur as usize];
            if parent == NO_PARENT {
                break;
            }
            cur = parent;
        }
        self.volume_labels
            .iter()
            .find(|(root, label)| *root == cur && !label.starts_with(NETWORK_HOST_MARK))
            .map(|(_, label)| &**label)
    }

    /// The host of the network index entry `id` came from (`network-index-host:`), kept beside the volume labels
    /// with a mark so that rebuilding, merging and saving carry it as they carry a label.
    pub fn network_host(&self, id: u32) -> Option<&str> {
        let mut cur = id;
        while self.parent[cur as usize] != NO_PARENT {
            cur = self.parent[cur as usize];
        }
        self.volume_labels
            .iter()
            .find(|(root, label)| *root == cur && label.starts_with(NETWORK_HOST_MARK))
            .map(|(_, label)| &label[NETWORK_HOST_MARK.len_utf8()..])
    }

    /// Records that root entry `root` and what is below it came from the network index of `host`.
    pub fn set_network_host(&mut self, root: u32, host: &str) {
        self.volume_labels.push((root, format!("{NETWORK_HOST_MARK}{host}").into_boxed_str()));
    }

    /// Records the file system labels of roots, replacing any that were there (network hosts stay).
    pub fn set_volume_labels(&mut self, labels: Vec<(u32, Box<str>)>) {
        self.volume_labels.retain(|(_, label)| label.starts_with(NETWORK_HOST_MARK));
        self.volume_labels.extend(labels);
    }

    pub fn is_empty(&self) -> bool {
        self.parent.is_empty()
    }

    /// For each entry, its size, or for a folder the total size of all the files anywhere below it.
    /// Hard links are counted each time and symbolic links by their own size. Removed entries count for nothing.
    pub fn folder_totals(&self) -> Vec<u64> {
        self.folder_totals_for(None)
    }

    /// Like `folder_totals`, counting only what the caller `seen` was built for can see, so a total
    /// says nothing about files that caller may not know exist.
    pub fn folder_totals_for(&self, seen: Option<&Visibility>) -> Vec<u64> {
        let mut totals = vec![0u64; self.len()];
        // A parent always has a smaller number than its child, so going backwards adds each folder
        // to its parent after everything below it has been added to it.
        for id in (0..self.len()).rev() {
            if self.flags[id] & FLAG_DELETED != 0 || seen.is_some_and(|v| !self.is_visible(v, id as u32)) {
                continue;
            }
            if self.flags[id] & FLAG_DIR == 0 {
                // With file sizes left out the totals are not kept: reading every file from the disk is not quick.
                totals[id] = self.size.get(id).copied().unwrap_or(0);
            }
            let parent = self.parent[id];
            if parent != NO_PARENT {
                let p = parent as usize;
                totals[p] = totals[p].saturating_add(totals[id]);
            }
        }
        totals
    }

    /// Makes `totals`, which `folder_totals_for` gave for an earlier state of this index, what it gives now, when
    /// `changed` has every entry modified or removed since (added ones are found by their number) and no folder was
    /// removed. Returns the folders above those entries.
    pub fn follow_totals(
        &self,
        totals: &mut Vec<u64>,
        seen: Option<&Visibility>,
        changed: &[u32],
    ) -> Vec<u32> {
        let had = totals.len();
        totals.resize(self.len(), 0);
        let mut above = std::collections::BTreeSet::new();
        for id in
            changed.iter().copied().filter(|&id| (id as usize) < had).chain(had as u32..self.len() as u32)
        {
            let i = id as usize;
            if self.flags[i] & FLAG_DIR != 0 {
                continue;
            }
            let counts = self.flags[i] & FLAG_DELETED == 0 && seen.is_none_or(|v| self.is_visible(v, id));
            let now = if counts { self.size.get(i).copied().unwrap_or(0) } else { 0 };
            let before = std::mem::replace(&mut totals[i], now);
            if before == now {
                continue;
            }
            let mut parent = self.parent[i];
            while parent != NO_PARENT {
                let total = &mut totals[parent as usize];
                *total = total.wrapping_sub(before).wrapping_add(now);
                above.insert(parent);
                parent = self.parent[parent as usize];
            }
        }
        above.into_iter().collect()
    }

    pub fn name(&self, id: u32) -> &[u8] {
        let i = id as usize;
        &self.names[self.name_off[i] as usize..self.name_off[i + 1] as usize - 1]
    }

    pub fn parent(&self, id: u32) -> Option<u32> {
        let p = self.parent[id as usize];
        (p != NO_PARENT).then_some(p)
    }

    pub fn size(&self, id: u32) -> u64 {
        match self.size.get(id as usize) {
            Some(&size) => size,
            // Left out (`omit::SIZE`): the disk's, for a file.
            None if self.flags[id as usize] & FLAG_DIR == 0 => self.disk_size_and_mtime(id).0,
            None => 0,
        }
    }

    pub fn mtime(&self, id: u32) -> i64 {
        match self.mtime.get(id as usize) {
            Some(&mtime) => mtime,
            None => self.disk_size_and_mtime(id).1,
        }
    }

    /// What tells, with the size, whether something read from the file before is still true. A program can set the date
    /// modified back after it changed the file (`cp -p`, `rsync`, editors of tags); nobody can set the date changed. It is 0
    /// where the file system has none.
    pub fn content_date(&self, id: u32) -> i64 {
        match self.changed[id as usize] {
            0 => self.mtime(id),
            changed => changed,
        }
    }

    /// The stored size and date modified, 0 when left out (copying an index must not read every file from the disk).
    pub fn stored_size_mtime(&self, id: u32) -> (u64, i64) {
        let i = id as usize;
        (self.size.get(i).copied().unwrap_or(0), self.mtime.get(i).copied().unwrap_or(0))
    }

    /// Size and date modified as the disk has them now (0 when it cannot be read).
    fn disk_size_and_mtime(&self, id: u32) -> (u64, i64) {
        self.disk_metadata(id).map_or((0, 0), |md| Self::size_and_mtime_of(&md))
    }

    fn size_and_mtime_of(md: &std::fs::Metadata) -> (u64, i64) {
        (if md.is_dir() { 0 } else { md.len() }, crate::walk::filetime(md))
    }

    /// What the disk says about the entry now. On Linux the path may not lead through a symbolic link: the service looks
    /// with rights no account has, and a folder may have been turned into a link since it was indexed.
    fn disk_metadata(&self, id: u32) -> Option<std::fs::Metadata> {
        if self.is_away(id) {
            return None;
        }
        let bytes = self.path_bytes(id);
        #[cfg(unix)]
        let path = {
            use std::os::unix::ffi::OsStrExt;
            std::path::PathBuf::from(std::ffi::OsStr::from_bytes(&bytes))
        };
        #[cfg(not(unix))]
        let path = std::path::PathBuf::from(String::from_utf8_lossy(&bytes).into_owned());
        #[cfg(target_os = "linux")]
        return everywhere_sys::metadata_without_links(&path).ok();
        #[cfg(not(target_os = "linux"))]
        std::fs::symlink_metadata(&path).ok()
    }

    /// The size a result shows: a file's own, a folder's from `totals` (see `folder_totals`).
    pub fn shown_size(&self, id: u32, totals: Option<&[u64]>) -> u64 {
        match totals {
            // The totals hold the files' sizes too, unless sizes are left out.
            Some(totals) if self.is_dir(id) || self.omitted & omit::SIZE == 0 => totals[id as usize],
            _ => self.size(id),
        }
    }

    /// Size (as `shown_size`), date modified, created and accessed, looking at the disk once at the most.
    pub fn shown_values(&self, id: u32, totals: Option<&[u64]>) -> (u64, i64, i64, i64) {
        if self.omitted & (omit::SIZE | omit::MODIFIED | omit::CREATED | omit::ACCESSED) == 0 {
            return (self.shown_size(id, totals), self.mtime(id), self.created(id), self.accessed(id));
        }
        let md = self.disk_metadata(id);
        let (size, mtime) = md.as_ref().map_or((0, 0), Self::size_and_mtime_of);
        let stamps = md.as_ref().map(crate::walk::stamps_of).unwrap_or_default();
        let i = id as usize;
        (
            if self.is_dir(id) || self.omitted & omit::SIZE == 0 {
                self.shown_size(id, totals)
            } else {
                size
            },
            self.mtime.get(i).copied().unwrap_or(mtime),
            self.created.get(i).copied().unwrap_or(stamps.created),
            self.accessed.get(i).copied().unwrap_or(stamps.accessed),
        )
    }

    /// The sizes of the files among `ids`, added up.
    pub fn total_size(&self, ids: &[u32]) -> u64 {
        ids.par_iter()
            .filter(|&&id| !self.is_dir(id))
            .map(|&id| self.size(id))
            .reduce(|| 0, u64::saturating_add)
    }

    pub fn created(&self, id: u32) -> i64 {
        if self.omitted & omit::CREATED != 0 {
            self.disk_stamps(id).created
        } else {
            self.created[id as usize]
        }
    }

    pub fn accessed(&self, id: u32) -> i64 {
        if self.omitted & omit::ACCESSED != 0 {
            self.disk_stamps(id).accessed
        } else {
            self.accessed[id as usize]
        }
    }

    /// The fields this index leaves out (`omit`).
    pub fn omitted(&self) -> u8 {
        self.omitted
    }

    /// Leaves `fields` out from here on, freeing their arrays. A field left out before and not in `fields` stays out
    /// (only a new scan has its values); the result says whether one did.
    pub fn omit(&mut self, fields: u8) -> bool {
        let fields = fields & omit::ALL;
        if fields & omit::CREATED != 0 {
            self.created = Vec::new();
        }
        if fields & omit::ACCESSED != 0 {
            self.accessed = Vec::new();
        }
        if fields & omit::ATTRIBUTES != 0 {
            self.attrs = Vec::new();
        }
        if fields & omit::SIZE != 0 {
            self.size = Vec::new();
        }
        if fields & omit::MODIFIED != 0 {
            self.mtime = Vec::new();
        }
        let stale = self.omitted & !fields != 0;
        self.omitted |= fields;
        stale
    }

    /// The times and attributes of an entry as the disk has them now (default ones when it cannot be read).
    fn disk_stamps(&self, id: u32) -> Stamps {
        self.disk_metadata(id).map(|md| crate::walk::stamps_of(&md)).unwrap_or_default()
    }

    pub fn changed(&self, id: u32) -> i64 {
        self.changed[id as usize]
    }

    /// The stored times and attributes; a field left out is 0 (copies of the index leave it out too).
    pub fn stamps(&self, id: u32) -> Stamps {
        let i = id as usize;
        Stamps {
            created: self.created.get(i).copied().unwrap_or(0),
            accessed: self.accessed.get(i).copied().unwrap_or(0),
            changed: self.changed[i],
            attrs: self.attrs.get(i).copied().unwrap_or(0),
            recent: self.recent[i],
        }
    }

    /// The entries made, or without `created` last changed, at one of these moments (FILETIMEs).
    #[cfg(target_os = "linux")]
    pub(crate) fn of_moments(&self, moments: &HashSet<i64>, created: bool) -> Vec<u32> {
        let dates = if created { &self.created } else { &self.changed };
        // Nearly always one or a few, and then comparing is much quicker than looking up.
        let few: Vec<i64> = moments.iter().copied().take(9).collect();
        let has = |date: &i64| if few.len() < 9 { few.contains(date) } else { moments.contains(date) };
        dates
            .par_iter()
            .with_min_len(1 << 16)
            .enumerate()
            .filter(|(_, date)| has(date))
            .map(|(i, _)| i as u32)
            .collect()
    }

    /// When the index last added or changed an entry, as a FILETIME; 0 if it has not.
    pub fn recently_changed(&self, id: u32) -> i64 {
        match self.recent[id as usize] {
            0 => 0,
            secs => crate::source::unix_to_filetime(i64::from(secs), 0),
        }
    }

    /// Forgets when every entry last changed ("Index recent changes" turned off).
    pub fn clear_recent(&mut self) {
        self.recent.iter_mut().for_each(|secs| *secs = 0);
    }

    /// What `changes` are about has the time in `old`, which saw them come, not the one at which they were applied here.
    pub fn keep_recent_of(&mut self, old: &Index, changes: &[Change]) {
        let paths: Vec<&[u8]> = changes.iter().map(Change::path).collect();
        for (here, there) in self.find_paths(&paths).into_iter().zip(old.find_paths(&paths)) {
            if let (Some(here), Some(there)) = (here, there) {
                self.recent[here as usize] = old.recent[there as usize];
            }
        }
    }

    /// Takes over from `old` the time each entry was last changed, matching entries by path. For an
    /// index freshly read from disk, which knows nothing of what changed while the service ran.
    pub fn with_recent_from(mut self, old: &Index) -> Index {
        let known: Vec<u32> =
            (0..old.len() as u32).filter(|&id| old.recent[id as usize] != 0 && !old.is_deleted(id)).collect();
        let paths: Vec<Vec<u8>> = known.iter().map(|&id| old.lookup_path(id)).collect();
        let refs: Vec<&[u8]> = paths.iter().map(Vec::as_slice).collect();
        for (id, found) in known.iter().zip(self.find_paths(&refs)) {
            if let Some(new) = found {
                self.recent[new as usize] = old.recent[*id as usize];
            }
        }
        self
    }

    /// Windows file attributes: the stored ones, or for a source that has none, what the name,
    /// kind and mode say (directory, symbolic link as reparse point, read-only without write
    /// permission, hidden for a leading dot).
    pub fn attributes(&self, id: u32) -> u32 {
        let stored = if self.omitted & omit::ATTRIBUTES != 0 {
            // Only Windows has them on the disk; elsewhere the name, kind and mode say them.
            if cfg!(windows) { self.disk_stamps(id).attrs } else { 0 }
        } else {
            self.attrs[id as usize]
        };
        if stored != 0 {
            return stored;
        }
        let flags = self.flags[id as usize];
        let mut a = 0;
        if flags & FLAG_DIR != 0 {
            a |= attr::DIRECTORY;
        }
        if flags & FLAG_SYMLINK != 0 {
            a |= attr::REPARSE_POINT;
        } else if self.perm(id).mode & 0o222 == 0 {
            a |= attr::READONLY;
        }
        let name = self.name(id);
        if name.len() > 1 && name[0] == b'.' && self.parent[id as usize] != NO_PARENT {
            a |= attr::HIDDEN;
        }
        if a == 0 {
            a |= attr::NORMAL;
        }
        a
    }

    pub fn is_dir(&self, id: u32) -> bool {
        self.flags[id as usize] & FLAG_DIR != 0
    }

    /// The entry's `FLAG_*` bits.
    pub fn flags(&self, id: u32) -> u8 {
        self.flags[id as usize]
    }

    pub fn perm(&self, id: u32) -> Perm {
        self.perms[self.perm[id as usize] as usize]
    }

    /// The access control list read for an entry, if any: a directory's decides whether it can be
    /// entered (`visible_to`), a file's whether its properties and contents may be used (`can_read`;
    /// for the bytes, the service's reader checks the file itself).
    pub fn acl(&self, id: u32) -> Option<&[u8]> {
        let slot = self.acl[id as usize];
        (slot != 0).then(|| self.acls[slot as usize - 1].as_slice())
    }

    /// Works out what a caller with this user id and these group ids may see.
    ///
    /// A directory is open when the caller may list and enter it: by its mode bits, or, when it has
    /// an access control list, by that list (which can grant what the mode bits deny and deny what
    /// they grant). Everything inside an open directory is visible; below a closed one, nothing is.
    pub fn visible_to(&self, uid: u32, gids: &[u32]) -> Visibility {
        let lets_in: Vec<bool> = self.perms.iter().map(|p| p.lets_in(uid, gids)).collect();
        let mut open = vec![false; self.len()];
        let mut out_of_reach = Vec::new();
        let closed: Vec<_> =
            self.lists.iter().filter(|l| !l.rights.lets_read(uid, gids)).map(|l| l.ids.clone()).collect();
        for id in 0..self.len() {
            if closed.iter().any(|ids| ids.contains(&(id as u32))) {
                continue;
            }
            let parent = self.parent[id];
            if parent == NO_PARENT
                && let Some(reach) = &self.reach
                && !self.is_listed(id as u32)
                && !reach.lets_reach(self.name(id as u32), uid, gids)
            {
                out_of_reach.push(id as u32);
                continue;
            }
            // Parents come first, so `open[parent]` is final by now.
            open[id] = self.opens(id, &lets_in, uid, gids) && (parent == NO_PARENT || open[parent as usize]);
        }
        Visibility { open, out_of_reach }
    }

    /// Whether entry `id` is a directory whose own rights let the caller list and enter it; `lets_in` says that of each
    /// of `perms`.
    fn opens(&self, id: usize, lets_in: &[bool], uid: u32, gids: &[u32]) -> bool {
        if self.flags[id] & FLAG_DIR == 0 {
            return false;
        }
        let allowed = lets_in[self.perm[id] as usize];
        let Some(acl) = self.acl(id as u32) else { return allowed };
        let perm = self.perms[self.perm[id] as usize];
        crate::acl::allows(acl, (perm.uid, perm.gid), uid, gids, crate::acl::LIST_AND_ENTER)
            .unwrap_or(allowed)
    }

    /// What `visible_to` gives for this index, from what it gave (`before`) for an earlier state of it, when `changed`
    /// has every entry modified since: the work follows the changes. `None` when a folder opened or closed, or when an
    /// entry that is no longer one of the first came without a folder: then `visible_to` has to look at all of them.
    pub fn visible_after(
        &self,
        before: &Visibility,
        changed: &[u32],
        uid: u32,
        gids: &[u32],
    ) -> Option<Visibility> {
        let lets_in: Vec<bool> = self.perms.iter().map(|p| p.lets_in(uid, gids)).collect();
        let had = before.open.len();
        for &id in changed.iter().filter(|&&id| (id as usize) < had && self.is_dir(id)) {
            let parent = self.parent[id as usize];
            // Those of a list, and those out of reach, are closed whatever their own rights say.
            if parent == NO_PARENT || self.is_listed(id) {
                return None;
            }
            let opens = self.opens(id as usize, &lets_in, uid, gids) && before.open[parent as usize];
            if opens != before.open[id as usize] {
                return None;
            }
        }
        let mut open = Vec::with_capacity(self.len());
        open.extend_from_slice(&before.open);
        for id in had..self.len() {
            let parent = self.parent[id];
            if parent == NO_PARENT {
                return None;
            }
            let opens = open[parent as usize] && self.opens(id, &lets_in, uid, gids);
            open.push(opens);
        }
        Some(Visibility { open, out_of_reach: before.out_of_reach.clone() })
    }

    /// Whether the caller that `v` was built for may look inside this entry: a directory they may list, as may
    /// every directory above it.
    pub fn is_open(&self, v: &Visibility, id: u32) -> bool {
        v.open.get(id as usize).copied().unwrap_or(false)
    }

    /// Whether the caller that `v` was built for may see this entry.
    pub fn is_visible(&self, v: &Visibility, id: u32) -> bool {
        let parent = self.parent[id as usize];
        if parent == NO_PARENT {
            return !v.out_of_reach.contains(&id) && (!self.is_listed(id) || self.is_open(v, id));
        }
        v.open.get(parent as usize).copied().unwrap_or(false)
    }

    /// Reads the access control list of every directory and file in the index (not of symbolic
    /// links, which have none), where the platform and file system have them, so `visible_to` can
    /// tell what a caller may enter and `can_read` what they may read. On other platforms this does
    /// nothing (Windows filters by scanning under the caller's own account instead).
    ///
    /// The trees at the mount points `without_lists` are passed over: their file systems have no such lists, and asking
    /// costs a lookup for each entry.
    #[cfg(target_os = "linux")]
    pub fn attach_acls(mut self, without_lists: &[Vec<u8>]) -> Index {
        // The longest there is: a folder's, and a name in it.
        const LONGEST: u32 = LONGEST_PATH as u32 + 256;
        // How long each path is, or `LONGEST` for those not to ask for.
        let mut length: Vec<u32> = Vec::with_capacity(self.len());
        for id in 0..self.len() as u32 {
            let name = self.name(id).len() as u32;
            length.push(match self.parent(id) {
                Some(parent) => length[parent as usize].saturating_add(name + 1).min(LONGEST),
                None if without_lists.iter().any(|root| root == self.name(id)) => LONGEST,
                // The slash of `/` is the one before the next name.
                None => (name - u32::from(self.name(id).ends_with(b"/"))).min(LONGEST),
            });
        }
        let ids: Vec<u32> = (0..self.len() as u32)
            .filter(|&id| {
                self.flags(id) & FLAG_SYMLINK == 0 && length[id as usize] < LONGEST && !self.is_untouched(id)
            })
            .collect();
        self.read_acls(&ids);
        self
    }

    /// Re-reads the lists of these entries, by absolute path. Used after a live change, so an entry
    /// whose list changed does not keep the old answer until the next full rescan.
    #[cfg(target_os = "linux")]
    pub fn refresh_acls(&mut self, paths: &[&[u8]]) {
        let ids: Vec<u32> = self
            .find_paths(paths)
            .into_iter()
            .flatten()
            .filter(|&id| self.flags(id) & FLAG_SYMLINK == 0)
            .collect();
        self.read_acls(&ids);
    }

    #[cfg(target_os = "linux")]
    fn read_acls(&mut self, ids: &[u32]) {
        use std::ffi::OsStr;
        use std::os::unix::ffi::OsStrExt;
        // The table is 1-based, so 0 can mean "no list".
        let mut known: HashMap<Vec<u8>, u32> =
            self.acls.iter().enumerate().map(|(i, acl)| (acl.clone(), i as u32 + 1)).collect();
        // One lookup per entry: many are read in parallel, then stored in order. The few of a batch of live changes are
        // not worth waking every thread for.
        // `last` is the folder of the entry before, held open if its path is one the kernel does not take: files beside
        // each other mostly come together, and each way down costs its length.
        type Last = Option<(u32, Vec<u8>, Option<std::fs::File>)>;
        let read = |last: &mut Last, &id: &u32| {
            let path =
                self.path_bytes_after(last.as_ref().map(|(parent, path, _)| (*parent, path.as_slice())), id);
            if self.away.holds(&path) {
                return (id, Ok(None));
            }
            let whole = std::path::Path::new(OsStr::from_bytes(&path));
            let (4096.., Some(parent)) = (path.len(), self.parent(id)) else {
                return (id, everywhere_sys::read_xattr(whole, crate::acl::ACL_ATTRIBUTE));
            };
            if last.as_ref().is_none_or(|(of, ..)| *of != parent) {
                let folder = whole.parent().unwrap_or(whole);
                let held = everywhere_sys::open_folder(folder).ok();
                *last = Some((parent, folder.as_os_str().as_bytes().to_vec(), held));
            }
            let read = match last {
                Some((_, _, Some(folder))) => everywhere_sys::read_xattr_in(
                    folder,
                    OsStr::from_bytes(self.name(id)),
                    crate::acl::ACL_ATTRIBUTE,
                ),
                _ => Ok(None),
            };
            (id, read)
        };
        let reads: Vec<(u32, std::io::Result<Option<Vec<u8>>>)> = if ids.len() < 512 {
            let mut last = None;
            ids.iter().map(|id| read(&mut last, id)).collect()
        } else {
            ids.par_iter().map_init(|| None, read).collect()
        };
        for (id, read) in reads {
            let slot = match read {
                Ok(Some(acl)) if !acl.is_empty() => match known.get(&acl) {
                    Some(&slot) => slot,
                    None => {
                        let slot = self.acls.len() as u32 + 1;
                        self.acls.push(acl.clone());
                        known.insert(acl, slot);
                        slot
                    }
                },
                // No list (or none this file system can store): the mode bits decide.
                _ => 0,
            };
            self.acl[id as usize] = slot;
        }
    }

    pub fn is_deleted(&self, id: u32) -> bool {
        self.flags[id as usize] & FLAG_DELETED != 0
    }

    /// Entries that have not been removed.
    pub fn live_len(&self) -> usize {
        // A window asks each second. The mark is the highest bit, and as many bytes as fit a byte's sum are added at once.
        let deleted = |flags: &[u8]| usize::from(flags.iter().map(|f| f >> 7).sum::<u8>());
        self.flags.len() - self.flags.chunks(255).map(deleted).sum::<usize>()
    }

    /// What was removed with these folders, which are removed themselves: everything below them.
    pub fn removed_with(&self, folders: &[u32]) -> Vec<u32> {
        let mut gone: HashSet<u32> = folders.iter().copied().collect();
        let mut below = Vec::new();
        // Children follow their parents.
        for id in folders.iter().min().map_or(0..0, |&first| first as usize..self.len()) {
            if self.flags[id] & FLAG_DELETED != 0 && gone.contains(&self.parent[id]) {
                gone.insert(id as u32);
                below.push(id as u32);
            }
        }
        below
    }

    /// Keeps the entries by folder and name from here on, in every index `apply` makes of this one, so paths are found
    /// without a pass over all the entries. For the index of a service that follows changes; it takes 6 to 12 bytes an
    /// entry.
    pub fn keep_children(&mut self) {
        if self.children.is_none() {
            self.children = Some(Box::new(crate::children::Children::of(self)));
        }
    }

    /// The entries without a folder that are not removed: where every path is looked up from. Those of file lists are
    /// not among them, so a path always means the file on this machine, and what changes there never lands in a list.
    pub fn live_roots(&self) -> Vec<u32> {
        let live = |&id: &u32| !self.is_deleted(id) && !self.is_listed(id);
        match &self.children {
            Some(children) => children.roots.iter().copied().filter(live).collect(),
            None => (0..self.len() as u32)
                .filter(|&id| self.parent[id as usize] == NO_PARENT)
                .filter(live)
                .collect(),
        }
    }

    /// Applies changes in order. Paths are absolute and are matched against the
    /// index's root entries, which are named by full path.
    pub fn apply(self, changes: &[Change]) -> (Index, ApplyStats) {
        self.apply_noting_recent(changes, true)
    }

    /// The same; with `recent` off (Everything's "Index recent changes" unchecked) the entries changed are not given
    /// the time they changed, so `rc:` and the Date Recently Changed column do not see them.
    pub fn apply_noting_recent(self, changes: &[Change], recent: bool) -> (Index, ApplyStats) {
        let mut stats = ApplyStats::default();
        // Resolve every path a change mentions, and each one's parent, in one pass per root.
        fn parent_of(path: &[u8]) -> Option<&[u8]> {
            let cut = path.iter().rposition(|&c| c == b'/')?;
            Some(if cut == 0 { b"/" } else { &path[..cut] })
        }
        let mut wanted: Vec<&[u8]> = Vec::with_capacity(changes.len());
        let mut last_parent = None;
        for c in changes {
            let (Change::Upsert { path, .. } | Change::Remove { path } | Change::Dates { path, .. }) = c;
            wanted.push(path);
            // Those of one folder mostly come together.
            let parent = parent_of(path);
            if parent != last_parent {
                wanted.extend(parent);
                last_parent = parent;
            }
        }
        wanted.par_sort_unstable();
        wanted.dedup();
        let roots = self.live_roots();
        // The root whose name is the longest directory prefix of the path owns it.
        let owner = |path: &[u8]| -> Option<(u32, usize)> {
            let fits = |root: &u32| {
                let name = self.name(*root);
                let base = name.strip_suffix(b"/").unwrap_or(name);
                (path.starts_with(base) && matches!(path.get(base.len()), None | Some(b'/')))
                    .then_some((*root, base.len()))
            };
            roots.iter().filter_map(fits).max_by_key(|&(_, len)| len)
        };
        // In the order of the paths, so what is below a removed folder is found without looking at every path.
        let mut known = Known { ids: vec![None; wanted.len()], paths: wanted, last: 0 };
        let mut of_root: HashMap<u32, (Vec<usize>, Vec<&[u8]>)> = HashMap::new();
        for (i, path) in known.paths.iter().enumerate() {
            if let Some((root, len)) = owner(path) {
                let (places, below) = of_root.entry(root).or_default();
                places.push(i);
                below.push(&path[len..]);
            }
        }
        for (root, (places, below)) in of_root {
            for (i, id) in places.into_iter().zip(self.resolve_paths(root, &below)) {
                known.ids[i] = id;
            }
        }

        let now = if recent {
            std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .map_or(0, |d| u32::try_from(d.as_secs()).unwrap_or(u32::MAX))
        } else {
            0
        };
        let mut b = IndexBuilder::edit(self);
        let mut removed_folder = false;
        b.make_room(changes);
        let mut parent: (Option<&[u8]>, Option<u32>) = (None, None);
        for c in changes {
            match c {
                Change::Remove { path } => {
                    if let Some(id) = known.get(path) {
                        removed_folder |= b.idx.flags[id as usize] & FLAG_DIR != 0;
                        b.idx.flags[id as usize] |= FLAG_DELETED;
                        stats.removed += 1;
                        known.forget(path);
                        parent = (None, None);
                    }
                }
                Change::Dates { path, mtime, stamps } => {
                    if let Some(id) = known.get(path)
                        && b.idx.flags[id as usize] & FLAG_DIR != 0
                    {
                        if let Some(slot) = b.idx.mtime.get_mut(id as usize) {
                            *slot = *mtime;
                        }
                        let recent = b.idx.recent[id as usize];
                        b.set_stamps(id, Stamps { recent, ..*stamps });
                        stats.updated += 1;
                    }
                }
                Change::Upsert { path, size, mtime, flags, perm, stamps } => {
                    if let Some(id) = known.get(path) {
                        let i = id as usize;
                        if (b.idx.flags[i] ^ flags) & FLAG_DIR == 0 {
                            if let Some(slot) = b.idx.size.get_mut(i) {
                                *slot = *size;
                            }
                            if let Some(slot) = b.idx.mtime.get_mut(i) {
                                *slot = *mtime;
                            }
                            b.idx.flags[i] = *flags;
                            b.idx.perm[i] = b.intern(*perm);
                            b.set_stamps(id, Stamps { recent: now, ..*stamps });
                            stats.updated += 1;
                            continue;
                        }
                        // A file became a directory or the reverse.
                        removed_folder |= b.idx.flags[i] & FLAG_DIR != 0;
                        b.idx.flags[i] |= FLAG_DELETED;
                        known.forget(path);
                        parent = (None, None);
                        stats.removed += 1;
                    }
                    // Only a folder holds anything, so removing a file never leaves entries without their parent.
                    // (The one before had the same, most often, and nothing was removed since.)
                    let folder = parent_of(path)
                        .and_then(|p| if parent.0 == Some(p) { parent.1 } else { known.get(p) })
                        .filter(|&p| b.idx.flags[p as usize] & FLAG_DIR != 0);
                    let name = &path[path.iter().rposition(|&c| c == b'/').map_or(0, |i| i + 1)..];
                    parent = (parent_of(path), folder);
                    match folder.filter(|_| !name.is_empty()).map(|p| {
                        b.push_full(name, p, *size, *mtime, *flags, *perm, Stamps { recent: now, ..*stamps })
                    }) {
                        Some(Ok(id)) => {
                            known.set(path, id);
                            stats.added += 1;
                        }
                        _ => stats.unresolved += 1,
                    }
                }
            }
        }
        // A removed directory takes everything below it along; children follow their parents.
        if removed_folder {
            for id in 0..b.idx.parent.len() {
                let parent = b.idx.parent[id];
                if parent != NO_PARENT
                    && b.idx.flags[id] & FLAG_DELETED == 0
                    && b.idx.flags[parent as usize] & FLAG_DELETED != 0
                {
                    b.idx.flags[id] |= FLAG_DELETED;
                    stats.removed += 1;
                }
            }
        }
        (b.build(), stats)
    }

    /// Removes these entries and everything below them.
    pub fn remove_entries(&mut self, ids: &[u32]) {
        if ids.is_empty() {
            return;
        }
        for &id in ids {
            self.flags[id as usize] |= FLAG_DELETED;
        }
        for id in 0..self.parent.len() {
            let parent = self.parent[id];
            if parent != NO_PARENT && self.flags[parent as usize] & FLAG_DELETED != 0 {
                self.flags[id] |= FLAG_DELETED;
            }
        }
    }

    /// Rebuilds the index without removed entries.
    pub fn compact(&self) -> Index {
        self.rebuild(&|_| false).0
    }

    /// `compact`, and where each entry went: its new number, or `NO_PARENT` for one that is gone.
    pub fn compact_with_map(&self) -> (Index, Vec<u32>) {
        self.rebuild(&|_| false)
    }

    /// `compact_with_map`, also without what is at `path` and below it.
    pub fn without_path(&self, path: &[u8]) -> (Index, Vec<u32>) {
        self.without_paths(&[path])
    }

    /// `without_path` for several.
    pub fn without_paths(&self, paths: &[&[u8]]) -> (Index, Vec<u32>) {
        let gone: HashSet<u32> = self.find_paths(paths).into_iter().flatten().collect();
        self.rebuild(&|id| gone.contains(&id))
    }

    /// Rebuilds the index without the entries `excludes` keeps out, and what is inside excluded folders. Roots,
    /// which are named by full path, are never excluded.
    pub fn filtered(&self, excludes: &crate::exclude::Excludes) -> Index {
        if excludes.is_empty() {
            return self.compact();
        }
        self.rebuild(&|id| {
            let id = id as usize;
            if self.parent[id] == NO_PARENT {
                return false;
            }
            let is_dir = self.flags[id] & FLAG_DIR != 0;
            let attrs = if excludes.needs_attributes() { self.attributes(id as u32) } else { 0 };
            excludes.excludes_name(self.name(id as u32), is_dir, attrs)
                || (is_dir && excludes.needs_paths() && excludes.excludes_folder(&self.path_bytes(id as u32)))
                || (!is_dir
                    && excludes.needs_file_paths()
                    && excludes.excludes_file(&self.path_bytes(id as u32)))
        })
        .0
    }

    /// `filtered` for an index that is not needed any more: when there is nothing to leave out it stays as it is, where
    /// a second copy would be made only to free the first.
    pub fn into_filtered(self, excludes: &crate::exclude::Excludes) -> Index {
        if excludes.is_empty() && self.live_len() == self.len() { self } else { self.filtered(excludes) }
    }

    /// Rebuilds without the entries `skip` names and what is below them (removed entries go too).
    pub fn without(&self, skip: &dyn Fn(u32) -> bool) -> Index {
        self.rebuild(skip).0
    }

    /// Rebuilds without removed entries and without those `skip` names (and, being gone, everything below them).
    fn rebuild(&self, skip: &dyn Fn(u32) -> bool) -> (Index, Vec<u32>) {
        let mut b = IndexBuilder::with_capacity(self.len(), self.names.len());
        let mut new_id = vec![NO_PARENT; self.len()];
        for id in 0..self.len() {
            if self.flags[id] & FLAG_DELETED != 0 || skip(id as u32) {
                continue;
            }
            let parent = self.parent[id];
            let new_parent = if parent == NO_PARENT { NO_PARENT } else { new_id[parent as usize] };
            if parent != NO_PARENT && new_parent == NO_PARENT {
                continue; // parent was removed
            }
            // Cannot fail: the entry was valid in `self` and its parent was added first.
            if let Ok(n) = b.push_full_acl(
                self.name(id as u32),
                new_parent,
                self.size.get(id).copied().unwrap_or(0),
                self.mtime.get(id).copied().unwrap_or(0),
                self.flags[id],
                self.perm(id as u32),
                self.stamps(id as u32),
                self.acl(id as u32),
            ) {
                new_id[id] = n;
            }
        }
        for (root, label) in &self.volume_labels {
            let new_root = new_id.get(*root as usize).copied().unwrap_or(NO_PARENT);
            if new_root != NO_PARENT {
                b.volume_label(new_root, label);
            }
        }
        let mut out = b.build();
        out.omit(self.omitted);
        // The order is kept, so what is left of a list still follows one another.
        for list in &self.lists {
            let left =
                || new_id[list.ids.start as usize..list.ids.end as usize].iter().filter(|&&n| n != NO_PARENT);
            if let (Some(&first), Some(&last)) = (left().next(), left().next_back()) {
                out.lists.push(ListTree {
                    source: list.source,
                    ids: first..last + 1,
                    rights: list.rights.clone(),
                });
            }
        }
        for tree in &self.network {
            let left = || new_id[tree.start as usize..tree.end as usize].iter().filter(|&&n| n != NO_PARENT);
            if let (Some(&first), Some(&last)) = (left().next(), left().next_back()) {
                out.network.push(first..last + 1);
            }
        }
        out.away = self.away.clone();
        out.reach = self.reach.clone();
        (out, new_id)
    }

    /// `path_bytes`, made from the path of the entry's folder when that is the `known` one.
    #[cfg(target_os = "linux")]
    fn path_bytes_after(&self, known: Option<(u32, &[u8])>, id: u32) -> Vec<u8> {
        match known {
            Some((folder, path)) if self.parent(id) == Some(folder) => [path, b"/", self.name(id)].concat(),
            _ => self.path_bytes(id),
        }
    }

    /// Full path of an entry, rebuilt from its chain of parents.
    pub fn path_bytes(&self, id: u32) -> Vec<u8> {
        let mut chain = vec![id];
        let mut cur = id;
        // A parent always has a smaller id than its child, so this terminates.
        while let Some(p) = self.parent(cur) {
            chain.push(p);
            cur = p;
        }
        let sep = std::path::MAIN_SEPARATOR as u8;
        let mut out = Vec::new();
        for (k, &e) in chain.iter().rev().enumerate() {
            if k > 0 && !out.last().is_some_and(|&end| end == sep || (cfg!(windows) && end == b'/')) {
                out.push(sep);
            }
            out.extend_from_slice(self.name(e));
        }
        out
    }

    /// The entry's path as `find_paths` looks paths up: separated by `/` on every platform (`path_bytes` writes `\`
    /// on Windows). Anything that keeps entries by path to find them again in another index uses this.
    pub fn lookup_path(&self, id: u32) -> Vec<u8> {
        let mut path = self.path_bytes(id);
        let sep = std::path::MAIN_SEPARATOR as u8;
        if sep != b'/' {
            path.iter_mut().filter(|b| **b == sep).for_each(|b| *b = b'/');
        }
        path
    }

    pub fn path_lossy(&self, id: u32) -> String {
        String::from_utf8_lossy(&self.path_bytes(id)).into_owned()
    }

    /// Finds entries by path below `root`. Each path is a `/`-separated list of names;
    /// an empty path is `root` itself.
    pub fn resolve_paths(&self, root: u32, paths: &[&[u8]]) -> Vec<Option<u32>> {
        fn names(path: &[u8]) -> Vec<&[u8]> {
            path.split(|&c| c == b'/').filter(|s| !s.is_empty()).collect()
        }
        if let Some(children) = &self.children {
            // The few of an ordinary batch are not worth waking every thread for.
            let each = paths.par_iter().with_min_len(4096);
            return each.map(|path| children.below(self, root, &names(path))).collect();
        }
        let parts: Vec<Vec<&[u8]>> = paths.iter().map(|p| names(p)).collect();
        let mut found = vec![None; paths.len()];
        // For a directory on the way to a target: the name each target looks for next in it, and with it the targets
        // (and how many names matched so far). Looked up by the name, so a folder with thousands of children and
        // thousands of targets is not thousands of comparisons per child.
        type Waiting<'a> = HashMap<u32, HashMap<&'a [u8], Vec<(usize, usize)>>>;
        let mut pending: Waiting = HashMap::new();
        // Which entries have targets waiting in them: a flag per entry is much quicker to ask than the map, and almost
        // every entry's parent has none.
        let mut waiting = vec![false; self.len()];
        for (t, p) in parts.iter().enumerate() {
            if p.is_empty() {
                found[t] = Some(root);
            } else {
                waiting[root as usize] = true;
                pending.entry(root).or_default().entry(p[0]).or_default().push((t, 0));
            }
        }
        // Children always come after their parent, so one pass is enough.
        for id in root as usize + 1..self.len() {
            if self.flags[id] & FLAG_DELETED != 0 {
                continue;
            }
            if !waiting.get(self.parent[id] as usize).copied().unwrap_or(false) {
                continue;
            }
            let Some(by_name) = pending.get(&self.parent[id]) else { continue };
            let Some(hits) = by_name.get(self.name(id as u32)) else { continue };
            let next: Vec<(usize, usize)> = hits.iter().map(|&(t, depth)| (t, depth + 1)).collect();
            for (t, depth) in next {
                if depth == parts[t].len() {
                    found[t].get_or_insert(id as u32);
                } else {
                    waiting[id] = true;
                    pending
                        .entry(id as u32)
                        .or_default()
                        .entry(parts[t][depth])
                        .or_default()
                        .push((t, depth));
                }
            }
        }
        found
    }

    /// Finds entries by absolute path: each is looked for below the root whose name is the
    /// longest directory prefix of it.
    pub fn find_paths(&self, paths: &[&[u8]]) -> Vec<Option<u32>> {
        let roots: Vec<(u32, &[u8])> = self
            .live_roots()
            .into_iter()
            .map(|id| {
                let name = self.name(id);
                (id, name.strip_suffix(b"/").unwrap_or(name))
            })
            .collect();
        let mut found = vec![None; paths.len()];
        let mut per_root: HashMap<u32, Vec<usize>> = HashMap::new();
        for (i, path) in paths.iter().enumerate() {
            let owner = roots
                .iter()
                .filter(|(_, base)| {
                    path.starts_with(base) && matches!(path.get(base.len()), None | Some(b'/'))
                })
                .max_by_key(|(_, base)| base.len());
            if let Some(&(root, _)) = owner {
                per_root.entry(root).or_default().push(i);
            }
        }
        for (root, which) in per_root {
            let base = self.name(root);
            let base_len = base.strip_suffix(b"/").unwrap_or(base).len();
            let rel: Vec<&[u8]> = which.iter().map(|&i| &paths[i][base_len..]).collect();
            for (i, id) in which.iter().zip(self.resolve_paths(root, &rel)) {
                found[*i] = id;
            }
        }
        found
    }

    /// Whether a caller may read the file (its own permission bits only: the folders on the
    /// way are the visibility filter's business).
    ///
    /// Nobody reads a file because a list names it: the path may be on this machine, and somebody else's. Nor one on a
    /// network mount, whose server may not answer.
    pub fn can_read(&self, id: u32, uid: u32, gids: &[u32]) -> bool {
        if self.is_untouched(id) {
            return false;
        }
        let p = self.perm(id);
        // A file's own access control list decides when it has one: it can take the file away from a user the mode
        // bits let read it (`user:bob:---`), or give it to one they do not.
        if uid != 0
            && let Some(allowed) = self
                .acl(id)
                .and_then(|acl| crate::acl::allows(acl, (p.uid, p.gid), uid, gids, crate::acl::READ))
        {
            return allowed;
        }
        let bits = if uid == p.uid {
            p.mode >> 6
        } else if gids.contains(&p.gid) {
            p.mode >> 3
        } else {
            p.mode
        };
        uid == 0 || bits & 0o4 != 0
    }

    /// Each folder that has a `.metadata.efu`, with that file's entry; found once per index.
    pub fn metadata_files(&self) -> &HashMap<u32, u32> {
        self.derived.metadata_files(self)
    }

    /// Whether a caller may be shown the properties of the entry: they may read the file, and every `.metadata.efu` in a
    /// folder above it (its values may be among the properties, and the caller may read only what the file lets them).
    pub fn can_read_props(&self, id: u32, uid: u32, gids: &[u32]) -> bool {
        if !self.can_read(id, uid, gids) {
            return false;
        }
        let files = self.derived.metadata_files(self);
        if files.is_empty() {
            return true;
        }
        let mut at = self.parent(id);
        while let Some(folder) = at {
            if files.get(&folder).is_some_and(|&file| !self.can_read(file, uid, gids)) {
                return false;
            }
            at = self.parent(folder);
        }
        true
    }

    /// Heap memory held by the index, in bytes.
    pub fn heap_bytes(&self) -> usize {
        self.names.capacity()
            + self.names_folded.capacity()
            + self.fold_off.as_ref().map_or(0, |o| o.capacity() * 4)
            + self.name_off.capacity() * 4
            + self.parent.capacity() * 4
            + self.size.capacity() * 8
            + self.mtime.capacity() * 8
            + (self.created.capacity() + self.accessed.capacity() + self.changed.capacity()) * 8
            + self.attrs.capacity() * 4
            + self.recent.capacity() * 4
            + self.flags.capacity()
            + self.perm.capacity() * 2
            + self.perms.capacity() * 12
            + self.acl.capacity() * 4
            + self.acls.capacity() * std::mem::size_of::<Vec<u8>>()
            + self.acls.iter().map(Vec::capacity).sum::<usize>()
            + self.children.as_ref().map_or(0, |c| c.heap_bytes())
    }

    /// The folded form of a name, as matched by case-insensitive searches.
    pub(crate) fn name_folded(&self, id: u32) -> &[u8] {
        let off = self.fold_off.as_deref().unwrap_or(&self.name_off);
        let i = id as usize;
        &self.names_folded[off[i] as usize..off[i + 1] as usize - 1]
    }

    /// Start offsets matching the folded pool.
    pub(crate) fn folded_offsets(&self) -> &[u32] {
        self.fold_off.as_deref().unwrap_or(&self.name_off)
    }

    fn fold_names(&mut self) {
        self.fold_off = None;
        if self.names.par_chunks(1 << 20).all(<[u8]>::is_ascii) {
            // Folding does not change any length, so one pass over the pool does it.
            let mut folded = self.names.clone();
            folded.par_chunks_mut(1 << 20).for_each(<[u8]>::make_ascii_lowercase);
            self.names_folded = folded;
            return;
        }
        let n = self.len();
        const CHUNK: usize = 16384;
        // Each chunk folds its names and records where each one ends within the chunk.
        let parts: Vec<(Vec<u8>, Vec<u32>)> = (0..n)
            .step_by(CHUNK)
            .collect::<Vec<_>>()
            .par_iter()
            .map(|&i0| {
                let (mut buf, mut ends) = (Vec::new(), Vec::new());
                for id in i0..(i0 + CHUNK).min(n) {
                    crate::fold::fold_into(self.name(id as u32), &mut buf);
                    buf.push(0);
                    ends.push(buf.len() as u32);
                }
                (buf, ends)
            })
            .collect();
        let total: usize = parts.iter().map(|(b, _)| b.len()).sum();
        if u32::try_from(total).is_err() {
            // A folded pool that does not fit 32-bit offsets: fold ASCII only.
            let mut folded = self.names.clone();
            folded.par_chunks_mut(1 << 20).for_each(<[u8]>::make_ascii_lowercase);
            self.names_folded = folded;
            return;
        }
        let mut pool = Vec::with_capacity(total);
        let mut off = Vec::with_capacity(n + 1);
        off.push(0u32);
        for (buf, ends) in &parts {
            let base = pool.len() as u32;
            pool.extend_from_slice(buf);
            off.extend(ends.iter().map(|e| base + e));
        }
        self.names_folded = pool;
        self.fold_off = Some(off);
    }

    /// Builds the derived data. Must run after the raw arrays are filled.
    pub(crate) fn finish(mut self) -> Self {
        self.names.shrink_to_fit();
        self.name_off.shrink_to_fit();
        self.parent.shrink_to_fit();
        self.size.shrink_to_fit();
        self.mtime.shrink_to_fit();
        self.created.shrink_to_fit();
        self.accessed.shrink_to_fit();
        self.changed.shrink_to_fit();
        self.attrs.shrink_to_fit();
        self.recent.shrink_to_fit();
        self.flags.shrink_to_fit();
        self.perm.shrink_to_fit();
        self.acl.shrink_to_fit();
        self.acls.shrink_to_fit();
        self.fold_names();
        self
    }

    /// Like `finish` for an index whose folded names were kept up to date as entries were added, so only the memory needs
    /// trimming. A little room stays: an index that follows changes has every array copied each time one is too small.
    fn finish_keeping_folds(mut self) -> Self {
        fn trim<T>(v: &mut Vec<T>) {
            if v.capacity() - v.len() > v.len() / 16 + 4096 {
                v.shrink_to_fit();
            }
        }
        trim(&mut self.names);
        trim(&mut self.name_off);
        trim(&mut self.parent);
        trim(&mut self.size);
        trim(&mut self.mtime);
        trim(&mut self.created);
        trim(&mut self.accessed);
        trim(&mut self.changed);
        trim(&mut self.attrs);
        trim(&mut self.recent);
        trim(&mut self.flags);
        trim(&mut self.perm);
        trim(&mut self.acl);
        trim(&mut self.names_folded);
        self.acls.shrink_to_fit();
        self
    }

    /// Room for `entries` more entries with `name_bytes` more bytes of names, and for some after them.
    fn make_room(&mut self, entries: usize, name_bytes: usize) {
        fn room<T>(v: &mut Vec<T>, more: usize) {
            if v.capacity() - v.len() < more {
                v.reserve_exact(more + v.len() / 32);
            }
        }
        room(&mut self.names, name_bytes);
        room(&mut self.names_folded, name_bytes);
        if let Some(off) = &mut self.fold_off {
            room(off, entries);
        }
        room(&mut self.name_off, entries);
        room(&mut self.parent, entries);
        if self.omitted & omit::SIZE == 0 {
            room(&mut self.size, entries);
        }
        if self.omitted & omit::MODIFIED == 0 {
            room(&mut self.mtime, entries);
        }
        if self.omitted & omit::CREATED == 0 {
            room(&mut self.created, entries);
        }
        if self.omitted & omit::ACCESSED == 0 {
            room(&mut self.accessed, entries);
        }
        room(&mut self.changed, entries);
        if self.omitted & omit::ATTRIBUTES == 0 {
            room(&mut self.attrs, entries);
        }
        room(&mut self.recent, entries);
        room(&mut self.flags, entries);
        room(&mut self.perm, entries);
        room(&mut self.acl, entries);
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum PushError {
    /// No file can have the name (it has a NUL byte, or it is one that leads elsewhere in a path), or it is of a folder
    /// whose path is longer than `LONGEST_PATH`.
    BadName,
    /// The parent is not an earlier entry.
    BadParent,
    /// More than `u32::MAX - 1` entries, or more than 4 GiB of names.
    Full,
}

impl std::fmt::Display for PushError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str(match self {
            Self::BadName => "a name no file can have",
            Self::BadParent => "parent is not an earlier entry",
            Self::Full => "index is full",
        })
    }
}

impl std::error::Error for PushError {}

/// The longest path of a folder in an index. The kernel opens no path over 4096 bytes, but folders can be nested as deep as
/// anyone likes. Each row that is shown has its whole path, so without an end a few files would take all the memory.
pub const LONGEST_PATH: usize = 16 << 10;
/// How many bytes the paths of folders that are longer than `LONG_PATH` take together at most: searches in paths keep
/// that of every folder.
pub(crate) const LONG_PATHS: usize = 256 << 20;
pub(crate) const LONG_PATH: usize = 1024;

/// Says once that folders are not in the index, and names the first.
pub(crate) fn left_out(folder: &[u8]) {
    static ONCE: std::sync::Once = std::sync::Once::new();
    ONCE.call_once(|| {
        let start = String::from_utf8_lossy(&folder[..folder.len().min(200)]).replace(char::is_control, " ");
        eprintln!("everywhere: folders with too long a path, or too many long ones, are left out; the first is in {start}...");
    });
}

/// The entries at some paths, while changes are applied.
struct Known<'a> {
    /// In order, each once.
    paths: Vec<&'a [u8]>,
    ids: Vec<Option<u32>>,
    /// The place asked for last: the next is mostly the one behind it.
    last: usize,
}

impl Known<'_> {
    fn place(&mut self, path: &[u8]) -> Option<usize> {
        let near = (self.last..self.last + 2).find(|&i| self.paths.get(i).is_some_and(|p| *p == path));
        self.last = near.or_else(|| self.paths.binary_search(&path).ok())?;
        Some(self.last)
    }

    fn get(&mut self, path: &[u8]) -> Option<u32> {
        self.place(path).and_then(|i| self.ids[i])
    }

    fn set(&mut self, path: &[u8], id: u32) {
        if let Some(i) = self.place(path) {
            self.ids[i] = Some(id);
        }
    }

    /// Nothing is there any more, nor below it.
    fn forget(&mut self, path: &[u8]) {
        if let Some(i) = self.place(path) {
            self.ids[i] = None;
        }
        let below = [path, b"/"].concat();
        let first = self.paths.partition_point(|p| *p < below.as_slice());
        for (path, id) in self.paths[first..].iter().zip(&mut self.ids[first..]) {
            if !path.starts_with(&below) {
                break;
            }
            *id = None;
        }
    }
}

/// Appends entries one at a time. Parents must be added before their children.
#[derive(Debug)]
pub struct IndexBuilder {
    idx: Index,
    /// The index already has folded names for every entry, and `push_with` keeps them current.
    keep_folds: bool,
    /// Position of each combination in `idx.perms`.
    perm_ids: HashMap<Perm, u16>,
    /// Position of each access control list in `idx.acls`, 1-based as in `idx.acl`.
    acl_ids: HashMap<Vec<u8>, u32>,
    /// How long the paths of the folder added last and of its parent are: the next one is mostly in one of the two.
    lengths: [(u32, usize); 2],
    /// Whoever adds the entries has seen to the lengths of the paths and counts on every entry being taken.
    checked: bool,
}

impl Default for IndexBuilder {
    fn default() -> Self {
        Self::new()
    }
}

impl IndexBuilder {
    pub fn new() -> Self {
        Self {
            idx: Index { name_off: vec![0], ..Index::default() },
            keep_folds: false,
            perm_ids: HashMap::new(),
            acl_ids: HashMap::new(),
            lengths: [(NO_PARENT, 0); 2],
            checked: false,
        }
    }

    /// How long the path of `id` is, one byte for each separator.
    fn path_length(&self, id: u32) -> usize {
        std::iter::successors(Some(id), |&id| self.idx.parent(id)).map(|id| self.idx.name(id).len() + 1).sum()
    }

    pub fn with_capacity(entries: usize, name_bytes: usize) -> Self {
        let mut b = Self::new();
        b.reserve(entries, name_bytes);
        b
    }

    fn reserve(&mut self, entries: usize, name_bytes: usize) {
        let b = self;
        b.idx.names.reserve_exact(name_bytes);
        b.idx.name_off.reserve_exact(entries);
        b.idx.parent.reserve_exact(entries);
        b.idx.size.reserve_exact(entries);
        b.idx.mtime.reserve_exact(entries);
        b.idx.created.reserve_exact(entries);
        b.idx.accessed.reserve_exact(entries);
        b.idx.changed.reserve_exact(entries);
        b.idx.attrs.reserve_exact(entries);
        b.idx.recent.reserve_exact(entries);
        b.idx.flags.reserve_exact(entries);
        b.idx.perm.reserve_exact(entries);
        b.idx.acl.reserve_exact(entries);
    }

    /// For a walk, which gives each entry its number before it is added: none is refused for the length of its path. Those
    /// it has take `long_paths` bytes (`LONG_PATHS`).
    pub(crate) fn checked(mut self, long_paths: usize) -> Self {
        self.checked = true;
        self.idx.long_paths = long_paths;
        self
    }

    /// Puts `parts` one after another in one index, each keeping its roots: the names, sizes, dates, attributes and
    /// permissions, not the access lists nor what is known of volumes.
    pub fn join_copied(parts: &[Index]) -> Result<Index, PushError> {
        let mut all = Self::with_capacity(
            parts.iter().map(Index::len).sum(),
            parts.iter().map(|part| part.names.len()).sum(),
        );
        parts.iter().try_for_each(|part| all.add_part(part))?;
        Ok(all.build())
    }

    /// The same with parts that are not needed any more: the others are added to the first, which is not copied, and each
    /// is freed as soon as it is in. The drives can have gigabytes of names.
    pub fn join(mut parts: Vec<Index>) -> Result<Index, PushError> {
        let plain = |i: &Index| {
            i.omitted == 0
                && i.acls.is_empty()
                && i.lists.is_empty()
                && i.network.is_empty()
                && i.volume_labels.is_empty()
                && i.reach.is_none()
                && i.children.is_none()
                && i.name_off.len() == i.len() + 1
        };
        if !parts.first().is_some_and(plain) {
            return Self::join_copied(&parts);
        }
        let rest = parts.split_off(1);
        let mut all = Self::edit(parts.remove(0));
        // The folded names are made anew at the end.
        all.keep_folds = false;
        all.idx.names_folded = Vec::new();
        all.idx.fold_off = None;
        all.idx.away = std::sync::Arc::default();
        all.reserve(rest.iter().map(Index::len).sum(), rest.iter().map(|part| part.names.len()).sum());
        for part in rest {
            all.add_part(&part)?;
        }
        Ok(all.build())
    }

    fn add_part(&mut self, part: &Index) -> Result<(), PushError> {
        let base = self.len() as u32;
        // Each drive's own paths were seen to when it was read.
        self.idx.long_paths += part.long_paths;
        let checked = std::mem::replace(&mut self.checked, true);
        for id in 0..part.len() as u32 {
            let (size, mtime) = part.stored_size_mtime(id);
            let parent = part.parent(id).map_or(NO_PARENT, |parent| parent + base);
            self.push_full(
                part.name(id),
                parent,
                size,
                mtime,
                part.flags(id),
                part.perm(id),
                part.stamps(id),
            )?;
        }
        self.checked = checked;
        Ok(())
    }

    /// Reopens a built index for changes.
    pub(crate) fn edit(mut idx: Index) -> Self {
        // The folder paths kept on the index were worked out from the arrays it had. Anything pushed
        // here would leave them too short, and a query that used them would index past their end.
        idx.derived = crate::query::Derived::default();
        let perm_ids = idx.perms.iter().enumerate().map(|(i, &p)| (p, i as u16)).collect();
        let acl_ids = idx.acls.iter().enumerate().map(|(i, acl)| (acl.clone(), i as u32 + 1)).collect();
        // A folded pool that was never built (a default index) is rebuilt at the end instead.
        let keep_folds =
            idx.names_folded.len() >= idx.names.len().min(1) && idx.name_off.len() == idx.len() + 1;
        Self { idx, keep_folds, perm_ids, acl_ids, lengths: [(NO_PARENT, 0); 2], checked: false }
    }

    /// Room for what `changes` can add, when the index has folded names to keep.
    fn make_room(&mut self, changes: &[Change]) {
        if !self.keep_folds {
            return;
        }
        let names = changes.iter().map(|c| match c {
            Change::Upsert { path, .. } => {
                path.len() - path.iter().rposition(|&c| c == b'/').map_or(0, |i| i + 1) + 1
            }
            Change::Remove { .. } | Change::Dates { .. } => 0,
        });
        let (entries, bytes) =
            names.filter(|&len| len > 0).fold((0, 0), |(n, bytes), len| (n + 1, bytes + len));
        self.idx.make_room(entries, bytes);
    }

    /// The table position for a combination, adding it if it is new. When the table is
    /// full, an entry nobody but root can enter is used: wrong, but never too permissive.
    fn intern(&mut self, perm: Perm) -> u16 {
        const CLOSED: Perm = Perm { uid: 0, gid: 0, mode: 0 };
        if let Some(&id) = self.perm_ids.get(&perm) {
            return id;
        }
        // Keep the last slot for `CLOSED` so there is always somewhere safe to point.
        let full = self.idx.perms.len() >= usize::from(u16::MAX) - 1;
        let perm = if full { CLOSED } else { perm };
        if let Some(&id) = self.perm_ids.get(&perm) {
            return id;
        }
        let id = self.idx.perms.len() as u16;
        self.idx.perms.push(perm);
        self.perm_ids.insert(perm, id);
        id
    }

    /// Appends the folded form of a name that is about to be added.
    fn fold_new_name(&mut self, name: &[u8]) {
        let idx = &mut self.idx;
        let before = idx.names_folded.len();
        crate::fold::fold_into(name, &mut idx.names_folded);
        idx.names_folded.push(0);
        let folded_len = idx.names_folded.len() - before;
        match &mut idx.fold_off {
            Some(off) => off.push(idx.names_folded.len() as u32),
            // Same length as the original so far; a name whose folded form is longer or
            // shorter makes the two pools drift apart, which needs offsets of its own.
            None if folded_len == name.len() + 1 => {}
            None => {
                let mut off = idx.name_off.clone();
                off.push(idx.names_folded.len() as u32);
                idx.fold_off = Some(off);
            }
        }
    }

    /// Adds an entry that everyone may see.
    pub fn push(
        &mut self,
        name: &[u8],
        parent: u32,
        size: u64,
        mtime: i64,
        flags: u8,
    ) -> Result<u32, PushError> {
        self.push_with(name, parent, size, mtime, flags, Perm::OPEN)
    }

    pub fn push_with(
        &mut self,
        name: &[u8],
        parent: u32,
        size: u64,
        mtime: i64,
        flags: u8,
        perm: Perm,
    ) -> Result<u32, PushError> {
        self.push_full(name, parent, size, mtime, flags, perm, Stamps::default())
    }

    /// Takes flags off an entry already added (an implied folder the list then names).
    pub fn clear_flags(&mut self, id: u32, flags: u8) {
        self.idx.flags[id as usize] &= !flags;
    }

    /// Records the extra times and attributes of an entry already added.
    pub fn set_stamps(&mut self, id: u32, s: Stamps) {
        let i = id as usize;
        self.idx.recent[i] = s.recent;
        self.idx.changed[i] = s.changed;
        if let Some(slot) = self.idx.created.get_mut(i) {
            *slot = s.created;
        }
        if let Some(slot) = self.idx.accessed.get_mut(i) {
            *slot = s.accessed;
        }
        if let Some(slot) = self.idx.attrs.get_mut(i) {
            *slot = s.attrs;
        }
    }

    #[allow(clippy::too_many_arguments)]
    pub fn push_full(
        &mut self,
        name: &[u8],
        parent: u32,
        size: u64,
        mtime: i64,
        flags: u8,
        perm: Perm,
        stamps: Stamps,
    ) -> Result<u32, PushError> {
        self.push_full_acl(name, parent, size, mtime, flags, perm, stamps, None)
    }

    /// Like `push_full`, with the entry's access control list (read for directories).
    #[allow(clippy::too_many_arguments)]
    pub fn push_full_acl(
        &mut self,
        name: &[u8],
        parent: u32,
        size: u64,
        mtime: i64,
        flags: u8,
        perm: Perm,
        stamps: Stamps,
        acl: Option<&[u8]>,
    ) -> Result<u32, PushError> {
        let id = self.idx.parent.len();
        if id >= (u32::MAX - 1) as usize {
            return Err(PushError::Full);
        }
        if parent != NO_PARENT && parent as usize >= id {
            return Err(PushError::BadParent);
        }
        // A volume made by hand can have `../../home/someone/file` for a name: the entry would have the rights the volume
        // gives it, and its path would be that of another file, which the service can read. A root's name is a path.
        let leads = || name.contains(&b'/') || matches!(name, b"" | b"." | b"..");
        if name.contains(&0) || parent != NO_PARENT && leads() {
            return Err(PushError::BadName);
        }
        if flags & FLAG_DIR != 0 && parent != NO_PARENT && !self.checked {
            let known = self.lengths.iter().find(|(id, _)| *id == parent);
            let above = known.map_or_else(|| self.path_length(parent), |&(_, length)| length);
            let long = if above + name.len() > LONG_PATH { above + name.len() } else { 0 };
            if long > LONGEST_PATH || long > 0 && self.idx.long_paths + long > LONG_PATHS {
                left_out(&self.idx.path_bytes(parent));
                return Err(PushError::BadName);
            }
            self.idx.long_paths += long;
            self.lengths = [(parent, above), (id as u32, above + name.len() + 1)];
        }
        let end = self.idx.names.len() + name.len() + 1;
        let end = u32::try_from(end).map_err(|_| PushError::Full)?;
        let perm = self.intern(perm);
        let acl = acl.map_or(0, |acl| self.intern_acl(acl));
        if self.keep_folds {
            self.fold_new_name(name);
        }
        self.idx.names.extend_from_slice(name);
        self.idx.names.push(0);
        self.idx.name_off.push(end);
        self.idx.parent.push(parent);
        let omitted = self.idx.omitted;
        if omitted & omit::SIZE == 0 {
            self.idx.size.push(size);
        }
        if omitted & omit::MODIFIED == 0 {
            self.idx.mtime.push(mtime);
        }
        if omitted & omit::CREATED == 0 {
            self.idx.created.push(stamps.created);
        }
        if omitted & omit::ACCESSED == 0 {
            self.idx.accessed.push(stamps.accessed);
        }
        self.idx.changed.push(stamps.changed);
        if omitted & omit::ATTRIBUTES == 0 {
            self.idx.attrs.push(stamps.attrs);
        }
        self.idx.recent.push(stamps.recent);
        self.idx.flags.push(flags);
        self.idx.perm.push(perm);
        self.idx.acl.push(acl);
        if let Some(mut children) = self.idx.children.take() {
            if !children.added(&self.idx) {
                *children = crate::children::Children::of(&self.idx);
            }
            self.idx.children = Some(children);
        }
        Ok(id as u32)
    }

    /// The table position for an access control list, adding it if it is new. The table is 1-based
    /// so that 0 can mean "none"; when it is full, 0 is used and the mode bits stay in charge.
    fn intern_acl(&mut self, acl: &[u8]) -> u32 {
        if let Some(&id) = self.acl_ids.get(acl) {
            return id;
        }
        if self.idx.acls.len() >= u32::MAX as usize - 1 {
            return 0;
        }
        let id = self.idx.acls.len() as u32 + 1;
        self.idx.acls.push(acl.to_vec());
        self.acl_ids.insert(acl.to_vec(), id);
        id
    }

    /// Copies the subtree of `src` below `src_root` in as a new root named `name`.
    /// Entries in `skip` are left out with everything below them; entries in `covered`
    /// are kept without their contents.
    pub fn graft(
        &mut self,
        src: &Index,
        src_root: u32,
        name: &[u8],
        skip: &HashSet<u32>,
        covered: &HashSet<u32>,
    ) -> Result<(), PushError> {
        const ABSENT: u32 = u32::MAX;
        let root = src_root as usize;
        let mut new_id = vec![ABSENT; src.len().saturating_sub(root)];
        let new_root = self.push_full_acl(
            name,
            NO_PARENT,
            0,
            src.mtime.get(root).copied().unwrap_or(0),
            FLAG_DIR,
            src.perm(src_root),
            src.stamps(src_root),
            src.acl(src_root),
        )?;
        new_id[0] = new_root;
        for (_, label) in src.volume_labels.iter().filter(|(id, _)| *id == src_root) {
            self.idx.volume_labels.push((new_root, label.clone()));
        }
        for id in root + 1..src.len() {
            let parent = src.parent[id];
            if parent == NO_PARENT
                || (parent as usize) < root
                || skip.contains(&(id as u32))
                || covered.contains(&parent)
            {
                continue;
            }
            let new_parent = new_id[parent as usize - root];
            if new_parent != ABSENT {
                let added = self.push_full_acl(
                    src.name(id as u32),
                    new_parent,
                    src.size.get(id).copied().unwrap_or(0),
                    src.mtime[id],
                    src.flags[id],
                    src.perm(id as u32),
                    src.stamps(id as u32),
                    src.acl(id as u32),
                );
                // Its path can be too long here and was not where it comes from.
                new_id[id - root] = match added {
                    Err(PushError::BadName) => continue,
                    added => added?,
                };
            }
        }
        Ok(())
    }

    /// Copies every entry of `src` in, keeping its roots as roots.
    /// What either leaves out, the result leaves out.
    pub fn append(&mut self, src: &Index) -> Result<(), PushError> {
        self.idx.omit(src.omitted);
        let base = self.idx.parent.len() as u32;
        self.idx.make_room(src.len(), src.names.len());
        self.idx.long_paths += src.long_paths;
        let checked = std::mem::replace(&mut self.checked, true);
        for id in 0..src.len() {
            let (size, mtime) = src.stored_size_mtime(id as u32);
            let parent = if src.parent[id] == NO_PARENT { NO_PARENT } else { src.parent[id] + base };
            self.push_full_acl(
                src.name(id as u32),
                parent,
                size,
                mtime,
                src.flags[id],
                src.perm(id as u32),
                src.stamps(id as u32),
                src.acl(id as u32),
            )?;
        }
        self.checked = checked;
        for (root, label) in &src.volume_labels {
            self.idx.volume_labels.push((root + base, label.clone()));
        }
        self.idx.network.extend(src.network.iter().map(|ids| ids.start + base..ids.end + base));
        if self.idx.away.is_empty() {
            self.idx.away = src.away.clone();
        }
        if self.idx.reach.is_none() {
            self.idx.reach = src.reach.clone();
        }
        for list in &src.lists {
            let ids = list.ids.start + base..list.ids.end + base;
            self.idx.lists.push(ListTree { source: list.source, ids, rights: list.rights.clone() });
        }
        Ok(())
    }

    /// `append` for an index that is not needed any more: the first one is taken as it is instead of copied.
    pub fn append_owned(&mut self, src: Index) -> Result<(), PushError> {
        if self.is_empty() && self.idx.volume_labels.is_empty() {
            let omitted = self.idx.omitted;
            *self = Self::edit(src);
            self.idx.omit(omitted);
            return Ok(());
        }
        self.append(&src)
    }

    /// Records the file system label of root entry `root`.
    pub fn volume_label(&mut self, root: u32, label: &str) {
        self.idx.volume_labels.push((root, label.into()));
    }

    /// Entries added so far.
    pub fn len(&self) -> usize {
        self.idx.parent.len()
    }

    pub fn is_empty(&self) -> bool {
        self.idx.parent.is_empty()
    }

    pub fn build(self) -> Index {
        if self.keep_folds { self.idx.finish_keeping_folds() } else { self.idx.finish() }
    }
}

#[cfg(test)]
mod tests {
    #[test]
    fn parts_joined_in_place_are_as_parts_copied() {
        let drive = |root: &str, names: &[&str]| {
            let mut b = IndexBuilder::new();
            let stamps = Stamps { created: 5, accessed: 6, changed: 7, attrs: 0x20, recent: 8 };
            let top = b.push_full(root.as_bytes(), NO_PARENT, 0, 1, FLAG_DIR, Perm::OPEN, stamps).unwrap();
            let folder = b.push_full(b"Folder", top, 0, 2, FLAG_DIR, Perm::OPEN, stamps).unwrap();
            for (i, name) in names.iter().enumerate() {
                b.push_full(name.as_bytes(), folder, i as u64, 3, 0, Perm::OPEN, stamps).unwrap();
            }
            b.build()
        };
        let parts =
            || vec![drive("C:/", &["A.txt", "\u{130}x"]), drive("D:/", &[]), drive("E:/", &["\u{c4}B"])];
        let bytes = |index: &Index| {
            let mut out = Vec::new();
            index.write_index(&mut out).unwrap();
            out
        };
        let (joined, copied) =
            (IndexBuilder::join(parts()).unwrap(), IndexBuilder::join_copied(&parts()).unwrap());
        assert_eq!(joined.len(), 9);
        assert_eq!(bytes(&joined), bytes(&copied));
        assert_eq!((&joined.names_folded, &joined.fold_off), (&copied.names_folded, &copied.fold_off));
        assert_eq!(IndexBuilder::join(Vec::new()).unwrap().len(), 0);
        // One that left something out is copied, so that nothing is missing for the others.
        let mut first = parts();
        first[0].omit(crate::omit::CREATED);
        assert_eq!(IndexBuilder::join(first).unwrap().stamps(8).created, 5);
    }

    /// An index that keeps its entries by folder and name ends every batch of changes as one that does not.
    #[test]
    fn changes_give_the_same_index_with_and_without_the_table() {
        let mut b = IndexBuilder::new();
        let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
        let data = b.push(b"/data", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
        for top in [root, data] {
            for d in 0..5 {
                let dir = b.push(format!("d{d}").as_bytes(), top, 0, 0, FLAG_DIR).unwrap();
                for f in 0..5 {
                    b.push(format!("f{f}").as_bytes(), dir, 1, 1, 0).unwrap();
                }
            }
        }
        // A list made by hand may name a file twice; the first is the one found.
        b.push(b"f0", 2, 9, 9, 0).unwrap();
        let mut plain = b.build();
        let mut kept = plain.clone();
        kept.keep_children();
        // Repeatable numbers, to pick what each change does and where.
        let mut seed = 7u64;
        let mut next = |n: u64| {
            seed = seed.wrapping_mul(6_364_136_223_846_793_005).wrapping_add(1_442_695_040_888_963_407);
            (seed >> 33) % n
        };
        for round in 0..600 {
            let changes: Vec<Change> = (0..next(12) + 1)
                .map(|_| {
                    let mut path = String::from(if next(2) == 0 { "" } else { "/data" });
                    let depth = next(3) + 1;
                    for _ in 1..depth {
                        path += &format!("/d{}", next(8));
                    }
                    let dir = next(3) == 0;
                    path += &format!(
                        "/{}{}",
                        if dir || next(9) == 0 { "d" } else { "f" },
                        next(if dir { 8 } else { 60 })
                    );
                    let path = path.into_bytes();
                    if next(3) == 0 {
                        Change::Remove { path }
                    } else {
                        let flags = if dir { FLAG_DIR } else { 0 };
                        let perm = Perm { uid: next(3) as u32, gid: 0, mode: 0o644 };
                        Change::Upsert { path, size: round, mtime: 3, flags, perm, stamps: Stamps::default() }
                    }
                })
                .collect();
            let (a, was) = plain.apply_noting_recent(&changes, false);
            let (b, is) = kept.apply_noting_recent(&changes, false);
            assert_eq!(was, is, "round {round}");
            assert_eq!((&a.names, &a.names_folded, &a.parent), (&b.names, &b.names_folded, &b.parent));
            assert_eq!((&a.flags, &a.size, &a.perm), (&b.flags, &b.size, &b.perm), "round {round}");
            // What is counted as removed is what is gone, and nothing is left below a removed folder.
            assert!((0..a.len()).all(|i| a.parent[i] == NO_PARENT
                || a.flags[a.parent[i] as usize] & FLAG_DELETED == 0
                || a.flags[i] & FLAG_DELETED != 0));
            let paths: Vec<Vec<u8>> = (0..b.len() as u32).map(|id| b.lookup_path(id)).collect();
            let refs: Vec<&[u8]> = paths.iter().map(Vec::as_slice).collect();
            assert_eq!(a.find_paths(&refs), b.find_paths(&refs), "round {round}");
            (plain, kept) = (a, b);
        }
        assert!(kept.len() > 1000, "enough was added for the table to grow: {}", kept.len());
        assert!(kept.children.is_some());
    }

    /// The counts `apply` reports are what the flags say, a removed folder's contents included.
    #[test]
    fn removed_entries_are_counted_with_what_is_below_them() {
        let mut b = IndexBuilder::new();
        let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
        let a = b.push(b"a", root, 0, 0, FLAG_DIR).unwrap();
        let deep = b.push(b"deep", a, 0, 0, FLAG_DIR).unwrap();
        b.push(b"x", deep, 0, 0, 0).unwrap();
        b.push(b"a.txt", root, 0, 0, 0).unwrap();
        let (index, stats) = b.build().apply(&[
            Change::Remove { path: b"/a.txt".to_vec() },
            Change::Remove { path: b"/a.txt".to_vec() },
            Change::Remove { path: b"/a/deep/x".to_vec() },
            Change::Remove { path: b"/a".to_vec() },
        ]);
        assert_eq!((stats.removed, index.live_len()), (4, 1));
    }

    /// Taking an index over instead of copying it gives the same index, and leaves nothing deleted in it.
    #[test]
    fn a_folder_gets_a_new_date_without_counting_as_changed() {
        let up = |path: &str, flags: u8| Change::Upsert {
            path: path.into(),
            size: 1,
            mtime: 10,
            flags,
            perm: Perm { uid: 0, gid: 0, mode: 0o755 },
            stamps: Stamps::default(),
        };
        let dates = |path: &str| Change::Dates {
            path: path.into(),
            mtime: 99,
            stamps: Stamps { changed: 98, ..Stamps::default() },
        };
        let mut b = IndexBuilder::new();
        b.push(b"/", NO_PARENT, 0, 1, FLAG_DIR).unwrap();
        let (idx, _) = b.build().apply(&[up("/a", FLAG_DIR), up("/f.txt", 0)]);
        let id = |idx: &Index, path: &str| idx.find_paths(&[path.as_bytes()])[0];
        let (a, f) = (id(&idx, "/a").unwrap(), id(&idx, "/f.txt").unwrap());
        let recent = idx.stamps(a).recent;
        assert_ne!(recent, 0);
        let (idx, stats) =
            idx.apply_noting_recent(&[dates("/a"), dates("/f.txt"), dates("/none"), dates("/")], false);
        assert_eq!((stats.added, stats.updated), (0, 2));
        assert_eq!((idx.mtime(a), idx.stamps(a).changed, idx.stamps(a).recent), (99, 98, recent));
        assert_eq!((idx.mtime(f), idx.mtime(0)), (10, 99));
        assert!(id(&idx, "/none").is_none());
    }

    #[test]
    fn a_folder_with_a_path_too_long_is_left_out() {
        let mut b = IndexBuilder::new();
        let mut parent = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
        let name = [b'n'; 99];
        let mut deep = 0;
        while let Ok(id) = b.push(&name, parent, 0, 0, FLAG_DIR) {
            (parent, deep) = (id, deep + 1);
        }
        assert_eq!(deep, LONGEST_PATH / 100);
        assert_eq!(b.push(&name, parent, 0, 0, FLAG_DIR), Err(PushError::BadName));
        let file = b.push(&name, parent, 0, 0, 0).unwrap();
        assert!(b.push(b"beside", 0, 0, 0, FLAG_DIR).is_ok());
        assert_eq!(b.build().path_bytes(file).len(), (deep + 1) * 100);
    }

    #[test]
    fn many_folders_with_long_paths_are_left_out() {
        let mut b = IndexBuilder::new();
        let mut parent = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
        for _ in 0..60 {
            parent = b.push(&[b'n'; 250], parent, 0, 0, FLAG_DIR).unwrap();
        }
        let many = (0..100_000u32)
            .take_while(|n| b.push(&n.to_ne_bytes().map(|b| b | 0x80), parent, 0, 0, FLAG_DIR).is_ok());
        let many = many.count();
        assert!((LONG_PATHS / 15_100..LONG_PATHS / 15_000).contains(&(many + 32)), "{many}");
        // Others go on, also once the index is changed.
        let mut b = IndexBuilder::edit(b.build());
        assert!(b.push(b"beside", 0, 0, 0, FLAG_DIR).is_ok());
        assert!(b.push(b"below", parent, 0, 0, 0).is_ok());
        assert!(b.push(b"deeper", parent, 0, 0, FLAG_DIR).is_err());
    }

    #[test]
    fn an_index_taken_over_is_the_index_copied() {
        let make = |mount: &str, names: &[&str]| {
            let mut b = IndexBuilder::new();
            let root = b.push(mount.as_bytes(), NO_PARENT, 0, 0, FLAG_DIR).unwrap();
            b.volume_label(root, mount);
            for (i, name) in names.iter().enumerate() {
                let perm = Perm { uid: i as u32, gid: 7, mode: 0o640 };
                b.push_full_acl(
                    name.as_bytes(),
                    root,
                    i as u64,
                    5,
                    0,
                    perm,
                    Stamps::default(),
                    Some(&[i as u8, 1]),
                )
                .unwrap();
            }
            b.build()
        };
        // A name whose folded form has another length gives the folded names offsets of their own.
        let (first, second) = (make("/a", &["One", "\u{130}x", "Two"]), make("/b", &["Three", "\u{130}y"]));
        let (mut copied, mut taken) = (IndexBuilder::new(), IndexBuilder::new());
        copied.append(&first).unwrap();
        copied.append(&second).unwrap();
        taken.append_owned(first).unwrap();
        taken.append_owned(second).unwrap();
        let (copied, taken) = (copied.build(), taken.build());
        assert_eq!(copied.len(), taken.len());
        assert_eq!(copied.volume_labels, taken.volume_labels);
        for id in 0..copied.len() as u32 {
            assert_eq!(copied.path_bytes(id), taken.path_bytes(id));
            assert_eq!(copied.name_folded(id), taken.name_folded(id));
            assert_eq!((copied.perm(id), copied.acl(id)), (taken.perm(id), taken.acl(id)));
            assert_eq!((copied.size(id), copied.mtime(id)), (taken.size(id), taken.mtime(id)));
        }
        let none = crate::exclude::Excludes::default();
        assert_eq!(taken.clone().into_filtered(&none).len(), taken.len());
        let (removed, _) = taken.apply(&[Change::Remove { path: b"/a/One".to_vec() }]);
        let all = removed.len();
        assert_eq!(removed.into_filtered(&none).len(), all - 1);
    }

    #[test]
    fn many_paths_are_resolved_in_one_quick_pass() {
        // 4,000 folders of 20 files each; a metadata file's worth of targets in every folder: 12,000 paths. Looking each
        // target up among a folder's children by comparing against every other target took seconds at this size.
        let mut b = IndexBuilder::new();
        let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
        let mut paths: Vec<Vec<u8>> = Vec::new();
        for f in 0..4000 {
            let folder = b.push(format!("folder-{f}").as_bytes(), root, 0, 0, FLAG_DIR).unwrap();
            for i in 0..20 {
                b.push(format!("file-{i}.txt").as_bytes(), folder, 1, 1, 0).unwrap();
            }
            for i in [1, 2, 3] {
                paths.push(format!("/folder-{f}/file-{i}.txt").into_bytes());
            }
        }
        paths.push(b"/folder-1/missing.txt".to_vec());
        let index = b.build();
        let refs: Vec<&[u8]> = paths.iter().map(Vec::as_slice).collect();
        let started = std::time::Instant::now();
        let found = index.find_paths(&refs);
        assert!(started.elapsed() < std::time::Duration::from_secs(2), "took {:?}", started.elapsed());
        assert_eq!(found.iter().flatten().count(), 12_000);
        assert_eq!(found.last(), Some(&None));
        let id = found[4].unwrap();
        assert_eq!(index.path_lossy(id).replace('\\', "/"), "/folder-1/file-2.txt");
    }

    use super::*;

    #[test]
    fn paths_and_fields() {
        let sep = std::path::MAIN_SEPARATOR;
        let mut b = IndexBuilder::new();
        let root = b.push(format!("{sep}").as_bytes(), NO_PARENT, 0, 0, FLAG_DIR).unwrap();
        let home = b.push(b"home", root, 0, 0, FLAG_DIR).unwrap();
        let file = b.push(b"Notes.TXT", home, 42, 7, 0).unwrap();
        let idx = b.build();
        assert_eq!(idx.len(), 3);
        assert_eq!(idx.name(file), b"Notes.TXT");
        assert_eq!(idx.path_lossy(file), format!("{sep}home{sep}Notes.TXT"));
        assert_eq!(
            (idx.size(file), idx.mtime(file), idx.is_dir(file), idx.is_dir(home)),
            (42, 7, false, true)
        );
        assert_eq!(idx.parent(root), None);
    }

    #[cfg(unix)]
    #[test]
    fn resolve_and_graft() {
        let mut b = IndexBuilder::new();
        let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
        let home = b.push(b"home", root, 0, 0, FLAG_DIR).unwrap();
        let boot = b.push(b"boot", root, 0, 5, FLAG_DIR).unwrap();
        let tmp = b.push(b"tmp", root, 0, 0, FLAG_DIR).unwrap();
        let user = b.push(b"user", home, 0, 9, FLAG_DIR).unwrap();
        b.push(b"hidden", boot, 1, 0, 0).unwrap();
        b.push(b"stale", tmp, 2, 0, 0).unwrap();
        let file = b.push(b"notes.txt", user, 3, 4, 0).unwrap();
        let src = b.build();

        let paths: [&[u8]; 5] = [b"/home/user", b"home/user/notes.txt", b"", b"/home/nobody", b"/tmp"];
        assert_eq!(src.resolve_paths(root, &paths), [Some(user), Some(file), Some(root), None, Some(tmp)]);

        // Mount `/home/user` at `/mnt/u`.
        let mut out = IndexBuilder::new();
        out.graft(&src, user, b"/mnt/u", &HashSet::new(), &HashSet::new()).unwrap();
        // Then the whole volume at `/`, dropping `boot` and keeping `tmp` empty.
        out.graft(&src, root, b"/", &HashSet::from([boot]), &HashSet::from([tmp])).unwrap();
        let out = out.build();
        let all: Vec<String> = (0..out.len() as u32).map(|id| out.path_lossy(id)).collect();
        let want = ["/mnt/u", "/mnt/u/notes.txt", "/", "/home", "/tmp", "/home/user", "/home/user/notes.txt"];
        assert_eq!(all, want);
        assert_eq!((out.size(1), out.mtime(1), out.mtime(0)), (3, 4, 9));

        let mut both = IndexBuilder::new();
        both.append(&out).unwrap();
        both.append(&out).unwrap();
        let both = both.build();
        assert_eq!(both.len(), out.len() * 2);
        assert_eq!(both.path_lossy(out.len() as u32 + 1), all[1]);
    }

    /// Batches made at random are applied as their changes one after the other are to a plain table of paths.
    #[test]
    #[cfg(unix)] // spells paths with `/`
    fn random_batches_leave_what_a_table_of_paths_has() {
        type Table = std::collections::BTreeMap<String, bool>;
        let mut seed = 0x9e37_79b9_7f4a_7c15u64;
        let mut random = |below: usize| {
            seed ^= seed << 13;
            seed ^= seed >> 7;
            seed ^= seed << 17;
            (seed % below as u64) as usize
        };
        for keep in [true, false] {
            let mut b = IndexBuilder::new();
            b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
            b.push(b"/m/mnt", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
            let mut index = b.build();
            if keep {
                index.keep_children();
            }
            let mut table: Table = [("/".to_owned(), true), ("/m/mnt".to_owned(), true)].into();
            for _ in 0..400 {
                let mut changes = Vec::new();
                for _ in 0..1 + random(30) {
                    let mut path = if random(4) == 0 { "/m/mnt".to_owned() } else { String::new() };
                    for _ in 0..1 + random(4) {
                        path = format!("{path}/{}", ["a", "b", "a b", "a.x"][random(4)]);
                    }
                    let take_away = |table: &mut Table| {
                        let below = format!("{path}/");
                        table.retain(|p, _| *p != path && !p.starts_with(&below));
                    };
                    if random(3) == 0 {
                        take_away(&mut table);
                        changes.push(Change::Remove { path: path.clone().into_bytes() });
                        continue;
                    }
                    let folder = random(2) == 0;
                    if table.get(&path).is_some_and(|had| *had != folder) {
                        take_away(&mut table);
                    }
                    let parent = match path.rsplit_once('/').unwrap().0 {
                        "" => "/",
                        parent => parent,
                    };
                    if table.get(parent) == Some(&true) {
                        table.insert(path.clone(), folder);
                    }
                    changes.push(Change::Upsert {
                        path: path.into_bytes(),
                        size: 1,
                        mtime: 1,
                        flags: if folder { FLAG_DIR } else { 0 },
                        perm: Perm::OPEN,
                        stamps: Stamps::default(),
                    });
                }
                index = index.apply(&changes).0;
                let mut has: Vec<(String, bool)> = (0..index.len() as u32)
                    .filter(|&id| !index.is_deleted(id))
                    .map(|id| (String::from_utf8(index.path_bytes(id)).unwrap(), index.is_dir(id)))
                    .collect();
                has.sort();
                let table: Vec<(String, bool)> = table.iter().map(|(p, d)| (p.clone(), *d)).collect();
                assert_eq!(has, table, "after {changes:?}");
            }
        }
    }

    #[test]
    #[cfg(unix)] // spells paths with `/`
    fn apply_changes_and_compact() {
        use crate::SearchOptions;
        let mut b = IndexBuilder::new();
        let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
        let home = b.push(b"/home", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
        let docs = b.push(b"docs", home, 0, 0, FLAG_DIR).unwrap();
        b.push(b"old.txt", docs, 1, 1, 0).unwrap();
        b.push(b"keep.txt", docs, 2, 2, 0).unwrap();
        b.push(b"etc", root, 0, 0, FLAG_DIR).unwrap();
        let idx = b.build();
        let up = |path: &str, size: u64, flags: u8| Change::Upsert {
            path: path.into(),
            size,
            mtime: 7,
            flags,
            perm: Perm::OPEN,
            stamps: Stamps::default(),
        };
        let rm = |path: &str| Change::Remove { path: path.into() };

        let (idx, stats) = idx.apply(&[
            up("/home/docs/new.txt", 10, 0),      // added
            up("/home/docs/keep.txt", 99, 0),     // updated in place
            rm("/home/docs/old.txt"),             // removed
            up("/home/docs/sub", 0, FLAG_DIR),    // new folder ...
            up("/home/docs/sub/inner.txt", 5, 0), // ... and a file in it, same batch
            up("/etc/hosts", 3, 0),               // lands under the `/` root, not `/home`
            up("/nowhere/x/y.txt", 1, 0),         // parent unknown
            rm("/home/docs/never-existed"),
        ]);
        assert_eq!(stats, ApplyStats { added: 4, updated: 1, removed: 1, unresolved: 1 });
        let all = |idx: &Index| {
            let mut v: Vec<String> =
                idx.search("", SearchOptions::default()).iter().map(|&id| idx.path_lossy(id)).collect();
            v.sort();
            v
        };
        let want = [
            "/",
            "/etc",
            "/etc/hosts",
            "/home",
            "/home/docs",
            "/home/docs/keep.txt",
            "/home/docs/new.txt",
            "/home/docs/sub",
            "/home/docs/sub/inner.txt",
        ];
        assert_eq!(all(&idx), want);
        assert!(idx.search("old.txt", SearchOptions::default()).is_empty());
        let keep = idx.search("keep.txt", SearchOptions::default())[0];
        assert_eq!((idx.size(keep), idx.mtime(keep)), (99, 7));

        // Removing a folder removes what is below it, including entries added in the same batch.
        let (idx, stats) = idx.apply(&[
            up("/home/docs/sub/late.txt", 1, 0),
            rm("/home/docs/sub"),
            up("/home/docs/sub", 4, 0),
        ]);
        assert_eq!((stats.added, stats.removed), (2, 3));
        let sub = idx.search("sub", SearchOptions::default());
        assert_eq!((sub.len(), idx.is_dir(sub[0]), idx.size(sub[0])), (1, false, 4));
        assert_eq!(idx.live_len(), 8);
        assert!(idx.len() > idx.live_len());

        let compact = idx.compact();
        assert_eq!((compact.len(), compact.live_len()), (8, 8));
        assert_eq!(all(&compact), all(&idx));
    }

    #[test]
    fn visibility_follows_directory_permissions() {
        use crate::SearchOptions;
        let dir = |mode| Perm { uid: 1000, gid: 100, mode };
        let mut b = IndexBuilder::new();
        let root =
            b.push_with(b"/", NO_PARENT, 0, 0, FLAG_DIR, Perm { uid: 0, gid: 0, mode: 0o755 }).unwrap();
        let open = b.push_with(b"open", root, 0, 0, FLAG_DIR, dir(0o755)).unwrap();
        let private = b.push_with(b"private", root, 0, 0, FLAG_DIR, dir(0o700)).unwrap();
        let group = b.push_with(b"group", root, 0, 0, FLAG_DIR, dir(0o750)).unwrap();
        let no_list = b.push_with(b"nolist", root, 0, 0, FLAG_DIR, dir(0o711)).unwrap();
        let a = b.push_with(b"a.txt", open, 1, 0, 0, dir(0o600)).unwrap();
        let inner = b.push_with(b"inner", private, 0, 0, FLAG_DIR, dir(0o777)).unwrap();
        let deep = b.push_with(b"deep.txt", inner, 1, 0, 0, dir(0o644)).unwrap();
        let g = b.push_with(b"g.txt", group, 1, 0, 0, dir(0o644)).unwrap();
        let n = b.push_with(b"n.txt", no_list, 1, 0, 0, dir(0o644)).unwrap();
        let idx = b.build();
        let see = |uid, gids: &[u32]| {
            let v = idx.visible_to(uid, gids);
            let mut ids = idx.search("", SearchOptions::default());
            ids.retain(|&id| idx.is_visible(&v, id));
            ids
        };
        let top = [root, open, private, group, no_list];
        // A stranger sees the folders themselves and what is in the world-readable one. A file's
        // own mode does not matter: seeing a name needs only its folder.
        assert_eq!(see(2000, &[2000]), [&top[..], &[a]].concat());
        // A member of the group also gets into `group`, but not `private` or `nolist`.
        assert_eq!(see(2000, &[5, 100]), [&top[..], &[a, g]].concat());
        // The owner and root see everything, including below a private folder.
        assert_eq!(see(1000, &[]), [&top[..], &[a, inner, deep, g, n]].concat());
        assert_eq!(see(0, &[]).len(), idx.len());
        assert_eq!(idx.perm(deep), dir(0o644));
    }

    /// #136: a file list names paths in a folder of Alice's that Bob may not enter, and Bob may read the list. What
    /// happens in the folder is told by path, and must reach the folder, never the list's copy of it.
    #[test]
    fn what_changes_on_the_disk_never_lands_in_a_file_list() {
        const ALICE: u32 = 1001;
        const BOB: u32 = 1002;
        const CAROL: u32 = 1003;
        let owned = |uid, mode| Perm { uid, gid: uid, mode };
        let mut b = IndexBuilder::new();
        let root = b.push_with(b"/", NO_PARENT, 0, 0, FLAG_DIR, owned(0, 0o755)).unwrap();
        let home = b.push_with(b"home", root, 0, 0, FLAG_DIR, owned(0, 0o755)).unwrap();
        let alice = b.push_with(b"alice", home, 0, 0, FLAG_DIR, owned(ALICE, 0o700)).unwrap();
        b.push_with(b"report.pdf", alice, 100, 1, 0, owned(ALICE, 0o600)).unwrap();
        let machine = b.build();
        let list = crate::filelist::parse(
            "bob.efu",
            b"Filename,Size\n/home/alice/report.pdf,5\n/home/alice/old.txt,6\n/home/alice/.metadata.efu,7\n",
        )
        .unwrap();
        let rights = |file| ListRights { folders: vec![(owned(0, 0o755), None)], file: (file, None) };
        let see = |idx: &Index, uid: u32, query: &str| -> Vec<(String, u64)> {
            let v = idx.visible_to(uid, &[uid]);
            let mut ids = idx.query(query, &crate::QueryOptions::default()).unwrap();
            ids.retain(|&id| idx.is_visible(&v, id));
            let mut out: Vec<_> =
                ids.iter().map(|&id| (idx.path_lossy(id).replace('\\', "/"), idx.size(id))).collect();
            out.sort();
            out
        };
        let row = |name: &str, size| (format!("/home/alice/{name}"), size);
        let change = |name: &str, size| Change::Upsert {
            path: format!("/home/alice/{name}").into_bytes(),
            size,
            mtime: 2,
            flags: 0,
            perm: owned(ALICE, 0o600),
            stamps: Stamps::default(),
        };
        for keep in [false, true] {
            let mut idx = machine.clone();
            if keep {
                idx.keep_children();
            }
            let idx = idx.with_list(1, &list.index, rights(owned(BOB, 0o600))).unwrap();
            assert_eq!(see(&idx, BOB, "file: report"), [row("report.pdf", 5)], "the list's own");
            assert_eq!(see(&idx, ALICE, "file: report"), [row("report.pdf", 100)], "not her list");
            assert_eq!(see(&idx, 0, "file: report"), [row("report.pdf", 5), row("report.pdf", 100)]);
            assert!(see(&idx, CAROL, "file:").is_empty());
            assert!(idx.metadata_files().is_empty(), "a listed .metadata.efu is not one of the machine's");

            // A path means the file on the machine, and a path only the list has means nothing.
            let real = idx.find_paths(&[b"/home/alice/report.pdf"])[0].unwrap();
            assert!(!idx.is_listed(real) && idx.size(real) == 100);
            assert_eq!(idx.find_paths(&[b"/home/alice/old.txt"]), [None]);

            // Alice edits, creates and (for the path only the list had) creates again.
            let (idx, stats) =
                idx.apply(&[change("report.pdf", 200), change("secret.txt", 1), change("old.txt", 2)]);
            assert_eq!((stats.updated, stats.added, stats.unresolved), (1, 2, 0));
            let bobs = [row(".metadata.efu", 7), row("old.txt", 6), row("report.pdf", 5)];
            assert_eq!(see(&idx, BOB, "file:"), bobs, "nothing of Alice's folder shows");
            assert_eq!(
                see(&idx, ALICE, "file:"),
                [row("old.txt", 2), row("report.pdf", 200), row("secret.txt", 1)]
            );
            // Removing the real file leaves the listed one; removing the folder, or the whole disk, does too.
            let gone = |path: &[u8]| Change::Remove { path: path.to_vec() };
            for path in [&b"/home/alice/report.pdf"[..], b"/home/alice", b"/"] {
                let (after, _) = idx.clone().apply(&[gone(path)]);
                assert_eq!(see(&after, BOB, "file:"), bobs, "{}", String::from_utf8_lossy(path));
                assert!(see(&after, ALICE, "file: report").is_empty());
                // Rebuilt without what is gone, and put together with a fresh disk as a rescan does.
                let mut builder = IndexBuilder::new();
                builder.append(&machine).unwrap();
                builder.append(&after.without(&|id| !after.is_listed(id))).unwrap();
                let joined = builder.build();
                for rebuilt in [after.compact(), joined] {
                    assert_eq!(see(&rebuilt, BOB, "file:"), bobs);
                    assert!(see(&rebuilt, CAROL, "file:").is_empty(), "still not for everyone");
                }
            }
            // Nobody reads what a list names, root included, and the sizes of folders do not mix.
            for id in (0..idx.len() as u32).filter(|&id| idx.is_listed(id)) {
                assert!([0, ALICE, BOB].iter().all(|&uid| !idx.can_read(id, uid, &[uid])));
            }
            // A saved index has only the machine's entries: read back, nothing would say whose the others are.
            let mut saved = Vec::new();
            idx.write_index(&mut saved).unwrap();
            assert_eq!(saved.len() as u64, idx.index_bytes());
            let read = Index::read_index(&saved[..], saved.len() as u64).unwrap();
            assert_eq!(see(&read, 0, "file:"), see(&idx, ALICE, "file:"));
        }
    }

    #[test]
    fn a_network_mount_is_carried_along_and_never_looked_at() {
        let tree = |root: &str, names: &[&str], mode| {
            let perm = Perm { uid: 10, gid: 10, mode };
            let mut b = IndexBuilder::new();
            let root =
                b.push_full(root.as_bytes(), NO_PARENT, 0, 0, FLAG_DIR, perm, Stamps::default()).unwrap();
            for name in names {
                b.push_full(name.as_bytes(), root, 1, 0, 0, perm, Stamps::default()).unwrap();
            }
            b.build()
        };
        let mut b = IndexBuilder::new();
        b.append(&tree("/", &["real.txt"], 0o755)).unwrap();
        b.append(&tree("/mnt/nas", &["a.txt", "b.txt"], 0o755)).unwrap();
        b.append(&tree("/data", &["c.txt"], 0o755)).unwrap();
        let mut idx = b.build();
        idx.mark_network(&[b"/mnt/nas".to_vec(), b"/mnt/other".to_vec()]);
        let remote = |idx: &Index| {
            let ids = (0..idx.len() as u32).filter(|&id| idx.is_network(id));
            ids.map(|id| idx.path_lossy(id).replace('\\', "/")).collect::<Vec<_>>()
        };
        let whole = ["/mnt/nas", "/mnt/nas/a.txt", "/mnt/nas/b.txt"];
        assert_eq!(remote(&idx), whole);
        assert_eq!(idx.network_trees(), [(b"/mnt/nas".to_vec(), 3, 21)]);
        // Entries the disks gain, and one they lose, before and after the numbers are made anew.
        let new = Change::Upsert {
            path: b"/new.txt".to_vec(),
            size: 1,
            mtime: 0,
            flags: 0,
            perm: Perm::OPEN,
            stamps: Stamps::default(),
        };
        let (idx, _) = idx.apply(&[new, Change::Remove { path: b"/real.txt".to_vec() }]);
        assert_eq!(remote(&idx), whole);
        let idx = idx.compact();
        assert_eq!(remote(&idx), whole);
        // A rescan of the disks keeps it, and the saved index says no more than the mount points again.
        let idx = tree("/", &["real.txt"], 0o755).with_lists_of(&idx).unwrap();
        assert_eq!((remote(&idx).as_slice(), idx.len()), (&whole.map(String::from)[..], 5));
        let mut bytes = Vec::new();
        idx.write_index(&mut bytes).unwrap();
        let mut back = Index::read_index(&bytes[..], bytes.len() as u64).unwrap();
        assert!(remote(&back).is_empty());
        back.mark_network(&[b"/mnt/nas".to_vec()]);
        assert_eq!(remote(&back), whole);
        // Shown as any other, found by path, and not read for anybody.
        let file = idx.find_paths(&[b"/mnt/nas/a.txt"])[0].unwrap();
        let seen = idx.visible_to(10, &[10]);
        assert!(idx.is_visible(&seen, file) && !idx.can_read(file, 0, &[]) && !idx.can_read(file, 10, &[10]));
    }

    #[test]
    #[cfg(target_os = "linux")]
    fn a_mount_below_a_closed_folder_is_shown_to_whoever_may_get_there() {
        use std::os::unix::ffi::OsStrExt;
        use std::os::unix::fs::{MetadataExt, PermissionsExt};
        let dir = std::env::temp_dir().join(format!("everywhere-reach-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(dir.join("private/disk")).unwrap();
        let mode = |mode| {
            std::fs::set_permissions(dir.join("private"), std::fs::Permissions::from_mode(mode)).unwrap()
        };
        let me = std::fs::metadata(&dir).unwrap().uid();
        let point = dir.join("private/disk").as_os_str().as_bytes().to_vec();
        let mut b = IndexBuilder::new();
        let open = Perm { uid: 0, gid: 0, mode: 0o755 };
        for name in [&b"/"[..], &point] {
            let root = b.push_with(name, NO_PARENT, 0, 0, FLAG_DIR, open).unwrap();
            b.push_with(b"a.txt", root, 1, 0, 0, open).unwrap();
        }
        let mut idx = b.build();
        let see = |idx: &Index, uid: u32| {
            let v = idx.visible_to(uid, &[uid]);
            (0..idx.len() as u32).map(|id| idx.is_visible(&v, id)).collect::<Vec<_>>()
        };
        let look = || Reach::of([b"/".to_vec(), point.clone()], &Away::default());
        let (all, outside) = ([true; 4], [true, true, false, false]);
        let other = me + 1;
        mode(0o700);
        assert_eq!(see(&idx, other), all, "nothing was said of where it is");
        idx.set_reach(look().into());
        assert_eq!((see(&idx, other), see(&idx, me), see(&idx, 0)), (outside.into(), all.into(), all.into()));
        // What is made of the index says the same.
        let kept = idx.clone().apply(&[Change::Remove { path: b"/a.txt".to_vec() }]).0.compact();
        assert_eq!((see(&kept, other), see(&kept, me)), (vec![true, false, false], vec![true; 3]));
        let joined = IndexBuilder::new().build().joined(&idx).unwrap();
        assert_eq!(see(&joined, other), outside);
        // Passing through is enough.
        mode(0o711);
        idx.set_reach(look().into());
        assert_eq!(see(&idx, other), all);
        // What cannot be looked at, or is not known, is for root.
        let gone = Reach::of([b"/".to_vec(), [&point[..], b"/none/disk"].concat()], &Away::default());
        idx.set_reach(gone.into());
        assert_eq!((see(&idx, me), see(&idx, 0)), (outside.into(), all.into()));
        std::fs::remove_dir_all(&dir).unwrap();
    }

    #[test]
    fn a_list_is_replaced_kept_over_a_rescan_and_given_other_rights() {
        let list = |text: &str| crate::filelist::parse("a.efu", text.as_bytes()).unwrap().index;
        let rights =
            |uid| ListRights { folders: Vec::new(), file: (Perm { uid, gid: uid, mode: 0o600 }, None) };
        let disk = |names: &[&str]| {
            let mut b = IndexBuilder::new();
            let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
            for name in names {
                b.push(name.as_bytes(), root, 1, 0, 0).unwrap();
            }
            b.build()
        };
        let see = |idx: &Index, uid: u32| {
            let v = idx.visible_to(uid, &[uid]);
            let mut ids = idx.query("file:", &crate::QueryOptions::default()).unwrap();
            ids.retain(|&id| idx.is_visible(&v, id));
            let mut out: Vec<_> = ids.iter().map(|&id| idx.path_lossy(id).replace('\\', "/")).collect();
            out.sort();
            out
        };
        let mut idx = disk(&["real.txt"]);
        idx.keep_children();
        let idx = idx.with_list(0, &list("/x/one\n/x/two\n"), rights(10)).unwrap();
        let idx = idx.with_list(1, &list("/y/three\n"), rights(11)).unwrap();
        // The first list changed.
        let (rest, map) = idx.without_list(0);
        assert!(rest.has_lists() && map.iter().filter(|&&to| to == NO_PARENT).count() == 4);
        let idx = rest.with_list(0, &list("/x/four\n"), rights(10)).unwrap();
        assert_eq!(see(&idx, 10), ["/real.txt", "/x/four"]);
        assert_eq!(see(&idx, 11), ["/real.txt", "/y/three"]);
        // The disks were read again.
        let mut fresh = disk(&["new.txt"]);
        fresh.keep_children();
        let mut idx = fresh.with_lists_of(&idx).unwrap();
        assert_eq!(see(&idx, 10), ["/new.txt", "/x/four"]);
        assert_eq!(see(&idx, 12), ["/new.txt"]);
        // The second list is someone else's now; the first stays as it was.
        idx.set_list_rights(1, rights(12));
        assert_eq!(see(&idx, 12), ["/new.txt", "/y/three"]);
        assert_eq!((see(&idx, 11).len(), see(&idx, 10).len()), (1, 2));
    }

    #[test]
    fn a_file_list_is_for_who_may_read_its_file() {
        let list = crate::filelist::parse("a.efu", b"/x/one.txt\n").unwrap();
        let perm = |mode| Perm { uid: 1000, gid: 100, mode };
        let sees = |rights: &ListRights, uid: u32, gids: &[u32]| {
            let idx = IndexBuilder::new().build().with_list(1, &list.index, rights.clone()).unwrap();
            let v = idx.visible_to(uid, gids);
            let seen = (0..idx.len() as u32).filter(|&id| idx.is_visible(&v, id)).count();
            assert!(seen == 0 || seen == idx.len(), "all of a list or none of it");
            seen > 0
        };
        let mut rights = ListRights { folders: vec![(perm(0o755), None)], file: (perm(0o640), None) };
        assert!(sees(&rights, 1000, &[]) && sees(&rights, 2000, &[100]) && sees(&rights, 0, &[]));
        assert!(!sees(&rights, 2000, &[2000]));
        // Everyone may read the file, but a folder above it lets only its owner in.
        rights.file.0.mode = 0o644;
        assert!(sees(&rights, 2000, &[2000]));
        rights.folders.push((perm(0o700), None));
        assert!(!sees(&rights, 2000, &[2000]) && sees(&rights, 1000, &[]));
        rights.folders.pop();
        // An access control list on the file takes it away from 2000 and no one else.
        let mut acl = 2u32.to_le_bytes().to_vec();
        for (tag, bits, id) in
            [(1u16, 6u16, u32::MAX), (2, 0, 2000), (4, 4, u32::MAX), (16, 7, u32::MAX), (32, 4, u32::MAX)]
        {
            acl.extend_from_slice(&tag.to_le_bytes());
            acl.extend_from_slice(&bits.to_le_bytes());
            acl.extend_from_slice(&id.to_le_bytes());
        }
        rights.file.1 = Some(acl);
        assert!(!sees(&rights, 2000, &[2000]) && sees(&rights, 3000, &[3000]));
    }

    #[test]
    fn visibility_follows_access_control_lists() {
        use crate::SearchOptions;
        // An access control list as the kernel stores it: version 2, then (tag, permissions, id).
        fn acl(entries: &[(u16, u16, u32)]) -> Vec<u8> {
            let mut out = 2u32.to_le_bytes().to_vec();
            for &(tag, perm, id) in entries {
                out.extend_from_slice(&tag.to_le_bytes());
                out.extend_from_slice(&perm.to_le_bytes());
                out.extend_from_slice(&id.to_le_bytes());
            }
            out
        }
        const NONE: u32 = u32::MAX;
        let dir = |mode| Perm { uid: 1000, gid: 100, mode };
        let mut b = IndexBuilder::new();
        let root =
            b.push_with(b"/", NO_PARENT, 0, 0, FLAG_DIR, Perm { uid: 0, gid: 0, mode: 0o755 }).unwrap();
        // Mode 0700 (only the owner), but the list lets 12345 in.
        let granted = acl(&[(1, 7, NONE), (2, 5, 12345), (4, 0, NONE), (0x10, 5, NONE), (0x20, 0, NONE)]);
        let inside = b
            .push_full_acl(b"granted", root, 0, 0, FLAG_DIR, dir(0o700), Stamps::default(), Some(&granted))
            .unwrap();
        // Mode 0777 (everyone), but the list bars 12345.
        let denied = acl(&[(1, 7, NONE), (2, 0, 12345), (4, 7, NONE), (0x10, 7, NONE), (0x20, 7, NONE)]);
        let shut = b
            .push_full_acl(b"denied", root, 0, 0, FLAG_DIR, dir(0o777), Stamps::default(), Some(&denied))
            .unwrap();
        let file = b.push(b"note.txt", inside, 1, 0, 0).unwrap();
        let hidden = b.push(b"hidden.txt", shut, 1, 0, 0).unwrap();
        let idx = b.build();
        assert_eq!(idx.acl(inside), Some(granted.as_slice()));
        assert_eq!(idx.acl(root), None);
        let sees = |uid| {
            let v = idx.visible_to(uid, &[uid]);
            let mut ids = idx.search("", SearchOptions::default());
            ids.retain(|&id| idx.is_visible(&v, id));
            ids
        };
        // The named user gets into the folder the mode bits close and not into the open one (a
        // closed folder's own name is still listed in its parent; what is inside it is not).
        assert_eq!(sees(12345), [root, inside, shut, file]);
        assert!(!sees(12345).contains(&hidden));
        // Everyone else gets the opposite, by mode bits and by list.
        assert_eq!(sees(54321), [root, inside, shut, hidden]);
        assert!(!sees(54321).contains(&file));
        // The owner is granted by USER_OBJ even where the list names them otherwise.
        assert_eq!(sees(1000), [root, inside, shut, file, hidden]);
        // Root sees everything.
        assert_eq!(sees(0).len(), idx.len());
    }

    #[test]
    fn reading_a_file_follows_its_access_control_list() {
        fn acl(entries: &[(u16, u16, u32)]) -> Vec<u8> {
            let mut out = 2u32.to_le_bytes().to_vec();
            for &(tag, perm, id) in entries {
                out.extend_from_slice(&tag.to_le_bytes());
                out.extend_from_slice(&perm.to_le_bytes());
                out.extend_from_slice(&id.to_le_bytes());
            }
            out
        }
        const NONE: u32 = u32::MAX;
        let owned = |mode| Perm { uid: 1000, gid: 100, mode };
        let mut b = IndexBuilder::new();
        let root =
            b.push_with(b"/", NO_PARENT, 0, 0, FLAG_DIR, Perm { uid: 0, gid: 0, mode: 0o755 }).unwrap();
        // Mode 0644 (everyone may read), but the list bars 12345.
        let barred = acl(&[(1, 6, NONE), (2, 0, 12345), (4, 4, NONE), (0x10, 4, NONE), (0x20, 4, NONE)]);
        let open = b
            .push_full_acl(b"open.txt", root, 1, 0, 0, owned(0o644), Stamps::default(), Some(&barred))
            .unwrap();
        // Mode 0600 (only the owner), but the list lets 12345 read.
        let granted = acl(&[(1, 6, NONE), (2, 4, 12345), (4, 0, NONE), (0x10, 4, NONE), (0x20, 0, NONE)]);
        let shut = b
            .push_full_acl(b"shut.txt", root, 1, 0, 0, owned(0o600), Stamps::default(), Some(&granted))
            .unwrap();
        let plain = b.push_with(b"plain.txt", root, 1, 0, 0, owned(0o644)).unwrap();
        let idx = b.build();
        // The named user: barred from the file the mode bits open, let into the one they close.
        assert!(!idx.can_read(open, 12345, &[12345]));
        assert!(idx.can_read(shut, 12345, &[12345]));
        // Anyone else: as the list's other entry says, which agrees with the mode bits here.
        assert!(idx.can_read(open, 54321, &[54321]));
        assert!(!idx.can_read(shut, 54321, &[54321]));
        // The owner, root, and a file with no list (mode bits) are as before.
        assert!(idx.can_read(open, 1000, &[100]) && idx.can_read(shut, 1000, &[100]));
        assert!(idx.can_read(open, 0, &[0]) && idx.can_read(shut, 0, &[0]));
        assert!(idx.can_read(plain, 12345, &[12345]));
    }

    #[test]
    fn folder_sizes_count_what_the_caller_can_see() {
        let dir = |mode| Perm { uid: 1000, gid: 100, mode };
        let mut b = IndexBuilder::new();
        let root =
            b.push_with(b"/", NO_PARENT, 0, 0, FLAG_DIR, Perm { uid: 0, gid: 0, mode: 0o755 }).unwrap();
        let open = b.push_with(b"open", root, 0, 0, FLAG_DIR, dir(0o755)).unwrap();
        let private = b.push_with(b"private", root, 0, 0, FLAG_DIR, dir(0o700)).unwrap();
        let group = b.push_with(b"group", root, 0, 0, FLAG_DIR, dir(0o750)).unwrap();
        let a = b.push_with(b"a.txt", open, 10, 0, 0, dir(0o600)).unwrap();
        let sub = b.push_with(b"sub", open, 0, 0, FLAG_DIR, dir(0o755)).unwrap();
        let s1 = b.push_with(b"s1", sub, 100, 0, 0, dir(0o644)).unwrap();
        let inner = b.push_with(b"inner", private, 0, 0, FLAG_DIR, dir(0o777)).unwrap();
        b.push_with(b"deep", inner, 1000, 0, 0, dir(0o644)).unwrap();
        b.push_with(b"g", group, 10_000, 0, 0, dir(0o644)).unwrap();
        let idx = b.build();
        let all = idx.folder_totals();
        assert_eq!((all[root as usize], all[open as usize], all[sub as usize]), (11_110, 110, 100));
        assert_eq!((all[private as usize], all[group as usize], all[a as usize]), (1000, 10_000, 10));
        // A stranger counts what is in the folders they can list; nothing is known of the rest.
        let t = |uid, gids: &[u32], idx: &Index| idx.folder_totals_for(Some(&idx.visible_to(uid, gids)));
        let stranger = t(2000, &[2000], &idx);
        assert_eq!(
            (stranger[root as usize], stranger[open as usize], stranger[private as usize]),
            (110, 110, 0)
        );
        assert_eq!(t(2000, &[5, 100], &idx)[root as usize], 10_110);
        assert_eq!(t(1000, &[], &idx), all);
        // A removed file stops counting.
        let (idx, _) = idx.apply(&[Change::Remove { path: b"/open/sub/s1".to_vec() }]);
        let after = idx.folder_totals();
        assert_eq!((after[root as usize], after[open as usize], after[sub as usize]), (11_010, 10, 0));
        assert_eq!(after[s1 as usize], 0);
    }

    #[test]
    fn folded_names_stay_correct_through_changes() {
        use crate::SearchOptions;
        let o = SearchOptions::default();
        // An all-ASCII index gains names whose folded form is the same length, then longer.
        let mut b = IndexBuilder::new();
        let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
        b.push(b"Plain", root, 1, 0, 0).unwrap();
        let idx = b.build();
        assert!(idx.fold_off.is_none());
        let up = |p: &str| Change::Upsert {
            path: p.into(),
            size: 1,
            mtime: 0,
            flags: 0,
            perm: Perm::OPEN,
            stamps: Stamps::default(),
        };
        let (idx, _) = idx.apply(&[up("/Ωmega.txt"), up("/PLAIN2")]);
        assert!(idx.fold_off.is_none(), "same-length folding needs no offsets");
        assert_eq!(idx.search("ωmega", o).len(), 1);
        let (idx, _) = idx.apply(&[up("/Ⱥbc"), up("/AFTER"), up("/ΩMEGA again")]);
        assert!(idx.fold_off.is_some(), "a longer folded name needs offsets");
        for (query, want) in [("ⱥbc", 1), ("after", 1), ("ωmega", 2), ("plain", 2), ("ΩMEGA AGAIN", 1)] {
            assert_eq!(idx.search(query, o).len(), want, "{query}");
        }
        let hit = idx.search("after", o)[0];
        assert_eq!(idx.name(hit), b"AFTER");
        // Dropping removed entries rebuilds everything and keeps results the same.
        let (idx, _) = idx.apply(&[Change::Remove { path: "/PLAIN2".into() }]);
        let compact = idx.compact();
        assert_eq!(compact.search("plain", o).len(), 1);
        assert_eq!(compact.search("ⱥbc", o).len(), 1);
    }

    #[test]
    fn rejects_bad_input() {
        let mut b = IndexBuilder::new();
        assert_eq!(b.push(b"a\0b", NO_PARENT, 0, 0, 0), Err(PushError::BadName));
        assert_eq!(b.push(b"a", 0, 0, 0, 0), Err(PushError::BadParent));
        assert_eq!(b.push(b"a", NO_PARENT, 0, 0, 0), Ok(0));
        for name in [&b"../../home/someone/file"[..], b"a/b", b"/", b"..", b".", b""] {
            assert_eq!(b.push(name, 0, 0, 0, 0), Err(PushError::BadName));
        }
        assert_eq!(b.push(b"..a.", 0, 0, 0, 0), Ok(1));
    }
}
