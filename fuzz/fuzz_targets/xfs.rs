#![no_main]
//! Random bytes as an XFS superblock, log, allocation groups, inodes and directories.
use libfuzzer_sys::fuzz_target;

fuzz_target!(|data: &[u8]| {
    let data = &everywhere_fuzz::Volume::new(data);
    if let Ok((index, _)) = everywhere_core::xfs::read_xfs(data, b"/") {
        everywhere_fuzz::check(&index);
    }
});
