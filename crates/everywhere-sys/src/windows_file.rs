//! What NTFS keeps about a file beyond its name, size and times: its number on the volume, how
//! many names it has and what they are, and how much of the disk it takes.

use std::ffi::c_void;
use std::io;
use std::os::windows::ffi::{OsStrExt, OsStringExt};
use std::os::windows::io::{AsRawHandle, FromRawHandle, OwnedHandle, RawHandle};
use std::path::{Path, PathBuf};

const FILE_READ_ATTRIBUTES: u32 = 0x0080;
const FILE_SHARE_ALL: u32 = 0x0000_0007;
const OPEN_EXISTING: u32 = 3;
/// Opens folders too, and a link itself rather than what it points to, as the index lists them.
const FLAGS: u32 = 0x0200_0000 | 0x0020_0000;
const FILE_STANDARD_INFO_CLASS: u32 = 1;
const ERROR_MORE_DATA: i32 = 234;
const ERROR_HANDLE_EOF: i32 = 38;
const INVALID_HANDLE_VALUE: RawHandle = -1isize as RawHandle;
/// More names than this for one file is not a real NTFS file (the limit is 1024).
const MAX_NAMES: usize = 4096;

#[repr(C)]
#[derive(Default)]
struct FileTime {
    low: u32,
    high: u32,
}

#[repr(C)]
#[derive(Default)]
struct ByHandleFileInformation {
    attributes: u32,
    created: FileTime,
    accessed: FileTime,
    written: FileTime,
    volume_serial: u32,
    size_high: u32,
    size_low: u32,
    links: u32,
    index_high: u32,
    index_low: u32,
}

#[repr(C)]
#[derive(Default)]
struct FileStandardInfo {
    allocation_size: i64,
    end_of_file: i64,
    links: u32,
    delete_pending: u8,
    directory: u8,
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
    fn GetFileInformationByHandle(file: RawHandle, info: *mut ByHandleFileInformation) -> i32;
    fn GetFileInformationByHandleEx(file: RawHandle, class: u32, info: *mut c_void, size: u32) -> i32;
    fn FindFirstFileNameW(file_name: *const u16, flags: u32, length: *mut u32, name: *mut u16) -> RawHandle;
    fn FindNextFileNameW(find: RawHandle, length: *mut u32, name: *mut u16) -> i32;
    fn FindClose(find: RawHandle) -> i32;
    fn GetVolumePathNameW(file_name: *const u16, volume: *mut u16, length: u32) -> i32;
    fn FindFirstStreamW(
        file_name: *const u16,
        level: u32,
        data: *mut FindStreamData,
        flags: u32,
    ) -> RawHandle;
    fn FindNextStreamW(find: RawHandle, data: *mut FindStreamData) -> i32;
}

#[link(name = "advapi32")]
unsafe extern "system" {
    fn GetNamedSecurityInfoW(
        name: *const u16,
        object_type: u32,
        info: u32,
        owner: *mut *mut c_void,
        group: *mut *mut c_void,
        dacl: *mut *mut c_void,
        sacl: *mut *mut c_void,
        descriptor: *mut *mut c_void,
    ) -> u32;
    fn GetLengthSid(sid: *const c_void) -> u32;
    fn IsValidSid(sid: *const c_void) -> i32;
    fn LookupAccountSidW(
        system: *const u16,
        sid: *const c_void,
        name: *mut u16,
        name_len: *mut u32,
        domain: *mut u16,
        domain_len: *mut u32,
        kind: *mut u32,
    ) -> i32;
}

#[link(name = "kernel32")]
unsafe extern "system" {
    fn LocalFree(memory: *mut c_void) -> *mut c_void;
}

const SE_FILE_OBJECT: u32 = 1;
const OWNER_SECURITY_INFORMATION: u32 = 1;
const ERROR_INSUFFICIENT_BUFFER: i32 = 122;

