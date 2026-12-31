//! Byte stream named pipes owned by a standard user's logon session.

use std::ffi::c_void;
use std::fs::File;
use std::io;
use std::mem::{size_of, size_of_val};
use std::os::windows::io::{AsRawHandle, FromRawHandle, OwnedHandle, RawHandle};
use std::ptr::null_mut;

const TOKEN_QUERY: u32 = 8;
const TOKEN_IMPERSONATION_LEVEL: i32 = 9;
const SECURITY_IMPERSONATION: u32 = 2;
const TOKEN_ELEVATION: i32 = 20;
const TOKEN_LOGON_SID: i32 = 28;
const ERROR_INSUFFICIENT_BUFFER: i32 = 122;
const ERROR_PIPE_CONNECTED: i32 = 535;
const PIPE_BUSY: i32 = 231;
const PIPE_ACCESS_DUPLEX: u32 = 3;
const PIPE_REJECT_REMOTE_CLIENTS: u32 = 8;
const FILE_FLAG_FIRST_PIPE_INSTANCE: u32 = 0x0008_0000;

#[repr(C)]
struct TokenGroups {
    group_count: u32,
    sid: *mut c_void,
    attributes: u32,
}

#[repr(C)]
struct SecurityAttributes {
    length: u32,
    descriptor: *mut c_void,
    inherit: i32,
}

#[link(name = "kernel32")]
unsafe extern "system" {
    fn GetCurrentProcess() -> RawHandle;
    fn GetCurrentThread() -> RawHandle;
    fn LocalFree(value: *mut c_void) -> *mut c_void;
    fn lstrlenW(value: *const u16) -> i32;
    fn CreateNamedPipeW(
        name: *const u16,
        access: u32,
        mode: u32,
        max_instances: u32,
        out_size: u32,
        in_size: u32,
        timeout: u32,
        security: *const SecurityAttributes,
    ) -> RawHandle;
    fn ConnectNamedPipe(pipe: RawHandle, overlapped: *mut c_void) -> i32;
    fn GetNamedPipeServerProcessId(pipe: RawHandle, pid: *mut u32) -> i32;
    fn GetNamedPipeClientSessionId(pipe: RawHandle, session: *mut u32) -> i32;
    fn ProcessIdToSessionId(process_id: u32, session: *mut u32) -> i32;
    fn PeekNamedPipe(
        pipe: RawHandle,
        buffer: *mut c_void,
        size: u32,
        read: *mut u32,
        available: *mut u32,
        left: *mut u32,
    ) -> i32;
    fn SetNamedPipeHandleState(
        pipe: RawHandle,
        mode: *const u32,
        count: *const u32,
        timeout: *const u32,
    ) -> i32;
}

#[link(name = "advapi32")]
unsafe extern "system" {
    fn ImpersonateNamedPipeClient(pipe: RawHandle) -> i32;
    fn RevertToSelf() -> i32;
    fn OpenThreadToken(thread: RawHandle, access: u32, open_as_self: i32, token: *mut RawHandle) -> i32;
    fn OpenProcessToken(process: RawHandle, access: u32, token: *mut RawHandle) -> i32;
    fn GetTokenInformation(
        token: RawHandle,
        class: i32,
        buffer: *mut c_void,
        len: u32,
        written: *mut u32,
    ) -> i32;
    fn ConvertSidToStringSidW(sid: *const c_void, text: *mut *mut u16) -> i32;
    fn ConvertStringSecurityDescriptorToSecurityDescriptorW(
        text: *const u16,
        version: u32,
        descriptor: *mut *mut c_void,
        size: *mut u32,
    ) -> i32;
}

fn wide(text: &str) -> Vec<u16> {
    text.encode_utf16().chain([0]).collect()
}

