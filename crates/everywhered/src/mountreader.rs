//! Reads network and FUSE mounts for the Linux service (docs/decisions/0019). A server that does not answer holds
//! whoever asked it, past even `SIGKILL`, so the service never asks: for each such mount it starts, while still root, a
//! process of its own that takes on the account the mount is read as and waits. For each reading that process makes a
//! copy of itself, which is what gets killed when nothing comes any more.
//!
//! What arrives here is not trusted: the account a mount is read as may do as it likes with a process of its own.

use std::io::{self, BufReader, BufWriter, Read, Write};
use std::os::fd::OwnedFd;
use std::os::unix::ffi::OsStrExt;
use std::os::unix::net::UnixStream;
use std::path::Path;
use std::process::{Command, Stdio};
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

use everywhere_core::acl::ACL_ATTRIBUTE;
use everywhere_core::mounts::{Mount, is_network, parse_mountinfo};
use everywhere_core::{
    FLAG_DIR, FLAG_SYMLINK, Index, IndexBuilder, NO_PARENT, Perm, Stamps, WalkOptions, walk,
};

/// The argument that makes `everywhered` such a process.
pub const ARGUMENT: &str = "--mount-reader";

/// Folders read at a time.
const THREADS: usize = 4;
/// How long a killed reading has to end before it counts as stuck.
const DYING: Duration = Duration::from_secs(if cfg!(test) { 1 } else { 5 });

/// What a reading may take of the memory: number of entries, and bytes of names and access lists.
#[derive(Clone, Copy, Debug)]
pub struct Room {
    pub entries: usize,
    pub text: usize,
}

#[derive(Clone, Copy, Debug)]
pub struct Patience {
    /// Without a sign of life.
    pub silence: Duration,
    pub whole: Duration,
}

impl Patience {
    pub const DEFAULT: Patience =
        Patience { silence: Duration::from_secs(60), whole: Duration::from_secs(6 * 3600) };
}

/// Whose the entries of a mount are.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Owner {
    /// As the mount shows it.
    Shown,
    /// This account's alone, whatever the mount shows (`read-as`).
    Only { uid: u32, gid: u32 },
}

impl Owner {
    fn perm(self, shown: Perm, dir: bool) -> Perm {
        match self {
            Owner::Shown => shown,
            Owner::Only { uid, gid } => Perm { uid, gid, mode: if dir { 0o700 } else { 0o600 } },
        }
    }

    /// Whether an index's entry for the mount point, saved by an earlier run, shows the mount to no one else.
    pub fn agrees(self, root: Perm) -> bool {
        match self {
            Owner::Shown => true,
            Owner::Only { .. } => root == self.perm(root, true),
        }
    }
}

/// How a reading ended.
#[derive(Debug)]
pub enum Reading {
    /// The mount's entries, and how many folders or entries could not be read.
    Done(Box<Index>, u64),
    /// Its root may not be listed by the account.
    Refused(String),
    /// It would take more than its `Room`.
    TooLarge,
    /// It could not be read now.
    Failed(String),
    /// It stopped answering, and the reading cannot even be killed.
    Stuck,
    /// The process that reads it is gone, for as long as the service runs.
    Lost,
}

// What a reading writes, each with its kind first.
const ALIVE: u8 = 0;
const ENTRY: u8 = 1;
const END: u8 = 2;
const REFUSED: u8 = 3;
const FAILED: u8 = 4;
// What the service writes to the waiting process, and what it writes back when a reading is over.
const READ: u8 = b'r';
const KILL: u8 = b'k';
const OVER: u8 = b'o';

/// The service's end of the process that reads one mount.
pub struct MountReader {
    control: UnixStream,
    data: UnixStream,
    /// A reading was killed and has not ended.
    stuck: bool,
}

