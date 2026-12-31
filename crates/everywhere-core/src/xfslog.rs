//! The log of an XFS volume, read as an overlay over its blocks.
//!
//! A mounted XFS volume writes every change of its metadata to the log first; the blocks and inodes themselves can be
//! up to half a minute behind. This reads the transactions the log holds and gives, for a block or an inode, what they
//! change. Nothing is written: what the kernel does after a crash (`fs/xfs/xfs_log_recover.c`) is done in memory, for
//! the structures a listing needs. Operations left half done (the log's "intents") are not finished: they move data
//! blocks, not names or sizes.
//!
//! Version 5 volumes only: their blocks carry the sequence number of the last change written to them, which says
//! whether the log or the disk is newer while the volume is in use.
//!
//! The input is untrusted and every offset taken from it is bounds-checked. Anything not understood is an error, and
//! the caller reads the volume another way.

use std::collections::HashMap;
use std::io;

use crate::source::{ReadAt, be32_at, be64_at, u16_at, u32_at, u64_at};

/// The log's own unit, whatever the volume's block size.
const BB: usize = 512;
const REC_MAGIC: u32 = 0xFEED_BABE;
/// Blocks whose first words one record header keeps.
const HEADER_BLOCKS: usize = 64;
const MAX_RECORD: usize = 256 * 1024;
/// How far before the newest block the log can have holes: 8 buffers of 256 KiB are written at the same time. Doubled,
/// so that a whole record lies before them.
const UNSETTLED_BLOCKS: u64 = 2 * 8 * 512;
/// Changes kept at most, in bytes, those of transactions not finished yet among them. A log can hold up to 2 GB; reading
/// the folders is quicker then.
const MAX_KEPT: usize = if cfg!(test) { 1 << 20 } else { 256 << 20 };
/// What a transaction, a change or a part of one takes in memory beyond its bytes.
const KEPT_EACH: usize = 64;
/// Regions of one change, and changes of one transaction, at most.
const MAX_REGIONS: usize = 4096;

const OP_START: u8 = 0x01;
const OP_COMMIT: u8 = 0x02;
const OP_CONTINUE: u8 = 0x04;
const OP_WAS_CONT: u8 = 0x08;
const OP_END: u8 = 0x10;
const OP_UNMOUNT: u8 = 0x20;
const TRANS_MAGIC: u32 = 0x5452_414E;
const TRANS_HEADER: usize = 16;

/// The kinds of change (`XFS_LI_...`): extents freed, quotas, reverse maps, reference counts and so on lie between
/// these two and change nothing a listing shows.
const ITEM_FIRST: u16 = 0x1236;
const ITEM_LAST: u16 = 0x124F;
const ITEM_INODE: u16 = 0x123B;
const ITEM_BUFFER: u16 = 0x123C;

const BUF_INODES: u16 = 1 << 0;
const BUF_CANCEL: u16 = 1 << 1;
const BUF_CHUNK: usize = 128;
/// What a changed buffer holds (the top 5 bits of its flags), of those read here: unknown, B+tree blocks, inode
/// headers of a group, directory blocks, the superblock.
const BUF_KINDS: [u16; 6] = [0, 4, 7, 10, 11, 18];

const INODE_LOCAL: u32 = 0x02;
const INODE_EXTENTS: u32 = 0x04;
const INODE_BROOT: u32 = 0x08;
const BIGTIME: u64 = 1 << 3;
const NREXT64: u64 = 1 << 4;
/// Size of a version 3 inode without its forks.
pub(crate) const INODE_CORE: usize = 176;

fn bad(msg: &str) -> io::Error {
    io::Error::new(io::ErrorKind::InvalidData, format!("XFS log: {msg}"))
}

/// Where the log is and what it belongs to.
pub(crate) struct LogPlace {
    /// Byte offset on the volume.
    pub at: u64,
    /// Length in 512-byte blocks.
    pub blocks: u64,
    /// The volume's identifiers: its own and the one its metadata carries.
    pub uuids: [[u8; 16]; 2],
    pub block_size: usize,
    pub inode_size: usize,
}

