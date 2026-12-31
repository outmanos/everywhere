//! Searches that read file contents: hashes (`sha256:`, `dupe:sha256`) and text (`content:`).
//!
//! This module has the algorithms and the trait the query engine calls. The service implements
//! `ContentSource`: it opens the files, caches results and stops a search that would read too much.

use std::io::{self, Read};

use md5::Md5;
use memchr::memmem::Finder;
use regex::bytes::{Regex, RegexBuilder};
use sha1::Sha1;
use sha2::{Digest, Sha256};

use crate::source::ReadAt;

/// A hash `ContentSource` can supply.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum Algo {
    Md5,
    Sha1,
    Sha256,
    Crc32,
    Crc64,
}

impl Algo {
    pub fn parse(name: &str) -> Option<Self> {
        Some(match name {
            "md5" => Self::Md5,
            "sha1" => Self::Sha1,
            "sha256" => Self::Sha256,
            "crc" | "crc32" => Self::Crc32,
            "crc64" => Self::Crc64,
            _ => return None,
        })
    }

    /// The number this hash goes by in the wire protocol.
    pub fn code(self) -> u8 {
        match self {
            Self::Md5 => 0,
            Self::Sha1 => 1,
            Self::Sha256 => 2,
            Self::Crc32 => 3,
            // 4 to 10 are other columns asked for the same way (`proto::DISK_SIZE` and on).
            Self::Crc64 => 11,
        }
    }

    pub fn from_code(code: u8) -> Option<Self> {
        [Self::Md5, Self::Sha1, Self::Sha256, Self::Crc32, Self::Crc64].into_iter().find(|a| a.code() == code)
    }

    /// Length of the digest in bytes.
    pub fn bytes(self) -> usize {
        match self {
            Self::Md5 => 16,
            Self::Sha1 => 20,
            Self::Sha256 => 32,
            Self::Crc32 => 4,
            Self::Crc64 => 8,
        }
    }
}

/// All the hashes of one file, made in a single pass.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Digests {
    pub md5: [u8; 16],
    pub sha1: [u8; 20],
    pub sha256: [u8; 32],
    pub crc32: [u8; 4],
    /// CRC-64 as xz and 7-Zip make it (ECMA-182, reflected).
    pub crc64: [u8; 8],
}

impl Digests {
    pub fn get(&self, algo: Algo) -> &[u8] {
        match algo {
            Algo::Md5 => &self.md5,
            Algo::Sha1 => &self.sha1,
            Algo::Sha256 => &self.sha256,
            Algo::Crc32 => &self.crc32,
            Algo::Crc64 => &self.crc64,
        }
    }
}

const CHUNK: usize = 256 * 1024;

/// CRC-64/XZ: the ECMA-182 polynomial, reflected, starting and ending with all bits set.
#[derive(Debug)]
struct Crc64(u64);

impl Crc64 {
    const TABLE: [u64; 256] = {
        let mut table = [0u64; 256];
        let mut i = 0;
        while i < 256 {
            let mut c = i as u64;
            let mut bit = 0;
            while bit < 8 {
                c = if c & 1 != 0 { (c >> 1) ^ 0xC96C_5795_D787_0F42 } else { c >> 1 };
                bit += 1;
            }
            table[i] = c;
            i += 1;
        }
        table
    };

    fn new() -> Self {
        Crc64(u64::MAX)
    }

    fn update(&mut self, bytes: &[u8]) {
        for &b in bytes {
            self.0 = Self::TABLE[((self.0 ^ u64::from(b)) & 0xFF) as usize] ^ (self.0 >> 8);
        }
    }

    fn finalize(self) -> u64 {
        !self.0
    }
}

fn read_some(r: &mut dyn Read, buf: &mut [u8]) -> io::Result<usize> {
    loop {
        match r.read(buf) {
            Err(e) if e.kind() == io::ErrorKind::Interrupted => {}
            other => return other,
        }
    }
}

/// What a whole file is as text.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct TextFacts {
    /// Every byte is part of a character written in UTF-8.
    pub utf8: bool,
    /// Its lines as Everything counts them: after a line end at the end of the file comes one more, empty line, and an
    /// empty file has none. `None` for a file that is not text.
    pub lines: Option<u64>,
}

/// Reads everything `r` yields as text. `stop` is asked between blocks; when it says so the result is `None`.
pub fn text_facts(r: &mut dyn Read, stop: &dyn Fn() -> bool) -> io::Result<Option<TextFacts>> {
    let mut buf = vec![0u8; CHUNK];
    // What is left of the block before: the start of a character, or half a UTF-16 unit.
    let mut kept = 0;
    let (mut utf8, mut text, mut lines, mut empty, mut first) = (true, true, 0u64, true, true);
    let mut wide: Option<fn([u8; 2]) -> u16> = None;
    loop {
        if stop() {
            return Ok(None);
        }
        let n = read_some(r, &mut buf[kept..])?;
        if n == 0 {
            // A character cut off at the end of the file.
            utf8 &= kept == 0;
            break;
        }
        empty = false;
        let have = kept + n;
        // Two bytes tell the byte order, and a read may give one.
        if first && have < 2 {
            kept = have;
            continue;
        }
        if first {
            wide = match buf[..2] {
                [0xFF, 0xFE] => Some(u16::from_le_bytes),
                [0xFE, 0xFF] => Some(u16::from_be_bytes),
                _ => None,
            };
            first = false;
        }
        let block = &buf[..have];
        let rest = if let Some(unit) = wide {
            // A byte order mark is not UTF-8 itself.
            utf8 = false;
            for &pair in block.as_chunks::<2>().0 {
                lines += u64::from(unit(pair) == 0x0A);
            }
            have % 2
        } else {
            text &= !block.contains(&0);
            lines += memchr::memchr_iter(b'\n', block).count() as u64;
            match std::str::from_utf8(block) {
                Ok(_) => 0,
                Err(e) if utf8 && e.error_len().is_none() => have - e.valid_up_to(),
                Err(_) => {
                    utf8 = false;
                    0
                }
            }
        };
        // Counted already, so what is kept must not hold a line end: the start of a character never does.
        buf.copy_within(have - rest..have, 0);
        kept = rest;
    }
    // A file of one byte never got as far as its byte order.
    if first && kept > 0 {
        text = buf[0] != 0;
        utf8 = buf[0] < 0x80;
        lines = u64::from(buf[0] == b'\n');
    }
    Ok(Some(TextFacts { utf8, lines: text.then_some(lines + u64::from(!empty)) }))
}

/// The hashes of a file as far as it was read.
#[derive(Debug)]
pub struct Digesting {
    md5: Md5,
    sha1: Sha1,
    sha256: Sha256,
    crc: crc32fast::Hasher,
    crc64: Crc64,
    read: u64,
}

impl Default for Digesting {
    fn default() -> Self {
        Digesting {
            md5: Md5::new(),
            sha1: Sha1::new(),
            sha256: Sha256::new(),
            crc: crc32fast::Hasher::new(),
            crc64: Crc64::new(),
            read: 0,
        }
    }
}

impl Digesting {
    /// How many bytes it has had.
    pub fn read(&self) -> u64 {
        self.read
    }

