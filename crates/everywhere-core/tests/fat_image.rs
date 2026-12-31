//! The FAT and exFAT readers on images: two written by the Linux kernel (`tests/data`, made by `tools/fat-vm.sh`), and
//! fresh ones made with `mkfs.vfat` and filled with `mcopy`, skipped when those are missing unless
//! `EVERYWHERE_FS_TOOLS_REQUIRED` is set. Mounted volumes are compared with the kernel in `fat_mounted.rs`.
#![cfg(unix)]

mod common;

use std::fs::{self, File, FileTimes};
use std::io;
use std::process::Command;
use std::time::{Duration, UNIX_EPOCH};

use common::{assert_same, expand, fat_time, fat_tree, indexed, on_disk, run_mkfs, scratch};
use everywhere_core::exfat::read_exfat;
use everywhere_core::fat::{FatOptions, FatStats, read_fat};
use everywhere_core::{Index, Perm};

fn fat_image() -> Vec<u8> {
    expand(include_bytes!("data/fat.sparse"))
}

fn exfat_image() -> Vec<u8> {
    expand(include_bytes!("data/exfat.sparse"))
}

fn fat(image: &[u8]) -> io::Result<(Index, FatStats)> {
    read_fat(image, b"R", &FatOptions::default())
}

fn exfat(image: &[u8]) -> io::Result<(Index, FatStats)> {
    read_exfat(image, b"R", &FatOptions::default())
}

#[test]
fn images_written_by_the_kernel_hold_the_tree_it_was_given() {
    // FAT keeps the day of the last access only, exFAT the time of it.
    for ((idx, stats), access_step) in
        [(fat(&fat_image()).unwrap(), 86400), (exfat(&exfat_image()).unwrap(), 2)]
    {
        eprintln!("{stats:?}");
        let mut got = indexed(&idx, "R/");
        for (path, size) in fat_tree() {
            let entry = got.remove(&path).unwrap_or_else(|| panic!("{path} is missing"));
            let mode = if path == "READONLY" { 0o555 } else { 0o777 };
            let time = fat_time(&path) as i64;
            assert_eq!(entry, (size.is_none(), size.unwrap_or(0), time, 0, 0, mode), "{path}");
            let id = (0..idx.len() as u32).find(|&id| idx.path_lossy(id) == format!("R/{path}")).unwrap();
            let secs = |t: i64| t / 10_000_000 - 11_644_473_600;
            assert_eq!(secs(idx.accessed(id)), time / access_step * access_step, "access time of {path}");
            assert!(secs(idx.created(id)) > 1_797_000_000, "creation time of {path}");
        }
        assert!(got.is_empty(), "not in the tree: {:?}", got.keys());
        assert!((1..idx.len() as u32).all(|id| idx.parent(id).unwrap() < id));
    }
}

#[test]
fn owners_and_modes_are_those_of_the_mount() {
    let of = |fstype: &str, options: &str| {
        let opts = FatOptions::from_mount(fstype, options, 0).unwrap();
        if fstype == "exfat" {
            read_exfat(&exfat_image()[..], b"R", &opts).unwrap().0
        } else {
            read_fat(&fat_image()[..], b"R", &opts).unwrap().0
        }
    };
    for fstype in ["vfat", "exfat"] {
        let idx = of(fstype, "rw,uid=1000,gid=984,fmask=0137,dmask=0077,iocharset=utf8,utf8");
        for id in 0..idx.len() as u32 {
            let mode = match (idx.is_dir(id), idx.path_lossy(id).as_str()) {
                (true, _) => 0o700,
                (false, "R/READONLY") => 0o440,
                _ => 0o640,
            };
            assert_eq!(idx.perm(id), Perm { uid: 1000, gid: 984, mode }, "{}", idx.path_lossy(id));
        }
        assert!(!idx.is_visible(&idx.visible_to(1001, &[1001]), 1), "another account");
    }
}

/// Changes bytes of an image and says whether it is still read.
fn damaged(image: &[u8], change: impl Fn(&mut [u8])) -> bool {
    let mut image = image.to_vec();
    change(&mut image);
    let read = if &image[3..8] == b"EXFAT" { exfat(&image) } else { fat(&image) };
    read.is_ok()
}

