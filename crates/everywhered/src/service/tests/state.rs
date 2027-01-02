//! What is saved, run histories, the administrator's file, and the HTTP and ETP servers.

use super::*;

#[test]
fn a_damaged_saved_file_is_left_out_and_the_others_are_kept() {
    let (state, dir) = state_for_test(many_files(40), "damaged");
    fill(&state, 40);
    state.save().unwrap();
    // What a cut off save left goes; a file that is not the service's stays.
    for name in ["runs.tmp", "sort-8.db.tmp", "notes.tmp", "sort-notes.tmp"] {
        std::fs::write(dir.join(name), b"part").unwrap();
    }
    assert_eq!(counts(&Saved::load(&dir)), [40; 5]);
    let left: Vec<bool> = ["runs.tmp", "sort-8.db.tmp", "notes.tmp", "sort-notes.tmp"]
        .map(|name| dir.join(name).exists())
        .to_vec();
    assert_eq!(left, [false, false, true, true]);
    for (which, name) in SAVED.into_iter().enumerate() {
        let file = dir.join(name);
        let good = std::fs::read(&file).unwrap();
        let body = good.len() - savefile::END_LEN;
        let mut damaged = Vec::new();
        for at in (0..good.len()).step_by(good.len() / 40).chain(body..good.len()) {
            let mut bad = good.clone();
            bad[at] ^= 1 << (at % 8);
            damaged.push((format!("bit in byte {at}"), bad));
            // Cut right before its checksum it is a whole file as an older version wrote it.
            if at != body {
                damaged.push((format!("cut at {at}"), good[..at].to_vec()));
            }
        }
        for (what, bad) in damaged {
            std::fs::write(&file, bad).unwrap();
            let mut expected = [40; 5];
            expected[which] = 0;
            assert_eq!(counts(&Saved::load(&dir)), expected, "{name}, {what}");
        }
        // The run history is the one that cannot be made again.
        assert_eq!(dir.join("runs.db.damaged").exists(), name == Saved::RUNS);
        let _ = std::fs::remove_file(dir.join("runs.db.damaged"));
        std::fs::write(&file, &good[..body]).unwrap();
        assert_eq!(counts(&Saved::load(&dir)), [40; 5], "{name} from an older version");
    }
    std::fs::remove_dir_all(dir).unwrap();
}

/// All of a file is written each time and something changes all day: a young file waits, an old one and a save
/// that was asked for do not.
#[test]
fn a_file_saved_a_moment_ago_is_not_written_again_for_every_change() {
    let (state, dir) = state_for_test(many_files(40), "due");
    fill(&state, 40);
    state.save().unwrap();
    let written = || SAVED.map(|name| std::fs::metadata(dir.join(name)).unwrap().modified().unwrap());
    let first = written();
    fill(&state, 40);
    let path = state.read().index.path_bytes(1);
    state.apply(&[Change::Remove { path }]);
    state.save_what_is_due().unwrap();
    let runs = SAVED.iter().position(|&name| name == Saved::RUNS).unwrap();
    for (which, (now, then)) in written().into_iter().zip(first).enumerate() {
        // The run history cannot be made again, and is small.
        assert!(now == then || which == runs, "{}", SAVED[which]);
    }
    let old = std::time::SystemTime::now() - Duration::from_secs(3600);
    for name in SAVED {
        std::fs::File::options().write(true).open(dir.join(name)).unwrap().set_modified(old).unwrap();
    }
    state.save_what_is_due().unwrap();
    assert!(written().into_iter().zip(first).filter(|(now, then)| now > then).count() >= 4, "they are due");
    let second = written();
    let path = state.read().index.path_bytes(2);
    state.apply(&[Change::Remove { path }]);
    state.save().unwrap();
    assert!(written()[0] > second[0], "and a save that is asked for waits for nothing");
    std::fs::remove_dir_all(dir).unwrap();
}

/// Without a checksum (an older version's file) what is read is not known to be what was written: it may be taken or
/// refused, but the service starts, and with what it took it can search and save.
#[test]
fn damage_no_checksum_tells_of_does_not_stop_the_service() {
    let (state, dir) = state_for_test(many_files(40), "damaged-old");
    fill(&state, 40);
    state.save().unwrap();
    let mut seed = 249u64;
    let mut random = |below: usize| {
        seed ^= seed << 13;
        seed ^= seed >> 7;
        seed ^= seed << 17;
        (seed >> 16) as usize % below
    };
    for name in SAVED {
        let file = dir.join(name);
        let mut good = std::fs::read(&file).unwrap();
        good.truncate(good.len() - savefile::END_LEN);
        for _ in 0..400 {
            let mut bad = good.clone();
            for _ in 0..=random(4) {
                let at = random(bad.len());
                match random(3) {
                    0 => bad[at] = random(256) as u8,
                    1 => bad[at..].iter_mut().take(4).for_each(|byte| *byte = 0xff),
                    _ => bad[at..].iter_mut().take(8).for_each(|byte| *byte = 0),
                }
            }
            std::fs::write(&file, bad).unwrap();
            counts(&Saved::load(&dir));
            if name == Saved::INDEX
                && let Ok(index) = Index::load(&file)
            {
                (0..index.len() as u32).for_each(|id| drop(index.path_bytes(id)));
                index.save(&dir.join("again")).unwrap();
            }
        }
        std::fs::write(&file, &good).unwrap();
    }
    std::fs::remove_dir_all(dir).unwrap();
}

