//! Searches, orders, updates of a list and the limits of a connection.

use super::*;

#[test]
fn stale_result_ids_are_rejected_after_rescans() {
    let (state, dir) = state_for_test(IndexBuilder::new().build(), "stale-rescan-results");
    state.epoch.store(1, Ordering::Release);
    for request in [
        Request::Hashes { algo: TOTAL_SIZE, offset: 0, limit: 1 },
        Request::Ran { ranges: vec![(0, 0)] },
        Request::Selection { ranges: vec![(0, 0)] },
    ] {
        // Twice: the results stay (what is selected in them is found again), and are no more valid the second time.
        let again = request.clone();
        let mut held = Some(Held {
            key: (String::new(), 0, 0, 0, 0),
            epoch: 0,
            ids: vec![u32::MAX],
            selected: Arc::default(),
            sorted: true,
            ordered: 0,
            version: 0,
            totals: Arc::new(Vec::new()),
            visible: Arc::default(),
            runs: Arc::default(),
            size: None,
            made: 0,
            unread: crate::further::Further::default(),
            numbers: HashMap::new(),
            props_asked: 0,
        });
        let mut limits = Limits::DEFAULT;
        for request in [request, again] {
            let response = state.answer(request, &(1000, vec![1000]), &mut held, &mut limits);
            assert!(matches!(response, Response::Error(ref text) if text.contains("expired")));
        }
    }
    std::fs::remove_dir_all(dir).unwrap();
}

/// A loaded index has no name order until the rescan, or its failure: changes before then make none that is only
/// about them, and names are sorted all the same.
#[test]
fn names_are_in_order_before_there_is_a_name_order() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    for name in ["m.txt", "c.txt", "x.txt"] {
        b.push(name.as_bytes(), root, 1, 1, 0).unwrap();
    }
    let (state, dir) = state_for_test(b.build(), "no-name-order");
    *state.name_order.write().unwrap() = NameOrderState::default();
    let add = |path: &str| {
        state.apply_moves(
            &[Change::Upsert {
                path: path.as_bytes().to_vec(),
                size: 1,
                mtime: 1,
                flags: 0,
                perm: Perm::OPEN,
                stamps: Stamps::default(),
            }],
            &[],
        );
    };
    let names = || paths(search(&state, &(0, vec![0]), &mut None, "ext:txt", SortKey::Name.code())).concat();
    add("/d.txt");
    assert_eq!(names(), "/c.txt/d.txt/m.txt/x.txt");
    let made = || state.settled_name_order(&state.write().index).is_some();
    assert!(!made());
    add("/a.txt");
    state.order_names();
    assert!(made());
    add("/e.txt");
    assert_eq!(names(), "/a.txt/c.txt/d.txt/e.txt/m.txt/x.txt");
    assert!(made());
    std::fs::remove_dir_all(dir).unwrap();
}

#[test]
fn searches_are_answered_for_the_caller_that_asks() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    let open = b.push(b"open", root, 0, 0, FLAG_DIR).unwrap();
    // Only user 1000 (and root) may enter this folder.
    let private =
        b.push_with(b"private", root, 0, 0, FLAG_DIR, Perm { uid: 1000, gid: 1000, mode: 0o700 }).unwrap();
    b.push(b"b.txt", open, 20, 0, 0).unwrap();
    b.push(b"a.txt", open, 10, 0, 0).unwrap();
    b.push(b"secret.txt", private, 5, 0, 0).unwrap();
    let (state, dir) = state_for_test(b.build(), "state-answer");
    let (owner, other): (Caller, Caller) = ((1000, vec![1000]), (1001, vec![1001]));
    let (mut held_owner, mut held_other) = (None, None);

    // Everyone sees what is open; the folder's owner also sees inside it.
    assert_eq!(paths(search(&state, &owner, &mut held_owner, "txt", SORT_NONE)).len(), 3);
    assert_eq!(
        paths(search(&state, &other, &mut held_other, "txt", SORT_NONE)),
        ["/open/b.txt", "/open/a.txt"] // index order
    );
    // A sort, and size sorting with the folder's total.
    let by_size = paths(search(&state, &other, &mut held_other, "txt", SortKey::Size.code()));
    assert_eq!(by_size, ["/open/a.txt", "/open/b.txt"]);
    // A mistake in the query is an error, not an empty list.
    assert!(matches!(search(&state, &other, &mut held_other, "size:abc", SORT_NONE), Response::Error(_)));
    // A folder's size counts only what the caller sees: the owner's `open` and `private` differ.
    let sizes = |caller: &Caller, held: &mut Option<Held>| match search(
        &state,
        caller,
        held,
        "folder: path:/",
        SORT_NONE,
    ) {
        Response::Results { rows, .. } => rows.iter().map(|r| r.size).sum::<u64>(),
        other => panic!("{other:?}"),
    };
    assert!(sizes(&owner, &mut held_owner) > sizes(&other, &mut held_other));
    std::fs::remove_dir_all(dir).unwrap();
}

#[test]
fn a_search_that_only_narrows_looks_at_the_first_ones_hits() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    for name in [&b"red apple.txt"[..], b"red pear.txt", b"green apple.txt", b"red apple pie.txt"] {
        b.push(name, root, 1, 0, 0).unwrap();
    }
    let (state, dir) = state_for_test(b.build(), "state-narrow");
    let caller: Caller = (1000, vec![1000]);
    let mut held = None;
    assert_eq!(paths(search(&state, &caller, &mut held, "red", SORT_NONE)).len(), 3);
    let narrowed = paths(search(&state, &caller, &mut held, "red apple", SORT_NONE));
    assert_eq!(narrowed, ["/red apple.txt", "/red apple pie.txt"]);
    // An entry taken out of the list is not looked at by a search that narrows it, and is by any other.
    search(&state, &caller, &mut held, "red", SORT_NONE);
    held.as_mut().unwrap().ids.remove(0);
    let narrowed = paths(search(&state, &caller, &mut held, "red apple", SORT_NONE));
    assert_eq!(narrowed, ["/red apple pie.txt"]);
    assert_eq!(paths(search(&state, &caller, &mut held, "apple", SORT_NONE)).len(), 3);
    std::fs::remove_dir_all(dir).unwrap();
}

#[test]
fn a_held_search_is_updated_with_what_moved() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    let top = b.push(b"top", root, 0, 0, FLAG_DIR).unwrap();
    for name in [&b"a.txt"[..], b"c.txt", b"e.txt", b"g.txt"] {
        b.push(name, top, 1, 0, 0).unwrap();
    }
    let (state, dir) = state_for_test(b.build(), "state-update");
    let caller: Caller = (1000, vec![1000]);
    let (mut held, mut limits) = (None, Limits::DEFAULT);
    let search = |flags: u8, sort: u8, limit: u32| Request::Search {
        query: "parent:/top".into(),
        flags,
        sort,
        utc_offset: 0,
        offset: 0,
        limit,
        match_options: 0,
    };
    let name = SortKey::Name.code();
    assert!(matches!(
        state.answer(search(FRESH, name, 100), &caller, &mut held, &mut limits),
        Response::Results { total: 4, .. }
    ));
    // Nothing changed: an empty update.
    let Response::Update { total: 4, removed, inserted, updated, rows, .. } =
        state.answer(Request::Update, &caller, &mut held, &mut limits)
    else {
        panic!("not an update")
    };
    assert!(removed.is_empty() && inserted.is_empty() && updated.is_empty() && rows.is_empty());
    let up = |path: &str, size: u64| everywhere_core::Change::Upsert {
        path: path.as_bytes().to_vec(),
        size,
        mtime: 0,
        flags: 0,
        perm: Perm::OPEN,
        stamps: everywhere_core::Stamps::default(),
    };
    state.apply(&[up("/top/b.txt", 1), everywhere_core::Change::Remove { path: b"/top/e.txt".to_vec() }]);
    state.apply(&[up("/top/c.txt", 9)]);
    // a b c g: e (old position 2) went, b came at 1, c changed at 2; the rows are sent in position order.
    let Response::Update { total, removed, inserted, updated, rows, .. } =
        state.answer(Request::Update, &caller, &mut held, &mut limits)
    else {
        panic!("not an update")
    };
    assert_eq!((total, removed, inserted, updated), (4, vec![(2, 2)], vec![(1, 1)], vec![(2, 2)]));
    let rows: Vec<(String, u64)> =
        rows.iter().map(|r| (String::from_utf8_lossy(&r.path).into_owned(), r.size)).collect();
    assert_eq!(rows, [("/top/b.txt".to_owned(), 1), ("/top/c.txt".to_owned(), 9)]);
    // The new list is the held one: a page of it is the list of now.
    assert_eq!(
        paths(state.answer(search(0, name, 100), &caller, &mut held, &mut limits)),
        ["/top/a.txt", "/top/b.txt", "/top/c.txt", "/top/g.txt"]
    );
    // Sorted by size, a change that moves an entry sends it as gone and come again.
    assert!(matches!(
        state.answer(search(FRESH, SortKey::Size.code(), 100), &caller, &mut held, &mut limits),
        Response::Results { total: 4, .. }
    ));
    state.apply(&[up("/top/a.txt", 20)]);
    let Response::Update { removed, inserted, updated, .. } =
        state.answer(Request::Update, &caller, &mut held, &mut limits)
    else {
        panic!("not an update")
    };
    assert_eq!((removed, inserted, updated), (vec![(0, 0)], vec![(3, 3)], vec![]));
    // Entries renumbered (a rescan or a compaction): the window searches again.
    state.epoch.fetch_add(1, Ordering::AcqRel);
    assert!(matches!(state.answer(Request::Update, &caller, &mut held, &mut limits), Response::Error(_)));
    std::fs::remove_dir_all(dir).unwrap();
}

