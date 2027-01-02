//! fanotify file system watches, directory handles and `syncfs`.

use std::ffi::{CString, OsStr, OsString};
use std::fs::File;
use std::io::{self, Read};
use std::os::fd::{AsRawFd, FromRawFd, OwnedFd};
use std::os::unix::ffi::OsStrExt;
use std::path::{Path, PathBuf};

/// Something was created in a directory.
pub const CREATE: u64 = libc::FAN_CREATE;
/// Something was deleted from a directory.
pub const DELETE: u64 = libc::FAN_DELETE;
/// Something was moved out of a directory.
pub const MOVED_FROM: u64 = libc::FAN_MOVED_FROM;
/// Something was moved into a directory.
pub const MOVED_TO: u64 = libc::FAN_MOVED_TO;
/// Something was renamed or moved: one event with both names (Linux 5.17 and later), besides `MOVED_FROM` and
/// `MOVED_TO`, so the two ends of a move can be told apart from a deletion and a creation.
pub const RENAME: u64 = libc::FAN_RENAME;
/// A file opened for writing was closed.
pub const CLOSE_WRITE: u64 = libc::FAN_CLOSE_WRITE;
/// Metadata such as times or permissions changed.
pub const ATTRIB: u64 = libc::FAN_ATTRIB;
/// Written to, or given another date of modification without one of access (`tar`): asked for of directories only, since
/// a file sends one for each write.
pub const MODIFY: u64 = libc::FAN_MODIFY;
/// The event is about a directory.
pub const ON_DIR: u64 = libc::FAN_ONDIR;
/// The kernel dropped events; the index must be rebuilt.
pub const OVERFLOW: u64 = libc::FAN_Q_OVERFLOW;

/// One change reported by the kernel: `name` in the directory identified by `dir_handle`.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Event {
    pub mask: u64,
    /// Identifies the file system the event came from.
    pub fsid: [u8; 8],
    /// An opaque handle for the directory, for `open_handle`. Empty for `OVERFLOW`.
    pub dir_handle: Vec<u8>,
    /// Entry name inside that directory; `.` when the event is about the directory itself. For `RENAME`, the new
    /// directory and name.
    pub name: Vec<u8>,
    /// For `RENAME`, the directory and name it had before; empty otherwise.
    pub old_dir_handle: Vec<u8>,
    pub old_name: Vec<u8>,
    /// The file or directory of that name itself, for `open_handle` (Linux 5.17 and later; empty before).
    pub handle: Vec<u8>,
}

fn cvt(ret: libc::c_int) -> io::Result<libc::c_int> {
    if ret < 0 { Err(io::Error::last_os_error()) } else { Ok(ret) }
}

/// A fanotify group that reports directory entry changes with names.
/// Needs `CAP_SYS_ADMIN`.
#[derive(Debug)]
pub struct Fanotify {
    file: File,
    /// Moves are asked for as one event as well.
    full: bool,
}

impl Fanotify {
    pub fn new() -> io::Result<Self> {
        let flags = libc::FAN_CLASS_NOTIF | libc::FAN_UNLIMITED_QUEUE | libc::FAN_CLOEXEC;
        let init = |report: libc::c_uint| {
            // SAFETY: fanotify_init takes two integers and returns a new descriptor or -1.
            cvt(unsafe { libc::fanotify_init(flags | report, (libc::O_RDONLY | libc::O_LARGEFILE) as u32) })
        };
        // A kernel older than 5.17 does not say which file a name was. For a test the service can be told to ask for as
        // little on a newer one (`tools/service-vm.sh`).
        let full = std::env::var_os("EVERYWHERE_OLD_EVENTS").is_none();
        let report = if full { libc::FAN_REPORT_DFID_NAME_TARGET } else { libc::FAN_REPORT_DFID_NAME };
        let fd = match init(report) {
            Err(e) if e.raw_os_error() == Some(libc::EINVAL) => init(libc::FAN_REPORT_DFID_NAME)?,
            other => other?,
        };
        // SAFETY: `fd` was just returned by the kernel and nothing else owns it.
        Ok(Self { file: File::from(unsafe { OwnedFd::from_raw_fd(fd) }), full })
    }

    /// Watches every directory entry change on the file system that `path` is on.
    pub fn watch_filesystem(&self, path: &Path) -> io::Result<()> {
        let c_path = CString::new(path.as_os_str().as_bytes()).map_err(|_| io::ErrorKind::InvalidInput)?;
        let mask = CREATE | DELETE | MOVED_FROM | MOVED_TO | CLOSE_WRITE | ATTRIB | ON_DIR;
        let mark_with = |more: libc::c_uint, mask: u64| {
            let flags = libc::FAN_MARK_ADD | libc::FAN_MARK_FILESYSTEM | more;
            // SAFETY: `c_path` is a valid NUL-terminated string that outlives the call, and the
            // descriptor is open for the lifetime of `self`.
            cvt(unsafe {
                libc::fanotify_mark(self.file.as_raw_fd(), flags, mask, libc::AT_FDCWD, c_path.as_ptr())
            })
        };
        let mark = |mask: u64| mark_with(0, mask);
        // A kernel older than 5.17 does not know `RENAME`: moves are then seen as their two halves only.
        match mark(if self.full { mask | RENAME } else { mask }) {
            Err(e) if e.raw_os_error() == Some(libc::EINVAL) => mark(mask)?,
            other => other?,
        };
        // Without `ON_DIR` this ignores it for all but directories. First, so that no file ever sends one; a kernel older
        // than 6.0 cannot tell them apart and is not asked.
        if self.full && mark_with(libc::FAN_MARK_IGNORE_SURV, MODIFY).is_ok() {
            mark(MODIFY | ON_DIR)?;
        }
        Ok(())
    }

    /// Blocks until events arrive and returns them.
    pub fn read_events(&mut self) -> io::Result<Vec<Event>> {
        let mut buf = vec![0u8; 256 * 1024];
        let n = self.file.read(&mut buf)?;
        Ok(parse_events(&buf[..n]))
    }
}

