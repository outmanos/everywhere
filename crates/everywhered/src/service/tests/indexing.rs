//! What gets into the index: mounts, file lists, network mounts, exclusions; and the journal of changes.

use super::*;

/// #136: a list names a real file in a folder the caller may not enter. They get what the list says about it and
/// nothing from the file, whatever they search for, and nothing new in the folder shows through the list.
#[test]
fn a_file_list_in_the_index_tells_nothing_about_the_files_it_names() {
    use std::os::unix::fs::PermissionsExt;
    let dir = std::env::temp_dir().join(format!("everywhered-listed-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&dir);
    std::fs::create_dir(&dir).unwrap();
    let pdf = "%PDF-1.4\n1 0 obj\n<< /Type /Pages /Count 7 >>\nendobj\n%%EOF\nneedle\n";
    std::fs::write(dir.join("a.pdf"), pdf).unwrap();
    std::fs::hard_link(dir.join("a.pdf"), dir.join("b.pdf")).unwrap();
    std::fs::set_permissions(&dir, std::fs::Permissions::from_mode(0o700)).unwrap();
    let me = std::fs::metadata(&dir).unwrap();
    let (owner, bob): (Caller, Caller) = ((me.uid(), vec![me.gid()]), (4_000_002, vec![4_000_002]));
    let at = |name: &str| dir.join(name).to_string_lossy().into_owned();
    // The size is the file's own, so nothing is refused only because the list is out of date.
    let list = filelist::parse(
        "bob.efu",
        format!("Filename,Size\n{},{}\n{},3\n", at("a.pdf"), pdf.len(), at("gone.txt")).as_bytes(),
    )
    .unwrap();
    let rights = everywhere_core::ListRights {
        folders: Vec::new(),
        file: (Perm { uid: bob.0, gid: bob.0, mode: 0o600 }, None),
    };
    let machine = everywhere_core::walk(&dir, &everywhere_core::WalkOptions::default()).unwrap().0;
    let index = machine.with_list(0, &list.index, rights).unwrap();
    let (state, storage) = state_for_test(index, "listed-state");
    while state.read_properties() {}
    let find = |who: &Caller, query: &str| {
        let mut limits = Limits::DEFAULT;
        paths(state.answer(
            Request::Search {
                query: query.into(),
                flags: FRESH | PROPS,
                sort: SortKey::Path.code(),
                utc_offset: 0,
                offset: 0,
                limit: 20,
                match_options: 0,
            },
            who,
            &mut None,
            &mut limits,
        ))
    };
    assert_eq!(find(&bob, "file:"), [at("a.pdf"), at("gone.txt")], "what the list has");
    assert_eq!(find(&owner, "file:"), [at("a.pdf"), at("b.pdf")], "not Bob's list");
    for reads in ["content:needle", "page-count:7", "hardlinkcount:2", "size-on-disk:>0"] {
        let query = format!("file: {reads}");
        assert_eq!(find(&owner, &query), [at("a.pdf"), at("b.pdf")], "{reads}");
        assert!(find(&bob, &query).is_empty(), "{reads}");
        // Root sees both rows, and only the machine's is read.
        assert_eq!(find(&(0, vec![0]), &query), [at("a.pdf"), at("b.pdf")], "{reads}");
    }
    // A file made in the folder, and one at a path that only the list had until now.
    let up = |name: &str| everywhere_core::Change::Upsert {
        path: at(name).into_bytes(),
        size: 9,
        mtime: 0,
        flags: 0,
        perm: Perm { uid: owner.0, gid: owner.1[0], mode: 0o600 },
        stamps: everywhere_core::Stamps::default(),
    };
    state.apply(&[up("secret.txt"), up("gone.txt")]);
    assert_eq!(find(&bob, "file:"), [at("a.pdf"), at("gone.txt")]);
    assert_eq!(find(&bob, "size:9"), Vec::<String>::new());
    assert_eq!(find(&owner, "size:9"), [at("gone.txt"), at("secret.txt")]);
    let journal = |who: &Caller| {
        let (mut held, mut limits) = (None, Limits::DEFAULT);
        let request = Request::Journal { action: 0, query: String::new(), before: 0, after: 0, limit: 100 };
        match state.answer(request, who, &mut held, &mut limits) {
            Response::Journal(entries) => entries.len(),
            other => panic!("not a journal: {other:?}"),
        }
    };
    assert_eq!((journal(&owner), journal(&bob)), (2, 0));
    // The mount goes away: the machine's entries go, the list stays, still for Bob alone.
    state.drop_mounts(&[dir.to_string_lossy().into_owned().into_bytes()]);
    assert_eq!(find(&bob, "file:"), [at("a.pdf"), at("gone.txt")]);
    assert!(find(&owner, "file:").is_empty());
    std::fs::remove_dir_all(dir).unwrap();
    std::fs::remove_dir_all(storage).unwrap();
}

/// #137: a network mount comes, is read again, outlives rescans and a restart, and goes; it is shown to whom it
/// says or to one account alone, and nothing on it is opened for anybody.
#[test]
fn a_network_mount_is_kept_and_nothing_on_it_is_opened() {
    use crate::mountreader::in_this_process;
    use std::os::unix::fs::PermissionsExt;
    let dir = std::env::temp_dir().join(format!("everywhered-share-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&dir);
    let (disk, nas) = (dir.join("disk"), dir.join("disk/nas"));
    std::fs::create_dir_all(nas.join("private")).unwrap();
    let pdf = "%PDF-1.4\n1 0 obj\n<< /Type /Pages /Count 7 >>\nendobj\n%%EOF\nneedle\n";
    for file in ["local.pdf", "nas/a.pdf", "nas/private/b.pdf"] {
        std::fs::write(disk.join(file), pdf).unwrap();
    }
    for (folder, mode) in [(&nas, 0o755), (&nas.join("private"), 0o700)] {
        std::fs::set_permissions(folder, std::fs::Permissions::from_mode(mode)).unwrap();
    }
    let meta = std::fs::metadata(&dir).unwrap();
    let me: Caller = (meta.uid(), vec![meta.gid()]);
    let (bob, root): (Caller, Caller) = ((4_000_002, vec![4_000_002]), (0, vec![0]));
    let point = nas.as_os_str().as_bytes().to_vec();
    let local = format!("1 0 0:1 / {} rw - xfs none rw\n", disk.display());
    let mounted = format!("{local}2 1 0:2 / {} rw - nfs4 nas:/x rw\n", nas.display());
    let mut policies = Policies::default();
    policies.set(&format!("volume:{}:include", nas.display()), "yes").unwrap();
    let index = index_mounts_with_policies(&mounted, &RawDevices::new(), None, &policies).unwrap().0;
    let (mut state, storage) = state_for_test(index, "share-state");
    state.filesystem_policies = policies;
    state.network_owners.insert(point.clone(), Owner::Shown);
    let find = |state: &State, who: &Caller, query: &str| {
        let request = Request::Search {
            query: query.into(),
            flags: FRESH | PROPS,
            sort: SortKey::Path.code(),
            utc_offset: 0,
            offset: 0,
            limit: 20,
            match_options: 0,
        };
        let found = paths(state.answer(request, who, &mut None, &mut Limits::DEFAULT.clone()));
        let top = format!("{}/", disk.display());
        found.iter().map(|path| path.strip_prefix(&top).unwrap_or("").to_owned()).collect::<Vec<_>>()
    };
    let until = |what: &dyn Fn() -> bool| {
        let started = Instant::now();
        while !what() {
            assert!(started.elapsed() < Duration::from_secs(20), "it does not happen");
            std::thread::sleep(Duration::from_millis(20));
        }
    };
    let state = Arc::new(state);
    state.follow_network(&mounted);
    assert_eq!(find(&state, &root, "nas"), ["nas"], "the folder it is on, before it is read");
    let keeper = state.clone();
    let (at, from) = (point.clone(), nas.clone());
    std::thread::spawn(move || keeper.keep_network(&at, in_this_process(from), Patience::DEFAULT));
    let all = ["local.pdf", "nas/a.pdf", "nas/private/b.pdf"];
    until(&|| find(&state, &root, "file:").len() == 3);
    assert_eq!(find(&state, &root, "folder: nas"), ["nas"], "once");
    assert_eq!(find(&state, &bob, "file:"), all[..2]);
    assert_eq!(find(&state, &me, "file:"), all);
    while state.read_properties() {}
    for reads in ["content:needle", "page-count:7", "hardlinkcount:1", "size-on-disk:>0", "crc32:fa2536ad"] {
        for who in [&me, &root] {
            let found = find(&state, who, &format!("file: {reads}"));
            assert!(found.iter().all(|file| file == "local.pdf"), "{reads}: {found:?}");
        }
    }
    for reads in ["content:needle", "crc32:fa2536ad"] {
        assert_eq!(find(&state, &root, &format!("file: {reads}")), ["local.pdf"]);
    }
    // A new file there is found when somebody asks for the mount to be read again.
    std::fs::write(nas.join("new.txt"), b"x").unwrap();
    let again = Request::RescanMount { mount_point: point.clone() };
    let done = state.answer(again, &bob, &mut None, &mut Limits::DEFAULT.clone());
    assert!(matches!(done, Response::Done));
    until(&|| find(&state, &bob, "file:") == ["local.pdf", "nas/a.pdf", "nas/new.txt"]);
    // The disks are read again, all of them and the one the mount is on. It stays, and stays marked.
    for all in [true, false] {
        if all {
            state.rescan(&mounted, &RawDevices::new()).unwrap();
        } else {
            let disk = disk.as_os_str().as_bytes();
            state.rescan_mount(&mounted, &RawDevices::new(), disk).unwrap();
        }
        assert_eq!(find(&state, &root, "file:").len(), 4);
        assert_eq!(find(&state, &root, "folder: nas"), ["nas"]);
        assert_eq!(state.read().index.network_trees().len(), 1);
    }
    // What the next start makes of the saved index: it stays with who may see it, unless that changed.
    state.save().unwrap();
    let start = |owner: Option<Owner>, mountinfo: &str| {
        let mut index = Index::load(&state.index_file).unwrap();
        let network = network_mounts(mountinfo, &state.filesystem_policies);
        index.mark_network(std::slice::from_ref(&point));
        let owners = owner.map(|owner| (point.clone(), owner)).into_iter().collect();
        without_others_mounts(index, &network, &owners).network_trees().len()
    };
    let only = Owner::Only { uid: bob.0, gid: bob.0 };
    assert_eq!(start(Some(Owner::Shown), &mounted), 1);
    assert_eq!((start(Some(only), &mounted), start(None, &mounted), start(Some(only), &local)), (0, 0, 0));
    // Unmounted: gone, and a reading that was under way is not taken.
    let (mount, entries) = {
        let live = state.read();
        let entries = live.index.without(&|id| !live.index.is_network(id));
        (lock(&state.network)[0].clone(), entries)
    };
    state.follow_network(&local);
    assert_eq!(find(&state, &root, "file:"), ["local.pdf"]);
    state.put_network(&point, Some((&mount, entries)));
    assert_eq!(find(&state, &root, "file:"), ["local.pdf"]);
    // Mounted again, it is read again at once. A mount whose permissions decide nothing is not.
    state.follow_network(&mounted);
    until(&|| find(&state, &root, "file:").len() == 4);
    let open = mounted.replace("nfs4 nas:/x rw", "cifs //nas/x rw,noperm");
    state.follow_network(&open);
    std::thread::sleep(Duration::from_millis(500));
    assert_eq!(find(&state, &root, "file:"), ["local.pdf"]);
    std::fs::remove_dir_all(dir).unwrap();
    std::fs::remove_dir_all(storage).unwrap();
}

/// #136: a list comes, changes, gets another reader and goes, while the rest of the index stays in order.
#[test]
fn a_file_list_comes_and_goes_with_the_rest_of_the_index_in_order() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    for name in ["d.txt", "b.txt", "f.txt"] {
        b.push(name.as_bytes(), root, 1, 0, 0).unwrap();
    }
    let (mut state, dir) = state_for_test(b.build(), "list-steps");
    state.fields.file_lists = vec!["/lists/one.efu".into()];
    let (ann, bob): (Caller, Caller) = ((1001, vec![1001]), (1002, vec![1002]));
    let search = |flags| Request::Search {
        query: "txt".into(),
        flags,
        sort: SortKey::Name.code(),
        utc_offset: 0,
        offset: 0,
        limit: 20,
        match_options: 0,
    };
    let find =
        |who: &Caller| paths(state.answer(search(FRESH), who, &mut None, &mut Limits::DEFAULT.clone()));
    let put = |text: &str, uid| Step::Put {
        source: 0,
        entries: Box::new(filelist::parse("one.efu", text.as_bytes()).unwrap().index),
        rights: rights(uid),
    };
    fn rights(uid: u32) -> everywhere_core::ListRights {
        let file = Perm { uid, gid: uid, mode: 0o600 };
        everywhere_core::ListRights { folders: Vec::new(), file: (file, None) }
    }
    let real = ["/b.txt", "/d.txt", "/f.txt"];
    state.take_list(put("/x/a.txt\n/x/c.txt\n/x/g.txt\n", 1002));
    assert_eq!(find(&bob), ["/x/a.txt", "/b.txt", "/x/c.txt", "/d.txt", "/f.txt", "/x/g.txt"]);
    assert_eq!(find(&ann), real);
    // A file made on the disk after the list came, then the list changed.
    state.apply(&[everywhere_core::Change::Upsert {
        path: b"/e.txt".to_vec(),
        size: 1,
        mtime: 0,
        flags: 0,
        perm: Perm::OPEN,
        stamps: everywhere_core::Stamps::default(),
    }]);
    state.take_list(put("/x/dd.txt\n", 1002));
    assert_eq!(find(&bob), ["/b.txt", "/d.txt", "/x/dd.txt", "/e.txt", "/f.txt"]);
    // It is Ann's now. What Bob's connection still holds from before is not answered from.
    let mut held = None;
    let mut limits = Limits::DEFAULT;
    assert_eq!(paths(state.answer(search(0), &bob, &mut held, &mut limits)).len(), 5);
    state.take_list(Step::Rights { source: 0, rights: rights(1001) });
    assert_eq!(paths(state.answer(search(0), &bob, &mut held, &mut limits)).len(), 4);
    assert_eq!((find(&ann).len(), find(&bob).len()), (5, 4));
    // The saved index has the disk's entries alone, and no kept order that counts the list's.
    state.save().unwrap();
    let saved = Index::load(&state.index_file).unwrap();
    assert_eq!((saved.len(), saved.has_lists()), (5, false));
    state.take_list(Step::Gone { source: 0 });
    assert_eq!(find(&ann), ["/b.txt", "/d.txt", "/e.txt", "/f.txt"]);
    // A change to the list's file, or to a folder above it, has the lists looked at; another one does not.
    let (look, looked) = channel();
    *lock(&state.look_at_lists) = Some(look);
    state.apply(&[everywhere_core::Change::Remove { path: b"/lists/two.efu".to_vec() }]);
    assert!(looked.try_recv().is_err());
    state.apply(&[everywhere_core::Change::Remove { path: b"/lists".to_vec() }]);
    assert!(looked.try_recv().is_ok());
    std::fs::remove_dir_all(dir).unwrap();
}

/// What happens on the disk while a new index is made is in the new one, in every order.
#[test]
fn changes_made_while_an_index_is_made_are_in_it() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    for name in [&b"b.txt"[..], b"gone.txt", b"y.txt"] {
        b.push(name, root, 1, 0, 0).unwrap();
    }
    let (state, dir) = state_for_test(b.build(), "state-replace");
    let all = || {
        let caller: Caller = (1, vec![1]);
        paths(state.answer(find("txt", FRESH), &caller, &mut None, &mut Limits::DEFAULT.clone()))
    };
    state.apply(&[made("/a.txt")]);
    let epoch = state.epoch.load(Ordering::Acquire);
    state.replace_index(state.record(), |old, before, _| {
        // More than are replayed with the searches waiting, then a few.
        let many: Vec<Change> = (0..1000).map(|n| made(&format!("/m{n:04}.txt"))).collect();
        state.apply(&many);
        state.apply(&many.iter().map(|_| Change::Remove { path: b"/gone.txt".to_vec() }).collect::<Vec<_>>());
        state.apply(&[made("/x.txt")]);
        let (index, map) = old.compact_with_map();
        let kept = index.len();
        Some(ordered(index, before, &map, kept))
    });
    assert_eq!(state.epoch.load(Ordering::Acquire), epoch + 1);
    let mut want: Vec<String> = ["/a.txt", "/b.txt", "/x.txt", "/y.txt"].map(String::from).to_vec();
    want.splice(2..2, (0..46).map(|n| format!("/m{n:04}.txt")));
    let found = all();
    assert_eq!(found.len(), 50);
    assert_eq!(found[..48], want[..48]);
    assert!(state.read().recording.is_empty());
    // Nothing to put in changes nothing, and nothing is kept for it any more.
    state.replace_index(state.record(), |_, _, _| None);
    assert_eq!(state.epoch.load(Ordering::Acquire), epoch + 1);
    assert!(state.read().recording.is_empty());
    std::fs::remove_dir_all(dir).unwrap();
}

/// #361: what is replayed on the new index was changed when it was seen, not when it was replayed.
#[test]
fn a_change_keeps_its_time_when_the_index_is_replaced() {
    let mut b = IndexBuilder::new();
    b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    let (state, dir) = state_for_test(b.build(), "state-replace-recent");
    let recent = |path: &[u8]| {
        let live = state.read();
        live.index.recently_changed(live.index.find_paths(&[path])[0].unwrap())
    };
    let mut seen = (0, 0);
    // Few are replayed while the searches wait, many before.
    for (n, count) in [(0, 1), (1, 1000)] {
        let last = format!("/{n} {:04}.txt", count - 1);
        state.replace_index(state.record(), |old, before, _| {
            state.apply(&(0..count).map(|k| made(&format!("/{n} {k:04}.txt"))).collect::<Vec<_>>());
            seen = (recent(b"/0 0000.txt"), recent(last.as_bytes()));
            std::thread::sleep(std::time::Duration::from_millis(1100));
            let (index, map) = old.compact_with_map();
            let kept = index.len();
            Some(ordered(index, before, &map, kept))
        });
        assert_eq!((recent(b"/0 0000.txt"), recent(last.as_bytes())), seen);
    }
    std::fs::remove_dir_all(dir).unwrap();
}

#[test]
fn excluded_paths_never_get_into_the_index() {
    let text = "exclude-folder = /skip\nexclude-files = *.log;Thumbs.db\nexclude-hidden = yes\nseconds = 7\n";
    // The same file feeds the limits, which must not trip over the exclusion lines.
    assert_eq!(LimitConfig::parse(text).unwrap().default.time.as_secs(), 7);
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    b.push(b"keep", root, 0, 0, FLAG_DIR).unwrap();
    b.push(b"skip", root, 0, 0, FLAG_DIR).unwrap();
    let (mut state, dir) = state_for_test(b.build(), "state-exclude");
    state.excludes = Excludes::parse(text).unwrap();
    let up = |path: &str, dir: bool| everywhere_core::Change::Upsert {
        path: path.as_bytes().to_vec(),
        size: 3,
        mtime: 0,
        flags: if dir { FLAG_DIR } else { 0 },
        perm: Perm::OPEN,
        stamps: everywhere_core::Stamps::default(),
    };
    state.apply(&[
        up("/keep/a.txt", false),
        up("/keep/b.log", false),
        up("/skip/c.txt", false),
        up("/keep/.hidden", false),
        up("/keep/.cfg", true),
        up("/keep/.cfg/d.txt", false),
        up("/keep/sub", true),
        up("/keep/sub/e.txt", false),
    ]);
    let caller: Caller = (1000, vec![1000]);
    let mut held = None;
    assert_eq!(
        paths(search(&state, &caller, &mut held, "file:", SortKey::Name.code())),
        ["/keep/a.txt", "/keep/sub/e.txt"]
    );
    std::fs::remove_dir_all(dir).unwrap();
}

#[test]
fn a_page_of_the_journal_is_looked_for_in_pieces() {
    let mut journal = Journal::default();
    for n in 0..20_000 {
        journal.add(if n % 2 == 0 { 1 } else { 2 }, format!("/a/{}{n}", ["Ab", "é", "İx"][n % 3]).as_bytes());
    }
    let all = |after: u64, action: u8, wanted: &str| {
        let (mut out, mut before, mut looks) = (Vec::new(), u64::MAX, 0);
        while let Some(next) = journal.look(before, after, action, wanted, &mut out) {
            assert!(next < before);
            (before, looks) = (next, looks + 1);
        }
        (out.iter().map(|e| e.id).collect::<Vec<u64>>(), looks)
    };
    let slowly = |after: u64, action: u8, wanted: &str| -> Vec<u64> {
        let shown = |e: &&JournalEntry| String::from_utf8_lossy(&e.path).to_lowercase().contains(wanted);
        let entries =
            journal.entries.iter().rev().filter(|e| e.id > after && (action == 0 || e.action == action));
        entries.filter(shown).map(|e| e.id).collect()
    };
    for wanted in ["", "ab", "/a/ab1", "é1", "i\u{307}x", "b19999", "nothing"] {
        for (after, action) in [(0, 0), (0, 2), (19_990, 0), (12_345, 1)] {
            let (found, looks) = all(after, action, wanted);
            assert_eq!(found, slowly(after, action, wanted), "{wanted} {after} {action}");
            assert!(
                looks <= (20_000 - after as usize) / Journal::AT_ONCE + 1,
                "only what is newer is looked at"
            );
        }
    }
}

#[test]
fn journal_is_byte_bounded_persistent_and_rejects_damage() {
    let file = std::env::temp_dir().join(format!("ev-journal-persist-{}", std::process::id()));
    let mut journal = Journal { max_bytes: 52, ..Default::default() };
    journal.add(JOURNAL_CREATED, b"/aaaa");
    journal.add(JOURNAL_MODIFIED, b"/bbbb");
    journal.add(JOURNAL_DELETED, b"/cccc");
    assert_eq!(journal.entries.len(), 2);
    assert_eq!(journal.entries[0].id, 2);
    assert_eq!(journal.bytes, 52);
    journal.save(&file).unwrap();
    let loaded = Journal::load(&file).unwrap();
    assert_eq!(loaded.next, 3);
    assert_eq!(loaded.entries[0].path, b"/bbbb");
    let mut bytes = savefile::load(&file, SAVED_MAX).unwrap();
    bytes.truncate(bytes.len() - 1);
    std::fs::write(&file, bytes).unwrap();
    assert!(Journal::load(&file).is_err());
    let _ = std::fs::remove_file(file);
}

/// #135: `journal`, `journal-max-size` and `recent-changes` in the service's file.
#[test]
fn the_journal_and_recent_changes_keep_to_the_settings() {
    let mut b = IndexBuilder::new();
    b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    let (mut state, dir) = state_for_test(b.build(), "state-journal-settings");
    let file = dir.join(Saved::JOURNAL);
    let up = |path: &str| Change::Upsert {
        path: path.as_bytes().to_vec(),
        size: 1,
        mtime: 1,
        flags: 0,
        perm: Perm { uid: 0, gid: 0, mode: 0o644 },
        stamps: Stamps::default(),
    };
    let ask = |state: &State| {
        let request = Request::Journal { action: 0, query: String::new(), before: 0, after: 0, limit: 5000 };
        state.answer_conn(request, &(0, vec![0]), &mut None, &mut Conn::new(Limits::DEFAULT))
    };
    let recent = |state: &State, path: &str| {
        let live = state.read();
        let id = live.index.find_paths(&[path.as_bytes()])[0].unwrap();
        live.index.recently_changed(id)
    };
    for n in 0..3000 {
        lock(&state.journal).add(JOURNAL_CREATED, format!("/{n:04}").as_bytes());
    }
    state.apply(&[up("/last")]);
    assert!(recent(&state, "/last") != 0);
    lock(&state.journal).save(&file).unwrap();

    // A smaller size: the oldest go, now and in the file, and the numbers go on.
    let load = |text: &str| {
        let settings = FieldSettings::parse(text).unwrap();
        Journal::load(&file).unwrap_or_default().under(&settings, &file)
    };
    let mut small = load("journal-max-size = 64");
    assert!(small.bytes <= 64 << 10 && small.entries.len() < 3001, "{}", small.bytes);
    assert_eq!(small.entries.back().unwrap().path, b"/last");
    small.add(JOURNAL_CREATED, b"/more");
    assert!(small.bytes <= 64 << 10 && small.entries.back().unwrap().id == 3002);
    small.save(&file).unwrap();
    assert_eq!(load("").entries.len(), small.entries.len());
    assert_eq!(load("journal-max-size = 1048576").max_bytes, 1 << 30);

    // Off: the file goes, nothing is added or written again, and asking says why.
    *lock(&state.journal) = load("journal = no");
    assert!(!file.exists());
    state.fields = FieldSettings::parse("journal = no\nrecent-changes = no").unwrap();
    state.apply(&[up("/unseen")]);
    assert!(lock(&state.journal).entries.is_empty());
    lock(&state.journal).save(&file).unwrap();
    assert!(!file.exists());
    let answer = ask(&state);
    assert!(matches!(&answer, Response::Error(why) if why.contains("turned off")), "{answer:?}");
    assert_eq!(recent(&state, "/unseen"), 0, "not marked as changed");

    // On again it starts afresh.
    *lock(&state.journal) = load("");
    state.apply(&[up("/seen")]);
    let Response::Journal(entries) = ask(&state) else { panic!() };
    assert_eq!(entries.iter().map(|e| e.path.as_slice()).collect::<Vec<_>>(), [b"/seen"]);
    std::fs::remove_dir_all(dir).unwrap();
}

#[test]
fn the_journal_lists_changes_newest_first_and_only_where_the_caller_may_look() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    let open = b.push(b"open", root, 0, 0, FLAG_DIR).unwrap();
    b.push_with(b"private", root, 0, 0, FLAG_DIR, Perm { uid: 1000, gid: 1000, mode: 0o700 }).unwrap();
    b.push(b"old.txt", open, 1, 0, 0).unwrap();
    b.push(b"gone.txt", open, 1, 0, 0).unwrap();
    let (state, dir) = state_for_test(b.build(), "state-journal");
    let up = |path: &str| everywhere_core::Change::Upsert {
        path: path.as_bytes().to_vec(),
        size: 3,
        mtime: 0,
        flags: 0,
        perm: Perm::OPEN,
        stamps: everywhere_core::Stamps::default(),
    };
    let gone = everywhere_core::Change::Remove { path: b"/open/gone.txt".to_vec() };
    state.apply(&[up("/open/new.txt"), up("/open/old.txt")]);
    state.apply(&[gone, up("/private/secret.txt")]);
    state.apply(&[up("/private/hidden.txt")]);
    state.apply(&[everywhere_core::Change::Remove { path: b"/private/hidden.txt".to_vec() }]);
    let (owner, other): (Caller, Caller) = ((1000, vec![1000]), (1001, vec![1001]));
    let ask = |who: &Caller, action: u8, query: &str, before: u64| {
        let (mut held, mut limits) = (None, Limits::DEFAULT);
        match state.answer(
            Request::Journal { action, query: query.into(), before, after: 0, limit: 100 },
            who,
            &mut held,
            &mut limits,
        ) {
            Response::Journal(entries) => entries,
            other => panic!("not a journal: {other:?}"),
        }
    };
    let shown = |entries: &[JournalEntry]| {
        entries
            .iter()
            .map(|e| format!("{} {}", e.action, String::from_utf8_lossy(&e.path)))
            .collect::<Vec<_>>()
    };
    let all = ask(&owner, 0, "", 0);
    assert_eq!(
        shown(&all),
        [
            "3 /private/hidden.txt",
            "1 /private/hidden.txt",
            "1 /private/secret.txt",
            "3 /open/gone.txt",
            "2 /open/old.txt",
            "1 /open/new.txt"
        ],
        "newest first; a path the index had is a modification, one it lacked a creation"
    );
    assert!(all.windows(2).all(|w| w[0].id > w[1].id));
    assert_eq!(shown(&ask(&other, 0, "", 0)), ["3 /open/gone.txt", "2 /open/old.txt", "1 /open/new.txt"]);
    assert_eq!(shown(&ask(&owner, JOURNAL_DELETED, "", 0)), ["3 /private/hidden.txt", "3 /open/gone.txt"]);
    assert_eq!(shown(&ask(&owner, 0, "OLD", 0)), ["2 /open/old.txt"]);
    assert_eq!(shown(&ask(&owner, 0, "", all[4].id)), ["1 /open/new.txt"], "older than an id");
    std::fs::remove_dir_all(dir).unwrap();
}

#[test]
fn the_journal_lists_a_rename_or_move_once_with_where_it_was() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    let open = b.push(b"open", root, 0, 0, FLAG_DIR).unwrap();
    let private =
        b.push_with(b"private", root, 0, 0, FLAG_DIR, Perm { uid: 1000, gid: 1000, mode: 0o700 }).unwrap();
    b.push(b"inner", open, 0, 0, FLAG_DIR).unwrap();
    b.push(b"first.txt", open, 1, 0, 0).unwrap();
    let folder = b.push(b"folder", open, 0, 0, FLAG_DIR).unwrap();
    b.push(b"in.txt", folder, 1, 0, 0).unwrap();
    b.push(b"secret.txt", private, 1, 0, 0).unwrap();
    let (state, dir) = state_for_test(b.build(), "state-journal-moves");
    let up = |path: &str, flags: u8| everywhere_core::Change::Upsert {
        path: path.as_bytes().to_vec(),
        size: 1,
        mtime: 0,
        flags,
        perm: Perm::OPEN,
        stamps: everywhere_core::Stamps::default(),
    };
    let gone = |path: &str| everywhere_core::Change::Remove { path: path.as_bytes().to_vec() };
    let pair = |old: &str, new: &str| (old.as_bytes().to_vec(), new.as_bytes().to_vec());
    // A rename in place, then (in one batch) twice more, which is one rename.
    state.apply_moves(
        &[gone("/open/first.txt"), up("/open/second.txt", 0)],
        &[pair("/open/first.txt", "/open/second.txt")],
    );
    state.apply_moves(
        &[gone("/open/second.txt"), up("/open/inner/second.txt", 0)],
        &[pair("/open/second.txt", "/open/inner/second.txt")],
    );
    // A folder renamed: its contents arrive as upserts and are not listed one by one.
    state.apply_moves(
        &[gone("/open/folder"), up("/open/box", FLAG_DIR), up("/open/box/in.txt", 0)],
        &[pair("/open/folder", "/open/box")],
    );
    state.apply_moves(
        &[gone("/private/secret.txt"), up("/open/out.txt", 0), up("/open/extra.txt", 0)],
        &[pair("/private/secret.txt", "/open/tmp.txt"), pair("/open/tmp.txt", "/open/out.txt")],
    );
    // A folder renamed and made again at once: the new one has nothing of the old one, and is new itself.
    state.apply_moves(
        &[
            gone("/open/box"),
            up("/open/box", FLAG_DIR),
            up("/open/box.old", FLAG_DIR),
            up("/open/box.old/in.txt", 0),
        ],
        &[pair("/open/box", "/open/box.old")],
    );
    assert_eq!(
        state
            .read()
            .index
            .find_paths(&[b"/open/box/in.txt", b"/open/box.old/in.txt"])
            .iter()
            .map(Option::is_some)
            .collect::<Vec<_>>(),
        [false, true]
    );
    // A move whose other end the batch does not show is listed as what the batch shows.
    state.apply_moves(&[up("/open/came.txt", 0)], &[pair("/elsewhere/came.txt", "/open/came.txt")]);
    let ask = |who: &Caller| {
        let (mut held, mut limits) = (None, Limits::DEFAULT);
        match state.answer(
            Request::Journal { action: 0, query: String::new(), before: 0, after: 0, limit: 100 },
            who,
            &mut held,
            &mut limits,
        ) {
            Response::Journal(entries) => entries
                .iter()
                .map(|e| {
                    format!(
                        "{} {} {}",
                        e.action,
                        String::from_utf8_lossy(&e.path),
                        String::from_utf8_lossy(&e.old)
                    )
                })
                .collect::<Vec<_>>(),
            other => panic!("not a journal: {other:?}"),
        }
    };
    let (owner, other): (Caller, Caller) = ((1000, vec![1000]), (1001, vec![1001]));
    assert_eq!(
        ask(&owner),
        [
            "1 /open/came.txt ",
            "4 /open/box.old /open/box",
            "1 /open/box ",
            "1 /open/extra.txt ",
            "5 /open/out.txt /private/secret.txt",
            "4 /open/box /open/folder",
            "5 /open/inner/second.txt /open/second.txt",
            "4 /open/second.txt /open/first.txt",
        ]
    );
    // Where it came from is a private folder: someone who may not look there is not told.
    assert_eq!(
        ask(&other),
        [
            "1 /open/came.txt ",
            "4 /open/box.old /open/box",
            "1 /open/box ",
            "1 /open/extra.txt ",
            "4 /open/box /open/folder",
            "5 /open/inner/second.txt /open/second.txt",
            "4 /open/second.txt /open/first.txt",
        ]
    );
    // Saved and read back with the old paths; a version 1 file (no old paths) still loads.
    let file = dir.join("journal-moves.db");
    lock(&state.journal).dirty = true;
    lock(&state.journal).save(&file).unwrap();
    let loaded = Journal::load(&file).unwrap();
    let original = lock(&state.journal);
    assert_eq!(loaded.entries, original.entries);
    assert_eq!(loaded.bytes, original.bytes);
    let mut v1 = b"EVWHJR01".to_vec();
    v1.extend_from_slice(&1u64.to_le_bytes());
    v1.extend_from_slice(&1u32.to_le_bytes());
    v1.extend_from_slice(&1u64.to_le_bytes());
    v1.extend_from_slice(&0i64.to_le_bytes());
    v1.push(JOURNAL_CREATED);
    v1.extend_from_slice(&2u32.to_le_bytes());
    v1.extend_from_slice(b"/a");
    std::fs::write(&file, &v1).unwrap();
    assert_eq!(Journal::load(&file).unwrap().entries[0].path, b"/a");
    // Version 1 cannot hold a rename (it has no old path).
    v1[8 + 8 + 4 + 8 + 8] = JOURNAL_RENAMED;
    std::fs::write(&file, &v1).unwrap();
    assert!(Journal::load(&file).is_err());
    drop(original);
    std::fs::remove_dir_all(dir).unwrap();
}

