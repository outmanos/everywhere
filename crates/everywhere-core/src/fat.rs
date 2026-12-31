//! FAT12, FAT16 and FAT32 reader: builds an index from the directory entries, read straight from a block device or
//! image. What it shares with exFAT (`exfat.rs`) is here too: the mount options and the table of clusters.
//!
//! FAT stores no owner, no permissions and no time zone. The kernel makes them up from the mount options, so they are
//! an input here (`FatOptions`), and they must be right: they decide who may see what.
//!
//! The reader is strict. Anything damaged or out of the ordinary is an error, and the volume is then walked through
//! the kernel, whose view is the one that counts. The input is untrusted: every offset is checked, and no cluster is
//! read as a directory twice, so neither a loop nor two folders sharing their contents cost more than the volume holds.

use std::collections::{HashMap, HashSet};
use std::io;
use std::time::{Duration, Instant};

use crate::source::{ReadAt, u16_at, u32_at, unix_to_filetime};
use crate::{FLAG_DIR, Index, IndexBuilder, NO_PARENT, Perm, PushError, Stamps};

#[derive(Debug, Clone, Copy, Default)]
pub struct FatStats {
    /// 12, 16 or 32; 64 for exFAT.
    pub bits: u32,
    pub cluster_bytes: u64,
    pub dirs: u64,
    pub entries: u64,
    pub elapsed: Duration,
}

/// Which names a mount shows as they are on the disk.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum Names {
    Utf8,
    /// UTF-8, but one 16-bit unit at a time (`iocharset=utf8` without `utf8`): nothing beyond U+FFFF.
    Utf8Units,
    /// Some other character set, of which only ASCII is known here.
    Ascii,
}

/// What a FAT or exFAT volume does not say itself: the kernel takes it from the mount options.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct FatOptions {
    pub uid: u32,
    pub gid: u32,
    pub fmask: u16,
    pub dmask: u16,
    /// Added to the local times on the disk to get UTC.
    pub minutes_west: i32,
    /// The times of the top folder, which has none on the disk: last write, and the others.
    pub root_times: (i64, Stamps),
    names: Names,
    /// `shortname=lower` and `shortname=win95`: names without a long form are shown in lower case, or as stored.
    lower: bool,
    as_stored: bool,
    /// `rodir`: the read-only attribute counts for folders too.
    rodir: bool,
    /// `showexec`: only .exe, .com and .bat are executable.
    showexec: bool,
}

impl Default for FatOptions {
    /// Open to everyone, times as they are on the disk: for images.
    fn default() -> Self {
        Self {
            uid: 0,
            gid: 0,
            fmask: 0,
            dmask: 0,
            minutes_west: 0,
            root_times: (0, Stamps::default()),
            names: Names::Utf8,
            lower: false,
            as_stored: false,
            rodir: false,
            showexec: false,
        }
    }
}