/// Bytes the log puts at `at` within a volume block.
pub(crate) struct Patch {
    pub lsn: u64,
    pub at: usize,
    pub data: Box<[u8]>,
}

/// An inode as the log has it, in the byte order of the disk.
pub(crate) struct LogInode {
    pub lsn: u64,
    pub core: [u8; INODE_CORE],
    /// Its data fork, when a transaction in the log changed it.
    pub fork: Option<Box<[u8]>>,
}

#[derive(Default)]
pub(crate) struct Overlay {
    /// By byte offset on the volume divided by the block size, oldest change first.
    pub blocks: HashMap<u64, Vec<Patch>>,
    pub inodes: HashMap<u64, LogInode>,
    pub transactions: u64,
}

struct Record {
    lsn: u64,
    tail: u64,
    /// Where the next record starts, as `lsn`s count: cycle and block.
    next: u64,
    ops: u32,
    data: Vec<u8>,
}

struct Log<'a, R: ReadAt + ?Sized> {
    src: &'a R,
    place: &'a LogPlace,
}

/// One change of a transaction: its first region says what it is and how many more there are.
struct Item {
    total: usize,
    regions: Vec<Vec<u8>>,
}

#[derive(Default)]
struct Transaction {
    lsn: u64,
    header: Vec<u8>,
    items: Vec<Item>,
    /// What it takes in memory.
    bytes: usize,
}

enum Change {
    Buffer { at: u64, chunks: Vec<(usize, Vec<u8>)> },
    Inode { ino: u64, core: [u8; INODE_CORE], fork: Option<Vec<u8>> },
}

/// What is kept of the committed transactions, in the order they were committed.
#[derive(Default)]
struct Kept {
    /// Transaction number, its sequence number, the disk blocks it lies in (first, count), the change.
    changes: Vec<(u64, u64, (i64, u32), Change)>,
    /// The last transaction that gave up a buffer: what the log says of it before that is void.
    cancelled: HashMap<(i64, u32), u64>,
    transactions: u64,
    bytes: usize,
}

/// Reads the log and what it changes. An empty overlay is a log with nothing in it that the disk lacks.
pub(crate) fn read_log<R: ReadAt + ?Sized>(src: &R, place: &LogPlace) -> io::Result<Overlay> {
    if place.blocks < 16 || place.blocks > 1 << 23 {
        return Err(bad("its size is not valid"));
    }
    let log = Log { src, place };
    let (last, tail) = log.newest()?;
    let mut kept = Kept::default();
    let mut open: HashMap<u32, Transaction> = HashMap::new();
    let mut at = tail;
    loop {
        let rec = log.record(at)?.ok_or_else(|| bad("a record is missing"))?;
        replay(&rec, &mut open, &mut kept, place)?;
        if rec.lsn == last {
            break;
        }
        at = rec.next;
        if at > last {
            return Err(bad("its records do not meet"));
        }
    }
    Ok(kept.overlay(place.block_size))
}

