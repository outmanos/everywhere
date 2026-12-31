//! MP4, M4A, M4V, MOV and 3GP: the box tree, read header by header so a large `mdat` or
//! sample table is never loaded.

use super::audio::id3v1_genre;
use super::{Input, Props, clean, leading_number, release_date};
use crate::source::{be16_at, be32_at, be64_at};

struct BoxHeader {
    kind: [u8; 4],
    /// First byte after the header.
    body: u64,
    /// First byte after the box.
    end: u64,
}

fn header(inp: &Input, at: u64, limit: u64) -> Option<BoxHeader> {
    let h = inp.at(at, 16.min(limit.saturating_sub(at) as usize))?;
    let size = u64::from(be32_at(&h, 0)?);
    let kind: [u8; 4] = h.get(4..8)?.try_into().ok()?;
    let (head, size) = match size {
        0 => (8, limit - at),
        1 => (16, be64_at(&h, 8)?),
        n => (8, n),
    };
    (size >= head && at.checked_add(size)? <= limit).then_some(BoxHeader {
        kind,
        body: at + head,
        end: at + size,
    })
}

/// The children of the box whose body is `start..end`.
fn children(inp: &Input, start: u64, end: u64) -> Vec<BoxHeader> {
    let mut out = Vec::new();
    let mut at = start;
    while at < end && out.len() < 4096 {
        let Some(b) = header(inp, at, end) else { break };
        at = b.end;
        out.push(b);
    }
    out
}

fn child<'a>(list: &'a [BoxHeader], kind: &[u8; 4]) -> Option<&'a BoxHeader> {
    list.iter().find(|b| &b.kind == kind)
}

/// The codec a sample entry's four-letter code names.
fn video_codec(format: &[u8]) -> String {
    match format {
        b"avc1" | b"avc3" => "H.264".to_owned(),
        b"hvc1" | b"hev1" => "H.265".to_owned(),
        b"vp09" => "VP9".to_owned(),
        b"vp08" => "VP8".to_owned(),
        b"av01" => "AV1".to_owned(),
        b"mp4v" => "MPEG-4".to_owned(),
        b"jpeg" | b"mjpa" => "Motion JPEG".to_owned(),
        other => String::from_utf8_lossy(other).trim().to_owned(),
    }
}

/// The tags whose names begin with a copyright sign, which iTunes' and QuickTime's lists have in common.
fn text_item(kind: &[u8; 4], text: &str, p: &mut Props) {
    let value = clean(text);
    match kind {
        b"\xa9nam" => p.title = value,
        b"\xa9wrt" => p.composer = value,
        b"\xa9too" => p.encoded_by = value,
        b"\xa9ART" => p.artist = value,
        b"\xa9alb" => p.album = value,
        b"\xa9gen" => p.genre = value,
        b"\xa9cmt" if p.comment.is_none() => p.comment = value,
        b"\xa9day" => {
            p.year = leading_number(text);
            p.date_released = release_date(text);
        }
        b"\xa9trk" => p.track = leading_number(text),
        b"\xa9dir" => p.director = value,
        b"\xa9pub" => p.publisher = value,
        _ => {}
    }
}

/// How many units a second a track counts in, and how many it lasts (`mdhd`, in its `mdia`).
fn media_time(inp: &Input, mdia: &[BoxHeader]) -> Option<(u32, u64)> {
    let b = child(mdia, b"mdhd")?;
    let d = inp.at(b.body, 32.min((b.end - b.body) as usize))?;
    if d.first() == Some(&1) {
        Some((be32_at(&d, 20)?, be64_at(&d, 24)?))
    } else {
        Some((be32_at(&d, 12)?, u64::from(be32_at(&d, 16)?)))
    }
}

