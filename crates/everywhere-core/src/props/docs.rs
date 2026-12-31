//! Document properties: Word, Excel and PowerPoint files (a zip holding `docProps/core.xml` and
//! `docProps/app.xml`), OpenDocument, EPUB and PDF (the Info dictionary and the page tree, also where they are packed into
//! compressed object streams).
//!
//! Both read untrusted files: the zip directory and every inflated part are size-capped, a part that
//! does not inflate is skipped, and the PDF scan reads only a fixed amount from each end of the file.

use super::{Input, Props, clean};

/// Largest part of a zip that is inflated.
const MAX_PART: usize = 1 << 20;
/// Most entries of a zip directory that are looked at.
const MAX_ENTRIES: usize = 8192;

fn u16le(b: &[u8], at: usize) -> Option<usize> {
    Some(usize::from(u16::from_le_bytes(b.get(at..at + 2)?.try_into().ok()?)))
}

fn u32le(b: &[u8], at: usize) -> Option<u64> {
    Some(u64::from(u32::from_le_bytes(b.get(at..at + 4)?.try_into().ok()?)))
}

/// The contents of the named parts of a zip file, inflated.
fn zip_parts(inp: &Input, wanted: &[&str]) -> Option<Vec<(String, Vec<u8>)>> {
    // The end-of-central-directory record is in the last 64 KiB plus its own length.
    let tail = inp.tail(66_000)?;
    let eocd = tail.windows(4).rposition(|w| w == b"PK\x05\x06")?;
    let (entries, dir_size, dir_at) =
        (u16le(&tail, eocd + 10)?, u32le(&tail, eocd + 12)?, u32le(&tail, eocd + 16)?);
    if dir_size > (4 << 20) || dir_at.checked_add(dir_size)? > inp.len {
        return None;
    }
    let dir = inp.at(dir_at, dir_size as usize)?;
    let mut out = Vec::new();
    let mut at = 0usize;
    for _ in 0..entries.min(MAX_ENTRIES) {
        if dir.get(at..at + 4)? != b"PK\x01\x02" {
            break;
        }
        let (method, packed, plain) = (u16le(&dir, at + 10)?, u32le(&dir, at + 20)?, u32le(&dir, at + 24)?);
        let (name_len, extra_len, comment_len) =
            (u16le(&dir, at + 28)?, u16le(&dir, at + 30)?, u16le(&dir, at + 32)?);
        let local = u32le(&dir, at + 42)?;
        let name = String::from_utf8_lossy(dir.get(at + 46..at + 46 + name_len)?).into_owned();
        at += 46 + name_len + extra_len + comment_len;
        if !wanted.contains(&name.as_str()) || plain > MAX_PART as u64 || packed > MAX_PART as u64 {
            continue;
        }
        // Once each: thousands of entries can name the same part.
        if out.iter().any(|(read, _)| *read == name) {
            continue;
        }
        // The local header repeats the name and extra field, with lengths of its own.
        let header = inp.at(local, 30)?;
        if header.get(..4)? != b"PK\x03\x04" {
            continue;
        }
        let data_at = local + 30 + u16le(&header, 26)? as u64 + u16le(&header, 28)? as u64;
        let Some(data) = inp.at(data_at, packed as usize) else { continue };
        let bytes = match method {
            0 => data,
            8 => match miniz_oxide::inflate::decompress_to_vec_with_limit(&data, MAX_PART) {
                Ok(v) => v,
                Err(_) => continue,
            },
            _ => continue,
        };
        out.push((name, bytes));
    }
    Some(out)
}

/// The next start of an element named `wanted` from `from` on: its name as written, its attributes, and where its text
/// starts. Writers give the namespaces prefixes of their own (`cp:keywords`, or `keywords` as .NET does; `ap:Pages`), so
/// `wanted` without one is found with any.
fn tag<'a>(xml: &'a str, mut from: usize, wanted: &str) -> Option<(&'a str, &'a str, usize)> {
    loop {
        from += xml[from..].find('<')? + 1;
        let rest = &xml[from..];
        // The name ends at `>`, `/` or a space: `<Pages>` and not `<PagesX>`.
        let end = rest.find(|c: char| matches!(c, '>' | '/' | '<') || c.is_ascii_whitespace())?;
        let name = &rest[..end];
        if name == wanted || name.split_once(':').is_some_and(|(_, local)| local == wanted) {
            let close = rest.find('>')?;
            return Some((name, &rest[end..close], from + close + 1));
        }
    }
}

/// The text of the first element named `wanted` (see `tag`), with the entities undone.
fn element(xml: &str, wanted: &str) -> Option<String> {
    let (name, attributes, body) = tag(xml, 0, wanted)?;
    if attributes.ends_with('/') {
        return None;
    }
    let len = xml[body..].find(&format!("</{name}>"))?;
    Some(unescape(&xml[body..body + len]))
}

/// The text with the five named entities and the numbered characters (`&#233;`, `&#xE9;`) undone; anything else after
/// an `&` stays.
fn unescape(s: &str) -> String {
    let mut out = String::with_capacity(s.len());
    let mut rest = s;
    while let Some(at) = rest.find('&') {
        out.push_str(&rest[..at]);
        rest = &rest[at + 1..];
        let found = rest.bytes().take(10).position(|b| b == b';').and_then(|end| {
            let c = match &rest[..end] {
                "lt" => '<',
                "gt" => '>',
                "quot" => '"',
                "apos" => '\'',
                "amp" => '&',
                name => {
                    let digits = name.strip_prefix('#')?;
                    let code = match digits.strip_prefix('x') {
                        Some(hex) => u32::from_str_radix(hex, 16),
                        None => digits.parse(),
                    };
                    char::from_u32(code.ok()?)?
                }
            };
            Some((c, end + 1))
        });
        match found {
            Some((c, past)) => {
                out.push(c);
                rest = &rest[past..];
            }
            None => out.push('&'),
        }
    }
    out.push_str(rest);
    out
}

