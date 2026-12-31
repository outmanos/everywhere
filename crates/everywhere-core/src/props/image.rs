//! JPEG (with EXIF), PNG, TIFF, GIF, BMP, ICO and WebP: dimensions, bit depth, resolution and, for
//! photos, camera, date taken and the texts written into them.

use super::{Input, Props, clean, filetime_of, utf16};
use crate::source::{be16_at, be32_at, u16_at, u32_at};

/// Dots per inch from pixels per metre (PNG's pHYs).
fn dpi_from_per_meter(v: u32) -> u32 {
    ((u64::from(v) * 254 + 5_000) / 10_000) as u32
}

/// Dots per inch from dots per centimetre (JFIF unit 2).
fn dpi_from_per_cm(v: u32) -> u32 {
    ((u64::from(v) * 254 + 50) / 100) as u32
}

/// Rounded dots per inch from a resolution ratio in dots per unit, with the TIFF/EXIF unit where 2
/// is an inch and 3 is a centimetre; 1 is no unit, only a ratio, as in a JPEG or PNG that has none.
fn dpi_from_ratio(num: u32, den: u32, unit: u16) -> u32 {
    if den == 0 || unit == 1 {
        return 0;
    }
    let per_unit = f64::from(num) / f64::from(den);
    let dpi = if unit == 3 { per_unit * 2.54 } else { per_unit };
    dpi.round().clamp(0.0, f64::from(u32::MAX)) as u32
}

/// Thousandths of the value of a signed rational (EXIF SRATIONAL), for brightness and exposure bias.
fn thousandths_of_ratio(num: u32, den: u32) -> i32 {
    let (num, den) = (num as i32, den as i32);
    if den == 0 {
        return 0;
    }
    ((f64::from(num) / f64::from(den)) * 1000.0).round().clamp(-2_000_000_000.0, 2_000_000_000.0) as i32
}

/// An APEX aperture value as the f-number in hundredths: APEX 3.07 is about f/2.9.
fn f_number_hundredths(apex_num: u32, apex_den: u32) -> u32 {
    if apex_den == 0 {
        return 0;
    }
    let apex = f64::from(apex_num) / f64::from(apex_den);
    (2f64.powf(apex / 2.0) * 100.0).round().clamp(0.0, f64::from(u32::MAX)) as u32
}

/// Meters as centimeters from a RATIONAL.
fn meters_to_cm(num: u32, den: u32) -> u32 {
    if den == 0 {
        return 0;
    }
    (u64::from(num) * 100 / u64::from(den)).min(u64::from(u32::MAX)) as u32
}

fn contrast_name(v: u16) -> Option<&'static str> {
    Some(match v {
        0 => "Normal",
        1 => "Soft",
        2 => "Hard",
        _ => return None,
    })
}

fn saturation_name(v: u16) -> Option<&'static str> {
    Some(match v {
        0 => "Normal",
        1 => "Low saturation",
        2 => "High saturation",
        _ => return None,
    })
}

fn exposure_program_name(v: u16) -> Option<&'static str> {
    Some(match v {
        0 => "Unknown",
        1 => "Manual",
        2 => "Normal",
        3 => "Aperture Priority",
        4 => "Shutter Priority",
        5 => "Creative Program (biased toward depth of field)",
        6 => "Action Program (biased toward shutter speed)",
        7 => "Portrait Mode",
        8 => "Landscape Mode",
        _ => return None,
    })
}

fn metering_mode_name(v: u16) -> Option<&'static str> {
    Some(match v {
        0 => "Unknown",
        1 => "Average",
        2 => "Center Weighted Average",
        3 => "Spot",
        4 => "Multi Spot",
        5 => "Pattern",
        6 => "Partial",
        _ => return None,
    })
}

fn light_source_name(v: u16) -> Option<&'static str> {
    Some(match v {
        0 => "Unknown",
        1 => "Daylight",
        2 => "Fluorescent",
        3 => "Tungsten",
        16 => "Standard Illuminant A",
        17 => "Standard Illuminant B",
        18 => "Standard Illuminant C",
        19 => "D55",
        20 => "D65",
        21 => "D75",
        _ => return None,
    })
}

fn white_balance_name(v: u16) -> Option<&'static str> {
    Some(match v {
        0 => "Auto",
        1 => "Manual",
        _ => return None,
    })
}

/// The names the manual lists for the EXIF flash value bitfield.
fn flash_mode_name(v: u16) -> Option<&'static str> {
    Some(match v {
        0x00 => "No flash",
        0x01 => "Flash",
        0x05 => "Flash, no strobe return",
        0x07 => "Flash, strobe return",
        0x08 => "No flash, compulsory",
        0x09 => "Flash, compulsory",
        0x0D => "Flash, compulsory, no strobe return",
        0x0F => "Flash, compulsory, strobe return",
        0x18 => "No flash, auto",
        0x19 => "Flash, auto",
        0x1D => "Flash, auto, no strobe return",
        0x1F => "Flash, auto, strobe return",
        0x20 => "No flash function",
        0x41 => "Flash, red-eye",
        0x45 => "Flash, red-eye, no strobe return",
        0x47 => "Flash, red-eye, strobe return",
        0x49 => "Flash, compulsory, red-eye",
        0x4D => "Flash, compulsory, red-eye, no strobe return",
        0x4F => "Flash, compulsory, red-eye, strobe return",
        0x59 => "Flash, auto, red-eye",
        0x5D => "Flash, auto, no strobe return, red-eye",
        0x5F => "Flash, auto, strobe return, red-eye",
        _ => return None,
    })
}

/// The size and colors a PNG file's first 26 bytes say.
fn png_header(h: &[u8], p: &mut Props) -> Option<()> {
    if h[..8] != [0x89, b'P', b'N', b'G', 13, 10, 26, 10] || &h[12..16] != b"IHDR" {
        return None;
    }
    p.width = be32_at(h, 16)?;
    p.height = be32_at(h, 20)?;
    let channels = match h[25] {
        0 | 3 => 1,
        2 => 3,
        4 => 2,
        6 => 4,
        _ => return None,
    };
    p.bit_depth = if h[25] == 3 { h[24] } else { h[24].saturating_mul(channels) };
    Some(())
}

