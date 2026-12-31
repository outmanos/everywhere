//! btrfs reader: builds an index from the file system's B-trees, read straight
//! from a block device or image, without walking directories.
//!
//! What is read is the last committed transaction. On a mounted volume that can be
//! up to one commit interval old (30 s by default) and blocks may be reused while
//! we read. Every tree block is therefore checked (checksum, address, file system
//! id), and the read is retried when a newer transaction has appeared.
//!
//! A volume may have several devices, all of which must be given. Metadata may be in one
//! copy, in several (DUP, RAID1; a copy that fails its checks is read from the next), or
//! striped (RAID0, RAID10). Limits: RAID5 and RAID6 metadata is reported as unsupported,
//! as is a volume with a device missing.
//!
//! The input is untrusted and every offset taken from it is bounds-checked.

use std::collections::{HashMap, HashSet, VecDeque};
use std::io;
use std::sync::Mutex;
use std::sync::atomic::{AtomicU64, Ordering};
use std::time::{Duration, Instant};

use rayon::prelude::*;

use crate::mounts::parse_mountinfo;
use crate::source::{ReadAt, u16_at, u32_at, u64_at, unix_to_filetime};
use crate::{FLAG_DIR, FLAG_SYMLINK, Index, IndexBuilder, NO_PARENT, Perm, PushError, Stamps};

/// One place a subvolume is mounted.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct BtrfsMount {
    /// Path of the subvolume inside the top-level subvolume, such as `/@home`, or `/`.
    pub subvol_path: Vec<u8>,
    /// Name of the index root for it, normally the mount point, such as `/home`.
    pub mount_point: Vec<u8>,
}

#[derive(Debug, Clone)]
pub struct BtrfsOptions {
    /// Leave out snapshots nested inside the indexed subvolumes. On by default: a
    /// snapshot repeats every file of its source.
    pub skip_snapshots: bool,
    /// Directories whose contents are hidden because another file system is mounted on
    /// them. The directory itself is indexed, nothing below it.
    pub covered_paths: Vec<Vec<u8>>,
    /// Directories to leave out entirely, because whatever is mounted on them is
    /// indexed separately under the same path.
    pub replaced_paths: Vec<Vec<u8>>,
}

impl Default for BtrfsOptions {
    fn default() -> Self {
        Self { skip_snapshots: true, covered_paths: Vec::new(), replaced_paths: Vec::new() }
    }
}

#[derive(Debug, Clone, Copy, Default)]
pub struct BtrfsStats {
    /// Subvolume trees read.
    pub trees: u64,
    /// Tree blocks read.
    pub nodes: u64,
    pub skipped_snapshots: u64,
    /// Full restarts because the volume changed underneath the read.
    pub retries: u64,
    pub entries: u64,
    pub elapsed: Duration,
}

fn bad(msg: &str) -> io::Error {
    io::Error::new(io::ErrorKind::InvalidData, format!("btrfs: {msg}"))
}

const SUPER_OFFSET: u64 = 0x1_0000;
const SUPER_SIZE: usize = 4096;
const MAGIC: &[u8; 8] = b"_BHRfS_M";
const HEADER_LEN: usize = 101;
const ITEM_LEN: usize = 25;
const KEY_PTR_LEN: usize = 33;
const MAX_LEVEL: u8 = 7;

const FS_TREE: u64 = 5;
const FIRST_FREE_OBJECTID: u64 = 256;
const LAST_FREE_OBJECTID: u64 = u64::MAX - 255;

const INODE_ITEM: u8 = 1;
const INODE_REF: u8 = 12;
const INODE_EXTREF: u8 = 13;
const ROOT_ITEM: u8 = 132;
const ROOT_REF: u8 = 156;
const CHUNK_ITEM: u8 = 228;

const RAID0: u64 = 1 << 3;
const RAID10: u64 = 1 << 6;
const PARITY_PROFILES: u64 = 1 << 7 | 1 << 8;
const INCOMPAT_METADATA_UUID: u64 = 1 << 10;
const CSUM_CRC32C: u16 = 0;

const S_IFMT: u32 = 0o170000;
const S_IFDIR: u32 = 0o040000;
const S_IFLNK: u32 = 0o120000;

type Key = (u64, u8, u64);

fn key_at(b: &[u8], i: usize) -> Option<Key> {
    Some((u64_at(b, i)?, *b.get(i + 8)?, u64_at(b, i + 9)?))
}

/// The most copies a profile keeps of a block (RAID1C4).
const MAX_COPIES: usize = 4;

/// A range of logical addresses and where it lives on the devices.
#[derive(Debug, Clone)]
struct Chunk {
    start: u64,
    len: u64,
    /// `(device id, where the stripe begins on it)`. Empty for a profile that is not read.
    stripes: Vec<(u64, u64)>,
    /// How many of `stripes`, one after the other, hold the same, and the size of the pieces that go to the
    /// groups of copies by turns. Without striping the only group has it all.
    copies: usize,
    piece: u64,
}

impl Chunk {
    /// Where the block of `size` bytes at `offset` in the chunk is: `(device id, position)` for each copy.
    fn places(&self, offset: u64, size: u64) -> Option<impl Iterator<Item = (u64, u64)>> {
        let groups = (self.stripes.len() / self.copies.max(1)) as u64;
        // `offset` is inside the chunk; a block that crosses from one piece into the next is not read.
        let (turn, within) = (offset.checked_div(self.piece)?, offset % self.piece);
        if groups == 0 || self.copies > MAX_COPIES || within.checked_add(size)? > self.piece {
            return None;
        }
        let first = (turn % groups) as usize * self.copies;
        let skip = (turn / groups).checked_mul(self.piece)?.checked_add(within)?;
        let group = &self.stripes[first..first + self.copies];
        Some(group.iter().filter_map(move |&(device, start)| Some((device, start.checked_add(skip)?))))
    }
}

fn parse_chunk(start: u64, item: &[u8]) -> Option<Chunk> {
    let len = u64_at(item, 0)?;
    let profile = u64_at(item, 24)?;
    let count = usize::from(u16_at(item, 44)?);
    let stripe = |s: usize| Some((u64_at(item, 48 + s * 32)?, u64_at(item, 48 + s * 32 + 8)?));
    let mut stripes = (0..count).map(stripe).collect::<Option<Vec<_>>>()?;
    let (copies, piece) = match profile {
        p if p & PARITY_PROFILES != 0 => {
            stripes.clear();
            (1, len)
        }
        p if p & RAID0 != 0 => (1, u64_at(item, 16)?),
        p if p & RAID10 != 0 => (usize::from(u16_at(item, 46)?), u64_at(item, 16)?),
        _ => (count, len),
    };
    Some(Chunk { start, len, stripes, copies, piece })
}