/// The security identifier of the file's owner, as bytes (for [`account_name`]). Needs only the right to read the file's
/// security information.
pub fn file_owner_sid(path: &Path) -> io::Result<Vec<u8>> {
    let name = wide(path);
    let (mut owner, mut descriptor) = (std::ptr::null_mut(), std::ptr::null_mut());
    // SAFETY: `name` is NUL-terminated; only the owner is asked for; the descriptor is freed below.
    let status = unsafe {
        GetNamedSecurityInfoW(
            name.as_ptr(),
            SE_FILE_OBJECT,
            OWNER_SECURITY_INFORMATION,
            &mut owner,
            std::ptr::null_mut(),
            std::ptr::null_mut(),
            std::ptr::null_mut(),
            &mut descriptor,
        )
    };
    if status != 0 {
        return Err(io::Error::from_raw_os_error(status as i32));
    }
    // SAFETY: `owner` points into `descriptor`, which is alive until LocalFree; its length comes from GetLengthSid.
    let sid = unsafe {
        if owner.is_null() || IsValidSid(owner) == 0 {
            None
        } else {
            Some(std::slice::from_raw_parts(owner.cast::<u8>(), GetLengthSid(owner) as usize).to_vec())
        }
    };
    // SAFETY: `descriptor` was allocated by GetNamedSecurityInfoW and is freed once.
    unsafe { LocalFree(descriptor) };
    sid.ok_or_else(|| io::Error::other("the file has no owner"))
}

/// The account a security identifier names, as `DOMAIN\name` (`NT AUTHORITY\SYSTEM`, `PC\user`).
pub fn account_name(sid: &[u8]) -> io::Result<String> {
    // A SID is at least 8 bytes; IsValidSid reads its header, then GetLengthSid says how long it claims to be.
    // SAFETY: at least 8 bytes are there to read; the claimed length is checked against the slice.
    let valid = sid.len() >= 8
        && unsafe { IsValidSid(sid.as_ptr().cast()) } != 0
        && unsafe { GetLengthSid(sid.as_ptr().cast()) } as usize <= sid.len();
    if !valid {
        return Err(io::Error::new(io::ErrorKind::InvalidInput, "not a security identifier"));
    }
    let (mut name, mut domain) = (vec![0u16; 256], vec![0u16; 256]);
    for _ in 0..2 {
        let (mut name_len, mut domain_len, mut kind) = (name.len() as u32, domain.len() as u32, 0u32);
        // SAFETY: the SID is valid; the buffers are writable for the lengths passed.
        let ok = unsafe {
            LookupAccountSidW(
                std::ptr::null(),
                sid.as_ptr().cast(),
                name.as_mut_ptr(),
                &mut name_len,
                domain.as_mut_ptr(),
                &mut domain_len,
                &mut kind,
            )
        };
        if ok != 0 {
            let name = String::from_utf16_lossy(&name[..name_len as usize]);
            let domain = String::from_utf16_lossy(&domain[..domain_len as usize]);
            return Ok(if domain.is_empty() { name } else { format!("{domain}\\{name}") });
        }
        let error = io::Error::last_os_error();
        if error.raw_os_error() != Some(ERROR_INSUFFICIENT_BUFFER) {
            return Err(error);
        }
        // The lengths asked for, with room for the terminators.
        name = vec![0; name_len as usize + 1];
        domain = vec![0; domain_len as usize + 1];
    }
    Err(io::Error::other("the account name did not fit"))
}

#[repr(C)]
struct ShFileInfo {
    icon: *mut c_void,
    icon_index: i32,
    attributes: u32,
    display_name: [u16; 260],
    type_name: [u16; 80],
}

#[link(name = "shell32")]
unsafe extern "system" {
    fn SHGetFileInfoW(
        path: *const u16,
        attributes: u32,
        info: *mut ShFileInfo,
        size: u32,
        flags: u32,
    ) -> usize;
}

