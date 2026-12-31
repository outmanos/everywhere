//! An ETP server: the FTP control connection with Everything's `SITE EVERYTHING` search extension, which is
//! what Everything's own client speaks. Off unless `etp-port` is set in the config file (the same file as
//! the HTTP page's, see `http.rs`).
//!
//! Like the HTTP page it answers for ONE account (`etp-user`; on Windows the window's own backend, with
//! `etp-user` only the login name), checks the password against a SHA-256 in the
//! file, binds to the loopback address unless told otherwise, and searches. With `etp-allow-file-download = yes`, and
//! only in the Windows backend, which runs as the user (`download.rs`), a file of the index can be fetched over a
//! passive data connection (`PASV`, `SIZE`, `RETR`); nothing can be listed or sent to it. The login travels in clear text, as FTP's
//! does; anything beyond this machine belongs behind a tunnel.

use std::io::{self, BufRead, BufReader, Read, Write};
use std::net::{IpAddr, TcpListener, TcpStream};
use std::sync::Arc;
use std::time::Duration;

use everywhere_core::SortKey;
use everywhere_core::proto::{
    DESCENDING, FRESH, MATCH_CASE, MATCH_PATH, OPT_DIACRITICS, OPT_IGNORE_PUNCTUATION, OPT_IGNORE_WHITESPACE,
    OPT_PREFIX, OPT_SUFFIX, REGEX, Request, Response, WHOLE_WORD,
};
use sha2::{Digest, Sha256};

use crate::clients::Timed;
use crate::http::{Answer, DateOrder, Sessions, folder_and_name, same};

const MAX_LINE: usize = 2048;
const MAX_ROWS: u32 = 5000;
const MAX_LOGIN_TRIES: u32 = 5;
/// How long a client may take to log in, and then for each command.
const LOGIN_TIME: Duration = Duration::from_secs(30);
const IDLE_TIME: Duration = Duration::from_secs(300);

#[derive(Debug, PartialEq, Eq)]
pub(crate) struct EtpConfig {
    pub bind: IpAddr,
    pub port: u16,
    pub user: String,
    pub password_sha256: [u8; 32],
    /// `etp-welcome`: the greeting, with Everything's `%n` (a new line), `%v` (the version) and `%%`.
    pub welcome: Option<String>,
    /// `etp-log` (and `etp-log-max-size`): a line per command, the password left out.
    pub log: Option<crate::serverlog::LogSettings>,
    /// `etp-allow-file-download = yes` (Everything's `etp_server_allow_file_download`): `RETR` sends a file of the
    /// index. Only where a backend runs as the user (`download::OFFERED`).
    pub download: bool,
    /// `etp-dates`.
    pub dates: DateOrder,
}