/// Decodes the kernel's event stream. Malformed input ends parsing; it cannot panic.
fn parse_events(mut buf: &[u8]) -> Vec<Event> {
    const METADATA_LEN: usize = 24;
    const INFO_FID: u8 = 1;
    const INFO_DFID_NAME: u8 = 2;
    const INFO_OLD_DFID_NAME: u8 = 10;
    const INFO_NEW_DFID_NAME: u8 = 12;
    let u16_at = |b: &[u8], i: usize| b.get(i..i + 2).map(|s| u16::from_ne_bytes([s[0], s[1]]));
    let u32_at = |b: &[u8], i: usize| b.get(i..i + 4).map(|s| u32::from_ne_bytes([s[0], s[1], s[2], s[3]]));
    let mut out = Vec::new();
    while let (Some(event_len), Some(metadata_len)) = (u32_at(buf, 0), u16_at(buf, 6)) {
        let (event_len, metadata_len) = (event_len as usize, usize::from(metadata_len));
        let Some(event) =
            buf.get(..event_len).filter(|_| metadata_len >= METADATA_LEN && metadata_len <= event_len)
        else {
            break;
        };
        let mut mask_bytes = [0u8; 8];
        mask_bytes.copy_from_slice(&event[8..16]);
        let mut found = Event {
            mask: u64::from_ne_bytes(mask_bytes),
            fsid: [0; 8],
            dir_handle: Vec::new(),
            name: Vec::new(),
            old_dir_handle: Vec::new(),
            old_name: Vec::new(),
            handle: Vec::new(),
        };
        // Information records follow the fixed part: type, padding, length, payload.
        let mut info = &event[metadata_len..];
        while let (Some(&kind), Some(len)) = (info.first(), u16_at(info, 2).map(usize::from)) {
            let Some(record) = info.get(..len).filter(|_| len >= 4) else { break };
            if matches!(kind, INFO_DFID_NAME | INFO_OLD_DFID_NAME | INFO_NEW_DFID_NAME) {
                // File system id, then a file handle (length, type, bytes), then the name.
                if let Some(handle_bytes) = u32_at(record, 12).map(|n| n as usize)
                    && let Some(handle) = record.get(12..20 + handle_bytes)
                {
                    found.fsid.copy_from_slice(&record[4..12]);
                    let name = &record[20 + handle_bytes..];
                    let name = name.split(|&c| c == 0).next().unwrap_or_default().to_vec();
                    if kind == INFO_OLD_DFID_NAME {
                        (found.old_dir_handle, found.old_name) = (handle.to_vec(), name);
                    } else {
                        (found.dir_handle, found.name) = (handle.to_vec(), name);
                    }
                }
            }
            if kind == INFO_FID
                && let Some(handle) = u32_at(record, 12).and_then(|n| record.get(12..20 + n as usize))
            {
                found.handle = handle.to_vec();
            }
            info = &info[len..];
        }
        out.push(found);
        buf = &buf[event_len..];
    }
    out
}

/// Opens the directory or file a handle from an `Event` refers to, for its path and metadata only, through any open
/// file on the same file system. Needs `CAP_DAC_READ_SEARCH`. Fails with `ESTALE` when it no longer exists.
pub fn open_handle(on_filesystem: &File, handle: &[u8]) -> io::Result<File> {
    if handle.len() < 8 {
        return Err(io::ErrorKind::InvalidInput.into());
    }
    // The kernel reads a `struct file_handle`, which must be aligned like its `u32` header.
    let mut aligned = vec![0u32; handle.len().div_ceil(4)];
    for (word, bytes) in aligned.iter_mut().zip(handle.chunks(4)) {
        let mut b = [0u8; 4];
        b[..bytes.len()].copy_from_slice(bytes);
        *word = u32::from_ne_bytes(b);
    }
    let declared = aligned[0] as usize;
    if declared != handle.len() - 8 {
        return Err(io::ErrorKind::InvalidInput.into());
    }
    // SAFETY: `aligned` holds a complete `file_handle` whose `handle_bytes` field matches the
    // bytes that follow it (checked above), it is suitably aligned, and it outlives the call.
    let fd = cvt(unsafe {
        libc::open_by_handle_at(
            on_filesystem.as_raw_fd(),
            aligned.as_mut_ptr().cast::<libc::file_handle>(),
            libc::O_PATH | libc::O_CLOEXEC,
        )
    })?;
    // SAFETY: `fd` was just returned by the kernel and nothing else owns it.
    Ok(File::from(unsafe { OwnedFd::from_raw_fd(fd) }))
}

/// Whether names in `folder` are found whatever their case (`chattr +F` on ext4 and F2FS). `folder` may be open for its
/// path only.
pub fn folds_names(folder: &File) -> io::Result<bool> {
    const FS_IOC_GETFLAGS: libc::Ioctl = libc::_IOR::<libc::c_long>(b'f' as u32, 1);
    const FS_CASEFOLD_FL: libc::c_int = 0x4000_0000;
    // SAFETY: the path is a NUL-terminated literal and the descriptor stays open for the call.
    let fd = cvt(unsafe {
        libc::openat(
            folder.as_raw_fd(),
            c".".as_ptr(),
            libc::O_RDONLY | libc::O_DIRECTORY | libc::O_NOFOLLOW | libc::O_NONBLOCK | libc::O_CLOEXEC,
        )
    })?;
    // SAFETY: `fd` was just returned by the kernel and nothing else owns it.
    let fd = unsafe { OwnedFd::from_raw_fd(fd) };
    let mut flags: libc::c_int = 0;
    // SAFETY: this ioctl writes one `int` (whatever its number says) to the pointer, which is valid for it.
    cvt(unsafe { libc::ioctl(fd.as_raw_fd(), FS_IOC_GETFLAGS, &mut flags) })?;
    Ok(flags & FS_CASEFOLD_FL != 0)
}

/// The path an open file currently has, as the kernel reports it. It reports none of 4096 bytes or more: `ENAMETOOLONG`.
pub fn path_of(file: &File) -> io::Result<PathBuf> {
    std::fs::read_link(format!("/proc/self/fd/{}", file.as_raw_fd()))
}

/// `path_of` for a folder, whose path may be of any length: the kernel tells that of a folder above it, and the names below
/// that one are looked up in the folders they are in. At most `entries` of those are read, and counted down; when they do
/// not suffice, the path would be longer than `longest` or another file system begins on the way, the error is
/// `ENAMETOOLONG`.
pub fn path_of_folder(folder: &File, longest: usize, entries: &mut usize) -> io::Result<PathBuf> {
    use std::os::unix::ffi::OsStringExt;
    use std::os::unix::fs::{DirEntryExt, MetadataExt};
    let too_long = || io::Error::from_raw_os_error(libc::ENAMETOOLONG);
    let mut names: Vec<OsString> = Vec::new();
    let mut length = 0;
    let mut above: Option<File> = None;
    loop {
        let at = above.as_ref().unwrap_or(folder);
        match path_of(at) {
            Ok(path) => {
                let mut path = path.into_os_string().into_vec();
                for name in names.iter().rev() {
                    path.push(b'/');
                    path.extend_from_slice(name.as_bytes());
                }
                return if path.len() > longest {
                    Err(too_long())
                } else {
                    Ok(OsString::from_vec(path).into())
                };
            }
            Err(error) if error.raw_os_error() == Some(libc::ENAMETOOLONG) => {}
            Err(error) => return Err(error),
        }
        let this = at.metadata()?;
        let parent = open_at(Some(at), OsStr::new(".."), libc::O_PATH | libc::O_DIRECTORY | libc::O_CLOEXEC)?;
        // Something is mounted there, or a btrfs subvolume begins: the listing has another number for it, and asking about
        // each entry could wait for a server.
        if parent.metadata()?.dev() != this.dev() {
            return Err(too_long());
        }
        let mut name = None;
        for entry in std::fs::read_dir(format!("/proc/self/fd/{}", parent.as_raw_fd()))? {
            *entries = entries.checked_sub(1).ok_or_else(too_long)?;
            let entry = entry?;
            if entry.ino() == this.ino() {
                name = Some(entry.file_name());
                break;
            }
        }
        let name = name.ok_or(io::ErrorKind::NotFound)?;
        length += name.len() + 1;
        if length > longest {
            return Err(too_long());
        }
        names.push(name);
        above = Some(parent);
    }
}

