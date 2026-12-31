//! Email messages (`.eml`, RFC 5322): the From and To headers, the Date header (when it was sent) and the date of the
//! topmost Received header (when the last server took it, which is when it was received).

use super::{Input, Props, clean, filetime_of};

/// How much of the start of the file is read for the headers.
const HEAD: u64 = 64 << 10;

/// The most of a header that is decoded: 512 characters, what a property keeps, each in an encoded word of its own.
const MAX_VALUE: usize = 16 << 10;

pub(super) fn read(inp: &Input, p: &mut Props) -> Option<()> {
    let bytes = inp.at(0, inp.len.min(HEAD) as usize)?;
    let text = String::from_utf8_lossy(&bytes);
    let headers = headers(&text);
    let named =
        |name: &str| headers.iter().find(|(n, _)| n.eq_ignore_ascii_case(name)).map(|(_, v)| v.as_str());
    // A file that has none of these is not a message.
    if named("From").is_none() && named("Date").is_none() && named("Received").is_none() {
        return None;
    }
    p.from = named("From").and_then(|v| clean(&decode_words(v)));
    p.to = named("To").and_then(|v| clean(&decode_words(v)));
    p.subject = named("Subject").and_then(|v| clean(&decode_words(v)));
    p.title.clone_from(&p.subject);
    p.date_sent = named("Date").map_or(0, date);
    p.date_received = headers
        .iter()
        .filter(|(n, _)| n.eq_ignore_ascii_case("Received"))
        .find_map(|(_, v)| v.rsplit_once(';').map(|(_, d)| date(d)).filter(|&d| d != 0))
        .unwrap_or(0);
    Some(())
}

/// The header fields before the first empty line, with folded lines joined. Stops at a line that is not a field.
fn headers(text: &str) -> Vec<(String, String)> {
    let mut out: Vec<(String, String)> = Vec::new();
    for line in text.lines() {
        if line.is_empty() {
            break;
        }
        if line.starts_with([' ', '\t']) {
            match out.last_mut() {
                Some((_, value)) => {
                    value.push(' ');
                    value.push_str(line.trim());
                }
                None => break,
            }
            continue;
        }
        let Some((name, value)) = line.split_once(':') else { break };
        if name.is_empty() || !name.bytes().all(|b| b.is_ascii_graphic()) || out.len() >= 512 {
            break;
        }
        out.push((name.to_string(), value.trim().to_string()));
    }
    out
}

/// A header with its RFC 2047 encoded words (`=?UTF-8?B?...?=`, `=?iso-8859-1?Q?...?=`) decoded; words in a
/// charset other than UTF-8, ASCII or Latin-1 are left as they are.
fn decode_words(value: &str) -> String {
    let mut out = String::new();
    // Each start of a word looks for its end: a long header of nothing but starts would be read again for every one.
    let mut rest = &value[..value.floor_char_boundary(MAX_VALUE)];
    let mut after_word = false;
    while let Some(start) = rest.find("=?") {
        let decoded = rest[start + 2..].find("?=").and_then(|end| {
            let word = &rest[start + 2..start + 2 + end];
            let mut parts = word.splitn(3, '?');
            let (charset, encoding, data) = (parts.next()?, parts.next()?, parts.next()?);
            let raw = match encoding {
                "B" | "b" => base64(data)?,
                "Q" | "q" => quoted(data),
                _ => return None,
            };
            let charset = charset.split('*').next().unwrap_or("").to_ascii_lowercase();
            let text = match charset.as_str() {
                "utf-8" | "us-ascii" => String::from_utf8_lossy(&raw).into_owned(),
                "iso-8859-1" | "latin1" | "windows-1252" => super::latin1(&raw),
                _ => return None,
            };
            Some((text, start + 2 + end + 2))
        });
        let between = &rest[..start];
        match decoded {
            Some((text, past)) => {
                // White space between two encoded words is not part of the text.
                if !(after_word && between.trim().is_empty()) {
                    out.push_str(between);
                }
                out.push_str(&text);
                rest = &rest[past..];
                after_word = true;
            }
            None => {
                out.push_str(&rest[..start + 2]);
                rest = &rest[start + 2..];
                after_word = false;
            }
        }
    }
    out.push_str(rest);
    out
}

