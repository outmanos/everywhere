//! ext2/ext3/ext4 reader: builds an index from the inode tables and directory
//! blocks, read straight from a block device or image.
//!
//! Two passes. The inode tables give every inode's type, size and time, and for
//! each directory where its blocks are. Then the directory blocks are read in disk
//! order to get the names. Nothing is opened or stat-ed through the kernel.
//!
//! When the volume needs journal recovery (it is mounted, or was not unmounted
//! cleanly), committed transactions in the internal journal are laid over the
//! volume in memory, the way recovery would write them, so the index reflects the
//! last committed state. Nothing is written. Fast commits and external journals
//! are not handled. When the journal has checksums (version 2 or 3) they are verified: a commit block that does not
//! check ends the log there, as recovery does, and a descriptor, revoke or data block that does not check makes the
//! journal unusable;
//! `Ext4Stats::journal_pending` reports when recovery was needed but not applied.
//!
//! The input is untrusted and every offset taken from it is bounds-checked.

use std::collections::{HashMap, HashSet, VecDeque};
use std::io;
use std::sync::atomic::{AtomicU64, Ordering};
use std::time::{Duration, Instant};

use rayon::prelude::*;

use crate::source::{ReadAt, be32_at, u16_at, u32_at, unix_to_filetime};
use crate::{FLAG_DIR, FLAG_SYMLINK, Index, IndexBuilder, NO_PARENT, Perm, PushError, Stamps};

#[derive(Debug, Clone, Copy, Default)]
pub struct Ext4Stats {
    pub groups: u64,
    /// Inodes in use.
    pub inodes: u64,
    pub dir_blocks: u64,
    /// The journal holds changes that are not in this index.
    pub journal_pending: bool,
    /// Blocks taken from committed journal transactions instead of their home location.
    pub journal_blocks: u64,
    /// Directories whose names are encrypted (fscrypt). Only the kernel can tell what they are called, so they are in the
    /// index with nothing in them.
    pub encrypted_dirs: u64,
    /// Groups skipped because their inode table overlaps another group's.
    pub overlapping_tables: u64,
    pub entries: u64,
    pub elapsed: Duration,
}

fn bad(msg: &str) -> io::Error {
    io::Error::new(io::ErrorKind::InvalidData, format!("ext4: {msg}"))
}

const COMPAT_HAS_JOURNAL: u32 = 0x4;
const INCOMPAT_RECOVER: u32 = 0x4;
const INCOMPAT_EXTENTS: u32 = 0x40;
const INCOMPAT_JOURNAL_DEV: u32 = 0x8;
const INCOMPAT_META_BG: u32 = 0x10;
const INCOMPAT_64BIT: u32 = 0x80;
const RO_COMPAT_SPARSE_SUPER: u32 = 0x1;
const COMPAT_SPARSE_SUPER2: u32 = 0x200;
const BG_INODE_UNINIT: u16 = 0x1;
const RO_COMPAT_GDT_CSUM: u32 = 0x10;
const RO_COMPAT_BIGALLOC: u32 = 0x200;
const RO_COMPAT_METADATA_CSUM: u32 = 0x400;

const INODE_FLAG_ENCRYPT: u32 = 0x800;
const INODE_FLAG_EXTENTS: u32 = 0x8_0000;
const INODE_FLAG_INLINE_DATA: u32 = 0x1000_0000;
const EXTENT_MAGIC: u16 = 0xF30A;
const XATTR_MAGIC: u32 = 0xEA02_0000;
const ROOT_INODE: u32 = 2;

const S_IFMT: u16 = 0o170000;
const S_IFDIR: u16 = 0o040000;
const S_IFLNK: u16 = 0o120000;

struct Geometry {
    block: u64,
    blocks: u64,
    first_data_block: u64,
    blocks_per_group: u64,
    inodes_per_group: u32,
    inode_size: usize,
    desc_size: usize,
    groups: u64,
    first_ino: u32,
    compat: u32,
    incompat: u32,
    ro_compat: u32,
    first_meta_bg: u64,
    backup_groups: [u32; 2],
}

fn parse_super(sb: &[u8]) -> io::Result<Geometry> {
    let u32f = |i: usize| u32_at(sb, i).unwrap_or(0);
    if u16_at(sb, 0x38) != Some(0xEF53) {
        return Err(bad("not an ext2/3/4 volume"));
    }
    let log_block = u32f(0x18);
    if log_block > 6 {
        return Err(bad("unsupported block size"));
    }
    let block = 1024u64 << log_block;
    let (compat, incompat, ro_compat) = (u32f(0x5C), u32f(0x60), u32f(0x64));
    if incompat & INCOMPAT_JOURNAL_DEV != 0 {
        return Err(bad("this is an external journal, not a file system"));
    }
    let is_64bit = incompat & INCOMPAT_64BIT != 0;
    let blocks = u64::from(u32f(4)) | if is_64bit { u64::from(u32f(0x150)) << 32 } else { 0 };
    let first_data_block = u64::from(u32f(0x14));
    let blocks_per_group = u64::from(u32f(0x20));
    let inodes_per_group = u32f(0x28);
    // Revision 0 has fixed 128-byte inodes and no dynamic fields.
    let dynamic = u32f(0x4C) >= 1;
    let inode_size = if dynamic { usize::from(u16_at(sb, 0x58).unwrap_or(0)) } else { 128 };
    let desc_size = if is_64bit { usize::from(u16_at(sb, 0xFE).unwrap_or(0)) } else { 32 };
    // The block bitmap has one bit per cluster, and with bigalloc a cluster is several blocks.
    let cluster_shift =
        if ro_compat & RO_COMPAT_BIGALLOC != 0 { u32f(0x1C).saturating_sub(log_block).min(16) } else { 0 };
    let sane = blocks_per_group > 0
        && blocks_per_group <= (block * 8) << cluster_shift
        && inodes_per_group > 0
        && u64::from(inodes_per_group) <= block * 8
        && inode_size.is_power_of_two()
        && (128..=block as usize).contains(&inode_size)
        && desc_size.is_power_of_two()
        && (32..=1024).contains(&desc_size)
        && blocks > first_data_block;
    if !sane {
        return Err(bad("superblock geometry is not valid"));
    }
    let groups = (blocks - first_data_block).div_ceil(blocks_per_group);
    if groups > 1 << 26 || groups * u64::from(inodes_per_group) > u64::from(u32::MAX) {
        return Err(bad("too many block groups"));
    }
    Ok(Geometry {
        block,
        blocks,
        first_data_block,
        blocks_per_group,
        inodes_per_group,
        inode_size,
        desc_size,
        groups,
        first_ino: if dynamic { u32f(0x54) } else { 11 },
        compat,
        incompat,
        ro_compat,
        first_meta_bg: u64::from(u32f(0x104)),
        backup_groups: [u32f(0x24C), u32f(0x250)],
    })
}

impl Geometry {
    /// Whether a group starts with a backup superblock, which shifts what follows it.
    fn has_super(&self, group: u64) -> bool {
        fn power_of(mut n: u64, base: u64) -> bool {
            while n.is_multiple_of(base) {
                n /= base;
            }
            n == 1
        }
        if group == 0 {
            true
        } else if self.compat & COMPAT_SPARSE_SUPER2 != 0 {
            self.backup_groups.iter().any(|&g| u64::from(g) == group)
        } else if self.ro_compat & RO_COMPAT_SPARSE_SUPER != 0 {
            group == 1 || power_of(group, 3) || power_of(group, 5) || power_of(group, 7)
        } else {
            true
        }
    }