/// Iterates `(key, data)` over the items of a leaf.
fn leaf_items(node: &[u8]) -> impl Iterator<Item = (Key, &[u8])> {
    let count = u32_at(node, 0x60).map_or(0, |n| n as usize).min((node.len() - HEADER_LEN) / ITEM_LEN);
    (0..count).filter_map(move |i| {
        let at = HEADER_LEN + i * ITEM_LEN;
        let key = key_at(node, at)?;
        let offset = HEADER_LEN + u32_at(node, at + 17)? as usize;
        let size = u32_at(node, at + 21)? as usize;
        Some((key, node.get(offset..offset.checked_add(size)?)?))
    })
}

/// Whether a leaf is laid out as the kernel writes it and demands it: keys in order, and the data of each item before
/// that of the item before it. Otherwise thousands of items could name the same bytes.
fn leaf_is_sound(node: &[u8]) -> bool {
    let count = u32_at(node, 0x60).map_or(0, |n| n as usize);
    if count > (node.len() - HEADER_LEN) / ITEM_LEN {
        return false;
    }
    let (mut before, mut end) = (None, node.len() - HEADER_LEN);
    (0..count).all(|i| {
        let at = HEADER_LEN + i * ITEM_LEN;
        let (Some(key), Some(offset), Some(size)) =
            (key_at(node, at), u32_at(node, at + 17), u32_at(node, at + 21))
        else {
            return false;
        };
        let (offset, size) = (offset as usize, size as usize);
        let sound = before < Some(key) && offset.checked_add(size).is_some_and(|e| e <= end);
        (before, end) = (Some(key), offset);
        sound
    })
}

struct Volume<'a, R: ?Sized> {
    /// By device id.
    devices: &'a HashMap<u64, &'a R>,
    nodesize: usize,
    fsid: [u8; 16],
    verify_crc: bool,
    chunks: Vec<Chunk>,
    nodes: AtomicU64,
    /// The most blocks to read in all.
    most_nodes: u64,
}

/// What a pointer says of the block it names.
#[derive(Clone, Copy)]
struct Pointer {
    logical: u64,
    generation: u64,
    /// Its level and first key. The root of a tree has no key to go by.
    level: u8,
    first: Option<Key>,
    /// Where the next block's keys begin.
    end: Option<Key>,
}

impl Pointer {
    fn root(logical: u64, generation: u64, level: u8) -> Self {
        Self { logical, generation, level, first: None, end: None }
    }
}

impl<R: ReadAt + ?Sized> Volume<'_, R> {
    /// `generation` is what the pointer to the block says: a copy on a device that was away for a while is whole, but old.
    fn read_node(&self, logical: u64, generation: u64) -> io::Result<Vec<u8>> {
        let size = self.nodesize as u64;
        let i = self.chunks.partition_point(|c| c.start <= logical);
        let chunk = i.checked_sub(1).map(|i| &self.chunks[i]);
        let chunk = chunk.filter(|c| c.len >= size && logical - c.start <= c.len - size);
        let chunk = chunk.ok_or_else(|| bad("tree block outside every chunk"))?;
        let places = chunk.places(logical - chunk.start, size).ok_or_else(|| {
            io::Error::new(io::ErrorKind::Unsupported, "btrfs: metadata in a profile that is not read")
        })?;
        let mut error = bad("tree block on a device that is not there");
        let mut node = vec![0u8; self.nodesize];
        for (device, at) in places {
            let Some(device) = self.devices.get(&device) else { continue };
            error = match device.read_exact_at(&mut node, at) {
                Err(e) => e,
                Ok(()) if u64_at(&node, 0x30) != Some(logical) || node[0x20..0x30] != self.fsid => {
                    bad("tree block is not where it should be")
                }
                Ok(()) if self.verify_crc && u32_at(&node, 0) != Some(crc32c::crc32c(&node[0x20..])) => {
                    bad("tree block checksum mismatch")
                }
                Ok(()) if u64_at(&node, 0x50) != Some(generation) => bad("tree block of another transaction"),
                Ok(()) => {
                    if self.nodes.fetch_add(1, Ordering::Relaxed) >= self.most_nodes {
                        return Err(bad("its subvolumes have more blocks than the volume"));
                    }
                    return Ok(node);
                }
            };
        }
        Err(error)
    }

    /// Calls `sink` with every leaf under `at`, in parallel. With `inodes_only`,
    /// subtrees that can only hold other item types of a single inode are skipped.
    ///
    /// Keys go up through the whole tree and a block starts with the key its pointer has, as the kernel demands too, so no
    /// block is read twice in one tree however its pointers are made.
    fn walk<S>(&self, at: Pointer, inodes_only: bool, sink: &S) -> io::Result<()>
    where
        S: Fn(&[u8]) + Sync,
    {
        let node = self.read_node(at.logical, at.generation)?;
        let level = node[0x64];
        if level > MAX_LEVEL || at.level != level {
            return Err(bad("tree level is inconsistent"));
        }
        let count = u32_at(&node, 0x60).map_or(0, |n| n as usize);
        // Only the root of an empty tree has nothing in it.
        if at.first.is_some() && (count == 0 || key_at(&node, HEADER_LEN) != at.first) {
            return Err(bad("tree block does not start with the key it should"));
        }
        if level == 0 {
            if !leaf_is_sound(&node) {
                return Err(bad("tree leaf is damaged"));
            }
            sink(&node);
            return Ok(());
        }
        if count > (self.nodesize - HEADER_LEN) / KEY_PTR_LEN {
            return Err(bad("tree node has too many pointers"));
        }
        let key = |i: usize| key_at(&node, HEADER_LEN + i * KEY_PTR_LEN);
        let mut children = Vec::with_capacity(count);
        for i in 0..count {
            // Child i holds keys from key(i) up to key(i + 1).
            let first = key(i).ok_or_else(|| bad("truncated node"))?;
            let end = if i + 1 < count { key(i + 1) } else { at.end };
            if end.is_some_and(|end| end <= first) {
                return Err(bad("tree node's keys are not in order"));
            }
            if inodes_only
                && i + 1 < count
                && end.is_some_and(|end| end.0 == first.0)
                && first.1 > INODE_EXTREF
            {
                continue;
            }
            let at = HEADER_LEN + i * KEY_PTR_LEN + 17;
            let (Some(logical), Some(generation)) = (u64_at(&node, at), u64_at(&node, at + 8)) else {
                return Err(bad("truncated node"));
            };
            children.push(Pointer { logical, generation, level: level - 1, first: Some(first), end });
        }
        drop(node);
        children.par_iter().try_for_each(|&child| self.walk(child, inodes_only, sink))
    }
}

