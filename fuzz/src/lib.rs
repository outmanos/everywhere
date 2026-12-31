//! The volume targets' input. Either plain bytes (the volume is the input, its length the input's length), or a
//! sparse image: `EWSPARSE`, the volume's length (u64 little-endian), then runs of an offset (u64), a length (u32) and
//! that many bytes, or with the length's top bit set, one byte that fills the run. A sparse image reads as zeros wherever no run covers it, so a whole freshly made file system,
//! which is mostly zeros, fits in a small seed (`make-sparse.py` writes them) and the fuzzer can still reach every
//! structure in it.

pub mod servers;

use std::io;

const MAGIC: &[u8; 8] = b"EWSPARSE";
/// A volume larger than this would only make the readers walk zeros.
const MAX_VOLUME: u64 = 1 << 32;

pub enum Volume<'a> {
    Plain(&'a [u8]),
    Sparse { len: u64, runs: Vec<Run<'a>> },
}

impl<'a> Volume<'a> {
    pub fn new(data: &'a [u8]) -> Self {
        let Some(rest) = data.strip_prefix(MAGIC) else { return Volume::Plain(data) };
        let Some((len, mut rest)) = rest.split_first_chunk::<8>() else { return Volume::Plain(data) };
        let len = u64::from_le_bytes(*len).min(MAX_VOLUME);
        let mut runs = Vec::new();
        while let Some((offset, after)) = rest.split_first_chunk::<8>() {
            let Some((size, after)) = after.split_first_chunk::<4>() else { break };
            let (offset, size) = (u64::from_le_bytes(*offset), u32::from_le_bytes(*size));
            if size & FILL != 0 {
                // A fill run: one byte, repeated.
                let Some((&byte, after)) = after.split_first() else { break };
                runs.push(Run::Fill(offset, u64::from(size & !FILL), byte));
                rest = after;
            } else {
                let size = (size as usize).min(after.len());
                runs.push(Run::Bytes(offset, &after[..size]));
                rest = &after[size..];
            }
        }
        Volume::Sparse { len, runs }
    }
}

/// The length's top bit: the run is one byte repeated that many times (an image's 0xFF-filled log, say).
const FILL: u32 = 1 << 31;

pub enum Run<'a> {
    Bytes(u64, &'a [u8]),
    Fill(u64, u64, u8),
}

impl Run<'_> {
    fn span(&self) -> (u64, u64) {
        match *self {
            Run::Bytes(start, bytes) => (start, start.saturating_add(bytes.len() as u64)),
            Run::Fill(start, len, _) => (start, start.saturating_add(len)),
        }
    }
}

impl everywhere_core::ReadAt for Volume<'_> {
    fn read_exact_at(&self, buf: &mut [u8], offset: u64) -> io::Result<()> {
        match self {
            Volume::Plain(data) => everywhere_core::ReadAt::read_exact_at(*data, buf, offset),
            Volume::Sparse { len, runs } => {
                let end = offset.checked_add(buf.len() as u64).ok_or(io::ErrorKind::UnexpectedEof)?;
                if end > *len {
                    return Err(io::ErrorKind::UnexpectedEof.into());
                }
                buf.fill(0);
                // Later runs win where runs overlap, as a write over an earlier one would.
                for run in runs {
                    let (start, stop) = run.span();
                    if stop <= offset || start >= end {
                        continue;
                    }
                    let (from, to) = (start.max(offset), stop.min(end));
                    let out = &mut buf[(from - offset) as usize..(to - offset) as usize];
                    match *run {
                        Run::Bytes(_, bytes) => out.copy_from_slice(&bytes[(from - start) as usize..(to - start) as usize]),
                        Run::Fill(_, _, byte) => out.fill(byte),
                    }
                }
                Ok(())
            }
        }
    }
}

