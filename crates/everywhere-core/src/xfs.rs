//! XFS reader: builds an index from the inode B+trees and directory blocks, read
//! straight from a block device or image.
//!
//! Two passes, as for ext4. Each allocation group's inode tree says where its
//! inodes are; the inodes give type, size and time, hold small directories
//! inline, and map the blocks of larger ones. Then the directory blocks are read
//! to get the names.
//!
//! What a mounted or uncleanly unmounted volume has only in its log is laid over the
//! blocks (`xfslog.rs`); version 4 volumes, which few still have, are read without it.
//! A mounted volume must be read with direct I/O (`DirectFile`), since XFS keeps its
//! metadata outside the block device's cache, and with `read_mounted_xfs`, which gives
//! an error rather than an incomplete listing.
//!
//! The input is untrusted and every offset taken from it is bounds-checked.

use std::collections::{HashSet, VecDeque};
use std::io;
use std::sync::atomic::{AtomicU64, Ordering};
use std::time::{Duration, Instant};

use rayon::prelude::*;

use crate::source::{ReadAt, be16_at, be32_at, be64_at, u32_at, unix_to_filetime};
use crate::xfslog::{INODE_CORE, LogPlace, Overlay, read_log};
use crate::{FLAG_DIR, FLAG_SYMLINK, Index, IndexBuilder, NO_PARENT, Perm, PushError, Stamps};

#[derive(Debug, Clone, Copy, Default)]
pub struct XfsStats {
    pub allocation_groups: u64,
    /// Inodes in use.
    pub inodes: u64,
    pub dir_blocks: u64,
    pub entries: u64,
    /// Transactions in the log that were laid over the blocks.
    pub transactions: u64,
    /// The volume has a log that could not be read, so recent changes may be missing.
    pub log_pending: bool,
    /// Blocks and inodes whose checksum, place or owner is wrong, and names whose inode is not in use: damage, or a
    /// volume that changed too much while it was read.
    pub unsound: u64,
    pub elapsed: Duration,
}

fn bad(msg: &str) -> io::Error {
    io::Error::new(io::ErrorKind::InvalidData, format!("XFS: {msg}"))
}

const INCOMPAT_FTYPE: u32 = 0x1;
const INCOMPAT_SPARSE_INODES: u32 = 0x2;
const INCOMPAT_META_UUID: u32 = 0x4;
/// The formats a mounted volume may use: file types, sparse inodes, a second identifier, times after 2038, large
/// extent counts, exchanged ranges, parent pointers, the metadata folder and zones. (0x10 is a volume to be repaired.)
const INCOMPAT_KNOWN: u32 = 0x3EF;
/// Changes of extended attributes in the log, which do not matter here.
const LOG_INCOMPAT_KNOWN: u32 = 0x1;
const FEATURES2_FTYPE: u32 = 0x200;
const DIFLAG2_BIGTIME: u64 = 1 << 3;
const DIFLAG2_NREXT64: u64 = 1 << 4;
const FORMAT_LOCAL: u8 = 1;
const FORMAT_EXTENTS: u8 = 2;
const FORMAT_BTREE: u8 = 3;
/// Directory data lives below this byte offset of the directory; leaf and free-space
/// blocks live above it.
const DIR_LEAF_OFFSET: u64 = 32 << 30;
const INODES_PER_CHUNK: usize = 64;
const MAX_BTREE_LEVEL: u16 = 9;

const S_IFMT: u16 = 0o170000;
const S_IFDIR: u16 = 0o040000;
const S_IFLNK: u16 = 0o120000;

struct Geometry {
    block: usize,
    sector: usize,
    /// The volume's blocks.
    blocks: u64,
    ag_blocks: u64,
    ag_count: u64,
    inode_size: usize,
    inodes_per_block_log: u32,
    ag_block_log: u32,
    dir_block_log: u32,
    root_ino: u64,
    v5: bool,
    ftype: bool,
    sparse: bool,
    /// First block and length of the log; 0 when it is on another device.
    log: (u64, u64),
    /// The volume's identifier, and the one its blocks carry.
    uuids: [[u8; 16]; 2],
}

fn parse_super(sb: &[u8]) -> io::Result<Geometry> {
    if sb.get(..4) != Some(b"XFSB") {
        return Err(bad("not an XFS volume"));
    }
    let b32 = |i: usize| be32_at(sb, i).unwrap_or(0);
    let version = be16_at(sb, 100).unwrap_or(0) & 0xF;
    let (block, sector, inode_size) = (
        b32(4) as usize,
        usize::from(be16_at(sb, 102).unwrap_or(0)),
        usize::from(be16_at(sb, 104).unwrap_or(0)),
    );
    // Every data block lies in one of the allocation groups, so their count and size agree with
    // `dblocks`. Without that, a crafted superblock can ask for millions of groups to visit.
    let dblocks = be64_at(sb, 8).unwrap_or(0);
    let g = Geometry {
        block,
        sector,
        blocks: dblocks,
        ag_blocks: u64::from(b32(84)),
        ag_count: u64::from(b32(88)),
        inode_size,
        inodes_per_block_log: u32::from(sb[123]),
        ag_block_log: u32::from(sb[124]),
        dir_block_log: u32::from(sb[192]),
        root_ino: be64_at(sb, 56).unwrap_or(0),
        v5: version == 5,
        ftype: if version == 5 { b32(216) & INCOMPAT_FTYPE != 0 } else { b32(200) & FEATURES2_FTYPE != 0 },
        sparse: version == 5 && b32(216) & INCOMPAT_SPARSE_INODES != 0,
        log: (be64_at(sb, 48).unwrap_or(0), u64::from(b32(96))),
        uuids: {
            let own: [u8; 16] = sb[32..48].try_into().unwrap_or_default();
            let blocks = sb[248..264].try_into().unwrap_or_default();
            [own, if version == 5 && b32(216) & INCOMPAT_META_UUID != 0 { blocks } else { own }]
        },
    };
    let sane = matches!(version, 4 | 5)
        && g.block.is_power_of_two()
        && (512..=65536).contains(&g.block)
        && g.sector.is_power_of_two()
        && (512..=32768).contains(&g.sector)
        && g.inode_size.is_power_of_two()
        && (256..=2048).contains(&g.inode_size)
        && g.inode_size <= g.block
        && 1usize.checked_shl(g.inodes_per_block_log) == Some(g.block / g.inode_size)
        && g.ag_blocks > 0
        && g.ag_blocks <= 1 << g.ag_block_log.min(32)
        && g.ag_block_log <= 32
        && g.ag_count > 0
        && g.ag_count <= 1 << 24
        && dblocks > 0
        && dblocks <= 1 << 48
        && g.ag_count == dblocks.div_ceil(g.ag_blocks)
        && g.dir_block_log <= 8
        && (g.block << g.dir_block_log) <= 65536;
    if !sane {
        return Err(bad("superblock geometry is not valid"));
    }
    Ok(g)
}

