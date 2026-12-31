//! MP3 (ID3v1, ID3v2, MPEG frames), FLAC, Ogg Vorbis and Opus, and WAV.

use super::{
    Input, Props, clean, dated, filetime_of, latin1, leading_number, release_date, tag_date, utf16,
    vorbis_comments,
};
use crate::source::{be32_at, u16_at, u32_at, u64_at};

const ID3V1_GENRES: [&str; 80] = [
    "Blues",
    "Classic Rock",
    "Country",
    "Dance",
    "Disco",
    "Funk",
    "Grunge",
    "Hip-Hop",
    "Jazz",
    "Metal",
    "New Age",
    "Oldies",
    "Other",
    "Pop",
    "R&B",
    "Rap",
    "Reggae",
    "Rock",
    "Techno",
    "Industrial",
    "Alternative",
    "Ska",
    "Death Metal",
    "Pranks",
    "Soundtrack",
    "Euro-Techno",
    "Ambient",
    "Trip-Hop",
    "Vocal",
    "Jazz+Funk",
    "Fusion",
    "Trance",
    "Classical",
    "Instrumental",
    "Acid",
    "House",
    "Game",
    "Sound Clip",
    "Gospel",
    "Noise",
    "Alternative Rock",
    "Bass",
    "Soul",
    "Punk",
    "Space",
    "Meditative",
    "Instrumental Pop",
    "Instrumental Rock",
    "Ethnic",
    "Gothic",
    "Darkwave",
    "Techno-Industrial",
    "Electronic",
    "Pop-Folk",
    "Eurodance",
    "Dream",
    "Southern Rock",
    "Comedy",
    "Cult",
    "Gangsta",
    "Top 40",
    "Christian Rap",
    "Pop/Funk",
    "Jungle",
    "Native American",
    "Cabaret",
    "New Wave",
    "Psychedelic",
    "Rave",
    "Showtunes",
    "Trailer",
    "Lo-Fi",
    "Tribal",
    "Acid Punk",
    "Acid Jazz",
    "Polka",
    "Retro",
    "Musical",
    "Rock & Roll",
    "Hard Rock",
];

pub(crate) fn id3v1_genre(index: usize) -> Option<&'static str> {
    ID3V1_GENRES.get(index).copied()
}

fn syncsafe(b: &[u8]) -> Option<u32> {
    let b: &[u8; 4] = b.get(..4)?.try_into().ok()?;
    b.iter().all(|&c| c & 0x80 == 0).then(|| b.iter().fold(0, |acc, &c| acc << 7 | u32::from(c)))
}

/// The most of a frame that is read as text: far more than a property keeps.
const MAX_TEXT: usize = 64 << 10;

/// Text of an ID3v2 frame body in its declared encoding. Several values joined with `; `.
fn id3_text(enc: u8, body: &[u8]) -> String {
    // A frame of megabytes can be nothing but ends of values, each of which takes more room than its byte.
    let body = &body[..body.len().min(MAX_TEXT)];
    let parts: Vec<String> = match enc {
        1 | 2 => {
            let (big, body) = match body {
                [0xFE, 0xFF, rest @ ..] => (true, rest),
                [0xFF, 0xFE, rest @ ..] => (false, rest),
                _ => (enc == 2, body),
            };
            // Values end with a two-byte NUL, on a two-byte boundary.
            let mut out = Vec::new();
            let mut start = 0;
            let mut i = 0;
            while i + 1 < body.len() {
                if body[i] == 0 && body[i + 1] == 0 {
                    out.push(utf16(&body[start..i], big));
                    start = i + 2;
                }
                i += 2;
            }
            out.push(utf16(&body[start..], big));
            out
        }
        _ => body
            .split(|&c| c == 0)
            .map(|s| if enc == 3 { String::from_utf8_lossy(s).into_owned() } else { latin1(s) })
            .collect(),
    };
    parts.into_iter().map(|s| s.trim().to_owned()).filter(|s| !s.is_empty()).collect::<Vec<_>>().join("; ")
}

