//! Compares the FAT and exFAT readers with the kernel on volumes that are mounted and just written to. It needs root
//! and mounts, so it is run by `tools/fat-vm.sh`, which boots this machine's kernel in a virtual machine for it.
#![cfg(target_os = "linux")]

mod common;

use std::collections::BTreeMap;
use std::fs::{self, File, FileTimes};
use std::os::unix::fs::PermissionsExt;
use std::path::Path;
use std::time::{Duration, Instant, UNIX_EPOCH};

use everywhere_core::filesystem::Policies;
use everywhere_core::machine::{Method, RawDevices, index_mounts_with_policies};
use everywhere_core::{Index, WalkOptions, walk};

/// path -> flags, size, the four times, owner and mode
type Listing = BTreeMap<String, (u8, u64, [i64; 4], String)>;

fn listing(idx: &Index) -> Listing {
    (0..idx.len() as u32)
        .map(|id| {
            let times = [idx.mtime(id), idx.created(id), idx.accessed(id), idx.changed(id)];
            (
                idx.path_lossy(id),
                (idx.flags(id), idx.size(id), times, format!("{:?} {:?}", idx.perm(id), idx.acl(id))),
            )
        })
        .collect()
}

fn compare(root: &Path, raw: bool, when: &str) {
    let mountinfo = fs::read_to_string("/proc/self/mountinfo").unwrap();
    let point = root.as_os_str().as_encoded_bytes();
    let started = Instant::now();
    let (got, reports) =
        index_mounts_with_policies(&mountinfo, &RawDevices::new(), Some(&[point]), &Policies::default())
            .unwrap();
    let read = started.elapsed();
    assert_eq!(reports.len(), 1);
    let expected = if raw { Method::Raw } else { Method::Walk };
    assert_eq!(reports[0].method, expected, "{root:?} {when}: {:?}", reports[0].note);
    if root.to_string_lossy().contains("exfat") || when == "read again" {
        // While an inode is in memory the kernel shows a change time that exFAT has no place for, and a creation time
        // some milliseconds off the one it stored. What counts is what it shows from then on.
        fs::write("/proc/sys/vm/drop_caches", "3").unwrap();
    }
    let started = Instant::now();
    let (want, stats) = walk(root, &WalkOptions::default()).unwrap();
    let walked = started.elapsed();
    assert_eq!(stats.errors, 0);
    let (got, want) = (listing(&got), listing(&want));
    let wrong: Vec<_> = want.iter().filter(|(path, entry)| got.get(*path) != Some(entry)).take(5).collect();
    for (path, entry) in &wrong {
        eprintln!("{path}\n  kernel {entry:?}\n  reader {:?}", got.get(*path));
    }
    let extra: Vec<_> = got.keys().filter(|path| !want.contains_key(*path)).take(5).collect();
    assert!(
        wrong.is_empty() && extra.is_empty(),
        "{root:?} {when}: {} entries; only read: {extra:?}",
        want.len()
    );
    println!(
        "same: {} {when}: {} entries, {expected:?} {read:.0?}, walked {walked:.0?}",
        root.display(),
        want.len()
    );
}

/// The kernel quietly ignores any other change of a mode on these volumes, and this one for folders without `rodir`.
fn make_read_only(path: &Path) {
    let mode = fs::metadata(path).unwrap().permissions().mode() & !0o222;
    fs::set_permissions(path, fs::Permissions::from_mode(mode)).unwrap();
    let now = fs::metadata(path).unwrap();
    assert!(now.is_dir() || now.permissions().mode() & 0o222 == 0, "{path:?} is not read-only");
}