/// The kind of the file system the folder `path` is on, as `statfs` numbers them, and its size in bytes. No part of the path
/// may be a symbolic link.
pub fn filesystem_kind(path: &Path) -> io::Result<(u32, u64)> {
    let folder =
        open_without_links(path, libc::O_PATH | libc::O_DIRECTORY | libc::O_NOFOLLOW | libc::O_CLOEXEC)?;
    let mut st = std::mem::MaybeUninit::<libc::statfs>::zeroed();
    // SAFETY: fstatfs fills the `statfs` it is given; `st` is valid for writes and the
    // descriptor stays open for the call.
    cvt(unsafe { libc::fstatfs(folder.as_raw_fd(), st.as_mut_ptr()) })?;
    // SAFETY: fstatfs succeeded, so the struct is initialized.
    let st = unsafe { st.assume_init() };
    Ok((st.f_type as u32, st.f_blocks.saturating_mul(st.f_bsize as u64)))
}

/// About how many files the file system the folder `path` is on has: what it says itself, or, where it counts none (btrfs,
/// FAT), one for each 64 KB in use. No part of the path may be a symbolic link.
pub fn files_in_use(path: &Path) -> io::Result<u64> {
    let folder =
        open_without_links(path, libc::O_PATH | libc::O_DIRECTORY | libc::O_NOFOLLOW | libc::O_CLOEXEC)?;
    let mut st = std::mem::MaybeUninit::<libc::statfs>::zeroed();
    // SAFETY: fstatfs fills the `statfs` it is given; `st` is valid for writes and the
    // descriptor stays open for the call.
    cvt(unsafe { libc::fstatfs(folder.as_raw_fd(), st.as_mut_ptr()) })?;
    // SAFETY: fstatfs succeeded, so the struct is initialized.
    let st = unsafe { st.assume_init() };
    Ok(match st.f_files {
        0 => st.f_blocks.saturating_sub(st.f_bfree).saturating_mul(st.f_bsize as u64) >> 16,
        all => all.saturating_sub(st.f_ffree),
    })
}

/// How many blocks and how many more files the file system the folder `path` is on has room for. No part of the path may be a
/// symbolic link.
pub fn room_left(path: &Path) -> io::Result<(u64, u64)> {
    let folder =
        open_without_links(path, libc::O_PATH | libc::O_DIRECTORY | libc::O_NOFOLLOW | libc::O_CLOEXEC)?;
    let mut st = std::mem::MaybeUninit::<libc::statfs>::zeroed();
    // SAFETY: fstatfs fills the `statfs` it is given; `st` is valid for writes and the
    // descriptor stays open for the call.
    cvt(unsafe { libc::fstatfs(folder.as_raw_fd(), st.as_mut_ptr()) })?;
    // SAFETY: fstatfs succeeded, so the struct is initialized.
    let st = unsafe { st.assume_init() };
    Ok((st.f_bfree, st.f_ffree))
}

/// The id of the file system `file` is on, in the form fanotify events carry it.
pub fn filesystem_id(file: &File) -> io::Result<[u8; 8]> {
    let mut st = std::mem::MaybeUninit::<libc::statfs>::zeroed();
    // SAFETY: fstatfs fills the `statfs` it is given; `st` is valid for writes and the
    // descriptor stays open for the call.
    cvt(unsafe { libc::fstatfs(file.as_raw_fd(), st.as_mut_ptr()) })?;
    // SAFETY: fstatfs succeeded, so the struct is initialized.
    let st = unsafe { st.assume_init() };
    let mut id = [0u8; 8];
    // SAFETY: `fsid_t` is two C ints (8 bytes) with no padding; copying its bytes is sound
    // and `id` has room for exactly that many.
    unsafe { std::ptr::copy_nonoverlapping((&raw const st.f_fsid).cast::<u8>(), id.as_mut_ptr(), 8) };
    Ok(id)
}

/// The number of the mount `path` is on, which the kernel gives to no other until it is started again; `None` where it
/// has none to give (before 6.8). Asks no server and mounts nothing.
pub fn mount_number(path: &Path) -> Option<u64> {
    use std::os::unix::ffi::OsStrExt;
    let c_path = std::ffi::CString::new(path.as_os_str().as_bytes()).ok()?;
    let flags = libc::AT_NO_AUTOMOUNT | libc::AT_STATX_DONT_SYNC | libc::AT_SYMLINK_NOFOLLOW;
    let mut st = std::mem::MaybeUninit::<libc::statx>::zeroed();
    // SAFETY: the path is NUL-terminated and lives through the call, and `st` is valid for writes of a `statx`.
    let done = unsafe {
        libc::statx(libc::AT_FDCWD, c_path.as_ptr(), flags, libc::STATX_MNT_ID_UNIQUE, st.as_mut_ptr())
    };
    // SAFETY: every byte was set to zero, which is a valid `statx`, before the kernel filled it.
    let st = unsafe { st.assume_init() };
    (done == 0 && st.stx_mask & libc::STATX_MNT_ID_UNIQUE != 0).then_some(st.stx_mnt_id)
}

/// Commits everything pending on the file system that `file` is on.
pub fn sync_filesystem(file: &File) -> io::Result<()> {
    // SAFETY: syncfs takes an open descriptor, which `file` keeps valid for the call.
    cvt(unsafe { libc::syncfs(file.as_raw_fd()) })?;
    Ok(())
}

/// Whether the program at the other end of the connection has closed it or ended.
pub fn hung_up(stream: &std::os::unix::net::UnixStream) -> bool {
    let mut poll = libc::pollfd { fd: stream.as_raw_fd(), events: 0, revents: 0 };
    // SAFETY: `poll` is one valid `pollfd`, and with a timeout of 0 the call returns at once.
    let ready = unsafe { libc::poll(&raw mut poll, 1, 0) };
    ready > 0 && poll.revents & (libc::POLLHUP | libc::POLLERR) != 0
}

/// The user id and group ids (primary first, then supplementary) of the process at
/// the other end of a Unix socket, as recorded by the kernel when it connected.
pub fn peer_credentials(stream: &std::os::unix::net::UnixStream) -> io::Result<(u32, Vec<u32>)> {
    let fd = stream.as_raw_fd();
    let mut cred = libc::ucred { pid: 0, uid: 0, gid: 0 };
    let mut len = size_of::<libc::ucred>() as libc::socklen_t;
    // SAFETY: `cred` is a valid `ucred` and `len` holds its size; the kernel writes at most
    // that many bytes.
    cvt(unsafe {
        libc::getsockopt(fd, libc::SOL_SOCKET, libc::SO_PEERCRED, (&raw mut cred).cast(), &raw mut len)
    })?;
    if len as usize != size_of::<libc::ucred>() {
        return Err(io::Error::other("unexpected credential size"));
    }
    let mut gids = vec![cred.gid];
    let mut extra: Vec<libc::gid_t> = vec![0; 64];
    loop {
        let mut bytes = (extra.len() * size_of::<libc::gid_t>()) as libc::socklen_t;
        // SAFETY: `extra` has room for `bytes` bytes of group ids, and `bytes` says so.
        let ret = unsafe {
            libc::getsockopt(
                fd,
                libc::SOL_SOCKET,
                libc::SO_PEERGROUPS,
                extra.as_mut_ptr().cast(),
                &raw mut bytes,
            )
        };
        let count = bytes as usize / size_of::<libc::gid_t>();
        if ret == 0 {
            gids.extend(extra[..count.min(extra.len())].iter().filter(|g| **g != cred.gid));
            return Ok((cred.uid, gids));
        }
        let err = io::Error::last_os_error();
        // ERANGE: the list is longer than the buffer, and `bytes` now says how long.
        if err.raw_os_error() != Some(libc::ERANGE) || count <= extra.len() || count > 65536 {
            return Err(err);
        }
        extra = vec![0; count];
    }
}