/// #133: fields left out of the index are read from the disk: searches, sorts, rows and totals still answer,
/// for what the caller may see only, and nothing is read through a folder that became a link.
#[test]
fn fields_left_out_of_the_index_are_read_from_the_disk() {
    use std::fs;
    use std::os::unix::fs::{MetadataExt, PermissionsExt};
    let base = std::env::temp_dir().join(format!("everywhered-fields-{}", std::process::id()));
    let _ = fs::remove_dir_all(&base);
    let (top, disk) = (base.join("top"), base.join("disk"));
    for dir in [top.join("private"), top.join("dir"), disk.clone()] {
        fs::create_dir_all(dir).unwrap();
    }
    for (path, size) in [
        (top.join("big.bin"), 5000),
        (top.join("small.txt"), 10),
        (top.join("middle.txt"), 700),
        (top.join("private/secret.bin"), 5000),
        (top.join("dir/inside.txt"), 300),
        (disk.join("other.bin"), 5000),
    ] {
        fs::write(path, vec![b'x'; size]).unwrap();
    }
    let year_2001 = std::time::UNIX_EPOCH + Duration::from_secs(978_307_200 + 86_400 * 40);
    let old = fs::File::options().write(true).open(top.join("small.txt")).unwrap();
    old.set_times(fs::FileTimes::new().set_modified(year_2001).set_accessed(year_2001)).unwrap();
    for dir in [&base, &top, &top.join("dir"), &disk] {
        fs::set_permissions(dir, fs::Permissions::from_mode(0o755)).unwrap();
    }
    fs::set_permissions(top.join("private"), fs::Permissions::from_mode(0o700)).unwrap();
    let line =
        |id: u32, mp: &std::path::Path| format!("{id} 1 0:{id} / {} rw - ext4 /dev/none rw\n", mp.display());
    let mountinfo = line(40, &top) + &line(41, &disk);
    let devices = RawDevices::new();
    let (index, _) = index_machine_with(&mountinfo, &devices).unwrap();
    let (mut state, dir) = state_for_test(index, "fields-state");
    state.fields = FieldSettings::parse(
        "index-size = no\nindex-date-modified = no\nindex-date-created = no\nindex-date-accessed = no\nindex-attributes = no",
    )
    .unwrap();
    let omit = state.fields.omit;
    Arc::make_mut(&mut state.write().index).omit(omit);
    let owner = fs::metadata(&base).unwrap();
    let owner: Caller = (owner.uid(), vec![owner.gid()]);
    let other: Caller = (4242, vec![4242]);
    let ask = |state: &State, caller: &Caller, q: &str, sort: SortKey, flags: u8| {
        let request = Request::Search {
            query: q.into(),
            flags: FRESH | flags,
            sort: sort.code(),
            utc_offset: 0,
            offset: 0,
            limit: 50,
            match_options: 0,
        };
        let (mut held, mut conn) = (None, Conn::new(Limits::DEFAULT));
        let Response::Results { rows, .. } = state.answer_conn(request, caller, &mut held, &mut conn) else {
            panic!("no results for {q}")
        };
        let total = Request::Hashes { algo: TOTAL_SIZE, offset: 0, limit: 50 };
        let Response::Hashes(total) = state.answer_conn(total, caller, &mut held, &mut conn) else {
            panic!("no total")
        };
        let name = |row: &Row| String::from_utf8_lossy(&row.path).rsplit('/').next().unwrap_or("").to_owned();
        let names: Vec<String> = rows.iter().map(name).collect();
        (names, rows, u64::from_le_bytes(total[0].clone().try_into().unwrap()))
    };
    let check = |state: &State, when: &str| {
        assert_eq!(state.read().index.omitted(), omit, "{when}");
        let (names, rows, total) = ask(state, &other, "size:5000", SortKey::Name, 0);
        assert_eq!(names, ["big.bin", "other.bin"], "{when}: not the private one");
        assert_eq!((rows[0].size, total), (5000, 10_000), "{when}");
        let mine = ask(state, &owner, "size:5000", SortKey::Name, 0).0;
        assert_eq!(mine, ["big.bin", "other.bin", "secret.bin"], "{when}");
        let (names, rows, _) = ask(state, &other, "dm:2001", SortKey::Name, 0);
        assert_eq!(names, ["small.txt"], "{when}");
        let filetime = (978_307_200 + 86_400 * 40 + 11_644_473_600) * 10_000_000;
        assert_eq!((rows[0].mtime, rows[0].accessed), (filetime, filetime), "{when}");
        assert!(rows[0].created > filetime, "{when}");
        let by_size = ask(state, &other, "ext:txt", SortKey::Size, DESCENDING).0;
        assert_eq!(by_size[..3], ["middle.txt", "inside.txt", "small.txt"], "{when}");
        assert_eq!(ask(state, &other, "ext:txt", SortKey::Modified, 0).0[0], "small.txt", "{when}");
        let files_first = ask(state, &other, "path:dir", SortKey::Size, 0).0;
        assert_eq!(files_first.last().map(String::as_str), Some("inside.txt"), "{when}: folders, files");
    };
    check(&state, "after the scan");
    // A live change, and one mount read again (it joins what is kept of the others).
    fs::write(top.join("new.txt"), b"x").unwrap();
    state.apply(&[Change::Upsert {
        path: top.join("new.txt").as_os_str().as_bytes().to_vec(),
        size: 1,
        mtime: 5,
        flags: 0,
        perm: Perm { uid: 0, gid: 0, mode: 0o644 },
        stamps: Default::default(),
    }]);
    assert_eq!(ask(&state, &owner, "new.txt", SortKey::Name, 0).1[0].size, 1);
    check(&state, "after a live change");
    state.rescan_mount(&mountinfo, &devices, disk.as_os_str().as_bytes()).unwrap();
    check(&state, "after a rescan of one mount");
    // No order is kept for a field left out.
    let mut hits: Vec<u32> = (0..state.read().index.len() as u32).collect();
    let mut orders = MetadataOrders::default();
    let mut kept = |key| orders.order(&state.read().index, key, false, 0, &mut hits, None, false, None);
    assert!(kept(SortKey::Extension) && !kept(SortKey::Size) && !kept(SortKey::Modified));
    // The folder is now a link to one the other account may not look into: its file's size is not told.
    fs::remove_file(top.join("dir/inside.txt")).unwrap();
    fs::remove_dir(top.join("dir")).unwrap();
    fs::write(top.join("private/inside.txt"), vec![b'x'; 900]).unwrap();
    std::os::unix::fs::symlink(top.join("private"), top.join("dir")).unwrap();
    let (_, rows, total) = ask(&state, &other, "inside.txt", SortKey::Name, 0);
    assert_eq!((rows[0].size, rows[0].mtime, total), (0, 0, 0));
    assert!(ask(&state, &other, "size:900", SortKey::Name, 0).0.is_empty());
    fs::remove_dir_all(&base).unwrap();
    fs::remove_dir_all(dir).unwrap();
}

