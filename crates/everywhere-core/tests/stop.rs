//! Reading that is told to stop. In a program of its own: it cannot be started again.
#![cfg(target_os = "linux")]

use everywhere_core::{DirectFile, ReadAt, WalkOptions, stop_reading, walk};

#[test]
fn what_is_read_when_it_is_told_to_stop_is_an_error_not_a_short_list() {
    let dir = std::env::temp_dir().join(format!("everywhere-stop-{}", std::process::id()));
    std::fs::create_dir_all(dir.join("sub")).unwrap();
    std::fs::write(dir.join("sub/file"), vec![7; 4096]).unwrap();
    let mut data = [0; 16];
    // Not every file system a test runs on reads past the cache.
    let direct =
        DirectFile::open(&dir.join("sub/file")).ok().filter(|f| f.read_exact_at(&mut data, 0).is_ok());
    assert_eq!(walk(&dir, &WalkOptions::default()).unwrap().0.len(), 3);
    stop_reading();
    assert!(walk(&dir, &WalkOptions::default()).is_err());
    assert!(direct.is_none_or(|f| f.read_exact_at(&mut data, 0).is_err()));
    // The contents of files are still read: a file whose properties are being read is not one without any.
    let file = std::fs::File::open(dir.join("sub/file")).unwrap();
    file.read_exact_at(&mut data, 0).unwrap();
    assert_eq!(data, [7; 16]);
    std::fs::remove_dir_all(dir).unwrap();
}
