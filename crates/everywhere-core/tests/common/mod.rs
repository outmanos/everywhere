//! Helpers shared by the file system image tests: build a source tree, list it,
//! and compare the listing with an index.
#![allow(dead_code)]

use std::collections::BTreeMap;
use std::fs;
use std::os::unix::fs::MetadataExt;
use std::path::{Path, PathBuf};
use std::process::Command;

use everywhere_core::Index;

const UNIX_EPOCH_FILETIME: i64 = 116_444_736_000_000_000;

/// relative path -> (is directory, size, mtime in unix seconds, uid, gid, permission bits)
pub type Listing = BTreeMap<String, (bool, u64, i64, u32, u32, u16)>;

pub fn scratch(name: &str) -> PathBuf {
    let dir = std::env::temp_dir().join(format!("everywhere-fs-{}-{name}", std::process::id()));
    let _ = fs::remove_dir_all(&dir);
    fs::create_dir_all(&dir).unwrap();
    dir
}

/// Runs an image-building tool. Returns false when it is missing or too old for `args`,
/// which skips the test unless `EVERYWHERE_FS_TOOLS_REQUIRED` is set.
pub fn run_mkfs(tool: &str, args: &[&str]) -> bool {
    let skip = |why: &str| {
        assert!(std::env::var_os("EVERYWHERE_FS_TOOLS_REQUIRED").is_none(), "{tool} {why}");
        eprintln!("skipped: {tool} {why}");
        false
    };
    match Command::new(tool).args(args).output() {
        Ok(out) if out.status.success() => true,
        Ok(out) => {
            let err = String::from_utf8_lossy(&out.stderr).into_owned();
            let unsupported = ["unrecognized option", "invalid option", "Invalid filesystem option"];
            if unsupported.iter().any(|u| err.contains(u)) {
                return skip(&format!("does not support {args:?}"));
            }
            panic!("{tool} {args:?} failed: {err}")
        }
        Err(_) => skip("is not installed"),
    }
}

/// Like `run_mkfs`, for tools where any failure means the tool cannot build this
/// variant here (old version, feature disabled); the reader is not involved.
pub fn run_mkfs_lenient(tool: &str, args: &[&str]) -> bool {
    match Command::new(tool).args(args).output() {
        Ok(out) if out.status.success() => true,
        Ok(out) => {
            assert!(std::env::var_os("EVERYWHERE_FS_TOOLS_REQUIRED").is_none(), "{tool} {args:?} failed");
            eprintln!("skipped: {tool} {args:?}: {}", String::from_utf8_lossy(&out.stderr).trim());
            false
        }
        Err(_) => run_mkfs(tool, args),
    }
}

pub fn on_disk(root: &Path) -> Listing {
    fn visit(root: &Path, dir: &Path, out: &mut Listing) {
        for entry in fs::read_dir(dir).unwrap() {
            let path = entry.unwrap().path();
            let md = fs::symlink_metadata(&path).unwrap();
            let rel = path.strip_prefix(root).unwrap().to_str().unwrap().to_owned();
            out.insert(
                rel,
                (md.is_dir(), md.len(), md.mtime(), md.uid(), md.gid(), (md.mode() & 0o7777) as u16),
            );
            if md.is_dir() {
                visit(root, &path, out);
            }
        }
    }
    let mut out = Listing::new();
    visit(root, root, &mut out);
    out
}

pub fn indexed(idx: &Index, root: &str) -> Listing {
    let mut out = Listing::new();
    for id in 1..idx.len() as u32 {
        let path = idx.path_lossy(id);
        let rel = path.strip_prefix(root).unwrap_or_else(|| panic!("{path} is outside {root}")).to_owned();
        let secs = (idx.mtime(id) - UNIX_EPOCH_FILETIME).div_euclid(10_000_000);
        let p = idx.perm(id);
        let entry = (idx.is_dir(id), idx.size(id), secs, p.uid, p.gid, p.mode);
        assert!(out.insert(rel, entry).is_none(), "{path} is indexed twice");
    }
    out
}

