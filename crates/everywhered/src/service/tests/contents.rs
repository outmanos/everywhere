//! What is read from files: properties, numbers of the file system, hashes.

use super::*;

#[test]
fn properties_sort_and_parent_id_round_trip_through_the_service() {
    let dir = std::env::temp_dir().join(format!("everywhered-properties-{}", std::process::id()));
    std::fs::create_dir(&dir).unwrap();
    for (name, pages) in [("a.pdf", 14), ("b.pdf", 2)] {
        let pdf = format!("%PDF-1.4\n1 0 obj\n<< /Type /Pages /Count {pages} >>\nendobj\n%%EOF\n");
        std::fs::write(dir.join(name), pdf).unwrap();
    }
    let parent = std::fs::metadata(&dir).unwrap().ino();
    let (state, storage) = state_for_test(index_of(&dir), "property-wire");
    assert!(!state.read_properties());
    let (server, client) = UnixStream::pair().unwrap();
    client.set_read_timeout(Some(Duration::from_secs(2))).unwrap();
    std::thread::scope(|scope| {
        scope.spawn(|| serve(&state, server).unwrap());
        let mut client = client;
        let mut send = |request: Request| {
            write_frame(&mut client, &request.encode()).unwrap();
            let raw = read_frame(&mut client, everywhere_core::proto::MAX_RESPONSE).unwrap().unwrap();
            Response::decode(&raw).unwrap()
        };
        let query = format!("ext:pdf parent-file-id:{parent} page-count:>=2");
        let response = send(Request::Search {
            query: query.clone(),
            flags: FRESH | PROPS,
            sort: SortKey::PageCount.code(),
            utc_offset: 0,
            offset: 0,
            limit: 10,
            match_options: 0,
        });
        let Response::Results { rows, .. } = response else { panic!("{response:?}") };
        assert_eq!(rows.len(), 2);
        assert!(rows[0].path.ends_with(b"/b.pdf"));
        assert_eq!(rows[0].props.as_ref().unwrap().page_count, 2);
        assert!(rows[1].path.ends_with(b"/a.pdf"));
        assert_eq!(rows[1].props.as_ref().unwrap().page_count, 14);
        let response = send(Request::Hashes { algo: PARENT_FILE_ID, offset: 0, limit: 2 });
        let Response::Hashes(values) = response else { panic!("{response:?}") };
        assert_eq!(values, [parent.to_le_bytes(), parent.to_le_bytes()]);
        let response = send(Request::Search {
            query,
            flags: FRESH,
            sort: SortKey::ParentFileId.code(),
            utc_offset: 0,
            offset: 0,
            limit: 10,
            match_options: 0,
        });
        assert_eq!(
            paths(response),
            [dir.join("a.pdf").to_string_lossy(), dir.join("b.pdf").to_string_lossy()]
        );
        client.shutdown(std::net::Shutdown::Write).unwrap();
    });
    std::fs::remove_dir_all(dir).unwrap();
    std::fs::remove_dir_all(storage).unwrap();
}

