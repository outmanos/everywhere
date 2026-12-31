//! A volume's USN journal: Windows' record of what changed on an NTFS or ReFS volume. Options > Indexes turns it on with a
//! size (Everything's "Enable USN Journal", "Maximum size", "Allocation delta") and loads what it holds into the recent
//! changes. Every call opens the volume itself, which needs an administrator (or the service).

use std::ffi::c_void;
use std::io;
use std::os::windows::ffi::OsStrExt;
use std::os::windows::io::{AsRawHandle, FromRawHandle, OwnedHandle, RawHandle};
use std::path::{Path, PathBuf};

const GENERIC_READ: u32 = 0x8000_0000;
const GENERIC_WRITE: u32 = 0x4000_0000;
const FILE_SHARE_ALL: u32 = 0x0000_0007;
const OPEN_EXISTING: u32 = 3;
const FILE_FLAG_BACKUP_SEMANTICS: u32 = 0x0200_0000;
const FILE_READ_ATTRIBUTES: u32 = 0x0080;
const INVALID_HANDLE_VALUE: RawHandle = -1isize as RawHandle;

const FSCTL_QUERY_USN_JOURNAL: u32 = 0x0009_00f4;
const FSCTL_CREATE_USN_JOURNAL: u32 = 0x0009_00e7;
const FSCTL_DELETE_USN_JOURNAL: u32 = 0x0009_00f8;
const FSCTL_READ_USN_JOURNAL: u32 = 0x0009_00bb;
const ERROR_JOURNAL_NOT_ACTIVE: i32 = 1179;
const ERROR_JOURNAL_DELETE_IN_PROGRESS: i32 = 1178;
const ERROR_HANDLE_EOF: i32 = 38;

/// What a record says happened (Windows' USN_REASON_ bits).
pub const USN_DATA_CHANGE: u32 = 0x0000_0001 | 0x0000_0002 | 0x0000_0004;
pub const USN_FILE_CREATE: u32 = 0x0000_0100;
pub const USN_FILE_DELETE: u32 = 0x0000_0200;
pub const USN_RENAME_OLD_NAME: u32 = 0x0000_1000;
pub const USN_RENAME_NEW_NAME: u32 = 0x0000_2000;
pub const USN_CLOSE: u32 = 0x8000_0000;

#[repr(C)]
#[derive(Default)]
struct JournalData {
    id: u64,
    first_usn: i64,
    next_usn: i64,
    lowest_valid_usn: i64,
    max_usn: i64,
    maximum_size: u64,
    allocation_delta: u64,
}

#[repr(C)]
struct CreateData {
    maximum_size: u64,
    allocation_delta: u64,
}

#[repr(C)]
struct DeleteData {
    id: u64,
    flags: u32,
}

#[repr(C)]
struct ReadData {
    start_usn: i64,
    reason_mask: u32,
    return_only_on_close: u32,
    timeout: u64,
    bytes_to_wait_for: u64,
    journal_id: u64,
    min_major: u16,
    max_major: u16,
}

#[repr(C)]
struct FileIdDescriptor {
    size: u32,
    kind: u32,
    id: [u8; 16],
}

#[link(name = "kernel32")]
unsafe extern "system" {
    fn CreateFileW(
        file_name: *const u16,
        desired_access: u32,
        share_mode: u32,
        security_attributes: *const c_void,
        creation_disposition: u32,
        flags_and_attributes: u32,
        template_file: RawHandle,
    ) -> RawHandle;
    fn DeviceIoControl(
        device: RawHandle,
        code: u32,
        input: *const c_void,
        input_size: u32,
        output: *mut c_void,
        output_size: u32,
        returned: *mut u32,
        overlapped: *mut c_void,
    ) -> i32;
    fn OpenFileById(
        volume_hint: RawHandle,
        id: *const FileIdDescriptor,
        desired_access: u32,
        share_mode: u32,
        security_attributes: *const c_void,
        flags: u32,
    ) -> RawHandle;
    fn GetFinalPathNameByHandleW(file: RawHandle, path: *mut u16, length: u32, flags: u32) -> u32;
}

