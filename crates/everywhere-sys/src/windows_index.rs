//! Windows volume discovery and Service Control Manager entry point.

use std::ffi::c_void;
use std::io;
use std::path::{Path, PathBuf};
use std::ptr::{null, null_mut};
use std::sync::atomic::{AtomicBool, AtomicPtr, Ordering};

const OWN_PROCESS: u32 = 0x10;
const STOPPED: u32 = 1;
const START_PENDING: u32 = 2;
const STOP_PENDING: u32 = 3;
const RUNNING: u32 = 4;
const STOP: u32 = 1;
const SHUTDOWN: u32 = 5;
const DRIVE_FIXED: u32 = 3;
const SC_MANAGER_CONNECT: u32 = 0x0001;
const SC_MANAGER_CREATE_SERVICE: u32 = 0x0002;
const SERVICE_ALL_ACCESS: u32 = 0xF01FF;
const SERVICE_STOP: u32 = 0x0020;
const SERVICE_QUERY_STATUS: u32 = 0x0004;
const DELETE: u32 = 0x10000;
const SERVICE_AUTO_START: u32 = 0x2;
const SERVICE_ERROR_NORMAL: u32 = 0x1;
const SERVICE_CONTROL_STOP: u32 = 1;
const ERROR_SERVICE_ALREADY_RUNNING: i32 = 1056;
const ERROR_SERVICE_DOES_NOT_EXIST: i32 = 1060;
const ERROR_SERVICE_EXISTS: i32 = 1073;

type StatusHandle = *mut c_void;

#[repr(C)]
struct ServiceEntry {
    name: *mut u16,
    main: Option<extern "system" fn(u32, *mut *mut u16)>,
}

#[repr(C)]
struct Status {
    service_type: u32,
    state: u32,
    accepted: u32,
    win32_exit: u32,
    service_exit: u32,
    checkpoint: u32,
    wait_hint: u32,
}

/// An SCM handle that closes itself.
struct ScHandle(StatusHandle);

impl ScHandle {
    fn new(handle: StatusHandle) -> io::Result<Self> {
        if handle.is_null() { Err(io::Error::last_os_error()) } else { Ok(Self(handle)) }
    }
}

impl Drop for ScHandle {
    fn drop(&mut self) {
        // SAFETY: the constructor owns this SCM handle.
        unsafe { CloseServiceHandle(self.0) };
    }
}

#[link(name = "advapi32")]
unsafe extern "system" {
    fn StartServiceCtrlDispatcherW(entries: *const ServiceEntry) -> i32;
    fn RegisterServiceCtrlHandlerExW(
        name: *const u16,
        handler: extern "system" fn(u32, u32, *mut c_void, *mut c_void) -> u32,
        context: *mut c_void,
    ) -> StatusHandle;
    fn SetServiceStatus(handle: StatusHandle, status: *const Status) -> i32;
    fn OpenSCManagerW(machine: *const u16, database: *const u16, access: u32) -> StatusHandle;
    fn OpenServiceW(manager: StatusHandle, name: *const u16, access: u32) -> StatusHandle;
    fn CreateServiceW(
        manager: StatusHandle,
        name: *const u16,
        display_name: *const u16,
        access: u32,
        service_type: u32,
        start_type: u32,
        error_control: u32,
        binary_path: *const u16,
        group: *const u16,
        tag: u32,
        dependencies: *const u16,
        account: *const u16,
        password: *const u16,
    ) -> StatusHandle;
    fn DeleteService(service: StatusHandle) -> i32;
    fn ChangeServiceConfigW(
        service: StatusHandle,
        service_type: u32,
        start_type: u32,
        error_control: u32,
        binary_path: *const u16,
        group: *const u16,
        tag: u32,
        dependencies: *const u16,
        account: *const u16,
        password: *const u16,
        display_name: *const u16,
    ) -> i32;
    fn StartServiceW(service: StatusHandle, argument_count: u32, arguments: *const *const u16) -> i32;
    fn ControlService(service: StatusHandle, control: u32, status: *mut Status) -> i32;
    fn CloseServiceHandle(handle: StatusHandle) -> i32;
    fn QueryServiceStatusEx(
        handle: StatusHandle,
        level: i32,
        buffer: *mut u8,
        bytes: u32,
        needed: *mut u32,
    ) -> i32;
    fn OpenProcessToken(process: *mut c_void, access: u32, token: *mut *mut c_void) -> i32;
    fn LookupPrivilegeValueW(system: *const u16, name: *const u16, luid: *mut Luid) -> i32;
    fn AdjustTokenPrivileges(
        token: *mut c_void,
        disable_all: i32,
        new: *const TokenPrivileges,
        length: u32,
        previous: *mut c_void,
        returned: *mut u32,
    ) -> i32;
}