/// A document's date as FILETIME: by the clock it was written with, or in UTC when it names a zone (`+02:00`).
fn date(text: &str) -> i64 {
    let text = text.trim();
    let at = super::tag_date(text);
    let zone = text.len().checked_sub(6).and_then(|from| text.get(from..)).and_then(|zone| {
        let (hours, minutes) = zone.get(1..)?.split_once(':')?;
        let minutes = hours.parse::<i64>().ok()? * 60 + minutes.parse::<i64>().ok()?;
        match zone.as_bytes()[0] {
            b'+' => Some(minutes),
            b'-' => Some(-minutes),
            _ => None,
        }
    });
    if at == 0 { 0 } else { at - zone.unwrap_or(0) * 60 * 10_000_000 }
}

fn number(xml: &str, tag: &str) -> u32 {
    element(xml, tag).map_or(0, |t| t.trim().parse().unwrap_or(0))
}

/// Word, Excel and PowerPoint files (`.docx`, `.xlsx`, `.pptx` and the macro and template forms).
pub(super) fn ooxml(inp: &Input, p: &mut Props) -> Option<()> {
    let parts = zip_parts(inp, &["docProps/core.xml", "docProps/app.xml", "docProps/custom.xml"])?;
    if parts.is_empty() {
        return None;
    }
    for (name, bytes) in parts {
        let xml = String::from_utf8_lossy(&bytes);
        if name.ends_with("core.xml") {
            p.title = element(&xml, "title").and_then(|t| clean(&t));
            p.authors = element(&xml, "creator").and_then(|t| clean(&t));
            p.last_author = element(&xml, "lastModifiedBy").and_then(|t| clean(&t));
            p.subject = element(&xml, "subject").and_then(|t| clean(&t));
            p.keywords = element(&xml, "keywords").and_then(|t| clean(&t));
            p.category = element(&xml, "category").and_then(|t| clean(&t));
            p.description = element(&xml, "description").and_then(|t| clean(&t));
            p.copyright = element(&xml, "rights").and_then(|t| clean(&t));
            p.content_status = element(&xml, "contentStatus").and_then(|t| clean(&t));
            let date = |name| element(&xml, name).map_or(0, |t| date(&t));
            p.date_content_created = date("created");
            p.date_saved = date("modified");
            p.date_printed = date("lastPrinted");
        } else if name.ends_with("custom.xml") {
            p.document_content_type = custom_property(&xml, "Content Type");
            p.content_status = p.content_status.take().or_else(|| custom_property(&xml, "Content Status"));
        } else {
            p.company = element(&xml, "Company").and_then(|t| clean(&t));
            p.software = element(&xml, "Application").and_then(|t| clean(&t));
            p.page_count = number(&xml, "Pages");
            p.slide_count = number(&xml, "Slides");
            p.word_count = number(&xml, "Words");
            p.line_count = number(&xml, "Lines");
            // TotalTime is in minutes.
            p.total_editing_time_ms = u64::from(number(&xml, "TotalTime")) * 60_000;
        }
    }
    Some(())
}

/// The value of an OOXML custom document property (`docProps/custom.xml`) with the given name: the text of the element
/// inside the property's.
fn custom_property(xml: &str, wanted: &str) -> Option<Box<str>> {
    let body = property(xml, "property", "name", wanted)?;
    let start = body + xml[body..].find('>')? + 1;
    let len = xml[start..].find('<')?;
    clean(&unescape(&xml[start..start + len]))
}

/// The value of an ODF `meta:user-defined` property with the given `meta:name`.
fn user_defined(xml: &str, wanted: &str) -> Option<Box<str>> {
    let body = property(xml, "user-defined", "meta:name", wanted)?;
    let len = xml[body..].find("</")?;
    clean(&unescape(&xml[body..body + len]))
}

/// Where the text starts of the first `element` whose attribute `key` is `wanted`, in any case.
fn property(xml: &str, element: &str, key: &str, wanted: &str) -> Option<usize> {
    let mut from = 0;
    loop {
        let (_, attributes, body) = tag(xml, from, element)?;
        if value(attributes, key).is_some_and(|name| name.eq_ignore_ascii_case(wanted)) {
            return Some(body);
        }
        from = body;
    }
}

/// The value of an attribute among those of an element, as it is written.
fn value<'a>(attributes: &'a str, key: &str) -> Option<&'a str> {
    let from = attributes.find(&format!("{key}=\""))? + key.len() + 2;
    attributes[from..].split_once('"').map(|(value, _)| value)
}

/// An ISO 8601 duration (`PT20M`, `PT1H5M30S`, `P2DT3H`) in milliseconds.
fn iso_duration_ms(text: &str) -> u64 {
    let text = text.trim();
    let mut total = 0f64;
    let mut number = String::new();
    let mut in_time = false;
    for ch in text.chars() {
        if ch.is_ascii_digit() || ch == '.' {
            number.push(ch);
            continue;
        }
        if ch == 'T' || ch == 'P' {
            in_time = ch == 'T';
            number.clear();
            continue;
        }
        let Ok(n) = number.parse::<f64>() else {
            number.clear();
            continue;
        };
        let scale = match ch.to_ascii_uppercase() {
            'D' => 86_400_000.0,
            'H' if in_time => 3_600_000.0,
            'M' if in_time => 60_000.0,
            'S' if in_time => 1_000.0,
            'W' => 7.0 * 86_400_000.0,
            _ => 0.0,
        };
        total += n * scale;
        number.clear();
    }
    total.round() as u64
}

