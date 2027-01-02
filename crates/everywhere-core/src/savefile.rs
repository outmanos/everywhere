//! How the files the program keeps for itself are written and read: whole or not at all. A file is written beside the
//! one it replaces and renamed over it, so a crash or a power cut leaves the old one or the new one; a write that fails
//! (a full disk) takes what it wrote away again. The file ends in a checksum of the rest, so one that was damaged on the
//! disk is refused instead of being believed.
//!
//! ```text
//! the contents | "EVWSUM\0\0" | CRC-32C of the contents, u32 little-endian
//! ```
//! A file from a version before the checksum has no such end and is handed on as it is.

use std::fs::File;
use std::io::{self, BufWriter, Read, Seek, SeekFrom, Write};
use std::path::{Path, PathBuf};
use std::time::Duration;

const MAGIC: [u8; 8] = *b"EVWSUM\0\0";
/// What `save` adds to the contents.
pub const END_LEN: usize = MAGIC.len() + 4;

fn damaged() -> io::Error {
    io::Error::new(io::ErrorKind::InvalidData, "the file is damaged (its checksum does not match)")
}

/// Whether `path` is to be written again now that something in it changed: all of it is written each time, and something
/// changes all day. A file is written as often as makes a gigabyte a day, but not sooner than `least` after the last time
/// and once a day at the least (Everything saves once a day). What a crash loses by that is read from the disk again or is
/// history; the programs save when they end.
pub fn due(path: &Path, least: Duration) -> bool {
    let Ok(file) = path.metadata() else { return true };
    let wait = wait_after(file.len(), least);
    // A date in the future says nothing.
    file.modified().ok().and_then(|at| at.elapsed().ok()).is_none_or(|ago| ago >= wait)
}

fn wait_after(size: u64, least: Duration) -> Duration {
    const DAY: Duration = Duration::from_secs(24 * 60 * 60);
    const A_DAY: u64 = 1 << 30;
    Duration::from_secs(size.saturating_mul(DAY.as_secs()) / A_DAY).max(least).min(DAY)
}

/// The file `save` writes before it takes the place of `path`.
pub fn temporary(path: &Path) -> PathBuf {
    let mut tmp = path.as_os_str().to_owned();
    tmp.push(".tmp");
    tmp.into()
}

/// Sums what passes through it.
struct Summed<T> {
    inner: T,
    sum: u32,
}

impl<T: Write> Write for Summed<T> {
    fn write(&mut self, data: &[u8]) -> io::Result<usize> {
        let n = self.inner.write(data)?;
        self.sum = crc32c::crc32c_append(self.sum, &data[..n]);
        Ok(n)
    }

    fn flush(&mut self) -> io::Result<()> {
        self.inner.flush()
    }
}

impl<T: Read> Read for Summed<T> {
    fn read(&mut self, data: &mut [u8]) -> io::Result<usize> {
        let n = self.inner.read(data)?;
        self.sum = crc32c::crc32c_append(self.sum, &data[..n]);
        Ok(n)
    }
}

/// Replaces `path` by what `contents` writes.
pub fn save(path: &Path, contents: impl FnOnce(&mut dyn Write) -> io::Result<()>) -> io::Result<()> {
    let tmp = temporary(path);
    let result = (|| {
        let mut out = Summed { inner: BufWriter::new(File::create(&tmp)?), sum: 0 };
        contents(&mut out)?;
        let sum = out.sum;
        out.write_all(&MAGIC)?;
        out.write_all(&sum.to_le_bytes())?;
        out.inner.into_inner().map_err(|e| e.into_error())?.sync_all()?;
        std::fs::rename(&tmp, path)?;
        in_its_folder(path)
    })();
    if result.is_err() {
        // On a full disk the part that was written is what keeps it full.
        let _ = std::fs::remove_file(&tmp);
    }
    result
}

/// Has the renaming itself on the disk: until then a power cut brings the old file back, though the save was confirmed.
#[cfg(unix)]
fn in_its_folder(path: &Path) -> io::Result<()> {
    match path.parent() {
        Some(folder) if !folder.as_os_str().is_empty() => File::open(folder)?.sync_all(),
        _ => Ok(()),
    }
}

#[cfg(not(unix))]
fn in_its_folder(_: &Path) -> io::Result<()> {
    Ok(())
}

/// The checksum in the end of a file, when it has one.
fn sum_in(end: &[u8]) -> Option<u32> {
    let sum = end.strip_prefix(&MAGIC)?;
    Some(u32::from_le_bytes(sum.try_into().ok()?))
}

/// The contents of a file `save` wrote, `most` bytes at the most.
pub fn load(path: &Path, most: u64) -> io::Result<Vec<u8>> {
    let mut data = Vec::new();
    File::open(path)?.take(most.saturating_add(END_LEN as u64 + 1)).read_to_end(&mut data)?;
    if let Some(body) = data.len().checked_sub(END_LEN)
        && let Some(sum) = sum_in(&data[body..])
    {
        data.truncate(body);
        if crc32c::crc32c(&data) != sum {
            return Err(damaged());
        }
    }
    if data.len() as u64 > most {
        return Err(io::Error::new(io::ErrorKind::InvalidData, "the file is too large"));
    }
    Ok(data)
}

