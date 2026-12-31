//! What is kept out of the index: folders (and everything in them), files by name, and hidden names. Set by an
//! administrator in the service's config file; applied to every scan and to every live change, so an excluded
//! path never gets into the index and costs no memory there.
//!
//! Patterns are wildcards as in searches: `*` is anything except `/`, `**` is anything, `?` is one character
//! except `/`. Folder patterns match a whole folder path and are case-sensitive, like the paths themselves; file
//! patterns match a whole file name and ignore case, or the whole path like a folder pattern when they have a `/` (or a drive
//! letter). A folder pattern that starts with a drive letter (`C:\Windows`)
//! is a Windows path: either slash separates, and case is ignored, as Windows does.
//!
//! Hidden is a name that starts with a dot on Unix, and the hidden attribute on Windows; `exclude-system` is the
//! system attribute.

use std::borrow::Cow;

use regex::{Regex, RegexBuilder};

use crate::index::{Change, attr};

/// The rules, from `exclude-folder`, `exclude-files`, `include-only-files`, `exclude-hidden` and `exclude-system`
/// lines. `exclude-list = no` (Everything's "Enable exclude list" off) sets aside the folders and the file patterns,
/// keeping them in the file; hidden and system stay.
#[derive(Debug, Default, Clone)]
pub struct Excludes {
    folders: Vec<Regex>,
    files: Vec<Regex>,
    /// The file patterns that are for a whole path.
    file_paths: Vec<Regex>,
    include_only: Vec<Regex>,
    hidden: bool,
    system: bool,
    /// Whether hidden is the hidden attribute rather than a leading dot: on Windows.
    by_attribute: bool,
}

/// Whether a path starts with a drive letter (`C:`), which makes it a Windows path.
fn is_drive_path(path: &[u8]) -> bool {
    path.len() >= 2 && path[0].is_ascii_alphabetic() && path[1] == b':'
}

/// A path as folder patterns see it: a Windows path with `/` for each separator, others as they are.
fn folder_text(path: &[u8]) -> Cow<'_, str> {
    if is_drive_path(path) {
        let swapped: Vec<u8> = path.iter().map(|&c| if c == b'\\' { b'/' } else { c }).collect();
        Cow::Owned(String::from_utf8_lossy(&swapped).into_owned())
    } else {
        String::from_utf8_lossy(path)
    }
}

/// A wildcard as a regular expression that must match the whole text.
fn wildcard(pattern: &str, ignore_case: bool) -> Result<Regex, String> {
    let mut out = String::from("^");
    let mut chars = pattern.chars().peekable();
    while let Some(c) = chars.next() {
        match c {
            '*' if chars.peek() == Some(&'*') => {
                chars.next();
                out.push_str(".*");
            }
            '*' => out.push_str("[^/]*"),
            '?' => out.push_str("[^/]"),
            c => out.push_str(&regex::escape(&c.to_string())),
        }
    }
    out.push('$');
    RegexBuilder::new(&out)
        .case_insensitive(ignore_case)
        .build()
        .map_err(|e| format!("bad pattern `{pattern}`: {e}"))
}

