//! A small HTTP search page, off unless `http-port` is set in the config file (on Linux the service's, on
//! Windows `everywhered.conf` in the user's `%LOCALAPPDATA%\Everywhere`).
//!
//! On Linux it is the service answering for ONE account named in the file (`http-user`): what a browser
//! sees is what that user could see, nothing more. On Windows it is the window's own backend, so it shows
//! what that backend shows and `http-user` is only the login name. It asks for HTTP basic authentication
//! (the file holds the SHA-256 of the password, never the password), binds to the loopback address unless
//! told otherwise, and
//! speaks plain HTTP, so anything beyond the local machine belongs behind a TLS proxy. It searches; files of the
//! index are sent only with `http-allow-file-download = yes`, and only by the Windows backend, which runs as the user
//! (`download.rs`). Every name is escaped before it goes into a page.

use std::io::{self, Read, Write};
use std::net::{IpAddr, TcpListener, TcpStream};
use std::sync::{Arc, Mutex};
use std::time::{Duration, SystemTime, UNIX_EPOCH};

use everywhere_core::proto::{
    DESCENDING, FRESH, MATCH_CASE, MATCH_PATH, OPT_DIACRITICS, OPT_IGNORE_PUNCTUATION, OPT_IGNORE_WHITESPACE,
    OPT_PREFIX, OPT_SUFFIX, REGEX, Request, Response, WHOLE_WORD,
};
use everywhere_core::{SortKey, Zone};
use sha2::{Digest, Sha256};

/// One connection's searches: a session that keeps its last list, so the next page of it is not searched again.
pub(crate) type Answer = dyn FnMut(Request) -> Response;

/// Opens a session per connection: the Linux service as one account, or the Windows backend's index.
pub(crate) type Sessions = dyn Fn() -> Box<Answer> + Send + Sync;

/// `http-dates` and `etp-dates`: how a client's searches read `3/4/2026`. A browser and an ETP client cannot say.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub(crate) enum DateOrder {
    /// As the system's locale writes dates (`LC_TIME` on Linux, the account's format on Windows).
    #[default]
    System,
    DayFirst,
    MonthFirst,
}

impl DateOrder {
    pub(crate) fn parse(value: &str) -> Result<Self, String> {
        match value.to_ascii_lowercase().as_str() {
            "system" => Ok(Self::System),
            "day-first" => Ok(Self::DayFirst),
            "month-first" => Ok(Self::MonthFirst),
            other => Err(format!("`{other}` is not system, day-first or month-first")),
        }
    }

    /// Whether the day comes first, and the first day of the week, which is the locale's in any case.
    fn resolve(self) -> (bool, u8) {
        #[cfg(target_os = "linux")]
        let (day_first, week_start) = everywhere_sys::locale_dates().unwrap_or((false, 0));
        #[cfg(windows)]
        let (day_first, week_start) = (
            everywhere_sys::locale_day_first().unwrap_or(false),
            everywhere_sys::locale_first_day_of_week().unwrap_or(0),
        );
        #[cfg(not(any(target_os = "linux", windows)))]
        let (day_first, week_start) = (false, 0);
        match self {
            Self::System => (day_first, week_start),
            Self::DayFirst => (true, week_start),
            Self::MonthFirst => (false, week_start),
        }
    }
}

/// The rules of this computer's time zone for a caller whose clock is `offset` seconds east of UTC now, unless that shows
/// it to be in another zone.
pub(crate) fn zone(offset: i32) -> Option<Arc<Zone>> {
    // With what told that zone from others when its rules were read: it can be changed while the service runs.
    type Told = Option<(u64, u64, i64)>;
    static HERE: Mutex<Option<(Told, Arc<Zone>)>> = Mutex::new(None);
    let told = follow_time_zone();
    let mut here = HERE.lock().unwrap_or_else(|error| error.into_inner());
    if here.as_ref().is_none_or(|(of, _)| *of != told) {
        let rules = Zone::from_rules(|unix| i64::from(everywhere_sys::local_utc_offset(unix)));
        *here = Some((told, Arc::new(rules)));
    }
    let here = here.as_ref().map(|(_, zone)| Arc::clone(zone))?;
    let now = SystemTime::now().duration_since(UNIX_EPOCH).map_or(0, |t| t.as_secs() as i64);
    (here.offset(now) == i64::from(offset)).then_some(here)
}

#[cfg(target_os = "linux")]
pub(crate) use everywhere_sys::follow_time_zone;
/// Elsewhere the system's own functions look each time; the rules are those of the start.
#[cfg(not(target_os = "linux"))]
pub(crate) fn follow_time_zone() -> Option<(u64, u64, i64)> {
    None
}

/// Sessions whose searches read dates in `order` and in this computer's time zone, as the window's and `es`'s do.
pub(crate) fn with_dates(sessions: Arc<Sessions>, order: DateOrder) -> Arc<Sessions> {
    let (day_first, week_start) = order.resolve();
    Arc::new(move || {
        let mut answer = sessions();
        answer(Request::Dates { day_first, week_start });
        Box::new(move |mut request| {
            if let Request::Search { utc_offset, .. } = &mut request {
                follow_time_zone();
                let now = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH);
                *utc_offset = everywhere_sys::local_utc_offset(now.map_or(0, |t| t.as_secs() as i64));
            }
            answer(request)
        })
    })
}

/// A row's path as its folder and name, with the platform's own separator in the folder.
pub(crate) fn folder_and_name(path: &[u8]) -> (String, String) {
    let path = String::from_utf8_lossy(path);
    let (folder, name) =
        path.rsplit_once('/').map_or(("", path.as_ref()), |(f, n)| (if f.is_empty() { "/" } else { f }, n));
    let folder = folder.to_owned();
    #[cfg(windows)]
    let folder = folder.replace('/', "\\");
    (folder, name.to_owned())
}

/// Starts the page or the ETP server, or says why it could not, the way Everything does.
#[cfg(any(windows, test))]
pub(crate) fn listen(what: &str, bind: IpAddr, port: u16) -> Result<TcpListener, String> {
    TcpListener::bind((bind, port))
        .map_err(|e| format!("Unable to start {what} server: bind failed {}", e.raw_os_error().unwrap_or(0)))
}

