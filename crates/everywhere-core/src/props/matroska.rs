//! Matroska and WebM (EBML) and AVI: duration, dimensions and audio format.

use super::audio::riff_info;
use super::{Input, Props, clean, dated, leading_number, release_date, tag_date};
use crate::source::{u16_at, u32_at};

/// Most tracks' bitrates that are kept.
const MAX_BITRATES: usize = 4096;

/// An EBML element header at the start of `b`: id, data size (`None` when unknown) and header length.
fn element(b: &[u8]) -> Option<(u32, Option<u64>, usize)> {
    let first = *b.first()?;
    let id_len = first.leading_zeros() as usize + 1;
    if id_len > 4 {
        return None;
    }
    let id = b.get(..id_len)?.iter().fold(0u32, |acc, &c| acc << 8 | u32::from(c));
    let s0 = *b.get(id_len)?;
    let size_len = s0.leading_zeros() as usize + 1;
    if size_len > 8 {
        return None;
    }
    let raw = b.get(id_len..id_len + size_len)?;
    let mut value = u64::from(raw[0]) & ((1u64 << (8 - size_len)) - 1);
    for &c in &raw[1..] {
        value = value << 8 | u64::from(c);
    }
    let unknown = value == (1u64 << (7 * size_len)) - 1;
    Some((id, (!unknown).then_some(value), id_len + size_len))
}

fn uint(b: &[u8]) -> u64 {
    b.iter().take(8).fold(0, |acc, &c| acc << 8 | u64::from(c))
}

fn float(b: &[u8]) -> Option<f64> {
    match b.len() {
        4 => Some(f64::from(f32::from_be_bytes(b.try_into().ok()?))),
        8 => Some(f64::from_be_bytes(b.try_into().ok()?)),
        _ => None,
    }
}

/// The children of an element body.
fn each(body: &[u8], mut f: impl FnMut(u32, &[u8])) {
    let mut at = 0;
    for _ in 0..4096 {
        let Some((id, size, head)) = element(&body[at.min(body.len())..]) else { break };
        let start = at + head;
        let end = size
            .and_then(|s| usize::try_from(s).ok())
            .and_then(|s| start.checked_add(s))
            .unwrap_or(body.len())
            .min(body.len());
        f(id, &body[start.min(end)..end]);
        at = end;
        if at >= body.len() {
            break;
        }
    }
}

/// The codec a Matroska CodecID names.
fn video_codec(id: &str) -> String {
    match id {
        "V_MPEG4/ISO/AVC" => "H.264".to_owned(),
        "V_MPEGH/ISO/HEVC" => "H.265".to_owned(),
        "V_VP9" => "VP9".to_owned(),
        "V_VP8" => "VP8".to_owned(),
        "V_AV1" => "AV1".to_owned(),
        "V_MPEG2" => "MPEG-2".to_owned(),
        other => other.strip_prefix("V_").unwrap_or(other).to_owned(),
    }
}