impl Geometry {
    /// Byte offset of a block given as (allocation group, block within it).
    fn ag_byte(&self, ag: u64, ag_block: u64) -> Option<u64> {
        (ag < self.ag_count && ag_block < self.ag_blocks)
            .then(|| ag.checked_mul(self.ag_blocks)?.checked_add(ag_block)?.checked_mul(self.block as u64))
            .flatten()
    }

    /// Byte offset of a file system block number, which packs group and block together.
    fn fs_byte(&self, fs_block: u64) -> Option<u64> {
        self.ag_byte(fs_block >> self.ag_block_log, fs_block & ((1 << self.ag_block_log) - 1))
    }
}

/// The superblock's geometry, if the device is as large as it says, which the kernel demands too: what is read and kept
/// for each group follows the device's size then.
fn geometry<R: ReadAt + ?Sized>(src: &R, sb: &[u8]) -> io::Result<Geometry> {
    let g = parse_super(sb)?;
    // The block of 4 KiB before the last one, or part of one, that ends it: direct reads are of whole ones.
    let last = g.blocks.saturating_mul(g.block as u64).saturating_sub(4097);
    if src.read_exact_at(&mut [0], last).is_err() {
        return Err(bad("the block count is past the end of the device"));
    }
    Ok(g)
}

/// Where a kind of block keeps its checksum, the log sequence number of its last write, the volume's identifier, its
/// own address (in 512-byte units) and its owner.
struct Shape {
    crc: usize,
    lsn: usize,
    uuid: usize,
    address: Option<usize>,
}

const SUPER: Shape = Shape { crc: 224, lsn: 240, uuid: 32, address: None };
const GROUP_INODES: Shape = Shape { crc: 312, lsn: 320, uuid: 296, address: None };
const INODE_TREE: Shape = Shape { crc: 52, lsn: 24, uuid: 32, address: Some(16) };
const BLOCK_MAP: Shape = Shape { crc: 64, lsn: 32, uuid: 40, address: Some(24) };
const DIRECTORY: Shape = Shape { crc: 4, lsn: 16, uuid: 24, address: Some(8) };

/// CRC-32C over a structure with the four bytes that hold it taken as zeros.
fn checksum_ok(buf: &[u8], at: usize) -> bool {
    let crc = crc32c::crc32c_append(crc32c::crc32c(&buf[..at]), &[0; 4]);
    u32_at(buf, at) == Some(crc32c::crc32c_append(crc, &buf[at + 4..]))
}

/// The volume with the log laid over it.
struct Volume<'a, R: ReadAt + ?Sized> {
    src: &'a R,
    log: Overlay,
    block: u64,
    v5: bool,
    uuid: [u8; 16],
    /// In use: a block can be caught while it is being written.
    mounted: bool,
    unsound: AtomicU64,
}

impl<R: ReadAt + ?Sized> Volume<'_, R> {
    fn unsound(&self) {
        self.unsound.fetch_add(1, Ordering::Relaxed);
    }

    /// Reads one structure, whose pieces of equal size lie at `pieces`, as it is now.
    ///
    /// The disk can be older than the log, or, on a volume in use, newer: a block is written with the sequence number
    /// of the last change in it, so only later changes are laid over it. A block without a valid checksum is a new one
    /// that has only been logged.
    fn read(&self, buf: &mut [u8], pieces: &[u64], shape: &Shape) -> io::Result<()> {
        let size = buf.len() / pieces.len().max(1);
        let own = |buf: &[u8]| {
            buf.get(shape.uuid..shape.uuid + 16) == Some(&self.uuid[..])
                && shape.address.is_none_or(|at| be64_at(buf, at) == Some(pieces[0] / 512))
        };
        let mut sound = false;
        for attempt in 0..3 {
            for (piece, &at) in buf.chunks_exact_mut(size).zip(pieces) {
                self.src.read_exact_at(piece, at)?;
            }
            if !self.v5 {
                return Ok(());
            }
            sound = own(buf) && checksum_ok(buf, shape.crc);
            // With this many wrong, the volume is damaged, and waiting for each block would take minutes.
            if sound || !self.mounted || !own(buf) || self.unsound.load(Ordering::Relaxed) > 100 {
                break;
            }
            std::thread::sleep(Duration::from_millis(attempt + 1));
        }
        let written = if sound { be64_at(buf, shape.lsn).filter(|&n| n != u64::MAX).unwrap_or(0) } else { 0 };
        let mut changed = false;
        for (piece, &at) in buf.chunks_exact_mut(size).zip(pieces) {
            // A piece is a block, or a sector of one.
            let within = (at % self.block) as usize;
            for patch in self.log.blocks.get(&(at / self.block)).into_iter().flatten() {
                let (from, to) = (patch.at.max(within), (patch.at + patch.data.len()).min(within + size));
                if patch.lsn > written && from < to {
                    piece[from - within..to - within]
                        .copy_from_slice(&patch.data[from - patch.at..to - patch.at]);
                    changed = true;
                }
            }
        }
        if !sound && (!changed || !own(buf)) {
            self.unsound();
        }
        Ok(())
    }

    /// Brings an inode in use, as read from the disk, up to date.
    fn inode(&self, inode: &mut [u8], ino: u64, at: u64) {
        if !self.v5 {
            return;
        }
        let own = |b: &[u8]| {
            b[..2] == *b"IN" && b[4] == 3 && be64_at(b, 152) == Some(ino) && b[160..176] == self.uuid
        };
        let mut sound = own(inode) && checksum_ok(inode, 100);
        if !sound && self.mounted && own(inode) && self.src.read_exact_at(inode, at).is_ok() {
            sound = own(inode) && checksum_ok(inode, 100);
        }
        let written = if sound { be64_at(inode, 112).filter(|&n| n != u64::MAX).unwrap_or(0) } else { 0 };
        match self.log.inodes.get(&ino).filter(|l| l.lsn > written) {
            Some(logged) => {
                inode[..INODE_CORE].copy_from_slice(&logged.core);
                if let Some(fork) = &logged.fork {
                    let len = fork.len().min(inode.len() - INODE_CORE);
                    inode[INODE_CORE..INODE_CORE + len].copy_from_slice(&fork[..len]);
                }
                if !own(inode) {
                    self.unsound();
                }
            }
            None if !sound => self.unsound(),
            None => {}
        }
    }
}

