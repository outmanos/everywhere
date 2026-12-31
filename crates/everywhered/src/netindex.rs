//! Options > Indexes > Network Indexes: another computer's index, read over ETP (from Everywhere's or Everything's
//! ETP server) and put in this one beside the drives, as Everything puts another Everything's index. The whole list
//! is asked for, 5,000 entries at a time, and kept as the entries of a file list; it is read again at each scan.

use std::collections::HashMap;
use std::io::{self, BufRead, BufReader, Write};
use std::net::{TcpStream, ToSocketAddrs};
use std::time::Duration;

use everywhere_core::Index;
use everywhere_core::filelist;

/// The most entries taken from one server: beyond it the rest is left out and said on the error output.
const MAX_ENTRIES: u64 = 2_000_000;
const PAGE: u64 = 5000;
/// Each page begins so many entries before the end of the one before: ETP has no number for the list, and what is added or
/// removed on the server between two pages moves the rest. The next page is taken from where they fit together.
const OVERLAP: usize = 500;
/// So often it is read from the beginning when two pages do not fit together.
const TRIES: u32 = 3;

/// One network index: `network-index = HOST[:PORT] [| user NAME] [| password TEXT] [| only C:\A;C:\B]
/// [| map C:\=\\server\c\] [| refresh MINUTES]`.
#[derive(Debug, Clone, PartialEq, Eq)]
pub(crate) struct NetworkIndex {
    pub host: String,
    pub port: u16,
    pub user: String,
    pub password: String,
    /// The server's folders to take (all of them when empty).
    pub only: Vec<String>,
    /// The server's path starts, and what they are here (a share, a mapped drive).
    pub map: Vec<(String, String)>,
    /// Read again every so many minutes (0: at each scan only).
    pub refresh_minutes: u32,
}

impl NetworkIndex {
    pub fn parse(value: &str) -> Result<Self, String> {
        let mut parts = value.split('|').map(str::trim);
        let server = parts.next().unwrap_or("");
        let (host, port) = match server.rsplit_once(':') {
            Some((h, p)) if !h.contains(':') => (
                h.to_owned(),
                p.parse::<u16>().ok().filter(|&p| p != 0).ok_or_else(|| format!("`{p}` is not a port"))?,
            ),
            _ => (server.to_owned(), 21),
        };
        if host.is_empty() || host.contains(char::is_whitespace) {
            return Err(format!("`{server}` is not a server"));
        }
        let mut out = Self {
            host,
            port,
            user: String::new(),
            password: String::new(),
            only: Vec::new(),
            map: Vec::new(),
            refresh_minutes: 0,
        };
        for part in parts {
            let (key, rest) = part.split_once(' ').map_or((part, ""), |(k, r)| (k, r.trim()));
            match key {
                "user" => out.user = rest.to_owned(),
                "password" => out.password = rest.to_owned(),
                "only" => {
                    out.only =
                        rest.split(';').map(str::trim).filter(|s| !s.is_empty()).map(str::to_owned).collect()
                }
                "map" => {
                    for pair in rest.split(';').map(str::trim).filter(|s| !s.is_empty()) {
                        let (from, to) =
                            pair.split_once('=').ok_or_else(|| format!("`{pair}` is not FROM=TO"))?;
                        out.map.push((from.trim().to_owned(), to.trim().to_owned()));
                    }
                }
                "refresh" => {
                    out.refresh_minutes = rest
                        .parse::<u32>()
                        .ok()
                        .filter(|&m| (1..=7 * 24 * 60).contains(&m))
                        .ok_or_else(|| format!("`{rest}` is not a number of minutes"))?
                }
                _ => return Err(format!("`{part}` is not a network index setting")),
            }
        }
        Ok(out)
    }

    /// A path of the server as it is here: its start mapped, or the same. None when it is outside the folders taken.
    fn local_path(&self, remote: &str) -> Option<String> {
        let under = |path: &str, folder: &str| {
            let (p, f) = (path.replace('/', "\\").to_lowercase(), folder.replace('/', "\\").to_lowercase());
            let f = f.trim_end_matches('\\');
            p == f || p.starts_with(&format!("{f}\\"))
        };
        if !self.only.is_empty() && !self.only.iter().any(|folder| under(remote, folder)) {
            return None;
        }
        for (from, to) in &self.map {
            if under(remote, from) || remote.to_lowercase().starts_with(&from.to_lowercase()) {
                return Some(format!("{to}{}", &remote[from.len().min(remote.len())..]));
            }
        }
        Some(remote.to_owned())
    }

