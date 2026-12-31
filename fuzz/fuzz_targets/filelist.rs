#![no_main]
//! A file list (an `.efu` file or a plain list of paths) read into entries. The first byte picks the name it is
//! given, which decides the format.
use libfuzzer_sys::fuzz_target;

const NAMES: [&str; 4] = ["list.efu", "list.txt", "list.csv", "list"];

fuzz_target!(|data: &[u8]| {
    let Some((&choice, body)) = data.split_first() else { return };
    if let Ok(list) = everywhere_core::filelist::parse(NAMES[usize::from(choice) % NAMES.len()], body) {
        everywhere_fuzz::check(&list.index);
    }
});