/// A search with a word added looks only at what the one before found, but not once something changed.
#[test]
fn a_narrowed_search_finds_what_came_since() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    b.push(b"one.txt", root, 1, 0, 0).unwrap();
    let (state, dir) = state_for_test(b.build(), "state-narrowed");
    let caller: Caller = (1000, vec![1000]);
    let (mut held, mut limits) = (None, Limits::DEFAULT);
    let mut count = |query: &str| {
        let ask = Request::Search {
            query: query.into(),
            flags: FRESH,
            sort: SortKey::Name.code(),
            utc_offset: 0,
            offset: 0,
            limit: 10,
            match_options: 0,
        };
        match state.answer(ask, &caller, &mut held, &mut limits) {
            Response::Results { total, .. } => total,
            _ => panic!("no results"),
        }
    };
    assert_eq!((count("e"), count("e ext:txt")), (1, 1));
    assert_eq!(count("e"), 1);
    state.apply(&[Change::Upsert {
        path: b"/three.txt".to_vec(),
        size: 1,
        mtime: 1,
        flags: 0,
        perm: Perm { uid: 5, gid: 5, mode: 0o644 },
        stamps: everywhere_core::Stamps::default(),
    }]);
    assert_eq!(count("e ext:txt"), 2);
    std::fs::remove_dir_all(dir).unwrap();
}

/// Changes at random, each followed by updates of held lists and by new searches for the same: both have the same
/// entries in the same order, a window that applies the updates has the rows of now, and the lists in name order
/// were made by looking at the changed entries only.
#[test]
fn an_update_gives_what_a_new_search_does() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    b.push(b"top", root, 0, 0, FLAG_DIR).unwrap();
    let (state, dir) = state_for_test(b.build(), "state-quick");
    let caller: Caller = (1000, vec![1000]);
    let mut seed = 11u64;
    let mut next = |below: u64| {
        seed = seed.wrapping_mul(6_364_136_223_846_793_005).wrapping_add(1_442_695_040_888_963_407);
        (seed >> 33) % below
    };
    let name = SortKey::Name.code();
    let kinds = [
        ("", 0, name, true),
        ("a", 0, name, true),
        ("a", DESCENDING, name, true),
        ("!b ext:txt", 0, name, true),
        ("a*", 0, name, true),
        ("ww:a", 0, name, true),
        ("", 0, SortKey::Size.code(), true),
        ("a", DESCENDING, SortKey::Size.code(), true),
        ("", 0, SortKey::Path.code(), true),
        ("b", DESCENDING, SortKey::Path.code(), true),
        ("", DESCENDING, SortKey::Modified.code(), true),
        ("a", 0, SortKey::Extension.code(), true),
        ("", 0, SortKey::RecentlyChanged.code(), true),
        ("!b", 0, SortKey::Attributes.code(), true),
        ("", DESCENDING, SortKey::NameLength.code(), true),
        ("parent:/top", 0, name, true),
        ("infolder:/top/a", 0, SortKey::Size.code(), true),
        ("size:>50", 0, name, true),
        ("size:>50 | folder: size:<200", 0, SortKey::Size.code(), true),
        ("dm:1601 file:", 0, SortKey::Modified.code(), true),
        ("dm:today", 0, name, true),
        ("top/a*b", 0, SortKey::Path.code(), true),
        ("parent-name:b | depth:2 len:1", 0, name, true),
        ("ancestor-name:a", 0, SortKey::Modified.code(), true),
        ("childcount:>1", 0, name, true),
        ("empty: | child-file-count:1 | child-folder-count:2", 0, SortKey::Modified.code(), true),
        ("", 0, SortKey::RunCount.code(), true),
        ("a", DESCENDING, SortKey::RunCount.code(), true),
        ("", DESCENDING, SortKey::DateRun.code(), true),
        ("runcount:>2 | !b", 0, name, true),
        ("descendantcount:>1", 0, name, false),
        ("", 0, SortKey::Length.code(), false),
        ("dupe:size", 0, SortKey::Size.code(), false),
    ];
    let ask = |(query, flags, sort, _): (&str, u8, u8, bool)| Request::Search {
        query: query.into(),
        flags: flags | FRESH,
        sort,
        utc_offset: 0,
        offset: 0,
        limit: 5000,
        match_options: 0,
    };
    let mut limits = Limits::DEFAULT;
    let mut windows = Vec::new();
    for kind in kinds {
        let mut held = None;
        let Response::Results { rows, .. } = state.answer(ask(kind), &caller, &mut held, &mut limits) else {
            panic!("no results")
        };
        windows.push((kind, held, rows));
    }
    let mut quick = vec![0; windows.len()];
    for round in 0..100 {
        let mut changes = Vec::new();
        for _ in 0..=next(4) {
            let folder = ["/top", "/top/a", "/top/b", "/top/a/b"][next(4) as usize];
            let mut path = format!(
                "{folder}/{}",
                ["a", "b", "a.txt", "Ab.txt", "c a.TXT", "b_a.rs", "é"][next(7) as usize]
            );
            if next(3) == 0 {
                path += &next(30).to_string();
            }
            let path = path.into_bytes();
            changes.push(match next(8) {
                0 | 1 => Change::Remove { path },
                kind => Change::Upsert {
                    size: if kind == 2 { 0 } else { next(100) },
                    flags: if kind == 2 || path.ends_with(b"/a") || path.ends_with(b"/b") {
                        FLAG_DIR
                    } else {
                        0
                    },
                    path,
                    mtime: next(1000) as i64,
                    // Now and then a folder others may not enter.
                    perm: Perm { uid: 5, gid: 5, mode: if next(12) == 0 { 0o700 } else { 0o755 } },
                    stamps: everywhere_core::Stamps::default(),
                },
            });
        }
        // Something of it is opened, and something changes for certain: that alone asks for no update.
        let (opened, count) = (next(7) as usize, next(5) as u32);
        let opened =
            ["/top", "/top/a", "/top/a/a", "/top/b/b", "/top/b", "/top/a.txt", "/top/a/a.txt"][opened];
        lock(&state.runs).set(caller.0, opened.into(), count);
        changes.push(Change::Upsert {
            path: b"/top/always".to_vec(),
            size: 1,
            mtime: 5000 + i64::from(round),
            flags: 0,
            perm: Perm { uid: 5, gid: 5, mode: 0o644 },
            stamps: everywhere_core::Stamps::default(),
        });
        state.apply(&changes);
        for (at_window, (kind, held, shown)) in windows.iter_mut().enumerate() {
            if next(3) == 0 {
                continue; // this window asks later, for more changes at once
            }
            // What the quick way needs is there or not whatever the kind; that it is taken is counted below.
            let was = held.as_ref().unwrap().ids.as_ptr();
            let Response::Update { total, removed, inserted, updated, rows, .. } =
                state.answer(Request::Update, &caller, held, &mut limits)
            else {
                panic!("no update")
            };
            quick[at_window] += usize::from(held.as_ref().unwrap().ids.as_ptr() == was);
            // As the window does it: the rows that went out, then those that came and changed in, by position.
            for (first, last) in removed.iter().rev() {
                shown.drain(*first as usize..=*last as usize);
            }
            let mut at: Vec<(u32, bool)> = inserted
                .iter()
                .flat_map(|(a, b)| (*a..=*b).map(|p| (p, true)))
                .chain(updated.iter().flat_map(|(a, b)| (*a..=*b).map(|p| (p, false))))
                .collect();
            at.sort_unstable();
            assert_eq!(at.len(), rows.len());
            for ((p, new), row) in at.into_iter().zip(rows) {
                if new {
                    shown.insert(p as usize, row);
                } else {
                    shown[p as usize] = row;
                }
            }
            let mut fresh = None;
            let Response::Results { total: want, rows, .. } =
                state.answer(ask(*kind), &caller, &mut fresh, &mut limits)
            else {
                panic!("no results")
            };
            let (list, new) = (held.as_ref().unwrap(), fresh.as_ref().unwrap());
            assert_eq!((total, &list.ids), (want, &new.ids), "{kind:?}");
            assert_eq!(list.totals, new.totals, "{kind:?}");
            let sizes = Request::Hashes { algo: TOTAL_SIZE, offset: 0, limit: u32::MAX };
            let sums = [held, &mut fresh]
                .map(|held| state.answer(sizes.clone(), &caller, held, &mut Limits::DEFAULT.clone()));
            assert_eq!(sums[0], sums[1], "{kind:?}");
            let texts = |rows: &[Row]| rows.iter().map(|r| format!("{r:?}")).collect::<Vec<_>>();
            assert_eq!(texts(shown), texts(&rows), "{kind:?}");
        }
    }
    for (kind, quick) in kinds.iter().zip(quick) {
        assert!(!kind.3 || quick > 30, "{kind:?}: {quick}");
    }
    std::fs::remove_dir_all(dir).unwrap();
}

