//! Builds real ext2/3/4 images with `mke2fs -d` and compares the reader with the
//! source tree. Skipped when `mke2fs` is missing, unless
//! `EVERYWHERE_FS_TOOLS_REQUIRED` is set.
#![cfg(unix)]

mod common;

use std::fs::{self, File};

use common::{assert_same, assert_stamps, build_tree, indexed, on_disk, scratch};
use everywhere_core::ext4::read_ext4;

/// Builds an image with the given `mke2fs` options and checks the index against the source.
fn check(name: &str, args: &[&str]) {
    check_sized(name, args, "96M");
}

fn check_sized(name: &str, args: &[&str], size: &str) {
    let dir = scratch(name);
    let (src, image) = (dir.join("src"), dir.join("fs.img"));
    build_tree(&src);
    let mut all = vec!["-q", "-F", "-d", src.to_str().unwrap()];
    all.extend_from_slice(args);
    all.extend_from_slice(&[image.to_str().unwrap(), size]);
    if common::run_mkfs("mke2fs", &all) {
        let (idx, stats) = read_ext4(&File::open(&image).unwrap(), b"R").unwrap();
        eprintln!("{name}: {stats:?}");
        assert!(!stats.journal_pending);
        let mut got = indexed(&idx, "R/");
        got.remove("lost+found"); // made by mke2fs, not part of the source
        assert_same(&got, &on_disk(&src));
        assert_stamps(&idx, "R/", args.contains(&"ext4") && !args.contains(&"128"), true);
        for id in 1..idx.len() as u32 {
            assert!(idx.parent(id).unwrap() < id);
        }
    }
    fs::remove_dir_all(&dir).unwrap();
}

#[test]
fn ext4_defaults() {
    check("ext4", &["-t", "ext4"]);
}

#[test]
fn small_blocks_and_small_inodes() {
    check("ext4-1k", &["-t", "ext4", "-b", "1024", "-I", "128"]);
}

#[test]
fn ext2_and_ext3_block_maps() {
    // No extents: directories use direct and indirect blocks.
    check("ext2", &["-t", "ext2", "-b", "1024"]);
    check("ext3", &["-t", "ext3"]);
}

#[test]
fn inline_directories() {
    check("inline", &["-t", "ext4", "-O", "inline_data"]);
}

#[test]
fn meta_block_groups() {
    check("meta-bg", &["-t", "ext4", "-b", "1024", "-O", "meta_bg,^resize_inode", "-g", "2048"]);
}

#[test]
fn no_flex_groups_no_64bit_and_bigalloc() {
    check("plain", &["-t", "ext4", "-O", "^flex_bg,^64bit,^metadata_csum"]);
    check("bigalloc", &["-t", "ext4", "-O", "bigalloc", "-C", "16384"]);
}

#[test]
fn large_directory_blocks() {
    check_sized("64k", &["-t", "ext4", "-b", "65536"], "1G");
}

/// Runs `debugfs` commands against an image and returns its standard output, or
/// `None` when debugfs is not installed.
fn debugfs(image: &std::path::Path, write: bool, commands: &str) -> Option<String> {
    let script = image.with_extension("cmds");
    fs::write(&script, commands).unwrap();
    let mut cmd = std::process::Command::new("debugfs");
    if write {
        cmd.arg("-w");
    }
    match cmd.arg("-f").arg(&script).arg(image).output() {
        Ok(out) => Some(String::from_utf8_lossy(&out.stdout).into_owned()),
        Err(_) => {
            assert!(std::env::var_os("EVERYWHERE_FS_TOOLS_REQUIRED").is_none(), "debugfs is not installed");
            eprintln!("skipped: debugfs is not installed");
            None
        }
    }
}

/// Journals a new copy of the `/medium` directory block that holds `from`, with
/// that name replaced by `to` (same length). The home block is left untouched.
fn journal_rename(image: &std::path::Path, open: &str, from: &str, to: &str) -> u64 {
    const BLOCK: usize = 4096;
    let listing = debugfs(image, false, "blocks /medium\n").unwrap();
    let blocks: Vec<u64> = listing.split_whitespace().filter_map(|w| w.parse().ok()).collect();
    let bytes = fs::read(image).unwrap();
    for &b in &blocks {
        let mut block = bytes[b as usize * BLOCK..(b as usize + 1) * BLOCK].to_vec();
        if let Some(at) = block.windows(from.len()).position(|w| w == from.as_bytes()) {
            block[at..at + to.len()].copy_from_slice(to.as_bytes());
            let copy = image.with_extension("block");
            fs::write(&copy, &block).unwrap();
            debugfs(image, true, &format!("{open}\njw -b {b} {}\njc\n", copy.display())).unwrap();
            return b;
        }
    }
    panic!("{from} not found in the directory blocks {blocks:?}");
}

