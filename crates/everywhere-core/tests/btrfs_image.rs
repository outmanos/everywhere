//! Builds real btrfs images with `mkfs.btrfs --rootdir` and compares the reader
//! with the source tree. Skipped when `mkfs.btrfs` is missing, unless
//! `EVERYWHERE_FS_TOOLS_REQUIRED` is set.
#![cfg(unix)]

mod common;

use std::fs::{self, File};
use std::path::Path;

use common::{assert_same, assert_stamps, build_tree, indexed, on_disk, scratch};
use everywhere_core::btrfs::{BtrfsMount, BtrfsOptions, read_btrfs};

/// Returns false when the image could not be built because the tool is missing or too old.
fn mkfs(args: &[&str], src: &Path, image: &Path) -> bool {
    let mut all = vec!["-q"];
    all.extend_from_slice(args);
    all.extend_from_slice(&["--rootdir", src.to_str().unwrap(), image.to_str().unwrap()]);
    common::run_mkfs("mkfs.btrfs", &all)
}

fn mount_at(root: &str) -> [BtrfsMount; 1] {
    [BtrfsMount { subvol_path: b"/".to_vec(), mount_point: root.as_bytes().to_vec() }]
}

#[test]
fn matches_the_source_tree() {
    let dir = scratch("tree");
    let (src, image) = (dir.join("src"), dir.join("fs.img"));
    build_tree(&src);
    // `sub` becomes a nested subvolume: a second tree hanging off the first.
    if mkfs(&["--subvol", "rw:sub"], &src, &image) {
        let (idx, stats) =
            read_btrfs(&[&File::open(&image).unwrap()], &mount_at("R"), &BtrfsOptions::default()).unwrap();
        eprintln!("{stats:?}");
        assert_eq!(stats.trees, 2);
        assert_same(&indexed(&idx, "R/"), &on_disk(&src));
        assert_stamps(&idx, "R/", false, true); // mkfs.btrfs --rootdir leaves the creation time empty
        for id in 1..idx.len() as u32 {
            assert!(idx.parent(id).unwrap() < id);
        }
    }
    fs::remove_dir_all(&dir).unwrap();
}

#[test]
fn a_subvolume_can_be_the_mount_root() {
    let dir = scratch("mount");
    let (src, image) = (dir.join("src"), dir.join("fs.img"));
    build_tree(&src);
    if mkfs(&["--subvol", "rw:sub"], &src, &image) {
        let mounts = [BtrfsMount { subvol_path: b"/sub".to_vec(), mount_point: b"/mnt/sub".to_vec() }];
        let (idx, _) =
            read_btrfs(&[&File::open(&image).unwrap()], &mounts, &BtrfsOptions::default()).unwrap();
        assert_same(&indexed(&idx, "/mnt/sub/"), &on_disk(&src.join("sub")));
        let missing = [BtrfsMount { subvol_path: b"/nope".to_vec(), mount_point: b"X".to_vec() }];
        assert!(read_btrfs(&[&File::open(&image).unwrap()], &missing, &BtrfsOptions::default()).is_err());
    }
    fs::remove_dir_all(&dir).unwrap();
}

#[test]
fn mounts_replace_and_cover_directories() {
    let dir = scratch("cover");
    let (src, image) = (dir.join("src"), dir.join("fs.img"));
    build_tree(&src);
    if mkfs(&["--subvol", "rw:sub"], &src, &image) {
        // The top level is mounted at /m, `sub` is mounted over /m/docs, and some other
        // file system covers /m/many.
        let mounts = [
            BtrfsMount { subvol_path: b"/".to_vec(), mount_point: b"/m".to_vec() },
            BtrfsMount { subvol_path: b"/sub".to_vec(), mount_point: b"/m/docs".to_vec() },
        ];
        let opts = BtrfsOptions { covered_paths: vec![b"/m/many".to_vec()], ..BtrfsOptions::default() };
        let (idx, _) = read_btrfs(&[&File::open(&image).unwrap()], &mounts, &opts).unwrap();
        let mut got = indexed(&idx, "/m/");
        // /m/docs is a second root entry, which `indexed` reports relative to /m.
        assert!(got.remove("docs").is_some_and(|e| e.0));
        let mut want = on_disk(&src);
        want.retain(|path, _| {
            !path.starts_with("docs") && !path.starts_with("many/") && !path.starts_with("sub")
        });
        for (path, entry) in on_disk(&src.join("sub")) {
            want.insert(format!("docs/{path}"), entry);
        }
        assert_same(&got, &want);
    }
    fs::remove_dir_all(&dir).unwrap();
}

