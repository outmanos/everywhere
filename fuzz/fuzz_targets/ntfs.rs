#![no_main]
//! Random bytes as an NTFS boot sector, MFT and attribute lists. The reader must answer with an
//! error or an index, never a panic, an enormous allocation or a loop.
use libfuzzer_sys::fuzz_target;

fuzz_target!(|data: &[u8]| {
    let data = &everywhere_fuzz::Volume::new(data);
    if let Ok((index, _)) = everywhere_core::ntfs::read_ntfs(data, b"/") {
        everywhere_fuzz::check(&index);
    }
    // As mounted, where owners, links and long attributes count too.
    #[cfg(target_os = "linux")]
    if let Ok(options) = everywhere_core::ntfs::NtfsOptions::from_mount("ntfs3", "rw,uid=0,gid=0,iocharset=utf8") {
        let root = everywhere_core::Perm { uid: 0, gid: 0, mode: 0o755 };
        let shown = everywhere_core::ntfs::Shown { options, root, ask: &|_| Some(root) };
        if let Ok((index, _)) = everywhere_core::ntfs::read_mounted_ntfs(data, b"/", shown) {
        everywhere_fuzz::check(&index);
    }
    }
});