impl FatOptions {
    /// From the options the kernel lists for a `vfat` or `exfat` mount. An option this does not know is an error:
    /// it could change what is shown, or to whom. `kernel_minutes_west` is the kernel's own time zone
    /// (`everywhere_sys::kernel_minutes_west`), which FAT mounts without a time option use.
    pub fn from_mount(fstype: &str, options: &str, kernel_minutes_west: i32) -> Result<Self, String> {
        let exfat = fstype == "exfat";
        let mut out = Self {
            names: Names::Ascii,
            minutes_west: if exfat { 0 } else { kernel_minutes_west },
            ..Self::default()
        };
        let mut masks = 0;
        for option in options.split(',').filter(|o| !o.is_empty()) {
            let (key, value) = option.split_once('=').unwrap_or((option, ""));
            let unusable = || format!("mount option {option}");
            let octal = || u16::from_str_radix(value, 8).ok().filter(|m| *m <= 0o777).ok_or_else(unusable);
            match key {
                "uid" => out.uid = value.parse().map_err(|_| unusable())?,
                "gid" => out.gid = value.parse().map_err(|_| unusable())?,
                "fmask" => (out.fmask, masks) = (octal()?, masks + 1),
                "dmask" => (out.dmask, masks) = (octal()?, masks + 1),
                "iocharset" if value == "utf8" && exfat => out.names = Names::Utf8,
                "iocharset" if value == "utf8" && out.names == Names::Ascii => out.names = Names::Utf8Units,
                "utf8" => out.names = Names::Utf8,
                "shortname" => match value {
                    "mixed" | "winnt" => {}
                    "lower" => out.lower = true,
                    "win95" => out.as_stored = true,
                    _ => return Err(unusable()),
                },
                "rodir" => out.rodir = true,
                "showexec" => out.showexec = true,
                "tz" if value == "UTC" => out.minutes_west = 0,
                "time_offset" => {
                    let minutes: i32 = value.parse().map_err(|_| unusable())?;
                    if minutes.abs() > 24 * 60 {
                        return Err(unusable());
                    }
                    out.minutes_west = -minutes;
                }
                "sys_tz" => out.minutes_west = kernel_minutes_west,
                // These change neither what is shown nor to whom.
                "ro" | "rw" | "sync" | "dirsync" | "lazytime" | "iocharset" | "codepage" | "errors"
                | "allow_utime" | "discard" | "flush" | "quiet" | "usefree" | "check" | "nonumtail"
                | "sys_immutable" | "nfs" | "seclabel" => {}
                _ => return Err(unusable()),
            }
        }
        // Both are always listed; without them it is not known who may see what.
        if masks != 2 { Err("the mount options do not say the permissions".into()) } else { Ok(out) }
    }

    pub fn dir_perm(&self, readonly: bool) -> Perm {
        let write = if readonly && self.rodir { 0o222 } else { 0 };
        Perm { uid: self.uid, gid: self.gid, mode: 0o777 & !write & !self.dmask }
    }

    /// `program` is whether it is an .exe, .com or .bat file.
    pub(crate) fn file_perm(&self, readonly: bool, program: bool) -> Perm {
        let write = if readonly { 0o222 } else { 0 };
        let run = if self.showexec && !program { 0o111 } else { 0 };
        Perm { uid: self.uid, gid: self.gid, mode: 0o777 & !write & !run & !self.fmask }
    }

    /// Adds a name as the kernel shows it to `out`. An error when it cannot be told, or could not be opened.
    pub(crate) fn name(&self, units: &[u16], out: &mut Vec<u8>) -> io::Result<()> {
        let start = out.len();
        for c in char::decode_utf16(units.iter().copied()) {
            // The kernel leaves out half a surrogate pair.
            let Ok(c) = c else {
                if self.names == Names::Utf8 {
                    continue;
                }
                return Err(bad("a name is not valid text"));
            };
            let shown = match self.names {
                Names::Utf8 => true,
                Names::Utf8Units => (c as u32) < 0x10000,
                Names::Ascii => c.is_ascii(),
            };
            if !shown {
                return Err(io::Error::new(
                    io::ErrorKind::Unsupported,
                    "the mount shows names in another character set",
                ));
            }
            out.extend_from_slice(c.encode_utf8(&mut [0; 4]).as_bytes());
        }
        let name = &out[start..];
        // `.` and `..` end in a dot; a path to such a name leads elsewhere, or nowhere.
        if name.is_empty()
            || name.len() > 1024
            || name.ends_with(b".")
            || name.contains(&b'/')
            || name.contains(&0)
        {
            return Err(bad("a name that cannot be"));
        }
        Ok(())
    }
}

fn bad(msg: &str) -> io::Error {
    io::Error::new(io::ErrorKind::InvalidData, format!("FAT: {msg}"))
}

pub(crate) fn full(e: PushError) -> io::Error {
    io::Error::other(format!("building index: {e}"))
}