/// `(17)` and `17` style genres from ID3v1 numbering; anything else as written.
fn id3_genre(text: &str) -> String {
    let t = text.trim();
    let inner = t.strip_prefix('(').and_then(|r| r.split_once(')'));
    if let Some((n, rest)) = inner
        && let Ok(i) = n.parse::<usize>()
    {
        return if rest.trim().is_empty() {
            id3v1_genre(i).unwrap_or(t).to_owned()
        } else {
            rest.trim().to_owned()
        };
    }
    if let Ok(i) = t.parse::<usize>() {
        return id3v1_genre(i).unwrap_or(t).to_owned();
    }
    t.to_owned()
}

/// A description ended by NUL (two bytes for UTF-16) and what follows it.
fn split_description(enc: u8, body: &[u8]) -> Option<(String, &[u8])> {
    let (at, skip) = if enc == 1 || enc == 2 {
        ((0..body.len().saturating_sub(1)).step_by(2).find(|&i| body[i] == 0 && body[i + 1] == 0)?, 2)
    } else {
        (body.iter().position(|&c| c == 0)?, 1)
    };
    Some((id3_text(enc, &body[..at]), &body[at + skip..]))
}

/// Reads ID3v2 frames from `tag` (after the 10-byte header). `version` is the major version.
fn id3v2_frames(mut tag: Vec<u8>, version: u8, flags: u8, p: &mut Props) {
    if flags & 0x80 != 0 {
        // Unsynchronisation: every `FF 00` stands for `FF`.
        let mut out = Vec::with_capacity(tag.len());
        let mut i = 0;
        while i < tag.len() {
            out.push(tag[i]);
            if tag[i] == 0xFF && tag.get(i + 1) == Some(&0) {
                i += 1;
            }
            i += 1;
        }
        tag = out;
    }
    let mut pos = 0usize;
    if flags & 0x40 != 0 {
        // An extended header: its size is syncsafe in 2.4 (including itself) and plain in 2.3 (excluding).
        pos = match version {
            4 => syncsafe(&tag).unwrap_or(0) as usize,
            3 => be32_at(&tag, 0).map_or(0, |n| n as usize + 4),
            _ => 0,
        };
    }
    let header = if version == 2 { 6 } else { 10 };
    let mut day = String::new();
    for _ in 0..4096 {
        let Some(h) = tag.get(pos..pos + header) else { break };
        if h[0] == 0 {
            break; // padding
        }
        let (id, size, frame_flags) = if version == 2 {
            (&h[..3], u32::from(h[3]) << 16 | u32::from(h[4]) << 8 | u32::from(h[5]), 0u16)
        } else {
            let size = if version == 4 {
                syncsafe(&h[4..]).unwrap_or(u32::MAX)
            } else {
                be32_at(h, 4).unwrap_or(u32::MAX)
            };
            (&h[..4], size, u16::from_be_bytes([h[8], h[9]]))
        };
        let start = pos + header;
        let Some(mut body) = start.checked_add(size as usize).and_then(|end| tag.get(start..end)) else {
            break;
        };
        pos = start + size as usize;
        // 2.4 flags: data length indicator 0x0001, unsynchronisation 0x0002, encryption 0x0004, compression 0x0008.
        // 2.3 flags: compression 0x0080, encryption 0x0040.
        let unusable = if version == 4 {
            frame_flags & 0x000C != 0
        } else if version == 3 {
            frame_flags & 0x00C0 != 0
        } else {
            false
        };
        if unusable {
            continue;
        }
        if version == 4 && frame_flags & 0x0001 != 0 {
            body = body.get(4..).unwrap_or_default();
        }
        let Some((&enc, rest)) = body.split_first() else { continue };
        let slot = |slot: &mut Option<Box<str>>, text: String| {
            if slot.is_none() {
                *slot = clean(&text);
            }
        };
        match id {
            b"TIT2" | b"TT2" => slot(&mut p.title, id3_text(enc, rest)),
            b"TPE1" | b"TP1" => slot(&mut p.artist, id3_text(enc, rest)),
            b"TALB" | b"TAL" => slot(&mut p.album, id3_text(enc, rest)),
            b"TPE2" | b"TP2" => slot(&mut p.album_artist, id3_text(enc, rest)),
            b"TCOM" | b"TCM" => slot(&mut p.composer, id3_text(enc, rest)),
            b"TPE3" | b"TP3" => slot(&mut p.conductor, id3_text(enc, rest)),
            b"TCOP" | b"TCR" => slot(&mut p.copyright, id3_text(enc, rest)),
            b"TIT3" | b"TT3" => {
                // Windows reads this frame as the subtitle; ffmpeg writes a description here.
                let text = id3_text(enc, rest);
                slot(&mut p.subtitle, text.clone());
                slot(&mut p.description, text);
            }
            b"TCMP" | b"TCP" => p.compilation = leading_number(&id3_text(enc, rest)) != 0,
            b"TENC" | b"TEN" => slot(&mut p.encoded_by, id3_text(enc, rest)),
            b"TPUB" | b"TPB" => slot(&mut p.publisher, id3_text(enc, rest)),
            b"TBPM" | b"TBP" => p.beats_per_minute = leading_number(&id3_text(enc, rest)),
            b"TKEY" | b"TKE" => slot(&mut p.initial_key, id3_text(enc, rest)),
            b"TMOO" | b"TMO" => slot(&mut p.mood, id3_text(enc, rest)),
            b"TPOS" | b"TPA" => slot(&mut p.part_of_set, id3_text(enc, rest)),
            b"TDEN" | b"TDE" => p.date_encoded = tag_date(&id3_text(enc, rest)),
            b"TCON" | b"TCO" => {
                let text = id3_text(enc, rest).split("; ").map(id3_genre).collect::<Vec<_>>().join("; ");
                slot(&mut p.genre, text)
            }
            b"TRCK" | b"TRK" if p.track == 0 => p.track = leading_number(&id3_text(enc, rest)),
            b"TDRL" => {
                let text = id3_text(enc, rest);
                if p.year == 0 {
                    p.year = leading_number(&text);
                }
                p.date_released = release_date(&text);
            }
            b"TYER" | b"TYE" | b"TDRC" => dated(&id3_text(enc, rest), p),
            // The day and the month of the year in TYER, as `DDMM` (before 2.4).
            b"TDAT" | b"TDA" => day = id3_text(enc, rest),
            b"COMM" | b"COM" => {
                // Language (3 bytes), a short description ended by NUL (per encoding), then the text.
                if let Some((_, text)) = rest.get(3..).and_then(|r| split_description(enc, r)) {
                    slot(&mut p.comment, id3_text(enc, text));
                }
            }
            b"TXXX" | b"TXX" => {
                // A user text frame: description, then value. Some writers keep a comment here, and
                // ffmpeg puts a conductor or description here rather than in TPE3 or TIT3.
                if let Some((desc, text)) = split_description(enc, rest) {
                    let value = id3_text(enc, text);
                    match desc.to_ascii_lowercase().as_str() {
                        "comment" => slot(&mut p.comment, value),
                        "description" => slot(&mut p.description, value),
                        "albumartist" | "album artist" => slot(&mut p.album_artist, value),
                        "conductor" => slot(&mut p.conductor, value),
                        "composer" => slot(&mut p.composer, value),
                        "copyright" => slot(&mut p.copyright, value),
                        "encoded_by" | "encodedby" | "encoder" => slot(&mut p.encoded_by, value),
                        "publisher" => slot(&mut p.publisher, value),
                        // ffmpeg writes these here rather than in TCMP and TIT3.
                        "compilation" => p.compilation = leading_number(&value) != 0,
                        "subtitle" => slot(&mut p.subtitle, value),
                        "initialkey" | "initial key" | "key" => slot(&mut p.initial_key, value),
                        "bpm" | "beats per minute" | "beats_per_minute" => {
                            p.beats_per_minute = leading_number(&value)
                        }
                        "mood" => slot(&mut p.mood, value),
                        "period" => slot(&mut p.period, value),
                        "parentalrating" | "parental rating" | "parental_rating" => {
                            slot(&mut p.parental_rating, value)
                        }
                        "partofset" | "part of set" | "part_of_set" => slot(&mut p.part_of_set, value),
                        "director" => slot(&mut p.director, value),
                        "writer" => slot(&mut p.writer, value),
                        "producer" => slot(&mut p.producer, value),
                        "software" => slot(&mut p.software, value),
                        "dateencoded" | "date encoded" | "date_encoded" => p.date_encoded = tag_date(&value),
                        "datereleased" | "date released" | "date_released" => {
                            p.date_released = release_date(&value)
                        }
                        _ => {}
                    }
                }
            }
            _ => {}
        }
    }
    if day.len() == 4
        && let Ok(day) = day.parse::<i64>()
        && p.date_released == release_date(&p.year.to_string())
    {
        let at = filetime_of(i64::from(p.year), day % 100, day / 100, 0, 0, 0);
        if at != 0 {
            p.date_released = at;
        }
    }
}