#[test]
fn a_mount_made_later_is_read_and_one_taken_away_leaves_the_index() {
    use std::fs;
    let base = std::env::temp_dir().join(format!("everywhered-later-{}", std::process::id()));
    let _ = fs::remove_dir_all(&base);
    let (a, b) = (base.join("a"), base.join("b"));
    fs::create_dir_all(&a).unwrap();
    fs::create_dir_all(b.join("dir")).unwrap();
    fs::write(a.join("here.txt"), b"x").unwrap();
    fs::write(b.join("dir/later.txt"), b"x").unwrap();
    let line = |id: u32, mp: &std::path::Path, fs: &str| {
        format!("{id} 1 0:{id} / {} rw - {fs} /dev/none rw\n", mp.display())
    };
    let at_start = line(40, &a, "ext4");
    let devices = RawDevices::new();
    let (index, _) = index_machine_with(&at_start, &devices).unwrap();
    let (state, dir) = state_for_test(index, "mount-later");
    *lock(&state.indexed_mounts) = indexed_mount_points(&at_start);
    let has = |state: &State, name: &str| {
        let live = state.read();
        (0..live.index.len() as u32)
            .any(|id| !live.index.is_deleted(id) && live.index.path_lossy(id).ends_with(name))
    };
    assert!(has(&state, "a/here.txt") && !has(&state, "b/dir/later.txt"));
    let seen_by_another = |state: &State, name: &str| {
        let live = state.read();
        let v = live.index.visible_to(54321, &[54321]);
        (0..live.index.len() as u32)
            .any(|id| live.index.is_visible(&v, id) && live.index.path_lossy(id).ends_with(name))
    };
    assert!(seen_by_another(&state, "a/here.txt"));
    // b is mounted, and a tmpfs (not indexed) beside it.
    let mounted = format!("{at_start}{}{}", line(41, &b, "exfat"), line(42, &base.join("t"), "tmpfs"));
    let mut schedules = Vec::new();
    let added = state.follow_mounts(&mounted, &mut schedules);
    let b_bytes = b.as_os_str().as_encoded_bytes().to_vec();
    assert_eq!(added, vec![(b_bytes.clone(), UNWATCHED_RESCAN_SECONDS)], "only the indexed type is taken");
    assert!(
        schedules[0].2.elapsed() >= Duration::from_secs(u64::from(UNWATCHED_RESCAN_SECONDS)),
        "and it is due now"
    );
    assert!(lock(&state.indexed_mounts).contains(&b_bytes), "a rescan of it is no longer refused");
    state.rescan_mount(&mounted, &devices, &b_bytes).unwrap();
    assert!(
        has(&state, "b/dir/later.txt") && has(&state, "a/here.txt"),
        "the new mount is read, the other kept"
    );
    assert!(state.follow_mounts(&mounted, &mut schedules).is_empty(), "the same table adds nothing");
    // Put in again before the table was looked at: only the number of the mount tells.
    let changed = lock(&state.mount_numbers).get_mut(&b_bytes).map(|number| *number += 1).is_some();
    if changed {
        assert_eq!(state.follow_mounts(&mounted, &mut schedules).len(), 1);
        assert!(schedules.len() == 1 && !has(&state, "b/dir/later.txt"), "what was on it is not kept");
        state.rescan_mount(&mounted, &devices, &b_bytes).unwrap();
        assert!(has(&state, "b/dir/later.txt"));
    }
    // Another account sees it once the folders above it are known to let it through, and not when they do not.
    assert!(!seen_by_another(&state, "b/dir/later.txt"));
    state.follow_reach(&mounted);
    assert!(seen_by_another(&state, "b/dir/later.txt") && seen_by_another(&state, "a/here.txt"));
    let looked = state.epoch.load(Ordering::Acquire);
    state.follow_reach(&mounted);
    assert_eq!(state.epoch.load(Ordering::Acquire), looked, "nothing changed");
    fs::set_permissions(&base, fs::Permissions::from_mode(0o700)).unwrap();
    state.follow_reach(&mounted);
    assert!(state.epoch.load(Ordering::Acquire) > looked);
    assert!(!seen_by_another(&state, "b/dir/later.txt") && !seen_by_another(&state, "a/here.txt"));
    state.rescan(&mounted, &devices).unwrap();
    assert!(!seen_by_another(&state, "a/here.txt") && has(&state, "a/here.txt"), "after a rescan too");
    fs::set_permissions(&base, fs::Permissions::from_mode(0o755)).unwrap();
    // b is unmounted.
    let before = state.epoch.load(Ordering::Acquire);
    assert!(state.follow_mounts(&at_start, &mut schedules).is_empty());
    assert!(!has(&state, "b/dir/later.txt") && has(&state, "a/here.txt"), "its entries leave the index");
    assert!(schedules.is_empty() && !lock(&state.indexed_mounts).contains(&b_bytes), "and its schedule");
    assert!(state.epoch.load(Ordering::Acquire) > before, "searches see a new epoch");
    fs::remove_dir_all(&base).unwrap();
    std::fs::remove_dir_all(dir).unwrap();
}