/// The kilobits a second of a track: the sizes of its samples (`stsz`, in its `stbl`) over its duration.
fn track_bitrate(inp: &Input, mdia: &[BoxHeader], stbl: &[BoxHeader]) -> Option<u32> {
    let (scale, duration) = media_time(inp, mdia).filter(|&(_, d)| d > 0 && d != u64::MAX)?;
    let b = child(stbl, b"stsz")?;
    let head = inp.at(b.body, 12)?;
    let (each, count) = (u64::from(be32_at(&head, 4)?), u64::from(be32_at(&head, 8)?));
    let bytes = if each != 0 {
        each.saturating_mul(count)
    } else {
        // One size per sample: bounded, a longer table is not worth reading.
        let n = usize::try_from(count).ok().filter(|&n| n <= 1 << 20)?;
        let table = inp.at(b.body + 12, n * 4)?;
        let mut sum = 0u64;
        for e in table.chunks(4).filter(|e| e.len() == 4) {
            sum += u64::from(u32::from_be_bytes([e[0], e[1], e[2], e[3]]));
        }
        sum
    };
    let kbits = bytes.saturating_mul(8).saturating_mul(u64::from(scale)) / duration / 1000;
    Some(kbits.min(u64::from(u32::MAX)) as u32)
}

/// Where the last fragment (`moof`) of the first track ends, in milliseconds.
fn fragments_ms(inp: &Input, top: &[BoxHeader], moov: &[BoxHeader]) -> Option<u64> {
    let trak = child(moov, b"trak")?;
    let track = children(inp, trak.body, trak.end);
    let tkhd = child(&track, b"tkhd")?;
    let head = inp.at(tkhd.body, 24)?;
    let id = be32_at(&head, if head[0] == 1 { 20 } else { 12 })?;
    let mdia = child(&track, b"mdia")?;
    let (scale, _) = media_time(inp, &children(inp, mdia.body, mdia.end)).filter(|&(scale, _)| scale > 0)?;
    // What a sample lasts when a fragment does not say (`trex`).
    let usual = child(moov, b"mvex").and_then(|mvex| {
        children(inp, mvex.body, mvex.end).iter().filter(|b| &b.kind == b"trex").take(16).find_map(|b| {
            let b = inp.at(b.body, 16)?;
            (be32_at(&b, 4)? == id).then(|| be32_at(&b, 12))?
        })
    });
    for moof in top.iter().rev().filter(|b| &b.kind == b"moof").take(8) {
        for traf in children(inp, moof.body, moof.end).iter().filter(|b| &b.kind == b"traf").take(16) {
            let parts = children(inp, traf.body, traf.end);
            let tfhd = child(&parts, b"tfhd")?;
            let h = inp.at_most(tfhd.body, 32.min((tfhd.end - tfhd.body) as usize))?;
            if be32_at(&h, 4)? != id {
                continue;
            }
            let flags = be32_at(&h, 0)?;
            let at = 8 + if flags & 1 != 0 { 8 } else { 0 } + if flags & 2 != 0 { 4 } else { 0 };
            let each = if flags & 8 != 0 { be32_at(&h, at)? } else { usual.unwrap_or(0) };
            let tfdt = child(&parts, b"tfdt")?;
            let t = inp.at_most(tfdt.body, 12)?;
            let mut end = if *t.first()? == 1 { be64_at(&t, 4)? } else { u64::from(be32_at(&t, 4)?) };
            for trun in parts.iter().filter(|b| &b.kind == b"trun").take(256) {
                let h = inp.at(trun.body, 8)?;
                let (flags, count) = (be32_at(&h, 0)?, be32_at(&h, 4)?);
                if flags & 0x100 == 0 {
                    end = end.saturating_add(u64::from(each) * u64::from(count));
                    continue;
                }
                // Each sample has its own duration, the first of up to four numbers.
                let from = trun.body + 8 + 4 * u64::from((flags & 1) + (flags >> 2 & 1));
                let size = 4 * (flags >> 8 & 0xF).count_ones() as usize;
                let len = (count as usize).checked_mul(size)?;
                // Within its box, or each of hundreds of boxes could name the same megabytes.
                if from.checked_add(len as u64)? > trun.end {
                    return None;
                }
                let table = inp.at(from, len)?;
                for sample in table.chunks(size) {
                    end = end.saturating_add(u64::from(be32_at(sample, 0)?));
                }
            }
            return Some(end.saturating_mul(1000) / u64::from(scale));
        }
    }
    None
}