/// Moves this process into its own mount namespace, in which mounts made by the rest
/// of the system still appear but mounts made here stay private. Needs `CAP_SYS_ADMIN`.
pub fn enter_private_mounts() -> io::Result<()> {
    // SAFETY: unshare takes a flag and affects only the calling process.
    cvt(unsafe { libc::unshare(libc::CLONE_NEWNS) })?;
    // SAFETY: all pointers are valid NUL-terminated strings or null, as mount(2) allows
    // when only changing propagation.
    cvt(unsafe {
        libc::mount(
            std::ptr::null(),
            c"/".as_ptr(),
            std::ptr::null(),
            libc::MS_REC | libc::MS_SLAVE,
            std::ptr::null(),
        )
    })?;
    Ok(())
}

/// Mounts `device` read-only at `target`. `options` is the file system's option string.
pub fn mount_read_only(device: &Path, target: &Path, fstype: &str, options: &str) -> io::Result<()> {
    let c = |b: &[u8]| CString::new(b).map_err(|_| io::Error::from(io::ErrorKind::InvalidInput));
    let (device, target) = (c(device.as_os_str().as_bytes())?, c(target.as_os_str().as_bytes())?);
    let (fstype, options) = (c(fstype.as_bytes())?, c(options.as_bytes())?);
    // SAFETY: every argument is a valid NUL-terminated string that outlives the call.
    cvt(unsafe {
        libc::mount(
            device.as_ptr(),
            target.as_ptr(),
            fstype.as_ptr(),
            libc::MS_RDONLY,
            options.as_ptr().cast(),
        )
    })?;
    Ok(())
}

/// The capability that lets a process read and search any file or directory.
pub const CAP_DAC_READ_SEARCH: u32 = 2;

/// Gives up root for good: switches to `uid`/`gid` with no extra groups, keeps only the
/// capabilities in `keep`, and forbids regaining anything through exec.
///
/// Must be called while the process has a single thread: the capability change applies
/// to the calling thread only. Fails without changing anything if other threads exist.
pub fn drop_privileges(uid: u32, gid: u32, keep: &[u32]) -> io::Result<()> {
    become_account(uid, gid, &[], keep)
}

/// The same, with the groups the account is in besides its own.
pub fn become_account(uid: u32, gid: u32, groups: &[u32], keep: &[u32]) -> io::Result<()> {
    if std::fs::read_dir("/proc/self/task")?.count() != 1 {
        return Err(io::Error::other("privileges must be dropped before any thread starts"));
    }
    #[repr(C)]
    struct CapHeader {
        version: u32,
        pid: libc::c_int,
    }
    #[repr(C)]
    #[derive(Clone, Copy)]
    struct CapData {
        effective: u32,
        permitted: u32,
        inheritable: u32,
    }
    const CAPABILITY_VERSION_3: u32 = 0x2008_0522;
    let mask = keep.iter().fold(0u64, |m, &c| m | 1 << (c & 63));
    let (low, high) = (mask as u32, (mask >> 32) as u32);
    let header = CapHeader { version: CAPABILITY_VERSION_3, pid: 0 };
    let data = [
        CapData { effective: low, permitted: low, inheritable: 0 },
        CapData { effective: high, permitted: high, inheritable: 0 },
    ];
    // SAFETY: each call takes plain integers or pointers to live, correctly laid out values:
    // `header` and `data` match the kernel's version 3 capability structures, and `groups` is valid for its length.
    unsafe {
        // Keep permitted capabilities across the change of user, then narrow them.
        cvt(libc::prctl(libc::PR_SET_KEEPCAPS, 1, 0, 0, 0))?;
        cvt(libc::setgroups(groups.len(), groups.as_ptr()))?;
        cvt(libc::setgid(gid))?;
        cvt(libc::setuid(uid))?;
        cvt(libc::syscall(libc::SYS_capset, &raw const header, data.as_ptr()) as libc::c_int)?;
        cvt(libc::prctl(libc::PR_SET_KEEPCAPS, 0, 0, 0, 0))?;
        cvt(libc::prctl(libc::PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0))?;
        // Check rather than trust: the ids must have changed and root must be out of reach.
        if libc::getuid() != uid || libc::geteuid() != uid || libc::getgid() != gid || libc::setuid(0) == 0 {
            return Err(io::Error::other("privileges were not dropped"));
        }
    }
    Ok(())
}

/// Makes a copy of this process: `None` in the copy, its process id in the original. The copy is killed when the
/// original ends. Fails if this process has other threads, whose locks the copy would find held for good.
pub fn fork() -> io::Result<Option<u32>> {
    if std::fs::read_dir("/proc/self/task")?.count() != 1 {
        return Err(io::Error::other("a process with several threads cannot be copied"));
    }
    // SAFETY: getpid has no preconditions.
    let original = unsafe { libc::getpid() };
    // SAFETY: with one thread, the copy is as able to run any code as the original.
    match cvt(unsafe { libc::fork() })? {
        0 => {
            // SAFETY: both take plain integers. The original may have ended before the first took effect.
            unsafe {
                cvt(libc::prctl(libc::PR_SET_PDEATHSIG, libc::SIGKILL))?;
                if libc::getppid() != original {
                    std::process::exit(1);
                }
            }
            Ok(None)
        }
        pid => Ok(Some(pid as u32)),
    }
}

/// Kills a child process of this one (`fork`) that was not reaped yet.
pub fn kill_child(pid: u32) -> io::Result<()> {
    // SAFETY: kill takes plain integers.
    cvt(unsafe { libc::kill(pid as libc::pid_t, libc::SIGKILL) }).map(drop)
}

/// Whether a child process has ended; it is reaped then, and its id means nothing any more.
pub fn child_ended(pid: u32) -> io::Result<bool> {
    // SAFETY: waitpid takes plain integers and accepts a null status pointer.
    cvt(unsafe { libc::waitpid(pid as libc::pid_t, std::ptr::null_mut(), libc::WNOHANG) })
        .map(|found| found != 0)
}

fn termination_set() -> libc::sigset_t {
    let mut set = std::mem::MaybeUninit::<libc::sigset_t>::zeroed();
    // SAFETY: `set` is valid for writes; sigemptyset and sigaddset initialize and modify it.
    unsafe {
        libc::sigemptyset(set.as_mut_ptr());
        libc::sigaddset(set.as_mut_ptr(), libc::SIGTERM);
        libc::sigaddset(set.as_mut_ptr(), libc::SIGINT);
        set.assume_init()
    }
}

/// Stops SIGTERM and SIGINT from killing the process, for this thread and every thread
/// it starts later. Call it before starting threads, then collect the signals with
/// `wait_for_termination` on one of them.
pub fn block_termination_signals() -> io::Result<()> {
    let set = termination_set();
    // SAFETY: `set` is an initialized signal set; the old-mask pointer may be null.
    match unsafe { libc::pthread_sigmask(libc::SIG_BLOCK, &raw const set, std::ptr::null_mut()) } {
        0 => Ok(()),
        e => Err(io::Error::from_raw_os_error(e)),
    }
}

/// Waits until SIGTERM or SIGINT arrives. The signals must have been blocked in every
/// thread with `block_termination_signals`, or another thread may take them first.
pub fn wait_for_termination() -> io::Result<()> {
    let set = termination_set();
    let mut signal: libc::c_int = 0;
    // SAFETY: `set` is an initialized signal set and `signal` is valid for writes.
    match unsafe { libc::sigwait(&raw const set, &raw mut signal) } {
        0 => Ok(()),
        e => Err(io::Error::from_raw_os_error(e)),
    }
}