#[test]
fn a_file_that_cannot_be_written_keeps_its_old_contents_and_the_others_are_saved() {
    let (state, dir) = state_for_test(many_files(20), "full");
    for (which, name) in SAVED.into_iter().enumerate() {
        fill(&state, 10);
        state.saved.store(u64::MAX, Ordering::Release);
        state.save().unwrap();
        let old = std::fs::read(dir.join(name)).unwrap();
        fill(&state, 20);
        state.saved.store(u64::MAX, Ordering::Release);
        // Every write to /dev/full fails as on a full disk.
        std::os::unix::fs::symlink("/dev/full", savefile::temporary(&dir.join(name))).unwrap();
        let error = state.save().unwrap_err();
        assert_eq!(error.kind(), io::ErrorKind::StorageFull, "{name}: {error}");
        assert!(!savefile::temporary(&dir.join(name)).is_symlink(), "{name}");
        assert_eq!(std::fs::read(dir.join(name)).unwrap(), old, "{name}");
        let mut expected = [20; 5];
        if which > 0 {
            expected[which] = 10;
        }
        assert_eq!(counts(&Saved::load(&dir)), expected, "{name}");
        // With room again the next save writes what is still missing.
        state.save().unwrap();
        assert_eq!(counts(&Saved::load(&dir)), [20; 5], "{name}");
        assert_eq!(state.saved.load(Ordering::Acquire), state.batches.load(Ordering::Acquire));
    }
    std::fs::remove_dir_all(dir).unwrap();
}

/// The child of the next test: saves until it is killed.
#[test]
#[ignore = "run by saves_that_are_killed_leave_whole_files"]
fn save_until_killed() {
    let Some(dir) = std::env::var_os("EVERYWHERED_TEST_KILLED").map(PathBuf::from) else { return };
    let (mut state, own) = state_for_test(many_files(3000), "killed-child");
    std::fs::remove_dir_all(own).unwrap();
    state.index_file = dir.join(Saved::INDEX);
    state.props_file = dir.join(Saved::PROPS);
    state.journal_file = dir.join(Saved::JOURNAL);
    state.runs_file = dir.join(Saved::RUNS);
    state.hashes_file = dir.join(Saved::HASHES);
    // It ends by itself should the test that started it fail before it kills it.
    let started = Instant::now();
    for round in (0u32..).take_while(|_| started.elapsed() < Duration::from_secs(90)) {
        fill(&state, 1000 + round % 2 * 1000);
        state.saved.store(u64::MAX, Ordering::Release);
        state.save().unwrap();
    }
}