/// A volume's journal: its id, the first and next record numbers, and its size settings.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct UsnJournal {
    pub id: u64,
    pub first_usn: i64,
    pub next_usn: i64,
    pub maximum_size: u64,
    pub allocation_delta: u64,
}

/// One change the journal recorded.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct UsnRecord {
    pub usn: i64,
    pub file_id: u128,
    pub parent_id: u128,
    /// When, as a FILETIME.
    pub time: i64,
    pub reason: u32,
    pub attributes: u32,
    pub name: String,
}

/// `X:` (or `X:\`) as the device path the volume calls take.
fn device(volume: &Path) -> Vec<u16> {
    let letter = volume.to_string_lossy().chars().next().unwrap_or('C');
    format!("\\\\.\\{letter}:").encode_utf16().chain([0]).collect()
}

fn open(volume: &Path, write: bool) -> io::Result<OwnedHandle> {
    let name = device(volume);
    let access = GENERIC_READ | if write { GENERIC_WRITE } else { 0 };
    // SAFETY: `name` is NUL-terminated and outlives the call; no security attributes or template.
    let raw = unsafe {
        CreateFileW(
            name.as_ptr(),
            access,
            FILE_SHARE_ALL,
            std::ptr::null(),
            OPEN_EXISTING,
            0,
            std::ptr::null_mut(),
        )
    };
    if raw == INVALID_HANDLE_VALUE || raw.is_null() {
        return Err(io::Error::last_os_error());
    }
    // SAFETY: `raw` is a handle this call just opened and nothing else owns.
    Ok(unsafe { OwnedHandle::from_raw_handle(raw) })
}

/// The volume of `root` (`X:` or `X:\\`), to read its sectors. What Windows still holds in memory of it is written first,
/// so that the file table on the disk is as the folders are. Needs an administrator's rights.
pub fn open_volume(root: &Path) -> io::Result<std::fs::File> {
    // Only a handle that may write can ask for it; it is closed before anything is read.
    match open(root, true).and_then(|volume| std::fs::File::from(volume).sync_all()) {
        // ERROR_WRITE_PROTECT: nothing of it waits to be written.
        Err(error) if error.raw_os_error() != Some(19) => return Err(error),
        _ => {}
    }
    Ok(open(root, false)?.into())
}

/// One control call with a fixed input and output.
fn control<I, O>(
    handle: &OwnedHandle,
    code: u32,
    input: Option<&I>,
    output: Option<&mut O>,
) -> io::Result<u32> {
    let mut returned = 0u32;
    let (in_ptr, in_size) =
        input.map_or((std::ptr::null(), 0), |i| (i as *const I as *const c_void, size_of::<I>() as u32));
    let (out_ptr, out_size) = match output {
        Some(o) => (o as *mut O as *mut c_void, size_of::<O>() as u32),
        None => (std::ptr::null_mut(), 0),
    };
    // SAFETY: the buffers are the given values, of their own sizes, alive for the call; no overlapped I/O.
    let ok = unsafe {
        DeviceIoControl(
            handle.as_raw_handle(),
            code,
            in_ptr,
            in_size,
            out_ptr,
            out_size,
            &mut returned,
            std::ptr::null_mut(),
        )
    };
    if ok == 0 { Err(io::Error::last_os_error()) } else { Ok(returned) }
}

/// The volume's journal, or None when it has none (or one being deleted).
pub fn usn_query(volume: &Path) -> io::Result<Option<UsnJournal>> {
    let handle = open(volume, false)?;
    let mut data = JournalData::default();
    match control::<(), _>(&handle, FSCTL_QUERY_USN_JOURNAL, None, Some(&mut data)) {
        Ok(_) => Ok(Some(UsnJournal {
            id: data.id,
            first_usn: data.first_usn,
            next_usn: data.next_usn,
            maximum_size: data.maximum_size,
            allocation_delta: data.allocation_delta,
        })),
        Err(e)
            if matches!(
                e.raw_os_error(),
                Some(ERROR_JOURNAL_NOT_ACTIVE | ERROR_JOURNAL_DELETE_IN_PROGRESS)
            ) =>
        {
            Ok(None)
        }
        Err(e) => Err(e),
    }
}