#[test]
fn count_and_folders_first_shape_the_results() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    let top = b.push(b"top", root, 0, 0, FLAG_DIR).unwrap();
    b.push(b"a.txt", top, 0, 0, 0).unwrap();
    b.push(b"b", top, 0, 0, FLAG_DIR).unwrap();
    b.push(b"c.txt", top, 0, 0, 0).unwrap();
    b.push(b"d", top, 0, 0, FLAG_DIR).unwrap();
    let (state, dir) = state_for_test(b.build(), "state-shaping");
    let caller: Caller = (1000, vec![1000]);
    let ask = |query: &str, descending: bool, limit: u32| -> (u64, Vec<String>) {
        let mut limits = Limits::DEFAULT;
        let response = state.answer(
            Request::Search {
                query: format!("parent:/top {query}"),
                flags: FRESH | if descending { DESCENDING } else { 0 },
                sort: SortKey::Name.code(),
                utc_offset: 0,
                offset: 0,
                limit,
                match_options: 0,
            },
            &caller,
            &mut None,
            &mut limits,
        );
        let Response::Results { total, rows, .. } = response else { panic!("{response:?}") };
        let names = rows
            .iter()
            .map(|r| String::from_utf8_lossy(&r.path).rsplit('/').next().unwrap().to_owned())
            .collect();
        (total, names)
    };
    let names = |query: &str, descending: bool| ask(query, descending, 20).1;
    // As without them: folders first when ascending, last when descending.
    assert_eq!(names("", false), ["b", "d", "a.txt", "c.txt"]);
    assert_eq!(names("", true), ["c.txt", "a.txt", "d", "b"]);
    assert_eq!(names("folders-first:", true), ["d", "b", "c.txt", "a.txt"]);
    assert_eq!(names("no-folders-first:", false), ["a.txt", "c.txt", "b", "d"]);
    assert_eq!(names("folders-first-descending:", false), ["a.txt", "c.txt", "b", "d"]);
    assert_eq!(names("folders-first-descending:", true), ["d", "b", "c.txt", "a.txt"]);
    assert_eq!(names("folders-first-ascending:", true), ["c.txt", "a.txt", "d", "b"]);
    // count: the first so many of that order, and the total says so, also when no page is asked for.
    assert_eq!(ask("*.txt count:1", false, 20), (1, vec!["a.txt".to_owned()]));
    assert_eq!(
        ask("no-folders-first: count:3", false, 20),
        (3, vec!["a.txt".into(), "c.txt".into(), "b".into()])
    );
    assert_eq!(ask("count:3", false, 0).0, 3);
    std::fs::remove_dir_all(dir).unwrap();
}

/// #183: a search of the index alone, minutes long, does not make another one or a change wait, and it ends soon
/// after its client has left or somebody cancels it.
#[test]
fn a_slow_search_holds_no_search_up_and_ends_with_its_client() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    for i in 0..200_000 {
        b.push(format!("some file {i}.txt").as_bytes(), root, 1, 0, 0).unwrap();
    }
    let (state, dir) = state_for_test(b.build(), "state-hog");
    let slow: Vec<String> = (0..2000).map(|n| format!("regex:[x-z].*{n}q$")).collect();
    let slow = slow.join("|");
    let begin = || {
        let (server, mut client) = UnixStream::pair().unwrap();
        write_frame(&mut client, &find(&slow, FRESH).encode()).unwrap();
        (server, client)
    };
    let busy = || lock(&state.searches).iter().any(|(_, ctl)| ctl.busy.load(Ordering::Acquire));
    let wait = |what: bool| {
        let at = Instant::now();
        while busy() != what {
            assert!(at.elapsed() < Duration::from_secs(20));
            std::thread::sleep(Duration::from_millis(1));
        }
        at.elapsed()
    };
    let quick = || {
        let at = Instant::now();
        let mut limits = Limits::DEFAULT;
        let answer = on_own_threads(|| {
            state.answer(find("file 1999", FRESH), &(2001, vec![2001]), &mut None, &mut limits)
        });
        assert_eq!(paths(answer).len(), 50);
        at.elapsed()
    };
    let alone = quick();
    std::thread::scope(|scope| {
        let (server, client) = begin();
        let hog = scope.spawn(|| serve(&state, server));
        wait(true);
        std::thread::sleep(Duration::from_millis(100));
        let beside = (0..5).map(|_| quick()).max().unwrap();
        assert!(beside < alone * 8 + Duration::from_millis(300), "{beside:?}, {alone:?} alone");
        let at = Instant::now();
        state.apply(&[made("/new.txt")]);
        assert!(at.elapsed() < Duration::from_secs(4), "{:?}", at.elapsed());
        assert!(busy(), "the search was over before anything was measured");
        drop(client);
        assert!(wait(false) < Duration::from_millis(500));
        assert!(hog.join().unwrap().is_err(), "nobody is there to take the answer");
        // Cancelled from another connection of the account, it says so.
        let (server, mut client) = begin();
        let uid = peer_credentials(&server).unwrap().0;
        scope.spawn(|| serve(&state, server));
        wait(true);
        state.cancel_searches(uid, 0);
        assert!(wait(false) < Duration::from_millis(500));
        let raw = read_frame(&mut client, everywhere_core::proto::MAX_RESPONSE).unwrap().unwrap();
        assert_eq!(Response::decode(&raw), Some(Response::Error(CANCELLED.into())));
        drop(client);
    });
    std::fs::remove_dir_all(dir).unwrap();
}

/// #184: one connection too many is told so, and what the connections of an account keep has a limit.
#[test]
fn an_account_with_too_much_open_is_told_so() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    b.push(b"a.txt", root, 1, 0, 0).unwrap();
    let (state, dir) = state_for_test(b.build(), "state-crowd");
    let ask = |client: &mut UnixStream, request: Request| {
        write_frame(client, &request.encode()).unwrap();
        let raw = read_frame(client, everywhere_core::proto::MAX_RESPONSE).unwrap().unwrap();
        Response::decode(&raw).unwrap()
    };
    let (server, mut client) = UnixStream::pair().unwrap();
    let who = Who::Local(peer_credentials(&server).unwrap().0);
    if who == Who::Local(0) {
        return; // root is not limited
    }
    let state = &state;
    std::thread::scope(|scope| {
        let mut seats: Vec<_> = (0..CONNECTIONS).map(|_| state.accounts.connect(who).unwrap()).collect();
        scope.spawn(|| serve(state, server));
        let Response::Error(why) = ask(&mut client, find("a", FRESH)) else { panic!("it was let in") };
        assert!(why.contains("connections"), "{why}");
        seats.pop();
        let (server, mut client) = UnixStream::pair().unwrap();
        scope.spawn(|| serve(state, server));
        assert_eq!(paths(ask(&mut client, find("a", FRESH))), ["/a.txt"]);
        // The others keep all that the account may: a search is still answered, a file list is not taken.
        assert!(!seats[0].keeps(crate::accounts::BYTES));
        assert_eq!(paths(ask(&mut client, find("a", 0))), ["/a.txt"]);
        let start = Request::FileList { step: 0, data: b"l".to_vec() };
        assert_eq!(ask(&mut client, start.clone()), Response::Done);
        let text = Request::FileList { step: 1, data: b"/x/y.txt\n".to_vec() };
        assert!(matches!(ask(&mut client, text.clone()), Response::Error(_)));
        seats[0].keeps(0);
        assert_eq!(ask(&mut client, start), Response::Done);
        assert_eq!(ask(&mut client, text), Response::Done);
        drop(client);
    });
    std::fs::remove_dir_all(dir).unwrap();
}

/// #148: a search that reads files for a long time holds up neither the live changes nor a new index.
#[test]
fn a_slow_search_holds_no_change_up() {
    let dir = std::env::temp_dir().join(format!("everywhered-slow-{}", std::process::id()));
    std::fs::create_dir_all(&dir).unwrap();
    // Holes: nothing on the disk, and minutes to read through.
    for name in ["one.dat", "two.dat"] {
        std::fs::File::create(dir.join(name)).unwrap().set_len(1 << 40).unwrap();
    }
    let (state, state_dir) = state_for_test(index_of(&dir), "state-slow");
    let caller: Caller = (2001, vec![2001]);
    let at = |name: &str| dir.join(name).to_string_lossy().into_owned();
    let mut limits = Limits::DEFAULT;
    (limits.budget, limits.time, limits.file) = (u64::MAX, Duration::from_secs(120), u64::MAX);
    let ctl = Arc::new(Ctl::default());
    std::thread::scope(|scope| {
        let slow = scope.spawn(|| {
            let mut held = None;
            let request = find("dat content:needle", FRESH);
            let answer = state.answer_with(request, &caller, &mut held, &mut limits.clone(), &ctl);
            (answer, held.is_some())
        });
        while ctl.total.load(Ordering::Relaxed) == 0 {
            std::thread::sleep(Duration::from_millis(5));
        }
        let quick = |query: &str| {
            paths(state.answer(find(query, FRESH), &caller, &mut None, &mut Limits::DEFAULT.clone()))
        };
        let started = Instant::now();
        state.apply(&[made(&at("new.txt"))]);
        assert_eq!(quick("new.txt"), [at("new.txt")]);
        state.take_list(Step::Put {
            source: 0,
            entries: Box::new(filelist::parse("l.efu", b"/x/listed.txt\n").unwrap().index),
            rights: everywhere_core::ListRights {
                folders: Vec::new(),
                file: (Perm { uid: 2001, gid: 2001, mode: 0o600 }, None),
            },
        });
        state.apply(&[made(&at("newer.txt"))]);
        assert_eq!(quick("txt"), ["/x/listed.txt".to_owned(), at("new.txt"), at("newer.txt")]);
        assert!(started.elapsed() < Duration::from_secs(2), "{:?}", started.elapsed());
        assert!(!slow.is_finished(), "the search was over before anything was measured");
        ctl.cancel.store(true, Ordering::Release);
        assert_eq!(slow.join().unwrap(), (Response::Error(CANCELLED.into()), false));
    });
    std::fs::remove_dir_all(&dir).unwrap();
    std::fs::remove_dir_all(state_dir).unwrap();
}