#[derive(Clone, Copy)]
struct Inode {
    ino: u64,
    size: u64,
    mtime: i64,
    created: i64,
    accessed: i64,
    changed: i64,
    mode: u32,
    uid: u32,
    gid: u32,
}

impl Inode {
    fn perm(&self) -> Perm {
        Perm { uid: self.uid, gid: self.gid, mode: (self.mode & 0o7777) as u16 }
    }

    fn stamps(&self) -> Stamps {
        let Inode { created, accessed, changed, .. } = *self;
        Stamps { created, accessed, changed, attrs: 0, recent: 0 }
    }
}

#[derive(Clone, Copy)]
struct Name {
    parent: u64,
    ino: u64,
    /// Where it is in `Tree::text`: 48 bits, and 16 for its length.
    place: u64,
}

fn place(start: usize, len: usize) -> u64 {
    (start as u64) << 16 | len as u64
}

impl Name {
    fn range(&self) -> std::ops::Range<usize> {
        let (start, len) = ((self.place >> 16) as usize, (self.place & 0xFFFF) as usize);
        start..start + len
    }
}

/// The inodes and names of one subvolume.
#[derive(Default)]
struct Tree {
    inodes: Vec<Inode>,
    names: Vec<Name>,
    text: Vec<u8>,
}

impl Tree {
    fn inode(&self, ino: u64) -> Option<&Inode> {
        self.inodes.binary_search_by_key(&ino, |i| i.ino).ok().map(|i| &self.inodes[i])
    }

    fn name(&self, n: &Name) -> &[u8] {
        &self.text[n.range()]
    }

    fn children(&self, dir: u64) -> &[Name] {
        let from = self.names.partition_point(|n| n.parent < dir);
        let to = self.names.partition_point(|n| n.parent <= dir);
        &self.names[from..to]
    }
}

fn parse_fs_leaf(node: &[u8], out: &mut Tree) {
    for ((objectid, ty, offset), data) in leaf_items(node) {
        match ty {
            INODE_ITEM => {
                let (Some(size), Some(mode), Some(secs), Some(nanos)) =
                    (u64_at(data, 16), u32_at(data, 52), u64_at(data, 136), u32_at(data, 144))
                else {
                    continue;
                };
                // The inode item keeps atime, ctime, mtime and otime (creation) as 12-byte pairs.
                let at = |i: usize| match (u64_at(data, i), u32_at(data, i + 8)) {
                    (Some(s), Some(n)) if s != 0 || n != 0 => unix_to_filetime(s as i64, n),
                    _ => 0,
                };
                out.inodes.push(Inode {
                    ino: objectid,
                    size,
                    mtime: unix_to_filetime(secs as i64, nanos),
                    created: at(148),
                    accessed: at(112),
                    changed: at(124),
                    mode,
                    uid: u32_at(data, 44).unwrap_or(0),
                    gid: u32_at(data, 48).unwrap_or(0),
                });
            }
            // A list of names this inode has in the directory `offset`.
            INODE_REF => {
                let mut p = 0;
                while let Some(len) = u16_at(data, p + 8).map(usize::from) {
                    let Some(name) = data.get(p + 10..p + 10 + len) else { break };
                    out.names.push(Name { parent: offset, ino: objectid, place: place(out.text.len(), len) });
                    out.text.extend_from_slice(name);
                    p += 10 + len;
                }
            }
            // Overflow list for inodes with many hard links; each entry names its directory.
            INODE_EXTREF => {
                let mut p = 0;
                while let (Some(parent), Some(len)) = (u64_at(data, p), u16_at(data, p + 16).map(usize::from))
                {
                    let Some(name) = data.get(p + 18..p + 18 + len) else { break };
                    out.names.push(Name { parent, ino: objectid, place: place(out.text.len(), len) });
                    out.text.extend_from_slice(name);
                    p += 18 + len;
                }
            }
            _ => {}
        }
    }
}

#[derive(Clone, Copy)]
struct RootInfo {
    generation: u64,
    bytenr: u64,
    level: u8,
    key_offset: u64,
    snapshot: bool,
}

/// A subvolume appearing as a directory entry of another subvolume.
struct SubvolRef {
    parent_tree: u64,
    dir: u64,
    child_tree: u64,
    name: Vec<u8>,
}

struct Reader<'a, R: ?Sized> {
    vol: Volume<'a, R>,
    roots: HashMap<u64, RootInfo>,
    refs: Vec<SubvolRef>,
    trees: HashMap<u64, Tree>,
}

impl<R: ReadAt + ?Sized> Reader<'_, R> {
    fn load_tree(&mut self, id: u64) -> io::Result<()> {
        if self.trees.contains_key(&id) {
            return Ok(());
        }
        let root = *self.roots.get(&id).ok_or_else(|| bad("subvolume has no root item"))?;
        // Each leaf goes where it is to stay: kept apart until the last is read, they took the memory of the tree again.
        let whole: Mutex<Tree> = Mutex::default();
        self.vol.walk(Pointer::root(root.bytenr, root.generation, root.level), true, &|leaf: &[u8]| {
            let mut part = Tree::default();
            parse_fs_leaf(leaf, &mut part);
            let mut tree = whole.lock().unwrap_or_else(|e| e.into_inner());
            let base = tree.text.len();
            tree.text.extend_from_slice(&part.text);
            tree.inodes.extend_from_slice(&part.inodes);
            tree.names.extend(part.names.iter().map(|n| Name { place: n.place + place(base, 0), ..*n }));
        })?;
        let mut tree = whole.into_inner().unwrap_or_else(|e| e.into_inner());
        tree.inodes.par_sort_unstable_by_key(|i| i.ino);
        let text = std::mem::take(&mut tree.text);
        tree.names.par_sort_unstable_by(|a, b| {
            let name = |n: &Name| &text[n.range()];
            (a.parent, a.ino, name(a)).cmp(&(b.parent, b.ino, name(b)))
        });
        tree.text = text;
        self.trees.insert(id, tree);
        Ok(())
    }

    fn subvols_in(&self, tree: u64, dir: u64) -> impl Iterator<Item = &SubvolRef> {
        let from = self.refs.partition_point(|r| (r.parent_tree, r.dir) < (tree, dir));
        self.refs[from..].iter().take_while(move |r| r.parent_tree == tree && r.dir == dir)
    }

    /// Follows a path from the top-level subvolume to a `(tree, inode)`.
    fn resolve(&mut self, path: &[u8]) -> io::Result<(u64, u64)> {
        let (mut tree, mut ino) = (FS_TREE, FIRST_FREE_OBJECTID);
        for part in path.split(|&c| c == b'/').filter(|p| !p.is_empty()) {
            if let Some(child) = self.subvols_in(tree, ino).find(|r| r.name == part).map(|r| r.child_tree) {
                (tree, ino) = (child, FIRST_FREE_OBJECTID);
                continue;
            }
            self.load_tree(tree)?;
            let t = &self.trees[&tree];
            let found = t.children(ino).iter().find(|n| t.name(n) == part && n.ino != ino);
            ino = found
                .map(|n| n.ino)
                .ok_or_else(|| io::Error::new(io::ErrorKind::NotFound, "btrfs: subvolume path not found"))?;
        }
        Ok((tree, ino))
    }
}