    /// Goes on with what `r` yields, to its end (true) or until `stop`, which is asked between blocks.
    pub fn go_on(&mut self, r: &mut dyn Read, stop: &dyn Fn() -> bool) -> io::Result<bool> {
        let mut buf = vec![0u8; CHUNK];
        loop {
            if stop() {
                return Ok(false);
            }
            let n = read_some(r, &mut buf)?;
            if n == 0 {
                return Ok(true);
            }
            self.md5.update(&buf[..n]);
            self.sha1.update(&buf[..n]);
            self.sha256.update(&buf[..n]);
            self.crc.update(&buf[..n]);
            self.crc64.update(&buf[..n]);
            self.read += n as u64;
        }
    }

    pub fn finish(self) -> Digests {
        Digests {
            md5: self.md5.finalize().into(),
            sha1: self.sha1.finalize().into(),
            sha256: self.sha256.finalize().into(),
            crc32: self.crc.finalize().to_be_bytes(),
            crc64: self.crc64.finalize().to_be_bytes(),
        }
    }
}

/// Hashes everything `r` yields. `stop` is asked between blocks; when it says so the result is `None`.
pub fn digest_reader(r: &mut dyn Read, stop: &dyn Fn() -> bool) -> io::Result<Option<Digests>> {
    let mut digesting = Digesting::default();
    Ok(digesting.go_on(r, stop)?.then(|| digesting.finish()))
}

/// Ways a piece of text can be written in a file.
pub const UTF8: u8 = 1;
pub const UTF16LE: u8 = 2;
pub const UTF16BE: u8 = 4;
/// One byte per character, as ISO 8859-1.
pub const ANSI: u8 = 8;

/// A bounded excerpt from a matching line. `column` is the first displayed character (1-based).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct MatchLine {
    pub number: usize,
    pub column: usize,
    pub text: String,
}

fn decode_excerpt(bytes: &[u8], encoding: u8) -> String {
    match encoding {
        UTF16LE | UTF16BE => {
            let units: Vec<u16> = bytes
                .as_chunks::<2>()
                .0
                .iter()
                .map(|b| {
                    if encoding == UTF16LE {
                        u16::from_le_bytes([b[0], b[1]])
                    } else {
                        u16::from_be_bytes([b[0], b[1]])
                    }
                })
                .collect();
            String::from_utf16_lossy(&units)
        }
        ANSI => bytes.iter().map(|&b| char::from(b)).collect(),
        _ => String::from_utf8_lossy(bytes).into_owned(),
    }
}

/// Text to look for in file contents, spelled in each encoding asked for.
#[derive(Debug, Clone)]
pub struct Needle {
    /// Each spelling, and whether it is UTF-16, which only counts at an even offset in the file.
    finders: Vec<(Finder<'static>, u8)>,
    /// A search by pattern or by whole word reads the start of the file whole and matches this.
    regex: Option<Regex>,
    longest: usize,
    /// Letters match in either case: ASCII letters only, and the bytes searched are lowercased.
    fold: bool,
    /// What this search is, for a cache: the text, encodings and case.
    id: Vec<u8>,
    /// Only at the very start of the file (`start-with:content:`).
    at_start: bool,
}

impl Needle {
    /// `None` when `text` is empty.
    pub fn new(text: &str, encodings: u8, match_case: bool) -> Option<Self> {
        if text.is_empty() {
            return None;
        }
        let mut variants: Vec<(Vec<u8>, u8)> = Vec::new();
        if encodings & UTF8 != 0 {
            variants.push((text.as_bytes().to_vec(), UTF8));
        }
        if encodings & UTF16LE != 0 {
            variants.push((text.encode_utf16().flat_map(u16::to_le_bytes).collect(), UTF16LE));
        }
        if encodings & UTF16BE != 0 {
            variants.push((text.encode_utf16().flat_map(u16::to_be_bytes).collect(), UTF16BE));
        }
        if encodings & ANSI != 0 {
            let bytes: Option<Vec<u8>> = text.chars().map(|c| u8::try_from(u32::from(c)).ok()).collect();
            variants.extend(bytes.map(|b| (b, ANSI)));
        }
        variants.sort();
        variants.dedup();
        if !match_case {
            variants.iter_mut().for_each(|v| v.0.make_ascii_lowercase());
        }
        let longest = variants.iter().map(|v| v.0.len()).max().unwrap_or(0);
        let mut id = vec![encodings, u8::from(match_case)];
        id.extend_from_slice(text.as_bytes());
        Some(Self {
            finders: variants.iter().map(|(v, wide)| (Finder::new(v).into_owned(), *wide)).collect(),
            regex: None,
            longest,
            fold: !match_case,
            id,
            at_start: false,
        })
    }

    /// Bytes looked for as they are, in no encoding (`binary:`, `hex:`). `None` when there are none.
    pub fn bytes(bytes: Vec<u8>) -> Option<Self> {
        if bytes.is_empty() {
            return None;
        }
        let mut id = vec![0x40, 1];
        id.extend_from_slice(&bytes);
        Some(Self {
            longest: bytes.len(),
            finders: vec![(Finder::new(&bytes).into_owned(), 0)],
            regex: None,
            fold: false,
            id,
            at_start: false,
        })
    }

    /// The same search, matching only at the start of the file.
    pub fn at_start(mut self) -> Self {
        self.at_start = true;
        self.id.insert(0, 0x20);
        self
    }

    /// Text read as a regular expression, or as a whole word, looked for in the file as UTF-8 text
    /// (letters of any script ignore case unless `match_case`).
    pub fn pattern(text: &str, match_case: bool, regex: bool, whole_word: bool) -> Result<Self, String> {
        let source = match (regex, whole_word) {
            (true, true) => format!(r"\b(?:{text})\b"),
            (true, false) => text.to_owned(),
            (false, _) => format!(r"\b{}\b", regex::escape(text)),
        };
        let re = RegexBuilder::new(&source)
            .case_insensitive(!match_case)
            .size_limit(1 << 22)
            .build()
            .map_err(|e| format!("not a regular expression: {}", crate::query::short_regex_error(&e)))?;
        let mut id = vec![0x80 | u8::from(regex) | u8::from(whole_word) << 1, u8::from(match_case)];
        id.extend_from_slice(text.as_bytes());
        Ok(Self { finders: Vec::new(), regex: Some(re), longest: 1, fold: false, id, at_start: false })
    }

    /// Whether this is a regular expression or whole word search, which reads the file into memory.
    pub fn is_pattern(&self) -> bool {
        self.regex.is_some()
    }

    pub fn id(&self) -> &[u8] {
        &self.id
    }

