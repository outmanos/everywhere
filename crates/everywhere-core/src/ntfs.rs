//! NTFS reader: builds an index straight from the Master File Table, without
//! walking directories. Works on anything that can be read at an offset: a
//! volume handle on Windows, a block device or an image file on Linux.
//!
//! The input is untrusted. Every offset and length taken from the volume is
//! bounds-checked; a damaged or hostile volume yields an error or skipped
//! records, never a panic.

use std::collections::{HashMap, VecDeque};
use std::io;
use std::time::{Duration, Instant};

use rayon::prelude::*;

pub use crate::source::ReadAt;
use crate::source::{u16_at, u32_at, u64_at};
use crate::{FLAG_DIR, FLAG_SYMLINK, Index, IndexBuilder, NO_PARENT, Perm, PushError, Stamps};

#[derive(Debug, Clone, Default)]
pub struct NtfsStats {
    /// Slots in the MFT.
    pub records: u64,
    /// Records marked in use.
    pub in_use: u64,
    /// Records whose multi-sector fixup failed.
    pub bad_records: u64,
    /// Names whose parent chain does not reach the root directory.
    pub orphans: u64,
    /// The entries of a mounted volume that are reparse points, but for files Windows compressed: what they look like is
    /// for the kernel to say.
    pub reparse: Vec<u32>,
    /// Whether a file has extended attributes that can be an access control list.
    pub lists: bool,
    pub entries: u64,
    pub elapsed: Duration,
}

fn bad(msg: &str) -> io::Error {
    io::Error::new(io::ErrorKind::InvalidData, format!("NTFS: {msg}"))
}

const ATTR_STANDARD_INFORMATION: u32 = 0x10;
const ATTR_ATTRIBUTE_LIST: u32 = 0x20;
const ATTR_FILE_NAME: u32 = 0x30;
const ATTR_DATA: u32 = 0x80;
const ATTR_END: u32 = 0xFFFF_FFFF;
/// Low 48 bits of a file reference are the record number; the rest is a sequence number.
const REF_MASK: u64 = 0xFFFF_FFFF_FFFF;
const ROOT_RECORD: u32 = 5;
/// Records below this are the volume's own metadata files.
const FIRST_USER_RECORD: u32 = 24;
const FILE_ATTRIBUTE_REPARSE_POINT: u32 = 0x400;
const NAMESPACE_DOS: u8 = 2;
const ATTR_REPARSE_POINT: u32 = 0xC0;
const ATTR_EA: u32 = 0xE0;
const FILE_ATTRIBUTE_READONLY: u32 = 1;
/// Bytes of the MFT read and parsed per task.
const CHUNK: u64 = 4 << 20;
/// Windows allows 256 KiB.
const MAX_ATTRIBUTE_LIST: u64 = 1 << 20;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
struct Boot {
    cluster: u64,
    record: usize,
    mft_lcn: u64,
}

fn parse_boot(b: &[u8]) -> io::Result<Boot> {
    if b.len() < 512 || &b[3..11] != b"NTFS    " {
        return Err(bad("not an NTFS volume"));
    }
    let sector = u64::from(u16_at(b, 0x0B).unwrap_or(0));
    if !matches!(sector, 512 | 1024 | 2048 | 4096) {
        return Err(bad("unsupported sector size"));
    }
    // Sectors per cluster: a plain count, or for large clusters a negative power of two.
    let spc = match b[0x0D] {
        0 => return Err(bad("zero sectors per cluster")),
        v @ 1..=0x80 => u64::from(v),
        v => match 256 - u32::from(v) {
            shift @ 1..=12 => 1u64 << shift,
            _ => return Err(bad("unsupported cluster size")),
        },
    };
    let cluster = sector * spc;
    if !cluster.is_power_of_two() || cluster > 2 << 20 {
        return Err(bad("unsupported cluster size"));
    }
    // MFT record size: clusters if positive, else 2^-n bytes.
    let record = match b[0x40] as i8 {
        c @ 1..=127 => (c as u64).checked_mul(cluster),
        c @ -16..=-9 => Some(1u64 << -i32::from(c)),
        _ => None,
    };
    let record = record
        .filter(|r| (512..=65536).contains(r) && r % 512 == 0)
        .ok_or_else(|| bad("unsupported record size"))?;
    let mft_lcn = u64_at(b, 0x30).unwrap_or(0);
    Ok(Boot { cluster, record: record as usize, mft_lcn })
}

/// Undoes the multi-sector protection: the last two bytes of each 512-byte block were
/// replaced by a check value and the originals saved in the update sequence array.
fn apply_fixup(rec: &mut [u8]) -> bool {
    let (Some(off), Some(count)) = (u16_at(rec, 4), u16_at(rec, 6)) else { return false };
    let (off, count) = (off as usize, count as usize);
    if count < 2 || (count - 1) * 512 != rec.len() || off + count * 2 > rec.len() {
        return false;
    }
    let check = [rec[off], rec[off + 1]];
    for i in 0..count - 1 {
        let tail = (i + 1) * 512 - 2;
        if rec[tail..tail + 2] != check {
            return false;
        }
        let saved = [rec[off + 2 + 2 * i], rec[off + 3 + 2 * i]];
        rec[tail..tail + 2].copy_from_slice(&saved);
    }
    true
}

/// Iterates `(type, attribute bytes)` over a fixed-up FILE record.
struct Attrs<'a> {
    rec: &'a [u8],
    pos: usize,
}

impl<'a> Attrs<'a> {
    fn new(rec: &'a [u8]) -> Self {
        let used = u32_at(rec, 0x18).map_or(0, |u| u as usize).min(rec.len());
        Self { rec: &rec[..used], pos: u16_at(rec, 0x14).map_or(usize::MAX, usize::from) }
    }
}