/// A folder still to be listed: the number of its mount, its tree, inode and entry, and its path where that matters.
type Folder = (usize, u64, u64, u32, Option<Vec<u8>>);

fn entry_flags(mode: u32) -> u8 {
    match mode & S_IFMT {
        S_IFDIR => FLAG_DIR,
        S_IFLNK => FLAG_SYMLINK,
        _ => 0,
    }
}

fn push(b: &mut IndexBuilder, name: &[u8], parent: u32, inode: &Inode) -> io::Result<Option<u32>> {
    let flags = entry_flags(inode.mode);
    let size = if flags & FLAG_DIR != 0 { 0 } else { inode.size };
    match b.push_full(name, parent, size, inode.mtime, flags, inode.perm(), inode.stamps()) {
        Ok(id) => Ok(Some(id)),
        Err(PushError::BadName) => Ok(None), // not a valid name; leave it out
        Err(e) => Err(io::Error::other(format!("building index: {e}"))),
    }
}

/// Reads the superblock and returns `(generation, the 4 KiB block)`.
fn read_super<R: ReadAt + ?Sized>(src: &R) -> io::Result<(u64, Vec<u8>)> {
    let mut sb = vec![0u8; SUPER_SIZE];
    src.read_exact_at(&mut sb, SUPER_OFFSET)?;
    if &sb[0x40..0x48] != MAGIC {
        return Err(bad("not a btrfs volume"));
    }
    Ok((u64_at(&sb, 0x48).unwrap_or(0), sb))
}