    /// Matching lines from an already bounded file prefix. Matches retain the search engine's
    /// byte/encoding/case semantics, including patterns spanning line breaks. Work and output are capped.
    pub fn matching_lines(&self, data: &[u8], max_lines: usize) -> Vec<MatchLine> {
        let mut out = std::collections::BTreeMap::new();
        let folded;
        let searched = if self.fold {
            folded = data.to_ascii_lowercase();
            folded.as_slice()
        } else {
            data
        };
        let mut collect = |ranges: Vec<(usize, usize)>, encoding: u8| {
            let wide = encoding == UTF16LE || encoding == UTF16BE;
            if !wide && data.contains(&0) {
                return;
            }
            let stride = if wide { 2 } else { 1 };
            let mut starts = vec![0];
            for (i, unit) in data.chunks_exact(stride).enumerate() {
                let newline = if !wide {
                    unit[0] == b'\n'
                } else if encoding == UTF16LE {
                    unit == [10, 0]
                } else {
                    unit == [0, 10]
                };
                if newline {
                    starts.push((i + 1) * stride);
                }
            }
            for (start, end) in ranges {
                if wide && start % 2 != 0 {
                    continue;
                }
                let first = starts.partition_point(|&s| s <= start).saturating_sub(1);
                let last = starts.partition_point(|&s| s < end.max(start + 1)).saturating_sub(1);
                for line in first..=last {
                    if out.len() >= max_lines {
                        return;
                    }
                    let from = starts[line];
                    let to = starts.get(line + 1).copied().unwrap_or(data.len());
                    let text = decode_excerpt(&data[from..to], encoding);
                    let match_column =
                        decode_excerpt(&data[from..start.clamp(from, to)], encoding).chars().count();
                    let skip = match_column.saturating_sub(160);
                    let excerpt: String = text
                        .chars()
                        .skip(skip)
                        .take(512)
                        .map(|c| if c.is_control() && c != '\t' { ' ' } else { c })
                        .collect();
                    out.entry(line + 1).or_insert(MatchLine {
                        number: line + 1,
                        column: skip + 1,
                        text: excerpt.trim_end().to_owned(),
                    });
                }
            }
        };
        if let Some(regex) = &self.regex {
            collect(
                regex
                    .find_iter(data)
                    .take(max_lines.clamp(4096, 100_000))
                    .map(|m| (m.start(), m.end()))
                    .collect(),
                UTF8,
            );
        } else {
            for (finder, encoding) in &self.finders {
                collect(
                    finder
                        .find_iter(searched)
                        .take(max_lines.clamp(4096, 100_000))
                        .map(|at| (at, at + finder.needle().len()))
                        .collect(),
                    *encoding,
                );
            }
        }
        out.into_values().collect()
    }

    /// False when the text cannot be written in any of the encodings, so nothing can match.
    pub fn can_match(&self) -> bool {
        self.regex.is_some() || !self.finders.is_empty()
    }
}

/// Whether `finder` matches in `data`, which starts `base` bytes into the file; UTF-16 text starts at an even offset.
fn found_at(finder: &Finder<'_>, data: &[u8], base: u64, wide: bool) -> bool {
    let mut from = 0;
    while let Some(p) = finder.find(&data[from..]) {
        let at = from + p;
        if !wide || (base + at as u64).is_multiple_of(2) {
            return true;
        }
        from = at + 1;
    }
    false
}

/// Whether the first `limit` bytes of `r` hold `needle`. `None` when `stop` ended the read. A pattern
/// search keeps those bytes in memory, so the caller keeps `limit` modest for one (see `Needle::is_pattern`).
pub fn scan(
    r: &mut dyn Read,
    needle: &Needle,
    limit: u64,
    stop: &dyn Fn() -> bool,
) -> io::Result<Option<bool>> {
    if !needle.can_match() {
        return Ok(Some(false));
    }
    if let Some(re) = &needle.regex {
        let mut text = Vec::new();
        let want = limit;
        let mut block = vec![0u8; CHUNK];
        while (text.len() as u64) < want {
            if stop() {
                return Ok(None);
            }
            let n = read_some(r, &mut block[..CHUNK.min((want - text.len() as u64) as usize)])?;
            if n == 0 {
                break;
            }
            text.extend_from_slice(&block[..n]);
        }
        return Ok(Some(re.is_match(&text)));
    }
    if needle.at_start {
        let mut head = vec![0u8; needle.longest];
        let mut have = 0;
        while have < head.len() {
            let n = read_some(r, &mut head[have..])?;
            if n == 0 {
                break;
            }
            have += n;
        }
        head.truncate(have);
        if needle.fold {
            head.make_ascii_lowercase();
        }
        return Ok(Some(needle.finders.iter().any(|(f, _)| head.starts_with(f.needle()))));
    }
    let keep = needle.longest - 1; // enough to catch a match that straddles two blocks
    let mut buf = vec![0u8; keep + CHUNK];
    let (mut have, mut total) = (0usize, 0u64);
    // Where `buf[0]` is in the file.
    let mut base = 0u64;
    while total < limit {
        if stop() {
            return Ok(None);
        }
        let want = CHUNK.min(usize::try_from(limit - total).unwrap_or(CHUNK));
        let n = read_some(r, &mut buf[have..have + want])?;
        if n == 0 {
            break;
        }
        total += n as u64;
        let end = have + n;
        if needle.fold {
            buf[have..end].make_ascii_lowercase();
        }
        let seen = &buf[..end];
        if needle
            .finders
            .iter()
            .any(|(f, encoding)| found_at(f, seen, base, *encoding == UTF16LE || *encoding == UTF16BE))
        {
            return Ok(Some(true));
        }
        let k = keep.min(end);
        base += (end - k) as u64;
        buf.copy_within(end - k..end, 0);
        have = k;
    }
    Ok(Some(false))
}

/// The URL of an internet shortcut (`.url`, an INI file): the `URL=` line of its `[InternetShortcut]` section.
pub fn url_of(head: &[u8]) -> Option<String> {
    let text = String::from_utf8_lossy(head.strip_prefix(b"\xEF\xBB\xBF").unwrap_or(head)).into_owned();
    let mut in_section = false;
    for line in text.lines().map(str::trim) {
        if line.starts_with('[') {
            in_section = line.eq_ignore_ascii_case("[InternetShortcut]");
        } else if in_section
            && let Some((key, value)) = line.split_once('=')
            && key.trim().eq_ignore_ascii_case("url")
        {
            return Some(value.trim().to_owned());
        }
    }
    None
}

/// The target path of a Windows shortcut (`.lnk`, the Shell Link format): the local path, or the network share and
/// path, from its link information; else its relative path. `None` when the bytes are not a shortcut or name no path.
/// Every offset is checked against the bytes read.
pub fn shortcut_target(head: &[u8]) -> Option<String> {
    const CLSID: [u8; 16] = [1, 0x14, 2, 0, 0, 0, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46];
    let u16_at = |at: usize| head.get(at..at + 2).map(|b| u16::from_le_bytes([b[0], b[1]]) as usize);
    let u32_at =
        |at: usize| head.get(at..at + 4).map(|b| u32::from_le_bytes([b[0], b[1], b[2], b[3]]) as usize);
    // A string that ends at a zero: one byte a character, or two (UTF-16).
    let ansi_at = |at: usize| -> Option<String> {
        let rest = head.get(at..)?;
        let end = rest.iter().position(|&b| b == 0)?;
        Some(rest[..end].iter().map(|&b| char::from(b)).collect())
    };
    let wide_at = |at: usize| -> Option<String> {
        let rest = head.get(at..)?;
        let units: Vec<u16> =
            rest.as_chunks::<2>().0.iter().map(|c| u16::from_le_bytes(*c)).take_while(|&u| u != 0).collect();
        (units.len() * 2 < rest.len()).then(|| String::from_utf16_lossy(&units))
    };
    if u32_at(0)? != 0x4C || head.get(4..20)? != CLSID {
        return None;
    }
    let flags = u32_at(0x14)?;
    let mut pos: usize = 0x4C;
    if flags & 0x1 != 0 {
        pos = pos.checked_add(2 + u16_at(pos)?)?;
    }
    if flags & 0x2 != 0 {
        let info = pos;
        let size = u32_at(info)?;
        let header = u32_at(info + 4)?;
        let info_flags = u32_at(info + 8)?;
        let suffix = {
            let unicode = (header >= 0x24).then(|| u32_at(info + 32)).flatten().filter(|&o| o != 0);
            match unicode {
                Some(offset) => wide_at(info.checked_add(offset)?),
                None => ansi_at(info.checked_add(u32_at(info + 24)?)?),
            }
            .unwrap_or_default()
        };
        if info_flags & 0x1 != 0 {
            let unicode = (header >= 0x24).then(|| u32_at(info + 28)).flatten().filter(|&o| o != 0);
            let base = match unicode {
                Some(offset) => wide_at(info.checked_add(offset)?),
                None => ansi_at(info.checked_add(u32_at(info + 16)?)?),
            };
            if let Some(base) = base.filter(|b| !b.is_empty()) {
                return Some(base + &suffix);
            }
        }
        if info_flags & 0x2 != 0 {
            let network = info.checked_add(u32_at(info + 20)?)?;
            let share = ansi_at(network.checked_add(u32_at(network + 8)?)?)?;
            if !share.is_empty() {
                return Some(if suffix.is_empty() { share } else { format!("{share}\\{suffix}") });
            }
        }
        pos = info.checked_add(size)?;
    }
    // The strings after the link information: name (description), relative path, working folder, arguments, icon.
    let unicode = flags & 0x80 != 0;
    let string = |pos: &mut usize| -> Option<String> {
        let count = u16_at(*pos)?;
        let start = *pos + 2;
        let bytes = if unicode { count * 2 } else { count };
        let raw = head.get(start..start + bytes)?;
        *pos = start + bytes;
        Some(if unicode {
            String::from_utf16_lossy(
                &raw.as_chunks::<2>().0.iter().map(|c| u16::from_le_bytes(*c)).collect::<Vec<_>>(),
            )
        } else {
            raw.iter().map(|&b| char::from(b)).collect()
        })
    };
    let mut relative = None;
    for bit in [0x4, 0x8, 0x10, 0x20, 0x40] {
        if flags & bit != 0 {
            let text = string(&mut pos)?;
            if bit == 0x8 {
                relative = Some(text).filter(|p| !p.is_empty());
            }
        }
    }
    // Windows' own shortcuts often name their target only as shell items plus a path with environment variables
    // (`%windir%\system32\mstsc.exe`) in an extra data block; that path, with the variables this process has.
    if flags & 0x200 != 0 {
        while let Some(size) = u32_at(pos).filter(|&s| s >= 8) {
            if u32_at(pos + 4)? == 0xA000_0001 {
                let path = wide_at(pos + 8 + 260).filter(|p| !p.is_empty()).or_else(|| ansi_at(pos + 8))?;
                return Some(expand_variables(&path));
            }
            pos = pos.checked_add(size)?;
        }
    }
    relative
}

/// `%NAME%` replaced by the environment variable's value where it is set; other text as it is.
fn expand_variables(text: &str) -> String {
    let mut out = String::with_capacity(text.len());
    let mut rest = text;
    while let Some(start) = rest.find('%') {
        out.push_str(&rest[..start]);
        let after = &rest[start + 1..];
        match after.find('%').map(|end| (&after[..end], end)) {
            Some((name, end)) if !name.is_empty() => {
                match std::env::var(name) {
                    Ok(value) => out.push_str(&value),
                    Err(_) => {
                        out.push('%');
                        out.push_str(name);
                        out.push('%');
                    }
                }
                rest = &after[end + 1..];
            }
            _ => {
                out.push('%');
                rest = after;
            }
        }
    }
    out.push_str(rest);
    out
}

/// When a file in the Recycle Bin was deleted, as FILETIME, from the start of its `$I` file: a version (1 or 2), the
/// size, then the time. `None` for another file or a time of 0.
pub fn recycled_at(head: &[u8]) -> Option<i64> {
    let word = |at: usize| head.get(at..at + 8).map(|b| i64::from_le_bytes(b.try_into().unwrap_or([0; 8])));
    matches!(word(0)?, 1 | 2).then_some(())?;
    word(16).filter(|&at| at > 0)
}

/// A Windows shell property's value: a yes or no, a time (FILETIME, UTC), or the text Explorer shows for it.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum ShellValue {
    Bool(bool),
    Time(i64),
    Text(String),
    /// A whole number (`System.Rating`, 1 to 99).
    Number(u64),
}