#[test]
fn a_drive_without_a_watch_is_read_again_when_it_was_written_to() {
    let (a, b) = (b"/a".to_vec(), b"/b".to_vec());
    let look = |of_a, of_b| HashMap::from([(a.clone(), (of_a, (9, 9))), (b.clone(), (5, (of_b, 9)))]);
    let mut writes = Writes::default();
    let none: &[Vec<u8>] = &[];
    assert_eq!(writes.changed(&look(1, 7)), none, "both were just read");
    assert_eq!(writes.changed(&look(2, 7)), none, "more may follow");
    assert_eq!(writes.changed(&look(3, 7)), none);
    assert_eq!(writes.changed(&look(3, 7)), std::slice::from_ref(&a), "something was written to its device");
    writes.read(std::slice::from_ref(&a), &look(3, 7), Duration::ZERO);
    assert_eq!(writes.changed(&look(3, 7)), none);
    writes.changed(&look(3, 6));
    assert_eq!(writes.changed(&look(3, 6)), std::slice::from_ref(&b), "there is less room on it");
    writes.read(std::slice::from_ref(&b), &look(3, 6), Duration::from_secs(60));
    writes.changed(&look(3, 4));
    assert_eq!(writes.changed(&look(3, 4)), none, "one that takes long to read rests in between");
    writes.changed(&HashMap::new());
    assert_eq!(writes.changed(&look(8, 8)), none, "put in again it is read as a new one");
    // The mounts of this computer that are looked at: none that are followed, and no network drive.
    let base = std::env::temp_dir();
    let (state, dir) = state_for_test(IndexBuilder::new().build(), "written");
    let line = |kind: &str| format!("41 1 0:41 / {} rw - {kind} /dev/none rw\n", base.display());
    let at = base.as_os_str().as_encoded_bytes().to_vec();
    assert!(state.written_unwatched(&line("exfat"), &[]).is_empty());
    let looked = state.written_unwatched(&line("exfat"), std::slice::from_ref(&at));
    assert!(looked[&at].1.0 > 0, "its room is known");
    assert!(state.written_unwatched(&line("fuse.sshfs"), std::slice::from_ref(&at)).is_empty());
    let twice = format!("40 1 0:41 / / rw - exfat /dev/none rw\n{}", line("exfat"));
    assert!(
        state.written_unwatched(&twice, std::slice::from_ref(&at)).is_empty(),
        "a followed drive once more"
    );
    std::fs::remove_dir_all(dir).unwrap();
}