impl Excludes {
    /// Reads the exclusion lines of the config file; other lines are the business of other readers. Lines may repeat
    /// and a value may hold several patterns separated by `;`.
    pub fn parse(text: &str) -> Result<Self, String> {
        let mut out = Self { by_attribute: cfg!(windows), ..Self::default() };
        let mut list_on = true;
        for (n, line) in text.lines().enumerate() {
            let line = crate::without_comment(line);
            let Some((key, value)) = line.split_once('=') else { continue };
            let (key, value) = (key.trim(), value.trim());
            let at = |what: String| format!("line {}: {what}", n + 1);
            let list = || value.split(';').map(str::trim).filter(|p| !p.is_empty());
            match key {
                "exclude-folder" | "exclude-folders" => {
                    for p in list() {
                        let drive = is_drive_path(p.as_bytes());
                        let text = folder_text(p.as_bytes());
                        // A trailing slash names the folder; the root (`/`, `C:/`) keeps its one.
                        let mut p = if text.len() > 1 { text.trim_end_matches('/') } else { &text };
                        if drive && p.len() == 2 {
                            p = &text[..3.min(text.len())];
                        }
                        let absolute = if drive { p[2..].starts_with('/') } else { p.starts_with('/') };
                        if !absolute && !p.starts_with('*') {
                            return Err(at(format!("`{p}` is not an absolute folder path")));
                        }
                        out.folders.push(wildcard(p, drive).map_err(at)?);
                    }
                }
                "exclude-files" => {
                    for p in list() {
                        let drive = is_drive_path(p.as_bytes());
                        if drive || p.contains('/') {
                            let text = folder_text(p.as_bytes());
                            out.file_paths.push(wildcard(&text, drive).map_err(at)?);
                        } else {
                            out.files.push(wildcard(p, true).map_err(at)?);
                        }
                    }
                }
                "include-only-files" => {
                    for p in list() {
                        out.include_only.push(wildcard(p, true).map_err(at)?);
                    }
                }
                "exclude-hidden" | "exclude-system" | "exclude-list" => {
                    let on = match value.to_ascii_lowercase().as_str() {
                        "yes" | "true" | "1" | "on" => true,
                        "no" | "false" | "0" | "off" => false,
                        other => return Err(at(format!("`{other}` is not yes or no"))),
                    };
                    match key {
                        "exclude-hidden" => out.hidden = on,
                        "exclude-system" => out.system = on,
                        _ => list_on = on,
                    }
                }
                _ => {}
            }
        }
        if !list_on {
            out.folders.clear();
            out.files.clear();
            out.file_paths.clear();
            out.include_only.clear();
        }
        Ok(out)
    }

    /// Whether there is nothing to exclude.
    pub fn is_empty(&self) -> bool {
        self.folders.is_empty()
            && self.files.is_empty()
            && self.file_paths.is_empty()
            && self.include_only.is_empty()
            && !self.hidden
            && !self.system
    }

    /// Whether a rule looks at an entry's Windows attributes.
    pub(crate) fn needs_attributes(&self) -> bool {
        self.system || (self.hidden && self.by_attribute)
    }

    /// Whether any rule looks at whole folder paths, which is what makes them costly to work out for an index.
    pub(crate) fn needs_paths(&self) -> bool {
        !self.folders.is_empty()
    }

    /// Whether any rule looks at whole paths of files.
    pub(crate) fn needs_file_paths(&self) -> bool {
        !self.file_paths.is_empty()
    }

    /// Whether the file with this full path is out by a pattern for whole paths.
    pub(crate) fn excludes_file(&self, path: &[u8]) -> bool {
        let text = folder_text(path);
        self.file_paths.iter().any(|r| r.is_match(&text))
    }

    /// Whether an entry with this name and these Windows attributes is out by itself: hidden, system, or a file the
    /// file rules refuse.
    pub(crate) fn excludes_name(&self, name: &[u8], is_dir: bool, attrs: u32) -> bool {
        let hidden =
            if self.by_attribute { attrs & attr::HIDDEN != 0 } else { name.len() > 1 && name[0] == b'.' };
        if (self.hidden && hidden) || (self.system && attrs & attr::SYSTEM != 0) {
            return true;
        }
        if is_dir {
            return false;
        }
        let text = String::from_utf8_lossy(name);
        if self.files.iter().any(|r| r.is_match(&text)) {
            return true;
        }
        !self.include_only.is_empty() && !self.include_only.iter().any(|r| r.is_match(&text))
    }

    /// Whether a folder with this full path is out.
    pub(crate) fn excludes_folder(&self, path: &[u8]) -> bool {
        let text = folder_text(path);
        self.folders.iter().any(|r| r.is_match(&text))
    }