/// What the query engine asks for when a search reads file contents. The engine only asks about
/// files the caller may read.
pub trait ContentSource: Sync {
    /// The hashes of a file; `None` if it cannot be read or reading was stopped.
    fn digests(&self, id: u32) -> Option<Digests>;
    /// Whether a file holds `needle`; `None` if it cannot be read or reading was stopped.
    fn contains(&self, id: u32, needle: &Needle) -> Option<bool>;
    /// Bytes the file takes on disk (whole blocks); `None` if it cannot be looked at or reading was stopped.
    fn disk_size(&self, id: u32) -> Option<u64>;
    /// How many names the file has; `None` if it cannot be looked at or reading was stopped.
    fn hard_links(&self, id: u32) -> Option<u64>;
    /// The file's number on its file system (the inode), for files and folders; `None` if it cannot be
    /// looked at or reading was stopped.
    fn file_id(&self, id: u32) -> Option<u64>;
    /// The file number of the folder the entry is in; `None` for a root, or if it cannot be looked at.
    fn parent_file_id(&self, id: u32) -> Option<u64>;
    /// The paths of every name the file has, itself included; `None` if it cannot be looked at or reading was stopped.
    fn hard_link_paths(&self, id: u32) -> Option<Vec<Vec<u8>>>;
    /// The first bytes of a file, for `file-signature:` and `character-encoding:`.
    fn head(&self, id: u32, _len: usize) -> Option<Vec<u8>> {
        let _ = id;
        None
    }
    /// The last bytes of a file, for `last-4-bytes:`.
    fn tail(&self, id: u32, _len: usize) -> Option<Vec<u8>> {
        let _ = id;
        None
    }
    /// How a file reads as text, for `valid-utf8:` and `text-plain-line-count:`; `None` if it cannot be read whole.
    fn text_facts(&self, id: u32) -> Option<TextFacts> {
        let _ = id;
        None
    }
    /// How many entries the container file lists, for `container-file-count:`.
    fn container_count(&self, id: u32) -> Option<u64> {
        let _ = id;
        None
    }
    /// The names inside the container file, for `container-filenames:`.
    fn container_names(&self, id: u32) -> Option<Vec<String>> {
        let _ = id;
        None
    }
    /// The type Explorer shows for the entry (`Text Document`, `File folder`), for `type:` (Windows).
    fn type_name(&self, id: u32) -> Option<String> {
        let _ = id;
        None
    }
    /// Whether the Windows Search index has the entry for `query` (Advanced Query Syntax), for `system-index:`
    /// (Windows); `None` when it cannot be asked.
    fn system_index(&self, id: u32, query: &str) -> Option<bool> {
        let _ = (id, query);
        None
    }
    /// Whether the file is the program of a running process, for `is-running:` (Windows).
    fn running(&self, id: u32) -> bool {
        let _ = id;
        false
    }
    /// The account that owns the file (`PC\user`), for `owner:` where the index keeps no owner (Windows).
    fn owner(&self, id: u32) -> Option<String> {
        let _ = id;
        None
    }
    /// The names of the file's alternate data streams, for `alternate-data-stream-names:` and `-count:`.
    fn streams(&self, id: u32) -> Option<Vec<String>> {
        let _ = id;
        None
    }
    /// A Windows shell property of the entry by its canonical name (`System.ComputerName`), for the search functions
    /// that Windows' property system answers (Windows). `fast`: one Windows keeps itself, so the file is not read.
    fn shell(&self, id: u32, name: &str, fast: bool) -> Option<ShellValue> {
        let _ = (id, name, fast);
        None
    }
    /// The properties read from the file now, for `from-disk:`; `None` if it is not a kind whose properties are read,
    /// cannot be read, or reading was stopped.
    fn props(&self, id: u32) -> Option<crate::props::Props> {
        let _ = id;
        None
    }
    /// Whether to look at no more files: the search was cancelled or its time is up (`stopped` then says why).
    fn over(&self) -> bool {
        self.stopped().is_some()
    }
    /// Why reading was stopped before every file asked about was read, if it was.
    fn stopped(&self) -> Option<String>;
    /// A step of the search is about to look at `total` files: for a progress bar. Steps add up.
    fn begin(&self, _total: u64) {}
    /// One of the files announced with `begin` has been looked at.
    fn step(&self) {}
}

