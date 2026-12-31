//! `.metadata.efu`: a file list kept beside files to give them property values, as Everything reads it. Its first
//! column is `Filename`, relative to the folder the metadata file is in (no `..`, no absolute paths); the other columns
//! are property names (`Title`, `Tags`, `Comment`, `Width`...). A file's values come from the metadata file in its own
//! folder, then from the ones in the folders above, nearest first for each property, and they replace what was read
//! from the file itself. A row or column given twice keeps the last one.

use std::collections::{HashMap, HashSet};

use super::PropNum;
#[cfg(test)]
use super::PropText;
use super::Props;

/// The name the metadata file has in every folder.
pub const FILE_NAME: &str = ".metadata.efu";
/// The most of a metadata file that is read.
pub const MAX_BYTES: usize = 16 << 20;
const MAX_ROWS: usize = 200_000;
/// The longest line that is read, and the most columns that are looked at.
const MAX_LINE: usize = 256 << 10;
const MAX_COLUMNS: usize = 1024;
/// The most memory the rows of one file take: short names and values take many times their length.
const MAX_HEAP: usize = 128 << 20;
/// What a row and a value take besides their text.
const ROW: usize = 160;
const VALUE: usize = 40;

pub use super::Field;

/// The property a column heading names, as `super::field_named` reads it, when a list can give it: text, a number kept
/// as it is written (a count, pixels, hertz), or one whose form Everything's author gives (forum thread 16866): a length,
/// Date Taken, a frame rate, a rating. `None` for other columns. Hashes are among those on purpose: a hash shown here is
/// one worked out from the file.
pub fn field(heading: &str) -> Option<Field> {
    match super::field_named(heading)? {
        Field::Num(num) if !written(num) && !num.set(&mut Props::default(), 1) => None,
        field => Some(field),
    }
}

/// Whether a list writes `num` in a form of its own, which `set` reads.
fn written(num: PropNum) -> bool {
    matches!(num, PropNum::Length | PropNum::DateTaken | PropNum::FrameRate | PropNum::Rating)
}

/// A duration in milliseconds, from a count of 100 ns (digits alone) or `[[[d:]hh:]mm:]ss[.sssssss]`.
fn duration_ms(text: &str) -> Option<u64> {
    if !text.contains([':', '.']) {
        return text.parse::<u64>().ok().map(|ticks| ticks / 10_000);
    }
    let (whole, fraction) = text.split_once('.').unwrap_or((text, ""));
    let parts: Vec<&str> = whole.split(':').collect();
    if parts.len() > 4 || !fraction.bytes().all(|c| c.is_ascii_digit()) {
        return None;
    }
    let mut seconds = 0u64;
    for (part, unit) in parts.iter().rev().zip([1u64, 60, 3600, 86_400]) {
        seconds = seconds.checked_add(part.parse::<u32>().ok().map(u64::from)?.checked_mul(unit)?)?;
    }
    let thousandths = format!("{fraction:0<3}")[..3].parse::<u64>().ok()?;
    seconds.checked_mul(1000)?.checked_add(thousandths)
}

/// A row's name as it is looked up: `/` between folders, no `./` or trailing slash; folded on Windows, where names
/// differ only in case are the same file. `None` for a name that leaves the folder or is not relative.
pub fn key(name: &str) -> Option<String> {
    let slashed = name.trim().replace('\\', "/");
    if slashed.starts_with('/') || slashed.as_bytes().get(1) == Some(&b':') {
        return None;
    }
    let mut parts = Vec::new();
    for part in slashed.split('/') {
        match part {
            "" | "." => {}
            ".." => return None,
            part => parts.push(part),
        }
    }
    if parts.is_empty() {
        return None;
    }
    let joined = parts.join("/");
    Some(if cfg!(windows) { joined.to_lowercase() } else { joined })
}

/// A full path as a user values file is looked up: `/` between folders, no trailing slash, folded on Windows. `None`
/// for a path that is not absolute.
pub fn full_key(path: &str) -> Option<String> {
    let slashed = path.trim().replace('\\', "/");
    let absolute = slashed.starts_with('/') || slashed.as_bytes().get(1) == Some(&b':');
    if !absolute || slashed.split('/').any(|part| part == "..") {
        return None;
    }
    let trimmed = slashed.trim_end_matches('/');
    let trimmed = if trimmed.is_empty() || trimmed.ends_with(':') { slashed.as_str() } else { trimmed };
    Some(if cfg!(windows) { trimmed.to_lowercase() } else { trimmed.to_string() })
}

