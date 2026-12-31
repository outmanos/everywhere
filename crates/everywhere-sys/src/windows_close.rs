//! Closes the copies of Everywhere that run from one folder, for the installer and the uninstaller.

use std::ffi::{OsString, c_void};
use std::io;
use std::os::windows::ffi::OsStringExt;
use std::os::windows::io::{AsRawHandle, FromRawHandle, OwnedHandle, RawHandle};
use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};

type Window = *mut c_void;

#[link(name = "kernel32")]
unsafe extern "system" {
    fn K32EnumProcesses(pids: *mut u32, size: u32, needed: *mut u32) -> i32;
    fn OpenProcess(access: u32, inherit: i32, process_id: u32) -> RawHandle;
    fn QueryFullProcessImageNameW(process: RawHandle, flags: u32, name: *mut u16, len: *mut u32) -> i32;
    fn GetCurrentProcess() -> RawHandle;
    fn TerminateProcess(process: RawHandle, code: u32) -> i32;
    fn WaitForSingleObject(handle: RawHandle, milliseconds: u32) -> u32;
}

#[link(name = "user32")]
unsafe extern "system" {
    fn EnumWindows(each: extern "system" fn(Window, isize) -> i32, data: isize) -> i32;
    fn GetWindowThreadProcessId(window: Window, process_id: *mut u32) -> u32;
    fn IsWindowVisible(window: Window) -> i32;
    fn GetShellWindow() -> Window;
    fn SendMessageTimeoutW(
        window: Window,
        message: u32,
        w: usize,
        l: isize,
        flags: u32,
        milliseconds: u32,
        result: *mut usize,
    ) -> isize;
}

#[link(name = "advapi32")]
unsafe extern "system" {
    fn OpenProcessToken(process: RawHandle, access: u32, token: *mut RawHandle) -> i32;
    fn GetTokenInformation(
        token: RawHandle,
        class: i32,
        data: *mut c_void,
        size: u32,
        needed: *mut u32,
    ) -> i32;
    fn EqualSid(one: *const c_void, other: *const c_void) -> i32;
}

const TERMINATE: u32 = 0x0001;
const QUERY: u32 = 0x1000; // PROCESS_QUERY_LIMITED_INFORMATION
const SYNCHRONIZE: u32 = 0x0010_0000;
const WM_CLOSE: u32 = 0x0010;
const WM_QUERYENDSESSION: u32 = 0x0011;
const WM_ENDSESSION: u32 = 0x0016;
const ENDSESSION_CLOSEAPP: isize = 1;
const SMTO_ABORTIFHUNG: u32 = 2;

/// The window's program, by today's name and the one it had before.
const WINDOWS: [&str; 2] = ["everywhere.exe", "everywhere-gui.exe"];
const OTHERS: [&str; 2] = ["everywhered.exe", "es.exe"];

struct Running {
    pid: u32,
    /// Held, so that its number is not given to another process meanwhile.
    process: OwnedHandle,
    may_end: bool,
}

impl Running {
    fn has_ended(&self) -> bool {
        // SAFETY: a live process handle opened with SYNCHRONIZE; no wait.
        unsafe { WaitForSingleObject(self.process.as_raw_handle(), 0) == 0 }
    }
}

fn open(access: u32, pid: u32) -> Option<OwnedHandle> {
    // SAFETY: plain call; the handle is checked, and owned from here on.
    let process = unsafe { OpenProcess(access, 0, pid) };
    // SAFETY: a valid handle nothing else owns.
    (!process.is_null()).then(|| unsafe { OwnedHandle::from_raw_handle(process) })
}

fn image(process: &OwnedHandle) -> Option<PathBuf> {
    let mut name = vec![0u16; 32_768];
    let mut len = name.len() as u32;
    // SAFETY: the handle is live and `name` is writable for `len` characters.
    let ok = unsafe { QueryFullProcessImageNameW(process.as_raw_handle(), 0, name.as_mut_ptr(), &mut len) };
    (ok != 0).then(|| PathBuf::from(OsString::from_wide(&name[..len as usize])))
}