/// A search that reads files looks at one state of the index and its properties from beginning to end, and only so
/// many older states are kept for such searches.
#[test]
fn a_search_keeps_the_state_it_began_with_and_few_states_are_kept() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    b.push(b"a.txt", root, 1, 0, 0).unwrap();
    let (state, dir) = state_for_test(b.build(), "state-lent");
    let lend = || {
        let live = state.read();
        state.lend(&live.index, state.epoch.load(Ordering::Acquire))
    };
    let first = lend().unwrap();
    assert!(Arc::ptr_eq(&first.index, &lend().unwrap().index), "the same state is shared");
    state.apply(&[made("/b.txt")]);
    assert_eq!((first.index.live_len(), state.read().index.live_len()), (2, 3));
    Arc::make_mut(&mut state.props.write().unwrap()).insert(
        &state.read().index,
        1,
        Props { title: Some("new".into()), ..Props::default() },
    );
    assert!(first.props.get(1).is_none(), "nor do its properties change");
    let second = lend().unwrap();
    state.apply(&[made("/c.txt")]);
    assert!(lend().is_none(), "two older states are in use");
    // Without a state of its own a search still answers, and holds the index as it did before.
    let mut held = None;
    let query = find("file: size-on-disk:>=0", FRESH);
    let answer = state.answer(query, &(1, vec![1]), &mut held, &mut Limits::DEFAULT.clone());
    assert!(matches!(answer, Response::Results { .. }));
    drop(first);
    assert!(lend().is_some());
    drop(second);
    std::fs::remove_dir_all(dir).unwrap();
}

/// Not a test but a measurement (#150, #149): how long searches wait while a list of a million entries is put in.
#[test]
#[ignore = "a measurement: cargo test --release -p everywhered -- --ignored --nocapture waiting"]
fn how_long_searches_are_kept_waiting() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    let mut folder = root;
    for i in 0..1_300_000u32 {
        if i % 12 == 0 {
            folder = b.push(format!("folder {i}").as_bytes(), root, 0, 0, FLAG_DIR).unwrap();
        }
        b.push(format!("some file {:08x}.txt", i.wrapping_mul(2_654_435_761)).as_bytes(), folder, 1, 0, 0)
            .unwrap();
    }
    let (state, dir) = state_for_test(b.build(), "state-waiting");
    let mut text = String::new();
    for i in 0..1_000_000u32 {
        text += &format!("/listed/{}/{:08x}.jpg\n", i / 100, i.wrapping_mul(2_654_435_761));
    }
    let rights = everywhere_core::ListRights { folders: Vec::new(), file: (Perm::OPEN, None) };
    let step = || Step::Put {
        source: 0,
        entries: Box::new(filelist::parse("l.txt", text.as_bytes()).unwrap().index),
        rights: rights.clone(),
    };
    let steps = [step(), step()];
    let over = AtomicBool::new(false);
    let longest = std::thread::scope(|scope| {
        let waiting = scope.spawn(|| {
            let (mut longest, mut searches) = (Duration::ZERO, Vec::new());
            while !over.load(Ordering::Acquire) {
                let at = Instant::now();
                drop(state.read());
                longest = longest.max(at.elapsed());
                let mut limits = Limits::DEFAULT;
                state.answer(find("file 0000", FRESH), &(1, vec![1]), &mut None, &mut limits);
                searches.push(at.elapsed());
                std::thread::sleep(Duration::from_millis(1));
            }
            searches.sort_unstable();
            let usual = searches[searches.len() / 2];
            println!(
                "searches: {}, usually {usual:?}, the slowest {:?}",
                searches.len(),
                &searches[searches.len().saturating_sub(4)..]
            );
            longest
        });
        for step in steps {
            let at = Instant::now();
            state.take_list(step);
            println!("the list was put in within {:?}", at.elapsed());
            state.apply(&[made("/another.txt")]);
        }
        over.store(true, Ordering::Release);
        waiting.join().unwrap()
    });
    println!("a search waited for the index at most {longest:?}");
    std::fs::remove_dir_all(dir).unwrap();
    assert!(longest < Duration::from_millis(100));
}

#[test]
fn a_cancelled_search_stops_reading_and_progress_is_counted() {
    let dir = std::env::temp_dir().join(format!("everywhered-cancel-{}", std::process::id()));
    std::fs::create_dir_all(&dir).unwrap();
    for i in 0..4 {
        std::fs::write(dir.join(format!("f{i}.txt")), format!("needle {i}")).unwrap();
    }
    let (state, state_dir) = state_for_test(index_of(&dir), "state-cancel");
    let caller: Caller = (2001, vec![2001]);
    // Progress is counted as the engine announces and takes steps.
    let ctl = Arc::new(Ctl::default());
    {
        let live = state.read();
        let reader = Reader::new(&live.index, &state.content, Limits::DEFAULT, 0, None, ctl.clone());
        reader.begin(10);
        reader.begin(5);
        reader.step();
        assert_eq!((ctl.total.load(Ordering::Relaxed), ctl.done.load(Ordering::Relaxed)), (15, 1));
        assert!(!reader.over() && reader.stopped().is_none());
        // A cancel stops it, whatever it was doing, and says so.
        ctl.cancel.store(true, Ordering::Release);
        assert!(reader.over());
        assert_eq!(reader.stopped().as_deref(), Some(CANCELLED));
    }
    // Only the owner's searches that are running are cancelled.
    let mine = Arc::new(Ctl::default());
    let theirs = Arc::new(Ctl::default());
    let idle = Arc::new(Ctl::default());
    lock(&state.searches).extend([(2001, mine.clone()), (2002, theirs.clone()), (2001, idle.clone())]);
    mine.busy.store(true, Ordering::Release);
    theirs.busy.store(true, Ordering::Release);
    // One with a name stops no other.
    mine.name.store(5, Ordering::Relaxed);
    state.cancel_searches(caller.0, 6);
    assert!(!mine.cancel.load(Ordering::Acquire));
    state.cancel_searches(caller.0, 5);
    assert!(mine.cancel.swap(false, Ordering::AcqRel));
    state.cancel_searches(caller.0, 0);
    assert!(mine.cancel.load(Ordering::Acquire));
    assert!(!theirs.cancel.load(Ordering::Acquire) && !idle.cancel.load(Ordering::Acquire));
    // A new search starts clean.
    mine.start();
    assert!(!mine.cancel.load(Ordering::Acquire) && mine.busy.load(Ordering::Acquire));
    // The requests on a connection.
    let mut conn = Conn::new(Limits::DEFAULT);
    let mut held = None;
    assert_eq!(
        state.answer_conn(Request::Progress { name: 0 }, &caller, &mut held, &mut conn),
        Response::Done
    );
    assert!(conn.progress);
    assert!(matches!(
        state.answer_conn(Request::FlushState, &caller, &mut held, &mut conn),
        Response::Error(_)
    ));
    assert_eq!(state.answer_conn(Request::FlushState, &(0, vec![0]), &mut held, &mut conn), Response::Done);
    assert!(state.index_file.exists());
    assert_eq!(state.answer_conn(Request::Cancel { name: 0 }, &caller, &mut held, &mut conn), Response::Done);
    std::fs::remove_dir_all(&dir).unwrap();
    std::fs::remove_dir_all(state_dir).unwrap();
}

#[test]
fn a_file_list_is_searched_instead_of_the_machine_and_never_read_from_disk() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    b.push(b"real.txt", root, 3, 0, 0).unwrap();
    let (state, dir) = state_for_test(b.build(), "state-list");
    let caller: Caller = (1000, vec![1000]);
    let (mut held, mut conn) = (None, Conn::new(Limits::DEFAULT));
    let ask = |request: Request, held: &mut Option<Held>, conn: &mut Conn| {
        state.answer_conn(request, &caller, held, conn)
    };
    let search = |q: &str| Request::Search {
        query: q.into(),
        flags: FRESH,
        sort: SortKey::Name.code(),
        utc_offset: 0,
        offset: 0,
        limit: 50,
        match_options: 0,
    };
    assert_eq!(paths(ask(search("txt"), &mut held, &mut conn)), ["/real.txt"]);
    // Sent in pieces: a name, text split in the middle of a line, then the end.
    let efu = b"Filename,Size\r\n\"/etc/shadow\",10\r\n\"/lists/photo.jpg\",20\r\n";
    assert!(matches!(
        ask(Request::FileList { step: 1, data: efu.to_vec() }, &mut held, &mut conn),
        Response::Error(_)
    )); // not started
    assert!(matches!(
        ask(Request::FileList { step: 0, data: b"/home/ann/My List.efu".to_vec() }, &mut held, &mut conn),
        Response::Done
    ));
    for piece in efu.chunks(17) {
        assert!(matches!(
            ask(Request::FileList { step: 1, data: piece.to_vec() }, &mut held, &mut conn),
            Response::Done
        ));
    }
    // Until it ends, searches still see the machine.
    assert_eq!(paths(ask(search("txt"), &mut held, &mut conn)), ["/real.txt"]);
    assert!(matches!(
        ask(Request::FileList { step: 2, data: Vec::new() }, &mut held, &mut conn),
        Response::Done
    ));
    // Now the list is what is searched: its names, its sizes, its own name as a term.
    assert_eq!(paths(ask(search(""), &mut held, &mut conn)), ["/lists/photo.jpg", "/etc/shadow"]);
    assert!(paths(ask(search("folder:"), &mut held, &mut conn)).is_empty());
    assert_eq!(paths(ask(search("jpg"), &mut held, &mut conn)), ["/lists/photo.jpg"]);
    assert!(paths(ask(search("txt"), &mut held, &mut conn)).is_empty());
    assert_eq!(
        paths(ask(search("file: size:20 filelist-filename:\"my list\""), &mut held, &mut conn)),
        ["/lists/photo.jpg"]
    );
    // Nothing in a list is opened: contents and file numbers are refused, and so are hashes and runs.
    assert!(matches!(ask(search("content:root"), &mut held, &mut conn), Response::Error(_)));
    assert!(matches!(ask(search("file-id:1"), &mut held, &mut conn), Response::Error(_)));
    assert!(matches!(
        ask(Request::Hashes { algo: 2, offset: 0, limit: 5 }, &mut held, &mut conn),
        Response::Error(_)
    ));
    assert!(matches!(ask(Request::Ran { ranges: vec![(0, 0)] }, &mut held, &mut conn), Response::Error(_)));
    assert!(matches!(
        ask(
            Request::Search {
                query: "".into(),
                flags: FRESH,
                sort: SortKey::SizeOnDisk.code(),
                utc_offset: 0,
                offset: 0,
                limit: 5,
                match_options: 0
            },
            &mut held,
            &mut conn
        ),
        Response::Error(_)
    ));
    let Response::Status { entries, .. } = ask(Request::Status, &mut held, &mut conn) else { panic!() };
    assert!(entries >= 3);
    // A list with nothing in it is refused and the old one stays; leaving goes back to the machine.
    assert!(matches!(
        ask(Request::FileList { step: 0, data: b"x".to_vec() }, &mut held, &mut conn),
        Response::Done
    ));
    assert!(matches!(
        ask(Request::FileList { step: 2, data: Vec::new() }, &mut held, &mut conn),
        Response::Error(_)
    ));
    assert_eq!(paths(ask(search("jpg"), &mut held, &mut conn)), ["/lists/photo.jpg"]);
    assert!(matches!(
        ask(Request::FileList { step: 3, data: Vec::new() }, &mut held, &mut conn),
        Response::Done
    ));
    assert_eq!(paths(ask(search("txt"), &mut held, &mut conn)), ["/real.txt"]);
    // Another connection never saw the list.
    let mut other = Conn::new(Limits::DEFAULT);
    let mut held_other = None;
    assert_eq!(paths(state.answer_conn(search("txt"), &caller, &mut held_other, &mut other)), ["/real.txt"]);
    std::fs::remove_dir_all(dir).unwrap();
}