/// A search that keeps each request it is asked and answers with one file, `/srv/a.txt`.
#[cfg(test)]
pub(crate) fn recording_answer() -> (Box<Answer>, Arc<Mutex<Vec<Request>>>) {
    let asked = Arc::new(Mutex::new(Vec::new()));
    let seen = Arc::clone(&asked);
    let answer: Box<Answer> = Box::new(move |request| {
        seen.lock().unwrap().push(request);
        let row = everywhere_core::proto::Row {
            path: b"/srv/a.txt".to_vec(),
            size: 7,
            mtime: (1_551_521_720 + 11_644_473_600) * 10_000_000,
            created: 3,
            accessed: 0,
            changed: 0,
            recent: 0,
            attrs: 32,
            props: None,
            flags: 0,
        };
        Response::Results { total: 1, version: 0, selection: Vec::new(), rows: vec![row] }
    });
    (answer, asked)
}

const MAX_HEADER: usize = 8192;
/// Rows on one page in a browser (32 unless asked for more).
const MAX_PAGE_ROWS: u64 = 1000;
/// Rows in one JSON answer. Everything sends every result unless `count` says fewer; a client that asks
/// for more than this gets this many and pages on with `offset`, as `totalResults` tells it to.
const MAX_JSON_ROWS: u64 = 100_000;

/// What the config file says about the page.
#[derive(Debug, PartialEq, Eq)]
pub(crate) struct HttpConfig {
    pub bind: IpAddr,
    pub port: u16,
    pub user: String,
    pub password_sha256: [u8; 32],
    /// No authentication: Everything's page with both user name and password empty. Windows only, where
    /// the page is the user's own window's; on Linux it answers as an account, which must be named.
    pub open: bool,
    /// `http-log` (and `http-log-max-size`): a line per request.
    pub log: Option<crate::serverlog::LogSettings>,
    /// `http-home`: a folder of the user's own web files, served beside the search page; `http-default-page`, the
    /// one of them shown for `/` without a search.
    pub home: Option<std::path::PathBuf>,
    pub default_page: Option<String>,
    /// `http-allow-file-download = yes` (Everything's `http_server_allow_file_download`): a result's name links to
    /// the file, which is sent. Only where a backend runs as the user (`download::OFFERED`).
    pub download: bool,
    /// `http-dates`.
    pub dates: DateOrder,
}