/// The table that says which cluster follows which, read a piece at a time: only directories are followed, and the
/// whole table of a large volume is over 100 MB.
pub(crate) struct Table<'a, R: ?Sized> {
    src: &'a R,
    start: u64,
    /// 12, 16 or 32; exFAT's entries (`wide`) use all 32 bits, FAT32's only 28.
    bits: u32,
    wide: bool,
    /// One past the last cluster.
    pub end: u32,
    pieces: HashMap<u64, Vec<u8>>,
    seen: HashSet<u32>,
}

impl<'a, R: ReadAt + ?Sized> Table<'a, R> {
    const PIECE: u64 = 64 * 1024;
    const PIECES: usize = 256;

    pub fn new(src: &'a R, start: u64, bits: u32, wide: bool, end: u32) -> Self {
        Self { src, start, bits, wide, end, pieces: HashMap::new(), seen: HashSet::new() }
    }

    fn byte(&mut self, at: u64) -> io::Result<u32> {
        let piece = at / Self::PIECE;
        if !self.pieces.contains_key(&piece) {
            if self.pieces.len() >= Self::PIECES {
                self.pieces.clear();
            }
            let size = (u64::from(self.end) * u64::from(self.bits)).div_ceil(8);
            let from = piece * Self::PIECE;
            let mut buf = vec![0; size.saturating_sub(from).min(Self::PIECE) as usize];
            self.src.read_exact_at(&mut buf, self.start + from)?;
            self.pieces.insert(piece, buf);
        }
        let byte = self.pieces[&piece].get((at % Self::PIECE) as usize);
        byte.map(|&b| u32::from(b)).ok_or_else(|| bad("a cluster outside the volume"))
    }

    /// Checks a cluster and notes that it is a directory's. Each may be so once.
    pub fn enter(&mut self, cluster: u32) -> io::Result<()> {
        if !(2..self.end).contains(&cluster) {
            return Err(bad("a cluster outside the volume"));
        }
        if !self.seen.insert(cluster) {
            return Err(bad("two directories share a cluster"));
        }
        Ok(())
    }

    /// The cluster after this one; `None` at the end of the chain.
    pub fn next(&mut self, cluster: u32) -> io::Result<Option<u32>> {
        let at = u64::from(cluster);
        let (value, last) = match self.bits {
            12 => {
                let at = at + at / 2;
                let pair = self.byte(at)? | self.byte(at + 1)? << 8;
                (if cluster & 1 == 1 { pair >> 4 } else { pair & 0xFFF }, 0xFF8)
            }
            16 => (self.byte(at * 2)? | self.byte(at * 2 + 1)? << 8, 0xFFF8),
            _ => {
                let mut value = 0;
                for i in 0..4 {
                    value |= self.byte(at * 4 + i)? << (8 * i);
                }
                if self.wide { (value, 0xFFFF_FFF8) } else { (value & 0x0FFF_FFFF, 0x0FFF_FFF8) }
            }
        };
        // Whether it is inside the volume is checked on entering it.
        Ok((value < last).then_some(value))
    }
}

struct Geometry {
    sector: u64,
    cluster: u64,
    fat_start: u64,
    /// FAT12 and FAT16 keep the top folder in a place of its own; 0 long on FAT32.
    root_start: u64,
    root_bytes: u64,
    data_start: u64,
    root_cluster: u32,
    bits: u32,
    end: u32,
}