/// Exactly `len` bytes at `off`, or `None` when they are not all there.
fn read_at(src: &dyn ReadAt, off: u64, len: usize) -> Option<Vec<u8>> {
    let mut buf = vec![0u8; len];
    src.read_exact_at(&mut buf, off).ok()?;
    Some(buf)
}

/// The most names a container listing keeps, and the most bytes of them, so a hostile file cannot make a search
/// allocate without end.
const MAX_NAMES: usize = 4096;
const MAX_NAME_BYTES: usize = 1 << 20;
/// The most block headers a RAR walk reads.
const MAX_BLOCKS: u32 = 1_000_000;

/// What a container file lists, whichever kind its first bytes say it is: zip, or RAR (versions 4 and 5). How many
/// entries, and (when asked for) their names. A 7z file's listing is compressed by default and is not read.
pub fn container_entries(src: &dyn ReadAt, len: u64, names: bool) -> Option<(u64, Vec<String>)> {
    let head = read_at(src, 0, len.min(8) as usize)?;
    if head.starts_with(b"Rar!\x1A\x07\x01\x00") {
        return rar5_entries(src, len, names);
    }
    if head.starts_with(b"Rar!\x1A\x07\x00") {
        return rar4_entries(src, len, names);
    }
    zip_entries(src, len, names)
}

/// Keeps `name` if names are wanted and the bounds allow.
fn keep_name(out: &mut Vec<String>, bytes: &mut usize, names: bool, name: &[u8]) {
    if names && out.len() < MAX_NAMES && *bytes < MAX_NAME_BYTES {
        let name = String::from_utf8_lossy(name).into_owned();
        *bytes += name.len();
        out.push(name);
    }
}

/// RAR 5: a chain of blocks, each a CRC, its header's size and the header (type, flags, then the type's fields), and
/// for a file its packed data. Variable-length numbers are 7 bits a byte, low first.
fn rar5_entries(src: &dyn ReadAt, len: u64, names: bool) -> Option<(u64, Vec<String>)> {
    fn vint(b: &[u8], at: &mut usize) -> Option<u64> {
        let mut v = 0u64;
        for shift in (0..70).step_by(7) {
            let byte = *b.get(*at)?;
            *at += 1;
            v |= u64::from(byte & 0x7F).checked_shl(shift)?;
            if byte & 0x80 == 0 {
                return Some(v);
            }
        }
        None
    }
    let (mut pos, mut count, mut out, mut bytes) = (8u64, 0u64, Vec::new(), 0usize);
    for _ in 0..MAX_BLOCKS {
        // The CRC, then the header size in at most 3 bytes (a header is at most 2 MB).
        let Some(start) = read_at(src, pos, 7.min(len.saturating_sub(pos)) as usize) else { break };
        let mut at = 4;
        let Some(size) = vint(&start, &mut at) else { break };
        if size == 0 || size > 2 << 20 {
            break;
        }
        let Some(header) = read_at(src, pos + at as u64, size as usize) else { break };
        let mut h = 0;
        let (Some(kind), Some(flags)) = (vint(&header, &mut h), vint(&header, &mut h)) else { break };
        if flags & 1 != 0 && vint(&header, &mut h).is_none() {
            break;
        }
        let data = if flags & 2 != 0 { vint(&header, &mut h)? } else { 0 };
        match kind {
            // A file. One continued from the previous volume was counted there.
            2 if flags & 8 == 0 => {
                let file_flags = vint(&header, &mut h)?;
                vint(&header, &mut h)?;
                vint(&header, &mut h)?;
                h += if file_flags & 2 != 0 { 4 } else { 0 } + if file_flags & 4 != 0 { 4 } else { 0 };
                vint(&header, &mut h)?;
                vint(&header, &mut h)?;
                let name_len = vint(&header, &mut h)? as usize;
                count += 1;
                if let Some(name) = header.get(h..h.checked_add(name_len)?) {
                    keep_name(&mut out, &mut bytes, names, name);
                }
            }
            // Encrypted headers follow, or the end.
            4 | 5 => break,
            _ => {}
        }
        pos = pos.checked_add(at as u64)?.checked_add(size)?.checked_add(data)?;
        if pos >= len {
            break;
        }
    }
    Some((count, out))
}

/// RAR 4: blocks of a CRC, a type, flags and the header's size, plus a data size where the flags say; a file
/// block's name follows its fixed fields.
fn rar4_entries(src: &dyn ReadAt, len: u64, names: bool) -> Option<(u64, Vec<String>)> {
    let le16 = |b: &[u8], i: usize| u16::from_le_bytes([b[i], b[i + 1]]);
    let le32 = |b: &[u8], i: usize| u32::from_le_bytes([b[i], b[i + 1], b[i + 2], b[i + 3]]);
    let (mut pos, mut count, mut out, mut bytes) = (7u64, 0u64, Vec::new(), 0usize);
    for _ in 0..MAX_BLOCKS {
        let Some(base) = read_at(src, pos, 7) else { break };
        let (kind, flags, size) = (base[2], le16(&base, 3), u64::from(le16(&base, 5)));
        if size < 7 {
            break;
        }
        let Some(header) = read_at(src, pos, size as usize) else { break };
        let mut data = if flags & 0x8000 != 0 && size >= 11 { u64::from(le32(&header, 7)) } else { 0 };
        match kind {
            // The main header: with its headers encrypted, nothing more can be read.
            0x73 if flags & 0x80 != 0 => return None,
            0x74 if size >= 32 => {
                let name_len = usize::from(le16(&header, 26));
                let mut name_at = 32;
                if flags & 0x100 != 0 && size >= 40 {
                    data |= u64::from(le32(&header, 32)) << 32;
                    name_at = 40;
                }
                // A file continued from the previous volume was counted there.
                if flags & 1 == 0 {
                    count += 1;
                    if let Some(name) = header.get(name_at..name_at + name_len) {
                        // A Unicode name follows the plain one after a zero byte.
                        let plain = name.split(|&b| b == 0).next().unwrap_or(name);
                        keep_name(&mut out, &mut bytes, names, plain);
                    }
                }
            }
            0x7B => break,
            _ => {}
        }
        pos = pos.checked_add(size)?.checked_add(data)?;
        if pos >= len {
            break;
        }
    }
    Some((count, out))
}