/// The source tree's listing with one file in `medium/` under another name.
fn renamed(src: &std::path::Path, to: &str) -> common::Listing {
    let mut want = on_disk(src);
    let entry = want.remove("medium/item 7.dat").unwrap();
    want.insert(format!("medium/{to}"), entry);
    want
}

fn read_listing(image: &std::path::Path) -> (common::Listing, everywhere_core::ext4::Ext4Stats) {
    let (idx, stats) = read_ext4(&File::open(image).unwrap(), b"R").unwrap();
    let mut got = indexed(&idx, "R/");
    got.remove("lost+found");
    (got, stats)
}

/// Lets e2fsck replay the journal on a copy, then reads the copy with no journal work
/// left to do. This is the reference for what recovery produces.
fn after_real_recovery(image: &std::path::Path) -> Option<common::Listing> {
    let copy = image.with_extension("recovered");
    fs::copy(image, &copy).unwrap();
    let status = std::process::Command::new("e2fsck").arg("-fy").arg(&copy).output().ok()?.status;
    assert!(status.code().is_some_and(|c| c < 4), "e2fsck could not repair the copy");
    let (got, stats) = read_listing(&copy);
    assert_eq!((stats.journal_blocks, stats.journal_pending), (0, false));
    Some(got)
}

#[test]
fn committed_journal_transactions_are_applied() {
    for (name, args) in [
        ("journal-ext4", &["-t", "ext4", "-b", "4096", "-O", "^metadata_csum"][..]),
        ("journal-ext3", &["-t", "ext3", "-b", "4096"]),
    ] {
        let dir = scratch(name);
        let (src, image) = (dir.join("src"), dir.join("fs.img"));
        build_tree(&src);
        let mut all = vec!["-q", "-F", "-d", src.to_str().unwrap()];
        all.extend_from_slice(args);
        all.extend_from_slice(&[image.to_str().unwrap(), "96M"]);
        if common::run_mkfs("mke2fs", &all) && debugfs(&image, false, "stats\n").is_some() {
            // Transaction 1 renames a file in the journal only.
            let block = journal_rename(&image, "jo", "item 7.dat", "ITEM 7.dat");
            let (got, stats) = read_listing(&image);
            eprintln!("{name}: {stats:?}");
            assert_eq!((stats.journal_blocks, stats.journal_pending), (1, false));
            assert_same(&got, &renamed(&src, "ITEM 7.dat"));
            if let Some(real) = after_real_recovery(&image) {
                assert_same(&real, &renamed(&src, "ITEM 7.dat"));
            }

            // Transaction 2 revokes that block: the journaled copy must no longer be used.
            debugfs(&image, true, &format!("jo\njw -r {block}\njc\n")).unwrap();
            let (got, stats) = read_listing(&image);
            assert_eq!((stats.journal_blocks, stats.journal_pending), (0, false));
            assert_same(&got, &on_disk(&src));
            if let Some(real) = after_real_recovery(&image) {
                assert_same(&real, &on_disk(&src));
            }

            // Transaction 3 journals the block again, after the revoke: it applies.
            journal_rename(&image, "jo", "item 7.dat", "Item 7.dat");
            let (got, stats) = read_listing(&image);
            assert_eq!((stats.journal_blocks, stats.journal_pending), (1, false));
            assert_same(&got, &renamed(&src, "Item 7.dat"));
            if let Some(real) = after_real_recovery(&image) {
                assert_same(&real, &renamed(&src, "Item 7.dat"));
            }
        }
        fs::remove_dir_all(&dir).unwrap();
    }
}

#[test]
fn checksummed_journal_tags() {
    let dir = scratch("journal-csum");
    let (src, image) = (dir.join("src"), dir.join("fs.img"));
    build_tree(&src);
    let all =
        ["-q", "-F", "-d", src.to_str().unwrap(), "-t", "ext4", "-b", "4096", image.to_str().unwrap(), "96M"];
    if common::run_mkfs("mke2fs", &all) && debugfs(&image, false, "stats\n").is_some() {
        // `jo -c` turns on journal checksums, which changes the tag layout.
        journal_rename(&image, "jo -c", "item 7.dat", "ITEM 7.dat");
        let (got, stats) = read_listing(&image);
        eprintln!("journal-csum: {stats:?}");
        assert_eq!((stats.journal_blocks, stats.journal_pending), (1, false));
        assert_same(&got, &renamed(&src, "ITEM 7.dat"));
    }
    fs::remove_dir_all(&dir).unwrap();
}

