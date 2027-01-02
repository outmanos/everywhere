//! On-disk index format, version 7. Built for load speed: a fixed header and
//! then each array as one block, so loading is a handful of large reads.
//!
//! ```text
//! magic "EVWIDX\0\0" | version u32 | byte-order mark u32 | entries u64 | name bytes u64 | omitted fields u32
//! name_off [u32; n+1] | parent [u32; n] | size [u64; n] | mtime [i64; n] | created, accessed, changed [i64; n] each
//! | attrs [u32; n] | recent [u32; n] | perm [u16; n]
//! (created, accessed and attrs are absent when the omitted mask, `index::omit`, names them)
//! | flags [u8; n] | names | owner table: count u32, then (uid u32, gid u32, mode u32) each
//! | access-list table: count u32, then (length u32, bytes) each
//! | access-list ids [u32; n]
//! ```
//! Integers are in the writer's native byte order; a file from a machine with the
//! other byte order is rejected. A loaded file is validated before use, so a
//! corrupt or hostile file gives an error, never a panic or an oversized allocation.
//! On disk a checksum follows (`savefile`); an index sent through a pipe has none.

use std::io::{self, Read, Write};
use std::path::Path;

use bytemuck::{cast_slice, cast_slice_mut};

use crate::columns::{Dates, Names, Paged, Sizes};
use crate::{Index, NO_PARENT, Perm, omit};

const MAGIC: [u8; 8] = *b"EVWIDX\0\0";
const VERSION: u32 = 8;
/// The version before the omitted-fields mask: the same layout with a 32-byte header and every field kept. Still read,
/// because a window's backend may get its index from an installed service of the previous version.
const VERSION_WITHOUT_MASK: u32 = 6;
const BYTE_ORDER: u32 = 0x0102_0304;
const HEADER_LEN: u64 = 36;

/// Bytes per entry in the fixed arrays: 4 (offsets) + 4 (parent) + 8 (size) + 4 times 8 (times) + 4 (attrs) + 4
/// (recent) + 2 (perm) + 1 (flags), less the fields left out.
fn entry_bytes(omitted: u32) -> u64 {
    let omitted = omitted as u8;
    59 - if omitted & omit::CREATED != 0 { 8 } else { 0 }
        - if omitted & omit::ACCESSED != 0 { 8 } else { 0 }
        - if omitted & omit::ATTRIBUTES != 0 { 4 } else { 0 }
        - if omitted & omit::SIZE != 0 { 8 } else { 0 }
        - if omitted & omit::MODIFIED != 0 { 8 } else { 0 }
}
/// How many values of an array go through memory at once.
const AT_ONCE: usize = 1 << 13;
/// Longest access control list a file may hold; the kernel caps xattrs at 64 KiB.
const MAX_ACL: usize = 64 * 1024;

fn bad(msg: &str) -> io::Error {
    io::Error::new(io::ErrorKind::InvalidData, format!("index file: {msg}"))
}

/// Writes `values` one after another.
fn write_each<T: bytemuck::NoUninit>(f: &mut impl Write, values: impl Iterator<Item = T>) -> io::Result<()> {
    let mut part = Vec::with_capacity(AT_ONCE);
    for value in values {
        part.push(value);
        if part.len() == AT_ONCE {
            f.write_all(cast_slice(&part))?;
            part.clear();
        }
    }
    f.write_all(cast_slice(&part))
}

fn read_all<T: bytemuck::Pod>(f: &mut impl Read, n: usize) -> io::Result<Vec<T>> {
    let mut values = vec![T::zeroed(); n];
    f.read_exact(cast_slice_mut(&mut values))?;
    Ok(values)
}

impl Index {
    /// Writes the index to `path`, replacing it atomically.
    pub fn save(&self, path: &Path) -> io::Result<()> {
        crate::savefile::save(path, |out| self.write_index(out))
    }

    pub fn index_bytes(&self) -> u64 {
        if !self.lists.is_empty() {
            return self.without_lists().index_bytes();
        }
        let acls: u64 = self.acls.iter().map(|acl| 4 + acl.len() as u64).sum();
        let labels: u64 = self.volume_labels.iter().map(|(_, label)| 6 + label.len() as u64).sum();
        HEADER_LEN
            + 8
            + self.len() as u64 * entry_bytes(u32::from(self.omitted))
            + self.names.bytes() as u64
            + self.perms.len() as u64 * 12
            + 4
            + acls
            + self.len() as u64 * 4
            + 4
            + labels
    }