impl<'a> Iterator for Attrs<'a> {
    type Item = (u32, &'a [u8]);

    fn next(&mut self) -> Option<Self::Item> {
        let ty = u32_at(self.rec, self.pos)?;
        if ty == ATTR_END {
            return None;
        }
        let len = u32_at(self.rec, self.pos + 4)? as usize;
        if len < 0x18 {
            return None;
        }
        let attr = self.rec.get(self.pos..self.pos.checked_add(len)?)?;
        self.pos += len;
        Some((ty, attr))
    }
}

fn is_non_resident(attr: &[u8]) -> bool {
    attr.get(8).is_some_and(|&f| f != 0)
}

fn is_unnamed(attr: &[u8]) -> bool {
    attr.get(9) == Some(&0)
}

fn resident_value(attr: &[u8]) -> Option<&[u8]> {
    if is_non_resident(attr) {
        return None;
    }
    let len = u32_at(attr, 0x10)? as usize;
    let off = u16_at(attr, 0x14)? as usize;
    attr.get(off..off.checked_add(len)?)
}

/// A contiguous piece of a non-resident attribute: `len` clusters of the file starting at
/// cluster `vcn` live at volume cluster `lcn`.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
struct Run {
    vcn: u64,
    lcn: u64,
    len: u64,
}

/// Decodes the mapping pairs of a non-resident attribute. Sparse runs are rejected:
/// the callers only read metadata that is never sparse.
fn decode_runs(attr: &[u8]) -> Option<Vec<Run>> {
    let mut vcn = u64_at(attr, 0x10)?;
    let mut p = u16_at(attr, 0x20)? as usize;
    let mut lcn: i64 = 0;
    let mut runs = Vec::new();
    loop {
        let head = *attr.get(p)?;
        if head == 0 {
            return Some(runs);
        }
        let (len_size, off_size) = ((head & 0x0F) as usize, (head >> 4) as usize);
        if len_size == 0 || len_size > 8 || off_size == 0 || off_size > 8 {
            return None;
        }
        let len_bytes = attr.get(p + 1..p + 1 + len_size)?;
        let off_bytes = attr.get(p + 1 + len_size..p + 1 + len_size + off_size)?;
        let mut len = [0u8; 8];
        len[..len_size].copy_from_slice(len_bytes);
        let len = u64::from_le_bytes(len);
        // The offset is a signed delta from the previous run's start.
        let mut delta = if off_bytes[off_size - 1] & 0x80 != 0 { [0xFFu8; 8] } else { [0u8; 8] };
        delta[..off_size].copy_from_slice(off_bytes);
        lcn = lcn.checked_add(i64::from_le_bytes(delta))?;
        if len == 0 || lcn < 0 {
            return None;
        }
        runs.push(Run { vcn, lcn: lcn as u64, len });
        vcn = vcn.checked_add(len)?;
        p += 1 + len_size + off_size;
    }
}

/// Reads `buf.len()` bytes at byte `offset` of a non-resident attribute described by `runs`.
fn read_mapped<R: ReadAt + ?Sized>(
    src: &R,
    runs: &[Run],
    cluster: u64,
    mut offset: u64,
    mut buf: &mut [u8],
) -> io::Result<()> {
    while !buf.is_empty() {
        let vcn = offset / cluster;
        let i = runs.partition_point(|r| r.vcn <= vcn);
        let run = i.checked_sub(1).map(|i| runs[i]).filter(|r| vcn - r.vcn < r.len);
        let run = run.ok_or_else(|| bad("read outside the mapped clusters"))?;
        let within = offset - run.vcn * cluster;
        let avail = run.len.checked_mul(cluster).ok_or_else(|| bad("run too long"))? - within;
        let take = (buf.len() as u64).min(avail) as usize;
        let disk = run.lcn.checked_mul(cluster).and_then(|b| b.checked_add(within));
        src.read_exact_at(&mut buf[..take], disk.ok_or_else(|| bad("cluster number out of range"))?)?;
        buf = &mut buf[take..];
        offset += take as u64;
    }
    Ok(())
}

/// Finds every extent of the MFT's own data and its size in bytes.
fn locate_mft<R: ReadAt + ?Sized>(src: &R, boot: &Boot) -> io::Result<(Vec<Run>, u64)> {
    let mut rec0 = vec![0u8; boot.record];
    let at = boot.mft_lcn.checked_mul(boot.cluster).ok_or_else(|| bad("MFT location out of range"))?;
    src.read_exact_at(&mut rec0, at)?;
    if &rec0[..4] != b"FILE" || !apply_fixup(&mut rec0) {
        return Err(bad("first MFT record is damaged"));
    }
    let mut runs = Vec::new();
    let mut size = None;
    let mut list: Option<Vec<u8>> = None;
    for (ty, attr) in Attrs::new(&rec0) {
        if ty == ATTR_DATA && is_unnamed(attr) && is_non_resident(attr) && u64_at(attr, 0x10) == Some(0) {
            runs = decode_runs(attr).ok_or_else(|| bad("MFT run list is damaged"))?;
            size = u64_at(attr, 0x30);
        } else if ty == ATTR_ATTRIBUTE_LIST {
            list = Some(match resident_value(attr) {
                Some(v) => v.to_vec(),
                None => {
                    let len = u64_at(attr, 0x30).filter(|&l| l <= MAX_ATTRIBUTE_LIST);
                    let len = len.ok_or_else(|| bad("MFT attribute list is too large"))?;
                    let list_runs = decode_runs(attr).ok_or_else(|| bad("MFT attribute list is damaged"))?;
                    let mut v = vec![0u8; (len.div_ceil(boot.cluster) * boot.cluster) as usize];
                    read_mapped(src, &list_runs, boot.cluster, 0, &mut v)?;
                    v.truncate(len as usize);
                    v
                }
            });
        }
    }
    let size = size.filter(|_| !runs.is_empty()).ok_or_else(|| bad("MFT has no data attribute"))?;

    // A fragmented MFT continues in extension records named by the attribute list. Each one
    // is read through the extents known so far, which NTFS guarantees is possible.
    if let Some(list) = list {
        let mut more: Vec<(u64, u64)> = Vec::new(); // (starting VCN, record number)
        let mut p = 0;
        while let (Some(ty), Some(len)) = (u32_at(&list, p), u16_at(&list, p + 4)) {
            if len < 0x1A {
                break;
            }
            if ty == ATTR_DATA
                && list.get(p + 6) == Some(&0)
                && let (Some(vcn), Some(r)) = (u64_at(&list, p + 8), u64_at(&list, p + 0x10))
                && vcn > 0
            {
                more.push((vcn, r & REF_MASK));
            }
            p += len as usize;
        }
        more.sort_unstable();
        more.dedup();
        for (vcn, number) in more {
            let mut rec = vec![0u8; boot.record];
            let offset =
                number.checked_mul(boot.record as u64).ok_or_else(|| bad("MFT extension out of range"))?;
            read_mapped(src, &runs, boot.cluster, offset, &mut rec)?;
            if &rec[..4] != b"FILE" || !apply_fixup(&mut rec) {
                return Err(bad("MFT extension record is damaged"));
            }
            let found = Attrs::new(&rec).find(|&(ty, a)| {
                ty == ATTR_DATA && is_unnamed(a) && is_non_resident(a) && u64_at(a, 0x10) == Some(vcn)
            });
            let (_, attr) = found.ok_or_else(|| bad("MFT extension has no data attribute"))?;
            let next = decode_runs(attr).ok_or_else(|| bad("MFT run list is damaged"))?;
            if runs.last().is_some_and(|l| l.vcn + l.len != vcn) {
                return Err(bad("MFT extents are not contiguous"));
            }
            if next.is_empty() {
                return Err(bad("MFT extension maps nothing"));
            }
            runs.extend(next);
        }
    }
    let mapped = runs.iter().try_fold(0u64, |a, r| a.checked_add(r.len.checked_mul(boot.cluster)?));
    if mapped.is_none_or(|m| m < size) {
        return Err(bad("MFT is larger than its extents"));
    }
    // No cluster is in it twice: a small volume could otherwise have an MFT of terabytes.
    let mut by_place: Vec<(u64, u64)> = runs.iter().map(|r| (r.lcn, r.len)).collect();
    by_place.sort_unstable();
    if by_place.windows(2).any(|w| w[0].0.saturating_add(w[0].1) > w[1].0) {
        return Err(bad("MFT has a cluster twice"));
    }
    Ok((runs, size))
}

/// Appends UTF-16LE text to `out` as WTF-8: valid text becomes UTF-8 and a lone
/// surrogate, which NTFS allows in names, keeps its three-byte form.
fn push_wtf8(utf16le: &[u8], out: &mut Vec<u8>) {
    let units = utf16le.as_chunks::<2>().0.iter().map(|&c| u16::from_le_bytes(c));
    for r in char::decode_utf16(units) {
        match r {
            Ok(c) => out.extend_from_slice(c.encode_utf8(&mut [0; 4]).as_bytes()),
            Err(e) => {
                let s = u32::from(e.unpaired_surrogate());
                out.extend_from_slice(&[
                    0xE0 | (s >> 12) as u8,
                    0x80 | (s >> 6 & 0x3F) as u8,
                    0x80 | (s & 0x3F) as u8,
                ]);
            }
        }
    }
}

const META_VALID: u8 = 1;
const META_DIR: u8 = 2;
const META_REPARSE: u8 = 4;
/// A reparse point Linux shows as a symbolic link, whatever it is in Windows.
const META_LINK: u8 = 8;
const META_READONLY: u8 = 16;
/// See `NtfsStats::reparse`.
const META_ASK: u8 = 32;

/// What a mounted NTFS volume shows that its records do not say: the kernel takes it from the mount options.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct NtfsOptions {
    uid: u32,
    gid: u32,
    fmask: u16,
    dmask: u16,
    /// Whether each mask is listed. `ntfs3` lists none when it uses that of the program that mounted.
    masks: (bool, bool),
    /// Whether the mount says who owns everything, over what the files say (the `ntfs` driver).
    owns: (bool, bool),
}