impl EtpConfig {
    /// The `etp-` lines of the config file, or `None` when there is no `etp-port` or `etp-enabled = no` (the server
    /// is off).
    pub fn parse(text: &str) -> Result<Option<Self>, String> {
        let (mut port, mut bind, mut user, mut hash, mut welcome) = (None, None, None, None, None);
        let (mut enabled, mut log, mut log_max) = (true, None, None);
        let mut download = false;
        let mut dates = DateOrder::System;
        for (n, line) in text.lines().enumerate() {
            let line = everywhere_core::without_comment(line);
            let Some((key, value)) = line.split_once('=') else { continue };
            let (key, value) = (key.trim(), value.trim());
            let at = |what: String| format!("line {}: {what}", n + 1);
            match key {
                "etp-port" => {
                    port = Some(
                        value
                            .parse::<u16>()
                            .ok()
                            .filter(|&p| p != 0)
                            .ok_or_else(|| at(format!("`{value}` is not a port")))?,
                    )
                }
                "etp-bind" => {
                    bind = Some(
                        value.parse::<IpAddr>().map_err(|_| at(format!("`{value}` is not an address")))?,
                    )
                }
                "etp-user" if !value.is_empty() => user = Some(value.to_owned()),
                "etp-welcome" if !value.is_empty() => welcome = Some(value.to_owned()),
                "etp-enabled" => {
                    enabled = match value.to_ascii_lowercase().as_str() {
                        "yes" | "true" | "1" | "on" => true,
                        "no" | "false" | "0" | "off" => false,
                        other => return Err(at(format!("`{other}` is not yes or no"))),
                    }
                }
                "etp-allow-file-download" => {
                    download = match value.to_ascii_lowercase().as_str() {
                        "yes" | "true" | "1" | "on" => true,
                        "no" | "false" | "0" | "off" => false,
                        other => return Err(at(format!("`{other}` is not yes or no"))),
                    };
                    if download && !crate::download::OFFERED {
                        return Err(at(crate::download::NOT_OFFERED.into()));
                    }
                }
                "etp-dates" => dates = DateOrder::parse(value).map_err(at)?,
                "etp-log" if !value.is_empty() => log = Some((n, value.to_owned())),
                "etp-log-max-size" => log_max = Some(value.to_owned()),
                "etp-password-sha256" => {
                    let bytes: Option<Vec<u8>> = (value.len() == 64 && value.is_ascii())
                        .then(|| {
                            (0..64)
                                .step_by(2)
                                .map(|i| u8::from_str_radix(&value[i..i + 2], 16).ok())
                                .collect()
                        })
                        .flatten();
                    let bytes =
                        bytes.ok_or_else(|| at("etp-password-sha256 is 64 hexadecimal digits".into()))?;
                    hash = Some(<[u8; 32]>::try_from(bytes).map_err(|_| at("bad hash".into()))?);
                }
                _ => {}
            }
        }
        let Some(port) = port else { return Ok(None) };
        if !enabled {
            return Ok(None);
        }
        let log = log
            .map(|(n, path)| {
                crate::serverlog::LogSettings::from(&path, log_max.as_deref())
                    .map_err(|e| format!("line {}: {e}", n + 1))
            })
            .transpose()?;
        let user =
            user.ok_or("etp-port needs etp-user: the account whose view of the files the server shows")?;
        let password_sha256 =
            hash.ok_or("etp-port needs etp-password-sha256: the SHA-256 of the password, in hex")?;
        Ok(Some(Self {
            bind: bind.unwrap_or(IpAddr::from([127, 0, 0, 1])),
            port,
            user,
            password_sha256,
            welcome,
            log,
            download,
            dates,
        }))
    }
}

/// The greeting as a `220` reply: `%n` starts a new line of it, `%v` is the version, `%%` a `%`.
fn greeting(welcome: Option<&str>) -> String {
    let mut text = String::new();
    let mut chars = welcome.unwrap_or("Everywhere ETP server").chars();
    while let Some(c) = chars.next() {
        match c {
            '%' => match chars.next() {
                Some('n') => text.push('\n'),
                Some('v') => text.push_str(env!("CARGO_PKG_VERSION")),
                Some('%') | None => text.push('%'),
                Some(other) => {
                    text.push('%');
                    text.push(other);
                }
            },
            '\r' | '\n' => text.push(' '),
            c => text.push(c),
        }
    }
    let lines: Vec<&str> = text.split('\n').collect();
    let last = lines.len() - 1;
    lines
        .iter()
        .enumerate()
        .map(|(i, l)| format!("220{}{l}", if i == last { ' ' } else { '-' }))
        .collect::<Vec<_>>()
        .join("\r\n")
}

/// The matching rules a search and its secondary search each have: the `SITE EVERYTHING` name, and the
/// modifier that sets the rule for one term.
const RULES: [(&str, &str); 9] = [
    ("CASE", "case"),
    ("WHOLE_WORD", "wholeword"),
    ("PATH", "path"),
    ("REGEX", "regex"),
    ("DIACRITICS", "diacritics"),
    ("PREFIX", "prefix"),
    ("SUFFIX", "suffix"),
    ("IGNORE_PUNCTUATION", "ignorepunctuation"),
    ("IGNORE_WHITESPACE", "ignorewhitespace"),
];

