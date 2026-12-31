//! The fields the Linux service's index keeps and the orders it keeps ready (Options > Indexes), from its config file:
//! `index-size = no`, `index-date-modified = no`, `index-date-created = no`, `index-date-accessed = no`,
//! `index-attributes = no` and `fast-sort = size, date-modified`; and what it remembers of changes: `journal = no`,
//! `journal-max-size = KB` and `recent-changes = no`; and the file lists whose entries it has too,
//! `file-list = PATH`, one line each. The Windows backend reads the same keys itself.

use crate::{SortKey, omit};

/// The keys `FieldSettings::parse` reads.
pub const KEYS: [&str; 10] = [
    "index-size",
    "index-date-modified",
    "index-date-created",
    "index-date-accessed",
    "index-attributes",
    "fast-sort",
    "journal",
    "journal-max-size",
    "recent-changes",
    "file-list",
];

/// The most file lists the index takes.
const MAX_LISTS: usize = 100;

#[derive(Debug, Clone, PartialEq, Eq, Default)]
pub struct FieldSettings {
    /// What the index leaves out (`omit`): read from the disk when a search, a sort or a row asks for it.
    pub omit: u8,
    /// The orders kept for broad searches; `None` (no `fast-sort` line) keeps every one. `none` keeps none.
    pub fast_sorts: Option<Vec<SortKey>>,
    /// `journal = no`: no Index Journal is kept.
    pub no_journal: bool,
    /// `journal-max-size`, in bytes; `None` is the default size.
    pub journal_max: Option<usize>,
    /// `recent-changes = no`: entries are not marked with when they last changed, so `rc:` finds nothing.
    pub no_recent: bool,
    /// The file lists in the index (docs/decisions/0018), each once.
    pub file_lists: Vec<String>,
}

impl FieldSettings {
    /// Reads its lines of the config file; the other lines are other readers'. A mistake names its line.
    pub fn parse(text: &str) -> Result<Self, String> {
        let mut out = Self::default();
        for (n, line) in text.lines().enumerate() {
            let line = crate::without_comment(line);
            let Some((key, value)) = line.split_once('=') else { continue };
            let (key, value) = (key.trim(), value.trim());
            if !KEYS.contains(&key) {
                continue;
            }
            let bad = |what: &str| format!("line {}: `{value}` is not {what}", n + 1);
            let yes = || match value {
                "yes" | "true" | "1" => Ok(true),
                "no" | "false" | "0" => Ok(false),
                _ => Err(bad("yes or no")),
            };
            let field = match key {
                "index-size" => omit::SIZE,
                "index-date-modified" => omit::MODIFIED,
                "index-date-created" => omit::CREATED,
                "index-date-accessed" => omit::ACCESSED,
                "index-attributes" => omit::ATTRIBUTES,
                "file-list" => {
                    let path = std::path::Path::new(value);
                    let plain =
                        |c| matches!(c, std::path::Component::RootDir | std::path::Component::Normal(_));
                    if !value.starts_with('/') || value == "/" || !path.components().all(plain) {
                        return Err(bad("the full path of a file list"));
                    }
                    if !out.file_lists.iter().any(|had| had == value) {
                        out.file_lists.push(value.to_owned());
                    }
                    if out.file_lists.len() > MAX_LISTS {
                        return Err(format!("line {}: more than {MAX_LISTS} file lists", n + 1));
                    }
                    continue;
                }
                "journal" => {
                    out.no_journal = !yes()?;
                    continue;
                }
                "recent-changes" => {
                    out.no_recent = !yes()?;
                    continue;
                }
                "journal-max-size" => {
                    let kb = value.parse::<usize>().ok().filter(|kb| (64..=1 << 20).contains(kb));
                    out.journal_max = Some(kb.ok_or_else(|| bad("a size from 64 to 1048576 KB"))? << 10);
                    continue;
                }
                _ => {
                    let mut sorts = Vec::new();
                    for name in value.split([',', ';']).map(str::trim).filter(|n| !matches!(*n, "" | "none"))
                    {
                        let key = match name {
                            "size" => SortKey::Size,
                            "extension" => SortKey::Extension,
                            "date-modified" => SortKey::Modified,
                            "date-created" => SortKey::Created,
                            "date-accessed" => SortKey::Accessed,
                            "attributes" => SortKey::Attributes,
                            _ => return Err(format!("line {}: `{name}` is not a fast sort", n + 1)),
                        };
                        if !sorts.contains(&key) {
                            sorts.push(key);
                        }
                    }
                    out.fast_sorts = Some(sorts);
                    continue;
                }
            };
            if yes()? {
                out.omit &= !field;
            } else {
                out.omit |= field;
            }
        }
        Ok(out)
    }

    /// Whether the order for `key` may be kept. The page has no box for date changed and date recently changed: theirs
    /// always is.
    pub fn keeps_order(&self, key: SortKey) -> bool {
        matches!(key, SortKey::Changed | SortKey::RecentlyChanged)
            || self.fast_sorts.as_ref().is_none_or(|sorts| sorts.contains(&key))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_fields_and_fast_sorts_are_read_and_mistakes_are_named() {
        assert_eq!(FieldSettings::parse("http-port = 1\n").unwrap(), FieldSettings::default());
        assert!(FieldSettings::default().keeps_order(SortKey::Size));
        let text = "index-size = no\nindex-date-created=0 # small\nindex-attributes = no\nindex-attributes = yes\n\
                    fast-sort = size, date-modified; size\n";
        let read = FieldSettings::parse(text).unwrap();
        assert_eq!(read.omit, omit::SIZE | omit::CREATED);
        assert_eq!(read.fast_sorts, Some(vec![SortKey::Size, SortKey::Modified]));
        assert!(read.keeps_order(SortKey::Modified) && read.keeps_order(SortKey::Changed));
        assert!(!read.keeps_order(SortKey::Extension));
        let none = FieldSettings::parse("fast-sort = none").unwrap();
        assert!(none.fast_sorts == Some(Vec::new()) && !none.keeps_order(SortKey::Size));
        assert_eq!(
            FieldSettings::parse("\nindex-size = maybe").unwrap_err(),
            "line 2: `maybe` is not yes or no"
        );
        assert_eq!(
            FieldSettings::parse("fast-sort = title").unwrap_err(),
            "line 1: `title` is not a fast sort"
        );
        let changes =
            FieldSettings::parse("journal = no\njournal-max-size = 128\nrecent-changes = no").unwrap();
        assert!(changes.no_journal && changes.no_recent && changes.journal_max == Some(128 << 10));
        let lists =
            "file-list = /home/a/one.efu\nfile-list = /mnt/disk 2/two.txt\nfile-list = /home/a/one.efu\n";
        assert_eq!(
            FieldSettings::parse(lists).unwrap().file_lists,
            ["/home/a/one.efu", "/mnt/disk 2/two.txt"]
        );
        for wrong in ["one.efu", "/", "", "/home/../etc/one.efu"] {
            assert_eq!(
                FieldSettings::parse(&format!("file-list = {wrong}")).unwrap_err(),
                format!("line 1: `{wrong}` is not the full path of a file list")
            );
        }
        assert!(
            FieldSettings::parse(&(0..=MAX_LISTS).map(|n| format!("file-list = /{n}\n")).collect::<String>())
                .is_err()
        );
        for size in ["63", "1048577", "big"] {
            assert_eq!(
                FieldSettings::parse(&format!("journal-max-size = {size}")).unwrap_err(),
                format!("line 1: `{size}` is not a size from 64 to 1048576 KB")
            );
        }
    }
}