/// The kernel's own time zone, in minutes west of UTC. It is not the user's: it is zero unless something set it, and
/// FAT mounts read their local times with it. The C library no longer passes it on.
pub fn kernel_minutes_west() -> io::Result<i32> {
    let mut zone = [0i32; 2];
    // SAFETY: gettimeofday accepts a null time and writes a `struct timezone`, two ints, to its second argument.
    let ret = unsafe {
        libc::syscall(libc::SYS_gettimeofday, std::ptr::null_mut::<libc::timeval>(), zone.as_mut_ptr())
    };
    cvt(ret as libc::c_int)?;
    Ok(zone[0])
}

/// Has `local_utc_offset` go by the time zone the computer has now, which can be changed while a program runs. Returns what
/// tells one from another: device, number and date of the zone's file. Costs a look at that file.
pub fn follow_time_zone() -> Option<(u64, u64, i64)> {
    use std::os::unix::fs::MetadataExt;
    unsafe extern "C" {
        fn tzset();
    }
    let md = std::fs::metadata("/etc/localtime").ok();
    // SAFETY: tzset takes nothing and locks what it changes; nothing in this workspace changes the environment while
    // other threads run.
    unsafe { tzset() };
    md.map(|md| (md.dev(), md.ino(), md.mtime()))
}

/// Seconds east of UTC in the local time zone at `unix` (seconds since 1970), including
/// daylight saving. Zero if the time zone cannot be determined.
pub fn local_utc_offset(unix: i64) -> i32 {
    let t: libc::time_t = unix as libc::time_t;
    let mut tm = std::mem::MaybeUninit::<libc::tm>::zeroed();
    // SAFETY: localtime_r reads `t` and fills the `tm` it is given, which is valid for writes,
    // and returns null when it fails, in which case `tm` is unused. It reads the time zone from
    // the environment on first use.
    // The program's own zone is looked at again by `follow_time_zone` only.
    unsafe {
        if libc::localtime_r(&t, tm.as_mut_ptr()).is_null() {
            return 0;
        }
        tm.assume_init().tm_gmtoff as i32
    }
}

/// The bytes the program has allocated and not freed; `None` where the C library has no way to say.
pub fn allocated_bytes() -> Option<usize> {
    #[cfg(target_env = "gnu")]
    {
        // SAFETY: mallinfo2 takes nothing and returns a plain struct; it locks each arena while reading it.
        let info = unsafe { libc::mallinfo2() };
        Some(info.uordblks + info.hblkhd)
    }
    #[cfg(not(target_env = "gnu"))]
    None
}

/// The memory this process holds right now.
pub fn resident_bytes() -> Option<usize> {
    let pages: usize = std::fs::read_to_string("/proc/self/statm").ok()?.split(' ').nth(1)?.parse().ok()?;
    // SAFETY: sysconf has no preconditions; the page size is always known.
    let page = unsafe { libc::sysconf(libc::_SC_PAGESIZE) };
    Some(pages * usize::try_from(page).ok()?)
}

/// Has the allocator take every block of `bytes` or more from the system on its own and give it back when it is freed.
/// Left alone, it raises that size (up to 32 MB) whenever such a block is freed, and from then on keeps the space of
/// lists and arrays that size for itself, in every thread's own heap. Call it once, before other threads start.
pub fn return_large_blocks(bytes: i32) {
    #[cfg(target_env = "gnu")]
    // SAFETY: mallopt only sets a number the allocator reads; a value it refuses changes nothing.
    unsafe {
        libc::mallopt(libc::M_MMAP_THRESHOLD, bytes);
    }
    #[cfg(not(target_env = "gnu"))]
    let _ = bytes;
}

/// Gives freed memory the allocator keeps back to the system. For after something large was replaced: it walks every
/// arena, so it is not for the middle of a search.
pub fn release_freed_memory() {
    #[cfg(target_env = "gnu")]
    // SAFETY: malloc_trim only returns pages no allocation lies in, and locks each arena while it works.
    unsafe {
        libc::malloc_trim(0);
    }
}

/// Has the disks serve this thread only while no other program wants them (where the scheduler of a disk knows that), for
/// what is read in the background.
pub fn read_when_idle() -> io::Result<()> {
    // From linux/ioprio.h; the libc crate has none of them.
    const IOPRIO_WHO_PROCESS: libc::c_int = 1;
    const IOPRIO_CLASS_IDLE: libc::c_int = 3;
    const IOPRIO_CLASS_SHIFT: libc::c_int = 13;
    // SAFETY: the call takes three numbers; 0 is the calling thread.
    let set = unsafe {
        libc::syscall(
            libc::SYS_ioprio_set,
            IOPRIO_WHO_PROCESS,
            0 as libc::c_int,
            IOPRIO_CLASS_IDLE << IOPRIO_CLASS_SHIFT,
        )
    };
    if set == 0 { Ok(()) } else { Err(io::Error::last_os_error()) }
}

/// Whether this process is running as root.
pub fn is_root() -> bool {
    // SAFETY: geteuid has no preconditions.
    unsafe { libc::geteuid() == 0 }
}

/// Opens a regular file for reading without ever blocking or following a symbolic link, in the last part of the path or
/// in any folder on the way (`openat2` with `RESOLVE_NO_SYMLINKS`): the service reads with rights no account has, and a
/// folder an account turned into a link to somebody else's after the file was indexed must not make it open that
/// file instead. A named pipe or device with a media extension must not hang the caller. Anything but a regular file is
/// an error. A kernel without `openat2` (before 5.6) gets the last part checked only.
pub fn open_regular_file(path: &Path) -> io::Result<File> {
    use std::os::unix::fs::OpenOptionsExt;
    let flags = libc::O_RDONLY | libc::O_NONBLOCK | libc::O_NOFOLLOW | libc::O_NOCTTY | libc::O_CLOEXEC;
    let file = match open_without_links(path, flags) {
        Ok(file) => file,
        Err(error) if matches!(error.raw_os_error(), Some(libc::ENOSYS | libc::EPERM)) => {
            std::fs::OpenOptions::new()
                .read(true)
                .custom_flags(libc::O_NONBLOCK | libc::O_NOFOLLOW | libc::O_NOCTTY | libc::O_CLOEXEC)
                .open(path)?
        }
        Err(error) => return Err(error),
    };
    if file.metadata()?.is_file() { Ok(file) } else { Err(io::Error::other("not a regular file")) }
}

/// The same for a regular file or a folder.
pub fn open_file_or_folder(path: &Path) -> io::Result<File> {
    let flags = libc::O_RDONLY | libc::O_NONBLOCK | libc::O_NOFOLLOW | libc::O_NOCTTY | libc::O_CLOEXEC;
    let file = open_without_links(path, flags)?;
    let kind = file.metadata()?.file_type();
    if kind.is_file() || kind.is_dir() { Ok(file) } else { Err(io::Error::other("not a file or folder")) }
}

/// Size, times and the rest of `path`, which may itself be a symbolic link but not lead through one: the same rule, and
/// for the same reason, as `open_regular_file`. Nothing is opened for reading.
pub fn metadata_without_links(path: &Path) -> io::Result<std::fs::Metadata> {
    match open_without_links(path, libc::O_PATH | libc::O_NOFOLLOW | libc::O_CLOEXEC) {
        Ok(file) => file.metadata(),
        Err(error) if matches!(error.raw_os_error(), Some(libc::ENOSYS | libc::EPERM)) => {
            std::fs::symlink_metadata(path)
        }
        Err(error) => Err(error),
    }
}