pub(super) fn read(inp: &Input, p: &mut Props) -> Option<()> {
    let head = inp.at_most(0, 64)?;
    let (id, size, hl) = element(&head)?;
    if id != 0x1A45_DFA3 {
        return None;
    }
    let mut pos = hl as u64 + size?;
    let mut scale = 1_000_000u64;
    let mut duration = None;
    let mut have_info = false;
    let mut have_tracks = false;
    let mut have_tags = false;
    // Matroska has no bitrate field: mkvmerge writes each track's `BPS` statistics tag, aimed at the track's UID.
    let (mut video_uid, mut audio_uid) = (None, None);
    let mut bps: Vec<(u64, u64)> = Vec::new();
    // Find the Segment, then walk its children, reading only Info and Tracks.
    let seg = inp.at_most(pos, 16)?;
    let (sid, _, shl) = element(&seg)?;
    if sid != 0x1853_8067 {
        return None;
    }
    pos += shl as u64;
    for _ in 0..64 {
        let Some(h) = inp.at_most(pos, 16) else { break };
        let Some((id, size, hl)) = element(&h) else { break };
        let Some(size) = size else { break };
        let body = pos + hl as u64;
        match id {
            0x1549_A966 | 0x1654_AE6B if size <= 1 << 20 => {
                let Some(data) = inp.at_most(body, size as usize) else { break };
                if id == 0x1549_A966 {
                    have_info = true;
                    each(&data, |id, d| match id {
                        0x2A_D7B1 => scale = uint(d),
                        0x4489 => duration = float(d),
                        0x7BA9 => p.title = clean(&String::from_utf8_lossy(d)),
                        _ => {}
                    });
                } else {
                    have_tracks = true;
                    each(&data, |id, entry| {
                        if id != 0xAE {
                            return;
                        }
                        let mut kind = 0;
                        let mut codec = String::new();
                        let (mut w, mut h, mut rate, mut ch, mut bits) = (0, 0, 0.0, 0, 0);
                        let mut frame_ns = 0u64;
                        let mut uid = 0u64;
                        each(entry, |id, d| match id {
                            0x83 => kind = uint(d),
                            0x73C5 => uid = uint(d),
                            0x86 => codec = String::from_utf8_lossy(d).into_owned(),
                            0x23_E383 => frame_ns = uint(d),
                            0xE0 => each(d, |id, v| match id {
                                0xB0 => w = uint(v) as u32,
                                0xBA => h = uint(v) as u32,
                                _ => {}
                            }),
                            0xE1 => each(d, |id, v| match id {
                                0xB5 => rate = float(v).unwrap_or(0.0),
                                0x9F => ch = uint(v) as u8,
                                0x6264 => bits = uint(v) as u8,
                                _ => {}
                            }),
                            _ => {}
                        });
                        if kind == 1 {
                            p.video_tracks = p.video_tracks.saturating_add(1);
                        } else if kind == 2 {
                            p.audio_tracks = p.audio_tracks.saturating_add(1);
                        } else if kind == 0x11 {
                            p.subtitle_tracks = p.subtitle_tracks.saturating_add(1);
                        }
                        if kind == 1 && p.width == 0 {
                            video_uid = Some(uid);
                            (p.width, p.height) = (w, h);
                            p.video_format = clean(&video_codec(&codec));
                            if let Some(rate) = 1_000_000_000_000u64.checked_div(frame_ns) {
                                p.frame_rate = rate.min(u64::from(u32::MAX)) as u32;
                            }
                        } else if kind == 2 && p.sample_rate == 0 {
                            audio_uid = Some(uid);
                            p.sample_rate = rate as u32;
                            p.channels = ch;
                            p.bits_per_sample = bits;
                            p.audio_format = clean(codec.strip_prefix("A_").unwrap_or(&codec));
                        }
                    });
                }
            }
            0x1254_C367 if size <= 1 << 20 => {
                // Tags: Tag -> SimpleTag -> name and value. The names are free-form, and ffmpeg
                // writes some in capitals and the title in lower case.
                let Some(data) = inp.at_most(body, size as usize) else { break };
                have_tags = true;
                let set = |p: &mut Props, name: &str, value: &str| {
                    let Some(value) = clean(value) else { return };
                    match name {
                        "TITLE" => p.title = Some(value),
                        "ARTIST" => p.artist = Some(value),
                        "ALBUM" => p.album = Some(value),
                        "ALBUM_ARTIST" | "ALBUMARTIST" => p.album_artist = Some(value),
                        "DATE" | "YEAR" => dated(&value, p),
                        "TRACK" | "TRACKNUMBER" => p.track = leading_number(&value),
                        "GENRE" => p.genre = Some(value),
                        "COMMENT" => p.comment = Some(value),
                        "DESCRIPTION" => p.description = Some(value),
                        "COMPOSER" => p.composer = Some(value),
                        "CONDUCTOR" => p.conductor = Some(value),
                        "COPYRIGHT" => p.copyright = Some(value),
                        "ENCODED_BY" | "ENCODED-BY" => p.encoded_by = Some(value),
                        "PUBLISHER" => p.publisher = Some(value),
                        "INITIAL_KEY" | "INITIALKEY" | "KEY" => p.initial_key = Some(value),
                        "MOOD" => p.mood = Some(value),
                        "PERIOD" => p.period = Some(value),
                        "PARENTAL_RATING" | "PARENTALRATING" | "RATING" => p.parental_rating = Some(value),
                        "SUBTITLE" => p.subtitle = Some(value),
                        "PART_OF_SET" | "PARTOFSET" => p.part_of_set = Some(value),
                        // The track's number in what the file is a part of, as ffmpeg and mkvtoolnix write it.
                        "PART_NUMBER" | "PARTNUMBER" => {
                            if p.track == 0 {
                                p.track = leading_number(&value);
                            }
                            p.part_of_set = Some(value)
                        }
                        "DIRECTOR" => p.director = Some(value),
                        "WRITER" | "WRITTEN_BY" => p.writer = Some(value),
                        "PRODUCER" => p.producer = Some(value),
                        "SOFTWARE" | "ENCODER" => p.software = Some(value),
                        "BPM" | "BEATS_PER_MINUTE" => p.beats_per_minute = leading_number(&value),
                        "DATE_ENCODED" | "DATEENCODED" => p.date_encoded = tag_date(&value),
                        "DATE_RELEASED" | "DATERELEASED" => {
                            if p.year == 0 {
                                p.year = leading_number(&value);
                            }
                            p.date_released = release_date(&value)
                        }
                        "TOTAL_EDITING_TIME" | "TOTALEDITINGTIME" => {
                            p.total_editing_time_ms = super::duration_ms(&value).unwrap_or(0)
                        }
                        _ => {}
                    }
                };
                each(&data, |id, tag| {
                    if id != 0x7373 {
                        return;
                    }
                    // Targets -> TagTrackUID: the track a tag is about, if it is about one.
                    let mut target = None;
                    each(tag, |id, d| {
                        if id == 0x63C0 {
                            each(d, |id, v| {
                                if id == 0x63C5 {
                                    target = Some(uint(v));
                                }
                            });
                        }
                    });
                    each(tag, |id, simple| {
                        if id != 0x67C8 {
                            return;
                        }
                        let (mut name, mut value) = (String::new(), String::new());
                        each(simple, |id, d| match id {
                            0x45A3 => name = String::from_utf8_lossy(d).to_ascii_uppercase(),
                            0x4487 => value = String::from_utf8_lossy(d).into_owned(),
                            _ => {}
                        });
                        match target {
                            Some(uid) if name == "BPS" && bps.len() < MAX_BITRATES => {
                                if let Ok(rate) = value.trim().parse::<u64>() {
                                    bps.push((uid, rate));
                                }
                            }
                            // A track's own tags (its language, its statistics) are not the file's.
                            Some(_) => {}
                            None => set(p, &name, &value),
                        }
                    });
                });
            }
            _ => {}
        }
        pos = body + size;
        if have_info && have_tracks && have_tags {
            break;
        }
    }
    if !have_info {
        return None;
    }
    if let Some(d) = duration {
        p.length_ms = (d * scale as f64 / 1_000_000.0) as u64;
    }
    let kbps = |uid: Option<u64>| {
        let uid = uid?;
        bps.iter().find(|&&(u, _)| u == uid).map(|&(_, rate)| (rate / 1000).min(u64::from(u32::MAX)) as u32)
    };
    if let Some(rate) = kbps(video_uid) {
        p.video_bitrate = rate;
    }
    if p.audio_bitrate == 0
        && let Some(rate) = kbps(audio_uid)
    {
        p.audio_bitrate = rate;
    }
    Some(())
}

