//! Reading raw volumes: positioned reads and little-endian field access.

use std::fs::File;
use std::io;

/// Set when the program is about to end: what is being read of the disks is not needed any more.
#[cfg(target_os = "linux")]
static STOPPED: std::sync::atomic::AtomicBool = std::sync::atomic::AtomicBool::new(false);

/// Has every reader of a mounted volume (`DirectFile`) and every walk give up with an error, for good. For a program that
/// ends. What reads the contents of files goes on: a file must not count as one that holds nothing.
#[cfg(target_os = "linux")]
pub fn stop_reading() {
    STOPPED.store(true, std::sync::atomic::Ordering::Release);
}

/// An error once `stop_reading` was called. Asked again when something was read whole: a reader may pass over errors.
#[cfg(target_os = "linux")]
pub(crate) fn still_reading() -> io::Result<()> {
    if STOPPED.load(std::sync::atomic::Ordering::Acquire) {
        return Err(io::Error::new(io::ErrorKind::Interrupted, "stopped"));
    }
    Ok(())
}

/// Positioned reads. Implementations must be safe to call from several threads.
pub trait ReadAt: Sync {
    fn read_exact_at(&self, buf: &mut [u8], offset: u64) -> io::Result<()>;
}

#[cfg(unix)]
impl ReadAt for File {
    fn read_exact_at(&self, buf: &mut [u8], offset: u64) -> io::Result<()> {
        std::os::unix::fs::FileExt::read_exact_at(self, buf, offset)
    }
}

#[cfg(windows)]
impl ReadAt for File {
    fn read_exact_at(&self, mut buf: &mut [u8], mut offset: u64) -> io::Result<()> {
        use std::os::windows::fs::FileExt;
        while !buf.is_empty() {
            match self.seek_read(buf, offset)? {
                0 => return Err(io::ErrorKind::UnexpectedEof.into()),
                n => {
                    buf = &mut buf[n..];
                    offset += n as u64;
                }
            }
        }
        Ok(())
    }
}

/// A block device opened so that reads bypass the page cache.
///
/// A mounted btrfs volume writes its metadata without going through the block
/// device's page cache, so ordinary reads of the device can return blocks cached
/// by an earlier read that the file system has since rewritten. Direct reads
/// always come from the disk.
#[cfg(target_os = "linux")]
#[derive(Debug)]
pub struct DirectFile {
    file: File,
}

#[cfg(target_os = "linux")]
impl DirectFile {
    /// Direct I/O needs offsets, lengths and buffers aligned to the device's block size.
    const ALIGN: usize = 4096;

    pub fn open(path: &std::path::Path) -> io::Result<Self> {
        use std::os::unix::fs::OpenOptionsExt;
        Ok(Self { file: std::fs::OpenOptions::new().read(true).custom_flags(libc::O_DIRECT).open(path)? })
    }

    pub fn metadata(&self) -> io::Result<std::fs::Metadata> {
        self.file.metadata()
    }
}

#[cfg(target_os = "linux")]
impl ReadAt for DirectFile {
    fn read_exact_at(&self, buf: &mut [u8], offset: u64) -> io::Result<()> {
        still_reading()?;
        let align = Self::ALIGN as u64;
        let start = offset / align * align;
        let end = offset
            .checked_add(buf.len() as u64)
            .and_then(|end| end.checked_next_multiple_of(align))
            .ok_or(io::ErrorKind::UnexpectedEof)?;
        let len = (end - start) as usize;
        // Over-allocate, then use the part of the buffer that starts on an aligned address.
        let mut raw = vec![0u8; len + Self::ALIGN];
        let pad = (Self::ALIGN - raw.as_ptr() as usize % Self::ALIGN) % Self::ALIGN;
        let aligned = &mut raw[pad..pad + len];
        std::os::unix::fs::FileExt::read_exact_at(&self.file, aligned, start)?;
        let skip = (offset - start) as usize;
        buf.copy_from_slice(&aligned[skip..skip + buf.len()]);
        Ok(())
    }
}