fn find(image: &[u8], what: &[u8]) -> usize {
    image.windows(what.len()).position(|w| w == what).unwrap()
}

#[test]
fn damage_is_an_error_and_not_a_guess() {
    let image = fat_image();
    assert!(damaged(&image, |_| ()));
    // `EMPTYD~1` made to begin where `DOCS` does, or where there is nothing, and a folder that contains itself.
    let (docs, empty) = (find(&image, b"DOCS       "), find(&image, b"EMPTYD~1   "));
    let start = |at: usize| [image[at + 26], image[at + 27]];
    assert!(
        !damaged(&image, |i| i[empty + 26..empty + 28].copy_from_slice(&start(docs))),
        "a shared cluster"
    );
    assert!(!damaged(&image, |i| i[empty + 26..empty + 28].copy_from_slice(&[0xF0, 0x0F])), "outside");
    assert!(!damaged(&image, |i| i[docs] = b'/'), "a name with a slash");
    assert!(!damaged(&image[..docs], |_| ()), "cut off");

    let image = exfat_image();
    assert!(damaged(&image, |_| ()));
    let name: Vec<u8> = "README.TXT".encode_utf16().flat_map(u16::to_le_bytes).collect();
    let at = find(&image, &name);
    assert!(!damaged(&image, |i| i[at] = b'S'), "a checksum");
    assert!(!damaged(&image, |i| i[96..100].copy_from_slice(&[0xFF; 4])), "the top folder outside");
    assert!(!damaged(&image, |i| i[92..96].copy_from_slice(&[0xFF; 4])), "too many clusters");
    assert!(!damaged(&image, |i| i[110] = 2), "two tables");
    assert!(!damaged(&image[..at], |_| ()), "cut off");
}

#[test]
fn fresh_images_of_each_width() {
    let dir = scratch("fat");
    let src = dir.join("src");
    fs::create_dir(&src).unwrap();
    // mtools cannot write a name beyond U+FFFF; the kernel's images have one.
    let tree: Vec<_> = fat_tree().into_iter().filter(|(path, _)| !path.contains('\u{1F600}')).collect();
    for (path, size) in &tree {
        match size {
            None => fs::create_dir(src.join(path)).unwrap(),
            Some(size) => fs::write(src.join(path), vec![0; *size as usize]).unwrap(),
        }
    }
    for (path, _) in &tree {
        let at = UNIX_EPOCH + Duration::from_secs(fat_time(path));
        File::open(src.join(path)).unwrap().set_times(FileTimes::new().set_modified(at)).unwrap();
    }
    for (bits, size, args) in [
        (12, 2 << 20, &["-F", "12"][..]),
        (16, 32 << 20, &["-F", "16"]),
        (32, 64 << 20, &["-F", "32", "-s", "1"]),
        (32, 300 << 20, &["-F", "32", "-S", "4096"]),
    ] {
        let image = dir.join("fat.img");
        File::create(&image).unwrap().set_len(size).unwrap();
        let path = image.to_str().unwrap();
        if !run_mkfs("mkfs.vfat", &[args, &[path]].concat()) {
            break;
        }
        // Folders and files with their times; the names are in UTF-8.
        let mut copy = Command::new("mcopy");
        copy.env("LC_ALL", "C.UTF-8").env("TZ", "UTC").args(["-s", "-p", "-m", "-Q", "-i", path]);
        copy.args(fs::read_dir(&src).unwrap().map(|e| e.unwrap().path())).arg("::");
        match copy.output() {
            Ok(out) => assert!(out.status.success(), "{}", String::from_utf8_lossy(&out.stderr)),
            Err(_) => {
                assert!(std::env::var_os("EVERYWHERE_FS_TOOLS_REQUIRED").is_none(), "mcopy is not installed");
                break;
            }
        }
        let (idx, stats) = read_fat(&File::open(&image).unwrap(), b"R", &FatOptions::default()).unwrap();
        assert_eq!(stats.bits, bits);
        let plain = |mut l: common::Listing| {
            l.values_mut().for_each(|e| (e.3, e.4, e.5) = (0, 0, 0)); // owners and modes are not on the volume
            l
        };
        assert_same(&plain(indexed(&idx, "R/")), &plain(on_disk(&src)));
    }
    fs::remove_dir_all(&dir).unwrap();
}