#[repr(C)]
#[derive(Default)]
struct Luid {
    low: u32,
    high: i32,
}

/// TOKEN_PRIVILEGES with one entry.
#[repr(C)]
struct TokenPrivileges {
    count: u32,
    luid: Luid,
    attributes: u32,
}

const TOKEN_ADJUST_PRIVILEGES: u32 = 0x0020;
const SE_PRIVILEGE_ENABLED: u32 = 0x2;
const ERROR_NOT_ALL_ASSIGNED: i32 = 1300;

/// Turns on the backup privilege the process holds, so folders whose access list leaves it out can still be listed
/// (FindFirstFileExW opens folders for backup). The Windows service lists every folder, as Everything's service,
/// which reads the volume's file table, does. Fails when the process does not hold the privilege.
pub fn enable_backup_privilege() -> io::Result<()> {
    let name: Vec<u16> = "SeBackupPrivilege".encode_utf16().chain([0]).collect();
    let mut luid = Luid::default();
    // SAFETY: `name` is NUL-terminated and `luid` is writable.
    if unsafe { LookupPrivilegeValueW(null(), name.as_ptr(), &mut luid) } == 0 {
        return Err(io::Error::last_os_error());
    }
    let mut token = null_mut();
    // SAFETY: the pseudo handle of this process; `token` receives a handle closed below.
    if unsafe { OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &mut token) } == 0 {
        return Err(io::Error::last_os_error());
    }
    let wanted = TokenPrivileges { count: 1, luid, attributes: SE_PRIVILEGE_ENABLED };
    // SAFETY: `token` is open with TOKEN_ADJUST_PRIVILEGES; `wanted` is a valid TOKEN_PRIVILEGES; no previous state.
    let ok = unsafe { AdjustTokenPrivileges(token, 0, &wanted, 0, null_mut(), null_mut()) } != 0;
    let error = io::Error::last_os_error();
    // SAFETY: `token` came from OpenProcessToken and is closed once.
    unsafe { CloseHandle(token) };
    match (ok, error.raw_os_error()) {
        (false, _) => Err(error),
        (true, Some(ERROR_NOT_ALL_ASSIGNED)) => Err(error),
        (true, _) => Ok(()),
    }
}

#[link(name = "kernel32")]
unsafe extern "system" {
    fn GetCurrentProcess() -> *mut c_void;
    fn CloseHandle(handle: *mut c_void) -> i32;
    fn GetLogicalDrives() -> u32;
    fn GetDriveTypeW(root: *const u16) -> u32;
    fn GetVolumeInformationW(
        root: *const u16,
        label: *mut u16,
        label_size: u32,
        serial: *mut u32,
        max_component: *mut u32,
        flags: *mut u32,
        filesystem: *mut u16,
        filesystem_size: u32,
    ) -> i32;
}

/// What kind of drive a volume is.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum DriveKind {
    Fixed,
    Removable,
    Network,
    Other,
}

/// A drive letter's volume: its root (`C:\`), what kind of drive, and its file system (`NTFS`, `ReFS`, `FAT32`,
/// `exFAT`; empty when it cannot be read, as for an empty card reader).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct VolumeRoot {
    pub root: PathBuf,
    pub kind: DriveKind,
    pub filesystem: String,
    /// The volume's label (`System`, `Data`); empty when it has none.
    pub label: String,
}