    /// Block holding the `index`th block of group descriptors.
    fn descriptor_block(&self, index: u64) -> u64 {
        if self.incompat & INCOMPAT_META_BG != 0 && index >= self.first_meta_bg {
            // With meta_bg each descriptor block sits at the start of the groups it describes.
            let group = index * (self.block / self.desc_size as u64);
            let mut skip = u64::from(self.has_super(group));
            // With 1 KiB blocks and group 0 starting at block 0, block 0 is boot space and the
            // superblock is block 1, so the first descriptor block is one further on.
            if self.block == 1024 && index == 0 && self.first_data_block == 0 {
                skip += 1;
            }
            self.first_data_block + group * self.blocks_per_group + skip
        } else {
            // The table follows the block that holds the superblock (byte 1024 of the volume).
            1024 / self.block + 1 + index
        }
    }
}

#[derive(Clone, Copy)]
struct Meta {
    ino: u32,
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
    parent: u32,
    ino: u32,
    start: usize,
    len: usize,
}

/// How many directories may have the same block. It belongs to one, but on a volume in use it can be seen in more: those
/// that gave it up and the one that has it now. Without a limit, a few blocks could be the contents of thousands.
const CLAIMS: usize = 4;
/// Inode tables and directories are read in pieces of this many bytes.
const PIECE: usize = 4 << 20;

/// Blocks of a directory still to be read.
#[derive(Clone, Copy)]
enum Pending {
    /// `count` consecutive blocks of directory entries.
    Data { dir: u32, block: u64, count: u32 },
    /// An extent tree node whose header must say `depth`.
    ExtentNode { dir: u32, block: u64, depth: u16 },
    /// A legacy block of block numbers, `level` steps away from data.
    Indirect { dir: u32, block: u64, level: u8 },
}

#[derive(Default)]
struct Part {
    metas: Vec<Meta>,
    names: Vec<Name>,
    text: Vec<u8>,
    pending: Vec<Pending>,
    encrypted_dirs: u64,
}

/// Parses a run of directory entries. In a 64 KiB block a record length of 0 or
/// 65535 stands for the whole block.
fn parse_dirents(buf: &[u8], parent: u32, out: &mut Part) {
    let mut p = 0;
    while let (Some(ino), Some(rec)) = (u32_at(buf, p), u16_at(buf, p + 4)) {
        let rec = match rec {
            0 | 0xFFFF if buf.len() == 65536 => 65536,
            r => usize::from(r),
        };
        if rec < 8 || rec % 4 != 0 || p + rec > buf.len() {
            break;
        }
        let len = usize::from(buf[p + 6]);
        if ino != 0 && len != 0 && 8 + len <= rec {
            let name = &buf[p + 8..p + 8 + len];
            if name != b"." && name != b".." {
                out.names.push(Name { parent, ino, start: out.text.len(), len });
                out.text.extend_from_slice(name);
            }
        }
        p += rec;
    }
}

/// Parses an extent tree node (the 60 bytes inside an inode, or a whole block).
fn parse_extent_node(buf: &[u8], dir: u32, expect_depth: Option<u16>, out: &mut Vec<Pending>) {
    let (Some(magic), Some(entries), Some(depth)) = (u16_at(buf, 0), u16_at(buf, 2), u16_at(buf, 6)) else {
        return;
    };
    if magic != EXTENT_MAGIC || depth > 5 || expect_depth.is_some_and(|d| d != depth) {
        return;
    }
    for i in 0..usize::from(entries).min((buf.len() - 12) / 12) {
        let at = 12 + i * 12;
        if depth == 0 {
            let (Some(len), Some(hi), Some(lo)) =
                (u16_at(buf, at + 4), u16_at(buf, at + 6), u32_at(buf, at + 8))
            else {
                return;
            };
            // Lengths above 32768 mark preallocated extents with no data yet.
            if (1..=32768).contains(&len) {
                out.push(Pending::Data {
                    dir,
                    block: u64::from(hi) << 32 | u64::from(lo),
                    count: u32::from(len),
                });
            }
        } else {
            let (Some(lo), Some(hi)) = (u32_at(buf, at + 4), u16_at(buf, at + 8)) else { return };
            out.push(Pending::ExtentNode {
                dir,
                block: u64::from(hi) << 32 | u64::from(lo),
                depth: depth - 1,
            });
        }
    }
}

/// Finds the `system.data` attribute stored after the inode's fixed fields: the
/// overflow of an inline directory.
fn inline_data_xattr(inode: &[u8]) -> Option<&[u8]> {
    let extra = usize::from(u16_at(inode, 0x80)?);
    let area = inode.get(128 + extra..)?;
    if u32_at(area, 0)? != XATTR_MAGIC {
        return None;
    }
    let entries = &area[4..];
    let mut p = 0;
    // The list ends with four zero bytes.
    while u32_at(entries, p).is_some_and(|v| v != 0) {
        let name_len = usize::from(entries[p]);
        let (index, offset, size) =
            (entries[p + 1], usize::from(u16_at(entries, p + 2)?), u32_at(entries, p + 8)? as usize);
        let name = entries.get(p + 16..p + 16 + name_len)?;
        if index == 7 && name == b"data" {
            return entries.get(offset..offset.checked_add(size)?);
        }
        p += (16 + name_len).next_multiple_of(4);
    }
    None
}

fn parse_inode(inode: &[u8], ino: u32, out: &mut Part) {
    let (Some(mode), Some(links), Some(dtime)) = (u16_at(inode, 0), u16_at(inode, 0x1A), u32_at(inode, 0x14))
    else {
        return;
    };
    if mode == 0 || links == 0 || dtime != 0 {
        return; // free or deleted
    }
    let size = u64::from(u32_at(inode, 4).unwrap_or(0)) | u64::from(u32_at(inode, 0x6C).unwrap_or(0)) << 32;
    let secs = i64::from(u32_at(inode, 0x10).unwrap_or(0) as i32);
    // Larger inodes add two epoch bits and nanoseconds to each timestamp.
    let extra_size = usize::from(u16_at(inode, 0x80).unwrap_or(0));
    let extra = if extra_size >= 12 { u32_at(inode, 0x88).unwrap_or(0) } else { 0 };
    let mtime = unix_to_filetime(secs + (i64::from(extra & 3) << 32), extra >> 2);
    // Another timestamp: its seconds, and where its extra word is if the inode is large enough to have one.
    let time = |seconds_at: usize, extra_at: usize| {
        let secs = i64::from(u32_at(inode, seconds_at).unwrap_or(0) as i32);
        let word = if extra_size + 0x80 >= extra_at + 4 { u32_at(inode, extra_at).unwrap_or(0) } else { 0 };
        unix_to_filetime(secs + (i64::from(word & 3) << 32), word >> 2)
    };
    // The creation time only exists in large inodes; a zero there means it was never set.
    let created = if extra_size + 0x80 >= 0x98 && u32_at(inode, 0x90).is_some_and(|s| s != 0) {
        time(0x90, 0x94)
    } else {
        0
    };
    let stamps = Stamps { created, accessed: time(8, 0x8C), changed: time(0xC, 0x84), attrs: 0, recent: 0 };
    // Owner and group ids are split into low and high halves.
    let half = |i: usize| u32::from(u16_at(inode, i).unwrap_or(0));
    out.metas.push(Meta {
        ino,
        size,
        mtime,
        stamps,
        mode,
        uid: half(2) | half(0x78) << 16,
        gid: half(0x18) | half(0x7A) << 16,
    });
    if mode & S_IFMT != S_IFDIR {
        return;
    }
    let flags = u32_at(inode, 0x20).unwrap_or(0);
    let Some(i_block) = inode.get(0x28..0x28 + 60) else { return };
    if flags & INODE_FLAG_ENCRYPT != 0 {
        out.encrypted_dirs += 1;
    } else if flags & INODE_FLAG_INLINE_DATA != 0 {
        // The first four bytes are the parent's inode number, then entries.
        parse_dirents(&i_block[4..], ino, out);
        if let Some(more) = inline_data_xattr(inode) {
            parse_dirents(more, ino, out);
        }
    } else if flags & INODE_FLAG_EXTENTS != 0 {
        parse_extent_node(i_block, ino, None, &mut out.pending);
    } else {
        // ext2/ext3 mapping: twelve direct blocks, then single, double and triple indirect.
        for (i, b) in i_block.as_chunks::<4>().0.iter().map(|&c| u64::from(u32::from_le_bytes(c))).enumerate()
        {
            match (b, i) {
                (0, _) => {}
                (_, 0..12) => out.pending.push(Pending::Data { dir: ino, block: b, count: 1 }),
                _ => out.pending.push(Pending::Indirect { dir: ino, block: b, level: (i - 11) as u8 }),
            }
        }
    }
}