fn read_once<R: ReadAt + ?Sized>(
    Devices { devices, sb, bytes, .. }: &Devices<R>,
    mounts: &[BtrfsMount],
    opts: &BtrfsOptions,
    stats: &mut BtrfsStats,
) -> io::Result<Index> {
    let field = |i: usize| u64_at(sb, i).ok_or_else(|| bad("truncated superblock"));
    let nodesize = u32_at(sb, 0x94).unwrap_or(0) as usize;
    if !nodesize.is_power_of_two() || !(4096..=65536).contains(&nodesize) {
        return Err(bad("unsupported node size"));
    }
    let csum_type = u16_at(sb, 0xC4).unwrap_or(u16::MAX);
    // A fuzzer cannot make checksums, and nothing else depends on them.
    let verify_crc = csum_type == CSUM_CRC32C && !cfg!(fuzzing);
    if verify_crc && u32_at(sb, 0) != Some(crc32c::crc32c(&sb[0x20..])) {
        return Err(bad("superblock checksum mismatch"));
    }
    if field(0x88)? != devices.len() as u64 {
        return Err(io::Error::new(
            io::ErrorKind::Unsupported,
            format!("btrfs: {} of its {} devices can be read", devices.len(), field(0x88)?),
        ));
    }
    // Tree blocks carry the metadata UUID, which differs from the fsid after `btrfstune -m`.
    let uuid_at = if field(0xBC)? & INCOMPAT_METADATA_UUID != 0 { 0x23B } else { 0x20 };
    let mut fsid = [0u8; 16];
    fsid.copy_from_slice(&sb[uuid_at..uuid_at + 16]);

    // The superblock embeds the chunks needed to read the chunk tree itself.
    let mut chunks = Vec::new();
    let sys_len = (u32_at(sb, 0xA0).unwrap_or(0) as usize).min(2048);
    let sys = &sb[0x32B..0x32B + sys_len];
    let mut p = 0;
    while let Some((_, ty, start)) = key_at(sys, p) {
        let stripes = u16_at(sys, p + 17 + 44).map_or(0, usize::from);
        let item =
            sys.get(p + 17..p + 17 + 48 + stripes * 32).ok_or_else(|| bad("truncated system chunk"))?;
        if ty != CHUNK_ITEM || stripes == 0 {
            return Err(bad("damaged system chunk array"));
        }
        chunks.push(parse_chunk(start, item).ok_or_else(|| bad("damaged system chunk"))?);
        p += 17 + item.len();
    }
    chunks.sort_unstable_by_key(|c| c.start);
    let mut vol = Volume {
        devices,
        nodesize,
        fsid,
        verify_crc,
        chunks,
        nodes: AtomicU64::new(0),
        most_nodes: u64::MAX,
    };

    let found: Mutex<Vec<Chunk>> = Mutex::new(Vec::new());
    vol.walk(Pointer::root(field(0x58)?, field(0xA4)?, sb[0xC7]), false, &|leaf: &[u8]| {
        let here = leaf_items(leaf).filter(|((_, ty, _), _)| *ty == CHUNK_ITEM);
        let here: Vec<Chunk> = here.filter_map(|((_, _, start), item)| parse_chunk(start, item)).collect();
        found.lock().unwrap_or_else(|e| e.into_inner()).extend(here);
    })?;
    vol.chunks = found.into_inner().unwrap_or_else(|e| e.into_inner());
    vol.chunks.sort_unstable_by_key(|c| c.start);

    // The root tree lists every subvolume and where each one hangs in the namespace.
    let listing: Mutex<(HashMap<u64, RootInfo>, Vec<SubvolRef>)> = Mutex::new((HashMap::new(), Vec::new()));
    vol.walk(Pointer::root(field(0x50)?, field(0x48)?, sb[0xC6]), false, &|leaf: &[u8]| {
        let mut l = listing.lock().unwrap_or_else(|e| e.into_inner());
        for ((objectid, ty, offset), data) in leaf_items(leaf) {
            let is_subvol =
                objectid == FS_TREE || (FIRST_FREE_OBJECTID..=LAST_FREE_OBJECTID).contains(&objectid);
            if ty == ROOT_ITEM && is_subvol {
                let (Some(generation), Some(bytenr), Some(&level)) =
                    (u64_at(data, 160), u64_at(data, 176), data.get(238))
                else {
                    continue;
                };
                // A snapshot records the UUID of the subvolume it was taken from.
                let snapshot = data.get(263..279).is_some_and(|u| u.iter().any(|&b| b != 0));
                let info = RootInfo { bytenr, generation, level, key_offset: offset, snapshot };
                let slot = l.0.entry(objectid).or_insert(info);
                if offset >= slot.key_offset {
                    *slot = info;
                }
            } else if ty == ROOT_REF {
                let (Some(dir), Some(len)) = (u64_at(data, 0), u16_at(data, 16).map(usize::from)) else {
                    continue;
                };
                if let Some(name) = data.get(18..18 + len) {
                    l.1.push(SubvolRef {
                        parent_tree: objectid,
                        dir,
                        child_tree: offset,
                        name: name.to_vec(),
                    });
                }
            }
        }
    })?;
    let (roots, mut refs) = listing.into_inner().unwrap_or_else(|e| e.into_inner());
    refs.sort_unstable_by(|a, b| (a.parent_tree, a.dir, &a.name).cmp(&(b.parent_tree, b.dir, &b.name)));
    let mut rd = Reader { vol, roots, refs, trees: HashMap::new() };

    let mut starts = Vec::new();
    for m in mounts {
        let start = rd.resolve(&m.subvol_path)?;
        rd.load_tree(start.0)?;
        starts.push((start, &m.mount_point));
    }
    // Subvolumes that are no snapshots share no blocks (but for some from before Linux 3.6, which do not say what they are).
    // Thousands of small ones could each name the blocks of one large one.
    if opts.skip_snapshots {
        rd.vol.most_nodes = rd.vol.nodes.load(Ordering::Relaxed) + bytes / nodesize as u64;
    }
    let whole = |ino: u64| ino == FIRST_FREE_OBJECTID;
    let mounted: HashSet<u64> =
        starts.iter().filter(|((_, ino), _)| whole(*ino)).map(|((t, _), _)| *t).collect();

    // Room for what is loaded so far, so the arrays do not double their way up while the trees are held too.
    let loaded = rd.trees.values().fold((0, 0), |(n, text), t| (n + t.names.len(), text + t.text.len()));
    let mut b = IndexBuilder::with_capacity(loaded.0 + starts.len(), loaded.0 + loaded.1);
    // A subvolume is shown once. A folder of one that is mounted elsewhere (a bind mount) is there as well as in its own
    // place, so what is below it is counted apart: by the number of the mount, 0 for those of subvolumes.
    let mut seen_dirs: HashSet<(usize, u64, u64)> = HashSet::new();
    // A directory that is the mount point of another indexed subvolume is replaced by that
    // mount's root entry; one covered by a different file system keeps its entry only.
    let mut mount_points: HashSet<&[u8]> = mounts.iter().map(|m| &m.mount_point[..]).collect();
    mount_points.extend(opts.replaced_paths.iter().map(|p| &p[..]));
    let covered: HashSet<&[u8]> = opts.covered_paths.iter().map(|p| &p[..]).collect();
    let join = |dir: &[u8], name: &[u8]| {
        let mut path = dir.to_vec();
        if path.last() != Some(&b'/') {
            path.push(b'/');
        }
        path.extend_from_slice(name);
        path
    };
    // Only on the way to one of those places is a folder's path kept: made for each, it would take memory by the square of
    // the depth.
    let leads = |path: &[u8]| mount_points.iter().chain(&covered).any(|p| p.starts_with(path));
    let below = |dir: &Option<Vec<u8>>, name: &[u8]| {
        dir.as_ref().map(|dir| join(dir, name)).filter(|path| leads(path))
    };
    let is_in = |places: &HashSet<&[u8]>, path: &Option<Vec<u8>>| {
        path.as_ref().is_some_and(|path| places.contains(&path[..]))
    };
    let mut roots: Vec<Folder> = Vec::new();
    for (n, ((tree, ino), name)) in starts.into_iter().enumerate() {
        let by = if whole(ino) { 0 } else { n + 1 };
        if !seen_dirs.insert((by, tree, ino)) {
            continue; // the same subvolume mounted twice
        }
        let inode = *rd.trees[&tree].inode(ino).ok_or_else(|| bad("mount root has no inode"))?;
        let dir = Inode { mode: S_IFDIR | inode.mode & 0o7777, ..inode };
        let id = b
            .push_full(name, NO_PARENT, 0, dir.mtime, FLAG_DIR, dir.perm(), dir.stamps())
            .map_err(|e| io::Error::other(e.to_string()))?;
        roots.push((by, tree, ino, id, Some(name.clone())));
    }
    // One mount after the other, each breadth-first, so every parent is added before its children.
    let mut roots = VecDeque::from(roots);
    let mut queue: VecDeque<Folder> = VecDeque::new();
    let mut listing = None;
    let mut trees = rd.trees.len() as u64;
    while let Some((by, tree, dir, dir_id, dir_path)) = queue.pop_front().or_else(|| {
        // No other mount shows anything of a subvolume that was listed whole: its tree makes room for the next.
        let done = listing.take().filter(|tree| mounted.contains(tree));
        if let Some(done) = done.filter(|done| roots.iter().all(|(_, tree, ..)| tree != done)) {
            rd.trees.remove(&done);
        }
        let next = roots.pop_front()?;
        listing = Some(next.1);
        Some(next)
    }) {
        let t = &rd.trees[&tree];
        for n in t.children(dir) {
            // A subvolume's root directory lists itself as its own parent.
            let Some(inode) = t.inode(n.ino).filter(|_| n.ino != dir) else { continue };
            let is_dir = inode.mode & S_IFMT == S_IFDIR;
            let path = if is_dir { below(&dir_path, t.name(n)) } else { None };
            if is_in(&mount_points, &path) {
                continue;
            }
            let Some(id) = push(&mut b, t.name(n), dir_id, inode)? else { continue };
            if is_dir && !is_in(&covered, &path) && seen_dirs.insert((by, tree, n.ino)) {
                queue.push_back((by, tree, n.ino, id, path));
            }
        }
        let nested: Vec<(u64, Vec<u8>)> =
            rd.subvols_in(tree, dir).map(|r| (r.child_tree, r.name.clone())).collect();
        for (child, name) in nested {
            let Some(info) = rd.roots.get(&child).copied() else { continue };
            let path = below(&dir_path, &name);
            if mounted.contains(&child) || is_in(&mount_points, &path) {
                continue; // indexed under its own mount point
            }
            if info.snapshot && opts.skip_snapshots {
                stats.skipped_snapshots += 1;
                continue;
            }
            if !seen_dirs.insert((by, child, FIRST_FREE_OBJECTID)) {
                continue;
            }
            trees += u64::from(!rd.trees.contains_key(&child));
            rd.load_tree(child)?;
            let Some(inode) = rd.trees[&child].inode(FIRST_FREE_OBJECTID).copied() else { continue };
            if let Some(id) =
                push(&mut b, &name, dir_id, &Inode { mode: S_IFDIR | inode.mode & 0o7777, ..inode })?
                && !is_in(&covered, &path)
            {
                queue.push_back((by, child, FIRST_FREE_OBJECTID, id, path));
            }
        }
    }
    stats.trees = trees;
    stats.nodes += rd.vol.nodes.load(Ordering::Relaxed);
    drop(rd); // the trees are larger than the index; `build` needs room of its own
    Ok(b.build())
}

