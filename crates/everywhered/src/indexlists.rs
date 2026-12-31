//! The file lists in the Linux service's index (`file-list = PATH`, docs/decisions/0018): read, limited, and followed as
//! their files change. The service puts what comes out of here into its index (`State::take_list`).

use std::fs::File;
use std::io::{self, Read as _};
use std::os::unix::fs::MetadataExt;
use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};

use everywhere_core::{Index, ListRights, Perm, acl, filelist};

/// How often the files are looked at when nothing says they changed.
pub const LOOK_EVERY: Duration = Duration::from_secs(60);
/// A changed list is read once it has stayed the same for this long, so one being written is not taken half done.
const SETTLE: Duration = Duration::from_secs(2);
/// How often in a row a list that keeps changing is waited for before the others have their turn.
const SETTLE_TRIES: usize = 10;
/// A list is not read again before this many times what reading it took have passed: searches wait while a large one is
/// put in, and the account that owns it may change it all the time.
const REST: u32 = 20;
/// The same for a small one: every change to a list ends the results that searches still hold.
pub const PAUSE: Duration = Duration::from_secs(5);

/// What all the lists may take together. The administrator names the lists, but an ordinary account may own one.
#[derive(Clone, Copy, Debug)]
pub struct Most {
    pub text: u64,
    pub entries: usize,
}

impl Most {
    pub const DEFAULT: Most = Most { text: filelist::MAX_BYTES as u64, entries: filelist::MAX_ENTRIES };
}

/// Says whether a list's file is the one that was read, unchanged.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
struct Stamp {
    file: (u64, u64),
    size: u64,
    modified: (i64, i64),
    changed: (i64, i64),
}

/// What the index is to do about list `source` (its place in the settings).
pub enum Step {
    /// These are its entries now, in place of any it had.
    Put { source: u32, entries: Box<Index>, rights: ListRights },
    /// Its entries stay, for those it says.
    Rights { source: u32, rights: ListRights },
    /// It has no entries.
    Gone { source: u32 },
}

struct List {
    path: PathBuf,
    /// The file as it was when it was last read, whether or not it could be used.
    read: Option<Stamp>,
    /// Who may see its entries; `None` when it has none in the index.
    rights: Option<ListRights>,
    text: u64,
    entries: usize,
    /// Not read again before this.
    rest: Option<Instant>,
    /// Left out for `Most`: tried again when another list changed.
    no_room: bool,
    /// What the log was last told, so it is not told again every minute.
    said: String,
}

pub struct Follower {
    lists: Vec<List>,
    most: Most,
    settle: Duration,
    /// The first look has happened; from then on a changed file is given time to settle.
    started: bool,
}

/// Opens the list and reads who may read it: its own mode and access list, by the opened file, and those of every folder
/// above it. The file is the one in the last of these folders: an account that owns a folder above the list cannot swap
/// what is below it for something more open between the two.
fn look(path: &Path) -> io::Result<(File, Stamp, ListRights)> {
    let name = path.file_name().ok_or_else(|| io::Error::other("not a file"))?;
    let (folders, nearest) = acl::rights_above(path)?;
    let file = everywhere_sys::open_regular_file_in(&nearest, name)?;
    let meta = file.metadata()?;
    let stamp = Stamp {
        file: (meta.dev(), meta.ino()),
        size: meta.len(),
        modified: (meta.mtime(), meta.mtime_nsec()),
        changed: (meta.ctime(), meta.ctime_nsec()),
    };
    let perm = Perm { uid: meta.uid(), gid: meta.gid(), mode: (meta.mode() & 0o7777) as u16 };
    let own = (perm, everywhere_sys::read_file_xattr(&file, acl::ACL_ATTRIBUTE)?);
    Ok((file, stamp, ListRights { folders, file: own }))
}

impl Follower {
    pub fn new(paths: &[String], most: Most) -> Self {
        let list = |path: &String| List {
            path: path.into(),
            read: None,
            rights: None,
            text: 0,
            entries: 0,
            rest: None,
            no_room: false,
            said: String::new(),
        };
        Self { lists: paths.iter().map(list).collect(), most, settle: SETTLE, started: false }
    }

    /// Looks at every list and hands on what changed.
    pub fn check(&mut self, take: &mut dyn FnMut(Step)) {
        for n in 0..self.lists.len() {
            if self.check_one(n, take) {
                // What another list took or gave back may make room for one that had none.
                self.lists.iter_mut().filter(|l| l.no_room).for_each(|l| l.read = None);
            }
        }
        self.started = true;
    }