impl MountReader {
    /// Starts the process, from this `everywhered`. To be called while root, before anything is open that the account
    /// must not have.
    pub fn start(
        everywhered: &Path,
        point: &Path,
        (uid, groups): (u32, &[u32]),
        reads_everything: bool,
        shows_lists: bool,
    ) -> io::Result<Self> {
        let (control, theirs) = UnixStream::pair()?;
        let (data, their_data) = UnixStream::pair()?;
        let groups: Vec<String> = groups.iter().map(u32::to_string).collect();
        Command::new(everywhered)
            .env_clear()
            .current_dir("/")
            .arg(ARGUMENT)
            .arg(point)
            .args([uid.to_string(), groups.join(",")])
            .args([reads_everything, shows_lists].map(|on| if on { "yes" } else { "no" }))
            .stdin(Stdio::from(OwnedFd::from(theirs)))
            .stdout(Stdio::from(OwnedFd::from(their_data)))
            .spawn()?;
        Ok(Self::on(control, data))
    }

    pub fn on(control: UnixStream, data: UnixStream) -> Self {
        Self { control, data, stuck: false }
    }

    /// Reads the mount at `point`, as `owner`'s.
    pub fn read(&mut self, point: &[u8], owner: Owner, room: Room, patience: Patience) -> Reading {
        if self.stuck {
            match self.over(Duration::from_millis(1)) {
                Ok(true) => self.stuck = false,
                Ok(false) => return Reading::Stuck,
                Err(_) => return Reading::Lost,
            }
        }
        // What an earlier reading wrote before it was killed.
        let mut rest = [0u8; 4096];
        if self.data.set_nonblocking(true).is_err() {
            return Reading::Lost;
        }
        loop {
            match self.data.read(&mut rest) {
                Ok(0) => return Reading::Lost,
                Ok(_) => {}
                Err(e) if e.kind() == io::ErrorKind::Interrupted => {}
                Err(e) if e.kind() == io::ErrorKind::WouldBlock => break,
                Err(_) => return Reading::Lost,
            }
        }
        if self.data.set_nonblocking(false).is_err() || self.control.write_all(&[READ]).is_err() {
            return Reading::Lost;
        }
        let whole = Instant::now() + patience.whole;
        let source = Timed { stream: &self.data, silence: patience.silence, whole };
        let reading = receive(BufReader::with_capacity(64 << 10, source), point, owner, room);
        // It ends by itself after its last word; if that is not what came, it is made to.
        if !matches!(reading, Ok(Reading::Done(..) | Reading::Refused(_) | Reading::Failed(_))) {
            let _ = self.control.write_all(&[KILL]);
        }
        let over = match self.over(DYING) {
            Ok(false) => {
                let _ = self.control.write_all(&[KILL]);
                self.over(DYING)
            }
            other => other,
        };
        match over {
            Ok(true) => {}
            Ok(false) => {
                self.stuck = true;
                return Reading::Stuck;
            }
            Err(_) => return Reading::Lost,
        }
        reading.unwrap_or_else(|error| {
            Reading::Failed(match error.kind() {
                io::ErrorKind::TimedOut | io::ErrorKind::WouldBlock => "its server does not answer".into(),
                _ => format!("the reading broke off: {error}"),
            })
        })
    }

    /// Waits for word that the reading has ended.
    fn over(&mut self, wait: Duration) -> io::Result<bool> {
        self.control.set_read_timeout(Some(wait))?;
        let mut word = [0u8];
        match self.control.read(&mut word) {
            Ok(1) if word[0] == OVER => Ok(true),
            Ok(_) => Err(io::Error::other("the reading process ended")),
            Err(e) if matches!(e.kind(), io::ErrorKind::WouldBlock | io::ErrorKind::TimedOut) => Ok(false),
            Err(e) => Err(e),
        }
    }
}

/// The data of a reading, which must keep coming.
struct Timed<'a> {
    stream: &'a UnixStream,
    silence: Duration,
    whole: Instant,
}

impl Read for Timed<'_> {
    fn read(&mut self, buf: &mut [u8]) -> io::Result<usize> {
        let left = self.whole.saturating_duration_since(Instant::now());
        if left.is_zero() {
            return Err(io::Error::new(io::ErrorKind::InvalidData, "it takes too long"));
        }
        self.stream.set_read_timeout(Some(left.min(self.silence)))?;
        self.stream.read(buf)
    }
}