impl NtfsOptions {
    /// From the options the kernel lists for an `ntfs3` or `ntfs` mount. One this does not know is an error: it could
    /// change what is shown, or to whom.
    pub fn from_mount(fstype: &str, options: &str) -> Result<Self, String> {
        let mut out =
            Self { uid: 0, gid: 0, fmask: 0, dmask: 0, masks: (false, false), owns: (false, false) };
        let over = fstype == "ntfs";
        let mut utf8 = false;
        for option in options.split(',').filter(|o| !o.is_empty()) {
            let (key, value) = option.split_once('=').unwrap_or((option, ""));
            let unusable = || format!("mount option {option}");
            let octal = || u16::from_str_radix(value, 8).ok().filter(|m| *m <= 0o777).ok_or_else(unusable);
            match key {
                "uid" => (out.uid, out.owns.0) = (value.parse().map_err(|_| unusable())?, over),
                "gid" => (out.gid, out.owns.1) = (value.parse().map_err(|_| unusable())?, over),
                "umask" => (out.fmask, out.dmask, out.masks) = (octal()?, octal()?, (true, true)),
                "fmask" => (out.fmask, out.masks.0) = (octal()?, true),
                "dmask" => (out.dmask, out.masks.1) = (octal()?, true),
                "iocharset" | "nls" if value == "utf8" => utf8 = true,
                "symlink" if value == "wsl" => {}
                "native_symlink" if value == "raw" => {}
                // Linux 7.4 lists whether streams can be opened by a name with a colon; without, all is as before.
                "streams_interface" if value == "none" => {}
                // These change neither what is shown nor to whom.
                "ads" | "case_sensitive" => {}
                // A volume that Windows left in the middle of something, as when it hibernates, is mounted so, and what
                // its journal says may not be on the disk.
                "ro" | "force" => return Err(unusable()),
                "rw"
                | "sync"
                | "dirsync"
                | "lazytime"
                | "errors"
                | "discard"
                | "prealloc"
                | "sparse"
                | "acl"
                | "windows_names"
                | "mft_zone_multiplier"
                | "seclabel"
                | "delalloc" => {}
                _ => return Err(unusable()),
            }
        }
        if utf8 { Ok(out) } else { Err("the mount shows names in another character set".into()) }
    }

    fn perm(&self, meta: u8) -> Perm {
        let mask = if meta & META_DIR != 0 { self.dmask } else { self.fmask };
        let write = if meta & META_READONLY != 0 { 0o222 } else { 0 };
        Perm { uid: self.uid, gid: self.gid, mode: 0o777 & !mask & !write }
    }
}

/// What the kernel shows of a mounted volume, for what the volume and the mount options do not tell.
#[allow(missing_debug_implementations)] // it holds a function
pub struct Shown<'a> {
    pub options: NtfsOptions,
    pub root: Perm,
    /// Owner and mode of the entry at a path inside the volume, which begins with a slash.
    pub ask: &'a dyn Fn(&[u8]) -> Option<Perm>,
}

/// The owner and mode Linux keeps in a file's extended attributes, as the subsystem in Windows does.
///
/// Sets `others` for one that is not the system's, as an access control list is.
fn owner_in(mut list: &[u8], others: &mut bool) -> Option<Perm> {
    let (mut uid, mut gid, mut mode) = (None, None, None);
    loop {
        let (next, name_len, len) = (u32_at(list, 0)? as usize, usize::from(*list.get(5)?), u16_at(list, 6)?);
        let name = list.get(8..8 + name_len)?;
        let value = list.get(9 + name_len..9 + name_len + usize::from(len))?;
        let number = u32_at(value, 0).filter(|_| value.len() == 4);
        match name {
            b"$LXUID" => uid = number,
            b"$LXGID" => gid = number,
            b"$LXMOD" => mode = number,
            _ if !name.starts_with(b"$") => *others = true,
            _ => {}
        }
        match list.get(next..) {
            Some(rest) if next != 0 && !rest.is_empty() => list = rest,
            _ => break,
        }
    }
    Some(Perm { uid: uid?, gid: gid?, mode: (mode? & 0o7777) as u16 })
}

#[derive(Clone, Copy)]
struct NameRef {
    parent: u32,
    record: u32,
    start: u32,
    len: u32,
}

/// What one chunk of the MFT contributes.
#[derive(Default)]
struct Parsed {
    metas: Vec<(u32, i64, u8, Stamps)>,
    sizes: Vec<(u32, u64)>,
    names: Vec<NameRef>,
    text: Vec<u8>,
    /// Owners the files bring themselves.
    owners: Vec<(u32, Perm)>,
    other_attributes: bool,
    /// Extended attributes too long to be in the record, which can hold an owner.
    owners_elsewhere: bool,
    /// Reparse points by their base record, and whether they are links.
    reparse: Vec<(u32, bool)>,
    /// Those that Windows shows as ordinary files and folders, and whether they are files it compressed.
    disguised: Vec<(u32, bool)>,
    in_use: u64,
    bad: u64,
}