    /// Whether the list's entries changed.
    fn check_one(&mut self, n: usize, take: &mut dyn FnMut(Step)) -> bool {
        let source = n as u32;
        let (mut file, mut stamp, mut rights) = match look(&self.lists[n].path) {
            Ok(found) => found,
            Err(error) => {
                self.lists[n].read = None;
                return self.leave_out(n, &error.to_string(), false, take);
            }
        };
        // Who may see it counts at once, before the file is given time to settle.
        if self.lists[n].rights.as_ref().is_some_and(|had| *had != rights) {
            self.lists[n].rights = Some(rights.clone());
            take(Step::Rights { source, rights: rights.clone() });
        }
        if self.lists[n].read == Some(stamp) || self.lists[n].rest.is_some_and(|until| Instant::now() < until)
        {
            return false;
        }
        for tried in 0.. {
            if !self.started {
                break;
            }
            if tried == SETTLE_TRIES {
                return false; // still being written: looked at again in a minute, or at the next change
            }
            std::thread::sleep(self.settle);
            let before = stamp;
            match look(&self.lists[n].path) {
                Ok(found) => (file, stamp, rights) = found,
                Err(_) => return self.check_one_gone(n, take),
            }
            if stamp == before {
                break;
            }
        }
        self.lists[n].read = Some(stamp);
        let started = Instant::now();
        let others = |of: fn(&List) -> u64| -> u64 {
            self.lists.iter().enumerate().filter(|(i, _)| *i != n).map(|(_, l)| of(l)).sum()
        };
        let text_room = self.most.text.saturating_sub(others(|l| l.text));
        let entry_room = (self.most.entries as u64).saturating_sub(others(|l| l.entries as u64)) as usize;
        const NO_ROOM: &str = "the file lists would be too large together";
        let mut text = Vec::new();
        if stamp.size > text_room {
            return self.leave_out(n, NO_ROOM, true, take);
        }
        if let Err(error) = file.take(text_room + 1).read_to_end(&mut text) {
            self.lists[n].read = None; // the disk may do better next time
            return self.leave_out(n, &error.to_string(), false, take);
        }
        if text.len() as u64 > text_room {
            return self.leave_out(n, NO_ROOM, true, take);
        }
        let list = &self.lists[n];
        let parsed = match filelist::parse(&list.path.to_string_lossy(), &text) {
            Ok(parsed) => Box::new(parsed.index),
            Err(why) => return self.leave_out(n, &why, false, take),
        };
        if parsed.len() > entry_room {
            return self.leave_out(n, NO_ROOM, true, take);
        }
        let list = &mut self.lists[n];
        (list.text, list.entries, list.no_room) = (text.len() as u64, parsed.len(), false);
        list.rights = Some(rights.clone());
        list.say(&format!("{} entries", parsed.len()));
        take(Step::Put { source, entries: parsed, rights });
        self.lists[n].rest = Some(Instant::now() + started.elapsed() * REST);
        true
    }

    /// The list went away while it was waited for.
    fn check_one_gone(&mut self, n: usize, take: &mut dyn FnMut(Step)) -> bool {
        self.lists[n].read = None;
        self.leave_out(n, "it went away while it was read", false, take)
    }

    fn leave_out(&mut self, n: usize, why: &str, no_room: bool, take: &mut dyn FnMut(Step)) -> bool {
        let list = &mut self.lists[n];
        list.say(&format!("left out: {why}"));
        (list.text, list.entries, list.no_room) = (0, 0, no_room);
        let had = list.rights.take().is_some();
        if had {
            take(Step::Gone { source: n as u32 });
        }
        had
    }
}

impl List {
    fn say(&mut self, what: &str) {
        if self.said != what {
            eprintln!("everywhered: file list {}: {what}", self.path.display());
            self.said = what.to_owned();
        }
    }
}