fn bad(what: &str) -> io::Error {
    io::Error::new(io::ErrorKind::InvalidData, what.to_owned())
}

fn take<const N: usize>(from: &mut impl Read) -> io::Result<[u8; N]> {
    let mut bytes = [0u8; N];
    from.read_exact(&mut bytes)?;
    Ok(bytes)
}

fn text(from: &mut impl Read, most: usize) -> io::Result<Vec<u8>> {
    let len = u32::from_le_bytes(take(from)?) as usize;
    if len > most {
        return Err(bad("too long a text"));
    }
    let mut bytes = vec![0u8; len];
    from.read_exact(&mut bytes)?;
    Ok(bytes)
}

/// Takes in what a reading writes, checking everything about it.
fn receive(mut from: impl Read, point: &[u8], owner: Owner, room: Room) -> io::Result<Reading> {
    let mut b = IndexBuilder::new();
    // Which entries are folders: only those have others inside.
    let mut folders: Vec<bool> = Vec::new();
    let mut used = 0;
    loop {
        match take::<1>(&mut from)?[0] {
            ALIVE => {}
            ENTRY => {
                let parent = u32::from_le_bytes(take(&mut from)?);
                let flags = take::<1>(&mut from)?[0];
                let size = u64::from_le_bytes(take(&mut from)?);
                let mtime = i64::from_le_bytes(take(&mut from)?);
                let stamps = Stamps {
                    created: i64::from_le_bytes(take(&mut from)?),
                    accessed: i64::from_le_bytes(take(&mut from)?),
                    changed: i64::from_le_bytes(take(&mut from)?),
                    attrs: 0,
                    recent: 0,
                };
                let perm = Perm {
                    uid: u32::from_le_bytes(take(&mut from)?),
                    gid: u32::from_le_bytes(take(&mut from)?),
                    mode: u16::from_le_bytes(take(&mut from)?) & 0o7777,
                };
                let name = text(&mut from, 4096)?;
                let acl = text(&mut from, 64 << 10)?;
                let first = folders.is_empty();
                let inside = folders.get(parent as usize).copied().unwrap_or(false);
                if flags & !(FLAG_DIR | FLAG_SYMLINK) != 0
                    || first != (parent == NO_PARENT)
                    || first && flags != FLAG_DIR
                    || !first && (!inside || !is_name(&name))
                {
                    return Err(bad("an entry that cannot be"));
                }
                used += name.len() + 1 + acl.len();
                if folders.len() >= room.entries || used > room.text {
                    return Ok(Reading::TooLarge);
                }
                let is_dir = flags & FLAG_DIR != 0;
                let name = if first { point } else { &name };
                let acl = (owner == Owner::Shown && !acl.is_empty()).then_some(acl.as_slice());
                b.push_full_acl(name, parent, size, mtime, flags, owner.perm(perm, is_dir), stamps, acl)
                    .map_err(|e| bad(&e.to_string()))?;
                folders.push(is_dir && flags & FLAG_SYMLINK == 0);
            }
            END => {
                let unread = u64::from_le_bytes(take(&mut from)?);
                if folders.is_empty() {
                    return Err(bad("nothing at all"));
                }
                let mut index = b.build();
                index.mark_network(&[point.to_vec()]);
                return Ok(Reading::Done(Box::new(index), unread));
            }
            kind @ (REFUSED | FAILED) => {
                let why = String::from_utf8_lossy(&text(&mut from, 1024)?).replace(char::is_control, " ");
                return Ok(if kind == REFUSED { Reading::Refused(why) } else { Reading::Failed(why) });
            }
            _ => return Err(bad("an unknown word")),
        }
    }
}