    /// Without the entries of file lists: they would be read back with nothing to say who may see them.
    pub fn write_index(&self, mut f: impl Write) -> io::Result<()> {
        use std::collections::HashMap;
        let own;
        let this = if self.lists.is_empty() {
            self
        } else {
            own = self.without_lists();
            &own
        };
        f.write_all(&MAGIC)?;
        f.write_all(&VERSION.to_ne_bytes())?;
        f.write_all(&BYTE_ORDER.to_ne_bytes())?;
        f.write_all(&(this.len() as u64).to_ne_bytes())?;
        f.write_all(&(this.names.bytes() as u64).to_ne_bytes())?;
        f.write_all(&u32::from(this.omitted).to_ne_bytes())?;
        let mut start = 0u32;
        f.write_all(&start.to_ne_bytes())?;
        write_each(
            &mut f,
            (0..this.len()).map(|i| {
                start += this.names.get(i).len() as u32 + 1;
                start
            }),
        )?;
        f.write_all(cast_slice(&this.parent))?;
        write_each(&mut f, this.size.iter())?;
        write_each(&mut f, this.mtime.iter())?;
        write_each(&mut f, this.created.iter())?;
        write_each(&mut f, this.accessed.iter())?;
        write_each(&mut f, this.changed.iter())?;
        write_each(&mut f, this.attrs.iter())?;
        write_each(&mut f, this.recent.iter())?;
        write_each(&mut f, this.perm.iter())?;
        f.write_all(&this.flags)?;
        let mut part = Vec::with_capacity(1 << 17);
        for i in 0..this.len() {
            part.extend_from_slice(this.names.get(i));
            part.push(0);
            if part.len() >= 1 << 16 {
                f.write_all(&part)?;
                part.clear();
            }
        }
        f.write_all(&part)?;
        f.write_all(&(this.perms.len() as u32).to_ne_bytes())?;
        let table: Vec<u32> = this.perms.iter().flat_map(|p| [p.uid, p.gid, u32::from(p.mode)]).collect();
        f.write_all(cast_slice(&table))?;
        // The access lists in use, renumbered from 1 in this order, so lists that only removed
        // entries pointed at are not kept on disk and every id stays at or below the entry count.
        let mut remap: HashMap<u32, u32> = HashMap::new();
        let mut lists: Vec<&[u8]> = Vec::new();
        let mut ids: Vec<u32> = Vec::with_capacity(this.len());
        for slot in this.acl.iter() {
            if slot == 0 {
                ids.push(0);
                continue;
            }
            let id = match remap.get(&slot) {
                Some(&id) => id,
                None => {
                    let id = lists.len() as u32 + 1;
                    lists.push(this.acls[slot as usize - 1].as_slice());
                    remap.insert(slot, id);
                    id
                }
            };
            ids.push(id);
        }
        f.write_all(&(lists.len() as u32).to_ne_bytes())?;
        for acl in &lists {
            f.write_all(&(acl.len() as u32).to_ne_bytes())?;
            f.write_all(acl)?;
        }
        f.write_all(cast_slice(&ids))?;
        // The file system labels of the roots.
        f.write_all(&(this.volume_labels.len() as u32).to_ne_bytes())?;
        for (root, label) in &this.volume_labels {
            f.write_all(&root.to_ne_bytes())?;
            f.write_all(&(label.len() as u16).to_ne_bytes())?;
            f.write_all(label.as_bytes())?;
        }
        Ok(())
    }

    pub fn load(path: &Path) -> io::Result<Index> {
        crate::savefile::load_with(path, |from, len| Self::read_index(from, len))
    }