const JBD2_MAGIC: u32 = 0xC03B_3998;
const JBD2_DESCRIPTOR: u32 = 1;
const JBD2_COMMIT: u32 = 2;
const JBD2_SUPER_V1: u32 = 3;
const JBD2_SUPER_V2: u32 = 4;
const JBD2_REVOKE: u32 = 5;
const JBD2_INCOMPAT_REVOKE: u32 = 0x1;
const JBD2_INCOMPAT_64BIT: u32 = 0x2;
const JBD2_INCOMPAT_ASYNC_COMMIT: u32 = 0x4;
const JBD2_INCOMPAT_CSUM_V2: u32 = 0x8;
const JBD2_INCOMPAT_CSUM_V3: u32 = 0x10;
const JBD2_TAG_ESCAPE: u32 = 0x1;
const JBD2_TAG_SAME_UUID: u32 = 0x2;
const JBD2_TAG_LAST: u32 = 0x8;

/// Where a file's blocks are: `(first file block, first volume block, count)`, in file order.
type BlockMap = Vec<(u64, u64, u64)>;

fn map_extents<R: ReadAt + ?Sized>(
    src: &R,
    g: &Geometry,
    node: &[u8],
    depth: Option<u16>,
    seen: &mut HashSet<u64>,
    out: &mut BlockMap,
) -> io::Result<()> {
    let (magic, entries, level) =
        (u16_at(node, 0), u16_at(node, 2).unwrap_or(0), u16_at(node, 6).unwrap_or(0));
    if magic != Some(EXTENT_MAGIC) || level > 5 || depth.is_some_and(|d| d != level) {
        return Err(bad("journal extent tree is damaged"));
    }
    for i in 0..usize::from(entries).min((node.len() - 12) / 12) {
        let at = 12 + i * 12;
        if level == 0 {
            let len = u64::from(u16_at(node, at + 4).unwrap_or(0));
            let start = u64::from(u16_at(node, at + 6).unwrap_or(0)) << 32
                | u64::from(u32_at(node, at + 8).unwrap_or(0));
            if (1..=32768).contains(&len) {
                out.push((u64::from(u32_at(node, at).unwrap_or(0)), start, len));
            }
        } else {
            let child = u64::from(u16_at(node, at + 8).unwrap_or(0)) << 32
                | u64::from(u32_at(node, at + 4).unwrap_or(0));
            if child >= g.blocks || !seen.insert(child) {
                return Err(bad("journal extent tree is damaged"));
            }
            let mut buf = vec![0u8; g.block as usize];
            src.read_exact_at(&mut buf, child * g.block)?;
            map_extents(src, g, &buf, Some(level - 1), seen, out)?;
        }
    }
    Ok(())
}

/// ext3 mapping: `block` is data at level 0, else a block of pointers one level down.
/// `at` is the next file block number; a zero pointer is a hole of the size it would cover.
fn map_indirect<R: ReadAt + ?Sized>(
    src: &R,
    g: &Geometry,
    block: u64,
    level: u8,
    at: &mut u64,
    seen: &mut HashSet<u64>,
    out: &mut BlockMap,
) -> io::Result<()> {
    if block == 0 || block >= g.blocks {
        *at += (g.block / 4).pow(u32::from(level));
        return Ok(());
    }
    if level == 0 {
        out.push((*at, block, 1));
        *at += 1;
        return Ok(());
    }
    if !seen.insert(block) {
        return Err(bad("the journal has a block twice"));
    }
    let mut buf = vec![0u8; g.block as usize];
    src.read_exact_at(&mut buf, block * g.block)?;
    for ptr in buf.as_chunks::<4>().0.iter().map(|&c| u64::from(u32::from_le_bytes(c))) {
        map_indirect(src, g, ptr, level - 1, at, seen, out)?;
    }
    Ok(())
}

/// Maps the journal from the 60-byte block area of its inode. No block may be in it twice.
fn map_file<R: ReadAt + ?Sized>(src: &R, g: &Geometry, i_block: &[u8]) -> io::Result<BlockMap> {
    let (mut out, mut seen) = (Vec::new(), HashSet::new());
    if g.incompat & INCOMPAT_EXTENTS != 0 && u16_at(i_block, 0) == Some(EXTENT_MAGIC) {
        map_extents(src, g, i_block, None, &mut seen, &mut out)?;
    } else {
        let mut at = 0;
        for (i, ptr) in
            i_block.as_chunks::<4>().0.iter().map(|&c| u64::from(u32::from_le_bytes(c))).enumerate()
        {
            map_indirect(src, g, ptr, i.saturating_sub(11) as u8, &mut at, &mut seen, &mut out)?;
        }
    }
    out.sort_unstable_by_key(|&(_, block, _)| block);
    if out.windows(2).any(|w| w[0].1 + w[0].2 > w[1].1) {
        return Err(bad("the journal has a block twice"));
    }
    out.sort_unstable();
    Ok(out)
}

struct Transaction {
    id: u32,
    /// `(home block on the volume, journal block holding the copy, escaped, the checksum its tag gives)`.
    writes: Vec<(u64, u64, bool, u32)>,
    revokes: Vec<u64>,
}

/// The journal's checksum: CRC-32C as the kernel's `crc32c_le`, which neither inverts what it starts from nor what it
/// gives (the `crc32c` crate's `crc32c_append` does both).
fn jbd2_crc(seed: u32, data: &[u8]) -> u32 {
    !crc32c::crc32c_append(!seed, data)
}

/// Whether a descriptor or revoke block's last four bytes are the checksum of the block with them zeroed.
fn tail_checks(block: &[u8], seed: u32) -> bool {
    let Some(at) = block.len().checked_sub(4) else { return false };
    let mut whole = block.to_vec();
    whole[at..].fill(0);
    be32_at(block, at) == Some(jbd2_crc(seed, &whole))
}

/// What journal recovery would rewrite.
struct Recovery {
    /// Volume block -> byte offset of its newest committed copy in the journal, and whether that copy is escaped.
    copies: HashMap<u64, (u64, bool)>,
    /// Where the journal's superblock is, and its first 32 bytes: they say where the log begins, and the kernel changes
    /// them before it writes over any part of the log that it no longer needs.
    head: (u64, Vec<u8>),
}

