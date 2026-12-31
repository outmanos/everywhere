//! The mount table, parsed from the text of `/proc/self/mountinfo`.

/// One mounted file system.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Mount {
    /// The directory of the file system that is mounted: `/` for the whole thing, a
    /// subdirectory for a bind mount, a subvolume path on btrfs.
    pub root: Vec<u8>,
    pub mount_point: Vec<u8>,
    pub fstype: String,
    /// The device or other source, as the kernel reports it.
    pub source: String,
    /// The file system's own options, separated by commas; also `idmapped`, of the mount's, when this mount shows other
    /// owners than the file system has.
    pub options: String,
}

impl Mount {
    pub fn has_option(&self, name: &str) -> bool {
        self.options.split(',').any(|option| option == name)
    }
}

/// Whether a server or another program answers for this kind of file system: NFS, SMB and the like, and FUSE.
pub fn is_network(fstype: &str) -> bool {
    matches!(fstype, "nfs" | "nfs4" | "cifs" | "smb3" | "ceph" | "9p" | "virtiofs" | "fuse")
        || fstype.starts_with("fuse.")
}

/// Whether looking at a folder of this kind may wait for something that never answers, or mounts something.
fn may_not_answer(fstype: &str) -> bool {
    is_network(fstype)
        || matches!(
            fstype,
            "autofs" | "fuseblk" | "afs" | "coda" | "smbfs" | "lustre" | "beegfs" | "orangefs"
        )
}

/// The paths that lead into a mount whose server may not answer (docs/decisions/0019). Whoever asks such a server
/// waits until it does, and cannot even be killed, so the service never touches them.
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct Away {
    /// Mount points, longest first; `false` for a file system that does answer, mounted below one that may not.
    points: Vec<(Vec<u8>, bool)>,
}

impl Away {
    pub fn of(mounts: &[Mount]) -> Self {
        let mut points: Vec<(Vec<u8>, bool)> = Vec::new();
        for m in mounts {
            points.retain(|(point, _)| *point != m.mount_point); // the later mount is the one seen
            points.push((m.mount_point.clone(), may_not_answer(&m.fstype)));
        }
        let away: Vec<Vec<u8>> = points.iter().filter(|(_, away)| *away).map(|(p, _)| p.clone()).collect();
        points.retain(|(point, is_away)| *is_away || away.iter().any(|a| path_holds(a, point)));
        points.sort_by_key(|(point, _)| std::cmp::Reverse(point.len()));
        Self { points }
    }

    pub fn is_empty(&self) -> bool {
        self.points.is_empty()
    }

    /// Whether `path` is such a mount point or below one.
    pub fn holds(&self, path: &[u8]) -> bool {
        self.points.iter().find(|(point, _)| path_holds(point, path)).is_some_and(|(_, away)| *away)
    }

    /// The names in folder `dir` that are such mount points.
    pub fn names_in<'a>(&'a self, dir: &[u8]) -> Vec<&'a [u8]> {
        let dir = dir.strip_suffix(b"/").unwrap_or(dir);
        self.points
            .iter()
            .filter(|(_, away)| *away)
            .filter_map(|(point, _)| point.strip_prefix(dir)?.strip_prefix(b"/"))
            .filter(|name| !name.is_empty() && !name.contains(&b'/'))
            .collect()
    }
}

/// Who may reach each mount in an index: the rights of the folders above its mount point. The tree of a mount begins at
/// its top folder, so without these nothing would say that `/home/alice/disk` is in a folder closed to others.
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct Reach {
    /// By mount point; `None` when the folders could not be looked at. The mount is then shown to root only.
    points: std::collections::HashMap<Vec<u8>, Option<Vec<crate::acl::Rights>>>,
}

