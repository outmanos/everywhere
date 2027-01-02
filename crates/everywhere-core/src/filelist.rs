//! File lists: names (and sizes and dates) a client sends, searched like the machine's own index. The text
//! is an `.efu` file (CSV with a `Filename` header, as Everything and `es -efu` write it) or one path per line.
//!
//! The service reads only the text it is given. It never opens a listed path, so a list cannot be used to read
//! anything: contents, hashes, file numbers and the like are not available inside one.

use std::collections::HashMap;

use crate::{FLAG_DIR, FLAG_IMPLIED, Index, IndexBuilder, NO_PARENT, Stamps};

/// The most text a list may have, and the most entries.
pub const MAX_BYTES: usize = 256 << 20;
pub const MAX_ENTRIES: usize = 4_000_000;
const MAX_LINE: usize = 32 << 10;
/// The most names all the paths may have between them: one line can name thousands of folders, each an entry.
const MAX_PARTS: usize = 48_000_000;
/// The directory bit of Windows file attributes.
const DIRECTORY: u32 = 0x10;

/// A list as an index, with the folder sizes made once.
#[derive(Debug)]
pub struct FileList {
    pub name: String,
    pub index: Index,
    pub totals: std::sync::Arc<crate::Sizes>,
    /// Only explicit list entries are searchable; synthesized ancestors are structural nodes.
    pub listed: std::sync::Arc<Vec<bool>>,
}

struct Record {
    parts: Vec<String>,
    size: u64,
    mtime: i64,
    created: i64,
    attrs: u32,
    dir: bool,
}

/// The fields of one CSV line; double quotes hold commas and `""` is a quote.
pub(crate) fn csv_fields(line: &str) -> Vec<String> {
    let mut out = Vec::new();
    let mut cur = String::new();
    let mut quoted = false;
    let mut chars = line.chars().peekable();
    while let Some(c) = chars.next() {
        match c {
            '"' if quoted && chars.peek() == Some(&'"') => {
                cur.push('"');
                chars.next();
            }
            '"' => quoted = !quoted,
            ',' if !quoted => out.push(std::mem::take(&mut cur)),
            c => cur.push(c),
        }
    }
    out.push(cur);
    out
}

/// A FILETIME from digits, or from `2019-03-02 10:15:20` and `2019-03-02T10:15:20`; 0 when it is neither.
pub(crate) fn filetime(text: &str) -> i64 {
    let t = text.trim();
    if let Ok(n) = t.parse::<i64>() {
        return n.max(0);
    }
    let n: Vec<i64> =
        t.split(['-', ':', ' ', 'T']).filter_map(|x| x.trim_end_matches('Z').parse().ok()).collect();
    let [y, mo, d, h, mi, s, ..] = n[..] else { return 0 };
    if !(1601..=9999).contains(&y) || !(1..=12).contains(&mo) || !(1..=31).contains(&d) {
        return 0;
    }
    let y2 = if mo <= 2 { y - 1 } else { y };
    let era = y2.div_euclid(400);
    let yoe = y2 - era * 400;
    let doy = (153 * (if mo > 2 { mo - 3 } else { mo + 9 }) + 2) / 5 + d - 1;
    let days = era * 146_097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719_468;
    (days * 86_400 + h * 3600 + mi * 60 + s + 11_644_473_600) * 10_000_000
}

/// Windows file attributes, in decimal or as `0x` hexadecimal; 0 when they are neither.
fn attributes(text: &str) -> u32 {
    let t = text.trim();
    match t.strip_prefix("0x").or_else(|| t.strip_prefix("0X")) {
        Some(hex) => u32::from_str_radix(hex, 16).unwrap_or(0),
        None => t.parse().unwrap_or(0),
    }
}

/// Where the bytes 0x80 to 0xff that belong to no character are kept in a text: private characters nobody uses (those KDE
/// takes for the same). A name can be any bytes on Linux, and a list must name the same file when it is read again.
const ODD: u32 = 0x10_fe00;

fn text_of(bytes: &[u8]) -> std::borrow::Cow<'_, str> {
    if let Ok(text) = std::str::from_utf8(bytes) {
        return text.into();
    }
    let mut out = String::with_capacity(bytes.len() + 64);
    for chunk in bytes.utf8_chunks() {
        out.push_str(chunk.valid());
        out.extend(chunk.invalid().iter().filter_map(|&b| char::from_u32(ODD + u32::from(b))));
    }
    out.into()
}