fn process_token() -> io::Result<OwnedHandle> {
    let mut token = null_mut();
    // SAFETY: the process pseudo-handle is valid, and token is an initialized out slot.
    if unsafe { OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &mut token) } == 0 {
        return Err(io::Error::last_os_error());
    }
    // SAFETY: OpenProcessToken returned a newly owned handle.
    Ok(unsafe { OwnedHandle::from_raw_handle(token) })
}

fn token_dword(token: &OwnedHandle, class: i32) -> io::Result<u32> {
    let mut value = 0u32;
    let mut bytes = 0;
    // SAFETY: these token information classes return a single DWORD.
    if unsafe {
        GetTokenInformation(
            token.as_raw_handle(),
            class,
            (&mut value as *mut u32).cast(),
            size_of::<u32>() as u32,
            &mut bytes,
        )
    } == 0
    {
        return Err(io::Error::last_os_error());
    }
    Ok(value)
}

pub fn process_is_elevated() -> io::Result<bool> {
    Ok(token_dword(&process_token()?, TOKEN_ELEVATION)? != 0)
}

fn logon_sid(token: &OwnedHandle) -> io::Result<String> {
    let mut bytes = 0;
    // SAFETY: an empty buffer requests the required size.
    unsafe { GetTokenInformation(token.as_raw_handle(), TOKEN_LOGON_SID, null_mut(), 0, &mut bytes) };
    let error = io::Error::last_os_error();
    if error.raw_os_error() != Some(ERROR_INSUFFICIENT_BUFFER) {
        return Err(error);
    }
    if !(size_of::<TokenGroups>()..=64 * 1024).contains(&(bytes as usize)) {
        return Err(io::Error::new(io::ErrorKind::InvalidData, "invalid logon SID buffer size"));
    }
    let mut words = vec![0usize; (bytes as usize).div_ceil(size_of::<usize>())];
    // SAFETY: the buffer is initialized, aligned for TOKEN_GROUPS, and at least bytes long.
    if unsafe {
        GetTokenInformation(
            token.as_raw_handle(),
            TOKEN_LOGON_SID,
            words.as_mut_ptr().cast(),
            size_of_val(words.as_slice()) as u32,
            &mut bytes,
        )
    } == 0
    {
        return Err(io::Error::last_os_error());
    }
    // SAFETY: the successful call initialized TOKEN_GROUPS and its members.
    let group = unsafe { &*words.as_ptr().cast::<TokenGroups>() };
    let mut text = null_mut();
    if group.group_count != 1 || group.sid.is_null() {
        return Err(io::Error::new(io::ErrorKind::PermissionDenied, "no Windows logon SID"));
    }
    // SAFETY: the SID was returned by Win32 and text is a valid out slot.
    if unsafe { ConvertSidToStringSidW(group.sid, &mut text) } == 0 {
        return Err(io::Error::last_os_error());
    }
    // SAFETY: the API returns a NUL-terminated string allocated with LocalAlloc.
    let sid = unsafe {
        let sid = String::from_utf16_lossy(std::slice::from_raw_parts(text, lstrlenW(text) as usize));
        LocalFree(text.cast());
        sid
    };
    Ok(sid)
}

#[derive(Debug)]
pub struct LocalPipe {
    name: Vec<u16>,
    buffer: u32,
    descriptor: *mut c_void,
}

impl LocalPipe {
    /// Confine the endpoint to the current interactive logon and disallow remote clients.
    pub fn new(name: &str) -> io::Result<Self> {
        Self::session(name, false)
    }

    pub fn elevated(name: &str) -> io::Result<Self> {
        Self::session(name, true)
    }

    fn session(name: &str, require_elevated: bool) -> io::Result<Self> {
        let token = process_token()?;
        let elevated = token_dword(&token, TOKEN_ELEVATION)? != 0;
        if require_elevated && !elevated {
            return Err(io::Error::new(
                io::ErrorKind::PermissionDenied,
                "Start Everywhere as administrator for elevated indexing",
            ));
        }
        let label = if elevated { "S:(ML;;NWNR;;;HI)" } else { "" };
        Self::with_access(name, &format!("D:P(A;;GA;;;{}){label}", logon_sid(&token)?))
    }