/// The codec an AVI's four-letter code names; 0 is pixels as they are. `None` for a number that is not letters.
fn avi_codec(code: &[u8]) -> Option<String> {
    let name = match code.to_ascii_uppercase().as_slice() {
        [0, 0, 0, 0] => "RGB",
        b"H264" | b"X264" | b"AVC1" | b"DAVC" => "H.264",
        b"H265" | b"X265" | b"HEVC" | b"HVC1" | b"HEV1" => "H.265",
        b"XVID" | b"DIVX" | b"DX50" | b"FMP4" | b"MP4V" => "MPEG-4",
        b"MPG2" => "MPEG-2",
        b"MJPG" => "Motion JPEG",
        b"VP80" => "VP8",
        b"VP90" => "VP9",
        b"AV01" => "AV1",
        other => {
            let name = std::str::from_utf8(other).ok()?.trim_end();
            return name.bytes().all(|b| b.is_ascii_graphic()).then(|| name.to_owned());
        }
    };
    Some(name.to_owned())
}

/// The most of an AVI's index that is read: a quarter of a million frames and pieces of sound.
const MAX_INDEX: usize = 4 << 20;

/// The kilobits a second of stream `number`, from the sizes of its frames in the index (`idx1`) and the frames a second in
/// thousandths. An index of the first part only, or read in part, gives the average of that part.
fn avi_bitrate(index: &[u8], number: usize, frame_rate: u32) -> u32 {
    let stream = [b'0' + (number / 10) as u8, b'0' + (number % 10) as u8];
    let (mut frames, mut bytes) = (0u64, 0u64);
    // An entry is the chunk's name (the stream's number, then `dc` or `db` for a frame), its flags, place and size.
    for entry in index.as_chunks::<16>().0 {
        if entry[..2] == stream && matches!(&entry[2..4], b"dc" | b"db") {
            frames += 1;
            bytes += u64::from(u32::from_le_bytes([entry[12], entry[13], entry[14], entry[15]]));
        }
    }
    let bits = u128::from(bytes) * 8 * u128::from(frame_rate);
    bits.checked_div(u128::from(frames) * 1_000_000).map_or(0, |rate| u32::try_from(rate).unwrap_or(u32::MAX))
}