fn base64(data: &str) -> Option<Vec<u8>> {
    let mut out = Vec::new();
    let (mut acc, mut bits) = (0u32, 0);
    for c in data.bytes() {
        let v = match c {
            b'A'..=b'Z' => c - b'A',
            b'a'..=b'z' => c - b'a' + 26,
            b'0'..=b'9' => c - b'0' + 52,
            b'+' => 62,
            b'/' => 63,
            b'=' => break,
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

fn quoted(data: &str) -> Vec<u8> {
    let b = data.as_bytes();
    let mut out = Vec::new();
    let mut i = 0;
    while i < b.len() {
        let hex = b
            .get(i + 1..i + 3)
            .and_then(|h| std::str::from_utf8(h).ok())
            .and_then(|h| u8::from_str_radix(h, 16).ok());
        match (b[i], hex) {
            (b'=', Some(v)) => {
                out.push(v);
                i += 3;
                continue;
            }
            (b'_', _) => out.push(b' '),
            (c, _) => out.push(c),
        }
        i += 1;
    }
    out
}

/// An RFC 5322 date (`Tue, 1 Jul 2003 10:52:37 +0200`, also with a zone name such as `GMT` or `EST`, or without
/// seconds) as FILETIME in UTC; 0 when it cannot be read.
fn date(text: &str) -> i64 {
    // Drop the day name and any comment.
    let text = text.split('(').next().unwrap_or("");
    let text = text.split_once(',').map_or(text, |(_, rest)| rest);
    let parts: Vec<&str> = text.split_whitespace().collect();
    let [day, month, year, time, zone @ ..] = parts.as_slice() else { return 0 };
    let Ok(day) = day.parse::<i64>() else { return 0 };
    let months = ["jan", "feb", "mar", "apr", "may", "jun", "jul", "aug", "sep", "oct", "nov", "dec"];
    let Some(month) =
        months.iter().position(|m| month.get(..3).is_some_and(|start| start.eq_ignore_ascii_case(m)))
    else {
        return 0;
    };
    let Ok(mut year) = year.parse::<i64>() else { return 0 };
    if year < 50 {
        year += 2000;
    } else if year < 1000 {
        year += 1900;
    }
    let clock: Vec<i64> = time.split(':').map_while(|n| n.parse().ok()).collect();
    let (hour, minute, second) = match clock.as_slice() {
        [h, m] => (*h, *m, 0),
        [h, m, s] => (*h, *m, *s),
        _ => return 0,
    };
    let at = filetime_of(year, month as i64 + 1, day, hour, minute, second);
    if at == 0 {
        return 0;
    }
    let offset_minutes = match zone.first().copied().unwrap_or("+0000") {
        z if (z.starts_with('+') || z.starts_with('-'))
            && z.len() == 5
            && z[1..].bytes().all(|b| b.is_ascii_digit()) =>
        {
            let n: i64 = z[1..].parse().unwrap_or(0);
            let minutes = n / 100 * 60 + n % 100;
            if z.starts_with('-') { -minutes } else { minutes }
        }
        z => match z.to_ascii_uppercase().as_str() {
            "EDT" => -4 * 60,
            "EST" | "CDT" => -5 * 60,
            "CST" | "MDT" => -6 * 60,
            "MST" | "PDT" => -7 * 60,
            "PST" => -8 * 60,
            _ => 0,
        },
    };
    at - offset_minutes * 60 * 10_000_000
}

#[cfg(test)]
mod tests {
    use super::*;

    fn props_of(bytes: &[u8]) -> Option<Props> {
        struct Mem<'a>(&'a [u8]);
        impl crate::source::ReadAt for Mem<'_> {
            fn read_exact_at(&self, buf: &mut [u8], offset: u64) -> std::io::Result<()> {
                self.0.read_exact_at(buf, offset)
            }
        }
        let mem = Mem(bytes);
        let inp = Input { src: &mem, len: bytes.len() as u64 };
        let mut p = Props::default();
        read(&inp, &mut p).map(|()| p)
    }

    #[test]
    fn a_message_gives_from_to_subject_and_its_dates() {
        let message = b"Received: from mx.example.org by mail.example.com;\r\n Wed, 2 Jul 2003 09:00:00 +0000\r\nReceived: from a by b; Tue, 1 Jul 2003 09:30:00 +0000\r\nFrom: =?UTF-8?B?SmVhbiBEdXBvbnQ=?= <jean@example.org>\r\nTo: Ann <ann@example.com>,\r\n\tBo <bo@example.com>\r\nSubject: Quarter plan\r\nDate: Tue, 1 Jul 2003 10:52:37 +0200\r\n\r\nFrom: not a header\r\n";
        let p = props_of(message).unwrap();
        assert_eq!(p.from.as_deref(), Some("Jean Dupont <jean@example.org>"));
        assert_eq!(
            p.to.as_deref(),
            Some("Ann <ann@example.com>, Bo <bo@example.com>"),
            "a folded header is joined"
        );
        assert_eq!((p.title.as_deref(), p.subject.as_deref()), (Some("Quarter plan"), Some("Quarter plan")));
        let coded =
            props_of(b"From: a\nSubject: =?iso-8859-1?Q?Caf=E9?= =?UTF-8?B?4oKs?=\n =?UTF-8?B?4oK\n\n")
                .unwrap();
        assert_eq!(
            coded.subject.as_deref(),
            Some("Caf\u{e9}\u{20ac} =?UTF-8?B?4oK"),
            "a word without an end stays"
        );
        assert_eq!(p.date_sent, filetime_of(2003, 7, 1, 8, 52, 37));
        assert_eq!(p.date_received, filetime_of(2003, 7, 2, 9, 0, 0), "the topmost Received header");
        // Not a message, and a cut or damaged one does not panic.
        assert!(props_of(b"just some text\nwith lines\n").is_none());
        for n in 0..message.len() {
            let _ = props_of(&message[..n]);
        }
    }

    #[test]
    fn dates_read_with_their_zone() {
        let utc = filetime_of(2003, 7, 1, 8, 52, 37);
        assert_eq!(date("Tue, 1 Jul 2003 10:52:37 +0200"), utc);
        assert_eq!(date(" 1 Jul 2003 08:52:37 GMT (comment)"), utc);
        assert_eq!(date("Tue, 1 Jul 2003 04:52:37 EDT"), utc);
        assert_eq!(date("1 Jul 03 08:52 +0000"), filetime_of(2003, 7, 1, 8, 52, 0));
        assert_eq!(date("not a date"), 0);
        assert_eq!(date("Tue, 31 Foo 2003 10:52:37 +0200"), 0);
    }

    #[test]
    fn encoded_words_are_decoded() {
        assert_eq!(decode_words("=?UTF-8?B?SmVhbiBEdXBvbnQ=?= <j@x.org>"), "Jean Dupont <j@x.org>");
        assert_eq!(decode_words("=?iso-8859-1?Q?Andr=E9?= =?iso-8859-1?Q?_L=E9vy?="), "André Lévy");
        assert_eq!(decode_words("Plain <p@x.org>"), "Plain <p@x.org>");
        assert_eq!(decode_words("=?koi8-r?B?abc?= x"), "=?koi8-r?B?abc?= x");
        assert_eq!(decode_words("=?UTF-8?Q?a=?="), "a=");
    }

    /// Dates whose month is not in ASCII, or whose numbers no clock or calendar has, are none (found by the fuzzer).
    #[test]
    fn a_date_of_odd_characters_or_numbers_is_none() {
        for text in [
            "1 J\u{fffd}\u{fffd} 2003 10:52:37",
            "1 \u{e9}\u{e9}\u{e9} 2003 10:52:37",
            "1 Jul 9223372036854775807 10:52:37",
            "1 Jul 2003 -9223372036854775808:0:0",
        ] {
            assert_eq!(date(text), 0, "{text}");
        }
        assert_eq!(super::super::tag_date("9223372036854775807-01-02"), 0);
    }

    /// Starts of encoded words that have no end, or one far away, are not each read to the end of the file.
    #[test]
    fn a_long_header_is_decoded_in_part() {
        for word in ["=? ", "=?x?Q?a", "é=?utf-8?B?"] {
            assert!(decode_words(&word.repeat(20_000)).len() <= MAX_VALUE, "{word}");
        }
    }
}