impl<R: ReadAt + ?Sized> Log<'_, R> {
    /// Reads whole log blocks, going on at the start after the end.
    fn read(&self, block: u64, buf: &mut [u8]) -> io::Result<()> {
        let first = ((self.place.blocks - block) as usize * BB).min(buf.len());
        let (a, b) = buf.split_at_mut(first);
        self.src.read_exact_at(a, self.place.at + block * BB as u64)?;
        if b.is_empty() { Ok(()) } else { self.src.read_exact_at(b, self.place.at) }
    }

    /// How often the log had been filled when a block was written: its first word, or the second of a header.
    fn cycle(&self, block: u64) -> io::Result<u32> {
        let mut b = [0u8; 8];
        self.src.read_exact_at(&mut b, self.place.at + block * BB as u64)?;
        let word = |i| be32_at(&b, i).unwrap_or(0);
        Ok(if word(0) == REC_MAGIC { word(4) } else { word(0) })
    }

    fn after(&self, lsn: u64, blocks: u64) -> u64 {
        let (mut cycle, mut block) = (lsn >> 32, (lsn & 0xFFFF_FFFF) + blocks);
        if block >= self.place.blocks {
            block -= self.place.blocks;
            cycle += 1;
            // A cycle that looked like a header's mark is passed over.
            cycle += u64::from(cycle == u64::from(REC_MAGIC));
        }
        cycle << 32 | block
    }

    /// The whole record that starts at a cycle and block; `None` when there is none there, or a damaged one.
    fn record(&self, lsn: u64) -> io::Result<Option<Record>> {
        let block = lsn & 0xFFFF_FFFF;
        if block >= self.place.blocks {
            return Ok(None);
        }
        let mut head = vec![0u8; BB];
        self.read(block, &mut head)?;
        let word = |i| be32_at(&head, i).unwrap_or(0);
        let (len, size) = (word(12) as usize, word(320) as usize);
        let sane = word(0) == REC_MAGIC
            && be64_at(&head, 16) == Some(lsn)
            && u64::from(word(4)) == lsn >> 32
            && word(8) & 2 != 0 // version 2
            && word(300) == 1 // little-endian, which is what the items are read as
            && self.place.uuids.iter().any(|u| u[..] == head[304..320])
            && len > 0
            && len.is_multiple_of(4)
            && len <= MAX_RECORD
            && size <= MAX_RECORD;
        if !sane {
            return Ok(None);
        }
        let per_header = HEADER_BLOCKS * BB;
        let headers = size.div_ceil(per_header).max(1);
        let blocks = headers + len.div_ceil(BB);
        if blocks as u64 >= self.place.blocks {
            return Ok(None);
        }
        let mut data = vec![0u8; blocks * BB];
        self.read(block, &mut data)?;
        let more = data.split_off(headers * BB);
        let (heads, mut data) = (data, more);
        let stored = u32_at(&heads, 32).unwrap_or(0);
        // mkfs writes its one record without a checksum.
        if stored != 0 && !cfg!(fuzzing) {
            // The header's length depends on how the machine that wrote it aligns 8-byte numbers.
            let sum = |header: usize| {
                let mut crc = crc32c::crc32c(&heads[..32]);
                crc = crc32c::crc32c_append(crc, &[0; 4]);
                crc = crc32c::crc32c_append(crc, &heads[36..header]);
                for i in 1..len.div_ceil(per_header).min(headers) {
                    crc = crc32c::crc32c_append(crc, &heads[i * BB..i * BB + 4 + HEADER_BLOCKS * 4]);
                }
                crc32c::crc32c_append(crc, &data[..len])
            };
            if ![328, 324].iter().any(|&n| sum(n) == stored) {
                return Ok(None);
            }
        }
        // Each block's first word was replaced by the cycle; the headers have what was there.
        for (i, chunk) in data.as_chunks_mut::<BB>().0.iter_mut().enumerate() {
            let (header, k) = (i / HEADER_BLOCKS, i % HEADER_BLOCKS);
            let from = if header == 0 { 44 + k * 4 } else { header * BB + 4 + k * 4 };
            let Some(word) = heads.get(from..from + 4) else { return Ok(None) };
            chunk[..4].copy_from_slice(word);
        }
        data.truncate(len);
        let (tail, ops) = (be64_at(&heads, 24).unwrap_or(0), be32_at(&heads, 40).unwrap_or(0));
        Ok(Some(Record { lsn, tail, next: self.after(lsn, blocks as u64), ops, data }))
    }

    /// The newest whole record, and the oldest one that still matters.
    fn newest(&self) -> io::Result<(u64, u64)> {
        let blocks = self.place.blocks;
        // The newest block is the one before the first that has the cycle of the log's end.
        let last = self.cycle(blocks - 1)?;
        let mut head = blocks;
        if self.cycle(0)? != last {
            let mut before = 0;
            head = blocks - 1;
            while head - before > 1 {
                let middle = before.midpoint(head);
                if self.cycle(middle)? == last { head = middle } else { before = middle }
            }
        }
        // Writes that are under way can leave holes before it, so the records are followed from further back.
        let back = UNSETTLED_BLOCKS.min(blocks - 1);
        let start = (head + blocks - back) % blocks;
        let mut window = vec![0u8; back as usize * BB];
        self.read(start, &mut window)?;
        let mut best: Option<(u64, u64)> = None;
        let mut i = 0;
        while i < back {
            let header = &window[i as usize * BB..][..BB];
            let block = (start + i) % blocks;
            i += 1;
            let Some(lsn) = be64_at(header, 16) else { continue };
            if be32_at(header, 0) != Some(REC_MAGIC) || lsn & 0xFFFF_FFFF != block {
                continue;
            }
            let mut at = lsn;
            let mut passed = 0;
            while passed < blocks
                && let Some(rec) = self.record(at)?
            {
                if best.is_none_or(|(newest, _)| rec.lsn > newest) {
                    best = Some((rec.lsn, rec.tail));
                }
                passed += ((rec.next & 0xFFFF_FFFF) + blocks - (rec.lsn & 0xFFFF_FFFF)) % blocks;
                at = rec.next;
            }
            i = (i - 1 + passed).max(i);
        }
        let (newest, tail) = best.ok_or_else(|| bad("no whole record found"))?;
        let span = (newest >> 32).checked_sub(tail >> 32);
        let sane = match span {
            Some(0) => tail <= newest,
            Some(1 | 2) => tail & 0xFFFF_FFFF >= newest & 0xFFFF_FFFF,
            _ => false,
        };
        if !sane || tail & 0xFFFF_FFFF >= blocks {
            return Err(bad("its oldest record is not where it should be"));
        }
        Ok((newest, tail))
    }
}

