//! The process that reads a network mount, against a mount whose server can be made to stop answering
//! (`stand_in_mount.py`; without fusermount3 and python3 these tests say so and do nothing).
#![cfg(target_os = "linux")]

#[allow(dead_code)]
#[path = "../src/mountreader.rs"]
mod mountreader;

use std::os::unix::ffi::OsStrExt;
use std::path::{Path, PathBuf};
use std::process::{Child, Command};
use std::time::{Duration, Instant};

use everywhere_core::filesystem::Policies;
use everywhere_core::{Index, Perm};
use mountreader::{MountReader, Owner, Patience, Reading, Room};

const ROOM: Room = Room { entries: 1000, text: 100_000 };
const PATIENCE: Patience = Patience { silence: Duration::from_secs(3), whole: Duration::from_secs(60) };

struct StandIn {
    dir: PathBuf,
    server: Child,
}

impl StandIn {
    fn mount(name: &str) -> Option<Self> {
        let there = |program: &str| Command::new(program).arg("--version").output().is_ok();
        if !there("fusermount3") || !there("python3") {
            eprintln!("skipped: fusermount3 or python3 is missing");
            return None;
        }
        let dir = std::env::temp_dir().join(format!("everywhered-{name}-{}", std::process::id()));
        std::fs::create_dir_all(dir.join("tree/mount")).unwrap();
        std::fs::write(dir.join("tree/local.txt"), b"x").unwrap();
        let server = Command::new("python3")
            .arg(Path::new(env!("CARGO_MANIFEST_DIR")).join("tests/stand_in_mount.py"))
            .args([dir.join("tree/mount"), dir.join("silent")])
            .spawn()
            .unwrap();
        let mut this = Self { dir, server };
        let point = this.point();
        let started = Instant::now();
        while !std::fs::read_to_string("/proc/self/mountinfo").unwrap().contains(&*point.to_string_lossy()) {
            if started.elapsed() > Duration::from_secs(10) || this.server.try_wait().unwrap().is_some() {
                eprintln!("skipped: no FUSE mount could be made here");
                return None;
            }
            std::thread::sleep(Duration::from_millis(20));
        }
        Some(this)
    }

    fn point(&self) -> PathBuf {
        self.dir.join("tree/mount")
    }

    fn silent(&self, on: bool) {
        let file = self.dir.join("silent");
        if on { std::fs::write(file, b"").unwrap() } else { std::fs::remove_file(file).unwrap() }
    }

    /// Answers until the folder `private` is read.
    fn silent_halfway(&self) {
        std::fs::write(self.dir.join("silent"), b"3").unwrap();
    }

    fn reader(&self) -> MountReader {
        MountReader::start(Path::new(env!("CARGO_BIN_EXE_everywhered")), &self.point(), (1, &[1]), true, true)
            .unwrap()
    }

    fn read(&self, reader: &mut MountReader, owner: Owner) -> Reading {
        reader.read(self.point().as_os_str().as_bytes(), owner, ROOM, PATIENCE)
    }
}

impl Drop for StandIn {
    fn drop(&mut self) {
        // Its end answers whoever still waits for it, so nothing is left hanging.
        let _ = self.server.kill();
        let _ = self.server.wait();
        let _ = Command::new("fusermount3").arg("-u").arg(self.point()).output();
        let _ = std::fs::remove_dir_all(&self.dir);
    }
}

fn entry(index: &Index, at: &StandIn, path: &str) -> u32 {
    let path = at.point().join(path);
    index.find_paths(&[path.as_os_str().as_bytes()])[0].unwrap_or_else(|| panic!("{}", path.display()))
}