pub(super) fn png(inp: &Input, p: &mut Props) -> Option<()> {
    png_header(&inp.at(0, 26)?, p)?;
    // Chunks up to the image data: pHYs holds the pixel density in pixels per metre.
    let mut pos = 8u64;
    for _ in 0..64 {
        let head = inp.at(pos, 8)?;
        let len = be32_at(&head, 0)? as u64;
        let kind = &head[4..8];
        if kind == b"IDAT" || kind == b"IEND" {
            break;
        }
        if kind == b"pHYs" && len == 9 {
            let body = inp.at(pos + 8, 9)?;
            if body[8] == 1 {
                p.horizontal_resolution = dpi_from_per_meter(be32_at(&body, 0)?);
                p.vertical_resolution = dpi_from_per_meter(be32_at(&body, 4)?);
            }
        }
        // eXIf holds an EXIF block (orientation, camera, date taken) without JPEG's `Exif` prefix.
        if kind == b"eXIf"
            && len <= EXIF_CHUNK
            && let Some(body) = inp.at(pos + 8, len as usize)
        {
            exif_block(&body, p);
        }
        pos = pos.checked_add(12 + len)?;
    }
    Some(())
}

/// A TIFF file is what an EXIF block is: its directory gives the size besides what a photo's gives.
pub(super) fn tiff(inp: &Input, p: &mut Props) -> Option<()> {
    exif(inp, p, true)?;
    (p.width > 0 && p.height > 0).then_some(())
}

pub(super) fn gif(inp: &Input, p: &mut Props) -> Option<()> {
    let h = inp.at(0, 11)?;
    if &h[..3] != b"GIF" {
        return None;
    }
    p.width = u32::from(u16_at(&h, 6)?);
    p.height = u32::from(u16_at(&h, 8)?);
    // A byte for each pixel, as Everything has it, however few colors are used.
    p.bit_depth = 8;
    Some(())
}

pub(super) fn bmp(inp: &Input, p: &mut Props) -> Option<()> {
    let h = inp.at(0, 30)?;
    if &h[..2] != b"BM" {
        return None;
    }
    if u32_at(&h, 14)? == 12 {
        p.width = u32::from(u16_at(&h, 18)?);
        p.height = u32::from(u16_at(&h, 20)?);
        p.bit_depth = u16_at(&h, 24)? as u8;
    } else {
        p.width = (u32_at(&h, 18)? as i32).unsigned_abs();
        p.height = (u32_at(&h, 22)? as i32).unsigned_abs();
        p.bit_depth = u16_at(&h, 28)? as u8;
        // Pixels a metre, in the headers of 40 bytes and more.
        if u32_at(&h, 14)? >= 40
            && let Some(density) = inp.at(38, 8)
        {
            p.horizontal_resolution = dpi_from_per_meter(u32_at(&density, 0)?);
            p.vertical_resolution = dpi_from_per_meter(u32_at(&density, 4)?);
        }
    }
    Some(())
}

/// An icon: the first of its pictures, as in Everything, each a whole PNG file or a BMP file without the first of its headers.
pub(super) fn ico(inp: &Input, p: &mut Props) -> Option<()> {
    let h = inp.at(0, 6)?;
    if h[..4] != [0, 0, 1, 0] {
        return None;
    }
    let entries = inp.at(6, usize::from(u16_at(&h, 4)?) * 16)?;
    let side = |n: u8| if n == 0 { 256 } else { u32::from(n) };
    let first = entries.as_chunks::<16>().0.first()?;
    let picture = inp.at(u64::from(u32_at(first, 12)?), 26)?;
    if png_header(&picture, p).is_none() {
        if u32_at(&picture, 0)? != 40 {
            return None;
        }
        (p.width, p.height) = (side(first[0]), side(first[1]));
        p.bit_depth = u16_at(&picture, 14)? as u8;
    }
    // What the icon says of the picture counts, as in Everything; it may say nothing.
    if let bits @ 1..=255 = u16_at(first, 6)? {
        p.bit_depth = bits as u8;
    }
    Some(())
}

pub(super) fn tga(inp: &Input, p: &mut Props) -> Option<()> {
    let h = inp.at(0, 18)?;
    // A version 2 file ends with its signature; a version 1 file has none, so the header must look like one.
    let signed = inp.len >= 44 && inp.at(inp.len - 18, 18)?.as_slice() == b"TRUEVISION-XFILE. ";
    let (map_type, image_type, depth) = (h[1], h[2], h[16]);
    let mapped = matches!(image_type, 1 | 9 | 32 | 33);
    let plausible = map_type <= 1
        && matches!(image_type, 1..=3 | 9..=11 | 32 | 33)
        && (map_type == 1) == mapped
        && matches!(depth, 8 | 15 | 16 | 24 | 32)
        && (!mapped || matches!(h[7], 15 | 16 | 24 | 32))
        && h[17] & 0xC0 == 0;
    if !signed && !plausible {
        return None;
    }
    p.width = u32::from(u16_at(&h, 12)?);
    p.height = u32::from(u16_at(&h, 14)?);
    if p.width == 0 || p.height == 0 {
        return None;
    }
    // A mapped image's pixels are indexes; its colors are as deep as the map's entries.
    p.bit_depth = if mapped { h[7] } else { depth };
    Some(())
}

