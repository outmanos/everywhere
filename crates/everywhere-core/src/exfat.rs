//! exFAT reader: builds an index from the directory entry sets, read straight from a block device or image.
//!
//! As strict as the FAT reader (`fat.rs`), and for the same reason: whatever is damaged is an error, and the volume is
//! then walked through the kernel. The input is untrusted: every offset is checked, each entry set's checksum must be
//! right, and no cluster is read as a directory twice.

use std::io;
use std::time::Instant;

use crate::fat::{FatOptions, FatStats, Table, full};
use crate::source::{ReadAt, u16_at, u32_at, u64_at, unix_to_filetime};
use crate::{FLAG_DIR, Index, IndexBuilder, NO_PARENT, PushError, Stamps};

const READONLY: u16 = 0x01;
const DIRECTORY: u16 = 0x10;

const FILE: u8 = 0x85;
const STREAM: u8 = 0xC0;
const NAME: u8 = 0xC1;
/// Set in the type of an entry that is in use, and in that of one that belongs to the entry before it.
const IN_USE: u8 = 0x80;
const SECONDARY: u8 = 0x40;
/// A stream whose clusters lie one after another, without entries in the table.
const NO_CHAIN: u8 = 0x02;

/// The most an exFAT directory holds.
const MAX_DIR_BYTES: u64 = 256 << 20;

fn bad(msg: &str) -> io::Error {
    io::Error::new(io::ErrorKind::InvalidData, format!("exFAT: {msg}"))
}

struct Geometry {
    cluster: u64,
    fat_start: u64,
    heap_start: u64,
    root_cluster: u32,
    end: u32,
}

fn parse_boot(b: &[u8; 512]) -> io::Result<Geometry> {
    if &b[3..11] != b"EXFAT   " || b[510..] != [0x55, 0xAA] {
        return Err(bad("not an exFAT volume"));
    }
    let u32_ = |i| u64::from(u32_at(b, i).unwrap_or(0));
    let (sector_bits, cluster_bits) = (u32::from(b[108]), u32::from(b[109]));
    if !(9..=12).contains(&sector_bits) || cluster_bits > 25 - sector_bits {
        return Err(bad("sector or cluster size is not valid"));
    }
    if b[110] != 1 {
        return Err(io::Error::new(io::ErrorKind::Unsupported, "exFAT: more than one table"));
    }
    let (sectors, clusters) = (u64_at(b, 72).unwrap_or(0), u32_(92));
    let (fat_start, fat_sectors, heap_start) = (u32_(80), u32_(84), u32_(88));
    let sane = fat_start > 0
        && fat_start + fat_sectors <= heap_start
        && (clusters + 2) * 4 <= fat_sectors << sector_bits
        && clusters <= 0xFFFF_FFF5
        && heap_start.checked_add(clusters << cluster_bits).is_some_and(|end| end <= sectors)
        && sectors <= 1 << (63 - sector_bits);
    if !sane {
        return Err(bad("the layout is not valid"));
    }
    Ok(Geometry {
        cluster: 1 << (sector_bits + cluster_bits),
        fat_start: fat_start << sector_bits,
        heap_start: heap_start << sector_bits,
        root_cluster: u32_(96) as u32,
        end: clusters as u32 + 2,
    })
}

/// A folder still to be read.
struct Folder {
    first: u32,
    id: u32,
    /// Its length; the top folder's is that of its chain.
    bytes: Option<u64>,
    chained: bool,
}

/// The entries of one directory, read a piece at a time: a cluster can be 32 MB, most of it unused.
struct Entries<'a, 'b, R: ?Sized> {
    src: &'b R,
    g: &'b Geometry,
    table: &'a mut Table<'b, R>,
    chained: bool,
    cluster: u32,
    /// How far into the cluster has been read.
    within: u64,
    /// What is left of the directory.
    left: u64,
    buf: Vec<u8>,
    at: usize,
}

impl<'a, 'b, R: ReadAt + ?Sized> Entries<'a, 'b, R> {
    const PIECE: u64 = 64 * 1024;