pub(super) fn read(inp: &Input, p: &mut Props) -> Option<()> {
    let top = children(inp, 0, inp.len);
    if child(&top, b"ftyp").is_none() && child(&top, b"moov").is_none() {
        return None;
    }
    let moov = child(&top, b"moov")?;
    let parts = children(inp, moov.body, moov.end);
    if let Some(mvhd) = child(&parts, b"mvhd") {
        let b = inp.at(mvhd.body, 32.min((mvhd.end - mvhd.body) as usize))?;
        let (scale, duration) = if b.first() == Some(&1) {
            (be32_at(&b, 20)?, be64_at(&b, 24)?)
        } else {
            (be32_at(&b, 12)?, u64::from(be32_at(&b, 16)?))
        };
        if scale > 0 && duration != u64::MAX {
            p.length_ms = duration.saturating_mul(1000) / u64::from(scale);
        }
    }
    let mut has_video = false;
    let mut audio_only_candidate = false;
    for trak in parts.iter().filter(|b| &b.kind == b"trak").take(16) {
        let t = children(inp, trak.body, trak.end);
        let Some(mdia) = child(&t, b"mdia") else { continue };
        let m = children(inp, mdia.body, mdia.end);
        let handler = child(&m, b"hdlr").and_then(|h| inp.at(h.body + 8, 4));
        let Some(minf) = child(&m, b"minf") else { continue };
        let f = children(inp, minf.body, minf.end);
        let Some(stbl) = child(&f, b"stbl") else { continue };
        let s = children(inp, stbl.body, stbl.end);
        let Some(stsd) = child(&s, b"stsd") else { continue };
        // Version and flags, an entry count, then the first entry: size, format, 6 reserved, data reference.
        let Some(e) = inp.at(stsd.body, 94.min((stsd.end - stsd.body) as usize)) else { continue };
        let format = e.get(12..16)?;
        match handler.as_deref() {
            Some(b"vide") if has_video => p.video_tracks = p.video_tracks.saturating_add(1),
            Some(b"vide") => {
                has_video = true;
                p.video_tracks = p.video_tracks.saturating_add(1);
                p.video_format = Some(video_codec(format).into());
                p.video_bitrate = track_bitrate(inp, &m, &s).unwrap_or(0);
                // Frames over the track's own duration give the rate.
                let timing = media_time(inp, &m);
                let frames = child(&s, b"stts").and_then(|b| {
                    let n = be32_at(&inp.at(b.body, 8)?, 4)? as usize;
                    let table = inp.at(b.body + 8, n.min(4096) * 8)?;
                    let mut sum = 0u64;
                    for e in table.chunks(8).filter(|e| e.len() == 8) {
                        sum += u64::from(u32::from_be_bytes([e[0], e[1], e[2], e[3]]));
                    }
                    Some(sum)
                });
                if let (Some((scale, duration)), Some(frames)) = (timing, frames) {
                    p.frame_count = frames.min(u64::from(u32::MAX)) as u32;
                    if duration > 0 && duration != u64::MAX {
                        p.frame_rate = (frames.saturating_mul(1000).saturating_mul(u64::from(scale))
                            / duration)
                            .min(u64::from(u32::MAX)) as u32;
                    }
                }
                p.width = u32::from(be16_at(&e, 40).unwrap_or(0));
                p.height = u32::from(be16_at(&e, 42).unwrap_or(0));
                p.bit_depth = be16_at(&e, 90).map_or(0, |d| d as u8);
            }
            Some(b"soun") if p.sample_rate != 0 => p.audio_tracks = p.audio_tracks.saturating_add(1),
            Some(b"soun") => {
                audio_only_candidate = true;
                p.audio_tracks = p.audio_tracks.saturating_add(1);
                p.channels = be16_at(&e, 32).map_or(0, |c| c as u8);
                p.bits_per_sample = be16_at(&e, 34).map_or(0, |c| c as u8);
                p.sample_rate = be16_at(&e, 40).map_or(0, u32::from);
                p.audio_bitrate = track_bitrate(inp, &m, &s).unwrap_or(0);
                p.audio_format = Some(
                    match format {
                        b"mp4a" => "AAC".to_owned(),
                        b"alac" => "ALAC".to_owned(),
                        b"ac-3" => "AC-3".to_owned(),
                        b"ec-3" => "E-AC-3".to_owned(),
                        b"Opus" => "Opus".to_owned(),
                        b"fLaC" => "FLAC".to_owned(),
                        other => String::from_utf8_lossy(other).into_owned(),
                    }
                    .into(),
                );
            }
            // Subtitle tracks; a `text` track is counted only in the 3GPP timed-text format (other `text` tracks are
            // QuickTime chapters).
            Some(b"sbtl" | b"subt") => p.subtitle_tracks = p.subtitle_tracks.saturating_add(1),
            Some(b"text") if format == b"tx3g" => p.subtitle_tracks = p.subtitle_tracks.saturating_add(1),
            _ => {}
        }
    }
    // A file written as it was recorded says how long it is in its fragments only.
    if p.length_ms == 0 {
        p.length_ms = fragments_ms(inp, &top, &parts).unwrap_or(0);
    }
    // Without a video track the whole file is the audio stream.
    if audio_only_candidate && !has_video && p.audio_bitrate == 0 && p.length_ms > 0 {
        p.audio_bitrate = (inp.len * 8 / p.length_ms) as u32;
    }
    if let Some(udta) = child(&parts, b"udta") {
        let u = children(inp, udta.body, udta.end);
        // QuickTime's own tags: the length of the text, its language, the text.
        for item in u.iter().filter(|b| b.kind[0] == 0xA9).take(256) {
            let Some(b) = inp.at(item.body, (item.end - item.body).min(64 << 10) as usize) else { continue };
            let Some(text) = be16_at(&b, 0).and_then(|n| b.get(4..4 + usize::from(n))) else { continue };
            text_item(&item.kind, &String::from_utf8_lossy(text), p);
        }
        if let Some(meta) = child(&u, b"meta") {
            // A full box: four bytes of version and flags come first.
            let m = children(inp, meta.body + 4, meta.end);
            if let Some(ilst) = child(&m, b"ilst") {
                for item in children(inp, ilst.body, ilst.end).iter().take(256) {
                    let d = children(inp, item.body, item.end);
                    let Some(data) = child(&d, b"data") else { continue };
                    let len = (data.end - data.body).min(64 << 10) as usize;
                    let Some(b) = inp.at(data.body, len) else { continue };
                    let Some(payload) = b.get(8..) else { continue };
                    let text = || clean(&String::from_utf8_lossy(payload));
                    match &item.kind {
                        b"cprt" => p.copyright = text(),
                        b"desc" => p.description = text(),
                        b"aART" => p.album_artist = text(),
                        b"gnre" => {
                            p.genre = be16_at(payload, 0)
                                .and_then(|i| id3v1_genre(usize::from(i).wrapping_sub(1)))
                                .and_then(clean)
                        }
                        b"trkn" => p.track = be16_at(payload, 2).map_or(0, u32::from),
                        b"tmpo" => p.beats_per_minute = be16_at(payload, 0).map_or(0, u32::from),
                        b"cpil" => p.compilation = payload.first().is_some_and(|&b| b != 0),
                        // iTunes' free-form items (as Picard and Mp3tag write them): the name is in a child.
                        b"----" => {
                            let Some(name) = child(&d, b"name") else { continue };
                            let Some(name) = inp.at(name.body, (name.end - name.body).min(256) as usize)
                            else {
                                continue;
                            };
                            let name = String::from_utf8_lossy(name.get(4..).unwrap_or_default())
                                .to_ascii_uppercase();
                            let slot = match name.as_str() {
                                "CONDUCTOR" => &mut p.conductor,
                                "LABEL" | "PUBLISHER" => &mut p.publisher,
                                "MOOD" => &mut p.mood,
                                "INITIALKEY" | "KEY" => &mut p.initial_key,
                                "WRITER" | "LYRICIST" => &mut p.writer,
                                "PRODUCER" => &mut p.producer,
                                "ENCODEDBY" | "ENCODED BY" | "ENCODED_BY" => &mut p.encoded_by,
                                _ => continue,
                            };
                            *slot = text();
                        }
                        kind => text_item(kind, &String::from_utf8_lossy(payload), p),
                    }
                }
            }
        }
    }
    Some(())
}