pub(super) fn webp(inp: &Input, p: &mut Props) -> Option<()> {
    let h = inp.at(0, 30)?;
    if &h[..4] != b"RIFF" || &h[8..12] != b"WEBP" {
        return None;
    }
    match &h[12..16] {
        b"VP8 " => {
            if h[23..26] != [0x9D, 0x01, 0x2A] {
                return None;
            }
            p.width = u32::from(u16_at(&h, 26)? & 0x3FFF);
            p.height = u32::from(u16_at(&h, 28)? & 0x3FFF);
            p.bit_depth = 24;
        }
        b"VP8L" => {
            if h[20] != 0x2F {
                return None;
            }
            let bits = u32_at(&h, 21)?;
            p.width = (bits & 0x3FFF) + 1;
            p.height = ((bits >> 14) & 0x3FFF) + 1;
            // Whether the picture uses its transparency, as the extended format says for both kinds.
            p.bit_depth = if bits & 1 << 28 != 0 { 32 } else { 24 };
        }
        b"VP8X" => {
            let le24 = |i: usize| u32::from(h[i]) | u32::from(h[i + 1]) << 8 | u32::from(h[i + 2]) << 16;
            p.width = le24(24) + 1;
            p.height = le24(27) + 1;
            p.bit_depth = if h[20] & 0x10 != 0 { 32 } else { 24 };
            // The extended format may carry an EXIF chunk after the image: its orientation, camera and date.
            if h[20] & 0x08 != 0 {
                let mut pos = 12u64;
                for _ in 0..64 {
                    let Some(head) = inp.at(pos, 8) else { break };
                    let len = u64::from(u32_at(&head, 4)?);
                    if &head[..4] == b"EXIF" {
                        if len <= EXIF_CHUNK
                            && let Some(body) = inp.at(pos + 8, len as usize)
                        {
                            exif_block(body.strip_prefix(b"Exif\0\0").unwrap_or(&body), p);
                        }
                        break;
                    }
                    pos = pos.checked_add(8 + len + (len & 1))?;
                }
            }
        }
        _ => return None,
    }
    Some(())
}

pub(super) fn jpeg(inp: &Input, p: &mut Props) -> Option<()> {
    if inp.at(0, 2)? != [0xFF, 0xD8] {
        return None;
    }
    let mut pos = 2u64;
    let mut found_size = false;
    for _ in 0..64 {
        let m = inp.at(pos, 4)?;
        if m[0] != 0xFF {
            break;
        }
        let marker = m[1];
        if marker == 0xFF {
            pos += 1; // fill byte
            continue;
        }
        if marker == 0xD8 || (0xD0..=0xD7).contains(&marker) || marker == 0x01 {
            pos += 2; // markers with no length
            continue;
        }
        let len = u64::from(be16_at(&m, 2)?);
        if len < 2 {
            break;
        }
        let body = pos + 4;
        match marker {
            0xE0 if len >= 16 => {
                // JFIF holds the pixel density: unit 1 is dots per inch, unit 2 dots per centimetre.
                if let Some(seg) = inp.at(body, (len - 2).min(16) as usize)
                    && seg.starts_with(b"JFIF\0")
                {
                    let (x, y) = (be16_at(&seg, 8)?, be16_at(&seg, 10)?);
                    if p.horizontal_resolution == 0 {
                        match seg[7] {
                            1 => {
                                p.horizontal_resolution = u32::from(x);
                                p.vertical_resolution = u32::from(y);
                            }
                            2 => {
                                p.horizontal_resolution = dpi_from_per_cm(u32::from(x));
                                p.vertical_resolution = dpi_from_per_cm(u32::from(y));
                            }
                            _ => {}
                        }
                    }
                }
            }
            0xE1 if len > 8 && len <= 65535 => {
                if let Some(seg) = inp.at(body, (len - 2) as usize)
                    && seg.starts_with(b"Exif\0\0")
                {
                    exif_block(&seg[6..], p);
                }
            }
            0xC0..=0xCF if !matches!(marker, 0xC4 | 0xC8 | 0xCC) => {
                let s = inp.at(body, 6)?;
                p.height = u32::from(be16_at(&s, 1)?);
                p.width = u32::from(be16_at(&s, 3)?);
                p.bit_depth = s[0].saturating_mul(s[5]);
                found_size = true;
            }
            0xDA => break, // the image data starts
            _ => {}
        }
        pos = body + len - 2;
    }
    found_size.then_some(())
}

/// The TIFF structure inside an EXIF segment: maker, model, date taken.
/// The EXIF and TIFF orientation value as Windows names it.
fn orientation(o: u16) -> Option<Box<str>> {
    let name: &str = match o {
        1 => "Normal",
        2 => "Mirror horizontal",
        3 => "Rotate 180",
        4 => "Mirror vertical",
        5 => "Mirror horizontal and rotate 270 clockwise",
        6 => "Rotate 90 clockwise",
        7 => "Mirror horizontal and rotate 90 clockwise",
        8 => "Rotate 270 clockwise",
        _ => return None,
    };
    Some(name.into())
}

/// The longest EXIF block read from a PNG or WebP chunk.
const EXIF_CHUNK: u64 = 64 << 10;

/// The EXIF block `t` of a JPEG, PNG or WebP file.
fn exif_block(t: &[u8], p: &mut Props) {
    struct Block<'a>(&'a [u8]);
    impl crate::source::ReadAt for Block<'_> {
        fn read_exact_at(&self, buf: &mut [u8], offset: u64) -> std::io::Result<()> {
            self.0.read_exact_at(buf, offset)
        }
    }
    exif(&Input { src: &Block(t), len: t.len() as u64 }, p, false);
}

/// The most of a text that is read: hundreds of entries can name the same one, and a property keeps far less.
const MAX_ASCII: usize = 4096;

/// The text Windows writes for a photo's title, comment, tags or subject: UTF-16 with the low byte first in every file.
fn windows_text(b: &[u8]) -> Option<Box<str>> {
    clean(utf16(b, false).split('\0').next()?)
}