fn parse_boot(b: &[u8; 512]) -> io::Result<Geometry> {
    let u16_ = |i| u64::from(u16_at(b, i).unwrap_or(0));
    let u32_ = |i| u64::from(u32_at(b, i).unwrap_or(0));
    let (sector, per_cluster, reserved, fats) = (u16_(11), u64::from(b[13]), u16_(14), u64::from(b[16]));
    let (root_entries, media) = (u16_(17), b[21]);
    let fat32 = u16_(22) == 0;
    let fat_sectors = if fat32 { u32_(36) } else { u16_(22) };
    let sectors = if u16_(19) != 0 { u16_(19) } else { u32_(32) };
    let sane = b[510..] == [0x55, 0xAA]
        && (512..=4096).contains(&sector)
        && sector.is_power_of_two()
        && per_cluster.is_power_of_two()
        && reserved > 0
        && fats > 0
        && fat_sectors > 0
        && (media == 0xF0 || media >= 0xF8)
        && (root_entries * 32).is_multiple_of(sector)
        && (root_entries == 0) == fat32;
    if !sane {
        return Err(bad("not a FAT volume"));
    }
    let root_start = reserved + fats * fat_sectors;
    let root_sectors = root_entries * 32 / sector;
    let data_start = root_start + root_sectors;
    let clusters =
        sectors.checked_sub(data_start).ok_or_else(|| bad("the volume is too small"))? / per_cluster;
    let bits: u32 = if fat32 {
        32
    } else if clusters > 0xFF4 {
        16
    } else {
        12
    };
    // The table may have room for more or fewer than there are.
    let in_table = fat_sectors * sector * 8 / u64::from(bits);
    let most = if bits == 32 { 0x0FFF_FFF7 } else { 0xFFF7 };
    let end = (clusters + 2).min(in_table).min(most) as u32;
    Ok(Geometry {
        sector,
        cluster: per_cluster * sector,
        fat_start: reserved * sector,
        root_start: root_start * sector,
        root_bytes: root_sectors * sector,
        data_start: data_start * sector,
        root_cluster: if fat32 { u32_(44) as u32 } else { 0 },
        bits,
        end,
    })
}

/// The most a FAT directory holds: 65,536 entries.
const MAX_DIR_BYTES: u64 = 65536 * 32;

const READONLY: u8 = 0x01;
const VOLUME: u8 = 0x08;
const DIRECTORY: u8 = 0x10;
const LONG_NAME: u8 = 0x0F;
const DELETED: u8 = 0xE5;

/// A FAT date and time of day as a FILETIME. Impossible dates come out as the kernel makes them: a zero date is
/// 1980-01-01.
fn fat_time(date: u16, time: u16, hundredths: u8, minutes_west: i32) -> i64 {
    const BEFORE_MONTH: [i64; 16] = [0, 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334, 0, 0, 0];
    /// Days from 1970 to 1980, and the year, counted from 1980, that is no leap year though divisible by four.
    const DAYS_TO_1980: i64 = 3652;
    const YEAR_2100: i64 = 120;
    let (date, time, hundredths) = (i64::from(date), i64::from(time), i64::from(hundredths));
    let (year, month, day) = (date >> 9, ((date >> 5) & 0xF).max(1), (date & 0x1F).max(1) - 1);
    let mut leap_days = (year + 3) / 4;
    if year > YEAR_2100 {
        leap_days -= 1;
    }
    if year & 3 == 0 && year != YEAR_2100 && month > 2 {
        leap_days += 1;
    }
    let days = year * 365 + leap_days + BEFORE_MONTH[month as usize] + day + DAYS_TO_1980;
    let secs = days * 86400
        + (time >> 11) * 3600
        + ((time >> 5) & 0x3F) * 60
        + (time & 0x1F) * 2
        + i64::from(minutes_west) * 60
        + hundredths / 100;
    unix_to_filetime(secs, (hundredths % 100) as u32 * 10_000_000)
}

/// The checksum a long name keeps of the short name it belongs to.
fn short_checksum(short: &[u8]) -> u8 {
    short.iter().fold(0u8, |sum, &c| sum.rotate_right(1).wrapping_add(c))
}

/// The 13 characters of a long name one entry holds.
fn long_part(slot: &[u8; 32]) -> impl Iterator<Item = u16> + '_ {
    [1..11, 14..26, 28..32]
        .into_iter()
        .flat_map(|range| slot[range].as_chunks::<2>().0.iter().map(|&pair| u16::from_le_bytes(pair)))
}