/// One metadata file, read.
#[derive(Debug, Default, Clone, PartialEq, Eq)]
pub struct Metadata {
    rows: HashMap<String, Vec<(Field, Box<str>)>>,
    /// The names as the file writes them (`/` between folders), for finding the entries they name.
    written: Vec<String>,
    /// About what they take in memory.
    heap: usize,
}

impl Metadata {
    /// Reads the text of a metadata file. A file without a `Filename` heading, or past `MAX_BYTES`, gives nothing.
    pub fn parse(bytes: &[u8]) -> Metadata {
        Self::parse_keyed(bytes, key)
    }

    /// Reads a user values file (Everything's `property_user_values`): the same list, its `Filename` column holding
    /// full paths. Look rows up with `get_path`.
    pub fn parse_full_paths(bytes: &[u8]) -> Metadata {
        Self::parse_keyed(bytes, full_key)
    }

    fn parse_keyed(bytes: &[u8], key: fn(&str) -> Option<String>) -> Metadata {
        let mut out = Metadata::default();
        if bytes.len() > MAX_BYTES {
            return out;
        }
        let text = String::from_utf8_lossy(bytes);
        let mut lines = text.trim_start_matches('\u{feff}').lines();
        let header = lines.next().filter(|line| line.len() <= MAX_LINE).unwrap_or("");
        let header = crate::filelist::csv_fields(header);
        let named = header.iter().position(|h| h.trim().eq_ignore_ascii_case("filename"));
        let Some(name_at) = named else { return out };
        let columns: Vec<Option<Field>> = header.iter().take(MAX_COLUMNS).map(|h| field(h)).collect();
        for line in lines.take(MAX_ROWS).filter(|line| line.len() <= MAX_LINE) {
            let cells = crate::filelist::csv_fields(line);
            let Some(name) = cells.get(name_at).and_then(|n| key(n)) else { continue };
            // A property named twice keeps the later column.
            let mut values: Vec<(Field, Box<str>)> = Vec::new();
            for (column, value) in columns.iter().zip(&cells) {
                let Some(column) = column else { continue };
                let value = value.trim();
                if value.is_empty() {
                    continue;
                }
                values.retain(|(f, _)| f != column);
                values.push((*column, value.into()));
            }
            let written = cells[name_at].trim().replace('\\', "/");
            out.heap += ROW + name.len() + written.len();
            out.heap += values.iter().map(|(_, value)| VALUE + value.len()).sum::<usize>();
            if out.heap > MAX_HEAP {
                break;
            }
            out.written.push(written);
            // A file named twice keeps the later row.
            out.rows.insert(name, values);
        }
        out
    }

    /// About what the rows take in memory.
    pub fn heap_bytes(&self) -> usize {
        self.heap
    }

    pub fn is_empty(&self) -> bool {
        self.rows.is_empty()
    }

    /// The names of the rows as written, with `/` between folders (full paths in a user values file).
    pub fn written(&self) -> &[String] {
        &self.written
    }

    /// The values a user values file gives for the file at `path`.
    pub fn get_path(&self, path: &str) -> Option<&[(Field, Box<str>)]> {
        self.rows.get(&full_key(path)?).map(Vec::as_slice)
    }

    /// The values given for `name`, relative to the metadata file's folder.
    pub fn get(&self, name: &str) -> Option<&[(Field, Box<str>)]> {
        self.rows.get(&key(name)?).map(Vec::as_slice)
    }
}

/// Sets `field` to `value` in `props`; `false` when the value does not fit it (a number that is not one).
pub fn set(props: &mut Props, field: Field, value: &str) -> bool {
    match field {
        Field::Text(text) => {
            *text.slot(props) = Some(value.into());
            true
        }
        Field::Num(num) if written(num) => set_written(props, num, value.trim()).is_some(),
        Field::Num(num) => value.trim().parse::<i128>().is_ok_and(|n| num.set(props, n)),
    }
}