/// MPEG audio frame header facts.
struct Frame {
    layer: u8,
    version: u8, // 1, 2 or 25
    bitrate_kbps: u32,
    sample_rate: u32,
    channels: u8,
    crc: bool,
    length: usize,
    samples: u32,
}

fn frame_at(b: &[u8], i: usize) -> Option<Frame> {
    let h = b.get(i..i + 4)?;
    if h[0] != 0xFF || h[1] & 0xE0 != 0xE0 {
        return None;
    }
    let version = match (h[1] >> 3) & 3 {
        3 => 1,
        2 => 2,
        0 => 25,
        _ => return None,
    };
    let layer = match (h[1] >> 1) & 3 {
        3 => 1,
        2 => 2,
        1 => 3,
        _ => return None,
    };
    const V1: [[u32; 15]; 3] = [
        [0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448],
        [0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384],
        [0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320],
    ];
    const V2: [[u32; 15]; 2] = [
        [0, 32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256],
        [0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160],
    ];
    let bi = usize::from(h[2] >> 4);
    if bi == 0 || bi == 15 {
        return None; // free format or invalid
    }
    // MPEG 2 and 2.5: layer I has its own row, layers II and III share the second.
    let bitrate_kbps =
        if version == 1 { V1[usize::from(layer - 1)][bi] } else { V2[usize::from(layer != 1)][bi] };
    let sr_index = usize::from((h[2] >> 2) & 3);
    if sr_index == 3 {
        return None;
    }
    let sample_rate = [[44100, 48000, 32000], [22050, 24000, 16000], [11025, 12000, 8000]][match version {
        1 => 0,
        2 => 1,
        _ => 2,
    }][sr_index];
    let padding = usize::from((h[2] >> 1) & 1);
    let samples = match (layer, version) {
        (1, _) => 384,
        (2, _) => 1152,
        (_, 1) => 1152,
        _ => 576,
    };
    let length = if layer == 1 {
        (12 * bitrate_kbps as usize * 1000 / sample_rate as usize + padding) * 4
    } else {
        samples as usize / 8 * bitrate_kbps as usize * 1000 / sample_rate as usize + padding
    };
    Some(Frame {
        layer,
        version,
        bitrate_kbps,
        sample_rate,
        channels: if h[3] >> 6 == 3 { 1 } else { 2 },
        crc: h[1] & 1 == 0,
        length,
        samples,
    })
}

