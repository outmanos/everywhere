//! The Everything SDK library for Linux (`sdk/linux`, ticket #112) against the installed service: it is built with
//! `cc`, and what it returns for a search (the counts, the names, the order, a window of the list, every date, the
//! attributes) must be what `es` prints for the same search; `api.c` checks the setters, getters and search options.
//! Needs the service's socket and a C compiler, so it is ignored by a plain `cargo test` (CI has no service) and fails,
//! rather than passing unchecked, when run with `--ignored` or `--include-ignored` without them. The 57 `sdk:` rows of
//! `tools/parity_checks.jsonl` count only from a run where it really ran (`tools/windows_matrix.py --linux` includes the
//! ignored tests).

#![cfg(target_os = "linux")]

use std::path::{Path, PathBuf};
use std::process::Command;

/// The library and its programs, built in a folder of the test's own.
struct Sdk {
    source: PathBuf,
    out: PathBuf,
}

impl Sdk {
    fn build(name: &str) -> Sdk {
        let source = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../sdk/linux");
        let out = std::env::temp_dir().join(format!("everywhere-sdk-{name}-{}", std::process::id()));
        std::fs::create_dir_all(&out).unwrap();
        let sdk = Sdk { source, out };
        sdk.cc("libEverything.so", "Everything.c", &["-fPIC", "-shared"]);
        sdk
    }

    fn cc(&self, output: &str, source: &str, more: &[&str]) {
        let made = Command::new("cc")
            .args(["-Wall", "-Wextra", "-Werror", "-o"])
            .arg(self.out.join(output))
            .arg(self.source.join(source))
            .arg("-I")
            .arg(&self.source)
            .args(more)
            .output()
            .expect("no C compiler (cc)");
        assert!(made.status.success(), "{source}: {}", String::from_utf8_lossy(&made.stderr));
    }

    fn program(&self, name: &str) -> PathBuf {
        let folder = self.out.display();
        self.cc(
            name,
            &format!("{name}.c"),
            &[&format!("-L{folder}"), "-lEverything", &format!("-Wl,-rpath,{folder}")],
        );
        self.out.join(name)
    }
}

/// The calls that ask the service for something send its own requests, and tell a refusal from success. A stand-in
/// answers here: the real service would rescan the disks, or forget the history of whoever runs the test.
#[test]
fn the_sdk_library_sends_the_services_own_requests() {
    use everywhere_core::proto::{MAX_REQUEST, Request, Response, read_frame, write_frame};

    let sdk = Sdk::build("requests");
    let actions = sdk.program("actions");
    let socket = sdk.out.join("service.sock");
    let listener = std::os::unix::net::UnixListener::bind(&socket).unwrap();
    let ask = |action: &[&str], answer: Response| -> (Request, String) {
        let child = Command::new(&actions)
            .args(action)
            .env("EVERYWHERE_SOCKET", &socket)
            .stdout(std::process::Stdio::piped())
            .spawn()
            .unwrap();
        let (mut stream, _) = listener.accept().unwrap();
        let request = Request::decode(&read_frame(&mut stream, MAX_REQUEST).unwrap().unwrap()).unwrap();
        write_frame(&mut stream, &answer.encode()).unwrap();
        let out = child.wait_with_output().unwrap();
        (request, String::from_utf8(out.stdout).unwrap().trim().to_owned())
    };
    let forget_all = Request::SetRunCount { path: Vec::new(), count: 0 };
    let set = Request::SetRunCount { path: b"/a/b".to_vec(), count: 7 };
    for (action, request) in [
        (&["savedb"][..], Request::FlushState),
        (&["rebuilddb"], Request::Rescan),
        (&["update"], Request::Rescan),
        (&["delete-history"], forget_all),
        (&["set", "/a/b", "7"], set),
    ] {
        assert_eq!(ask(action, Response::Done), (request.clone(), "1 0".into()), "{action:?}");
        // Refused: FALSE, and the last error is "invalid call".
        assert_eq!(ask(action, Response::Error("no".into())), (request, "0 7".into()), "{action:?}");
    }
    let status = Response::Status { entries: 1, batches: 1 };
    assert_eq!(ask(&["save-history"], status), (Request::Status, "1 0".into()));
    // No service: the IPC error.
    drop(listener);
    let out = Command::new(&actions).arg("savedb").env("EVERYWHERE_SOCKET", &socket).output().unwrap();
    assert_eq!(String::from_utf8(out.stdout).unwrap().trim(), "0 2");
    std::fs::remove_dir_all(&sdk.out).unwrap();
}

