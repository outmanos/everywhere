//! Options > Indexes > NTFS and ReFS: a volume's USN journal. `--usn-journal X: enable MAX_KB DELTA_KB` and
//! `--usn-journal X: disable` turn it on with its sizes or off; the window runs them elevated when Apply changes
//! them. A backend that can read the volume (one running as administrator) loads what the journal holds into the
//! recent changes ("Load USN Journal into the Recent Changes database").

use std::io;
use std::path::{Path, PathBuf};

use everywhere_core::proto::{JOURNAL_CREATED, JOURNAL_DELETED, JOURNAL_MODIFIED};
use everywhere_core::savefile;

use crate::local::Journal;

/// `--usn-journal X: enable MAX_KB DELTA_KB` or `--usn-journal X: disable`.
pub(crate) fn command(mut args: impl Iterator<Item = std::ffi::OsString>) -> io::Result<()> {
    let invalid = |what: &str| io::Error::new(io::ErrorKind::InvalidInput, what.to_owned());
    let mut next = || args.next().and_then(|a| a.into_string().ok());
    let volume = next().ok_or_else(|| invalid("expected a volume such as C:"))?;
    if volume.len() < 2 || !volume.as_bytes()[0].is_ascii_alphabetic() || volume.as_bytes()[1] != b':' {
        return Err(invalid("expected a volume such as C:"));
    }
    let volume = PathBuf::from(&volume[..2]);
    match next().as_deref() {
        Some("enable") => {
            let kb = |text: Option<String>| text.and_then(|t| t.parse::<u64>().ok()).filter(|&k| k > 0);
            let max = kb(next()).ok_or_else(|| invalid("expected the maximum size in KB"))?;
            let delta = kb(next()).ok_or_else(|| invalid("expected the allocation delta in KB"))?;
            everywhere_sys::usn_create(&volume, max << 10, delta << 10)
        }
        Some("disable") => everywhere_sys::usn_delete(&volume),
        _ => Err(invalid("expected enable or disable")),
    }
}

/// What a record's change is in the Index Journal's words, once it is complete (its close record).
fn action(reason: u32) -> Option<u8> {
    if reason & everywhere_sys::USN_CLOSE == 0 {
        return None;
    }
    Some(
        if reason & everywhere_sys::USN_FILE_DELETE != 0 || reason & everywhere_sys::USN_RENAME_OLD_NAME != 0
        {
            JOURNAL_DELETED
        } else if reason & everywhere_sys::USN_FILE_CREATE != 0
            || reason & everywhere_sys::USN_RENAME_NEW_NAME != 0
        {
            JOURNAL_CREATED
        } else {
            JOURNAL_MODIFIED
        },
    )
}

/// A change the journal holds, for the recent changes: its action, when (a FILETIME), and its path (`X:\folder\name`).
pub(crate) type RecentChange = (u8, i64, PathBuf);

/// What `volume`'s journal holds (at most `max` records, the newest kept), each change at its own time and with its
/// path: the folder it was in, by its id, and its name. A change whose folder is gone is left out. Who may see each is
/// for the caller to decide (the service filters for the user who asked).
pub(crate) fn recent_changes(volume: &Path, max: usize) -> io::Result<Vec<RecentChange>> {
    let Some(usn) = everywhere_sys::usn_query(volume)? else { return Ok(Vec::new()) };
    let (records, _) = everywhere_sys::usn_read(volume, &usn, 0, 4_000_000)?;
    let mut folders = std::collections::HashMap::new();
    let mut out = Vec::new();
    let start = records.len().saturating_sub(max * 4);
    for record in &records[start..] {
        let Some(action) = action(record.reason) else { continue };
        let folder = folders
            .entry(record.parent_id)
            .or_insert_with(|| everywhere_sys::usn_path(volume, record.parent_id).ok())
            .clone();
        let Some(folder) = folder else { continue };
        out.push((action, record.time, folder.join(&record.name)));
    }
    Ok(out)
}

/// Adds changes to the recent changes, each at its own time.
pub(crate) fn add_recent(journal: &mut Journal, changes: &[RecentChange]) {
    for (action, time, path) in changes {
        let bytes: Vec<u8> = path.to_string_lossy().replace('\\', "/").into_bytes();
        journal.add_at(*action, &bytes, *time);
    }
}