/// Takes the operations of one record: pieces of transactions, which can go on in later records.
fn replay(
    rec: &Record,
    open: &mut HashMap<u32, Transaction>,
    kept: &mut Kept,
    place: &LogPlace,
) -> io::Result<()> {
    let mut rest = &rec.data[..];
    for _ in 0..rec.ops {
        let Some((op, after)) = rest.split_at_checked(12) else { break };
        let (id, len, flags) = (be32_at(op, 0).unwrap_or(0), be32_at(op, 4).unwrap_or(0) as usize, op[9]);
        if !matches!(op[8], 0x69 | 0x02 | 0xAA) {
            return Err(bad("an operation is of an unknown kind"));
        }
        let Some((data, after)) = after.split_at_checked(len) else {
            return Err(bad("an operation is longer than its record"));
        };
        rest = after;
        // Pieces of a transaction that began before the oldest record are on the disk already.
        let Some(trans) = open.get_mut(&id) else {
            if flags & OP_START != 0 {
                open.insert(id, Transaction { lsn: rec.lsn, bytes: KEPT_EACH, ..Transaction::default() });
                kept.take(KEPT_EACH)?;
            }
            continue;
        };
        trans.bytes += data.len() + KEPT_EACH;
        kept.take(data.len() + KEPT_EACH)?;
        let mut flags = flags & !OP_END;
        if flags & OP_WAS_CONT != 0 {
            flags &= !OP_CONTINUE;
        }
        match flags {
            0 | OP_CONTINUE => trans.add(data)?,
            OP_WAS_CONT => trans.go_on(data)?,
            OP_COMMIT => {
                if let Some(trans) = open.remove(&id) {
                    kept.commit(trans, place)?;
                }
            }
            OP_UNMOUNT => kept.bytes -= open.remove(&id).map_or(0, |trans| trans.bytes),
            _ => return Err(bad("an operation has unknown flags")),
        }
    }
    Ok(())
}

impl Transaction {
    /// The next region.
    fn add(&mut self, data: &[u8]) -> io::Result<()> {
        if data.is_empty() {
            return Ok(());
        }
        if self.header.is_empty() {
            if data.len() > TRANS_HEADER || data.len() >= 4 && u32_at(data, 0) != Some(TRANS_MAGIC) {
                return Err(bad("a transaction does not start with its header"));
            }
            self.header.extend_from_slice(data);
            return Ok(());
        }
        match self.items.last_mut().filter(|item| item.regions.len() < item.total) {
            Some(item) => item.regions.push(data.to_vec()),
            None => {
                let total = usize::from(u16_at(data, 2).unwrap_or(0));
                if total == 0 || total > MAX_REGIONS {
                    return Err(bad("a change has no valid number of parts"));
                }
                self.items.push(Item { total, regions: vec![data.to_vec()] });
            }
        }
        Ok(())
    }