fn journal_overlay<R: ReadAt + ?Sized>(src: &R, g: &Geometry, sb: &[u8]) -> io::Result<Recovery> {
    let unsupported = |msg: &'static str| io::Error::new(io::ErrorKind::Unsupported, msg);
    let external = u32_at(sb, 0xE4).unwrap_or(0) != 0;
    if g.compat & COMPAT_HAS_JOURNAL == 0 || u32_at(sb, 0xE0).unwrap_or(0) == 0 || external {
        return Err(unsupported("ext4: no internal journal to read"));
    }
    // mke2fs keeps a copy of the journal inode's block map in the superblock.
    if sb[0xFD] != 1 {
        return Err(unsupported("ext4: journal location is not in the superblock"));
    }
    let map = map_file(src, g, &sb[0x10C..0x10C + 60])?;
    let block = g.block as usize;
    let locate = |jblock: u64| {
        let i = map.partition_point(|e| e.0 <= jblock);
        let found = i.checked_sub(1).map(|i| map[i]).filter(|&(start, physical, count)| {
            jblock - start < count && physical + (jblock - start) < g.blocks
        });
        found
            .map(|(start, physical, _)| (physical + (jblock - start)) * g.block)
            .ok_or_else(|| bad("journal block is not mapped"))
    };
    let read = |jblock: u64| -> io::Result<Vec<u8>> {
        let mut buf = vec![0u8; block];
        src.read_exact_at(&mut buf, locate(jblock)?)?;
        Ok(buf)
    };

    let jsb = read(0)?;
    let b32 = |i: usize| be32_at(&jsb, i).unwrap_or(0);
    let kind = b32(4);
    if b32(0) != JBD2_MAGIC || !matches!(kind, JBD2_SUPER_V1 | JBD2_SUPER_V2) || b32(12) as usize != block {
        return Err(bad("journal superblock is damaged"));
    }
    let incompat = if kind == JBD2_SUPER_V2 { b32(40) } else { 0 };
    let known = JBD2_INCOMPAT_REVOKE
        | JBD2_INCOMPAT_64BIT
        | JBD2_INCOMPAT_ASYNC_COMMIT
        | JBD2_INCOMPAT_CSUM_V2
        | JBD2_INCOMPAT_CSUM_V3;
    if incompat & !known != 0 {
        // Notably fast commits, which record changes in a second format not parsed here.
        return Err(unsupported("ext4: journal uses features that are not supported"));
    }
    let (max_len, first, start) = (u64::from(b32(16)), u64::from(b32(20)), u64::from(b32(28)));
    let checksummed = incompat & (JBD2_INCOMPAT_CSUM_V2 | JBD2_INCOMPAT_CSUM_V3) != 0;
    // The seed of every checksum is the CRC of the journal's UUID; the superblock has its own over its 1024 bytes.
    let seed = jbd2_crc(u32::MAX, jsb.get(0x30..0x40).unwrap_or(&[]));
    if checksummed {
        if jsb.get(0x50) != Some(&4) {
            return Err(unsupported("ext4: journal checksum is of a kind that is not supported"));
        }
        let mut whole = jsb.get(..1024).unwrap_or(&[]).to_vec();
        if whole.len() == 1024 {
            whole[0xFC..0x100].fill(0);
        }
        if be32_at(&jsb, 0xFC) != Some(jbd2_crc(u32::MAX, &whole)) {
            return Err(bad("journal superblock checksum does not match"));
        }
    }
    let mut overlay: HashMap<u64, (u64, bool, u64, u32, u32)> = HashMap::new();
    let head = (locate(0)?, jsb.get(..32).unwrap_or(&[]).to_vec());
    if start == 0 {
        return Ok(Recovery { copies: HashMap::new(), head }); // nothing to recover
    }
    if first == 0 || first >= max_len || start >= max_len {
        return Err(bad("journal superblock is damaged"));
    }
    let wide = incompat & JBD2_INCOMPAT_64BIT != 0;
    let v3 = incompat & JBD2_INCOMPAT_CSUM_V3 != 0;
    let tag_len = if v3 {
        16
    } else if wide {
        12
    } else {
        8
    };
    let has_tail = incompat & (JBD2_INCOMPAT_CSUM_V2 | JBD2_INCOMPAT_CSUM_V3) != 0;
    let usable = block - if has_tail { 4 } else { 0 };
    let next = |pos: u64| if pos + 1 >= max_len { first } else { pos + 1 };

    // Pass 1: walk the log, keeping only transactions that end in a commit block.
    let mut committed: Vec<Transaction> = Vec::new();
    let mut current = Transaction { id: b32(24), writes: Vec::new(), revokes: Vec::new() };
    let mut pos = start;
    let mut budget = max_len;
    while budget > 0 {
        budget -= 1;
        let buf = read(pos)?;
        if be32_at(&buf, 0) != Some(JBD2_MAGIC) || be32_at(&buf, 8) != Some(current.id) {
            break; // end of the log
        }
        match be32_at(&buf, 4).unwrap_or(0) {
            JBD2_DESCRIPTOR => {
                if checksummed && !tail_checks(&buf, seed) {
                    return Err(bad("journal descriptor block checksum does not match"));
                }
                // Each tag names the home of one of the data blocks that follow, in order.
                let mut p = 12;
                while p + tag_len <= usable {
                    let high = if wide { u64::from(be32_at(&buf, p + 8).unwrap_or(0)) << 32 } else { 0 };
                    let home = u64::from(be32_at(&buf, p).unwrap_or(0)) | high;
                    // Older tags hold a 16-bit checksum and then 16 bits of flags.
                    let flags = be32_at(&buf, p + 4).unwrap_or(0) & if v3 { u32::MAX } else { 0xFFFF };
                    pos = next(pos);
                    budget = budget.saturating_sub(1);
                    // The tag's checksum: all of it in version 3, the low 16 bits of the data's in version 2.
                    let given = if v3 {
                        be32_at(&buf, p + 12).unwrap_or(0)
                    } else {
                        be32_at(&buf, p + 4).unwrap_or(0) >> 16
                    };
                    current.writes.push((home, pos, flags & JBD2_TAG_ESCAPE != 0, given));
                    p += tag_len + if flags & JBD2_TAG_SAME_UUID == 0 { 16 } else { 0 };
                    if flags & JBD2_TAG_LAST != 0 {
                        break;
                    }
                }
            }
            JBD2_REVOKE => {
                if checksummed && !tail_checks(&buf, seed) {
                    return Err(bad("journal revoke block checksum does not match"));
                }
                let used = (be32_at(&buf, 12).unwrap_or(0) as usize).min(usable);
                let step = if wide { 8 } else { 4 };
                let mut p = 16;
                while p + step <= used {
                    let high = if wide { u64::from(be32_at(&buf, p).unwrap_or(0)) << 32 } else { 0 };
                    current.revokes.push(high | u64::from(be32_at(&buf, p + step - 4).unwrap_or(0)));
                    p += step;
                }
            }
            JBD2_COMMIT => {
                if checksummed {
                    // The commit block's checksum is over the whole block with its own field zeroed. One that does not
                    // check is a transaction that was not finished: the log ends before it.
                    let mut whole = buf.clone();
                    if let Some(field) = whole.get_mut(16..20) {
                        field.fill(0);
                    }
                    if be32_at(&buf, 16) != Some(jbd2_crc(seed, &whole)) {
                        break;
                    }
                }
                let id = current.id.wrapping_add(1);
                let done = std::mem::replace(
                    &mut current,
                    Transaction { id, writes: Vec::new(), revokes: Vec::new() },
                );
                committed.push(done);
            }
            _ => break,
        }
        pos = next(pos);
    }

    // Pass 2: a revoke cancels copies of that block from its own and earlier transactions.
    let newer = |a: u32, b: u32| (a.wrapping_sub(b) as i32) > 0;
    let mut revoked: HashMap<u64, u32> = HashMap::new();
    for t in &committed {
        for &b in &t.revokes {
            let id = revoked.entry(b).or_insert(t.id);
            if newer(t.id, *id) {
                *id = t.id;
            }
        }
    }
    // Pass 3: later transactions win.
    for t in &committed {
        for &(home, jblock, escaped, given) in &t.writes {
            if home < g.blocks && revoked.get(&home).is_none_or(|&r| newer(t.id, r)) {
                overlay.insert(home, (locate(jblock)?, escaped, jblock, given, t.id));
            }
        }
    }
    // The copies that will be used are checked against their tags (an older copy that a newer one covers is not read).
    if checksummed {
        for &(_, _, jblock, given, id) in overlay.values() {
            let data = read(jblock)?;
            let sum = jbd2_crc(jbd2_crc(seed, &id.to_be_bytes()), &data);
            if (if v3 { sum } else { sum & 0xFFFF }) != given {
                return Err(bad("journal data block checksum does not match"));
            }
        }
    }
    let copies = overlay.into_iter().map(|(home, (at, escaped, ..))| (home, (at, escaped))).collect();
    Ok(Recovery { copies, head })
}

