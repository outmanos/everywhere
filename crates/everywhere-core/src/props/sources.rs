//! Property values kept outside a file's contents, as Everything gathers them: the `\005SummaryInformation` stream
//! (an OLE property set), a folder's `desktop.ini`, and the text of a named stream mapped to a property.
//!
//! All of them are untrusted data: every read is bounded, every offset and count is checked.

use super::{Field, Props, clean, latin1, utf16};

/// The most of a stream or `desktop.ini` that is read.
pub const MAX_BYTES: usize = 64 * 1024;
/// The name of the summary information stream (its first character is U+0005).
pub const SUMMARY_STREAM: &str = "\u{5}SummaryInformation";
/// The property set the summary information holds (FMTID_SummaryInformation), and the `desktop.ini` section for it.
const SUMMARY_FMTID: [u8; 16] =
    [0xE0, 0x85, 0x9F, 0xF2, 0xF9, 0x4F, 0x68, 0x10, 0xAB, 0x91, 0x08, 0x00, 0x2B, 0x27, 0xB3, 0xD9];
const SUMMARY_SECTION: &str = "{F29F85E0-4FF9-1068-AB91-08002B27B3D9}";
const MAX_PROPERTIES: usize = 1024;

/// The most of one value's text that is read: far more than a property keeps, and hundreds of values can name the same.
const MAX_TEXT: usize = 4096;

/// How a named stream's text is written (Everything's `property_alternate_data_stream_wchar`, `_ansi`, `_utf8`).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum StreamText {
    Wide,
    Ansi,
    Utf8,
}

/// A stream's bytes as text: a byte-order mark is honored; ANSI is read as Latin-1.
pub fn stream_text(bytes: &[u8], how: StreamText) -> String {
    let bytes = &bytes[..bytes.len().min(MAX_BYTES)];
    let text = match how {
        StreamText::Wide => utf16(bytes.strip_prefix(&[0xFF, 0xFE]).unwrap_or(bytes), false),
        StreamText::Utf8 => {
            String::from_utf8_lossy(bytes.strip_prefix(b"\xEF\xBB\xBF").unwrap_or(bytes)).into_owned()
        }
        StreamText::Ansi => latin1(bytes),
    };
    text.trim_end_matches('\0').trim().to_string()
}

/// A value in the summary information, by its property id: text or a number.
enum Value {
    Text(String),
    Int(i64),
    Time(i64),
}

fn u16_at(b: &[u8], at: usize) -> Option<u16> {
    Some(u16::from_le_bytes(b.get(at..at.checked_add(2)?)?.try_into().ok()?))
}

fn u32_at(b: &[u8], at: usize) -> Option<u32> {
    Some(u32::from_le_bytes(b.get(at..at.checked_add(4)?)?.try_into().ok()?))
}

fn u64_at(b: &[u8], at: usize) -> Option<u64> {
    Some(u64::from_le_bytes(b.get(at..at.checked_add(8)?)?.try_into().ok()?))
}