/// Adds what `volume`'s journal holds to `journal` (`recent_changes`); says how many were added.
#[cfg_attr(not(test), allow(dead_code))]
pub(crate) fn load_recent_changes(volume: &Path, journal: &mut Journal, max: usize) -> io::Result<usize> {
    let changes = recent_changes(volume, max)?;
    add_recent(journal, &changes);
    Ok(changes.len())
}

/// How far a volume's journal has been read into the index: the journal's id and the next record to read.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub(crate) struct Position {
    pub id: u64,
    pub next: i64,
}

/// The positions kept beside the saved index (`index-*.usn`), and the config they were kept under: a restart replays
/// the journals from there instead of reading the drives again, while the settings are the same.
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub(crate) struct Positions {
    pub config: u64,
    /// The settings the drives' parts of the index depend on (`drives_hash`); 0 in a file kept before it was.
    pub drives: u64,
    /// By drive, as `c:`.
    pub volumes: std::collections::BTreeMap<String, Position>,
}

impl Positions {
    const HEAD: &str = "positions 2\n";

    pub(crate) fn load(path: &Path) -> Option<Self> {
        let text = String::from_utf8(savefile::load(path, 1 << 20).ok()?).ok()?;
        let mut out = Positions::default();
        // Without it the index was kept while changes in folders the user cannot list were left out (#461): not brought
        // up to date, but read again once.
        let text = text.strip_prefix(Self::HEAD)?;
        for line in text.lines() {
            let mut words = line.split_whitespace();
            match (words.next(), words.next(), words.next()) {
                (Some("config"), Some(hash), None) => out.config = u64::from_str_radix(hash, 16).ok()?,
                (Some("drives"), Some(hash), None) => out.drives = u64::from_str_radix(hash, 16).ok()?,
                (Some(drive), Some(id), Some(next)) => {
                    out.volumes.insert(
                        drive.to_lowercase(),
                        Position { id: id.parse().ok()?, next: next.parse().ok()? },
                    );
                }
                _ => return None,
            }
        }
        Some(out)
    }

    pub(crate) fn save(&self, path: &Path) -> io::Result<()> {
        let mut text = format!("{}config {:016x}\ndrives {:016x}\n", Self::HEAD, self.config, self.drives);
        for (drive, p) in &self.volumes {
            text += &format!("{drive} {} {}\n", p.id, p.next);
        }
        savefile::save(path, |out| out.write_all(text.as_bytes()))
    }
}

/// A fingerprint of the config file's text (FNV-1a): a restart with other settings reads the drives again.
pub(crate) fn config_hash(text: &str) -> u64 {
    text.bytes().fold(0xcbf2_9ce4_8422_2325, |h, b| (h ^ u64::from(b)).wrapping_mul(0x100_0000_01b3))
}

/// A fingerprint of the settings the drives' parts of the index depend on: the config without the lines that only
/// concern other parts or other work (folders, file lists, network indexes, properties, the journal, fast sorts, the
/// servers). Fast reindexing: when only those changed, a drive keeps its part of the saved index.
pub(crate) fn drives_hash(text: &str) -> u64 {
    const ELSEWHERE: &[&str] = &[
        "folder",
        "file-list",
        "network-index",
        "fast-sort",
        "journal",
        "journal-max-size",
        "recent-changes",
        "filelist-properties",
        "indexed-properties",
    ];
    let kept: String = text
        .lines()
        .map(str::trim)
        .filter(|line| !line.is_empty() && !line.starts_with('#'))
        .filter(|line| {
            let key = line.split('=').next().unwrap_or("").trim();
            !ELSEWHERE.contains(&key)
                && !key.starts_with("property-")
                && !key.starts_with("properties-")
                && !key.starts_with("http-")
                && !key.starts_with("etp-")
        })
        .map(|line| format!("{line}\n"))
        .collect();
    // Never 0, which stands for "not kept".
    config_hash(&kept) | 1
}

/// The drive a watched root stands for, as `c:`, when the root is a whole volume (`C:\`); a journal covers volumes.
pub(crate) fn drive_of_root(root: &Path) -> Option<String> {
    let text = root.to_string_lossy().replace('/', "\\");
    let bytes = text.as_bytes();
    (bytes.len() <= 3 && bytes.len() >= 2 && bytes[0].is_ascii_alphabetic() && bytes[1] == b':')
        .then(|| text[..2].to_lowercase())
}