/// The byte offsets of the journal's blocks by kind (1 descriptor, 2 commit, 3 or 4 superblock, 5 revoke): every block
/// of the image that starts with the journal's magic number.
fn journal_blocks(image: &std::path::Path) -> Vec<(usize, u32)> {
    const BLOCK: usize = 4096;
    let bytes = fs::read(image).unwrap();
    (0..bytes.len() / BLOCK)
        .filter(|&i| bytes[i * BLOCK..i * BLOCK + 4] == [0xC0, 0x3B, 0x39, 0x98])
        .map(|i| (i * BLOCK, u32::from_be_bytes(bytes[i * BLOCK + 4..i * BLOCK + 8].try_into().unwrap())))
        .collect()
}

#[test]
fn a_journal_block_that_does_not_check_is_not_trusted() {
    let dir = scratch("journal-bad-csum");
    let (src, image) = (dir.join("src"), dir.join("fs.img"));
    build_tree(&src);
    let all =
        ["-q", "-F", "-d", src.to_str().unwrap(), "-t", "ext4", "-b", "4096", image.to_str().unwrap(), "96M"];
    if common::run_mkfs("mke2fs", &all) && debugfs(&image, false, "stats\n").is_some() {
        journal_rename(&image, "jo -c", "item 7.dat", "ITEM 7.dat");
        let (got, stats) = read_listing(&image);
        assert_eq!((stats.journal_blocks, stats.journal_pending), (1, false));
        assert_same(&got, &renamed(&src, "ITEM 7.dat"));
        let good = fs::read(&image).unwrap();
        let blocks = journal_blocks(&image);
        let at = |kind: u32| blocks.iter().find(|b| b.1 == kind).map(|b| b.0).unwrap();
        let flip = |offset: usize| {
            let mut bytes = good.clone();
            bytes[offset] ^= 0x01;
            fs::write(&image, bytes).unwrap();
            read_listing(&image)
        };
        // The commit block's checksum (a stale or half written one): the transaction was never finished, so the log
        // ends before it and the directory is as it is on disk.
        let (got, stats) = flip(at(2) + 16);
        assert_eq!((stats.journal_blocks, stats.journal_pending), (0, false));
        assert_same(&got, &on_disk(&src));
        // A descriptor block that does not check, and the copy of the directory block that its tag covers: the journal
        // is not used, and the index says it may be stale.
        let (_, stats) = flip(at(1) + 20);
        assert_eq!((stats.journal_blocks, stats.journal_pending), (0, true));
        let data = at(1) + 4096;
        let (_, stats) = flip(data + 100);
        assert_eq!((stats.journal_blocks, stats.journal_pending), (0, true));
        // The superblock's own checksum.
        let (_, stats) = flip(at(4) + 0x60);
        assert_eq!((stats.journal_blocks, stats.journal_pending), (0, true));
        fs::write(&image, &good).unwrap();
        assert_eq!(read_listing(&image).1.journal_blocks, 1);
    }
    fs::remove_dir_all(&dir).unwrap();
}

/// Files of one block each with long names in one folder, on a volume of small blocks: `mke2fs -d` gives the folder a
/// block whenever its last one is full, so every block of the folder lies between the files' and is an extent of its own.
fn build_scattered(src: &std::path::Path) {
    fs::create_dir_all(src.join("wide")).unwrap();
    for i in 0..1500 {
        fs::write(src.join(format!("wide/{i:04}-{}", "n".repeat(230))), vec![b'x'; 1000]).unwrap();
    }
}

#[test]
fn a_folder_in_hundreds_of_pieces_and_one_with_holes() {
    let dir = scratch("scattered");
    let (src, image) = (dir.join("src"), dir.join("fs.img"));
    build_scattered(&src);
    for (kind, name) in [("ext4", "extents"), ("ext2", "block map")] {
        let args = [
            "-q",
            "-F",
            "-t",
            kind,
            "-b",
            "1024",
            "-d",
            src.to_str().unwrap(),
            image.to_str().unwrap(),
            "32M",
        ];
        if !common::run_mkfs("mke2fs", &args) || debugfs(&image, false, "stats\n").is_none() {
            break;
        }
        if kind == "ext4" {
            // The levels are printed as "0/ 2": more extents than the inode and one block of them can hold.
            let tree = debugfs(&image, false, "ex /wide\n").unwrap();
            assert!(tree.lines().any(|l| l.trim_start().starts_with("2/")), "the tree is not deep:\n{tree}");
        }
        assert_same(&read_listing(&image).0, &on_disk(&src));

        // Holes: blocks of the folder that are not there, as a repair leaves them. What the other blocks name stays.
        let punched = debugfs(&image, true, "punch /wide 10 20\npunch /wide 300 300\nls /wide\n").unwrap();
        let left: Vec<&str> = punched.split_whitespace().filter(|w| w.ends_with("nnn")).collect();
        let mut want = on_disk(&src);
        want.retain(|path, _| path.strip_prefix("wide/").is_none_or(|n| left.contains(&n)));
        assert!(want.len() > 1400 && want.len() < 1490, "{name}: {}", want.len());
        assert_same(&read_listing(&image).0, &want);
    }
    fs::remove_dir_all(&dir).unwrap();
}