/// What a zip container lists: how many entries the central directory says, and (when asked for) the
/// names in it, bounded so a hostile file cannot make the search allocate without end.
pub fn zip_entries(src: &dyn ReadAt, len: u64, names: bool) -> Option<(u64, Vec<String>)> {
    const EOCD: u32 = 0x0605_4b50;
    const CENTRAL: u32 = 0x0201_4b50;
    let tail_len = len.min(70_000) as usize;
    if tail_len < 22 {
        return None;
    }
    let tail = read_at(src, len - tail_len as u64, tail_len)?;
    let mut eocd = None;
    for at in (0..=tail_len - 4).rev() {
        if tail[at..at + 4] == EOCD.to_le_bytes() {
            eocd = Some(at);
            break;
        }
    }
    let eocd = eocd?;
    if eocd + 22 > tail_len {
        return None;
    }
    let field = |at: usize, n: usize| -> Option<usize> {
        let mut v = 0u64;
        for (i, &b) in tail.get(at..at + n)?.iter().enumerate() {
            v |= u64::from(b) << (8 * i);
        }
        Some(v as usize)
    };
    let listed = field(eocd + 10, 2)? as u64;
    let mut at = field(eocd + 16, 4)? as u64;
    let mut count = 0u64;
    let mut out = Vec::new();
    let mut name_bytes = 0usize;
    for _ in 0..1_000_000u32 {
        let Some(head) = read_at(src, at, 46) else { break };
        if head[..4] != CENTRAL.to_le_bytes() {
            break;
        }
        count += 1;
        let name_len = u16::from_le_bytes([head[28], head[29]]) as usize;
        let extra_len = u16::from_le_bytes([head[30], head[31]]) as u64;
        let comment_len = u16::from_le_bytes([head[32], head[33]]) as u64;
        if names
            && out.len() < MAX_NAMES
            && name_bytes < MAX_NAME_BYTES
            && let Some(name) = read_at(src, at + 46, name_len.min(1024))
        {
            let name = String::from_utf8_lossy(&name).into_owned();
            name_bytes += name.len();
            out.push(name);
        }
        at = at.checked_add(46 + name_len as u64 + extra_len + comment_len)?;
        if listed != u16::MAX as u64 && count >= listed {
            break;
        }
    }
    let total = if listed == u16::MAX as u64 { count } else { listed };
    Some((total, out))
}

/// The content type a file's first bytes give, in the names the manual lists for `file-signature:`.
pub fn signature(head: &[u8]) -> Option<&'static str> {
    let starts = |s: &[u8]| head.starts_with(s);
    if starts(b"%PDF-") {
        return Some("application/pdf");
    }
    if starts(b"Rar!\x1A\x07") {
        return Some("application/vnd.rar");
    }
    if starts(b"7z\xBC\xAF\x27\x1C") {
        return Some("application/x-7z-compressed");
    }
    if starts(b"MZ") {
        return Some("application/x-msdownload");
    }
    if starts(b"\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1") {
        return Some("application/x-ole-storage");
    }
    if starts(b"PK\x03\x04") || starts(b"PK\x05\x06") || starts(b"PK\x07\x08") {
        return Some("application/zip");
    }
    if starts(b"fLaC") {
        return Some("audio/flac");
    }
    if starts(b"MThd") {
        return Some("audio/midi");
    }
    if starts(b"ID3") || (head.len() >= 2 && head[0] == 0xFF && head[1] & 0xE0 == 0xE0 && head[1] & 0x06 != 0)
    {
        return Some("audio/mpeg");
    }
    if starts(b"OggS") {
        return Some("audio/ogg");
    }
    if starts(b"RIFF") {
        return match head.get(8..12) {
            Some(b"WAVE") => Some("audio/wav"),
            Some(b"AVI ") => Some("video/avi"),
            Some(b"WEBP") => Some("image/webp"),
            _ => None,
        };
    }
    if starts(b"BM") {
        return Some("image/bmp");
    }
    if starts(b"GIF87a") || starts(b"GIF89a") {
        return Some("image/gif");
    }
    if starts(b"\xFF\xD8") {
        return Some("image/jpeg");
    }
    if starts(b"\x89PNG\r\n\x1A\n") {
        return Some("image/png");
    }
    if starts(b"II*\0") || starts(b"MM\0*") {
        return Some("image/tiff");
    }
    if starts(b"\0\0\x01\0") {
        return Some("image/x-icon");
    }
    if starts(b"8BPS") {
        return Some("image/vnd.adobe.photoshop");
    }
    if starts(b"\x00\x00\x01\x00") {
        return Some("image/x-icon");
    }
    if starts(b"\x0A") && head.get(2).is_some_and(|&v| v <= 5) {
        return Some("image/x-pcx");
    }
    if starts(b"FLV\x01") {
        return Some("video/flv");
    }
    if starts(b"\x1A\x45\xDF\xA3") {
        return Some("video/x-matroska");
    }
    if head.get(4..8) == Some(b"ftyp") {
        return Some("video/mp4");
    }
    if starts(b"\x30\x26\xB2\x75\x8E\x66\xCF\x11") {
        return Some("video/x-ms-asf");
    }
    None
}

/// The character encoding a file's first bytes suggest, in the names the manual lists for
/// `character-encoding:`. A byte order mark decides it; otherwise NUL patterns and valid UTF-8 are
/// the evidence, and anything else is ANSI.
pub fn encoding(head: &[u8]) -> &'static str {
    if head.starts_with(&[0xEF, 0xBB, 0xBF]) {
        return "UTF-8";
    }
    if head.starts_with(&[0xFF, 0xFE]) {
        return "UTF-16 (LE)";
    }
    if head.starts_with(&[0xFE, 0xFF]) {
        return "UTF-16 (BE)";
    }
    let sample = &head[..head.len().min(64)];
    let zeros = sample.iter().filter(|&&b| b == 0).count();
    if zeros >= 4 {
        let even: Vec<u8> = sample.iter().step_by(2).copied().collect();
        let odd: Vec<u8> = sample.iter().skip(1).step_by(2).copied().collect();
        let even_zeros = even.iter().filter(|&&b| b == 0).count();
        let odd_zeros = odd.iter().filter(|&&b| b == 0).count();
        let text_like = |bytes: &[u8]| bytes.iter().all(|&b| b >= 0x20 || matches!(b, b'\t' | b'\n' | b'\r'));
        // Big-endian text keeps its NUL high bytes at even positions, little-endian at odd ones; the
        // other side must then look like text, which tells it from a binary header full of NULs.
        if even_zeros > odd_zeros && text_like(&odd) {
            return "UTF-16 (BE)";
        }
        if odd_zeros > even_zeros && text_like(&even) {
            return "UTF-16 (LE)";
        }
    }
    if std::str::from_utf8(sample).is_ok() && sample.iter().any(|&b| b >= 0x80) {
        return "UTF-8";
    }
    "ANSI"
}

