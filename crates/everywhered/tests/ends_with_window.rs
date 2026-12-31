//! The backend ends with its window, also when the window was ended by force and something cannot be saved (#450).
#![cfg(windows)]

use std::io::{BufRead, BufReader};
use std::process::{Command, Stdio};
use std::time::{Duration, Instant};

#[test]
fn the_backend_ends_when_it_can_neither_save_nor_say_so() {
    let place = std::env::temp_dir().join(format!("ev-ends-{}", std::process::id()));
    let (settings, files) = (place.join("settings"), place.join("files"));
    // The journal cannot be saved: a folder has its name.
    std::fs::create_dir_all(settings.join("Everywhere").join("journal.db").join("taken")).unwrap();
    std::fs::create_dir_all(&files).unwrap();
    let mut backend = Command::new(env!("CARGO_BIN_EXE_everywhered"))
        .arg("--standalone")
        .arg(format!("everywhere-standalone-ends-{}", std::process::id()))
        .arg(&files)
        .env("LOCALAPPDATA", &settings)
        .stdin(Stdio::piped())
        .stdout(Stdio::piped())
        .stderr(Stdio::piped())
        .spawn()
        .unwrap();
    let mut out = BufReader::new(backend.stdout.take().unwrap());
    let mut line = String::new();
    out.read_line(&mut line).unwrap();
    assert_eq!(line.trim(), "ready");
    // Something for the journal, over a while: the first scan may still be running.
    for i in 0..15 {
        std::fs::write(files.join(format!("{i}.txt")), "x").unwrap();
        std::thread::sleep(Duration::from_millis(100));
    }
    // A window that is gone: nobody reads the output, and the input is closed.
    drop(backend.stderr.take());
    drop(out);
    drop(backend.stdin.take());
    let since = Instant::now();
    let ended = loop {
        if backend.try_wait().unwrap().is_some() {
            break true;
        }
        if since.elapsed() > Duration::from_secs(10) {
            break false;
        }
        std::thread::sleep(Duration::from_millis(50));
    };
    if !ended {
        backend.kill().unwrap();
        backend.wait().unwrap();
    }
    std::fs::remove_dir_all(&place).unwrap();
    assert!(ended, "the backend was still there after ten seconds");
}