/// The file system id in the superblock of a btrfs device, and how many devices the volume has.
pub fn volume_of<R: ReadAt + ?Sized>(src: &R) -> io::Result<([u8; 16], u64)> {
    let (_, sb) = read_super(src)?;
    let mut fsid = [0; 16];
    fsid.copy_from_slice(&sb[0x20..0x30]);
    Ok((fsid, u64_at(&sb, 0x88).unwrap_or(0)))
}

/// The devices of one volume.
struct Devices<'a, R: ?Sized> {
    /// By their id.
    devices: HashMap<u64, &'a R>,
    /// The newest superblock and its generation: a device that was away for a while has an older one.
    generation: u64,
    sb: Vec<u8>,
    /// How large they are together.
    bytes: u64,
}

fn read_supers<'a, R: ReadAt + ?Sized>(sources: &[&'a R]) -> io::Result<Devices<'a, R>> {
    let mut devices = HashMap::new();
    let mut newest: Option<(u64, Vec<u8>)> = None;
    let mut bytes = 0u64;
    for &src in sources {
        let (generation, sb) = read_super(src)?;
        if newest.as_ref().is_some_and(|(_, other)| other[0x20..0x30] != sb[0x20..0x30]) {
            return Err(bad("devices of different volumes"));
        }
        // It has to be as large as it says, as the kernel demands. (The block of 4 KiB before the last one, or part of
        // one, that ends it: direct reads are of whole ones.)
        let size = u64_at(&sb, 0xD1).unwrap_or(0);
        let readable = size.checked_sub(4097).is_some_and(|at| src.read_exact_at(&mut [0], at).is_ok());
        if !readable {
            return Err(bad("a device is smaller than its superblock says"));
        }
        bytes = bytes.saturating_add(size);
        devices.insert(u64_at(&sb, 0xC9).ok_or_else(|| bad("truncated superblock"))?, src);
        if newest.as_ref().is_none_or(|(other, _)| *other < generation) {
            newest = Some((generation, sb));
        }
    }
    let (generation, sb) = newest.ok_or_else(|| bad("no device"))?;
    Ok(Devices { devices, generation, sb, bytes })
}

/// Builds an index of the given mounted subvolumes of a btrfs volume, from all of its devices.
/// Each mount becomes one root entry; subvolumes nested inside it are followed.
pub fn read_btrfs<R: ReadAt + ?Sized>(
    sources: &[&R],
    mounts: &[BtrfsMount],
    opts: &BtrfsOptions,
) -> io::Result<(Index, BtrfsStats)> {
    let started = Instant::now();
    let mut stats = BtrfsStats::default();
    loop {
        let found = read_supers(sources)?;
        let attempt = BtrfsStats { retries: stats.retries, ..BtrfsStats::default() };
        stats = attempt;
        match read_once(&found, mounts, opts, &mut stats) {
            Ok(index) => {
                stats.entries = index.len() as u64;
                stats.elapsed = started.elapsed();
                return Ok((index, stats));
            }
            // A block that fails its checks while a newer transaction exists was reused under us.
            Err(e) if e.kind() == io::ErrorKind::InvalidData && stats.retries < 5 => {
                if read_supers(sources)?.generation == found.generation {
                    return Err(e);
                }
                stats.retries += 1;
            }
            Err(e) => return Err(e),
        }
    }
}

/// Finds where `device` is mounted, from the text of `/proc/self/mountinfo`.
pub fn mounts_from_mountinfo(mountinfo: &str, device: &str) -> Vec<BtrfsMount> {
    let ours = parse_mountinfo(mountinfo).into_iter().filter(|m| m.fstype == "btrfs" && m.source == device);
    ours.map(|m| BtrfsMount { subvol_path: m.root, mount_point: m.mount_point }).collect()
}

