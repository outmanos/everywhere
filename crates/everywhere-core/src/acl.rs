//! POSIX access control lists, as the `system.posix_acl_access` attribute stores them, and the question
//! of whether a caller may read a file, or list and enter a directory, under one. Mode bits alone
//! cannot say: `user:bob:---` takes a file away from one person whatever the group and other bits
//! allow, and `user:bob:r-x` lets that person into a directory the mode bits close.

const USER_OBJ: u16 = 0x01;
const USER: u16 = 0x02;
const GROUP_OBJ: u16 = 0x04;
const GROUP: u16 = 0x08;
const MASK: u16 = 0x10;
const OTHER: u16 = 0x20;
/// Permission bits, as an ACL entry stores them.
pub const WRITE: u16 = 2;
/// Permission bits, as an ACL entry stores them.
pub const READ: u16 = 4;
/// Permission bits, as an ACL entry stores them.
pub const EXECUTE: u16 = 1;
/// What listing a directory and entering it needs.
pub const LIST_AND_ENTER: u16 = READ | EXECUTE;

/// The attribute that holds a file's access ACL.
pub const ACL_ATTRIBUTE: &str = "system.posix_acl_access";

struct Entry {
    tag: u16,
    perm: u16,
    id: u32,
}

/// The entries of an ACL attribute; `None` when it is not one (wrong version, odd length, unknown tag).
fn parse(bytes: &[u8]) -> Option<Vec<Entry>> {
    if bytes.len() < 4 || bytes.len() > 4 + 8 * 1024 || !(bytes.len() - 4).is_multiple_of(8) {
        return None;
    }
    if u32::from_le_bytes(bytes[..4].try_into().ok()?) != 2 {
        return None;
    }
    let mut out = Vec::new();
    for e in bytes[4..].as_chunks::<8>().0 {
        let entry = Entry {
            tag: u16::from_le_bytes([e[0], e[1]]),
            perm: u16::from_le_bytes([e[2], e[3]]),
            id: u32::from_le_bytes([e[4], e[5], e[6], e[7]]),
        };
        if !matches!(entry.tag, USER_OBJ | USER | GROUP_OBJ | GROUP | MASK | OTHER) {
            return None;
        }
        out.push(entry);
    }
    Some(out)
}

/// Whether the ACL lets user `uid`, in groups `gids`, use a file owned by `owner` (user, group) with
/// every permission bit in `need` (a mask of `READ`, `WRITE` and `EXECUTE`). `None` if the attribute
/// cannot be read as an ACL, in which case the caller falls back on the mode bits. Follows the order
/// POSIX gives: the owner, a named user, the owning group and named groups, everyone else.
pub fn allows(acl: &[u8], owner: (u32, u32), uid: u32, gids: &[u32], need: u16) -> Option<bool> {
    let entries = parse(acl)?;
    let grants = |perm: u16| perm & need == need;
    if uid == 0 {
        return Some(true);
    }
    let find = |tag: u16| entries.iter().find(|e| e.tag == tag);
    let mask = find(MASK).map_or(0o7, |e| e.perm);
    if uid == owner.0 {
        return Some(find(USER_OBJ).is_some_and(|e| grants(e.perm)));
    }
    if let Some(e) = entries.iter().find(|e| e.tag == USER && e.id == uid) {
        return Some(grants(e.perm & mask));
    }
    // The group class: the owning group and every named group the caller is in. If any of them is a
    // match, the caller is granted what one of them grants; if none grants it, the caller is refused.
    let mut matched = false;
    let mut granted = false;
    if gids.contains(&owner.1)
        && let Some(e) = find(GROUP_OBJ)
    {
        matched = true;
        granted |= grants(e.perm & mask);
    }
    for e in entries.iter().filter(|e| e.tag == GROUP && gids.contains(&e.id)) {
        matched = true;
        granted |= grants(e.perm & mask);
    }
    if matched {
        return Some(granted);
    }
    Some(find(OTHER).is_some_and(|e| grants(e.perm)))
}

/// The owner and mode of a file or folder, with its access control list if it has one.
pub type Rights = (crate::Perm, Option<Vec<u8>>);