#[test]
fn one_mount_is_read_again_and_the_others_stay() {
    use std::fs;
    let base = std::env::temp_dir().join(format!("everywhered-mounts-{}", std::process::id()));
    let _ = fs::remove_dir_all(&base);
    let (a, b) = (base.join("a"), base.join("b"));
    fs::create_dir_all(a.join("dir")).unwrap();
    fs::create_dir_all(&b).unwrap();
    fs::write(a.join("old.txt"), b"x").unwrap();
    fs::write(a.join("dir/inner.txt"), b"x").unwrap();
    fs::write(b.join("other.txt"), b"x").unwrap();
    let line =
        |id: u32, mp: &std::path::Path| format!("{id} 1 0:{id} / {} rw - ext4 /dev/none rw\n", mp.display());
    let mountinfo = format!("{}{}", line(40, &a), line(41, &b));
    let devices = RawDevices::new();
    let (index, _) = index_machine_with(&mountinfo, &devices).unwrap();
    let (state, dir) = state_for_test(index, "mount-rescan");
    let has = |state: &State, name: &str| {
        let live = state.read();
        (0..live.index.len() as u32)
            .any(|id| !live.index.is_deleted(id) && live.index.path_lossy(id).ends_with(name))
    };
    assert!(has(&state, "a/old.txt") && has(&state, "a/dir/inner.txt") && has(&state, "b/other.txt"));
    fs::remove_file(a.join("old.txt")).unwrap();
    fs::write(a.join("new.txt"), b"y").unwrap();
    fs::write(b.join("later.txt"), b"y").unwrap();
    let before = state.epoch.load(Ordering::Acquire);
    state.rescan_mount(&mountinfo, &devices, a.as_os_str().as_encoded_bytes()).unwrap();
    assert!(has(&state, "a/new.txt") && has(&state, "a/dir/inner.txt"), "the mount shows what is there now");
    assert!(!has(&state, "a/old.txt"), "and not what was removed");
    assert!(has(&state, "b/other.txt") && !has(&state, "b/later.txt"), "the other mount is left as it was");
    assert!(state.epoch.load(Ordering::Acquire) > before, "searches see a new epoch");
    // The request: an unknown mount is refused.
    assert_eq!(indexed_mount_points(&mountinfo).len(), 2);
    let caller: Caller = (1000, vec![1000]);
    let (mut held, mut limits) = (None, Limits::DEFAULT);
    let r = state.answer(
        Request::RescanMount { mount_point: b"/nowhere".to_vec() },
        &caller,
        &mut held,
        &mut limits,
    );
    assert!(matches!(r, Response::Error(_)), "a mount the service does not index is refused");
    fs::remove_dir_all(&base).unwrap();
    std::fs::remove_dir_all(dir).unwrap();
}