/// The properties of a `\005SummaryInformation` stream: title, subject, author, keywords, comments, last author, the
/// editing time, the printed, created and saved dates, page and word counts and the program's name. `None` when the
/// bytes are not such a property set.
pub fn summary_information(bytes: &[u8]) -> Option<Props> {
    let b = &bytes[..bytes.len().min(MAX_BYTES)];
    if u16_at(b, 0)? != 0xFFFE || u32_at(b, 24)? == 0 || b.get(28..44)? != SUMMARY_FMTID {
        return None;
    }
    let section = u32_at(b, 44)? as usize;
    let count = u32_at(b, section.checked_add(4)?)? as usize;
    let mut code_page = 1252u16;
    let mut values = Vec::new();
    for k in 0..count.min(MAX_PROPERTIES) {
        let entry = section.checked_add(8 + k * 8)?;
        let (id, offset) = (u32_at(b, entry)?, u32_at(b, entry + 4)? as usize);
        let Some(at) = section.checked_add(offset) else { continue };
        let Some(kind) = u16_at(b, at) else { continue };
        let data = at + 4;
        let value = match kind {
            // VT_I2, VT_I4, VT_UI4
            2 => u16_at(b, data).map(|v| Value::Int(i64::from(v as i16))),
            3 => u32_at(b, data).map(|v| Value::Int(i64::from(v as i32))),
            19 => u32_at(b, data).map(|v| Value::Int(i64::from(v))),
            // VT_LPSTR: a byte count, then text in the set's code page.
            30 => u32_at(b, data).and_then(|n| {
                let raw = b.get(data + 4..(data + 4).checked_add(n as usize)?)?;
                let raw = &raw[..raw.len().min(MAX_TEXT)];
                Some(Value::Text(match code_page {
                    1200 => utf16(raw, false),
                    65001 => String::from_utf8_lossy(raw).into_owned(),
                    _ => latin1(raw),
                }))
            }),
            // VT_LPWSTR: a count of UTF-16 units.
            31 => u32_at(b, data).and_then(|n| {
                let raw = b.get(data + 4..(data + 4).checked_add((n as usize).checked_mul(2)?)?)?;
                let raw = &raw[..raw.len().min(MAX_TEXT)];
                Some(Value::Text(utf16(raw, false)))
            }),
            // VT_FILETIME
            64 => u64_at(b, data).map(|v| Value::Time(v as i64)),
            _ => None,
        };
        match (id, value) {
            (1, Some(Value::Int(page))) => code_page = page as u16,
            (id, Some(value)) => values.push((id, value)),
            _ => {}
        }
    }
    let mut p = Props::default();
    for (id, value) in values {
        match (id, value) {
            (2, Value::Text(t)) => p.title = clean(&t),
            (3, Value::Text(t)) => p.subject = clean(&t),
            (4, Value::Text(t)) => p.authors = clean(&t),
            (5, Value::Text(t)) => p.keywords = clean(&t),
            (6, Value::Text(t)) => p.comment = clean(&t),
            (8, Value::Text(t)) => p.last_author = clean(&t),
            (18, Value::Text(t)) => p.software = clean(&t),
            // The editing time is a span in 100 ns units, stored as a FILETIME.
            (10, Value::Time(t)) if t > 0 => p.total_editing_time_ms = (t / 10_000) as u64,
            (11, Value::Time(t)) if t > 0 => p.date_printed = t,
            (12, Value::Time(t)) if t > 0 => p.date_content_created = t,
            (13, Value::Time(t)) if t > 0 => p.date_saved = t,
            (14, Value::Int(n)) if n > 0 => p.page_count = n as u32,
            (15, Value::Int(n)) if n > 0 => p.word_count = n as u32,
            _ => {}
        }
    }
    Some(p)
}

/// The properties a folder's `desktop.ini` sets in its summary information section (`[{F29F85E0-...}]`, lines
/// `Prop2 = 31,Title`): title, subject, author, keywords and comments. UTF-16 with a byte-order mark, UTF-8, or ANSI.
pub fn desktop_ini(bytes: &[u8]) -> Props {
    let b = &bytes[..bytes.len().min(MAX_BYTES)];
    let text = if let Some(rest) = b.strip_prefix(&[0xFF, 0xFE]) {
        utf16(rest, false)
    } else if let Some(rest) = b.strip_prefix(b"\xEF\xBB\xBF") {
        String::from_utf8_lossy(rest).into_owned()
    } else {
        match std::str::from_utf8(b) {
            Ok(text) => text.to_string(),
            Err(_) => latin1(b),
        }
    };
    let mut p = Props::default();
    let mut in_summary = false;
    for line in text.lines() {
        let line = line.trim();
        if line.starts_with(';') || line.is_empty() {
            continue;
        }
        if line.starts_with('[') {
            in_summary = line.trim_matches(|c| c == '[' || c == ']').eq_ignore_ascii_case(SUMMARY_SECTION);
            continue;
        }
        let Some((key, value)) = line.split_once('=') else { continue };
        if !in_summary {
            continue;
        }
        let Some(id) = key.trim().strip_prefix("Prop").or_else(|| key.trim().strip_prefix("prop")) else {
            continue;
        };
        // `31,text`: the value's type (31 is a string), then the value.
        let Some(("31", value)) = value.trim().split_once(',').map(|(t, v)| (t.trim(), v)) else { continue };
        let slot = match id.trim() {
            "2" => &mut p.title,
            "3" => &mut p.subject,
            "4" => &mut p.authors,
            "5" => &mut p.keywords,
            "6" => &mut p.comment,
            _ => continue,
        };
        *slot = clean(value);
    }
    p
}

