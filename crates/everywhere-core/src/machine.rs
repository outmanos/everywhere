//! Indexes every real file system mounted on this machine into one index.
//!
//! Each volume is read the fastest way that is correct while it is mounted:
//!
//! - btrfs: raw trees, direct I/O.
//! - ext2/3/4: raw inode tables with the journal laid over, direct I/O.
//! - vfat and exFAT: the raw directories, through the block device's cache, which is where the kernel keeps them
//!   while they are mounted (`read_fat_mount`).
//! - XFS (version 5): raw inode trees with the log laid over, direct I/O (`read_xfs_mount`).
//! - everything else: the directory walker.
//!
//! A raw read that fails for any reason (no permission on the device, an
//! unsupported layout, damage) falls back to the walker for that volume.
//!
//! Every mount becomes one root entry named by its mount point. A directory that
//! another indexed volume is mounted on is left out of its parent volume, and a
//! directory covered by something that is not indexed (tmpfs, proc) keeps its
//! entry without contents, so the result has each visible path once.

use std::collections::{HashMap, HashSet};
use std::ffi::OsStr;
use std::io;
use std::os::unix::ffi::OsStrExt;
use std::path::Path;
use std::sync::{Arc, mpsc};
use std::time::{Duration, Instant};

use crate::btrfs::{BtrfsMount, BtrfsOptions, read_btrfs, volume_of};
use crate::exfat::read_exfat;
use crate::ext4::read_ext4;
use crate::fat::{FatOptions, read_fat};
use crate::filesystem::{Policies, ScanMethod};
use crate::mounts::{Away, Mount, Reach, is_network, parse_mountinfo};
use crate::ntfs::{NtfsOptions, Shown, read_mounted_ntfs};
use crate::source::{DirectFile, still_reading};
use crate::xfs::read_mounted_xfs;
use crate::{Index, IndexBuilder, WalkOptions, walk};

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Method {
    /// Read from the block device.
    Raw,
    /// Walked through the kernel.
    Walk,
}

#[derive(Debug, Clone)]
pub struct VolumeReport {
    pub mount_point: String,
    pub fstype: String,
    pub method: Method,
    pub entries: u64,
    pub elapsed: Duration,
    /// Why the walker was used, or what may be incomplete.
    pub note: Option<String>,
}

/// File systems that hold real files. Everything else in the mount table (proc,
/// sysfs, tmpfs, cgroups, network and FUSE mounts) is skipped.
pub(crate) const INDEXED: [&str; 17] = [
    "btrfs", "ext2", "ext3", "ext4", "xfs", "f2fs", "vfat", "exfat", "ntfs", "ntfs3", "zfs", "bcachefs",
    "jfs", "reiserfs", "nilfs2", "udf", "hfsplus",
];

fn lossy(bytes: &[u8]) -> String {
    String::from_utf8_lossy(bytes).into_owned()
}

/// `path` relative to the directory `base`, if it is strictly inside it.
fn below<'a>(path: &'a [u8], base: &[u8]) -> Option<&'a [u8]> {
    let base = base.strip_suffix(b"/").unwrap_or(base);
    path.strip_prefix(base)?.strip_prefix(b"/").filter(|rest| !rest.is_empty())
}

fn other(e: impl std::fmt::Display) -> io::Error {
    io::Error::other(e.to_string())
}

/// Copies the part of a volume index that one mount shows into `out`.
fn graft_mount(
    out: &mut IndexBuilder,
    volume: &Index,
    m: &Mount,
    replaced: &[&[u8]],
    covered: &[&[u8]],
) -> io::Result<()> {
    let Some(root) = volume.resolve_paths(0, &[&m.root])[0] else {
        return Err(io::Error::new(io::ErrorKind::NotFound, "mounted directory is not in the volume"));
    };
    // Mount points below this mount, as paths inside the volume.
    let inside = |points: &[&[u8]]| -> HashSet<u32> {
        let rel: Vec<&[u8]> = points.iter().filter_map(|p| below(p, &m.mount_point)).collect();
        volume.resolve_paths(root, &rel).into_iter().flatten().collect()
    };
    out.graft(volume, root, &m.mount_point, &inside(replaced), &inside(covered)).map_err(other)
}