/// Every entry is looked at for properties once; after that only what the watch reports is, until the entries are
/// renumbered (a rescan, which also finds what the watch missed) or more changes than the queue holds.
#[test]
fn properties_are_read_for_what_changed_and_for_everything_after_a_rescan() {
    let dir = std::env::temp_dir().join(format!("everywhered-props-once-files-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&dir);
    std::fs::create_dir(&dir).unwrap();
    std::fs::write(dir.join("first.mp3"), tagged_mp3("First", "x")).unwrap();
    std::fs::write(dir.join("second.mp3"), tagged_mp3("Second", "x")).unwrap();
    let (state, storage) = state_for_test(index_of(&dir), "props-once");
    let settle = || while state.read_properties() {};
    let title = |name: &str| {
        let live = state.read();
        let id = live.index.find_paths(&[dir.join(name).as_os_str().as_bytes()])[0].unwrap();
        let store = state.props_for(&live.index, state.epoch.load(Ordering::Acquire));
        store.get(id).and_then(|p| p.to_props().title.map(String::from))
    };
    let forget = |name: &str| {
        let live = state.read();
        let id = live.index.find_paths(&[dir.join(name).as_os_str().as_bytes()])[0].unwrap();
        Arc::make_mut(&mut state.props.write().unwrap()).forget(id);
    };
    let change = |name: &str| {
        let meta = std::fs::metadata(dir.join(name)).unwrap();
        Change::Upsert {
            path: dir.join(name).as_os_str().as_bytes().to_vec(),
            size: meta.len(),
            mtime: 0,
            flags: 0,
            perm: Perm { uid: 0, gid: 0, mode: 0o644 },
            stamps: Stamps::default(),
        }
    };
    settle();
    assert_eq!((title("first.mp3"), title("second.mp3")), (Some("First".into()), Some("Second".into())));
    // A change of one file has that one read, and no other looked at.
    std::fs::write(dir.join("first.mp3"), tagged_mp3("First again", "x")).unwrap();
    forget("second.mp3");
    state.apply(&[change("first.mp3")]);
    settle();
    assert_eq!((title("first.mp3"), title("second.mp3")), (Some("First again".into()), None));
    // Renumbered entries are all looked at again.
    state.epoch.fetch_add(1, Ordering::AcqRel);
    settle();
    assert_eq!(title("second.mp3").as_deref(), Some("Second"));
    // So they are after more changes than the queue takes.
    forget("second.mp3");
    state.write().props_queue = vec![0; PROPS_QUEUE_MAX];
    state.apply(&[change("first.mp3")]);
    assert!(state.read().props_queue.is_empty());
    settle();
    assert_eq!(title("second.mp3").as_deref(), Some("Second"));
    // A metadata file that appears later is seen, and gives its values to a file that has no reader of its own.
    std::fs::write(dir.join("notes.txt"), b"x").unwrap();
    state.apply(&[change("notes.txt")]);
    settle();
    assert_eq!(title("notes.txt"), None);
    std::fs::write(dir.join(".metadata.efu"), "Filename,Title\nnotes.txt,Given\nlater.txt,Later\n").unwrap();
    state.apply(&[change(".metadata.efu")]);
    settle();
    assert_eq!(title("notes.txt").as_deref(), Some("Given"));
    // And so is a file it names that is made after it.
    std::fs::write(dir.join("later.txt"), b"x").unwrap();
    state.apply(&[change("later.txt")]);
    settle();
    assert_eq!(title("later.txt").as_deref(), Some("Later"));
    std::fs::remove_file(dir.join(".metadata.efu")).unwrap();
    state.apply(&[Change::Remove { path: dir.join(".metadata.efu").as_os_str().as_bytes().to_vec() }]);
    settle();
    assert_eq!((title("notes.txt"), title("later.txt")), (None, None));
    std::fs::remove_dir_all(dir).unwrap();
    std::fs::remove_dir_all(storage).unwrap();
}

/// The same as `index_of`, with what is in the folders and who may read it.
fn whole_index_of(dir: &Path) -> Index {
    fn add(b: &mut IndexBuilder, dir: &Path, parent: u32) {
        let mut names: Vec<_> = std::fs::read_dir(dir).unwrap().map(|e| e.unwrap()).collect();
        names.sort_by_key(|e| e.file_name());
        for e in names {
            use std::os::unix::fs::MetadataExt;
            let meta = e.metadata().unwrap();
            let perm = Perm { uid: meta.uid(), gid: meta.gid(), mode: (meta.mode() & 0o7777) as u16 };
            let (size, flags) = if meta.is_dir() { (0, FLAG_DIR) } else { (meta.len(), 0) };
            let id = b.push_with(e.file_name().as_bytes(), parent, size, 0, flags, perm).unwrap();
            if meta.is_dir() {
                add(b, &e.path(), id);
            }
        }
    }
    let mut b = IndexBuilder::new();
    let mut parent = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    for part in dir.components().skip(1) {
        parent = b.push(part.as_os_str().as_bytes(), parent, 0, 0, FLAG_DIR).unwrap();
    }
    add(&mut b, dir, parent);
    b.build()
}

/// A search for tags finds files the property reader has not come to, of those the caller may read only.
#[test]
fn a_search_reads_the_properties_it_asks_about() {
    let dir = std::env::temp_dir().join(format!("everywhered-props-asked-files-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&dir);
    std::fs::create_dir_all(dir.join("music")).unwrap();
    for n in 0..300 {
        std::fs::write(
            dir.join(format!("music/{n}.mp3")),
            tagged_mp3("Song", if n < 3 { "Porter" } else { "x" }),
        )
        .unwrap();
    }
    std::fs::write(dir.join("closed.mp3"), tagged_mp3("Song", "Porter")).unwrap();
    std::fs::set_permissions(dir.join("closed.mp3"), std::fs::Permissions::from_mode(0o600)).unwrap();
    let (state, storage) = state_for_test(whole_index_of(&dir), "props-asked");
    let count = |caller: &Caller, held: &mut Option<Held>, query: &str| match search(
        &state, caller, held, query, 0,
    ) {
        Response::Results { total, .. } => total,
        _ => panic!("no results"),
    };
    let known = || {
        let live = state.read();
        let store = state.props_for(&live.index, state.epoch.load(Ordering::Acquire));
        (0..live.index.len() as u32).filter(|&id| store.get(id).is_some()).count()
    };
    let (stranger, owner): (Caller, Caller) = (
        (54321, vec![54321]),
        (std::os::unix::fs::MetadataExt::uid(&std::fs::metadata(&dir).unwrap()), Vec::new()),
    );
    let mut held = None;
    assert_eq!(count(&stranger, &mut held, "mp3"), 301);
    assert_eq!(known(), 0, "a search for names reads nothing");
    // The narrower text is not looked for only in what the one before had found.
    assert_eq!(count(&stranger, &mut held, "0.mp3 composer:po"), 1);
    assert_eq!(known(), 30, "only what can match is read");
    assert_eq!(count(&stranger, &mut held, "composer:por"), 3);
    assert_eq!(known(), 300, "and never what the caller may not read");
    assert_eq!(count(&owner, &mut None, "composer:porter"), 4);
    std::fs::remove_dir_all(dir).unwrap();
    std::fs::remove_dir_all(storage).unwrap();
}

/// What was read of files stays theirs when a folder above them is renamed, and is read again when one was renamed
/// itself or is another file now.
#[test]
fn properties_follow_a_moved_folder() {
    let dir = std::env::temp_dir().join(format!("everywhered-props-moved-files-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&dir);
    std::fs::create_dir_all(dir.join("old")).unwrap();
    for name in ["one", "two"] {
        std::fs::write(dir.join(format!("old/{name}.mp3")), tagged_mp3(name, "x")).unwrap();
    }
    let (state, storage) = state_for_test(whole_index_of(&dir), "props-moved");
    while state.read_properties() {}
    let at = |name: &str| dir.join(name).as_os_str().as_bytes().to_vec();
    let entry = |name: &str| {
        let live = state.read();
        let id = live.index.find_paths(&[&at(name)[..]])[0].unwrap();
        Change::Upsert {
            path: at(&name.replace("old", "new")),
            size: live.index.size(id),
            mtime: live.index.mtime(id),
            flags: live.index.flags(id),
            perm: live.index.perm(id),
            stamps: Stamps::default(),
        }
    };
    let changes =
        [Change::Remove { path: at("old") }, entry("old"), entry("old/one.mp3"), entry("old/two.mp3")];
    std::fs::rename(dir.join("old"), dir.join("new")).unwrap();
    // Nothing can be read there: what is known then came along.
    std::fs::write(dir.join("new/one.mp3"), b"").unwrap();
    std::fs::write(dir.join("new/two.mp3"), b"").unwrap();
    state.apply_moves(&changes, &[(at("old"), at("new"))]);
    while state.read_properties() {}
    let live = state.read();
    let store = state.props_for(&live.index, state.epoch.load(Ordering::Acquire));
    for name in ["one", "two"] {
        let id = live.index.find_paths(&[&at(&format!("new/{name}.mp3"))[..]])[0].unwrap();
        let title = store.get(id).and_then(|p| p.to_props().title.map(String::from));
        assert_eq!(title.as_deref(), Some(name));
    }
    drop((store, live));
    std::fs::remove_dir_all(dir).unwrap();
    std::fs::remove_dir_all(storage).unwrap();
}

/// Tags, a rating and a comment as Dolphin gives them: found for any file and for a folder, kept from who may not
/// read the file, and gone when they are taken away. Also when nothing told the service of the change.
#[test]
fn tags_ratings_and_comments_of_the_desktop_are_found() {
    use std::os::unix::fs::{MetadataExt, PermissionsExt};
    let dir = std::env::temp_dir().join(format!("everywhered-marks-files-{}", std::process::id()));
    std::fs::create_dir_all(dir.join("trip")).unwrap();
    for name in ["note.txt", "secret.txt", "plain.txt"] {
        std::fs::write(dir.join(name), "x").unwrap();
    }
    std::fs::write(dir.join("song.mp3"), tagged_mp3("Title", "Composer")).unwrap();
    std::fs::set_permissions(dir.join("secret.txt"), std::fs::Permissions::from_mode(0o600)).unwrap();
    let give = |name: &str, attribute: &str, value: Option<&str>| {
        let mut command = std::process::Command::new("setfattr");
        match value {
            Some(value) => command.args(["-n", attribute, "-v", value]),
            None => command.args(["-x", attribute]),
        };
        command.arg(dir.join(name)).status().is_ok_and(|s| s.success())
    };
    if !give("note.txt", "user.xdg.tags", Some("travel,Rome")) {
        assert!(
            std::env::var_os("EVERYWHERE_FS_TOOLS_REQUIRED").is_none(),
            "setfattr is missing, or the folder for temporary files keeps no attributes"
        );
        std::fs::remove_dir_all(dir).unwrap();
        return;
    }
    for (name, attribute, value) in [
        ("note.txt", "user.baloo.rating", "8"),
        ("song.mp3", "user.xdg.comment", "from the train"),
        ("secret.txt", "user.xdg.tags", "travel"),
        ("trip", "user.xdg.tags", "travel"),
    ] {
        assert!(give(name, attribute, Some(value)));
    }
    let index = {
        let mut b = IndexBuilder::new();
        let mut folder = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
        for part in dir.components().skip(1) {
            folder = b.push(part.as_os_str().as_bytes(), folder, 0, 0, FLAG_DIR).unwrap();
        }
        for name in ["note.txt", "plain.txt", "secret.txt", "song.mp3", "trip"] {
            let meta = std::fs::metadata(dir.join(name)).unwrap();
            let perm = Perm { uid: meta.uid(), gid: meta.gid(), mode: meta.mode() as u16 & 0o777 };
            let (size, flags) = if meta.is_dir() { (0, FLAG_DIR) } else { (meta.len(), 0) };
            b.push_with(name.as_bytes(), folder, size, 0, flags, perm).unwrap();
        }
        b.build()
    };
    let (state, storage) = state_for_test(index, "marks");
    let read = || {
        for _ in 0..50 {
            if !state.read_properties() {
                return;
            }
        }
        panic!("the reader never comes to an end");
    };
    let owner = std::fs::metadata(&dir).unwrap();
    let me: Caller = (owner.uid(), vec![owner.gid()]);
    let other: Caller = (owner.uid() + 1, vec![owner.gid() + 1]);
    let names = |caller: &Caller, query: &str| {
        paths(search(&state, caller, &mut None, query, SortKey::Name.code()))
            .iter()
            .map(|path| path.rsplit('/').next().unwrap_or_default().to_owned())
            .collect::<Vec<_>>()
            .join(" ")
    };
    read();
    assert_eq!(names(&me, "tags:travel"), "", "the first look has not been asked for");
    state.look_for_marks();
    read();
    assert_eq!(names(&me, "tags:travel"), "trip note.txt secret.txt");
    assert_eq!(names(&other, "tags:travel"), "trip note.txt", "not the file closed to it");
    assert_eq!(names(&me, "tags:rome rating:4"), "note.txt");
    assert_eq!(names(&me, "comment:train title:title"), "song.mp3", "beside what the file says itself");

    // The watch tells of a changed attribute as of any change: same size, same date.
    assert!(give("note.txt", "user.xdg.tags", None) && give("plain.txt", "user.xdg.tags", Some("new")));
    let changed = {
        let live = state.read();
        let find =
            |name: &str| (0..live.index.len() as u32).find(|&id| live.index.name(id) == name.as_bytes());
        [find("note.txt").unwrap(), find("plain.txt").unwrap()]
    };
    state.write().props_queue.extend(changed);
    read();
    assert_eq!(names(&me, "tags:travel"), "trip secret.txt");
    assert_eq!((names(&me, "rating:4"), names(&me, "tags:new")), ("note.txt".into(), "plain.txt".into()));

    // Taken away unnoticed: the next look finds that too.
    assert!(give("trip", "user.xdg.tags", None));
    state.look_for_marks();
    read();
    assert_eq!(names(&me, "tags:travel"), "secret.txt");

    // A look at one drive, here the folder, asks for nothing of the others; one that is due for all stays one for all.
    assert!(
        give("trip", "user.xdg.tags", Some("travel")) && give("plain.txt", "user.xdg.tags", Some("travel"))
    );
    let trip = dir.join("trip").as_os_str().as_bytes().to_vec();
    state.look_for_marks_under(vec![trip.clone()]);
    read();
    assert_eq!(names(&me, "tags:travel"), "trip secret.txt");
    state.look_for_marks();
    state.look_for_marks_under(vec![trip]);
    read();
    assert_eq!(names(&me, "tags:travel"), "trip plain.txt secret.txt");

    // What waits for the reader is still waited for when the entries get other numbers.
    let find = |name: &str| {
        let live = state.read();
        (0..live.index.len() as u32).find(|&id| live.index.name(id) == name.as_bytes()).unwrap()
    };
    assert!(give("secret.txt", "user.xdg.tags", None) && give("trip", "user.xdg.tags", None));
    state.apply(&[Change::Remove { path: dir.join("note.txt").as_os_str().as_bytes().to_vec() }]);
    let before = find("secret.txt");
    state.write().props_queue = vec![before];
    state.save().unwrap();
    assert_ne!(find("secret.txt"), before, "the removed entry is out of the index");
    read();
    assert_eq!(names(&me, "tags:travel"), "trip plain.txt", "nothing else was looked at");
    assert!(give("plain.txt", "user.xdg.tags", None));
    state.look_for_marks();
    read();

    // A folder with a mount on it that may not answer is not asked, though a metadata file names it.
    assert!(give("trip", "user.xdg.tags", Some("travel")));
    let table = format!("1 0 0:1 / {}/trip rw - nfs4 server:/x rw\n", dir.display());
    state.follow_network(&table);
    std::fs::write(dir.join(".metadata.efu"), "Filename,Title\ntrip,Given\n").unwrap();
    let sidecar = std::fs::metadata(dir.join(".metadata.efu")).unwrap();
    state.apply(&[Change::Upsert {
        path: dir.join(".metadata.efu").as_os_str().as_bytes().to_vec(),
        size: sidecar.len(),
        mtime: 0,
        flags: 0,
        perm: Perm { uid: owner.uid(), gid: owner.gid(), mode: 0o644 },
        stamps: Default::default(),
    }]);
    state.look_for_marks();
    read();
    assert_eq!((names(&me, "title:given"), names(&me, "tags:travel")), ("trip".into(), String::new()));
    std::fs::remove_dir_all(dir).unwrap();
    std::fs::remove_dir_all(storage).unwrap();
}

/// A file the watch adds takes the front of the property queue, so its tags are read in the
/// next pass even when a change of the properties format made every old record stale.
#[test]
fn a_file_added_by_the_watch_is_read_first() {
    let dir = std::env::temp_dir().join(format!("everywhered-live-props-files-{}", std::process::id()));
    std::fs::create_dir(&dir).unwrap();
    let (state, storage) = state_for_test(index_of(&dir), "live-props");
    let path = dir.join("live.mp3");
    let file = tagged_mp3("Live Title", "Live Composer");
    std::fs::write(&path, &file).unwrap();
    state.apply(&[Change::Upsert {
        path: path.as_os_str().as_bytes().to_vec(),
        size: file.len() as u64,
        mtime: 0,
        flags: 0,
        perm: Perm { uid: 0, gid: 0, mode: 0o644 },
        stamps: Stamps::default(),
    }]);
    let id = {
        let live = state.read();
        let id = live.index.len() as u32 - 1;
        assert!(live.props_queue.contains(&id), "the added file is queued for its tags");
        id
    };
    state.read_properties();
    {
        let store = state.props.read().unwrap_or_else(|e| e.into_inner());
        let props = store.get(id).expect("the added file's properties were read").to_props();
        assert_eq!(props.title.as_deref(), Some("Live Title"));
        assert_eq!(props.composer.as_deref(), Some("Live Composer"));
    }
    assert!(state.read().props_queue.is_empty(), "the queue was drained");
    std::fs::remove_dir_all(dir).unwrap();
    std::fs::remove_dir_all(storage).unwrap();
}

#[test]
fn names_of_one_file_are_found_through_any_of_them() {
    let dir = std::env::temp_dir().join(format!("everywhered-links-{}", std::process::id()));
    std::fs::create_dir_all(&dir).unwrap();
    std::fs::write(dir.join("a.txt"), b"one").unwrap();
    std::fs::hard_link(dir.join("a.txt"), dir.join("b.txt")).unwrap();
    std::fs::write(dir.join("c.txt"), b"two").unwrap();
    let (state, state_dir) = state_for_test(index_of(&dir), "state-links");
    let caller: Caller = (1000, vec![1000]);
    let mut held = None;
    let base = dir.to_string_lossy().into_owned();
    let both = [format!("{base}/a.txt"), format!("{base}/b.txt")];
    // Asking about b.txt finds both names, since they are one file; c.txt has only its own.
    assert_eq!(
        paths(search(&state, &caller, &mut held, "txt hard-link-filenames:b.txt", SortKey::Name.code())),
        both
    );
    assert_eq!(
        paths(search(&state, &caller, &mut held, "txt hard-link-filenames:C.TXT", SortKey::Name.code())),
        [format!("{base}/c.txt")]
    );
    assert_eq!(
        paths(search(&state, &caller, &mut held, "txt hard-link-count:2", SortKey::Name.code())),
        both
    );
    // A name added later is found once the index changes (here: the version moves on).
    std::fs::hard_link(dir.join("c.txt"), dir.join("d.txt")).unwrap();
    state.batches.fetch_add(1, Ordering::AcqRel);
    assert_eq!(
        paths(search(
            &state,
            &caller,
            &mut held,
            "hard-link-count:2 hard-link-filenames:c.txt",
            SortKey::Name.code()
        )),
        [format!("{base}/c.txt")]
    );
    std::fs::remove_dir_all(&dir).unwrap();
    std::fs::remove_dir_all(state_dir).unwrap();
}

/// A file that grew past what one may be read of after the index saw it is not read as text.
#[test]
fn a_file_that_grew_is_not_read_past_the_limit() {
    use std::os::unix::fs::MetadataExt;
    let dir = std::env::temp_dir().join(format!("everywhered-grew-{}", std::process::id()));
    std::fs::create_dir_all(&dir).unwrap();
    std::fs::write(dir.join("log.txt"), b"one\n").unwrap();
    let (state, state_dir) =
        state_for_test(everywhere_core::walk(&dir, &Default::default()).unwrap().0, "state-grew");
    let mine = std::fs::metadata(&dir).unwrap();
    let lines = || {
        let request = Request::Search {
            query: "file: text-plain-line-count:>0".into(),
            flags: FRESH,
            sort: SortKey::Name.code(),
            utc_offset: 0,
            offset: 0,
            limit: 10,
            match_options: 0,
        };
        let mut limits = Limits { file: 1000, ..Limits::DEFAULT };
        paths(state.answer(request, &(mine.uid(), vec![mine.gid()]), &mut None, &mut limits)).len()
    };
    assert_eq!(lines(), 1);
    std::fs::write(dir.join("log.txt"), b"one\n".repeat(1000)).unwrap();
    assert_eq!(lines(), 0);
    std::fs::remove_dir_all(&dir).unwrap();
    std::fs::remove_dir_all(state_dir).unwrap();
}

#[test]
fn numbers_of_the_file_system_are_kept_until_the_file_changes() {
    let dir = std::env::temp_dir().join(format!("everywhered-facts-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&dir);
    std::fs::create_dir_all(&dir).unwrap();
    std::fs::write(dir.join("grows.bin"), vec![7u8; 100]).unwrap();
    std::fs::write(dir.join("twin.bin"), b"x").unwrap();
    std::fs::hard_link(dir.join("twin.bin"), dir.join("other.bin")).unwrap();
    let (index, _) = everywhere_core::walk(&dir, &everywhere_core::WalkOptions::default()).unwrap();
    let (state, saved) = state_for_test(index, "state-facts");
    let mut held = None;
    let mut count =
        |query: &str| paths(search(&state, &(0, Vec::new()), &mut held, query, SortKey::Name.code())).len();
    assert_eq!((count("file: size-on-disk:>200kb"), count("file: hard-link-count:2")), (0, 2));
    assert!(lock(&state.content).facts.is_some());
    // Changed on the disk, and the watch has not told of it yet: what is known counts, as the size does.
    std::thread::sleep(Duration::from_millis(20));
    std::fs::write(dir.join("grows.bin"), vec![7u8; 400_000]).unwrap();
    // Allocated only once it is written back.
    std::fs::File::open(dir.join("grows.bin")).unwrap().sync_all().unwrap();
    assert_eq!(count("file: size-on-disk:>200kb"), 0);
    // A name taken away changes the count of the other, which nothing tells of.
    std::fs::remove_file(dir.join("other.bin")).unwrap();
    assert_eq!(count("file: hard-link-count:2"), 0);
    let (now, _) = everywhere_core::walk(&dir, &everywhere_core::WalkOptions::default()).unwrap();
    let id = (0..now.len() as u32).find(|&id| now.name(id) == b"grows.bin").unwrap();
    state.apply(&[Change::Upsert {
        path: now.path_bytes(id),
        size: now.size(id),
        mtime: now.mtime(id),
        flags: now.flags(id),
        perm: now.perm(id),
        stamps: now.stamps(id),
    }]);
    assert_eq!(count("file: size-on-disk:>200kb"), 1);
    std::fs::remove_dir_all(&dir).unwrap();
    std::fs::remove_dir_all(&saved).unwrap();
}

#[test]
fn file_numbers_links_owner_and_size_on_disk_are_asked_of_the_disk() {
    use std::os::unix::fs::MetadataExt;
    let dir = std::env::temp_dir().join(format!("everywhered-numbers-{}", std::process::id()));
    std::fs::create_dir_all(dir.join("sub")).unwrap();
    std::fs::write(dir.join("big.bin"), vec![1u8; 300_000]).unwrap();
    // Allocated only once it is written back.
    std::fs::File::open(dir.join("big.bin")).unwrap().sync_all().unwrap();
    std::fs::write(dir.join("sub/small.txt"), b"x").unwrap();
    std::fs::hard_link(dir.join("big.bin"), dir.join("sub/twin.bin")).unwrap();
    let (state, state_dir) =
        state_for_test(everywhere_core::walk(&dir, &Default::default()).unwrap().0, "state-numbers");
    let mine = std::fs::metadata(dir.join("big.bin")).unwrap();
    let caller: Caller = (mine.uid(), vec![mine.gid()]);
    let mut held = None;
    let mut names = |query: &str| -> Vec<String> {
        let found = search(&state, &caller, &mut held, query, SortKey::Name.code());
        paths(found).iter().map(|p| p.rsplit('/').next().unwrap().to_owned()).collect()
    };
    let both = ["big.bin", "twin.bin"];
    assert_eq!(names("file: hard-link-count:2"), both);
    assert_eq!(names("file: size-on-disk:>200kb"), both);
    assert_eq!(names("file: hard-link-filenames:twin.bin"), both);
    // The ends of a file and what it is as text are read from the file too.
    assert_eq!(names("last-4-bytes:01010101 first-byte:01"), both);
    assert_eq!(names("last-byte:78"), ["small.txt"]);
    assert_eq!(names("file: valid-utf8:yes text-plain-line-count:1"), ["big.bin", "small.txt", "twin.bin"]);
    assert_eq!(names(&format!("file-id:{}", mine.ino())), both);
    let sub = std::fs::metadata(dir.join("sub")).unwrap().ino();
    assert_eq!(names(&format!("parent-file-id:{sub}")), ["small.txt", "twin.bin"]);
    assert_eq!(names(&format!("file: owner:{}", mine.uid())), ["big.bin", "small.txt", "twin.bin"]);
    assert!(names(&format!("file: owner:{}", mine.uid() + 1)).is_empty());
    // A name in a folder closed to an account is not told through the file's other name.
    use std::os::unix::fs::PermissionsExt;
    std::fs::set_permissions(dir.join("sub"), std::fs::Permissions::from_mode(0o700)).unwrap();
    let (state, second) =
        state_for_test(everywhere_core::walk(&dir, &Default::default()).unwrap().0, "state-numbers2");
    let find =
        |who: Caller, query: &str| paths(search(&state, &who, &mut None, query, SortKey::Name.code())).len();
    let other: Caller = (mine.uid() + 1, vec![mine.gid() + 1]);
    assert_eq!(find((mine.uid(), vec![mine.gid()]), "file: hard-link-filenames:twin.bin"), 2);
    assert_eq!(find(other.clone(), "file: hard-link-filenames:twin.bin"), 0);
    assert_eq!(find(other, "file: hard-link-filenames:big.bin"), 1);
    std::fs::remove_dir_all(second).unwrap();
    std::fs::remove_dir_all(&dir).unwrap();
    std::fs::remove_dir_all(state_dir).unwrap();
}

#[test]
fn an_access_list_that_refuses_a_user_keeps_the_contents_from_them() {
    let have_acl_tools = std::process::Command::new("setfacl").arg("--version").output().is_ok();
    if !have_acl_tools {
        assert!(std::env::var_os("EVERYWHERE_FS_TOOLS_REQUIRED").is_none(), "setfacl is needed");
        return;
    }
    let dir = std::env::temp_dir().join(format!("everywhered-acl-{}", std::process::id()));
    std::fs::create_dir_all(&dir).unwrap();
    std::fs::write(dir.join("a.txt"), b"a needle here").unwrap();
    std::fs::write(dir.join("b.txt"), b"another needle").unwrap();
    // The mode bits let everyone read both; the list takes a.txt away from user 2000 only.
    let ok = std::process::Command::new("setfacl")
        .args(["-m", "u:2000:---"])
        .arg(dir.join("a.txt"))
        .status()
        .is_ok_and(|s| s.success());
    if !ok {
        // The file system has no ACLs (a temp folder on one that does not mount them): nothing to test.
        assert!(std::env::var_os("EVERYWHERE_FS_TOOLS_REQUIRED").is_none(), "no ACLs here");
        std::fs::remove_dir_all(&dir).unwrap();
        return;
    }
    let (state, state_dir) = state_for_test(index_of(&dir), "state-acl");
    let base = dir.to_string_lossy().into_owned();
    let (refused, allowed): (Caller, Caller) = ((2000, vec![2000]), (2001, vec![2001]));
    let (mut held_r, mut held_a) = (None, None);
    assert_eq!(
        paths(search(&state, &allowed, &mut held_a, "content:needle", SortKey::Name.code())),
        [format!("{base}/a.txt"), format!("{base}/b.txt")]
    );
    assert_eq!(
        paths(search(&state, &refused, &mut held_r, "content:needle", SortKey::Name.code())),
        [format!("{base}/b.txt")]
    );
    // Cached answers do not leak: the allowed user's search above filled the cache, the refused one still gets nothing for a.txt.
    assert_eq!(
        paths(search(&state, &refused, &mut held_r, "content:\"a needle\"", SortKey::Name.code())),
        Vec::<String>::new()
    );
    // Hashes: the refused user's request for a.txt's SHA-256 comes back empty.
    assert_eq!(paths(search(&state, &refused, &mut held_r, "txt", SortKey::Name.code())).len(), 2);
    let mut limits = Limits::DEFAULT;
    let Response::Hashes(list) =
        state.answer(Request::Hashes { algo: 2, offset: 0, limit: 2 }, &refused, &mut held_r, &mut limits)
    else {
        panic!("not hashes")
    };
    assert!(list[0].is_empty() && list[1].len() == 32, "a.txt refused, b.txt given: {list:?}");
    std::fs::remove_dir_all(&dir).unwrap();
    std::fs::remove_dir_all(state_dir).unwrap();
}

/// What the index has of a file's rights can be wrong. The file is asked once more when it is open.
#[test]
fn a_file_the_index_is_wrong_about_keeps_its_contents() {
    use std::os::unix::fs::{MetadataExt, PermissionsExt};
    let dir = std::env::temp_dir().join(format!("everywhered-wrong-rights-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&dir);
    std::fs::create_dir(&dir).unwrap();
    for name in ["closed", "open"] {
        std::fs::write(dir.join(format!("{name}.txt")), b"a needle").unwrap();
        std::fs::write(dir.join(format!("{name}.mp3")), tagged_mp3(name, "x")).unwrap();
    }
    let mode = |mode| {
        for file in ["closed.txt", "closed.mp3"] {
            std::fs::set_permissions(dir.join(file), std::fs::Permissions::from_mode(mode)).unwrap();
        }
    };
    mode(0o644);
    let own = std::fs::metadata(&dir).unwrap();
    let (state, storage) = state_for_test(index_of(&dir), "wrong-rights");
    mode(0o600);
    let base = dir.to_string_lossy().into_owned();
    let found = |uid: u32, query: &str| {
        paths(search(&state, &(uid, vec![uid]), &mut None, query, SortKey::Name.code()))
    };
    let other = own.uid() + 1000;
    assert_eq!(found(other, "content:needle"), [format!("{base}/open.txt")]);
    assert_eq!(
        found(own.uid(), "content:needle"),
        [format!("{base}/closed.txt"), format!("{base}/open.txt")]
    );
    while state.read_properties() {}
    assert_eq!(found(other, "title:closed"), Vec::<String>::new());
    assert_eq!(found(other, "title:open"), [format!("{base}/open.mp3")]);
    std::fs::remove_dir_all(&dir).unwrap();
    let _ = std::fs::remove_dir_all(storage);
}

#[test]
fn file_list_properties_are_read_from_the_listed_files_the_caller_may_read() {
    use std::fs;
    use std::os::unix::fs::PermissionsExt;
    let base = std::env::temp_dir().join(format!("everywhered-listprops-{}", std::process::id()));
    let _ = fs::remove_dir_all(&base);
    fs::create_dir_all(&base).unwrap();
    fs::set_permissions(&base, fs::Permissions::from_mode(0o755)).unwrap();
    // A WAV header: 8000 Hz, one channel.
    let mut wav = Vec::new();
    wav.extend_from_slice(b"RIFF");
    wav.extend_from_slice(&36u32.to_le_bytes());
    wav.extend_from_slice(b"WAVEfmt ");
    wav.extend_from_slice(&16u32.to_le_bytes());
    wav.extend_from_slice(&1u16.to_le_bytes());
    wav.extend_from_slice(&1u16.to_le_bytes());
    wav.extend_from_slice(&8000u32.to_le_bytes());
    wav.extend_from_slice(&8000u32.to_le_bytes());
    wav.extend_from_slice(&1u16.to_le_bytes());
    wav.extend_from_slice(&8u16.to_le_bytes());
    wav.extend_from_slice(b"data");
    wav.extend_from_slice(&0u32.to_le_bytes());
    fs::write(base.join("tone.wav"), &wav).unwrap();
    fs::write(base.join("note.txt"), b"hello there").unwrap();
    fs::write(base.join("secret.txt"), b"hello there").unwrap();
    fs::set_permissions(base.join("secret.txt"), fs::Permissions::from_mode(0o600)).unwrap();
    for f in ["tone.wav", "note.txt"] {
        fs::set_permissions(base.join(f), fs::Permissions::from_mode(0o644)).unwrap();
    }
    let mountinfo = format!("40 1 0:40 / {} rw - ext4 /dev/none rw\n", base.display());
    let (index, _) = index_machine_with(&mountinfo, &RawDevices::new()).unwrap();
    let (mut state, dir) = state_for_test(index, "list-props");
    // Another account: it may read the two public files and not the private one. One more listed path is
    // not on the machine at all.
    let caller: Caller = (4242, vec![4242]);
    let list = format!(
        "Filename,Size\r\n\"{0}/tone.wav\",1\r\n\"{0}/note.txt\",2\r\n\"{0}/secret.txt\",3\r\n\"/nowhere/else.txt\",4\r\n",
        base.display()
    );
    let search = |q: &str| Request::Search {
        query: q.into(),
        flags: FRESH,
        sort: SortKey::Name.code(),
        utc_offset: 0,
        offset: 0,
        limit: 50,
        match_options: 0,
    };
    let names = |r: Response| -> Vec<String> {
        paths(r).into_iter().map(|p| p.rsplit('/').next().unwrap_or("").to_owned()).collect()
    };
    for on in [false, true] {
        state.list_props = on;
        let (mut held, mut conn) = (None, Conn::new(Limits::DEFAULT));
        for (step, data) in [(0u8, b"sounds.efu".to_vec()), (1, list.clone().into_bytes()), (2, Vec::new())] {
            assert!(matches!(
                state.answer_conn(Request::FileList { step, data }, &caller, &mut held, &mut conn),
                Response::Done
            ));
        }
        let mut ask = |q: &str| state.answer_conn(search(q), &caller, &mut held, &mut conn);
        if on {
            assert_eq!(names(ask("audio-sample-rate:8000")), ["tone.wav"], "a property read from the file");
            assert_eq!(names(ask("content:\"hello there\"")), ["note.txt"], "not the private one");
            assert!(names(ask("content:else")).is_empty(), "nor a path the machine does not have");
            assert_eq!(names(ask("size:2")), ["note.txt"], "the list's own values stay");
        } else {
            assert!(names(ask("audio-sample-rate:8000")).is_empty(), "without the setting nothing is read");
            assert!(matches!(ask("content:hello"), Response::Error(_)));
        }
    }
    fs::remove_dir_all(&base).unwrap();
    std::fs::remove_dir_all(dir).unwrap();
}

/// #93: `.metadata.efu` files give properties to the files they name, nearest first, and a caller sees a value only
/// when they may read the file it is for and the metadata file it comes from.
#[test]
fn metadata_files_give_properties_to_the_callers_who_may_read_them() {
    use std::fs;
    use std::os::unix::fs::{MetadataExt, PermissionsExt};
    let base = std::env::temp_dir().join(format!("everywhered-sidecar-{}", std::process::id()));
    let _ = fs::remove_dir_all(&base);
    fs::create_dir_all(base.join("private")).unwrap();
    let mode = |path: std::path::PathBuf, bits: u32| {
        fs::set_permissions(path, fs::Permissions::from_mode(bits)).unwrap()
    };
    fs::write(base.join("song.txt"), b"words").unwrap();
    fs::write(base.join("plain.txt"), b"words").unwrap();
    fs::write(base.join("private/inside.txt"), b"words").unwrap();
    fs::write(
        base.join(".metadata.efu"),
        "Filename,Title,Comment,Rating,Length\nsong.txt,Public title,From the top,99,1:30\nprivate/inside.txt,Top title,x,75,\nprivate,Shelf,,,\n",
    )
    .unwrap();
    // The nearer file wins for the property both give; the one above still gives what the nearer does not.
    fs::write(base.join("private/.metadata.efu"), "Filename,Title\ninside.txt,Hidden title\n").unwrap();
    for f in ["song.txt", "plain.txt", ".metadata.efu"] {
        mode(base.join(f), 0o644);
    }
    for f in ["private", ""] {
        mode(base.join(f), 0o755);
    }
    mode(base.join("private/inside.txt"), 0o644);
    mode(base.join("private/.metadata.efu"), 0o600);
    let mountinfo = format!("40 1 0:40 / {} rw - ext4 /dev/none rw\n", base.display());
    let (index, _) = index_machine_with(&mountinfo, &RawDevices::new()).unwrap();
    let (state, dir) = state_for_test(index, "sidecars");
    for _ in 0..10 {
        if !state.read_properties() {
            break;
        }
    }
    let owner = fs::metadata(&base).unwrap();
    let owner: Caller = (owner.uid(), vec![owner.gid()]);
    let other: Caller = (4242, vec![4242]);
    let search = |q: &str, flags: u8| Request::Search {
        query: q.into(),
        flags: FRESH | flags,
        sort: SortKey::Name.code(),
        utc_offset: 0,
        offset: 0,
        limit: 50,
        match_options: 0,
    };
    let (mut held, mut conn) = (None, Conn::new(Limits::DEFAULT));
    let mut ask = |caller: &Caller, q: &str| -> Vec<String> {
        let response = state.answer_conn(search(q, 0), caller, &mut held, &mut conn);
        paths(response).into_iter().map(|p| p.rsplit('/').next().unwrap_or("").to_owned()).collect()
    };
    // A file with no tags of its own, given a title by the file beside it.
    assert_eq!(ask(&other, "title:\"Public title\""), ["song.txt"]);
    assert_eq!(ask(&other, "comment:\"From the top\""), ["song.txt"]);
    assert_eq!(ask(&other, "title:Shelf"), ["private"], "a folder is named too");
    assert_eq!(ask(&other, "rating:5 length:90"), ["song.txt"]);
    assert_eq!(ask(&owner, "rating:4"), ["inside.txt"]);
    assert!(ask(&other, "rating:4").is_empty(), "behind the nearer file as well");
    // The nearer file's title is for the one who may read that file, and the top file's for the others.
    assert_eq!(ask(&owner, "title:\"Hidden title\""), ["inside.txt"]);
    assert!(ask(&other, "title:\"Hidden title\"").is_empty());
    assert!(
        ask(&other, "title:\"Top title\"").is_empty(),
        "the nearer file, which they may not read, won it"
    );
    assert_eq!(ask(&owner, "comment:x"), ["inside.txt"]);
    assert!(ask(&other, "comment:x").is_empty(), "a value of the file above is behind the nearer file too");
    assert!(ask(&other, "title:nothing").is_empty());
    // Rows carry the values to those who may see them.
    let mut rows = |caller: &Caller| {
        let response = state.answer_conn(search("song.txt", PROPS), caller, &mut held, &mut conn);
        let Response::Results { rows, .. } = response else { panic!("{response:?}") };
        rows[0].props.as_ref().and_then(|p| p.title.as_deref().map(str::to_owned))
    };
    assert_eq!(rows(&other).as_deref(), Some("Public title"));
    fs::remove_dir_all(&base).unwrap();
    std::fs::remove_dir_all(dir).unwrap();
}

/// #134: only the listed properties are kept, of the files the settings let in; a shown row has the others too,
/// read for a caller who may read the file; and other settings read everything again.
#[test]
fn the_property_settings_say_what_is_kept_and_of_which_files() {
    use std::fs;
    use std::os::unix::fs::{MetadataExt, PermissionsExt};
    let base = std::env::temp_dir().join(format!("everywhered-rules-{}", std::process::id()));
    let _ = fs::remove_dir_all(&base);
    fs::create_dir_all(base.join("skip")).unwrap();
    for (name, channels, extra) in [
        ("low.wav", 1, 0),
        ("high.wav", 2, 0),
        ("private.wav", 2, 0),
        ("big.wav", 2, 2 << 20),
        ("grows.wav", 2, 0),
        ("skip/out.wav", 2, 0),
    ] {
        fs::write(base.join(name), wav(8000, channels, extra)).unwrap();
        fs::set_permissions(base.join(name), fs::Permissions::from_mode(0o644)).unwrap();
    }
    fs::write(base.join(".metadata.efu"), "Filename,Title\nskip,Shelf\nlow.wav,Quiet\n").unwrap();
    fs::set_permissions(base.join("private.wav"), fs::Permissions::from_mode(0o600)).unwrap();
    for dir in [&base, &base.join("skip")] {
        fs::set_permissions(dir, fs::Permissions::from_mode(0o755)).unwrap();
    }
    fs::set_permissions(base.join(".metadata.efu"), fs::Permissions::from_mode(0o644)).unwrap();
    let mountinfo = format!("40 1 0:40 / {} rw - ext4 /dev/none rw\n", base.display());
    let (index, _) = index_machine_with(&mountinfo, &RawDevices::new()).unwrap();
    let (mut state, dir) = state_for_test(index, "rules-state");
    state.prop_rules = PropRules::parse(&format!(
        "indexed-properties = Audio Sample Rate; Title\nproperty-no-files = Title\nproperties-max-size = 1\n\
         properties-exclude-folders = {}/skip\n",
        base.display()
    ))
    .unwrap();
    while state.read_properties() {}
    let owner = fs::metadata(&base).unwrap();
    let owner: Caller = (owner.uid(), vec![owner.gid()]);
    let other: Caller = (4242, vec![4242]);
    let ask = |state: &State, caller: &Caller, q: &str| {
        let request = Request::Search {
            query: q.into(),
            flags: FRESH | PROPS,
            sort: SortKey::Name.code(),
            utc_offset: 0,
            offset: 0,
            limit: 50,
            match_options: 0,
        };
        let (mut held, mut conn) = (None, Conn::new(Limits::DEFAULT));
        let response = state.answer_conn(request, caller, &mut held, &mut conn);
        let Response::Results { rows, .. } = response else { panic!("{response:?}") };
        rows.into_iter()
            .map(|row| {
                let name = String::from_utf8_lossy(&row.path).rsplit('/').next().unwrap().to_owned();
                (name, row.props.map(|p| (p.sample_rate, p.channels)))
            })
            .collect::<Vec<_>>()
    };
    let names = |state: &State, caller: &Caller, q: &str| -> Vec<String> {
        ask(state, caller, q).into_iter().map(|(name, _)| name).collect()
    };
    assert_eq!(
        names(&state, &owner, "audio-sample-rate:8000"),
        ["grows.wav", "high.wav", "low.wav", "private.wav"],
        "not the big one, nor the one in the folder left out"
    );
    assert_eq!(names(&state, &other, "audio-sample-rate:8000"), ["grows.wav", "high.wav", "low.wav"]);
    assert!(names(&state, &owner, "audio-channels:2").is_empty(), "one not listed is not kept");
    assert!(names(&state, &owner, "title:quiet").is_empty(), "nor one not kept for files");
    // A shown row has the property that is not kept too, unless the caller may not read the file.
    let both = Some((8000, 2));
    assert_eq!(
        ask(&state, &owner, "high.wav | private.wav"),
        [("high.wav".to_owned(), both), ("private.wav".to_owned(), both)]
    );
    assert_eq!(
        ask(&state, &other, "high.wav | private.wav"),
        [("high.wav".to_owned(), both), ("private.wav".to_owned(), None)]
    );
    // A file that grew past the limit is not found by what it held before.
    fs::write(base.join("grows.wav"), wav(8000, 2, 2 << 20)).unwrap();
    state.apply(&[Change::Upsert {
        path: base.join("grows.wav").as_os_str().as_bytes().to_vec(),
        size: 44 + (2 << 20),
        mtime: 9,
        flags: 0,
        perm: Perm { uid: owner.0, gid: owner.1[0], mode: 0o644 },
        stamps: Stamps::default(),
    }]);
    while state.read_properties() {}
    assert_eq!(names(&state, &other, "audio-sample-rate:8000"), ["high.wav", "low.wav"]);
    // The saved records are for these settings only.
    let file = dir.join(Saved::PROPS);
    let save = || state.props.read().unwrap().save(&file).unwrap();
    let load = |rules: &PropRules| props_under(&dir, rules, PropStore::load(&file).unwrap_or_default());
    save();
    assert!(load(&state.prop_rules).is_empty(), "records from before the settings were ever saved");
    assert!(!file.exists());
    save();
    assert!(!load(&state.prop_rules).is_empty());
    assert!(load(&PropRules::default()).is_empty() && !file.exists(), "every property again");
    save();
    assert!(!load(&PropRules::default()).is_empty());
    fs::write(dir.join(Saved::PROP_RULES), b"garbled").unwrap();
    assert!(load(&PropRules::default()).is_empty(), "not known which settings they were read under");
    fs::remove_dir_all(&base).unwrap();
    fs::remove_dir_all(dir).unwrap();
}

#[test]
fn saved_hashes_come_back_and_damage_is_refused() {
    let dir = std::env::temp_dir().join(format!("everywhered-hashes-{}", std::process::id()));
    std::fs::create_dir_all(&dir).unwrap();
    let file = dir.join("hashes.db");
    let d = digest_reader(&mut &b"abc"[..], &|| false).unwrap().unwrap();
    let mut cache = ContentCache::default();
    cache.digests.insert(b"/a/b".to_vec(), (3, 7, d));
    cache.digests.insert(b"/c".to_vec(), (3, 8, d));
    cache.save(&file).unwrap();
    let back = ContentCache::load(&file).unwrap();
    assert_eq!(back.digests.len(), 2);
    assert_eq!(back.digests[&b"/a/b".to_vec()], (3, 7, d));
    // A cut or altered file is refused, not half used, also one from before the checksum.
    let bytes = savefile::load(&file, SAVED_MAX).unwrap();
    for cut in [0, 7, 12, 20, bytes.len() - 1] {
        std::fs::write(&file, &bytes[..cut]).unwrap();
        assert!(ContentCache::load(&file).is_err(), "cut at {cut}");
    }
    let mut wrong = bytes.clone();
    wrong[0] = b'X';
    std::fs::write(&file, &wrong).unwrap();
    assert!(ContentCache::load(&file).is_err());
    std::fs::remove_dir_all(&dir).unwrap();
}

/// A search that ran out of time goes on where it was when it is made again, below however many folders the files are.
#[test]
fn what_a_search_of_contents_read_is_kept_for_files_with_very_long_paths_too() {
    use std::os::fd::AsRawFd;
    let dir = std::env::temp_dir().join(format!("everywhered-long-contents-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&dir);
    std::fs::create_dir(&dir).unwrap();
    // The kernel takes no more than 4096 bytes at once, so each folder is made from the one before.
    let mut folder = std::fs::File::open(&dir).unwrap();
    for _ in 0..25 {
        let next = format!("/proc/self/fd/{}/{}", folder.as_raw_fd(), "d".repeat(200));
        std::fs::create_dir(&next).unwrap();
        folder = std::fs::File::open(&next).unwrap();
    }
    std::fs::write(format!("/proc/self/fd/{}/deep.txt", folder.as_raw_fd()), "the deepest words").unwrap();
    let mut b = IndexBuilder::new();
    let mut parent = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    for part in dir.components().skip(1) {
        parent = b.push(part.as_os_str().as_bytes(), parent, 0, 0, FLAG_DIR).unwrap();
    }
    for _ in 0..25 {
        parent = b.push("d".repeat(200).as_bytes(), parent, 0, 0, FLAG_DIR).unwrap();
    }
    b.push(b"deep.txt", parent, 17, 0, 0).unwrap();
    let (state, storage) = state_for_test(b.build(), "long-contents-state");
    let me = std::fs::metadata(&dir).unwrap();
    let caller: Caller = (me.uid(), vec![me.gid()]);
    let ask = |query: &str| {
        paths(state.answer(find(query, FRESH), &caller, &mut None, &mut Limits::DEFAULT.clone())).len()
    };
    assert_eq!(ask("deep.txt"), 1);
    assert_eq!(ask("deep.txt content:\"deepest words\""), 1);
    assert_eq!(ask("deep.txt content:nothing-has-this"), 0);
    assert_eq!(lock(&state.content).found.len(), 2);
    // Its hashes too (#380).
    assert_eq!(ask("deep.txt md5:900150983cd24fb0d6963f7d28e17f72"), 0);
    assert_eq!(lock(&state.content).digests.len(), 1);
    std::fs::remove_dir_all(dir).unwrap();
    std::fs::remove_dir_all(storage).unwrap();
}

/// A file of 1000 bytes and two of 10, and 15 bytes at most a request: it is read in parts, the small ones first (#379, #389).
#[test]
fn hashes_that_ran_out_of_time_are_not_taken_for_all_there_are() {
    let dir = std::env::temp_dir().join(format!("everywhered-late-hashes-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&dir);
    std::fs::create_dir(&dir).unwrap();
    let large: Vec<u8> = (0..1000).map(|n| (n % 251) as u8).collect();
    std::fs::write(dir.join("a.txt"), &large).unwrap();
    for name in ["b.txt", "c.txt"] {
        std::fs::write(dir.join(name), "xxxxxxxxxx").unwrap();
    }
    let (state, storage) = state_for_test(index_of(&dir), "late-hashes-state");
    let me = std::fs::metadata(&dir).unwrap();
    let caller: Caller = (me.uid(), vec![me.gid()]);
    let ctl = Arc::new(Ctl::default());
    let mut held = None;
    assert_eq!(paths(search(&state, &caller, &mut held, "txt", SortKey::Name.code())).len(), 3);
    let mut ask = |budget: u64| {
        let mut limits = Limits { budget, ..Limits::DEFAULT };
        state.answer_with(
            Request::Hashes { algo: 2, offset: 0, limit: 3 },
            &caller,
            &mut held,
            &mut limits,
            &ctl,
        )
    };
    let again = Response::Error(everywhere_core::proto::NOT_ALL_READ.into());
    let sha256 = |bytes: &[u8]| digest_reader(&mut &bytes[..], &|| false).unwrap().unwrap().sha256.to_vec();
    let settle = || std::thread::sleep(Duration::from_millis(40));
    settle();
    let mut rounds = 0;
    let list = loop {
        match ask(15) {
            Response::Hashes(list) => break list,
            answer => assert_eq!(answer, again),
        }
        rounds += 1;
        assert!(rounds < 100, "asked again without end");
    };
    // 1020 bytes, 15 at a time.
    assert_eq!(rounds, 67);
    assert_eq!(list, [sha256(&large), sha256(b"xxxxxxxxxx"), sha256(b"xxxxxxxxxx")]);

    // One that is written to between two requests is begun anew, never put together of old and new.
    lock(&state.content).digests.clear();
    assert_eq!(ask(400), again);
    let new = vec![b'n'; 1000];
    std::fs::write(dir.join("a.txt"), &new).unwrap();
    settle();
    assert_eq!(ask(400), again);
    assert_eq!(ask(400), again);
    let Response::Hashes(list) = ask(400) else { panic!("not hashes") };
    assert_eq!(list[0], sha256(&new));

    // One written to just now is begun again once, and then gone on with.
    lock(&state.content).digests.clear();
    std::fs::write(dir.join("a.txt"), &large).unwrap();
    let written = Instant::now();
    assert_eq!(ask(400), again);
    let at_once = written.elapsed() < Duration::from_millis(20);
    settle();
    let mut rounds = 1;
    while ask(400) == again {
        rounds += 1;
    }
    // (On a busy computer the first request can come too late to be just after the writing.)
    assert!(rounds == 3 || rounds == 2 && !at_once, "{rounds} rounds, asked at once: {at_once}");
    assert_eq!(lock(&state.content).digests.len(), 3);

    // And one that is written to all the time ends it.
    let mut rounds = 0;
    loop {
        lock(&state.content).digests.clear();
        std::fs::write(dir.join("a.txt"), vec![b'0' + rounds; 1000]).unwrap();
        match ask(400) {
            Response::Hashes(_) => break,
            answer => assert_eq!(answer, again),
        }
        rounds += 1;
        assert!(rounds < 5, "asked again without end");
    }
    std::fs::remove_dir_all(dir).unwrap();
    std::fs::remove_dir_all(storage).unwrap();
}

/// Numbers that were not looked at in time are asked for again as long as each request gets further (#393).
#[test]
fn numbers_that_ran_out_of_time_are_asked_for_again() {
    let dir = std::env::temp_dir().join(format!("everywhered-late-numbers-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&dir);
    std::fs::create_dir(&dir).unwrap();
    for name in ["a.txt", "b.txt", "c.txt", "d.txt"] {
        std::fs::write(dir.join(name), "x").unwrap();
    }
    let (state, storage) = state_for_test(index_of(&dir), "late-numbers-state");
    let me = std::fs::metadata(&dir).unwrap();
    let caller: Caller = (me.uid(), vec![me.gid()]);
    let mut held = None;
    assert_eq!(paths(search(&state, &caller, &mut held, "txt", SortKey::Name.code())).len(), 4);
    // `known`: of how many files a request before found the number.
    let mut ask = |algo, known: usize, time| {
        let mut limits = Limits { time, ..Limits::DEFAULT };
        let h = held.as_mut().unwrap();
        h.numbers = h.ids.iter().take(known).map(|&id| ((algo, id), (0, 7))).collect();
        let request = Request::Hashes { algo, offset: 0, limit: 4 };
        match state.answer_with(request, &caller, &mut held, &mut limits, &Arc::default()) {
            Response::Hashes(numbers) => Some(numbers.iter().filter(|number| number.len() == 8).count()),
            answer => {
                assert_eq!(answer, Response::Error(everywhere_core::proto::NOT_ALL_READ.into()));
                assert_eq!(held.as_ref().unwrap().numbers.len(), known);
                None
            }
        }
    };
    let (none, enough) = (Duration::ZERO, Duration::from_secs(15));
    // Not one in all the time there is: a drive that does not answer is not asked without end.
    assert_eq!(ask(FILE_ID, 0, none), Some(0));
    // One of four, which is a beginning; two, which is further; and still two.
    assert_eq!(ask(FILE_ID, 1, none), None);
    assert_eq!(ask(FILE_ID, 2, none), None);
    assert_eq!(ask(FILE_ID, 2, none), Some(2));
    // What another column was asked for has nothing to do with it.
    assert_eq!(ask(HARD_LINKS, 1, none), None);
    assert_eq!(ask(DISK_SIZE, 1, none), None);
    assert_eq!(ask(FILE_ID, 1, enough), Some(4));
    let h = held.as_mut().unwrap();
    assert!(h.numbers.is_empty());
    // Not of a file that changed since.
    h.numbers = h.ids.iter().map(|&id| ((HARD_LINKS, id), (5, 7))).collect();
    let request = Request::Hashes { algo: HARD_LINKS, offset: 0, limit: 4 };
    let one = 1u64.to_le_bytes().to_vec();
    let answer =
        state.answer_with(request, &caller, &mut held, &mut Limits::DEFAULT.clone(), &Arc::default());
    assert_eq!(answer, Response::Hashes(vec![one; 4]));
    std::fs::remove_dir_all(dir).unwrap();
    std::fs::remove_dir_all(storage).unwrap();
}