/// The secondary search with its own rules. Where they differ from the main search's, each of its terms
/// gets a modifier (`case:`, or `nocase:` when only the main search has the rule), so neither search's
/// rules reach the other. A term is what lies between spaces and `|` outside quotes; the `!` and `<`
/// before it and the `>` after it stay outside the modifiers, as do `AND`, `OR` and `NOT`.
fn scoped(filter: &str, main: &[bool; 9], own: &[bool; 9]) -> String {
    let mods: String = RULES
        .iter()
        .zip(main.iter().zip(own))
        .filter(|(_, (m, o))| m != o)
        .map(|((_, name), (_, &on))| if on { format!("{name}:") } else { format!("no{name}:") })
        .collect();
    if mods.is_empty() {
        return filter.to_owned();
    }
    let flush = |term: &mut String, out: &mut String| {
        let lead = term.len() - term.trim_start_matches(['!', '<']).len();
        let end = term.trim_end_matches('>').len().max(lead);
        let core = &term[lead..end];
        if core.is_empty() || ["AND", "OR", "NOT"].contains(&core) {
            out.push_str(term);
        } else {
            out.push_str(&term[..lead]);
            out.push_str(&mods);
            out.push_str(core);
            out.push_str(&term[end..]);
        }
        term.clear();
    };
    let (mut out, mut term, mut quoted) = (String::new(), String::new(), false);
    for c in filter.chars() {
        if c == '"' {
            quoted = !quoted;
        }
        if !quoted && (c.is_whitespace() || c == '|') {
            flush(&mut term, &mut out);
            out.push(c);
        } else {
            term.push(c);
        }
    }
    flush(&mut term, &mut out);
    out
}

/// The sort names the protocol uses, with the engine's key and whether it ascends.
fn sort_named(name: &str) -> Option<(SortKey, bool)> {
    let lower = name.to_ascii_lowercase();
    let (base, ascending) = match lower.strip_suffix("_ascending") {
        Some(b) => (b.to_owned(), true),
        None => (lower.strip_suffix("_descending")?.to_owned(), false),
    };
    let key = match base.as_str() {
        "name" => SortKey::Name,
        "path" => SortKey::Path,
        "size" => SortKey::Size,
        "extension" => SortKey::Extension,
        "date_created" => SortKey::Created,
        "date_modified" => SortKey::Modified,
        "attributes" => SortKey::Attributes,
        "date_recently_changed" => SortKey::RecentlyChanged,
        _ => return None,
    };
    Some((key, ascending))
}

/// What `SITE EVERYTHING` has set so far.
struct Search {
    /// On or off for each of `RULES`, for the search and for its secondary search.
    rules: [bool; 9],
    filter_rules: [bool; 9],
    text: String,
    filter: String,
    hide_empty: bool,
    sort: (SortKey, bool),
    offset: u32,
    count: u32,
    size: bool,
    created: bool,
    modified: bool,
    attributes: bool,
    path_column: bool,
}

impl Default for Search {
    fn default() -> Self {
        Self {
            rules: [false; 9],
            filter_rules: [false; 9],
            text: String::new(),
            filter: String::new(),
            hide_empty: false,
            sort: (SortKey::Name, true),
            offset: 0,
            count: 0,
            size: false,
            created: false,
            modified: false,
            attributes: false,
            path_column: false,
        }
    }
}

fn reply(out: &mut impl Write, text: &str) -> io::Result<()> {
    out.write_all(text.as_bytes())?;
    out.write_all(b"\r\n")?;
    out.flush()
}