/// The long name that begins at `slots[at]`, and the place after it. It is used only when it is whole and belongs to
/// the short name there; otherwise `units` is left empty, and the reading goes on at that place.
fn long_name(slots: &[[u8; 32]], mut at: usize, units: &mut Vec<u16>) -> usize {
    'name: loop {
        units.clear();
        let first = &slots[at];
        let count = usize::from(first[0] & !0x40);
        if first[0] & 0x40 == 0 || !(1..=20).contains(&count) {
            return at + 1;
        }
        let checksum = first[13];
        units.resize(count * 13, 0);
        for left in (0..count).rev() {
            for (unit, value) in units[left * 13..].iter_mut().zip(long_part(&slots[at])) {
                *unit = value;
            }
            at += 1;
            let Some(slot) = slots.get(at) else {
                units.clear();
                return at;
            };
            if left == 0 {
                break;
            }
            if slot[11] != LONG_NAME {
                units.clear();
                return at;
            }
            if usize::from(slot[0] & !0x40) != left || slot[13] != checksum {
                continue 'name;
            }
        }
        let short = &slots[at];
        if short[0] != DELETED && short[11] == LONG_NAME {
            continue 'name;
        }
        if short_checksum(&short[..11]) != checksum {
            units.clear();
        }
        let len = units.iter().position(|&u| u == 0).unwrap_or(units.len());
        units.truncate(len);
        return at;
    }
}

/// The name of an entry that has only the 8.3 form.
fn short_name(slot: &[u8; 32], opts: &FatOptions, units: &mut Vec<u16>) -> io::Result<()> {
    /// Which parts are shown in lower case, set by Windows NT and Linux.
    const LOWER_BASE: u8 = 0x08;
    const LOWER_EXTENSION: u8 = 0x10;
    units.clear();
    for (part, flag) in [(&slot[..8], LOWER_BASE), (&slot[8..11], LOWER_EXTENSION)] {
        let part = part.split(|&c| c == 0).next().unwrap_or_default();
        let len = part.iter().rposition(|&c| c != b' ').map_or(0, |i| i + 1);
        if flag == LOWER_EXTENSION && len > 0 {
            units.push(u16::from(b'.'));
        }
        let lower = opts.lower || !opts.as_stored && slot[12] & flag != 0;
        for &c in &part[..len] {
            if !c.is_ascii() || c == 0x05 {
                // It is in the code page of the machine that wrote it.
                return Err(io::Error::new(io::ErrorKind::Unsupported, "a short name in a DOS code page"));
            }
            units.push(u16::from(if lower { c.to_ascii_lowercase() } else { c }));
        }
    }
    Ok(())
}

