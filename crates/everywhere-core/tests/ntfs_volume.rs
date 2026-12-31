//! The file table of a mounted volume against a walk of its folders, entry by entry. Needs an administrator and changes
//! nothing: tools/ntfs-volume-test.ps1 runs it. EVERYWHERE_NTFS_VOLUME names the drive.
#![cfg(windows)]

use std::collections::{BTreeMap, HashMap, HashSet};
use std::path::Path;

use everywhere_core::ntfs::read_volume;
use everywhere_core::{Index, WalkOptions, walk_current_thread};

type Entry = (u64, i64, i64, u32, u8, i64);

fn entries(index: &Index) -> HashMap<String, Entry> {
    (0..index.len() as u32)
        .map(|id| {
            let s = index.stamps(id);
            (
                index.path_lossy(id),
                (index.size(id), index.mtime(id), s.created, s.attrs, index.flags(id), s.accessed),
            )
        })
        .collect()
}

#[test]
#[ignore = "needs an administrator; run by tools/ntfs-volume-test.ps1"]
fn the_file_table_has_what_the_walk_has() {
    let root = std::env::var("EVERYWHERE_NTFS_VOLUME").unwrap_or_else(|_| "C:\\".into());
    let root = Path::new(&root);
    everywhere_sys::enable_backup_privilege().unwrap();
    let options = WalkOptions::default();
    // A file made just before is in it: Windows writes what it holds in memory first.
    let probe =
        Path::new(&std::env::var("SystemRoot").unwrap()).join("Temp").join("everywhere-table-probe.txt");
    let same_drive = probe.starts_with(root);
    std::fs::write(&probe, b"seven b").unwrap();
    let started =
        std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_nanos() / 100;
    let started = started as i64 + 116_444_736_000_000_000;
    let (table, stats) = read_volume(root, &options, u64::MAX).unwrap();
    std::fs::remove_file(&probe).unwrap();
    println!("table: {stats:?}, {} bytes", table.index_bytes());
    let (walked, walk) = walk_current_thread(root, &options, u64::MAX).unwrap();
    println!("walk: {walk:?}, {} bytes", walked.index_bytes());
    let (table, walked) = (entries(&table), entries(&walked));
    if same_drive {
        let name = probe.to_string_lossy().replacen(r"C:\", "C:/", 1);
        let found = table.iter().find(|(path, _)| path.eq_ignore_ascii_case(&name));
        assert_eq!(found.map(|(_, entry)| entry.0), Some(7), "{name}");
    }
    // A program from a package (the test's shell can be one) sees the files it keeps in its package's folder as if they were
    // in AppData itself: the walk has those twice, the table once and in their real place.
    let mut kept = HashSet::new();
    for path in table.keys() {
        if let Some((user, rest)) = path.split_once(r"\AppData\Local\Packages\")
            && let Some((_, rest)) = rest.split_once(r"\LocalCache\")
        {
            kept.insert(format!(r"{user}\AppData\{rest}").to_lowercase());
        }
    }
    let own = |path: &str| kept.contains(&path.to_lowercase());
    let (mut missing, mut flags) = (0, 0);
    let mut kinds: BTreeMap<String, Vec<String>> = BTreeMap::new();
    let mut note = |kind: String, what: String| kinds.entry(kind).or_default().push(what);
    for (path, t) in &table {
        let Some(w) = walked.get(path) else {
            let now = std::fs::symlink_metadata(path).map(|_| ()).map_err(|e| e.kind());
            note(format!("only in the table, now {now:?}"), path.clone());
            continue;
        };
        if t.0 != w.0 {
            note("size".into(), format!("{path}: table {} walk {}", t.0, w.0));
        }
        if t.1 != w.1 {
            note("changed date".into(), format!("{path}: table {} walk {}", t.1, w.1));
        }
        if t.2 != w.2 {
            note("created date".into(), format!("{path}: table {} walk {}", t.2, w.2));
        }
        if t.3 != w.3 {
            note(
                format!("attributes: table {:#x} more, walk {:#x} more", t.3 & !w.3, w.3 & !t.3),
                path.clone(),
            );
        }
        if t.4 != w.4 {
            flags += usize::from(!own(path));
            note(format!("flags: table {:#x} walk {:#x}", t.4, w.4), path.clone());
        }
        if t.5 != w.5 {
            note("accessed date".into(), path.clone());
        }
    }
    for path in walked.keys().filter(|path| !table.contains_key(*path)) {
        let now = std::fs::symlink_metadata(path).map(|_| ()).map_err(|e| e.kind());
        let later = walked[path].2 > started;
        missing += usize::from(now.is_ok() && !later && !own(path));
        note(
            format!(
                "only in the walk, now {now:?}, made later {later}, in the package's folder {}",
                own(path)
            ),
            path.clone(),
        );
    }
    for (kind, mut all) in kinds {
        all.sort();
        println!("{kind}: {}", all.len());
        for one in all.iter().step_by((all.len() / 6).max(1)).take(7) {
            println!("    {one}");
        }
    }
    assert_eq!((missing, flags), (0, 0), "entries the table lacks, and entries of another kind");
}