impl Reach {
    /// Looks at the folders above these mount points, but for those that may not answer.
    #[cfg(target_os = "linux")]
    pub fn of(points: impl IntoIterator<Item = Vec<u8>>, away: &Away) -> Self {
        use std::os::unix::ffi::OsStrExt;
        let look = |point: &[u8]| {
            if point == b"/" {
                return Some(Vec::new());
            }
            let above = &point[..point.iter().rposition(|&c| c == b'/')?];
            if away.holds(if above.is_empty() { b"/" } else { above }) {
                return None;
            }
            let path = std::path::Path::new(std::ffi::OsStr::from_bytes(point));
            Some(crate::acl::rights_above(path).ok()?.0)
        };
        let points = points.into_iter().map(|point| {
            let rights = look(&point);
            (point, rights)
        });
        Self { points: points.collect() }
    }

    /// Whether the caller can get to what is mounted at `point`. Passing through a folder is enough, it need not be
    /// listed: where things are mounted is no secret (`/proc/mounts`).
    pub fn lets_reach(&self, point: &[u8], uid: u32, gids: &[u32]) -> bool {
        uid == 0
            || self.points.get(point).and_then(Option::as_ref).is_some_and(|folders| {
                folders.iter().all(|folder| crate::acl::grants(folder, uid, gids, crate::acl::EXECUTE))
            })
    }
}

impl Mount {
    /// Whether it is a btrfs subvolume that is mounted, and not a folder in one.
    pub fn is_subvolume(&self) -> bool {
        self.options
            .split(',')
            .filter_map(|o| o.strip_prefix("subvol="))
            .any(|path| unescape(path) == self.root)
    }
}

/// Whether `path` is `dir` or inside it (`dir` may end in a slash; the root holds everything).
pub fn path_holds(dir: &[u8], path: &[u8]) -> bool {
    let dir = dir.strip_suffix(b"/").unwrap_or(dir);
    path.starts_with(dir) && matches!(path.get(dir.len()), None | Some(b'/'))
}

/// Spaces and a few other bytes are written as three-digit octal escapes.
fn unescape(s: &str) -> Vec<u8> {
    let b = s.as_bytes();
    let mut out = Vec::with_capacity(b.len());
    let mut i = 0;
    while i < b.len() {
        let octal =
            b.get(i + 1..i + 4).filter(|d| b[i] == b'\\' && d.iter().all(|c| (b'0'..=b'7').contains(c)));
        match octal {
            Some(d) => {
                out.push(((d[0] - b'0') << 6) | ((d[1] - b'0') << 3) | (d[2] - b'0'));
                i += 4;
            }
            None => {
                out.push(b[i]);
                i += 1;
            }
        }
    }
    out
}

/// The mounts that somebody's visit made and that go away when nobody comes any more (autofs, a systemd automount), by their
/// mount point: the number of each in the table and its device. A look at a path on one counts as a visit.
pub fn on_demand(mountinfo: &str) -> std::collections::HashMap<Vec<u8>, (u64, String)> {
    let lines = mountinfo.lines().filter_map(|line| {
        let (left, right) = line.split_once(" - ")?;
        let left: Vec<&str> = left.split(' ').take(5).collect();
        let kind = right.split(' ').next()?;
        Some((left.first()?.parse().ok()?, *left.get(2)?, unescape(left.get(4)?), kind))
    });
    let lines: Vec<(u64, &str, Vec<u8>, &str)> = lines.collect();
    let watched: Vec<&[u8]> = lines.iter().filter(|l| l.3 == "autofs").map(|l| &l.2[..]).collect();
    let made = lines.iter().filter(|l| l.3 != "autofs" && watched.iter().any(|at| path_holds(at, &l.2)));
    made.map(|l| (l.2.clone(), (l.0, l.1.to_owned()))).collect()
}

/// Every mount, in the kernel's order (later mounts sit on top of earlier ones).
pub fn parse_mountinfo(mountinfo: &str) -> Vec<Mount> {
    let mut out: Vec<Mount> = Vec::new();
    for line in mountinfo.lines() {
        let Some((left, right)) = line.split_once(" - ") else { continue };
        let left: Vec<&str> = left.split(' ').collect();
        let mut right = right.split(' ');
        let (Some(fstype), Some(source)) = (right.next(), right.next()) else { continue };
        if left.len() < 5 {
            continue;
        }
        let mut options = right.next().unwrap_or_default().to_owned();
        if left.get(5).is_some_and(|own| own.split(',').any(|option| option == "idmapped")) {
            options += ",idmapped";
        }
        let m = Mount {
            root: unescape(left[3]),
            mount_point: unescape(left[4]),
            fstype: fstype.to_owned(),
            source: source.to_owned(),
            options,
        };
        if !out.contains(&m) {
            out.push(m);
        }
    }
    out
}