/// The text of every element named `wanted`, for those that repeat (ODF keywords).
fn elements(xml: &str, wanted: &str) -> Vec<String> {
    let mut out = Vec::new();
    let mut from = 0;
    while out.len() < 64 {
        let Some((name, attributes, body)) = tag(xml, from, wanted) else { break };
        from = body;
        if attributes.ends_with('/') {
            continue;
        }
        let Some(len) = xml[body..].find(&format!("</{name}>")) else { break };
        out.push(unescape(&xml[body..body + len]));
        from = body + len;
    }
    out
}

/// OpenDocument files (`.odt`, `.ods`, `.odp` and their templates): `meta.xml` of the zip. `slides` is for
/// presentations, whose page count is the number of slides.
pub(super) fn odf(inp: &Input, p: &mut Props, slides: bool) -> Option<()> {
    let parts = zip_parts(inp, &["meta.xml"])?;
    let (_, bytes) = parts.into_iter().next()?;
    let xml = String::from_utf8_lossy(&bytes);
    p.title = element(&xml, "title").and_then(|t| clean(&t));
    p.subject = element(&xml, "subject").and_then(|t| clean(&t));
    p.authors = element(&xml, "initial-creator").or_else(|| element(&xml, "creator")).and_then(|t| clean(&t));
    p.last_author = element(&xml, "creator").and_then(|t| clean(&t));
    p.keywords = clean(&elements(&xml, "keyword").join(", "));
    p.description = element(&xml, "description").and_then(|t| clean(&t));
    p.copyright = element(&xml, "rights").and_then(|t| clean(&t));
    p.software = element(&xml, "generator").and_then(|t| clean(&t));
    let date = |name| element(&xml, name).map_or(0, |t| date(&t));
    p.date_content_created = date("creation-date");
    p.date_saved = date("date");
    p.date_printed = date("print-date");
    p.document_content_type = user_defined(&xml, "Content Type");
    p.content_status = user_defined(&xml, "Content Status");
    if let Some(duration) = element(&xml, "editing-duration") {
        p.total_editing_time_ms = iso_duration_ms(&duration);
    }
    let statistic = tag(&xml, 0, "document-statistic").map_or("", |(_, attributes, _)| attributes);
    let count = |name: &str| value(statistic, name).and_then(|v| v.parse::<u32>().ok()).unwrap_or(0);
    let pages = count("meta:page-count");
    if slides {
        p.slide_count = pages;
    } else {
        p.page_count = pages;
    }
    p.word_count = count("meta:word-count");
    Some(())
}

/// EPUB books: `META-INF/container.xml` names the package document, which has the book's Dublin Core properties.
pub(super) fn epub(inp: &Input, p: &mut Props) -> Option<()> {
    let part = |name: &str| {
        let (_, bytes) = zip_parts(inp, &[name])?.pop()?;
        Some(String::from_utf8_lossy(&bytes).into_owned())
    };
    let container = part("META-INF/container.xml")?;
    let (_, attributes, _) = tag(&container, 0, "rootfile")?;
    let package = part(&unescape(value(attributes, "full-path")?))?;
    let all = |name| clean(&elements(&package, name).join("; "));
    p.title = element(&package, "title").and_then(|t| clean(&t));
    p.authors = all("creator");
    p.publisher = element(&package, "publisher").and_then(|t| clean(&t));
    p.subject = all("subject");
    p.description = element(&package, "description").and_then(|t| clean(&t));
    Some(())
}

/// A PDF string starting at `at` (just after `/Title` and the like): `(text)` with escapes, or `<hex>`.
/// An XMP property's text: a language alternative's default (its first entry), or the value itself.
fn xmp_text(xml: &str, tag: &str) -> Option<Box<str>> {
    let value = element(xml, tag)?;
    let text = element(&value, "rdf:li").unwrap_or(value);
    clean(&text)
}

fn pdf_string(b: &[u8], mut at: usize) -> Option<String> {
    while b.get(at).is_some_and(u8::is_ascii_whitespace) {
        at += 1;
    }
    let mut raw = Vec::new();
    match *b.get(at)? {
        b'(' => {
            let (mut depth, mut i) = (1u32, at + 1);
            while depth > 0 && raw.len() < 2048 {
                match *b.get(i)? {
                    b'\\' => {
                        i += 1;
                        raw.push(match *b.get(i)? {
                            b'n' => b'\n',
                            b'r' => b'\r',
                            b't' => b'\t',
                            c @ b'0'..=b'7' => {
                                // Up to three octal digits.
                                let mut v = u32::from(c - b'0');
                                for _ in 0..2 {
                                    match b.get(i + 1) {
                                        Some(&d @ b'0'..=b'7') => {
                                            v = v * 8 + u32::from(d - b'0');
                                            i += 1;
                                        }
                                        _ => break,
                                    }
                                }
                                v as u8
                            }
                            other => other,
                        });
                    }
                    b'(' => {
                        depth += 1;
                        raw.push(b'(');
                    }
                    b')' => {
                        depth -= 1;
                        if depth > 0 {
                            raw.push(b')');
                        }
                    }
                    c => raw.push(c),
                }
                i += 1;
            }
        }
        b'<' if b.get(at + 1) != Some(&b'<') => {
            let digits: Vec<u8> = b[at + 1..]
                .iter()
                .copied()
                .take_while(|&c| c != b'>')
                .filter(u8::is_ascii_hexdigit)
                .take(4096)
                .collect();
            for pair in digits.chunks(2) {
                let hi = (pair[0] as char).to_digit(16)?;
                let lo = pair.get(1).map_or(0, |&c| (c as char).to_digit(16).unwrap_or(0));
                raw.push((hi * 16 + lo) as u8);
            }
        }
        _ => return None,
    }
    Some(if raw.starts_with(&[0xFE, 0xFF]) {
        super::utf16(&raw[2..], true)
    } else if raw.starts_with(&[0xFF, 0xFE]) {
        super::utf16(&raw[2..], false)
    } else if let Ok(text) = std::str::from_utf8(&raw) {
        text.to_owned()
    } else {
        super::latin1(&raw)
    })
}

