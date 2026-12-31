#![no_main]
//! Random bytes as an exFAT boot sector, cluster table and directory entry sets.
use libfuzzer_sys::fuzz_target;

fuzz_target!(|data: &[u8]| {
    let data = &everywhere_fuzz::Volume::new(data);
    if let Ok((index, _)) = everywhere_core::exfat::read_exfat(data, b"/", &everywhere_core::fat::FatOptions::default()) {
        everywhere_fuzz::check(&index);
    }
});