/// Runs the search and writes the results the way the protocol lays them out.
fn query(answer: &mut Answer, s: &Search, out: &mut impl Write) -> io::Result<()> {
    // With a secondary search beside a regular expression, the expression is one `regex:` term, so the
    // secondary search keeps its own syntax (a search-wide regular expression would take in all of the text).
    let mut rules = s.rules;
    let wrap = rules[3] && !s.filter.trim().is_empty();
    if wrap {
        rules[3] = false;
    }
    let filter = scoped(&s.filter, &rules, &s.filter_rules);
    let main = if wrap && !s.text.trim().is_empty() {
        format!("regex:\"{}\"", s.text.replace('"', "&quot:"))
    } else {
        s.text.clone()
    };
    let text = match (filter.trim().is_empty(), main.trim().is_empty()) {
        (true, _) => main,
        (false, true) => filter,
        (false, false) => format!("<{filter}> {main}"),
    };
    // Hide Empty Search Results: nothing for an empty search, without asking for everything.
    if s.hide_empty && text.trim().is_empty() {
        return reply(out, "200-Query results\r\n RESULT_COUNT 0\r\n200 End.");
    }
    let (mut flags, mut match_options) = (FRESH, 0);
    for (&on, bit) in rules[..4].iter().zip([MATCH_CASE, WHOLE_WORD, MATCH_PATH, REGEX]) {
        if on {
            flags |= bit;
        }
    }
    for (&on, bit) in s.rules[4..].iter().zip([
        OPT_DIACRITICS,
        OPT_PREFIX,
        OPT_SUFFIX,
        OPT_IGNORE_PUNCTUATION,
        OPT_IGNORE_WHITESPACE,
    ]) {
        if on {
            match_options |= bit;
        }
    }
    if !s.sort.1 {
        flags |= DESCENDING;
    }
    let request = Request::Search {
        query: text,
        flags,
        sort: s.sort.0.code(),
        utc_offset: 0,
        offset: s.offset,
        limit: s.count.min(MAX_ROWS),
        match_options,
    };
    match answer(request) {
        Response::Results { total, rows, .. } => {
            let mut text = String::from("200-Query results\r\n");
            text.push_str(&format!(" RESULT_COUNT {total}\r\n"));
            // The reply is built before it is sent, with its lines kept to one each.
            let clean = |s: String| s.replace(['\r', '\n'], " ");
            for r in rows.iter().take(if s.count == 0 { 0 } else { usize::MAX }) {
                let (folder, name) = folder_and_name(&r.path);
                let (folder, name) = (clean(folder), clean(name));
                if s.path_column {
                    text.push_str(&format!(" PATH {folder}\r\n"));
                }
                if s.attributes {
                    text.push_str(&format!(" ATTRIBUTES {}\r\n", r.attrs));
                }
                if s.size {
                    text.push_str(&format!(" SIZE {}\r\n", r.size));
                }
                if s.modified {
                    text.push_str(&format!(" DATE_MODIFIED {}\r\n", r.mtime));
                }
                if s.created {
                    text.push_str(&format!(" DATE_CREATED {}\r\n", r.created));
                }
                let kind = if r.flags & everywhere_core::FLAG_DIR != 0 { "FOLDER" } else { "FILE" };
                text.push_str(&format!(" {kind} {name}\r\n"));
            }
            text.push_str("200 End.");
            reply(out, &text)
        }
        Response::Error(message) => reply(out, &format!("550 {}", message.replace(['\r', '\n'], " "))),
        _ => reply(out, "451 Local error"),
    }
}

fn flag(arg: &str) -> bool {
    arg.trim().parse::<i64>().is_ok_and(|n| n != 0)
}

/// `SITE EVERYTHING <what> <arg>` and `EVERYTHING <what> <arg>`.
fn everything(answer: &mut Answer, s: &mut Search, rest: &str, out: &mut impl Write) -> io::Result<()> {
    let (what, arg) = rest.split_once(' ').map_or((rest, ""), |(w, a)| (w, a));
    let number = || arg.trim().parse::<u32>().ok();
    let what = what.to_ascii_uppercase();
    let rule = |name: &str| RULES.iter().position(|(r, _)| *r == name);
    if let Some(i) = rule(&what) {
        s.rules[i] = flag(arg);
        return reply(out, "200 OK");
    }
    if let Some(i) = what.strip_prefix("FILTER_").and_then(rule) {
        s.filter_rules[i] = flag(arg);
        return reply(out, "200 OK");
    }
    match what.as_str() {
        "SEARCH" => arg.clone_into(&mut s.text),
        "FILTER_SEARCH" => arg.clone_into(&mut s.filter),
        "HIDE_EMPTY_SEARCH_RESULTS" => s.hide_empty = flag(arg),
        "SORT" => match sort_named(arg.trim()) {
            Some(sort) => s.sort = sort,
            None => return reply(out, "501 Unknown sort"),
        },
        "OFFSET" => s.offset = number().unwrap_or(0),
        "COUNT" => s.count = number().unwrap_or(0),
        "SIZE_COLUMN" => s.size = flag(arg),
        "DATE_CREATED_COLUMN" => s.created = flag(arg),
        "DATE_MODIFIED_COLUMN" => s.modified = flag(arg),
        "ATTRIBUTES_COLUMN" => s.attributes = flag(arg),
        "PATH_COLUMN" => s.path_column = flag(arg),
        "FILE_LIST_FILENAME_COLUMN" | "DATE_RECENTLY_CHANGED_COLUMN" => {}
        "QUERY" => return query(answer, s, out),
        _ => return reply(out, "501 Unknown EVERYTHING command"),
    }
    reply(out, "200 OK")
}

fn handle(
    answer: &mut Answer,
    stream: TcpStream,
    cfg: &EtpConfig,
    log: Option<&crate::serverlog::ServerLog>,
) -> io::Result<()> {
    let peer = stream.peer_addr().map_or_else(|_| "-".to_owned(), |a| a.ip().to_string());
    if let Some(log) = log {
        log.write(&format!("{peer} connected"));
    }
    let timed = Timed::new(stream, LOGIN_TIME);
    converse(answer, &mut BufReader::new(&timed), &mut &timed, Some(&timed), &peer, cfg, log)
}

