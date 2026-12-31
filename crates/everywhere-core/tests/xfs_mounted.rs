//! Compares the XFS reader with the kernel on volumes that are mounted and just written to, when much of what changed is
//! only in the log. It needs root and mounts, so it is run by `tools/xfs-vm.sh`, which boots this machine's kernel in a
//! virtual machine for it.
#![cfg(target_os = "linux")]

mod common;

use std::collections::BTreeMap;
use std::fs::{self, File, FileTimes, Permissions};
use std::os::unix::fs::{PermissionsExt, chown, lchown, symlink};
use std::path::Path;
use std::sync::atomic::{AtomicBool, Ordering};
use std::time::{Duration, Instant, UNIX_EPOCH};

use everywhere_core::filesystem::Policies;
use everywhere_core::machine::{Method, RawDevices, VolumeReport, index_mounts_with_policies};
use everywhere_core::{Index, WalkOptions, walk};

/// path -> flags, size, the four times, owner and mode
type Listing = BTreeMap<String, (u8, u64, [i64; 4], String)>;

fn listing(idx: &Index) -> Listing {
    (0..idx.len() as u32)
        .map(|id| {
            let times = [idx.mtime(id), idx.created(id), idx.accessed(id), idx.changed(id)];
            (idx.path_lossy(id), (idx.flags(id), idx.size(id), times, format!("{:?}", idx.perm(id))))
        })
        .collect()
}

fn read(root: &Path) -> (Index, VolumeReport) {
    let mountinfo = fs::read_to_string("/proc/self/mountinfo").unwrap();
    let point = root.as_os_str().as_encoded_bytes();
    let (idx, mut reports) =
        index_mounts_with_policies(&mountinfo, &RawDevices::new(), Some(&[point]), &Policies::default())
            .unwrap();
    assert_eq!(reports.len(), 1);
    (idx, reports.remove(0))
}

fn compare(root: &Path, raw: bool, when: &str) {
    if !raw {
        // Two walks are compared, and the first one is what the kernel notes as the folders' last access.
        walk(root, &WalkOptions::default()).unwrap();
    }
    let started = Instant::now();
    let (got, report) = read(root);
    let elapsed = started.elapsed();
    if when == "after" {
        // Neither has anything in memory, for the times.
        fs::write("/proc/sys/vm/drop_caches", "3").unwrap();
    }
    let expected = if raw { Method::Raw } else { Method::Walk };
    assert_eq!(report.method, expected, "{root:?} {when}: {:?}", report.note);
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
        "same: {} {when}: {} entries, {expected:?} {elapsed:.0?}, walked {walked:.0?}",
        root.display(),
        want.len()
    );
}

fn write(root: &Path, name: &str, len: usize) {
    fs::write(root.join(name), vec![b'x'; len]).unwrap();
}