/// Whether a change to `path` can be one to the list: it is the list, or a folder above it.
pub fn concerns(list: &str, path: &[u8]) -> bool {
    let list = list.as_bytes();
    list.starts_with(path) && (list.len() == path.len() || list[path.len()] == b'/' || path == b"/")
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::os::unix::fs::PermissionsExt;

    /// What each step was, with the names of the files a list put in.
    fn steps(follower: &mut Follower) -> Vec<String> {
        // The short rest after what was read last is over; the long one a test sets is not.
        let soon = Instant::now() + Duration::from_secs(60);
        follower.lists.iter_mut().for_each(|l| l.rest = l.rest.filter(|&until| until > soon));
        let mut out = Vec::new();
        follower.check(&mut |step| {
            out.push(match step {
                Step::Put { source, entries, rights } => {
                    let names: Vec<_> = (0..entries.len() as u32)
                        .filter(|&id| !entries.is_dir(id))
                        .map(|id| String::from_utf8_lossy(entries.name(id)).into_owned())
                        .collect();
                    format!("{source}: {} for {:o}", names.join(" "), rights.file.0.mode)
                }
                Step::Rights { source, rights } => {
                    format!(
                        "{source}: for {:o} in {:o}",
                        rights.file.0.mode,
                        rights.folders[0].0.mode & 0o777
                    )
                }
                Step::Gone { source } => format!("{source}: gone"),
            })
        });
        out
    }

    #[test]
    fn a_list_is_followed_as_it_changes() {
        let dir = std::env::temp_dir().join(format!("everywhered-indexlists-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir(&dir).unwrap();
        let mode = |path: &Path, mode| {
            std::fs::set_permissions(path, std::fs::Permissions::from_mode(mode)).unwrap()
        };
        let (one, two) = (dir.join("one.efu"), dir.join("two.txt"));
        std::fs::write(&one, "Filename,Size\n/x/a.txt,1\n/x/b.txt,2\n").unwrap();
        mode(&one, 0o640);
        mode(&dir, 0o755);
        let paths = [&one, &two].map(|p| p.to_string_lossy().into_owned());
        let most = Most { text: 200, entries: 12 };
        let mut follower = Follower::new(&paths, most);
        follower.settle = Duration::from_millis(20);
        assert_eq!(steps(&mut follower), ["0: a.txt b.txt for 640"], "the second is not there yet");
        assert!(steps(&mut follower).is_empty(), "nothing changed");
        // Who may read it changed, on the file (read again, as its times say it changed) and on the folder.
        mode(&one, 0o600);
        assert_eq!(steps(&mut follower), ["0: for 600 in 755", "0: a.txt b.txt for 600"]);
        mode(&dir, 0o700);
        assert_eq!(steps(&mut follower), ["0: for 600 in 700"]);
        // One that took long to put in is left alone for a while, but not who may see it.
        std::fs::write(&one, "/x/late.txt\n").unwrap();
        follower.lists[0].rest = Some(Instant::now() + Duration::from_secs(600));
        assert!(steps(&mut follower).is_empty());
        mode(&one, 0o640);
        assert_eq!(steps(&mut follower), ["0: for 640 in 700"]);
        follower.lists[0].rest = None;
        assert_eq!(steps(&mut follower), ["0: late.txt for 640"]);
        mode(&one, 0o600);
        // The second list comes, is replaced by something else, and comes back.
        std::fs::write(&two, "/y/c.txt\n").unwrap();
        mode(&two, 0o644);
        assert_eq!(steps(&mut follower), ["0: for 600 in 700", "0: late.txt for 600", "1: c.txt for 644"]);
        std::fs::remove_file(&two).unwrap();
        std::os::unix::fs::symlink(&one, &two).unwrap();
        assert_eq!(steps(&mut follower), ["1: gone"], "a link is not followed");
        std::fs::remove_file(&two).unwrap();
        std::fs::create_dir(&two).unwrap();
        assert!(steps(&mut follower).is_empty());
        std::fs::remove_dir(&two).unwrap();
        // Together they may have so many entries and so much text: the one that does not fit is left out whole, and is
        // taken once the other makes room.
        let many: String = (0..9).map(|n| format!("/y/{n}\n")).collect();
        std::fs::write(&two, &many).unwrap();
        assert!(steps(&mut follower).is_empty());
        std::fs::write(&one, "/x/a.txt\n").unwrap();
        assert_eq!(steps(&mut follower), ["0: a.txt for 600"]);
        std::fs::remove_file(&one).unwrap();
        assert_eq!(steps(&mut follower), ["0: gone", "1: 0 1 2 3 4 5 6 7 8 for 644"]);
        std::fs::write(&two, "/y/".to_owned() + &"z".repeat(300)).unwrap();
        assert_eq!(steps(&mut follower), ["1: gone"], "too much text");
        // One that holds nothing to list has no entries.
        std::fs::write(&two, "\n\n").unwrap();
        assert!(steps(&mut follower).is_empty());
        std::fs::remove_dir_all(dir).unwrap();
    }

    #[test]
    fn a_change_to_the_list_or_a_folder_above_it_concerns_it() {
        for path in ["/home/a/one.efu", "/home/a", "/home", "/"] {
            assert!(concerns("/home/a/one.efu", path.as_bytes()), "{path}");
        }
        for path in ["/home/a/one.ef", "/home/a/one.efu2", "/home/b", "/hom", "/home/a/two.efu"] {
            assert!(!concerns("/home/a/one.efu", path.as_bytes()), "{path}");
        }
    }
}