/// The paths a batch of records changed, in order, once each: whether it may be a folder made or moved in (whose
/// contents nothing else describes), and the path. A rename's old name counts at once (it has no close record); the
/// rest once the record closes. A path whose folder is gone is left out: the folder's own record takes it out.
pub(crate) fn changed_paths(volume: &Path, records: &[everywhere_sys::UsnRecord]) -> Vec<(bool, PathBuf)> {
    let mut folders = std::collections::HashMap::new();
    let mut seen: std::collections::HashMap<PathBuf, usize> = std::collections::HashMap::new();
    let mut out: Vec<(bool, PathBuf)> = Vec::new();
    for record in records {
        let old_name = record.reason & everywhere_sys::USN_RENAME_OLD_NAME != 0;
        // A write to a file that stays open (a log, a download) is recorded at once, and again only at the close: its
        // size is taken from that first record too, as Everything shows it (#97).
        let written = record.reason & everywhere_sys::USN_DATA_CHANGE != 0
            && record.reason & everywhere_sys::USN_FILE_DELETE == 0;
        if !old_name && !written && record.reason & everywhere_sys::USN_CLOSE == 0 {
            continue;
        }
        let Some(folder) = folders
            .entry(record.parent_id)
            .or_insert_with(|| everywhere_sys::usn_path(volume, record.parent_id).ok())
            .clone()
        else {
            continue;
        };
        let made = !old_name
            && record.reason & (everywhere_sys::USN_FILE_CREATE | everywhere_sys::USN_RENAME_NEW_NAME) != 0
            && record.attributes & 0x10 != 0;
        let path = folder.join(&record.name);
        match seen.get(&path) {
            Some(&at) => out[at].0 |= made,
            None => {
                seen.insert(path.clone(), out.len());
                out.push((made, path));
            }
        }
    }
    out
}