    /// The server's index, as entries of this one.
    pub fn fetch(&self) -> io::Result<Index> {
        let address = (self.host.as_str(), self.port)
            .to_socket_addrs()?
            .next()
            .ok_or_else(|| io::Error::other(format!("{} has no address", self.host)))?;
        let stream = TcpStream::connect_timeout(&address, Duration::from_secs(10))?;
        stream.set_read_timeout(Some(Duration::from_secs(60)))?;
        stream.set_write_timeout(Some(Duration::from_secs(20)))?;
        let mut out = stream.try_clone()?;
        let mut input = BufReader::new(stream);
        // A reply is lines up to the one that starts with a code and a space; it says (code, lines).
        let read = |input: &mut BufReader<TcpStream>| -> io::Result<(u16, Vec<String>)> {
            let mut lines = Vec::new();
            loop {
                let mut line = String::new();
                if std::io::Read::take(&mut *input, 64 * 1024).read_line(&mut line)? == 0 {
                    return Err(io::Error::new(
                        io::ErrorKind::UnexpectedEof,
                        "the server closed the connection",
                    ));
                }
                let line = line.trim_end_matches(['\r', '\n']).to_owned();
                let code = line.get(..3).and_then(|c| c.parse::<u16>().ok());
                if let Some(code) = code
                    && line.as_bytes().get(3) == Some(&b' ')
                {
                    return Ok((code, lines));
                }
                lines.push(line);
            }
        };
        let command = |out: &mut TcpStream,
                       input: &mut BufReader<TcpStream>,
                       text: &str|
         -> io::Result<(u16, Vec<String>)> {
            out.write_all(format!("{text}\r\n").as_bytes())?;
            read(input)
        };
        read(&mut input)?;
        if !self.user.is_empty() || !self.password.is_empty() {
            command(&mut out, &mut input, &format!("USER {}", self.user))?;
            let (code, _) = command(&mut out, &mut input, &format!("PASS {}", self.password))?;
            if code != 230 {
                return Err(io::Error::new(
                    io::ErrorKind::PermissionDenied,
                    format!("{} refused the login", self.host),
                ));
            }
        }
        for setting in [
            "PATH_COLUMN 1",
            "SIZE_COLUMN 1",
            "DATE_MODIFIED_COLUMN 1",
            "DATE_CREATED_COLUMN 1",
            "ATTRIBUTES_COLUMN 1",
            "SEARCH ",
        ] {
            let (code, _) = command(&mut out, &mut input, &format!("SITE EVERYTHING {setting}"))?;
            if code >= 400 {
                return Err(io::Error::other(format!("{} does not answer Everything's searches", self.host)));
            }
        }
        // The list as a file list: one line per entry, folders marked by their attribute.
        let mut efu = String::from("Filename,Size,Date Modified,Date Created,Attributes\n");
        let header = efu.len();
        let mut offset = 0u64;
        let mut tries = 1;
        let mut held: Vec<String> = Vec::new(); // the last paths of the page before
        loop {
            command(&mut out, &mut input, &format!("SITE EVERYTHING OFFSET {offset}"))?;
            command(&mut out, &mut input, &format!("SITE EVERYTHING COUNT {PAGE}"))?;
            let (code, lines) = command(&mut out, &mut input, "SITE EVERYTHING QUERY")?;
            if code != 200 {
                return Err(io::Error::other(format!("{} answered the search with {code}", self.host)));
            }
            let (mut total, mut rows) = (0u64, 0u64);
            let (mut folder, mut size, mut modified, mut created, mut attrs) =
                (String::new(), 0u64, 0i64, 0i64, 0u32);
            let mut page: Vec<(String, String)> = Vec::new(); // the path there, the line here
            for line in &lines {
                let Some(field) = line.strip_prefix(' ') else { continue };
                let (key, value) = field.split_once(' ').unwrap_or((field, ""));
                match key {
                    "RESULT_COUNT" => total = value.parse().unwrap_or(0),
                    "PATH" => folder = value.to_owned(),
                    "SIZE" => size = value.parse().unwrap_or(0),
                    "DATE_MODIFIED" => modified = value.parse().unwrap_or(0),
                    "DATE_CREATED" => created = value.parse().unwrap_or(0),
                    "ATTRIBUTES" => attrs = value.parse().unwrap_or(0),
                    "FILE" | "FOLDER" => {
                        rows += 1;
                        let separator =
                            if folder.contains('\\') || folder.ends_with(':') { '\\' } else { '/' };
                        let remote = if folder.is_empty() {
                            value.to_owned()
                        } else if folder.ends_with(['\\', '/']) {
                            format!("{folder}{value}")
                        } else {
                            format!("{folder}{separator}{value}")
                        };
                        let line = self.local_path(&remote).map(|path| {
                            let attrs = if key == "FOLDER" { attrs | 0x10 } else { attrs & !0x10 };
                            format!("\"{}\",{size},{modified},{created},{attrs}\n", path.replace('"', ""))
                        });
                        page.push((remote, line.unwrap_or_default()));
                        (folder, size, modified, created, attrs) = (String::new(), 0, 0, 0, 0);
                    }
                    _ => {}
                }
            }
            // What comes after the last entry that both pages have; the ones after it in the page before are gone.
            let known: HashMap<&str, usize> =
                page.iter().enumerate().map(|(n, (path, _))| (path.as_str(), n)).collect();
            let fits = held.iter().rev().find_map(|path| known.get(path.as_str()).map(|n| n + 1));
            if fits.is_none() && !held.is_empty() && tries < TRIES {
                tries += 1;
                offset = 0;
                efu.truncate(header);
                held.clear();
                continue;
            }
            if fits.is_none() && !held.is_empty() {
                eprintln!("everywhere: {} changed while it was read; some files may be missing", self.host);
            }
            page[fits.unwrap_or(0)..].iter().for_each(|(_, line)| efu.push_str(line));
            held = page
                .split_off(page.len().saturating_sub(OVERLAP))
                .into_iter()
                .map(|(path, _)| path)
                .collect();
            offset += rows;
            if rows < PAGE || offset >= total {
                break;
            }
            if offset >= MAX_ENTRIES {
                eprintln!(
                    "everywhere: {} has more than {MAX_ENTRIES} entries; the rest is left out",
                    self.host
                );
                break;
            }
            offset -= held.len() as u64;
        }
        let _ = command(&mut out, &mut input, "QUIT");
        filelist::parse(&format!("{}:{}", self.host, self.port), efu.as_bytes())
            .map(|list| list.index)
            .map_err(io::Error::other)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::sync::Arc;

    #[test]
    fn a_network_index_is_read_over_etp_with_its_folders_and_map() {
        let n = NetworkIndex::parse(
            "server:2121 | user ann | password pw | only C:\\Data | map C:\\Data=Z:\\Data | refresh 30",
        )
        .unwrap();
        assert_eq!(
            (n.host.as_str(), n.port, n.user.as_str(), n.password.as_str(), n.refresh_minutes),
            ("server", 2121, "ann", "pw", 30)
        );
        assert_eq!(n.local_path("C:\\Data\\x.txt").as_deref(), Some("Z:\\Data\\x.txt"));
        assert_eq!(n.local_path("C:\\Other\\y.txt"), None);
        assert_eq!(NetworkIndex::parse("host").unwrap().port, 21);
        for bad in ["", "host:0", "host | maybe", "host | refresh soon", "host | map nothing"] {
            assert!(NetworkIndex::parse(bad).is_err(), "{bad}");
        }
        // Against Everywhere's own ETP server, answering with one file (/srv/a.txt).
        let hash = "5e884898da28047151d0e56f8dc6292773603d0d6aabbdd62a11ef721d1542d8"; // "password"
        let cfg = crate::etp::EtpConfig::parse(&format!(
            "etp-port = 1\netp-user = ann\netp-password-sha256 = {hash}\n"
        ))
        .unwrap()
        .unwrap();
        let listener = std::net::TcpListener::bind(("127.0.0.1", 0)).unwrap();
        let port = listener.local_addr().unwrap().port();
        let sessions: Arc<crate::http::Sessions> = Arc::new(|| crate::http::recording_answer().0);
        crate::etp::serve(sessions, listener, cfg);
        let wrong = NetworkIndex::parse(&format!("127.0.0.1:{port} | user ann | password nope")).unwrap();
        assert_eq!(wrong.fetch().unwrap_err().kind(), io::ErrorKind::PermissionDenied);
        let right = NetworkIndex::parse(&format!(
            "127.0.0.1:{port} | user ann | password password | map /srv=/mirror/srv"
        ))
        .unwrap();
        let index = right.fetch().unwrap();
        let paths: Vec<String> =
            (0..index.len() as u32).map(|id| index.path_lossy(id).replace('\\', "/")).collect();
        assert!(paths.iter().any(|p| p.ends_with("mirror/srv/a.txt")), "{paths:?}");
        let found = index.query("a.txt", &everywhere_core::QueryOptions::default()).unwrap();
        assert_eq!(found.len(), 1);
        assert_eq!(index.size(found[0]), 7);
    }

    /// #362: a server whose files change between two pages. What was there all the time is there once.
    #[test]
    fn a_network_index_lacks_nothing_when_the_server_changes_between_two_pages() {
        // Answers from a list that `change` changes before each search.
        let read_from = |change: fn(usize, &mut Vec<String>)| -> Vec<String> {
            let listener = std::net::TcpListener::bind(("127.0.0.1", 0)).unwrap();
            let port = listener.local_addr().unwrap().port();
            let server = std::thread::spawn(move || {
                let (stream, _) = listener.accept().unwrap();
                let mut out = stream.try_clone().unwrap();
                let mut list: Vec<String> = (0..12_000).map(|n| format!("f{n:05}")).collect();
                let (mut offset, mut asked) = (0, 0);
                out.write_all(b"220 here\r\n").unwrap();
                for line in BufReader::new(stream).lines() {
                    let line = line.unwrap();
                    let mut answer = String::new();
                    if let Some(at) = line.strip_prefix("SITE EVERYTHING OFFSET ") {
                        offset = at.parse().unwrap();
                    } else if line == "SITE EVERYTHING QUERY" {
                        change(asked, &mut list);
                        asked += 1;
                        answer = format!("200-Query results\r\n RESULT_COUNT {}\r\n", list.len());
                        for name in list.iter().skip(offset).take(PAGE as usize) {
                            answer.push_str(&format!(" PATH /srv\r\n FILE {name}\r\n"));
                        }
                    }
                    out.write_all(format!("{answer}200 End.\r\n").as_bytes()).unwrap();
                    if line == "QUIT" {
                        return;
                    }
                }
            });
            let index = NetworkIndex::parse(&format!("127.0.0.1:{port}")).unwrap().fetch().unwrap();
            server.join().unwrap();
            let mut names: Vec<String> = (0..index.len() as u32)
                .filter_map(|id| {
                    index.path_lossy(id).replace('\\', "/").rsplit_once("/srv/").map(|p| p.1.to_owned())
                })
                .collect();
            names.sort();
            names
        };
        let all: Vec<String> = (0..12_000).map(|n| format!("f{n:05}")).collect();
        assert_eq!(read_from(|_, _| ()), all);
        // Some of those read are gone, the last ones of a page too, and others came before them.
        let removed = read_from(|n, list| {
            if n == 1 {
                drop(list.drain(4_700..5_000))
            }
        });
        assert_eq!(removed, all);
        let first = read_from(|n, list| {
            if n == 1 {
                drop(list.drain(..400))
            }
        });
        assert_eq!(first, all);
        let added = read_from(|n, list| {
            if n > 0 {
                drop(list.splice(0..0, (0..300).map(|k| format!("a{n}{k:03}"))))
            }
        });
        assert_eq!(added, all);
        // So many that nothing fits: it is read again. A server that never rests is read all the same.
        let many = read_from(|n, list| {
            if n == 1 {
                drop(list.drain(..3_000))
            }
        });
        assert_eq!(many, all[3_000..]);
        let restless = read_from(|_, list| list.rotate_left(2_000));
        assert!(restless.len() > 5_000);
    }
}