const SHGFI_TYPENAME: u32 = 0x400;
const SHGFI_USEFILEATTRIBUTES: u32 = 0x10;
const FILE_ATTRIBUTE_DIRECTORY: u32 = 0x10;
const FILE_ATTRIBUTE_NORMAL: u32 = 0x80;

/// The type Explorer's Type column shows for a name (`Text Document`, `File folder`, `XYZ File`), from the registry's
/// file associations. Only the name's extension and whether it is a folder count: the file itself is not opened.
pub fn shell_type_name(name: &Path, folder: bool) -> Option<String> {
    let name = wide(name);
    // SAFETY: an all-zero ShFileInfo is valid (null icon, empty strings).
    let mut info: ShFileInfo = unsafe { std::mem::zeroed() };
    let attributes = if folder { FILE_ATTRIBUTE_DIRECTORY } else { FILE_ATTRIBUTE_NORMAL };
    // SAFETY: `name` is NUL-terminated; `info` is writable for its size; no icon is asked for, so none is to free.
    let ok = unsafe {
        SHGetFileInfoW(
            name.as_ptr(),
            attributes,
            &mut info,
            std::mem::size_of::<ShFileInfo>() as u32,
            SHGFI_TYPENAME | SHGFI_USEFILEATTRIBUTES,
        )
    };
    let len = info.type_name.iter().position(|&c| c == 0).unwrap_or(info.type_name.len());
    (ok != 0 && len > 0).then(|| String::from_utf16_lossy(&info.type_name[..len]))
}

#[repr(C)]
struct ProcessEntry {
    size: u32,
    usage: u32,
    process_id: u32,
    heap_id: usize,
    module_id: u32,
    threads: u32,
    parent_id: u32,
    priority: i32,
    flags: u32,
    exe_file: [u16; 260],
}

#[link(name = "kernel32")]
unsafe extern "system" {
    fn CreateToolhelp32Snapshot(flags: u32, process_id: u32) -> RawHandle;
    fn Process32FirstW(snapshot: RawHandle, entry: *mut ProcessEntry) -> i32;
    fn Process32NextW(snapshot: RawHandle, entry: *mut ProcessEntry) -> i32;
    fn OpenProcess(access: u32, inherit: i32, process_id: u32) -> RawHandle;
    fn QueryFullProcessImageNameW(process: RawHandle, flags: u32, name: *mut u16, len: *mut u32) -> i32;
}

const TH32CS_SNAPPROCESS: u32 = 2;
const PROCESS_QUERY_LIMITED_INFORMATION: u32 = 0x1000;

/// The program files of the processes running now, as far as this account may ask about them (a protected process,
/// or another account's process without the right to query it, is left out).
pub fn running_program_paths() -> io::Result<Vec<PathBuf>> {
    // SAFETY: plain call; the handle is checked and owned below.
    let snapshot = unsafe { CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0) };
    if snapshot == INVALID_HANDLE_VALUE || snapshot.is_null() {
        return Err(io::Error::last_os_error());
    }
    // SAFETY: a valid handle this function owns from here on.
    let snapshot = unsafe { OwnedHandle::from_raw_handle(snapshot) };
    // SAFETY: an all-zero ProcessEntry is valid; its size is set before use.
    let mut entry: ProcessEntry = unsafe { std::mem::zeroed() };
    entry.size = std::mem::size_of::<ProcessEntry>() as u32;
    let mut paths = Vec::new();
    // SAFETY: the snapshot is valid and `entry` says its own size.
    let mut more = unsafe { Process32FirstW(snapshot.as_raw_handle(), &mut entry) } != 0;
    while more {
        // SAFETY: plain call; a null handle means the process cannot be asked about.
        let process = unsafe { OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, 0, entry.process_id) };
        if !process.is_null() {
            // SAFETY: a valid handle this loop owns until the end of the block.
            let process = unsafe { OwnedHandle::from_raw_handle(process) };
            let mut name = vec![0u16; 32_768];
            let mut len = name.len() as u32;
            // SAFETY: `name` is writable for `len` characters.
            if unsafe { QueryFullProcessImageNameW(process.as_raw_handle(), 0, name.as_mut_ptr(), &mut len) }
                != 0
            {
                paths.push(PathBuf::from(std::ffi::OsString::from_wide(&name[..len as usize])));
            }
        }
        // SAFETY: as for Process32FirstW.
        more = unsafe { Process32NextW(snapshot.as_raw_handle(), &mut entry) } != 0;
    }
    Ok(paths)
}