    pub fn read_index(mut f: impl Read, file_len: u64) -> io::Result<Index> {
        let mut h = [0u8; HEADER_LEN as usize];
        f.read_exact(&mut h[..32]).map_err(|_| bad("too short"))?;
        let u32_at = |i: usize| u32::from_ne_bytes([h[i], h[i + 1], h[i + 2], h[i + 3]]);
        let u64_at = |i: usize| {
            let mut b = [0u8; 8];
            b.copy_from_slice(&h[i..i + 8]);
            u64::from_ne_bytes(b)
        };
        if h[..8] != MAGIC {
            return Err(bad("not an Everywhere index"));
        }
        if u32_at(12) != BYTE_ORDER {
            return Err(bad("written with a different byte order"));
        }
        let header_len = match u32_at(8) {
            VERSION => HEADER_LEN,
            VERSION_WITHOUT_MASK => 32,
            _ => return Err(bad("unsupported version")),
        };
        let (n, names_len) = (u64_at(16), u64_at(24));
        let mut mask = [0u8; 4];
        if header_len == HEADER_LEN {
            f.read_exact(&mut mask).map_err(|_| bad("too short"))?;
        }
        let omitted = u32::from_ne_bytes(mask);
        if n >= u64::from(u32::MAX) - 1
            || names_len > u64::from(u32::MAX)
            || omitted & !u32::from(omit::ALL) != 0
        {
            return Err(bad("counts out of range"));
        }
        // 4 (offsets) + 4 (parent) + 8 (size) + 4 times 8 (times) + 4 (attrs) + 4 (recent) + 2 (perm) + 1 (flags) bytes per entry,
        // then the owner table: a count and up to 65536 rows of 12 bytes.
        let fixed = header_len + 4 + n * entry_bytes(omitted) + names_len + 4;
        if file_len < fixed {
            return Err(bad("size does not match its header"));
        }
        let n = n as usize;
        let omitted = omitted as u8;
        let kept = |field: u8| if omitted & field != 0 { 0 } else { n };
        let mut idx = Index {
            parent: vec![0; n],
            size: Default::default(),
            mtime: Default::default(),
            created: Default::default(),
            accessed: Default::default(),
            changed: Default::default(),
            attrs: Default::default(),
            recent: Default::default(),
            omitted,
            flags: vec![0; n],
            perm: Default::default(),
            perms: Vec::new(),
            acl: Default::default(),
            acls: Vec::new(),
            volume_labels: Vec::new(),
            lists: Vec::new(),
            network: Vec::new(),
            away: Default::default(),
            reach: None,
            names: Default::default(),
            derived: Default::default(),
            children: None,
            long_paths: 0, // counted when the drives are read again
        };
        let mut starts = vec![0u32; n + 1];
        f.read_exact(cast_slice_mut(&mut starts))?;
        f.read_exact(cast_slice_mut(&mut idx.parent))?;
        idx.size = Sizes::of(&read_all(&mut f, kept(omit::SIZE))?);
        idx.mtime = Dates::of(&read_all(&mut f, kept(omit::MODIFIED))?);
        idx.created = Dates::of(&read_all(&mut f, kept(omit::CREATED))?);
        idx.accessed = Dates::of(&read_all(&mut f, kept(omit::ACCESSED))?);
        idx.changed = Dates::of(&read_all(&mut f, n)?);
        idx.attrs = Paged::of(&read_all(&mut f, kept(omit::ATTRIBUTES))?);
        idx.recent = Paged::of(&read_all(&mut f, n)?);
        idx.perm = Paged::of(&read_all(&mut f, n)?);
        f.read_exact(&mut idx.flags)?;
        let mut names = vec![0u8; names_len as usize];
        f.read_exact(&mut names)?;
        if starts[0] != 0 || starts[n] as usize != names.len() {
            return Err(bad("name table bounds"));
        }
        for at in starts.windows(2) {
            let (a, b) = (at[0], at[1]);
            if b <= a || b as usize > names.len() || names[b as usize - 1] != 0 {
                return Err(bad("name table entry"));
            }
        }
        idx.names = Names::of_pool(&names, &starts).ok_or_else(|| bad("names do not fit"))?;
        drop((names, starts));
        let mut count = [0u8; 4];
        f.read_exact(&mut count)?;
        let perm_rows = u32::from_ne_bytes(count) as usize;
        if perm_rows > 65536 {
            return Err(bad("owner table size"));
        }
        let mut used = fixed + (perm_rows as u64) * 12 + 4 + (n as u64) * 4;
        if used > file_len {
            return Err(bad("size does not match its header"));
        }
        let mut table = vec![0u32; perm_rows * 3];
        f.read_exact(cast_slice_mut(&mut table))?;
        idx.perms = table
            .as_chunks::<3>()
            .0
            .iter()
            .map(|r| Perm { uid: r[0], gid: r[1], mode: r[2] as u16 })
            .collect();
        f.read_exact(&mut count)?;
        let acl_count = u32::from_ne_bytes(count) as usize;
        // After the renumbering `write_index` does, no more lists than entries can be in use.
        if acl_count > n {
            return Err(bad("access list count"));
        }
        for _ in 0..acl_count {
            let mut length = [0u8; 4];
            f.read_exact(&mut length)?;
            let length = u32::from_ne_bytes(length) as usize;
            if length == 0 || length > MAX_ACL {
                return Err(bad("access list length"));
            }
            used = used.saturating_add(4 + length as u64);
            if used > file_len {
                return Err(bad("size does not match its header"));
            }
            let mut acl = vec![0; length];
            f.read_exact(&mut acl)?;
            idx.acls.push(acl);
        }
        idx.acl = Paged::of(&read_all(&mut f, n)?);
        // The file system labels of the roots.
        let mut count = [0u8; 4];
        f.read_exact(&mut count).map_err(|_| bad("volume labels"))?;
        used = used.saturating_add(4);
        for _ in 0..u32::from_ne_bytes(count) {
            let mut head = [0u8; 6];
            f.read_exact(&mut head).map_err(|_| bad("volume label"))?;
            let root = u32::from_ne_bytes([head[0], head[1], head[2], head[3]]);
            let len = u16::from_ne_bytes([head[4], head[5]]) as usize;
            used = used.saturating_add(6 + len as u64);
            if used > file_len || root as usize >= n || len == 0 || len > 255 {
                return Err(bad("volume label"));
            }
            let mut label = vec![0u8; len];
            f.read_exact(&mut label).map_err(|_| bad("volume label"))?;
            let Ok(label) = String::from_utf8(label) else {
                return Err(bad("volume label encoding"));
            };
            if idx.parent[root as usize] != NO_PARENT {
                return Err(bad("volume label root"));
            }
            idx.volume_labels.push((root, label.into()));
        }
        if used != file_len {
            return Err(bad("size does not match its header"));
        }
        if idx.acl.iter().any(|slot| slot as usize > acl_count) {
            return Err(bad("access list reference"));
        }

        for i in 0..n {
            let p = idx.parent[i];
            if p != NO_PARENT && p as usize >= i {
                return Err(bad("parent link"));
            }
            if usize::from(idx.perm.at(i)) >= perm_rows {
                return Err(bad("owner reference"));
            }
        }
        Ok(idx.finish())
    }
}