#[derive(Clone, Copy)]
struct Meta {
    ino: u64,
    size: u64,
    mtime: i64,
    stamps: Stamps,
    mode: u16,
    uid: u32,
    gid: u32,
}

impl Meta {
    fn perm(&self) -> Perm {
        Perm { uid: self.uid, gid: self.gid, mode: self.mode & 0o7777 }
    }
}

#[derive(Clone, Copy)]
struct Name {
    parent: u64,
    ino: u64,
    start: usize,
    len: usize,
}

/// Block-map tree node still to read: `(directory, block, expected level)`.
type MapNode = (u64, u64, u16);

/// A mapped piece of a directory: `count` blocks at `fs_block`, at block `offset` of the directory.
#[derive(Clone, Copy)]
struct Extent {
    dir: u64,
    offset: u64,
    fs_block: u64,
    count: u64,
}

#[derive(Default)]
struct Part {
    metas: Vec<Meta>,
    names: Vec<Name>,
    text: Vec<u8>,
    extents: Vec<Extent>,
    map_nodes: Vec<MapNode>,
}

impl Part {
    fn name(&mut self, parent: u64, ino: u64, name: &[u8]) {
        if name != b"." && name != b".." && !name.is_empty() {
            self.names.push(Name { parent, ino, start: self.text.len(), len: name.len() });
            self.text.extend_from_slice(name);
        }
    }
}

/// Decodes a packed extent record: 1 flag bit, 54 bits of file offset, 52 bits of
/// start block, 21 bits of length.
fn extent_at(buf: &[u8], at: usize, dir: u64) -> Option<Extent> {
    let (hi, lo) = (be64_at(buf, at)?, be64_at(buf, at + 8)?);
    Some(Extent {
        dir,
        offset: (hi >> 9) & ((1 << 54) - 1),
        fs_block: (hi & 0x1FF) << 43 | lo >> 21,
        count: lo & 0x1F_FFFF,
    })
}

/// A directory small enough to live inside its inode.
fn parse_shortform(fork: &[u8], dir: u64, ftype: bool, out: &mut Part) {
    let (Some(&count), Some(&wide)) = (fork.first(), fork.get(1)) else { return };
    // Inode numbers are 4 bytes each unless one of them needs 8.
    let ino_len = if wide > 0 { 8 } else { 4 };
    let mut p = 2 + ino_len;
    for _ in 0..if wide > 0 { wide } else { count } {
        let Some(&len) = fork.get(p) else { return };
        let name_at = p + 3;
        let ino_at = name_at + usize::from(len) + usize::from(ftype);
        let Some(name) = fork.get(name_at..name_at + usize::from(len)) else { return };
        let ino = if wide > 0 { be64_at(fork, ino_at) } else { be32_at(fork, ino_at).map(u64::from) };
        let Some(ino) = ino else { return };
        out.name(dir, ino, name);
        p = ino_at + ino_len;
    }
}

/// One directory data block.
fn parse_dir_block(buf: &[u8], dir: u64, g: &Geometry, out: &mut Part) {
    let (single, header) = match buf.get(..4) {
        Some(b"XD2B") => (true, 16),
        Some(b"XD2D") => (false, 16),
        Some(b"XDB3") => (true, 64),
        Some(b"XDD3") => (false, 64),
        _ => return, // a hole, a leaf block, or damage
    };
    let mut end = buf.len();
    if single {
        // A one-block directory keeps its hash table at the end of the block.
        let Some(leaves) = be32_at(buf, buf.len() - 8) else { return };
        match (buf.len() - 8).checked_sub(leaves as usize * 8) {
            Some(e) if e >= header => end = e,
            _ => return,
        }
    }
    let mut p = header;
    while p + 16 <= end {
        if be16_at(buf, p) == Some(0xFFFF) {
            let len = usize::from(be16_at(buf, p + 2).unwrap_or(0));
            if len == 0 || len % 8 != 0 {
                return;
            }
            p += len;
            continue;
        }
        let (Some(ino), len) = (be64_at(buf, p), usize::from(buf[p + 8])) else { return };
        let Some(name) = buf.get(p + 9..p + 9 + len).filter(|_| p + 9 + len <= end) else { return };
        out.name(dir, ino, name);
        // Inode, length byte, name, optional type byte, and a two-byte tag, padded to 8.
        p += (8 + 1 + len + usize::from(g.ftype) + 2).next_multiple_of(8);
    }
}