/// Every drive letter's volume.
pub fn volume_roots() -> io::Result<Vec<VolumeRoot>> {
    // SAFETY: this API takes no arguments.
    let drives = unsafe { GetLogicalDrives() };
    if drives == 0 {
        return Err(io::Error::last_os_error());
    }
    let mut out = Vec::new();
    for i in 0..26 {
        if drives & (1 << i) == 0 {
            continue;
        }
        let letter = b'A' + i;
        let root = [u16::from(letter), b':' as u16, b'\\' as u16, 0];
        // SAFETY: root is a NUL-terminated drive root.
        let kind = match unsafe { GetDriveTypeW(root.as_ptr()) } {
            2 => DriveKind::Removable,
            3 => DriveKind::Fixed,
            4 => DriveKind::Network,
            _ => DriveKind::Other,
        };
        let mut fs = [0u16; 32];
        let mut label = [0u16; 261];
        // SAFETY: optional outputs are null. The label and filesystem buffers have the declared capacities.
        let ok = unsafe {
            GetVolumeInformationW(
                root.as_ptr(),
                label.as_mut_ptr(),
                label.len() as u32,
                null_mut(),
                null_mut(),
                null_mut(),
                fs.as_mut_ptr(),
                fs.len() as u32,
            )
        };
        let text = |buffer: &[u16]| {
            let end = buffer.iter().position(|&c| c == 0).unwrap_or(buffer.len());
            String::from_utf16_lossy(&buffer[..end])
        };
        let (filesystem, label) =
            if ok != 0 { (text(&fs), text(&label)) } else { (String::new(), String::new()) };
        out.push(VolumeRoot {
            root: PathBuf::from(format!("{}:\\", char::from(letter))),
            kind,
            filesystem,
            label,
        });
    }
    Ok(out)
}

pub fn fixed_ntfs_roots() -> io::Result<Vec<PathBuf>> {
    // SAFETY: this API takes no arguments.
    let drives = unsafe { GetLogicalDrives() };
    if drives == 0 {
        return Err(io::Error::last_os_error());
    }
    let mut roots = Vec::new();
    for i in 0..26 {
        let letter = b'A' + i;
        let root = [u16::from(letter), b':' as u16, b'\\' as u16, 0];
        // SAFETY: root is a NUL-terminated drive root.
        if drives & (1 << i) == 0 || unsafe { GetDriveTypeW(root.as_ptr()) } != DRIVE_FIXED {
            continue;
        }
        let mut fs = [0u16; 32];
        // SAFETY: optional outputs are null. The filesystem buffer has the declared capacity.
        let ok = unsafe {
            GetVolumeInformationW(
                root.as_ptr(),
                null_mut(),
                0,
                null_mut(),
                null_mut(),
                null_mut(),
                fs.as_mut_ptr(),
                fs.len() as u32,
            )
        };
        if ok != 0 && fs.starts_with(&[78, 84, 70, 83, 0]) {
            roots.push(PathBuf::from(format!("{}:\\", char::from(letter))));
        }
    }
    Ok(roots)
}

static STATUS: AtomicPtr<c_void> = AtomicPtr::new(null_mut());
static STOPPING: AtomicBool = AtomicBool::new(false);
type ServiceReady = fn() -> io::Result<()>;
type ServiceRun = fn(ServiceReady) -> io::Result<()>;
static RUN: std::sync::OnceLock<ServiceRun> = std::sync::OnceLock::new();

fn service_name() -> Vec<u16> {
    "EverywhereIndex".encode_utf16().chain([0]).collect()
}

fn report(state: u32, win32_exit: u32) -> io::Result<()> {
    let status = Status {
        service_type: OWN_PROCESS,
        state,
        accepted: if state == RUNNING { 0x5 } else { 0 }, // stop and shutdown
        win32_exit,
        service_exit: 0,
        checkpoint: u32::from(matches!(state, START_PENDING | STOP_PENDING)),
        wait_hint: if matches!(state, START_PENDING | STOP_PENDING) { 3000 } else { 0 },
    };
    // SAFETY: the handle was registered by the service entry point and status is initialized.
    if unsafe { SetServiceStatus(STATUS.load(Ordering::Acquire), &status) } == 0 {
        return Err(io::Error::last_os_error());
    }
    Ok(())
}