#[test]
fn changes_are_kept_while_the_index_is_exchanged() {
    use std::collections::BTreeMap;
    let perm = Perm { uid: 0, gid: 0, mode: 0o755 };
    let mut b = IndexBuilder::new();
    for root in [&b"/a"[..], b"/x", b"/z"] {
        b.push(root, NO_PARENT, 0, 1, FLAG_DIR).unwrap();
    }
    let (state, dir) = state_for_test(b.build(), "exchange");
    let seed = std::env::var("EVERYWHERE_SEED").ok().and_then(|s| s.parse().ok()).unwrap_or(7u64);
    let rounds = std::env::var("EVERYWHERE_ROUNDS").ok().and_then(|s| s.parse().ok()).unwrap_or(200);
    let mut random = seed;
    let mut next = move |below: u64| {
        random = random.wrapping_mul(6364136223846793005).wrapping_add(1442695040888963407);
        (random >> 33) % below
    };
    // What is where: whether it is a folder, and its date.
    let mut disk: BTreeMap<Vec<u8>, (bool, i64)> = BTreeMap::new();
    for root in [&b"/a"[..], b"/x", b"/z"] {
        disk.insert(root.to_vec(), (true, 1));
    }
    let done = AtomicBool::new(false);
    std::thread::scope(|scope| {
        scope.spawn(|| {
            let mut n = 0;
            while !done.load(Ordering::Acquire) {
                n += 1;
                let recorder = state.record();
                std::thread::sleep(Duration::from_millis(n % 4));
                state.replace_index(recorder, |old, before, log| {
                    if n % 3 == 0 {
                        let (index, map) = old.compact_with_map();
                        let kept = index.len();
                        return Some(ordered(index, before, &map, kept));
                    }
                    // `/x` as it is now, read again.
                    let fresh = old.without(&|id| old.parent(id).is_none() && old.name(id) != b"/x");
                    let fresh = state.replay(fresh, &log).0;
                    std::thread::sleep(Duration::from_millis(n % 7));
                    Some(with_mount(old, before, b"/x", Some(fresh)))
                });
            }
        });
        for round in 0..rounds {
            let mut changes = Vec::new();
            for step in 0..next(600) {
                let at = next(disk.len() as u64) as usize;
                let (path, (is_dir, _)) = disk.iter().nth(at).map(|(p, v)| (p.clone(), *v)).unwrap();
                let date = (round * 1000 + step + 2) as i64;
                let top = path.len() == 2;
                let upsert = |path: &[u8], is_dir: bool| Change::Upsert {
                    path: path.to_vec(),
                    size: 0,
                    mtime: date,
                    flags: if is_dir { FLAG_DIR } else { 0 },
                    perm,
                    stamps: Stamps::default(),
                };
                match next(10) {
                    0..5 if is_dir && path.len() < 60 => {
                        let is_dir = next(3) == 0;
                        let path = [&path[..], b"/", format!("n{}", next(40)).as_bytes()].concat();
                        // One of the other kind takes the place with nothing in it.
                        if disk.get(&path).is_some_and(|had| had.0 != is_dir) {
                            let below = [&path[..], b"/"].concat();
                            disk.retain(|p, _| !p.starts_with(&below));
                        }
                        changes.push(upsert(&path, is_dir));
                        disk.insert(path, (is_dir, date));
                    }
                    5 if !top && next(3) == 0 => {
                        let below = [&path[..], b"/"].concat();
                        disk.retain(|p, _| *p != path && !p.starts_with(&below));
                        changes.push(Change::Remove { path });
                    }
                    6 if is_dir => {
                        disk.insert(path.clone(), (true, date));
                        changes.push(Change::Dates { path, mtime: date, stamps: Stamps::default() });
                    }
                    _ if !top => {
                        disk.insert(path.clone(), (is_dir, date));
                        changes.push(upsert(&path, is_dir));
                    }
                    _ => {}
                }
            }
            state.apply(&changes);
            if round % 10 == 9 {
                let _whole = lock(&state.rebuilding);
                let live = state.read();
                let index = &live.index;
                let has: BTreeMap<Vec<u8>, (bool, i64)> = (0..index.len() as u32)
                    .filter(|&id| !index.is_deleted(id))
                    .map(|id| (index.path_bytes(id), (index.is_dir(id), index.mtime(id))))
                    .collect();
                let other: Vec<_> = disk
                    .iter()
                    .filter(|(p, v)| has.get(*p) != Some(v))
                    .map(|(p, v)| (String::from_utf8_lossy(p), v, has.get(p)))
                    .take(5)
                    .collect();
                let more = has.keys().filter(|p| !disk.contains_key(*p)).count();
                if !other.is_empty() || more > 0 {
                    done.store(true, Ordering::Release);
                    panic!("round {round}, seed {seed}: {other:?}, {more} more in the index");
                }
            }
        }
        done.store(true, Ordering::Release);
    });
    std::fs::remove_dir_all(dir).unwrap();
}