#[test]
fn a_mount_is_read_as_it_shows_itself_or_as_one_accounts() {
    let Some(at) = StandIn::mount("read") else { return };
    let mut reader = at.reader();
    let found = at.read(&mut reader, Owner::Shown);
    let Reading::Done(index, unread) = found else { panic!("{found:?}") };
    assert_eq!((index.len(), unread), (34, 0));
    let inside = entry(&index, &at, "private/inside.txt");
    assert_eq!((index.size(inside), index.perm(inside).uid), (5, 4242));
    assert!(index.is_network(inside) && index.is_network(0));
    let sees = |index: &Index, uid: u32| {
        let seen = index.visible_to(uid, &[uid]);
        ["a.txt", "private/inside.txt"].map(|path| index.is_visible(&seen, entry(index, &at, path)))
    };
    assert_eq!((sees(&index, 7), sees(&index, 4242), sees(&index, 0)), ([true, false], [true; 2], [true; 2]));
    // As one account's: all of it is that account's to see, and nobody else's but root's.
    let Reading::Done(index, _) = at.read(&mut reader, Owner::Only { uid: 7, gid: 8 }) else { panic!() };
    assert_eq!(index.perm(0), Perm { uid: 7, gid: 8, mode: 0o700 });
    assert_eq!((sees(&index, 7), sees(&index, 4242), sees(&index, 0)), ([true; 2], [false; 2], [true; 2]));
    // More than there is room for.
    let small = Room { entries: 33, text: 100_000 };
    let point = at.point();
    let point = point.as_os_str().as_bytes();
    assert!(matches!(reader.read(point, Owner::Shown, small, PATIENCE), Reading::TooLarge));
    let small = Room { entries: 100, text: 100 };
    assert!(matches!(reader.read(point, Owner::Shown, small, PATIENCE), Reading::TooLarge));
    assert!(matches!(at.read(&mut reader, Owner::Shown), Reading::Done(..)));
}

#[test]
fn a_server_that_stops_answering_is_given_up_on_and_read_again_later() {
    let Some(at) = StandIn::mount("silent") else { return };
    let mut reader = at.reader();
    at.silent(true);
    let started = Instant::now();
    // The kernel does not let go of the reading, so it cannot be killed.
    let first = at.read(&mut reader, Owner::Shown);
    assert!(matches!(first, Reading::Stuck), "{first:?}");
    assert!(started.elapsed() < Duration::from_secs(20));
    let started = Instant::now();
    assert!(matches!(at.read(&mut reader, Owner::Shown), Reading::Stuck), "no second one is started");
    assert!(started.elapsed() < Duration::from_secs(1));
    at.silent(false);
    std::thread::sleep(Duration::from_secs(1));
    let again = at.read(&mut reader, Owner::Shown);
    assert!(matches!(&again, Reading::Done(index, 0) if index.len() == 34), "{again:?}");
    // The same in the middle of a reading: what was read so far is not taken for the whole.
    at.silent_halfway();
    let halfway = at.read(&mut reader, Owner::Shown);
    assert!(matches!(halfway, Reading::Stuck), "{halfway:?}");
    at.silent(false);
    std::thread::sleep(Duration::from_secs(1));
    assert!(matches!(at.read(&mut reader, Owner::Shown), Reading::Done(index, 0) if index.len() == 34));
}

#[test]
fn only_what_is_mounted_is_read() {
    let Some(at) = StandIn::mount("gone") else { return };
    let mut reader = at.reader();
    assert!(Command::new("fusermount3").arg("-u").arg(at.point()).status().unwrap().success());
    // The folder it was on is this machine's own.
    let found = at.read(&mut reader, Owner::Shown);
    assert!(matches!(&found, Reading::Failed(why) if why == "it is not mounted"), "{found:?}");
}

/// A mount that is left out must not hold up the scan of the folder it is in.
#[test]
fn a_silent_mount_does_not_hold_up_a_scan() {
    let Some(at) = StandIn::mount("scan") else { return };
    at.silent(true);
    let (top, point) = (at.dir.join("tree"), at.point());
    let mountinfo = format!(
        "1 0 0:1 / {} rw - xfs none rw\n2 1 0:2 / {} rw - fuse.standin stand-in rw\n",
        top.display(),
        point.display()
    );
    let (done, wait) = std::sync::mpsc::channel();
    std::thread::spawn(move || {
        let found = everywhere_core::machine::index_mounts_with_policies(
            &mountinfo,
            &Default::default(),
            None,
            &Policies::default(),
        );
        let (index, _) = found.unwrap();
        let folder = index.find_paths(&[point.as_os_str().as_bytes()])[0].unwrap();
        assert!(index.is_dir(folder) && index.is_away(folder));
        assert_eq!(index.stamps(folder), Default::default());
        let _ = done.send(index.len());
    });
    assert_eq!(wait.recv_timeout(Duration::from_secs(10)).expect("the scan hangs"), 3);
}