/// Turns the journal on with these sizes, or changes the sizes of the one there (Windows keeps its records).
pub fn usn_create(volume: &Path, maximum_size: u64, allocation_delta: u64) -> io::Result<()> {
    let handle = open(volume, true)?;
    control::<_, ()>(
        &handle,
        FSCTL_CREATE_USN_JOURNAL,
        Some(&CreateData { maximum_size, allocation_delta }),
        None,
    )
    .map(|_| ())
}

/// Turns the journal off, waiting until it is gone.
pub fn usn_delete(volume: &Path) -> io::Result<()> {
    let Some(journal) = usn_query(volume)? else { return Ok(()) };
    let handle = open(volume, true)?;
    // USN_DELETE_FLAG_DELETE | USN_DELETE_FLAG_NOTIFY: delete, and return once it is done.
    control::<_, ()>(&handle, FSCTL_DELETE_USN_JOURNAL, Some(&DeleteData { id: journal.id, flags: 3 }), None)
        .map(|_| ())
}

/// Up to `max` records from `from` on (0: from the oldest kept), and the number to read from next.
pub fn usn_read(
    volume: &Path,
    journal: &UsnJournal,
    from: i64,
    max: usize,
) -> io::Result<(Vec<UsnRecord>, i64)> {
    let handle = open(volume, false)?;
    let mut records = Vec::new();
    let mut next = from.max(journal.first_usn);
    let mut buffer = vec![0u8; 64 * 1024];
    while records.len() < max && next < journal.next_usn {
        let input = ReadData {
            start_usn: next,
            reason_mask: 0xFFFF_FFFF,
            return_only_on_close: 0,
            timeout: 0,
            bytes_to_wait_for: 0,
            journal_id: journal.id,
            min_major: 2,
            max_major: 3,
        };
        let mut returned = 0u32;
        // SAFETY: the input is a READ_USN_JOURNAL_DATA_V1 and the buffer is ours, of its length; no overlapped I/O.
        let ok = unsafe {
            DeviceIoControl(
                handle.as_raw_handle(),
                FSCTL_READ_USN_JOURNAL,
                &input as *const ReadData as *const c_void,
                size_of::<ReadData>() as u32,
                buffer.as_mut_ptr() as *mut c_void,
                buffer.len() as u32,
                &mut returned,
                std::ptr::null_mut(),
            )
        };
        if ok == 0 {
            let error = io::Error::last_os_error();
            if error.raw_os_error() == Some(ERROR_HANDLE_EOF) {
                break;
            }
            return Err(error);
        }
        let data = &buffer[..returned as usize];
        if data.len() < 8 {
            break;
        }
        let after = i64::from_le_bytes(data[..8].try_into().unwrap());
        let mut at = 8usize;
        while at + 8 <= data.len() && records.len() < max {
            let length = u32::from_le_bytes(data[at..at + 4].try_into().unwrap()) as usize;
            if length < 60 || at + length > data.len() {
                break;
            }
            if let Some(record) = parse(&data[at..at + length]) {
                records.push(record);
            }
            at += length;
        }
        if after <= next {
            break;
        }
        next = after;
    }
    Ok((records, next))
}