#[test]
fn entries_are_found_again_by_path_unless_the_paths_take_too_much() {
    let (old, new) = (many_files(50), many_files(60));
    let ids: Vec<u32> = (1..old.len() as u32).collect();
    let bytes: usize = ids.iter().map(|&id| old.path_bytes(id).len()).sum();
    let found = changes::found_again(&old, &new, &ids, bytes).unwrap();
    assert_eq!(found.len(), ids.len());
    assert!(found.iter().zip(&ids).all(|(&now, &id)| new.path_bytes(now) == old.path_bytes(id)));
    assert_eq!(changes::found_again(&old, &new, &ids, bytes - 1), None);
}

#[test]
fn the_first_start_answers_with_the_drives_it_has_read() {
    let top = std::env::temp_dir().join(format!("everywhere-first-start-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&top);
    let (a, b) = (top.join("a"), top.join("b"));
    for drive in [&a, &b] {
        std::fs::create_dir_all(drive).unwrap();
        std::fs::write(drive.join("first-start.txt"), b"x").unwrap();
    }
    let line = |id: u32, mp: &std::path::Path| {
        format!("{id} 1 0:{id} / {} rw - ext4 /dev/none{id} rw\n", mp.display())
    };
    let mountinfo = line(40, &a) + &line(41, &b);
    let points = indexed_mount_points(&mountinfo);
    let devices = RawDevices::new();
    let policies = Policies::default();
    let (index, _) = index_mounts_with_policies(&mountinfo, &devices, Some(&[]), &policies).unwrap();
    assert_eq!(index.len(), 0);
    let (state, dir) = state_for_test(index, "first-start");
    state.drives_read.1.store(2, Ordering::Release);
    let state = Arc::new(state);
    let connect = || {
        let (server, client) = UnixStream::pair().unwrap();
        let state = Arc::clone(&state);
        std::thread::spawn(move || serve(&state, server));
        client.set_read_timeout(Some(Duration::from_secs(20))).unwrap();
        client
    };
    let answer =
        |client: &mut UnixStream| Response::decode(&read_frame(client, 1 << 20).unwrap().unwrap()).unwrap();
    let find = Request::Search {
        query: "wfn:first-start.txt".into(),
        flags: FRESH,
        sort: SortKey::Name as u8,
        utc_offset: 0,
        offset: 0,
        limit: 10,
        match_options: 0,
    }
    .encode();
    // One that asked for progress is told what is missing; another waits.
    let (mut told, mut waits) = (connect(), connect());
    write_frame(&mut told, &Request::Progress { name: 0 }.encode()).unwrap();
    assert!(matches!(answer(&mut told), Response::Done));
    state.rescan_mounts(&mountinfo, &devices, &points[..1]).unwrap();
    // Who may get to a drive is known though the one it is mounted in is not read.
    assert!(state.read().index.reach().is_some());
    write_frame(&mut told, &find).unwrap();
    assert!(matches!(answer(&mut told), Response::Progress { done: 1, total: 2, phase: PHASE_READING }));
    assert!(matches!(answer(&mut told), Response::Results { total: 1, .. }));
    write_frame(&mut waits, &find).unwrap();
    waits.set_read_timeout(Some(Duration::from_millis(300))).unwrap();
    assert!(read_frame(&mut waits, 1 << 20).is_err(), "it is not told that something is missing");
    waits.set_read_timeout(Some(Duration::from_secs(20))).unwrap();
    // What is there so far is not saved as if it were all.
    state.save().unwrap();
    assert!(!state.index_file.exists());
    state.read_first(&mountinfo, &devices, &points[1..]);
    assert!(state.drives_left().is_none() && state.index_file.exists());
    assert!(matches!(answer(&mut waits), Response::Results { total: 2, .. }));
    write_frame(&mut told, &find).unwrap();
    assert!(matches!(answer(&mut told), Response::Results { total: 2, .. }));
    let _ = std::fs::remove_dir_all(&top);
    let _ = std::fs::remove_dir_all(&dir);
}

/// Not a check: how long a folder with a million files takes to be renamed in the index.
#[test]
#[ignore = "a measurement; run it in release"]
fn a_folder_with_a_million_files_is_renamed() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    let old = b.push(b"old", root, 0, 0, FLAG_DIR).unwrap();
    for n in 0..1_000_000 {
        b.push(format!("many {n}.txt").as_bytes(), old, 0, 0, 0).unwrap();
    }
    let mut index = b.build();
    index.keep_children();
    let (state, dir) = state_for_test(index, "rename-million");
    let upsert = |path: String, flags| Change::Upsert {
        path: path.into_bytes(),
        size: 1,
        mtime: 5,
        flags,
        perm: Perm::OPEN,
        stamps: Stamps::default(),
    };
    let mut changes = vec![Change::Remove { path: b"/old".to_vec() }, upsert("/new".into(), FLAG_DIR)];
    changes.extend((0..1_000_000).map(|n| upsert(format!("/new/many {n}.txt"), 0)));
    let began = Instant::now();
    state.apply_moves(&changes, &[(b"/old".to_vec(), b"/new".to_vec())]);
    println!("renamed in {:?}", began.elapsed());
    let began = Instant::now();
    let _ = state.read().index.name_order();
    println!("a name order from nothing takes {:?}", began.elapsed());
    let caller = (1000, vec![1000]);
    for (query, sort) in [
        ("path:/new/ many", SortKey::Name),
        ("", SortKey::Name),
        ("", SortKey::Modified),
        ("", SortKey::Path),
        ("", SortKey::Size),
        ("", SortKey::Path),
    ] {
        let began = Instant::now();
        let request = Request::Search {
            query: query.into(),
            flags: FRESH,
            sort: sort.code(),
            utc_offset: 0,
            offset: 0,
            limit: 20,
            match_options: 0,
        };
        let mut limits = Limits::DEFAULT;
        let _ = state.answer(request, &caller, &mut None, &mut limits);
        println!("then searched for {query:?} by {} in {:?}", sort.code(), began.elapsed());
    }
    assert_eq!(
        state.read().index.find_paths(&[b"/new/many 7.txt", b"/old/many 7.txt"]).iter().flatten().count(),
        1
    );
    let _ = std::fs::remove_dir_all(&dir);
}

#[test]
fn removed_entries_are_dropped_early_when_they_are_more_than_the_rest() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    for n in 0..200_010 {
        b.push(format!("gone {n}").as_bytes(), root, 0, 0, 0).unwrap();
    }
    b.push(b"stays", root, 0, 0, 0).unwrap();
    let mut index = b.build();
    index.keep_children();
    let (state, dir) = state_for_test(index, "clear-early");
    let remove = |from: u32, to: u32| -> Vec<Change> {
        (from..to).map(|n| Change::Remove { path: format!("/gone {n}").into_bytes() }).collect()
    };
    state.apply_moves(&remove(0, 200_000), &[]);
    state.clear_out_early();
    assert_eq!(state.read().index.len(), 200_012, "not yet");
    state.apply_moves(&remove(200_000, 200_010), &[]);
    state.clear_out_early();
    let live = state.read();
    assert_eq!((live.index.len(), live.index.live_len()), (2, 2));
    assert!(live.index.find_paths(&[b"/stays"])[0].is_some());
    drop(live);
    let _ = std::fs::remove_dir_all(&dir);
}

