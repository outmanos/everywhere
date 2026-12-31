//! Builds real XFS images with `mkfs.xfs -p <directory>` and compares the reader
//! with the source tree. Skipped when `mkfs.xfs` is missing or too old to populate
//! from a directory, unless `EVERYWHERE_FS_TOOLS_REQUIRED` is set.
#![cfg(unix)]

mod common;

use std::fs::{self, File};

use common::{assert_same, assert_stamps, build_tree, expand, fat_time, fat_tree, indexed, on_disk, scratch};
use everywhere_core::xfs::{read_mounted_xfs, read_xfs};

/// Builds an image with the given `mkfs.xfs` options and checks the index against the source.
fn check(name: &str, args: &[&str]) {
    let dir = scratch(name);
    let (src, image) = (dir.join("src"), dir.join("fs.img"));
    build_tree(&src);
    let data = format!("file,name={},size=400m", image.display());
    let mut all = vec!["-q", "-f", "-p", src.to_str().unwrap(), "-d", &data];
    all.extend_from_slice(args);
    if common::run_mkfs_lenient("mkfs.xfs", &all) {
        let (idx, stats) = read_xfs(&File::open(&image).unwrap(), b"R").unwrap();
        eprintln!("{name}: {stats:?}");
        assert_same(&indexed(&idx, "R/"), &on_disk(&src));
        assert_stamps(&idx, "R/", !args.iter().any(|a| a.contains("crc=0")), false);
        for id in 1..idx.len() as u32 {
            assert!(idx.parent(id).unwrap() < id);
        }
    }
    fs::remove_dir_all(&dir).unwrap();
}

#[test]
fn xfs_defaults() {
    check("xfs", &[]);
}

#[test]
fn version_4_without_checksums() {
    check("xfs-v4", &["-m", "crc=0"]);
    check("xfs-v4-noftype", &["-m", "crc=0", "-n", "ftype=0"]);
}

#[test]
fn large_directory_blocks() {
    // A directory block made of four file system blocks.
    check("xfs-dir16k", &["-n", "size=16384"]);
    check("xfs-dir64k", &["-b", "size=1024", "-n", "size=65536"]);
}

#[test]
fn block_and_inode_sizes() {
    check("xfs-1k", &["-b", "size=1024"]);
    check("xfs-bigino", &["-i", "size=2048"]);
}

#[test]
fn older_feature_sets() {
    check("xfs-nosparse", &["-i", "sparse=0"]);
    check("xfs-nobigtime", &["-m", "bigtime=0", "-i", "nrext64=0"]);
}

/// Found by `fuzz_targets/xfs.rs`: a superblock whose allocation-group count disagrees with its
/// data block count made the reader visit every group it claimed (minutes of CPU for 748 bytes).
#[test]
fn a_group_count_that_disagrees_with_the_data_blocks_is_rejected() {
    use std::io::{Seek, Write};

    let dir = scratch("xfs-groups");
    let (src, image) = (dir.join("src"), dir.join("fs.img"));
    build_tree(&src);
    let data = format!("file,name={},size=400m", image.display());
    let args = ["-q", "-f", "-p", src.to_str().unwrap(), "-d", &data];
    if common::run_mkfs_lenient("mkfs.xfs", &args) {
        let mut file = fs::OpenOptions::new().write(true).open(&image).unwrap();
        // `sb_agcount`, big-endian at offset 88.
        file.seek(std::io::SeekFrom::Start(88)).unwrap();
        file.write_all(&0x0034_3434u32.to_be_bytes()).unwrap();
        drop(file);
        assert!(read_xfs(&File::open(&image).unwrap(), b"R").is_err());
    }
    fs::remove_dir_all(&dir).unwrap();
}

/// A small volume as the kernel left it when the power went, with everything it was given only in its log
/// (`tests/data`, made by `tools/xfs-vm.sh`).
fn kernel_image() -> Vec<u8> {
    expand(include_bytes!("data/xfs.sparse"))
}

/// Where the log is, in bytes: `sb_logstart` packs the group and the block in it.
fn log_of(image: &[u8]) -> std::ops::Range<usize> {
    let be = |at: usize, len: usize| image[at..at + len].iter().fold(0usize, |n, &b| n << 8 | usize::from(b));
    let (block, start, shift) = (be(4, 4), be(48, 8), be(124, 1));
    let first = ((start >> shift) * be(84, 4) + (start & ((1 << shift) - 1))) * block;
    first..first + be(96, 4) * block
}

#[test]
fn what_the_kernel_has_only_logged_is_there() {
    let image = kernel_image();
    for (idx, stats) in [read_xfs(&image[..], b"R").unwrap(), read_mounted_xfs(&image[..], b"R").unwrap()] {
        eprintln!("{stats:?}");
        assert!(stats.transactions > 0 && !stats.log_pending && stats.unsound == 0, "{stats:?}");
        let mut got = indexed(&idx, "R/");
        for (path, size) in fat_tree() {
            let entry = got.remove(&path).unwrap_or_else(|| panic!("{path} is missing"));
            let (uid, gid) = if path == "docs/deep" { (1000, 1001) } else { (0, 0) };
            let mode = match (path.as_str(), size) {
                ("READONLY", _) => 0o440,
                (_, None) => 0o755,
                _ => 0o644,
            };
            assert_eq!(
                entry,
                (size.is_none(), size.unwrap_or(0), fat_time(&path) as i64, uid, gid, mode),
                "{path}"
            );
        }
        assert!(got.is_empty(), "not in the tree: {:?}", got.keys());
    }
}

#[test]
fn a_log_that_cannot_be_read_is_never_passed_over_in_silence() {
    let mut image = kernel_image();
    let log = log_of(&image);
    // Without the log, the disk is far behind.
    let mut without = image.clone();
    without[log.clone()].fill(0);
    assert!(read_mounted_xfs(&without[..], b"R").is_err());
    let (idx, stats) = read_xfs(&without[..], b"R").unwrap();
    assert!(stats.log_pending && idx.len() < fat_tree().len(), "{stats:?}");
    // One changed byte in the middle of what matters: the log ends sooner, or does not hold together.
    let used = log.clone().rev().find(|&i| image[i] != 0).unwrap();
    let whole = read_mounted_xfs(&image[..], b"R").unwrap().0;
    let mut refused = 0;
    for back in (600..200_000).step_by(17_011) {
        let at = used - back;
        if at < log.start {
            break;
        }
        image[at] ^= 0x10;
        match read_mounted_xfs(&image[..], b"R") {
            Err(_) => refused += 1,
            // Older than the oldest change that is not on the disk, or the very end.
            Ok((idx, _)) => assert!(idx.len() <= whole.len()),
        }
        image[at] ^= 0x10;
    }
    assert!(refused > 0);
}
