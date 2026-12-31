//! Compares the NTFS reader with what the operating system reports for a real volume.
//!
//! Needs a fixture made by `ci/ntfs-fixture.sh`:
//! - `EVERYWHERE_NTFS_IMAGE`: image file, block device or `\\.\X:` volume
//! - `EVERYWHERE_NTFS_LISTING`: the listing the script wrote
//!
//! Without them the test is skipped, unless `EVERYWHERE_NTFS_REQUIRED` is set.

use std::collections::BTreeMap;
use std::env;
use std::fs::{self, File};

use everywhere_core::ntfs::read_ntfs;

/// 1601-01-01 to 1970-01-01 in 100 ns ticks.
const UNIX_EPOCH_FILETIME: i64 = 116_444_736_000_000_000;

#[test]
fn matches_the_file_system_listing() {
    let (Ok(image), Ok(listing)) = (env::var("EVERYWHERE_NTFS_IMAGE"), env::var("EVERYWHERE_NTFS_LISTING"))
    else {
        assert!(env::var_os("EVERYWHERE_NTFS_REQUIRED").is_none(), "NTFS fixture variables are not set");
        eprintln!("skipped: no NTFS fixture");
        return;
    };
    let src = File::open(&image).expect("open NTFS image");
    let (idx, stats) = read_ntfs(&src, b"R").expect("read NTFS image");
    eprintln!("{stats:?}");

    // path relative to the fixture folder -> (is directory, size, unix seconds)
    let mut got = BTreeMap::new();
    for id in 0..idx.len() as u32 {
        let path = idx.path_lossy(id).replace('\\', "/");
        if let Some(rel) = path.strip_prefix("R/fx/") {
            let secs = (idx.mtime(id) - UNIX_EPOCH_FILETIME) as f64 / 1e7;
            // The record's own times and attributes are read: every entry has all three dates.
            assert!(idx.created(id) > 0 && idx.accessed(id) > 0 && idx.changed(id) > 0, "dates of {rel}");
            assert_eq!(idx.attributes(id) & 0x10 != 0, idx.is_dir(id), "directory attribute of {rel}");
            let previous = got.insert(rel.to_owned(), (idx.is_dir(id), idx.size(id), secs));
            assert!(previous.is_none(), "{rel} is indexed twice");
        }
    }
    let mut want = BTreeMap::new();
    for line in fs::read_to_string(&listing).expect("read listing").lines() {
        let f: Vec<&str> = line.split('\t').collect();
        assert_eq!(f.len(), 4, "bad listing line: {line}");
        want.insert(
            f[0].to_owned(),
            (f[1] == "d", f[2].parse::<u64>().unwrap(), f[3].parse::<f64>().unwrap()),
        );
    }
    assert!(want.len() > 3000, "listing is too small to be the fixture");

    let missing: Vec<_> = want.keys().filter(|k| !got.contains_key(*k)).take(10).collect();
    let extra: Vec<_> = got.keys().filter(|k| !want.contains_key(*k)).take(10).collect();
    assert!(
        missing.is_empty() && extra.is_empty(),
        "missing from index: {missing:?}; not on disk: {extra:?}"
    );

    for (path, &(is_dir, size, secs)) in &want {
        let (got_dir, got_size, got_secs) = got[path];
        assert_eq!(got_dir, is_dir, "type of {path}");
        if !is_dir {
            assert_eq!(got_size, size, "size of {path}");
        }
        assert!((got_secs - secs).abs() <= 2.0, "mtime of {path}: {got_secs} vs {secs}");
    }
    assert_eq!(stats.bad_records, 0);
}