#[test]
fn lost_changes_are_looked_for_on_their_drive_only() {
    let table = "\
21 1 8:1 / / rw - ext4 /dev/sda1 rw\n\
22 21 8:2 / /home rw - btrfs /dev/sda2 rw\n\
23 21 8:2 /data /srv/data rw - btrfs /dev/sda2 rw\n\
24 21 8:3 / /home2 rw - ext4 /dev/sda3 rw\n";
    let of = |files: &[&str]| {
        let mut mounts: Vec<String> =
            super::super::rescan::mounts_of_the_drives(files.iter().map(|f| f.as_bytes()), table)
                .into_iter()
                .map(|m| String::from_utf8(m).unwrap())
                .collect();
        mounts.sort();
        mounts
    };
    assert_eq!(of(&["/home/a/file"]), ["/home", "/srv/data"], "every place the drive is mounted at");
    assert_eq!(of(&["/home2/file"]), ["/home2"], "a longer name is not in the folder");
    assert_eq!(of(&["/etc/file", "/home2/file"]), ["/", "/home2"]);
    assert!(of(&[]).is_empty());
    assert!(of(&["/home/a/file", ""]).is_empty(), "one whose folder is gone can be on any drive");
    assert!(
        super::super::rescan::mounts_of_the_drives([b"nowhere".as_slice()].into_iter(), "").is_empty(),
        "without a drive all are read"
    );
}

/// A drive that is read for the first time: the index in use has none of its names yet, so a file that is written to
/// meanwhile gets its other names put right when the new one is there (#403).
#[test]
fn a_file_written_to_while_its_drive_is_read_is_right_under_its_other_names() {
    let place = std::env::temp_dir().join(format!("everywhered-linked-later-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&place);
    std::fs::create_dir_all(&place).unwrap();
    std::fs::write(place.join("one"), b"1").unwrap();
    std::fs::hard_link(place.join("one"), place.join("two")).unwrap();
    let path = |name: &str| place.join(name).as_os_str().as_encoded_bytes().to_vec();
    let mut b = IndexBuilder::new();
    b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    let (state, dir) = state_for_test(b.build(), "linked-later");

    let (first, second) = (state.record(), state.record());
    let (fresh, _) = everywhere_core::walk(&place, &everywhere_core::WalkOptions::default()).unwrap();
    std::thread::sleep(Duration::from_millis(20));
    std::fs::write(place.join("one"), b"12345").unwrap();
    let linked = Linked::at(&path("one")).unwrap();
    let ask = |linked: Vec<Linked>| {
        let (changes, lost) = state.changed_by_other_names(linked, &[]);
        assert!(lost.is_empty());
        changes
    };
    assert_eq!(ask(vec![linked]), [], "no name of it is known yet");
    assert_eq!(ask(Vec::new()), []);
    let order = fresh.name_order();
    state.replace_index(first, |_, _, _| Some((fresh, order)));
    assert_eq!(ask(Vec::new()), [], "another index is being made still");
    // One that begins later reads the disk as it is by then: it is not waited for.
    let third = state.record();
    state.stop_recording(second);
    let changes = ask(Vec::new());
    assert!(
        matches!(&changes[..], [Change::Upsert { path: named, size: 5, .. }] if *named == path("two")),
        "{changes:?}"
    );
    state.stop_recording(third);
    assert_eq!(ask(Vec::new()), [], "once is enough");
    std::fs::remove_dir_all(place).unwrap();
    let _ = std::fs::remove_dir_all(dir);
}
