#![no_main]
//! The commands of an ETP client that has logged in, one a line. Lines with a password are left out: a wrong one waits half a
//! second.
#![allow(dead_code)]
#[path = "../../crates/everywhered/src/clients.rs"]
mod clients;
#[path = "../../crates/everywhered/src/download.rs"]
mod download;
#[path = "../../crates/everywhered/src/etp.rs"]
mod etp;
#[path = "../../crates/everywhered/src/http.rs"]
mod http;
#[path = "../../crates/everywhered/src/mimetypes.rs"]
mod mimetypes;
#[path = "../../crates/everywhered/src/serverlog.rs"]
mod serverlog;

use std::sync::OnceLock;

use everywhere_fuzz::servers::answer;
use libfuzzer_sys::fuzz_target;

fn config() -> &'static etp::EtpConfig {
    static CONFIG: OnceLock<etp::EtpConfig> = OnceLock::new();
    CONFIG.get_or_init(|| {
        let hash = "5e884898da28047151d0e56f8dc6292773603d0d6aabbdd62a11ef721d1542d8";
        etp::EtpConfig::parse(&format!("etp-port = 1\netp-user = ann\netp-password-sha256 = {hash}\n")).unwrap().unwrap()
    })
}

fuzz_target!(|data: &[u8]| {
    let mut input = b"USER ann\r\nPASS password\r\n".to_vec();
    for line in data.split_inclusive(|&b| b == b'\n') {
        if !line.get(..4).is_some_and(|start| start.eq_ignore_ascii_case(b"PASS")) {
            input.extend_from_slice(line);
        }
    }
    let mut out = Vec::new();
    let _ = etp::converse(&mut answer, &mut &*input, &mut out, None, "-", config(), None);
    // Every line ends as one, and no name can start a line of its own.
    assert!(out.is_empty() || out.ends_with(b"\r\n"));
    assert!(!out.windows(9).any(|w| w == b"\nend 200 "), "{}", String::from_utf8_lossy(&out));
});