/// Everything's `property_alternate_data_stream_*` setting: `Comment=Comment;Tags=My tags`, each a property and the
/// stream that holds its value. Unknown properties and empty stream names are left out.
pub fn stream_map(text: &str) -> Vec<(Field, String)> {
    text.split(';')
        .filter_map(|pair| {
            let (name, stream) = pair.split_once('=')?;
            let stream = stream.trim();
            let field = super::metadata::field(name.trim())?;
            (!stream.is_empty() && !stream.contains(['\\', '/', ':'])).then(|| (field, stream.to_string()))
        })
        .collect()
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::props::{PropNum, PropText};

    /// A summary information stream as Windows writes it: one section with a code page and the given properties.
    fn property_set(props: &[(u32, u16, Vec<u8>)]) -> Vec<u8> {
        let mut out = vec![0xFE, 0xFF, 0, 0, 5, 1, 2, 0];
        out.extend_from_slice(&[0; 16]);
        out.extend_from_slice(&1u32.to_le_bytes());
        out.extend_from_slice(&SUMMARY_FMTID);
        out.extend_from_slice(&48u32.to_le_bytes());
        let mut all = vec![(1u32, 2u16, 1252u16.to_le_bytes().to_vec())];
        all.extend(props.iter().cloned());
        let mut body = Vec::new();
        let mut table = Vec::new();
        let header = 8 + all.len() * 8;
        for (id, kind, data) in &all {
            table.extend_from_slice(&id.to_le_bytes());
            table.extend_from_slice(&((header + body.len()) as u32).to_le_bytes());
            body.extend_from_slice(&kind.to_le_bytes());
            body.extend_from_slice(&[0, 0]);
            body.extend_from_slice(data);
            while body.len() % 4 != 0 {
                body.push(0);
            }
        }
        out.extend_from_slice(&((header + body.len()) as u32).to_le_bytes());
        out.extend_from_slice(&(all.len() as u32).to_le_bytes());
        out.extend_from_slice(&table);
        out.extend_from_slice(&body);
        out
    }

    fn lpstr(text: &str) -> Vec<u8> {
        let mut out = ((text.len() + 1) as u32).to_le_bytes().to_vec();
        out.extend_from_slice(text.as_bytes());
        out.push(0);
        out
    }

    fn lpwstr(text: &str) -> Vec<u8> {
        let units: Vec<u16> = text.encode_utf16().chain([0]).collect();
        let mut out = (units.len() as u32).to_le_bytes().to_vec();
        units.iter().for_each(|u| out.extend_from_slice(&u.to_le_bytes()));
        out
    }

    #[test]
    fn summary_information_gives_the_document_properties() {
        let saved: i64 = 133_000_000_000_000_000;
        let bytes = property_set(&[
            (2, 30, lpstr("Quarterly report")),
            (3, 31, lpwstr("Numbers \u{e9}t\u{e9}")),
            (4, 30, lpstr("Ann")),
            (5, 30, lpstr("budget;draft")),
            (6, 30, lpstr("first pass")),
            (13, 64, saved.to_le_bytes().to_vec()),
            (14, 3, 12u32.to_le_bytes().to_vec()),
            (18, 30, lpstr("Writer")),
            (99, 30, lpstr("unknown id")),
        ]);
        let p = summary_information(&bytes).expect("a summary information set");
        assert_eq!(PropText::Title.get(&p), Some("Quarterly report"));
        assert_eq!(PropText::Subject.get(&p), Some("Numbers \u{e9}t\u{e9}"));
        assert_eq!(PropText::Authors.get(&p), Some("Ann"));
        assert_eq!(PropText::Keywords.get(&p), Some("budget;draft"));
        assert_eq!(PropText::Comment.get(&p), Some("first pass"));
        assert_eq!(PropText::Software.get(&p), Some("Writer"));
        assert_eq!(p.date_saved, saved);
        assert_eq!(PropNum::PageCount.get(&p), Some(12));
    }

    #[test]
    fn broken_summary_information_gives_nothing_or_what_is_whole() {
        assert!(summary_information(b"").is_none());
        assert!(summary_information(&[0xFE, 0xFF, 0, 0]).is_none());
        let good = property_set(&[(2, 30, lpstr("Title"))]);
        for cut in 0..good.len() {
            let _ = summary_information(&good[..cut]);
        }
        // A string longer than the stream, and an offset far past it.
        let mut long = property_set(&[(2, 30, lpstr("Title"))]);
        let at = long.len() - 12;
        long[at..at + 4].copy_from_slice(&u32::MAX.to_le_bytes());
        assert_eq!(summary_information(&long).map(|p| p.title), Some(None));
    }

    #[test]
    fn desktop_ini_sets_folder_properties() {
        let text = "[.ShellClassInfo]\r\nIconResource=x\r\n[{F29F85E0-4FF9-1068-AB91-08002B27B3D9}]\r\nProp2 = 31,My Title\r\n\
                    Prop3 = 31,My Subject\r\nProp4 = 31,My Author\r\nProp5 = 31,tag one;tag two\r\n;Star Rating: 1-99\r\n\
                    Prop6 = 31,A comment\r\n[{64440492-4C8B-11D1-8B70-080036B11A03}]\r\nProp9 = 19,75\r\nProp2 = 31,not here\r\n";
        let p = desktop_ini(text.as_bytes());
        assert_eq!(PropText::Title.get(&p), Some("My Title"));
        assert_eq!(PropText::Subject.get(&p), Some("My Subject"));
        assert_eq!(PropText::Authors.get(&p), Some("My Author"));
        assert_eq!(PropText::Keywords.get(&p), Some("tag one;tag two"));
        assert_eq!(PropText::Comment.get(&p), Some("A comment"));
        // Windows writes it as UTF-16.
        let mut wide = vec![0xFF, 0xFE];
        "[{F29F85E0-4FF9-1068-AB91-08002B27B3D9}]\r\nProp2=31,Wide \u{e9}\r\n"
            .encode_utf16()
            .for_each(|u| wide.extend_from_slice(&u.to_le_bytes()));
        assert_eq!(PropText::Title.get(&desktop_ini(&wide)), Some("Wide \u{e9}"));
    }

    #[test]
    fn streams_are_mapped_to_properties_and_read_in_their_encoding() {
        assert_eq!(
            stream_map("Comment=Comment; Tags = My tags;Nonsense=x;Title=;Title=a:b"),
            vec![
                (Field::Text(PropText::Comment), "Comment".into()),
                (Field::Text(PropText::Keywords), "My tags".into())
            ]
        );
        assert_eq!(stream_text(b"\xEF\xBB\xBFcaf\xC3\xA9\r\n", StreamText::Utf8), "caf\u{e9}");
        assert_eq!(stream_text(b"caf\xE9", StreamText::Ansi), "caf\u{e9}");
        assert_eq!(stream_text(&[0xFF, 0xFE, b'h', 0, b'i', 0, 0, 0], StreamText::Wide), "hi");
    }

    /// A thousand values can be the same text of the stream: little of each is read.
    #[test]
    fn values_that_share_their_text_are_cut() {
        let text = |start: usize| {
            let text = [vec![b' '; start], b"far".to_vec()].concat();
            property_set(&[(2, 30, [&(text.len() as u32).to_le_bytes()[..], &text].concat())])
        };
        assert_eq!(summary_information(&text(MAX_TEXT - 3)).unwrap().title.as_deref(), Some("far"));
        assert_eq!(summary_information(&text(MAX_TEXT)).unwrap().title, None);
    }
}