fn fill(root: &Path) {
    fs::create_dir_all(root.join("docs/deep/a/b/c")).unwrap();
    fs::create_dir(root.join("empty dir")).unwrap();
    for (name, len) in [("a", 1), (".hidden", 0), ("with space.txt", 10), ("docs/big.bin", 3_000_000)] {
        write(root, name, len);
    }
    write(root, &format!("docs/{}", "L".repeat(255)), 1);
    write(root, "docs/h\u{e9}llo w\u{f6}rld \u{65e5}\u{672c}.txt", 3);
    symlink("a", root.join("link")).unwrap();
    symlink("x".repeat(900), root.join("long link")).unwrap();
    lchown(root.join("link"), Some(70_000), Some(7)).unwrap();
    fs::hard_link(root.join("a"), root.join("docs/second name")).unwrap();
    File::create(root.join("sparse")).unwrap().set_len(5 << 32).unwrap();
    // Folders of every form: in the inode, one block, many blocks, and a map too large for the inode, since they grow
    // by turns. Gaps are left by what is deleted, and whole folders go, so that their blocks and inodes are used again.
    for i in 0..60 {
        fs::create_dir(root.join(format!("docs/d{i}"))).unwrap();
        for j in 0..i {
            write(root, &format!("docs/d{i}/file {j}"), i * j);
        }
    }
    for part in ["many", "more"] {
        fs::create_dir(root.join(part)).unwrap();
    }
    for i in 0..6000 {
        write(
            root,
            &format!("many/file {i} with a rather long name, so that the folder needs more blocks.txt"),
            i % 7,
        );
        write(root, &format!("more/{i}"), i % 5);
        if i % 40 == 0 {
            write(root, &format!("docs/deep/between {i}"), 5000);
        }
    }
    for i in (0..6000).step_by(3) {
        let name = format!("many/file {i} with a rather long name, so that the folder needs more blocks.txt");
        fs::remove_file(root.join(name)).unwrap();
    }
    for i in (0..60).step_by(4) {
        fs::remove_dir_all(root.join(format!("docs/d{i}"))).unwrap();
    }
    for i in 0..30 {
        fs::create_dir(root.join(format!("again {i}"))).unwrap();
        write(root, &format!("again {i}/{}", "n".repeat(i * 8 + 1)), i);
    }
    fs::rename(root.join("more"), root.join("docs/moved")).unwrap();
    for (name, mode, owner) in [("docs/deep", 0o700, 1000), ("a", 0o4751, 1001), ("docs/d5", 0o1777, 65_534)]
    {
        chown(root.join(name), Some(owner), Some(owner + 1)).unwrap();
        fs::set_permissions(root.join(name), Permissions::from_mode(mode)).unwrap();
    }
    let time = |secs| UNIX_EPOCH + Duration::new(secs, 123_456_700);
    for (name, modified) in [("a", 1_709_211_914), ("docs/big.bin", 0), ("sparse", 2_100_000_000)] {
        let times = FileTimes::new().set_modified(time(modified)).set_accessed(time(1_620_000_123));
        File::options().write(true).open(root.join(name)).unwrap().set_times(times).unwrap();
    }
}

fn change(root: &Path) {
    for i in 0..500 {
        write(root, &format!("docs/moved/{i}"), 1000 + i);
    }
    fs::remove_dir_all(root.join("many")).unwrap();
    fs::rename(root.join("docs/moved/700"), root.join("docs/moved/with a longer name")).unwrap();
    for i in 0..30 {
        let from = root.join(format!("again {i}"));
        fs::rename(from, root.join(format!("docs/deep/a/b/c/again {i}"))).unwrap();
    }
    for i in 0..300 {
        write(root, &format!("empty dir/{i} {}", "e".repeat(i % 200)), i);
    }
    // Emptied until it fits in its inode again.
    for i in 1..59 {
        fs::remove_file(root.join(format!("docs/d59/file {i}"))).unwrap();
    }
    write(root, "last.txt", 4);
}