/// WIN32_FIND_STREAM_DATA: the stream's size and its name, as `:name:$DATA`.
#[repr(C)]
struct FindStreamData {
    size: i64,
    name: [u16; 296],
}

/// A file's number on its volume, its count of names and the bytes it takes on disk.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct FileInfo {
    /// The NTFS file reference number (the low 48 bits are the record, the high 16 its sequence).
    pub file_id: u64,
    pub links: u32,
    /// Bytes allocated to the file's data: whole clusters, 0 for data kept inside the file record.
    pub size_on_disk: u64,
}

/// A NUL-terminated wide path; long absolute drive paths get the `\\?\` prefix the calls need.
fn wide(path: &Path) -> Vec<u16> {
    let mut wide: Vec<u16> = path.as_os_str().encode_wide().collect();
    let drive = wide.len() > 2 && wide[1] == u16::from(b':');
    if wide.len() >= 248 && drive {
        let mut long: Vec<u16> = r"\\?\".encode_utf16().collect();
        long.extend(wide.iter().map(|&c| if c == u16::from(b'/') { u16::from(b'\\') } else { c }));
        wide = long;
    }
    wide.push(0);
    wide
}

/// Looks at `path` without reading its contents (only the right to read attributes is needed).
pub fn file_info(path: &Path) -> io::Result<FileInfo> {
    let name = wide(path);
    // SAFETY: `name` is NUL-terminated and outlives the call; no security attributes or template.
    let raw = unsafe {
        CreateFileW(
            name.as_ptr(),
            FILE_READ_ATTRIBUTES,
            FILE_SHARE_ALL,
            std::ptr::null(),
            OPEN_EXISTING,
            FLAGS,
            std::ptr::null_mut(),
        )
    };
    if raw == INVALID_HANDLE_VALUE {
        return Err(io::Error::last_os_error());
    }
    // SAFETY: the handle came from CreateFileW and nothing else owns it.
    let handle = unsafe { OwnedHandle::from_raw_handle(raw) };
    let mut by_handle = ByHandleFileInformation::default();
    // SAFETY: the handle is open and `by_handle` is a valid, writable BY_HANDLE_FILE_INFORMATION.
    if unsafe { GetFileInformationByHandle(handle.as_raw_handle(), &mut by_handle) } == 0 {
        return Err(io::Error::last_os_error());
    }
    let mut standard = FileStandardInfo::default();
    // SAFETY: the handle is open; `standard` is a FILE_STANDARD_INFO of the size passed.
    let ok = unsafe {
        GetFileInformationByHandleEx(
            handle.as_raw_handle(),
            FILE_STANDARD_INFO_CLASS,
            (&raw mut standard).cast(),
            size_of::<FileStandardInfo>() as u32,
        )
    };
    if ok == 0 {
        return Err(io::Error::last_os_error());
    }
    Ok(FileInfo {
        file_id: (u64::from(by_handle.index_high) << 32) | u64::from(by_handle.index_low),
        links: by_handle.links,
        size_on_disk: u64::try_from(standard.allocation_size).unwrap_or(0),
    })
}