fn parse_record(rec: &[u8], number: u32, out: &mut Parsed) {
    let flags = u16_at(rec, 0x16).unwrap_or(0);
    if flags & 1 == 0 {
        return;
    }
    out.in_use += 1;
    // An extension record holds overflow attributes of its base record.
    // (The whole reference: that to the first record, the MFT's own, is only its sequence number.)
    let reference = u64_at(rec, 0x20).unwrap_or(0);
    let base = reference & REF_MASK;
    let Ok(owner) = u32::try_from(if reference == 0 { u64::from(number) } else { base }) else { return };
    let mut mtime = 0i64;
    let mut stamps = Stamps::default();
    let mut meta = META_VALID | if flags & 2 != 0 { META_DIR } else { 0 };
    for (ty, attr) in Attrs::new(rec) {
        match ty {
            ATTR_STANDARD_INFORMATION => {
                if let Some(v) = resident_value(attr) {
                    mtime = u64_at(v, 8).unwrap_or(0) as i64;
                    stamps = Stamps {
                        created: u64_at(v, 0).unwrap_or(0) as i64,
                        changed: u64_at(v, 0x10).unwrap_or(0) as i64,
                        accessed: u64_at(v, 0x18).unwrap_or(0) as i64,
                        attrs: u32_at(v, 0x20).unwrap_or(0),
                        recent: 0,
                    };
                    if u32_at(v, 0x20).unwrap_or(0) & FILE_ATTRIBUTE_REPARSE_POINT != 0 {
                        meta |= META_REPARSE;
                    }
                    if u32_at(v, 0x20).unwrap_or(0) & FILE_ATTRIBUTE_READONLY != 0 {
                        meta |= META_READONLY;
                    }
                }
            }
            ATTR_FILE_NAME => {
                let Some(v) = resident_value(attr) else { continue };
                let (Some(parent), Some(&chars), Some(&namespace)) = (u64_at(v, 0), v.get(0x40), v.get(0x41))
                else {
                    continue;
                };
                // A DOS-only name is the 8.3 alias of a Win32 name in the same record.
                let Some(name) = v.get(0x42..0x42 + usize::from(chars) * 2) else { continue };
                let Ok(parent) = u32::try_from(parent & REF_MASK) else { continue };
                if namespace == NAMESPACE_DOS || chars == 0 {
                    continue;
                }
                let start = out.text.len();
                push_wtf8(name, &mut out.text);
                if out.text[start..].contains(&0) {
                    out.text.truncate(start); // not a valid NTFS name
                    continue;
                }
                let len = (out.text.len() - start) as u32;
                out.names.push(NameRef { parent, record: owner, start: start as u32, len });
            }
            ATTR_REPARSE_POINT => {
                // A junction, a symbolic link, or another kind that stands for a name. The rest are files and folders whose
                // content is kept in some other way.
                const COMPRESSED: u32 = 0x8000_0017;
                let tag = resident_value(attr).and_then(|v| u32_at(v, 0));
                // OneDrive's and others' files that can be elsewhere; the digit left out says which kind.
                let cloud = tag.is_some_and(|tag| tag & 0xFFFF_0FFF == 0x9000_001A);
                if tag == Some(COMPRESSED) || cloud {
                    out.disguised.push((owner, !cloud));
                }
                if tag != Some(COMPRESSED) {
                    out.reparse.push((owner, tag.is_none_or(|tag| tag & 0x2000_0000 != 0)));
                }
            }
            ATTR_EA => match resident_value(attr) {
                Some(list) => {
                    out.owners.extend(owner_in(list, &mut out.other_attributes).map(|perm| (owner, perm)))
                }
                None => out.owners_elsewhere = true,
            },
            ATTR_DATA if is_unnamed(attr) => {
                if let Some(v) = resident_value(attr) {
                    out.sizes.push((owner, v.len() as u64));
                } else if u64_at(attr, 0x10) == Some(0) {
                    out.sizes.push((owner, u64_at(attr, 0x30).unwrap_or(0)));
                }
            }
            _ => {}
        }
    }
    if reference == 0 {
        out.metas.push((number, mtime, meta, stamps));
    }
}

/// The attributes as Windows reports them: the record's standard information lacks the
/// directory bit, and a file with no attributes at all is "normal".
fn with_kind(mut s: Stamps, is_dir: bool) -> Stamps {
    if is_dir {
        s.attrs |= 0x10;
    } else if s.attrs == 0 {
        s.attrs = 0x80;
    }
    s
}

/// Where what is known of each record is kept. The groups of records with none in use have no place: a sparse device can
/// say it has billions of them.
struct Places {
    /// For each group its number among those that have a place, from 1; 0 for the others.
    groups: Vec<u32>,
    /// How many places there are. Those of group 0 stay empty.
    len: usize,
}

impl Places {
    const GROUP: usize = 64;

    fn new(records: usize, used: impl Iterator<Item = u32>) -> Self {
        let mut groups = vec![0; records.div_ceil(Self::GROUP)];
        let mut last = 0;
        for record in used {
            let group = &mut groups[record as usize / Self::GROUP];
            if *group == 0 {
                last += 1;
                *group = last;
            }
        }
        Self { groups, len: (last as usize + 1) * Self::GROUP }
    }

    /// The place of `record`, if its group has one.
    fn of(&self, record: u32) -> Option<usize> {
        let record = record as usize;
        let group = *self.groups.get(record / Self::GROUP)? as usize;
        (group != 0).then_some(group * Self::GROUP + record % Self::GROUP)
    }
}

/// Builds an index of an NTFS volume. `root_name` names entry 0, the volume's root
/// directory (for example `C:` or a mount point).
pub fn read_ntfs<R: ReadAt + ?Sized>(src: &R, root_name: &[u8]) -> io::Result<(Index, NtfsStats)> {
    read(src, root_name, None, false)
}

/// Reads a table that is in use, and once more when it looks damaged. A few records damaged for good are left out, as
/// Windows cannot open them either (`NtfsStats::bad_records` says how many); an error when it is more than that.
#[cfg(any(windows, test))]
fn read_soundly(mut read: impl FnMut() -> io::Result<(Index, NtfsStats)>) -> io::Result<(Index, NtfsStats)> {
    const FEW: u64 = 100;
    // Files made, moved and deleted during the reading leave a few names without their folder.
    let whole = |s: &NtfsStats| s.orphans <= 1000 + s.entries / 1000;
    let first = read()?;
    if first.1.bad_records == 0 && whole(&first.1) {
        return Ok(first);
    }
    drop(first);
    let (index, stats) = read()?;
    if stats.bad_records <= FEW && whole(&stats) {
        return Ok((index, stats));
    }
    Err(bad(&format!("{} damaged records and {} names without a folder", stats.bad_records, stats.orphans)))
}

/// The same for a volume Windows has mounted, as its folders show it: the root is named as `walk` names it. `budget`: the
/// most bytes the index may take. Needs an administrator's rights.
#[cfg(windows)]
pub fn read_volume(
    root: &std::path::Path,
    options: &crate::WalkOptions,
    budget: u64,
) -> io::Result<(Index, NtfsStats)> {
    let name = root.to_string_lossy().replace('\\', "/");
    let (index, stats) = read_soundly(|| {
        // Opened each time: that has Windows write what it holds in memory.
        let src = crate::source::VolumeFile::open(root, options)?;
        read(&src, name.as_bytes(), None, true)
    })?;
    if index.index_bytes() > budget {
        return Err(io::Error::other("The index is too large. Choose a smaller indexed folder."));
    }
    Ok((index, stats))
}