#[test]
fn encrypted_folders_are_reported_and_their_names_left_out() {
    let dir = scratch("encrypted");
    let (src, image) = (dir.join("src"), dir.join("fs.img"));
    build_tree(&src);
    let args = [
        "-q",
        "-F",
        "-t",
        "ext4",
        "-O",
        "encrypt",
        "-d",
        src.to_str().unwrap(),
        image.to_str().unwrap(),
        "96M",
    ];
    if common::run_mkfs("mke2fs", &args) && debugfs(&image, false, "stats\n").is_some() {
        assert_eq!(read_listing(&image).1.encrypted_dirs, 0);
        // Extents and encrypted, as the kernel marks a folder it encrypts.
        debugfs(&image, true, "sif /medium flags 0x80800\n").unwrap();
        let (got, stats) = read_listing(&image);
        assert_eq!(stats.encrypted_dirs, 1);
        let mut want = on_disk(&src);
        want.retain(|path, _| !path.starts_with("medium/"));
        assert_same(&got, &want);
    }
    fs::remove_dir_all(&dir).unwrap();
}

/// A volume that changes while it is read: `before` up to the read with that number, `after` from then on.
struct Changing<'a> {
    before: &'a [u8],
    after: &'a [u8],
    at: usize,
    reads: std::sync::atomic::AtomicUsize,
}

impl everywhere_core::ReadAt for Changing<'_> {
    fn read_exact_at(&self, buf: &mut [u8], offset: u64) -> std::io::Result<()> {
        let n = self.reads.fetch_add(1, std::sync::atomic::Ordering::SeqCst);
        let bytes = if n < self.at { self.before } else { self.after };
        let part = offset as usize..offset as usize + buf.len();
        buf.copy_from_slice(bytes.get(part).ok_or(std::io::ErrorKind::UnexpectedEof)?);
        Ok(())
    }
}

#[test]
fn a_journal_written_over_while_it_is_read_is_read_again() {
    let dir = scratch("journal-moving");
    let (src, image) = (dir.join("src"), dir.join("fs.img"));
    build_tree(&src);
    let all =
        ["-q", "-F", "-d", src.to_str().unwrap(), "-t", "ext4", "-b", "4096", image.to_str().unwrap(), "96M"];
    if common::run_mkfs("mke2fs", &all) && debugfs(&image, false, "stats\n").is_some() {
        // First a rename that is in the journal only. Then that is written home and another folder's block takes its
        // place in the journal: the copy the first journal names is now a block of `many`.
        journal_rename(&image, "jo -c", "item 7.dat", "ITEM 7.dat");
        let before = fs::read(&image).unwrap();
        std::process::Command::new("e2fsck").args(["-y", "-E", "journal_only"]).arg(&image).output().unwrap();
        let listing = debugfs(&image, false, "blocks /many\n").unwrap();
        let block: usize = listing.split_whitespace().find_map(|w| w.parse().ok()).unwrap();
        let copy = image.with_extension("block");
        let bytes = fs::read(&image).unwrap();
        fs::write(&copy, &bytes[block * 4096..(block + 1) * 4096]).unwrap();
        debugfs(&image, true, &format!("jo -c\njw -b {block} {}\njc\n", copy.display())).unwrap();
        let after = fs::read(&image).unwrap();
        let want = renamed(&src, "ITEM 7.dat");
        for at in 0..40 {
            let volume = Changing { before: &before, after: &after, at, reads: 0.into() };
            let (idx, stats) = read_ext4(&volume, b"R").unwrap();
            let mut got = indexed(&idx, "R/");
            got.remove("lost+found");
            assert!(!stats.journal_pending, "changed at read {at}");
            assert_same(&got, &want);
        }
    }
    fs::remove_dir_all(&dir).unwrap();
}