/// Adds what `group`, the mounts of one volume, show of it. Each copy of the entries is dropped as soon as the next one is
/// made: a rescan must fit beside the index in use.
fn graft_mounts(
    out: &mut IndexBuilder,
    volume: Index,
    group: &[&Mount],
    replaced: &[&[u8]],
    covered: &[&[u8]],
) -> io::Result<()> {
    let mut scratch = IndexBuilder::with_capacity(volume.len(), volume.name_bytes());
    for m in group {
        graft_mount(&mut scratch, &volume, m, replaced, covered)?;
    }
    drop(volume);
    out.append_owned(scratch.build()).map_err(other)
}

fn walk_mount(
    out: &mut IndexBuilder,
    m: &Mount,
    replaced: &[&[u8]],
    covered: &[&[u8]],
    away: &Away,
) -> io::Result<u64> {
    let options = WalkOptions {
        away: away.clone(),
        no_acls: true, // read for the whole index at the end
        skip_root_names: if m.fstype == "zfs" { vec![b".zfs".to_vec()] } else { Vec::new() },
        ..WalkOptions::default()
    };
    let (index, stats) = walk(Path::new(OsStr::from_bytes(&m.mount_point)), &options)?;
    // The walker's root is the mount point itself, so the mounted directory is its `/`.
    let whole = Mount { root: b"/".to_vec(), ..m.clone() };
    graft_mount(out, &index, &whole, replaced, covered)?;
    Ok(stats.errors)
}

/// The mount points of the file systems that keep no access control lists.
pub fn mounts_without_acls(mountinfo: &str) -> Vec<Vec<u8>> {
    let mounts = parse_mountinfo(mountinfo).into_iter();
    mounts.filter(|m| is_fat(&m.fstype)).map(|m| m.mount_point).collect()
}

fn is_fat(fstype: &str) -> bool {
    matches!(fstype, "vfat" | "exfat")
}

/// How long a FAT volume may take to write what is pending. A stick that is being filled takes minutes.
const FAT_SYNC_PATIENCE: Duration = Duration::from_secs(3);
/// The same for XFS, whose walk takes longer than a stick's.
const XFS_SYNC_PATIENCE: Duration = Duration::from_secs(10);

fn refuse(why: impl Into<String>) -> io::Error {
    io::Error::new(io::ErrorKind::Unsupported, why.into())
}

/// Whether an opened device is the one `shown`, the mounted top folder, is on.
fn check_device(about: &std::fs::Metadata, shown: &std::fs::Metadata, m: &Mount) -> io::Result<()> {
    use std::os::unix::fs::{FileTypeExt, MetadataExt};

    if about.file_type().is_block_device() && about.rdev() == shown.dev() {
        return Ok(());
    }
    Err(refuse(format!("{} is not the mounted device", m.source)))
}

/// Has a volume write what it holds back, unless it takes too long.
fn settle(m: &Mount, folder: std::fs::File, patience: Duration) -> io::Result<()> {
    if m.has_option("ro") {
        return Ok(());
    }
    let (done, wait) = mpsc::channel();
    std::thread::Builder::new()
        .name("everywhere-sync".into())
        .spawn(move || _ = done.send(everywhere_sys::sync_filesystem(&folder)))?;
    wait.recv_timeout(patience).map_err(|_| refuse("it is busy writing"))?
}

/// What `read` makes of a volume. A reader that fails on what is on it says so like any other error, and the volume is
/// walked: anyone can bring a drive.
fn raw<T>(read: impl FnOnce() -> io::Result<T>) -> io::Result<T> {
    crate::contained(read)
        .unwrap_or_else(|| Err(refuse("its reader failed on it (a bug: see the line above)")))
}