pub fn assert_same(got: &Listing, want: &Listing) {
    let missing: Vec<_> = want.keys().filter(|k| !got.contains_key(*k)).take(10).collect();
    let extra: Vec<_> = got.keys().filter(|k| !want.contains_key(*k)).take(10).collect();
    assert!(
        missing.is_empty() && extra.is_empty(),
        "missing from index: {missing:?}; not on disk: {extra:?}"
    );
    for (path, &(is_dir, size, mtime, uid, gid, mode)) in want {
        let (got_dir, got_size, got_mtime, got_uid, got_gid, got_mode) = got[path];
        assert_eq!((got_uid, got_gid, got_mode), (uid, gid, mode), "owner and mode of {path}");
        assert_eq!(got_dir, is_dir, "type of {path}");
        if !is_dir {
            assert_eq!(got_size, size, "size of {path}");
        }
        assert_eq!(got_mtime, mtime, "mtime of {path}");
    }
}

/// Access times (unix seconds) given to two files by `build_tree`.
pub const ACCESSED_SMALL: u64 = 1_620_000_123;
pub const ACCESSED_BIG: u64 = 1_500_000_456;

/// Checks the dates beyond the last-write time: the access times set by `build_tree` come
/// back exactly, and, when the file system keeps them, creation and change times are recent
/// (the image was just made). A file system that may not keep a creation time passes
/// `has_created` false, and then a zero is accepted. `keeps_access` is false when the image
/// builder does not copy the access time from the source.
pub fn assert_stamps(idx: &Index, root: &str, has_created: bool, keeps_access: bool) {
    let now = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_secs() as i64;
    let secs = |t: i64| (t - UNIX_EPOCH_FILETIME).div_euclid(10_000_000);
    for (name, accessed) in [("docs/small.txt", ACCESSED_SMALL), ("docs/big.bin", ACCESSED_BIG)] {
        let id = (1..idx.len() as u32)
            .find(|&id| idx.path_lossy(id) == format!("{root}{name}"))
            .unwrap_or_else(|| panic!("{name} is not indexed"));
        if keeps_access {
            assert_eq!(secs(idx.accessed(id)), accessed as i64, "access time of {name}");
        } else {
            // The tool that built the image stamps its own time instead (`mkfs.xfs -p`).
            let got = secs(idx.accessed(id));
            assert!((now - 3600..=now + 60).contains(&got), "access time of {name} is {got}, now {now}");
        }
        let changed = secs(idx.changed(id));
        assert!((now - 3600..=now + 60).contains(&changed), "change time of {name} is {changed}, now {now}");
        let created = secs(idx.created(id));
        if has_created || idx.created(id) != 0 {
            assert!(
                (now - 3600..=now + 60).contains(&created),
                "creation time of {name} is {created}, now {now}"
            );
        }
    }
}