    /// The rest of a region whose start was in the record before.
    fn go_on(&mut self, data: &[u8]) -> io::Result<()> {
        match self.items.last_mut().and_then(|item| item.regions.last_mut()) {
            Some(region) if region.len() + data.len() <= 16 << 20 => region.extend_from_slice(data),
            None if self.header.len() + data.len() <= TRANS_HEADER => self.header.extend_from_slice(data),
            _ => return Err(bad("a continued part does not fit")),
        }
        Ok(())
    }
}

impl Kept {
    fn take(&mut self, bytes: usize) -> io::Result<()> {
        self.bytes += bytes;
        if self.bytes > MAX_KEPT { Err(bad("it holds too many changes")) } else { Ok(()) }
    }

    fn commit(&mut self, trans: Transaction, place: &LogPlace) -> io::Result<()> {
        self.bytes -= trans.bytes;
        self.transactions += 1;
        let number = self.transactions;
        for item in trans.items {
            if item.regions.len() != item.total {
                return Err(bad("a change is not complete"));
            }
            let what = &item.regions[0];
            match u16_at(what, 0).unwrap_or(0) {
                ITEM_BUFFER => {
                    let flags = u16_at(what, 4).unwrap_or(0);
                    let blocks = u32::from(u16_at(what, 6).unwrap_or(0));
                    let first = u64_at(what, 8).ok_or_else(|| bad("a buffer change is too short"))? as i64;
                    if flags & BUF_CANCEL != 0 {
                        self.cancelled.insert((first, blocks), number);
                        self.take(KEPT_EACH)?;
                    } else if flags & BUF_INODES == 0 && BUF_KINDS.contains(&(flags >> 11)) {
                        // (Inode buffers are logged only for the list of deleted inodes that are still open.)
                        let chunks = buffer_chunks(what, &item.regions[1..], blocks)?;
                        let at = u64::try_from(first)
                            .ok()
                            .and_then(|b| b.checked_mul(BB as u64))
                            .ok_or_else(|| bad("a buffer lies outside the volume"))?;
                        self.take(chunks.iter().map(|(_, data)| data.len() + KEPT_EACH).sum())?;
                        self.changes.push((
                            number,
                            trans.lsn,
                            (first, blocks),
                            Change::Buffer { at, chunks },
                        ));
                    }
                }
                ITEM_INODE => {
                    let (blocks, change) = inode_change(&item.regions, place)?;
                    self.take(match &change {
                        Change::Inode { fork: Some(fork), .. } => 256 + fork.len(),
                        _ => 256,
                    })?;
                    self.changes.push((number, trans.lsn, blocks, change));
                }
                ITEM_FIRST..=ITEM_LAST => {}
                _ => return Err(bad("a change is of an unknown kind")),
            }
        }
        Ok(())
    }

    fn overlay(self, block_size: usize) -> Overlay {
        let mut out = Overlay { transactions: self.transactions, ..Overlay::default() };
        for (number, lsn, blocks, change) in self.changes {
            if self.cancelled.get(&blocks).is_some_and(|&cancelled| cancelled >= number) {
                continue;
            }
            match change {
                Change::Buffer { at, chunks } => {
                    for (offset, data) in chunks {
                        let mut at = at + offset as u64;
                        let mut data = &data[..];
                        while !data.is_empty() {
                            let within = (at % block_size as u64) as usize;
                            let (now, later) = data.split_at(data.len().min(block_size - within));
                            let patch = Patch { lsn, at: within, data: now.into() };
                            out.blocks.entry(at / block_size as u64).or_default().push(patch);
                            at += now.len() as u64;
                            data = later;
                        }
                    }
                }
                Change::Inode { ino, core, fork } => {
                    let fork = fork.map(Vec::into_boxed_slice);
                    let entry = out.inodes.entry(ino).or_insert(LogInode { lsn, core, fork: None });
                    (entry.lsn, entry.core) = (lsn, core);
                    if fork.is_some() {
                        entry.fork = fork;
                    }
                }
            }
        }
        out
    }
}