/// The position just after the first `key` (a name such as `/Title`) that is a whole name.
fn after_key(b: &[u8], key: &[u8]) -> Option<usize> {
    let mut from = 0;
    // The first byte alone before the rest: a file can be megabytes in which no key begins.
    while let Some(i) = b[from..].windows(key.len()).position(|w| w[0] == key[0] && w == key) {
        let end = from + i + key.len();
        if !b.get(end).is_some_and(|c| c.is_ascii_alphanumeric()) {
            return Some(end);
        }
        from = end;
    }
    None
}

const PDF_SCAN: usize = 256 << 10;
/// Most nodes of the page tree that are looked at.
const MAX_PAGE_NODES: usize = 20_000;

/// The objects that `seen`, the plain text of a PDF, has packed into streams (since PDF 1.5), written as plain ones.
fn pdf_packed(seen: &[u8]) -> Vec<u8> {
    let mut out = Vec::new();
    let mut from = 0;
    for _ in 0..64 {
        let Some(i) = seen[from..].windows(7).position(|w| w == b"/ObjStm") else { break };
        let at = from + i;
        from = at + 7;
        // The dictionary around it, then the stream.
        let Some(data) = seen[at..].windows(6).take(1024).position(|w| w == b"stream").map(|n| at + n) else {
            continue;
        };
        let start =
            seen[..at].windows(4).rposition(|w| w == b" obj").unwrap_or(0).max(at.saturating_sub(1024));
        let dict = &seen[start..data];
        let number = |key: &[u8]| {
            let digits = dict[after_key(dict, key)?..].trim_ascii_start();
            let n = digits.iter().take_while(|b| b.is_ascii_digit()).count();
            std::str::from_utf8(&digits[..n]).ok()?.parse::<usize>().ok()
        };
        let (Some(count), Some(first)) = (number(b"/N"), number(b"/First")) else { continue };
        if !dict.windows(12).any(|w| w == b"/FlateDecode") || after_key(dict, b"/DecodeParms").is_some() {
            continue;
        }
        let mut body = &seen[data + 6..];
        for end in *b"\r\n" {
            body = body.strip_prefix(&[end]).unwrap_or(body);
        }
        // What does not fit, or is cut off by the end of what was read, is left out.
        let Ok(plain) = miniz_oxide::inflate::decompress_to_vec_zlib_with_limit(body, MAX_PART) else {
            continue;
        };
        let Some((numbers, objects)) = plain.split_at_checked(first) else { continue };
        let numbers: Vec<usize> = String::from_utf8_lossy(numbers)
            .split_ascii_whitespace()
            .map_while(|n| n.parse().ok())
            .take(count.min(10_000) * 2)
            .collect();
        for (k, pair) in numbers.as_chunks::<2>().0.iter().enumerate() {
            let end = numbers.get(k * 2 + 3).copied().unwrap_or(objects.len()).min(objects.len());
            let Some(object) = objects.get(pair[1]..end) else { continue };
            // Not after the stream only: the numbers can name the same bytes thousands of times.
            if out.len() + object.len() > 4 * MAX_PART {
                return out;
            }
            out.extend_from_slice(format!("\n{} 0 obj ", pair[0]).as_bytes());
            out.extend_from_slice(object);
            out.extend_from_slice(b"\nendobj\n");
        }
    }
    out
}

/// The version at the start of `b`, such as `1.7`.
fn pdf_version(b: &[u8]) -> Option<(char, char)> {
    match b {
        [major @ b'0'..=b'9', b'.', minor @ b'0'..=b'9', ..] => {
            Some((char::from(*major), char::from(*minor)))
        }
        _ => None,
    }
}