/// A USN_RECORD_V2 (64-bit file ids, NTFS) or V3 (128-bit, ReFS).
fn parse(r: &[u8]) -> Option<UsnRecord> {
    let u16_at = |at: usize| r.get(at..at + 2).map(|b| u16::from_le_bytes(b.try_into().unwrap()));
    let u32_at = |at: usize| r.get(at..at + 4).map(|b| u32::from_le_bytes(b.try_into().unwrap()));
    let u64_at = |at: usize| r.get(at..at + 8).map(|b| u64::from_le_bytes(b.try_into().unwrap()));
    let u128_at = |at: usize| r.get(at..at + 16).map(|b| u128::from_le_bytes(b.try_into().unwrap()));
    let major = u16_at(4)?;
    let (file_id, parent_id, rest) = match major {
        2 => (u128::from(u64_at(8)?), u128::from(u64_at(16)?), 24),
        3 => (u128_at(8)?, u128_at(24)?, 40),
        _ => return None,
    };
    let usn = u64_at(rest)? as i64;
    let time = u64_at(rest + 8)? as i64;
    let reason = u32_at(rest + 16)?;
    let attributes = u32_at(rest + 28)?;
    let name_length = u16_at(rest + 32)? as usize;
    let name_offset = u16_at(rest + 34)? as usize;
    let name_bytes = r.get(name_offset..name_offset + name_length)?;
    let wide: Vec<u16> = name_bytes.as_chunks::<2>().0.iter().map(|c| u16::from_le_bytes(*c)).collect();
    Some(UsnRecord {
        usn,
        file_id,
        parent_id,
        time,
        reason,
        attributes,
        name: String::from_utf16_lossy(&wide),
    })
}