fn fill(root: &Path, wide_names: bool) {
    let write = |name: &str, len: usize| fs::write(root.join(name), vec![b'x'; len]).unwrap();
    fs::create_dir_all(root.join("docs/deep/a/b/c")).unwrap();
    fs::create_dir_all(root.join("empty dir")).unwrap();
    for name in [
        "README.TXT",
        "readme.md",
        "Mixed.Txt",
        "NOEXT",
        "a",
        "SETUP.EXE",
        "run.bat",
        "with space.txt",
        ".hidden",
    ] {
        write(name, name.len());
    }
    write("docs/empty.bin", 0);
    write("docs/big.bin", 300_000);
    write(&format!("docs/{}", "L".repeat(255)), 1);
    // A long name's entries hold 13 characters each: whole and part ones.
    for len in [12, 13, 14, 26, 27, 30, 31] {
        write(&format!("docs/{}", "n".repeat(len)), len);
    }
    write("docs/h\u{e9}llo w\u{f6}rld \u{65e5}\u{672c}.txt", 3);
    if wide_names {
        write("docs/deep/\u{1F600} smile.txt", 5);
    }
    for name in ["NOEXT", "run.bat", "docs/deep"] {
        make_read_only(&root.join(name));
    }
    // Folders growing by turns, so that none is in one piece, and gaps left by what is deleted.
    for part in ["many", "more"] {
        fs::create_dir(root.join(part)).unwrap();
    }
    for i in 0..900 {
        write(&format!("many/file {i} with a rather long name.txt"), i % 7);
        write(&format!("more/F{i}.DAT"), i % 5);
    }
    for i in (0..900).step_by(3) {
        fs::remove_file(root.join(format!("many/file {i} with a rather long name.txt"))).unwrap();
    }
    fs::rename(root.join("more"), root.join("docs/moved")).unwrap();
    let time = |secs| UNIX_EPOCH + Duration::from_secs(secs);
    for (name, modified) in
        [("a", 1_709_211_914), ("docs/big.bin", 1_500_000_457), ("docs/empty.bin", 315_532_800)]
    {
        let times = FileTimes::new().set_modified(time(modified)).set_accessed(time(1_620_000_123));
        File::options().write(true).open(root.join(name)).unwrap().set_times(times).unwrap();
    }
}

/// What FAT has no place for: more names than one, links, owners and modes, files other than files.
fn fill_ntfs(root: &Path) {
    use std::os::unix::fs::{chown, symlink};
    fs::hard_link(root.join("docs/big.bin"), root.join("second name of big.bin")).unwrap();
    symlink("docs/big.bin", root.join("link to a file")).unwrap();
    symlink("docs/deep", root.join("link to a folder")).unwrap();
    symlink("/nowhere/at all", root.join("link to nothing")).unwrap();
    fs::write(root.join("private.txt"), "mine").unwrap();
    fs::set_permissions(root.join("private.txt"), fs::Permissions::from_mode(0o600)).unwrap();
    fs::create_dir(root.join("closed")).unwrap();
    fs::write(root.join("closed/inside.txt"), "x").unwrap();
    fs::set_permissions(root.join("closed"), fs::Permissions::from_mode(0o700)).unwrap();
    // The `ntfs` driver forgets it again where the mount says who owns everything.
    if !root.ends_with("ntfsnewdesk") {
        chown(root.join("closed"), Some(1234), Some(4321)).unwrap();
    }
    // Only `ntfs3` keeps access control lists. (Of a folder it forgets it as soon as the folder is opened, until it reads
    // it from the disk again, so none is compared.)
    if root.ends_with("ntfs3") || root.ends_with("ntfs3desk") {
        let file = root.join("private.txt");
        let done = std::process::Command::new("setfacl").args(["-m", "u:12345:r"]).arg(file).status();
        assert!(done.unwrap().success());
    }
    // Enough pieces for more than one record.
    let mut file = fs::File::create(root.join("holes.bin")).unwrap();
    for i in 0..400u64 {
        use std::io::{Seek, SeekFrom, Write};
        file.seek(SeekFrom::Start(i * 200_000)).unwrap();
        file.write_all(b"piece").unwrap();
    }
}