#[cfg(test)]
mod tests {
    use super::VERSION_WITHOUT_MASK;
    use crate::{FLAG_DIR, Index, IndexBuilder, NO_PARENT, Perm, SearchOptions};

    fn tmp(name: &str) -> std::path::PathBuf {
        std::env::temp_dir().join(format!("everywhere-store-{}-{name}", std::process::id()))
    }

    fn sample() -> Index {
        let mut b = IndexBuilder::new();
        let root = b.push(b"root", NO_PARENT, 0, 1, FLAG_DIR).unwrap();
        b.volume_label(root, "Sample");
        b.push(b"Alpha.txt", root, 10, 2, 0).unwrap();
        b.push("b\u{e9}ta".as_bytes(), root, u64::MAX, -3, 0).unwrap();
        b.build()
    }

    #[test]
    fn round_trip() {
        let path = tmp("roundtrip");
        let a = sample();
        a.save(&path).unwrap();
        let b = Index::load(&path).unwrap();
        std::fs::remove_file(&path).unwrap();
        assert_eq!(b.len(), 3);
        for id in 0..3 {
            assert_eq!(a.name(id), b.name(id));
            assert_eq!(
                (a.parent(id), a.size(id), a.mtime(id), a.is_dir(id)),
                (b.parent(id), b.size(id), b.mtime(id), b.is_dir(id))
            );
        }
        assert_eq!(b.search("alpha", SearchOptions::default()), [1]);
        assert_eq!(b.volume_label(1), Some("Sample"));
    }