/// Stands in for the process in tests: reads the folder `point`, mounted or not.
#[cfg(test)]
pub fn in_this_process(point: std::path::PathBuf) -> MountReader {
    let (control, mut theirs) = UnixStream::pair().unwrap();
    let (data, their_data) = UnixStream::pair().unwrap();
    std::thread::spawn(move || {
        let mut order = [0u8];
        while matches!(theirs.read(&mut order), Ok(1)) {
            if order[0] == READ {
                let _ = send(&point, &their_data, true, &|| true);
                let _ = theirs.write_all(&[OVER]);
            }
        }
    });
    MountReader::on(control, data)
}

fn is_name(name: &[u8]) -> bool {
    !name.is_empty() && name != b"." && name != b".." && !name.iter().any(|&c| c == b'/' || c == 0)
}

/// `everywhered --mount-reader POINT UID GID,GROUP,... yes|no yes|no`: the process started by `MountReader::start`, on
/// its standard input and output.
pub fn main(args: &[String]) -> io::Result<()> {
    let [point, uid, groups, reads_everything, shows_lists] = args else {
        return Err(io::Error::other("the service starts this itself"));
    };
    let number = |text: &str| text.parse::<u32>().map_err(io::Error::other);
    let groups = groups.split(',').map(number).collect::<io::Result<Vec<u32>>>()?;
    let uid = number(uid)?;
    if everywhere_sys::is_root() && uid != 0 {
        let keep: &[u32] =
            if reads_everything == "yes" { &[everywhere_sys::CAP_DAC_READ_SEARCH] } else { &[] };
        everywhere_sys::become_account(uid, groups[0], &groups, keep)?;
    }
    let stream = |fd: std::os::fd::BorrowedFd<'_>| fd.try_clone_to_owned().map(UnixStream::from);
    use std::os::fd::AsFd;
    let (control, data) = (stream(io::stdin().as_fd())?, stream(io::stdout().as_fd())?);
    wait_for_orders(control, &data, Path::new(point), shows_lists == "yes")
}

fn wait_for_orders(mut control: UnixStream, data: &UnixStream, point: &Path, lists: bool) -> io::Result<()> {
    let mut reading: Option<u32> = None;
    loop {
        control.set_read_timeout(reading.map(|_| Duration::from_millis(100)))?;
        let mut order = [0u8];
        match control.read(&mut order) {
            // The service has gone. What is left here is killed with this process.
            Ok(0) => return Ok(()),
            Ok(_) => match (order[0], reading) {
                (READ, None) => match everywhere_sys::fork() {
                    Ok(None) => {
                        drop(control);
                        let done = send_mount(point, data, lists);
                        std::process::exit(i32::from(done.is_err()));
                    }
                    Ok(Some(child)) => reading = Some(child),
                    Err(error) => {
                        say(&mut &*data, FAILED, &error.to_string())?;
                        control.write_all(&[OVER])?;
                    }
                },
                (KILL, Some(child)) => everywhere_sys::kill_child(child)?,
                _ => {} // killed just as it ended
            },
            Err(e) if matches!(e.kind(), io::ErrorKind::WouldBlock | io::ErrorKind::TimedOut) => {}
            Err(e) if e.kind() == io::ErrorKind::Interrupted => {}
            Err(e) => return Err(e),
        }
        if let Some(child) = reading
            && everywhere_sys::child_ended(child)?
        {
            reading = None;
            control.write_all(&[OVER])?;
        }
    }
}

fn say(out: &mut impl Write, kind: u8, why: &str) -> io::Result<()> {
    let why = &why.as_bytes()[..why.len().min(1024)];
    out.write_all(&[kind])?;
    out.write_all(&(why.len() as u32).to_le_bytes())?;
    out.write_all(why)
}

/// The network mount seen at `point` and its number, which no later mount has.
fn mounted(point: &Path) -> io::Result<(String, Mount)> {
    let table = std::fs::read_to_string("/proc/self/mountinfo")?;
    let seen = table.lines().rev().find_map(|line| {
        let mount = parse_mountinfo(line).pop()?;
        (mount.mount_point == point.as_os_str().as_bytes())
            .then(|| (line.split(' ').next().unwrap_or_default().to_owned(), mount))
    });
    seen.filter(|(_, m)| is_network(&m.fstype)).ok_or_else(|| io::Error::other("it is not mounted"))
}

