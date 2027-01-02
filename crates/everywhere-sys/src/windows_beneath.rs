//! Opens what is on a drive without following a link anywhere in its path, for a service that looks with more rights than
//! those who can put a link there.

use std::ffi::{OsStr, OsString, c_void};
use std::fs::File;
use std::io;
use std::os::windows::ffi::{OsStrExt, OsStringExt};
use std::os::windows::fs::{MetadataExt, OpenOptionsExt};
use std::os::windows::io::{AsRawHandle, FromRawHandle, RawHandle};
use std::path::{Component, Path};

const FILE_LIST_DIRECTORY: u32 = 0x0001;
const FILE_READ_ATTRIBUTES: u32 = 0x0080;
const SYNCHRONIZE: u32 = 0x0010_0000;
const FILE_SHARE_ALL: u32 = 7;
const FILE_OPEN: u32 = 1;
/// Synchronous, folders too, and a link itself rather than what it points to.
const OPTIONS: u32 = 0x0000_0020 | 0x0000_4000 | 0x0020_0000;
const OBJ_CASE_INSENSITIVE: u32 = 0x40;
const OBJ_DONT_REPARSE: u32 = 0x1000;
const STATUS_REPARSE_POINT_ENCOUNTERED: i32 = 0xC000_050B_u32 as i32;
const FILE_FULL_DIRECTORY_INFO: u32 = 14;
const ERROR_NO_MORE_FILES: i32 = 18;
const ERROR_INVALID_NAME: i32 = 123;
const ATTRIBUTE_REPARSE_POINT: u32 = 0x400;

#[repr(C)]
struct UnicodeString {
    length: u16,
    maximum_length: u16,
    buffer: *const u16,
}

#[repr(C)]
struct ObjectAttributes {
    length: u32,
    root_directory: RawHandle,
    object_name: *const UnicodeString,
    attributes: u32,
    security_descriptor: *const c_void,
    security_quality_of_service: *const c_void,
}

#[repr(C)]
struct IoStatusBlock {
    status: usize,
    information: usize,
}

#[link(name = "ntdll")]
unsafe extern "system" {
    fn NtCreateFile(
        file: *mut RawHandle,
        access: u32,
        attributes: *const ObjectAttributes,
        status: *mut IoStatusBlock,
        allocation_size: *const i64,
        file_attributes: u32,
        share: u32,
        disposition: u32,
        options: u32,
        extended: *const c_void,
        extended_length: u32,
    ) -> i32;
    fn RtlNtStatusToDosError(status: i32) -> u32;
}

#[link(name = "kernel32")]
unsafe extern "system" {
    fn GetFileInformationByHandleEx(file: RawHandle, class: u32, info: *mut c_void, size: u32) -> i32;
}

/// What a folder says of one that is in it; the times are FILETIMEs.
#[derive(Debug)]
pub struct FolderEntry {
    pub name: OsString,
    pub attributes: u32,
    pub size: u64,
    pub created: i64,
    pub accessed: i64,
    pub written: i64,
}

/// The root folder of a drive, from which paths are opened.
#[derive(Debug)]
pub struct DriveRoot(File);