/// The commands of one connection and their answers, over anything that can be read and written (the fuzz target `etp` has
/// no socket, and so no `control` for a data connection).
pub(crate) fn converse(
    answer: &mut Answer,
    mut input: &mut impl BufRead,
    mut out: &mut impl Write,
    control: Option<&Timed>,
    peer: &str,
    cfg: &EtpConfig,
    log: Option<&crate::serverlog::ServerLog>,
) -> io::Result<()> {
    reply(&mut out, &greeting(cfg.welcome.as_deref()))?;
    let (mut user_ok, mut logged_in, mut tries) = (false, false, 0u32);
    let mut search = Search::default();
    // The passive data connection's listener, from `PASV` until the `RETR` it is for.
    let mut passive: Option<TcpListener> = None;
    let control_peer = control.and_then(|c| c.stream.peer_addr().ok()).map(|a| a.ip());
    let mut line = Vec::new();
    loop {
        line.clear();
        if let Some(control) = control.filter(|_| logged_in) {
            control.expect(IDLE_TIME);
        }
        // Up to a limit: a client cannot make this hold more than that.
        let n = (&mut input).take(MAX_LINE as u64 + 1).read_until(b'\n', &mut line)?;
        if n == 0 {
            return Ok(());
        }
        if line.len() > MAX_LINE {
            reply(&mut out, "500 Line too long")?;
            return Ok(());
        }
        let text = String::from_utf8_lossy(&line);
        let text = text.trim_end_matches(['\r', '\n']);
        let (command, arg) = text.split_once(' ').map_or((text, ""), |(c, a)| (c, a));
        let command = command.to_ascii_uppercase();
        if let Some(log) = log {
            // The password is never written down.
            log.write(&format!("{peer} {}", if command == "PASS" { "PASS ***" } else { text }));
        }
        match command.as_str() {
            "QUIT" => return reply(&mut out, "221 Goodbye"),
            "USER" => {
                user_ok = same(arg.as_bytes(), cfg.user.as_bytes());
                logged_in = false;
                reply(&mut out, &format!("331 Password required for {}", arg.replace(['\r', '\n'], " ")))?;
            }
            "PASS" => {
                // Both are checked, so a wrong user takes as long as a wrong password.
                let hash = Sha256::digest(arg.as_bytes());
                let password_ok = same(&hash, &cfg.password_sha256);
                if user_ok & password_ok {
                    logged_in = true;
                    reply(&mut out, "230 Logged on.")?;
                } else {
                    tries += 1;
                    std::thread::sleep(Duration::from_millis(500));
                    reply(&mut out, "530 Login incorrect.")?;
                    if tries >= MAX_LOGIN_TRIES {
                        return Ok(());
                    }
                }
            }
            "FEAT" => reply(&mut out, "211-Features:\r\n EVERYTHING\r\n211 End")?,
            "HELP" => reply(&mut out, "214-Commands:\r\n SITE EVERYTHING\r\n214 End")?,
            "SYST" => reply(&mut out, "215 UNIX Type: L8")?,
            "NOOP" | "TYPE" | "OPTS" | "MODE" | "STRU" => reply(&mut out, "200 OK")?,
            _ if !logged_in => reply(&mut out, "530 Please log in with USER and PASS.")?,
            "PWD" | "XPWD" => reply(&mut out, "257 \"/\" is the current directory")?,
            "CWD" | "CDUP" | "XCWD" => reply(&mut out, "250 OK")?,
            "SITE" => match arg.split_once(' ') {
                Some((first, rest)) if first.eq_ignore_ascii_case("EVERYTHING") => {
                    everything(answer, &mut search, rest, &mut out)?
                }
                _ if arg.eq_ignore_ascii_case("EVERYTHING") => {
                    reply(&mut out, "501 Missing EVERYTHING command")?
                }
                _ => reply(&mut out, "504 Unknown SITE command")?,
            },
            "EVERYTHING" => everything(answer, &mut search, arg, &mut out)?,
            "PASV" if cfg.download => match control.and_then(|c| passive_listener(&c.stream)) {
                Some((listener, text)) => {
                    passive = Some(listener);
                    reply(&mut out, &text)?
                }
                None => reply(&mut out, "425 Cannot open a data connection")?,
            },
            "SIZE" if cfg.download => match crate::download::indexed_file(answer, arg) {
                Some(file) => {
                    let len = std::fs::metadata(&file).map_or(0, |m| m.len());
                    reply(&mut out, &format!("213 {len}"))?
                }
                None => reply(&mut out, "550 No such file")?,
            },
            "RETR" if cfg.download => {
                let Some(file) = crate::download::indexed_file(answer, arg) else {
                    reply(&mut out, "550 No such file")?;
                    continue;
                };
                let Some(listener) = passive.take() else {
                    reply(&mut out, "425 Use PASV first")?;
                    continue;
                };
                reply(&mut out, "150 Opening data connection")?;
                let sent = send_passive(&listener, control_peer, &file);
                reply(&mut out, if sent.is_ok() { "226 Transfer complete" } else { "426 Transfer aborted" })?;
            }
            // Everything else is file transfer, which this server does not do.
            _ => reply(&mut out, "502 Command not implemented. This server only searches.")?,
        }
    }
}