pub(super) fn mp3(inp: &Input, p: &mut Props) -> Option<()> {
    let head = inp.at_most(0, 10)?;
    let mut audio_start = 0u64;
    if head.starts_with(b"ID3") && head.len() == 10 {
        let size = u64::from(syncsafe(&head[6..])?);
        audio_start = 10 + size + if head[5] & 0x10 != 0 { 10 } else { 0 };
        if let Some(tag) = inp.at_most(10, size.min(4 << 20) as usize) {
            id3v2_frames(tag, head[3], head[5], p);
        }
    }
    // ID3v1 at the end fills what ID3v2 left empty.
    let mut audio_end = inp.len;
    if let Some(t) = inp.at(inp.len.checked_sub(128)?, 128)
        && t.starts_with(b"TAG")
    {
        audio_end -= 128;
        let field = |a: usize, b: usize| clean(&latin1(&t[a..b]));
        p.title = p.title.take().or_else(|| field(3, 33));
        p.artist = p.artist.take().or_else(|| field(33, 63));
        p.album = p.album.take().or_else(|| field(63, 93));
        dated(&latin1(&t[93..97]), p);
        if p.comment.is_none() {
            p.comment = field(97, if t[125] == 0 && t[126] != 0 { 125 } else { 127 });
        }
        if p.track == 0 && t[125] == 0 {
            p.track = u32::from(t[126]);
        }
        if p.genre.is_none() {
            p.genre = id3v1_genre(usize::from(t[127])).and_then(clean);
        }
    }
    // The first frame header, within a window after the tag: a header is believed when the next frame follows it.
    let window = inp.at_most(audio_start, 128 << 10)?;
    let mut found = None;
    for i in 0..window.len().saturating_sub(4) {
        if let Some(f) = frame_at(&window, i) {
            let next = window.get(i + f.length..).and_then(|rest| frame_at(rest, 0));
            if next.is_some() || i + f.length >= window.len() {
                found = Some((i, f));
                break;
            }
        }
    }
    let (at, f) = found?;
    p.audio_format = Some(["MP1", "MP2", "MP3"][usize::from(f.layer - 1)].into());
    p.sample_rate = f.sample_rate;
    p.channels = f.channels;
    let frame_start = audio_start + at as u64;
    let audio_bytes = audio_end.saturating_sub(frame_start);
    // A Xing, Info or VBRI header gives the frame count of a variable bit rate file.
    let side = match (f.version, f.channels) {
        (1, 2) => 32,
        (1, _) => 17,
        (_, 2) => 17,
        _ => 9,
    };
    let xing_at = at + 4 + if f.crc { 2 } else { 0 } + side;
    let frames = if f.layer == 3 {
        let tagged = |a: usize| window.get(a..a + 4).filter(|t| *t == b"Xing" || *t == b"Info");
        if tagged(xing_at).is_some() {
            let flags = be32_at(&window, xing_at + 4)?;
            (flags & 1 != 0).then(|| be32_at(&window, xing_at + 8)).flatten()
        } else if window.get(at + 36..at + 40) == Some(b"VBRI") {
            be32_at(&window, at + 36 + 14)
        } else {
            None
        }
    } else {
        None
    };
    match frames {
        Some(n) if n > 0 => {
            p.length_ms = u64::from(n) * u64::from(f.samples) * 1000 / u64::from(f.sample_rate);
            p.audio_bitrate = (audio_bytes * 8 / p.length_ms.max(1)) as u32;
        }
        _ => {
            p.audio_bitrate = f.bitrate_kbps;
            p.length_ms = audio_bytes * 8 / u64::from(f.bitrate_kbps);
        }
    }
    Some(())
}