/// Indexes a FAT volume. Entry 0 is the top folder, named `root_name`.
pub fn read_fat<R: ReadAt + ?Sized>(
    src: &R,
    root_name: &[u8],
    opts: &FatOptions,
) -> io::Result<(Index, FatStats)> {
    let started = Instant::now();
    let mut boot = [0; 512];
    src.read_exact_at(&mut boot, 0)?;
    let g = parse_boot(&boot)?;
    let mut table = Table::new(src, g.fat_start, g.bits, false, g.end);
    let mut out = IndexBuilder::new();
    let (mtime, stamps) = opts.root_times;
    out.push_full(root_name, NO_PARENT, 0, mtime, FLAG_DIR, opts.dir_perm(false), stamps).map_err(full)?;

    let mut stats = FatStats { bits: g.bits, cluster_bytes: g.cluster, ..FatStats::default() };
    let (mut units, mut name, mut bytes) = (Vec::new(), Vec::new(), Vec::new());
    // One level of folders after another, each in the order it is on the disk.
    let mut level = vec![(g.root_cluster, 0u32)];
    while !level.is_empty() {
        level.sort_unstable();
        let mut below = Vec::new();
        for (cluster, id) in level {
            read_dir(src, &g, &mut table, cluster, id == 0, &mut bytes)?;
            stats.dirs += 1;
            let slots = bytes.as_chunks::<32>().0;
            let mut at = 0;
            while let Some(slot) = slots.get(at) {
                if slot[0] == DELETED || slot[11] != LONG_NAME && (slot[0] == 0 || slot[11] & VOLUME != 0) {
                    at += 1;
                    continue;
                }
                units.clear();
                if slot[11] == LONG_NAME {
                    at = long_name(slots, at, &mut units);
                    if units.is_empty() && slots.get(at).is_none_or(|s| s[11] == LONG_NAME) {
                        continue;
                    }
                }
                let slot = &slots[at];
                at += 1;
                if matches!(slot[0], DELETED | 0) || slot[11] & VOLUME != 0 {
                    continue;
                }
                if &slot[..11] == b".          " || &slot[..11] == b"..         " {
                    continue;
                }
                if units.is_empty() {
                    short_name(slot, opts, &mut units)?;
                }
                name.clear();
                opts.name(&units, &mut name)?;
                let field = |i| u16_at(slot, i).unwrap_or(0);
                let is_dir = slot[11] & DIRECTORY != 0;
                let readonly = slot[11] & READONLY != 0;
                let mtime = fat_time(field(24), field(22), 0, opts.minutes_west);
                let stamps = Stamps {
                    created: fat_time(field(16), field(14), slot[13], opts.minutes_west),
                    accessed: fat_time(field(18), 0, 0, opts.minutes_west),
                    changed: mtime, // FAT has none; the kernel gives the last write
                    ..Stamps::default()
                };
                let (size, flags, perm) = if is_dir {
                    (0, FLAG_DIR, opts.dir_perm(readonly))
                } else {
                    let program = matches!(&slot[8..11], b"EXE" | b"COM" | b"BAT");
                    (u64::from(u32_at(slot, 28).unwrap_or(0)), 0, opts.file_perm(readonly, program))
                };
                let child = match out.push_full(&name, id, size, mtime, flags, perm, stamps) {
                    Err(PushError::BadName) => continue,
                    child => child.map_err(full)?,
                };
                let high = if g.bits == 32 { u32::from(field(20)) << 16 } else { 0 };
                let first = high | u32::from(field(26));
                // A folder without a cluster is empty.
                if is_dir && first != 0 {
                    below.push((first, child));
                }
            }
        }
        level = below;
    }
    let index = out.build();
    stats.entries = index.len() as u64;
    stats.elapsed = started.elapsed();
    Ok((index, stats))
}