/// A listener for one passive data connection on the control connection's own address, and the `227` reply naming
/// it. IPv4 only, as `PASV` is.
fn passive_listener(control: &TcpStream) -> Option<(TcpListener, String)> {
    let IpAddr::V4(ip) = control.local_addr().ok()?.ip() else { return None };
    let listener = TcpListener::bind((ip, 0)).ok()?;
    let port = listener.local_addr().ok()?.port();
    let [a, b, c, d] = ip.octets();
    Some((listener, format!("227 Entering Passive Mode ({a},{b},{c},{d},{},{})", port >> 8, port & 0xFF)))
}

/// Sends `file` over the passive connection, accepted only from the control connection's address, within a time.
fn send_passive(listener: &TcpListener, peer: Option<IpAddr>, file: &std::path::Path) -> io::Result<()> {
    listener.set_nonblocking(true)?;
    let started = std::time::Instant::now();
    let mut data = loop {
        match listener.accept() {
            Ok((stream, from)) if Some(from.ip()) == peer => break stream,
            Ok(_) => {}
            Err(error) if error.kind() == io::ErrorKind::WouldBlock => {
                if started.elapsed() > Duration::from_secs(20) {
                    return Err(io::Error::new(io::ErrorKind::TimedOut, "no data connection"));
                }
                std::thread::sleep(Duration::from_millis(20));
            }
            Err(error) => return Err(error),
        }
    };
    data.set_nonblocking(false)?;
    data.set_write_timeout(Some(Duration::from_secs(60)))?;
    let mut source = std::fs::File::open(file)?;
    io::copy(&mut source, &mut data)?;
    data.flush()
}

/// Answers on `listener` until the process ends, as many at once as `clients` has places for.
pub(crate) fn serve(sessions: Arc<Sessions>, listener: TcpListener, cfg: EtpConfig) {
    let sessions = crate::http::with_dates(sessions, cfg.dates);
    let log = cfg.log.clone().map(crate::serverlog::ServerLog::new);
    crate::clients::serve("everywhere-etp", listener, b"421 Too many connections\r\n", move |stream| {
        let _ = handle(&mut *sessions(), stream, &cfg, log.as_ref());
    });
}

#[cfg(test)]
mod tests {
    use super::*;

    /// The service would send a file whoever asks: the setting is refused, not ignored.
    #[cfg(not(windows))]
    #[test]
    fn file_download_is_refused_by_the_service() {
        let error = EtpConfig::parse("etp-port = 8080\netp-allow-file-download = yes\n").unwrap_err();
        assert!(error.contains("line 2") && error.contains(crate::download::NOT_OFFERED), "{error}");
    }

    #[test]
    fn the_config_turns_the_server_on_only_when_it_is_complete() {
        assert_eq!(EtpConfig::parse("http-port = 1\n").unwrap(), None);
        let hash = "5e884898da28047151d0e56f8dc6292773603d0d6aabbdd62a11ef721d1542d8";
        let c = EtpConfig::parse(&format!("etp-port = 2121\netp-user = ann\netp-password-sha256 = {hash}\n"))
            .unwrap()
            .unwrap();
        assert_eq!((c.port, c.bind, c.user.as_str()), (2121, IpAddr::from([127, 0, 0, 1]), "ann"));
        for bad in [
            "etp-port = 21\netp-user = a\n",
            "etp-port = 21\netp-password-sha256 = 0\netp-user = a",
            "etp-port = x",
            "etp-port = 21\netp-bind = no",
        ] {
            assert!(EtpConfig::parse(bad).is_err(), "{bad}");
        }
    }