/// The full path of a file or folder by its id on the volume (`X:\folder\name`), while it exists.
pub fn usn_path(volume: &Path, file_id: u128) -> io::Result<PathBuf> {
    let root: Vec<u16> = Path::new(&format!("{}:\\", volume.to_string_lossy().chars().next().unwrap_or('C')))
        .as_os_str()
        .encode_wide()
        .chain([0])
        .collect();
    // SAFETY: `root` is NUL-terminated; a folder opened for its attributes only, to name the volume.
    let hint = unsafe {
        CreateFileW(
            root.as_ptr(),
            FILE_READ_ATTRIBUTES,
            FILE_SHARE_ALL,
            std::ptr::null(),
            OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS,
            std::ptr::null_mut(),
        )
    };
    if hint == INVALID_HANDLE_VALUE || hint.is_null() {
        return Err(io::Error::last_os_error());
    }
    // SAFETY: `hint` was just opened and nothing else owns it.
    let hint = unsafe { OwnedHandle::from_raw_handle(hint) };
    // A 64-bit id is FileIdType (0); a wider one ExtendedFileIdType (2).
    let descriptor = FileIdDescriptor {
        size: size_of::<FileIdDescriptor>() as u32,
        kind: if file_id >> 64 == 0 { 0 } else { 2 },
        id: file_id.to_le_bytes(),
    };
    // SAFETY: the descriptor is initialized and outlives the call; the hint is an open handle on the volume.
    let raw = unsafe {
        OpenFileById(
            hint.as_raw_handle(),
            &descriptor,
            FILE_READ_ATTRIBUTES,
            FILE_SHARE_ALL,
            std::ptr::null(),
            FILE_FLAG_BACKUP_SEMANTICS,
        )
    };
    if raw == INVALID_HANDLE_VALUE || raw.is_null() {
        return Err(io::Error::last_os_error());
    }
    // SAFETY: `raw` was just opened and nothing else owns it.
    let file = unsafe { OwnedHandle::from_raw_handle(raw) };
    let mut buffer = vec![0u16; 32 * 1024];
    // SAFETY: the buffer is ours, of its length.
    let length = unsafe {
        GetFinalPathNameByHandleW(file.as_raw_handle(), buffer.as_mut_ptr(), buffer.len() as u32, 0)
    } as usize;
    if length == 0 || length >= buffer.len() {
        return Err(io::Error::last_os_error());
    }
    let text = String::from_utf16_lossy(&buffer[..length]);
    Ok(PathBuf::from(text.strip_prefix(r"\\?\").unwrap_or(&text)))
}

#[cfg(test)]
mod tests {
    use super::*;

    /// Whether the test volume is ReFS.
    pub(crate) fn is_refs(volume: &Path) -> bool {
        let letter = volume.to_string_lossy().chars().next().unwrap_or('C').to_ascii_uppercase();
        crate::volume_roots().unwrap_or_default().iter().any(|v| {
            v.root.to_string_lossy().starts_with(letter) && v.filesystem.eq_ignore_ascii_case("ReFS")
        })
    }

    /// A record as Windows lays it out, version 2 and 3.
    fn record(major: u16, name: &str) -> Vec<u8> {
        let wide: Vec<u8> = name.encode_utf16().flat_map(u16::to_le_bytes).collect();
        let ids = if major == 2 { 16 } else { 32 };
        let fixed = 8 + ids + 36;
        let mut r = vec![0u8; fixed + wide.len()];
        let length = r.len() as u32;
        r[..4].copy_from_slice(&length.to_le_bytes());
        r[4..6].copy_from_slice(&major.to_le_bytes());
        r[8] = 7; // file id
        r[8 + ids / 2] = 5; // parent id
        let rest = 8 + ids;
        r[rest..rest + 8].copy_from_slice(&42u64.to_le_bytes());
        r[rest + 16..rest + 20].copy_from_slice(&USN_FILE_CREATE.to_le_bytes());
        r[rest + 28..rest + 32].copy_from_slice(&0x20u32.to_le_bytes());
        r[rest + 32..rest + 34].copy_from_slice(&(wide.len() as u16).to_le_bytes());
        r[rest + 34..rest + 36].copy_from_slice(&(fixed as u16).to_le_bytes());
        r[fixed..].copy_from_slice(&wide);
        r
    }

    #[test]
    fn records_of_both_versions_are_read() {
        for major in [2, 3] {
            let r = parse(&record(major, "été.txt")).unwrap();
            assert_eq!(
                (r.usn, r.file_id, r.parent_id, r.reason, r.attributes, r.name.as_str()),
                (42, 7, 5, USN_FILE_CREATE, 0x20, "été.txt")
            );
        }
        assert!(parse(&record(4, "x")).is_none());
        assert!(parse(&record(2, "x")[..30]).is_none());
    }

    /// On a volume of the test's own (EVERYWHERE_USN_TEST_VOLUME, a virtual disk tools/usn-test.ps1 makes): the journal
    /// is turned on with its sizes, records a new file with its folder, and is turned off. Needs an administrator.
    #[test]
    #[ignore = "needs an administrator and a test volume: tools/usn-test.ps1"]
    fn the_journal_of_a_test_volume_is_turned_on_read_and_off() {
        // Without a test volume there is nothing to try: tools/usn-test.ps1 sets one and reports what passed.
        let Ok(volume) = std::env::var("EVERYWHERE_USN_TEST_VOLUME") else {
            eprintln!("no EVERYWHERE_USN_TEST_VOLUME: skipped");
            return;
        };
        let volume = PathBuf::from(volume);
        usn_delete(&volume).unwrap();
        let before = usn_query(&volume).unwrap();
        assert_eq!(before, None, "no journal to begin with");
        // ReFS keeps at least 32 MB and has no allocation delta (it reports 0); NTFS takes both as asked.
        usn_create(&volume, 64 << 20, 8 << 20).unwrap();
        let journal = usn_query(&volume).unwrap().expect("a journal");
        let refs = is_refs(&volume);
        assert!(
            journal.maximum_size == 64 << 20 && journal.allocation_delta == if refs { 0 } else { 8 << 20 },
            "the sizes asked for; the volume (ReFS {refs}) has {journal:?}, after {before:?}"
        );
        let folder = PathBuf::from(format!("{}\\usn-test-{}", volume.display(), std::process::id()));
        std::fs::create_dir_all(&folder).unwrap();
        std::fs::write(folder.join("made.txt"), b"x").unwrap();
        let journal = usn_query(&volume).unwrap().unwrap();
        let (records, _) = usn_read(&volume, &journal, 0, 100_000).unwrap();
        let made = records
            .iter()
            .find(|r| r.name == "made.txt" && r.reason & USN_FILE_CREATE != 0)
            .expect("the new file is recorded");
        let parent = usn_path(&volume, made.parent_id).unwrap();
        assert!(parent.to_string_lossy().eq_ignore_ascii_case(&folder.to_string_lossy()), "{parent:?}");
        usn_delete(&volume).unwrap();
        assert_eq!(usn_query(&volume).unwrap(), None, "and it is off again");
        std::fs::remove_dir_all(folder).unwrap();
    }
}