/// Lists the folder at `path`, which neither is a symbolic link nor leads through one: the same rule, and for the same
/// reason, as `open_regular_file`. One that does is `NotFound`: the folder that was meant is not there any more.
pub fn read_folder(path: &Path) -> io::Result<std::fs::ReadDir> {
    match open_without_links(path, libc::O_PATH | libc::O_DIRECTORY | libc::O_NOFOLLOW | libc::O_CLOEXEC) {
        // The folder held open, not the path again.
        Ok(folder) => std::fs::read_dir(format!("/proc/self/fd/{}", folder.as_raw_fd())),
        Err(error) => match error.raw_os_error() {
            Some(libc::ENOSYS | libc::EPERM) => std::fs::read_dir(path),
            Some(libc::ELOOP | libc::ENOTDIR) => Err(io::ErrorKind::NotFound.into()),
            _ => Err(error),
        },
    }
}

/// Goes down the folders above `path` from the top, shows each to `each`, and returns the last. Every one is looked up in
/// the one before, which is held open, so what is learned of them is of one way down, whatever is renamed meanwhile. A
/// symbolic link among them is an error. The folders are not opened for reading (`O_PATH`).
pub fn folders_above(path: &Path, mut each: impl FnMut(&File) -> io::Result<()>) -> io::Result<File> {
    use std::path::Component;
    let folder = libc::O_PATH | libc::O_DIRECTORY | libc::O_NOFOLLOW | libc::O_CLOEXEC;
    let above = path.parent().ok_or_else(|| io::Error::other("nothing is above it"))?;
    let mut parts = above.components();
    if parts.next() != Some(Component::RootDir) {
        return Err(io::Error::other("not a full path"));
    }
    let mut at = open_at(None, OsStr::new("/"), folder)?;
    each(&at)?;
    for part in parts {
        let Component::Normal(name) = part else { return Err(io::Error::other("not a plain path")) };
        at = open_at(Some(&at), name, folder)?;
        each(&at)?;
    }
    Ok(at)
}

/// `open_regular_file` for the file `name` in a folder held open (`folders_above`).
pub fn open_regular_file_in(folder: &File, name: &OsStr) -> io::Result<File> {
    if name.as_bytes().contains(&b'/') {
        return Err(io::Error::other("not a name"));
    }
    let flags = libc::O_RDONLY | libc::O_NONBLOCK | libc::O_NOFOLLOW | libc::O_NOCTTY | libc::O_CLOEXEC;
    let file = open_at(Some(folder), name, flags)?;
    if file.metadata()?.is_file() { Ok(file) } else { Err(io::Error::other("not a regular file")) }
}

fn open_at(folder: Option<&File>, name: &OsStr, flags: libc::c_int) -> io::Result<File> {
    let c_name = CString::new(name.as_bytes()).map_err(|_| io::Error::other("name has a NUL"))?;
    let at = folder.map_or(libc::AT_FDCWD, |folder| folder.as_raw_fd());
    // SAFETY: `c_name` is NUL-terminated and alive through the call, and `at` is open or the working folder.
    let fd = unsafe { libc::openat(at, c_name.as_ptr(), flags) };
    if fd < 0 {
        return Err(io::Error::last_os_error());
    }
    // SAFETY: the kernel just returned this descriptor and nothing else owns it.
    Ok(unsafe { File::from_raw_fd(fd) })
}

/// The extended attribute `name` of a folder held by `folders_above`, which has no descriptor `read_file_xattr` could use.
pub fn read_folder_xattr(folder: &File, name: &str) -> io::Result<Option<Vec<u8>>> {
    read_xattr(Path::new(&format!("/proc/self/fd/{}/.", folder.as_raw_fd())), name)
}

/// Opens `path` with `flags`, refusing a symbolic link in any folder on the way.
fn open_without_links(path: &Path, flags: libc::c_int) -> io::Result<File> {
    // The kernel takes no path of 4096 bytes or more; a longer one is gone down in pieces, each from the folder before.
    const PIECE: usize = 4000;
    let mut rest = path.as_os_str().as_bytes();
    let mut folder: Option<File> = None;
    while rest.len() > PIECE {
        let Some(cut) = rest[..PIECE].iter().rposition(|&c| c == b'/').filter(|&cut| cut > 0) else {
            return Err(io::Error::from_raw_os_error(libc::ENAMETOOLONG));
        };
        let down = libc::O_PATH | libc::O_DIRECTORY | libc::O_NOFOLLOW | libc::O_CLOEXEC;
        folder = Some(open_piece(folder.as_ref(), &rest[..cut], down)?);
        rest = &rest[cut + 1..];
    }
    open_piece(folder.as_ref(), rest, flags)
}

fn open_piece(folder: Option<&File>, path: &[u8], flags: libc::c_int) -> io::Result<File> {
    let c_path = CString::new(path).map_err(|_| io::Error::other("path has a NUL"))?;
    // `struct open_how` is three u64: flags, mode, resolve (libc's copy cannot be built outside the crate).
    let how: [u64; 3] = [flags as u64, 0, libc::RESOLVE_NO_SYMLINKS];
    // SAFETY: `c_path` is NUL-terminated and `how` has the layout and size of `open_how`, both alive through the call.
    let fd = unsafe {
        libc::syscall(
            libc::SYS_openat2,
            folder.map_or(libc::AT_FDCWD, |folder| folder.as_raw_fd()),
            c_path.as_ptr(),
            how.as_ptr(),
            std::mem::size_of_val(&how),
        )
    };
    if fd < 0 {
        return Err(io::Error::last_os_error());
    }
    // SAFETY: the kernel just returned this descriptor and nothing else owns it.
    Ok(unsafe { File::from_raw_fd(fd as i32) })
}

/// The names of the extended attributes of `path` (itself, not what a symbolic link points to), each ended by a NUL. The
/// file is not opened, so this is quick enough to ask of every one; `buf` is room to be used again for the next.
pub fn list_xattrs<'a>(path: &Path, buf: &'a mut Vec<u8>) -> io::Result<&'a [u8]> {
    let c_path = CString::new(path.as_os_str().as_bytes()).map_err(|_| io::Error::other("path has a NUL"))?;
    // The kernel's own limit for the list.
    buf.resize(64 << 10, 0);
    // SAFETY: `c_path` is NUL-terminated and alive through the call; `buf` is valid for `buf.len()` bytes.
    let n = unsafe { libc::llistxattr(c_path.as_ptr(), buf.as_mut_ptr().cast(), buf.len()) };
    if n < 0 { Err(io::Error::last_os_error()) } else { Ok(&buf[..n as usize]) }
}

/// Holds the folder at `path` open to look things up in, not to read it. No part of the path may be a symbolic link.
pub fn open_folder(path: &Path) -> io::Result<File> {
    open_without_links(path, libc::O_PATH | libc::O_DIRECTORY | libc::O_NOFOLLOW | libc::O_CLOEXEC)
}

/// `read_xattr` for the entry `entry` of a folder held open.
pub fn read_xattr_in(folder: &File, entry: &OsStr, name: &str) -> io::Result<Option<Vec<u8>>> {
    read_xattr(&Path::new(&format!("/proc/self/fd/{}", folder.as_raw_fd())).join(entry), name)
}