/// Reads a mounted XFS volume from its device. After a `syncfs`, everything done before is on the disk or in the log,
/// which the reader lays over it; what changes from then on is reported by the watch, as for the other raw readers.
fn read_xfs_mount(m: &Mount) -> io::Result<Index> {
    if m.has_option("norecovery") {
        return Err(refuse("it is mounted without its log"));
    }
    let folder = std::fs::File::open(OsStr::from_bytes(&m.mount_point))?;
    let device = DirectFile::open(Path::new(&m.source))?;
    check_device(&device.metadata()?, &folder.metadata()?, m)?;
    settle(m, folder, XFS_SYNC_PATIENCE)?;
    Ok(read_mounted_xfs(&device, b"/")?.0)
}

/// Reads a mounted vfat or exFAT volume from its device.
///
/// There is no journal, and a mounted volume's dirty mark says nothing. But the kernel changes directories and the
/// table in the block device's own cache, which an ordinary read of the device sees too (so not `DirectFile`). Only
/// sizes and times wait longer, in the kernel's inodes, until they are written back; `syncfs` does that first. When
/// that takes too long, or anything about the mount or the volume is not as expected, the volume is walked.
///
/// The device is opened for each read, not kept: these volumes come and go while the service runs.
fn read_fat_mount(m: &Mount) -> io::Result<Index> {
    let mut opts = FatOptions::from_mount(&m.fstype, &m.options, everywhere_sys::kernel_minutes_west()?)
        .map_err(refuse)?;
    let folder = std::fs::File::open(OsStr::from_bytes(&m.mount_point))?;
    let shown = folder.metadata()?;
    // The kernel's answer for one folder has to be what the options say of them all.
    if crate::walk::perm_of(&shown) != opts.dir_perm(false) {
        return Err(refuse("the permissions it shows are not those of its mount options"));
    }
    opts.root_times = (crate::walk::filetime(&shown), crate::walk::stamps_of(&shown));
    let device = std::fs::File::open(&m.source)?;
    check_device(&device.metadata()?, &shown, m)?;
    settle(m, folder, FAT_SYNC_PATIENCE)?;
    let read =
        if m.fstype == "exfat" { read_exfat(&device, b"/", &opts) } else { read_fat(&device, b"/", &opts) };
    Ok(read?.0)
}

/// Entries of an NTFS volume to ask the kernel for, one by one; with more, walking it is as quick.
const MOST_REPARSE: usize = 20_000;

/// Reads a mounted NTFS volume from its device, after a `syncfs`: both of the kernel's drivers keep records in memory of
/// their own. As for FAT, whatever is not as expected has the volume walked, above all where it decides who sees what.
///
/// The answer says too whether anything on it can have an access control list.
fn read_ntfs_mount(m: &Mount) -> io::Result<(Index, bool)> {
    let opts = NtfsOptions::from_mount(&m.fstype, &m.options).map_err(refuse)?;
    let folder = std::fs::File::open(OsStr::from_bytes(&m.mount_point))?;
    let shown = folder.metadata()?;
    let device = DirectFile::open(Path::new(&m.source))?;
    check_device(&device.metadata()?, &shown, m)?;
    settle(m, folder, FAT_SYNC_PATIENCE)?;
    let ask = |path: &[u8]| {
        let full = [&m.mount_point[..], path].concat();
        let md = everywhere_sys::metadata_without_links(Path::new(OsStr::from_bytes(&full))).ok()?;
        Some(crate::walk::perm_of(&md))
    };
    let shown = Shown { options: opts, root: crate::walk::perm_of(&shown), ask: &ask };
    let (index, stats) = read_mounted_ntfs(&device, b"/", shown)?;
    if stats.reparse.len() > MOST_REPARSE {
        return Err(refuse("it has too many links"));
    }
    let mut changes = Vec::with_capacity(stats.reparse.len());
    for id in stats.reparse {
        let path = index.path_bytes(id);
        let full = [&m.mount_point[..], &path].concat();
        // Gone since: the watch, or the next reading, says so.
        let Ok(md) = everywhere_sys::metadata_without_links(Path::new(OsStr::from_bytes(&full))) else {
            continue;
        };
        if md.is_dir() != index.is_dir(id) {
            return Err(refuse("a link in it is shown as something else"));
        }
        changes.push(crate::Change::Upsert {
            path,
            size: if md.is_dir() { 0 } else { md.len() },
            mtime: crate::walk::filetime(&md),
            flags: if md.is_dir() { crate::FLAG_DIR } else { 0 }
                | if md.is_symlink() { crate::FLAG_SYMLINK } else { 0 },
            perm: crate::walk::perm_of(&md),
            stamps: crate::walk::stamps_of(&md),
        });
    }
    Ok((index.apply_noting_recent(&changes, false).0, stats.lists))
}