extern "system" fn control(command: u32, _: u32, _: *mut c_void, _: *mut c_void) -> u32 {
    if matches!(command, STOP | SHUTDOWN) {
        let _ = report(STOP_PENDING, 0);
        STOPPING.store(true, Ordering::Release);
    }
    0
}

extern "system" fn service_main(_: u32, _: *mut *mut u16) {
    let name = service_name();
    // SAFETY: the name is NUL-terminated and the handler has the SCM ABI and static lifetime.
    let handle = unsafe { RegisterServiceCtrlHandlerExW(name.as_ptr(), control, null_mut()) };
    if handle.is_null() {
        return;
    }
    STATUS.store(handle, Ordering::Release);
    let result = report(START_PENDING, 0).and_then(|_| RUN.get().unwrap()(|| report(RUNNING, 0)));
    let code = result.err().map_or(0, |error| error.raw_os_error().unwrap_or(31) as u32);
    let _ = report(STOPPED, code);
}

pub fn index_service_stopping() -> bool {
    STOPPING.load(Ordering::Acquire)
}

pub fn run_index_service(run: ServiceRun) -> io::Result<()> {
    RUN.set(run).map_err(|_| io::Error::other("service already registered"))?;
    let mut name = service_name();
    let entries = [
        ServiceEntry { name: name.as_mut_ptr(), main: Some(service_main) },
        ServiceEntry { name: null::<u16>().cast_mut(), main: None },
    ];
    // SAFETY: entries is terminated and both it and the name live until the dispatcher returns.
    if unsafe { StartServiceCtrlDispatcherW(entries.as_ptr()) } == 0 {
        return Err(io::Error::last_os_error());
    }
    Ok(())
}

pub fn index_service_pid() -> io::Result<u32> {
    // SAFETY: null selects the local SCM and default database. Access is SC_MANAGER_CONNECT.
    let manager = ScHandle::new(unsafe { OpenSCManagerW(null(), null(), SC_MANAGER_CONNECT) })?;
    let name = service_name();
    // SAFETY: manager is live, name is terminated, and access is SERVICE_QUERY_STATUS.
    let service = ScHandle::new(unsafe { OpenServiceW(manager.0, name.as_ptr(), 4) })?;
    let mut status = [0u32; 9]; // SERVICE_STATUS_PROCESS: the seven status DWORDs, PID and flags.
    let mut needed = 0;
    // SAFETY: status has the size and alignment for the SC_STATUS_PROCESS_INFO result.
    if unsafe {
        QueryServiceStatusEx(
            service.0,
            0,
            status.as_mut_ptr().cast(),
            size_of_val(&status) as u32,
            &mut needed,
        )
    } == 0
    {
        return Err(io::Error::last_os_error());
    }
    if status[1] != RUNNING || status[7] == 0 {
        return Err(io::Error::other("the Everywhere Index Service is stopped"));
    }
    Ok(status[7])
}