fn send_mount(point: &Path, data: &UnixStream, lists: bool) -> io::Result<()> {
    let before = match mounted(point) {
        Ok(mount) => mount,
        Err(error) => return say(&mut &*data, FAILED, &error.to_string()),
    };
    send(point, data, lists, &|| mounted(point).is_ok_and(|now| now == before))
}

/// Reads what is below `point` and writes it to `data`; `same` says whether it is still what was mounted.
fn send(point: &Path, data: &UnixStream, lists: bool, same: &dyn Fn() -> bool) -> io::Result<()> {
    // A word whenever something was read in the last second: a slow server is waited for, a silent one is not.
    let read = Arc::new(AtomicU64::new(0));
    let over = Arc::new(Mutex::new(false));
    let beat = {
        let (read, over, mut out) = (read.clone(), over.clone(), data.try_clone()?);
        std::thread::spawn(move || {
            let mut last = 0;
            loop {
                std::thread::sleep(Duration::from_secs(1));
                let now = read.load(Ordering::Relaxed);
                let over = over.lock().unwrap_or_else(|e| e.into_inner());
                if *over || now != last && out.write_all(&[ALIVE]).is_err() {
                    return;
                }
                last = now;
            }
        })
    };
    let found = std::fs::read_dir(point).and_then(|_| {
        let options = WalkOptions {
            threads: Some(THREADS),
            no_acls: true,
            progress: Some(read.clone()),
            ..WalkOptions::default()
        };
        walk(point, &options)
    });
    *over.lock().unwrap_or_else(|e| e.into_inner()) = true;
    drop(beat); // nothing more comes from it
    let mut out = BufWriter::with_capacity(64 << 10, data);
    let (index, stats) = match found {
        Ok(found) => found,
        Err(error) => {
            let refused = error.kind() == io::ErrorKind::PermissionDenied;
            say(&mut out, if refused { REFUSED } else { FAILED }, &error.to_string())?;
            return out.flush();
        }
    };
    // A server that went away in the middle leaves a tree full of holes, which must not replace a whole one. A folder
    // or two that cannot be read is another matter.
    if !same() || std::fs::read_dir(point).is_err() || stats.failures > 10 + stats.dirs / 100 {
        say(&mut out, FAILED, "it went away while it was read")?;
        return out.flush();
    }
    for id in 0..index.len() as u32 {
        let (perm, stamps, flags) = (index.perm(id), index.stamps(id), index.flags(id));
        out.write_all(&[ENTRY])?;
        out.write_all(&index.parent(id).unwrap_or(NO_PARENT).to_le_bytes())?;
        out.write_all(&[flags & (FLAG_DIR | FLAG_SYMLINK)])?;
        out.write_all(&index.size(id).to_le_bytes())?;
        for time in [index.mtime(id), stamps.created, stamps.accessed, stamps.changed] {
            out.write_all(&time.to_le_bytes())?;
        }
        out.write_all(&perm.uid.to_le_bytes())?;
        out.write_all(&perm.gid.to_le_bytes())?;
        out.write_all(&perm.mode.to_le_bytes())?;
        let name = if id == 0 { &[][..] } else { index.name(id) };
        out.write_all(&(name.len() as u32).to_le_bytes())?;
        out.write_all(name)?;
        // Only a folder's list decides who sees what: the files are not opened for anybody.
        let list = if lists && flags & (FLAG_DIR | FLAG_SYMLINK) == FLAG_DIR {
            let path = index.path_bytes(id);
            let list =
                everywhere_sys::read_xattr(Path::new(std::ffi::OsStr::from_bytes(&path)), ACL_ATTRIBUTE);
            list.ok().flatten().unwrap_or_default()
        } else {
            Vec::new()
        };
        out.write_all(&(list.len() as u32).to_le_bytes())?;
        out.write_all(&list)?;
    }
    out.write_all(&[END])?;
    out.write_all(&stats.errors.to_le_bytes())?;
    out.flush()
}

#[cfg(test)]
mod tests {
    use super::*;