/// Whether these rights give the caller every permission in `need`: by the list, and without one by the mode bits.
pub(crate) fn grants((perm, acl): &Rights, uid: u32, gids: &[u32], need: u16) -> bool {
    if uid == 0 {
        return true;
    }
    let bits = if uid == perm.uid {
        perm.mode >> 6
    } else if gids.contains(&perm.gid) {
        perm.mode >> 3
    } else {
        perm.mode
    };
    acl.as_ref()
        .and_then(|acl| allows(acl, (perm.uid, perm.gid), uid, gids, need))
        .unwrap_or(bits & need == need)
}

/// The rights of every folder above `path`, the nearest first, and that nearest folder, held open. They are read on one
/// way down (`everywhere_sys::folders_above`).
#[cfg(target_os = "linux")]
pub fn rights_above(path: &std::path::Path) -> std::io::Result<(Vec<Rights>, std::fs::File)> {
    let mut folders = Vec::new();
    let nearest = everywhere_sys::folders_above(path, |folder| {
        let perm = crate::walk::perm_of(&folder.metadata()?);
        folders.push((perm, everywhere_sys::read_folder_xattr(folder, ACL_ATTRIBUTE)?));
        Ok(())
    })?;
    folders.reverse();
    Ok((folders, nearest))
}

/// Whether the ACL lets the caller read a file: `allows` with only the read bit.
pub fn allows_read(acl: &[u8], owner: (u32, u32), uid: u32, gids: &[u32]) -> Option<bool> {
    allows(acl, owner, uid, gids, READ)
}

/// The rights of an open file, from the file itself and not by a path, which may be another one's by now.
#[cfg(target_os = "linux")]
fn rights_of(file: &std::fs::File) -> std::io::Result<Rights> {
    Ok((crate::walk::perm_of(&file.metadata()?), everywhere_sys::read_file_xattr(file, ACL_ATTRIBUTE)?))
}

/// Whether the caller may read this open file, going by the file alone.
#[cfg(target_os = "linux")]
pub fn may_read(file: &std::fs::File, uid: u32, gids: &[u32]) -> bool {
    rights_of(file).is_ok_and(|rights| grants(&rights, uid, gids, READ))
}