/// The copies up to this much are taken into memory, which leaves the kernel only a moment to write over them.
const COPIES_IN_MEMORY: u64 = 64 << 20;

/// The journal of a volume that may be in use: read again when it changed or did not check while it was being read. With
/// it, where to look afterwards for whether it is still the same, when its copies are read from the device as needed.
fn read_journal<R: ReadAt + ?Sized>(
    src: &R,
    g: &Geometry,
    sb: &[u8],
) -> io::Result<(HashMap<u64, Copy>, Option<Recovery>)> {
    let mut failed = bad("the journal changes too fast to be read");
    for _ in 0..5 {
        let found = match journal_overlay(src, g, sb) {
            Ok(found) => found,
            Err(e) if e.kind() == io::ErrorKind::InvalidData => {
                failed = e;
                continue;
            }
            Err(e) => return Err(e),
        };
        if found.copies.len() as u64 * g.block > COPIES_IN_MEMORY {
            let copies = found.copies.iter().map(|(&home, &(at, escaped))| (home, Copy::At(at, escaped)));
            return Ok((copies.collect(), Some(found)));
        }
        let mut copies = HashMap::with_capacity(found.copies.len());
        for (&home, &(at, escaped)) in &found.copies {
            let mut copy = vec![0u8; g.block as usize];
            src.read_exact_at(&mut copy, at)?;
            unescape(&mut copy, escaped);
            copies.insert(home, Copy::Held(copy));
        }
        if found.is_current(src)? {
            return Ok((copies, None));
        }
    }
    Err(failed)
}

impl Recovery {
    fn is_current<R: ReadAt + ?Sized>(&self, src: &R) -> io::Result<bool> {
        let mut now = vec![0u8; self.head.1.len()];
        src.read_exact_at(&mut now, self.head.0)?;
        Ok(now == self.head.1)
    }
}

/// A block that began with the journal's magic number is stored with it zeroed.
fn unescape(copy: &mut [u8], escaped: bool) {
    if escaped {
        copy[..4].copy_from_slice(&JBD2_MAGIC.to_be_bytes());
    }
}

enum Copy {
    Held(Vec<u8>),
    /// The byte offset in the journal, and whether the copy is escaped.
    At(u64, bool),
}

/// A volume with committed journal blocks laid over their home locations.
struct Overlay<'a, R: ?Sized> {
    src: &'a R,
    block: u64,
    journal: HashMap<u64, Copy>,
}

impl<R: ReadAt + ?Sized> ReadAt for Overlay<'_, R> {
    fn read_exact_at(&self, buf: &mut [u8], offset: u64) -> io::Result<()> {
        self.src.read_exact_at(buf, offset)?;
        if self.journal.is_empty() || buf.is_empty() {
            return Ok(());
        }
        let end = offset + buf.len() as u64;
        let mut read = vec![0u8; self.block as usize];
        for b in offset / self.block..=(end - 1) / self.block {
            let copy = match self.journal.get(&b) {
                None => continue,
                Some(Copy::Held(copy)) => copy,
                Some(&Copy::At(at, escaped)) => {
                    self.src.read_exact_at(&mut read, at)?;
                    unescape(&mut read, escaped);
                    &read
                }
            };
            let from = offset.max(b * self.block);
            let to = end.min((b + 1) * self.block);
            let within = (from - b * self.block) as usize..(to - b * self.block) as usize;
            buf[(from - offset) as usize..(to - offset) as usize].copy_from_slice(&copy[within]);
        }
        Ok(())
    }
}

/// Builds an index of an ext2/3/4 volume. `root_name` names entry 0, the root
/// directory (normally the mount point).
pub fn read_ext4<R: ReadAt + ?Sized>(src: &R, root_name: &[u8]) -> io::Result<(Index, Ext4Stats)> {
    let started = Instant::now();
    let mut sb = [0u8; 1024];
    src.read_exact_at(&mut sb, 1024)?;
    let g = parse_super(&sb)?;
    // As the kernel does: a block count past the end of the device is refused, so the work done for group descriptors
    // and inode tables follows the device's size and not what a crafted superblock claims.
    let mut last = vec![0u8; g.block as usize];
    if src.read_exact_at(&mut last, (g.blocks - 1).saturating_mul(g.block)).is_err() {
        return Err(bad("the block count is past the end of the device"));
    }
    let mut stats = Ext4Stats { groups: g.groups, ..Ext4Stats::default() };
    let (mut journal, mut used) = (HashMap::new(), None);
    if g.incompat & INCOMPAT_RECOVER != 0 {
        match read_journal(src, &g, &sb) {
            Ok(found) => (journal, used) = found,
            Err(_) => stats.journal_pending = true,
        }
    }
    stats.journal_blocks = journal.len() as u64;
    let overlaid = Overlay { src, block: g.block, journal };
    let index = index_volume(&overlaid, &g, root_name, &mut stats)?;
    if let Some(used) = used
        && !used.is_current(src)?
    {
        stats.journal_pending = true;
    }
    stats.entries = index.len() as u64;
    stats.elapsed = started.elapsed();
    Ok((index, stats))
}