#[test]
fn the_total_size_adds_up_the_files_in_a_range_of_results() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    b.push(b"docs", root, 999, 0, FLAG_DIR).unwrap();
    b.push(b"a.txt", root, 10, 0, 0).unwrap();
    b.push(b"b.txt", root, 20, 0, 0).unwrap();
    b.push(b"c.txt", root, 5, 0, 0).unwrap();
    let (state, dir) = state_for_test(b.build(), "state-total-size");
    let caller: Caller = (1000, vec![1000]);
    let (mut held, mut limits) = (None, Limits::DEFAULT);
    let search = Request::Search {
        query: String::new(),
        flags: FRESH,
        sort: SortKey::Name.code(),
        utc_offset: 0,
        offset: 0,
        limit: 1,
        match_options: 0,
    };
    assert!(matches!(state.answer(search, &caller, &mut held, &mut limits), Response::Results { .. }));
    let mut sum = |offset, limit| {
        let r = state.answer(
            Request::Hashes { algo: TOTAL_SIZE, offset, limit },
            &caller,
            &mut held,
            &mut limits,
        );
        let Response::Hashes(list) = r else { panic!("not hashes") };
        u64::from_le_bytes(list[0].clone().try_into().unwrap())
    };
    assert_eq!(sum(0, 1000), 35, "folders add nothing");
    assert_eq!(sum(0, 2), 0, "the two folders first, by name");
    assert_eq!(sum(2, 1000), 35);
    std::fs::remove_dir_all(dir).unwrap();
}

#[test]
fn a_count_only_search_answers_without_ordering_and_a_page_comes_back_ordered() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    for name in ["charlie", "alpha", "bravo"] {
        b.push(name.as_bytes(), root, 0, 0, 0).unwrap();
    }
    let (state, dir) = state_for_test(b.build(), "state-count-only");
    let caller: Caller = (1000, vec![1000]);
    let (mut held, mut limits) = (None, Limits::DEFAULT);
    let search = |flags: u8, limit: u32| Request::Search {
        query: String::new(),
        flags,
        sort: SortKey::Name.code(),
        utc_offset: 0,
        offset: 0,
        limit,
        match_options: 0,
    };
    let names =
        |state: &State, held: &mut Option<Held>, limits: &mut Limits, request: Request| -> Vec<String> {
            let Response::Results { rows, .. } = state.answer(request, &caller, held, limits) else {
                panic!("expected results");
            };
            rows.iter().map(|row| String::from_utf8_lossy(&row.path).into_owned()).collect()
        };
    // Counting the hits does not order them; the first page does, from the same list.
    let counted = state.answer(search(FRESH, 0), &caller, &mut held, &mut limits);
    let Response::Results { total, rows, .. } = counted else { panic!("expected results") };
    assert_eq!((total, rows.len()), (4, 0));
    assert_eq!(
        names(&state, &mut held, &mut limits, search(0, 10)),
        ["/", "/alpha", "/bravo", "/charlie"],
        "folders first, then names"
    );
    // An entry added later is sorted in among the rest by a new search.
    state.apply(&[Change::Upsert {
        path: b"/aardvark".to_vec(),
        size: 0,
        mtime: 0,
        flags: 0,
        perm: Perm::OPEN,
        stamps: everywhere_core::Stamps::default(),
    }]);
    assert_eq!(
        names(&state, &mut held, &mut limits, search(FRESH, 10)),
        ["/", "/aardvark", "/alpha", "/bravo", "/charlie"]
    );
    std::fs::remove_dir_all(dir).unwrap();
}

/// #138: a date with the year last is read in the order of the caller's locale, which the connection says.
#[test]
fn a_connection_says_which_comes_first_the_day_or_the_month() {
    let at = |unix: i64| (unix + 11_644_473_600) * 10_000_000;
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    b.push(b"march.txt", root, 1, at(1_772_625_600), 0).unwrap(); // 2026-03-04 12:00
    b.push(b"april.txt", root, 1, at(1_775_217_600), 0).unwrap(); // 2026-04-03 12:00
    let (state, dir) = state_for_test(b.build(), "state-dates");
    let caller: Caller = (1000, vec![1000]);
    let (mut held, mut conn) = (None, Conn::new(Limits::DEFAULT));
    let mut ask = |request: Request| state.answer_conn(request, &caller, &mut held, &mut conn);
    // Not `FRESH`: a list held from before the order was said must not answer after it.
    let search = || Request::Search {
        query: "file: dm:3/4/2026".into(),
        flags: 0,
        sort: SortKey::Name.code(),
        utc_offset: 0,
        offset: 0,
        limit: 10,
        match_options: 0,
    };
    assert_eq!(paths(ask(search())), ["/march.txt"]);
    assert_eq!(ask(Request::Dates { day_first: true, week_start: 0 }), Response::Done);
    assert_eq!(paths(ask(search())), ["/april.txt"]);
    ask(Request::Limits { budget_mb: 7, seconds: 0, file_mb: 0, pattern_mb: 0 });
    assert_eq!(paths(ask(search())), ["/april.txt"], "other limits leave it");
    // In a file list too.
    let list = b"Filename,Size,Date Modified\n/m.txt,1,2026-03-04T12:00:00\n/a.txt,1,2026-04-03T12:00:00\n";
    for (step, data) in [(0, &b"list.efu"[..]), (1, &list[..]), (2, &b""[..])] {
        assert_eq!(ask(Request::FileList { step, data: data.to_vec() }), Response::Done);
    }
    assert_eq!(paths(ask(search())), ["/a.txt"]);
    std::fs::remove_dir_all(dir).unwrap();
}

#[test]
fn sort_options_add_keys_to_a_connections_searches() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    let docs = b.push(b"docs", root, 0, 0, FLAG_DIR).unwrap();
    b.push(b"b.txt", root, 10, 0, 0).unwrap();
    b.push(b"a.txt", root, 10, 0, 0).unwrap();
    b.push(b"c.txt", root, 5, 0, 0).unwrap();
    let _ = docs;
    let (state, dir) = state_for_test(b.build(), "state-sort-options");
    let caller: Caller = (1000, vec![1000]);
    let (mut held, mut limits) = (None, Limits::DEFAULT);
    let run = |state: &State, held: &mut Option<Held>, limits: &mut Limits, request: Request| {
        state.answer(request, &caller, held, limits)
    };
    let by_size = |limits: &mut Limits, held: &mut Option<Held>| {
        paths(run(
            &state,
            held,
            limits,
            Request::Search {
                query: "txt".into(),
                flags: FRESH,
                sort: SortKey::Size.code(),
                utc_offset: 0,
                offset: 0,
                limit: 100,
                match_options: 0,
            },
        ))
    };
    assert_eq!(
        by_size(&mut limits, &mut held),
        ["/c.txt", "/a.txt", "/b.txt"],
        "ties in size fall back to name"
    );
    let r = run(
        &state,
        &mut held,
        &mut limits,
        Request::SortOptions { mix: false, then: vec![(SortKey::Name.code(), true)] },
    );
    assert!(matches!(r, Response::Done));
    assert!(held.is_none(), "a new order drops the held results");
    assert_eq!(by_size(&mut limits, &mut held), ["/c.txt", "/b.txt", "/a.txt"], "then by name, descending");
    let r = run(
        &state,
        &mut held,
        &mut limits,
        Request::SortOptions { mix: false, then: vec![(SortKey::Title.code(), false)] },
    );
    assert!(matches!(r, Response::Error(_)), "a key that reads file contents cannot be added");
    // The limits request keeps the sort options.
    run(
        &state,
        &mut held,
        &mut limits,
        Request::Limits { budget_mb: 7, seconds: 0, file_mb: 0, pattern_mb: 0 },
    );
    assert_eq!(by_size(&mut limits, &mut held), ["/c.txt", "/b.txt", "/a.txt"]);
    std::fs::remove_dir_all(dir).unwrap();
}