    fn new(
        src: &'b R,
        g: &'b Geometry,
        table: &'a mut Table<'b, R>,
        folder: &Folder,
        buf: Vec<u8>,
    ) -> io::Result<Self> {
        let left = folder.bytes.unwrap_or(MAX_DIR_BYTES);
        if left > MAX_DIR_BYTES || !left.is_multiple_of(32) {
            return Err(bad("a directory's length is not valid"));
        }
        let mut out = Self {
            src,
            g,
            table,
            chained: folder.chained,
            cluster: folder.first,
            within: 0,
            left,
            buf,
            at: 0,
        };
        out.buf.clear();
        if left > 0 {
            out.table.enter(out.cluster)?;
        }
        Ok(out)
    }

    /// The next entry; `None` at the end of the directory.
    fn next(&mut self) -> io::Result<Option<[u8; 32]>> {
        if self.at == self.buf.len() {
            if self.left == 0 {
                return Ok(None);
            }
            if self.within == self.g.cluster {
                let next = if self.chained { self.table.next(self.cluster)? } else { Some(self.cluster + 1) };
                let Some(next) = next else { return Ok(None) };
                self.table.enter(next)?;
                (self.cluster, self.within) = (next, 0);
            }
            let bytes = Self::PIECE.min(self.g.cluster - self.within).min(self.left);
            self.buf.resize(bytes as usize, 0);
            let start = self.g.heap_start + u64::from(self.cluster - 2) * self.g.cluster;
            self.src.read_exact_at(&mut self.buf, start + self.within)?;
            self.within += bytes;
            self.left -= bytes;
            self.at = 0;
        }
        let entry = self.buf[self.at..].first_chunk::<32>().copied();
        self.at += 32;
        entry.map(Some).ok_or_else(|| bad("a directory's length is not valid"))
    }
}

/// The checksum over an entry set, but for the two bytes that hold it.
fn set_checksum(set: &[[u8; 32]]) -> u16 {
    let bytes = set.as_flattened().iter().enumerate().filter(|(i, _)| !matches!(i, 2 | 3));
    bytes.fold(0, |sum: u16, (_, &b)| sum.rotate_right(1).wrapping_add(u16::from(b)))
}

/// Seconds since 1970 of a date, as the kernel works it out, impossible ones included.
fn unix_days(year: i64, month: i64, day: i64) -> i64 {
    let (year, month) = if month <= 2 { (year - 1, month + 10) } else { (year, month - 2) };
    year / 4 - year / 100 + year / 400 + 367 * month / 12 + day + year * 365 - 719_499
}

/// An exFAT time stamp as a FILETIME. `zone` is its offset from UTC in quarters of an hour when its top bit is set;
/// otherwise the time is local, and the mount options say of where.
fn exfat_time(stamp: u32, hundredths: u8, zone: u8, minutes_west: i32) -> i64 {
    let (date, time) = (i64::from(stamp >> 16), i64::from(stamp & 0xFFFF));
    let days = unix_days(1980 + (date >> 9), (date >> 5) & 0xF, date & 0x1F);
    let west = if zone & 0x80 != 0 {
        // Seven bits, signed.
        let quarters = i64::from(zone & 0x7F);
        -15 * if quarters >= 0x40 { quarters - 0x80 } else { quarters }
    } else {
        i64::from(minutes_west)
    };
    let secs = days * 86400
        + (time >> 11) * 3600
        + ((time >> 5) & 0x3F) * 60
        + (time & 0x1F) * 2
        + west * 60
        + i64::from(hundredths) / 100;
    unix_to_filetime(secs, u32::from(hundredths) % 100 * 10_000_000)
}