fn bytes_of(text: &str) -> Vec<u8> {
    let mut out = Vec::with_capacity(text.len());
    for c in text.chars() {
        match u32::from(c).wrapping_sub(ODD) {
            odd @ 0x80..=0xff => out.push(odd as u8),
            _ => out.extend_from_slice(c.encode_utf8(&mut [0; 4]).as_bytes()),
        }
    }
    out
}

/// The folders and name of a path written with `/` or `\`; empty parts are dropped.
/// The parts of a path, without those that stay in the folder (`.`) or leave it (`..`).
fn components(path: &str) -> Vec<String> {
    let mut parts: Vec<String> = Vec::new();
    let mut path = path;
    if cfg!(windows) && path.starts_with("\\\\") {
        // A computer on the network, `\\server\share`: a root of its own, as a drive is.
        path = path.trim_start_matches(['/', '\\']);
        let (server, rest) = path.split_at(path.find(['/', '\\']).unwrap_or(path.len()));
        if !server.is_empty() {
            parts.push(format!("//{server}"));
        }
        path = rest;
    }
    for part in path.split(['/', '\\']) {
        match part {
            "" | "." => {}
            ".." if parts.len() == 1 && (is_drive(&parts[0]) || parts[0].starts_with("//")) => {}
            ".." => drop(parts.pop()),
            name => parts.push(name.to_owned()),
        }
    }
    parts
}

/// A drive name as a path starts with on Windows: "C:".
fn is_drive(part: &str) -> bool {
    let b = part.as_bytes();
    b.len() == 2 && b[0].is_ascii_alphabetic() && b[1] == b':'
}