/// The extended attribute `name` of `path`, itself and not what a symbolic link points to; `None` when it has none
/// (or the file system has no such attributes). At most 64 KiB.
pub fn read_xattr(path: &Path, name: &str) -> io::Result<Option<Vec<u8>>> {
    // The kernel takes no longer path: it is asked by the folder, held open meanwhile.
    if path.as_os_str().len() >= 4096
        && let (Some(folder), Some(name_there)) = (path.parent(), path.file_name())
    {
        return read_xattr_in(&open_folder(folder)?, name_there, name);
    }
    let c_path = std::ffi::CString::new(path.as_os_str().as_bytes())
        .map_err(|_| io::Error::other("path has a NUL"))?;
    let c_name = std::ffi::CString::new(name).map_err(|_| io::Error::other("name has a NUL"))?;
    let mut buf = vec![0u8; 4096];
    loop {
        // SAFETY: both strings are NUL-terminated and live through the call; `buf` is valid for `buf.len()` bytes.
        let n =
            unsafe { libc::lgetxattr(c_path.as_ptr(), c_name.as_ptr(), buf.as_mut_ptr().cast(), buf.len()) };
        if n >= 0 {
            buf.truncate(n as usize);
            return Ok(Some(buf));
        }
        let e = io::Error::last_os_error();
        match e.raw_os_error() {
            Some(libc::ENODATA | libc::ENOTSUP) => return Ok(None),
            Some(libc::ERANGE) if buf.len() < 64 << 10 => buf = vec![0u8; buf.len() * 4],
            _ => return Err(e),
        }
    }
}

/// The same of an open file, whatever its path leads to by now.
pub fn read_file_xattr(file: &File, name: &str) -> io::Result<Option<Vec<u8>>> {
    use std::os::fd::AsRawFd;
    let c_name = std::ffi::CString::new(name).map_err(|_| io::Error::other("name has a NUL"))?;
    let mut buf = vec![0u8; 64 << 10];
    // SAFETY: the descriptor is open for the length of the call, the name is NUL-terminated, and `buf` is valid for
    // `buf.len()` bytes.
    let n = unsafe { libc::fgetxattr(file.as_raw_fd(), c_name.as_ptr(), buf.as_mut_ptr().cast(), buf.len()) };
    if n >= 0 {
        buf.truncate(n as usize);
        return Ok(Some(buf));
    }
    let e = io::Error::last_os_error();
    if matches!(e.raw_os_error(), Some(libc::ENODATA | libc::ENOTSUP)) { Ok(None) } else { Err(e) }
}