/// A folder that is mounted elsewhere as well is in both places; a subvolume in the one it is mounted at.
#[test]
fn a_folder_in_two_places() {
    let dir = scratch("bind");
    let (src, image) = (dir.join("src"), dir.join("fs.img"));
    build_tree(&src);
    if mkfs(&["--subvol", "rw:sub"], &src, &image) {
        let mounts = [
            BtrfsMount { subvol_path: b"/".to_vec(), mount_point: b"/m".to_vec() },
            BtrfsMount { subvol_path: b"/many".to_vec(), mount_point: b"/bind".to_vec() },
            BtrfsMount { subvol_path: b"/sub".to_vec(), mount_point: b"/own".to_vec() },
        ];
        let read = |mounts: &[BtrfsMount]| {
            let image = File::open(&image).unwrap();
            read_btrfs(&[&image], mounts, &BtrfsOptions::default()).unwrap().0
        };
        let below = |idx: &everywhere_core::Index, root: &str| -> common::Listing {
            let all = indexed(idx, "").into_iter();
            all.filter_map(|(path, entry)| Some((path.strip_prefix(root)?.to_owned(), entry))).collect()
        };
        let idx = read(&mounts);
        let mut want = on_disk(&src);
        want.retain(|path, _| !path.starts_with("sub"));
        assert!(want.keys().any(|path| path.starts_with("many/")));
        assert_same(&below(&idx, "/m/"), &want);
        assert_same(&below(&idx, "/bind/"), &on_disk(&src.join("many")));
        assert_same(&below(&idx, "/own/"), &on_disk(&src.join("sub")));
        // Mounted by a folder of it only, a subvolume stays where it is in the volume.
        let folder = on_disk(&src.join("sub")).into_iter().find(|(_, e)| e.0).map(|(path, _)| path);
        if let Some(folder) = folder {
            let bind = format!("/sub/{folder}").into_bytes();
            let idx =
                read(&[mounts[0].clone(), BtrfsMount { subvol_path: bind, mount_point: b"/bind".to_vec() }]);
            assert_same(&below(&idx, "/m/"), &on_disk(&src));
        }
    }
    fs::remove_dir_all(&dir).unwrap();
}

#[test]
fn other_checksums_and_node_sizes() {
    let dir = scratch("variants");
    let (src, image) = (dir.join("src"), dir.join("fs.img"));
    build_tree(&src);
    for args in
        [&["--csum", "xxhash", "--nodesize", "4096"][..], &["--csum", "sha256", "--nodesize", "65536"]]
    {
        if mkfs(args, &src, &image) {
            let (idx, _) =
                read_btrfs(&[&File::open(&image).unwrap()], &mount_at("R"), &BtrfsOptions::default())
                    .unwrap();
            assert_same(&indexed(&idx, "R/"), &on_disk(&src));
        }
        let _ = fs::remove_file(&image);
    }
    fs::remove_dir_all(&dir).unwrap();
}

#[test]
fn a_damaged_tree_block_is_an_error() {
    let dir = scratch("damage");
    let (src, image) = (dir.join("src"), dir.join("fs.img"));
    build_tree(&src);
    if mkfs(&[], &src, &image) {
        let good = fs::read(&image).unwrap();
        // Flip one byte in every metadata-looking block after the superblock, one image at a time
        // would be slow; instead corrupt a spread of positions and require an error or a clean read.
        let mut failures = 0;
        for k in 1..40usize {
            let mut bytes = good.clone();
            let at = 0x10_0000 + k * (bytes.len() - 0x10_0000) / 40;
            bytes[at] ^= 0xFF;
            match read_btrfs(&[&bytes[..]], &mount_at("R"), &BtrfsOptions::default()) {
                Ok((idx, _)) => assert_same(&indexed(&idx, "R/"), &on_disk(&src)),
                Err(_) => failures += 1,
            }
        }
        eprintln!("{failures} of 39 corruptions hit metadata and were rejected");
    }
    fs::remove_dir_all(&dir).unwrap();
}

/// `mkfs.btrfs --rootdir` fills one device only, so these volumes are empty; `tools/service-vm.sh btrfs` reads full ones.
#[test]
fn a_volume_on_several_devices_needs_all_of_them() {
    use std::io::ErrorKind::Unsupported;
    use std::os::unix::fs::FileExt;
    for (profile, count) in
        [("single", 2), ("raid0", 2), ("raid0", 3), ("raid1", 2), ("raid1", 3), ("raid10", 4), ("raid5", 3)]
    {
        let dir = scratch(&format!("{profile}-{count}"));
        let images: Vec<_> = (0..count).map(|i| dir.join(format!("{i}.img"))).collect();
        for image in &images {
            File::create(image).unwrap().set_len(300 << 20).unwrap();
        }
        let mut args = vec!["-q", "-d", profile, "-m", profile];
        args.extend(images.iter().map(|p| p.to_str().unwrap()));
        if common::run_mkfs("mkfs.btrfs", &args) {
            let open = |p: &std::path::PathBuf| File::options().read(true).write(true).open(p).unwrap();
            let files: Vec<File> = images.iter().map(open).collect();
            let read = |files: &[&File]| {
                read_btrfs(files, &mount_at("R"), &BtrfsOptions::default()).map(|(index, _)| index.len())
            };
            let all: Vec<&File> = files.iter().rev().collect();
            let kind = |r: std::io::Result<usize>| r.map_err(|e| e.kind());
            if profile == "raid5" {
                assert_eq!(kind(read(&all)), Err(Unsupported), "{profile}");
            } else {
                assert_eq!(read(&all).unwrap(), 1, "{profile} on {count}");
            }
            assert_eq!(kind(read(&all[1..])), Err(Unsupported), "{profile} on {count}, one missing");
            if (profile, count) == ("raid1", 2) {
                // Everything after the superblock of one device is lost: the other has it all.
                let zeros = vec![0; 1 << 20];
                (1..60).for_each(|mib| files[0].write_all_at(&zeros, mib << 20).unwrap());
                (1..60).for_each(|mib| files[0].write_all_at(&zeros, (mib + 180) << 20).unwrap());
                assert_eq!(read(&all).unwrap(), 1, "a copy is damaged");
            }
        }
        fs::remove_dir_all(&dir).unwrap();
    }
}
