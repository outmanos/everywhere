#![no_main]
//! Media, image and document files read for their properties. The first byte picks the parser, the
//! rest is the file; a file system's own length check is modelled by passing the body length.
use libfuzzer_sys::fuzz_target;

/// Extensions whose contents `props` parses, one parser each (see `props::is_candidate`).
const EXTENSIONS: [&[u8]; 22] = [
    b"mp3", b"flac", b"ogg", b"wav", b"mp4", b"jpg", b"png", b"gif", b"bmp", b"webp", b"mkv", b"avi",
    b"docx", b"odt", b"odp", b"pdf", b"tif", b"tga", b"exe", b"eml", b"ico", b"epub",
];

/// A sized reader over the fuzz input (`props::extract` takes a `&dyn ReadAt`).
struct Bytes<'a>(&'a [u8]);

impl everywhere_core::ReadAt for Bytes<'_> {
    fn read_exact_at(&self, buf: &mut [u8], offset: u64) -> std::io::Result<()> {
        everywhere_core::ReadAt::read_exact_at(self.0, buf, offset)
    }
}

fuzz_target!(|data: &[u8]| {
    let Some((&choice, body)) = data.split_first() else {
        return;
    };
    // After the extensions: what is kept beside a file, a summary information stream or a folder's desktop.ini.
    let Some(extension) = EXTENSIONS.get(usize::from(choice) % (EXTENSIONS.len() + 1)) else {
        let _ = everywhere_core::props::sources::summary_information(body);
        let _ = everywhere_core::props::sources::desktop_ini(body);
        return;
    };
    if !everywhere_core::props::is_candidate(extension) {
        return;
    }
    let _ = everywhere_core::props::extract(&Bytes(body), body.len() as u64, extension);
});