    const ROOM: Room = Room { entries: 10, text: 1000 };

    fn entry(parent: u32, flags: u8, name: &[u8]) -> Vec<u8> {
        let mut out = vec![ENTRY];
        out.extend(parent.to_le_bytes());
        out.push(flags);
        out.extend([0; 8 + 4 * 8 + 4 + 4 + 2]);
        out.extend((name.len() as u32).to_le_bytes());
        out.extend(name);
        out.extend(0u32.to_le_bytes());
        out
    }

    fn end() -> Vec<u8> {
        [&[END][..], &[0; 8]].concat()
    }

    #[test]
    fn what_a_reading_writes_is_checked() {
        let read = |parts: &[Vec<u8>]| receive(&parts.concat()[..], b"/mnt/nas", Owner::Shown, ROOM);
        let root = || entry(NO_PARENT, FLAG_DIR, b"");
        let good = [vec![ALIVE], root(), entry(0, FLAG_DIR, b"d"), entry(1, 0, b"f"), end()];
        let Ok(Reading::Done(index, 0)) = read(&good) else { panic!() };
        assert_eq!(index.path_lossy(2), "/mnt/nas/d/f");
        // Cut anywhere, it is no answer.
        let whole = good.concat();
        for cut in 0..whole.len() {
            assert!(receive(&whole[..cut], b"/mnt/nas", Owner::Shown, ROOM).is_err(), "{cut}");
        }
        let too_long = [vec![ENTRY], vec![255; 4], vec![1], vec![0; 50], vec![255; 4]].concat();
        for wrong in [
            vec![end()],
            vec![vec![9]],
            vec![entry(0, FLAG_DIR, b"")],
            vec![entry(NO_PARENT, 0, b"")],
            vec![too_long],
            vec![root(), root(), end()],
            vec![root(), entry(1, 0, b"itself")],
            vec![root(), entry(5, 0, b"later")],
            vec![root(), entry(0, 0, b"file"), entry(1, 0, b"in a file")],
            vec![root(), entry(0, FLAG_DIR | FLAG_SYMLINK, b"link"), entry(1, 0, b"in a link")],
            vec![root(), entry(0, 0x80, b"removed")],
            vec![root(), entry(0, 0, b"")],
            vec![root(), entry(0, 0, b"..")],
            vec![root(), entry(0, 0, b"a/b")],
            vec![root(), entry(0, 0, b"a\0b")],
            vec![root(), entry(0, 0, &[b'x'; 5000])],
        ] {
            assert!(read(&wrong).is_err(), "{wrong:?}");
        }
        let many: Vec<_> = std::iter::once(root()).chain((0..20).map(|_| entry(0, 0, b"f"))).collect();
        assert!(matches!(read(&many), Ok(Reading::TooLarge)));
        assert!(matches!(read(&[root(), entry(0, 0, &[b'x'; 1000])]), Ok(Reading::TooLarge)));
        let refused = [&[REFUSED][..], &3u32.to_le_bytes(), b"a\nb"].concat();
        assert!(matches!(read(&[refused]), Ok(Reading::Refused(why)) if why == "a b"));
    }

    #[test]
    fn a_process_that_says_nothing_or_ends_is_given_up_on() {
        let (control, theirs) = UnixStream::pair().unwrap();
        let (data, their_data) = UnixStream::pair().unwrap();
        let mut reader = MountReader::on(control, data);
        let patience = Patience { silence: Duration::from_millis(50), whole: Duration::from_secs(1) };
        // Words without end keep it waiting no longer than the whole may take.
        let mut talk = their_data.try_clone().unwrap();
        std::thread::spawn(move || while talk.write_all(&[ALIVE]).is_ok() {});
        let started = Instant::now();
        assert!(matches!(reader.read(b"/x", Owner::Shown, ROOM, patience), Reading::Stuck));
        assert!(started.elapsed() >= Duration::from_secs(1));
        drop((theirs, their_data));
        assert!(matches!(reader.read(b"/x", Owner::Shown, ROOM, patience), Reading::Lost));
    }
}