impl HttpConfig {
    /// The `http-` lines of the config file, or `None` when there is no `http-port` or `http-enabled = no` (the page
    /// is off).
    pub fn parse(text: &str) -> Result<Option<Self>, String> {
        let (mut port, mut bind, mut user, mut hash) = (None, None, None, None);
        let (mut enabled, mut log, mut log_max, mut home, mut default_page) = (true, None, None, None, None);
        let mut download = false;
        let mut dates = DateOrder::System;
        for (n, line) in text.lines().enumerate() {
            let line = everywhere_core::without_comment(line);
            let Some((key, value)) = line.split_once('=') else { continue };
            let (key, value) = (key.trim(), value.trim());
            let at = |what: String| format!("line {}: {what}", n + 1);
            match key {
                "http-port" => {
                    port = Some(
                        value
                            .parse::<u16>()
                            .ok()
                            .filter(|&p| p != 0)
                            .ok_or_else(|| at(format!("`{value}` is not a port")))?,
                    )
                }
                "http-bind" => {
                    bind = Some(
                        value.parse::<IpAddr>().map_err(|_| at(format!("`{value}` is not an address")))?,
                    )
                }
                "http-user" if !value.is_empty() => user = Some(value.to_owned()),
                "http-enabled" => {
                    enabled = match value.to_ascii_lowercase().as_str() {
                        "yes" | "true" | "1" | "on" => true,
                        "no" | "false" | "0" | "off" => false,
                        other => return Err(at(format!("`{other}` is not yes or no"))),
                    }
                }
                "http-allow-file-download" => {
                    download = match value.to_ascii_lowercase().as_str() {
                        "yes" | "true" | "1" | "on" => true,
                        "no" | "false" | "0" | "off" => false,
                        other => return Err(at(format!("`{other}` is not yes or no"))),
                    };
                    if download && !crate::download::OFFERED {
                        return Err(at(crate::download::NOT_OFFERED.into()));
                    }
                }
                "http-dates" => dates = DateOrder::parse(value).map_err(at)?,
                "http-log" if !value.is_empty() => log = Some((n, value.to_owned())),
                "http-log-max-size" => log_max = Some(value.to_owned()),
                "http-home" if !value.is_empty() => {
                    let folder = std::path::PathBuf::from(value);
                    if !folder.is_absolute() {
                        return Err(at(format!("`{value}` is not a full folder path")));
                    }
                    home = Some(folder);
                }
                "http-default-page" if !value.is_empty() => {
                    if value.contains(['/', '\\']) || value.contains("..") {
                        return Err(at(format!("`{value}` is not a file name")));
                    }
                    default_page = Some(value.to_owned());
                }
                "http-password-sha256" => {
                    let bytes: Option<Vec<u8>> = (value.len() == 64 && value.is_ascii())
                        .then(|| {
                            (0..64)
                                .step_by(2)
                                .map(|i| u8::from_str_radix(&value[i..i + 2], 16).ok())
                                .collect()
                        })
                        .flatten();
                    let bytes =
                        bytes.ok_or_else(|| at("http-password-sha256 is 64 hexadecimal digits".into()))?;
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
        let bind = bind.unwrap_or(IpAddr::from([127, 0, 0, 1]));
        // As Everything: neither a user nor a password means no authentication.
        if cfg!(windows) && user.is_none() && hash.is_none() {
            return Ok(Some(Self {
                bind,
                port,
                user: String::new(),
                password_sha256: [0; 32],
                open: true,
                log,
                home,
                default_page,
                download,
                dates,
            }));
        }
        let user =
            user.ok_or("http-port needs http-user: the account whose view of the files the page shows")?;
        let password_sha256 =
            hash.ok_or("http-port needs http-password-sha256: the SHA-256 of the password, in hex")?;
        Ok(Some(Self {
            bind,
            port,
            user,
            password_sha256,
            open: false,
            log,
            home,
            default_page,
            download,
            dates,
        }))
    }
}

/// Equal without stopping at the first difference.
pub(crate) fn same(a: &[u8], b: &[u8]) -> bool {
    a.len() == b.len() && a.iter().zip(b).fold(0u8, |acc, (x, y)| acc | (x ^ y)) == 0
}

fn base64_decode(s: &str) -> Option<Vec<u8>> {
    let mut out = Vec::new();
    let (mut acc, mut bits) = (0u32, 0u32);
    for c in s.trim_end_matches('=').bytes() {
        let v = match c {
            b'A'..=b'Z' => c - b'A',
            b'a'..=b'z' => c - b'a' + 26,
            b'0'..=b'9' => c - b'0' + 52,
            b'+' => 62,
            b'/' => 63,
            _ => return None,
        };
        acc = (acc << 6) | u32::from(v);
        bits += 6;
        if bits >= 8 {
            bits -= 8;
            out.push((acc >> bits) as u8);
            acc &= (1 << bits) - 1;
        }
    }
    Some(out)
}

fn percent_decode(s: &str) -> String {
    let b = s.as_bytes();
    let mut out = Vec::with_capacity(b.len());
    let mut i = 0;
    while i < b.len() {
        match b[i] {
            b'+' => out.push(b' '),
            b'%' if b.get(i + 1..i + 3).is_some_and(|h| h.iter().all(u8::is_ascii_hexdigit)) => {
                out.push(
                    u8::from_str_radix(std::str::from_utf8(&b[i + 1..i + 3]).unwrap_or("0"), 16).unwrap_or(0),
                );
                i += 2;
            }
            c => out.push(c),
        }
        i += 1;
    }
    String::from_utf8_lossy(&out).into_owned()
}

fn params(query: &str) -> Vec<(String, String)> {
    query
        .split('&')
        .filter(|p| !p.is_empty())
        .map(|p| {
            let (k, v) = p.split_once('=').unwrap_or((p, ""));
            (percent_decode(k), percent_decode(v))
        })
        .collect()
}

fn html_escape(s: &str) -> String {
    let mut out = String::with_capacity(s.len());
    for c in s.chars() {
        match c {
            '&' => out.push_str("&amp;"),
            '<' => out.push_str("&lt;"),
            '>' => out.push_str("&gt;"),
            '"' => out.push_str("&quot;"),
            '\'' => out.push_str("&#39;"),
            c => out.push(c),
        }
    }
    out
}

fn json_string(s: &str) -> String {
    let mut out = String::from("\"");
    for c in s.chars() {
        match c {
            '"' => out.push_str("\\\""),
            '\\' => out.push_str("\\\\"),
            '\n' => out.push_str("\\n"),
            '\r' => out.push_str("\\r"),
            '\t' => out.push_str("\\t"),
            c if (c as u32) < 0x20 => out.push_str(&format!("\\u{:04x}", c as u32)),
            c => out.push(c),
        }
    }
    out.push('"');
    out
}

/// A Windows FILETIME as `2026-11-14 02:30:00`, in this computer's time zone as searches read dates; empty when it is 0.
fn filetime_text(ft: i64, offset: impl Fn(i64) -> i32) -> String {
    if ft <= 0 {
        return String::new();
    }
    let secs = ft / 10_000_000 - 11_644_473_600;
    let secs = secs + i64::from(offset(secs));
    let (days, rest) = (secs.div_euclid(86_400), secs.rem_euclid(86_400));
    // Civil date from days since 1970.
    let z = days + 719_468;
    let era = z.div_euclid(146_097);
    let doe = z.rem_euclid(146_097);
    let yoe = (doe - doe / 1460 + doe / 36_524 - doe / 146_096) / 365;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let d = doy - (153 * mp + 2) / 5 + 1;
    let m = if mp < 10 { mp + 3 } else { mp - 9 };
    let y = yoe + era * 400 + i64::from(m <= 2);
    format!("{y:04}-{m:02}-{d:02} {:02}:{:02}:{:02}", rest / 3600, rest % 3600 / 60, rest % 60)
}

struct Reply {
    status: &'static str,
    content_type: &'static str,
    extra: Vec<String>,
    body: Vec<u8>,
    /// A file of the home folder: the user's own page, which may load its own scripts and styles.
    own_page: bool,
}

impl Reply {
    fn text(status: &'static str, body: &str) -> Self {
        Self {
            status,
            content_type: "text/plain; charset=utf-8",
            extra: Vec::new(),
            body: body.as_bytes().to_vec(),
            own_page: false,
        }
    }

    fn write(&self, out: &mut impl Write) -> io::Result<()> {
        write!(
            out,
            "HTTP/1.1 {}\r\nContent-Type: {}\r\nContent-Length: {}\r\nConnection: close\r\n",
            self.status,
            self.content_type,
            self.body.len()
        )?;
        // Nothing here may run script or load anything from elsewhere; names are escaped as well. A page of the
        // home folder may use the folder's own files.
        let policy = if self.own_page {
            "default-src 'self'; style-src 'self' 'unsafe-inline'"
        } else {
            "default-src 'none'; style-src 'unsafe-inline'; form-action 'self'"
        };
        write!(
            out,
            "X-Content-Type-Options: nosniff\r\nCache-Control: no-store\r\nContent-Security-Policy: {policy}\r\n"
        )?;
        for line in &self.extra {
            write!(out, "{line}\r\n")?;
        }
        write!(out, "\r\n")?;
        out.write_all(&self.body)?;
        out.flush()
    }
}

/// The page or the JSON for one request, once it has been authenticated.
fn search_reply(answer: &mut Answer, query: &str, download: bool) -> Reply {
    let p = params(query);
    let get = |names: &[&str]| p.iter().find(|(k, _)| names.contains(&k.as_str())).map(|(_, v)| v.as_str());
    // Everything's one-letter forms work too (`j`, `i`, `w`, `p`, `r`); any nonzero number is on.
    let on = |names: &[&str]| get(names).is_some_and(|v| v.trim().parse::<i64>().is_ok_and(|n| n != 0));
    let json = on(&["json", "j"]);
    let text = get(&["search", "s", "q"]).unwrap_or("").to_owned();
    let count = get(&["count", "c"])
        .and_then(|v| v.parse::<u64>().ok())
        .unwrap_or(if json { u64::MAX } else { 32 })
        .min(if json { MAX_JSON_ROWS } else { MAX_PAGE_ROWS });
    let offset = get(&["offset", "o"]).and_then(|v| v.parse::<u32>().ok()).unwrap_or(0);
    let sort = get(&["sort"]).and_then(|n| SortKey::from_name(&n.replace('_', "-"))).unwrap_or(SortKey::Name);
    let ascending = get(&["ascending"]).is_none_or(|v| v.trim().parse::<i64>().is_ok_and(|n| n != 0));
    let (path_column, size_column, date_column) =
        (on(&["path_column"]), on(&["size_column"]), on(&["date_modified_column"]));
    let mut flags = FRESH;
    for (names, bit) in [
        (&["case", "i"][..], MATCH_CASE),
        (&["wholeword", "w"], WHOLE_WORD),
        (&["path", "p"], MATCH_PATH),
        (&["regex", "r"], REGEX),
    ] {
        if on(names) {
            flags |= bit;
        }
    }
    if !ascending {
        flags |= DESCENDING;
    }
    let mut match_options = 0;
    for (names, bit) in [
        (&["diacritics", "m"][..], OPT_DIACRITICS),
        (&["prefix"], OPT_PREFIX),
        (&["suffix"], OPT_SUFFIX),
        (&["ignore_punctuation"], OPT_IGNORE_PUNCTUATION),
        (&["ignore_whitespace"], OPT_IGNORE_WHITESPACE),
    ] {
        if on(names) {
            match_options |= bit;
        }
    }
    // A backend sends at most `proto::MAX_ROWS` at a time: the rest come a page at a time from the same list.
    let mut rows = Vec::new();
    let mut total;
    // The index can be replaced in between, and then the next page is of another list: all of it is asked for again.
    let (mut list, mut tries) = (None, 0);
    loop {
        let at = u64::from(offset) + rows.len() as u64;
        let request = Request::Search {
            query: text.clone(),
            flags: if rows.is_empty() { flags } else { flags & !FRESH },
            sort: sort.code(),
            utc_offset: 0,
            offset: u32::try_from(at).unwrap_or(u32::MAX),
            limit: (count - rows.len() as u64).min(u64::from(everywhere_core::proto::MAX_ROWS)) as u32,
            match_options,
        };
        match answer(request) {
            Response::Results { total: all, version, rows: page, .. } => {
                if *list.get_or_insert(version) != version {
                    tries += 1;
                    if tries == 3 {
                        return Reply::text(
                            "503 Service Unavailable",
                            "the results changed while they were read",
                        );
                    }
                    (list, rows) = (None, Vec::new());
                    continue;
                }
                total = all;
                let got = page.len();
                rows.extend(page);
                if got == 0 || rows.len() as u64 >= count || at + got as u64 >= total {
                    break;
                }
            }
            Response::Error(message) => return Reply::text("400 Bad Request", &message),
            _ => return Reply::text("500 Internal Server Error", "unexpected answer"),
        }
    }
    if json {
        let items: Vec<String> = rows
            .iter()
            .map(|r| {
                let (folder, name) = folder_and_name(&r.path);
                let kind = if r.flags & everywhere_core::FLAG_DIR != 0 { "folder" } else { "file" };
                // Name and type always; the other columns when asked for, as Everything does.
                let mut fields =
                    vec![format!("\"type\":\"{kind}\""), format!("\"name\":{}", json_string(&name))];
                if path_column {
                    fields.push(format!("\"path\":{}", json_string(&folder)));
                }
                // Numbers as Everything sends them: in quotes, the date as a FILETIME.
                if size_column {
                    fields.push(format!("\"size\":\"{}\"", r.size));
                }
                if date_column {
                    fields.push(format!("\"date_modified\":\"{}\"", r.mtime));
                }
                format!("{{{}}}", fields.join(","))
            })
            .collect();
        let body = format!("{{\"totalResults\":{total},\"results\":[{}]}}", items.join(","));
        return Reply {
            status: "200 OK",
            content_type: "application/json; charset=utf-8",
            extra: Vec::new(),
            body: body.into_bytes(),
            own_page: false,
        };
    }
    let mut page = String::from(
        "<!doctype html><html><head><meta charset=\"utf-8\"><title>Everywhere</title><style>body{font-family:sans-serif;margin:1em}table{border-collapse:collapse}td,th{padding:2px 10px;text-align:left}td.n{text-align:right}</style></head><body>",
    );
    page.push_str(&format!(
                "<form method=\"get\" action=\"/\"><input name=\"search\" value=\"{}\" size=\"50\" autofocus> <input type=\"submit\" value=\"Search\"></form>",
                html_escape(&text)
            ));
    page.push_str(&format!(
        "<p>{total} objects</p><table><tr><th>Name</th><th>Path</th><th>Size</th><th>Date Modified</th></tr>"
    ));
    for r in &rows {
        let (folder, name) = folder_and_name(&r.path);
        // With downloads on, a file's name links to it (`/C:/folder/name`, as Everything's page does).
        let shown = if download && r.flags & everywhere_core::FLAG_DIR == 0 {
            let path = String::from_utf8_lossy(&r.path).replace('\\', "/");
            format!("<a href=\"/{}\">{}</a>", html_escape(&percent_encode_path(&path)), html_escape(&name))
        } else {
            html_escape(&name)
        };
        page.push_str(&format!(
            "<tr><td>{}</td><td>{}</td><td class=\"n\">{}</td><td>{}</td></tr>",
            shown,
            html_escape(&folder),
            r.size,
            html_escape(&filetime_text(r.mtime, everywhere_sys::local_utc_offset))
        ));
    }
    page.push_str("</table>");
    let (next, previous) = (u64::from(offset) + count, u64::from(offset).saturating_sub(count));
    let link = |label: &str, at: u64| {
        format!(
            " <a href=\"/?search={}&amp;offset={at}&amp;count={count}\">{label}</a>",
            html_escape(
                &text
                    .bytes()
                    .map(|b| if b.is_ascii_alphanumeric() {
                        (b as char).to_string()
                    } else {
                        format!("%{b:02X}")
                    })
                    .collect::<String>()
            )
        )
    };
    if offset > 0 {
        page.push_str(&link("&laquo; previous", previous));
    }
    if next < total {
        page.push_str(&link("next &raquo;", next));
    }
    page.push_str("</body></html>");
    Reply {
        status: "200 OK",
        content_type: "text/html; charset=utf-8",
        extra: Vec::new(),
        body: page.into_bytes(),
        own_page: false,
    }
}

/// What a request line and headers amount to: the target, and the `Authorization` value.
fn parse_request(head: &str) -> Result<(String, Option<String>), &'static str> {
    let mut lines = head.split("\r\n");
    let first = lines.next().ok_or("empty request")?;
    let mut parts = first.split(' ');
    let (method, target, version) = (parts.next(), parts.next(), parts.next());
    if parts.next().is_some() || !version.is_some_and(|v| v.starts_with("HTTP/1.")) {
        return Err("bad request line");
    }
    if method != Some("GET") {
        return Err("only GET");
    }
    let target = target.filter(|t| t.starts_with('/')).ok_or("bad target")?;
    let auth = lines
        .filter_map(|l| l.split_once(':'))
        .find(|(k, _)| k.eq_ignore_ascii_case("authorization"))
        .map(|(_, v)| v.trim().to_owned());
    Ok((target.to_owned(), auth))
}

pub(crate) fn authorized(cfg: &HttpConfig, header: Option<&str>) -> bool {
    if cfg.open {
        return true;
    }
    let Some(encoded) = header.and_then(|h| h.strip_prefix("Basic ")) else { return false };
    let Some(decoded) = base64_decode(encoded.trim()) else { return false };
    let Some(at) = decoded.iter().position(|&b| b == b':') else { return false };
    let (user, password) = (&decoded[..at], &decoded[at + 1..]);
    let hash = Sha256::digest(password);
    // Both are compared, so a wrong user name takes as long as a wrong password.
    let user_ok = same(user, cfg.user.as_bytes());
    let password_ok = same(&hash, &cfg.password_sha256);
    user_ok & password_ok
}

/// The content type of a home folder file, by its extension.
fn content_type(name: &str) -> &'static str {
    let ext = name.rsplit_once('.').map_or("", |(_, e)| e).to_ascii_lowercase();
    match ext.as_str() {
        "html" | "htm" => "text/html; charset=utf-8",
        "css" => "text/css; charset=utf-8",
        "js" => "text/javascript; charset=utf-8",
        "json" => "application/json",
        "txt" => "text/plain; charset=utf-8",
        "png" => "image/png",
        "jpg" | "jpeg" => "image/jpeg",
        "gif" => "image/gif",
        "svg" => "image/svg+xml",
        "ico" => "image/x-icon",
        "webp" => "image/webp",
        "woff2" => "font/woff2",
        _ => "application/octet-stream",
    }
}

/// A path for a URL: every byte but letters, digits, `/`, `:`, `-`, `.`, `_` and `~` as `%XX`.
fn percent_encode_path(path: &str) -> String {
    let mut out = String::new();
    for b in path.trim_start_matches('/').bytes() {
        if b.is_ascii_alphanumeric() || b"/:-._~".contains(&b) {
            out.push(b as char);
        } else {
            out.push_str(&format!("%{b:02X}"));
        }
    }
    out
}

/// Sends a file of the index (`download::indexed_file`), as a download.
fn send_file(out: &mut impl Write, file: &std::path::Path) -> io::Result<()> {
    let mut source = std::fs::File::open(file)?;
    let len = source.metadata()?.len();
    let name: String = file
        .file_name()
        .map(|n| n.to_string_lossy().into_owned())
        .unwrap_or_default()
        .chars()
        .map(|c| if c.is_ascii_graphic() && c != '"' && c != '\\' || c == ' ' { c } else { '_' })
        .collect();
    write!(
        out,
        "HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\nContent-Length: {len}\r\nConnection: close\r\nX-Content-Type-Options: nosniff\r\nCache-Control: no-store\r\nContent-Security-Policy: default-src 'none'\r\nContent-Disposition: attachment; filename=\"{name}\"\r\n\r\n"
    )?;
    io::copy(&mut (&mut source).take(len), out)?;
    out.flush()
}

/// The largest home folder file sent.
const MAX_HOME_FILE: u64 = 16 << 20;

/// A file of the home folder that `path` (the URL's, decoded) names: inside the folder, a file, not too large. Only
/// files the user put there are sent; nothing of the index is.
fn home_file(home: &std::path::Path, path: &str) -> Option<(Vec<u8>, &'static str)> {
    let relative = path.trim_start_matches('/');
    if relative.is_empty()
        || relative.split(['/', '\\']).any(|part| part.is_empty() || part == "." || part == "..")
        || relative.contains(':')
    {
        return None;
    }
    let root = home.canonicalize().ok()?;
    let file = root.join(relative).canonicalize().ok()?;
    let meta = std::fs::metadata(&file).ok()?;
    if !file.starts_with(&root) || !meta.is_file() || meta.len() > MAX_HOME_FILE {
        return None;
    }
    Some((std::fs::read(&file).ok()?, content_type(relative)))
}

fn handle(
    answer: &mut Answer,
    stream: TcpStream,
    cfg: &HttpConfig,
    log: Option<&crate::serverlog::ServerLog>,
) -> io::Result<()> {
    let peer = stream.peer_addr().map_or_else(|_| "-".to_owned(), |a| a.ip().to_string());
    let timed = crate::clients::Timed::new(stream, Duration::from_secs(10));
    converse(answer, &mut &timed, &peer, cfg, log)
}

/// One request and its reply, over anything that can be read and written (the fuzz target `http` has no socket).
pub(crate) fn converse(
    answer: &mut Answer,
    mut stream: &mut (impl Read + Write),
    peer: &str,
    cfg: &HttpConfig,
    log: Option<&crate::serverlog::ServerLog>,
) -> io::Result<()> {
    let mut head = Vec::new();
    let mut buf = [0u8; 1024];
    while !head.windows(4).any(|w| w == b"\r\n\r\n") {
        if head.len() > MAX_HEADER {
            return Reply::text("431 Request Header Fields Too Large", "too large").write(&mut stream);
        }
        let n = stream.read(&mut buf)?;
        if n == 0 {
            return Ok(());
        }
        head.extend_from_slice(&buf[..n]);
    }
    let head = String::from_utf8_lossy(&head).into_owned();
    let (target, auth) = match parse_request(&head) {
        Ok(r) => r,
        Err(why) => return Reply::text("400 Bad Request", why).write(&mut stream),
    };
    if !authorized(cfg, auth.as_deref()) {
        // A guess costs the guesser time.
        std::thread::sleep(Duration::from_millis(500));
        let mut reply = Reply::text("401 Unauthorized", "authentication needed");
        reply.extra.push("WWW-Authenticate: Basic realm=\"Everywhere\", charset=\"UTF-8\"".into());
        return reply.write(&mut stream);
    }
    let (path, query) = target.split_once('?').unwrap_or((target.as_str(), ""));
    // The home folder's files, and its default page for `/` without a search.
    let wanted = match (&cfg.default_page, path, query) {
        (Some(page), "/", "") => Some(format!("/{page}")),
        (_, "/", _) => None,
        _ => Some(percent_decode(path)),
    };
    // A file of the index, when downloads are on (`/C:/folder/name`).
    if cfg.download
        && let Some(file) = wanted.as_deref().and_then(|path| crate::download::indexed_file(answer, path))
    {
        let sent = send_file(&mut stream, &file);
        if let Some(log) = log {
            log.write(&format!("{peer} GET {} {}", target, if sent.is_ok() { "200 OK" } else { "500" }));
        }
        return sent;
    }
    let reply = match (wanted, &cfg.home) {
        (None, _) => search_reply(answer, query, cfg.download),
        (Some(file), Some(home)) => match home_file(home, &file) {
            Some((body, content_type)) => {
                Reply { status: "200 OK", content_type, extra: Vec::new(), body, own_page: true }
            }
            None => Reply::text("404 Not Found", "not found"),
        },
        (Some(_), None) => Reply::text("404 Not Found", "not found"),
    };
    if let Some(log) = log {
        log.write(&format!("{peer} GET {} {}", target, reply.status));
    }
    reply.write(&mut stream)
}

/// Answers on `listener` until the process ends, as many at once as `clients` has places for.
pub(crate) fn serve(sessions: Arc<Sessions>, listener: TcpListener, cfg: HttpConfig) {
    let sessions = with_dates(sessions, cfg.dates);
    let log = cfg.log.clone().map(crate::serverlog::ServerLog::new);
    let busy = b"HTTP/1.1 503 Service Unavailable\r\nContent-Type: text/plain; charset=utf-8\r\nContent-Length: 4\r\nConnection: close\r\n\r\nbusy";
    crate::clients::serve("everywhere-http", listener, busy, move |stream| {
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
        let error = HttpConfig::parse("http-port = 8080\nhttp-allow-file-download = yes\n").unwrap_err();
        assert!(error.contains("line 2") && error.contains(crate::download::NOT_OFFERED), "{error}");
    }

    #[test]
    fn the_config_turns_the_page_on_only_when_it_is_complete() {
        assert_eq!(HttpConfig::parse("seconds = 3\n").unwrap(), None);
        let hash = "5e884898da28047151d0e56f8dc6292773603d0d6aabbdd62a11ef721d1542d8"; // SHA-256 of "password"
        let c = HttpConfig::parse(&format!(
            "http-port = 8080\nhttp-user = ann # me\nhttp-password-sha256 = {hash}\n"
        ))
        .unwrap()
        .unwrap();
        assert_eq!((c.port, c.bind, c.user.as_str()), (8080, IpAddr::from([127, 0, 0, 1]), "ann"));
        let c = HttpConfig::parse(&format!(
            "http-port=80\nhttp-bind = 0.0.0.0\nhttp-user=a\nhttp-password-sha256={hash}"
        ))
        .unwrap()
        .unwrap();
        assert_eq!(c.bind, IpAddr::from([0, 0, 0, 0]));
        for bad in [
            "http-port = 8080\nhttp-user = a\n",
            "http-port = 8080\nhttp-password-sha256 = 00\nhttp-user = a",
            "http-port = x",
            "http-port = 0",
            "http-port = 1\nhttp-bind = nope",
        ] {
            assert!(HttpConfig::parse(bad).is_err(), "{bad}");
        }
    }

    /// Options > HTTP Server: off with `http-enabled = no`; a home folder of the user's own pages, with a default
    /// page, from which nothing outside it is sent; and a log of the requests.
    #[test]
    fn the_page_can_be_off_logs_requests_and_serves_its_home_folder() {
        assert_eq!(HttpConfig::parse("http-port = 8080\nhttp-user = a\nhttp-enabled = no").unwrap(), None);
        for bad in [
            "http-port = 1\nhttp-enabled = maybe",
            "http-port = 1\nhttp-default-page = ../x.html",
            "http-port = 1\nhttp-home = rel",
        ] {
            assert!(HttpConfig::parse(bad).is_err(), "{bad}");
        }
        let base = std::env::temp_dir().join(format!("everywhere-http-home-{}", std::process::id()));
        let home = base.join("home");
        std::fs::create_dir_all(home.join("sub")).unwrap();
        std::fs::write(home.join("index.html"), "<p>mine</p>").unwrap();
        std::fs::write(home.join("sub").join("a.css"), "p{}").unwrap();
        std::fs::write(base.join("secret.txt"), "secret").unwrap();
        let log = base.join("logs").join("http.log");
        let hash: [u8; 32] = Sha256::digest(b"password").into();
        let hex: String = hash.iter().map(|b| format!("{b:02x}")).collect();
        let text = format!(
            "http-port = 1\nhttp-user = ann\nhttp-password-sha256 = {hex}\nhttp-home = {}\nhttp-default-page = index.html\nhttp-log = {}\nhttp-log-max-size = 64\n",
            home.display(),
            log.display()
        );
        let cfg = HttpConfig::parse(&text).unwrap().unwrap();
        assert_eq!(cfg.log.as_ref().map(|l| l.max_bytes), Some(64 << 10));
        let listener = TcpListener::bind(("127.0.0.1", 0)).unwrap();
        let port = listener.local_addr().unwrap().port();
        let sessions: Arc<Sessions> = Arc::new(|| recording_answer().0);
        serve(sessions, listener, cfg);
        let fetch = |path: &str| {
            let mut s = TcpStream::connect(("127.0.0.1", port)).unwrap();
            write!(s, "GET {path} HTTP/1.1\r\nHost: x\r\nAuthorization: Basic YW5uOnBhc3N3b3Jk\r\n\r\n")
                .unwrap();
            let mut out = String::new();
            s.read_to_string(&mut out).unwrap();
            out
        };
        let front = fetch("/");
        assert!(
            front.starts_with("HTTP/1.1 200")
                && front.contains("text/html")
                && front.ends_with("<p>mine</p>"),
            "{front}"
        );
        assert!(fetch("/sub/a.css").contains("text/css"));
        for outside in [
            "/../secret.txt",
            "/%2e%2e/secret.txt",
            "/sub/../../secret.txt",
            "/C:/Windows/win.ini",
            "/nothere.html",
        ] {
            assert!(fetch(outside).starts_with("HTTP/1.1 404"), "{outside}");
        }
        assert!(fetch("/?search=abc").contains("a.txt"), "a search is still the search page");
        let written = std::fs::read_to_string(&log).unwrap();
        assert!(
            written.contains("127.0.0.1 GET / 200 OK") && written.contains("GET /nothere.html 404 Not Found"),
            "{written}"
        );
        let _ = std::fs::remove_dir_all(base);
    }

    #[test]
    fn a_servers_searches_get_a_date_order_and_the_time_zone() {
        let hash = "00".repeat(32);
        let dates = |line: &str| {
            HttpConfig::parse(&format!(
                "http-port = 1\nhttp-user = a\nhttp-password-sha256 = {hash}\n{line}\n"
            ))
            .map(|c| c.unwrap().dates)
        };
        assert_eq!(dates("").unwrap(), DateOrder::System);
        assert_eq!(dates("http-dates = Day-First").unwrap(), DateOrder::DayFirst);
        assert_eq!(dates("http-dates = month-first").unwrap(), DateOrder::MonthFirst);
        assert!(dates("http-dates = dmy").is_err());

        let asked = Arc::new(Mutex::new(Vec::new()));
        for (order, first) in [(DateOrder::DayFirst, true), (DateOrder::MonthFirst, false)] {
            let seen = Arc::clone(&asked);
            let sessions: Arc<Sessions> = Arc::new(move || {
                let seen = Arc::clone(&seen);
                Box::new(move |request| {
                    seen.lock().unwrap().push(request);
                    Response::Done
                })
            });
            let mut answer = with_dates(sessions, order)();
            answer(Request::Search {
                query: "dm:today".into(),
                flags: 0,
                sort: 0,
                utc_offset: 1,
                offset: 0,
                limit: 1,
                match_options: 0,
            });
            let asked = std::mem::take(&mut *asked.lock().unwrap());
            assert!(
                matches!(asked[0], Request::Dates { day_first, week_start } if day_first == first && week_start < 7)
            );
            // No time zone is one second off: the offset is this computer's, whatever the server sent.
            assert!(matches!(asked[1], Request::Search { utc_offset, .. } if utc_offset % 60 == 0));
            assert_eq!(asked.len(), 2);
        }
    }

    /// A long answer is of one list, also when the index is replaced between two of its pages (#351).
    #[test]
    fn an_answer_does_not_mix_two_lists() {
        // The version of each page, and the first entry of the answer with its number, or none.
        for (versions, wanted) in
            [(vec![1, 1], Some("1-0")), (vec![1, 2, 2, 2], Some("2-0")), (vec![1, 2, 3, 4, 5, 6], None)]
        {
            let mut next = versions.into_iter();
            let mut answer = move |request| {
                let Request::Search { offset, flags, .. } = request else { panic!("a search") };
                assert_eq!(flags & FRESH != 0, offset == 0);
                let version = next.next().unwrap();
                let rows = (offset..offset + 2)
                    .map(|n| everywhere_core::proto::Row {
                        path: format!("/{version}-{n}").into_bytes(),
                        size: 0,
                        mtime: 0,
                        created: 0,
                        accessed: 0,
                        changed: 0,
                        recent: 0,
                        attrs: 0,
                        flags: 0,
                        props: None,
                    })
                    .collect();
                Response::Results { total: 4, version, selection: Vec::new(), rows }
            };
            let reply = search_reply(&mut answer, "j=1", false);
            let body = String::from_utf8(reply.body).unwrap();
            match wanted {
                Some(first) => {
                    let list = &first[..2];
                    assert_eq!((reply.status, body.matches(list).count()), ("200 OK", 4), "{body}");
                    assert!(body.contains(first));
                    assert_eq!(body.matches("\"name\"").count(), 4);
                }
                None => assert!(reply.status.starts_with("503")),
            }
        }
    }

    #[test]
    fn requests_are_read_strictly_and_authentication_checks_both_parts() {
        assert_eq!(
            parse_request("GET /?search=a HTTP/1.1\r\nHost: x\r\nAuthorization: Basic QQ==\r\n\r\n").unwrap(),
            ("/?search=a".to_owned(), Some("Basic QQ==".to_owned()))
        );
        for bad in [
            "POST / HTTP/1.1\r\n\r\n",
            "GET / HTTP/2.0\r\n\r\n",
            "GET x HTTP/1.1\r\n\r\n",
            "GET / HTTP/1.1 extra\r\n\r\n",
            "\r\n",
        ] {
            assert!(parse_request(bad).is_err(), "{bad:?}");
        }
        let hash: [u8; 32] = Sha256::digest(b"password").into();
        let cfg = HttpConfig {
            bind: IpAddr::from([127, 0, 0, 1]),
            port: 1,
            user: "ann".into(),
            password_sha256: hash,
            open: false,
            log: None,
            home: None,
            default_page: None,
            download: false,
            dates: DateOrder::System,
        };
        // ann:password, ann:wrong, bob:password, no colon, not base64, not Basic.
        assert!(authorized(&cfg, Some("Basic YW5uOnBhc3N3b3Jk")));
        assert!(!authorized(&cfg, Some("Basic YW5uOndyb25n")));
        assert!(!authorized(&cfg, Some("Basic Ym9iOnBhc3N3b3Jk")));
        assert!(!authorized(&cfg, Some("Basic YW5u")));
        assert!(!authorized(&cfg, Some("Basic ***")));
        assert!(!authorized(&cfg, Some("Bearer abc")));
        assert!(!authorized(&cfg, None));
        // On Windows, as Everything: no user and no password, no authentication; one without the other is refused.
        assert!(HttpConfig::parse("http-port = 8666\nhttp-user = a\n").is_err());
        #[cfg(not(windows))]
        assert!(HttpConfig::parse("http-port = 8666\n").is_err());
        #[cfg(windows)]
        {
            let open = HttpConfig::parse("http-port = 8666\nhttp-user =\n").unwrap().unwrap();
            assert_eq!((open.open, open.bind), (true, IpAddr::from([127, 0, 0, 1])));
            assert!(authorized(&open, None));
        }
    }

    /// Every parameter of Everything's search URL, in its long and short form, reaches the search.
    #[test]
    fn every_parameter_reaches_the_search() {
        let (mut answer, asked) = recording_answer();
        let mut search = |query: &str| {
            let body = String::from_utf8(search_reply(&mut *answer, query, false).body).unwrap();
            let Some(Request::Search { query, flags, sort, offset, limit, .. }) = asked.lock().unwrap().pop()
            else {
                panic!("no search")
            };
            ((query, flags, sort, offset, limit), body)
        };
        let name = SortKey::Name.code();
        for q in ["search=a+b", "s=a+b", "q=a%20b"] {
            assert_eq!(search(q).0, ("a b".into(), FRESH, name, 0, 32), "{q}");
        }
        for q in ["offset=5&count=7", "o=5&c=7"] {
            assert_eq!(search(q).0, (String::new(), FRESH, name, 5, 7), "{q}");
        }
        for (long, short, bit) in [
            ("case", "i", MATCH_CASE),
            ("wholeword", "w", WHOLE_WORD),
            ("path", "p", MATCH_PATH),
            ("regex", "r", REGEX),
        ] {
            for option in [long, short] {
                assert_eq!(search(&format!("s=x&{option}=1")).0.1, FRESH | bit, "{option}");
                assert_eq!(search(&format!("s=x&{option}=0")).0.1, FRESH, "{option}");
            }
        }
        for (sort, key) in
            [("name", SortKey::Name), ("size", SortKey::Size), ("date_modified", SortKey::Modified)]
        {
            let (q, ..) = search(&format!("s=x&sort={sort}&ascending=0"));
            assert_eq!((q.2, q.1 & DESCENDING), (key.code(), DESCENDING), "{sort}");
            let (q, ..) = search(&format!("s=x&sort={sort}&ascending=1"));
            assert_eq!((q.2, q.1 & DESCENDING), (key.code(), 0), "{sort}");
        }
        // JSON with `json` or `j`: name and type always, the other columns when asked for.
        for j in ["json=1", "j=1"] {
            assert_eq!(
                search(&format!("s=x&{j}")).1,
                r#"{"totalResults":1,"results":[{"type":"file","name":"a.txt"}]}"#
            );
        }
        // Numbers in quotes and the date as a FILETIME, as Everything sends them.
        let folder = json_string(if cfg!(windows) { "\\srv" } else { "/srv" });
        assert_eq!(
            search("s=x&j=1&path_column=1&size_column=1&date_modified_column=1").1,
            format!(
                r#"{{"totalResults":1,"results":[{{"type":"file","name":"a.txt","path":{folder},"size":"7","date_modified":"{}"}}]}}"#,
                (1_551_521_720_i64 + 11_644_473_600) * 10_000_000
            )
        );
        let page = search("s=x").1;
        assert!(page.contains("<p>1 objects</p>") && page.contains("<td>a.txt</td>"), "{page}");
        let date =
            filetime_text((1_551_521_720 + 11_644_473_600) * 10_000_000, everywhere_sys::local_utc_offset);
        assert!(page.contains(&format!("<td>{date}</td>")), "{page}");
        // The matching rules beyond the four flags: diacritics (`m`), prefix, suffix and the two ignore rules.
        for (names, bit) in [
            (&["diacritics", "m"][..], OPT_DIACRITICS),
            (&["prefix"], OPT_PREFIX),
            (&["suffix"], OPT_SUFFIX),
            (&["ignore_punctuation"], OPT_IGNORE_PUNCTUATION),
            (&["ignore_whitespace"], OPT_IGNORE_WHITESPACE),
        ] {
            for option in names {
                for (value, want) in [("1", bit), ("0", 0)] {
                    search_reply(&mut *answer, &format!("s=x&{option}={value}"), false);
                    let Some(Request::Search { match_options, flags, .. }) = asked.lock().unwrap().pop()
                    else {
                        panic!("no search")
                    };
                    assert_eq!((match_options, flags), (want, FRESH), "{option}={value}");
                }
            }
        }
    }

    /// JSON sends every result unless `count` says fewer, as Everything does: the backend's pages are
    /// fetched from one list (only the first search is fresh), and `count=0` gives only the total.
    #[test]
    fn a_long_json_answer_comes_from_one_list_a_page_at_a_time() {
        let asked = std::rc::Rc::new(std::cell::RefCell::new(Vec::new()));
        let log = std::rc::Rc::clone(&asked);
        let mut answer = move |request: Request| {
            let Request::Search { offset, limit, flags, .. } = request else { panic!() };
            log.borrow_mut().push((offset, limit, flags & FRESH));
            let rows = (offset..(offset + limit).min(12_000))
                .map(|i| everywhere_core::proto::Row {
                    path: format!("/f/{i}").into_bytes(),
                    size: 0,
                    mtime: 0,
                    created: 0,
                    accessed: 0,
                    changed: 0,
                    recent: 0,
                    attrs: 0,
                    props: None,
                    flags: 0,
                })
                .collect();
            Response::Results { total: 12_000, version: 0, selection: Vec::new(), rows }
        };
        let body = String::from_utf8(search_reply(&mut answer, "s=f&j=1", false).body).unwrap();
        assert_eq!(*asked.borrow(), [(0, 5000, FRESH), (5000, 5000, 0), (10_000, 5000, 0)]);
        assert_eq!(body.matches("\"type\"").count(), 12_000);
        assert!(body.contains("\"name\":\"0\"") && body.contains("\"name\":\"11999\""));
        asked.borrow_mut().clear();
        let body = String::from_utf8(search_reply(&mut answer, "s=f&j=1&count=0", false).body).unwrap();
        assert_eq!(body, r#"{"totalResults":12000,"results":[]}"#);
        asked.borrow_mut().clear();
        search_reply(&mut answer, "s=f&j=1&offset=11000&count=100000", false);
        assert_eq!(*asked.borrow(), [(11_000, 5000, FRESH)]);
    }

    #[test]
    fn text_is_made_safe_before_it_reaches_a_page() {
        assert_eq!(
            html_escape("<script>alert('x')</script> & \"q\""),
            "&lt;script&gt;alert(&#39;x&#39;)&lt;/script&gt; &amp; &quot;q&quot;"
        );
        assert_eq!(json_string("a\"b\\c\n\u{1}"), "\"a\\\"b\\\\c\\n\\u0001\"");
        assert_eq!(percent_decode("a+b%20c%2Fd%zz%4"), "a b c/d%zz%4");
        assert_eq!(
            params("search=x%26y&count=5&&flag"),
            [("search".into(), "x&y".into()), ("count".into(), "5".into()), ("flag".into(), String::new())]
        );
        // 2019-03-02 10:15:20 UTC.
        let at = (1_551_521_720 + 11_644_473_600) * 10_000_000;
        assert_eq!(filetime_text(at, |_| 0), "2019-03-02 10:15:20");
        assert_eq!(filetime_text(at, |_| 7200), "2019-03-02 12:15:20");
        assert_eq!(filetime_text(0, |_| 0), "");
    }
}