    /// Options > ETP/FTP Server: off with `etp-enabled = no`, and a log of each command without the password.
    #[test]
    fn the_server_can_be_off_and_logs_its_commands() {
        let hash = "5e884898da28047151d0e56f8dc6292773603d0d6aabbdd62a11ef721d1542d8";
        let on = format!("etp-port = 2121\netp-user = ann\netp-password-sha256 = {hash}\n");
        assert_eq!(EtpConfig::parse(&format!("{on}etp-enabled = no")).unwrap(), None);
        assert!(EtpConfig::parse(&format!("{on}etp-enabled = later")).is_err());
        let log = std::env::temp_dir().join(format!("everywhere-etp-log-{}.log", std::process::id()));
        let _ = std::fs::remove_file(&log);
        let cfg = EtpConfig::parse(&format!("{on}etp-log = {}\n", log.display())).unwrap().unwrap();
        let listener = TcpListener::bind(("127.0.0.1", 0)).unwrap();
        let port = listener.local_addr().unwrap().port();
        let sessions: Arc<Sessions> = Arc::new(|| crate::http::recording_answer().0);
        serve(sessions, listener, cfg);
        let mut s = std::net::TcpStream::connect(("127.0.0.1", port)).unwrap();
        s.write_all(b"USER ann\r\nPASS password\r\nSITE EVERYTHING SEARCH abc\r\nQUIT\r\n").unwrap();
        let mut out = String::new();
        let _ = std::io::Read::read_to_string(&mut s, &mut out);
        assert!(out.contains("230 Logged on.") && out.contains("221 Goodbye"), "{out}");
        let written = std::fs::read_to_string(&log).unwrap();
        assert!(
            written.contains("127.0.0.1 connected")
                && written.contains("127.0.0.1 USER ann")
                && written.contains("PASS ***")
                && written.contains("SITE EVERYTHING SEARCH abc")
                && !written.contains("password"),
            "{written}"
        );
        let _ = std::fs::remove_file(&log);
    }

    fn say(answer: &mut Answer, s: &mut Search, line: &str) -> String {
        let mut out = Vec::new();
        everything(answer, s, line, &mut out).unwrap();
        String::from_utf8(out).unwrap()
    }