    /// Broker requests are scanned under each client's impersonation token.
    pub fn broker(name: &str) -> io::Result<Self> {
        // Read/write data, read attributes and synchronize, excluding FILE_CREATE_PIPE_INSTANCE.
        let access = "D:P(A;;GA;;;SY)(A;;GA;;;LS)(A;;GA;;;BA)(A;;0x00100083;;;AU)S:(ML;;NW;;;ME)";
        // Whole indexes go through it, some of gigabytes.
        let mut pipe = Self::with_access(name, access)?;
        pipe.buffer = 1 << 20;
        Ok(pipe)
    }

    fn with_access(name: &str, access: &str) -> io::Result<Self> {
        if name.is_empty() || !name.bytes().all(|c| c.is_ascii_alphanumeric() || c == b'-') {
            return Err(io::Error::new(io::ErrorKind::InvalidInput, "invalid local pipe name"));
        }
        let access = wide(access);
        let mut descriptor = null_mut();
        // SAFETY: the input is a NUL-terminated SDDL string and descriptor is a writable out slot.
        if unsafe {
            ConvertStringSecurityDescriptorToSecurityDescriptorW(
                access.as_ptr(),
                1,
                &mut descriptor,
                null_mut(),
            )
        } == 0
        {
            return Err(io::Error::last_os_error());
        }
        Ok(Self { name: wide(&format!(r"\\.\pipe\{name}")), buffer: 65536, descriptor })
    }

    pub fn listen(&self, first: bool) -> io::Result<File> {
        let access = PIPE_ACCESS_DUPLEX | if first { FILE_FLAG_FIRST_PIPE_INSTANCE } else { 0 };
        let attributes = SecurityAttributes {
            length: size_of::<SecurityAttributes>() as u32,
            descriptor: self.descriptor,
            inherit: 0,
        };
        // SAFETY: name and the attributes, including the owned descriptor, remain valid for the call.
        let handle = unsafe {
            CreateNamedPipeW(
                self.name.as_ptr(),
                access,
                PIPE_REJECT_REMOTE_CLIENTS,
                32,
                self.buffer,
                65536,
                0,
                &attributes,
            )
        };
        if handle == (-1isize as RawHandle) {
            return Err(io::Error::last_os_error());
        }
        // SAFETY: CreateNamedPipeW returned a fresh, synchronous I/O handle.
        Ok(File::from(unsafe { OwnedHandle::from_raw_handle(handle) }))
    }

    pub fn connect(instance: &File) -> io::Result<()> {
        // SAFETY: instance owns an open synchronous pipe handle.
        if unsafe { ConnectNamedPipe(instance.as_raw_handle(), null_mut()) } != 0 {
            return Ok(());
        }
        let error = io::Error::last_os_error();
        if error.raw_os_error() == Some(ERROR_PIPE_CONNECTED) { Ok(()) } else { Err(error) }
    }

    pub fn awaiting_client(error: &io::Error) -> bool {
        error.raw_os_error() == Some(536) // ERROR_PIPE_LISTENING
    }

    pub fn at_capacity(error: &io::Error) -> bool {
        error.raw_os_error() == Some(PIPE_BUSY)
    }
}

impl Drop for LocalPipe {
    fn drop(&mut self) {
        // SAFETY: the constructor owns this LocalAlloc descriptor.
        unsafe { LocalFree(self.descriptor) };
    }
}