#[test]
fn saves_that_are_killed_leave_whole_files() {
    let dir = std::env::temp_dir().join(format!("everywhered-killed-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&dir);
    std::fs::create_dir(&dir).unwrap();
    let mut unfinished = HashSet::new();
    for round in 0..40u64 {
        let mut child = std::process::Command::new(std::env::current_exe().unwrap())
            .args(["--ignored", "--exact", "service::tests::state::save_until_killed"])
            .env("EVERYWHERED_TEST_KILLED", &dir)
            .stdout(std::process::Stdio::null())
            .spawn()
            .unwrap();
        let hashes = dir.join(Saved::HASHES);
        let started = Instant::now();
        while !hashes.exists() || !dir.join(Saved::PROPS).exists() {
            assert!(started.elapsed() < Duration::from_secs(60), "the child saved nothing");
            std::thread::sleep(Duration::from_millis(1));
        }
        std::thread::sleep(Duration::from_micros(20_000 + round * 1_700));
        child.kill().unwrap();
        child.wait().unwrap();
        for entry in std::fs::read_dir(&dir).unwrap() {
            let name = entry.unwrap().file_name().into_string().unwrap();
            if name.ends_with(".tmp") {
                unfinished.insert(name);
            }
        }
        let saved = Saved::load(&dir);
        let [index, others @ ..] = counts(&saved);
        assert_eq!(index, 3000, "round {round}");
        assert!(others.iter().all(|n| [1000, 2000].contains(n)), "round {round}: {others:?}");
        assert_eq!(std::fs::read_dir(&dir).unwrap().count(), SAVED.len(), "round {round}");
        let found = saved.index.unwrap().search("file-2999.txt", Default::default());
        assert_eq!(found.len(), 1);
    }
    eprintln!("cut off while writing: {unfinished:?}");
    assert!(!unfinished.is_empty(), "no save was cut off");
    std::fs::remove_dir_all(dir).unwrap();
}

/// No way of adding to a run history gets an account past the limit, dates alike or not.
#[test]
fn one_accounts_run_history_stays_within_its_limit() {
    let path = |n: usize| format!("/made/up/{n:06}").into_bytes();
    let mut runs = RunStore::default();
    runs.note(7, b"/opened".to_vec(), 1000);
    for n in 0..RUN_MAX + 10 {
        runs.set(7, path(n), 1);
    }
    assert!(runs.users[&7].len() <= RUN_MAX);
    assert!(runs.users[&7].contains_key(&b"/opened"[..]), "the latest one opened stays");
    runs.import(7, (0..2 * RUN_MAX).map(|n| (path(n), 1, 5)).collect());
    assert!(runs.users[&7].len() <= RUN_MAX);
    for n in 0..RUN_MAX + 10 {
        runs.note(8, path(n), 9);
    }
    assert!(runs.users[&8].len() <= RUN_MAX);
}

#[test]
fn imported_run_history_merges_and_stays_with_its_user() {
    let mut store = RunStore::default();
    store.import(1000, vec![(b"/a".to_vec(), 3, 50), (b"/b".to_vec(), 1, 10), (Vec::new(), 9, 9)]);
    store.import(1000, vec![(b"/a".to_vec(), 2, 70), (b"/b".to_vec(), 4, 5)]);
    store.import(2000, vec![(b"/a".to_vec(), 7, 1)]);
    assert_eq!(store.users[&1000][&b"/a".to_vec()], (3, 70));
    assert_eq!(store.users[&1000][&b"/b".to_vec()], (4, 10));
    assert_eq!(store.users[&1000].len(), 2, "an empty path is dropped");
    assert_eq!(store.users[&2000][&b"/a".to_vec()], (7, 1));
    assert!(store.dirty && store.version == 3);
}

#[test]
fn a_run_history_is_listed_whole_and_only_to_its_owner() {
    let dir = std::env::temp_dir().join(format!("everywhered-run-list-{}", std::process::id()));
    std::fs::create_dir_all(dir.join("closed")).unwrap();
    for name in ["here.txt", "closed/secret.txt"] {
        std::fs::write(dir.join(name), "x").unwrap();
    }
    std::fs::set_permissions(dir.join("closed"), std::fs::Permissions::from_mode(0o700)).unwrap();
    let (state, state_dir) = state_for_test(index_of(&dir), "state-run-list");
    let path = |name: &str| dir.join(name).into_os_string().into_encoded_bytes();
    let other: Caller = (2001, vec![2001]);
    let ask = |caller: &Caller, offset, limit| {
        let (mut held, mut limits, ctl) = (None, Limits::DEFAULT, Arc::new(Ctl::default()));
        match state.answer_with(Request::Runs { offset, limit }, caller, &mut held, &mut limits, &ctl) {
            Response::Runs { total, entries } => (total, entries),
            other => panic!("{other:?}"),
        }
    };
    assert_eq!(ask(&other, 0, 10), (0, Vec::new()));
    // Anybody can put any path into their own history: the answer must not tell whether it is there.
    let items = vec![
        (path("here.txt"), 2, 50),
        (path("gone.txt"), 4, 90),
        (path("closed/secret.txt"), 1, 70),
        (path("closed/no-such.txt"), 1, 60),
    ];
    lock(&state.runs).import(2001, items);
    let (total, entries) = ask(&other, 0, 10);
    let seen: Vec<_> = entries.iter().map(|e| (e.path.clone(), e.count, e.date, e.found)).collect();
    let want = [
        (path("gone.txt"), 4, 90, false),
        (path("closed/secret.txt"), 1, 70, false),
        (path("closed/no-such.txt"), 1, 60, false),
        (path("here.txt"), 2, 50, true),
    ];
    assert_eq!((total, seen), (4, want.to_vec()));
    let (total, entries) = ask(&other, 1, 2);
    assert_eq!((total, entries.len(), entries[0].date, entries[1].date), (4, 2, 70, 60));
    assert!(ask(&other, 4, 10).1.is_empty() && ask(&other, u32::MAX, u32::MAX).1.is_empty());
    assert_eq!(ask(&(2002, vec![2001]), 0, 10), (0, Vec::new()), "nobody sees another's history");
    std::fs::remove_dir_all(&dir).unwrap();
    let _ = std::fs::remove_dir_all(state_dir);
}

#[test]
fn a_set_run_count_replaces_and_zero_forgets() {
    let mut store = RunStore::default();
    store.import(1000, vec![(b"/a".to_vec(), 5, 50)]);
    store.set(1000, b"/a".to_vec(), 2);
    assert_eq!(store.users[&1000][&b"/a".to_vec()], (2, 50), "the count is replaced and the date kept");
    store.set(1000, b"/b".to_vec(), 4);
    assert_eq!(store.users[&1000][&b"/b".to_vec()], (4, 0));
    store.set(1000, b"/a".to_vec(), 0);
    assert!(!store.users[&1000].contains_key(b"/a".as_slice()));
    store.set(1000, Vec::new(), 9);
    assert_eq!(store.users[&1000].len(), 1, "an empty path is dropped");
    store.set(2000, b"/c".to_vec(), 1);
    store.set(1000, Vec::new(), 0);
    assert!(store.users[&1000].is_empty(), "no path and no count forget the caller's whole history");
    assert_eq!(store.users[&2000].len(), 1, "and nobody else's");
}

/// One request over a real connection: the whole reply as text.
fn http_get(port: u16, request: &str) -> String {
    use std::io::{Read, Write};
    let mut s = std::net::TcpStream::connect(("127.0.0.1", port)).unwrap();
    s.set_read_timeout(Some(Duration::from_secs(10))).unwrap();
    s.write_all(request.as_bytes()).unwrap();
    let mut out = Vec::new();
    let _ = s.read_to_end(&mut out);
    String::from_utf8_lossy(&out).into_owned()
}

#[test]
fn the_search_page_answers_one_account_and_nobody_without_the_password() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    let open = b.push(b"open", root, 0, 0, FLAG_DIR).unwrap();
    let private =
        b.push_with(b"private", root, 0, 0, FLAG_DIR, Perm { uid: 5, gid: 5, mode: 0o700 }).unwrap();
    let april = (1_775_217_600 + 11_644_473_600) * 10_000_000; // 2026-04-03 12:00 UTC
    b.push(b"report.txt", open, 10, april, 0).unwrap();
    b.push(b"<img src=x onerror=alert(1)>.txt", open, 20, 0, 0).unwrap();
    b.push(b"secret.txt", private, 5, 0, 0).unwrap();
    let (state, dir) = state_for_test(b.build(), "state-http");
    // The page answers as user 1000, who cannot enter the private folder.
    let cfg = http::HttpConfig {
        bind: [127, 0, 0, 1].into(),
        port: 0,
        user: "ann".into(),
        password_sha256: {
            use sha2::Digest as _;
            sha2::Sha256::digest(b"pw").into()
        },
        open: false,
        log: None,
        home: None,
        default_page: None,
        download: false,
        dates: http::DateOrder::DayFirst,
    };
    let listener = std::net::TcpListener::bind(("127.0.0.1", 0)).unwrap();
    let port = listener.local_addr().unwrap().port();
    http::serve(answer_as(Arc::new(state), (1000, vec![1000])), listener, cfg);
    let auth = "Authorization: Basic YW5uOnB3\r\n"; // ann:pw
    // No password, a wrong one, and a method other than GET get nothing.
    let r = http_get(port, "GET /?search=txt HTTP/1.1\r\nHost: x\r\n\r\n");
    assert!(
        r.starts_with("HTTP/1.1 401") && r.contains("WWW-Authenticate: Basic") && !r.contains("report"),
        "{r}"
    );
    let r = http_get(port, "GET /?search=txt HTTP/1.1\r\nAuthorization: Basic YW5uOm5vcGU=\r\n\r\n");
    assert!(r.starts_with("HTTP/1.1 401") && !r.contains("report"), "{r}");
    assert!(http_get(port, &format!("POST / HTTP/1.1\r\n{auth}\r\n")).starts_with("HTTP/1.1 400"));
    // With it: JSON as Everything gives it, and only what that account may see.
    let r = http_get(
        port,
        &format!("GET /?s=txt&j=1&sort=size&ascending=0&path_column=1&size_column=1 HTTP/1.1\r\n{auth}\r\n"),
    );
    assert!(r.starts_with("HTTP/1.1 200") && r.contains("application/json"), "{r}");
    assert!(
        r.contains("\"totalResults\":2") && r.contains("\"name\":\"report.txt\"") && !r.contains("secret"),
        "{r}"
    );
    assert!(r.find("onerror").unwrap() < r.find("report.txt").unwrap(), "largest first: {r}");
    // Columns only when asked for; underscored sort names and one-letter flags work.
    let r = http_get(port, &format!("GET /?search=report&json=1&sort=date_modified HTTP/1.1\r\n{auth}\r\n"));
    assert!(
        r.contains("\"name\":\"report.txt\"") && !r.contains("\"size\"") && !r.contains("\"path\""),
        "{r}"
    );
    let r =
        http_get(port, &format!("GET /?search=report&json=1&date_modified_column=1 HTTP/1.1\r\n{auth}\r\n"));
    assert!(r.contains("\"date_modified\":\"") && !r.contains("\"size\""), "{r}");
    // `http-dates = day-first` (#151).
    let found = |date: &str| {
        http_get(port, &format!("GET /?search=dm:{date}&json=1 HTTP/1.1\r\n{auth}\r\n"))
            .contains("report.txt")
    };
    assert!(found("3/4/2026") && !found("4/3/2026"));
    // The page escapes names, and sends headers that stop script and sniffing.
    let r = http_get(port, &format!("GET /?search=onerror HTTP/1.1\r\n{auth}\r\n"));
    assert!(r.contains("&lt;img src=x onerror=alert(1)&gt;.txt") && !r.contains("<img"), "{r}");
    assert!(
        r.contains("Content-Security-Policy: default-src 'none'")
            && r.contains("X-Content-Type-Options: nosniff"),
        "{r}"
    );
    // A search that is wrong is an error, a path that is not the page is not found, a huge header is refused.
    assert!(
        http_get(port, &format!("GET /?search=size:abc HTTP/1.1\r\n{auth}\r\n")).starts_with("HTTP/1.1 400")
    );
    assert!(http_get(port, &format!("GET /etc/passwd HTTP/1.1\r\n{auth}\r\n")).starts_with("HTTP/1.1 404"));
    let big = format!("GET / HTTP/1.1\r\nX: {}\r\n\r\n", "a".repeat(20_000));
    assert!(http_get(port, &big).starts_with("HTTP/1.1 431"));
    std::fs::remove_dir_all(dir).unwrap();
}

/// voidtools' es, recorded against Everything (`tools/es-diff`, #85), on Linux (#142): `es`, as built beside
/// this test, asks a service whose index has the recording's files, and must print what was recorded, with
/// `/` for the back-slash and without the carriage returns.
#[test]
fn es_prints_what_voidtools_es_printed() {
    let tools = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../tools/es-diff");
    if !tools.exists() {
        eprintln!("skipped: the recordings are not here");
        return;
    }
    let es = std::env::current_exe().unwrap().parent().unwrap().with_file_name("es");
    if !es.exists() {
        assert!(std::env::var_os("EVERYWHERE_FS_TOOLS_REQUIRED").is_none(), "es is not built");
        eprintln!("skipped: es is not built beside the tests (cargo build -p es)");
        return;
    }
    // As long as the recording's folder: plain output pads cells to widths.
    let root = format!("/es-diff-fixture-{}", "x".repeat(47));
    let mut list = String::from("Filename,Size,Date Modified,Date Created,Attributes\n");
    for row in std::fs::read_to_string(tools.join("fixture.tsv")).unwrap().lines().skip(1) {
        let f: Vec<&str> = row.split('\t').collect();
        let [path, kind, size, modified, created, attributes] = f[..] else { continue };
        let mut bits = if kind == "d" { 0x10 } else { 0 };
        for letter in attributes.bytes() {
            bits |= [(b'R', 1), (b'H', 2), (b'S', 4), (b'A', 0x20)].iter().find(|x| x.0 == letter).unwrap().1;
        }
        list += &format!("\"{root}/{path}\",{size},{modified}Z,{created}Z,{bits}\n");
    }
    let index = everywhere_core::filelist::parse("fixture.efu", list.as_bytes()).unwrap().index;
    let (state, dir) = state_for_test(index, "state-es-diff");
    let state = Arc::new(state);
    let socket = dir.join("es.sock");
    let listener = UnixListener::bind(&socket).unwrap();
    std::thread::spawn(move || {
        for stream in listener.incoming().flatten() {
            let _ = serve(&state, stream);
        }
    });
    let known = std::fs::read_to_string(tools.join("known-differences.txt")).unwrap();
    let here = std::fs::read_to_string(tools.join("known-differences-linux.txt")).unwrap_or_default();
    let differs = |line: &str| {
        known.lines().chain(here.lines()).any(|l| !l.starts_with('#') && l.split('\t').next() == Some(line))
    };
    let lines = std::fs::read_to_string(tools.join("expected/lines.txt")).unwrap();
    let (mut wrong, mut same) = (String::new(), 0);
    for (n, line) in lines.lines().filter(|l| !l.is_empty() && !l.starts_with('#')).enumerate() {
        let file = |ending: &str| tools.join(format!("expected/{:03}.{ending}", n + 1));
        let want = String::from_utf8_lossy(&std::fs::read(file("out")).unwrap()).into_owned();
        let want = want.replace("\r\n", "\n").replace("\\\\", "/").replace('\\', "/");
        let want_code: i32 = std::fs::read_to_string(file("code")).unwrap().trim().parse().unwrap();
        // The one line with a space in an argument has it in quotation marks.
        let args = line
            .split('"')
            .enumerate()
            .flat_map(|(at, part)| if at % 2 == 1 { vec![part] } else { part.split_whitespace().collect() });
        let out = std::process::Command::new(&es)
            .arg("-socket")
            .arg(&socket)
            .args(["-path", &root])
            .args(args)
            .stdin(std::process::Stdio::null())
            .output()
            .unwrap();
        let got = String::from_utf8_lossy(&out.stdout).replace(&root, "<FIXTURE>");
        let code = out.status.code().unwrap_or(-1);
        if code != want_code || (got != want && !differs(line)) {
            wrong += &format!(
                "{:03} `{line}`: exit {code} (want {want_code})\n--- got\n{got}--- want\n{want}",
                n + 1
            );
        } else {
            assert!(
                got != want || !here.lines().any(|l| l.split('\t').next() == Some(line)),
                "no longer differs: {line}"
            );
            same += 1;
        }
    }
    std::fs::remove_dir_all(dir).unwrap();
    assert!(wrong.is_empty() && same == 110, "{same} lines are as recorded; not these:\n{wrong}");
}

#[test]
fn the_etp_server_searches_for_one_account_and_sends_no_files() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    let open = b.push(b"open", root, 0, 0, FLAG_DIR).unwrap();
    let private =
        b.push_with(b"private", root, 0, 0, FLAG_DIR, Perm { uid: 5, gid: 5, mode: 0o700 }).unwrap();
    let april = (1_775_217_600 + 11_644_473_600) * 10_000_000; // 2026-04-03 12:00 UTC
    b.push(b"alpha.txt", open, 10, april, 0).unwrap();
    b.push(b"beta.txt", open, 20, 0, 0).unwrap();
    b.push(b"secret.txt", private, 5, 0, 0).unwrap();
    let (state, dir) = state_for_test(b.build(), "state-etp");
    let cfg = etp::EtpConfig {
        bind: [127, 0, 0, 1].into(),
        port: 0,
        user: "ann".into(),
        password_sha256: {
            use sha2::Digest as _;
            sha2::Sha256::digest(b"pw").into()
        },
        welcome: None,
        log: None,
        download: false,
        dates: http::DateOrder::DayFirst,
    };
    let listener = std::net::TcpListener::bind(("127.0.0.1", 0)).unwrap();
    let port = listener.local_addr().unwrap().port();
    etp::serve(answer_as(Arc::new(state), (1000, vec![1000])), listener, cfg);
    let mut c = EtpClient::connect(port);
    assert!(c.read_reply().starts_with("220 "));
    // Nothing before logging in, except what a client needs to find out what this is.
    assert!(c.say("SITE EVERYTHING SEARCH txt").starts_with("530"));
    assert!(c.say("FEAT").contains("EVERYTHING"));
    assert!(c.say("USER ann").starts_with("331"));
    assert!(c.say("PASS wrong").starts_with("530"));
    assert!(c.say("USER bob").starts_with("331"));
    assert!(c.say("PASS pw").starts_with("530")); // right password, wrong user
    assert!(c.say("USER ann").starts_with("331"));
    assert!(c.say("PASS pw").starts_with("230"));
    assert!(c.say("PWD").starts_with("257"));
    // The search state is built up and then run; sorted by size, largest first, with columns.
    for line in [
        "SITE EVERYTHING SEARCH txt",
        "SITE EVERYTHING SORT SIZE_DESCENDING",
        "SITE EVERYTHING COUNT 10",
        "SITE EVERYTHING PATH_COLUMN 1",
        "SITE EVERYTHING SIZE_COLUMN 1",
    ] {
        assert!(c.say(line).starts_with("200 OK"), "{line}");
    }
    let r = c.say("SITE EVERYTHING QUERY");
    assert_eq!(
        r,
        "200-Query results\r\n RESULT_COUNT 2\r\n PATH /open\r\n SIZE 20\r\n FILE beta.txt\r\n PATH /open\r\n SIZE 10\r\n FILE alpha.txt\r\n200 End.\r\n"
    );
    // The short form, an offset, a filter, and what the account cannot see stays unseen.
    assert!(c.say("EVERYTHING SORT NAME_ASCENDING").starts_with("200"));
    assert!(c.say("EVERYTHING OFFSET 1").starts_with("200"));
    assert!(c.say("EVERYTHING PATH_COLUMN 0").starts_with("200"));
    assert!(c.say("EVERYTHING SIZE_COLUMN 0").starts_with("200"));
    assert_eq!(
        c.say("EVERYTHING QUERY"),
        "200-Query results\r\n RESULT_COUNT 2\r\n FILE beta.txt\r\n200 End.\r\n"
    );
    assert!(c.say("EVERYTHING OFFSET 0").starts_with("200"));
    assert!(c.say("EVERYTHING FILTER_SEARCH alpha").starts_with("200"));
    assert!(c.say("EVERYTHING QUERY").contains("RESULT_COUNT 1"));
    assert!(c.say("EVERYTHING FILTER_SEARCH ").starts_with("200"));
    assert!(!c.say("EVERYTHING QUERY").contains("secret"));
    // `etp-dates = day-first` (#151).
    assert!(c.say("EVERYTHING SEARCH dm:3/4/2026").starts_with("200"));
    assert!(c.say("EVERYTHING QUERY").contains("alpha.txt"));
    assert!(c.say("EVERYTHING SEARCH dm:4/3/2026").starts_with("200"));
    assert!(c.say("EVERYTHING QUERY").contains("RESULT_COUNT 0"));
    // A bad sort or search is an error; transfers of any kind are not done.
    assert!(c.say("EVERYTHING SORT SIDEWAYS").starts_with("501"));
    assert!(c.say("EVERYTHING SEARCH size:abc").starts_with("200"));
    assert!(c.say("EVERYTHING QUERY").starts_with("550"));
    for command in ["PASV", "RETR /etc/passwd", "LIST", "STOR x", "PORT 127,0,0,1,1,1", "EPSV"] {
        assert!(c.say(command).starts_with("502"), "{command}");
    }
    assert!(c.say("QUIT").starts_with("221"));
    // A line that is far too long ends the conversation.
    let mut long = EtpClient::connect(port);
    long.read_reply();
    assert!(long.say(&"A".repeat(5000)).starts_with("500"));
    std::fs::remove_dir_all(dir).unwrap();
}