/// A RIFF `LIST` of type `INFO`: four-letter names and their text, as WAV and AVI write them.
pub(super) fn riff_info(list: &[u8], p: &mut Props) {
    if list.get(..4) != Some(b"INFO") {
        return;
    }
    let mut i = 4;
    while let Some(sub) = list.get(i..i + 8) {
        let Some(n) = u32_at(sub, 4).map(|n| n as usize) else { return };
        let Some(text) = list.get(i + 8..i + 8 + n) else { break };
        let raw = String::from_utf8_lossy(text);
        let value = clean(&raw);
        let number = leading_number(&raw);
        match &sub[..4] {
            b"INAM" => p.title = value,
            b"IART" => p.artist = value,
            b"IPRD" => p.album = value,
            b"IGNR" => p.genre = value,
            b"ICMT" => p.comment = value,
            b"ICRD" => {
                p.year = number;
                p.date_released = release_date(&raw);
            }
            b"ITRK" | b"IPRT" => p.track = number,
            b"ICOP" => p.copyright = value,
            b"ITCH" | b"IENC" => p.encoded_by = value,
            // The name of the program that wrote the file, when nothing says who encoded it.
            b"ISFT" => {
                if p.encoded_by.is_none() {
                    p.encoded_by.clone_from(&value);
                }
                p.software = value;
            }
            b"ISBJ" => p.subject = value,
            b"IKEY" => p.keywords = value,
            // "Music by", "written by", "produced by"; the studio, or failing it the distributor, publishes it.
            b"IMUS" => p.composer = value,
            b"IWRI" => p.writer = value,
            b"IPRO" => p.producer = value,
            b"ISTD" => p.publisher = value,
            b"IDST" if p.publisher.is_none() => p.publisher = value,
            // INFO has no conductor or description: ICMT is the comment.
            _ => {}
        }
        i += 8 + n + (n & 1);
    }
}