/// The root of the volume `path` is on, such as `C:\` or a mounted folder.
fn volume_root(path: &[u16]) -> io::Result<Vec<u16>> {
    let mut root = vec![0u16; path.len().max(4) + 1];
    // SAFETY: `path` is NUL-terminated; `root` is writable for the length passed.
    if unsafe { GetVolumePathNameW(path.as_ptr(), root.as_mut_ptr(), root.len() as u32) } == 0 {
        return Err(io::Error::last_os_error());
    }
    let end = root.iter().position(|&c| c == 0).unwrap_or(root.len());
    root.truncate(end);
    // The names below start with a backslash.
    if root.last() == Some(&u16::from(b'\\')) {
        root.pop();
    }
    Ok(root)
}

/// Every name the file has on its volume, `path` itself among them.
pub fn hard_link_paths(path: &Path) -> io::Result<Vec<PathBuf>> {
    let name = wide(path);
    let root = volume_root(&name)?;
    let mut buffer = vec![0u16; 512];
    let mut names = Vec::new();
    let mut length = buffer.len() as u32;
    // SAFETY: `name` is NUL-terminated; `buffer` is writable for `length` characters.
    let mut find = unsafe { FindFirstFileNameW(name.as_ptr(), 0, &mut length, buffer.as_mut_ptr()) };
    if find == INVALID_HANDLE_VALUE && io::Error::last_os_error().raw_os_error() == Some(ERROR_MORE_DATA) {
        buffer = vec![0u16; length as usize];
        // SAFETY: as above, with the length the call asked for.
        find = unsafe { FindFirstFileNameW(name.as_ptr(), 0, &mut length, buffer.as_mut_ptr()) };
    }
    if find == INVALID_HANDLE_VALUE {
        return Err(io::Error::last_os_error());
    }
    let result = loop {
        let end = buffer.iter().position(|&c| c == 0).unwrap_or(buffer.len());
        let mut full = root.clone();
        full.extend_from_slice(&buffer[..end]);
        names.push(PathBuf::from(std::ffi::OsString::from_wide(&full)));
        if names.len() >= MAX_NAMES {
            break Ok(());
        }
        length = buffer.len() as u32;
        // SAFETY: `find` is an open name search; `buffer` is writable for `length` characters.
        if unsafe { FindNextFileNameW(find, &mut length, buffer.as_mut_ptr()) } != 0 {
            continue;
        }
        match io::Error::last_os_error() {
            e if e.raw_os_error() == Some(ERROR_HANDLE_EOF) => break Ok(()),
            e if e.raw_os_error() == Some(ERROR_MORE_DATA) => buffer = vec![0u16; length as usize],
            e => break Err(e),
        }
        // SAFETY: as above, with the length the call asked for.
        if unsafe { FindNextFileNameW(find, &mut length, buffer.as_mut_ptr()) } == 0 {
            break Err(io::Error::last_os_error());
        }
    };
    // SAFETY: `find` came from FindFirstFileNameW and is closed once.
    unsafe { FindClose(find) };
    result.map(|()| names)
}

/// More streams than this on one file is not worth listing.
const MAX_STREAMS: usize = 4096;