#[test]
fn saving_now_is_for_root_and_the_service_account_and_writes_the_index_file() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    b.push(b"a.txt", root, 1, 0, 0).unwrap();
    let (state, dir) = state_for_test(b.build(), "state-save-now");
    let (mut held, mut conn) = (None, Conn::new(Limits::DEFAULT));
    let mut ask = |caller: &Caller| state.answer_conn(Request::FlushState, caller, &mut held, &mut conn);
    // Anyone else is refused, and nothing is written for them.
    assert!(matches!(ask(&(4242, vec![4242])), Response::Error(_)));
    assert!(!state.index_file.exists());
    assert_eq!(ask(&(0, vec![0])), Response::Done);
    assert!(state.index_file.exists());
    std::fs::remove_file(&state.index_file).unwrap();
    assert_eq!(ask(&(state.service_uid, vec![state.service_uid])), Response::Done);
    assert!(state.index_file.exists());
    std::fs::remove_dir_all(dir).unwrap();
}

#[test]
fn a_run_is_recorded_for_the_user_who_opened_it_and_nobody_else() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    b.push(b"x.txt", root, 1, 0, 0).unwrap();
    b.push(b"y.txt", root, 1, 0, 0).unwrap();
    let (state, dir) = state_for_test(b.build(), "state-runs");
    let (alice, bob): (Caller, Caller) = ((1000, vec![1000]), (1001, vec![1001]));
    let (mut held_a, mut held_b) = (None, None);
    let mut limits = Limits::DEFAULT;
    // No list yet: nothing to record against.
    assert!(matches!(
        state.answer(Request::Ran { ranges: vec![(0, 0)] }, &alice, &mut held_a, &mut limits),
        Response::Error(_)
    ));
    assert_eq!(paths(search(&state, &alice, &mut held_a, "txt", SortKey::Name.code())), ["/x.txt", "/y.txt"]);
    // Open the second row twice, and a range past the end is cut short, not an error.
    for ranges in [vec![(1, 1)], vec![(1, 1)], vec![(5, 9)]] {
        assert!(matches!(
            state.answer(Request::Ran { ranges }, &alice, &mut held_a, &mut limits),
            Response::Done
        ));
    }
    assert_eq!(paths(search(&state, &alice, &mut held_a, "run-count:2", SORT_NONE)), ["/y.txt"]);
    assert_eq!(
        paths(search(&state, &alice, &mut held_a, "run-count:>=1", SortKey::RunCount.code())),
        ["/y.txt"]
    );
    // Bob has no history, and Alice's opens are not his.
    assert!(paths(search(&state, &bob, &mut held_b, "run-count:>=1", SORT_NONE)).is_empty());
    std::fs::remove_dir_all(dir).unwrap();
}