/// The same for a volume Linux has mounted, as the kernel shows it.
pub fn read_mounted_ntfs<R: ReadAt + ?Sized>(
    src: &R,
    root_name: &[u8],
    shown: Shown<'_>,
) -> io::Result<(Index, NtfsStats)> {
    read(src, root_name, Some(shown), false)
}

/// Where a name is that leads to no root.
struct Lost;

/// The path inside the volume of a name; `None` for one in a folder of the file system's own, which is not shown.
fn path_of(
    name: &(NameRef, u32),
    names: &[(NameRef, u32)],
    parsed: &[Parsed],
) -> Result<Option<Vec<u8>>, Lost> {
    let mut parts = vec![name];
    let mut above = name.0.parent;
    while above != ROOT_RECORD {
        if above < FIRST_USER_RECORD {
            return Ok(None);
        }
        let folder = names.iter().find(|(nr, _)| nr.record == above).ok_or(Lost)?;
        above = folder.0.parent;
        parts.push(folder);
        if parts.len() > 64 {
            return Err(Lost);
        }
    }
    let mut path = Vec::new();
    for (nr, chunk) in parts.into_iter().rev() {
        let name = &parsed[*chunk as usize].text[nr.start as usize..(nr.start + nr.len) as usize];
        if name.contains(&b'/') || matches!(name, b"." | b"..") {
            return Err(Lost); // it would lead elsewhere
        }
        path.push(b'/');
        path.extend(name);
    }
    Ok(Some(path))
}

