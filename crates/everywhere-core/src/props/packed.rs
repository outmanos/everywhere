//! One file's properties as the store keeps them: only what the file has, in one piece of memory. A `Props` takes a
//! kilobyte whatever it holds, and a file rarely has more than fifteen of its ninety fields.
//!
//! `fields` holds the texts, then the numbers, each in the order of its tag: a text is `tag | length | bytes`, a number
//! `tag | magnitude`, with lengths and magnitudes in groups of seven bits, lowest first, the high bit saying that another
//! follows. This form is only ever in memory; the saved file and the wire keep the layout of `Props::encode`.

use super::{ALL_TEXT, PropText, Props};

/// The tags of numbers; those of texts are below.
const NUMBERS: u8 = 64;
/// Set in the tag of a number below zero.
const NEGATIVE: u8 = 128;

#[derive(Debug, Clone, Default)]
pub(super) struct Packed {
    pub size: u64,
    pub mtime: i64,
    fields: Box<[u8]>,
}

/// The number fields: their tags after `NUMBERS`, which must go up from line to line.
macro_rules! numbers {
    ($($tag:literal $field:ident)*) => {
        fn put_numbers(p: &Props, out: &mut Vec<u8>) {
            $(if p.$field != 0 {
                put_number(out, NUMBERS + $tag, i128::from(p.$field));
            })*
        }

        fn set_number(p: &mut Props, tag: u8, value: i128) {
            match tag - NUMBERS {
                // What was put came from a field of this type, so it fits.
                $($tag => p.$field = value.try_into().unwrap_or_default(),)*
                _ => {}
            }
        }

        /// The tag of each number field.
        #[allow(non_upper_case_globals)]
        pub(super) mod tag {
            $(pub const $field: u8 = super::NUMBERS + $tag;)*
        }
    };
}

numbers! {
    0 track
    1 year
    2 length_ms
    3 audio_bitrate
    4 sample_rate
    5 channels
    6 bits_per_sample
    7 width
    8 height
    9 bit_depth
    10 date_taken
    11 iso_speed
    12 f_stop
    13 focal_length
    14 exposure_us
    15 frame_rate
    16 frame_count
    17 video_tracks
    18 audio_tracks
    19 page_count
    20 slide_count
    21 word_count
    22 line_count
    23 latitude
    24 longitude
    25 altitude
    26 video_bitrate
    27 horizontal_resolution
    28 vertical_resolution
    29 focal_length_35mm
    30 max_aperture
    31 subject_distance
    32 beats_per_minute
    33 brightness
    34 exposure_bias
    35 date_encoded
    36 date_released
    37 total_editing_time_ms
    38 signature_time
    39 date_content_created
    40 date_printed
    41 date_saved
    42 date_sent
    43 date_received
    44 subtitle_tracks
    45 rating
}

fn put_varint(out: &mut Vec<u8>, mut n: u64) {
    while n >= 0x80 {
        out.push(n as u8 | 0x80);
        n >>= 7;
    }
    out.push(n as u8);
}

fn put_number(out: &mut Vec<u8>, tag: u8, value: i128) {
    out.push(if value < 0 { tag | NEGATIVE } else { tag });
    put_varint(out, value.unsigned_abs() as u64); // no field has more than 64 bits
}

/// The value at the start of `rest`, which is moved past it. Only ever reads what `put_varint` wrote.
fn varint(rest: &mut &[u8]) -> u64 {
    let (mut n, mut shift) = (0u64, 0);
    while let Some((&b, after)) = rest.split_first() {
        *rest = after;
        n |= u64::from(b & 0x7f) << shift;
        shift += 7;
        if b & 0x80 == 0 || shift > 63 {
            break;
        }
    }
    n
}

fn text<'a>(rest: &mut &'a [u8]) -> &'a [u8] {
    let len = varint(rest) as usize;
    let (text, after) = rest.split_at(len.min(rest.len()));
    *rest = after;
    text
}

impl Packed {
    /// `subtitle` and `compilation` are left out, as in the saved file: a search reads them from the files.
    pub fn new(p: &Props) -> Packed {
        let mut fields = Vec::new();
        for which in ALL_TEXT {
            if let Some(text) = which.get(p) {
                fields.push(which as u8);
                put_varint(&mut fields, text.len() as u64);
                fields.extend_from_slice(text.as_bytes());
            }
        }
        put_numbers(p, &mut fields);
        Packed { size: p.size, mtime: p.mtime, fields: fields.into_boxed_slice() }
    }

    pub fn is_empty(&self) -> bool {
        self.fields.is_empty()
    }

    pub fn heap_bytes(&self) -> usize {
        self.fields.len()
    }