/// The file system label of the volume holding `path`, as `FS_IOC_GETFSLABEL` reports it. `None` when
/// the file system has no label, does not know the call, or the path cannot be opened for reading.
pub fn filesystem_label(path: &Path) -> Option<String> {
    // FSLABEL_MAX is 256 bytes, terminator included. The request is _IOR(0x94, 49, char[256]).
    const FS_IOC_GETFSLABEL: libc::c_ulong = 0x8100_9431;
    let c = CString::new(path.as_os_str().as_bytes()).ok()?;
    // SAFETY: `c` is NUL-terminated and open returns either a new descriptor or -1.
    let fd = unsafe { libc::open(c.as_ptr(), libc::O_RDONLY | libc::O_DIRECTORY | libc::O_CLOEXEC) };
    if fd < 0 {
        return None;
    }
    let mut buf = [0u8; 256];
    // SAFETY: the descriptor is open, and the request reads at most the buffer's 256 bytes, the size
    // the request was built with.
    let ret = unsafe { libc::ioctl(fd, FS_IOC_GETFSLABEL, buf.as_mut_ptr()) };
    // SAFETY: `fd` came from open above and nothing else holds it.
    unsafe { libc::close(fd) };
    if ret < 0 {
        return None;
    }
    let end = buf.iter().position(|&b| b == 0).unwrap_or(buf.len());
    let label = String::from_utf8_lossy(&buf[..end]).into_owned();
    (!label.is_empty()).then_some(label)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_thread_that_reads_when_idle_does_so_alone() {
        let class = || {
            // SAFETY: the call takes two numbers; 1 and 0 are this thread.
            unsafe { libc::syscall(libc::SYS_ioprio_get, 1 as libc::c_int, 0 as libc::c_int) >> 13 }
        };
        let before = class();
        let inside = std::thread::spawn(move || {
            read_when_idle().unwrap();
            class()
        });
        assert_eq!((inside.join().unwrap(), class()), (3, before));
    }

    #[test]
    fn folders_deeper_than_the_kernel_takes_a_path_for() {
        let top = std::env::temp_dir().join(format!("everywhere-deep-{}", std::process::id()));
        std::fs::create_dir(&top).unwrap();
        let mut path = top.clone();
        let mut folder = open_at(None, top.as_os_str(), libc::O_PATH | libc::O_DIRECTORY).unwrap();
        for i in 0..100 {
            let name = format!("{i:03}-{}", "n".repeat(96));
            std::fs::create_dir(format!("/proc/self/fd/{}/{name}", folder.as_raw_fd())).unwrap();
            path.push(&name);
            folder = open_at(Some(&folder), OsStr::new(&name), libc::O_PATH | libc::O_DIRECTORY).unwrap();
        }
        std::fs::write(format!("/proc/self/fd/{}/file", folder.as_raw_fd()), b"four").unwrap();
        std::os::unix::fs::symlink("file", format!("/proc/self/fd/{}/link", folder.as_raw_fd())).unwrap();
        let named = path_of_folder(&folder, 16 << 10, &mut 1000);
        let refused = [
            path_of_folder(&folder, 9000, &mut 1000),
            path_of_folder(&folder, 16 << 10, &mut 20),
            path_of(&folder),
        ];
        let size = metadata_without_links(&path.join("file")).map(|md| md.len());
        let opened = open_regular_file(&path.join("file")).is_ok();
        let linked = open_regular_file(&path.join("link")).is_ok();
        let listed = read_folder(&path).map(|entries| entries.flatten().count());
        let missing = read_folder(&path.join("none")).map_err(|error| error.kind());
        std::fs::remove_dir_all(&top).unwrap();
        assert_eq!(named.unwrap(), path);
        assert!(refused.into_iter().all(|r| r.unwrap_err().raw_os_error() == Some(libc::ENAMETOOLONG)));
        assert_eq!((size.unwrap(), opened, linked, listed.unwrap()), (4, true, false, 2));
        assert_eq!(missing.err(), Some(io::ErrorKind::NotFound));
    }

    fn event(mask: u64, handle: &[u8], name: &[u8]) -> Vec<u8> {
        event_of(mask, &[(2, handle, name)])
    }

    /// An event with these (record type, directory handle, name) records.
    fn event_of(mask: u64, records: &[(u8, &[u8], &[u8])]) -> Vec<u8> {
        let info: Vec<u8> =
            records.iter().flat_map(|&(kind, handle, name)| record(kind, handle, name)).collect();
        let mut out = Vec::new();
        out.extend_from_slice(&((24 + info.len()) as u32).to_ne_bytes());
        out.extend_from_slice(&[3, 0]);
        out.extend_from_slice(&24u16.to_ne_bytes());
        out.extend_from_slice(&mask.to_ne_bytes());
        out.extend_from_slice(&(-1i32).to_ne_bytes());
        out.extend_from_slice(&0i32.to_ne_bytes());
        out.extend_from_slice(&info);
        out
    }

    fn record(kind: u8, handle: &[u8], name: &[u8]) -> Vec<u8> {
        let mut info = vec![kind, 0, 0, 0];
        info.extend_from_slice(&[9; 8]);
        info.extend_from_slice(&(handle.len() as u32).to_ne_bytes());
        info.extend_from_slice(&1i32.to_ne_bytes());
        info.extend_from_slice(handle);
        info.extend_from_slice(name);
        info.push(0);
        while info.len() % 4 != 0 {
            info.push(0);
        }
        let len = info.len() as u16;
        info[2..4].copy_from_slice(&len.to_ne_bytes());
        info
    }

    #[test]
    fn decodes_a_rename_with_both_names() {
        let stream = event_of(RENAME, &[(10, &[1; 8], b"first.txt"), (12, &[2; 8], b"second.txt")]);
        let got = parse_events(&stream);
        assert_eq!(got.len(), 1);
        assert_eq!(
            (got[0].mask, &got[0].old_name[..], &got[0].name[..]),
            (RENAME, &b"first.txt"[..], &b"second.txt"[..])
        );
        assert_eq!((&got[0].old_dir_handle[8..], &got[0].dir_handle[8..]), (&[1u8; 8][..], &[2u8; 8][..]));
    }

    #[test]
    fn decodes_events() {
        let mut stream = event(CREATE, &[1, 2, 3, 4, 5, 6, 7, 8], b"new file.txt");
        stream.extend(event(DELETE | ON_DIR, &[7; 12], b"old"));
        let got = parse_events(&stream);
        assert_eq!(got.len(), 2);
        assert_eq!((got[0].mask, &got[0].name[..], got[0].fsid), (CREATE, &b"new file.txt"[..], [9; 8]));
        assert_eq!(got[0].dir_handle.len(), 16);
        assert_eq!(&got[0].dir_handle[8..], [1, 2, 3, 4, 5, 6, 7, 8]);
        assert_eq!((got[1].mask, &got[1].name[..]), (DELETE | ON_DIR, &b"old"[..]));
    }

    #[test]
    fn local_offset_is_a_plausible_zone() {
        let off = local_utc_offset(1_800_000_000);
        assert!((-14 * 3600..=14 * 3600).contains(&off), "{off}");
        assert_eq!(off % 900, 0, "zones are whole quarter hours");
    }

    #[test]
    fn peer_credentials_of_a_socket_pair() {
        let (a, _b) = std::os::unix::net::UnixStream::pair().unwrap();
        let (uid, gids) = peer_credentials(&a).unwrap();
        // SAFETY: getuid and getgid have no preconditions.
        let (me, group) = unsafe { (libc::getuid(), libc::getgid()) };
        assert_eq!((uid, gids[0]), (me, group));
        assert!(!gids[1..].contains(&group));
    }

    #[test]
    fn truncated_and_random_streams_do_not_panic() {
        let stream = event(CREATE, &[1; 8], b"name");
        for cut in 0..stream.len() {
            parse_events(&stream[..cut]);
        }
        let mut x = 0x9E37_79B9_7F4A_7C15u64;
        for _ in 0..2000 {
            let bytes: Vec<u8> = (0..200)
                .map(|_| {
                    x ^= x << 13;
                    x ^= x >> 7;
                    x ^= x << 17;
                    x as u8
                })
                .collect();
            parse_events(&bytes);
        }
        assert!(open_handle(&File::open("/").unwrap(), &[0; 4]).is_err());
        assert!(open_handle(&File::open("/").unwrap(), &[200, 0, 0, 0, 1, 0, 0, 0, 5]).is_err());
    }

    #[test]
    fn a_file_is_not_opened_through_a_link_in_its_path() {
        use std::os::unix::fs::symlink;
        let dir = std::env::temp_dir().join(format!("everywhere-sys-open-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(dir.join("real")).unwrap();
        std::fs::write(dir.join("real/file"), b"x").unwrap();
        symlink(dir.join("real"), dir.join("folder-link")).unwrap();
        symlink(dir.join("real/file"), dir.join("file-link")).unwrap();
        assert!(open_regular_file(&dir.join("real/file")).is_ok());
        assert!(open_regular_file(&dir.join("folder-link/file")).is_err(), "a link in a folder on the way");
        assert!(open_regular_file(&dir.join("file-link")).is_err(), "a link as the last part");
        assert!(open_regular_file(&dir.join("real")).is_err(), "a folder is not a file");
        // The size and times: of the link itself when it is the last part, of nothing beyond one on the way.
        assert!(metadata_without_links(&dir.join("real/file")).unwrap().is_file());
        assert!(metadata_without_links(&dir.join("real")).unwrap().is_dir());
        let listed: Vec<_> = read_folder(&dir.join("real")).unwrap().map(|e| e.unwrap()).collect();
        assert!(!listed.is_empty() && listed.iter().all(|e| e.metadata().is_ok()));
        std::os::unix::fs::symlink(dir.join("real"), dir.join("to-list")).unwrap();
        for linked in ["to-list", "to-list/."] {
            assert_eq!(
                read_folder(&dir.join(linked)).unwrap_err().kind(),
                io::ErrorKind::NotFound,
                "{linked}"
            );
        }
        assert!(metadata_without_links(&dir.join("file-link")).unwrap().is_symlink());
        assert!(metadata_without_links(&dir.join("folder-link/file")).is_err());
        // The folders above it, from the top, and the file in the last of them, wherever that is by then.
        let mut seen = 0;
        let last = folders_above(&dir.join("real/file"), |folder| {
            seen += 1;
            assert!(folder.metadata()?.is_dir());
            read_folder_xattr(folder, "system.posix_acl_access").map(|_| ())
        })
        .unwrap();
        assert_eq!(seen, dir.components().count() + 1);
        std::fs::rename(dir.join("real"), dir.join("moved")).unwrap();
        std::fs::create_dir(dir.join("real")).unwrap();
        std::fs::write(dir.join("real/file"), b"another").unwrap();
        assert_eq!(open_regular_file_in(&last, OsStr::new("file")).unwrap().metadata().unwrap().len(), 1);
        assert!(open_regular_file_in(&last, OsStr::new("../real/file")).is_err());
        assert!(folders_above(&dir.join("folder-link/file"), |_| Ok(())).is_err());
        assert!(folders_above(Path::new("real/file"), |_| Ok(())).is_err());
        assert!(folders_above(Path::new("/real/../file"), |_| Ok(())).is_err());
        std::fs::remove_dir_all(&dir).unwrap();
    }

    #[test]
    #[cfg(target_env = "gnu")]
    fn freed_memory_goes_back_to_the_system() {
        // Many small blocks with one kept at the end: the allocator cannot shorten its heap, only give pages back.
        let small: Vec<Vec<u8>> = (0..200_000).map(|_| vec![1u8; 400]).collect();
        let last = vec![1u8; 400];
        let (used, held) = (allocated_bytes().unwrap(), resident_bytes().unwrap());
        assert!(used > 80_000_000 && held > 80_000_000);
        drop(small);
        release_freed_memory();
        assert!(allocated_bytes().unwrap() + 70_000_000 < used);
        assert!(resident_bytes().unwrap() + 50_000_000 < held);
        assert_eq!(last[0], 1);
    }
}