    /// Whether an entry at `path` is out, for one that arrives from a live change: it, or any folder above it.
    /// `attrs` are the entry's own Windows attributes. Those of the folders above are not known here, but a folder
    /// left out for its attributes is not in the index, so nothing inside it finds a place there either.
    pub fn excludes_path(&self, path: &[u8], is_dir: bool, attrs: u32) -> bool {
        if self.is_empty() {
            return false;
        }
        let name = path.rsplit(|&c| c == b'/').next().unwrap_or(path);
        if self.excludes_name(name, is_dir, attrs)
            || (!is_dir && self.needs_file_paths() && self.excludes_file(path))
        {
            return true;
        }
        if self.hidden || !self.folders.is_empty() {
            // Every folder above: `/a/b/c.txt` is looked at as `/a` and `/a/b` (the root itself is never out).
            for (i, &c) in path.iter().enumerate().skip(1) {
                if c != b'/' {
                    continue;
                }
                let above = &path[..i];
                let folder_name = above.rsplit(|&c| c == b'/').next().unwrap_or(above);
                if self.excludes_name(folder_name, true, 0) || self.excludes_folder(above) {
                    return true;
                }
            }
            if is_dir && self.excludes_folder(path) {
                return true;
            }
        }
        false
    }

    /// The changes that are not for excluded paths.
    pub fn filter_changes(&self, changes: &[Change]) -> Vec<Change> {
        if self.is_empty() {
            return changes.to_vec();
        }
        changes
            .iter()
            .filter(|c| match c {
                Change::Upsert { path, flags, stamps, .. } => {
                    !self.excludes_path(path, flags & crate::FLAG_DIR != 0, stamps.attrs)
                }
                // Taking out what is not there does nothing, so removals always pass.
                Change::Remove { .. } | Change::Dates { .. } => true,
            })
            .cloned()
            .collect()
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::{FLAG_DIR, Perm, Stamps};

    /// The rules as on Unix: hidden is a leading dot.
    fn rules(text: &str) -> Excludes {
        Excludes { by_attribute: false, ..Excludes::parse(text).unwrap() }
    }

    /// "Enable exclude list" off sets aside the folders and file patterns, wherever its line is; hidden stays.
    #[test]
    fn the_exclude_list_can_be_turned_off() {
        let text = "exclude-list = no\nexclude-folder = /skip\nexclude-files = *.log\ninclude-only-files = *.txt\nexclude-hidden = yes";
        let off = rules(text);
        assert!(!off.excludes_path(b"/skip/a.txt", false, 0) && !off.excludes_path(b"/a.log", false, 0));
        assert!(!off.excludes_path(b"/a.rs", false, 0), "include-only is set aside too");
        assert!(off.excludes_path(b"/.hidden", false, 0), "hidden stays");
        let on = rules(&text.replace("exclude-list = no", "exclude-list = yes"));
        assert!(on.excludes_path(b"/skip/a.txt", false, 0) && on.excludes_path(b"/a.log", false, 0));
        assert!(Excludes::parse("exclude-list = maybe").is_err());
    }

    #[test]
    fn the_config_lines_make_the_rules_and_mistakes_are_named() {
        assert!(rules("seconds = 3\nhttp-port = 1").is_empty());
        let r = rules(
            "exclude-folder = /proc;/sys/\nexclude-folder = /home/*/.cache # comment\nexclude-files = *.tmp; Thumbs.db\nexclude-hidden = yes",
        );
        assert!(!r.is_empty() && r.hidden && r.folders.len() == 3 && r.files.len() == 2);
        for (bad, line) in [
            ("exclude-folder = relative/path", 1),
            ("\nexclude-hidden = maybe", 2),
            ("\n\nexclude-hidden = 2", 3),
        ] {
            let e = Excludes::parse(bad).unwrap_err();
            assert!(e.starts_with(&format!("line {line}:")), "{bad}: {e}");
        }
    }

    #[test]
    fn rules_decide_by_name_by_folder_path_and_by_what_is_above() {
        let r = rules(
            "exclude-folder = /proc;/home/*/.cache;/data/**/tmp\nexclude-files = *.tmp;Thumbs.db\nexclude-hidden = yes",
        );
        // Names: files by pattern (any case), hidden names, but a folder is not a file.
        assert!(
            r.excludes_name(b"a.TMP", false, 0)
                && r.excludes_name(b"thumbs.db", false, 0)
                && r.excludes_name(b".git", true, 0)
        );
        assert!(
            !r.excludes_name(b"a.tmp.d", false, 0)
                && !r.excludes_name(b"x.tmp", true, 0)
                && !r.excludes_name(b".", true, 0)
        );
        // Folder paths: whole paths, `*` stays in one folder, `**` crosses.
        assert!(
            r.excludes_folder(b"/proc")
                && r.excludes_folder(b"/home/ann/.cache")
                && r.excludes_folder(b"/data/a/b/tmp")
        );
        assert!(
            !r.excludes_folder(b"/proc2")
                && !r.excludes_folder(b"/home/ann/x/.cache")
                && !r.excludes_folder(b"/home/.cache")
        );
        // A path from a live change is out if it, or a folder above it, is.
        assert!(
            r.excludes_path(b"/proc/1/status", false, 0)
                && r.excludes_path(b"/home/ann/.cache/x/y.txt", false, 0)
        );
        assert!(
            r.excludes_path(b"/home/ann/.config", true, 0)
                && r.excludes_path(b"/home/ann/.config/a.txt", false, 0)
        );
        assert!(
            !r.excludes_path(b"/home/ann/notes.txt", false, 0) && !r.excludes_path(b"/home/ann", true, 0)
        );
        assert!(r.excludes_path(b"/data/x/tmp", true, 0) && !r.excludes_path(b"/data/x/tmpfile", false, 0));
        // include-only-files keeps only matching files, and every folder.
        let only = rules("include-only-files = *.rs;*.toml");
        assert!(
            !only.excludes_name(b"main.rs", false, 0)
                && only.excludes_name(b"main.c", false, 0)
                && !only.excludes_name(b"src", true, 0)
        );
        // Nothing set: nothing is out.
        assert!(!rules("").excludes_path(b"/anything/.hidden/x.tmp", false, 0));
    }

    /// A file pattern with a slash is for that place only, and a `#` in a name is no comment.
    #[test]
    fn a_file_pattern_can_be_a_whole_path() {
        let r = rules(
            "exclude-files = C:\\src\\a.txt;*.log;/home/*/b.txt # both kinds\nexclude-folder = D:\\src\\C#",
        );
        assert!(r.excludes_path(b"c:/SRC/a.txt", false, 0) && r.excludes_path(b"D:/x.log", false, 0));
        assert!(!r.excludes_path(b"C:/other/a.txt", false, 0) && !r.excludes_path(b"C:/src/a.txt", true, 0));
        assert!(r.excludes_path(b"/home/ann/b.txt", false, 0) && !r.excludes_path(b"/home/b.txt", false, 0));
        assert!(!r.excludes_path(b"/home/ann/B.txt", false, 0), "case counts, as for folders");
        assert!(r.excludes_folder(b"D:/src/C#") && !r.excludes_folder(b"D:/src/C"));
        assert!(!rules("exclude-files = C:\\a.txt").is_empty());
        assert!(rules("exclude-list = no\nexclude-files = C:\\a.txt").is_empty());
    }

    #[test]
    fn changes_for_excluded_paths_are_dropped_and_removals_pass() {
        let r = rules("exclude-folder = /skip\nexclude-files = *.log");
        let up = |p: &str, dir: bool| Change::Upsert {
            path: p.as_bytes().to_vec(),
            size: 1,
            mtime: 0,
            flags: if dir { FLAG_DIR } else { 0 },
            perm: Perm::OPEN,
            stamps: Stamps::default(),
        };
        let kept = r.filter_changes(&[
            up("/a/x.txt", false),
            up("/a/x.log", false),
            up("/skip", true),
            up("/skip/y.txt", false),
            Change::Remove { path: b"/skip/z".to_vec() },
        ]);
        assert_eq!(kept.len(), 2);
        assert!(
            matches!(&kept[0], Change::Upsert { path, .. } if path == b"/a/x.txt")
                && matches!(&kept[1], Change::Remove { .. })
        );
    }

    #[test]
    #[cfg(unix)]
    fn an_index_is_rebuilt_without_what_is_excluded_and_what_is_inside_it() {
        use crate::{IndexBuilder, NO_PARENT, QueryOptions};
        let mut b = IndexBuilder::new();
        let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
        let home = b.push(b"home", root, 0, 0, FLAG_DIR).unwrap();
        let cache = b.push(b".cache", home, 0, 0, FLAG_DIR).unwrap();
        b.push(b"junk.dat", cache, 5, 0, 0).unwrap();
        let docs = b.push(b"docs", home, 0, 0, FLAG_DIR).unwrap();
        b.push(b"a.txt", docs, 10, 0, 0).unwrap();
        b.push(b"a.tmp", docs, 10, 0, 0).unwrap();
        b.push(b"one.txt", docs, 10, 0, 0).unwrap();
        let proc = b.push(b"proc", root, 0, 0, FLAG_DIR).unwrap();
        b.push(b"status", proc, 1, 0, 0).unwrap();
        let idx = b.build();
        let names = |i: &crate::Index| {
            let mut v: Vec<String> =
                i.query("", &QueryOptions::default()).unwrap().iter().map(|&n| i.path_lossy(n)).collect();
            v.sort();
            v
        };
        assert_eq!(names(&idx.filtered(&rules(""))).len(), 10);
        let out = idx.filtered(&rules(
            "exclude-folder = /proc\nexclude-files = *.tmp;/home/docs/one.txt\nexclude-hidden = yes",
        ));
        assert_eq!(names(&out), ["/", "/home", "/home/docs", "/home/docs/a.txt"]);
        // Sizes and the rest of an entry survive the rebuild.
        assert_eq!(out.size(out.query("a.txt", &QueryOptions::default()).unwrap()[0]), 10);
    }

    /// The rules as on Windows: hidden is the hidden attribute.
    fn windows_rules(text: &str) -> Excludes {
        Excludes { by_attribute: true, ..Excludes::parse(text).unwrap() }
    }

    #[test]
    fn windows_folders_take_either_slash_and_any_case() {
        let r = windows_rules("exclude-folder = C:\\Windows;d:/Data/**/tmp\\;E:\\");
        assert_eq!(r.folders.len(), 3);
        assert!(
            r.excludes_folder(b"C:/Windows")
                && r.excludes_folder(b"c:\\WINDOWS")
                && r.excludes_folder(b"C:/windows")
                && r.excludes_folder(b"D:\\data\\x\\y\\TMP")
                && r.excludes_folder(b"e:/")
        );
        assert!(!r.excludes_folder(b"C:/Windows2") && !r.excludes_folder(b"C:/Program Files/Windows"));
        // A live change below an excluded folder, in the index's `/` spelling.
        assert!(
            r.excludes_path(b"C:/Windows/System32/a.dll", false, 0)
                && r.excludes_path(b"C:/windows", true, 0)
                && !r.excludes_path(b"C:/Users/ann/a.txt", false, 0)
        );
        // A drive letter alone, or a relative path after it, is not a folder.
        for bad in ["exclude-folder = C:", "exclude-folder = C:Windows"] {
            assert!(Excludes::parse(bad).is_err(), "{bad}");
        }
        // Unix folder patterns keep their case.
        assert!(!rules("exclude-folder = /Proc").excludes_folder(b"/proc"));
    }

    #[test]
    fn on_windows_hidden_and_system_are_attributes() {
        let r = windows_rules("exclude-hidden = yes\nexclude-system = yes");
        assert!(r.hidden && r.system && !r.is_empty() && r.needs_attributes());
        assert!(r.excludes_name(b"a.txt", false, attr::HIDDEN) && r.excludes_name(b"d", true, attr::SYSTEM));
        // A leading dot is not hidden on Windows, and an ordinary entry stays.
        assert!(
            !r.excludes_name(b".git", true, attr::DIRECTORY)
                && !r.excludes_name(b"a.txt", false, attr::ARCHIVE)
        );
        // Each rule alone.
        let hidden = windows_rules("exclude-hidden = yes");
        assert!(
            hidden.excludes_name(b"x", false, attr::HIDDEN)
                && !hidden.excludes_name(b"x", false, attr::SYSTEM)
        );
        let system = windows_rules("exclude-system = yes");
        assert!(
            system.excludes_name(b"x", false, attr::SYSTEM)
                && !system.excludes_name(b"x", false, attr::HIDDEN)
        );
        assert!(windows_rules("exclude-system = no").is_empty());
        // A live change carries the entry's attributes.
        let up = |p: &str, attrs: u32| Change::Upsert {
            path: p.as_bytes().to_vec(),
            size: 1,
            mtime: 0,
            flags: 0,
            perm: Perm::OPEN,
            stamps: Stamps { attrs, ..Stamps::default() },
        };
        let kept = r.filter_changes(&[
            up("C:/a/x.txt", attr::ARCHIVE),
            up("C:/a/h.txt", attr::HIDDEN | attr::ARCHIVE),
            up("C:/a/s.sys", attr::SYSTEM),
        ]);
        assert_eq!(kept.len(), 1);
        assert!(matches!(&kept[0], Change::Upsert { path, .. } if path == b"C:/a/x.txt"));
    }

    #[test]
    fn a_windows_index_is_rebuilt_without_what_is_excluded() {
        use crate::{IndexBuilder, NO_PARENT, QueryOptions};
        let mut b = IndexBuilder::new();
        let mut push = |name: &[u8], parent: u32, flags: u8, attrs: u32| {
            let stamps = Stamps { attrs, ..Stamps::default() };
            b.push_full(name, parent, 1, 0, flags, Perm::OPEN, stamps).unwrap()
        };
        let dir = attr::DIRECTORY;
        let root = push(b"C:/", NO_PARENT, FLAG_DIR, dir | attr::HIDDEN | attr::SYSTEM);
        let windows = push(b"Windows", root, FLAG_DIR, dir);
        push(b"notepad.exe", windows, 0, attr::ARCHIVE);
        let users = push(b"Users", root, FLAG_DIR, dir);
        let data = push(b"AppData", users, FLAG_DIR, dir | attr::HIDDEN);
        push(b"inside.txt", data, 0, attr::ARCHIVE);
        push(b".config", users, FLAG_DIR, dir);
        push(b"pagefile.sys", root, 0, attr::HIDDEN | attr::SYSTEM);
        push(b"boot.ini", root, 0, attr::SYSTEM);
        push(b"a.txt", users, 0, attr::ARCHIVE);
        let idx = b.build();
        let names = |i: &crate::Index| {
            let mut v: Vec<String> = i
                .query("", &QueryOptions::default())
                .unwrap()
                .iter()
                .map(|&n| String::from_utf8_lossy(&i.lookup_path(n)).into_owned())
                .collect();
            v.sort();
            v
        };
        let out = idx.filtered(&windows_rules("exclude-folder = c:\\windows\nexclude-hidden = yes"));
        assert_eq!(names(&out), ["C:/", "C:/Users", "C:/Users/.config", "C:/Users/a.txt", "C:/boot.ini"]);
        let out = idx.filtered(&windows_rules("exclude-system = yes"));
        assert!(!names(&out).iter().any(|n| n.ends_with(".sys") || n.ends_with(".ini")));
        assert!(names(&out).contains(&"C:/Users/AppData/inside.txt".to_string()));
    }
}