#[cfg(test)]
mod tests {
    #[test]
    fn mounts_made_by_a_visit_are_told_from_others() {
        let table = "30 1 0:40 / /mnt/usb\\040stick rw - autofs systemd-1 rw\n\
                     41 30 8:17 / /mnt/usb\\040stick rw - ext4 /dev/sdb1 rw\n\
                     42 1 8:33 / /mnt/usb rw - ext4 /dev/sdc1 rw\n";
        let made = super::on_demand(table);
        assert_eq!(made.len(), 1);
        assert_eq!(made[&b"/mnt/usb stick"[..]], (41, "8:17".to_owned()));
    }

    use super::*;

    #[test]
    fn a_mount_that_shows_other_owners_says_so() {
        let text =
            "41 1 8:1 / /a rw,noatime,idmapped - ext4 /dev/sda1 rw\n42 1 8:1 / /b rw - ext4 /dev/sda1 rw\n";
        let mapped: Vec<bool> = parse_mountinfo(text).iter().map(|m| m.has_option("idmapped")).collect();
        assert_eq!(mapped, [true, false]);
    }

    #[test]
    fn fields_and_escapes() {
        let text = "41 1 0:34 /@ / rw,noatime shared:1 - btrfs /dev/vda3 rw,subvol=/@\n\
                    80 41 8:1 /data /mnt/my\\040disk rw - ext4 /dev/sda1 rw\n\
                    garbage line\n";
        let m = parse_mountinfo(text);
        assert_eq!(m.len(), 2);
        assert_eq!(
            (&m[0].root[..], &m[0].mount_point[..], &m[0].fstype[..], &m[0].source[..]),
            (&b"/@"[..], &b"/"[..], "btrfs", "/dev/vda3")
        );
        assert_eq!((&m[1].root[..], &m[1].mount_point[..]), (&b"/data"[..], &b"/mnt/my disk"[..]));
        assert!(m[0].has_option("subvol=/@") && !m[0].has_option("subvol"));
    }

    #[test]
    fn paths_that_lead_into_a_mount_that_may_not_answer() {
        let away = |text: &str| Away::of(&parse_mountinfo(text));
        let away_of = away(
            "1 0 0:1 / / rw - btrfs /dev/a rw\n\
             2 1 0:2 / /mnt/nas rw - nfs4 nas:/ rw\n\
             3 2 0:3 / /mnt/nas/disk rw - ext4 /dev/b rw\n\
             4 1 0:4 / /home/a/phone rw - fuse.sshfs x rw\n\
             5 1 0:5 / /net rw - autofs x rw\n\
             6 1 0:6 / /tmp rw - tmpfs x rw\n",
        );
        for held in ["/mnt/nas", "/mnt/nas/a/b", "/mnt/nas/diskette", "/home/a/phone/x", "/net", "/net/host"]
        {
            assert!(away_of.holds(held.as_bytes()), "{held}");
        }
        for free in ["/", "/mnt", "/mnt/nas2", "/mnt/nas/disk", "/mnt/nas/disk/x", "/home/a", "/tmp/x"] {
            assert!(!away_of.holds(free.as_bytes()), "{free}");
        }
        assert_eq!(away_of.names_in(b"/mnt"), [b"nas"]);
        assert_eq!(away_of.names_in(b"/"), [b"net"]);
        assert!(away_of.names_in(b"/home").is_empty() && away_of.names_in(b"/mnt/nas").is_empty());
        // What is mounted on top is what is seen; a machine whose own root is on a server is not left out.
        assert!(away("1 0 0:1 / /a rw - nfs x rw\n2 1 0:2 / /a rw - ext4 /dev/a rw\n").is_empty());
        assert!(away("1 0 0:1 / / rw - nfs x rw\n").holds(b"/etc"));
    }
}