impl DriveRoot {
    pub fn open(letter: char) -> io::Result<Self> {
        let root = format!(r"\\?\{letter}:\");
        let mut options = std::fs::OpenOptions::new();
        // FILE_FLAG_BACKUP_SEMANTICS: it is a folder.
        options
            .access_mode(FILE_READ_ATTRIBUTES | SYNCHRONIZE)
            .share_mode(FILE_SHARE_ALL)
            .custom_flags(0x0200_0000);
        options.open(root).map(Self)
    }

    /// What is at `path`, from the root on. A link at its end is opened itself; one before that is an error, whatever it
    /// points to. With `list`, for `list_folder`.
    pub fn look(&self, path: &Path, list: bool) -> io::Result<File> {
        let mut names = Vec::new();
        for part in path.components() {
            match part {
                Component::Normal(name) => names.push(name),
                _ => return Err(io::Error::from_raw_os_error(ERROR_INVALID_NAME)),
            }
        }
        let Some((last, folders)) = names.split_last() else { return open_in(&self.0, OsStr::new(""), list) };
        match open_at(&self.0, path.as_os_str(), list, OBJ_DONT_REPARSE) {
            Err(Failure::Link) => {}
            other => return other.map_err(Failure::into_error),
        }
        // Some folders are marked as links are and lead nowhere else (those of a cloud drive): one name after the other tells.
        let mut folder = self.0.try_clone()?;
        for name in folders {
            let next = open_in(&folder, name, false)?;
            if leads_elsewhere(&next)? {
                return Err(Failure::Link.into_error());
            }
            folder = next;
        }
        open_in(&folder, last, list)
    }
}

/// What has this name in an open folder; a link is opened itself.
pub fn open_in(folder: &File, name: &OsStr, list: bool) -> io::Result<File> {
    if name.encode_wide().any(|unit| unit == u16::from(b'\\') || unit == u16::from(b'/')) {
        return Err(io::Error::from_raw_os_error(ERROR_INVALID_NAME));
    }
    open_at(folder, name, list, 0).map_err(Failure::into_error)
}

/// Whether it is a link to another place: a junction, a mounted volume or a symbolic link.
fn leads_elsewhere(file: &File) -> io::Result<bool> {
    let metadata = file.metadata()?;
    Ok(metadata.file_attributes() & ATTRIBUTE_REPARSE_POINT != 0 && metadata.file_type().is_symlink())
}

enum Failure {
    Link,
    Other(io::Error),
}

impl Failure {
    fn into_error(self) -> io::Error {
        match self {
            Self::Link => io::Error::other("there is a link in the path"),
            Self::Other(error) => error,
        }
    }
}

fn open_at(root: &File, name: &OsStr, list: bool, attributes: u32) -> Result<File, Failure> {
    let name: Vec<u16> = name.encode_wide().collect();
    let Ok(bytes) = u16::try_from(name.len() * 2) else {
        return Err(Failure::Other(io::Error::from_raw_os_error(ERROR_INVALID_NAME)));
    };
    let name = UnicodeString { length: bytes, maximum_length: bytes, buffer: name.as_ptr() };
    let object = ObjectAttributes {
        length: size_of::<ObjectAttributes>() as u32,
        root_directory: root.as_raw_handle(),
        object_name: &raw const name,
        attributes: OBJ_CASE_INSENSITIVE | attributes,
        security_descriptor: std::ptr::null(),
        security_quality_of_service: std::ptr::null(),
    };
    let access = FILE_READ_ATTRIBUTES | SYNCHRONIZE | if list { FILE_LIST_DIRECTORY } else { 0 };
    let mut status = IoStatusBlock { status: 0, information: 0 };
    let mut raw: RawHandle = std::ptr::null_mut();
    // SAFETY: `object` and the name it points to (whose buffer lives in this function) outlive the call, `raw` and `status`
    // are writable, `root` is open, and the other pointers may be null.
    let code = unsafe {
        NtCreateFile(
            &raw mut raw,
            access,
            &raw const object,
            &raw mut status,
            std::ptr::null(),
            0,
            FILE_SHARE_ALL,
            FILE_OPEN,
            OPTIONS,
            std::ptr::null(),
            0,
        )
    };
    if code == STATUS_REPARSE_POINT_ENCOUNTERED {
        return Err(Failure::Link);
    }
    if code < 0 {
        // SAFETY: it takes any number.
        let error = unsafe { RtlNtStatusToDosError(code) };
        return Err(Failure::Other(io::Error::from_raw_os_error(error as i32)));
    }
    // SAFETY: the call succeeded, so `raw` is an open handle that nothing else owns.
    Ok(unsafe { File::from_raw_handle(raw) })
}

/// What is in an open folder, without `.` and `..`.
pub fn list_folder(folder: &File) -> io::Result<Vec<FolderEntry>> {
    // FILE_FULL_DIR_INFO: NextEntryOffset 0, CreationTime 8, LastAccessTime 16, LastWriteTime 24, EndOfFile 40,
    // FileAttributes 56, FileNameLength 60, FileName 68. Eight-byte units, for its alignment.
    const NAME: usize = 68;
    let mut buffer = vec![0u64; 8192];
    let mut out = Vec::new();
    loop {
        let size = buffer.len() * 8;
        // SAFETY: the handle is open and `buffer` is writable for `size` bytes, aligned to eight.
        let ok = unsafe {
            GetFileInformationByHandleEx(
                folder.as_raw_handle(),
                FILE_FULL_DIRECTORY_INFO,
                buffer.as_mut_ptr().cast(),
                size as u32,
            )
        };
        if ok == 0 {
            let error = io::Error::last_os_error();
            return if error.raw_os_error() == Some(ERROR_NO_MORE_FILES) { Ok(out) } else { Err(error) };
        }
        let bytes: Vec<u8> = buffer.iter().flat_map(|unit| unit.to_ne_bytes()).collect();
        let bad = || io::Error::new(io::ErrorKind::InvalidData, "the folder's list makes no sense");
        let mut at = 0;
        loop {
            let entry = bytes.get(at..).filter(|entry| entry.len() >= NAME).ok_or_else(bad)?;
            let long = |from: usize| i64::from_ne_bytes(entry[from..from + 8].try_into().unwrap());
            let short = |from: usize| u32::from_ne_bytes(entry[from..from + 4].try_into().unwrap());
            let name = entry.get(NAME..NAME + short(60) as usize).ok_or_else(bad)?;
            let name: Vec<u16> =
                name.as_chunks::<2>().0.iter().map(|unit| u16::from_ne_bytes(*unit)).collect();
            let name = OsString::from_wide(&name);
            if name != "." && name != ".." {
                out.push(FolderEntry {
                    name,
                    attributes: short(56),
                    size: long(40) as u64,
                    created: long(8),
                    accessed: long(16),
                    written: long(24),
                });
            }
            match short(0) as usize {
                0 => break,
                next => at += next,
            }
        }
    }
}