#[test]
fn the_administrators_file_moves_defaults_and_ceilings() {
    assert_eq!(LimitConfig::parse("").unwrap(), LimitConfig::BUILT_IN);
    // Other readers' keys: a line of theirs must not keep the service from starting.
    let others = "filelist-properties = yes\nindex-size = no\nfast-sort = none\nexclude-hidden = yes\n\
                  indexed-properties = title\nproperties-max-size = 5\n";
    assert_eq!(LimitConfig::parse(others).unwrap(), LimitConfig::BUILT_IN);
    assert_eq!(LimitConfig::parse("# only a comment\n\n  \n").unwrap(), LimitConfig::BUILT_IN);
    let c =
        LimitConfig::parse("max-seconds = 300 # slow disks\nseconds=30\nmax-read-mb = 100000\nfile-mb = 8")
            .unwrap();
    assert_eq!((c.default.time.as_secs(), c.ceiling.time.as_secs()), (30, 300));
    assert_eq!((c.default.file, c.default.budget, c.ceiling.budget), (8 * MB, 2048 * MB, 100_000 * MB));
    assert_eq!(c.asked(u32::MAX, u32::MAX, 0, 0).time.as_secs(), 300);
    // A default above its ceiling is lowered to it.
    let c = LimitConfig::parse("seconds = 60\nmax-seconds = 20").unwrap();
    assert_eq!(c.default.time.as_secs(), 20);
    for bad in ["seconds", "seconds = x", "seconds = 0", "seconds = -3", "speed = 3", "= 4"] {
        let e = LimitConfig::parse(&format!("\n{bad}")).unwrap_err();
        assert!(e.starts_with("line 2:"), "{bad}: {e}");
    }
}