/// EXIF's UserComment: eight bytes that name the encoding, then the text, UTF-16 being in the order of the file (`big`) when
/// it has no mark. JIS is not read.
fn user_comment(b: &[u8], big: bool) -> Option<Box<str>> {
    let (encoding, text) = b.split_at_checked(8)?;
    match encoding {
        b"ASCII\0\0\0" => clean(&String::from_utf8_lossy(text)),
        b"UNICODE\0" => clean(&match text {
            [0xFE, 0xFF, text @ ..] => utf16(text, true),
            [0xFF, 0xFE, text @ ..] => utf16(text, false),
            _ => utf16(text, big),
        }),
        // Not said.
        [0, 0, 0, 0, 0, 0, 0, 0] => std::str::from_utf8(text).ok().and_then(clean),
        _ => None,
    }
}

/// The directories of a TIFF file, or of an EXIF block, which has the same form. `size` takes the picture's size and
/// colors too, which in an EXIF block would be the thumbnail's.
fn exif(t: &Input, p: &mut Props, size: bool) -> Option<()> {
    let start = t.at(0, 8)?;
    let big = match &start[..2] {
        b"MM" => true,
        b"II" => false,
        _ => return None,
    };
    let u16r = |b: &[u8], i: usize| -> Option<u16> {
        let b = b.get(i..i + 2)?.try_into().ok()?;
        Some(if big { u16::from_be_bytes(b) } else { u16::from_le_bytes(b) })
    };
    let u32r = |b: &[u8], i: usize| -> Option<u32> {
        let b = b.get(i..i + 4)?.try_into().ok()?;
        Some(if big { u32::from_be_bytes(b) } else { u32::from_le_bytes(b) })
    };
    if u16r(&start, 2) != Some(42) {
        return None;
    }
    // An entry is its tag, the type, the count, and the value or where it is.
    let place = |entry: &[u8]| u32r(entry, 8).map(u64::from);
    let short = |entry: &[u8]| u16r(entry, 8);
    // A count that is a SHORT in most files and a LONG in some.
    let number = |entry: &[u8]| match u16r(entry, 2) {
        Some(4) => u32r(entry, 8),
        _ => short(entry).map(u32::from),
    };
    let bytes = |entry: &[u8]| -> Option<Vec<u8>> {
        let count = u32r(entry, 4)? as usize;
        if count <= 4 {
            return Some(entry.get(8..8 + count)?.to_vec());
        }
        let at = place(entry)?;
        if at.checked_add(count as u64)? > t.len {
            return None;
        }
        t.at(at, count.min(MAX_ASCII))
    };
    let ascii = |entry: &[u8]| Some(String::from_utf8_lossy(&bytes(entry)?).into_owned());
    let windows = |entry: &[u8]| bytes(entry).and_then(|b| windows_text(&b));
    // A RATIONAL (two 32-bit numbers) always lives outside the entry.
    let rational = |entry: &[u8]| -> Option<(u32, u32)> {
        let b = t.at(place(entry)?, 8)?;
        Some((u32r(&b, 0)?, u32r(&b, 4)?))
    };
    // A RATIONAL as a whole number of `unit`ths.
    let scaled = |entry: &[u8], unit: u64| {
        let (num, den) = rational(entry).filter(|&(_, den)| den != 0).unwrap_or((0, 1));
        (u64::from(num) * unit / u64::from(den)).min(u64::from(u32::MAX)) as u32
    };
    // Three rationals: degrees, minutes, seconds, as millionths of a degree (south and west are the caller's sign).
    let degrees = |entry: &[u8]| -> Option<i64> {
        let b = t.at(place(entry)?, 24)?;
        let part = |k: usize| -> Option<(i64, i64)> {
            let (n, d) = (u32r(&b, k * 8)?, u32r(&b, k * 8 + 4)?);
            (d != 0).then_some((i64::from(n), i64::from(d)))
        };
        let (d, m, s) = (part(0)?, part(1)?, part(2)?);
        Some(d.0 * 1_000_000 / d.1 + m.0 * 1_000_000 / (m.1 * 60) + s.0 * 1_000_000 / (s.1 * 3600))
    };
    // The main directory and the Exif and GPS directories it points to.
    let mut ifds = vec![(u64::from(u32r(&start, 4)?), false)];
    let mut exif_ifd_seen = false;
    let mut gps_ifd_seen = false;
    let (mut south, mut west, mut below) = (false, false, false);
    let (mut x, mut y) = ((0u32, 0u32), (0u32, 0u32));
    let mut resolution_unit = 2u16;
    // A TIFF file that does not say has one bit a pixel.
    let (mut bits, mut samples) = (1u16, 1u32);
    let (mut described, mut title, mut comment, mut remark) = (None, None, None, None);
    for main in [true, false, false] {
        let Some((ifd, gps)) = ifds.pop() else { break };
        let Some(n) = t.at(ifd, 2).and_then(|b| u16r(&b, 0)) else { continue };
        let Some(entries) = t.at_most(ifd + 2, usize::from(n).min(512) * 12) else { continue };
        for entry in entries.chunks(12) {
            let Some(tag) = u16r(entry, 0) else { break };
            if gps {
                match tag {
                    0x0001 => south = ascii(entry).is_some_and(|s| s.starts_with('S')),
                    0x0003 => west = ascii(entry).is_some_and(|s| s.starts_with('W')),
                    0x0005 => below = entry.get(8) == Some(&1),
                    0x0002 => p.latitude = degrees(entry).map_or(0, |v| v as i32),
                    0x0004 => p.longitude = degrees(entry).map_or(0, |v| v as i32),
                    0x0006 => p.altitude = scaled(entry, 100).min(i32::MAX as u32) as i32,
                    _ => {}
                }
                continue;
            }
            match tag {
                0x0100 if main && size => p.width = number(entry).unwrap_or(0),
                0x0101 if main && size => p.height = number(entry).unwrap_or(0),
                // The bits of each sample of a pixel (the first says it for all), and how many samples there are.
                0x0102 if main && size => {
                    let first = match u32r(entry, 4) {
                        Some(0..=2) => short(entry),
                        _ => place(entry).and_then(|at| t.at(at, 2)).and_then(|b| u16r(&b, 0)),
                    };
                    bits = first.unwrap_or(0);
                }
                0x0115 if main && size => samples = number(entry).unwrap_or(0),
                // ImageDescription and UserComment, and the texts of Windows' own.
                0x010E => described = ascii(entry).and_then(|s| clean(&s)),
                0x9286 => remark = bytes(entry).and_then(|b| user_comment(&b, big)),
                0x9C9B => title = windows(entry),
                0x9C9C => comment = windows(entry),
                0x9C9E => p.keywords = windows(entry),
                0x9C9F => p.subject = windows(entry),
                0x8825 if !gps_ifd_seen => {
                    gps_ifd_seen = true;
                    ifds.extend(place(entry).map(|at| (at, true)));
                }
                0x0112 => p.orientation = short(entry).and_then(orientation),
                0x010F => p.camera_maker = ascii(entry).and_then(|s| clean(&s)),
                0x0110 => p.camera_model = ascii(entry).and_then(|s| clean(&s)),
                // XResolution, YResolution and the unit they are in (2 is an inch, 3 a centimetre).
                0x011A => x = rational(entry).unwrap_or(x),
                0x011B => y = rational(entry).unwrap_or(y),
                0x0128 => resolution_unit = short(entry).unwrap_or(2),
                0x8769 if !exif_ifd_seen => {
                    exif_ifd_seen = true;
                    ifds.extend(place(entry).map(|at| (at, false)));
                }
                // DateTimeOriginal; the plain DateTime of the main directory is the fallback, also for a blank one.
                0x9003 => {
                    if let Some(date) = ascii(entry).map(|s| exif_date(&s)).filter(|&date| date != 0) {
                        p.date_taken = date;
                    }
                }
                // ExposureTime (seconds), FNumber, ISOSpeedRatings, FocalLength, LensModel.
                0x829A => p.exposure_us = scaled(entry, 1_000_000),
                0x829D => p.f_stop = scaled(entry, 100),
                0x8827 => p.iso_speed = number(entry).unwrap_or(0),
                0x920A => p.focal_length = scaled(entry, 100),
                0xA434 => p.lens_model = ascii(entry).and_then(|s| clean(&s)),
                // The remaining photo facts the manual names: values, names, and the software that made it.
                0x0131 => p.software = ascii(entry).and_then(|s| clean(&s)),
                0x9000 => {
                    let raw = entry.get(8..12).unwrap_or(&[]);
                    let text = String::from_utf8_lossy(raw).trim_end_matches('\0').trim().to_owned();
                    if !text.is_empty() {
                        p.exif_version = Some(text.into());
                    }
                }
                0x8822 => {
                    if let Some(name) = short(entry).and_then(exposure_program_name) {
                        p.exposure_program = Some(name.into());
                    }
                }
                0x9203 => {
                    if let Some((num, den)) = rational(entry) {
                        p.brightness = thousandths_of_ratio(num, den);
                    }
                }
                0x9204 => {
                    if let Some((num, den)) = rational(entry) {
                        p.exposure_bias = thousandths_of_ratio(num, den);
                    }
                }
                0x9205 => {
                    if let Some((num, den)) = rational(entry) {
                        p.max_aperture = f_number_hundredths(num, den);
                    }
                }
                0x9206 => {
                    if let Some((num, den)) = rational(entry) {
                        p.subject_distance = meters_to_cm(num, den);
                    }
                }
                0x9207 => {
                    if let Some(name) = short(entry).and_then(metering_mode_name) {
                        p.metering_mode = Some(name.into());
                    }
                }
                0x9208 => {
                    if let Some(name) = short(entry).and_then(light_source_name) {
                        p.light_source = Some(name.into());
                    }
                }
                0x9209 => {
                    if let Some(name) = short(entry).and_then(flash_mode_name) {
                        p.flash_mode = Some(name.into());
                    }
                }
                0xA403 => {
                    if let Some(name) = short(entry).and_then(white_balance_name) {
                        p.white_balance = Some(name.into());
                    }
                }
                0xA405 => p.focal_length_35mm = number(entry).unwrap_or(0),
                0xA408 => {
                    if let Some(name) = short(entry).and_then(contrast_name) {
                        p.contrast = Some(name.into());
                    }
                }
                0xA409 => {
                    if let Some(name) = short(entry).and_then(saturation_name) {
                        p.saturation = Some(name.into());
                    }
                }
                0x0132 if p.date_taken == 0 => p.date_taken = ascii(entry).map_or(0, |s| exif_date(&s)),
                _ => {}
            }
        }
    }
    if size {
        p.bit_depth = u8::try_from(u32::from(bits).saturating_mul(samples)).unwrap_or(0);
    }
    // Windows writes both; its title comes first in Everything.
    p.title = title.or(described).or(p.title.take());
    p.comment = comment.or(remark).or(p.comment.take());
    // Directions: south and west are negative, below sea level is negative.
    if south {
        p.latitude = -p.latitude;
    }
    if west {
        p.longitude = -p.longitude;
    }
    if below {
        p.altitude = -p.altitude;
    }
    let x_dpi = dpi_from_ratio(x.0, x.1, resolution_unit);
    if x_dpi != 0 {
        p.horizontal_resolution = x_dpi;
    }
    let y_dpi = dpi_from_ratio(y.0, y.1, resolution_unit);
    if y_dpi != 0 {
        p.vertical_resolution = y_dpi;
    }
    Some(())
}