/// Results that come in several answers are of one list: when it is replaced in between, or the service has no numbers for
/// it any more, all of it is asked for again, three times at most.
#[test]
fn the_sdk_library_does_not_mix_two_lists() {
    use everywhere_core::proto::{MAX_REQUEST, Request, Response, Row, read_frame, write_frame};

    let sdk = Sdk::build("replaced");
    let actions = sdk.program("actions");
    let socket = sdk.out.join("service.sock");
    let listener = std::os::unix::net::UnixListener::bind(&socket).unwrap();
    std::thread::spawn(move || {
        for mut stream in listener.incoming().flatten() {
            std::thread::spawn(move || {
                // Which list it is; every answer of `always` is of another one.
                let mut list = 1;
                while let Ok(Some(frame)) = read_frame(&mut stream, MAX_REQUEST) {
                    let answer = match Request::decode(&frame) {
                        Some(Request::Search { offset, query, .. }) => {
                            if query == "always" || (query == "once" && offset == 1 && list == 1) {
                                list += 1;
                            }
                            let row = Row {
                                path: format!("/list{list}/{offset}").into_bytes(),
                                size: 0,
                                mtime: 0,
                                created: 0,
                                accessed: 0,
                                changed: 0,
                                recent: 0,
                                attrs: 0,
                                flags: 0,
                                props: None,
                            };
                            let rows = if offset < 3 { vec![row] } else { Vec::new() };
                            if query == "numbers" && list == 1 && offset == 1 {
                                list = 0;
                            }
                            Response::Results { total: 3, version: list.max(1), selection: Vec::new(), rows }
                        }
                        Some(Request::Hashes { .. }) if list == 0 => {
                            list = 2;
                            Response::Error("results expired".into())
                        }
                        Some(Request::Hashes { limit, .. }) => {
                            Response::Hashes(vec![1u64.to_le_bytes().to_vec(); limit as usize])
                        }
                        _ => Response::Done,
                    };
                    if write_frame(&mut stream, &answer.encode()).is_err() {
                        break;
                    }
                }
            });
        }
    });
    let run = |search: &str| {
        let out =
            Command::new(&actions).args(["runs", search]).env("EVERYWHERE_SOCKET", &socket).output().unwrap();
        String::from_utf8(out.stdout).unwrap()
    };
    let (steady, once, numbers, always) = (run("steady"), run("once"), run("numbers"), run("always"));
    std::fs::remove_dir_all(&sdk.out).unwrap();
    for (what, list) in [(steady, "/list1/"), (once, "/list2/"), (numbers, "/list2/")] {
        let paths: Vec<&str> = what.lines().map(|l| l.split('\t').nth(3).unwrap()).collect();
        assert_eq!(paths, [0, 1, 2].map(|n| format!("{list}{n}")), "{what}");
    }
    assert!(!always.contains("/list"), "{always}");
}

/// The run history calls and results on a file of the test's own, which is forgotten again afterwards.
#[test]
#[ignore = "needs the installed service and a C compiler"]
fn the_sdk_library_keeps_the_callers_run_history() {
    let sdk = Sdk::build("history");
    let actions = sdk.program("actions");
    let run = |args: &[&str]| -> String {
        let out = Command::new(&actions).args(args).output().unwrap();
        assert!(out.status.success(), "{args:?}: {}", String::from_utf8_lossy(&out.stderr));
        String::from_utf8(out.stdout).unwrap().trim_end().to_owned()
    };
    // The last by name among more results than one answer has numbers for, with an asterisk and a letter with a case.
    let id = std::process::id();
    let file = Path::new(env!("CARGO_TARGET_TMPDIR")).join(format!("zz*sdk-\u{c4}B-{id}.txt"));
    std::fs::create_dir_all(file.parent().unwrap()).unwrap();
    std::fs::write(&file, "x").unwrap();
    let path = file.to_str().unwrap();
    let mut listed = false;
    for _ in 0..60 {
        listed = !run(&["runs", &format!("\u{e4}b- {id}")]).is_empty();
        if listed {
            break;
        }
        std::thread::sleep(std::time::Duration::from_millis(500));
    }
    let none = run(&["get", path]);
    let set = run(&["set", path, "5"]);
    let after_set = run(&["get", path]);
    let added = run(&["inc", path]);
    let es = Command::new(env!("CARGO_BIN_EXE_es")).args(["-get-run-count", path]).output().unwrap();
    let many = run(&["runs", &format!("ext:rs | <\u{e4}b- {id}>")]);
    let marked = run(&["runs", &format!("\u{e4}b- {id}")]);
    let forgotten = run(&["set", path, "0"]);
    let after = run(&["get", path]);
    std::fs::remove_file(&file).unwrap();
    std::fs::remove_dir_all(&sdk.out).unwrap();

    assert!(listed, "{path} did not reach the index in 30 seconds");
    assert_eq!([none, set, after_set, added], ["0 0", "1 0", "5 0", "6 0"]);
    assert_eq!(String::from_utf8(es.stdout).unwrap().trim(), "6");
    let rows: Vec<Vec<&str>> = many.lines().map(|l| l.split('\t').collect()).collect();
    assert!(rows.len() > 256, "too few results: {}", rows.len());
    let ours: Vec<&Vec<&str>> = rows.iter().filter(|r| r[3] == path).collect();
    assert_eq!(ours.len(), 1);
    assert_eq!(ours[0][0], "6");
    // Run just now, as a FILETIME.
    let now = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_secs();
    let ran = ours[0][1].parse::<u64>().unwrap() / 10_000_000 - 11_644_473_600;
    assert!(ran <= now && now - ran < 120, "{ran} {now}");
    assert_eq!(marked.split('\t').nth(2).unwrap(), format!("zz**sdk-*\u{c4}B-{id}*.txt"));
    assert_eq!([forgotten, after], ["1 0", "0 0"]);
}