    #[test]
    fn left_out_fields_are_not_saved_and_are_read_from_the_disk() {
        // A real folder, so the values left out can be read back from it.
        let dir = tmp("omit-tree");
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(dir.join("sub")).unwrap();
        std::fs::write(dir.join("sub").join("f.txt"), b"x").unwrap();
        let (full, _) = crate::walk(&dir, &crate::WalkOptions::default()).unwrap();
        let file = (0..full.len() as u32).find(|&id| full.name(id) == b"f.txt").unwrap();
        let path = tmp("omit");
        full.save(&path).unwrap();
        let whole = std::fs::metadata(&path).unwrap().len();
        let mut part = full.clone();
        assert!(!part.omit(crate::omit::CREATED | crate::omit::ATTRIBUTES));
        part.save(&path).unwrap();
        assert_eq!(std::fs::metadata(&path).unwrap().len(), whole - 12 * full.len() as u64);
        let back = Index::load(&path).unwrap();
        std::fs::remove_file(&path).unwrap();
        assert_eq!(back.omitted(), crate::omit::CREATED | crate::omit::ATTRIBUTES);
        assert!(back.created.len() == 0 && back.attrs.len() == 0 && back.accessed.len() == full.len());
        assert_eq!(back.created(file), full.created(file));
        assert_eq!(back.attributes(file), full.attributes(file));
        assert_eq!(back.accessed(file), full.accessed(file));
        // A copy leaves them out too, and turning one back on needs a new scan.
        let copy = back.compact();
        assert_eq!(copy.omitted(), back.omitted());
        let mut again = back.clone();
        assert!(again.omit(crate::omit::ATTRIBUTES));
        // Size and date modified too (Everything's smallest memory recipe).
        let mut smallest = full.clone();
        assert!(!smallest.omit(crate::omit::SIZE | crate::omit::MODIFIED));
        smallest.save(&path).unwrap();
        assert_eq!(std::fs::metadata(&path).unwrap().len(), whole - 16 * full.len() as u64);
        let back = Index::load(&path).unwrap();
        std::fs::remove_file(&path).unwrap();
        assert!(back.size.is_empty() && back.mtime.len() == 0);
        assert_eq!((back.size(file), back.mtime(file)), (full.size(file), full.mtime(file)));
        let copy = back.compact();
        assert_eq!(
            (copy.omitted(), copy.size(file), copy.mtime(file)),
            (back.omitted(), 1, full.mtime(file))
        );
        std::fs::remove_dir_all(&dir).unwrap();
    }

    #[test]
    fn owners_and_permissions_round_trip() {
        let path = tmp("perms");
        let mut b = IndexBuilder::new();
        let root =
            b.push_with(b"r", NO_PARENT, 0, 0, FLAG_DIR, Perm { uid: 0, gid: 0, mode: 0o755 }).unwrap();
        let a = b.push_with(b"a", root, 1, 0, 0, Perm { uid: 1000, gid: 100, mode: 0o640 }).unwrap();
        let c = b.push_with(b"c", root, 1, 0, 0, Perm { uid: u32::MAX, gid: 7, mode: 0o7777 }).unwrap();
        b.push_with(b"d", root, 1, 0, 0, Perm { uid: 1000, gid: 100, mode: 0o640 }).unwrap();
        let before = b.build();
        before.save(&path).unwrap();
        let after = Index::load(&path).unwrap();
        std::fs::remove_file(&path).unwrap();
        assert_eq!(after.perms.len(), 3); // the repeated combination is stored once
        for id in [root, a, c, 3] {
            assert_eq!(after.perm(id), before.perm(id));
        }
        assert_eq!(after.perm(c), Perm { uid: u32::MAX, gid: 7, mode: 0o7777 });
    }