/// Opens a broker pipe with a token usable only for local impersonation.
pub fn open_index_broker(name: &str, expected_pid: u32) -> io::Result<File> {
    use std::os::windows::fs::OpenOptionsExt;
    if name.is_empty() || !name.bytes().all(|c| c.is_ascii_alphanumeric() || c == b'-') {
        return Err(io::Error::new(io::ErrorKind::InvalidInput, "invalid local pipe name"));
    }
    // SYNCHRONIZE | FILE_READ_DATA | FILE_WRITE_DATA, excluding FILE_CREATE_PIPE_INSTANCE.
    // SECURITY_SQOS_PRESENT | SECURITY_IMPERSONATION.
    let pipe = std::fs::OpenOptions::new()
        .access_mode(0x0010_0003)
        .security_qos_flags(0x0012_0000)
        .open(format!(r"\\.\pipe\{name}"))?;
    let mut pid = 0;
    // SAFETY: pipe owns a valid client handle and pid is a writable DWORD.
    if unsafe { GetNamedPipeServerProcessId(pipe.as_raw_handle(), &mut pid) } == 0 {
        return Err(io::Error::last_os_error());
    }
    if pid != expected_pid || pid == 0 {
        return Err(io::Error::new(io::ErrorKind::PermissionDenied, "unexpected indexer process"));
    }
    Ok(pipe)
}

/// Runs an operation on this thread under the identity of the last pipe writer.
pub fn as_pipe_client<T>(pipe: &File, run: impl FnOnce() -> io::Result<T>) -> io::Result<T> {
    struct Revert;
    impl Drop for Revert {
        fn drop(&mut self) {
            // SAFETY: this thread has an impersonation token installed.
            if unsafe { RevertToSelf() } == 0 {
                std::process::abort();
            }
        }
    }

    // SAFETY: pipe is a live server instance; callers have read the client's request.
    if unsafe { ImpersonateNamedPipeClient(pipe.as_raw_handle()) } == 0 {
        return Err(io::Error::last_os_error());
    }
    let _revert = Revert;
    let mut token = null_mut();
    // SAFETY: the current thread pseudo-handle is valid and token is a writable out slot.
    if unsafe { OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, 1, &mut token) } == 0 {
        return Err(io::Error::last_os_error());
    }
    // SAFETY: OpenThreadToken returned a newly owned handle.
    let token = unsafe { OwnedHandle::from_raw_handle(token) };
    if token_dword(&token, TOKEN_IMPERSONATION_LEVEL)? < SECURITY_IMPERSONATION {
        return Err(io::Error::new(io::ErrorKind::PermissionDenied, "indexing requires local impersonation"));
    }
    run()
}

/// Whether the client of a server's pipe is of the same Windows session as this process: the same person at the same desk,
/// also when an administrator's account was given for this process.
pub fn pipe_client_is_here(pipe: &File) -> bool {
    let (mut client, mut own) = (0, 0);
    // SAFETY: the pipe is a live server handle, and both numbers are writable.
    unsafe {
        GetNamedPipeClientSessionId(pipe.as_raw_handle(), &mut client) != 0
            && ProcessIdToSessionId(std::process::id(), &mut own) != 0
            && client == own
    }
}

/// Whether the other end of a pipe is closed. Reading cannot tell: a pipe that does not block and is empty looks the same.
pub fn pipe_is_closed(pipe: &File) -> bool {
    let none = null_mut();
    // SAFETY: pipe is a live pipe handle; without a buffer its size is 0, and the counts are optional.
    unsafe { PeekNamedPipe(pipe.as_raw_handle(), none, 0, null_mut(), null_mut(), null_mut()) == 0 }
}

/// Lets the service poll for clients and enforce local byte stream IO deadlines.
pub fn set_pipe_nonblocking(pipe: &File) -> io::Result<()> {
    let mode = 1; // PIPE_NOWAIT | PIPE_READMODE_BYTE
    // SAFETY: pipe is a live local pipe, mode is a DWORD, and the remote options are omitted.
    if unsafe { SetNamedPipeHandleState(pipe.as_raw_handle(), &mode, std::ptr::null(), std::ptr::null()) }
        == 0
    {
        return Err(io::Error::last_os_error());
    }
    Ok(())
}