/// One spelling of a folder: short names, links and the case of letters are gone.
fn spelled(folder: &Path) -> String {
    let real = std::fs::canonicalize(folder).unwrap_or_else(|_| folder.to_path_buf());
    let text = real.to_string_lossy().to_lowercase();
    text.trim_start_matches(r"\\?\").trim_end_matches('\\').to_string()
}

/// The programs of these names that run from `folder` itself, in any session, this process left out.
fn running(folder: &Path, names: &[&str]) -> io::Result<Vec<Running>> {
    let folder = spelled(folder);
    let mut pids = vec![0u32; 1 << 16];
    let mut bytes = 0;
    // SAFETY: the buffer is writable for the size given.
    if unsafe { K32EnumProcesses(pids.as_mut_ptr(), size_of_val(&pids[..]) as u32, &mut bytes) } == 0 {
        return Err(io::Error::last_os_error());
    }
    pids.truncate(bytes as usize / size_of::<u32>());
    let ours = |&pid: &u32| {
        // Another account's may be asked about but not ended.
        let all = open(TERMINATE | SYNCHRONIZE | QUERY, pid);
        let may_end = all.is_some();
        let process = all.or_else(|| open(SYNCHRONIZE | QUERY, pid)).or_else(|| open(QUERY, pid))?;
        let path = image(&process)?;
        let name = path.file_name()?.to_str()?.to_lowercase();
        (names.contains(&&*name) && spelled(path.parent()?) == folder).then_some(Running {
            pid,
            process,
            may_end,
        })
    };
    Ok(pids.iter().filter(|&&pid| pid != 0 && pid != std::process::id()).filter_map(ours).collect())
}

/// Whether a window of Everywhere, or its copy in the tray, runs from `folder`.
pub fn window_runs_from(folder: &Path) -> io::Result<bool> {
    Ok(!running(folder, &WINDOWS)?.is_empty())
}

struct Search<'a> {
    pids: &'a [u32],
    windows: Vec<Window>,
}

extern "system" fn collect(window: Window, data: isize) -> i32 {
    // SAFETY: EnumWindows hands back the pointer `windows_of` gave it, which lives until it returns.
    let search = unsafe { &mut *(data as *mut Search) };
    let mut pid = 0;
    // SAFETY: the window comes from EnumWindows and `pid` is writable.
    unsafe { GetWindowThreadProcessId(window, &mut pid) };
    if search.pids.contains(&pid) {
        search.windows.push(window);
    }
    1
}

/// The top-level windows of these processes in this session, hidden ones too.
fn windows_of(pids: &[u32]) -> Vec<Window> {
    let mut search = Search { pids, windows: Vec::new() };
    // SAFETY: `collect` runs only during this call, with a pointer to `search`.
    unsafe { EnumWindows(collect, &raw mut search as isize) };
    search.windows
}

fn tell(window: Window, message: u32, w: usize, l: isize) {
    let mut result = 0;
    // SAFETY: a window that is gone only makes the call fail; nothing is passed by pointer but `result`.
    unsafe { SendMessageTimeoutW(window, message, w, l, SMTO_ABORTIFHUNG, 1000, &mut result) };
}

fn wait_for(programs: &[Running], limit: Duration) -> bool {
    let deadline = Instant::now() + limit;
    while !programs.iter().all(Running::has_ended) {
        if Instant::now() >= deadline {
            return false;
        }
        std::thread::sleep(Duration::from_millis(50));
    }
    true
}

/// Ends every Everywhere that runs from `folder`, the windows of other sessions too, and waits until they have. A window
/// is asked first, as Windows asks at sign-out, so it saves what it keeps; what is still there after some seconds is
/// ended. `service`: the process number of a service that is to go on.
pub fn close_programs_in(folder: &Path, service: Option<u32>) -> io::Result<()> {
    let windows = running(folder, &WINDOWS)?;
    let pids: Vec<u32> = windows.iter().map(|program| program.pid).collect();
    for window in windows_of(&pids) {
        // SAFETY: plain call.
        if unsafe { IsWindowVisible(window) } != 0 {
            tell(window, WM_CLOSE, 0, 0);
        }
    }
    for window in windows_of(&pids) {
        tell(window, WM_QUERYENDSESSION, 0, ENDSESSION_CLOSEAPP);
        tell(window, WM_ENDSESSION, 1, ENDSESSION_CLOSEAPP);
    }
    // Those of other sessions cannot be asked: they are not waited for.
    let limit =
        if windows_of(&pids).is_empty() { Duration::from_millis(500) } else { Duration::from_secs(5) };
    wait_for(&windows, limit);
    end(&windows)?;
    // What a window started ends with it, saving the index; a service that was told to stop does it now.
    let mut others = running(folder, &OTHERS)?;
    others.retain(|program| Some(program.pid) != service);
    wait_for(&others, Duration::from_secs(10));
    end(&others)
}