/// The parts of a buffer that a transaction wrote: a bit for every 128 bytes, and the bytes in runs.
fn buffer_chunks(what: &[u8], regions: &[Vec<u8>], blocks: u32) -> io::Result<Vec<(usize, Vec<u8>)>> {
    let words = u32_at(what, 16).unwrap_or(0) as usize;
    let map = what.get(20..).unwrap_or(&[]);
    if words > map.len() / 4 {
        return Err(bad("a buffer's map is too short"));
    }
    let set = |bit: usize| bit / 32 < words && u32_at(map, bit / 32 * 4).unwrap_or(0) >> (bit % 32) & 1 == 1;
    let mut out = Vec::new();
    let mut bit = 0;
    for region in regions {
        while bit < words * 32 && !set(bit) {
            bit += 1;
        }
        // A run can come in several regions, but a region never holds more than one run.
        let chunks = region.len() / BUF_CHUNK;
        let run = (bit..words * 32).take(chunks).take_while(|&b| set(b)).count();
        if chunks == 0 || !region.len().is_multiple_of(BUF_CHUNK) || chunks > run {
            return Err(bad("a buffer's parts do not match its map"));
        }
        if (bit + chunks) * BUF_CHUNK > blocks as usize * BB {
            return Err(bad("a buffer's parts are longer than it"));
        }
        out.push((bit * BUF_CHUNK, region.clone()));
        bit += chunks;
    }
    if (bit..words * 32).any(set) {
        return Err(bad("a buffer's parts are missing"));
    }
    Ok(out)
}

/// The disk blocks an inode's buffer lies in, and the change.
fn inode_change(regions: &[Vec<u8>], place: &LogPlace) -> io::Result<((i64, u32), Change)> {
    let what = &regions[0];
    if what.len() != 56 {
        return Err(bad("an inode change has an unknown form"));
    }
    let fields = u32_at(what, 4).unwrap_or(0);
    let ino = u64_at(what, 16).unwrap_or(0);
    let blocks = (u64_at(what, 40).unwrap_or(0) as i64, u32_at(what, 48).unwrap_or(0));
    let core = regions
        .get(1)
        .and_then(|r| r.get(..INODE_CORE))
        .and_then(|r| disk_core(r.try_into().ok()?))
        .ok_or_else(|| bad("an inode change has no valid inode"))?;
    let room = match core[82] {
        0 => place.inode_size.saturating_sub(INODE_CORE),
        off => usize::from(off) * 8,
    };
    let fork = match (fields & (INODE_LOCAL | INODE_EXTENTS | INODE_BROOT), regions.get(2)) {
        (0, _) => None,
        (INODE_BROOT, Some(root)) => {
            Some(disk_root(root, room).ok_or_else(|| bad("a block map's root is not valid"))?)
        }
        (INODE_LOCAL | INODE_EXTENTS, Some(data)) if data.len() <= room => Some(data.clone()),
        // Nothing left in the fork.
        (INODE_LOCAL | INODE_EXTENTS, None) => Some(Vec::new()),
        _ => return Err(bad("an inode's data does not fit in it")),
    };
    Ok((blocks, Change::Inode { ino, core, fork }))
}

/// The log keeps inodes in the byte order of the machine, at the same places as on the disk.
fn disk_core(log: &[u8; INODE_CORE]) -> Option<[u8; INODE_CORE]> {
    let mut out = *log;
    let mut swap = |at: usize, len: usize| out[at..at + len].reverse();
    if u16_at(log, 0) != Some(0x494E) || log[4] != 3 {
        return None;
    }
    let flags2 = u64_at(log, 120)?;
    for at in [0, 2, 20, 22, 80, 88, 90] {
        swap(at, 2);
    }
    for at in [8, 12, 16, 72, 76, 84, 92, 96, 128] {
        swap(at, 4);
    }
    for at in [56, 64, 104, 112, 120, 152] {
        swap(at, 8);
    }
    if flags2 & NREXT64 != 0 {
        swap(24, 8);
    }
    for at in [32, 40, 48, 144] {
        if flags2 & BIGTIME != 0 {
            swap(at, 8);
        } else {
            swap(at, 4); // seconds, then nanoseconds
            swap(at + 4, 4);
        }
    }
    Some(out)
}