#[test]
fn run_retention_persists_and_expires_without_a_window() {
    let file = std::env::temp_dir().join(format!("ev-retention-{}", std::process::id()));
    let now = now_filetime();
    let day = 86400 * 10_000_000i64;
    let mut store = RunStore::default();
    store.import(1000, vec![(b"old".to_vec(), 1, now - 2 * day), (b"new".to_vec(), 1, now)]);
    store.import(1001, vec![(b"other".to_vec(), 1, now - 2 * day)]);
    store.set_retention(1000, 1, now);
    assert_eq!(store.users[&1000].len(), 1);
    assert_eq!(store.users[&1001].len(), 1);
    store.save(&file).unwrap();
    let mut restored = RunStore::load(&file).unwrap();
    assert_eq!(restored.retention[&1000], 1);
    restored.prune(now + 2 * day);
    assert!(restored.users[&1000].is_empty());
    assert_eq!(restored.users[&1001].len(), 1);
    let mut legacy = savefile::load(&file, SAVED_MAX).unwrap();
    legacy[8..12].copy_from_slice(&1u32.to_le_bytes());
    legacy.truncate(legacy.len() - 12);
    std::fs::write(&file, legacy).unwrap();
    assert!(RunStore::load(&file).unwrap().retention.is_empty());
    let _ = std::fs::remove_file(file);
}