/// Mount points of every other file system, for `BtrfsOptions::covered_paths`.
pub fn covered_from_mountinfo(mountinfo: &str, device: &str) -> Vec<Vec<u8>> {
    let others =
        parse_mountinfo(mountinfo).into_iter().filter(|m| !(m.fstype == "btrfs" && m.source == device));
    others.map(|m| m.mount_point).collect()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_chunk_says_where_each_copy_of_a_block_is() {
        let mut item = vec![0u8; 48 + 64];
        item[0..8].copy_from_slice(&0x1000u64.to_le_bytes());
        item[24..32].copy_from_slice(&(1u64 << 5 | 4).to_le_bytes()); // DUP metadata
        item[44..46].copy_from_slice(&2u16.to_le_bytes());
        item[48..56].copy_from_slice(&7u64.to_le_bytes());
        item[56..64].copy_from_slice(&0x5000u64.to_le_bytes());
        item[80..88].copy_from_slice(&1u64.to_le_bytes());
        item[88..96].copy_from_slice(&0x9000u64.to_le_bytes());
        let places = |item: &[u8], offset, size| {
            parse_chunk(0x40_0000, item).unwrap().places(offset, size).map(|p| p.collect::<Vec<_>>())
        };
        let c = parse_chunk(0x40_0000, &item).unwrap();
        assert_eq!((c.start, c.len), (0x40_0000, 0x1000));
        assert_eq!(places(&item, 0x800, 0x400), Some(vec![(7, 0x5800), (1, 0x9800)]), "both copies");
        assert!(parse_chunk(0, &item[..60]).is_none()); // second stripe is cut off
        // Pieces of 1 KiB by turns.
        item[16..24].copy_from_slice(&0x400u64.to_le_bytes());
        item[24..32].copy_from_slice(&(RAID0 | 4).to_le_bytes());
        assert_eq!(places(&item, 0, 0x400), Some(vec![(7, 0x5000)]));
        assert_eq!(places(&item, 0xC00, 0x200), Some(vec![(1, 0x9400)]));
        assert_eq!(places(&item, 0x200, 0x400), None, "a block across two pieces");
        // One group of two copies.
        item[24..32].copy_from_slice(&(RAID10 | 4).to_le_bytes());
        item[46..48].copy_from_slice(&2u16.to_le_bytes());
        assert_eq!(places(&item, 0x400, 0x400), Some(vec![(7, 0x5400), (1, 0x9400)]));
        item[46..48].copy_from_slice(&5u16.to_le_bytes());
        assert_eq!(places(&item, 0, 0x400), None, "more copies than stripes");
        let mut many = item.clone();
        many[24..32].fill(0);
        many[44] = 5;
        many.resize(48 + 5 * 32, 0);
        assert_eq!(places(&many, 0, 0x400), None, "more copies than any profile has");
        item[16..24].fill(0);
        assert_eq!(places(&item, 0, 0x400), None, "pieces of nothing");
        item[24..32].copy_from_slice(&(1u64 << 7 | 4).to_le_bytes()); // RAID5
        assert_eq!(places(&item, 0, 0x400), None);
    }

    #[test]
    fn mountinfo_parsing() {
        let text = "41 1 0:34 /@ / rw,noatime shared:1 - btrfs /dev/vda3 rw,subvolid=256,subvol=/@\n\
                    73 41 0:34 /@home /home rw shared:163 - btrfs /dev/vda3 rw\n\
                    80 41 0:34 /@data /mnt/my\\040disk rw - btrfs /dev/vda3 rw\n\
                    90 41 0:40 / /boot rw - vfat /dev/vda2 rw\n\
                    91 41 0:41 / /other rw - btrfs /dev/sdb1 rw\n";
        let m = mounts_from_mountinfo(text, "/dev/vda3");
        let pairs: Vec<(&[u8], &[u8])> = m.iter().map(|m| (&m.subvol_path[..], &m.mount_point[..])).collect();
        assert_eq!(pairs, [(&b"/@"[..], &b"/"[..]), (b"/@home", b"/home"), (b"/@data", b"/mnt/my disk")]);
        assert_eq!(covered_from_mountinfo(text, "/dev/vda3"), [b"/boot".to_vec(), b"/other".to_vec()]);
    }

    const NODE: usize = 65536;
    /// The first tree block, and the size of the volumes below.
    const FIRST: u64 = 2 * NODE as u64;

    /// A volume of tree blocks one after another from `FIRST`, whose logical addresses are where they are. The first is
    /// the chunk tree, the second the root tree.
    #[derive(Default)]
    struct Image(Vec<Vec<u8>>);

    impl Image {
        fn block(&mut self, level: u8, count: usize) -> &mut [u8] {
            let at = FIRST + (self.0.len() * NODE) as u64;
            let mut node = vec![0u8; NODE];
            node[0x30..0x38].copy_from_slice(&at.to_le_bytes());
            node[0x60..0x64].copy_from_slice(&(count as u32).to_le_bytes());
            node[0x64] = level;
            self.0.push(node);
            self.0.last_mut().unwrap()
        }

        fn put_key(node: &mut [u8], at: usize, (id, ty, offset): Key) {
            node[at..at + 8].copy_from_slice(&id.to_le_bytes());
            node[at + 8] = ty;
            node[at + 9..at + 17].copy_from_slice(&offset.to_le_bytes());
        }

        fn leaf(&mut self, items: &[(Key, Vec<u8>)]) -> u64 {
            let node = self.block(0, items.len());
            let mut end = NODE;
            for (i, (key, data)) in items.iter().enumerate() {
                let at = HEADER_LEN + i * ITEM_LEN;
                end -= data.len();
                Self::put_key(node, at, *key);
                node[at + 17..at + 21].copy_from_slice(&((end - HEADER_LEN) as u32).to_le_bytes());
                node[at + 21..at + 25].copy_from_slice(&(data.len() as u32).to_le_bytes());
                node[end..end + data.len()].copy_from_slice(data);
            }
            FIRST + ((self.0.len() - 1) * NODE) as u64
        }

        fn node(&mut self, level: u8, children: &[(Key, u64)]) -> u64 {
            let node = self.block(level, children.len());
            for (i, (key, child)) in children.iter().enumerate() {
                let at = HEADER_LEN + i * KEY_PTR_LEN;
                Self::put_key(node, at, *key);
                node[at + 17..at + 25].copy_from_slice(&child.to_le_bytes());
            }
            FIRST + ((self.0.len() - 1) * NODE) as u64
        }

        fn chunk(len: u64) -> Vec<u8> {
            let mut item = vec![0u8; 80];
            item[..8].copy_from_slice(&len.to_le_bytes());
            item[44] = 1;
            item[48] = 1;
            item
        }

        fn root_item(at: u64, level: u8) -> Vec<u8> {
            let mut item = vec![0u8; 439];
            item[176..184].copy_from_slice(&at.to_le_bytes());
            item[238] = level;
            item
        }

        fn inode(mode: u32) -> Vec<u8> {
            let mut item = vec![0u8; 160];
            item[52..56].copy_from_slice(&mode.to_le_bytes());
            item
        }

        fn name(name: &[u8]) -> Vec<u8> {
            let mut item = vec![0u8; 8];
            item.extend((name.len() as u16).to_le_bytes());
            item.extend(name);
            item
        }

        /// An image whose chunk tree is made here and whose root tree is `roots`, given after the other blocks.
        fn read(self) -> io::Result<(Index, BtrfsStats)> {
            let len = FIRST + (self.0.len() * NODE) as u64;
            let mut img = vec![0u8; FIRST as usize];
            let sb = &mut img[SUPER_OFFSET as usize..];
            let mut put = |at: usize, bytes: &[u8]| sb[at..at + bytes.len()].copy_from_slice(bytes);
            put(0x40, MAGIC);
            put(0x50, &(FIRST + NODE as u64).to_le_bytes());
            put(0x58, &FIRST.to_le_bytes());
            put(0x88, &1u64.to_le_bytes());
            put(0x94, &(NODE as u32).to_le_bytes());
            put(0xC4, &1u16.to_le_bytes()); // checksums of a kind that is not checked here
            put(0xC9, &1u64.to_le_bytes());
            put(0xD1, &len.to_le_bytes());
            let chunk = Self::chunk(1 << 30);
            put(0xA0, &(17 + chunk.len() as u32).to_le_bytes());
            Self::put_key(&mut sb[0x32B..], 0, (256, CHUNK_ITEM, 0));
            sb[0x32B + 17..0x32B + 17 + chunk.len()].copy_from_slice(&chunk);
            self.0.iter().for_each(|node| img.extend(node));
            let mounts = [BtrfsMount { subvol_path: b"/".to_vec(), mount_point: b"/".to_vec() }];
            read_btrfs(&[&img[..]], &mounts, &BtrfsOptions::default())
        }

        /// The chunk tree and the root tree, whose items name blocks that come after them.
        fn new(roots: &[(Key, Vec<u8>)]) -> Self {
            let mut image = Self::default();
            image.leaf(&[((256, CHUNK_ITEM, 0), Self::chunk(1 << 30))]);
            image.leaf(roots);
            image
        }

        /// Where the block number `n` after those two will be.
        fn at(n: usize) -> u64 {
            FIRST + ((n + 2) * NODE) as u64
        }
    }

    #[test]
    fn a_tree_whose_pointers_name_one_block_is_refused() {
        let top = (FIRST_FREE_OBJECTID, INODE_ITEM, 0);
        // A folder with one file, and one pointer to it, or 1,900, on each level: with keys that go up, or all with its own.
        for (levels, pointers, up, ok) in
            [(4, 1, 1, true), (1, 1900, 1, false), (4, 1900, 1, false), (1, 1900, 0, false)]
        {
            let root = Image::root_item(Image::at(usize::from(levels)), levels);
            let mut image = Image::new(&[((FS_TREE, ROOT_ITEM, 0), root)]);
            let mut child = image.leaf(&[
                (top, Image::inode(S_IFDIR)),
                ((257, INODE_ITEM, 0), Image::inode(0)),
                ((257, INODE_REF, 256), Image::name(b"file")),
            ]);
            for level in 1..=levels {
                let children: Vec<_> =
                    (0..pointers).map(|i| ((256 + i * up, INODE_ITEM, 0), child)).collect();
                child = image.node(level, &children);
            }
            match image.read() {
                Ok((index, stats)) => assert!(ok && index.len() == 2 && stats.nodes == 7),
                Err(e) => assert!(!ok, "{e}"),
            }
        }
    }

    #[test]
    fn items_that_name_the_same_bytes_are_refused() {
        let mut image = Image::new(&[((FS_TREE, ROOT_ITEM, 0), Image::root_item(Image::at(0), 0))]);
        let names: Vec<u8> = (0..1000).flat_map(|n: u32| Image::name(&n.to_le_bytes())).collect();
        let mut items = vec![((FIRST_FREE_OBJECTID, INODE_ITEM, 0), Image::inode(S_IFDIR))];
        items.extend((257..1257).map(|ino| ((ino, INODE_REF, 256), Vec::new())));
        items[1].1 = names;
        image.leaf(&items);
        assert!(leaf_is_sound(&image.0[2]));
        let (first, shared) = (HEADER_LEN + ITEM_LEN + 17, HEADER_LEN + 2 * ITEM_LEN + 17);
        image.0[2].copy_within(first..first + 8, shared);
        assert!(!leaf_is_sound(&image.0[2]));
        assert!(image.read().unwrap_err().to_string().contains("leaf is damaged"));
    }

    #[test]
    fn subvolumes_that_share_their_blocks_come_to_no_more_than_the_volume() {
        for (count, ok) in [(3u64, true), (100, false)] {
            // Every subvolume names the one tree there is, and says it is no snapshot.
            let mut roots = vec![((FS_TREE, ROOT_ITEM, 0), Image::root_item(Image::at(0), 0))];
            roots.extend((0..count).map(|n| {
                let mut place = FIRST_FREE_OBJECTID.to_le_bytes().to_vec();
                place.extend([0; 8]);
                place.extend([2, 0]);
                place.extend(format!("{n:02}").as_bytes());
                ((FS_TREE, ROOT_REF, 256 + n), place)
            }));
            roots.extend((0..count).map(|n| ((256 + n, ROOT_ITEM, 0), Image::root_item(Image::at(0), 0))));
            let mut image = Image::new(&roots);
            image.leaf(&[((FIRST_FREE_OBJECTID, INODE_ITEM, 0), Image::inode(S_IFDIR))]);
            match image.read() {
                Ok((index, _)) => assert!(ok && index.len() as u64 == 1 + count),
                Err(e) => assert!(!ok && e.to_string().contains("more blocks than the volume"), "{e}"),
            }
        }
    }

    #[test]
    fn folders_in_folders_take_no_time_by_the_square_of_their_depth() {
        // 30,000 folders, each in the one before, with long names: their paths together are over 100 GB.
        const DEPTH: u64 = 30_000;
        let mut image = Image::new(&[((FS_TREE, ROOT_ITEM, 0), Image::root_item(Image::at(0), 1))]);
        let items: Vec<(Key, Vec<u8>)> = (0..DEPTH)
            .flat_map(|n| {
                let inode = ((256 + n, INODE_ITEM, 0), Image::inode(S_IFDIR));
                let name = (n > 0).then(|| ((256 + n, INODE_REF, 255 + n), Image::name(&[b'n'; 255])));
                [Some(inode), name].into_iter().flatten()
            })
            .collect();
        let leaves: Vec<_> = items.chunks(250).collect();
        let children: Vec<_> =
            leaves.iter().enumerate().map(|(i, leaf)| (leaf[0].0, Image::at(1 + i))).collect();
        image.node(1, &children);
        for leaf in leaves {
            image.leaf(leaf);
        }
        let started = Instant::now();
        // Those whose path is not too long.
        assert_eq!(image.read().unwrap().0.len(), crate::LONGEST_PATH / 256);
        assert!(started.elapsed() < Duration::from_secs(5), "{:?}", started.elapsed());
    }

    #[test]
    fn garbage_is_an_error_not_a_panic() {
        let mut x = 0x2545_F491_4F6C_DD1Du64;
        for round in 0..100 {
            let mut img = vec![0u8; 256 * 1024];
            for b in img.iter_mut() {
                x ^= x << 13;
                x ^= x >> 7;
                x ^= x << 17;
                *b = x as u8;
            }
            if round % 4 != 0 {
                // A superblock that passes the first checks, pointing at random trees.
                let sb = SUPER_OFFSET as usize;
                img[sb + 0x40..sb + 0x48].copy_from_slice(MAGIC);
                img[sb + 0x88..sb + 0x90].copy_from_slice(&1u64.to_le_bytes());
                img[sb + 0x94..sb + 0x98].copy_from_slice(&4096u32.to_le_bytes());
                img[sb + 0xC4..sb + 0xC6].copy_from_slice(&1u16.to_le_bytes());
                img[sb + 0xA0..sb + 0xA4].copy_from_slice(&((round * 37 % 2100) as u32).to_le_bytes());
            }
            let mounts = [BtrfsMount { subvol_path: b"/".to_vec(), mount_point: b"R".to_vec() }];
            assert!(read_btrfs(&[&img[..]], &mounts, &BtrfsOptions::default()).is_err());
        }
    }
}