    #[test]
    fn access_lists_round_trip() {
        let path = tmp("acls");
        // Version 2, then (tag, permissions, id): owner rwx, named user 12345 r-x, mask r-x, other none.
        let mut acl = 2u32.to_le_bytes().to_vec();
        for (tag, perm, id) in
            [(1u16, 7u16, u32::MAX), (2, 5, 12345), (0x10, 5, u32::MAX), (0x20, 0, u32::MAX)]
        {
            acl.extend_from_slice(&tag.to_le_bytes());
            acl.extend_from_slice(&perm.to_le_bytes());
            acl.extend_from_slice(&id.to_le_bytes());
        }
        let mut b = IndexBuilder::new();
        let root = b.push(b"r", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
        let a =
            b.push_full_acl(b"a", root, 0, 0, FLAG_DIR, Perm::OPEN, Default::default(), Some(&acl)).unwrap();
        let c =
            b.push_full_acl(b"c", root, 0, 0, FLAG_DIR, Perm::OPEN, Default::default(), Some(&acl)).unwrap();
        b.push(b"d", root, 0, 0, 0).unwrap();
        let before = b.build();
        assert_eq!(before.acls.len(), 1, "the two directories share one list");
        before.save(&path).unwrap();
        assert_eq!(
            before.index_bytes() + crate::savefile::END_LEN as u64,
            std::fs::metadata(&path).unwrap().len()
        );
        let after = Index::load(&path).unwrap();
        std::fs::remove_file(&path).unwrap();
        assert_eq!(after.acl(a), Some(acl.as_slice()));
        assert_eq!(after.acl(c), Some(acl.as_slice()));
        assert_eq!(after.acl(root), None);
        assert_eq!(after.acl(3), None);
        assert_eq!(after.acls.len(), 1);
        // A list no entry points at is not written, and the file says exactly how large it is.
        let mut b = IndexBuilder::new();
        let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
        b.push_full_acl(b"x", root, 0, 0, FLAG_DIR, Perm::OPEN, Default::default(), Some(&acl)).unwrap();
        let idx = b.build();
        let (idx, _) = idx.apply(&[crate::Change::Remove { path: b"/x".to_vec() }]);
        let compact = idx.compact();
        compact.save(&path).unwrap();
        assert_eq!(
            compact.index_bytes() + crate::savefile::END_LEN as u64,
            std::fs::metadata(&path).unwrap().len()
        );
        assert_eq!(Index::load(&path).unwrap().acls.len(), 0);
        std::fs::remove_file(&path).unwrap();
    }
    #[test]
    fn a_version_6_file_is_still_read() {
        let path = tmp("v6");
        let a = sample();
        // Version 6: the same file without the omitted-fields mask, and no checksum.
        let mut bytes = Vec::new();
        a.write_index(&mut bytes).unwrap();
        bytes[8..12].copy_from_slice(&VERSION_WITHOUT_MASK.to_ne_bytes());
        bytes.drain(32..36);
        std::fs::write(&path, &bytes).unwrap();
        let b = Index::load(&path).unwrap();
        std::fs::remove_file(&path).unwrap();
        assert_eq!(b.len(), a.len());
        assert_eq!(b.omitted(), 0);
        for id in 0..a.len() as u32 {
            assert_eq!((a.name(id), a.size(id), a.created(id)), (b.name(id), b.size(id), b.created(id)));
        }
    }

    #[test]
    fn empty_index_round_trips() {
        let path = tmp("empty");
        IndexBuilder::new().build().save(&path).unwrap();
        assert!(Index::load(&path).unwrap().is_empty());
        std::fs::remove_file(&path).unwrap();
    }

    #[test]
    fn corrupt_files_are_rejected() {
        let path = tmp("corrupt");
        // Without the checksum, which would refuse them all before the reader's own checks.
        let mut good = Vec::new();
        sample().write_index(&mut good).unwrap();
        // Truncation, a wrong magic, a huge entry count, and a forward parent link.
        let mut cases = vec![good[..good.len() - 1].to_vec(), good[..10].to_vec(), Vec::new()];
        let mut c = good.clone();
        c[0] = b'X';
        cases.push(c);
        let mut c = good.clone();
        c[16..24].copy_from_slice(&u64::MAX.to_ne_bytes());
        cases.push(c);
        let mut c = good.clone();
        let parent0 = 36 + 4 * 4; // header + name_off[4]
        c[parent0..parent0 + 4].copy_from_slice(&2u32.to_ne_bytes());
        cases.push(c);
        let mut c = good.clone();
        c[36 + 4..36 + 8].copy_from_slice(&0u32.to_ne_bytes()); // name_off[1] = 0: empty slot
        cases.push(c);
        let mut c = good.clone();
        c[36 + 4..36 + 8].copy_from_slice(&u32::MAX.to_ne_bytes());
        cases.push(c);
        // An omitted-fields mask naming fields that do not exist.
        let mut c = good.clone();
        c[32..36].copy_from_slice(&0x80u32.to_ne_bytes());
        cases.push(c);
        for (k, bytes) in cases.iter().enumerate() {
            std::fs::write(&path, bytes).unwrap();
            assert!(Index::load(&path).is_err(), "case {k} was accepted");
        }
        std::fs::remove_file(&path).unwrap();
    }
}