/// The same for contents too large to hold beside what is made of them: `read` gets the contents and their length, and
/// its result counts only if it read them all and they are what was saved.
pub fn load_with<T>(path: &Path, read: impl FnOnce(&mut dyn Read, u64) -> io::Result<T>) -> io::Result<T> {
    let mut file = File::open(path)?;
    let len = file.metadata()?.len();
    let mut end = [0u8; END_LEN];
    let sum = match len.checked_sub(END_LEN as u64) {
        Some(body) => {
            file.seek(SeekFrom::Start(body))?;
            file.read_exact(&mut end)?;
            file.seek(SeekFrom::Start(0))?;
            sum_in(&end)
        }
        None => None,
    };
    let body = if sum.is_some() { len - END_LEN as u64 } else { len };
    let mut contents = Summed { inner: file.take(body), sum: 0 };
    let made = read(&mut contents, body)?;
    match sum {
        Some(sum) if contents.inner.limit() != 0 || contents.sum != sum => Err(damaged()),
        _ => Ok(made),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn folder(name: &str) -> PathBuf {
        let dir = std::env::temp_dir().join(format!("everywhere-savefile-{name}-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir(&dir).unwrap();
        dir
    }

    fn all(path: &Path) -> io::Result<Vec<u8>> {
        load_with(path, |from, len| {
            let mut data = Vec::new();
            from.read_to_end(&mut data)?;
            assert_eq!(data.len() as u64, len);
            Ok(data)
        })
    }

    #[test]
    fn a_changed_or_cut_file_is_not_taken_for_the_one_saved() {
        let dir = folder("damage");
        let path = dir.join("file");
        let text: Vec<u8> = (0..2000u32).flat_map(|n| n.to_le_bytes()).collect();
        save(&path, |out| text.chunks(77).try_for_each(|part| out.write_all(part))).unwrap();
        assert_eq!((load(&path, 8000).unwrap(), all(&path).unwrap()), (text.clone(), text.clone()));
        assert!(load(&path, 7999).is_err(), "more than was asked for");
        assert!(!temporary(&path).exists());
        let good = std::fs::read(&path).unwrap();
        assert_eq!(good.len(), text.len() + END_LEN);
        for at in (0..good.len()).step_by(61).chain(good.len() - END_LEN..good.len()) {
            let mut bad = good.clone();
            bad[at] ^= 1 << (at % 8);
            std::fs::write(&path, &bad).unwrap();
            // With its end damaged it may pass for a file without one, which the reader of the contents then refuses for
            // being too long; what comes back is never the length that was saved.
            for got in [load(&path, 1 << 20), all(&path)].into_iter().flatten() {
                assert!(at >= text.len() && got.len() == good.len(), "byte {at}");
            }
            std::fs::write(&path, &good[..at]).unwrap();
            for got in [load(&path, 1 << 20), all(&path)].into_iter().flatten() {
                assert_eq!(got.len(), at, "no sum left to check");
            }
        }
        // A file from before the checksum, and one too short to have it.
        for old in [&b"written by an older version"[..], b"short", b""] {
            std::fs::write(&path, old).unwrap();
            assert_eq!((load(&path, 100).unwrap(), all(&path).unwrap()), (old.to_vec(), old.to_vec()));
        }
        std::fs::remove_dir_all(dir).unwrap();
    }

    #[test]
    fn a_large_file_is_written_seldom() {
        let minutes = |n: u64| Duration::from_secs(n * 60);
        assert_eq!(wait_after(1000, minutes(5)), minutes(5));
        assert_eq!(wait_after(64 << 20, minutes(1)), minutes(90));
        assert_eq!(wait_after(512 << 20, minutes(5)), minutes(12 * 60));
        assert_eq!(wait_after(5 << 30, minutes(5)), minutes(24 * 60));
        let dir = folder("due");
        let path = dir.join("file");
        assert!(due(&path, minutes(5)), "there is none yet");
        save(&path, |out| out.write_all(b"new")).unwrap();
        assert!(!due(&path, minutes(5)) && due(&path, Duration::ZERO));
        let old = std::time::SystemTime::now() - minutes(6);
        File::options().write(true).open(&path).unwrap().set_modified(old).unwrap();
        assert!(due(&path, minutes(5)) && !due(&path, minutes(7)));
        std::fs::remove_dir_all(dir).unwrap();
    }

    #[test]
    fn a_failed_save_leaves_the_old_file_and_nothing_else() {
        let dir = folder("failed");
        let path = dir.join("file");
        save(&path, |out| out.write_all(b"old")).unwrap();
        let failed = save(&path, |out| {
            out.write_all(&[1; 100_000])?;
            Err(io::Error::other("stopped"))
        });
        assert!(failed.is_err());
        assert_eq!(load(&path, 10).unwrap(), b"old");
        assert_eq!(std::fs::read_dir(&dir).unwrap().count(), 1);
        // A disk with no room left: every write to /dev/full says so.
        #[cfg(target_os = "linux")]
        for size in [10, 100_000] {
            std::os::unix::fs::symlink("/dev/full", temporary(&path)).unwrap();
            let failed = save(&path, |out| out.write_all(&vec![1; size])).unwrap_err();
            assert_eq!(failed.kind(), io::ErrorKind::StorageFull);
            assert_eq!(load(&path, 10).unwrap(), b"old");
            assert_eq!(std::fs::read_dir(&dir).unwrap().count(), 1);
        }
        std::fs::remove_dir_all(dir).unwrap();
    }
}