/// The renames and moves in a batch of records, as (old path, new path): a file's old-name record paired with the
/// next new-name record of the same file. A pair whose folder is gone is left out.
pub(crate) fn renames(volume: &Path, records: &[everywhere_sys::UsnRecord]) -> Vec<(PathBuf, PathBuf)> {
    let mut folders = std::collections::HashMap::new();
    let mut folder_of =
        |id: u128| folders.entry(id).or_insert_with(|| everywhere_sys::usn_path(volume, id).ok()).clone();
    let mut old: std::collections::HashMap<u128, PathBuf> = std::collections::HashMap::new();
    let mut out = Vec::new();
    for record in records {
        if record.reason & everywhere_sys::USN_RENAME_OLD_NAME != 0 {
            if let Some(folder) = folder_of(record.parent_id) {
                old.insert(record.file_id, folder.join(&record.name));
            }
        } else if record.reason & everywhere_sys::USN_RENAME_NEW_NAME != 0
            && let Some(from) = old.remove(&record.file_id)
            && let Some(folder) = folder_of(record.parent_id)
        {
            out.push((from, folder.join(&record.name)));
        }
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn positions_are_kept_and_read_back() {
        let path = std::env::temp_dir().join(format!("everywhere-usn-positions-{}.usn", std::process::id()));
        let mut positions = Positions { config: config_hash("folder = C:\\x\n"), ..Default::default() };
        positions.volumes.insert("c:".into(), Position { id: 0x01d9_0000_1234, next: 987_654_321 });
        positions.volumes.insert("d:".into(), Position { id: 7, next: 0 });
        positions.save(&path).unwrap();
        assert_eq!(Positions::load(&path), Some(positions.clone()));
        // One digit of a number is another one: it would be believed, and changes be missed.
        let whole = std::fs::read(&path).unwrap();
        let text = String::from_utf8_lossy(&whole[..whole.len() - savefile::END_LEN]).into_owned();
        let mut other = whole.clone();
        other[text.find("987").unwrap()] = b'8';
        std::fs::write(&path, other).unwrap();
        assert_eq!(Positions::load(&path), None, "a changed file is not used");
        std::fs::write(&path, &text).unwrap();
        assert_eq!(Positions::load(&path), Some(positions), "one from before the checksum is");
        std::fs::write(&path, "config zz\n").unwrap();
        assert_eq!(Positions::load(&path), None, "a damaged file is not used");
        std::fs::remove_file(&path).unwrap();
        assert_ne!(config_hash("a"), config_hash("b"));
        assert_eq!(drive_of_root(Path::new("C:\\")), Some("c:".into()));
        assert_eq!(drive_of_root(Path::new("d:")), Some("d:".into()));
        assert_eq!(drive_of_root(Path::new("C:\\Users")), None);
    }

    #[test]
    fn a_record_is_a_journal_change_once_it_is_closed() {
        use everywhere_sys::{
            USN_CLOSE, USN_DATA_CHANGE, USN_FILE_CREATE, USN_FILE_DELETE, USN_RENAME_NEW_NAME,
            USN_RENAME_OLD_NAME,
        };
        assert_eq!(action(USN_FILE_CREATE), None, "not complete until closed");
        assert_eq!(action(USN_FILE_CREATE | USN_DATA_CHANGE | USN_CLOSE), Some(JOURNAL_CREATED));
        assert_eq!(action(USN_FILE_DELETE | USN_CLOSE), Some(JOURNAL_DELETED));
        assert_eq!(action(USN_RENAME_OLD_NAME | USN_CLOSE), Some(JOURNAL_DELETED));
        assert_eq!(action(USN_RENAME_NEW_NAME | USN_CLOSE), Some(JOURNAL_CREATED));
        assert_eq!(action(USN_DATA_CHANGE | USN_CLOSE), Some(JOURNAL_MODIFIED));
        for bad in [
            vec![],
            vec!["--x"],
            vec!["C:", "maybe"],
            vec!["C:", "enable", "0", "1"],
            vec!["C:", "enable", "8"],
        ] {
            assert!(command(bad.into_iter().map(std::ffi::OsString::from)).is_err());
        }
    }

    /// On the test volume (tools/usn-test.ps1, as administrator): the command turns the journal on with its sizes, a
    /// file made there is loaded into the recent changes with its path and time, and the command turns it off.
    #[test]
    #[ignore = "needs an administrator and a test volume: tools/usn-test.ps1"]
    fn the_command_and_the_recent_changes_on_a_test_volume() {
        // Without a test volume there is nothing to try: tools/usn-test.ps1 sets one and reports what passed.
        let Ok(volume) = std::env::var("EVERYWHERE_USN_TEST_VOLUME") else {
            eprintln!("no EVERYWHERE_USN_TEST_VOLUME: skipped");
            return;
        };
        let args = |list: &[&str]| list.iter().map(std::ffi::OsString::from).collect::<Vec<_>>().into_iter();
        // ReFS keeps at least 32 MB and has no allocation delta (it reports 0); NTFS takes both as asked.
        command(args(&[&volume, "enable", "65536", "16384"])).unwrap();
        let usn = everywhere_sys::usn_query(Path::new(&volume)).unwrap().expect("on");
        let letter = volume.chars().next().unwrap_or('C').to_ascii_uppercase();
        let refs = everywhere_sys::volume_roots().unwrap_or_default().iter().any(|v| {
            v.root.to_string_lossy().starts_with(letter) && v.filesystem.eq_ignore_ascii_case("ReFS")
        });
        assert!(
            usn.maximum_size == 65536 << 10 && usn.allocation_delta == if refs { 0 } else { 16384 << 10 },
            "the sizes asked for; the volume (ReFS {refs}) has {usn:?}"
        );
        let folder = PathBuf::from(format!("{volume}\\recent-{}", std::process::id()));
        std::fs::create_dir_all(&folder).unwrap();
        std::fs::write(folder.join("recent.txt"), b"x").unwrap();
        let before = crate::local::now_filetime();
        let mut journal = Journal::default();
        let added = load_recent_changes(Path::new(&volume), &mut journal, 10_000).unwrap();
        let wanted = folder.join("recent.txt").to_string_lossy().replace('\\', "/").to_lowercase();
        let entry = journal
            .entries
            .iter()
            .find(|e| {
                String::from_utf8_lossy(&e.path).to_lowercase() == wanted && e.action == JOURNAL_CREATED
            })
            .unwrap_or_else(|| panic!("{added} loaded, {wanted} not among them"));
        assert!(
            entry.time > before - 600 * 10_000_000 && entry.time <= crate::local::now_filetime(),
            "its own time"
        );
        command(args(&[&volume, "disable"])).unwrap();
        assert_eq!(everywhere_sys::usn_query(Path::new(&volume)).unwrap(), None);
        std::fs::remove_dir_all(folder).unwrap();
    }
}