    /// Every `SITE EVERYTHING` setting reaches the search or the reply.
    #[test]
    fn every_command_reaches_the_search() {
        let (mut answer, asked) = crate::http::recording_answer();
        let mut s = Search::default();
        for line in [
            "SEARCH a",
            "FILTER_SEARCH b",
            "CASE 1",
            "WHOLE_WORD 1",
            "PATH 1",
            "REGEX 1",
            "DIACRITICS 1",
            "PREFIX 1",
            "SUFFIX 1",
            "IGNORE_PUNCTUATION 1",
            "IGNORE_WHITESPACE 1",
            "SORT DATE_MODIFIED_DESCENDING",
            "OFFSET 3",
            "COUNT 4",
            "PATH_COLUMN 1",
            "ATTRIBUTES_COLUMN 1",
            "SIZE_COLUMN 1",
            "DATE_MODIFIED_COLUMN 1",
            "DATE_CREATED_COLUMN 1",
        ] {
            assert_eq!(say(&mut *answer, &mut s, line), "200 OK\r\n", "{line}");
        }
        let reply = say(&mut *answer, &mut s, "QUERY");
        // The main search's rules are the search's; the secondary search, which has none of them, turns each off.
        // The main search's regular expression is a `regex:` term, so the secondary search keeps its syntax.
        let off = "nocase:nowholeword:nopath:nodiacritics:noprefix:nosuffix:noignorepunctuation:noignorewhitespace:";
        assert_eq!(
            asked.lock().unwrap().pop(),
            Some(Request::Search {
                query: format!("<{off}b> regex:\"a\""),
                flags: FRESH | MATCH_CASE | WHOLE_WORD | MATCH_PATH | DESCENDING,
                sort: SortKey::Modified.code(),
                utc_offset: 0,
                offset: 3,
                limit: 4,
                match_options: OPT_DIACRITICS
                    | OPT_PREFIX
                    | OPT_SUFFIX
                    | OPT_IGNORE_PUNCTUATION
                    | OPT_IGNORE_WHITESPACE,
            })
        );
        let folder = if cfg!(windows) { "\\srv" } else { "/srv" };
        let mtime = (1_551_521_720_i64 + 11_644_473_600) * 10_000_000;
        assert_eq!(
            reply,
            format!(
                "200-Query results\r\n RESULT_COUNT 1\r\n PATH {folder}\r\n ATTRIBUTES 32\r\n SIZE 7\r\n DATE_MODIFIED {mtime}\r\n DATE_CREATED 3\r\n FILE a.txt\r\n200 End.\r\n"
            )
        );
        // The secondary search's rules reach only its own terms, as modifiers; operators, groups, `!` and
        // quotes stay as they were. Everything off sends only the name.
        let mut s = Search::default();
        for line in ["SEARCH a", "FILTER_SEARCH !x <y|\"z w\"> OR v", "COUNT 1"] {
            assert_eq!(say(&mut *answer, &mut s, line), "200 OK\r\n", "{line}");
        }
        for (rule, _) in RULES {
            assert_eq!(say(&mut *answer, &mut s, &format!("FILTER_{rule} 1")), "200 OK\r\n", "{rule}");
        }
        let reply = say(&mut *answer, &mut s, "QUERY");
        let on = "case:wholeword:path:regex:diacritics:prefix:suffix:ignorepunctuation:ignorewhitespace:";
        let Some(Request::Search { query, flags, sort, match_options, .. }) = asked.lock().unwrap().pop()
        else {
            panic!()
        };
        assert_eq!(query, format!("<!{on}x <{on}y|{on}\"z w\"> OR {on}v> a"));
        assert_eq!((flags, sort, match_options), (FRESH, SortKey::Name.code(), 0));
        assert_eq!(reply, "200-Query results\r\n RESULT_COUNT 1\r\n FILE a.txt\r\n200 End.\r\n");
        // Rules both searches have need no modifier.
        assert_eq!(scoped("x y", &[true; 9], &[true; 9]), "x y");
        // Hide Empty Search Results: an empty search finds nothing and is not asked of the index.
        let mut s = Search::default();
        assert_eq!(say(&mut *answer, &mut s, "HIDE_EMPTY_SEARCH_RESULTS 1"), "200 OK\r\n");
        assert_eq!(
            say(&mut *answer, &mut s, "QUERY"),
            "200-Query results\r\n RESULT_COUNT 0\r\n200 End.\r\n"
        );
        assert!(asked.lock().unwrap().is_empty());
        assert_eq!(say(&mut *answer, &mut s, "SEARCH a"), "200 OK\r\n");
        assert!(say(&mut *answer, &mut s, "QUERY").contains("RESULT_COUNT 1"));
        assert_eq!(asked.lock().unwrap().len(), 1);
    }

    /// The welcome message, as Everything's: `%n` a new line, `%v` the version, `%%` a percent sign.
    #[test]
    fn the_welcome_message_has_its_codes() {
        assert_eq!(greeting(None), "220 Everywhere ETP server");
        let version = env!("CARGO_PKG_VERSION");
        assert_eq!(
            greeting(Some("Hi%nEverywhere %v%n100%% %x")),
            format!("220-Hi\r\n220-Everywhere {version}\r\n220 100% %x")
        );
        let hash = "5e884898da28047151d0e56f8dc6292773603d0d6aabbdd62a11ef721d1542d8";
        let c = EtpConfig::parse(&format!(
            "etp-port = 21\netp-user = a\netp-password-sha256 = {hash}\netp-welcome = Hello%nthere\n"
        ))
        .unwrap()
        .unwrap();
        assert_eq!(greeting(c.welcome.as_deref()), "220-Hello\r\n220 there");
    }

    #[test]
    fn sort_names_are_the_protocols() {
        assert_eq!(sort_named("NAME_ASCENDING"), Some((SortKey::Name, true)));
        assert_eq!(sort_named("date_modified_descending"), Some((SortKey::Modified, false)));
        assert_eq!(sort_named("SIZE_DESCENDING"), Some((SortKey::Size, false)));
        assert_eq!(sort_named("size"), None);
        assert_eq!(sort_named("nothing_ascending"), None);
        assert!(flag("1") && flag(" 7 ") && !flag("0") && !flag("x"));
    }
}