/// Registers this executable as the Everywhere Index Service and starts it. Needs elevation.
pub fn install_index_service() -> io::Result<()> {
    // SAFETY: null selects the local SCM and default database. The access allows creating the service.
    let manager = ScHandle::new(unsafe {
        OpenSCManagerW(null(), null(), SC_MANAGER_CONNECT | SC_MANAGER_CREATE_SERVICE)
    })?;
    let name = service_name();
    let display_name: Vec<u16> = "Everywhere Index Service".encode_utf16().chain([0]).collect();
    // A registered service is stopped before its program is replaced.
    // SAFETY: the manager handle is open and `name` is a NUL-terminated UTF-16 string that outlives the call.
    let existing = unsafe { OpenServiceW(manager.0, name.as_ptr(), SERVICE_STOP | SERVICE_QUERY_STATUS) };
    if let Ok(service) = ScHandle::new(existing) {
        let mut status = Status {
            service_type: OWN_PROCESS,
            state: STOPPED,
            accepted: 0,
            win32_exit: 0,
            service_exit: 0,
            checkpoint: 0,
            wait_hint: 0,
        };
        // SAFETY: the service handle is live and status is initialized.
        unsafe { ControlService(service.0, SERVICE_CONTROL_STOP, &mut status) };
        let mut process_status = [0u32; 9];
        for _ in 0..50 {
            let mut needed = 0;
            // SAFETY: the buffer has room for the SC_STATUS_PROCESS_INFO result.
            if unsafe {
                QueryServiceStatusEx(
                    service.0,
                    0,
                    process_status.as_mut_ptr().cast(),
                    size_of_val(&process_status) as u32,
                    &mut needed,
                )
            } == 0
                || process_status[1] == STOPPED
            {
                break;
            }
            std::thread::sleep(std::time::Duration::from_millis(100));
        }
    }
    let exe = std::env::current_exe()?;
    // An app installed under Program Files runs the service from its own program, as Everything's
    // installer does; a portable or staged copy gets a stable copy under ProgramData so updating
    // the copy does not fight a running service over a locked executable.
    let binary = if installed_in_program_files(&exe) {
        exe
    } else {
        let copy = service_binary_path()?;
        if let Some(directory) = copy.parent() {
            std::fs::create_dir_all(directory)?;
        }
        std::fs::copy(&exe, &copy)?;
        copy
    };
    let binary_path: Vec<u16> =
        format!("\"{}\" --service", binary.display()).encode_utf16().chain([0]).collect();
    // SAFETY: the manager is live, the strings are terminated, and the optional fields are null.
    let created = unsafe {
        CreateServiceW(
            manager.0,
            name.as_ptr(),
            display_name.as_ptr(),
            SERVICE_ALL_ACCESS,
            OWN_PROCESS,
            SERVICE_AUTO_START,
            SERVICE_ERROR_NORMAL,
            binary_path.as_ptr(),
            null(),
            0,
            null(),
            null(),
            null(),
        )
    };
    let service = match ScHandle::new(created) {
        Ok(service) => service,
        Err(error) if error.raw_os_error() == Some(ERROR_SERVICE_EXISTS) => {
            // SAFETY: the manager is live and the name is terminated.
            let service =
                ScHandle::new(unsafe { OpenServiceW(manager.0, name.as_ptr(), SERVICE_ALL_ACCESS) })?;
            // SAFETY: the service handle is live and the strings are terminated.
            if unsafe {
                ChangeServiceConfigW(
                    service.0,
                    OWN_PROCESS,
                    SERVICE_AUTO_START,
                    SERVICE_ERROR_NORMAL,
                    binary_path.as_ptr(),
                    null(),
                    0,
                    null(),
                    null(),
                    null(),
                    display_name.as_ptr(),
                )
            } == 0
            {
                return Err(io::Error::last_os_error());
            }
            service
        }
        Err(error) => return Err(error),
    };
    // SAFETY: the service handle is live and no arguments are passed.
    if unsafe { StartServiceW(service.0, 0, null()) } == 0 {
        let error = io::Error::last_os_error();
        if error.raw_os_error() != Some(ERROR_SERVICE_ALREADY_RUNNING) {
            return Err(error);
        }
    }
    Ok(())
}

/// Whether the running program sits in the machine's Program Files.
fn installed_in_program_files(exe: &Path) -> bool {
    ["ProgramFiles", "ProgramFiles(x86)"].iter().any(|name| {
        std::env::var_os(name).is_some_and(|base| {
            let base = PathBuf::from(base);
            exe.starts_with(&base)
        })
    })
}

/// Where the installed service keeps its own copy of the program.
fn service_binary_path() -> io::Result<PathBuf> {
    let base = std::env::var_os("ProgramData")
        .map(PathBuf::from)
        .unwrap_or_else(|| PathBuf::from("C:\\ProgramData"));
    Ok(base.join("Everywhere").join("everywhered.exe"))
}