fn read<R: ReadAt + ?Sized>(
    src: &R,
    root_name: &[u8],
    mut mounted: Option<Shown<'_>>,
    live: bool, // Windows has it mounted: a record can be read while it is written
) -> io::Result<(Index, NtfsStats)> {
    let started = Instant::now();
    let mut sector = [0u8; 512];
    src.read_exact_at(&mut sector, 0)?;
    let boot = parse_boot(&sector)?;
    let (runs, mft_size) = locate_mft(src, &boot)?;
    let record = boot.record as u64;
    let records = mft_size / record;
    if records > u64::from(u32::MAX) {
        return Err(bad("MFT has too many records"));
    }

    let chunk_records = CHUNK / record;
    let chunks: Vec<u64> = (0..records).step_by(chunk_records as usize).collect();
    let mut parsed: Vec<Parsed> = chunks
        .par_iter()
        .map(|&first| {
            let count = chunk_records.min(records - first);
            let mut buf = vec![0u8; (count * record) as usize];
            read_mapped(src, &runs, boot.cluster, first * record, &mut buf)?;
            let mut out = Parsed::default();
            for (k, rec) in buf.chunks_exact_mut(boot.record).enumerate() {
                if live && &rec[..4] == b"BAAD" {
                    out.bad += 1; // found damaged by the file system
                    continue;
                }
                if &rec[..4] != b"FILE" {
                    continue; // never used, or marked bad by the file system
                }
                let mut whole = apply_fixup(rec);
                for _ in 0..3 {
                    if whole || !live {
                        break;
                    }
                    std::thread::sleep(Duration::from_millis(10));
                    read_mapped(src, &runs, boot.cluster, (first + k as u64) * record, rec)?;
                    whole = rec[..4] == *b"FILE" && apply_fixup(rec);
                }
                if whole {
                    parse_record(rec, (first + k as u64) as u32, &mut out);
                } else {
                    out.bad += 1;
                }
            }
            // Lists grow by doubling: what they have to spare would be kept for every part of the table.
            out.metas.shrink_to_fit();
            out.sizes.shrink_to_fit();
            out.names.shrink_to_fit();
            out.text.shrink_to_fit();
            Ok(out)
        })
        .collect::<io::Result<_>>()?;

    let used = parsed.iter().flat_map(|p| p.metas.iter().map(|m| m.0));
    let places = Places::new(records as usize, used);
    let n = places.len;
    let (mut mtime, mut meta, mut size) = (vec![0i64; n], vec![0u8; n], vec![0u64; n]);
    let mut stamp = vec![Stamps::default(); n];
    let mut stats = NtfsStats { records, ..NtfsStats::default() };
    // Names carry the chunk they came from in place of a pointer to its text.
    let mut names: Vec<(NameRef, u32)> = Vec::with_capacity(parsed.iter().map(|p| p.names.len()).sum());
    for (c, p) in parsed.iter_mut().enumerate() {
        stats.in_use += p.in_use;
        stats.bad_records += p.bad;
        // Taken out, so that their memory is free again before the index is built.
        for (r, t, m, st) in std::mem::take(&mut p.metas) {
            if let Some(r) = places.of(r) {
                (mtime[r], meta[r], stamp[r]) = (t, m, st);
            }
        }
        for (r, s) in std::mem::take(&mut p.sizes) {
            if let Some(r) = places.of(r) {
                size[r] = s;
            }
        }
        names.extend(std::mem::take(&mut p.names).into_iter().map(|nr| (nr, c as u32)));
    }
    if live {
        // What the folders of a mounted volume do not show: that a file has extended attributes, the file system's own mark
        // of a folder, and how compressed files
        // and those of a cloud drive are kept.
        const HAS_EA: u32 = 0x4_0000;
        const FOLDER: u32 = 0x1000_0000;
        const SPARSE: u32 = 0x200;
        for s in &mut stamp {
            s.attrs &= !(HAS_EA | FOLDER);
        }
        for &(record, compressed) in parsed.iter().flat_map(|p| &p.disguised) {
            if let Some(r) = places.of(record) {
                meta[r] &= !META_REPARSE;
                stamp[r].attrs &= !(FILE_ATTRIBUTE_REPARSE_POINT | if compressed { SPARSE } else { 0 });
            }
        }
    }
    let mut owners: HashMap<u32, Perm> = HashMap::new();
    if mounted.is_some() {
        if stats.bad_records > 0 {
            return Err(bad("a record is damaged, or was being written"));
        }
        if parsed.iter().any(|p| p.owners_elsewhere) {
            return Err(bad("a file has long extended attributes"));
        }
        owners.extend(parsed.iter().flat_map(|p| p.owners.iter().copied()));
        for &(record, link) in parsed.iter().flat_map(|p| &p.reparse) {
            if let Some(r) = places.of(record) {
                meta[r] |= META_ASK | if link { META_LINK } else { 0 };
            }
        }
        stats.lists = parsed.iter().any(|p| p.other_attributes);
    }
    // What a file and a folder look like that say nothing of an owner themselves: one of each is asked for.
    if let Some(Shown { options, ask, .. }) = &mut mounted {
        for kind in [0, META_DIR] {
            let plain = |nr: &NameRef| {
                nr.record >= FIRST_USER_RECORD
                    && !owners.contains_key(&nr.record)
                    && places.of(nr.record).is_some_and(|r| {
                        meta[r] & (META_VALID | META_DIR | META_ASK | META_REPARSE) == META_VALID | kind
                    })
            };
            let writable = |nr: &NameRef| places.of(nr.record).is_some_and(|r| meta[r] & META_READONLY == 0);
            // Those in a folder of the file system's own come first and are few; with more it cannot be told.
            let first = |only: &dyn Fn(&NameRef) -> bool| {
                let some = names.iter().filter(|(nr, _)| plain(nr) && only(nr)).take(65).enumerate();
                some.map(|(n, name)| if n < 64 { path_of(name, &names, &parsed) } else { Err(Lost) })
                    .find(|path| !matches!(path, Ok(None)))
            };
            let path = match first(&writable) {
                Some(Ok(Some(path))) => path,
                None if first(&|_| true).is_none() => continue, // nothing its answer is for
                _ => return Err(bad("there is no file to ask the permissions of")),
            };
            let now = ask(&path).ok_or_else(|| bad("a file is gone"))?;
            let (mask, listed) = match kind {
                META_DIR => (&mut options.dmask, options.masks.1),
                _ => (&mut options.fmask, options.masks.0),
            };
            let is = 0o777 & !now.mode;
            if now.mode > 0o777 || (listed && is != *mask) || (now.uid, now.gid) != (options.uid, options.gid)
            {
                return Err(bad("the permissions it shows are not those of its mount options"));
            }
            *mask = is;
        }
    }
    // Who may do what, where the kernel says it.
    let perm = |record: u32, meta: u8| match &mounted {
        None => Perm::OPEN,
        Some(_) if meta & META_LINK != 0 => Perm { mode: 0o777, ..Perm::OPEN },
        Some(Shown { root, .. }) if record == ROOT_RECORD => *root,
        Some(Shown { options, .. }) => {
            let shown = options.perm(meta);
            owners.get(&record).map_or(shown, |own| Perm {
                uid: if options.owns.0 { shown.uid } else { own.uid },
                gid: if options.owns.1 { shown.gid } else { own.gid },
                mode: own.mode,
            })
        }
    };
    names.par_sort_unstable_by_key(|(nr, _)| (nr.parent, nr.record, nr.start));

    // Breadth-first from the root directory, so every parent is added before its children.
    let Some(root) = places.of(ROOT_RECORD).filter(|&r| meta[r] & META_DIR != 0) else {
        return Err(bad("root directory record is missing"));
    };
    let text_bytes: usize = parsed.iter().map(|p| p.text.len()).sum();
    let mut b = IndexBuilder::with_capacity(names.len() + 1, text_bytes + names.len() + root_name.len() + 1);
    let push_err = |e| io::Error::other(format!("building index: {e}"));
    b.push_full(
        root_name,
        NO_PARENT,
        0,
        mtime[root],
        FLAG_DIR,
        perm(ROOT_RECORD, meta[root]),
        with_kind(stamp[root], true),
    )
    .map_err(push_err)?;
    let mut visited = vec![false; n];
    visited[root] = true;
    let mut queue = VecDeque::from([(ROOT_RECORD, 0u32)]);
    let mut emitted = 0u64;
    while let Some((dir, dir_id)) = queue.pop_front() {
        let from = names.partition_point(|(nr, _)| nr.parent < dir);
        for &(nr, chunk) in names[from..].iter().take_while(|(nr, _)| nr.parent == dir) {
            let Some(r) = places.of(nr.record).filter(|&r| meta[r] & META_VALID != 0) else { continue };
            if nr.record < FIRST_USER_RECORD {
                continue;
            }
            // Linux shows a link to a folder as a link and no folder.
            let link = meta[r] & if mounted.is_some() { META_LINK } else { META_REPARSE } != 0;
            let is_dir = meta[r] & META_DIR != 0 && !(link && mounted.is_some());
            let flags = if is_dir { FLAG_DIR } else { 0 } | if link { FLAG_SYMLINK } else { 0 };
            let name = &parsed[chunk as usize].text[nr.start as usize..(nr.start + nr.len) as usize];
            let id = match b.push_full(
                name,
                dir_id,
                if is_dir { 0 } else { size[r] },
                mtime[r],
                flags,
                perm(nr.record, meta[r]),
                with_kind(stamp[r], is_dir),
            ) {
                Ok(id) => id,
                Err(PushError::BadName) => continue,
                Err(e) => return Err(push_err(e)),
            };
            emitted += 1;
            if meta[r] & META_ASK != 0 {
                stats.reparse.push(id);
            }
            // A directory has one name; `visited` also stops a damaged volume from looping.
            if is_dir && !std::mem::replace(&mut visited[r], true) {
                queue.push_back((nr.record, id));
            }
        }
    }
    // Children of the metadata folders (such as `$Extend`) are left out on purpose.
    let wanted = |nr: &NameRef| {
        nr.record >= FIRST_USER_RECORD && (nr.parent == ROOT_RECORD || nr.parent >= FIRST_USER_RECORD)
    };
    let user_names = names.iter().filter(|(nr, _)| wanted(nr)).count() as u64;
    stats.orphans = user_names.saturating_sub(emitted);
    let index = b.build();
    stats.entries = index.len() as u64;
    stats.elapsed = started.elapsed();
    Ok((index, stats))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_table_in_use_that_looks_damaged_is_read_again_and_then_refused() {
        let run = |stats: &[(u64, u64)]| {
            let mut times = 0;
            let result = read_soundly(|| {
                let (bad_records, orphans) = stats[times];
                times += 1;
                Ok((IndexBuilder::new().build(), NtfsStats { bad_records, orphans, ..NtfsStats::default() }))
            });
            (times, result.map_err(|e| e.to_string()).err())
        };
        assert_eq!(run(&[(0, 3)]), (1, None));
        assert_eq!(run(&[(1, 0), (0, 0)]), (2, None));
        // A few that stay damaged do not cost the whole drive its quick reading.
        assert_eq!(run(&[(100, 0), (100, 3)]), (2, None));
        let (times, error) = run(&[(0, 5000), (101, 0)]);
        assert_eq!(
            (times, error.as_deref()),
            (2, Some("NTFS: 101 damaged records and 0 names without a folder"))
        );
        assert!(run(&[(0, 5000), (0, 5000)]).1.is_some());
    }

    fn boot_sector(spc: u8, rec: i8) -> Vec<u8> {
        let mut b = vec![0u8; 512];
        b[3..11].copy_from_slice(b"NTFS    ");
        b[0x0B..0x0D].copy_from_slice(&512u16.to_le_bytes());
        b[0x0D] = spc;
        b[0x30..0x38].copy_from_slice(&4u64.to_le_bytes());
        b[0x40] = rec as u8;
        b
    }

    #[test]
    fn mount_options_that_are_not_known_are_refused() {
        let of = NtfsOptions::from_mount;
        let shown = "rw,uid=1000,gid=984,dmask=0022,fmask=0133,acl,iocharset=utf8,prealloc,ads";
        let options = of("ntfs3", shown).unwrap();
        assert_eq!((options.masks, options.owns), ((true, true), (false, false)));
        let mode = |meta| options.perm(meta).mode;
        assert_eq!([mode(0), mode(META_DIR), mode(META_READONLY)], [0o644, 0o755, 0o444]);
        // Without masks the kernel has to be asked, and only the `ntfs` driver puts its owner over the files' own.
        assert_eq!(of("ntfs3", "rw,uid=0,iocharset=utf8").unwrap().masks, (false, false));
        assert_eq!(of("ntfs", "rw,uid=5,umask=00,iocharset=utf8").unwrap().owns, (true, false));
        assert!(of("ntfs", "rw,iocharset=utf8,streams_interface=none").is_ok());
        assert!(of("ntfs", "rw,iocharset=utf8,streams_interface=windows").is_err());
        for unknown in [
            "",
            "iocharset=cp850",
            "iocharset=utf8,showmeta",
            "iocharset=utf8,dmask=9",
            "symlink=x",
            "ro",
            "force",
        ] {
            assert!(
                of("ntfs3", &format!("rw,nls=utf8,{unknown}")).is_err() || unknown.is_empty(),
                "{unknown}"
            );
        }
        assert!(of("ntfs3", "rw").is_err());
    }

    #[test]
    fn owners_in_extended_attributes() {
        let entry = |name: &[u8], value: &[u8], last: bool| {
            let len = (9 + name.len() + value.len()).next_multiple_of(4);
            let mut e = if last { 0 } else { len as u32 }.to_le_bytes().to_vec();
            e.extend([0, name.len() as u8, value.len() as u8, 0]);
            e.extend([name, b"\0", value].concat());
            e.resize(len, 0);
            e
        };
        let (uid, gid) = (7u32.to_le_bytes(), 8u32.to_le_bytes());
        let list = [entry(b"$LXUID", &uid, false), entry(b"$LXGID", &gid, false)].concat();
        let whole = [list.clone(), entry(b"$LXMOD", &0o100_640u32.to_le_bytes(), true)].concat();
        let mut others = false;
        assert_eq!(owner_in(&whole, &mut others), Some(Perm { uid: 7, gid: 8, mode: 0o640 }));
        assert!(!others);
        // One of the three missing, one of a wrong length, a list, and an end in the middle.
        assert_eq!(owner_in(&list, &mut others), None);
        assert_eq!(owner_in(&[list, entry(b"$LXMOD", b"xy", true)].concat(), &mut others), None);
        assert_eq!(owner_in(&entry(b"system.posix_acl_access", b"x", true), &mut others), None);
        assert!(others);
        (0..whole.len()).for_each(|n| _ = owner_in(&whole[..n], &mut others));
    }

    fn attribute(kind: u32, value: &[u8]) -> Vec<u8> {
        let len = (0x18 + value.len()).next_multiple_of(8);
        let mut a = [kind.to_le_bytes(), (len as u32).to_le_bytes()].concat();
        a.resize(0x18, 0);
        a[0x10..0x14].copy_from_slice(&(value.len() as u32).to_le_bytes());
        a[0x14] = 0x18;
        a.extend(value);
        a.resize(len, 0);
        a
    }

    fn file_record(folder: bool, attributes: &[Vec<u8>]) -> Vec<u8> {
        let mut r = b"FILE\x30\0\x03\0".to_vec();
        r.resize(0x38, 0);
        r[0x14] = 0x38;
        r[0x16] = 1 | if folder { 2 } else { 0 };
        r.extend(attributes.concat());
        r.extend(ATTR_END.to_le_bytes());
        let used = r.len() as u32;
        r[0x18..0x1C].copy_from_slice(&used.to_le_bytes());
        r.resize(1024, 0);
        r[0x30] = 1; // the check value, over the last two bytes of each sector, which are zeros here
        (r[510], r[1022]) = (1, 1);
        r
    }

    /// A small volume: a compressed file, one of a cloud drive, a link and a file with extended attributes.
    fn volume() -> Vec<u8> {
        let info = |attrs: u32| {
            let mut v = vec![0u8; 0x30];
            v[0x20..0x24].copy_from_slice(&attrs.to_le_bytes());
            attribute(ATTR_STANDARD_INFORMATION, &v)
        };
        let name = |name: &str| {
            let mut v = vec![0u8; 0x42];
            v[0] = ROOT_RECORD as u8;
            v[0x40] = name.len() as u8;
            v[0x41] = 1;
            v.extend(name.encode_utf16().flat_map(u16::to_le_bytes));
            attribute(ATTR_FILE_NAME, &v)
        };
        let file = |called: &str, attrs: u32, tag: u32| {
            let mut all = vec![info(attrs), name(called), attribute(ATTR_DATA, b"seven b")];
            all.extend((tag != 0).then(|| attribute(ATTR_REPARSE_POINT, &tag.to_le_bytes())));
            file_record(false, &all)
        };
        let mut table = vec![0u8; 0x48];
        table[..4].copy_from_slice(&ATTR_DATA.to_le_bytes());
        table[4] = 0x48;
        table[8] = 1;
        table[0x20] = 0x40;
        table[0x30..0x38].copy_from_slice(&(32u64 * 1024).to_le_bytes());
        table[0x40..0x43].copy_from_slice(&[0x11, 64, 4]);
        let mut records = vec![vec![0u8; 1024]; 32];
        records[0] = file_record(false, &[table]);
        records[ROOT_RECORD as usize] = file_record(true, &[info(0x6)]);
        records[24] = file("compressed", 0x620, 0x8000_0017);
        records[25] = file("cloud", 0x620, 0x9000_301A);
        records[26] = file("link", 0x420, 0xA000_000C);
        records[27] = file("attributes", 0x4_0000, 0);
        let mut image = boot_sector(1, -10);
        image.resize(4 * 512, 0);
        image.extend(records.concat());
        image
    }

    #[test]
    fn a_volume_windows_has_mounted_is_shown_as_its_folders_show_it() {
        let shown = |live| {
            let (index, _) = read(&volume()[..], b"C:/", None, live).unwrap();
            let entry = |id| (index.path_lossy(id), index.size(id), index.stamps(id).attrs, index.flags(id));
            (1..index.len() as u32).map(entry).collect::<Vec<_>>()
        };
        let entry = |name: &str, attrs, flags| (format!("C:/{name}"), 7, attrs, flags);
        let mut live = shown(true);
        live.sort();
        assert_eq!(
            live,
            [
                entry("attributes", 0x80, 0),
                entry("cloud", 0x220, 0),
                entry("compressed", 0x20, 0),
                entry("link", 0x420, FLAG_SYMLINK),
            ]
        );
        // A volume that is not mounted says what its records say.
        assert!(shown(false).contains(&entry("compressed", 0x620, FLAG_SYMLINK)));
    }

    #[test]
    fn records_that_are_not_in_use_take_no_place() {
        let places = Places::new(4_000_000_000, [5, 6, 3_999_999_999, 70].into_iter());
        assert_eq!(places.len, 4 * Places::GROUP);
        let of = [5, 6, 3_999_999_999, 70].map(|r| places.of(r).unwrap());
        assert_eq!(of, [64 + 5, 64 + 6, 128 + 63, 192 + 6]);
        assert_eq!([places.of(200), places.of(u32::MAX)], [None, None]);
    }

    #[test]
    fn boot_sector_geometry() {
        assert_eq!(
            parse_boot(&boot_sector(8, -10)).unwrap(),
            Boot { cluster: 4096, record: 1024, mft_lcn: 4 }
        );
        assert_eq!(parse_boot(&boot_sector(1, 2)).unwrap().record, 1024);
        assert_eq!(
            parse_boot(&boot_sector(0xF4, -12)).unwrap(),
            Boot { cluster: 2 << 20, record: 4096, mft_lcn: 4 }
        );
        assert!(parse_boot(&boot_sector(0, -10)).is_err());
        assert!(parse_boot(&boot_sector(8, -30)).is_err());
        assert!(parse_boot(&boot_sector(3, -10)).is_err());
        assert!(parse_boot(&[0u8; 512]).is_err());
    }

    #[test]
    fn fixup_restores_sector_tails() {
        let mut rec = vec![0u8; 1024];
        rec[4..6].copy_from_slice(&0x30u16.to_le_bytes());
        rec[6..8].copy_from_slice(&3u16.to_le_bytes());
        rec[0x30..0x36].copy_from_slice(&[0xAB, 0xCD, 1, 2, 3, 4]);
        rec[510..512].copy_from_slice(&[0xAB, 0xCD]);
        rec[1022..1024].copy_from_slice(&[0xAB, 0xCD]);
        let mut torn = rec.clone();
        assert!(apply_fixup(&mut rec));
        assert_eq!((&rec[510..512], &rec[1022..1024]), (&[1u8, 2][..], &[3u8, 4][..]));
        torn[1022] = 0;
        assert!(!apply_fixup(&mut torn));
        assert!(!apply_fixup(&mut [0u8; 1024]));
    }

    #[test]
    fn run_list_decoding() {
        let mut attr = vec![0u8; 0x48];
        attr[8] = 1;
        attr[0x20..0x22].copy_from_slice(&0x40u16.to_le_bytes());
        // 0x10 clusters at LCN 0x1234, then 0x20 clusters 0x34 clusters earlier.
        attr[0x40..0x48].copy_from_slice(&[0x21, 0x10, 0x34, 0x12, 0x11, 0x20, 0xCC, 0x00]);
        assert_eq!(
            decode_runs(&attr).unwrap(),
            [Run { vcn: 0, lcn: 0x1234, len: 0x10 }, Run { vcn: 0x10, lcn: 0x1200, len: 0x20 }]
        );
        attr[0x40] = 0x01; // sparse run
        assert!(decode_runs(&attr).is_none());
        attr[0x40..0x44].copy_from_slice(&[0x21, 0x10, 0x00, 0x80]); // negative LCN
        assert!(decode_runs(&attr).is_none());
        attr[0x40..0x48].copy_from_slice(&[0x21; 8]); // runs off the end
        assert!(decode_runs(&attr).is_none());
    }

    #[test]
    fn names_become_wtf8() {
        let utf16 = |s: &[u16]| s.iter().flat_map(|u| u.to_le_bytes()).collect::<Vec<u8>>();
        let mut out = Vec::new();
        push_wtf8(&utf16(&[0x61, 0xE9, 0xD83D, 0xDE00]), &mut out);
        assert_eq!(out, "a\u{e9}\u{1F600}".as_bytes());
        out.clear();
        push_wtf8(&utf16(&[0xD800, 0x62]), &mut out);
        assert_eq!(out, [0xED, 0xA0, 0x80, b'b']);
    }

    #[test]
    fn mapped_reads_follow_runs() {
        let disk: Vec<u8> = (0..64u8).collect();
        let runs = [Run { vcn: 0, lcn: 4, len: 2 }, Run { vcn: 2, lcn: 1, len: 1 }];
        let mut buf = [0u8; 20];
        read_mapped(&disk[..], &runs, 8, 4, &mut buf).unwrap();
        let want: Vec<u8> = (36..48).chain(8..16).collect();
        assert_eq!(buf[..], want[..]);
        assert!(read_mapped(&disk[..], &runs, 8, 20, &mut buf).is_err());
    }

    /// A FILE record of 1 KiB with one unnamed, non-resident data attribute whose runs these are, from cluster `vcn`.
    fn record(vcn: u64, size: u64, runs: &[u8]) -> Vec<u8> {
        let mut rec = vec![0u8; 1024];
        rec[..4].copy_from_slice(b"FILE");
        rec[4..8].copy_from_slice(&[0x30, 0, 3, 0]);
        rec[0x14] = 0x38;
        rec[0x16] = 1;
        rec[0x18..0x1C].copy_from_slice(&1024u32.to_le_bytes());
        let attr = &mut rec[0x38..];
        attr[0] = ATTR_DATA as u8;
        attr[4..8].copy_from_slice(&900u32.to_le_bytes());
        attr[8] = 1;
        attr[0x10..0x18].copy_from_slice(&vcn.to_le_bytes());
        attr[0x20] = 0x40;
        attr[0x30..0x38].copy_from_slice(&size.to_le_bytes());
        attr[0x40..0x40 + runs.len()].copy_from_slice(runs);
        rec
    }

    #[test]
    fn an_mft_that_has_a_cluster_twice_is_refused() {
        let volume = |size: u64, runs: &[u8]| {
            let mut img = vec![0u8; 64 * 1024];
            img[..512].copy_from_slice(&boot_sector(1, 2));
            let rec = record(0, size, runs);
            img[2048..3072].copy_from_slice(&rec);
            read_ntfs(&img[..], b"X:").unwrap_err().to_string()
        };
        // Sixteen clusters at 4, then sixteen more after them.
        let apart = volume(32 * 512, &[0x11, 16, 4, 0x11, 16, 16]);
        assert!(apart.contains("root directory"), "{apart}");
        // A hundred times the same sixteen; and the last one of them again.
        let runs: Vec<u8> = [0x11, 16, 4].into_iter().chain([0x11, 16, 0].repeat(100)).collect();
        for (size, runs) in [(101 * 16 * 512, &runs[..]), (32 * 512, &[0x11, 16, 4, 0x11, 16, 15])] {
            let err = volume(size, runs);
            assert!(err.contains("a cluster twice"), "{err}");
        }
    }

    #[test]
    fn garbage_is_an_error_not_a_panic() {
        let mut x = 0x9E37_79B9_7F4A_7C15u64;
        for round in 0..200 {
            let mut img = vec![0u8; 64 * 1024];
            for b in img.iter_mut() {
                x ^= x << 13;
                x ^= x >> 7;
                x ^= x << 17;
                *b = x as u8;
            }
            // Give most rounds a plausible boot sector and first record so parsing goes deeper.
            if round % 4 != 0 {
                img[..512].copy_from_slice(&boot_sector(1, 2));
                img[2048..2052].copy_from_slice(b"FILE");
                img[2052..2056].copy_from_slice(&[0x30, 0, 3, 0]);
                let check = [img[2048 + 0x30], img[2048 + 0x31]];
                img[2048 + 510..2048 + 512].copy_from_slice(&check);
                img[2048 + 1022..2048 + 1024].copy_from_slice(&check);
                img[2048 + 0x14..2048 + 0x16].copy_from_slice(&0x38u16.to_le_bytes());
                img[2048 + 0x18..2048 + 0x1C].copy_from_slice(&1024u32.to_le_bytes());
            }
            let _ = read_ntfs(&img[..], b"X:");
        }
    }
}