/// A PDF's title, author, program and page count, from the plain-text objects at its start and end.
pub(super) fn pdf(inp: &Input, p: &mut Props) -> Option<()> {
    let head = inp.at_most(0, PDF_SCAN)?;
    if !head.starts_with(b"%PDF-") {
        return None;
    }
    let mut seen = head;
    if inp.len > PDF_SCAN as u64 {
        // The Info dictionary and the trailer usually come last.
        seen.extend_from_slice(&inp.tail(PDF_SCAN)?);
    }
    let packed = pdf_packed(&seen);
    seen.extend_from_slice(&packed);
    // The text between `/Info`'s object and the next `endobj`, so a `/Title` of some other object is not taken.
    let info = after_key(&seen, b"/Info").and_then(|at| {
        let obj: Vec<u8> = seen[at..]
            .iter()
            .copied()
            .skip_while(u8::is_ascii_whitespace)
            .take_while(u8::is_ascii_digit)
            .collect();
        let number = String::from_utf8(obj).ok()?;
        let marker = format!("\n{number} 0 obj");
        let start = seen.windows(marker.len()).position(|w| w == marker.as_bytes())?;
        let end = seen[start..].windows(6).position(|w| w == b"endobj").map_or(seen.len(), |e| start + e);
        Some(seen[start..end].to_vec())
    });
    // What an encrypted file says of itself is encrypted as well.
    let dict = if after_key(&seen, b"/Encrypt").is_some() { &[] } else { info.as_deref().unwrap_or(&seen) };
    // The first line has the version, and the catalog a later one when the file was changed since.
    let changed = after_key(&seen, b"/Version")
        .and_then(|at| seen[at..].trim_ascii_start().strip_prefix(b"/").and_then(pdf_version));
    if let Some((major, minor)) = pdf_version(&seen[5..]).max(changed) {
        p.file_version = Some(format!("{major}.{minor}").into());
    }
    if let Some(at) = after_key(dict, b"/Title") {
        p.title = pdf_string(dict, at).and_then(|t| clean(&t));
    }
    if let Some(at) = after_key(dict, b"/Author") {
        p.authors = pdf_string(dict, at).and_then(|t| clean(&t));
    }
    if let Some(at) = after_key(dict, b"/Subject") {
        p.subject = pdf_string(dict, at).and_then(|t| clean(&t));
    }
    if let Some(at) = after_key(dict, b"/Keywords") {
        p.keywords = pdf_string(dict, at).and_then(|t| clean(&t));
    }
    // The program the document was written with, and the one that made a PDF of it.
    if let Some(at) = after_key(dict, b"/Creator") {
        p.software = pdf_string(dict, at).and_then(|t| clean(&t));
    }
    if let Some(at) = after_key(dict, b"/Producer") {
        p.producer = pdf_string(dict, at).and_then(|t| clean(&t));
    }
    // The Info dictionary has no description or copyright; the XMP metadata stream (kept uncompressed so other
    // programs can read it) has them as Dublin Core.
    if let Some(start) = seen.windows(10).position(|w| w == b"<x:xmpmeta")
        && let Some(len) = seen[start..].windows(12).position(|w| w == b"</x:xmpmeta>")
    {
        let xmp = String::from_utf8_lossy(&seen[start..start + len]);
        p.description = xmp_text(&xmp, "dc:description");
        p.copyright = xmp_text(&xmp, "dc:rights");
    }
    // The page tree's root has the largest `/Count` of the nodes marked `/Type /Pages`.
    let mut from = 0;
    for _ in 0..MAX_PAGE_NODES {
        let Some(i) = seen[from..].windows(6).position(|w| w == b"/Pages") else { break };
        let at = from + i;
        from = at + 6;
        let window = &seen[at.saturating_sub(300)..(at + 300).min(seen.len())];
        if let Some(c) = after_key(window, b"/Count") {
            let digits: String = window[c..]
                .iter()
                .skip_while(|b| b.is_ascii_whitespace())
                .take_while(|b| b.is_ascii_digit())
                .map(|&b| b as char)
                .collect();
            if let Ok(n) = digits.parse::<u32>() {
                p.page_count = p.page_count.max(n);
            }
        }
    }
    Some(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn xml_elements_and_entities() {
        let xml = r#"<cp:coreProperties><dc:title>R&amp;D &lt;plan&gt;</dc:title><dc:creator>Ann</dc:creator><PagesX>9</PagesX><Pages>12</Pages><Company/></cp:coreProperties>"#;
        assert_eq!(element(xml, "dc:title").as_deref(), Some("R&D <plan>"));
        assert_eq!(number(xml, "Pages"), 12);
        assert_eq!(element(xml, "Company"), None);
        assert_eq!(element(xml, "dc:nothing"), None);
        // Any prefix, or none, when none is asked for.
        let xml = r#"<a:PagesX/><a:Pages x="1">3</a:Pages><title/><keywords>a &lt;&#98;&#xe9;&#x1F3B5;&gt; &amp;lt; & &x; &#xD800; &#</keywords>"#;
        assert_eq!((number(xml, "Pages"), element(xml, "title")), (3, None));
        assert_eq!(element(xml, "keywords").as_deref(), Some("a <b\u{e9}\u{1F3B5}> &lt; & &x; &#xD800; &#"));
        assert_eq!(element("<<<a>x</a>", "a").as_deref(), Some("x"));
        let noon = super::super::filetime_of(2024, 1, 2, 12, 0, 0);
        for (text, hours) in [("Z", 0), ("+02:00", -2), ("-05:30", 5), ("", 0), (".25Z", 0), ("+0200", 0)] {
            let minutes = if hours == 5 { 30 } else { 0 };
            assert_eq!(
                date(&format!("2024-01-02T12:00:00{text}")),
                noon + (hours * 60 + minutes) * 600_000_000,
                "{text}"
            );
        }
        assert_eq!((date("2024-01-02"), date("+01:00")), (noon - 12 * 36_000_000_000, 0));
    }

    /// A zip file with these entries: (name, contents, deflate it).
    fn zip(entries: &[(&str, &[u8], bool)]) -> Vec<u8> {
        let (mut out, mut dir) = (Vec::new(), Vec::new());
        for (name, data, deflate) in entries {
            let packed =
                if *deflate { miniz_oxide::deflate::compress_to_vec(data, 6) } else { data.to_vec() };
            let at = out.len() as u32;
            out.extend_from_slice(b"PK\x03\x04");
            out.extend_from_slice(&[20, 0, 0, 0]);
            out.extend_from_slice(&(if *deflate { 8u16 } else { 0 }).to_le_bytes());
            out.extend_from_slice(&[0; 8]); // time, date, crc (not checked)
            out.extend_from_slice(&(packed.len() as u32).to_le_bytes());
            out.extend_from_slice(&(data.len() as u32).to_le_bytes());
            out.extend_from_slice(&(name.len() as u16).to_le_bytes());
            out.extend_from_slice(&[0, 0]);
            out.extend_from_slice(name.as_bytes());
            out.extend_from_slice(&packed);
            dir.extend_from_slice(b"PK\x01\x02");
            dir.extend_from_slice(&[20, 0, 20, 0, 0, 0]);
            dir.extend_from_slice(&(if *deflate { 8u16 } else { 0 }).to_le_bytes());
            dir.extend_from_slice(&[0; 8]);
            dir.extend_from_slice(&(packed.len() as u32).to_le_bytes());
            dir.extend_from_slice(&(data.len() as u32).to_le_bytes());
            dir.extend_from_slice(&(name.len() as u16).to_le_bytes());
            dir.extend_from_slice(&[0; 12]);
            dir.extend_from_slice(&at.to_le_bytes());
            dir.extend_from_slice(name.as_bytes());
        }
        let dir_at = out.len() as u32;
        out.extend_from_slice(&dir);
        out.extend_from_slice(b"PK\x05\x06\0\0\0\0");
        out.extend_from_slice(&(entries.len() as u16).to_le_bytes());
        out.extend_from_slice(&(entries.len() as u16).to_le_bytes());
        out.extend_from_slice(&(dir.len() as u32).to_le_bytes());
        out.extend_from_slice(&dir_at.to_le_bytes());
        out.extend_from_slice(&[0, 0]);
        out
    }

    fn pdf_props(inp: &Input, p: &mut Props) -> Option<()> {
        pdf(inp, p)
    }

    fn read_with(bytes: &[u8], f: fn(&Input, &mut Props) -> Option<()>) -> Option<Props> {
        struct Mem<'a>(&'a [u8]);
        impl crate::source::ReadAt for Mem<'_> {
            fn read_exact_at(&self, buf: &mut [u8], offset: u64) -> std::io::Result<()> {
                self.0.read_exact_at(buf, offset)
            }
        }
        let mem = Mem(bytes);
        let inp = Input { src: &mem, len: bytes.len() as u64 };
        let mut p = Props::default();
        f(&inp, &mut p).map(|()| p)
    }

    #[test]
    fn office_files_give_their_properties() {
        let core = br#"<?xml version="1.0"?><cp:coreProperties xmlns:cp="x" xmlns:dc="y"><dc:title>Q3 &amp; Q4</dc:title><dc:creator>Ann Lee</dc:creator><cp:lastModifiedBy>Bo</cp:lastModifiedBy><dc:subject>Plans</dc:subject><cp:keywords>a, b</cp:keywords><cp:category>Finance</cp:category><dc:description>Quarter plan</dc:description><dc:rights>ACME 2026</dc:rights><cp:contentStatus>Final</cp:contentStatus><dcterms:created xsi:type="dcterms:W3CDTF">2024-01-02T03:04:05Z</dcterms:created><dcterms:modified xsi:type="dcterms:W3CDTF">2024-02-03T04:05:06Z</dcterms:modified><cp:lastPrinted>2024-03-04T05:06:07Z</cp:lastPrinted></cp:coreProperties>"#;
        let app = br#"<Properties><Pages>7</Pages><Words>1500</Words><Lines>120</Lines><Company>ACME</Company><Slides>3</Slides><Application>Microsoft Office Word</Application><TotalTime>25</TotalTime></Properties>"#;
        let custom = br#"<Properties><property fmtid="{D5CDD505-2E9C-101B-9397-08002B2CF9AE}" pid="2" name="Content Type"><vt:lpwstr>my content type</vt:lpwstr></property></Properties>"#;
        // One part deflated, one stored; other parts are not read.
        let file = zip(&[
            ("word/document.xml", b"<w/>", true),
            ("docProps/core.xml", core, true),
            ("docProps/app.xml", app, false),
            ("docProps/custom.xml", custom, true),
        ]);
        let p = read_with(&file, ooxml).unwrap();
        assert_eq!(p.title.as_deref(), Some("Q3 & Q4"));
        assert_eq!(
            (p.authors.as_deref(), p.last_author.as_deref(), p.company.as_deref()),
            (Some("Ann Lee"), Some("Bo"), Some("ACME"))
        );
        assert_eq!((p.page_count, p.slide_count, p.word_count, p.line_count), (7, 3, 1500, 120));
        assert_eq!(
            (p.subject.as_deref(), p.keywords.as_deref(), p.category.as_deref()),
            (Some("Plans"), Some("a, b"), Some("Finance"))
        );
        assert_eq!(
            (p.description.as_deref(), p.copyright.as_deref()),
            (Some("Quarter plan"), Some("ACME 2026"))
        );
        assert_eq!(
            (p.content_status.as_deref(), p.software.as_deref(), p.document_content_type.as_deref()),
            (Some("Final"), Some("Microsoft Office Word"), Some("my content type"))
        );
        assert_eq!(p.total_editing_time_ms, 25 * 60_000);
        assert_eq!(
            (p.date_content_created, p.date_saved, p.date_printed),
            (
                super::super::filetime_of(2024, 1, 2, 3, 4, 5),
                super::super::filetime_of(2024, 2, 3, 4, 5, 6),
                super::super::filetime_of(2024, 3, 4, 5, 6, 7)
            ),
            "its created, saved and printed dates"
        );
        // A zip with neither part, a truncated one and plain bytes give nothing.
        assert!(read_with(&zip(&[("a.txt", b"x", false)]), ooxml).is_none());
        assert!(read_with(&file[..file.len() - 10], ooxml).is_none());
        assert!(read_with(b"not a zip at all", ooxml).is_none());
        // Every truncation and every flipped byte of a real file is survived.
        for n in 0..file.len() {
            let _ = read_with(&file[..n], ooxml);
            let mut flipped = file.clone();
            flipped[n] ^= 0xFF;
            let _ = read_with(&flipped, ooxml);
        }
    }

    #[test]
    fn opendocument_files_give_their_properties() {
        let meta = br#"<office:document-meta><office:meta><dc:title>Plan &amp; Budget</dc:title><dc:subject>Q3</dc:subject><meta:initial-creator>Ann</meta:initial-creator><dc:creator>Bo</dc:creator><meta:keyword>a</meta:keyword><meta:keyword>b c</meta:keyword><dc:description>Plan notes</dc:description><dc:rights>ACME</dc:rights><meta:generator>LibreOffice/7.6</meta:generator><meta:creation-date>2023-05-06T07:08:09</meta:creation-date><dc:date>2023-06-07T08:09:10.5</dc:date><meta:print-date>2023-07-08T09:10:11</meta:print-date><meta:editing-duration>PT25M</meta:editing-duration><meta:user-defined meta:name="Content Type">draft</meta:user-defined><meta:user-defined meta:name="Content Status">In Review</meta:user-defined><meta:document-statistic meta:table-count="1" meta:page-count="9" meta:word-count="321"/></office:meta></office:document-meta>"#;
        let file =
            zip(&[("mimetype", b"application/vnd.oasis.opendocument.text", false), ("meta.xml", meta, true)]);
        let p = read_with(&file, |i, p| odf(i, p, false)).unwrap();
        assert_eq!(
            (p.title.as_deref(), p.subject.as_deref(), p.authors.as_deref(), p.last_author.as_deref()),
            (Some("Plan & Budget"), Some("Q3"), Some("Ann"), Some("Bo"))
        );
        assert_eq!(
            (p.keywords.as_deref(), p.page_count, p.word_count, p.slide_count),
            (Some("a, b c"), 9, 321, 0)
        );
        assert_eq!((p.description.as_deref(), p.copyright.as_deref()), (Some("Plan notes"), Some("ACME")));
        assert_eq!(
            (p.software.as_deref(), p.document_content_type.as_deref(), p.content_status.as_deref()),
            (Some("LibreOffice/7.6"), Some("draft"), Some("In Review"))
        );
        assert_eq!(p.total_editing_time_ms, 25 * 60_000);
        assert_eq!(
            (p.date_content_created, p.date_saved, p.date_printed),
            (
                super::super::filetime_of(2023, 5, 6, 7, 8, 9),
                super::super::filetime_of(2023, 6, 7, 8, 9, 10),
                super::super::filetime_of(2023, 7, 8, 9, 10, 11)
            ),
            "its created, saved and printed dates"
        );
        // A presentation's pages are its slides.
        let p = read_with(&file, |i, p| odf(i, p, true)).unwrap();
        assert_eq!((p.slide_count, p.page_count), (9, 0));
        assert!(read_with(&zip(&[("a", b"x", false)]), |i, p| odf(i, p, false)).is_none());
        for n in 0..file.len() {
            let _ = read_with(&file[..n], |i, p| odf(i, p, false));
        }
    }

    #[test]
    fn pdf_files_give_title_author_and_pages() {
        let pdf = b"%PDF-1.4\n1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n2 0 obj\n<< /Type /Pages /Kids [3 0 R] /Count 14 >>\nendobj\n\
3 0 obj\n<< /Type /Page /Parent 2 0 R >>\nendobj\n4 0 obj\n<< /Title (The \\(Big\\) Plan) /Author <FEFF0041006E006E> /Subject (Quarterly) /Keywords (q3, plan) /Producer (x) >>\nendobj\n\
5 0 obj\n<< /Type /Metadata /Subtype /XML >>\nstream\n<x:xmpmeta xmlns:x=\"adobe:ns:meta/\"><rdf:RDF><rdf:Description>\
<dc:description><rdf:Alt><rdf:li xml:lang=\"x-default\">Plan &amp; notes</rdf:li></rdf:Alt></dc:description>\
<dc:rights><rdf:Alt><rdf:li xml:lang=\"x-default\">ACME 2026</rdf:li></rdf:Alt></dc:rights>\
</rdf:Description></rdf:RDF></x:xmpmeta>\nendstream\nendobj\n\
trailer\n<< /Root 1 0 R /Info 4 0 R >>\n%%EOF\n";
        let p = read_with(pdf, pdf_props).unwrap();
        assert_eq!(p.description.as_deref(), Some("Plan & notes"));
        assert_eq!(p.copyright.as_deref(), Some("ACME 2026"));
        assert_eq!(p.title.as_deref(), Some("The (Big) Plan"));
        assert_eq!(p.authors.as_deref(), Some("Ann"));
        assert_eq!(p.page_count, 14);
        assert_eq!((p.subject.as_deref(), p.keywords.as_deref()), (Some("Quarterly"), Some("q3, plan")));
        assert!(read_with(b"%PDX-1.4", pdf_props).is_none());
        for n in 0..pdf.len() {
            let _ = read_with(&pdf[..n], pdf_props);
            let mut flipped = pdf.to_vec();
            flipped[n] ^= 0xFF;
            let _ = read_with(&flipped, pdf_props);
        }
    }

    /// Since PDF 1.5 the objects can be in compressed streams; of an encrypted file only the pages are told.
    #[test]
    fn pdf_objects_packed_into_streams() {
        let objects = "<</Title(Packed)/Author(Ann)>><</Type/Pages/Kids[9 0 R]/Count 7>>";
        let numbers = format!("4 0 2 {} ", objects.find("<</Type").unwrap());
        let plain = [numbers.as_bytes(), objects.as_bytes()].concat();
        let packed = miniz_oxide::deflate::compress_to_vec_zlib(&plain, 6);
        let file = |trailer: &str| {
            let head = format!(
                "%PDF-1.7\n8 0 obj\n<</Type/ObjStm/N 2/First {}/Filter/FlateDecode/Length {}>>\nstream\r\n",
                numbers.len(),
                packed.len()
            );
            [head.as_bytes(), &packed, b"\nendstream\nendobj\n", trailer.as_bytes()].concat()
        };
        let pdf = file("9 0 obj\n<</Type/XRef/Root 1 0 R/Info 4 0 R>>");
        let p = read_with(&pdf, pdf_props).unwrap();
        assert_eq!(
            (p.title.as_deref(), p.authors.as_deref(), p.page_count),
            (Some("Packed"), Some("Ann"), 7)
        );
        for n in 0..pdf.len() {
            let _ = read_with(&pdf[..n], pdf_props);
            let mut flipped = pdf.clone();
            flipped[n] ^= 0xFF;
            let _ = read_with(&flipped, pdf_props);
        }
        // Ten thousand objects that are each the whole stream.
        let whole = "x".repeat(MAX_PART / 2);
        let numbers: String = (0..5000).map(|n| format!("{n} 0 {n} {} ", whole.len())).collect();
        let packed = miniz_oxide::deflate::compress_to_vec_zlib(format!("{numbers}{whole}").as_bytes(), 6);
        let head =
            format!("1 0 obj\n<</Type/ObjStm/N 10000/First {}/Filter/FlateDecode>>\nstream\n", numbers.len());
        let out = pdf_packed(&[head.as_bytes(), &packed].concat());
        assert!((MAX_PART..=4 * MAX_PART + 64).contains(&out.len()), "{}", out.len());
        // Page nodes side by side, each of which would have the same text around it searched for its count.
        let nodes = |n: usize| {
            let mut pdf = b"%PDF-1.7\n".to_vec();
            pdf.extend(b"/Pages".repeat(n));
            pdf.extend_from_slice(b" /Count 3");
            read_with(&pdf, pdf_props).unwrap().page_count
        };
        assert_eq!((nodes(1000), nodes(MAX_PAGE_NODES + 100)), (3, 0));
        let locked = file("9 0 obj\n<</Type/XRef/Root 1 0 R/Info 4 0 R/Encrypt 5 0 R>>");
        let p = read_with(&locked, pdf_props).unwrap();
        assert_eq!((p.title, p.page_count), (None, 7));
    }

    #[test]
    fn pdf_strings() {
        assert_eq!(pdf_string(b"/Title (A \\(b\\) \\101 (nested))", 6).as_deref(), Some("A (b) A (nested)"));
        assert_eq!(pdf_string(b"<FEFF00480069>", 0).as_deref(), Some("Hi"));
        assert_eq!(pdf_string(b"<4869>", 0).as_deref(), Some("Hi"));
        assert_eq!(pdf_string(b"<</Type /X>>", 0), None);
        assert_eq!(pdf_string(b"(unfinished", 0), None);
    }

    /// A directory of thousands of entries that are all the same part: the part is read once.
    #[test]
    fn a_part_named_many_times_is_read_once() {
        let name = "docProps/core.xml";
        let text = "<dc:title>T</dc:title>".to_owned() + &" ".repeat(MAX_PART / 2);
        let one = zip(&[(name, text.as_bytes(), true)]);
        let entry = 46 + name.len();
        let at = one.len() - 22 - entry;
        let mut file = one[..at].to_vec();
        file.extend(one[at..at + entry].repeat(5000));
        let mut end = one[at + entry..].to_vec();
        end[8..10].copy_from_slice(&5000u16.to_le_bytes());
        end[10..12].copy_from_slice(&5000u16.to_le_bytes());
        end[12..16].copy_from_slice(&(entry as u32 * 5000).to_le_bytes());
        file.extend(end);
        struct Mem(Vec<u8>);
        impl crate::source::ReadAt for Mem {
            fn read_exact_at(&self, buf: &mut [u8], offset: u64) -> std::io::Result<()> {
                self.0.as_slice().read_exact_at(buf, offset)
            }
        }
        let mem = Mem(file);
        let parts = zip_parts(&Input { src: &mem, len: mem.0.len() as u64 }, &[name]).unwrap();
        assert_eq!(parts.len(), 1);
        assert_eq!(read_with(&mem.0, ooxml).unwrap().title.as_deref(), Some("T"));
    }

    #[test]
    fn epub_books_give_title_authors_and_publisher() {
        let container = br#"<container><rootfiles><rootfile full-path="OEBPS/a &amp; b.opf" media-type="application/oebps-package+xml"/></rootfiles></container>"#;
        let package = br#"<package><metadata xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:title id="t">Sea &amp; Sky</dc:title><dc:creator opf:role="aut">Ann Lee</dc:creator><dc:creator>Bo Li</dc:creator><dc:publisher>Pub House</dc:publisher><dc:subject>Travel</dc:subject><dc:subject>Ships</dc:subject><dc:description>About both</dc:description></metadata></package>"#;
        let file = zip(&[
            ("mimetype", b"application/epub+zip", false),
            ("META-INF/container.xml", container, true),
            ("OEBPS/a & b.opf", package, true),
        ]);
        let p = read_with(&file, epub).unwrap();
        assert_eq!(
            (p.title.as_deref(), p.authors.as_deref(), p.publisher.as_deref()),
            (Some("Sea & Sky"), Some("Ann Lee; Bo Li"), Some("Pub House"))
        );
        assert_eq!(
            (p.subject.as_deref(), p.description.as_deref()),
            (Some("Travel; Ships"), Some("About both"))
        );
        // Without the container, or with one that names nothing in the file, it is not a book.
        assert!(read_with(&zip(&[("OEBPS/a & b.opf", package, true)]), epub).is_none());
        assert!(read_with(&zip(&[("META-INF/container.xml", container, true)]), epub).is_none());
        for n in 0..file.len() {
            let _ = read_with(&file[..n], epub);
            let mut flipped = file.clone();
            flipped[n] ^= 0xFF;
            let _ = read_with(&flipped, epub);
        }
    }

    #[test]
    fn a_pdf_gives_its_version_and_programs() {
        let of = |text: &str| read_with(text.as_bytes(), pdf_props).unwrap();
        let info = "4 0 obj\n<</Creator(Writer)/Producer<FEFF00500044>>>endobj\ntrailer<</Info 4 0 R>>";
        let p = of(&format!("%PDF-1.4\n{info}"));
        assert_eq!(
            (p.file_version.as_deref(), p.software.as_deref(), p.producer.as_deref()),
            (Some("1.4"), Some("Writer"), Some("PD"))
        );
        let version = |text: &str| of(text).file_version;
        assert_eq!(version("%PDF-1.4\n1 0 obj<</Type/Catalog/Version /1.7>>endobj").as_deref(), Some("1.7"));
        assert_eq!(version("%PDF-2.0\n1 0 obj<</Type/Catalog/Version/1.7>>endobj").as_deref(), Some("2.0"));
        assert_eq!(version("%PDF-x.y /Version"), None);
        assert_eq!(version("%PDF-1"), None);
        // Of an encrypted file only the version can be told.
        let p = of(&format!("%PDF-1.6\n{info}/Encrypt 5 0 R"));
        assert_eq!((p.file_version.as_deref(), p.software, p.producer), (Some("1.6"), None, None));
    }
}
