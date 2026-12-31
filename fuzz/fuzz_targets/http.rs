#![no_main]
//! What a browser, or anything else that reaches the port, sends to the HTTP server. The first byte says whether the page is
//! open to everybody; closed, only the reading of the login is run (a wrong one waits half a second in `converse`).
#![allow(dead_code)]
#[path = "../../crates/everywhered/src/clients.rs"]
mod clients;
#[path = "../../crates/everywhered/src/download.rs"]
mod download;
#[path = "../../crates/everywhered/src/http.rs"]
mod http;
#[path = "../../crates/everywhered/src/mimetypes.rs"]
mod mimetypes;
#[path = "../../crates/everywhered/src/serverlog.rs"]
mod serverlog;

use std::io::{self, Read, Write};
use std::sync::OnceLock;

use everywhere_fuzz::servers::{MARK, answer};
use libfuzzer_sys::fuzz_target;

struct Pipe<'a>(&'a [u8], Vec<u8>);

impl Read for Pipe<'_> {
    fn read(&mut self, buf: &mut [u8]) -> io::Result<usize> {
        self.0.read(buf)
    }
}

impl Write for Pipe<'_> {
    fn write(&mut self, buf: &[u8]) -> io::Result<usize> {
        self.1.write(buf)
    }
    fn flush(&mut self) -> io::Result<()> {
        Ok(())
    }
}

fn config() -> &'static (http::HttpConfig, http::HttpConfig) {
    static CONFIG: OnceLock<(http::HttpConfig, http::HttpConfig)> = OnceLock::new();
    CONFIG.get_or_init(|| {
        let hash = "5e884898da28047151d0e56f8dc6292773603d0d6aabbdd62a11ef721d1542d8";
        let config = || http::HttpConfig::parse(&format!("http-port = 1\nhttp-user = ann\nhttp-password-sha256 = {hash}\n")).unwrap().unwrap();
        let mut open = config();
        open.open = true;
        (open, config())
    })
}

fuzz_target!(|data: &[u8]| {
    let Some((&first, body)) = data.split_first() else { return };
    let (open, closed) = config();
    if first & 1 == 1 {
        let _ = http::authorized(closed, std::str::from_utf8(body).ok());
        return;
    }
    let mut pipe = Pipe(body, Vec::new());
    let _ = http::converse(&mut answer, &mut pipe, "-", open, None);
    if pipe.1.is_empty() {
        return;
    }
    // One reply, whose length is what it says, and nothing of a name or the search as markup.
    let text = &pipe.1;
    let end = text.windows(4).position(|w| w == b"\r\n\r\n").expect("the headers end") + 4;
    let head = std::str::from_utf8(&text[..end]).expect("headers are text");
    let length: usize = head.lines().find_map(|l| l.strip_prefix("Content-Length: ")).unwrap().parse().unwrap();
    assert_eq!(length, text.len() - end);
    assert!(head.contains("application/json") || head.contains("text/plain") || !text.windows(MARK.len()).any(|w| w == MARK.as_bytes()));
});