#[cfg(test)]
mod tests {
    use super::*;

    /// Gives `step` bytes at a time, so characters and byte order marks are cut in two.
    struct Slowly<'a>(&'a [u8], usize);

    impl Read for Slowly<'_> {
        fn read(&mut self, buf: &mut [u8]) -> io::Result<usize> {
            let n = self.1.min(buf.len()).min(self.0.len());
            buf[..n].copy_from_slice(&self.0[..n]);
            self.0 = &self.0[n..];
            Ok(n)
        }
    }

    #[test]
    fn a_file_is_judged_as_text_whatever_the_reads_give() {
        let wide = |text: &str, big: bool| -> Vec<u8> {
            let units = std::iter::once(0xFEFF).chain(text.encode_utf16());
            units.flat_map(|u| if big { u.to_be_bytes() } else { u.to_le_bytes() }).collect()
        };
        let cases: Vec<(Vec<u8>, bool, Option<u64>)> = vec![
            (b"".to_vec(), true, Some(0)),
            (b"a".to_vec(), true, Some(1)),
            (b"\n".to_vec(), true, Some(2)),
            (b"\xE9".to_vec(), false, Some(1)),
            (b"one\ntwo".to_vec(), true, Some(2)),
            (b"one\r\ntwo\r\n".to_vec(), true, Some(3)),
            ("\u{FEFF}\u{e9}t\u{e9}\n\u{1F600}\n\n".as_bytes().to_vec(), true, Some(4)),
            (b"caf\xE9\nau lait".to_vec(), false, Some(2)),
            (b"cut \xF0\x9F\x98".to_vec(), false, Some(1)),
            (b"PK\0\n\n".to_vec(), true, None),
            // U+0A0A has the byte of a line end twice and is none.
            (wide("a\u{A0A}\nb", false), false, Some(2)),
            (wide("a\u{A0A}\nb\n", true), false, Some(3)),
        ];
        for (bytes, utf8, lines) in cases {
            for step in 1..=5 {
                let facts = text_facts(&mut Slowly(&bytes, step), &|| false).unwrap();
                assert_eq!(facts, Some(TextFacts { utf8, lines }), "{bytes:?} by {step}");
            }
        }
        assert_eq!(text_facts(&mut Slowly(b"a", 1), &|| true).unwrap(), None);
    }

    fn list(bytes: &[u8], names: bool) -> Option<(u64, Vec<String>)> {
        struct Mem<'a>(&'a [u8]);
        impl ReadAt for Mem<'_> {
            fn read_exact_at(&self, buf: &mut [u8], offset: u64) -> std::io::Result<()> {
                self.0.read_exact_at(buf, offset)
            }
        }
        container_entries(&Mem(bytes), bytes.len() as u64, names)
    }

    /// A RAR 5 block: CRC, header size, then the header (type, flags, the fields), then `data` bytes.
    fn rar5_block(kind: u8, flags: u8, fields: &[u8], data: usize) -> Vec<u8> {
        let mut header = vec![kind, flags | if data > 0 { 2 } else { 0 }];
        if data > 0 {
            header.push(u8::try_from(data).unwrap());
        }
        header.extend_from_slice(fields);
        let mut out = vec![0; 4];
        out.push(u8::try_from(header.len()).unwrap());
        out.extend(header);
        out.extend(vec![0xAA; data]);
        out
    }

    fn rar5_file(name: &[u8], continued: bool, data: usize) -> Vec<u8> {
        // File flags (with a time), sizes, attributes, the time, compression, host, then the name.
        let mut fields = vec![2, 5, 0x20, 0, 0, 0, 0, 0, 0];
        fields.push(u8::try_from(name.len()).unwrap());
        fields.extend_from_slice(name);
        rar5_block(2, if continued { 8 } else { 0 }, &fields, data)
    }

    fn rar4_block(kind: u8, flags: u16, fields: &[u8], data: u32) -> Vec<u8> {
        let flags = flags | if kind == 0x74 { 0x8000 } else { 0 };
        let size = u16::try_from(7 + fields.len()).unwrap();
        let mut out = vec![0, 0, kind];
        out.extend_from_slice(&flags.to_le_bytes());
        out.extend_from_slice(&size.to_le_bytes());
        out.extend_from_slice(fields);
        out.extend(vec![0xAA; data as usize]);
        out
    }

    fn rar4_file(name: &[u8], flags: u16, data: u32) -> Vec<u8> {
        let mut fields = data.to_le_bytes().to_vec();
        fields.extend_from_slice(&[0; 15]);
        fields.extend_from_slice(&u16::try_from(name.len()).unwrap().to_le_bytes());
        fields.extend_from_slice(&[0; 4]);
        fields.extend_from_slice(name);
        rar4_block(0x74, flags, &fields, data)
    }

    #[test]
    fn rar_archives_list_their_files() {
        let mut rar5 = b"Rar!\x1A\x07\x01\x00".to_vec();
        rar5.extend(rar5_block(1, 0, &[0], 0));
        rar5.extend(rar5_file(b"docs/a.txt", false, 9));
        rar5.extend(rar5_file(b"b.bin", false, 0));
        rar5.extend(rar5_file(b"c.part", true, 3));
        rar5.extend(rar5_block(3, 0, &[0, 0, 0, 0, 0, 0, 0, 3, b'C', b'M', b'T'], 2));
        rar5.extend(rar5_block(5, 0, &[0], 0));
        assert_eq!(list(&rar5[..], true), Some((2, vec!["docs/a.txt".into(), "b.bin".into()])));
        assert_eq!(list(&rar5[..], false), Some((2, Vec::new())));

        let mut rar4 = b"Rar!\x1A\x07\x00".to_vec();
        rar4.extend(rar4_block(0x73, 0, &[0; 6], 0));
        rar4.extend(rar4_file(b"one.txt", 0, 5));
        rar4.extend(rar4_file(b"dir\two.txt\0\x01\x02", 0x200, 0));
        rar4.extend(rar4_file(b"split.bin", 1, 4));
        rar4.extend(rar4_block(0x7B, 0, &[], 0));
        assert_eq!(list(&rar4[..], true), Some((2, vec!["one.txt".into(), "dir\two.txt".into()])));
        // Encrypted headers: nothing can be listed.
        let mut locked = b"Rar!\x1A\x07\x00".to_vec();
        locked.extend(rar4_block(0x73, 0x80, &[0; 6], 0));
        assert_eq!(list(&locked[..], true), None);
        // Cut anywhere, a listing is shorter or missing, never a panic.
        for file in [&rar5, &rar4] {
            for n in 0..file.len() {
                let _ = list(&file[..n], true);
                let mut flipped = file.clone();
                flipped[n] ^= 0xFF;
                let _ = list(&flipped[..], true);
            }
        }
    }

    #[test]
    fn excerpts_preserve_encodings_lines_case_and_multiline_patterns() {
        let text = "one\r\nGrüße NEEDLE\r\nlast needle";
        for (encoding, bytes) in [
            (UTF8, text.as_bytes().to_vec()),
            (UTF16LE, text.encode_utf16().flat_map(u16::to_le_bytes).collect()),
            (UTF16BE, text.encode_utf16().flat_map(u16::to_be_bytes).collect()),
            (ANSI, text.chars().map(|c| c as u8).collect()),
        ] {
            let lines = Needle::new("needle", encoding, false).unwrap().matching_lines(&bytes, 200);
            assert_eq!(lines.iter().map(|l| l.number).collect::<Vec<_>>(), [2, 3]);
            assert_eq!(lines[0].text, "Grüße NEEDLE");
            assert_eq!(
                Needle::new("needle", encoding, true).unwrap().matching_lines(&bytes, 200)[0].number,
                3
            );
        }
        let pattern = Needle::pattern("two\\nthree", true, true, false).unwrap();
        assert_eq!(
            pattern
                .matching_lines(b"one\ntwo\nthree\nfour", 200)
                .iter()
                .map(|l| l.number)
                .collect::<Vec<_>>(),
            [2, 3]
        );
        let word = Needle::pattern("cat", false, false, true).unwrap();
        assert_eq!(word.matching_lines(b"concatenate\nCAT\ncat", 1)[0].number, 2);
        assert!(word.matching_lines(b"cat\0", 200).is_empty());
        assert!(word.matching_lines(b"cat", 0).is_empty());
        let long = format!("{}needle{}", "x".repeat(2000), "z".repeat(2000));
        let line = Needle::new("needle", UTF8, true).unwrap().matching_lines(long.as_bytes(), 200).remove(0);
        assert!(line.column > 1 && line.text.contains("needle") && line.text.chars().count() <= 512);
    }

    fn found(data: &[u8], text: &str, enc: u8, case: bool) -> bool {
        let needle = Needle::new(text, enc, case).unwrap();
        scan(&mut &data[..], &needle, u64::MAX, &|| false).unwrap().unwrap()
    }

    #[test]
    fn digests_match_known_values() {
        let d = digest_reader(&mut &b"abc"[..], &|| false).unwrap().unwrap();
        let hex = |b: &[u8]| b.iter().map(|x| format!("{x:02x}")).collect::<String>();
        assert_eq!(hex(&d.md5), "900150983cd24fb0d6963f7d28e17f72");
        assert_eq!(hex(&d.sha1), "a9993e364706816aba3e25717850c26c9cd0d89d");
        assert_eq!(hex(&d.sha256), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
        assert_eq!(hex(&d.crc32), "352441c2");
        assert_eq!(hex(&d.crc64), "2cd8094a1a277627");
        // Everything 1.5a shows this CRC-64 for a file holding `123456789` (CRC-64/XZ), and 0 for an empty one.
        let check = digest_reader(&mut &b"123456789"[..], &|| false).unwrap().unwrap();
        assert_eq!(hex(&check.crc64), "995dc9bbdf1939fa");
        let none = digest_reader(&mut &b"abc"[..], &|| true).unwrap();
        assert!(none.is_none());
    }

    #[test]
    fn text_is_found_in_each_encoding() {
        assert!(found(b"say Hello there", "hello", UTF8, false));
        assert!(!found(b"say Hello there", "hello", UTF8, true));
        assert!(found(b"say Hello there", "Hello", UTF8, true));
        let le: Vec<u8> = "xx Grüße yy".encode_utf16().flat_map(u16::to_le_bytes).collect();
        let be: Vec<u8> = "xx Grüße yy".encode_utf16().flat_map(u16::to_be_bytes).collect();
        // Only ASCII letters fold: `Ü` and `ü` are different.
        assert!(found(&le, "GRüße", UTF16LE, false));
        assert!(!found(&le, "GRÜße", UTF16LE, false));
        assert!(found(&le, "Grüße", UTF16LE, false));
        assert!(found(&be, "Grüße", UTF16BE, true));
        // UTF-16 text counts only at an even offset: a byte order is not mistaken for the other.
        assert!(!found(&be, "Grüße", UTF16LE, true));
        let mut shifted = vec![0u8];
        shifted.extend_from_slice(&le);
        assert!(!found(&shifted, "Grüße", UTF16LE, true));
        assert!(!found(&shifted, "Grüße", UTF8 | UTF16LE, true));
        assert!(found(&be, "Grüße", UTF8 | UTF16LE | UTF16BE, true));
        // ISO 8859-1: one byte for ü.
        assert!(found(b"Gr\xfc\xdfe", "Grüße", ANSI, true));
        // A character outside Latin-1 cannot be written in ANSI, so nothing matches.
        let needle = Needle::new("日本", ANSI, true).unwrap();
        assert!(!needle.can_match());
        assert_eq!(scan(&mut &b"abc"[..], &needle, u64::MAX, &|| false).unwrap(), Some(false));
        assert!(Needle::new("", UTF8, true).is_none());
    }

    fn pattern(data: &[u8], text: &str, case: bool, regex: bool, whole: bool) -> bool {
        let needle = Needle::pattern(text, case, regex, whole).unwrap();
        scan(&mut &data[..], &needle, u64::MAX, &|| false).unwrap().unwrap()
    }

    #[test]
    fn patterns_and_whole_words() {
        assert!(pattern(b"one two three", "t.o", true, true, false));
        assert!(pattern(b"One TWO", "two", false, true, false));
        assert!(!pattern(b"One TWO", "two", true, true, false));
        assert!(pattern(b"a cat sat", "cat", true, false, true));
        assert!(!pattern(b"concatenate", "cat", true, false, true));
        assert!(!pattern(b"concatenate", "cat", true, false, false)); // a pattern search is whole word, not substring
        assert!(pattern(b"cat-food", "cat", true, false, true));
        assert!(pattern("Grüße aus".as_bytes(), "grüße", false, false, true));
        assert!(!pattern(b"abc", "c", true, true, true));
        assert!(Needle::pattern("(", true, true, false).is_err());
    }

    #[test]
    fn a_match_across_block_boundaries_is_found() {
        let mut data = vec![b'a'; CHUNK - 3];
        data.extend_from_slice(b"needle");
        data.extend(vec![b'b'; CHUNK + 10]);
        assert!(found(&data, "needle", UTF8, true));
        // And at the very end, and not past the byte limit.
        let mut data = vec![b'a'; 3 * CHUNK];
        data.extend_from_slice(b"end");
        assert!(found(&data, "aend", UTF8, true));
        let needle = Needle::new("end", UTF8, true).unwrap();
        assert_eq!(scan(&mut &data[..], &needle, CHUNK as u64, &|| false).unwrap(), Some(false));
        assert_eq!(scan(&mut &data[..], &needle, u64::MAX, &|| true).unwrap(), None);
    }
}