/// Block devices opened for raw reading, by the source name in the mount table.
pub type RawDevices = HashMap<String, DirectFile>;

/// Opens the device of every mounted volume that has a raw reader. Devices that
/// cannot be opened are left out, and those volumes are walked instead. Opening needs
/// root; reading afterwards does not, so a service can open first and drop privileges.
pub fn open_raw_devices(mountinfo: &str) -> RawDevices {
    let mut devices = RawDevices::new();
    for m in parse_mountinfo(mountinfo) {
        if matches!(m.fstype.as_str(), "btrfs" | "ext2" | "ext3" | "ext4")
            && !devices.contains_key(&m.source)
            && let Ok(dev) = DirectFile::open(Path::new(&m.source))
        {
            let others = if m.fstype == "btrfs" { other_btrfs_devices(&dev) } else { Vec::new() };
            devices.insert(m.source, dev);
            for path in others {
                if !devices.contains_key(&path)
                    && let Ok(dev) = DirectFile::open(Path::new(&path))
                {
                    devices.insert(path, dev);
                }
            }
        }
    }
    devices
}

/// The devices of a mounted btrfs volume with more than one, as the kernel knows them; the mount table names only one.
fn other_btrfs_devices(dev: &DirectFile) -> Vec<String> {
    let Ok((id, 2..)) = volume_of(dev) else { return Vec::new() };
    let hex: String = id.iter().map(|b| format!("{b:02x}")).collect();
    let id = [&hex[..8], &hex[8..12], &hex[12..16], &hex[16..20], &hex[20..]].join("-");
    let Ok(list) = std::fs::read_dir(format!("/sys/fs/btrfs/{id}/devices")) else { return Vec::new() };
    list.flatten().filter_map(|e| Some(format!("/dev/{}", e.file_name().to_str()?))).collect()
}

/// Every opened device of the btrfs volume that `dev` belongs to.
fn btrfs_volume<'a>(devices: &'a RawDevices, dev: &'a DirectFile) -> io::Result<Vec<&'a DirectFile>> {
    let (id, count) = volume_of(dev)?;
    if count < 2 {
        return Ok(vec![dev]);
    }
    Ok(devices.values().filter(|d| volume_of(*d).is_ok_and(|(other, _)| other == id)).collect())
}

/// Builds one index of the machine from the text of `/proc/self/mountinfo`.
pub fn index_machine(mountinfo: &str) -> io::Result<(Index, Vec<VolumeReport>)> {
    index_machine_with(mountinfo, &open_raw_devices(mountinfo))
}

/// `index_machine` with devices that were opened earlier.
pub fn index_machine_with(mountinfo: &str, devices: &RawDevices) -> io::Result<(Index, Vec<VolumeReport>)> {
    index_mounts_with(mountinfo, devices, None)
}

/// The mount points the machine index is made of: those of the file systems it reads.
pub fn indexed_mount_points(mountinfo: &str) -> Vec<Vec<u8>> {
    configured_mount_points(mountinfo, &Policies::default())
}

pub fn configured_mount_points(mountinfo: &str, policies: &Policies) -> Vec<Vec<u8>> {
    let mut out: Vec<Vec<u8>> = Vec::new();
    let mut seen = HashSet::new();
    for m in parse_mountinfo(mountinfo).into_iter().rev() {
        if seen.insert(m.mount_point.clone())
            && INDEXED.contains(&m.fstype.as_str())
            && policies.includes_mount(&m.fstype, &m.mount_point)
        {
            out.push(m.mount_point);
        }
    }
    out
}

/// Who may get to each mount an index of this mount table can have (`Index::set_reach`).
pub fn reach_of(mountinfo: &str, policies: &Policies, away: &Away) -> Reach {
    let network = network_mounts(mountinfo, policies).into_iter().map(|m| m.mount.mount_point);
    Reach::of(configured_mount_points(mountinfo, policies).into_iter().chain(network), away)
}