/// Indexes an exFAT volume. Entry 0 is the top folder, named `root_name`.
pub fn read_exfat<R: ReadAt + ?Sized>(
    src: &R,
    root_name: &[u8],
    opts: &FatOptions,
) -> io::Result<(Index, FatStats)> {
    let started = Instant::now();
    let mut boot = [0; 512];
    src.read_exact_at(&mut boot, 0)?;
    let g = parse_boot(&boot)?;
    let mut table = Table::new(src, g.fat_start, 32, true, g.end);
    let mut out = IndexBuilder::new();
    let (mtime, stamps) = opts.root_times;
    out.push_full(root_name, NO_PARENT, 0, mtime, FLAG_DIR, opts.dir_perm(false), stamps).map_err(full)?;

    let mut stats = FatStats { bits: 64, cluster_bytes: g.cluster, ..FatStats::default() };
    let (mut set, mut units, mut name, mut buf) = (Vec::new(), Vec::new(), Vec::new(), Vec::new());
    // One level of folders after another, each in the order it is on the disk.
    let mut level = vec![Folder { first: g.root_cluster, id: 0, bytes: None, chained: true }];
    while !level.is_empty() {
        level.sort_unstable_by_key(|folder| folder.first);
        let mut below = Vec::new();
        for folder in level {
            let mut entries = Entries::new(src, &g, &mut table, &folder, std::mem::take(&mut buf))?;
            stats.dirs += 1;
            while let Some(entry) = entries.next()? {
                if entry[0] == 0 {
                    break; // nothing is in use from here on
                }
                if entry[0] != FILE {
                    continue; // deleted, or the label, the bitmap and the like
                }
                set.clear();
                set.push(entry);
                for _ in 0..entry[1] {
                    let part = entries.next()?.filter(|e| e[0] & (IN_USE | SECONDARY) == IN_USE | SECONDARY);
                    set.push(part.ok_or_else(|| bad("an entry is cut short"))?);
                }
                // A fuzzer cannot make checksums, and nothing else depends on them.
                if u16_at(&entry, 2) != Some(set_checksum(&set)) && !cfg!(fuzzing) {
                    return Err(bad("an entry's checksum is wrong"));
                }
                let Some(stream) = set.get(1).filter(|e| e[0] == STREAM) else {
                    return Err(bad("an entry without its stream"));
                };
                units.clear();
                for part in set[2..].iter().take_while(|e| e[0] == NAME) {
                    units.extend(part[2..].as_chunks::<2>().0.iter().map(|&pair| u16::from_le_bytes(pair)));
                }
                let len = usize::from(stream[3]);
                if len > units.len() {
                    return Err(bad("a name is cut short"));
                }
                units.truncate(len);
                name.clear();
                opts.name(&units, &mut name)?;

                let stamp = |i| u32_at(&entry, i).unwrap_or(0);
                let mtime = exfat_time(stamp(12), entry[21], entry[23], opts.minutes_west);
                let stamps = Stamps {
                    created: exfat_time(stamp(8), entry[20], entry[22], opts.minutes_west),
                    accessed: exfat_time(stamp(16), 0, entry[24], opts.minutes_west),
                    changed: mtime, // exFAT has none; the kernel gives the last write
                    ..Stamps::default()
                };
                let attributes = u16_at(&entry, 4).unwrap_or(0);
                let readonly = attributes & READONLY != 0;
                let (first, bytes) = (u32_at(stream, 20).unwrap_or(0), u64_at(stream, 24).unwrap_or(0));
                let is_dir = attributes & DIRECTORY != 0;
                let (size, flags, perm) = if is_dir {
                    (0, FLAG_DIR, opts.dir_perm(readonly))
                } else {
                    (bytes, 0, opts.file_perm(readonly, false))
                };
                let id = match out.push_full(&name, folder.id, size, mtime, flags, perm, stamps) {
                    Err(PushError::BadName) => continue,
                    id => id.map_err(full)?,
                };
                if is_dir && bytes > 0 {
                    below.push(Folder { first, id, bytes: Some(bytes), chained: stream[1] & NO_CHAIN == 0 });
                }
            }
            buf = entries.buf;
        }
        level = below;
    }
    let index = out.build();
    stats.entries = index.len() as u64;
    stats.elapsed = started.elapsed();
    Ok((index, stats))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn time_zones_and_dates() {
        let secs = |filetime: i64| (filetime - unix_to_filetime(0, 0)) / 10_000_000;
        let stamp = |y: u32, m: u32, d: u32| ((y - 1980) << 9 | m << 5 | d) << 16;
        assert_eq!(
            secs(exfat_time(stamp(2026, 12, 22), 0, 0x80, -60)),
            1_797_897_600,
            "UTC, whatever the mount says"
        );
        assert_eq!(secs(exfat_time(stamp(2026, 12, 22), 0, 0, -60)), 1_797_894_000, "local time");
        assert_eq!(secs(exfat_time(stamp(2026, 12, 22), 0, 0x84, 0)), 1_797_894_000, "an hour east");
        assert_eq!(secs(exfat_time(stamp(2026, 12, 22), 0, 0xFC, 0)), 1_797_901_200, "an hour west");
        assert_eq!(secs(exfat_time(stamp(2024, 3, 1), 199, 0x80, 0)), 1_709_251_201);
        assert_eq!(unix_days(1970, 1, 1), 0);
    }
}
