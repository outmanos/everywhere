//! Replays voidtools' es output recorded against Everything (#85, `tools/es-diff/`) against this es: each line of
//! `expected/lines.txt` is run over a standalone backend indexing the same fixture, and stdout and the exit code must
//! match byte for byte. Without a recording it says so and passes, unless EVERYWHERE_ES_DIFF_REQUIRED is set.

#[cfg(windows)]
#[test]
fn es_prints_what_voidtools_es_printed() {
    use std::os::windows::process::CommandExt;
    use std::path::{Path, PathBuf};
    use std::process::{Command, Stdio};
    use std::time::{Duration, Instant};

    let required = std::env::var_os("EVERYWHERE_ES_DIFF_REQUIRED").is_some();
    let skip = |why: &str| {
        assert!(!required, "es diff: {why}");
        eprintln!("es diff skipped: {why}");
    };
    let tools = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../tools/es-diff");
    let expected = tools.join("expected");
    let Ok(lines) = std::fs::read_to_string(expected.join("lines.txt")) else {
        return skip("nothing recorded yet (tools/es-diff/record.ps1)");
    };
    let es = PathBuf::from(env!("CARGO_BIN_EXE_es"));
    let backend = es.with_file_name("everywhered.exe");
    if !backend.exists() {
        return skip("everywhered.exe is not built beside es.exe");
    }

    // The fixture, made by the same script the recording used.
    // Plain output pads cells to widths, so the fixture's path is as long as the recorded one (record.ps1's root).
    const ROOT_LENGTH: usize = 64;
    let stamp = format!("es-diff-{}", std::process::id());
    let base = std::env::temp_dir().join(&stamp).join("fixture-");
    let base_length = base.to_string_lossy().chars().count();
    assert!(base_length < ROOT_LENGTH, "the temporary folder's path is too long for the fixture");
    let root = PathBuf::from(format!("{}{}", base.to_string_lossy(), "x".repeat(ROOT_LENGTH - base_length)));
    let made = Command::new("powershell")
        .args(["-NoProfile", "-ExecutionPolicy", "Bypass", "-File"])
        .arg(tools.join("make-fixture.ps1"))
        .arg("-Root")
        .arg(&root)
        .status()
        .expect("powershell");
    assert!(made.success(), "make-fixture.ps1 failed");

    // A standalone backend for the fixture; it runs while its standard input stays open.
    let pipe = stamp.clone();
    let mut server = Command::new(&backend)
        .arg("--standalone")
        .arg(&pipe)
        .arg(&root)
        .env("LOCALAPPDATA", root.parent().unwrap().join("state"))
        .stdin(Stdio::piped())
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .spawn()
        .expect("everywhered");
    let root_text = root.to_string_lossy().to_string();
    let run = |line: &str| {
        Command::new(&es)
            .raw_arg(format!("-socket {pipe} -path \"{root_text}\" {line}"))
            .stdin(Stdio::null())
            .output()
            .expect("es")
    };
    let start = Instant::now();
    while start.elapsed() < Duration::from_secs(30) {
        let out = run("-get-result-count");
        if out.status.success()
            && String::from_utf8_lossy(&out.stdout).trim().parse::<u32>().unwrap_or(0) >= 25
        {
            break;
        }
        std::thread::sleep(Duration::from_millis(200));
    }

    let escaped = root_text.replace('\\', "\\\\");
    let replace = |bytes: &[u8]| -> Vec<u8> {
        // The fixture's path, as the recording replaced it (ASCII, case ignored): as printed, and as JSON escapes it.
        let mut text = bytes.to_vec();
        for find in [escaped.as_bytes(), root_text.as_bytes()] {
            let mut out = Vec::with_capacity(text.len());
            let mut i = 0;
            while i < text.len() {
                if text.len() - i >= find.len() && text[i..i + find.len()].eq_ignore_ascii_case(find) {
                    out.extend_from_slice(b"<FIXTURE>");
                    i += find.len();
                } else {
                    out.push(text[i]);
                    i += 1;
                }
            }
            text = out;
        }
        text
    };
    // Lines whose output may differ (known-differences.txt): only their exit code is compared.
    let known = std::fs::read_to_string(tools.join("known-differences.txt")).unwrap_or_default();
    let output_may_differ: Vec<&str> = known
        .lines()
        .filter(|l| !l.is_empty() && !l.starts_with('#'))
        .filter_map(|l| l.split('\t').next())
        .collect();
    let mut failures = Vec::new();
    let recorded: Vec<&str> = lines.lines().filter(|l| !l.is_empty() && !l.starts_with('#')).collect();
    for (n, line) in recorded.iter().enumerate() {
        let name = format!("{:03}", n + 1);
        let want = std::fs::read(expected.join(format!("{name}.out"))).unwrap_or_default();
        let want_code: i32 = std::fs::read_to_string(expected.join(format!("{name}.code")))
            .ok()
            .and_then(|c| c.trim().parse().ok())
            .unwrap_or(-1);
        let out = run(line);
        let got = replace(&out.stdout);
        let code = out.status.code().unwrap_or(-1);
        let output_differs = got != want && !output_may_differ.contains(line);
        if output_differs || code != want_code {
            failures.push(format!(
                "{name} `{line}`: exit {code} (want {want_code})\n--- got\n{}\n--- want\n{}",
                String::from_utf8_lossy(&got),
                String::from_utf8_lossy(&want)
            ));
        }
    }
    drop(server.stdin.take());
    let _ = server.kill();
    let _ = server.wait();
    let _ =
        Command::new("cmd").args(["/c", "attrib", "-h", "-s", "-r", "/s", "/d"]).arg(root.join("*")).status();
    let _ = std::fs::remove_dir_all(root.parent().unwrap());
    assert!(
        failures.is_empty(),
        "{} of {} lines differ:\n{}",
        failures.len(),
        recorded.len(),
        failures.join("\n")
    );
}