/// A mount answered for by a server or another program that the administrator chose to index (docs/decisions/0019).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct NetworkMount {
    pub mount: Mount,
    /// The account it is read as; `None` for the service's own.
    pub read_as: Option<String>,
    pub rescan_seconds: u32,
}

impl NetworkMount {
    /// Why the service's own account cannot read it: the owners and modes it shows are not what decides who may see
    /// what, so the service would not know whom to show it.
    pub fn refused(&self) -> Option<&'static str> {
        let m = &self.mount;
        let fuse = m.fstype == "fuse" || m.fstype.starts_with("fuse.");
        let unchecked = m.has_option("noperm")
            || m.has_option("multiuser")
            || fuse && m.has_option("allow_other") && !m.has_option("default_permissions");
        (self.read_as.is_none() && unchecked)
            .then_some("the permissions it shows are not enforced (its mount options say so); choose the account to read it as")
    }
}

/// The network mounts to index, of those mounted now.
pub fn network_mounts(mountinfo: &str, policies: &Policies) -> Vec<NetworkMount> {
    let mut seen = HashSet::new();
    parse_mountinfo(mountinfo)
        .into_iter()
        .rev()
        .filter(|m| seen.insert(m.mount_point.clone())) // the later mount is the one seen
        .filter(|m| is_network(&m.fstype) && policies.includes_mount(&m.fstype, &m.mount_point))
        .map(|mount| NetworkMount {
            read_as: policies.read_as(&mount.mount_point).map(str::to_owned),
            rescan_seconds: policies.for_mount(&mount.fstype, &mount.mount_point).rescan_seconds,
            mount,
        })
        .collect()
}

/// Drop saved roots which are no longer mounted or are now excluded, before serving cached results.
pub fn filter_saved_mounts(index: Index, mountinfo: &str, policies: &Policies) -> Index {
    let mut allowed = configured_mount_points(mountinfo, policies);
    allowed.extend(network_mounts(mountinfo, policies).into_iter().map(|m| m.mount.mount_point));
    let changes: Vec<_> = (0..index.len() as u32)
        .filter(|&id| index.parent(id).is_none())
        .filter(|&id| !allowed.iter().any(|p| p.as_slice() == index.name(id)))
        .map(|id| crate::Change::Remove { path: index.path_bytes(id) })
        .collect();
    if changes.is_empty() { index } else { index.apply(&changes).0.compact() }
}

/// `index_machine_with` for some mount points only (`Some`): the index holds those mounts, which is how they look inside
/// the whole (what is mounted below one is left out, what covers part of it is a bare folder). Empty when none of them
/// is an indexed mount.
pub fn index_mounts_with(
    mountinfo: &str,
    devices: &RawDevices,
    only: Option<&[&[u8]]>,
) -> io::Result<(Index, Vec<VolumeReport>)> {
    index_mounts_with_policies(mountinfo, devices, only, &Policies::default())
}