/// `2019:03:02 10:15:00`.
fn exif_date(s: &str) -> i64 {
    let n: Vec<i64> =
        s.trim_end_matches('\0').split([':', ' ']).filter_map(|x| x.trim().parse().ok()).take(6).collect();
    match n[..] {
        [y, mo, d, h, mi, sec, ..] => filetime_of(y, mo, d, h, mi, sec),
        _ => 0,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn read_with(bytes: &[u8], reader: fn(&Input, &mut Props) -> Option<()>) -> Option<Props> {
        struct Mem<'a>(&'a [u8]);
        impl crate::source::ReadAt for Mem<'_> {
            fn read_exact_at(&self, buf: &mut [u8], offset: u64) -> std::io::Result<()> {
                self.0.read_exact_at(buf, offset)
            }
        }
        let mem = Mem(bytes);
        let inp = Input { src: &mem, len: bytes.len() as u64 };
        let mut p = Props::default();
        reader(&inp, &mut p).map(|()| p)
    }

    fn tga_of(bytes: &[u8]) -> Option<Props> {
        read_with(bytes, tga)
    }

    /// A little-endian TIFF block whose one directory holds `entries` (tag, short value).
    fn tiff_block(entries: &[(u16, u16)]) -> Vec<u8> {
        let mut t = b"II*\0\x08\0\0\0".to_vec();
        t.extend_from_slice(&(entries.len() as u16).to_le_bytes());
        for &(tag, value) in entries {
            t.extend_from_slice(&tag.to_le_bytes());
            t.extend_from_slice(&[3, 0, 1, 0, 0, 0]);
            t.extend_from_slice(&value.to_le_bytes());
            t.extend_from_slice(&[0, 0]);
        }
        t.extend_from_slice(&[0; 4]);
        t
    }

    #[test]
    fn orientation_of_tiff_png_and_webp() {
        let p = read_with(&tiff_block(&[(256, 4), (257, 3), (274, 6)]), tiff).unwrap();
        assert_eq!((p.width, p.height, p.orientation.as_deref()), (4, 3, Some("Rotate 90 clockwise")));

        let chunk = |kind: &[u8], body: &[u8]| {
            let mut c = (body.len() as u32).to_be_bytes().to_vec();
            c.extend_from_slice(kind);
            c.extend_from_slice(body);
            c.extend_from_slice(&[0; 4]);
            c
        };
        let mut png_file = b"\x89PNG\r\n\x1a\n".to_vec();
        png_file.extend(chunk(b"IHDR", &[0, 0, 0, 5, 0, 0, 0, 7, 8, 2, 0, 0, 0]));
        png_file.extend(chunk(b"eXIf", &tiff_block(&[(0x0112, 3)])));
        png_file.extend(chunk(b"IDAT", &[]));
        let p = read_with(&png_file, png).unwrap();
        assert_eq!((p.width, p.height, p.orientation.as_deref()), (5, 7, Some("Rotate 180")));

        let exif_body = [&b"Exif\0\0"[..], &tiff_block(&[(0x0112, 8)])].concat();
        let mut body = b"WEBPVP8X\x0a\0\0\0\x08\0\0\0\x09\0\0\x04\0\0".to_vec();
        body.extend_from_slice(b"EXIF");
        body.extend_from_slice(&(exif_body.len() as u32).to_le_bytes());
        body.extend_from_slice(&exif_body);
        let mut webp_file = b"RIFF".to_vec();
        webp_file.extend_from_slice(&(body.len() as u32).to_le_bytes());
        webp_file.extend_from_slice(&body);
        let p = read_with(&webp_file, webp).unwrap();
        assert_eq!((p.width, p.height, p.orientation.as_deref()), (10, 5, Some("Rotate 270 clockwise")));
        for file in [&png_file, &webp_file] {
            for n in 0..file.len() {
                let _ = read_with(&file[..n], png);
                let _ = read_with(&file[..n], webp);
            }
        }
    }

    fn header(map_type: u8, image_type: u8, map_depth: u8, width: u16, height: u16, depth: u8) -> Vec<u8> {
        let mut h = vec![0, map_type, image_type, 0, 0, 0, 0, map_depth, 0, 0, 0, 0];
        h.extend_from_slice(&width.to_le_bytes());
        h.extend_from_slice(&height.to_le_bytes());
        h.extend_from_slice(&[depth, 0x20]);
        h
    }

    #[test]
    fn tga_dimensions_and_depth() {
        // Version 1, true color, run-length coded.
        let p = tga_of(&header(0, 10, 0, 640, 480, 32)).unwrap();
        assert_eq!((p.width, p.height, p.bit_depth), (640, 480, 32));
        // Color mapped: the colors are the map's 24 bits, not the 8-bit index.
        let p = tga_of(&header(1, 1, 24, 16, 9, 8)).unwrap();
        assert_eq!((p.width, p.height, p.bit_depth), (16, 9, 24));
        // Version 2: the footer vouches for it.
        let mut v2 = header(0, 2, 0, 3, 2, 24);
        v2.extend_from_slice(&[0; 24]);
        v2.extend_from_slice(&[0; 8]);
        v2.extend_from_slice(b"TRUEVISION-XFILE. ");
        assert_eq!(tga_of(&v2).unwrap().width, 3);
        // Not TGA: a bad image type or depth, a map without a mapped type, no size, too short.
        assert!(tga_of(&header(0, 4, 0, 640, 480, 32)).is_none());
        assert!(tga_of(&header(0, 2, 0, 640, 480, 12)).is_none());
        assert!(tga_of(&header(1, 2, 24, 640, 480, 24)).is_none());
        assert!(tga_of(&header(0, 2, 0, 0, 480, 24)).is_none());
        assert!(tga_of(b"PK not an image at all").is_none());
        assert!(tga_of(&header(0, 2, 0, 640, 480, 24)[..17]).is_none());
    }

    /// Hundreds of entries can name the same text of an EXIF block: little of it is read.
    #[test]
    fn long_exif_text_is_cut() {
        let of = |start: usize| {
            let text = [vec![b' '; start], b"far".to_vec()].concat();
            let mut t = b"II*\0\x08\0\0\0\x01\0\x0F\x01\x02\0".to_vec();
            t.extend_from_slice(&(text.len() as u32).to_le_bytes());
            t.extend_from_slice(&26u32.to_le_bytes());
            t.extend_from_slice(&[0; 4]);
            t.extend_from_slice(&text);
            let mut p = Props::default();
            exif_block(&t, &mut p);
            p.camera_maker
        };
        assert_eq!((of(1000).as_deref(), of(MAX_ASCII)), (Some("far"), None));
    }

    #[test]
    fn a_bmp_file_gives_its_resolution() {
        let mut file = b"BM".to_vec();
        file.resize(54, 0);
        for (at, value) in [(14, 40u32), (18, 5), (22, 7), (28, 24), (38, 3780), (42, 11_811)] {
            file[at..at + 4].copy_from_slice(&value.to_le_bytes());
        }
        let of = |bytes: &[u8]| {
            let p = read_with(bytes, bmp).unwrap();
            (p.width, p.height, p.bit_depth, p.horizontal_resolution, p.vertical_resolution)
        };
        assert_eq!(of(&file), (5, 7, 24, 96, 300));
        assert_eq!(of(&file[..40]), (5, 7, 24, 0, 0));
    }

    /// A TIFF file is read as a photo is, its directory after the picture and with numbers in either order and size.
    #[test]
    fn a_tiff_file_gives_its_camera_and_date() {
        for big in [false, true] {
            let w16 = |n: u16| if big { n.to_be_bytes() } else { n.to_le_bytes() };
            let w32 = |n: u32| if big { n.to_be_bytes() } else { n.to_le_bytes() };
            let short = |n: u16| [w16(n), [0; 2]].concat();
            let long = |n: u32| w32(n).to_vec();
            let directory = |entries: &[(u16, u16, u32, Vec<u8>)]| {
                let mut out = w16(entries.len() as u16).to_vec();
                for (tag, kind, count, value) in entries {
                    out.extend([&w16(*tag)[..], &w16(*kind), &w32(*count), value].concat());
                }
                out.extend([0; 4]);
                out
            };
            let mut file = [if big { &b"MM"[..] } else { b"II" }, &w16(42), &w32(200_000)].concat();
            file.extend(b"2020:01:02 03:04:05\0Canon\0    :  :     :  :  \0");
            file.extend([w32(300), w32(1), w32(1), w32(125)].concat()); // at 54
            file.resize(150_000, 0);
            let photo = [
                (0x829A, 5, 1, long(62)),
                (0x8827, 4, 1, long(409_600)),
                (0x9003, 2, 20, long(34)), // a blank date
            ];
            file.extend(directory(&photo));
            file.resize(200_000, 0);
            let of = |unit: u16| {
                let main = [
                    (0x0100, 3, 1, short(640)),
                    (0x0101, 4, 1, long(480)),
                    (0x010F, 2, 6, long(28)),
                    (0x011A, 5, 1, long(54)),
                    (0x0128, 3, 1, short(unit)),
                    (0x0132, 2, 20, long(8)),
                    (0x8769, 4, 1, long(150_000)),
                ];
                read_with(&[&file[..], &directory(&main)].concat(), tiff).unwrap()
            };
            let p = of(2);
            assert_eq!((p.width, p.height, p.camera_maker.as_deref()), (640, 480, Some("Canon")));
            assert_eq!((p.exposure_us, p.iso_speed, p.horizontal_resolution), (8000, 409_600, 300));
            assert_eq!(p.date_taken, filetime_of(2020, 1, 2, 3, 4, 5));
            assert_eq!((of(3).horizontal_resolution, of(1).horizontal_resolution), (762, 0));
        }
    }

    /// A TIFF file of 4 by 3 pixels with these entries (tag, type, count, value), whose texts are in the EXIF directory too.
    fn texts(big: bool, entries: &[(u16, u16, u32, Vec<u8>)]) -> Vec<u8> {
        let w16 = |n: u16| if big { n.to_be_bytes() } else { n.to_le_bytes() };
        let w32 = |n: u32| if big { n.to_be_bytes() } else { n.to_le_bytes() };
        let mut out = [if big { &b"MM"[..] } else { b"II" }, &w16(42), &w32(8)].concat();
        out.extend(w16(entries.len() as u16 + 2));
        let mut data = 10 + (entries.len() + 2) * 12;
        let mut after: Vec<u8> = Vec::new();
        for (tag, n) in [(0x0100, 4), (0x0101, 3)] {
            out.extend([&w16(tag)[..], &w16(4), &w32(1), &w32(n)].concat());
        }
        for (tag, kind, count, value) in entries {
            out.extend([&w16(*tag)[..], &w16(*kind), &w32(*count)].concat());
            if value.len() <= 4 {
                out.extend(value);
                out.resize(out.len() + 4 - value.len(), 0);
            } else {
                out.extend(w32(data as u32));
                data += value.len();
                after.extend(value);
            }
        }
        out.extend(after);
        out
    }

    /// The description and comment of a camera, and the title, comment, tags and subject Windows writes.
    #[test]
    fn the_texts_of_a_photo() {
        let wide = |text: &str| -> Vec<u8> { text.encode_utf16().flat_map(u16::to_le_bytes).collect() };
        let text = |tag: u16, value: Vec<u8>| (tag, 1, value.len() as u32, value);
        let of =
            |big: bool, entries: &[(u16, u16, u32, Vec<u8>)]| read_with(&texts(big, entries), tiff).unwrap();
        for big in [false, true] {
            let windows = [
                text(0x9C9B, wide("T\u{ef}tle\0")),
                text(0x9C9C, wide("Remark\0\u{1234}")),
                text(0x9C9E, wide("one;two\0")),
                text(0x9C9F, wide("S\0")),
            ];
            let p = of(big, &windows);
            assert_eq!((p.title.as_deref(), p.comment.as_deref()), (Some("T\u{ef}tle"), Some("Remark")));
            assert_eq!((p.keywords.as_deref(), p.subject.as_deref()), (Some("one;two"), Some("S")));
            // The title Windows writes comes before the camera's description, as in Everything.
            let with = |description: &[u8]| {
                of(big, &[&[text(0x010E, description.to_vec())], &windows[..]].concat()).title
            };
            assert_eq!(with(b"Described\0").as_deref(), Some("T\u{ef}tle"));
            assert_eq!(with(b"T\xEFtle\0").as_deref(), Some("T\u{ef}tle"));
            assert_eq!(with(b"        \0").as_deref(), Some("T\u{ef}tle"));
            assert_eq!(of(big, &[text(0x010E, b"Only".to_vec())]).title.as_deref(), Some("Only"));
            // The comment in each of its encodings.
            let comment =
                |code: &[u8], value: &[u8]| of(big, &[text(0x9286, [code, value].concat())]).comment;
            let units: Vec<u8> = "\u{dc}b"
                .encode_utf16()
                .flat_map(|u| if big { u.to_be_bytes() } else { u.to_le_bytes() })
                .collect();
            assert_eq!(comment(b"ASCII\0\0\0", b"plain  ").as_deref(), Some("plain"));
            assert_eq!(comment(b"UNICODE\0", &units).as_deref(), Some("\u{dc}b"));
            assert_eq!(comment(b"UNICODE\0", &[0xFE, 0xFF, 0, b'x']).as_deref(), Some("x"));
            assert_eq!(comment(b"UNICODE\0", &[0xFF, 0xFE, b'x', 0]).as_deref(), Some("x"));
            assert_eq!(comment(&[0; 8], "\u{e9}".as_bytes()).as_deref(), Some("\u{e9}"));
            assert_eq!((comment(&[0; 8], b"\xE9"), comment(b"JIS\0\0\0\0\0", b"x")), (None, None));
            assert_eq!((comment(b"ASCII", b""), comment(b"ASCII\0\0\0", b"    ")), (None, None));
            let file = texts(big, &windows);
            for n in 0..file.len() {
                let _ = read_with(&file[..n], tiff);
                let mut flipped = file.clone();
                flipped[n] ^= 0xFF;
                let _ = read_with(&flipped, tiff);
            }
        }
    }

    #[test]
    fn colors_of_tiff_and_webp() {
        let of = |big: bool, bits: &[u16], samples: Option<u16>| {
            let w16 = |n: &u16| if big { n.to_be_bytes() } else { n.to_le_bytes() };
            let mut entries = vec![(0x0102, 3, bits.len() as u32, bits.iter().flat_map(w16).collect())];
            entries.extend(samples.map(|n| (0x0115, 3, 1, w16(&n).to_vec())));
            read_with(&texts(big, &entries), tiff).unwrap().bit_depth
        };
        for big in [false, true] {
            assert_eq!(
                (of(big, &[8], None), of(big, &[16], Some(1)), of(big, &[8, 8], Some(2))),
                (8, 16, 16)
            );
            assert_eq!((of(big, &[8, 8, 8], Some(3)), of(big, &[16; 4], Some(4))), (24, 64));
            // More than is kept, or than there is.
            assert_eq!((of(big, &[64; 4], Some(4)), of(big, &[u16::MAX], Some(u16::MAX))), (0, 0));
        }
        assert_eq!(read_with(&texts(false, &[]), tiff).unwrap().bit_depth, 1);
        let far = texts(false, &[(0x0102, 3, 3, vec![0xFF; 4])]);
        assert_eq!(read_with(&far, tiff).unwrap().bit_depth, 0);

        let webp_of = |kind: &[u8], body: [u8; 10]| {
            let file = [b"RIFF\x16\0\0\0WEBP", kind, &[10, 0, 0, 0], &body].concat();
            let p = read_with(&file, webp).unwrap();
            (p.width, p.height, p.bit_depth)
        };
        assert_eq!(webp_of(b"VP8 ", [0, 0, 0, 0x9D, 1, 0x2A, 5, 0, 7, 0]), (5, 7, 24));
        assert_eq!(webp_of(b"VP8L", [0x2F, 4, 0x80, 1, 0, 0, 0, 0, 0, 0]), (5, 7, 24));
        assert_eq!(webp_of(b"VP8L", [0x2F, 4, 0x80, 1, 0x10, 0, 0, 0, 0, 0]), (5, 7, 32));
        assert_eq!(webp_of(b"VP8X", [0, 0, 0, 0, 4, 0, 0, 6, 0, 0]), (5, 7, 24));
        assert_eq!(webp_of(b"VP8X", [0x10, 0, 0, 0, 4, 0, 0, 6, 0, 0]), (5, 7, 32));
    }

    #[test]
    fn an_icon_is_as_large_as_its_first_picture() {
        let entry = |side: u8, at: u32| {
            [&[side, side, 0, 0, 1, 0, 32, 0][..], &40u32.to_le_bytes(), &at.to_le_bytes()].concat()
        };
        let mut bitmap = [40u32, 48, 96].map(u32::to_le_bytes).concat();
        bitmap.extend([1, 0, 24, 0]);
        bitmap.resize(40, 0);
        let mut picture = b"\x89PNG\r\n\x1a\n\0\0\0\x0dIHDR\0\0\x02\0\0\0\x01\0\x08\x06".to_vec();
        picture.resize(40, 0);
        let icon = |entries: &[Vec<u8>]| {
            [&[0, 0, 1, 0, entries.len() as u8, 0][..], &entries.concat(), &bitmap, &picture].concat()
        };
        let size = |file: &[u8]| read_with(file, ico).map(|p| (p.width, p.height, p.bit_depth));
        // A side of 0 is 256 or more, which the PNG says.
        let both = icon(&[entry(0, 78), entry(16, 38)]);
        assert_eq!(size(&both), Some((512, 256, 32)));
        assert_eq!(size(&icon(&[entry(48, 38), entry(16, 78)])), Some((48, 48, 32)));
        // Pictures that are not there, no pictures, and a pointer.
        assert_eq!(size(&icon(&[entry(48, 5000)])), None);
        assert_eq!(size(&icon(&[entry(48, 40)])), None);
        assert_eq!(
            (size(&icon(&[])), size(&[0, 0, 1, 0, 255, 255]), size(&[0, 0, 2, 0, 1, 0])),
            (None, None, None)
        );
        for n in 0..both.len() {
            let _ = size(&both[..n]);
            let mut flipped = both.clone();
            flipped[n] ^= 0xFF;
            let _ = size(&flipped);
        }
    }
}