/// `Everything_Exit` closes the caller's window: one of the test's own, with its own settings and temporary folder.
#[test]
#[ignore = "needs the installed window and a C compiler"]
fn the_sdk_library_closes_the_window() {
    let sdk = Sdk::build("exit");
    let actions = sdk.program("actions");
    // The window listens in the runtime folder, which must be closed to others.
    std::fs::set_permissions(&sdk.out, std::os::unix::fs::PermissionsExt::from_mode(0o700)).unwrap();
    let own = |program: &Path| {
        let mut command = Command::new(program);
        command.env("QT_QPA_PLATFORM", "offscreen").env_remove("DBUS_SESSION_BUS_ADDRESS").envs(
            ["TMPDIR", "XDG_RUNTIME_DIR", "XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_CACHE_HOME"]
                .map(|k| (k, &sdk.out)),
        );
        command
    };
    let exit = || String::from_utf8(own(&actions).arg("exit").output().unwrap().stdout).unwrap();
    assert_eq!(exit().trim(), "0 2", "no window is running");
    let mut window =
        own(Path::new("/usr/local/bin/everywhere")).spawn().expect("the window is not installed");
    let listening = || {
        std::fs::read_dir(&sdk.out)
            .unwrap()
            .any(|e| e.unwrap().file_name().to_string_lossy().starts_with("everywhere-gui-"))
    };
    for _ in 0..100 {
        if listening() {
            break;
        }
        std::thread::sleep(std::time::Duration::from_millis(100));
    }
    let answer = exit();
    let mut closed = false;
    for _ in 0..50 {
        closed = window.try_wait().unwrap().is_some();
        if closed {
            break;
        }
        std::thread::sleep(std::time::Duration::from_millis(100));
    }
    if !closed {
        window.kill().unwrap();
        window.wait().unwrap();
    }
    std::fs::remove_dir_all(&sdk.out).unwrap();
    assert_eq!((answer.trim(), closed), ("1 0", true));
}

