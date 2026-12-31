//! What `es` does when its output cannot be written: a message and a status other than 0 on a full disk, a quiet end when
//! the one that reads it has gone. A stand-in for the service answers with one file.

#![cfg(target_os = "linux")]

use std::fs::File;
use std::process::{Command, Stdio};

use everywhere_core::proto::{MAX_REQUEST, Request, Response, Row, read_frame, write_frame};

/// The searches for `replaced` have a second page, from another list than the first.
fn stand_in(socket: &std::path::Path) {
    let listener = std::os::unix::net::UnixListener::bind(socket).unwrap();
    std::thread::spawn(move || {
        for mut stream in listener.incoming().flatten() {
            std::thread::spawn(move || {
                while let Ok(Some(frame)) = read_frame(&mut stream, MAX_REQUEST) {
                    let answer = match Request::decode(&frame) {
                        Some(Request::Search { offset, query, .. }) => {
                            let replaced = query.contains("replaced");
                            let row = Row {
                                path: b"/a/b.txt".to_vec(),
                                size: 7,
                                mtime: 1,
                                created: 1,
                                accessed: 1,
                                changed: 1,
                                recent: 0,
                                attrs: 0,
                                props: None,
                                flags: 0,
                            };
                            let rows = if offset == 0 || replaced { vec![row] } else { Vec::new() };
                            Response::Results {
                                version: if replaced { 1 + u64::from(offset) } else { 1 },
                                total: if replaced { 2 } else { 1 },
                                selection: Vec::new(),
                                rows,
                            }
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
}

#[test]
fn output_that_cannot_be_written_is_an_error_and_a_closed_pipe_is_not() {
    let folder = std::env::temp_dir().join(format!("everywhere-output-{}", std::process::id()));
    std::fs::create_dir_all(&folder).unwrap();
    let socket = folder.join("socket");
    stand_in(&socket);
    let es = |arguments: &[&str]| {
        let mut command = Command::new(env!("CARGO_BIN_EXE_es"));
        command.arg("-socket").arg(&socket).args(arguments).stdin(Stdio::null());
        command
    };
    let full = || File::options().write(true).open("/dev/full").unwrap();
    for arguments in [
        &["b"][..],
        &["-csv", "b"],
        &["-tsv", "b"],
        &["-txt", "b"],
        &["-json", "b"],
        &["-efu", "b"],
        &["-m3u", "b"],
        &["-size", "-dm", "b"],
        &["-get-result-count", "b"],
        &["-get-total-size", "b"],
        &["-version"],
        &["-help"],
    ] {
        let good = es(arguments).output().unwrap();
        assert!(good.status.success() && !good.stdout.is_empty(), "{arguments:?}: {good:?}");
        assert!(
            good.stdout.len() < 200 || arguments == ["-help"],
            "{arguments:?} asked somebody else: {good:?}"
        );
        let bad = es(arguments).stdout(full()).stderr(Stdio::piped()).output().unwrap();
        let said = String::from_utf8_lossy(&bad.stderr);
        assert_eq!(bad.status.code(), Some(1), "{arguments:?} on a full disk: {said}");
        assert_eq!(said, "es: No space left on device (os error 28)\n", "{arguments:?}");
        // Nor when the message has nowhere to go.
        let silent = es(arguments).stdout(full()).stderr(full()).status().unwrap();
        assert_eq!(silent.code(), Some(1), "{arguments:?} with a full disk for messages too");
        let (reader, writer) = std::io::pipe().unwrap();
        drop(reader);
        let gone = es(arguments).stdout(writer).stderr(Stdio::piped()).output().unwrap();
        assert!(
            gone.status.success() && gone.stderr.is_empty(),
            "{arguments:?} into a closed pipe: {gone:?}"
        );
    }
    for export in ["-export-csv", "-export-efu", "-export-txt", "-export-m3u", "-export-tsv", "-export-json"]
    {
        let bad = es(&[export, "/dev/full", "b"]).output().unwrap();
        assert!(!bad.status.success() && !bad.stderr.is_empty(), "{export} to a full disk: {bad:?}");
    }
    std::fs::remove_dir_all(&folder).unwrap();
}

#[test]
fn a_list_that_was_replaced_between_two_pages_is_an_error() {
    let folder = std::env::temp_dir().join(format!("everywhere-replaced-{}", std::process::id()));
    std::fs::create_dir_all(&folder).unwrap();
    let socket = folder.join("socket");
    stand_in(&socket);
    let kept = folder.join("list.efu");
    std::fs::write(&kept, "before").unwrap();
    for arguments in [
        &["replaced"][..],
        &["-get-total-size", "replaced"],
        &["-export-efu", kept.to_str().unwrap(), "replaced"],
    ] {
        let out = Command::new(env!("CARGO_BIN_EXE_es"))
            .arg("-socket")
            .arg(&socket)
            .args(arguments)
            .stdin(Stdio::null())
            .output()
            .unwrap();
        assert_eq!(out.status.code(), Some(7), "{arguments:?}: {out:?}");
        assert!(
            String::from_utf8_lossy(&out.stderr).contains("changed while they were read"),
            "{arguments:?}: {out:?}"
        );
    }
    assert_eq!(std::fs::read(&kept).unwrap(), b"before", "the file from before stays");
    std::fs::remove_dir_all(&folder).unwrap();
}

/// A service that takes the connection and never says anything.
#[cfg(unix)]
#[test]
fn a_silent_service_is_given_up_after_the_timeout() {
    let folder = std::env::temp_dir().join(format!("es-silent-{}", std::process::id()));
    std::fs::create_dir_all(&folder).unwrap();
    let socket = folder.join("socket");
    let _listening = std::os::unix::net::UnixListener::bind(&socket).unwrap();
    let began = std::time::Instant::now();
    let output = std::process::Command::new(env!("CARGO_BIN_EXE_es"))
        .arg("-socket")
        .arg(&socket)
        .args(["-timeout", "500", "report"])
        .output()
        .unwrap();
    let took = began.elapsed();
    std::fs::remove_dir_all(&folder).unwrap();
    assert_eq!(output.status.code(), Some(8));
    assert!(String::from_utf8_lossy(&output.stderr).contains("does not answer"));
    assert!(took.as_millis() >= 400 && took.as_secs() < 5, "{took:?}");
}

/// An export that cannot be written whole leaves the file that was there, and nothing beside it.
#[cfg(target_os = "linux")]
#[test]
fn a_failed_file_list_leaves_the_old_one() {
    let top = std::env::temp_dir().join(format!("es-export-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&top);
    std::fs::create_dir_all(top.join("files")).unwrap();
    std::fs::write(top.join("files/a.txt"), "x").unwrap();
    let list = top.join("list.efu");
    let make = |list: &std::path::Path, most: &str| {
        // `ulimit -f` makes a write past it fail, as a full disk does.
        let script = format!("trap '' XFSZ; ulimit -f {most}; exec \"$@\"");
        std::process::Command::new("bash")
            .args(["-c", &script, "bash", env!("CARGO_BIN_EXE_es"), "-create-file-list"])
            .args([list, &top.join("files")])
            .status()
            .unwrap()
    };
    std::fs::write(&list, "old").unwrap();
    std::fs::set_permissions(&list, std::os::unix::fs::PermissionsExt::from_mode(0o640)).unwrap();
    assert!(!make(&list, "0").success());
    assert_eq!(std::fs::read(&list).unwrap(), b"old");
    assert!(make(&list, "unlimited").success());
    assert!(std::fs::read_to_string(&list).unwrap().contains("a.txt"));
    let mode = std::os::unix::fs::PermissionsExt::mode(&std::fs::metadata(&list).unwrap().permissions());
    assert_eq!(mode & 0o777, 0o640);
    assert_eq!(std::fs::read_dir(&top).unwrap().count(), 2, "nothing is left beside it");
    // What is not a file of its own is written as it is.
    let link = top.join("link.efu");
    std::os::unix::fs::symlink(&list, &link).unwrap();
    std::fs::write(&list, "old").unwrap();
    assert!(make(&link, "unlimited").success());
    assert!(std::fs::symlink_metadata(&link).unwrap().is_symlink());
    assert!(std::fs::read_to_string(&list).unwrap().contains("a.txt"));
    std::fs::remove_dir_all(&top).unwrap();
}