/// Whether nobody is kept from reading this open file whom `perm`, what the index has of it, lets read it. (An access
/// control list is asked for besides, whenever something of the file is shown.)
#[cfg(target_os = "linux")]
pub fn as_open_as(file: &std::fs::File, perm: crate::Perm) -> bool {
    file.metadata().is_ok_and(|md| {
        let now = crate::walk::perm_of(&md);
        let same = (now.uid, now.gid) == (perm.uid, perm.gid);
        now.mode & 0o444 == 0o444 || same && perm.mode & 0o444 & !now.mode == 0
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    /// An ACL attribute with these (tag, permissions, id) entries.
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

    #[test]
    fn the_posix_order_decides() {
        // Owner 1000/100: rw-; user bob (2000) denied; group 100 r--; named group 300 rw-; mask r--; other r--.
        let a = acl(&[
            (USER_OBJ, 6, NONE),
            (USER, 0, 2000),
            (GROUP_OBJ, 4, NONE),
            (GROUP, 6, 300),
            (MASK, 4, NONE),
            (OTHER, 4, NONE),
        ]);
        let owner = (1000, 100);
        assert_eq!(allows_read(&a, owner, 1000, &[100]), Some(true)); // the owner
        assert_eq!(allows_read(&a, owner, 2000, &[]), Some(false)); // bob is named: no, though other allows
        assert_eq!(allows_read(&a, owner, 3000, &[100]), Some(true)); // the owning group
        assert_eq!(allows_read(&a, owner, 3000, &[300]), Some(true)); // a named group (rw- masked to r--)
        assert_eq!(allows_read(&a, owner, 3000, &[999]), Some(true)); // everyone else: other r--
        assert_eq!(allows_read(&a, owner, 0, &[]), Some(true)); // root
        // A user who is a named user matches before any group, so group membership does not rescue them.
        assert_eq!(allows_read(&a, owner, 2000, &[100, 300]), Some(false));
        // The mask takes away what a group entry has.
        let masked = acl(&[
            (USER_OBJ, 6, NONE),
            (GROUP_OBJ, 4, NONE),
            (GROUP, 6, 300),
            (MASK, 0, NONE),
            (OTHER, 4, NONE),
        ]);
        assert_eq!(allows_read(&masked, owner, 3000, &[300]), Some(false));
        assert_eq!(allows_read(&masked, owner, 3000, &[100]), Some(false));
        assert_eq!(allows_read(&masked, owner, 3000, &[]), Some(true)); // other is not masked
        // In a group class where one entry grants it, the caller is in.
        let two = acl(&[
            (USER_OBJ, 6, NONE),
            (GROUP_OBJ, 0, NONE),
            (GROUP, 4, 300),
            (MASK, 7, NONE),
            (OTHER, 0, NONE),
        ]);
        assert_eq!(allows_read(&two, owner, 3000, &[100, 300]), Some(true));
        assert_eq!(allows_read(&two, owner, 3000, &[100]), Some(false));
        assert_eq!(allows_read(&two, owner, 3000, &[]), Some(false));
    }

    #[test]
    fn entering_a_directory_needs_read_and_execute_together() {
        // Only `x`: a caller may pass through but not list.
        let through = acl(&[
            (USER_OBJ, 7, NONE),
            (USER, 1, 2000),
            (GROUP_OBJ, 5, NONE),
            (MASK, 7, NONE),
            (OTHER, 1, NONE),
        ]);
        let owner = (1000, 100);
        assert_eq!(allows(&through, owner, 2000, &[], READ), Some(false));
        assert_eq!(allows(&through, owner, 2000, &[], LIST_AND_ENTER), Some(false));
        assert_eq!(allows(&through, owner, 2000, &[], EXECUTE), Some(true));
        // Only `r`: a caller may read names but not enter.
        let names = acl(&[
            (USER_OBJ, 7, NONE),
            (USER, 4, 2000),
            (GROUP_OBJ, 5, NONE),
            (MASK, 7, NONE),
            (OTHER, 4, NONE),
        ]);
        assert_eq!(allows(&names, owner, 2000, &[], LIST_AND_ENTER), Some(false));
        assert_eq!(allows(&names, owner, 2000, &[], READ), Some(true));
        // Both: in.
        let open = acl(&[
            (USER_OBJ, 7, NONE),
            (USER, 5, 2000),
            (GROUP_OBJ, 5, NONE),
            (MASK, 7, NONE),
            (OTHER, 0, NONE),
        ]);
        assert_eq!(allows(&open, owner, 2000, &[], LIST_AND_ENTER), Some(true));
        assert_eq!(allows(&open, owner, 3000, &[], LIST_AND_ENTER), Some(false));
    }

    #[test]
    fn a_named_user_grant_opens_a_directory_the_mode_bits_close() {
        // Mode would say 0700; the ACL names bob with r-x.
        let a = acl(&[
            (USER_OBJ, 7, NONE),
            (USER, 5, 2000),
            (GROUP_OBJ, 0, NONE),
            (MASK, 5, NONE),
            (OTHER, 0, NONE),
        ]);
        assert_eq!(allows(&a, (1000, 100), 2000, &[], LIST_AND_ENTER), Some(true));
    }

    #[test]
    fn a_named_user_deny_closes_a_directory_the_mode_bits_open() {
        // Mode would say 0777; bob is named with nothing.
        let a = acl(&[
            (USER_OBJ, 7, NONE),
            (USER, 0, 2000),
            (GROUP_OBJ, 7, NONE),
            (MASK, 7, NONE),
            (OTHER, 7, NONE),
        ]);
        assert_eq!(allows(&a, (1000, 100), 2000, &[], LIST_AND_ENTER), Some(false));
        assert_eq!(allows(&a, (1000, 100), 3000, &[], LIST_AND_ENTER), Some(true));
    }

    #[test]
    fn something_that_is_not_an_acl_is_not_trusted() {
        assert_eq!(allows_read(b"", (1, 1), 5, &[]), None);
        assert_eq!(allows_read(b"\x01\0\0\0", (1, 1), 5, &[]), None); // version 1
        let mut odd = acl(&[(USER_OBJ, 6, NONE)]);
        odd.push(0);
        assert_eq!(allows_read(&odd, (1, 1), 5, &[]), None);
        assert_eq!(allows_read(&acl(&[(0x99, 6, 0)]), (1, 1), 5, &[]), None);
        assert_eq!(allows_read(&vec![0u8; 100_000], (1, 1), 5, &[]), None);
    }
}