/// The start of a FLAC stream information block: the sample rate, which is also returned, and what else it says.
fn stream_info(b: &[u8], p: &mut Props) -> Option<u32> {
    // After 10 bytes of block and frame sizes: 20 bits sample rate, 3 bits channels - 1,
    // 5 bits bits per sample - 1, 36 bits total samples.
    let packed = u64::from_be_bytes(b.get(10..18)?.try_into().ok()?);
    p.sample_rate = (packed >> 44) as u32;
    p.channels = ((packed >> 41) & 7) as u8 + 1;
    p.bits_per_sample = ((packed >> 36) & 31) as u8 + 1;
    let samples = packed & ((1 << 36) - 1);
    if p.sample_rate > 0 {
        p.length_ms = samples * 1000 / u64::from(p.sample_rate);
    }
    Some(p.sample_rate)
}

pub(super) fn flac(inp: &Input, p: &mut Props) -> Option<()> {
    if inp.at(0, 4)? != b"fLaC" {
        return None;
    }
    let mut pos = 4u64;
    let mut saw_info = false;
    for _ in 0..64 {
        let h = inp.at(pos, 4)?;
        let (last, kind, len) =
            (h[0] & 0x80 != 0, h[0] & 0x7F, u32::from(h[1]) << 16 | u32::from(h[2]) << 8 | u32::from(h[3]));
        let body = pos + 4;
        match kind {
            0 if len >= 18 => {
                stream_info(&inp.at(body, 18)?, p)?;
                saw_info = true;
            }
            4 if len <= 4 << 20 => {
                if let Some(c) = inp.at(body, len as usize) {
                    vorbis_comments(&c, p);
                }
            }
            _ => {}
        }
        pos = body + u64::from(len);
        if last {
            break;
        }
    }
    if !saw_info {
        return None;
    }
    p.audio_format = Some("FLAC".into());
    if let Some(rate) = (inp.len.saturating_sub(pos) * 8).checked_div(p.length_ms) {
        p.audio_bitrate = rate as u32;
    }
    Some(())
}

/// The first `want` packets of an Ogg stream found in `data`, and whether there were that many.
fn ogg_packets(data: &[u8], want: usize) -> Vec<Vec<u8>> {
    let mut packets: Vec<Vec<u8>> = Vec::new();
    let mut current = Vec::new();
    let mut pos = 0;
    while packets.len() < want && data.get(pos..pos + 27).is_some_and(|h| &h[..4] == b"OggS") {
        let nsegs = usize::from(data[pos + 26]);
        let Some(lacing) = data.get(pos + 27..pos + 27 + nsegs) else { break };
        let mut at = pos + 27 + nsegs;
        for &seg in lacing {
            let Some(chunk) = data.get(at..at + usize::from(seg)) else { return packets };
            current.extend_from_slice(chunk);
            at += usize::from(seg);
            if seg < 255 {
                packets.push(std::mem::take(&mut current));
                if packets.len() == want {
                    return packets;
                }
            }
        }
        pos = at;
    }
    packets
}