#[test]
fn the_keys_in_a_searchs_text_order_that_search_only() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    for (name, size) in [("b.txt", 10), ("a.txt", 10), ("long.txt", 5), ("c.txt", 5)] {
        b.push(name.as_bytes(), root, size, 0, 0).unwrap();
    }
    let (state, dir) = state_for_test(b.build(), "state-sort-text");
    let caller: Caller = (1000, vec![1000]);
    let (mut held, mut conn) = (None, Conn::new(Limits::DEFAULT));
    let mut ask = |request| state.answer_conn(request, &caller, &mut held, &mut conn);
    let search = |text: &str, offset| Request::Search {
        query: text.into(),
        flags: 0,
        sort: SortKey::Size.code(),
        utc_offset: 0,
        offset,
        limit: 100,
        match_options: 0,
    };
    let plain = ["/c.txt", "/long.txt", "/a.txt", "/b.txt"];
    assert_eq!(paths(ask(search("txt", 0))), plain);
    let both = "txt sort:size;name-descending";
    assert_eq!(paths(ask(search(both, 0))), ["/b.txt", "/a.txt", "/long.txt", "/c.txt"]);
    assert_eq!(paths(ask(search(both, 2))), ["/long.txt", "/c.txt"], "a later page is of the same order");
    assert_eq!(
        paths(ask(search("txt sort:name-length;size-ascending;name-descending", 0))),
        ["/long.txt", "/c.txt", "/b.txt", "/a.txt"]
    );
    assert_eq!(paths(ask(search("txt", 0))), plain, "the next search has none of it");
    // What the connection asked for comes back as well.
    let own = Request::SortOptions { mix: false, then: vec![(SortKey::Name.code(), true)] };
    assert_eq!(ask(own), Response::Done);
    let down = ["/long.txt", "/c.txt", "/b.txt", "/a.txt"];
    assert_eq!(paths(ask(search("txt", 0))), down);
    assert_eq!(paths(ask(search("txt sort:size-ascending;name", 0))), plain);
    assert_eq!(paths(ask(search("txt", 0))), down);
    std::fs::remove_dir_all(dir).unwrap();
}

#[test]
fn limits_are_set_per_connection_and_never_pass_the_ceiling() {
    let mut b = IndexBuilder::new();
    b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    let (state, dir) = state_for_test(b.build(), "state-limits");
    let caller: Caller = (1000, vec![1000]);
    let (mut held, mut limits) = (None, Limits::DEFAULT);
    let r = state.answer(
        Request::Limits { budget_mb: 7, seconds: u32::MAX, file_mb: 0, pattern_mb: 3 },
        &caller,
        &mut held,
        &mut limits,
    );
    assert!(matches!(r, Response::Done));
    assert_eq!(
        (limits.budget, limits.time, limits.file, limits.pattern),
        (7 * MB, Limits::CEILING.time, Limits::DEFAULT.file, 3 * MB)
    );
    std::fs::remove_dir_all(dir).unwrap();
}

#[test]
fn a_client_can_lower_limits_but_not_pass_the_ceilings() {
    let built_in = LimitConfig::BUILT_IN;
    assert_eq!(built_in.asked(0, 0, 0, 0), Limits::DEFAULT);
    let low = built_in.asked(100, 3, 5, 1);
    assert_eq!((low.budget, low.time.as_secs(), low.file, low.pattern), (100 * MB, 3, 5 * MB, MB));
    assert_eq!(built_in.asked(u32::MAX, u32::MAX, u32::MAX, u32::MAX), Limits::CEILING);
}

/// What a window has selected is found again by its paths when an index read anew, with other numbers, takes the place of
/// the one it was selected in.
#[test]
fn a_selection_outlives_a_rescan() {
    let build = |names: &[&str]| {
        let mut b = IndexBuilder::new();
        let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
        let top = b.push(b"top", root, 0, 0, FLAG_DIR).unwrap();
        names.iter().for_each(|name| _ = b.push(name.as_bytes(), top, 1, 0, 0).unwrap());
        let mut index = b.build();
        index.keep_children();
        index
    };
    let (state, dir) = state_for_test(build(&["a.txt", "b.txt", "c.txt", "d.txt"]), "searches-rescan");
    let caller: Caller = (1000, vec![1000]);
    let mut limits = Limits::DEFAULT;
    let search = |flags: u8| Request::Search {
        query: "txt".into(),
        flags,
        sort: SortKey::Name.code(),
        utc_offset: 0,
        offset: 0,
        limit: 10,
        match_options: 0,
    };
    let (mut held, mut other) = (None, None);
    for held in [&mut held, &mut other] {
        state.answer(search(FRESH), &caller, held, &mut limits);
    }
    let select = |ranges| Request::Selection { ranges };
    state.answer(select(vec![(1, 1), (3, 3)]), &caller, &mut held, &mut limits);
    state.answer(select(vec![(2, 2)]), &caller, &mut other, &mut limits);
    // The files come in another order, `b.txt` is gone and there is a new one.
    let fresh = build(&["d.txt", "0.txt", "c.txt", "a.txt"]);
    let order = fresh.name_order();
    state.replace_index(state.record(), |_, _, _| Some((fresh, order)));
    // Requests by position are refused, and lose nothing.
    assert!(matches!(state.answer(Request::Update, &caller, &mut held, &mut limits), Response::Error(_)));
    let late = state.answer(select(vec![(0, 0)]), &caller, &mut held, &mut limits);
    assert!(matches!(late, Response::Error(_)));
    let mut chosen = |held: &mut Option<Held>| match state.answer(
        search(FRESH | KEEP_SELECTION),
        &caller,
        held,
        &mut limits,
    ) {
        Response::Results { rows, selection, .. } => (rows.len(), selection),
        _ => panic!("no results"),
    };
    assert_eq!(chosen(&mut held), (4, vec![(3, 3)]));
    assert_eq!(chosen(&mut other), (4, vec![(2, 2)]));
    // More rows of a list whose index was replaced: another list, of another version, with the same files selected (#345).
    let fresh = build(&["x.txt", "d.txt", "0.txt", "c.txt", "a.txt"]);
    let order = fresh.name_order();
    state.answer(search(FRESH), &caller, &mut held, &mut Limits::DEFAULT.clone());
    state.answer(select(vec![(3, 3)]), &caller, &mut held, &mut Limits::DEFAULT.clone());
    let before = held.as_ref().unwrap().version;
    state.replace_index(state.record(), |_, _, _| Some((fresh, order)));
    let Response::Results { version, .. } =
        state.answer(search(0), &caller, &mut held, &mut Limits::DEFAULT.clone())
    else {
        panic!("no results")
    };
    assert_ne!(version, before);
    assert_eq!(chosen(&mut held), (5, vec![(3, 3)]));
    // A search that is stopped, or is none, leaves the list there was and its selection.
    let ctl = Arc::new(Ctl::default());
    ctl.cancel.store(true, Ordering::Release);
    let wrong = Request::Search {
        query: "size:abc".into(),
        flags: FRESH | KEEP_SELECTION,
        sort: SortKey::Name.code(),
        utc_offset: 0,
        offset: 0,
        limit: 10,
        match_options: 0,
    };
    for (request, ctl) in [(search(FRESH), ctl), (wrong, Arc::default())] {
        let limits = &mut Limits::DEFAULT.clone();
        assert!(matches!(state.answer_with(request, &caller, &mut held, limits, &ctl), Response::Error(_)));
        assert_eq!(held.as_ref().map(|h| h.ids.len()), Some(5));
        assert_eq!(chosen(&mut held), (5, vec![(3, 3)]));
    }
    // Results that are dropped because the rights changed: the numbers are what they were.
    state.drop_results();
    assert_eq!(chosen(&mut held), (5, vec![(3, 3)]));
    // One deleted and made again before the index is replaced is another file.
    let path = b"/top/d.txt".to_vec();
    state.apply(&[everywhere_core::Change::Remove { path: path.clone() }]);
    state.apply(&[everywhere_core::Change::Upsert {
        path,
        size: 1,
        mtime: 0,
        flags: 0,
        perm: Perm::OPEN,
        stamps: everywhere_core::Stamps::default(),
    }]);
    let fresh = build(&["x.txt", "d.txt", "0.txt", "c.txt", "a.txt"]);
    let order = fresh.name_order();
    state.replace_index(state.record(), |_, _, _| Some((fresh, order)));
    assert_eq!(chosen(&mut held), (5, vec![]));
    std::fs::remove_dir_all(dir).unwrap();
}

/// A search that keeps the selection finds it as well when the index is replaced while it runs (#422).
#[test]
fn the_selection_is_found_when_the_index_is_replaced_during_the_search() {
    let build = || {
        let mut b = IndexBuilder::new();
        let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
        for i in 0..8_000 {
            b.push(format!("file {i}.txt").as_bytes(), root, 1, 0, 0).unwrap();
        }
        b.build()
    };
    let (state, dir) = state_for_test(build(), "selected-while-replaced");
    let caller: Caller = (1000, vec![1000]);
    let mut limits = Limits::DEFAULT;
    let mut held = None;
    let search = |flags| Request::Search {
        query: "regex:^file.*[0-9]7\\.txt$".into(),
        flags,
        sort: SortKey::Modified.code(),
        utc_offset: 0,
        offset: 0,
        limit: 10,
        match_options: 0,
    };
    state.answer(search(FRESH), &caller, &mut held, &mut limits);
    state.answer(Request::Selection { ranges: vec![(3, 5)] }, &caller, &mut held, &mut limits);
    let over = AtomicBool::new(false);
    std::thread::scope(|scope| {
        let replaced = scope.spawn(|| {
            let mut times = 0;
            while !over.load(Ordering::Acquire) {
                let fresh = build();
                let order = fresh.name_order();
                state.replace_index(state.record(), |_, _, _| Some((fresh, order)));
                times += 1;
            }
            times
        });
        let began = Instant::now();
        let (mut asked, mut lost) = (0, 0);
        while began.elapsed() < Duration::from_secs(4) {
            let answer = state.answer(
                search(FRESH | KEEP_SELECTION),
                &caller,
                &mut held,
                &mut Limits::DEFAULT.clone(),
            );
            let Response::Results { selection, .. } = answer else { panic!("no results") };
            asked += 1;
            lost += usize::from(selection.iter().map(|r| r.1 - r.0 + 1).sum::<u32>() != 3);
        }
        over.store(true, Ordering::Release);
        let replaced = replaced.join().unwrap();
        assert!(replaced > 3 && asked > 3, "{replaced} times, {asked} searches");
        assert_eq!(lost, 0, "of {asked} searches");
    });
    std::fs::remove_dir_all(dir).unwrap();
}