fn parse_inode(inode: &[u8], ino: u64, g: &Geometry, out: &mut Part) {
    if inode.get(..2) != Some(b"IN") {
        return;
    }
    let (mode, version, format) = (be16_at(inode, 2).unwrap_or(0), inode[4], inode[5]);
    if mode == 0 {
        return; // free
    }
    let v3 = version >= 3;
    let flags2 = if v3 { be64_at(inode, 120).unwrap_or(0) } else { 0 };
    let size = be64_at(inode, 56).unwrap_or(0);
    let time = |at: usize| {
        if flags2 & DIFLAG2_BIGTIME != 0 {
            // Nanoseconds since 2^31 seconds before the Unix epoch.
            let ns = i128::from(be64_at(inode, at).unwrap_or(0)) - (1i128 << 31) * 1_000_000_000;
            unix_to_filetime(ns.div_euclid(1_000_000_000) as i64, ns.rem_euclid(1_000_000_000) as u32)
        } else {
            unix_to_filetime(
                i64::from(be32_at(inode, at).unwrap_or(0) as i32),
                be32_at(inode, at + 4).unwrap_or(0),
            )
        }
    };
    let mtime = time(40);
    // The creation time is in version 3 inodes only.
    let stamps = Stamps {
        created: if v3 { time(144) } else { 0 },
        accessed: time(32),
        changed: time(48),
        attrs: 0,
        recent: 0,
    };
    let (uid, gid) = (be32_at(inode, 8).unwrap_or(0), be32_at(inode, 12).unwrap_or(0));
    out.metas.push(Meta { ino, size, mtime, stamps, mode, uid, gid });
    if mode & S_IFMT != S_IFDIR {
        return;
    }
    let core = if v3 { 176 } else { 100 };
    // The attribute fork, if any, starts `forkoff` 8-byte units into the fork area.
    let fork_len = match inode.get(82) {
        Some(&0) | None => inode.len().saturating_sub(core),
        Some(&off) => usize::from(off) * 8,
    };
    let Some(fork) = inode.get(core..core + fork_len) else { return };
    match format {
        FORMAT_LOCAL => parse_shortform(&fork[..fork.len().min(size as usize)], ino, g.ftype, out),
        FORMAT_EXTENTS => {
            let count = if flags2 & DIFLAG2_NREXT64 != 0 {
                be64_at(inode, 24).unwrap_or(0)
            } else {
                u64::from(be32_at(inode, 76).unwrap_or(0))
            };
            for i in 0..(count as usize).min(fork.len() / 16) {
                out.extents.extend(extent_at(fork, i * 16, ino));
            }
        }
        FORMAT_BTREE => {
            // Root of the block-map tree: level, record count, then keys and pointers.
            let (Some(level), Some(recs)) = (be16_at(fork, 0), be16_at(fork, 2)) else { return };
            let max = (fork.len() - 4) / 16;
            if level == 0 || level > MAX_BTREE_LEVEL {
                return;
            }
            for i in 0..usize::from(recs).min(max) {
                if let Some(ptr) = be64_at(fork, 4 + max * 8 + i * 8) {
                    out.map_nodes.push((ino, ptr, level - 1));
                }
            }
        }
        _ => {}
    }
}

/// Walks one allocation group's inode tree and returns its chunk records:
/// `(first inode of the chunk within the group, hole mask, free mask)`.
fn inode_chunks<R: ReadAt + ?Sized>(
    vol: &Volume<R>,
    g: &Geometry,
    ag: u64,
) -> io::Result<Vec<(u32, u16, u64)>> {
    let mut agi = vec![0u8; g.sector];
    let at = g.ag_byte(ag, 0).ok_or_else(|| bad("group out of range"))? + 2 * g.sector as u64;
    vol.read(&mut agi, &[at], &GROUP_INODES)?;
    if &agi[..4] != b"XAGI" {
        return Err(bad("allocation group inode header is damaged"));
    }
    let (root, levels) = (u64::from(be32_at(&agi, 20).unwrap_or(0)), be32_at(&agi, 24).unwrap_or(0));
    if levels == 0 || levels > u32::from(MAX_BTREE_LEVEL) {
        return Err(bad("inode tree height is not valid"));
    }
    let header = if g.v5 { 56 } else { 16 };
    let mut chunks = Vec::new();
    let mut seen = HashSet::new();
    let mut stack = vec![(root, (levels - 1) as u16)];
    let mut buf = vec![0u8; g.block];
    while let Some((block, level)) = stack.pop() {
        let at = g.ag_byte(ag, block).ok_or_else(|| bad("inode tree block out of range"))?;
        if !seen.insert(block) {
            return Err(bad("an inode tree has a block twice"));
        }
        vol.read(&mut buf, &[at], &INODE_TREE)?;
        let magic_ok = matches!(&buf[..4], b"IABT" | b"IAB3");
        if !magic_ok || be16_at(&buf, 4) != Some(level) {
            return Err(bad("inode tree block is damaged"));
        }
        let recs = usize::from(be16_at(&buf, 6).unwrap_or(0));
        if level == 0 {
            for i in 0..recs.min((g.block - header) / 16) {
                let at = header + i * 16;
                let start = be32_at(&buf, at).unwrap_or(0);
                let holes = if g.sparse { be16_at(&buf, at + 4).unwrap_or(0) } else { 0 };
                chunks.push((start, holes, be64_at(&buf, at + 8).unwrap_or(u64::MAX)));
            }
        } else {
            let max = (g.block - header) / 8;
            for i in 0..recs.min(max) {
                stack.push((u64::from(be32_at(&buf, header + max * 4 + i * 4).unwrap_or(0)), level - 1));
            }
        }
    }
    chunks.sort_unstable();
    if chunks.windows(2).any(|w| w[1].0 - w[0].0 < INODES_PER_CHUNK as u32) {
        return Err(bad("an inode tree has the same inodes twice"));
    }
    Ok(chunks)
}

/// Builds an index of an XFS volume. `root_name` names entry 0, the root
/// directory (normally the mount point).
pub fn read_xfs<R: ReadAt + ?Sized>(src: &R, root_name: &[u8]) -> io::Result<(Index, XfsStats)> {
    read(src, root_name, false)
}

/// Reads a volume that is mounted, from its device, after a `syncfs`. Whatever is not certain is an error: a log that
/// is not understood, damage, or blocks that do not belong together after some attempts, on a volume that is very busy.
pub fn read_mounted_xfs<R: ReadAt + ?Sized>(src: &R, root_name: &[u8]) -> io::Result<(Index, XfsStats)> {
    let mut last = bad("it could not be read");
    for _ in 0..3 {
        match read(src, root_name, true) {
            Ok((_, stats)) if stats.unsound > 0 => {
                last = bad(&format!("{} parts do not match; it is busy or damaged", stats.unsound));
            }
            // What will not be different the next time.
            Err(e) if e.kind() == io::ErrorKind::Unsupported => return Err(e),
            Err(e) => last = e,
            done => return done,
        }
        std::thread::sleep(Duration::from_millis(20));
    }
    Err(last)
}