#[test]
fn run_history_is_counted_per_user_and_survives_a_restart() {
    let mut store = RunStore::default();
    store.note(1000, b"/home/a/x.txt".to_vec(), 5);
    store.note(1000, b"/home/a/x.txt".to_vec(), 9);
    store.note(1001, b"/home/a/x.txt".to_vec(), 7);
    assert_eq!(store.users[&1000][&b"/home/a/x.txt"[..]], (2, 9));
    assert_eq!(store.users[&1001][&b"/home/a/x.txt"[..]], (1, 7));
    let dir = std::env::temp_dir().join(format!("everywhered-runs-{}", std::process::id()));
    std::fs::create_dir_all(&dir).unwrap();
    let file = dir.join("runs.db");
    store.save(&file).unwrap();
    let back = RunStore::load(&file).unwrap();
    assert_eq!(back.users, store.users);
    // Damage is refused, not half read.
    let bytes = savefile::load(&file, SAVED_MAX).unwrap();
    std::fs::write(&file, &bytes[..bytes.len() - 3]).unwrap();
    assert!(RunStore::load(&file).is_err());
    std::fs::write(&file, b"not a history").unwrap();
    assert!(RunStore::load(&file).is_err());
    std::fs::remove_dir_all(&dir).unwrap();
    // Past the limit the least recently opened go.
    let mut many = RunStore::default();
    for i in 0..(RUN_MAX as i64 + 10) {
        many.note(1, format!("/f{i}").into_bytes(), i + 1);
    }
    assert!((RUN_MAX * 9 / 10..=RUN_MAX).contains(&many.users[&1].len()));
    assert!(!many.users[&1].contains_key(&b"/f0"[..]) && many.users[&1].contains_key(&b"/f50009"[..]));
}