/// Who replaces the index holds it and waits for what is selected: a search that waits for the index must not keep that.
#[test]
fn a_search_that_waits_for_the_index_does_not_keep_the_selection() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    for i in 0..100 {
        b.push(format!("file {i}.txt").as_bytes(), root, 1, 0, 0).unwrap();
    }
    let (state, dir) = state_for_test(b.build(), "selection-not-kept");
    let caller: Caller = (1000, vec![1000]);
    let mut held = None;
    let search = |flags| Request::Search {
        query: "regex:^file.*7\\.txt$".into(),
        flags,
        sort: SortKey::Modified.code(),
        utc_offset: 0,
        offset: 0,
        limit: 10,
        match_options: 0,
    };
    state.answer(search(FRESH), &caller, &mut held, &mut Limits::DEFAULT.clone());
    state.answer(
        Request::Selection { ranges: vec![(3, 5)] },
        &caller,
        &mut held,
        &mut Limits::DEFAULT.clone(),
    );
    let selected = held.as_ref().unwrap().selected.clone();
    std::thread::scope(|scope| {
        // The search gets as far as what the caller may see, with an index it does not hold.
        let stopped = lock(&state.visibility);
        let searching = scope.spawn(|| {
            state.answer(search(FRESH | KEEP_SELECTION), &caller, &mut held, &mut Limits::DEFAULT.clone())
        });
        let began = Instant::now();
        while !lock(&state.lent).iter().any(|lent| lent.strong_count() > 0) {
            assert!(began.elapsed() < Duration::from_secs(20), "the search holds the index");
            std::thread::sleep(Duration::from_millis(1));
        }
        let live = state.write();
        drop(stopped);
        // It goes on to the order, for which it waits for the index.
        std::thread::sleep(Duration::from_millis(300));
        let waits = !searching.is_finished();
        let free = selected.try_lock().is_ok();
        drop(live);
        let Response::Results { selection, .. } = searching.join().unwrap() else { panic!("no results") };
        assert!(waits, "the search did not wait for the index");
        assert!(free, "the selection is locked by a search that waits");
        assert_eq!(selection, [(3, 5)]);
    });
    std::fs::remove_dir_all(dir).unwrap();
}

/// A list is put in order only as far as rows were asked for. Rows that were shown stay at their places when others are
/// fetched, and what is named by its place is what the caller sees there (#346).
#[test]
fn places_in_a_list_that_is_in_order_only_in_part() {
    const FILES: usize = 5000;
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    let top = b.push(b"top", root, 0, 0, FLAG_DIR).unwrap();
    for i in 0..FILES {
        let n = i * 1237 % FILES;
        b.push(format!("{n:04}.txt").as_bytes(), top, 100 + n as u64, (FILES - n) as i64, 0).unwrap();
    }
    let mut index = b.build();
    index.keep_children();
    let (state, dir) = state_for_test(index, "searches-places");
    let caller: Caller = (1000, vec![1000]);
    let page = |held: &mut Option<Held>, sort: SortKey, flags: u8, offset: u32| {
        let request = Request::Search {
            query: "txt".into(),
            flags,
            sort: sort.code(),
            utc_offset: 0,
            offset,
            limit: 10,
            match_options: 0,
        };
        match state.answer(request, &caller, held, &mut Limits::DEFAULT.clone()) {
            Response::Results { rows, selection, .. } => {
                (rows.into_iter().map(|r| r.path).collect::<Vec<_>>(), selection)
            }
            _ => panic!("no results"),
        }
    };
    let name = |n: usize| format!("/top/{n:04}.txt").into_bytes();
    for sort in [SortKey::Name, SortKey::Size] {
        let at = |n: usize| (n..n + 10).map(name).collect::<Vec<_>>();
        let mut held = None;
        assert_eq!(page(&mut held, sort, FRESH, 0).0, at(0));
        assert_eq!(page(&mut held, sort, 0, 3000).0, at(3000));
        assert_eq!(page(&mut held, sort, 0, 500).0, at(500));
        assert_eq!(page(&mut held, sort, 0, 3000).0, at(3000));
        // One that was shown, and some that were not: neither changes when the order does.
        let keep = |ranges: Vec<(u32, u32)>| {
            let mut held = None;
            page(&mut held, sort, FRESH, 0);
            page(&mut held, sort, 0, 3000);
            page(&mut held, sort, 0, 500);
            let chosen = Request::Selection { ranges };
            assert_eq!(
                state.answer(chosen, &caller, &mut held, &mut Limits::DEFAULT.clone()),
                Response::Done
            );
            page(&mut held, SortKey::Modified, FRESH | KEEP_SELECTION, 0).1
        };
        let last = FILES as u32 - 1;
        assert_eq!(keep(vec![(3005, 3005)]), [(last - 3005, last - 3005)]);
        assert_eq!(keep(vec![(5, 5), (3500, 4000)]), [(last - 4000, last - 3500), (last - 5, last - 5)]);
        assert_eq!(keep(vec![(100, last)]), [(0, last - 100)]);
        // The size of a part of it.
        let mut held = None;
        page(&mut held, sort, FRESH, 0);
        let size = Request::Hashes { algo: TOTAL_SIZE, offset: 2000, limit: 100 };
        let sum: u64 = (2000..2100).map(|n| 100 + n).sum();
        let answer = state.answer(size, &caller, &mut held, &mut Limits::DEFAULT.clone());
        assert_eq!(answer, Response::Hashes(vec![sum.to_le_bytes().to_vec()]));
    }
    std::fs::remove_dir_all(dir).unwrap();
}