pub(super) fn avi(inp: &Input, p: &mut Props) -> Option<()> {
    let h = inp.at_most(0, 8192)?;
    if h.get(..4)? != b"RIFF" || h.get(8..12)? != b"AVI " {
        return None;
    }
    let at = h.windows(4).position(|w| w == b"avih")? + 8;
    let (usec, frames) = (u64::from(u32_at(&h, at)?), u64::from(u32_at(&h, at + 16)?));
    p.width = u32_at(&h, at + 32)?;
    p.height = u32_at(&h, at + 36)?;
    p.length_ms = frames * usec / 1000;
    // Each stream has a header (`strh`, naming its type) followed by its format (`strf`).
    let mut from = 0;
    let mut video = 0;
    for number in 0..8 {
        let Some(i) = h[from..].windows(4).position(|w| w == b"strh") else { break };
        let strh = from + i;
        from = strh + 8;
        let size = u32_at(&h, strh + 4)? as usize;
        let strf = strh + 8 + size + (size & 1);
        if h.get(strf..strf + 4) != Some(b"strf") {
            continue;
        }
        match h.get(strh + 8..strh + 12) {
            Some(b"vids") => {
                p.video_tracks += 1;
                // Frames a second are a fraction: how many, over how many seconds.
                let (scale, rate) = (u32_at(&h, strh + 28)?, u32_at(&h, strh + 32)?);
                if p.video_tracks == 1 && scale > 0 {
                    p.frame_rate =
                        (u64::from(rate) * 1000 / u64::from(scale)).min(u64::from(u32::MAX)) as u32;
                    p.frame_count = u32_at(&h, strh + 40)?;
                }
                // The format is a BMP file's header: the bits of a pixel, then the codec.
                if p.video_tracks == 1 {
                    video = number;
                    p.bit_depth = u16_at(&h, strf + 8 + 14).map_or(0, |bits| u8::try_from(bits).unwrap_or(0));
                    p.video_format =
                        h.get(strf + 8 + 16..strf + 8 + 20).and_then(avi_codec).and_then(|name| clean(&name));
                }
                continue;
            }
            Some(b"auds") => p.audio_tracks += 1,
            _ => continue,
        }
        if p.audio_tracks > 1 {
            continue;
        }
        let f = strf + 8;
        let tag = u16_at(&h, f)?;
        p.channels = u16_at(&h, f + 2)? as u8;
        p.sample_rate = u32_at(&h, f + 4)?;
        p.audio_bitrate = (u64::from(u32_at(&h, f + 8)?) * 8 / 1000).min(u64::from(u32::MAX)) as u32;
        p.bits_per_sample = u16_at(&h, f + 14)? as u8;
        p.audio_format = Some(
            match tag {
                1 => "PCM",
                0x55 => "MP3",
                0x2000 => "AC-3",
                0xFF | 0x1610 => "AAC",
                0x161 | 0x160 => "WMA",
                _ => "Audio",
            }
            .into(),
        );
    }
    // Tags, when the file has them, are a LIST of type INFO among the top-level chunks: after the headers, or at
    // the end past the movie data and its index. Only the chunk headers, the tags and the index are read on the way.
    let riff_end = (u64::from(u32_at(&h, 4)?) + 8).min(inp.len);
    let mut pos = 12u64;
    let (mut tagged, mut indexed) = (false, false);
    for _ in 0..256 {
        let Some(sub) = inp.at(pos, 12) else { break };
        let size = u64::from(u32_at(&sub, 4)?);
        let body = pos + 8;
        if &sub[..4] == b"LIST" && &sub[8..12] == b"INFO" && !tagged {
            tagged = true;
            if let Some(list) = inp.at(body, size.min(64 << 10) as usize) {
                riff_info(&list, p);
            }
        } else if &sub[..4] == b"idx1" && !indexed {
            indexed = true;
            if let Some(index) = inp.at_most(body, size.min(MAX_INDEX as u64) as usize) {
                p.video_bitrate = avi_bitrate(&index, video, p.frame_rate);
            }
        }
        if tagged && indexed {
            break;
        }
        pos = body.checked_add(size + (size & 1))?;
        if pos >= riff_end {
            break;
        }
    }
    Some(())
}