/// Reads a list. Fails with a reason the user can read.
pub fn parse(name: &str, bytes: &[u8]) -> Result<FileList, String> {
    if bytes.len() > MAX_BYTES {
        return Err("the file list is too large".into());
    }
    let text = text_of(bytes);
    let text = text.trim_start_matches('\u{feff}');
    let mut lines = text.lines();
    let first = lines.next().unwrap_or("");
    if first.len() > MAX_LINE {
        return Err("a line of the file list is too long".into());
    }
    let header: Vec<String> = csv_fields(first).iter().map(|f| f.trim().to_ascii_lowercase()).collect();
    let efu = header.first().is_some_and(|h| h == "filename");
    // A column named twice: the later one counts.
    let column = |name: &str| header.iter().rposition(|h| h == name);
    let (size_at, modified_at, created_at, attrs_at) =
        (column("size"), column("date modified"), column("date created"), column("attributes"));
    let mut records: Vec<Record> = Vec::new();
    let mut names = 0;
    let body = if efu { lines } else { text.lines() };
    for line in body {
        if line.len() > MAX_LINE {
            return Err("a line of the file list is too long".into());
        }
        if line.trim().is_empty() {
            continue;
        }
        if records.len() >= MAX_ENTRIES {
            return Err("the file list has too many entries".into());
        }
        let fields = if efu { csv_fields(line) } else { vec![line.to_owned()] };
        let path = fields.first().map_or("", String::as_str);
        let parts = components(path);
        if parts.is_empty() {
            continue;
        }
        names += parts.len();
        if names > MAX_PARTS {
            return Err("the paths of the file list have too many folders".into());
        }
        let get = |at: Option<usize>| at.and_then(|i| fields.get(i)).map_or("", String::as_str);
        let attrs = attributes(get(attrs_at));
        records.push(Record {
            parts,
            size: get(size_at).trim().parse().unwrap_or(0),
            mtime: filetime(get(modified_at)),
            created: filetime(get(created_at)),
            attrs,
            dir: attrs & DIRECTORY != 0 || path.ends_with('/') || path.ends_with('\\'),
        });
    }
    if records.is_empty() {
        return Err("the file list has no entries".into());
    }
    // Parents come before what is inside them when paths are in order; the same path twice is one entry, the later
    // one (reversed first, the stable sort keeps it ahead of the earlier, and `dedup_by` keeps the first).
    records.reverse();
    records.sort_by(|a, b| a.parts.cmp(&b.parts));
    records.dedup_by(|a, b| a.parts == b.parts);
    // A path that the next one is inside of is a folder, whether or not the list says so.
    let has_inside: Vec<bool> = (0..records.len())
        .map(|i| {
            records.get(i + 1).is_some_and(|n| {
                let me = &records[i].parts;
                n.parts.len() > me.len() && n.parts[..me.len()] == me[..]
            })
        })
        .collect();
    let mut b = IndexBuilder::new();
    // The root and the folders the list does not name are implied: they hold paths and are not results, so a list
    // merged into an index shows what it lists and no more.
    // On Windows a path that starts with a drive (`C:\`) is under that drive's root, named "C:/" as the index names
    // it; the root "/" is made only for paths that need it.
    let mut root = None;
    // By the folder and the name in it: by the whole path, a path of thousands of folders is read again for each of them.
    let mut ids: HashMap<(u32, &str), u32> = HashMap::new();
    let mut listed = Vec::with_capacity(records.len());
    for (i, r) in records.iter().enumerate() {
        if b.len() > MAX_ENTRIES {
            return Err("the paths of the file list have too many folders".into());
        }
        let drive = cfg!(windows) && is_drive(&r.parts[0]);
        let mut parent = if drive || r.parts[0].starts_with("//") {
            NO_PARENT
        } else {
            match root {
                Some(id) => id,
                None => {
                    let id = b
                        .push(b"/", NO_PARENT, 0, 0, FLAG_DIR | FLAG_IMPLIED)
                        .map_err(|e| format!("{e:?}"))?;
                    root = Some(id);
                    id
                }
            }
        };
        let name_of = |n: usize| -> Vec<u8> {
            let mut name = bytes_of(&r.parts[n]);
            if drive && n == 0 {
                name.push(b'/');
            }
            name
        };
        // Folders the list does not mention are made as they are needed.
        for n in 1..r.parts.len() {
            let key = (parent, r.parts[n - 1].as_str());
            parent = match ids.get(&key) {
                Some(&id) => id,
                None => {
                    let id = b
                        .push(&name_of(n - 1), parent, 0, 0, FLAG_DIR | FLAG_IMPLIED)
                        .map_err(|e| format!("a name in the file list cannot be kept: {e:?}"))?;
                    ids.insert(key, id);
                    id
                }
            };
        }
        let dir = r.dir || has_inside[i];
        let key = (parent, r.parts[r.parts.len() - 1].as_str());
        let id = match ids.get(&key) {
            Some(&id) => {
                // Made as someone's folder just now: keep it, with the dates it has here, as a listed entry.
                b.clear_flags(id, FLAG_IMPLIED);
                id
            }
            None => {
                let leaf = name_of(r.parts.len() - 1);
                let id = b
                    .push(
                        &leaf,
                        parent,
                        if dir { 0 } else { r.size },
                        r.mtime,
                        if dir { FLAG_DIR } else { 0 },
                    )
                    .map_err(|e| format!("a name in the file list cannot be kept: {e:?}"))?;
                ids.insert(key, id);
                id
            }
        };
        b.set_stamps(id, Stamps { created: r.created, accessed: 0, changed: 0, attrs: r.attrs, recent: 0 });
        listed.push(id);
    }
    let index = b.build();
    let totals = std::sync::Arc::new(index.folder_totals());
    let mut domain = vec![false; index.len()];
    for id in listed {
        domain[id as usize] = true;
    }
    Ok(FileList { name: name.to_owned(), index, totals, listed: std::sync::Arc::new(domain) })
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::QueryOptions;

    fn names(list: &FileList, q: &str) -> Vec<String> {
        let opts = QueryOptions { folder_totals: Some(list.totals.clone()), ..QueryOptions::default() };
        let mut v: Vec<String> = list
            .index
            .query(q, &opts)
            .unwrap()
            .iter()
            .map(|&i| list.index.path_lossy(i).replace('\\', "/"))
            // On Windows a drive is its own root ("C:/..."); the tests spell paths as other systems keep them.
            .map(|p| if cfg!(windows) && p.as_bytes().get(1) == Some(&b':') { format!("/{p}") } else { p })
            .collect();
        v.sort();
        v
    }

    #[test]
    fn a_path_that_leaves_a_folder_is_that_of_where_it_leads() {
        let parts = |path| components(path).join("|");
        assert_eq!(parts("/a/b/../c/./d.txt"), "a|c|d.txt");
        assert_eq!(parts("../../a"), "a");
        assert_eq!(parts("C:\\..\\a"), "C:|a");
    }

    #[test]
    fn an_efu_file_becomes_an_index_with_sizes_dates_and_folders() {
        let efu = "Filename,Size,Date Modified,Date Created,Attributes\r\n\
\"C:\\Data\\a.txt\",1500,132000000000000000,,32\r\n\
\"C:\\Data\\sub\",,2019-03-02T10:15:20,,16\r\n\
\"C:\\Data\\sub\\b, with comma.txt\",500,,,32\r\n\
\"/home/x/plain \"\"quoted\"\".txt\",7,,,\r\n";
        let list = parse("mine.efu", efu.as_bytes()).unwrap();
        assert_eq!(list.name, "mine.efu");
        assert_eq!(
            names(&list, "txt file:"),
            ["/C:/Data/a.txt", "/C:/Data/sub/b, with comma.txt", "/home/x/plain \"quoted\".txt"]
        );
        // Folders are folders, with what they hold as their size; sizes and dates were read. The folders the list
        // only implies (`/`, `C:`, `C:\Data`) hold paths and are not results.
        assert_eq!(names(&list, "folder: sub"), ["/C:/Data/sub"]);
        assert_eq!(names(&list, "size:1500"), ["/C:/Data/a.txt"]);
        assert_eq!(names(&list, "folder:"), ["/C:/Data/sub"]);
        assert_eq!(names(&list, "folder: size:500"), ["/C:/Data/sub"]);
        assert_eq!(names(&list, "dm:2019-03-02"), ["/C:/Data/sub"]);
        assert_eq!(names(&list, "ext:txt size:<600").len(), 2);
    }

    #[test]
    fn hex_attributes_and_the_last_of_a_repeated_row_or_column() {
        let efu = "Filename,Size,Attributes,Size\r\n\"/x/box\",,0x10,\r\n\"/x/a.txt\",1,32,5\r\n\"/x/a.txt\",1,32,7\r\n";
        let list = parse("repeat.efu", efu.as_bytes()).unwrap();
        assert_eq!(names(&list, "folder:"), ["/x/box"], "0x10 is the folder bit");
        assert_eq!(names(&list, "file:"), ["/x/a.txt"], "a path listed twice is one entry");
        assert_eq!(names(&list, "size:7"), ["/x/a.txt"], "the later row, and in it the later Size column");
    }

    #[test]
    fn a_drive_root_in_a_list_is_the_drive_on_windows() {
        let efu = "Filename,Size,Date Modified,Date Created,Attributes\r\n\"C:\\\",0,0,0,16\r\n\"C:\\a.txt\",1,,,32\r\n";
        let list = parse("drive.efu", efu.as_bytes()).unwrap();
        let mut paths: Vec<String> = list
            .index
            .query("", &QueryOptions::default())
            .unwrap()
            .iter()
            .map(|&i| list.index.path_lossy(i).replace('\\', "/"))
            .collect();
        paths.sort();
        if cfg!(windows) {
            assert_eq!(paths, ["C:/", "C:/a.txt"]);
        } else {
            assert_eq!(paths, ["/C:", "/C:/a.txt"]);
        }
    }

    /// A list or a network index can name files of another computer: their paths must be ones that open.
    #[cfg(windows)]
    #[test]
    fn a_network_path_in_a_list_keeps_its_two_backslashes() {
        let efu = "Filename,Size\r\n\"\\\\server\\share\\a.txt\",1\r\n\"\\\\server\\share\\sub\\b.txt\",1\r\n\"C:\\x\\server\\share\\c.txt\",1\r\n";
        let list = parse("net.efu", efu.as_bytes()).unwrap();
        let found = |query: &str| {
            let opts = QueryOptions { match_path: true, ..QueryOptions::default() };
            let mut paths: Vec<String> = list
                .index
                .query(query, &opts)
                .unwrap()
                .iter()
                .map(|&i| list.index.path_lossy(i).replace('/', "\\"))
                .collect();
            paths.retain(|path| path.ends_with(".txt"));
            paths.sort();
            paths
        };
        assert_eq!(found(r"\\server\share\*.txt"), [r"\\server\share\a.txt"]);
        assert_eq!(found(r"\\server\share\**.txt"), [r"\\server\share\a.txt", r"\\server\share\sub\b.txt"]);
        assert_eq!(found(r"\\server\share\sub\"), [r"\\server\share\sub\b.txt"]);
        assert_eq!(found(r"share\*.txt"), [r"C:\x\server\share\c.txt", r"\\server\share\a.txt"]);
        assert_eq!(found(r"C:\**.txt"), [r"C:\x\server\share\c.txt"]);
        assert!(found(r"C:\*.txt").is_empty());
    }

    #[test]
    fn plain_paths_work_and_a_path_others_are_inside_of_is_a_folder() {
        let list = parse("paths.txt", b"/a/b/c.txt\n/a/b\n\n/a/d/\r\n/a/b/c.txt\n").unwrap();
        assert_eq!(names(&list, "file:"), ["/a/b/c.txt"]);
        assert_eq!(names(&list, "folder: b"), ["/a/b"]);
        assert_eq!(names(&list, "folder: d"), ["/a/d"]);
        // The same path twice is one entry.
        assert_eq!(names(&list, "c.txt").len(), 1);
    }

    #[test]
    fn an_efu_file_is_utf8_with_or_without_a_byte_order_mark() {
        let text = "Filename,Size\r\n\"C:\\Données\\été 東京.txt\",3\r\n";
        for bytes in [text.as_bytes().to_vec(), [&b"\xEF\xBB\xBF"[..], text.as_bytes()].concat()] {
            let list = parse("names.efu", &bytes).unwrap();
            assert_eq!(names(&list, "file:"), ["/C:/Données/été 東京.txt"]);
            assert_eq!(names(&list, "東京"), ["/C:/Données/été 東京.txt"]);
        }
    }

    #[test]
    fn nothing_useful_is_an_error_and_so_is_too_much() {
        assert!(parse("e", b"").is_err());
        assert!(parse("e", b"Filename,Size\r\n").is_err());
        assert!(parse("e", format!("{}\n", "a".repeat(MAX_LINE + 1)).as_bytes()).is_err());
        assert!(parse("e", &vec![b'a'; MAX_BYTES + 1]).is_err());
        // Binary junk gives something or nothing, not a panic.
        let _ = parse("e", &(0..=255u8).cycle().take(5000).collect::<Vec<_>>());
        assert_eq!(filetime("2019-03-02 10:15:20"), (1_551_521_720 + 11_644_473_600) * 10_000_000);
        assert_eq!(filetime("garbage"), 0);
        assert_eq!(csv_fields("a,\"b,c\",\"d\"\"e\","), ["a", "b,c", "d\"e", ""]);
    }

    /// Paths of thousands of folders take time by their length, not by its square; a first line without end is refused.
    #[test]
    fn deep_paths_and_long_first_lines_are_bounded() {
        let deep = "/a".repeat(crate::LONGEST_PATH / 2 - 8);
        let text: String = (0..3).map(|n| format!("/{n}{deep}\n")).collect();
        let started = std::time::Instant::now();
        let list = parse("deep", text.as_bytes()).unwrap();
        assert_eq!(list.listed.iter().filter(|&&l| l).count(), 3);
        assert!(started.elapsed().as_secs() < 10, "{:?}", started.elapsed());
        assert!(parse("deeper", format!("/b{deep}{deep}\n").as_bytes()).is_err());
        assert!(parse("e", format!("Filename{}\na\n", ",".repeat(MAX_LINE)).as_bytes()).is_err());
    }

    #[test]
    fn names_that_are_not_utf8_stay_as_they_are() {
        let list = b"Filename,Size\n\"/a\xe9/caf\xe9,.txt\",1\n\"/a\xe9/caf\xef\xbf\xbd.txt\",2\n";
        let list = parse("x", list).unwrap();
        let mut paths: Vec<Vec<u8>> = (0..list.index.len() as u32)
            .filter(|&i| list.listed[i as usize])
            .map(|i| list.index.name(i).to_vec())
            .collect();
        paths.sort();
        assert_eq!(paths, [&b"caf\xe9,.txt"[..], b"caf\xef\xbf\xbd.txt"]);
    }
}