pub(super) fn ogg(inp: &Input, p: &mut Props) -> Option<()> {
    let head = inp.at_most(0, 256 << 10)?;
    let packets = ogg_packets(&head, 2);
    let id = packets.first()?;
    let rate: u32;
    let mut preskip = 0u64;
    let mut nominal = 0u32;
    if id.starts_with(b"\x01vorbis") {
        p.channels = *id.get(11)?;
        rate = u32_at(id, 12)?;
        nominal = u32_at(id, 20).unwrap_or(0);
        p.sample_rate = rate;
        p.audio_format = Some("Vorbis".into());
        if let Some(c) = packets.get(1).and_then(|c| c.strip_prefix(b"\x03vorbis")) {
            vorbis_comments(c, p);
        }
    } else if id.starts_with(b"OpusHead") {
        p.channels = *id.get(9)?;
        preskip = u64::from(u16_at(id, 10)?);
        rate = 48000;
        p.sample_rate = 48000;
        p.audio_format = Some("Opus".into());
        if let Some(c) = packets.get(1).and_then(|c| c.strip_prefix(b"OpusTags")) {
            vorbis_comments(c, p);
        }
    } else if id.starts_with(b"\x7fFLAC") && id.get(9..13) == Some(b"fLaC") {
        // The stream information as in a FLAC file, after the header of its block; the comments are a block too.
        rate = stream_info(id.get(17..35)?, p)?;
        p.audio_format = Some("FLAC".into());
        if let Some((_, c)) = packets
            .get(1)
            .filter(|c| c.first().is_some_and(|kind| kind & 0x7F == 4))
            .and_then(|c| c.split_at_checked(4))
        {
            vorbis_comments(c, p);
        }
    } else {
        return None;
    }
    // The last page's granule position counts samples.
    let tail = inp.tail(64 << 10)?;
    let last = tail.windows(4).rposition(|w| w == b"OggS")?;
    let granule = u64_at(&tail, last + 6)?;
    if granule != u64::MAX && rate > 0 {
        // A crafted granule can be any 64-bit value; the length it implies is capped at its own type.
        p.length_ms = granule.saturating_sub(preskip).saturating_mul(1000) / u64::from(rate);
    }
    p.audio_bitrate = (inp.len * 8).checked_div(p.length_ms).map_or(nominal / 1000, |r| r as u32);
    Some(())
}