/// Stops and unregisters the Everywhere Index Service. Needs elevation.
pub fn uninstall_index_service() -> io::Result<()> {
    // SAFETY: null selects the local SCM and default database. Access is SC_MANAGER_CONNECT.
    let manager = ScHandle::new(unsafe { OpenSCManagerW(null(), null(), SC_MANAGER_CONNECT) })?;
    let name = service_name();
    // SAFETY: the manager is live, the name is terminated, and the access allows stop, status and delete.
    let service = match ScHandle::new(unsafe {
        OpenServiceW(manager.0, name.as_ptr(), SERVICE_STOP | SERVICE_QUERY_STATUS | DELETE)
    }) {
        Ok(service) => service,
        Err(error) if error.raw_os_error() == Some(ERROR_SERVICE_DOES_NOT_EXIST) => return Ok(()),
        Err(error) => return Err(error),
    };
    let mut status = Status {
        service_type: OWN_PROCESS,
        state: STOPPED,
        accepted: 0,
        win32_exit: 0,
        service_exit: 0,
        checkpoint: 0,
        wait_hint: 0,
    };
    // SAFETY: the service handle is live and status is initialized.
    unsafe { ControlService(service.0, SERVICE_CONTROL_STOP, &mut status) };
    // The stop is asked for, not waited on: the process holds its program file until it has exited.
    let mut process_status = [0u32; 9];
    for _ in 0..100 {
        let mut needed = 0;
        // SAFETY: the buffer has room for the SC_STATUS_PROCESS_INFO result.
        if unsafe {
            QueryServiceStatusEx(
                service.0,
                0,
                process_status.as_mut_ptr().cast(),
                size_of_val(&process_status) as u32,
                &mut needed,
            )
        } == 0
            || process_status[1] == STOPPED
        {
            break;
        }
        std::thread::sleep(std::time::Duration::from_millis(100));
    }
    // SAFETY: the service handle is live.
    if unsafe { DeleteService(service.0) } == 0 {
        return Err(io::Error::last_os_error());
    }
    // The service program copy goes too, once the stopped process has let go of it.
    if let Ok(binary) = service_binary_path() {
        for _ in 0..50 {
            if std::fs::remove_file(&binary).is_ok() || !binary.exists() {
                break;
            }
            std::thread::sleep(std::time::Duration::from_millis(100));
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    /// With no folder chosen, the indexing modes index the fixed NTFS drives; the system drive is one of them.
    #[test]
    fn the_fixed_ntfs_drives_include_the_system_drive() {
        let roots = super::fixed_ntfs_roots().unwrap();
        let system = std::env::var("SystemDrive").unwrap_or_else(|_| "C:".into());
        assert!(
            roots.iter().any(|root| root.as_os_str().eq_ignore_ascii_case(format!("{system}\\"))),
            "{roots:?}"
        );
        assert!(roots.iter().all(|root| root.to_string_lossy().len() == 3), "{roots:?}");
    }

    /// Needs an administrator and a folder whose access list grants no one (`tools/backup-privilege-test.ps1` makes
    /// one and passes it in EVERYWHERE_LOCKED_FOLDER): listing it fails until the backup privilege is on.
    #[test]
    #[ignore = "needs an administrator; run by tools/backup-privilege-test.ps1"]
    fn the_backup_privilege_lists_a_folder_closed_to_everyone() {
        let folder = super::PathBuf::from(
            std::env::var_os("EVERYWHERE_LOCKED_FOLDER").expect("EVERYWHERE_LOCKED_FOLDER"),
        );
        assert!(std::fs::read_dir(&folder).is_err(), "the folder is closed before the privilege is on");
        super::enable_backup_privilege().expect("an administrator holds the backup privilege");
        let names: Vec<String> = std::fs::read_dir(&folder)
            .expect("listed with the privilege on")
            .map(|entry| entry.unwrap().file_name().to_string_lossy().into_owned())
            .collect();
        assert_eq!(names, ["inside.txt"]);
    }
}