/// A tree with nested folders, long and non-ASCII names, a symlink, a large folder,
/// and one file with many hard links.
pub fn build_tree(src: &Path) {
    fs::create_dir_all(src.join("docs/deep/a/b/c")).unwrap();
    fs::create_dir_all(src.join("empty dir")).unwrap();
    fs::create_dir_all(src.join("sub/inner")).unwrap();
    fs::create_dir_all(src.join("many")).unwrap();
    fs::write(src.join("docs/small.txt"), b"small").unwrap();
    // Unusual modes, to check they are read and not assumed.
    use std::os::unix::fs::PermissionsExt;
    fs::set_permissions(src.join("empty dir"), fs::Permissions::from_mode(0o750)).unwrap();
    fs::set_permissions(src.join("docs/small.txt"), fs::Permissions::from_mode(0o604)).unwrap();
    fs::write(src.join("docs/empty.bin"), b"").unwrap();
    fs::write(src.join("docs/big.bin"), vec![7u8; 300_000]).unwrap();
    fs::write(src.join("docs/deep/a/b/c/h\u{e9}llo w\u{f6}rld \u{1F600}.txt"), b"x").unwrap();
    fs::write(src.join("docs").join("L".repeat(250)), b"x").unwrap();
    fs::write(src.join("sub/in subvolume.txt"), b"subvolume data").unwrap();
    fs::write(src.join("sub/inner/nested.txt"), b"n").unwrap();
    std::os::unix::fs::symlink("docs/small.txt", src.join("link to small")).unwrap();
    fs::create_dir_all(src.join("medium")).unwrap();
    for i in 0..60 {
        fs::write(src.join(format!("medium/item {i}.dat")), b"m").unwrap();
    }
    for i in 0..3000 {
        fs::write(src.join(format!("many/file_{i}.txt")), i.to_string()).unwrap();
    }
    // Two names in two folders, then enough long names for one inode to overflow its
    // reference item into extended references.
    fs::write(src.join("docs/original.txt"), b"linked").unwrap();
    // Known access and write times on two files, to check the access time is read as it is.
    for (name, accessed) in [("docs/small.txt", ACCESSED_SMALL), ("docs/big.bin", ACCESSED_BIG)] {
        let at = std::time::UNIX_EPOCH + std::time::Duration::from_secs(accessed);
        let times =
            fs::FileTimes::new().set_accessed(at).set_modified(at + std::time::Duration::from_secs(5));
        fs::File::options().write(true).open(src.join(name)).unwrap().set_times(times).unwrap();
    }
    fs::hard_link(src.join("docs/original.txt"), src.join("empty dir/second name.txt")).unwrap();
    for i in 0..120 {
        fs::hard_link(src.join("docs/original.txt"), src.join(format!("many/{}-{i}", "h".repeat(200))))
            .unwrap();
    }
}

/// The tree in the FAT and exFAT images: folders without a size, in an order they can be made in.
pub fn fat_tree() -> Vec<(String, Option<u64>)> {
    let mut out: Vec<(String, Option<u64>)> =
        ["docs", "docs/deep", "docs/deep/a", "empty dir", "many", "more"]
            .into_iter()
            .map(|path| (path.to_owned(), None))
            .collect();
    let files = [
        ("README.TXT", 10),
        ("readme.md", 9),
        ("Mixed.Txt", 0),
        ("READONLY", 4),
        ("docs/big.bin", 100_000),
        ("docs/h\u{e9}llo w\u{f6}rld \u{65e5}\u{672c}.txt", 3),
        ("docs/deep/a/\u{1F600} smile.txt", 5),
    ];
    out.extend(files.map(|(path, size)| (path.to_owned(), Some(size))));
    out.push((format!("docs/{}", "L".repeat(255)), Some(1)));
    // Two folders growing by turns, so that neither is in one piece.
    for i in 0..40 {
        out.push((format!("many/a name of some length {i}.txt"), Some(0)));
        out.push((format!("more/F{i}.DAT"), Some(0)));
    }
    out
}

/// The last write and access time of an entry of `fat_tree`, in seconds since 1970; exFAT and FAT keep even ones.
pub fn fat_time(path: &str) -> u64 {
    1_600_000_000 + 7200 * path.len() as u64
}

/// The whole image from the form `fuzz/make-sparse.py` writes.
pub fn expand(sparse: &[u8]) -> Vec<u8> {
    let u64_at = |i: usize| u64::from_le_bytes(sparse[i..i + 8].try_into().unwrap()) as usize;
    assert_eq!(&sparse[..8], b"EWSPARSE");
    let mut image = vec![0; u64_at(8)];
    let mut at = 16;
    while at < sparse.len() {
        let (offset, size) = (u64_at(at), u32::from_le_bytes(sparse[at + 8..at + 12].try_into().unwrap()));
        let (fill, size) = (size >> 31 == 1, (size & 0x7FFF_FFFF) as usize);
        at += 12;
        if fill {
            image[offset..offset + size].fill(sparse[at]);
            at += 1;
        } else {
            image[offset..offset + size].copy_from_slice(&sparse[at..at + size]);
            at += size;
        }
    }
    image
}