/// A request the service fails on ends its own connection, with a word, and nothing else of the service.
#[test]
fn a_request_that_panics_ends_its_own_connection_only() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    b.push(b"one.txt", root, 1, 0, 0).unwrap();
    let (state, dir) = state_for_test(b.build(), "state-panic");
    let state = Arc::new(state);
    let search = |query: &str| Request::Search {
        query: query.into(),
        flags: FRESH,
        sort: SortKey::Name.code(),
        utc_offset: 0,
        offset: 0,
        limit: 10,
        match_options: 0,
    };
    // More often than an account may have searches or connections at once: none stays taken.
    for _ in 0..100 {
        let (server, mut client) = UnixStream::pair().unwrap();
        client.set_read_timeout(Some(Duration::from_secs(20))).unwrap();
        let state = Arc::clone(&state);
        let serving = std::thread::spawn(move || serve(&state, server));
        let mut ask = |query: &str| {
            write_frame(&mut client, &search(query).encode()).unwrap();
            read_frame(&mut client, usize::MAX >> 1).unwrap().map(|frame| Response::decode(&frame).unwrap())
        };
        assert!(matches!(ask("one"), Some(Response::Results { total: 1, .. })));
        assert!(matches!(ask(tests::FATAL), Some(Response::Error(why)) if why.contains("failed on this")));
        drop(client);
        serving.join().unwrap().unwrap();
    }
    assert!(lock(&state.searches).is_empty());
    // The page and the ETP server ask through a session, which goes on.
    let mut session = answer_as(Arc::clone(&state), (1000, vec![1000]))();
    assert!(matches!(session(search(tests::FATAL)), Response::Error(_)));
    assert!(matches!(session(search("one")), Response::Results { total: 1, .. }));
    std::fs::remove_dir_all(dir).unwrap();
}

/// A thread the service needs begins again when it panics, and a rescan that fails keeps the index and its records short.
#[test]
fn a_thread_that_panics_goes_on() {
    let mut runs = 0;
    keep_running("the test", || {
        runs += 1;
        assert!(runs == 3, "asked to by a test");
    });
    assert_eq!(runs, 3);
    assert!(attempt::<()>(|| panic!("asked to by a test")).is_err());

    let mut b = IndexBuilder::new();
    b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    let (state, dir) = state_for_test(b.build(), "state-goes-on");
    state.replace_index(state.record(), |_, _, _| panic!("asked to by a test"));
    assert_eq!((state.read().index.len(), state.read().recording.len()), (1, 0));
    std::fs::remove_dir_all(dir).unwrap();
}
