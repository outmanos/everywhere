#![no_main]
//! Random bytes as an ext2/3/4 superblock, inode tables, directories and a journal.
use libfuzzer_sys::fuzz_target;

fuzz_target!(|data: &[u8]| {
    let data = &everywhere_fuzz::Volume::new(data);
    if let Ok((index, _)) = everywhere_core::ext4::read_ext4(data, b"/") {
        everywhere_fuzz::check(&index);
    }
});