/// The names of the file's alternate data streams (`Zone.Identifier`), without the unnamed main one.
pub fn stream_names(path: &Path) -> io::Result<Vec<String>> {
    let name = wide(path);
    let mut data = FindStreamData { size: 0, name: [0; 296] };
    // SAFETY: `name` is NUL-terminated; `data` is a writable WIN32_FIND_STREAM_DATA (level 0).
    let find = unsafe { FindFirstStreamW(name.as_ptr(), 0, &mut data, 0) };
    if find == INVALID_HANDLE_VALUE {
        return match io::Error::last_os_error() {
            e if e.raw_os_error() == Some(ERROR_HANDLE_EOF) => Ok(Vec::new()),
            e => Err(e),
        };
    }
    let mut names = Vec::new();
    let result = loop {
        let end = data.name.iter().position(|&c| c == 0).unwrap_or(data.name.len());
        let full = String::from_utf16_lossy(&data.name[..end]);
        // `:name:$DATA`; the main stream is `::$DATA`.
        let bare = full.strip_prefix(':').unwrap_or(&full);
        let bare = bare.rsplit_once(':').map_or(bare, |(name, _kind)| name);
        if !bare.is_empty() {
            names.push(bare.to_owned());
        }
        if names.len() >= MAX_STREAMS {
            break Ok(());
        }
        // SAFETY: `find` is an open stream search; `data` is writable.
        if unsafe { FindNextStreamW(find, &mut data) } == 0 {
            match io::Error::last_os_error() {
                e if e.raw_os_error() == Some(ERROR_HANDLE_EOF) => break Ok(()),
                e => break Err(e),
            }
        }
    };
    // SAFETY: `find` came from FindFirstStreamW and is closed once.
    unsafe { FindClose(find) };
    result.map(|()| names)
}

/// Has Windows read `file` only while no other program wants the drive, for what is read in the background. Where that
/// cannot be set the file is read as any other.
pub fn read_when_idle(file: &std::fs::File) {
    const FILE_IO_PRIORITY_HINT_INFO_CLASS: u32 = 12;
    /// `FILE_IO_PRIORITY_HINT_INFO`, which Windows wants aligned so.
    #[repr(C, align(8))]
    struct Hint(u32);
    #[link(name = "kernel32")]
    unsafe extern "system" {
        fn SetFileInformationByHandle(file: RawHandle, class: u32, info: *const c_void, size: u32) -> i32;
    }
    // IoPriorityHintVeryLow
    let hint = Hint(0);
    // SAFETY: the handle is open for as long as `file` is borrowed, and the hint is read during the call only, with its
    // own size.
    unsafe {
        SetFileInformationByHandle(
            file.as_raw_handle(),
            FILE_IO_PRIORITY_HINT_INFO_CLASS,
            (&raw const hint).cast(),
            size_of::<Hint>() as u32,
        );
    }
}