fn index_volume<R: ReadAt + ?Sized>(
    src: &R,
    g: &Geometry,
    root_name: &[u8],
    stats: &mut Ext4Stats,
) -> io::Result<Index> {
    let block = g.block as usize;

    // Group descriptors: where each group's inode table is and how much of it is in use.
    let per_block = (g.block / g.desc_size as u64) as usize;
    let has_unused_count = g.ro_compat & (RO_COMPAT_GDT_CSUM | RO_COMPAT_METADATA_CSUM) != 0;
    let desc_blocks: Vec<u64> = (0..g.groups.div_ceil(per_block as u64)).collect();
    let tables: Vec<Vec<(u64, u64, u32)>> = desc_blocks
        .par_iter()
        .map(|&index| {
            let mut buf = vec![0u8; block];
            src.read_exact_at(&mut buf, g.descriptor_block(index) * g.block)?;
            let first = index * per_block as u64;
            let descriptors =
                buf.chunks_exact(g.desc_size).zip(first..g.groups.min(first + per_block as u64));
            Ok(descriptors
                .map(|(d, group)| {
                    let high =
                        if g.desc_size >= 64 { u64::from(u32_at(d, 0x28).unwrap_or(0)) << 32 } else { 0 };
                    let table = u64::from(u32_at(d, 8).unwrap_or(0)) | high;
                    let flags = u16_at(d, 0x12).unwrap_or(0);
                    let unused = if has_unused_count { u32::from(u16_at(d, 0x1C).unwrap_or(0)) } else { 0 };
                    let used = if has_unused_count && flags & BG_INODE_UNINIT != 0 {
                        0
                    } else {
                        g.inodes_per_group.saturating_sub(unused)
                    };
                    (group, table, used)
                })
                .filter(|&(_, table, used)| table != 0 && used != 0)
                .collect())
        })
        .collect::<io::Result<_>>()?;

    // Pass 1: inode tables. Each group's table is its own run of blocks; a descriptor whose table overlaps one taken
    // already is corrupt or crafted (many groups on one table would read it once per group), so that group is skipped
    // and the reads stay within the volume's size.
    let mut groups: Vec<(u64, u64, u32)> = tables.concat();
    groups.sort_by_key(|&(_, table, _)| table);
    let mut end = 0u64;
    groups.retain(|&(_, table, used)| {
        let free = table >= end;
        if free {
            end = table.saturating_add((u64::from(used) * g.inode_size as u64).div_ceil(g.block));
        } else {
            stats.overlapping_tables += 1;
        }
        free
    });
    groups.sort_unstable_by_key(|&(group, ..)| group);
    let mut inode_parts: Vec<Part> = groups
        .par_iter()
        .map(|&(group, table, used)| {
            let mut part = Part::default();
            let bytes = used as usize * g.inode_size;
            if table.saturating_add(bytes.div_ceil(block) as u64) > g.blocks {
                return Ok(part);
            }
            let mut buf = vec![0u8; bytes.min(PIECE)];
            for from in (0..bytes).step_by(PIECE) {
                buf.truncate(bytes - from);
                src.read_exact_at(&mut buf, table * g.block + from as u64)?;
                for (k, inode) in buf.chunks_exact(g.inode_size).enumerate() {
                    let ino = group as u32 * g.inodes_per_group + (from / g.inode_size + k) as u32 + 1;
                    if ino == ROOT_INODE || ino >= g.first_ino {
                        parse_inode(inode, ino, &mut part);
                    }
                }
            }
            Ok(part)
        })
        .collect::<io::Result<_>>()?;
    stats.encrypted_dirs = inode_parts.iter().map(|p| p.encrypted_dirs).sum();

    // Resolve extent tree nodes and indirect blocks down to runs of directory data.
    let mut pending: Vec<Pending> =
        inode_parts.iter_mut().flat_map(|p| std::mem::take(&mut p.pending)).collect();
    // They come to no more than the volume holds, which is checked as they are found: a block of pointers can name
    // thousands of blocks, all of them the same.
    let claimed = AtomicU64::new(0);
    let claim = |found: &[Pending]| {
        let count = |p: &Pending| if let Pending::Data { count, .. } = *p { u64::from(count) } else { 1 };
        let blocks = found.iter().map(count).sum();
        if claimed.fetch_add(blocks, Ordering::Relaxed).saturating_add(blocks) > g.blocks {
            return Err(bad("its directories have more blocks than the volume"));
        }
        Ok(())
    };
    claim(&pending)?;
    let mut seen: HashMap<u64, usize> = HashMap::new();
    let mut runs: Vec<(u32, u64, u32)> = Vec::new();
    while !pending.is_empty() {
        let (data, nodes): (Vec<Pending>, Vec<Pending>) =
            pending.into_iter().partition(|p| matches!(p, Pending::Data { .. }));
        for p in &nodes {
            if let Pending::ExtentNode { block, .. } | Pending::Indirect { block, .. } = *p {
                let times = seen.entry(block).or_insert(0);
                *times += 1;
                if *times > CLAIMS {
                    return Err(bad("directories share their blocks"));
                }
            }
        }
        runs.extend(data.iter().filter_map(|p| match *p {
            Pending::Data { dir, block, count } if block.saturating_add(u64::from(count)) <= g.blocks => {
                Some((dir, block, count))
            }
            _ => None,
        }));
        let next: Vec<Vec<Pending>> = nodes
            .par_iter()
            .map(|p| {
                let (dir, at) = match *p {
                    Pending::ExtentNode { dir, block, .. } | Pending::Indirect { dir, block, .. } => {
                        (dir, block)
                    }
                    Pending::Data { .. } => return Ok(Vec::new()),
                };
                let mut out = Vec::new();
                if at >= g.blocks {
                    return Ok(out);
                }
                let mut buf = vec![0u8; block];
                src.read_exact_at(&mut buf, at * g.block)?;
                match *p {
                    Pending::ExtentNode { depth, .. } => parse_extent_node(&buf, dir, Some(depth), &mut out),
                    Pending::Indirect { level, .. } => {
                        for b in buf
                            .as_chunks::<4>()
                            .0
                            .iter()
                            .map(|&c| u64::from(u32::from_le_bytes(c)))
                            .filter(|&b| b != 0)
                        {
                            out.push(if level <= 1 {
                                Pending::Data { dir, block: b, count: 1 }
                            } else {
                                Pending::Indirect { dir, block: b, level: level - 1 }
                            });
                        }
                    }
                    Pending::Data { .. } => {}
                }
                claim(&out)?;
                Ok(out)
            })
            .collect::<io::Result<_>>()?;
        pending = next.concat();
    }

    // Pass 2: directory blocks, in disk order.
    runs.par_sort_unstable_by_key(|r| r.1);
    let mut ends = [0u64; CLAIMS];
    for &(_, start, count) in &runs {
        let free = ends.iter_mut().find(|end| **end <= start);
        *free.ok_or_else(|| bad("directories share their blocks"))? = start + u64::from(count);
    }
    stats.dir_blocks = runs.iter().map(|r| u64::from(r.2)).sum();
    let piece = PIECE / block;
    let dir_parts: Vec<Part> = runs
        .par_chunks(64)
        .map(|chunk| {
            let mut part = Part::default();
            let mut buf = Vec::new();
            for &(dir, start, count) in chunk {
                for from in (0..count as usize).step_by(piece) {
                    buf.resize(piece.min(count as usize - from) * block, 0);
                    src.read_exact_at(&mut buf, (start + from as u64) * g.block)?;
                    for b in buf.chunks_exact(block) {
                        parse_dirents(b, dir, &mut part);
                    }
                }
            }
            Ok(part)
        })
        .collect::<io::Result<_>>()?;
    let mut parts = inode_parts;
    parts.extend(dir_parts);

    // Inodes come out of the tables already ordered by number.
    // Moved out of the parts, so that a volume of millions of files is not in memory twice.
    let mut metas: Vec<Meta> = Vec::with_capacity(parts.iter().map(|p| p.metas.len()).sum());
    for p in &mut parts {
        metas.append(&mut std::mem::take(&mut p.metas));
    }
    stats.inodes = metas.len() as u64;
    let mut names: Vec<(Name, u32)> = Vec::with_capacity(parts.iter().map(|p| p.names.len()).sum());
    for (k, p) in parts.iter_mut().enumerate() {
        names.extend(std::mem::take(&mut p.names).into_iter().map(|n| (n, k as u32)));
    }
    let text = |n: &Name, part: u32| &parts[part as usize].text[n.start..n.start + n.len];
    names.par_sort_unstable_by(|(a, pa), (b, pb)| (a.parent, text(a, *pa)).cmp(&(b.parent, text(b, *pb))));
    let find = |ino: u32| metas.binary_search_by_key(&ino, |m| m.ino).ok();

    // Breadth-first from the root directory, so every parent is added before its children.
    let root = find(ROOT_INODE)
        .filter(|&i| metas[i].mode & S_IFMT == S_IFDIR)
        .ok_or_else(|| bad("root directory is missing"))?;
    let mut b = IndexBuilder::with_capacity(
        names.len() + 1,
        names.iter().map(|(n, _)| n.len + 1).sum::<usize>() + root_name.len() + 1,
    );
    let push_err = |e: PushError| io::Error::other(format!("building index: {e}"));
    b.push_full(root_name, NO_PARENT, 0, metas[root].mtime, FLAG_DIR, metas[root].perm(), metas[root].stamps)
        .map_err(push_err)?;
    let mut visited = vec![false; metas.len()];
    visited[root] = true;
    let mut queue = VecDeque::from([(ROOT_INODE, 0u32)]);
    while let Some((dir, dir_id)) = queue.pop_front() {
        let from = names.partition_point(|(n, _)| n.parent < dir);
        for (n, part) in names[from..].iter().take_while(|(n, _)| n.parent == dir) {
            let Some(i) = find(n.ino) else { continue }; // entry points at a free inode
            let m = metas[i];
            let kind = m.mode & S_IFMT;
            let flags = if kind == S_IFDIR {
                FLAG_DIR
            } else if kind == S_IFLNK {
                FLAG_SYMLINK
            } else {
                0
            };
            let size = if kind == S_IFDIR { 0 } else { m.size };
            let id = match b.push_full(text(n, *part), dir_id, size, m.mtime, flags, m.perm(), m.stamps) {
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
    Ok(b.build())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn directory_entries() {
        let mut block = vec![0u8; 1024];
        let mut put = |at: usize, ino: u32, rec: u16, name: &[u8]| {
            block[at..at + 4].copy_from_slice(&ino.to_le_bytes());
            block[at + 4..at + 6].copy_from_slice(&rec.to_le_bytes());
            block[at + 6] = name.len() as u8;
            block[at + 8..at + 8 + name.len()].copy_from_slice(name);
        };
        put(0, 2, 12, b".");
        put(12, 2, 12, b"..");
        put(24, 12, 20, b"hello.txt");
        put(44, 0, 16, b"deleted"); // inode 0: unused slot
        put(60, 13, 964, b"last");
        let mut part = Part::default();
        parse_dirents(&block, 2, &mut part);
        let got: Vec<(u32, &[u8])> =
            part.names.iter().map(|n| (n.ino, &part.text[n.start..n.start + n.len])).collect();
        assert_eq!(got, [(12, &b"hello.txt"[..]), (13, b"last")]);

        // A record length that runs off the block ends parsing without a panic.
        block[64..66].copy_from_slice(&2000u16.to_le_bytes());
        let mut part = Part::default();
        parse_dirents(&block, 2, &mut part);
        assert_eq!(part.names.len(), 1);
    }

    #[test]
    fn backup_superblock_groups() {
        let mut sb = vec![0u8; 1024];
        sb[0x38..0x3A].copy_from_slice(&0xEF53u16.to_le_bytes());
        sb[4..8].copy_from_slice(&1_000_000u32.to_le_bytes());
        sb[0x18..0x1C].copy_from_slice(&2u32.to_le_bytes());
        sb[0x20..0x24].copy_from_slice(&32768u32.to_le_bytes());
        sb[0x28..0x2C].copy_from_slice(&8192u32.to_le_bytes());
        sb[0x4C..0x50].copy_from_slice(&1u32.to_le_bytes());
        sb[0x58..0x5A].copy_from_slice(&256u16.to_le_bytes());
        sb[0x64..0x68].copy_from_slice(&RO_COMPAT_SPARSE_SUPER.to_le_bytes());
        let g = parse_super(&sb).unwrap();
        assert_eq!((g.block, g.groups, g.desc_size), (4096, 31, 32));
        let with: Vec<u64> = (0..31).filter(|&n| g.has_super(n)).collect();
        assert_eq!(with, [0, 1, 3, 5, 7, 9, 25, 27]);
        assert_eq!(g.descriptor_block(0), 1);
        assert_eq!(Geometry { block: 1024, ..g }.descriptor_block(3), 5);
        sb[0x38] = 0;
        assert!(parse_super(&sb).is_err());
    }

    #[test]
    fn groups_sharing_one_inode_table_read_it_once() {
        // Found by fuzzing: 4,096 group descriptors that all name the same 1 MiB inode table made the reader read it
        // 4,096 times (4 GiB) from a 1.3 MiB image.
        struct Counted<'a>(&'a [u8], std::sync::atomic::AtomicU64);
        impl ReadAt for Counted<'_> {
            fn read_exact_at(&self, buf: &mut [u8], offset: u64) -> io::Result<()> {
                self.1.fetch_add(buf.len() as u64, std::sync::atomic::Ordering::Relaxed);
                self.0.read_exact_at(buf, offset)
            }
        }
        let groups = 4096u32;
        let mut img = vec![0u8; 1300 * 1024];
        let sb = &mut img[1024..2048];
        sb[0x38..0x3A].copy_from_slice(&0xEF53u16.to_le_bytes());
        sb[4..8].copy_from_slice(&(1 + 8 * groups).to_le_bytes());
        sb[0x14..0x18].copy_from_slice(&1u32.to_le_bytes());
        sb[0x20..0x24].copy_from_slice(&8u32.to_le_bytes());
        sb[0x28..0x2C].copy_from_slice(&8192u32.to_le_bytes());
        sb[0x4C..0x50].copy_from_slice(&1u32.to_le_bytes());
        sb[0x58..0x5A].copy_from_slice(&128u16.to_le_bytes());
        // The descriptors start at block 2, 32 bytes each; every one names the table at block 200.
        for k in 0..groups as usize {
            let at = 2048 + k * 32;
            img[at + 8..at + 12].copy_from_slice(&200u32.to_le_bytes());
        }
        let src = Counted(&img, Default::default());
        let sb: [u8; 1024] = img[1024..2048].try_into().unwrap();
        let g = parse_super(&sb).unwrap();
        assert_eq!(g.groups, u64::from(groups));
        let mut stats = Ext4Stats::default();
        let _ = index_volume(&src, &g, b"/", &mut stats);
        assert_eq!(stats.overlapping_tables, u64::from(groups) - 1);
        assert!(src.1.into_inner() < 2 << 20, "the shared table is read once");
        // The superblock claims 32 MiB on a 1.3 MiB device: refused before any descriptor is read.
        let err = read_ext4(&img[..], b"/").unwrap_err();
        assert!(err.to_string().contains("past the end of the device"), "{err}");
    }

    /// What is read of a volume that is zeros after its start: how many times, and the most at once.
    struct Watched {
        start: Vec<u8>,
        len: u64,
        reads: AtomicU64,
        largest: AtomicU64,
    }

    impl ReadAt for Watched {
        fn read_exact_at(&self, buf: &mut [u8], offset: u64) -> io::Result<()> {
            self.reads.fetch_add(1, Ordering::Relaxed);
            self.largest.fetch_max(buf.len() as u64, Ordering::Relaxed);
            if offset + buf.len() as u64 > self.len {
                return Err(io::ErrorKind::UnexpectedEof.into());
            }
            buf.fill(0);
            let from = (offset as usize).min(self.start.len());
            let to = (from + buf.len()).min(self.start.len());
            buf[..to - from].copy_from_slice(&self.start[from..to]);
            Ok(())
        }
    }

    /// Blocks of 1 KiB and one group, whose 128-byte inodes begin at block 5. Each inode in use is a folder with these 60
    /// bytes of mapping; the first is the top one.
    fn volume(blocks: u32, flags: u32, maps: &[Vec<u8>]) -> Watched {
        let mut img = vec![0u8; 256 * 1024];
        let sb = &mut img[1024..2048];
        sb[0x38..0x3A].copy_from_slice(&0xEF53u16.to_le_bytes());
        sb[4..8].copy_from_slice(&blocks.to_le_bytes());
        sb[0x14..0x18].copy_from_slice(&1u32.to_le_bytes());
        // With bigalloc a group is as large as the volume.
        sb[0x1C..0x20].copy_from_slice(&12u32.to_le_bytes());
        sb[0x64..0x68].copy_from_slice(&RO_COMPAT_BIGALLOC.to_le_bytes());
        sb[0x20..0x24].copy_from_slice(&blocks.to_le_bytes());
        sb[0x28..0x2C].copy_from_slice(&1024u32.to_le_bytes());
        img[2048 + 8] = 5;
        for (k, map) in maps.iter().enumerate() {
            let ino = if k == 0 { ROOT_INODE as usize } else { 10 + k };
            let inode = &mut img[5 * 1024 + (ino - 1) * 128..][..128];
            inode[..2].copy_from_slice(&(S_IFDIR | 0o755).to_le_bytes());
            inode[0x1A] = 2;
            inode[0x20..0x24].copy_from_slice(&flags.to_le_bytes());
            inode[0x28..0x28 + map.len()].copy_from_slice(map);
        }
        let len = u64::from(blocks) * 1024;
        Watched { start: img, len, reads: AtomicU64::new(0), largest: AtomicU64::new(0) }
    }

    fn extents(depth: u16, entries: &[(u32, u16, u32)]) -> Vec<u8> {
        let mut out: Vec<u8> = [EXTENT_MAGIC, entries.len() as u16, entries.len() as u16, depth, 0, 0]
            .iter()
            .flat_map(|n| n.to_le_bytes())
            .collect();
        for &(at, len, block) in entries {
            out.extend(at.to_le_bytes());
            // A leaf has the length and the block's high part, then its low part; a node the low part first.
            let words = if depth == 0 { [u32::from(len), block] } else { [block, 0] };
            out.extend(words.iter().flat_map(|n| n.to_le_bytes()));
        }
        out
    }

    #[test]
    fn directories_that_share_their_blocks_are_refused() {
        let map = extents(0, &[(0, 4, 200)]);
        let shared = |by| read_ext4(&volume(4096, INODE_FLAG_EXTENTS, &vec![map.clone(); by]), b"R");
        assert!(shared(CLAIMS).is_ok());
        let err = shared(CLAIMS + 1).unwrap_err();
        assert!(err.to_string().contains("share their blocks"), "{err}");
        // One large piece in a part of which others lie.
        let maps = [extents(0, &[(0, 100, 200)]), extents(0, &[(0, 1, 210)]), extents(0, &[(0, 1, 220)])];
        assert!(read_ext4(&volume(4096, INODE_FLAG_EXTENTS, &maps), b"R").is_ok());
        // Few times each, but more in all than there are.
        let map = extents(0, &[(0, 3000, 90), (3000, 3000, 90)]);
        let err = read_ext4(&volume(4096, INODE_FLAG_EXTENTS, &[map]), b"R").unwrap_err();
        assert!(err.to_string().contains("more blocks than the volume"), "{err}");
    }

    #[test]
    fn pointers_that_all_name_one_block_are_refused() {
        // Three levels of 256 pointers to block 200, which is 16 million times.
        let mut map = vec![0u8; 60];
        map[56] = 200;
        let mut src = volume(4096, 0, &[map]);
        src.start[200 * 1024..201 * 1024].as_chunks_mut::<4>().0.fill(200u32.to_le_bytes());
        assert!(read_ext4(&src, b"R").is_err());
        assert!(src.reads.into_inner() < 20);
        // Extent tree nodes, each of which names the next 80 times.
        let mut src = volume(4096, INODE_FLAG_EXTENTS, &[extents(5, &[(0, 0, 200)])]);
        for depth in 0..5u16 {
            let at = (204 - depth) as usize * 1024;
            let node = extents(depth, &vec![(0, 1, 205 - u32::from(depth)); 80]);
            src.start[at..at + node.len()].copy_from_slice(&node);
        }
        assert!(read_ext4(&src, b"R").is_err());
        assert!(src.reads.into_inner() < 20);
    }

    #[test]
    fn a_journal_that_has_a_block_twice_is_refused() {
        let sb = volume(4096, 0, &[]).start[1024..2048].to_vec();
        let g = Geometry { incompat: INCOMPAT_EXTENTS, ..parse_super(&sb).unwrap() };
        let mut src = volume(4096, 0, &[]);
        for depth in 0..5u16 {
            let at = (204 - depth) as usize * 1024;
            let node = extents(depth, &vec![(0, 0, 205 - u32::from(depth)); 80]);
            src.start[at..at + node.len()].copy_from_slice(&node);
        }
        assert!(map_file(&src, &g, &extents(5, &[(0, 0, 200)])).is_err());
        assert!(src.reads.load(Ordering::Relaxed) < 20);
        assert!(map_file(&src, &g, &extents(0, &[(0, 9, 100), (9, 9, 109)])).is_ok());
        assert!(map_file(&src, &g, &extents(0, &[(0, 9, 100), (9, 9, 108)])).is_err());
        // As ext3 has it: a block of pointers to itself.
        let mut map = vec![0u8; 60];
        map[56] = 210;
        src.start[210 * 1024..211 * 1024].as_chunks_mut::<4>().0.fill(210u32.to_le_bytes());
        src.reads.store(0, Ordering::Relaxed);
        assert!(map_file(&src, &Geometry { incompat: 0, ..g }, &map).is_err());
        assert!(src.reads.load(Ordering::Relaxed) < 20);
    }

    #[test]
    fn large_directories_and_inode_tables_are_read_in_pieces() {
        let src =
            volume(1 << 17, INODE_FLAG_EXTENTS, &[extents(0, &[(0, 32768, 300), (32768, 32768, 40000)])]);
        assert_eq!(read_ext4(&src, b"R").unwrap().1.dir_blocks, 65536);
        assert_eq!(src.largest.into_inner(), PIECE as u64);
        // Inodes of 64 KiB in blocks of that size: a table of 512 MiB.
        let mut src = volume(1 << 14, 0, &[]);
        let sb = &mut src.start[1024..2048];
        sb[0x14] = 0;
        sb[0x18] = 6;
        sb[0x4C] = 1;
        sb[0x58..0x5A].copy_from_slice(&0x8000u16.to_le_bytes());
        sb[0x28..0x2C].copy_from_slice(&(1u32 << 14).to_le_bytes());
        src.start[65536 + 8] = 5;
        src.len = 1 << 30;
        assert!(read_ext4(&src, b"R").unwrap_err().to_string().contains("root directory"));
        assert_eq!(src.largest.into_inner(), PIECE as u64);
    }

    #[test]
    fn garbage_is_an_error_not_a_panic() {
        let mut x = 0xD1B5_4A32_D192_ED03u64;
        for round in 0..200 {
            let mut img = vec![0u8; 128 * 1024];
            for b in img.iter_mut() {
                x ^= x << 13;
                x ^= x >> 7;
                x ^= x << 17;
                *b = x as u8;
            }
            if round % 4 != 0 {
                // A superblock that passes validation, over random tables.
                let sb = &mut img[1024..2048];
                sb[0x38..0x3A].copy_from_slice(&0xEF53u16.to_le_bytes());
                sb[4..8].copy_from_slice(&128u32.to_le_bytes());
                sb[0x14..0x18].copy_from_slice(&1u32.to_le_bytes());
                sb[0x18..0x1C].copy_from_slice(&0u32.to_le_bytes());
                sb[0x20..0x24].copy_from_slice(&8192u32.to_le_bytes());
                sb[0x28..0x2C].copy_from_slice(&64u32.to_le_bytes());
                sb[0x4C..0x50].copy_from_slice(&1u32.to_le_bytes());
                sb[0x58..0x5A].copy_from_slice(&[128, 0]);
                sb[0x60..0x64].copy_from_slice(&((round as u32 % 3) * 0x40).to_le_bytes());
                sb[0x64..0x68].copy_from_slice(&0u32.to_le_bytes());
            }
            let _ = read_ext4(&img[..], b"R");
        }
    }
}