#[cfg(test)]
mod tests {
    use super::*;

    fn avi_of(bytes: &[u8]) -> Option<Props> {
        struct Mem<'a>(&'a [u8]);
        impl crate::source::ReadAt for Mem<'_> {
            fn read_exact_at(&self, buf: &mut [u8], offset: u64) -> std::io::Result<()> {
                self.0.read_exact_at(buf, offset)
            }
        }
        let mem = Mem(bytes);
        let mut p = Props::default();
        avi(&Input { src: &mem, len: bytes.len() as u64 }, &mut p).map(|()| p)
    }

    /// The INFO list is found after a megabyte of movie data and the index.
    #[test]
    fn avi_tags_after_the_movie_data() {
        let chunk = |id: &[u8], body: &[u8]| [id, &(body.len() as u32).to_le_bytes(), body].concat();
        let mut avih = vec![0u8; 56];
        avih[..4].copy_from_slice(&40_000u32.to_le_bytes());
        avih[16..20].copy_from_slice(&250u32.to_le_bytes());
        avih[32..36].copy_from_slice(&640u32.to_le_bytes());
        avih[36..40].copy_from_slice(&480u32.to_le_bytes());
        let hdrl = chunk(b"LIST", &[&b"hdrl"[..], &chunk(b"avih", &avih)].concat());
        let movi = chunk(b"LIST", &[&b"movi"[..], &vec![0u8; 1 << 20]].concat());
        let idx1 = chunk(b"idx1", &[0; 16]);
        let info = chunk(
            b"LIST",
            &[&b"INFO"[..], &chunk(b"INAM", b"The title\0"), &chunk(b"IMUS", b"Ann\0")].concat(),
        );
        let body = [&b"AVI "[..], &hdrl, &movi, &idx1, &info].concat();
        let file = chunk(b"RIFF", &body);
        let p = avi_of(&file).unwrap();
        assert_eq!((p.width, p.height, p.length_ms), (640, 480, 10_000));
        assert_eq!((p.title.as_deref(), p.composer.as_deref()), (Some("The title"), Some("Ann")));
    }

    /// An element with a body of under 127 bytes.
    fn el(id: &[u8], body: &[u8]) -> Vec<u8> {
        let mut out = id.to_vec();
        out.push(0x80 | u8::try_from(body.len()).unwrap());
        out.extend_from_slice(body);
        out
    }

    fn props_of(bytes: &[u8]) -> Option<Props> {
        struct Mem<'a>(&'a [u8]);
        impl crate::source::ReadAt for Mem<'_> {
            fn read_exact_at(&self, buf: &mut [u8], offset: u64) -> std::io::Result<()> {
                self.0.read_exact_at(buf, offset)
            }
        }
        let mem = Mem(bytes);
        let mut p = Props::default();
        read(&Input { src: &mem, len: bytes.len() as u64 }, &mut p).map(|()| p)
    }

    #[test]
    fn video_audio_and_subtitle_tracks_are_counted() {
        let track = |kind: u8| el(&[0xAE], &el(&[0x83], &[kind]));
        let tracks: Vec<u8> = [1, 2, 0x11, 0x11].map(track).concat();
        let mut file = el(&[0x1A, 0x45, 0xDF, 0xA3], &[]);
        // A Segment of unknown size, holding the Info and the Tracks.
        file.extend([0x18, 0x53, 0x80, 0x67, 0x01, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF]);
        file.extend(el(&[0x15, 0x49, 0xA9, 0x66], &el(&[0x7B, 0xA9], b"Clip")));
        file.extend(el(&[0x16, 0x54, 0xAE, 0x6B], &tracks));
        let p = props_of(&file).unwrap();
        assert_eq!((p.video_tracks, p.audio_tracks, p.subtitle_tracks), (1, 1, 2));
    }

    /// mkvmerge's statistics tags give each track's bitrate; a track's own tags are not the file's.
    #[test]
    fn bitrates_come_from_the_track_statistics() {
        let track =
            |kind: u8, uid: u8| el(&[0xAE], &[el(&[0x83], &[kind]), el(&[0x73, 0xC5], &[uid])].concat());
        let tag = |uid: Option<u8>, name: &[u8], value: &[u8]| {
            let targets = uid.map(|u| el(&[0x63, 0xC0], &el(&[0x63, 0xC5], &[u]))).unwrap_or_default();
            let simple = el(&[0x67, 0xC8], &[el(&[0x45, 0xA3], name), el(&[0x44, 0x87], value)].concat());
            el(&[0x73, 0x73], &[targets, simple].concat())
        };
        let mut file = el(&[0x1A, 0x45, 0xDF, 0xA3], &[]);
        file.extend([0x18, 0x53, 0x80, 0x67, 0x01, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF]);
        file.extend(el(&[0x15, 0x49, 0xA9, 0x66], &el(&[0x7B, 0xA9], b"Clip")));
        // The tags first: they are resolved once the tracks are known.
        let tags = [
            tag(Some(7), b"BPS", b"2500000"),
            tag(Some(9), b"BPS", b"128000"),
            tag(Some(7), b"TITLE", b"Track title"),
            tag(None, b"COMPOSER", b"Ann"),
        ]
        .concat();
        file.extend(el(&[0x12, 0x54, 0xC3, 0x67], &tags));
        file.extend(el(&[0x16, 0x54, 0xAE, 0x6B], &[track(1, 7), track(2, 9)].concat()));
        let p = props_of(&file).unwrap();
        assert_eq!((p.video_bitrate, p.audio_bitrate), (2500, 128));
        assert_eq!((p.title.as_deref(), p.composer.as_deref()), (Some("Clip"), Some("Ann")));
    }

    /// A codec's name is kept no longer than other text, and the bitrates of no more tracks than a file has.
    #[test]
    fn long_codec_names_and_thousands_of_bitrates_are_cut() {
        // An element whose length takes eight bytes.
        let long =
            |id: &[u8], body: &[u8]| [id, &(body.len() as u64 | 1 << 56).to_be_bytes()[..], body].concat();
        let codec = long(&[0x86], &[b'x'; 5000]);
        let track = long(&[0xAE], &[el(&[0x83], &[1]), el(&[0x73, 0xC5], &[7]), codec].concat());
        let rate = |uid: u8, times: usize| {
            let simple = el(&[0x67, 0xC8], &[el(&[0x45, 0xA3], b"BPS"), el(&[0x44, 0x87], b"5000")].concat());
            let targets = el(&[0x63, 0xC0], &el(&[0x63, 0xC5], &[uid]));
            long(&[0x73, 0x73], &[targets, simple.repeat(times)].concat())
        };
        let of = |others: usize| {
            let mut file = el(&[0x1A, 0x45, 0xDF, 0xA3], &[]);
            file.extend([0x18, 0x53, 0x80, 0x67, 0x01, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF]);
            file.extend(el(&[0x15, 0x49, 0xA9, 0x66], &[]));
            file.extend(long(&[0x16, 0x54, 0xAE, 0x6B], &track));
            let tags = [rate(1, others / 2), rate(2, others / 2), rate(7, 1)].concat();
            file.extend(long(&[0x12, 0x54, 0xC3, 0x67], &tags));
            props_of(&file).unwrap()
        };
        let p = of(100);
        assert_eq!((p.video_format.map(|f| f.len()), p.video_bitrate), (Some(512), 5));
        assert_eq!(of(MAX_BITRATES).video_bitrate, 0);
    }

    /// The first video stream's codec, colors and bitrate, which is worked out from the index.
    #[test]
    fn an_avi_file_gives_its_video_stream() {
        let chunk = |id: &[u8], body: &[u8]| [id, &(body.len() as u32).to_le_bytes(), body].concat();
        let file = |codec: &[u8; 4]| {
            let mut avih = vec![0u8; 56];
            avih[32] = 64;
            avih[36] = 48;
            let mut strh = b"vids".to_vec();
            strh.resize(56, 0);
            strh[20..24].copy_from_slice(&1u32.to_le_bytes());
            strh[24..28].copy_from_slice(&25u32.to_le_bytes());
            let mut strf = vec![0u8; 40];
            strf[14] = 24;
            strf[16..20].copy_from_slice(codec);
            let sound = [&b"auds"[..], &[0; 52]].concat();
            let streams = [
                chunk(b"strh", &sound),
                chunk(b"strf", &[0; 16]),
                chunk(b"strh", &strh),
                chunk(b"strf", &strf),
            ];
            let hdrl = [&b"hdrl"[..], &chunk(b"avih", &avih), &streams.concat()].concat();
            let entry = |id: &[u8], size: u32| [id, &[0; 8], &size.to_le_bytes()].concat();
            let index = [
                entry(b"01dc", 3000),
                entry(b"00wb", 90_000),
                entry(b"01db", 1000),
                entry(b"ix01", 70_000),
                entry(b"01dc", 0),
                entry(b"01dc", 4000),
            ];
            let body = [
                &b"AVI "[..],
                &chunk(b"LIST", &hdrl),
                &chunk(b"LIST", b"INFOICMT\x04\0\0\0note"),
                &chunk(b"LIST", b"movi"),
                &chunk(b"idx1", &index.concat()),
            ];
            chunk(b"RIFF", &body.concat())
        };
        let of = |codec| avi_of(&file(codec)).unwrap().video_format;
        let p = avi_of(&file(b"FMP4")).unwrap();
        // 8000 bytes in four frames of a 25th of a second.
        assert_eq!((p.video_format.as_deref(), p.bit_depth, p.video_bitrate), (Some("MPEG-4"), 24, 400));
        assert_eq!(p.comment.as_deref(), Some("note"));
        assert_eq!(of(b"h264").as_deref(), Some("H.264"));
        assert_eq!(of(&[0; 4]).as_deref(), Some("RGB"));
        assert_eq!(of(b"Y8  ").as_deref(), Some("Y8"));
        assert_eq!((of(b"\x01\0\0\0"), of(b"\xff\xfe\xfd\xfc"), of(b"    ")), (None, None, None));
        let file = file(b"MJPG");
        for n in 0..file.len() {
            let _ = avi_of(&file[..n]);
            let mut flipped = file.clone();
            flipped[n] ^= 0xFF;
            let _ = avi_of(&flipped);
        }
        assert_eq!(
            avi_bitrate(&[b"00dc\0\0\0\0\0\0\0\0"[..].to_vec(), vec![0xFF; 4]].concat(), 0, u32::MAX),
            u32::MAX
        );
    }
}
