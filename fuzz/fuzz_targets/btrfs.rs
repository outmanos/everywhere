#![no_main]
//! Random bytes as a btrfs superblock and trees.
use libfuzzer_sys::fuzz_target;

fuzz_target!(|data: &[u8]| {
    let data = &everywhere_fuzz::Volume::new(data);
    let mounts = [everywhere_core::btrfs::BtrfsMount {
        subvol_path: b"/".to_vec(),
        mount_point: b"/".to_vec(),
    }];
    if let Ok((index, _)) = everywhere_core::btrfs::read_btrfs(&[data], &mounts, &everywhere_core::btrfs::BtrfsOptions::default()) {
        everywhere_fuzz::check(&index);
    }
});