/// Reads a whole directory into `out`.
fn read_dir<R: ReadAt + ?Sized>(
    src: &R,
    g: &Geometry,
    table: &mut Table<R>,
    first: u32,
    is_root: bool,
    out: &mut Vec<u8>,
) -> io::Result<()> {
    out.clear();
    if is_root && g.bits != 32 {
        debug_assert!(g.root_bytes.is_multiple_of(g.sector));
        out.resize(g.root_bytes as usize, 0);
        return src.read_exact_at(out, g.root_start);
    }
    let mut next = Some(first);
    while let Some(start) = next {
        // As many as lie one after another are read at once.
        let mut last = start;
        table.enter(start)?;
        loop {
            next = table.next(last)?;
            let bytes = (u64::from(last - start) + 1) * g.cluster;
            if out.len() as u64 + bytes > MAX_DIR_BYTES.max(g.cluster) {
                return Err(bad("a directory is too large"));
            }
            if next != Some(last + 1) {
                break;
            }
            last += 1;
            table.enter(last)?;
        }
        let from = out.len();
        out.resize(from + ((last - start + 1) as usize) * g.cluster as usize, 0);
        src.read_exact_at(&mut out[from..], g.data_start + u64::from(start - 2) * g.cluster)?;
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    fn secs(filetime: i64) -> i64 {
        (filetime - unix_to_filetime(0, 0)) / 10_000_000
    }

    #[test]
    fn dates_come_out_as_the_kernel_makes_them() {
        let date = |y: u16, m: u16, d: u16| (y - 1980) << 9 | m << 5 | d;
        assert_eq!(secs(fat_time(0, 0, 0, 0)), 315_532_800, "a zero date is 1980-01-01");
        assert_eq!(secs(fat_time(date(2026, 12, 22), 0, 0, 0)), 1_797_897_600);
        assert_eq!(secs(fat_time(date(2024, 2, 29), 13 << 11 | 5 << 5 | 7, 0, 0)), 1_709_211_914);
        assert_eq!(secs(fat_time(date(2024, 3, 1), 0, 0, 0)), 1_709_251_200);
        // 2100 is no leap year.
        assert_eq!(
            secs(fat_time(date(2100, 3, 1), 0, 0, 0)) - secs(fat_time(date(2100, 2, 28), 0, 0, 0)),
            86400
        );
        assert_eq!(secs(fat_time(date(2107, 12, 31), 0, 0, 0)), 4_354_732_800);
        // Hundredths, and a zone one hour east.
        let t = fat_time(date(2024, 3, 1), 0, 150, -60);
        assert_eq!(t - unix_to_filetime(1_709_251_200, 0), (1 - 3600) * 10_000_000 + 5_000_000);
    }

    #[test]
    fn mount_options_decide_owners_modes_and_names() {
        let boot =
            "rw,fmask=0077,dmask=0077,codepage=437,iocharset=ascii,shortname=mixed,utf8,errors=remount-ro";
        let o = FatOptions::from_mount("vfat", boot, -60).unwrap();
        assert_eq!((o.names, o.minutes_west), (Names::Utf8, -60));
        assert_eq!(o.dir_perm(true), Perm { uid: 0, gid: 0, mode: 0o700 });
        // As the desktop mounts a stick.
        let stick = "rw,uid=1000,gid=984,fmask=0022,dmask=0022,codepage=437,iocharset=ascii,shortname=mixed,\
                     showexec,utf8,flush,errors=remount-ro";
        let o = FatOptions::from_mount("vfat", stick, 0).unwrap();
        assert_eq!(o.file_perm(false, false), Perm { uid: 1000, gid: 984, mode: 0o644 });
        assert_eq!(o.file_perm(true, true).mode, 0o555);
        let card = "ro,uid=1000,fmask=0133,dmask=0022,iocharset=utf8,errors=remount-ro,time_offset=120";
        let o = FatOptions::from_mount("exfat", card, -60).unwrap();
        assert_eq!((o.names, o.minutes_west, o.file_perm(false, false).mode), (Names::Utf8, -120, 0o644));
        assert_eq!(FatOptions::from_mount("exfat", "fmask=0,dmask=0", -60).unwrap().minutes_west, 0);
        assert_eq!(FatOptions::from_mount("exfat", "fmask=0,dmask=0,sys_tz", -60).unwrap().minutes_west, -60);
        for refused in
            ["rw", "rw,fmask=0", "fmask=9,dmask=0", "fmask=0,dmask=0,uni_xlate", "fmask=0,dmask=0,new"]
        {
            assert!(FatOptions::from_mount("vfat", refused, 0).is_err(), "{refused}");
        }
        // Without `utf8` the kernel shows other names than those on the disk.
        let o = FatOptions::from_mount("vfat", "fmask=0,dmask=0,iocharset=ascii", 0).unwrap();
        let mut out = Vec::new();
        assert!(o.name(&[0x61, 0x62], &mut out).is_ok() && out == b"ab");
        assert!(o.name(&[0xE9], &mut out).is_err());
        for name in [".", "..", "a/b", "a.", ""] {
            let units: Vec<u16> = name.encode_utf16().collect();
            assert!(FatOptions::default().name(&units, &mut Vec::new()).is_err(), "{name:?}");
        }
    }
}