/// The root of a large directory's block map: logged as a block of the tree, kept in the inode without most of the
/// header, with the keys and pointers apart by what the room allows.
fn disk_root(root: &[u8], room: usize) -> Option<Vec<u8>> {
    const HEADER: usize = 72;
    let logged = root.len().checked_sub(HEADER)? / 16;
    let most = room.checked_sub(4)? / 16;
    let recs = usize::from(u16::from_be_bytes(root[6..8].try_into().ok()?));
    if recs == 0 || recs > logged || recs > most {
        return None;
    }
    let mut out = vec![0u8; room];
    out[..4].copy_from_slice(&root[4..8]);
    out[4..4 + recs * 8].copy_from_slice(&root[HEADER..HEADER + recs * 8]);
    let (from, to) = (HEADER + logged * 8, 4 + most * 8);
    out[to..to + recs * 8].copy_from_slice(&root[from..from + recs * 8]);
    Some(out)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn op(id: u32, flags: u8, data: &[u8]) -> Vec<u8> {
        let mut out = id.to_be_bytes().to_vec();
        out.extend((data.len() as u32).to_be_bytes());
        out.extend([0x69, flags, 0, 0]);
        out.extend(data);
        out
    }

    fn header() -> Vec<u8> {
        let mut out = TRANS_MAGIC.to_le_bytes().to_vec();
        out.resize(TRANS_HEADER, 0);
        out
    }

    /// A change of a directory block at 512-byte block 64: which 128-byte parts of it, by bits.
    fn buffer(flags: u16, map: u32, parts: u16) -> Vec<u8> {
        let mut out = Vec::new();
        for n in [ITEM_BUFFER, 1 + parts, flags | 11 << 11, 8] {
            out.extend(n.to_le_bytes());
        }
        out.extend(64i64.to_le_bytes());
        out.extend(1u32.to_le_bytes());
        out.extend(map.to_le_bytes());
        out
    }

    fn overlay(records: &[&[Vec<u8>]]) -> io::Result<Overlay> {
        let place = LogPlace { at: 0, blocks: 4096, uuids: [[0; 16]; 2], block_size: 4096, inode_size: 512 };
        let (mut open, mut kept) = (HashMap::new(), Kept::default());
        for (i, ops) in records.iter().enumerate() {
            let lsn = 1 << 32 | i as u64;
            let rec = Record { lsn, tail: lsn, next: lsn + 1, ops: ops.len() as u32, data: ops.concat() };
            replay(&rec, &mut open, &mut kept, &place)?;
        }
        Ok(kept.overlay(4096))
    }

    fn patches(overlay: &Overlay) -> Vec<(u64, usize, usize, u8)> {
        let found = overlay.blocks.get(&8).into_iter().flatten();
        found.map(|p| (p.lsn & 0xFFFF_FFFF, p.at, p.data.len(), p.data[0])).collect()
    }

    #[test]
    fn a_transaction_goes_on_in_the_next_record_and_counts_once_it_is_committed() {
        let first = [
            op(7, OP_START, &[]),
            op(7, 0, &header()),
            op(7, 0, &buffer(0, 0b1011, 2)),
            op(7, 0, &[1; 256]),
            op(7, OP_CONTINUE, &[2; 60]),
        ];
        let rest = op(7, OP_WAS_CONT | OP_END, &[2; 68]);
        let done = op(7, OP_COMMIT, &[]);
        assert!(patches(&overlay(&[&first, std::slice::from_ref(&rest)]).unwrap()).is_empty());
        // Another transaction, whose start is not in the log any more, lies between.
        let got = overlay(&[&first, &[op(9, 0, &[5; 40]), rest, op(9, OP_COMMIT, &[]), done]]).unwrap();
        assert_eq!(patches(&got), [(0, 0, 256, 1), (0, 384, 128, 2)]);
        assert_eq!(got.transactions, 1);
    }

    #[test]
    fn a_buffer_given_up_voids_what_was_logged_of_it_before() {
        let change = |id, byte| {
            [
                op(id, OP_START, &[]),
                op(id, 0, &header()),
                op(id, 0, &buffer(0, 1, 1)),
                op(id, 0, &[byte; 128]),
                op(id, OP_COMMIT, &[]),
            ]
        };
        let give_up = [
            op(3, OP_START, &[]),
            op(3, 0, &header()),
            op(3, 0, &buffer(BUF_CANCEL, 0, 0)),
            op(3, OP_COMMIT, &[]),
        ];
        assert_eq!(patches(&overlay(&[&change(1, 1), &change(2, 2)]).unwrap()).len(), 2);
        assert!(patches(&overlay(&[&change(1, 1), &give_up]).unwrap()).is_empty());
        let again = overlay(&[&change(1, 1), &give_up, &change(4, 4)]).unwrap();
        assert_eq!(patches(&again), [(2, 0, 128, 4)]);
    }

    #[test]
    fn what_does_not_fit_together_is_an_error() {
        let with = |what: Vec<u8>, data: &[u8]| {
            overlay(&[&[
                op(1, OP_START, &[]),
                op(1, 0, &header()),
                op(1, 0, &what),
                op(1, 0, data),
                op(1, OP_COMMIT, &[]),
            ]])
        };
        assert!(with(buffer(0, 0b11, 1), &[1; 256]).is_ok());
        assert!(with(buffer(0, 0b11, 1), &[1; 128]).is_err()); // a part is missing
        assert!(with(buffer(0, 0b01, 1), &[1; 256]).is_err()); // more than the map says
        assert!(with(buffer(0, 0b11, 2), &[1; 128]).is_err()); // a region is missing
        assert!(with(buffer(0, 1 << 31, 1), &[1; 128]).is_ok());
        let mut unknown = buffer(0, 1, 1);
        unknown[..2].copy_from_slice(&0x1300u16.to_le_bytes());
        assert!(with(unknown, &[1; 128]).is_err());
    }

    #[test]
    fn transactions_that_are_not_finished_count_too() {
        // Parts of one byte, each of which is kept in a place of its own; and transactions without anything.
        let mut parts = vec![op(1, OP_START, &[]), op(1, 0, &header()), op(1, 0, &buffer(0, 0, 4000))];
        parts.extend(vec![op(1, 0, &[1]); 3999]);
        assert!(overlay(&[&parts]).is_ok());
        let again: Vec<_> = (0..5).flat_map(|_| parts[2..].to_vec()).collect();
        assert!(overlay(&[&parts, &again]).is_err());
        let empty: Vec<_> = (0..20_000).map(|id| op(id, OP_START, &[])).collect();
        assert!(overlay(&[&empty]).is_err());
        // What was finished or given up does not count any more.
        let short: Vec<_> = (0..20_000)
            .flat_map(|id| {
                [op(id, OP_START, &[]), op(id, if id % 2 == 0 { OP_COMMIT } else { OP_UNMOUNT }, &[])]
            })
            .collect();
        assert!(overlay(&[&short]).is_ok());
    }

    #[test]
    fn a_buffer_in_many_parts_takes_no_time_by_the_square_of_its_map() {
        // A map of eight million parts, all of them changed, of which 4,000 are there.
        let mut what = buffer(0, 0, 4000);
        what[16..20].copy_from_slice(&(1u32 << 18).to_le_bytes());
        what.truncate(20);
        what.resize(20 + (4 << 18), 0xFF);
        let started = std::time::Instant::now();
        assert!(buffer_chunks(&what, &vec![vec![0; BUF_CHUNK]; 4000], 65535).is_err());
        assert!(started.elapsed().as_secs() < 5, "{:?}", started.elapsed());
    }

    #[test]
    fn a_block_maps_root_is_put_as_the_inode_has_it() {
        // Two entries, logged with room for three.
        let mut root = vec![0u8; 72 + 3 * 16];
        root[5] = 1;
        root[7] = 2;
        root[72..88].fill(0xA1);
        root[96..112].fill(0xB2);
        let got = disk_root(&root, 100).unwrap(); // room for six
        assert_eq!((&got[..4], got.len()), (&[0, 1, 0, 2][..], 100));
        assert_eq!((&got[4..20], &got[52..68]), (&[0xA1; 16][..], &[0xB2; 16][..]));
        assert!(disk_root(&root, 30).is_none());
        assert!(disk_root(&root[..80], 100).is_none());
    }
}