/// A mounted volume of Windows, which can only be read by whole sectors.
#[cfg(windows)]
#[derive(Debug)]
pub struct VolumeFile {
    file: File,
    /// Ends the reading when set.
    stop: Option<std::sync::Arc<std::sync::atomic::AtomicBool>>,
}

#[cfg(windows)]
impl VolumeFile {
    /// The largest sector there is.
    const SECTOR: u64 = 4096;

    pub fn open(root: &std::path::Path, options: &crate::WalkOptions) -> io::Result<Self> {
        Ok(Self { file: everywhere_sys::open_volume(root)?, stop: options.stop.clone() })
    }
}

#[cfg(windows)]
impl ReadAt for VolumeFile {
    fn read_exact_at(&self, buf: &mut [u8], offset: u64) -> io::Result<()> {
        if self.stop.as_ref().is_some_and(|stop| stop.load(std::sync::atomic::Ordering::Relaxed)) {
            return Err(io::Error::new(io::ErrorKind::Interrupted, "nobody waits for the index any more"));
        }
        let start = offset / Self::SECTOR * Self::SECTOR;
        let end = offset
            .checked_add(buf.len() as u64)
            .and_then(|end| end.checked_next_multiple_of(Self::SECTOR))
            .ok_or(io::ErrorKind::UnexpectedEof)?;
        if start == offset && end - start == buf.len() as u64 {
            return self.file.read_exact_at(buf, offset);
        }
        let mut whole = vec![0u8; (end - start) as usize];
        self.file.read_exact_at(&mut whole, start)?;
        let skip = (offset - start) as usize;
        buf.copy_from_slice(&whole[skip..skip + buf.len()]);
        Ok(())
    }
}

impl ReadAt for [u8] {
    fn read_exact_at(&self, buf: &mut [u8], offset: u64) -> io::Result<()> {
        let start = usize::try_from(offset).map_err(|_| io::ErrorKind::UnexpectedEof)?;
        let src = start.checked_add(buf.len()).and_then(|end| self.get(start..end));
        buf.copy_from_slice(src.ok_or(io::ErrorKind::UnexpectedEof)?);
        Ok(())
    }
}

pub(crate) fn u16_at(b: &[u8], i: usize) -> Option<u16> {
    Some(u16::from_le_bytes(b.get(i..i.checked_add(2)?)?.try_into().ok()?))
}

pub(crate) fn u32_at(b: &[u8], i: usize) -> Option<u32> {
    Some(u32::from_le_bytes(b.get(i..i.checked_add(4)?)?.try_into().ok()?))
}

pub(crate) fn u64_at(b: &[u8], i: usize) -> Option<u64> {
    Some(u64::from_le_bytes(b.get(i..i.checked_add(8)?)?.try_into().ok()?))
}

pub(crate) fn be16_at(b: &[u8], i: usize) -> Option<u16> {
    Some(u16::from_be_bytes(b.get(i..i.checked_add(2)?)?.try_into().ok()?))
}

pub(crate) fn be32_at(b: &[u8], i: usize) -> Option<u32> {
    Some(u32::from_be_bytes(b.get(i..i.checked_add(4)?)?.try_into().ok()?))
}

pub(crate) fn be64_at(b: &[u8], i: usize) -> Option<u64> {
    Some(u64::from_be_bytes(b.get(i..i.checked_add(8)?)?.try_into().ok()?))
}

/// Seconds between 1601-01-01 and 1970-01-01, in 100 ns ticks.
pub(crate) const UNIX_EPOCH_FILETIME: i64 = 116_444_736_000_000_000;

/// A Unix timestamp as a Windows FILETIME, the index's time format.
pub(crate) fn unix_to_filetime(secs: i64, nanos: u32) -> i64 {
    secs.saturating_mul(10_000_000).saturating_add(i64::from(nanos / 100)).saturating_add(UNIX_EPOCH_FILETIME)
}