fn set_written(props: &mut Props, num: PropNum, value: &str) -> Option<()> {
    match num {
        PropNum::Length => props.length_ms = duration_ms(value)?,
        PropNum::DateTaken => props.date_taken = Some(crate::filelist::filetime(value)).filter(|&t| t > 0)?,
        PropNum::FrameRate => {
            let rate = value.parse::<f64>().ok().filter(|r| (0.0..=1_000_000.0).contains(r))?;
            props.frame_rate = (rate * 1000.0).round() as _;
        }
        PropNum::Rating => props.rating = value.parse().ok().filter(|r| (1..=99).contains(r))?,
        _ => return None,
    }
    Some(())
}

/// Puts the values the metadata files give into `props`. `found` holds, nearest folder first, each metadata file
/// above the file with the file's name relative to that folder. Returns whether any value was set.
pub fn overlay<'a>(props: &mut Props, found: impl IntoIterator<Item = (&'a Metadata, &'a str)>) -> bool {
    let mut done: HashSet<Field> = HashSet::new();
    let mut any = false;
    for (metadata, name) in found {
        for (field, value) in metadata.get(name).unwrap_or_default() {
            if !done.contains(field) && set(props, *field, value) {
                done.insert(*field);
                any = true;
            }
        }
    }
    any
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn user_values_are_looked_up_by_full_path() {
        let list = Metadata::parse_full_paths(
            br"Filename,Tags,Title
C:\Photos\picture1.jpg,beach;sunny,One
/home/a/b.txt,rain,
relative.txt,x,y
C:\Photos\,folder tag,
",
        );
        let tags = |path: &str| {
            list.get_path(path)
                .and_then(|values| values.iter().find(|(f, _)| *f == Field::Text(PropText::Keywords)))
                .map(|(_, v)| v.to_string())
        };
        assert_eq!(tags("C:/Photos/picture1.jpg").as_deref(), Some("beach;sunny"));
        assert_eq!(tags("/home/a/b.txt").as_deref(), Some("rain"));
        assert_eq!(tags(r"C:\Photos").as_deref(), Some("folder tag"));
        assert_eq!(tags("relative.txt"), None);
        #[cfg(windows)]
        assert_eq!(tags(r"c:\PHOTOS\Picture1.JPG").as_deref(), Some("beach;sunny"));
    }

    #[test]
    fn headings_name_properties_in_any_form() {
        assert_eq!(field("Title"), Some(Field::Text(PropText::Title)));
        assert_eq!(field("Album Artist"), Some(Field::Text(PropText::AlbumArtist)));
        assert_eq!(field("tags"), Some(Field::Text(PropText::Keywords)));
        assert_eq!(field("Width"), Some(Field::Num(PropNum::Width)));
        assert_eq!(field("Rating"), Some(Field::Num(PropNum::Rating)));
        // The headings of Everything's own list.
        for heading in [
            "Length",
            "Date Taken",
            "Frame Rate",
            "Audio Sample Rate",
            "Audio Channels",
            "Audio Bits Per Sample",
            "Bit Depth",
            "Width",
            "Height",
            "Year",
            "Track",
            "Tags",
            "Authors",
        ] {
            assert!(field(heading).is_some(), "{heading}");
        }
        // Worked out from others, in units a list does not say, or a hash this program did not work out: not taken.
        for heading in ["Aspect Ratio", "F-Stop", "Latitude", "MD5", "SHA256", "CRC32"] {
            assert_eq!(field(heading), None, "{heading}");
        }
        assert_eq!(field("Filename"), None);
        assert_eq!(field("Size"), None);
    }

    #[test]
    fn lengths_dates_rates_and_ratings_are_read_as_everything_writes_them() {
        let list = Metadata::parse(
            b"Filename,Length,Date Taken,Frame Rate,Rating\n\
              ticks.mp4,2255000000,132537600000000000,23.976,75\n\
              clock.mp4,1:02:03.5,2026-09-23T21:31:00,25,1\n\
              wrong.mp4,1:2:3:4:5,yesterday,-1,100\n",
        );
        let of = |name: &str| {
            let mut p = Props::default();
            let any = overlay(&mut p, [(&list, name)]);
            (any, p.length_ms, p.date_taken, p.frame_rate, p.rating)
        };
        assert_eq!(of("ticks.mp4"), (true, 225_500, 132_537_600_000_000_000, 23_976, 75));
        let evening = crate::props::filetime_of(2026, 9, 23, 21, 31, 0);
        assert_eq!(of("clock.mp4"), (true, 3_723_500, evening, 25_000, 1));
        assert_eq!(of("wrong.mp4"), (false, 0, 0, 0, 0));
        for (text, ms) in [("90.25", 90_250), ("2:00:00:00.0000001", 172_800_000), ("0:07.123456", 7_123)] {
            assert_eq!(duration_ms(text), Some(ms), "{text}");
        }
        for text in ["", ":", "1:", "a:1", "1.x", "-5", "99999999999:0"] {
            assert_eq!(duration_ms(text), None, "{text}");
        }
        let rated = Props { rating: 75, ..Props::default() };
        assert_eq!(PropNum::Rating.get(&rated), Some(4), "stars");
    }

    #[test]
    fn names_are_relative_to_the_metadata_files_folder() {
        assert_eq!(key("a.txt").as_deref(), Some("a.txt"));
        assert_eq!(key(".\\sub\\b.txt").as_deref(), Some("sub/b.txt"));
        assert_eq!(key("sub/").as_deref(), Some("sub"));
        assert_eq!(key("../up.txt"), None);
        assert_eq!(key("sub/../../up.txt"), None);
        assert_eq!(key("C:\\abs.txt"), None);
        assert_eq!(key("/abs.txt"), None);
        assert_eq!(key(""), None);
    }

    #[test]
    fn the_last_row_and_column_win_and_nearer_files_come_first() {
        let near = Metadata::parse(
            b"\xef\xbb\xbfFilename,Title,Tags,Width,Title\r\n\
              \"song.mp3\",First,\"rock;live\",640,Second\r\n\
              \"sub\\photo.jpg\",,,800,\r\n\
              \"song.mp3\",Third,\"jazz\",,\r\n\
              \"../outside.txt\",Nope,,,\r\n\
              \"wide.png\",,,not a number,\r\n",
        );
        assert_eq!(near.get("song.mp3").unwrap().len(), 2, "the later row replaces the earlier");
        assert!(near.get("../outside.txt").is_none());
        let far = Metadata::parse(b"Filename,Comment,Title\nmusic/song.mp3,From above,Far title\n");
        let mut props = Props { title: Some("read from the file".into()), ..Props::default() };
        assert!(overlay(&mut props, [(&near, "song.mp3"), (&far, "music/song.mp3")]));
        assert_eq!(props.title.as_deref(), Some("Third"), "the nearest file's value, over the file's own");
        assert_eq!(props.keywords.as_deref(), Some("jazz"));
        assert_eq!(props.comment.as_deref(), Some("From above"), "a property the nearer file does not give");
        let mut photo = Props::default();
        assert!(overlay(&mut photo, [(&near, "SUB/photo.jpg")]) == cfg!(windows));
        let mut wide = Props::default();
        assert!(!overlay(&mut wide, [(&near, "wide.png")]), "a number that is not one sets nothing");
        assert!(Metadata::parse(b"Name,Title\na,b\n").is_empty(), "no Filename heading, no rows");
    }

    /// Columns without end, lines without end and rows of short values are not kept without end.
    #[test]
    fn a_small_file_does_not_take_much_memory_or_time() {
        let rows: String = (0..50_000).map(|n| format!("{n:x}\n")).collect();
        let list = Metadata::parse(format!("Filename{}\n{rows}", ",Title".repeat(40_000)).as_bytes());
        assert_eq!(list.rows.len(), 50_000);
        let commas = ",".repeat(MAX_LINE);
        assert!(Metadata::parse(format!("Filename{commas}\na\n").as_bytes()).is_empty());
        let list = Metadata::parse(format!("Filename,Title\na{commas}\nb,B\n").as_bytes());
        assert!(list.get("a").is_none() && list.get("b").is_some());
        // Forty values of a letter in each row.
        let names =
            crate::props::ALL_TEXT.iter().take(40).map(|text| format!("{text:?}")).collect::<Vec<_>>();
        let row = format!("a{}\n", ",x".repeat(40)).repeat(100_000);
        let list = Metadata::parse(format!("Filename,{}\n{row}", names.join(",")).as_bytes());
        assert_eq!(list.get("a").unwrap().len(), 40);
        assert!(list.heap_bytes() > MAX_HEAP && list.written.len() < 100_000);
    }
}