/// What holds for every index, whatever it was read from: its paths are those of what it says, and lead nowhere else.
pub fn check(index: &everywhere_core::Index) {
    for id in 0..index.len() as u32 {
        let name = index.name(id);
        assert!(!name.contains(&0), "a NUL in the name of entry {id}");
        let Some(parent) = index.parent(id) else { continue };
        assert!(parent < id, "entry {id} is before its folder {parent}");
        assert!(index.is_dir(parent), "entry {id} is in {parent}, which is no folder");
        assert!(!name.contains(&b'/') && !matches!(name, b"" | b"." | b".."), "{:?} leads elsewhere", name.escape_ascii());
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use everywhere_core::ReadAt;

    fn read(v: &Volume, offset: u64, n: usize) -> io::Result<Vec<u8>> {
        let mut buf = vec![0xAA; n];
        v.read_exact_at(&mut buf, offset).map(|()| buf)
    }

    #[test]
    fn a_sparse_image_reads_its_runs_fills_and_zeros() {
        let mut seed = b"EWSPARSE".to_vec();
        seed.extend(100u64.to_le_bytes());
        seed.extend(10u64.to_le_bytes());
        seed.extend(3u32.to_le_bytes());
        seed.extend(b"abc");
        seed.extend(20u64.to_le_bytes());
        seed.extend((5 | FILL).to_le_bytes());
        seed.push(0xFF);
        let v = Volume::new(&seed);
        assert_eq!(read(&v, 8, 7).unwrap(), b"\0\0abc\0\0");
        assert_eq!(read(&v, 19, 7).unwrap(), [0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0]);
        assert_eq!(read(&v, 90, 10).unwrap(), vec![0; 10]);
        assert!(read(&v, 95, 10).is_err(), "past the volume's length");
        assert!(read(&v, u64::MAX - 2, 10).is_err());
        // Anything else is the volume itself.
        let plain = Volume::new(b"0123456789");
        assert_eq!(read(&plain, 2, 3).unwrap(), b"234");
        assert!(read(&plain, 8, 3).is_err());
        // A cut-off seed keeps what it has.
        let cut = Volume::new(&seed[..31]);
        assert_eq!(read(&cut, 10, 3).unwrap(), b"abc");
    }

    /// Each image beside its sparse seed (`EVERYWHERE_SPARSE_IMAGES` = a folder with `<fs>.img` and `whole-<fs>.img`,
    /// as make-images.sh leaves them with KEEP=1) reads to the same index.
    #[test]
    fn a_whole_image_and_its_sparse_seed_read_the_same() {
        let Ok(dir) = std::env::var("EVERYWHERE_SPARSE_IMAGES") else { return };
        let dir = std::path::Path::new(&dir);
        let mut compared = 0;
        for fs in ["ext4", "ntfs", "btrfs", "xfs"] {
            let (Ok(image), Ok(seed)) = (std::fs::read(dir.join(format!("{fs}.img"))), std::fs::read(dir.join(format!("whole-{fs}.img"))))
            else {
                continue;
            };
            let names = |v: &Volume| -> Vec<Vec<u8>> {
                let index = match fs {
                    "ext4" => everywhere_core::ext4::read_ext4(v, b"/").map(|r| r.0),
                    "ntfs" => everywhere_core::ntfs::read_ntfs(v, b"/").map(|r| r.0),
                    "xfs" => everywhere_core::xfs::read_xfs(v, b"/").map(|r| r.0),
                    _ => everywhere_core::btrfs::read_btrfs(
                        v,
                        &[everywhere_core::btrfs::BtrfsMount { subvol_path: b"/".to_vec(), mount_point: b"/".to_vec() }],
                        &everywhere_core::btrfs::BtrfsOptions::default(),
                    )
                    .map(|r| r.0),
                }
                .unwrap_or_else(|e| panic!("{fs}: {e}"));
                let mut names: Vec<Vec<u8>> = (0..index.len() as u32).map(|id| index.path_lossy(id).into_bytes()).collect();
                names.sort();
                names
            };
            let (whole, sparse) = (names(&Volume::Plain(&image)), names(&Volume::new(&seed)));
            // A fresh NTFS image holds only its root (mkntfs cannot fill one), and so does XFS before xfsprogs 6.13.
            assert!(!whole.is_empty(), "{fs}: no entries");
            assert_eq!(whole, sparse, "{fs}");
            eprintln!("{fs}: {} entries, the same from the sparse seed", whole.len());
            compared += 1;
        }
        assert!(compared > 0, "no image pairs in {}", dir.display());
    }
}