    pub fn unpack(&self) -> Props {
        let mut p = Props { size: self.size, mtime: self.mtime, ..Props::default() };
        let mut rest = &self.fields[..];
        while let Some((&tag, after)) = rest.split_first() {
            rest = after;
            if tag < NUMBERS {
                let text = text(&mut rest);
                if let Some(which) = ALL_TEXT.into_iter().find(|&which| which as u8 == tag) {
                    *which.slot(&mut p) = Some(String::from_utf8_lossy(text).into());
                }
            } else {
                let n = i128::from(varint(&mut rest));
                set_number(&mut p, tag & !NEGATIVE, if tag & NEGATIVE != 0 { -n } else { n });
            }
        }
        p
    }

    pub fn text(&self, which: PropText) -> Option<&str> {
        let mut rest = &self.fields[..];
        while let Some((&tag, after)) = rest.split_first() {
            if tag > which as u8 {
                break;
            }
            rest = after;
            let text = text(&mut rest);
            if tag == which as u8 {
                return std::str::from_utf8(text).ok();
            }
        }
        None
    }

    pub fn number(&self, which: u8) -> i128 {
        let mut rest = &self.fields[..];
        while let Some((&tag, after)) = rest.split_first() {
            rest = after;
            if tag < NUMBERS {
                text(&mut rest);
                continue;
            }
            let plain = tag & !NEGATIVE;
            if plain > which {
                break;
            }
            let n = i128::from(varint(&mut rest));
            if plain == which {
                return if tag & NEGATIVE != 0 { -n } else { n };
            }
        }
        0
    }
}

/// One file's properties, to read: a record of its own, or one the store keeps packed.
#[derive(Debug, Clone, Copy)]
pub enum PropsRef<'a> {
    Whole(&'a Props),
    #[doc(hidden)]
    Packed(PackedRef<'a>),
}

/// A record of the store.
#[derive(Debug, Clone, Copy)]
pub struct PackedRef<'a>(pub(super) &'a Packed);

impl<'a> From<&'a Props> for PropsRef<'a> {
    fn from(p: &'a Props) -> Self {
        PropsRef::Whole(p)
    }
}

macro_rules! read {
    ($self:ident.$field:ident) => {
        match $self {
            PropsRef::Whole(p) => i128::from(p.$field),
            PropsRef::Packed(p) => p.0.number($crate::props::packed::tag::$field),
        }
    };
}
pub(super) use read;

impl<'a> PropsRef<'a> {
    /// The size and write time of the file when it was read.
    pub fn stamp(self) -> (u64, i64) {
        match self {
            PropsRef::Whole(p) => (p.size, p.mtime),
            PropsRef::Packed(p) => (p.0.size, p.0.mtime),
        }
    }

    pub fn to_props(self) -> Props {
        match self {
            PropsRef::Whole(p) => p.clone(),
            PropsRef::Packed(p) => p.0.unpack(),
        }
    }

    /// Whether nothing was found (a record may only mark a file as looked at).
    pub fn is_empty(self) -> bool {
        match self {
            PropsRef::Whole(p) => p.is_empty(),
            PropsRef::Packed(p) => p.0.is_empty(),
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::props::{ALL_NUM, PropDate};

    /// Every field that is kept, each with a value of its own.
    fn full(sign: i64) -> Props {
        let mut p = Props { size: 1 << 40, mtime: -5, ..Props::default() };
        for (n, which) in ALL_TEXT.into_iter().enumerate() {
            *which.slot(&mut p) = Some(format!("text {n} \u{e9}").repeat(n + 1).into());
        }
        for n in 0..46u8 {
            let fits = i128::from(n) + 1;
            set_number(&mut p, NUMBERS + n, fits);
        }
        (p.latitude, p.brightness, p.date_taken) = (i32::MIN, -7, sign);
        (p.length_ms, p.width) = (u64::MAX, u32::MAX);
        p
    }

    #[test]
    fn a_packed_record_says_what_the_whole_one_does() {
        let some = Props { title: Some("".into()), track: 3, height: 9, width: 16, ..Props::default() };
        for p in [Props::default(), some, full(i64::MIN), full(i64::MAX)] {
            let packed = Packed::new(&p);
            assert_eq!(packed.unpack(), p);
            assert_eq!(packed.is_empty(), p.is_empty());
            let (packed, whole) = (PropsRef::Packed(PackedRef(&packed)), PropsRef::Whole(&p));
            assert_eq!(packed.stamp(), whole.stamp());
            for which in ALL_TEXT {
                assert_eq!(which.get(packed), which.get(whole), "{which:?}");
            }
            for which in ALL_NUM {
                assert_eq!(which.get(packed), which.get(whole), "{which:?}");
            }
            for which in PropDate::ALL {
                assert_eq!(which.of(packed), which.of(whole), "{which:?}");
            }
        }
    }

    /// A field added to `Props` but not to the list above would be lost in the store: `full` sets every field through that
    /// list, so it would show here as empty.
    #[test]
    fn every_field_but_those_read_on_demand_is_packed() {
        let shown = format!("{:?}", full(1));
        let empty: Vec<&str> =
            shown.split(", ").filter(|f| f.contains(": None") || f.contains(": 0")).collect();
        assert_eq!(empty, ["subtitle: None"]);
    }
}