/// Requests in any sequence, against a model that sorts everything and keeps the selection by path (#353): searches, pages
/// from anywhere, selections, sizes and updates, while files change and the index is replaced. `RANDOM_SECONDS` runs it
/// longer, `RANDOM_SEED` starts it elsewhere.
#[test]
fn requests_in_any_sequence_agree_with_a_simple_model() {
    use std::collections::{BTreeMap, HashSet};
    type Files = BTreeMap<String, u64>;
    let number = |name: &str, or: u64| std::env::var(name).ok().and_then(|v| v.parse().ok()).unwrap_or(or);
    let (seconds, first) = (number("RANDOM_SECONDS", 0), number("RANDOM_SEED", 1));
    let build = |files: &Files, turn: usize| {
        let mut b = IndexBuilder::new();
        let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
        let top = b.push(b"top", root, 0, 0, FLAG_DIR).unwrap();
        let mut all: Vec<_> = files.iter().collect();
        // Other numbers for the entries each time.
        let by = turn % all.len().max(1);
        all.rotate_left(by);
        for (name, size) in all {
            b.push(name.as_bytes(), top, *size, 0, 0).unwrap();
        }
        let mut index = b.build();
        index.keep_children();
        index
    };
    let caller: Caller = (1000, vec![1000]);
    let began = Instant::now();
    let mut seed = first;
    while seed < first + 12 || began.elapsed().as_secs() < seconds {
        let mut random = seed.wrapping_mul(0x9e37_79b9_7f4a_7c15) | 1;
        let mut next = |n: usize| {
            random ^= random << 13;
            random ^= random >> 7;
            random ^= random << 17;
            (random >> 20) as usize % n.max(1)
        };
        let mut files: Files =
            (0..700).map(|_| (format!("{:04}.txt", next(3000)), next(200) as u64)).collect();
        let (state, dir) = state_for_test(build(&files, 0), &format!("model-{seed}"));
        let mut held = None;
        // The search the caller made last, and what it may know of its list: the row at each place it has seen, or all.
        let (mut query, mut sort, mut down) = ("txt", SortKey::Name, false);
        let mut version = 0;
        let mut total = 0;
        let mut seen: HashMap<u32, String> = HashMap::new();
        let mut whole: Option<Vec<String>> = None;
        let mut chosen: HashSet<String> = HashSet::new();
        // Removed since the list was made: a file of that name is another one, though the list still shows the one before.
        let mut removed: HashSet<String> = HashSet::new();
        let mut replaced = false;
        let mut log = Vec::new();
        for step in 0..150 {
            let what = if step == 0 { 0 } else { next(20) };
            log.push(what);
            let list = |files: &Files, query: &str, sort: SortKey, down: bool| {
                let wanted = query.split(' ').next().unwrap();
                let mut all: Vec<_> = files.iter().filter(|(name, _)| name.contains(wanted)).collect();
                if sort == SortKey::Size {
                    all.sort_by_key(|(name, size)| (**size, *name));
                }
                if down {
                    all.reverse();
                }
                all.into_iter().map(|(name, _)| name.clone()).collect::<Vec<_>>()
            };
            let at = format!("seed {seed}, step {step}, {log:?}");
            // A page of the list there is, or the first one of a new search.
            let mut page = None;
            match what {
                0..=3 => {
                    if next(2) == 0 {
                        query = ["txt", "1 txt", "12 txt"][next(3)];
                    }
                    if next(2) == 0 {
                        (sort, down) = ([SortKey::Name, SortKey::Size][next(2)], next(2) == 0);
                    }
                    page = Some((
                        if next(3) == 0 { FRESH } else { FRESH | KEEP_SELECTION },
                        0,
                        1 + next(60) as u32,
                    ));
                }
                4..=9 => page = Some((0, next(total + 20) as u32, 1 + next(100) as u32)),
                10..=12 => {
                    for _ in 0..1 + next(8) {
                        let some = files.keys().nth(next(files.len())).cloned();
                        let (name, gone) = match next(3) {
                            0 => (some.unwrap_or_default(), true),
                            1 => (some.unwrap_or("0000.txt".into()), false),
                            _ => (format!("{:04}.txt", next(3000)), false),
                        };
                        let path = format!("/top/{name}").into_bytes();
                        if gone {
                            files.remove(&name);
                            chosen.remove(&name);
                            removed.insert(name);
                            state.apply(&[everywhere_core::Change::Remove { path }]);
                        } else {
                            let size = next(200) as u64;
                            files.insert(name, size);
                            state.apply(&[everywhere_core::Change::Upsert {
                                path,
                                size,
                                mtime: 0,
                                flags: 0,
                                perm: Perm::OPEN,
                                stamps: everywhere_core::Stamps::default(),
                            }]);
                        }
                    }
                    whole = None;
                }
                13 => {
                    let fresh = build(&files, 1 + next(500));
                    let order = fresh.name_order();
                    state.replace_index(state.record(), |_, _, _| Some((fresh, order)));
                    replaced = true;
                }
                14..=16 if total > 0 => {
                    let mut ranges: Vec<(u32, u32)> = Vec::new();
                    let mut from = next(total) as u32;
                    for _ in 0..1 + next(3) {
                        let last = (from as usize + next(40)).min(total - 1) as u32;
                        if from <= last {
                            ranges.push((from, last));
                        }
                        from = last + 2 + next(50) as u32;
                    }
                    let request = Request::Selection { ranges: ranges.clone() };
                    match state.answer(request, &caller, &mut held, &mut Limits::DEFAULT.clone()) {
                        Response::Done => {
                            assert!(!replaced, "places of a list that is gone were taken: {at}");
                            // What is there is what the caller sees when it asks.
                            chosen.clear();
                            for (first, last) in ranges {
                                let request = Request::Search {
                                    query: query.into(),
                                    flags: if down { DESCENDING } else { 0 },
                                    sort: sort.code(),
                                    utc_offset: 0,
                                    offset: first,
                                    limit: last - first + 1,
                                    match_options: 0,
                                };
                                let answer =
                                    state.answer(request, &caller, &mut held, &mut Limits::DEFAULT.clone());
                                let Response::Results { rows, .. } = answer else { panic!("no rows: {at}") };
                                assert_eq!(rows.len() as u32, last - first + 1, "{at}");
                                for (place, row) in (first..).zip(rows) {
                                    let name = String::from_utf8(row.path[5..].to_vec()).unwrap();
                                    let known = seen.entry(place).or_insert_with(|| name.clone());
                                    assert_eq!(*known, name, "place {place} has another file: {at}");
                                    if files.contains_key(&name) && !removed.contains(&name) {
                                        chosen.insert(name);
                                    }
                                }
                            }
                        }
                        Response::Error(_) => assert!(replaced, "a selection was refused: {at}"),
                        _ => panic!("{at}"),
                    }
                }
                17 if !replaced && whole.is_some() && total > 0 => {
                    let list = whole.as_ref().unwrap();
                    let (from, limit) = (next(total), 1 + next(200));
                    let sum: u64 = list.iter().skip(from).take(limit).map(|name| files[name]).sum();
                    let request =
                        Request::Hashes { algo: TOTAL_SIZE, offset: from as u32, limit: limit as u32 };
                    let answer = state.answer(request, &caller, &mut held, &mut Limits::DEFAULT.clone());
                    assert_eq!(answer, Response::Hashes(vec![sum.to_le_bytes().to_vec()]), "{at}");
                }
                18 | 19 => {
                    match state.answer(Request::Update, &caller, &mut held, &mut Limits::DEFAULT.clone()) {
                        Response::Update { total: all, version: now, .. } => {
                            assert!(!replaced, "{at}");
                            let now_there = list(&files, query, sort, down);
                            assert_eq!(all as usize, now_there.len(), "{at}");
                            (total, version) = (all as usize, now);
                            seen.clear();
                            removed.clear();
                            whole = Some(now_there);
                            page = Some((0, next(total + 1) as u32, 50));
                        }
                        Response::Error(_) => page = Some((FRESH | KEEP_SELECTION, 0, 50)),
                        _ => panic!("{at}"),
                    }
                }
                _ => {}
            }
            let Some((flags, offset, limit)) = page else { continue };
            let request = Request::Search {
                query: query.into(),
                flags: flags | if down { DESCENDING } else { 0 },
                sort: sort.code(),
                utc_offset: 0,
                offset,
                limit,
                match_options: 0,
            };
            let answer = state.answer(request, &caller, &mut held, &mut Limits::DEFAULT.clone());
            let Response::Results { total: all, version: now, selection, rows } = answer else {
                panic!("no results: {at}")
            };
            let another = flags & FRESH != 0 || replaced;
            if another {
                assert!(flags & FRESH != 0 || now != version, "another list under the same version: {at}");
                let there = list(&files, query, sort, down);
                assert_eq!(all as usize, there.len(), "{at}");
                if flags & FRESH != 0 && flags & KEEP_SELECTION == 0 {
                    chosen.clear();
                }
                let places: Vec<u32> = selection.iter().flat_map(|&(first, last)| first..=last).collect();
                let wanted: Vec<u32> =
                    (0u32..).zip(&there).filter(|(_, name)| chosen.contains(*name)).map(|(n, _)| n).collect();
                assert_eq!(places, wanted, "the selection: {at}");
                seen.clear();
                removed.clear();
                (total, version, whole, replaced) = (all as usize, now, Some(there), false);
            }
            assert_eq!((all as usize, now), (total, version), "{at}");
            assert_eq!(rows.len(), total.saturating_sub(offset as usize).min(limit as usize), "{at}");
            for (place, row) in (offset..).zip(rows) {
                let name = String::from_utf8(row.path[5..].to_vec()).unwrap();
                if let Some(list) = &whole {
                    assert_eq!(name, list[place as usize], "place {place}: {at}");
                }
                let known = seen.entry(place).or_insert_with(|| name.clone());
                assert_eq!(*known, name, "place {place} has another file: {at}");
            }
            let once: HashSet<&String> = seen.values().collect();
            assert_eq!(once.len(), seen.len(), "a file is at two places: {at}");
        }
        std::fs::remove_dir_all(dir).unwrap();
        seed += 1;
    }
}

/// A window that opens says again how lists are ordered: the same is no reason to lose the list of the others (#386).
#[test]
fn the_same_sort_options_again_keep_the_list_and_its_selection() {
    let dir = std::env::temp_dir().join(format!("everywhered-same-sort-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&dir);
    std::fs::create_dir(&dir).unwrap();
    for name in ["a.txt", "b.txt"] {
        std::fs::write(dir.join(name), "x").unwrap();
    }
    let (state, storage) = state_for_test(index_of(&dir), "same-sort-state");
    let me = std::fs::metadata(&dir).unwrap();
    let caller: Caller = (me.uid(), vec![me.gid()]);
    let (mut held, mut limits) = (None, Limits::DEFAULT);
    assert_eq!(paths(search(&state, &caller, &mut held, "txt", SortKey::Name.code())).len(), 2);
    let mut ask = |request| {
        let answer = state.answer(request, &caller, &mut held, &mut limits);
        (answer, held.as_ref().map(|h| lock(&h.selected).ids.len()))
    };
    assert_eq!(ask(Request::Selection { ranges: vec![(0, 0)] }), (Response::Done, Some(1)));
    assert_eq!(ask(Request::SortOptions { mix: false, then: Vec::new() }), (Response::Done, Some(1)));
    assert_eq!(ask(Request::SortOptions { mix: true, then: Vec::new() }), (Response::Done, None));
    std::fs::remove_dir_all(dir).unwrap();
    std::fs::remove_dir_all(storage).unwrap();
}

/// Requests for numbers are stopped when the window wants something else (#390): the files not looked at yet are not
/// files without a number.
#[test]
fn a_stopped_request_for_file_numbers_is_not_answered_with_empty_ones() {
    let dir = std::env::temp_dir().join(format!("everywhered-stopped-numbers-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&dir);
    std::fs::create_dir(&dir).unwrap();
    std::fs::write(dir.join("a.txt"), "x").unwrap();
    let (state, storage) = state_for_test(index_of(&dir), "stopped-numbers-state");
    let me = std::fs::metadata(&dir).unwrap();
    let caller: Caller = (me.uid(), vec![me.gid()]);
    let mut held = None;
    assert_eq!(paths(search(&state, &caller, &mut held, "a.txt", SortKey::Name.code())).len(), 1);
    for algo in [FILE_ID, PARENT_FILE_ID, DISK_SIZE, HARD_LINKS] {
        let mut ask = |stopped| {
            let ctl = Arc::new(Ctl::default());
            ctl.cancel.store(stopped, Ordering::Release);
            let request = Request::Hashes { algo, offset: 0, limit: 1 };
            state.answer_with(request, &caller, &mut held, &mut Limits::DEFAULT.clone(), &ctl)
        };
        assert_eq!(ask(true), Response::Error(CANCELLED.into()));
        assert!(matches!(ask(false), Response::Hashes(numbers) if numbers[0].len() == 8));
    }
    std::fs::remove_dir_all(dir).unwrap();
    std::fs::remove_dir_all(storage).unwrap();
}