/// The rest of the volume is always whole while something else in it changes all the time.
fn busy(root: &Path) {
    let (still, noise) = (root.join("still"), root.join("noise"));
    fs::create_dir(&still).unwrap();
    fs::create_dir(&noise).unwrap();
    for i in 0..40 {
        fs::create_dir(still.join(format!("d{i}"))).unwrap();
        for j in 0..80 {
            write(&still, &format!("d{i}/file {j} {}", "s".repeat(j)), j);
        }
    }
    let part = |idx: &Index| {
        let under = format!("{}/still/", root.display());
        listing(idx).into_iter().filter(|(path, _)| path.starts_with(&under)).collect::<Listing>()
    };
    // The first walk is what the kernel notes as the last access of the folders.
    walk(root, &WalkOptions::default()).unwrap();
    let want = part(&walk(root, &WalkOptions::default()).unwrap().0);
    assert_eq!(want.len(), 40 * 81);
    let stop = AtomicBool::new(false);
    let mut raw = 0;
    let rounds = 40;
    std::thread::scope(|scope| {
        scope.spawn(|| {
            let mut n = 0u64;
            while !stop.load(Ordering::Relaxed) {
                let dir = noise.join(format!("n{}", n % 7));
                _ = fs::create_dir(&dir);
                for j in 0..50 + n % 90 {
                    write(&dir, &format!("{n} {j} {}", "z".repeat((j * 3 % 200) as usize)), 1);
                }
                if n.is_multiple_of(3) {
                    _ = fs::remove_dir_all(&dir);
                }
                if n.is_multiple_of(10) {
                    // Has the kernel write the blocks themselves, so that the disk is newer than the log just read.
                    File::open(&dir).and_then(|d| d.sync_all()).ok();
                }
                n += 1;
            }
        });
        for round in 0..rounds {
            let (idx, report) = read(root);
            raw += usize::from(report.method == Method::Raw);
            let got = part(&idx);
            if got != want {
                stop.store(true, Ordering::Relaxed);
                for (path, entry) in want.iter().filter(|(path, entry)| got.get(*path) != Some(entry)).take(3)
                {
                    eprintln!("{path}\n  before {entry:?}\n  now {:?}", got.get(path));
                }
                panic!("{root:?} busy, round {round}: {} of {} entries, {report:?}", got.len(), want.len());
            }
        }
        stop.store(true, Ordering::Relaxed);
    });
    println!("same: {} busy: {raw} of {rounds} times read raw", root.display());
}

/// The tree of the image kept in `tests/data`, which `xfs_image.rs` reads.
fn plant(root: &Path) {
    let gone = root.join("deleted");
    fs::create_dir(&gone).unwrap();
    (0..50).for_each(|i| write(&gone, &format!("a file that is deleted again {i}"), 0));
    let tree = common::fat_tree();
    for (path, size) in &tree {
        match size {
            None => fs::create_dir(root.join(path)).unwrap(),
            Some(size) => fs::write(root.join(path), vec![0; *size as usize]).unwrap(),
        }
    }
    fs::remove_dir_all(gone).unwrap();
    fs::set_permissions(root.join("READONLY"), Permissions::from_mode(0o440)).unwrap();
    chown(root.join("docs/deep"), Some(1000), Some(1001)).unwrap();
    // Last, since adding to a folder changes its time.
    for (path, _) in &tree {
        let at = UNIX_EPOCH + Duration::from_secs(common::fat_time(path));
        let times = FileTimes::new().set_modified(at).set_accessed(at);
        File::open(root.join(path)).unwrap().set_times(times).unwrap();
    }
}

/// `EVERYWHERE_XFS_MOUNTS` lists mounted, empty volumes, separated by spaces: `raw:/mnt/a`, or `walk:/mnt/b` where the
/// reader has to leave the volume to the kernel; `plant:` gets the tree of the image in `tests/data`.
#[test]
#[ignore = "needs root and mounted XFS volumes; see tools/xfs-vm.sh"]
fn a_mounted_volume_is_read_as_the_kernel_shows_it() {
    let mounts = std::env::var("EVERYWHERE_XFS_MOUNTS").expect("EVERYWHERE_XFS_MOUNTS");
    let mut failed = false;
    for mount in mounts.split_whitespace() {
        let (how, root) = mount.split_once(':').unwrap();
        let (raw, root) = (how != "walk", Path::new(root));
        failed |= std::panic::catch_unwind(|| {
            compare(root, raw, "empty");
            if how == "plant" {
                plant(root);
                return compare(root, raw, "planted");
            }
            fill(root);
            // At once: nothing has had the time to be written to its place.
            compare(root, raw, "filled");
            change(root);
            compare(root, raw, "changed");
            for i in 0..12 {
                // Small changes one by one, until the log has gone round.
                write(root, &format!("docs/later {i}"), i);
                fs::remove_dir_all(root.join("round")).ok();
                fs::create_dir(root.join("round")).unwrap();
                (0..1500).for_each(|j| write(root, &format!("round/{} {j}", "r".repeat(150)), 0));
                compare(root, raw, "later");
            }
            if raw {
                busy(root);
                compare(root, raw, "after");
            }
        })
        .is_err();
    }
    assert!(!failed);
}