#[cfg(test)]
mod tests {
    use super::*;

    fn bx(kind: &[u8; 4], body: &[u8]) -> Vec<u8> {
        let mut out = u32::try_from(body.len() + 8).unwrap().to_be_bytes().to_vec();
        out.extend_from_slice(kind);
        out.extend_from_slice(body);
        out
    }

    /// A track whose handler is `handler` and whose first sample entry is in `format`.
    fn trak(handler: &[u8; 4], format: &[u8; 4]) -> Vec<u8> {
        let hdlr = bx(b"hdlr", &[&[0; 8][..], handler, &[0; 12]].concat());
        let entry = [&36u32.to_be_bytes()[..], format, &[0; 28]].concat();
        let stsd = bx(b"stsd", &[&[0, 0, 0, 0, 0, 0, 0, 1][..], &entry].concat());
        let minf = bx(b"minf", &bx(b"stbl", &stsd));
        bx(b"trak", &bx(b"mdia", &[hdlr, minf].concat()))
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
    fn subtitle_tracks_are_counted_but_not_chapters() {
        let moov = bx(
            b"moov",
            &[trak(b"sbtl", b"tx3g"), trak(b"text", b"tx3g"), trak(b"subt", b"wvtt"), trak(b"text", b"text")]
                .concat(),
        );
        let file = [bx(b"ftyp", b"isom\0\0\0\0"), moov].concat();
        let p = props_of(&file).unwrap();
        assert_eq!(p.subtitle_tracks, 3, "a QuickTime chapter track is not a subtitle track");
    }

    #[test]
    fn quicktime_tags_and_the_length_of_a_recording() {
        let word = |n: u32| n.to_be_bytes();
        let item = |kind: &[u8; 4], text: &str| {
            bx(kind, &[&(text.len() as u16).to_be_bytes()[..], &[0x55, 0xC4], text.as_bytes()].concat())
        };
        let udta = bx(b"udta", &[item(b"\xa9nam", "Clip"), item(b"\xa9day", "2004-05-06")].concat());
        // Track 5 counts in 1000 a second; its samples last 40 unless a fragment says otherwise.
        let tkhd = bx(b"tkhd", &[word(0), word(0), word(0), word(5), word(0), word(0)].concat());
        let mdhd =
            bx(b"mdhd", &[word(0), word(0), word(0), word(1000), word(0), [0; 4], [0; 4], [0; 4]].concat());
        let trak = bx(b"trak", &[tkhd, bx(b"mdia", &mdhd)].concat());
        let trex = bx(b"trex", &[word(0), word(5), word(1), word(40)].concat());
        let moov = bx(b"moov", &[trak, bx(b"mvex", &trex), udta].concat());
        let traf = |base: u32, trun: &[u8]| {
            let tfhd = bx(b"tfhd", &[word(0), word(5)].concat());
            let tfdt = bx(b"tfdt", &[word(0), word(base), [0; 4]].concat());
            bx(b"moof", &bx(b"traf", &[&tfhd[..], &tfdt, &bx(b"trun", trun)].concat()))
        };
        let first = traf(0, &[word(0), word(50)].concat());
        // Durations of their own, each before a size.
        let last = traf(2000, &[word(0x300), word(2), word(100), word(9), word(150), word(9)].concat());
        let ftyp = bx(b"ftyp", b"qt  \0\0\0\0");
        // The last box of the file is the time, with nothing in it.
        let tfhd = bx(b"tfhd", &[word(0), word(5)].concat());
        let empty = bx(b"moof", &bx(b"traf", &[tfhd, bx(b"tfdt", b"")].concat()));
        assert_eq!(props_of(&[&ftyp[..], &moov, &empty].concat()).unwrap().length_ms, 0);
        let file = [ftyp, moov, first, last].concat();
        let p = props_of(&file).unwrap();
        assert_eq!((p.title.as_deref(), p.year, p.length_ms), (Some("Clip"), 2004, 2250));
        assert_eq!(p.date_released, crate::props::filetime_of(2004, 5, 6, 0, 0, 0));
        // A table that says it goes on past its box is not read: hundreds of boxes could name the same one.
        let past = traf(2000, &[word(0x100), word(3), word(100), word(100)].concat());
        let more = [&file[..], &past, &bx(b"mdat", &[1; 64])].concat();
        assert_eq!(props_of(&more).unwrap().length_ms, 0);
        for n in 0..file.len() {
            let _ = props_of(&file[..n]);
            let mut flipped = file.clone();
            flipped[n] ^= 0xFF;
            let _ = props_of(&flipped);
        }
    }

    #[test]
    fn itunes_items_and_free_form_names() {
        let data = |payload: &[u8]| bx(b"data", &[&[0, 0, 0, 1, 0, 0, 0, 0][..], payload].concat());
        let item = |kind: &[u8; 4], payload: &[u8]| bx(kind, &data(payload));
        let free = |name: &[u8], value: &[u8]| {
            let mean = bx(b"mean", &[&[0; 4][..], b"com.apple.iTunes"].concat());
            let name = bx(b"name", &[&[0; 4][..], name].concat());
            bx(b"----", &[mean, name, data(value)].concat())
        };
        let ilst = bx(
            b"ilst",
            &[
                item(b"\xa9nam", b"Song"),
                item(b"\xa9dir", b"Dee"),
                item(b"\xa9pub", b"Pub"),
                item(b"tmpo", &[0, 120]),
                free(b"CONDUCTOR", b"Con"),
                free(b"MOOD", b"Calm"),
                free(b"initialkey", b"Am"),
                free(b"LABEL", b"Label"),
                free(b"something else", b"x"),
            ]
            .concat(),
        );
        let meta = bx(b"meta", &[&[0; 4][..], &ilst].concat());
        let moov = bx(b"moov", &bx(b"udta", &meta));
        let file = [bx(b"ftyp", b"M4A \0\0\0\0"), moov].concat();
        let p = props_of(&file).unwrap();
        assert_eq!(p.title.as_deref(), Some("Song"));
        assert_eq!(p.director.as_deref(), Some("Dee"));
        assert_eq!(p.beats_per_minute, 120);
        assert_eq!(p.conductor.as_deref(), Some("Con"));
        assert_eq!((p.mood.as_deref(), p.initial_key.as_deref()), (Some("Calm"), Some("Am")));
        // The label comes after the publisher atom, and wins.
        assert_eq!(p.publisher.as_deref(), Some("Label"));
        for n in 0..file.len() {
            let _ = props_of(&file[..n]);
        }
    }
}