/// The tree of the images kept in `tests/data`, which `fat_image.rs` reads.
fn plant(root: &Path) {
    let gone = root.join("deleted, with a long name.txt");
    fs::write(&gone, "gone").unwrap();
    let tree = common::fat_tree();
    for (path, size) in &tree {
        match size {
            None => fs::create_dir(root.join(path)).unwrap(),
            Some(size) => fs::write(root.join(path), vec![0; *size as usize]).unwrap(),
        }
    }
    fs::remove_file(gone).unwrap();
    make_read_only(&root.join("READONLY"));
    // Last, since adding to a folder changes its time.
    for (path, _) in &tree {
        let at = UNIX_EPOCH + Duration::from_secs(common::fat_time(path));
        let times = FileTimes::new().set_modified(at).set_accessed(at);
        File::open(root.join(path)).unwrap().set_times(times).unwrap();
    }
}

/// A volume whose folders contain themselves: the reader has to leave it to the kernel, and what comes of that has an end.
fn crafted(root: &Path) {
    let mountinfo = fs::read_to_string("/proc/self/mountinfo").unwrap();
    let point = root.as_os_str().as_encoded_bytes();
    let started = Instant::now();
    let (index, reports) =
        index_mounts_with_policies(&mountinfo, &RawDevices::new(), Some(&[point]), &Policies::default())
            .unwrap();
    let took = started.elapsed();
    assert_eq!(reports[0].method, Method::Walk);
    let note = reports[0].note.clone().unwrap_or_default();
    println!("crafted: {} entries in {took:.0?}, {note}", index.len());
    assert!(note.contains("two directories share a cluster"), "{note}");
    assert!((5..100_000).contains(&index.len()) && took < Duration::from_secs(60));
}

/// `EVERYWHERE_FAT_MOUNTS` lists mounted, empty volumes, separated by spaces: `raw:/mnt/a`, or `walk:/mnt/b` where the
/// mount shows names the readers have to leave to the kernel; `narrow:` is `raw:` without names beyond U+FFFF, and
/// `plant:` gets the tree of the images in `tests/data`. `crafted:` is no empty volume but one that is damaged on purpose.
#[test]
#[ignore = "needs root and mounted FAT volumes; see tools/fat-vm.sh"]
fn a_mounted_volume_is_read_as_the_kernel_shows_it() {
    let mounts = std::env::var("EVERYWHERE_FAT_MOUNTS").expect("EVERYWHERE_FAT_MOUNTS");
    for mount in mounts.split_whitespace() {
        let (how, root) = mount.split_once(':').unwrap();
        let (raw, root) = (how != "walk", Path::new(root));
        if how == "crafted" {
            crafted(root);
            continue;
        }
        compare(root, true, "empty");
        if how == "plant" {
            plant(root);
            compare(root, true, "planted");
            continue;
        }
        fill(root, how != "narrow");
        if how == "ntfs" {
            fill_ntfs(root);
        }
        // At once: nothing has had the time to be written to the disk.
        compare(root, raw, "filled");
        if how == "ntfs" {
            // What the kernel says once it has read it from the disk itself, and how long both take then.
            for i in 0..40_000 {
                if i % 500 == 0 {
                    fs::create_dir(root.join(format!("many/{}", i / 500))).unwrap();
                }
                fs::write(root.join(format!("many/{}/file {i}.txt", i / 500)), "x").unwrap();
            }
            // (Read while it is still being written, it would be walked.)
            assert!(std::process::Command::new("sync").status().unwrap().success());
            fs::write("/proc/sys/vm/drop_caches", "3").unwrap();
            compare(root, raw, "read again");
        }
        // Sizes and times wait in the kernel's inodes the longest.
        for i in 0..50 {
            fs::write(root.join(format!("docs/moved/F{i}.DAT")), vec![b'y'; 1000 + i]).unwrap();
        }
        fs::remove_dir_all(root.join("many")).unwrap();
        fs::write(root.join("last.txt"), "last").unwrap();
        compare(root, raw, "changed");
    }
}