fn end(programs: &[Running]) -> io::Result<()> {
    for program in programs.iter().filter(|program| !program.has_ended()) {
        // SAFETY: a live process handle, opened with the right to end it when `may_end` says so.
        if !program.may_end || unsafe { TerminateProcess(program.process.as_raw_handle(), 1) } == 0 {
            let error = io::Error::last_os_error();
            if !program.has_ended() {
                return Err(io::Error::new(
                    error.kind(),
                    format!("process {} does not end: {error}", program.pid),
                ));
            }
        }
    }
    if wait_for(programs, Duration::from_secs(5)) { Ok(()) } else { Err(io::ErrorKind::TimedOut.into()) }
}

/// TOKEN_USER of a process and what it points to, kept at the alignment it needs.
fn user_of(process: RawHandle) -> Option<Vec<usize>> {
    let mut token = std::ptr::null_mut();
    // SAFETY: the process handle is live; the token is owned from here on.
    let token = unsafe {
        if OpenProcessToken(process, 8, &mut token) == 0 {
            return None;
        }
        OwnedHandle::from_raw_handle(token)
    };
    let mut data = vec![0usize; 64];
    let mut needed = 0;
    let size = size_of_val(&data[..]) as u32;
    // SAFETY: `data` is writable for `size` bytes; class 1 is TokenUser.
    let ok =
        unsafe { GetTokenInformation(token.as_raw_handle(), 1, data.as_mut_ptr().cast(), size, &mut needed) };
    (ok != 0).then_some(data)
}

/// Whether this process runs as the account whose desktop it is on. An uninstaller that asked for an administrator may
/// run as another one, whose profile is not the user's. False when it cannot be told.
pub fn runs_as_desktop_user() -> bool {
    let mut pid = 0;
    // SAFETY: plain calls; a null window (no shell) leaves `pid` 0.
    unsafe { GetWindowThreadProcessId(GetShellWindow(), &mut pid) };
    let desktop =
        (pid != 0).then(|| open(QUERY, pid)).flatten().and_then(|shell| user_of(shell.as_raw_handle()));
    // SAFETY: plain call; the pseudo handle needs no closing.
    let own = user_of(unsafe { GetCurrentProcess() });
    match (desktop, own) {
        // SAFETY: TOKEN_USER starts with a pointer to an account's number inside the same buffer; both live here.
        (Some(desktop), Some(own)) => unsafe {
            EqualSid(desktop[0] as *const c_void, own[0] as *const c_void) != 0
        },
        _ => false,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// A copy of a small program of Windows under our names: two folders, only one of them closed.
    #[test]
    fn only_programs_of_the_folder_are_closed() {
        let root = std::env::temp_dir().join(format!("everywhere-close-{}", std::process::id()));
        let system = PathBuf::from(std::env::var_os("SystemRoot").unwrap()).join("System32");
        let start = |folder: &str, name: &str| {
            let folder = root.join(folder);
            std::fs::create_dir_all(&folder).unwrap();
            let program = folder.join(name);
            std::fs::copy(system.join("PING.EXE"), &program).unwrap();
            let child = std::process::Command::new(&program)
                .args(["-n", "60", "127.0.0.1"])
                .stdout(std::process::Stdio::null())
                .spawn()
                .unwrap();
            (folder, child)
        };
        let (closed, mut window) = start("Program Folder", "Everywhere.exe");
        let (_, mut service) = start("Program Folder", "everywhered.exe");
        let (_, mut other) = start("Program Folder", "unins000.exe");
        let (kept, mut elsewhere) = start("Program Folder 2", "everywhere.exe");
        assert!(window_runs_from(&closed).unwrap() && window_runs_from(&kept).unwrap());
        let asked = PathBuf::from(closed.to_string_lossy().to_uppercase());
        close_programs_in(&asked, Some(service.id())).unwrap();
        assert!(window.try_wait().unwrap().is_some());
        assert!(!window_runs_from(&closed).unwrap());
        for left in [&mut service, &mut other, &mut elsewhere] {
            assert!(left.try_wait().unwrap().is_none());
            left.kill().unwrap();
            left.wait().unwrap();
        }
        close_programs_in(&closed, None).unwrap();
        std::fs::remove_dir_all(&root).unwrap();
    }
}
