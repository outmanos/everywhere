#![no_main]
//! Random bytes as a FAT boot sector, cluster table and directories.
use libfuzzer_sys::fuzz_target;

fuzz_target!(|data: &[u8]| {
    let data = &everywhere_fuzz::Volume::new(data);
    if let Ok((index, _)) = everywhere_core::fat::read_fat(data, b"/", &everywhere_core::fat::FatOptions::default()) {
        everywhere_fuzz::check(&index);
    }
});