/// Gives freed memory the heap keeps back to Windows, for after something large was replaced. What Windows cannot do of it is
/// left: the memory is used again by whatever needs some next.
pub fn release_freed_memory() {
    /// `HeapOptimizeResources`: every heap lets go of what it keeps ready (from Windows 8.1 on).
    const HEAP_OPTIMIZE_RESOURCES: i32 = 3;
    /// `HEAP_OPTIMIZE_RESOURCES_INFORMATION`, version 1.
    #[repr(C)]
    struct Information {
        version: u32,
        flags: u32,
    }
    #[link(name = "kernel32")]
    unsafe extern "system" {
        fn GetProcessHeap() -> *mut c_void;
        fn HeapCompact(heap: *mut c_void, flags: u32) -> usize;
        fn HeapSetInformation(heap: *mut c_void, class: i32, info: *const c_void, size: usize) -> i32;
    }
    let information = Information { version: 1, flags: 0 };
    // SAFETY: the heap is the process's own, and both calls lock it; the information is read during the call only, with its
    // own size, and no heap is named as this class wants it.
    unsafe {
        HeapSetInformation(
            std::ptr::null_mut(),
            HEAP_OPTIMIZE_RESOURCES,
            (&raw const information).cast(),
            size_of::<Information>(),
        );
        HeapCompact(GetProcessHeap(), 0);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_file_made_here_is_owned_by_this_account() {
        let file = std::env::temp_dir().join(format!("everywhere-owner-{}.txt", std::process::id()));
        std::fs::write(&file, b"x").unwrap();
        let owner = account_name(&file_owner_sid(&file).unwrap()).unwrap();
        let user = std::env::var("USERNAME").unwrap();
        // A file made by an elevated process may belong to Administrators instead.
        assert!(owner.ends_with(&format!("\\{user}")) || owner.ends_with("\\Administrators"), "{owner}");
        assert!(account_name(&[1, 2, 3]).is_err());
        let _ = std::fs::remove_file(&file);
    }

    #[test]
    fn shell_type_names_come_from_the_extension() {
        assert_eq!(shell_type_name(Path::new("C:\\nowhere\\folder"), true).as_deref(), Some("File folder"));
        let text = shell_type_name(Path::new("a.txt"), false).unwrap();
        assert!(!text.is_empty() && text != "TXT File", "{text}");
        assert_eq!(
            shell_type_name(Path::new("a.everywhere-none"), false).as_deref(),
            Some("EVERYWHERE-NONE File")
        );
    }

    #[test]
    fn this_test_is_among_the_running_programs() {
        let me = std::env::current_exe().unwrap();
        let paths = running_program_paths().unwrap();
        assert!(
            paths.iter().any(|p| p.as_os_str().eq_ignore_ascii_case(me.as_os_str())),
            "{me:?} not in {} paths",
            paths.len()
        );
    }

    #[test]
    fn stream_names_list_the_named_streams() {
        let root = std::env::temp_dir().join(format!("everywhere-streams-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        std::fs::create_dir_all(&root).unwrap();
        let file = root.join("file.txt");
        std::fs::write(&file, b"main").unwrap();
        assert_eq!(stream_names(&file).unwrap(), Vec::<String>::new());
        std::fs::write(root.join("file.txt:Zone.Identifier"), b"[ZoneTransfer]").unwrap();
        std::fs::write(root.join("file.txt:notes"), b"x").unwrap();
        let mut names = stream_names(&file).unwrap();
        names.sort();
        assert_eq!(names, ["Zone.Identifier", "notes"]);
        assert_eq!(stream_names(&root).unwrap(), Vec::<String>::new());
        let _ = std::fs::remove_dir_all(&root);
    }

    #[test]
    fn numbers_links_and_names_of_a_file_with_two_names() {
        let root = std::env::temp_dir().join(format!("everywhere-file-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        std::fs::create_dir_all(&root).unwrap();
        let first = root.join("first.bin");
        let second = root.join("second.bin");
        std::fs::write(&first, vec![7u8; 100_000]).unwrap();
        std::fs::hard_link(&first, &second).unwrap();

        let a = file_info(&first).unwrap();
        let b = file_info(&second).unwrap();
        assert_eq!(a.file_id, b.file_id, "two names of one file share its number");
        assert_eq!(a.links, 2);
        assert!(a.size_on_disk >= 100_000 && a.size_on_disk.is_multiple_of(512), "{a:?}");
        let folder = file_info(&root).unwrap();
        assert_ne!(folder.file_id, a.file_id);

        let mut names = hard_link_paths(&first).unwrap();
        names.sort();
        let want = |p: &Path| std::fs::canonicalize(p).unwrap();
        let got: Vec<PathBuf> = names.iter().map(|p| want(p)).collect();
        assert_eq!(got, vec![want(&first), want(&second)]);

        std::fs::remove_file(&second).unwrap();
        assert_eq!(file_info(&first).unwrap().links, 1);
        assert_eq!(hard_link_paths(&first).unwrap().len(), 1);
        assert!(file_info(&root.join("missing")).is_err());
        std::fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn a_path_longer_than_max_path_is_looked_at() {
        let root = std::env::temp_dir().join(format!("everywhere-long-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        let mut deep = root.clone();
        while deep.as_os_str().len() < 300 {
            deep.push("a-folder-name-of-forty-characters-long");
        }
        std::fs::create_dir_all(&deep).unwrap();
        let file = deep.join("f.txt");
        std::fs::write(&file, b"x").unwrap();
        assert_eq!(file_info(&file).unwrap().links, 1);
        assert_eq!(hard_link_paths(&file).unwrap().len(), 1);
        std::fs::remove_dir_all(&root).unwrap();
    }
}