fn read<R: ReadAt + ?Sized>(src: &R, root_name: &[u8], mounted: bool) -> io::Result<(Index, XfsStats)> {
    let started = Instant::now();
    let mut sb = [0u8; 512];
    src.read_exact_at(&mut sb, 0)?;
    let mut g = geometry(src, &sb)?;
    let refuse = |why: &str| io::Error::new(io::ErrorKind::Unsupported, format!("XFS: {why}"));
    let features = |at: usize| be32_at(&sb, at).unwrap_or(0);
    if mounted {
        if !g.v5 {
            return Err(refuse("version 4 volumes are read through the kernel"));
        }
        if features(216) & !INCOMPAT_KNOWN != 0 || features(220) & !LOG_INCOMPAT_KNOWN != 0 {
            return Err(refuse("it has features this reader does not know"));
        }
        if g.log.0 == 0 {
            return Err(refuse("its log is on another device"));
        }
    }
    let mut log_pending = false;
    let mut log = Overlay::default();
    if g.v5 {
        let place = g.fs_byte(g.log.0).filter(|_| g.log.0 != 0).map(|at| LogPlace {
            at,
            blocks: g.log.1.saturating_mul(g.block as u64) / 512,
            uuids: g.uuids,
            block_size: g.block,
            inode_size: g.inode_size,
        });
        match place.map(|place| read_log(src, &place)) {
            Some(Ok(read)) => log = read,
            Some(Err(e)) if mounted => return Err(e),
            _ => log_pending = true,
        }
    }
    let vol = Volume {
        src,
        log,
        block: g.block as u64,
        v5: g.v5,
        uuid: g.uuids[1],
        mounted,
        unsound: AtomicU64::new(0),
    };
    if vol.log.blocks.contains_key(&0) {
        // The volume may have grown.
        let mut sb = vec![0u8; g.sector];
        vol.read(&mut sb, &[0], &SUPER)?;
        g = geometry(src, &sb)?;
    }
    let vol = &vol;
    let mut stats = XfsStats {
        allocation_groups: g.ag_count,
        transactions: vol.log.transactions,
        log_pending,
        ..XfsStats::default()
    };
    let ino_shift = g.ag_block_log + g.inodes_per_block_log;

    // Pass 1: every allocation group's inodes.
    let groups: Vec<u64> = (0..g.ag_count).collect();
    let mut inode_parts: Vec<Part> = groups
        .par_iter()
        .map(|&ag| {
            let mut part = Part::default();
            let mut buf = vec![0u8; INODES_PER_CHUNK * g.inode_size];
            for (start, holes, free) in inode_chunks(vol, &g, ag)? {
                let block = u64::from(start) >> g.inodes_per_block_log;
                let within = u64::from(start) & ((1 << g.inodes_per_block_log) - 1);
                let Some(byte) = g.ag_byte(ag, block) else { continue };
                // With sparse inodes, each hole bit covers four inodes that have no storage.
                let present = |k: usize| holes >> (k / 4) & 1 == 0;
                let mut k = 0;
                while k < INODES_PER_CHUNK {
                    if !present(k) {
                        k += 1;
                        continue;
                    }
                    let run = (k..INODES_PER_CHUNK).take_while(|&j| present(j)).count();
                    let bytes = &mut buf[..run * g.inode_size];
                    let at = byte + (within + k as u64) * g.inode_size as u64;
                    if src.read_exact_at(bytes, at).is_err() {
                        vol.unsound();
                    } else {
                        for (j, inode) in bytes.chunks_exact_mut(g.inode_size).enumerate() {
                            if free >> (k + j) & 1 == 0 {
                                let ino = ag << ino_shift | (u64::from(start) + (k + j) as u64);
                                vol.inode(inode, ino, at + (j * g.inode_size) as u64);
                                parse_inode(inode, ino, &g, &mut part);
                            }
                        }
                    }
                    k += run;
                }
            }
            Ok(part)
        })
        .collect::<io::Result<_>>()?;

    // Large directories map their blocks through a tree; read it down to extents.
    let mut extents: Vec<Extent> =
        inode_parts.iter_mut().flat_map(|p| std::mem::take(&mut p.extents)).collect();
    let mut nodes: Vec<MapNode> =
        inode_parts.iter_mut().flat_map(|p| std::mem::take(&mut p.map_nodes)).collect();
    let header = if g.v5 { 72 } else { 24 };
    let mut seen = HashSet::new();
    while !nodes.is_empty() {
        nodes.retain(|&(_, fs_block, _)| {
            let new = seen.insert(fs_block);
            if !new {
                vol.unsound(); // it is the map of one directory, and one part of it
            }
            new
        });
        let read: Vec<(Vec<Extent>, Vec<MapNode>)> = nodes
            .par_iter()
            .map(|&(dir, fs_block, level)| {
                let (mut ext, mut next) = (Vec::new(), Vec::new());
                let mut buf = vec![0u8; g.block];
                let ok = g.fs_byte(fs_block).is_some_and(|at| vol.read(&mut buf, &[at], &BLOCK_MAP).is_ok());
                if !ok
                    || !matches!(&buf[..4], b"BMAP" | b"BMA3")
                    || be16_at(&buf, 4) != Some(level)
                    || g.v5 && be64_at(&buf, 56) != Some(dir)
                {
                    vol.unsound();
                    return (ext, next); // this directory will be incomplete
                }
                let recs = usize::from(be16_at(&buf, 6).unwrap_or(0));
                let max = (g.block - header) / 16;
                for i in 0..recs.min(max) {
                    if level == 0 {
                        ext.extend(extent_at(&buf, header + i * 16, dir));
                    } else if let Some(ptr) = be64_at(&buf, header + max * 8 + i * 8) {
                        next.push((dir, ptr, level - 1));
                    }
                }
                (ext, next)
            })
            .collect();
        nodes = Vec::new();
        for (ext, next) in read {
            extents.extend(ext);
            nodes.extend(next);
        }
    }

    // Pass 2: directory data blocks. A directory block can span several file system
    // blocks, which need not be contiguous on disk, so it is assembled by file offset.
    let per_dir_block = 1u64 << g.dir_block_log;
    let leaf_start = DIR_LEAF_OFFSET / g.block as u64;
    extents.retain(|e| {
        // A piece lies within one allocation group.
        let end = e.fs_block.checked_add(e.count.saturating_sub(1));
        let within = end.is_some_and(|end| {
            end >> g.ag_block_log == e.fs_block >> g.ag_block_log && g.fs_byte(end).is_some()
        });
        if !within {
            vol.unsound();
        }
        within && e.count > 0 && e.offset < leaf_start
    });
    // No block is in two places: a few could otherwise be the contents of thousands of directories.
    extents.par_sort_unstable_by_key(|e| e.fs_block);
    if extents.windows(2).any(|w| w[0].fs_block + w[0].count > w[1].fs_block) {
        return Err(bad("directories share their blocks"));
    }
    extents.par_sort_unstable_by_key(|e| (e.dir, e.offset));
    let dirs: Vec<&[Extent]> = extents.chunk_by(|a, b| a.dir == b.dir).collect();
    let dir_parts: Vec<(Part, u64)> = dirs
        .par_iter()
        .map(|ext| {
            let mut part = Part::default();
            let mut blocks = 0;
            let mut buf = vec![0u8; g.block << g.dir_block_log];
            let mut pieces = Vec::new();
            let last =
                ext.iter().map(|e| e.offset.saturating_add(e.count).min(leaf_start)).max().unwrap_or(0);
            let mut dir_block = 0;
            while dir_block * per_dir_block < last {
                pieces.clear();
                pieces.extend((0..per_dir_block).map_while(|j| {
                    let offset = dir_block * per_dir_block + j;
                    let i = ext.partition_point(|e| e.offset <= offset);
                    let found = i.checked_sub(1).map(|i| ext[i]).filter(|e| offset - e.offset < e.count)?;
                    g.fs_byte(found.fs_block.checked_add(offset - found.offset)?)
                }));
                if pieces.is_empty() {
                    // A hole, which can be large: on to the next piece.
                    let i = ext.partition_point(|e| e.offset <= dir_block * per_dir_block);
                    let Some(next) = ext.get(i) else { break };
                    dir_block = (next.offset / per_dir_block).max(dir_block + 1);
                    continue;
                }
                let whole = pieces.len() as u64 == per_dir_block;
                if whole && vol.read(&mut buf, &pieces, &DIRECTORY).is_ok() {
                    let ours =
                        matches!(&buf[..4], b"XDB3" | b"XDD3") && be64_at(&buf, 40) == Some(ext[0].dir);
                    if g.v5 && !ours {
                        vol.unsound();
                    }
                    if ours || !g.v5 {
                        parse_dir_block(&buf, ext[0].dir, &g, &mut part);
                    }
                    blocks += 1;
                } else {
                    vol.unsound();
                }
                dir_block += 1;
            }
            (part, blocks)
        })
        .collect();
    stats.dir_blocks = dir_parts.iter().map(|(_, n)| n).sum();

    let mut parts = inode_parts;
    parts.extend(dir_parts.into_iter().map(|(part, _)| part));
    // Moved out of the parts, so that a volume of millions of files is not in memory twice.
    let mut metas: Vec<Meta> = Vec::with_capacity(parts.iter().map(|p| p.metas.len()).sum());
    for p in &mut parts {
        metas.append(&mut std::mem::take(&mut p.metas));
    }
    metas.par_sort_unstable_by_key(|m| m.ino);
    stats.inodes = metas.len() as u64;
    let mut names: Vec<(Name, u32)> = Vec::with_capacity(parts.iter().map(|p| p.names.len()).sum());
    for (k, p) in parts.iter_mut().enumerate() {
        names.extend(std::mem::take(&mut p.names).into_iter().map(|n| (n, k as u32)));
    }
    let text = |n: &Name, part: u32| &parts[part as usize].text[n.start..n.start + n.len];
    names.par_sort_unstable_by(|(a, pa), (b, pb)| (a.parent, text(a, *pa)).cmp(&(b.parent, text(b, *pb))));
    let find = |ino: u64| metas.binary_search_by_key(&ino, |m| m.ino).ok();

    // Breadth-first from the root directory, so every parent is added before its children.
    let root = find(g.root_ino)
        .filter(|&i| metas[i].mode & S_IFMT == S_IFDIR)
        .ok_or_else(|| bad("root directory is missing"))?;
    let name_bytes = names.iter().map(|(n, _)| n.len + 1).sum::<usize>() + root_name.len() + 1;
    let mut b = IndexBuilder::with_capacity(names.len() + 1, name_bytes);
    let push_err = |e: PushError| io::Error::other(format!("building index: {e}"));
    b.push_full(root_name, NO_PARENT, 0, metas[root].mtime, FLAG_DIR, metas[root].perm(), metas[root].stamps)
        .map_err(push_err)?;
    let mut visited = vec![false; metas.len()];
    visited[root] = true;
    let mut queue = VecDeque::from([(g.root_ino, 0u32)]);
    while let Some((dir, dir_id)) = queue.pop_front() {
        let from = names.partition_point(|(n, _)| n.parent < dir);
        for (n, part) in names[from..].iter().take_while(|(n, _)| n.parent == dir) {
            let Some(i) = find(n.ino) else {
                vol.unsound(); // entry points at a free inode
                continue;
            };
            let m = metas[i];
            let kind = m.mode & S_IFMT;
            let flags = if kind == S_IFDIR {
                FLAG_DIR
            } else if kind == S_IFLNK {
                FLAG_SYMLINK
            } else {
                0
            };
            let id = match b.push_full(
                text(n, *part),
                dir_id,
                if kind == S_IFDIR { 0 } else { m.size },
                m.mtime,
                flags,
                m.perm(),
                m.stamps,
            ) {
                Ok(id) => id,
                Err(PushError::BadName) => continue,
                Err(e) => return Err(push_err(e)),
            };
            // A directory has one name; `visited` also stops a damaged volume from looping.
            if kind == S_IFDIR && !std::mem::replace(&mut visited[i], true) {
                queue.push_back((n.ino, id));
            }
        }
    }
    let index = b.build();
    stats.entries = index.len() as u64;
    stats.unsound = vol.unsound.load(Ordering::Relaxed);
    stats.elapsed = started.elapsed();
    Ok((index, stats))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn geometry(ftype: bool) -> Geometry {
        Geometry {
            block: 4096,
            sector: 512,
            blocks: 4000,
            ag_blocks: 1000,
            ag_count: 4,
            inode_size: 512,
            inodes_per_block_log: 3,
            ag_block_log: 10,
            dir_block_log: 0,
            root_ino: 128,
            v5: true,
            ftype,
            sparse: true,
            log: (0, 0),
            uuids: [[0; 16]; 2],
        }
    }

    fn names(part: &Part) -> Vec<(u64, String)> {
        part.names
            .iter()
            .map(|n| (n.ino, String::from_utf8_lossy(&part.text[n.start..n.start + n.len]).into_owned()))
            .collect()
    }

    #[test]
    fn extent_record_bit_fields() {
        let (offset, block, count) = (0x12_3456u64, 0xABC_DEF0_1234u64, 0x1F_0001u64);
        let hi = offset << 9 | block >> 43;
        let lo = block << 21 | count;
        let mut rec = [0u8; 16];
        rec[..8].copy_from_slice(&hi.to_be_bytes());
        rec[8..].copy_from_slice(&lo.to_be_bytes());
        let e = extent_at(&rec, 0, 7).unwrap();
        assert_eq!((e.offset, e.fs_block, e.count, e.dir), (offset, block, count, 7));
    }

    #[test]
    fn block_addresses() {
        let g = geometry(true);
        assert_eq!(g.ag_byte(2, 5), Some((2 * 1000 + 5) * 4096));
        assert_eq!(g.fs_byte(3 << 10 | 999), Some((3 * 1000 + 999) * 4096));
        assert_eq!(g.fs_byte(3 << 10 | 1000), None); // past the end of the group
        assert_eq!(g.fs_byte(4 << 10), None); // no such group
    }

    #[test]
    fn shortform_directory() {
        // Two entries, 4-byte inode numbers, with a file type byte after each name.
        let mut fork = vec![2u8, 0, 0, 0, 0, 128];
        for (name, ino) in [(&b"a.txt"[..], 131u32), (b"dir", 132)] {
            fork.push(name.len() as u8);
            fork.extend_from_slice(&[0, 0]);
            fork.extend_from_slice(name);
            fork.push(1);
            fork.extend_from_slice(&ino.to_be_bytes());
        }
        let mut part = Part::default();
        parse_shortform(&fork, 128, true, &mut part);
        assert_eq!(names(&part), [(131, "a.txt".to_owned()), (132, "dir".to_owned())]);
        // Truncated input stops cleanly.
        let mut part = Part::default();
        parse_shortform(&fork[..fork.len() - 3], 128, true, &mut part);
        assert_eq!(part.names.len(), 1);
    }

    #[test]
    fn data_block_entries_and_free_space() {
        let g = geometry(true);
        let mut block = vec![0u8; 4096];
        block[..4].copy_from_slice(b"XDD3");
        // Writes an entry at `p` and returns the offset after it.
        let entry = |block: &mut Vec<u8>, p: usize, ino: u64, name: &[u8]| {
            block[p..p + 8].copy_from_slice(&ino.to_be_bytes());
            block[p + 8] = name.len() as u8;
            block[p + 9..p + 9 + name.len()].copy_from_slice(name);
            p + (8 + 1 + name.len() + 1 + 2).next_multiple_of(8)
        };
        let mut p = entry(&mut block, 64, 128, b".");
        p = entry(&mut block, p, 128, b"..");
        p = entry(&mut block, p, 200, b"first");
        // A free region of 24 bytes, then one more entry, then free space to the end.
        block[p..p + 2].copy_from_slice(&0xFFFFu16.to_be_bytes());
        block[p + 2..p + 4].copy_from_slice(&24u16.to_be_bytes());
        p += 24;
        p = entry(&mut block, p, 201, b"second name");
        let rest = (4096 - p) as u16;
        block[p..p + 2].copy_from_slice(&0xFFFFu16.to_be_bytes());
        block[p + 2..p + 4].copy_from_slice(&rest.to_be_bytes());
        let mut part = Part::default();
        parse_dir_block(&block, 128, &g, &mut part);
        assert_eq!(names(&part), [(200, "first".to_owned()), (201, "second name".to_owned())]);
    }

    /// A version 4 volume of one group of 65,536 blocks of 4 KiB, zeros but for what is put there, that counts the reads.
    struct Image {
        blocks: std::collections::HashMap<u64, Vec<u8>>,
        reads: AtomicU64,
    }

    impl ReadAt for Image {
        fn read_exact_at(&self, buf: &mut [u8], offset: u64) -> io::Result<()> {
            self.reads.fetch_add(1, Ordering::Relaxed);
            if offset + buf.len() as u64 > 65536 * 4096 {
                return Err(io::ErrorKind::UnexpectedEof.into());
            }
            for (at, byte) in (offset..).zip(buf) {
                *byte = self.blocks.get(&(at / 4096)).map_or(0, |b| b[(at % 4096) as usize]);
            }
            Ok(())
        }
    }

    impl Image {
        fn put(&mut self, block: u64, at: usize, bytes: &[u8]) {
            self.blocks.entry(block).or_insert_with(|| vec![0; 4096])[at..at + bytes.len()]
                .copy_from_slice(bytes);
        }

        /// Its inode tree is one block, 1, with a record for the 64 inodes in the blocks from 8.
        fn new() -> Self {
            let mut img = Self { blocks: Default::default(), reads: AtomicU64::new(0) };
            img.put(0, 0, b"XFSB");
            img.put(0, 4, &4096u32.to_be_bytes());
            img.put(0, 8, &65536u64.to_be_bytes());
            img.put(0, 56, &64u64.to_be_bytes());
            img.put(0, 84, &65536u32.to_be_bytes());
            img.put(0, 88, &1u32.to_be_bytes());
            img.put(0, 100, &4u16.to_be_bytes());
            img.put(0, 102, &512u16.to_be_bytes());
            img.put(0, 104, &512u16.to_be_bytes());
            img.put(0, 123, &[3, 16]);
            img.put(0, 1024, b"XAGI");
            img.tree(1);
            img.put(1, 0, b"IABT");
            img.record(0, 64);
            for k in 0..64 {
                img.inode(k, 0, 0, &[]);
            }
            img
        }

        /// The height of the inode tree.
        fn tree(&mut self, levels: u32) {
            self.put(0, 1024 + 20, &1u32.to_be_bytes());
            self.put(0, 1024 + 24, &levels.to_be_bytes());
        }

        fn record(&mut self, at: u16, start: u32) {
            self.put(1, 6, &(at + 1).to_be_bytes());
            self.put(1, 16 + usize::from(at) * 16, &start.to_be_bytes());
            self.put(1, 16 + usize::from(at) * 16 + 8, &[0; 8]);
        }

        /// Every inode is a folder.
        fn inode(&mut self, k: usize, format: u8, count: u32, fork: &[u8]) {
            let (block, at) = (8 + k as u64 / 8, k % 8 * 512);
            self.put(block, at, b"IN");
            self.put(block, at + 2, &(S_IFDIR | 0o755).to_be_bytes());
            self.put(block, at + 4, &[2, format]);
            self.put(block, at + 76, &count.to_be_bytes());
            self.put(block, at + 100, fork);
        }

        fn read(&self) -> io::Result<XfsStats> {
            read_xfs(self, b"R").map(|(_, stats)| stats)
        }
    }

    fn extent(offset: u64, block: u64, count: u64) -> Vec<u8> {
        [(offset << 9 | block >> 43).to_be_bytes(), (block << 21 | count).to_be_bytes()].concat()
    }

    #[test]
    fn a_volume_larger_than_its_device_is_refused() {
        let mut img = Image::new();
        assert_eq!(img.read().unwrap().inodes, 64);
        img.put(0, 8, &(65536u64 * 1000).to_be_bytes());
        img.put(0, 88, &1000u32.to_be_bytes());
        assert!(img.read().unwrap_err().to_string().contains("past the end of the device"));
    }

    #[test]
    fn an_inode_tree_that_names_a_block_or_inodes_twice_is_refused() {
        // Two records of the same inodes, then of some of the same.
        for start in [64, 72] {
            let mut img = Image::new();
            img.record(1, start);
            assert!(img.read().unwrap_err().to_string().contains("same inodes twice"));
        }
        let mut img = Image::new();
        img.record(1, 128);
        assert_eq!(img.read().unwrap().inodes, 64);
        // Blocks 20 to 27, each naming the next 500 times; the last is an empty leaf.
        let mut img = Image::new();
        img.put(0, 1024 + 20, &20u32.to_be_bytes());
        img.put(0, 1024 + 24, &8u32.to_be_bytes());
        for level in 0..8u16 {
            let (block, max) = (u64::from(27 - level), (4096 - 16) / 8);
            img.put(block, 0, b"IABT");
            img.put(block, 4, &level.to_be_bytes());
            img.put(block, 6, &(if level > 0 { 500u16 } else { 0 }).to_be_bytes());
            img.put(block, 16 + max * 4, &(28 - u32::from(level)).to_be_bytes().repeat(500));
        }
        assert!(img.read().unwrap_err().to_string().contains("block twice"));
        assert!(img.reads.into_inner() < 100);
    }

    #[test]
    fn directories_that_share_their_blocks_are_refused() {
        let with = |maps: &[Vec<u8>]| {
            let mut img = Image::new();
            for (k, map) in maps.iter().enumerate() {
                img.inode(k, FORMAT_EXTENTS, map.len() as u32 / 16, map);
            }
            img.read()
        };
        assert_eq!(with(&[extent(0, 100, 9), extent(0, 109, 9)]).unwrap().dir_blocks, 18);
        assert!(with(&[extent(0, 100, 9), extent(0, 108, 9)]).is_err());
        assert!(with(&[[extent(0, 100, 9), extent(9, 100, 9)].concat()]).is_err());
        // Pieces that do not lie in the volume are left out.
        let stats =
            with(&[[extent(0, 100, 9), extent(9, 65530, 9), extent(18, 1 << 40, 9)].concat()]).unwrap();
        assert_eq!((stats.dir_blocks, stats.unsound), (9, 2));
    }

    #[test]
    fn a_block_map_that_names_a_block_twice_is_not_followed() {
        let mut img = Image::new();
        // The root of the map has room for 25; blocks 20 to 28 name the next 250 times each.
        let root =
            [&9u16.to_be_bytes()[..], &1u16.to_be_bytes(), &[0; 25 * 8], &20u64.to_be_bytes()].concat();
        img.inode(0, FORMAT_BTREE, 0, &root);
        for level in 0..9u16 {
            let (block, max) = (u64::from(28 - level), (4096 - 24) / 16);
            img.put(block, 0, b"BMAP");
            img.put(block, 4, &level.to_be_bytes());
            img.put(block, 6, &(if level > 0 { 250u16 } else { 0 }).to_be_bytes());
            img.put(block, 24 + max * 8, &(29 - u64::from(level)).to_be_bytes().repeat(250));
        }
        assert_eq!(img.read().unwrap().unsound, 8 * 249);
        assert!(img.reads.into_inner() < 100);
    }

    #[test]
    fn a_directory_that_is_all_holes_takes_no_time() {
        // Each says that its one block comes after 32 GB of nothing.
        let mut img = Image::new();
        for k in 0..64 {
            img.inode(k, FORMAT_EXTENTS, 1, &extent(DIR_LEAF_OFFSET / 4096 - 1, 100 + k as u64, 1));
        }
        let started = Instant::now();
        assert_eq!(img.read().unwrap().dir_blocks, 64);
        assert!(started.elapsed() < Duration::from_secs(5), "{:?}", started.elapsed());
    }

    #[test]
    fn garbage_is_an_error_not_a_panic() {
        let mut x = 0x94D0_49BB_1331_11EBu64;
        for round in 0..200 {
            let mut img = vec![0u8; 256 * 1024];
            for b in img.iter_mut() {
                x ^= x << 13;
                x ^= x >> 7;
                x ^= x << 17;
                *b = x as u8;
            }
            if round % 4 != 0 {
                // A superblock that passes validation and an inode header in the right place.
                img[..4].copy_from_slice(b"XFSB");
                img[4..8].copy_from_slice(&4096u32.to_be_bytes());
                img[84..88].copy_from_slice(&32u32.to_be_bytes());
                img[88..92].copy_from_slice(&2u32.to_be_bytes());
                img[100..102]
                    .copy_from_slice(&(0xB4A0u16 | if round % 2 == 0 { 5 } else { 4 }).to_be_bytes());
                img[102..104].copy_from_slice(&512u16.to_be_bytes());
                img[104..106].copy_from_slice(&512u16.to_be_bytes());
                img[123] = 3;
                img[124] = 5;
                img[192] = (round % 3) as u8;
                for ag in 0..2 {
                    let agi = ag * 32 * 4096 + 1024;
                    img[agi..agi + 4].copy_from_slice(b"XAGI");
                    img[agi + 20..agi + 24].copy_from_slice(&((round % 32) as u32).to_be_bytes());
                    img[agi + 24..agi + 28].copy_from_slice(&1u32.to_be_bytes());
                }
            }
            let _ = read_xfs(&img[..], b"R");
        }
    }
}