#[test]
#[ignore = "needs the installed service and a C compiler"]
fn the_sdk_library_returns_what_es_prints() {
    use std::collections::BTreeMap;
    assert!(Path::new("/run/everywhere/everywhere.sock").exists(), "the service is not running");
    let sdk = Sdk::build("rows");
    let out = &sdk.out;
    let check = sdk.program("check");
    let api = sdk.program("api");
    let example = sdk.program("example");

    let es = PathBuf::from(env!("CARGO_BIN_EXE_es"));
    let es_out = |args: &[&str]| {
        let result = Command::new(&es).args(args).output().unwrap();
        assert!(result.status.success(), "es {args:?}: {}", String::from_utf8_lossy(&result.stderr));
        String::from_utf8(result.stdout).unwrap()
    };
    let es_count = |query: &str| es_out(&["-get-result-count", query]).trim().parse::<u32>().unwrap();
    // The repository's own sources are in the index of the machine this runs on: folders and files both.
    let query = "path:crates/es";
    let (count, folders) = (es_count(query), es_count(&format!("folder: <{query}>")));
    assert!(
        count >= 6 && folders >= 2 && folders < count,
        "too few results to compare: {count}, {folders} folders"
    );
    let sdk_run = |sort: &str, max: &str, offset: &str| {
        let result = Command::new(&check).args([query, sort, max, offset]).output().unwrap();
        assert!(result.status.success(), "{}", String::from_utf8_lossy(&result.stderr));
        String::from_utf8(result.stdout).unwrap()
    };
    let rows = |text: &str| -> Vec<Vec<String>> {
        text.lines().skip(1).map(|l| l.split('\t').map(str::to_string).collect()).collect()
    };
    let paths = |text: &str| -> Vec<String> { rows(text).into_iter().map(|r| r[1].clone()).collect() };
    let es_paths = |sort: &str, max: &str, offset: &str| -> Vec<String> {
        es_out(&["-sort", sort, "-n", max, "-o", offset, query]).lines().map(str::to_string).collect()
    };
    let files = count - folders;
    for (sdk_sort, es_sort) in
        [("1", "name-ascending"), ("2", "name-descending"), ("6", "size-descending"), ("5", "size-ascending")]
    {
        let all = sdk_run(sdk_sort, "4294967295", "0");
        let head = all.lines().next().unwrap();
        assert_eq!(
            head,
            format!(
                "total {count} shown {count} files {files} folders {folders} total files {files} total folders {folders}"
            ),
            "sort {sdk_sort}"
        );
        assert_eq!(paths(&all), es_paths(es_sort, "4294967295", "0"), "sort {sdk_sort}");
        // A window of the list: the most results is counted from the start, as Everything does, so 3 from offset 1 is
        // two rows. The totals are still those of the whole search (the folders are counted by the service).
        let window = sdk_run(sdk_sort, "3", "1");
        assert!(window.starts_with(&format!("total {count} shown 2 ")), "{window}");
        assert!(
            window
                .lines()
                .next()
                .unwrap()
                .ends_with(&format!(" total files {files} total folders {folders}")),
            "{window}"
        );
        assert_eq!(paths(&window), es_paths(es_sort, "3", "1"), "window of sort {sdk_sort}");
    }

    let listing = rows(&sdk_run("1", "4294967295", "0"));
    // The size the SDK gives is the file's, and the name and extension are cut from the path.
    for row in listing.iter().filter(|r| r[0] == "F") {
        let path = Path::new(&row[1]);
        assert_eq!(row[2], path.file_name().unwrap().to_str().unwrap());
        assert_eq!(row[5], path.extension().map_or("", |e| e.to_str().unwrap()));
        assert_eq!(row[3].parse::<u64>().unwrap(), std::fs::metadata(path).unwrap().len(), "{}", row[1]);
    }
    // Each date as `es` shows it as a FILETIME (blank when unknown), by path.
    let es_column = |switch: &str| -> BTreeMap<String, String> {
        es_out(&[switch, "-date-format", "2", "-sort", "name-ascending", query])
            .lines()
            .map(|l| {
                let (value, path) = l.split_once(' ').unwrap();
                (
                    path.trim_start().to_string(),
                    if value.is_empty() { "0".to_string() } else { value.to_string() },
                )
            })
            .collect()
    };
    for (column, switch) in
        [(6, "-date-recently-changed"), (7, "-date-created"), (8, "-date-accessed"), (9, "-date-modified")]
    {
        let sdk: BTreeMap<String, String> =
            listing.iter().map(|r| (r[1].clone(), r[column].clone())).collect();
        assert_eq!(sdk, es_column(switch), "{switch}");
    }
    // The attributes, from the letters `es` prints.
    let es_attrs: BTreeMap<String, u32> = es_out(&["-attributes", "-sort", "name-ascending", query])
        .lines()
        .map(|l| {
            let (letters, path) = l.split_at(l.find('/').unwrap());
            let bits = letters.trim().chars().fold(0, |bits, c| {
                bits | match c {
                    'R' => 0x1,
                    'H' => 0x2,
                    'S' => 0x4,
                    'D' => 0x10,
                    'A' => 0x20,
                    'N' => 0x80,
                    'T' => 0x100,
                    'L' => 0x400,
                    'C' => 0x800,
                    'O' => 0x1000,
                    'I' => 0x2000,
                    'E' => 0x4000,
                    other => panic!("attribute letter {other}"),
                }
            });
            (path.to_string(), bits)
        })
        .collect();
    let sdk_attrs: BTreeMap<String, u32> =
        listing.iter().map(|r| (r[1].clone(), r[10].parse().unwrap())).collect();
    assert_eq!(sdk_attrs, es_attrs, "attributes");

    // The example prints the size and path of the same files, and the count.
    let ran = Command::new(&example).arg(query).output().unwrap();
    assert!(ran.status.success(), "example.c: {}", String::from_utf8_lossy(&ran.stderr));
    let text = String::from_utf8(ran.stdout).unwrap();
    let mut lines: Vec<&str> = text.lines().collect();
    assert_eq!(lines.pop(), Some(format!("{count} results").as_str()));
    let mut want: Vec<String> = listing
        .iter()
        .map(|r| format!("{} {}", if r[0] == "F" { r[3].as_str() } else { "0" }, r[1]))
        .collect();
    want.sort();
    lines.sort();
    assert_eq!(lines, want);

    // The setters, getters and search options as the SDK documents them (`api.c` checks them and prints ok).
    let ran = Command::new(&api).output().unwrap();
    assert!(ran.status.success(), "api.c: {}", String::from_utf8_lossy(&ran.stderr));
    assert_eq!(String::from_utf8_lossy(&ran.stdout).trim(), "ok");
    std::fs::remove_dir_all(out).unwrap();
}
