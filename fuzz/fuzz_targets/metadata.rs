#![no_main]
//! A `.metadata.efu` file anyone can put beside their files, which the service reads: the text read both ways
//! (names relative to the file's folder, and full paths), looked up, and laid over a file's own properties.
use everywhere_core::props::{Props, metadata};
use libfuzzer_sys::fuzz_target;

fuzz_target!(|data: &[u8]| {
    for parsed in [metadata::Metadata::parse(data), metadata::Metadata::parse_full_paths(data)] {
        // Every name the file writes is looked up, as the service does to find the entries it names.
        for name in parsed.written() {
            let _ = metadata::key(name);
            let _ = parsed.get(name);
            let _ = parsed.get_path(name);
        }
        let mut props = Props::default();
        let _ = metadata::overlay(&mut props, [(&parsed, "a.txt"), (&parsed, "sub/b.txt")]);
    }
    // Names that are not in the file, as text of any shape.
    let text = String::from_utf8_lossy(data);
    let _ = metadata::key(&text);
    let _ = metadata::full_key(&text);
});