pub(super) fn wav(inp: &Input, p: &mut Props) -> Option<()> {
    let h = inp.at(0, 12)?;
    if &h[..4] != b"RIFF" || &h[8..12] != b"WAVE" {
        return None;
    }
    let mut pos = 12u64;
    let (mut byte_rate, mut data_len) = (0u32, None);
    let mut have_fmt = false;
    for _ in 0..256 {
        let Some(c) = inp.at(pos, 8) else { break };
        let size = u64::from(u32_at(&c, 4)?);
        let body = pos + 8;
        match &c[..4] {
            b"fmt " if size >= 16 => {
                let f = inp.at(body, 16)?;
                let tag = u16_at(&f, 0)?;
                p.channels = u16_at(&f, 2)? as u8;
                p.sample_rate = u32_at(&f, 4)?;
                byte_rate = u32_at(&f, 8)?;
                p.bits_per_sample = u16_at(&f, 14)? as u8;
                p.audio_format = Some(
                    match tag {
                        1 | 0xFFFE => "PCM",
                        3 => "PCM float",
                        2 => "ADPCM",
                        0x55 => "MP3",
                        _ => "WAV",
                    }
                    .into(),
                );
                have_fmt = true;
            }
            b"data" => data_len = Some(size.min(inp.len.saturating_sub(body))),
            b"LIST" if (4..=1 << 20).contains(&size) => {
                if let Some(list) = inp.at(body, size as usize) {
                    riff_info(&list, p);
                }
            }
            _ => {}
        }
        pos = body + size + (size & 1);
        if pos >= inp.len {
            break;
        }
    }
    if !have_fmt {
        return None;
    }
    if let (Some(d), true) = (data_len, byte_rate > 0) {
        p.length_ms = d.saturating_mul(1000) / u64::from(byte_rate);
    }
    // A declared byte rate is a 32-bit field; eight times it does not fit one.
    p.audio_bitrate = (u64::from(byte_rate) * 8 / 1000).min(u64::from(u32::MAX)) as u32;
    Some(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn id3_subtitle_and_compilation() {
        let mut tag = Vec::new();
        for (id, text) in [(b"TIT3", &b"Live at the Hall"[..]), (b"TCMP", b"1")] {
            frame(&mut tag, id, text);
        }
        let mut p = Props::default();
        id3v2_frames(tag, 3, 0, &mut p);
        assert_eq!(p.subtitle.as_deref(), Some("Live at the Hall"));
        assert_eq!(p.description.as_deref(), Some("Live at the Hall"), "kept as the description too");
        assert!(p.compilation);
        // As ffmpeg writes them: user text frames, description then value.
        let mut tag = Vec::new();
        frame(&mut tag, b"TXXX", b"compilation\x001");
        frame(&mut tag, b"TXXX", b"subtitle\x00Encore");
        let mut p = Props::default();
        id3v2_frames(tag, 3, 0, &mut p);
        assert!(p.compilation);
        assert_eq!(p.subtitle.as_deref(), Some("Encore"));
    }

    /// An ID3v2.3 frame: id, size (big-endian), flags, then the encoding byte (Latin-1) and the text.
    fn frame(tag: &mut Vec<u8>, id: &[u8; 4], text: &[u8]) {
        tag.extend_from_slice(id);
        tag.extend_from_slice(&(text.len() as u32 + 1).to_be_bytes());
        tag.extend_from_slice(&[0, 0, 0]);
        tag.extend_from_slice(text);
    }

    #[test]
    fn riff_info_names_the_people() {
        let mut list = b"INFO".to_vec();
        for (id, text) in [
            (b"INAM", &b"Song "[..]),
            (b"IDST", b"Distributor "),
            (b"ISTD", b"Studio"),
            (b"IMUS", b"Composer "),
            (b"IWRI", b"Writer "),
            (b"IPRO", b"Producer "),
            (b"ISFT", b"Lavf61 "),
        ] {
            list.extend_from_slice(id);
            list.extend_from_slice(&(text.len() as u32).to_le_bytes());
            list.extend_from_slice(text);
            if text.len() % 2 == 1 {
                list.push(0);
            }
        }
        let mut p = Props::default();
        riff_info(&list, &mut p);
        assert_eq!(p.title.as_deref(), Some("Song"));
        assert_eq!(p.publisher.as_deref(), Some("Studio"));
        assert_eq!(p.composer.as_deref(), Some("Composer"));
        assert_eq!(p.writer.as_deref(), Some("Writer"));
        assert_eq!(p.producer.as_deref(), Some("Producer"));
        assert_eq!(p.software.as_deref(), Some("Lavf61"));
        assert_eq!(p.encoded_by.as_deref(), Some("Lavf61"));
        assert_eq!((p.conductor.as_deref(), p.description.as_deref()), (None, None));
    }

    /// A frame that is nothing but ends of values: only its start is read.
    #[test]
    fn a_frame_of_empty_values_is_cut() {
        let of = |ends: usize| {
            let mut tag = Vec::new();
            frame(&mut tag, b"TIT2", &[vec![0; ends], b"far".to_vec()].concat());
            let mut p = Props::default();
            id3v2_frames(tag, 3, 0, &mut p);
            p.title
        };
        assert_eq!((of(1000).as_deref(), of(MAX_TEXT)), (Some("far"), None));
    }

    /// Release dates of MP3 and WAV: a year, a year with the day in a frame of its own, and a full date.
    #[test]
    fn sound_files_are_released_on_their_date() {
        let noon = |y| filetime_of(y, 1, 1, 12, 0, 0);
        let of = |frames: &[(&[u8; 4], &[u8])]| {
            let mut tag = Vec::new();
            frames.iter().for_each(|(id, text)| frame(&mut tag, id, text));
            let mut p = Props::default();
            id3v2_frames(tag, 3, 0, &mut p);
            (p.year, p.date_released)
        };
        assert_eq!(of(&[(b"TYER", b"2003")]), (2003, noon(2003)));
        assert_eq!(of(&[(b"TDAT", b"0605"), (b"TYER", b"2004")]), (2004, filetime_of(2004, 5, 6, 0, 0, 0)));
        assert_eq!(of(&[(b"TYER", b"2004"), (b"TDAT", b"9999")]), (2004, noon(2004)));
        assert_eq!(of(&[(b"TDAT", b"0605")]), (0, 0));
        assert_eq!(of(&[(b"TDRC", b"2004-05-06"), (b"TDRL", b"2005")]), (2004, noon(2005)));
        assert_eq!(of(&[(b"TYER", b"soon")]), (0, 0));
        let mut p = Props::default();
        riff_info(b"INFOICRD\x0A\0\0\x002004-05-06", &mut p);
        assert_eq!((p.year, p.date_released), (2004, filetime_of(2004, 5, 6, 0, 0, 0)));
    }
}