/// The machine or some of its mounts, honoring the shared filesystem inclusion and scan policies.
pub fn index_mounts_with_policies(
    mountinfo: &str,
    devices: &RawDevices,
    only: Option<&[&[u8]]>,
    policies: &Policies,
) -> io::Result<(Index, Vec<VolumeReport>)> {
    let away = Away::of(&parse_mountinfo(mountinfo));
    let device = |source: &str| {
        devices
            .get(source)
            .ok_or_else(|| io::Error::new(io::ErrorKind::PermissionDenied, "device could not be opened"))
    };
    // Where two mounts share a mount point, the later one is what is visible.
    let mut mounts: Vec<Mount> = Vec::new();
    for m in parse_mountinfo(mountinfo) {
        mounts.retain(|seen| seen.mount_point != m.mount_point);
        mounts.push(m);
    }
    let is_indexed = |m: &Mount| {
        INDEXED.contains(&m.fstype.as_str()) && policies.includes_mount(&m.fstype, &m.mount_point)
    };
    let replaced: Vec<&[u8]> = mounts.iter().filter(|m| is_indexed(m)).map(|m| &m.mount_point[..]).collect();
    let covered: Vec<&[u8]> = mounts.iter().filter(|m| !is_indexed(m)).map(|m| &m.mount_point[..]).collect();
    let mut todo: Vec<&Mount> = mounts.iter().filter(|m| is_indexed(m)).collect();
    todo.sort_by(|a, b| a.mount_point.cmp(&b.mount_point));
    if let Some(only) = only {
        todo.retain(|m| only.contains(&&m.mount_point[..]));
    }

    let mut out = IndexBuilder::new();
    let mut reports = Vec::new();
    // What has no access control lists.
    let mut listless = mounts_without_acls(mountinfo);
    let mut done: HashSet<&[u8]> = HashSet::new();
    for &m in &todo {
        if done.contains(&m.mount_point[..]) {
            continue;
        }
        still_reading()?;
        // Every mount of the same device is served by one raw read.
        let group: Vec<&Mount> = todo
            .iter()
            .copied()
            .filter(|o| {
                o.source == m.source
                    && o.fstype == m.fstype
                    && !done.contains(&o.mount_point[..])
                    && o.has_option("idmapped") == m.has_option("idmapped")
                    && policies.for_mount(&o.fstype, &o.mount_point).scan
                        == policies.for_mount(&m.fstype, &m.mount_point).scan
            })
            .collect();
        let started = Instant::now();
        let before = out.len();
        let raw: io::Result<Option<String>> = match m.fstype.as_str() {
            _ if policies.for_mount(&m.fstype, &m.mount_point).scan == ScanMethod::Walk => {
                Err(io::Error::new(io::ErrorKind::Unsupported, "directory scanning configured"))
            }
            // The owners on the disk are not those the mount shows.
            _ if m.has_option("idmapped") => Err(refuse("its owners are mapped to others")),
            "btrfs" => device(&m.source).and_then(|dev| {
                let list: Vec<BtrfsMount> = group
                    .iter()
                    .map(|g| BtrfsMount { subvol_path: g.root.clone(), mount_point: g.mount_point.clone() })
                    .collect();
                let own: HashSet<&[u8]> = group.iter().map(|g| &g.mount_point[..]).collect();
                let opts = BtrfsOptions {
                    covered_paths: covered.iter().map(|p| p.to_vec()).collect(),
                    replaced_paths: replaced
                        .iter()
                        .filter(|p| !own.contains(*p))
                        .map(|p| p.to_vec())
                        .collect(),
                    ..BtrfsOptions::default()
                };
                let (index, stats) = raw(|| read_btrfs(&btrfs_volume(devices, dev)?, &list, &opts))?;
                out.append_owned(index).map_err(other)?;
                Ok((stats.skipped_snapshots > 0)
                    .then(|| format!("{} snapshots skipped", stats.skipped_snapshots)))
            }),
            "ext2" | "ext3" | "ext4" => device(&m.source).and_then(|dev| {
                let (index, stats) = raw(|| read_ext4(dev, b"/"))?;
                if stats.journal_pending {
                    return Err(io::Error::new(io::ErrorKind::Unsupported, "journal could not be applied"));
                }
                if stats.encrypted_dirs > 0 {
                    return Err(io::Error::new(io::ErrorKind::Unsupported, "it has encrypted folders"));
                }
                graft_mounts(&mut out, index, &group, &replaced, &covered)?;
                Ok(None)
            }),
            kind if is_fat(kind) || matches!(kind, "xfs" | "ntfs" | "ntfs3") => raw(|| match kind {
                "xfs" => read_xfs_mount(m),
                "ntfs" | "ntfs3" => read_ntfs_mount(m).map(|(index, lists)| {
                    if !lists {
                        listless.extend(group.iter().map(|g| g.mount_point.clone()));
                    }
                    index
                }),
                _ => read_fat_mount(m),
            })
            .and_then(|index| {
                graft_mounts(&mut out, index, &group, &replaced, &covered)?;
                Ok(None)
            }),
            "zfs" => Err(io::Error::new(
                io::ErrorKind::Unsupported,
                "a mounted ZFS dataset is read through the kernel",
            )),
            _ => Err(io::Error::new(io::ErrorKind::Unsupported, "no raw reader for this file system")),
        };
        match raw {
            Ok(note) => {
                let entries = (out.len() - before) as u64;
                for (i, g) in group.iter().enumerate() {
                    done.insert(&g.mount_point[..]);
                    // The read covers the whole group; its totals go on the first mount.
                    let first = i == 0;
                    reports.push(VolumeReport {
                        mount_point: lossy(&g.mount_point),
                        fstype: g.fstype.clone(),
                        method: Method::Raw,
                        entries: if first { entries } else { 0 },
                        elapsed: if first { started.elapsed() } else { Duration::ZERO },
                        note: if first { note.clone() } else { Some("read with the mount above".into()) },
                    });
                }
            }
            Err(why) => {
                // Only this mount; the rest of the group gets its own attempt.
                done.insert(&m.mount_point[..]);
                let started = Instant::now();
                let before = out.len();
                let mut note = why.to_string();
                match walk_mount(&mut out, m, &replaced, &covered, &away) {
                    Ok(0) => {}
                    Ok(errors) => note = format!("{note}; {errors} folders or entries could not be read"),
                    Err(e) => note = format!("{note}; walk failed: {e}"),
                }
                reports.push(VolumeReport {
                    mount_point: lossy(&m.mount_point),
                    fstype: m.fstype.clone(),
                    method: Method::Walk,
                    entries: (out.len() - before) as u64,
                    elapsed: started.elapsed(),
                    note: Some(note),
                });
            }
        }
    }
    // A volume that could not be read is left out, but not because reading was stopped.
    still_reading()?;
    let index = out.build();
    // The label of each indexed volume, for `volume-label:`. A root's name is its mount point.
    #[cfg(target_os = "linux")]
    let index = {
        let mut index = index;
        let labels: Vec<(u32, Box<str>)> = (0..index.len() as u32)
            .filter(|&id| index.parent(id).is_none())
            .filter_map(|id| {
                let path = index.path_bytes(id);
                let path = Path::new(std::ffi::OsStr::from_bytes(&path));
                everywhere_sys::filesystem_label(path).map(|label| (id, label.into()))
            })
            .collect();
        index.set_volume_labels(labels);
        index
    };
    // One pass over the whole machine index reads each directory's access control list, whichever
    // reader found it (raw volumes carry none), so `visible_to` can tell who may enter.
    #[cfg(target_os = "linux")]
    let index = {
        let mut index = index;
        index.set_reach(Arc::new(reach_of(mountinfo, policies, &away)));
        index.set_away(away.into());
        index.attach_acls(&listless)
    };
    Ok((index, reports))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_volume_its_reader_fails_on_is_one_that_cannot_be_read() {
        assert_eq!(raw(|| Ok(1)).unwrap(), 1);
        let why = raw::<()>(|| panic!("a volume made to do this")).unwrap_err();
        assert!(why.to_string().contains("its reader failed"));
    }

    #[test]
    fn linux_filesystem_policies_scan_all_four_and_keep_nested_mounts() {
        use std::fs;
        let base = std::env::temp_dir().join(format!("everywhere-fs-policies-{}", std::process::id()));
        let _ = fs::remove_dir_all(&base);
        let mut info = String::new();
        for (i, kind) in crate::filesystem::KINDS.iter().enumerate() {
            let root = if *kind == "ext4" { base.join("zfs/child") } else { base.join(kind) };
            fs::create_dir_all(&root).unwrap();
            fs::write(root.join(format!("{kind}.txt")), kind).unwrap();
            info.push_str(&format!(
                "{} 1 0:{} / {} rw - {} /dev/none{} rw\n",
                40 + i,
                40 + i,
                root.display(),
                kind,
                i
            ));
        }
        fs::create_dir_all(base.join("zfs/.zfs/snapshot/old")).unwrap();
        fs::write(base.join("zfs/.zfs/snapshot/old/duplicate.txt"), "snapshot").unwrap();
        let devices = RawDevices::new();
        let (index, reports) =
            index_mounts_with_policies(&info, &devices, None, &Policies::default()).unwrap();
        let paths =
            |index: &Index| (0..index.len() as u32).map(|id| index.path_lossy(id)).collect::<Vec<_>>();
        let shown = paths(&index);
        for kind in crate::filesystem::KINDS {
            assert!(shown.iter().any(|p| p.ends_with(&format!("/{kind}.txt"))), "{kind}");
        }
        assert!(!shown.iter().any(|p| p.contains("/.zfs")), "control trees are not traversed");
        assert_eq!(shown.iter().filter(|p| p.ends_with("ext4.txt")).count(), 1);
        assert!(reports.iter().all(|r| r.method == Method::Walk));
        let mut policy = Policies::default();
        policy.set("zfs.include", "no").unwrap();
        policy.set("btrfs.scan-method", "walk").unwrap();
        let (filtered, reports) = index_mounts_with_policies(&info, &devices, None, &policy).unwrap();
        let cached = filter_saved_mounts(index, &info, &policy);
        assert!(!paths(&cached).iter().any(|p| p.ends_with("zfs.txt")));
        assert!(paths(&cached).iter().any(|p| p.ends_with("ext4.txt")));
        let shown = paths(&filtered);
        assert!(!shown.iter().any(|p| p.ends_with("zfs.txt")));
        assert!(shown.iter().any(|p| p.ends_with("ext4.txt")), "a nested included filesystem remains");
        assert!(
            reports
                .iter()
                .any(|r| r.fstype == "btrfs" && r.note.as_deref() == Some("directory scanning configured"))
        );
        let targets = crate::live::watch_targets_with_policies(&info, &|_| Some(base.join("top")), &policy);
        assert_eq!(targets.len(), 3);
        policy.set("xfs.monitor", "no").unwrap();
        assert_eq!(
            crate::live::watch_targets_with_policies(&info, &|_| Some(base.join("top")), &policy).len(),
            2
        );
        fs::remove_dir_all(base).unwrap();
    }

    #[test]
    fn relative_paths() {
        assert_eq!(below(b"/home/user", b"/home"), Some(&b"user"[..]));
        assert_eq!(below(b"/home", b"/"), Some(&b"home"[..]));
        assert_eq!(below(b"/home", b"/home"), None);
        assert_eq!(below(b"/homework", b"/home"), None);
        assert_eq!(below(b"/", b"/home"), None);
    }

    #[test]
    fn walks_a_mount_and_handles_what_is_mounted_inside() {
        use std::fs;
        let root = std::env::temp_dir().join(format!("everywhere-machine-{}", std::process::id()));
        let _ = fs::remove_dir_all(&root);
        for d in ["keep/sub", "replaced/inner", "covered/inner"] {
            fs::create_dir_all(root.join(d)).unwrap();
        }
        fs::write(root.join("keep/sub/a.txt"), b"a").unwrap();
        fs::write(root.join("replaced/inner/b.txt"), b"b").unwrap();
        fs::write(root.join("covered/inner/c.txt"), b"c").unwrap();
        let mp = root.as_os_str().as_bytes().to_vec();
        let m = Mount {
            root: b"/".to_vec(),
            mount_point: mp.clone(),
            fstype: "ext4".into(),
            source: "none".into(),
            options: String::new(),
        };
        let join = |name: &str| [&mp[..], b"/", name.as_bytes()].concat();
        let (replaced, covered) = (join("replaced"), join("covered"));

        let mut out = IndexBuilder::new();
        let errors = walk_mount(&mut out, &m, &[&replaced], &[&covered], &Away::default()).unwrap();
        fs::remove_dir_all(&root).unwrap();
        let out = out.build();
        let mut paths: Vec<String> = (0..out.len() as u32).map(|id| out.path_lossy(id)).collect();
        paths.sort();
        let base = root.display().to_string();
        let want = ["", "/covered", "/keep", "/keep/sub", "/keep/sub/a.txt"].map(|p| format!("{base}{p}"));
        assert_eq!((paths, errors), (want.to_vec(), 0));
    }
}
