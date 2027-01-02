//! Ordering a set of results.
//!
//! Names compare in folded form, so `apple` sorts next to `Apple`. For the name,
//! path and extension orders, folders come first, as in Everything with files and
//! folders not mixed. Ties fall back to the name and then the entry's position, so
//! the order is the same every time.

use std::cmp::Ordering;
use std::collections::{HashMap, HashSet};
use std::io;
use std::path::Path;
use std::sync::OnceLock;

use rayon::prelude::*;
use unicode_normalization::UnicodeNormalization;

use crate::fold::{fold, fold_into};
use crate::props::{Field, PropNum, PropText, PropsRef};
use crate::sortindex::stamp;
use crate::{Index, NO_PARENT, omit};

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum SortKey {
    Name,
    /// By the folder an entry is in, then by name.
    Path,
    Size,
    Modified,
    Extension,
    Created,
    Accessed,
    Changed,
    Attributes,
    /// Properties read from file contents; entries without one sort first.
    Title,
    Artist,
    Album,
    Genre,
    Track,
    Year,
    Length,
    AudioBitrate,
    Width,
    Height,
    /// When the index last added or changed the entry.
    RecentlyChanged,
    /// Looked up in the file system when a search runs, by the service: `sort_hits_by_value` does the work.
    /// `sort_hits_sized` alone orders these by name.
    SizeOnDisk,
    FileId,
    HardLinkCount,
    /// How often and when last the caller opened the entry from the program (the service has the history).
    RunCount,
    DateRun,
    /// A different order each time a search is made (the results keep it while they are paged through).
    Random,
    AlbumArtist,
    Comment,
    CameraMaker,
    CameraModel,
    AudioFormat,
    SampleRate,
    Channels,
    BitsPerSample,
    BitDepth,
    DateTaken,
    IsoSpeed,
    FStop,
    FocalLength,
    ExposureTime,
    LensModel,
    Latitude,
    Longitude,
    Altitude,
    VideoFormat,
    FrameRate,
    FrameCount,
    VideoTrackCount,
    AudioTrackCount,
    Authors,
    LastAuthor,
    Company,
    PageCount,
    SlideCount,
    WordCount,
    LineCount,
    Orientation,
    Subject,
    Keywords,
    Category,
    VideoBitrate,
    ParentFileId,
    /// More text tags read from file contents, appended so the wire codes stay as they were.
    Composer,
    Conductor,
    Copyright,
    Description,
    EncodedBy,
    Publisher,
    /// The other properties the reader keeps, appended likewise (codes 68 on; `EXTRA` says what each sorts by).
    TotalBitrate,
    AspectRatio,
    HorizontalResolution,
    VerticalResolution,
    FocalLength35mm,
    Brightness,
    ExposureBias,
    MaxAperture,
    SubjectDistance,
    BeatsPerMinute,
    TotalEditingTime,
    Contrast,
    Saturation,
    ExposureProgram,
    FlashMode,
    LightSource,
    MeteringMode,
    WhiteBalance,
    ExifVersion,
    Software,
    InitialKey,
    Mood,
    Period,
    ParentalRating,
    PartOfSet,
    Director,
    Writer,
    Producer,
    ContentStatus,
    DocumentContentType,
    ProductName,
    ProductVersion,
    FileVersion,
    Trademarks,
    SignatureName,
    From,
    To,
    SubtitleTrackCount,
    Rating,
    /// The characters of the name.
    NameLength,
}

impl SortKey {
    /// The code used on the wire.
    pub fn code(self) -> u8 {
        self as u8
    }

    pub fn from_code(code: u8) -> Option<SortKey> {
        [
            SortKey::Name,
            SortKey::Path,
            SortKey::Size,
            SortKey::Modified,
            SortKey::Extension,
            SortKey::Created,
            SortKey::Accessed,
            SortKey::Changed,
            SortKey::Attributes,
            SortKey::Title,
            SortKey::Artist,
            SortKey::Album,
            SortKey::Genre,
            SortKey::Track,
            SortKey::Year,
            SortKey::Length,
            SortKey::AudioBitrate,
            SortKey::Width,
            SortKey::Height,
            SortKey::RecentlyChanged,
            SortKey::SizeOnDisk,
            SortKey::FileId,
            SortKey::HardLinkCount,
            SortKey::RunCount,
            SortKey::DateRun,
            SortKey::Random,
            SortKey::AlbumArtist,
            SortKey::Comment,
            SortKey::CameraMaker,
            SortKey::CameraModel,
            SortKey::AudioFormat,
            SortKey::SampleRate,
            SortKey::Channels,
            SortKey::BitsPerSample,
            SortKey::BitDepth,
            SortKey::DateTaken,
            SortKey::IsoSpeed,
            SortKey::FStop,
            SortKey::FocalLength,
            SortKey::ExposureTime,
            SortKey::LensModel,
            SortKey::Latitude,
            SortKey::Longitude,
            SortKey::Altitude,
            SortKey::VideoFormat,
            SortKey::FrameRate,
            SortKey::FrameCount,
            SortKey::VideoTrackCount,
            SortKey::AudioTrackCount,
            SortKey::Authors,
            SortKey::LastAuthor,
            SortKey::Company,
            SortKey::PageCount,
            SortKey::SlideCount,
            SortKey::WordCount,
            SortKey::LineCount,
            SortKey::Orientation,
            SortKey::Subject,
            SortKey::Keywords,
            SortKey::Category,
            SortKey::VideoBitrate,
            SortKey::ParentFileId,
            SortKey::Composer,
            SortKey::Conductor,
            SortKey::Copyright,
            SortKey::Description,
            SortKey::EncodedBy,
            SortKey::Publisher,
            SortKey::TotalBitrate,
            SortKey::AspectRatio,
            SortKey::HorizontalResolution,
            SortKey::VerticalResolution,
            SortKey::FocalLength35mm,
            SortKey::Brightness,
            SortKey::ExposureBias,
            SortKey::MaxAperture,
            SortKey::SubjectDistance,
            SortKey::BeatsPerMinute,
            SortKey::TotalEditingTime,
            SortKey::Contrast,
            SortKey::Saturation,
            SortKey::ExposureProgram,
            SortKey::FlashMode,
            SortKey::LightSource,
            SortKey::MeteringMode,
            SortKey::WhiteBalance,
            SortKey::ExifVersion,
            SortKey::Software,
            SortKey::InitialKey,
            SortKey::Mood,
            SortKey::Period,
            SortKey::ParentalRating,
            SortKey::PartOfSet,
            SortKey::Director,
            SortKey::Writer,
            SortKey::Producer,
            SortKey::ContentStatus,
            SortKey::DocumentContentType,
            SortKey::ProductName,
            SortKey::ProductVersion,
            SortKey::FileVersion,
            SortKey::Trademarks,
            SortKey::SignatureName,
            SortKey::From,
            SortKey::To,
            SortKey::SubtitleTrackCount,
            SortKey::Rating,
            SortKey::NameLength,
        ]
        .get(usize::from(code))
        .copied()
    }

    /// Whether the index alone orders by this key (not the ones that read file contents).
    pub(crate) fn is_plain(self) -> bool {
        !matches!(
            self,
            SortKey::Title
                | SortKey::Artist
                | SortKey::Album
                | SortKey::Genre
                | SortKey::Track
                | SortKey::Year
                | SortKey::Length
                | SortKey::AudioBitrate
                | SortKey::Width
                | SortKey::Height
                | SortKey::SizeOnDisk
                | SortKey::FileId
                | SortKey::ParentFileId
                | SortKey::HardLinkCount
                | SortKey::RunCount
                | SortKey::DateRun
                | SortKey::AlbumArtist
                | SortKey::Comment
                | SortKey::CameraMaker
                | SortKey::CameraModel
                | SortKey::AudioFormat
                | SortKey::SampleRate
                | SortKey::Channels
                | SortKey::BitsPerSample
                | SortKey::BitDepth
                | SortKey::DateTaken
                | SortKey::IsoSpeed
                | SortKey::FStop
                | SortKey::FocalLength
                | SortKey::ExposureTime
                | SortKey::LensModel
                | SortKey::Latitude
                | SortKey::Longitude
                | SortKey::Altitude
                | SortKey::VideoFormat
                | SortKey::FrameRate
                | SortKey::FrameCount
                | SortKey::VideoTrackCount
                | SortKey::AudioTrackCount
                | SortKey::Authors
                | SortKey::LastAuthor
                | SortKey::Company
                | SortKey::PageCount
                | SortKey::SlideCount
                | SortKey::WordCount
                | SortKey::LineCount
                | SortKey::Orientation
                | SortKey::Subject
                | SortKey::Keywords
                | SortKey::Category
                | SortKey::VideoBitrate
                | SortKey::Composer
                | SortKey::Conductor
                | SortKey::Copyright
                | SortKey::Description
                | SortKey::EncodedBy
                | SortKey::Publisher
        ) && self.extra().is_none()
    }

    /// For a key appended with the reader's other properties, the property it sorts by.
    pub fn extra(self) -> Option<Field> {
        EXTRA.iter().find(|(key, _, _)| *key == self).map(|&(_, _, field)| field)
    }

    /// The property of the file's contents (or its `.metadata.efu`) this key sorts by, if it is one.
    pub fn property(self) -> Option<Field> {
        Some(match self {
            SortKey::Title => Field::Text(PropText::Title),
            SortKey::Artist => Field::Text(PropText::Artist),
            SortKey::Album => Field::Text(PropText::Album),
            SortKey::AlbumArtist => Field::Text(PropText::AlbumArtist),
            SortKey::Comment => Field::Text(PropText::Comment),
            SortKey::CameraMaker => Field::Text(PropText::CameraMaker),
            SortKey::CameraModel => Field::Text(PropText::CameraModel),
            SortKey::AudioFormat => Field::Text(PropText::AudioFormat),
            SortKey::LensModel => Field::Text(PropText::LensModel),
            SortKey::VideoFormat => Field::Text(PropText::VideoFormat),
            SortKey::Authors => Field::Text(PropText::Authors),
            SortKey::LastAuthor => Field::Text(PropText::LastAuthor),
            SortKey::Company => Field::Text(PropText::Company),
            SortKey::Orientation => Field::Text(PropText::Orientation),
            SortKey::Subject => Field::Text(PropText::Subject),
            SortKey::Keywords => Field::Text(PropText::Keywords),
            SortKey::Category => Field::Text(PropText::Category),
            SortKey::Composer => Field::Text(PropText::Composer),
            SortKey::Conductor => Field::Text(PropText::Conductor),
            SortKey::Copyright => Field::Text(PropText::Copyright),
            SortKey::Description => Field::Text(PropText::Description),
            SortKey::EncodedBy => Field::Text(PropText::EncodedBy),
            SortKey::Publisher => Field::Text(PropText::Publisher),
            SortKey::Genre => Field::Text(PropText::Genre),
            SortKey::Track => Field::Num(PropNum::Track),
            SortKey::Year => Field::Num(PropNum::Year),
            SortKey::Length => Field::Num(PropNum::Length),
            SortKey::AudioBitrate => Field::Num(PropNum::AudioBitrate),
            SortKey::Width => Field::Num(PropNum::Width),
            SortKey::SampleRate => Field::Num(PropNum::SampleRate),
            SortKey::Channels => Field::Num(PropNum::Channels),
            SortKey::BitsPerSample => Field::Num(PropNum::BitsPerSample),
            SortKey::BitDepth => Field::Num(PropNum::BitDepth),
            SortKey::DateTaken => Field::Num(PropNum::DateTaken),
            SortKey::IsoSpeed => Field::Num(PropNum::IsoSpeed),
            SortKey::FStop => Field::Num(PropNum::FStop),
            SortKey::FocalLength => Field::Num(PropNum::FocalLength),
            SortKey::ExposureTime => Field::Num(PropNum::ExposureTime),
            SortKey::Latitude => Field::Num(PropNum::Latitude),
            SortKey::Longitude => Field::Num(PropNum::Longitude),
            SortKey::Altitude => Field::Num(PropNum::Altitude),
            SortKey::FrameRate => Field::Num(PropNum::FrameRate),
            SortKey::FrameCount => Field::Num(PropNum::FrameCount),
            SortKey::VideoTrackCount => Field::Num(PropNum::VideoTrackCount),
            SortKey::AudioTrackCount => Field::Num(PropNum::AudioTrackCount),
            SortKey::PageCount => Field::Num(PropNum::PageCount),
            SortKey::SlideCount => Field::Num(PropNum::SlideCount),
            SortKey::WordCount => Field::Num(PropNum::WordCount),
            SortKey::LineCount => Field::Num(PropNum::LineCount),
            SortKey::VideoBitrate => Field::Num(PropNum::VideoBitrate),
            SortKey::Height => Field::Num(PropNum::Height),
            _ => return self.extra(),
        })
    }

    /// Whether it runs from large or new to small or old when no direction is given: sizes, dates and other numbers do,
    /// as in voidtools' es.
    pub fn descends(self) -> bool {
        use SortKey as K;
        matches!(
            self,
            K::Size
                | K::NameLength
                | K::Modified
                | K::Created
                | K::Accessed
                | K::Changed
                | K::RecentlyChanged
                | K::SizeOnDisk
                | K::FileId
                | K::HardLinkCount
                | K::RunCount
                | K::DateRun
                | K::Track
                | K::Year
                | K::Length
                | K::AudioBitrate
                | K::Width
                | K::Height
                | K::SampleRate
                | K::Channels
                | K::BitsPerSample
                | K::BitDepth
                | K::DateTaken
                | K::IsoSpeed
                | K::FStop
                | K::FocalLength
                | K::ExposureTime
                | K::Altitude
                | K::FrameRate
                | K::FrameCount
                | K::VideoTrackCount
                | K::AudioTrackCount
                | K::PageCount
                | K::SlideCount
        )
    }

    /// Parses the names `es` accepts.
    pub fn from_name(name: &str) -> Option<SortKey> {
        match name.to_ascii_lowercase().as_str() {
            // One list is searched at a time, so this is the same for every result.
            "name" | "n" | "file-list-filename" | "filelist-filename" => Some(SortKey::Name),
            "path" | "p" => Some(SortKey::Path),
            "size" | "s" => Some(SortKey::Size),
            "date-modified" | "dm" | "modified" => Some(SortKey::Modified),
            // The kinds of files are told by their extensions, as the window's Type column.
            "extension" | "ext" | "e" | "type" => Some(SortKey::Extension),
            "date-created" | "dc" | "created" => Some(SortKey::Created),
            "date-accessed" | "da" | "accessed" => Some(SortKey::Accessed),
            "date-changed" | "changed" => Some(SortKey::Changed),
            "attributes" | "attribs" | "attrib" => Some(SortKey::Attributes),
            "title" => Some(SortKey::Title),
            "artist" => Some(SortKey::Artist),
            "album" => Some(SortKey::Album),
            "genre" => Some(SortKey::Genre),
            "track" => Some(SortKey::Track),
            "year" => Some(SortKey::Year),
            "length" | "duration" => Some(SortKey::Length),
            "audio-bitrate" | "bitrate" | "bit-rate" => Some(SortKey::AudioBitrate),
            "width" => Some(SortKey::Width),
            "height" => Some(SortKey::Height),
            "size-on-disk" | "sizeondisk" => Some(SortKey::SizeOnDisk),
            "file-id" | "frn" => Some(SortKey::FileId),
            "parent-file-id" | "parentfrn" => Some(SortKey::ParentFileId),
            "hard-link-count" => Some(SortKey::HardLinkCount),
            "name-length" | "name-len" | "namelength" | "namelen" => Some(SortKey::NameLength),
            "run-count" => Some(SortKey::RunCount),
            "date-run" | "dr" => Some(SortKey::DateRun),
            "random" => Some(SortKey::Random),
            "album-artist" => Some(SortKey::AlbumArtist),
            "comment" => Some(SortKey::Comment),
            "camera-maker" => Some(SortKey::CameraMaker),
            "camera-model" => Some(SortKey::CameraModel),
            "audio-format" => Some(SortKey::AudioFormat),
            "audio-sample-rate" => Some(SortKey::SampleRate),
            "audio-channels" => Some(SortKey::Channels),
            "audio-bits-per-sample" => Some(SortKey::BitsPerSample),
            "bit-depth" => Some(SortKey::BitDepth),
            "date-taken" => Some(SortKey::DateTaken),
            "iso-speed" => Some(SortKey::IsoSpeed),
            "f-stop" => Some(SortKey::FStop),
            "focal-length" => Some(SortKey::FocalLength),
            "exposure-time" => Some(SortKey::ExposureTime),
            "lens-model" => Some(SortKey::LensModel),
            "latitude" => Some(SortKey::Latitude),
            "longitude" => Some(SortKey::Longitude),
            "altitude" => Some(SortKey::Altitude),
            "video-format" => Some(SortKey::VideoFormat),
            "frame-rate" => Some(SortKey::FrameRate),
            "frame-count" => Some(SortKey::FrameCount),
            "video-track-count" => Some(SortKey::VideoTrackCount),
            "audio-track-count" => Some(SortKey::AudioTrackCount),
            "authors" => Some(SortKey::Authors),
            "last-author" => Some(SortKey::LastAuthor),
            "company" => Some(SortKey::Company),
            "page-count" => Some(SortKey::PageCount),
            "slide-count" => Some(SortKey::SlideCount),
            "word-count" => Some(SortKey::WordCount),
            "line-count" => Some(SortKey::LineCount),
            "orientation" => Some(SortKey::Orientation),
            "subject" => Some(SortKey::Subject),
            "keywords" | "tags" => Some(SortKey::Keywords),
            "category" => Some(SortKey::Category),
            "composer" => Some(SortKey::Composer),
            "conductor" => Some(SortKey::Conductor),
            "copyright" => Some(SortKey::Copyright),
            "description" => Some(SortKey::Description),
            "encoded-by" | "encodedby" => Some(SortKey::EncodedBy),
            "publisher" => Some(SortKey::Publisher),
            "video-bitrate" => Some(SortKey::VideoBitrate),

            "date-recently-changed" | "rc" | "recently-changed" => Some(SortKey::RecentlyChanged),
            other => EXTRA.iter().find(|(_, name, _)| *name == other).map(|&(key, _, _)| key),
        }
    }
}

/// The keys appended with the reader's other properties: their name for `es` and `-sort`, and the property.
const EXTRA: [(SortKey, &str, Field); 39] = [
    (SortKey::TotalBitrate, "total-bitrate", Field::Num(PropNum::TotalBitrate)),
    (SortKey::AspectRatio, "aspect-ratio", Field::Num(PropNum::AspectRatio)),
    (SortKey::HorizontalResolution, "horizontal-resolution", Field::Num(PropNum::HorizontalResolution)),
    (SortKey::VerticalResolution, "vertical-resolution", Field::Num(PropNum::VerticalResolution)),
    (SortKey::FocalLength35mm, "35mm-focal-length", Field::Num(PropNum::FocalLength35mm)),
    (SortKey::Brightness, "brightness", Field::Num(PropNum::Brightness)),
    (SortKey::ExposureBias, "exposure-bias", Field::Num(PropNum::ExposureBias)),
    (SortKey::MaxAperture, "max-aperture", Field::Num(PropNum::MaxAperture)),
    (SortKey::SubjectDistance, "subject-distance", Field::Num(PropNum::SubjectDistance)),
    (SortKey::BeatsPerMinute, "beats-per-minute", Field::Num(PropNum::BeatsPerMinute)),
    (SortKey::TotalEditingTime, "total-editing-time", Field::Num(PropNum::TotalEditingTime)),
    (SortKey::Contrast, "contrast", Field::Text(PropText::Contrast)),
    (SortKey::Saturation, "saturation", Field::Text(PropText::Saturation)),
    (SortKey::ExposureProgram, "exposure-program", Field::Text(PropText::ExposureProgram)),
    (SortKey::FlashMode, "flash-mode", Field::Text(PropText::FlashMode)),
    (SortKey::LightSource, "light-source", Field::Text(PropText::LightSource)),
    (SortKey::MeteringMode, "metering-mode", Field::Text(PropText::MeteringMode)),
    (SortKey::WhiteBalance, "white-balance", Field::Text(PropText::WhiteBalance)),
    (SortKey::ExifVersion, "exif-version", Field::Text(PropText::ExifVersion)),
    (SortKey::Software, "software", Field::Text(PropText::Software)),
    (SortKey::InitialKey, "initial-key", Field::Text(PropText::InitialKey)),
    (SortKey::Mood, "mood", Field::Text(PropText::Mood)),
    (SortKey::Period, "period", Field::Text(PropText::Period)),
    (SortKey::ParentalRating, "parental-rating", Field::Text(PropText::ParentalRating)),
    (SortKey::PartOfSet, "part-of-set", Field::Text(PropText::PartOfSet)),
    (SortKey::Director, "director", Field::Text(PropText::Director)),
    (SortKey::Writer, "writer", Field::Text(PropText::Writer)),
    (SortKey::Producer, "producer", Field::Text(PropText::Producer)),
    (SortKey::ContentStatus, "content-status", Field::Text(PropText::ContentStatus)),
    (SortKey::DocumentContentType, "document-content-type", Field::Text(PropText::DocumentContentType)),
    (SortKey::ProductName, "product-name", Field::Text(PropText::ProductName)),
    (SortKey::ProductVersion, "product-version", Field::Text(PropText::ProductVersion)),
    (SortKey::FileVersion, "version", Field::Text(PropText::FileVersion)),
    (SortKey::Trademarks, "trademarks", Field::Text(PropText::Trademarks)),
    (SortKey::SignatureName, "digital-signature-name", Field::Text(PropText::SignatureName)),
    (SortKey::From, "from", Field::Text(PropText::From)),
    (SortKey::To, "to", Field::Text(PropText::To)),
    (SortKey::SubtitleTrackCount, "subtitle-track-count", Field::Num(PropNum::SubtitleTrackCount)),
    (SortKey::Rating, "rating", Field::Num(PropNum::Rating)),
];

/// The part of a folded name after its last dot; empty when there is none.
fn extension_of(name: &[u8]) -> &[u8] {
    name.iter().rposition(|&c| c == b'.').map_or(&[][..], |dot| &name[dot + 1..])
}

/// The digits at `from` without their leading zeros, and where the run ends.
fn digit_run(s: &[u8], from: usize) -> (&[u8], usize) {
    let end = from + s[from..].iter().take_while(|c| c.is_ascii_digit()).count();
    let start = from + s[from..end].iter().take_while(|&&c| c == b'0').count();
    (&s[start..end], end)
}

/// Where Everything 1.5 puts an ASCII character in name order. The order was read off a fixture that
/// asked Everything 1.5.0.1404a to sort `a<char>b.txt` for every ASCII character a Windows name can
/// hold; `-` and `'` come back as `None` because Everything ignores them when it sorts. Characters a
/// Windows name cannot hold are placed by where their neighbors are.
pub(crate) fn rank(byte: u8) -> Option<u16> {
    Some(match byte {
        b' ' => 1,
        b'!' => 2,
        b'"' => 3,
        b'#' => 4,
        b'$' => 5,
        b'%' => 6,
        b'&' => 7,
        b'(' => 8,
        b')' => 9,
        b'*' => 10,
        b',' => 11,
        b'.' => 12,
        b'/' => 13,
        b':' => 14,
        b';' => 15,
        b'<' => 16,
        b'>' => 17,
        b'?' => 18,
        b'@' => 19,
        b'[' => 20,
        b'\\' => 21,
        b']' => 22,
        b'^' => 23,
        b'_' => 24,
        b'`' => 25,
        b'{' => 26,
        b'|' => 27,
        b'}' => 28,
        b'~' => 29,
        b'+' => 30,
        b'=' => 31,
        b'0'..=b'9' => 32 + u16::from(byte - b'0'),
        b'a'..=b'z' => 42 + u16::from(byte - b'a'),
        b'A'..=b'Z' => 42 + u16::from(byte - b'A'),
        b'\'' | b'-' => return None,
        _ => 0x200 + u16::from(byte),
    })
}

/// Compares two names the way Everything 1.5 sorts them: character by character in `rank` order, with
/// runs of digits read as numbers (equal numbers put the run with more leading zeros first, as Everything
/// does), and `-` and `'` skipped entirely. A name that is not all ASCII goes by weights (`CharWeights`), which agree
/// with `rank` on the ASCII characters. What compares equal is for the callers to settle (`Index::name_tie`).
pub(crate) fn collate_cmp(a: &[u8], b: &[u8]) -> Ordering {
    if !(a.is_ascii() && b.is_ascii()) {
        return WEIGHTS.get_or_init(crate::collation::unicode_weights).compare(a, b);
    }
    let (mut i, mut j) = (0, 0);
    loop {
        while i < a.len() && rank(a[i]).is_none() {
            i += 1;
        }
        while j < b.len() && rank(b[j]).is_none() {
            j += 1;
        }
        if i == a.len() || j == b.len() {
            return (a.len() - i).cmp(&(b.len() - j));
        }
        if a[i].is_ascii_digit() && b[j].is_ascii_digit() {
            let ((x, next_i), (y, next_j)) = (digit_run(a, i), digit_run(b, j));
            // A longer number (without leading zeros) is bigger; equal lengths compare digit by digit.
            let value = x.len().cmp(&y.len()).then_with(|| x.cmp(y));
            if value != Ordering::Equal {
                return value;
            }
            // Equal numbers: the run written with more leading zeros comes first (`00` before `0`).
            let written = (next_i - i).cmp(&(next_j - j)).reverse();
            if written != Ordering::Equal {
                return written;
            }
            (i, j) = (next_i, next_j);
        } else {
            // Every byte has a rank except the two skipped ones, so both are `Some` here.
            match rank(a[i]).cmp(&rank(b[j])) {
                Ordering::Equal => (i, j) = (i + 1, j + 1),
                other => return other,
            }
        }
    }
}

/// How an ASCII name begins, in twelve bytes (and four empty ones) that compare as `collate_cmp` compares the names:
/// where they differ, so do the names. An end is 0, a number its length, its digits and how it is written.
fn name_start(name: &[u8]) -> [u8; 16] {
    let mut out = [0u8; 16];
    let (mut at, mut i) = (0, 0);
    let mut put = |byte: u8| {
        if at < 12 {
            out[at] = byte;
            at += 1;
        }
        at < 12
    };
    while i < name.len() {
        if name[i].is_ascii_digit() {
            let (value, next) = digit_run(name, i);
            // Any digit: no other character sorts between two of them. Too long a number ends what is compared here.
            let length = u8::try_from(value.len()).unwrap_or(u8::MAX);
            if !put(33) || !put(length) || length == u8::MAX || !value.iter().all(|&digit| put(digit)) {
                break;
            }
            let written = u8::try_from(next - i).unwrap_or(u8::MAX);
            if !put(u8::MAX - written) || written == u8::MAX {
                break;
            }
            i = next;
        } else {
            // What has no place of its own sorts after the rest, and ends what is compared here.
            let place = rank(name[i]).map(|rank| u8::try_from(rank + 1).unwrap_or(u8::MAX));
            if place.is_some_and(|place| !put(place) || place == u8::MAX) {
                break;
            }
            i += 1;
        }
    }
    out
}

/// Where a character of the Basic Multilingual Plane sorts, from the platform's weights (`set_char_weights`).
#[derive(Clone, Copy)]
enum Weight {
    /// A digit (any script's): runs of them compare as numbers.
    Digit(u8),
    /// Primary weight bytes, `len` of them at `at` in `CharWeights::bytes`; none for what sorting ignores.
    Bytes(u32, u16),
    /// Sorts as other characters (`len` at `at` in `CharWeights::chars`): a typographic quote, or `µ` as `μ`.
    Expand(u32, u16),
}

/// The name order Everything uses on Windows, which is Windows' own: primary sort weights (no case, accents,
/// kana type or width), digits read as numbers in any script (`²` and `①` too), typographic quotes as plain
/// ones and the micro sign as `μ`; names that weigh the same go in code point order of the names as written. Measured against Everything 1.5a (#39).
pub struct CharWeights {
    table: Vec<Weight>,
    bytes: Vec<u8>,
    chars: Vec<char>,
    /// The first weight byte of the ASCII digits, to compare a number with a character that is not one.
    digit: u8,
}

static WEIGHTS: std::sync::OnceLock<CharWeights> = std::sync::OnceLock::new();

/// Characters outside the Basic Multilingual Plane (emoji and the like) sort after every other character.
const BEYOND: [u8; 2] = [0xff, 0xff];

/// Makes names sort by the platform's weights from now on: `weights` gives the primary sort key bytes of a text,
/// `fold_digits` the text with its digits made ASCII. Call once, before sorting; later calls do nothing. Without
/// it, names outside ASCII sort by Unicode's default weights (`collation.rs`).
pub fn set_char_weights(
    weights: &dyn Fn(&str) -> Option<Vec<u8>>,
    fold_digits: &dyn Fn(&str) -> Option<String>,
) {
    let _ = WEIGHTS.set(CharWeights::build(weights, fold_digits));
}

impl CharWeights {
    pub(crate) fn build(
        weights: &dyn Fn(&str) -> Option<Vec<u8>>,
        fold_digits: &dyn Fn(&str) -> Option<String>,
    ) -> Self {
        let mut out = CharWeights {
            table: Vec::with_capacity(0x1_0000),
            bytes: Vec::new(),
            chars: Vec::new(),
            digit: 0,
        };
        for code in 0..0x1_0000u32 {
            let Some(c) = char::from_u32(code) else {
                out.table.push(Weight::Bytes(0, 0));
                continue;
            };
            let mapped: String = match c {
                '\u{201c}' | '\u{201d}' | '\u{201e}' | '\u{201f}' => "\"".into(),
                '\u{2018}' | '\u{2019}' | '\u{201a}' | '\u{201b}' | '\u{2bc}' => "'".into(),
                '\u{b5}' => "\u{3bc}".into(),
                _ => c.to_string(),
            };
            let text = c.to_string();
            let digit =
                |f: &str| (f.len() == 1 && f.as_bytes()[0].is_ascii_digit()).then(|| f.as_bytes()[0] - b'0');
            let single = fold_digits(&text).as_deref().and_then(digit);
            // A number written as one character (`½`, `⑩`) sorts as its compatibility form, whose digits are numbers.
            let compatible: String = std::iter::once(c).nfkc().collect();
            let mapped =
                if mapped == text && single.is_none() && compatible.chars().any(|c| c.is_ascii_digit()) {
                    compatible
                } else {
                    mapped
                };
            let weight = if mapped != text {
                let at = out.chars.len() as u32;
                out.chars.extend(mapped.chars());
                Weight::Expand(at, mapped.chars().count() as u16)
            } else if let Some(d) = single {
                Weight::Digit(d)
            } else {
                let key = weights(&text).unwrap_or_default();
                let at = out.bytes.len() as u32;
                out.bytes.extend_from_slice(&key);
                Weight::Bytes(at, key.len() as u16)
            };
            out.table.push(weight);
        }
        out.digit = weights("0").and_then(|k| k.first().copied()).unwrap_or(0);
        out
    }

    pub(crate) fn compare(&self, a: &[u8], b: &[u8]) -> Ordering {
        let (a, b) = (String::from_utf8_lossy(a), String::from_utf8_lossy(b));
        let (mut x, mut y) = (Stream::new(self, &a), Stream::new(self, &b));
        loop {
            match (x.next(), y.next()) {
                (None, None) => return Ordering::Equal,
                (None, Some(_)) => return Ordering::Less,
                (Some(_), None) => return Ordering::Greater,
                (Some(Item::Digit(p)), Some(Item::Digit(q))) => {
                    let (m, n) = (x.number(p), y.number(q));
                    let (sm, sn) = (strip_zeros(&m), strip_zeros(&n));
                    // A longer number (without leading zeros) is bigger; equal numbers put more leading zeros first.
                    let order =
                        sm.len().cmp(&sn.len()).then_with(|| sm.cmp(sn)).then_with(|| n.len().cmp(&m.len()));
                    if order != Ordering::Equal {
                        return order;
                    }
                }
                (Some(Item::Digit(_)), Some(Item::Byte(q))) => {
                    return self.digit.cmp(&q).then(Ordering::Less);
                }
                (Some(Item::Byte(p)), Some(Item::Digit(_))) => {
                    return p.cmp(&self.digit).then(Ordering::Greater);
                }
                (Some(Item::Byte(p)), Some(Item::Byte(q))) if p != q => return p.cmp(&q),
                _ => {}
            }
        }
    }
}

fn strip_zeros(digits: &[u8]) -> &[u8] {
    &digits[digits.iter().take_while(|&&d| d == 0).count()..]
}

enum Item {
    Byte(u8),
    Digit(u8),
}

/// A name as the sequence of its weight bytes and digits.
struct Stream<'a> {
    weights: &'a CharWeights,
    chars: std::str::Chars<'a>,
    /// Characters an expansion put ahead of the rest, last first.
    pending: Vec<char>,
    bytes: &'a [u8],
    peeked: Option<Item>,
}

impl<'a> Stream<'a> {
    fn new(weights: &'a CharWeights, text: &'a str) -> Self {
        Stream { weights, chars: text.chars(), pending: Vec::new(), bytes: &[], peeked: None }
    }

    fn next(&mut self) -> Option<Item> {
        if let Some(item) = self.peeked.take() {
            return Some(item);
        }
        loop {
            if let Some((&b, rest)) = self.bytes.split_first() {
                self.bytes = rest;
                return Some(Item::Byte(b));
            }
            let c = self.pending.pop().or_else(|| self.chars.next())?;
            let Some(&weight) = self.weights.table.get(c as usize) else {
                self.bytes = &BEYOND;
                continue;
            };
            match weight {
                Weight::Digit(d) => return Some(Item::Digit(d)),
                Weight::Bytes(at, len) => {
                    self.bytes = &self.weights.bytes[at as usize..at as usize + len as usize]
                }
                Weight::Expand(at, len) => {
                    self.pending
                        .extend(self.weights.chars[at as usize..at as usize + len as usize].iter().rev());
                }
            }
        }
    }

    /// The digits of the number that starts with `first`.
    fn number(&mut self, first: u8) -> Vec<u8> {
        let mut digits = vec![first];
        loop {
            match self.next() {
                Some(Item::Digit(d)) => digits.push(d),
                other => {
                    self.peeked = other;
                    return digits;
                }
            }
        }
    }
}

impl Index {
    /// Sorts `ids` in place. Names compare case-insensitively, without accents, with numbers
    /// in order; names that are otherwise equal go by their folders, then as they are written.
    pub fn sort_hits(&self, ids: &mut [u32], key: SortKey, descending: bool) {
        self.sort_hits_props(ids, key, descending, &|_| None);
    }

    /// Like `sort_hits`, with `props` giving the properties of an entry for the keys that read
    /// file contents (title, length, width and so on). It decides who may see which entry's.
    pub fn sort_hits_props<'p>(
        &self,
        ids: &mut [u32],
        key: SortKey,
        descending: bool,
        props: &(dyn Fn(u32) -> Option<PropsRef<'p>> + Sync),
    ) {
        self.sort_hits_sized(ids, key, descending, props, None);
    }

    /// Like `sort_hits_props`; with `totals` (from `folder_totals`) folders sort by the size of what they hold.
    pub fn sort_hits_sized<'p>(
        &self,
        ids: &mut [u32],
        key: SortKey,
        descending: bool,
        props: &(dyn Fn(u32) -> Option<PropsRef<'p>> + Sync),
        totals: Option<&crate::Sizes>,
    ) {
        self.sort_hits_mixed(ids, key, descending, props, totals, false);
    }

    /// Like `sort_hits_sized`; `mix` disables the folder/file grouping for name, path, extension and size.
    pub fn sort_hits_mixed<'p>(
        &self,
        ids: &mut [u32],
        key: SortKey,
        descending: bool,
        props: &(dyn Fn(u32) -> Option<PropsRef<'p>> + Sync),
        totals: Option<&crate::Sizes>,
        mix: bool,
    ) {
        let by_name = |a: u32, b: u32| {
            collate_cmp(self.name_folded(a), self.name_folded(b)).then_with(|| self.name_tie(a, b))
        };
        // Sorts by (is a folder, a name key) with folders first, after `lead` has had its say.
        let by_keys = |ids: &mut [u32], lead: &(dyn Fn(u32, u32) -> Ordering + Sync)| {
            let mut keyed: Vec<(bool, u32)> = ids.par_iter().map(|&id| (self.is_dir(id), id)).collect();
            keyed.par_sort_unstable_by(|a, b| {
                lead(a.1, b.1)
                    .then_with(|| if mix { Ordering::Equal } else { b.0.cmp(&a.0) })
                    .then_with(|| by_name(a.1, b.1))
            });
            for (slot, (_, id)) in ids.iter_mut().zip(keyed) {
                *slot = id;
            }
        };
        // A property of the contents: text as names sort, numbers by value; entries without one first.
        if let Some(field) = key.property() {
            match field {
                Field::Text(text) => {
                    let mut keyed: Vec<(Vec<u8>, u32)> = ids
                        .par_iter()
                        .map(|&id| {
                            (
                                props(id)
                                    .and_then(|p| text.get(p))
                                    .map(|t| fold(t.as_bytes()))
                                    .unwrap_or_default(),
                                id,
                            )
                        })
                        .collect();
                    keyed.par_sort_unstable_by(|a, b| {
                        collate_cmp(&a.0, &b.0).then_with(|| a.0.cmp(&b.0)).then_with(|| by_name(a.1, b.1))
                    });
                    for (slot, (_, id)) in ids.iter_mut().zip(keyed) {
                        *slot = id;
                    }
                }
                Field::Num(num) => {
                    let mut keyed: Vec<(Option<i128>, u32)> =
                        ids.par_iter().map(|&id| (props(id).and_then(|p| num.get(p)), id)).collect();
                    keyed.par_sort_unstable_by(|a, b| a.0.cmp(&b.0).then_with(|| by_name(a.1, b.1)));
                    for (slot, (_, id)) in ids.iter_mut().zip(keyed) {
                        *slot = id;
                    }
                }
            }
            if descending {
                ids.reverse();
            }
            return;
        }
        // A field the index leaves out is read from the disk, once per entry.
        if let Some(read) = self.left_out_values(key, ids, totals) {
            let group = |id: u32| key == SortKey::Size && !mix && !self.is_dir(id);
            ids.par_sort_unstable_by(|&a, &b| {
                (group(a).cmp(&group(b)))
                    .then_with(|| read[a as usize].cmp(&read[b as usize]))
                    .then_with(|| by_name(a, b))
            });
            if descending {
                ids.reverse();
            }
            return;
        }
        match key {
            SortKey::Name
            | SortKey::SizeOnDisk
            | SortKey::FileId
            | SortKey::ParentFileId
            | SortKey::HardLinkCount
            | SortKey::RunCount
            | SortKey::DateRun => by_keys(ids, &|_, _| Ordering::Equal),
            SortKey::Size => {
                let size = |id: u32| totals.map_or_else(|| self.size(id), |t| t.at(id as usize));
                ids.par_sort_unstable_by(|&a, &b| {
                    (if mix { Ordering::Equal } else { self.is_dir(b).cmp(&self.is_dir(a)) })
                        .then_with(|| size(a).cmp(&size(b)))
                        .then_with(|| by_name(a, b))
                })
            }
            SortKey::Modified => {
                ids.par_sort_unstable_by(|&a, &b| {
                    self.mtime(a).cmp(&self.mtime(b)).then_with(|| by_name(a, b))
                });
            }
            SortKey::Created => ids.par_sort_unstable_by(|&a, &b| {
                self.created(a).cmp(&self.created(b)).then_with(|| by_name(a, b))
            }),
            SortKey::Accessed => ids.par_sort_unstable_by(|&a, &b| {
                self.accessed(a).cmp(&self.accessed(b)).then_with(|| by_name(a, b))
            }),
            SortKey::Changed => ids.par_sort_unstable_by(|&a, &b| {
                self.changed(a).cmp(&self.changed(b)).then_with(|| by_name(a, b))
            }),
            SortKey::RecentlyChanged => ids.par_sort_unstable_by(|&a, &b| {
                self.recently_changed(a).cmp(&self.recently_changed(b)).then_with(|| by_name(a, b))
            }),
            SortKey::Attributes => ids.par_sort_unstable_by(|&a, &b| {
                self.attributes(a).cmp(&self.attributes(b)).then_with(|| by_name(a, b))
            }),
            SortKey::NameLength => ids.par_sort_unstable_by(|&a, &b| {
                self.name_length(a).cmp(&self.name_length(b)).then_with(|| by_name(a, b))
            }),
            SortKey::Extension => by_keys(ids, &|a, b| self.sort_extension(a).cmp(self.sort_extension(b))),
            SortKey::Random => {
                // A new seed for every search: the entries are ordered by a hash of their number and the seed.
                let seed = std::time::SystemTime::now()
                    .duration_since(std::time::UNIX_EPOCH)
                    .map_or(0x9e37_79b9_7f4a_7c15, |d| d.as_nanos() as u64);
                let mix = |id: u32| {
                    let mut x = u64::from(id) ^ seed;
                    x = (x ^ (x >> 30)).wrapping_mul(0xbf58_476d_1ce4_e5b9);
                    x = (x ^ (x >> 27)).wrapping_mul(0x94d0_49bb_1331_11eb);
                    x ^ (x >> 31)
                };
                ids.par_sort_unstable_by_key(|&id| mix(id));
            }
            SortKey::Path => {
                // Rank the distinct folders by their full paths once, then sort on the rank.
                let rank = self.folder_rank_table(ids);
                let of = |id: u32| self.parent(id).map_or(0, |parent| rank[parent as usize]);
                by_keys(ids, &|a, b| of(a).cmp(&of(b)));
            }
            // Sorted above.
            _ => {}
        }
        if descending {
            ids.reverse();
        }
    }

    /// Whether `sort_hits_multi` can order by this key.
    pub fn multi_sortable(key: SortKey) -> bool {
        matches!(
            key,
            SortKey::Name
                | SortKey::Path
                | SortKey::Size
                | SortKey::Modified
                | SortKey::Extension
                | SortKey::Created
                | SortKey::Accessed
                | SortKey::Changed
                | SortKey::Attributes
                | SortKey::RecentlyChanged
                | SortKey::NameLength
        )
    }

    /// Sorts `ids` by several keys: the first, then the second where the first is equal, and so on; each is
    /// `(key, descending)` and must satisfy `multi_sortable`. Entries equal on every key stay in name order. The
    /// name, path and extension orders put folders first when they lead, unless `mix`. Returns the key that
    /// cannot be used, if there is one, and then leaves `ids` alone.
    pub fn sort_hits_multi(
        &self,
        ids: &mut [u32],
        keys: &[(SortKey, bool)],
        mix: bool,
        totals: Option<&crate::Sizes>,
    ) -> Result<(), SortKey> {
        let keys: Vec<(Option<SortKey>, bool)> = keys.iter().map(|&(k, d)| (Some(k), d)).collect();
        self.sort_multi(ids, &keys, &|_, _, _| Ordering::Equal, mix, totals)
    }

    /// Like `sort_hits_multi`, where a key may be a value that is not in the index (`None`: the next of `values`, in
    /// order; a Windows property). Each such value is asked once per entry.
    pub fn sort_hits_multi_values<K: Ord + Send + Sync>(
        &self,
        ids: &mut [u32],
        keys: &[(Option<SortKey>, bool)],
        values: &[&(dyn Fn(u32) -> K + Sync)],
        mix: bool,
        totals: Option<&crate::Sizes>,
    ) -> Result<(), SortKey> {
        let tables: Vec<HashMap<u32, K>> =
            values.iter().map(|value| ids.par_iter().map(|&id| (id, value(id))).collect()).collect();
        let compare = |slot: usize, a: u32, b: u32| match tables.get(slot) {
            Some(table) => table.get(&a).cmp(&table.get(&b)),
            None => Ordering::Equal,
        };
        self.sort_multi(ids, keys, &compare, mix, totals)
    }

    /// The order of `sort_hits_multi`; `custom(n, a, b)` compares the `n`th key that is not in the index.
    fn sort_multi(
        &self,
        ids: &mut [u32],
        keys: &[(Option<SortKey>, bool)],
        custom: &(dyn Fn(usize, u32, u32) -> Ordering + Sync),
        mix: bool,
        totals: Option<&crate::Sizes>,
    ) -> Result<(), SortKey> {
        if let Some(bad) = keys.iter().filter_map(|(k, _)| *k).find(|k| !Self::multi_sortable(*k)) {
            return Err(bad);
        }
        // Which custom value each key is (counted among the keys that are not in the index).
        let slots: Vec<usize> = keys
            .iter()
            .scan(0, |next, (k, _)| {
                let slot = *next;
                if k.is_none() {
                    *next += 1;
                }
                Some(slot)
            })
            .collect();
        let rank = keys.iter().any(|(k, _)| *k == Some(SortKey::Path)).then(|| self.folder_ranks(ids));
        let by_name = |a: u32, b: u32| {
            collate_cmp(self.name_folded(a), self.name_folded(b)).then_with(|| self.name_tie(a, b))
        };
        let folders_first = !mix
            && keys
                .first()
                .is_some_and(|(k, _)| matches!(k, Some(SortKey::Name | SortKey::Path | SortKey::Extension)));
        let size_group = !mix && keys.first().is_some_and(|(key, _)| *key == Some(SortKey::Size));
        let left_out: Vec<Option<Vec<i64>>> =
            keys.iter().map(|(key, _)| key.and_then(|key| self.left_out_values(key, ids, totals))).collect();
        ids.par_sort_unstable_by(|&a, &b| {
            let mut order = if folders_first { self.is_dir(b).cmp(&self.is_dir(a)) } else { Ordering::Equal };
            if size_group {
                order = self.is_dir(b).cmp(&self.is_dir(a));
                if keys[0].1 {
                    order = order.reverse();
                }
            }
            for ((&(key, descending), &slot), read) in keys.iter().zip(&slots).zip(&left_out) {
                if order != Ordering::Equal {
                    break;
                }
                let o = match (key, &rank) {
                    _ if let Some(read) = read => read[a as usize].cmp(&read[b as usize]),
                    (None, _) => custom(slot, a, b),
                    (Some(SortKey::Path), Some(rank)) => {
                        rank[&self.parent[a as usize]].cmp(&rank[&self.parent[b as usize]])
                    }
                    (Some(key), _) => self.compare_on(key, a, b, totals).unwrap_or(Ordering::Equal),
                };
                order = if descending { o.reverse() } else { o };
            }
            order.then_with(|| by_name(a, b))
        });
        Ok(())
    }

    /// Puts the folders among `ids` before the files (`first`) or after them, each keeping its order
    /// (`folders-first:` and the like).
    pub fn place_folders(&self, ids: &mut [u32], first: bool) {
        let (folders, files): (Vec<u32>, Vec<u32>) = ids.iter().partition(|&&id| self.is_dir(id));
        let (lead, rest) = if first { (folders, files) } else { (files, folders) };
        for (slot, id) in ids.iter_mut().zip(lead.into_iter().chain(rest)) {
            *slot = id;
        }
    }

    /// Sorts `ids` by a number that is not in the index (see `SortKey::SizeOnDisk`): entries with an equal value
    /// stay in name order, and `value` is asked once per entry.
    pub fn sort_hits_by_value(
        &self,
        ids: &mut [u32],
        value: &(dyn Fn(u32) -> u64 + Sync),
        descending: bool,
        totals: Option<&crate::Sizes>,
    ) {
        self.sort_hits_by_key(ids, value, descending, totals);
    }

    /// Like `sort_hits_by_value`, by any value that has an order (a Windows property: missing values first).
    pub fn sort_hits_by_key<K: Ord + Send>(
        &self,
        ids: &mut [u32],
        value: &(dyn Fn(u32) -> K + Sync),
        descending: bool,
        totals: Option<&crate::Sizes>,
    ) {
        self.sort_hits_sized(ids, SortKey::Name, false, &|_| None, totals);
        let mut keyed: Vec<(K, u32)> = ids.par_iter().map(|&id| (value(id), id)).collect();
        keyed.par_sort_by(|a, b| a.0.cmp(&b.0)); // stable
        for (slot, (_, id)) in ids.iter_mut().zip(keyed) {
            *slot = id;
        }
        if descending {
            ids.reverse();
        }
    }

    /// Whether the index leaves out the field `key` sorts by, so that sorting reads the disk.
    pub fn leaves_out(&self, key: SortKey) -> bool {
        let field = match key {
            SortKey::Size => omit::SIZE,
            SortKey::Modified => omit::MODIFIED,
            SortKey::Created => omit::CREATED,
            SortKey::Accessed => omit::ACCESSED,
            // Not read from the disk elsewhere (see `attributes`).
            SortKey::Attributes if cfg!(windows) => omit::ATTRIBUTES,
            _ => 0,
        };
        self.omitted() & field != 0
    }

    /// The value of a field the index leaves out, as the number `key` sorts by.
    pub fn left_out_value(&self, key: SortKey, id: u32, totals: Option<&crate::Sizes>) -> i64 {
        match key {
            SortKey::Size => i64::try_from(self.shown_size(id, totals)).unwrap_or(i64::MAX),
            SortKey::Modified => self.mtime(id),
            SortKey::Created => self.created(id),
            SortKey::Accessed => self.accessed(id),
            SortKey::Attributes => i64::from(self.attributes(id)),
            _ => 0,
        }
    }

    /// `left_out_value` of each of `ids`, by entry number; `None` for a key whose field the index has. A sort compares
    /// an entry many times: asking the disk each time would be slow, and a file that grows meanwhile has no order.
    fn left_out_values(&self, key: SortKey, ids: &[u32], totals: Option<&crate::Sizes>) -> Option<Vec<i64>> {
        if !self.leaves_out(key) {
            return None;
        }
        let read: Vec<i64> = ids.par_iter().map(|&id| self.left_out_value(key, id, totals)).collect();
        let mut by_id = vec![0; self.len()];
        for (&id, value) in ids.iter().zip(read) {
            by_id[id as usize] = value;
        }
        Some(by_id)
    }

    pub(crate) fn cached_compare(
        &self,
        key: SortKey,
        a: u32,
        b: u32,
        totals: Option<&crate::Sizes>,
    ) -> Ordering {
        self.compare_on(key, a, b, totals)
            .unwrap_or(Ordering::Equal)
            .then_with(|| collate_cmp(self.name_folded(a), self.name_folded(b)))
            .then_with(|| self.name_tie(a, b))
    }

    /// The extension an entry sorts by: a folder has none, as in Everything (`folder.with.dots` sorts with the folders).
    fn sort_extension(&self, id: u32) -> &[u8] {
        if self.is_dir(id) { b"" } else { extension_of(self.name_folded(id)) }
    }

    /// The characters of a name, as `len:` counts them.
    pub(crate) fn name_length(&self, id: u32) -> usize {
        self.name(id).iter().filter(|&&b| b & 0xC0 != 0x80).count()
    }

    /// How two entries compare on `key` alone, with nothing to break a tie: equal values are `Equal`.
    /// `None` for the keys that read file contents. With `totals` folders compare by the size of what they hold.
    pub(crate) fn compare_on(
        &self,
        key: SortKey,
        a: u32,
        b: u32,
        totals: Option<&crate::Sizes>,
    ) -> Option<Ordering> {
        let (fa, fb) = (self.name_folded(a), self.name_folded(b));
        Some(match key {
            // Equal names stay equal here: the next key decides, then the callers' tie break.
            SortKey::Name => collate_cmp(fa, fb),
            SortKey::Size => match totals {
                Some(_) => self.shown_size(a, totals).cmp(&self.shown_size(b, totals)),
                None => self.size(a).cmp(&self.size(b)),
            },
            SortKey::Modified => self.mtime(a).cmp(&self.mtime(b)),
            SortKey::Created => self.created(a).cmp(&self.created(b)),
            SortKey::Accessed => self.accessed(a).cmp(&self.accessed(b)),
            SortKey::Changed => self.changed(a).cmp(&self.changed(b)),
            SortKey::RecentlyChanged => self.recently_changed(a).cmp(&self.recently_changed(b)),
            SortKey::Attributes => self.attributes(a).cmp(&self.attributes(b)),
            SortKey::Extension => self.sort_extension(a).cmp(self.sort_extension(b)),
            SortKey::NameLength => self.name_length(a).cmp(&self.name_length(b)),
            SortKey::Path => {
                let rank = self.folder_ranks(&[a, b]);
                rank[&self.parent[a as usize]].cmp(&rank[&self.parent[b as usize]])
            }
            _ => return None,
        })
    }

    /// For every parent of an entry in `ids`: its position when all of those folders are
    /// ordered by full path (folded, without accents, numbers in order). A root has no
    /// parent and ranks first.
    fn folder_ranks(&self, ids: &[u32]) -> HashMap<u32, u32> {
        // The folders needed are the parents and all their ancestors.
        let mut needed: Vec<u32> = Vec::new();
        let mut seen = std::collections::HashSet::new();
        for &id in ids {
            let mut cur = self.parent[id as usize];
            while seen.insert(cur) {
                needed.push(cur);
                if cur == NO_PARENT {
                    break;
                }
                cur = self.parent[cur as usize];
            }
        }
        self.rank_folders(needed).into_iter().enumerate().map(|(rank, dir)| (dir, rank as u32)).collect()
    }

    /// `folder_ranks` for many entries: by the folder's number, 0 for the parent of a root.
    fn folder_rank_table(&self, ids: &[u32]) -> Vec<u32> {
        let mut needed = vec![NO_PARENT];
        let mut seen = vec![false; self.len()];
        for &id in ids {
            let mut cur = self.parent[id as usize];
            while cur != NO_PARENT && !std::mem::replace(&mut seen[cur as usize], true) {
                needed.push(cur);
                cur = self.parent[cur as usize];
            }
        }
        let mut table = vec![0; self.len()];
        for (rank, dir) in self.rank_folders(needed).into_iter().enumerate() {
            if dir != NO_PARENT {
                table[dir as usize] = rank as u32;
            }
        }
        table
    }

    /// Puts folders, given with all that is above them, in the order of their full paths.
    fn rank_folders(&self, mut needed: Vec<u32>) -> Vec<u32> {
        // Parents have smaller ids than their children, so ascending order builds paths top down.
        needed.sort_unstable();
        // The paths one after the other: where each ends, and which folder is which.
        let (mut text, mut ends) = (Vec::new(), Vec::with_capacity(needed.len()));
        for (at, &dir) in needed.iter().enumerate() {
            if dir != NO_PARENT {
                let parent = self.parent[dir as usize];
                if parent != NO_PARENT
                    && let Ok(above) = needed[..at].binary_search(&parent)
                {
                    let start = if above == 0 { 0 } else { ends[above - 1] };
                    text.extend_from_within(start..ends[above]);
                    if text.last() != Some(&b'/') || start == ends[above] {
                        text.push(b'/');
                    }
                }
                fold_into(self.name(dir), &mut text);
            }
            ends.push(text.len());
        }
        let path = |at: u32| {
            let at = at as usize;
            &text[if at == 0 { 0 } else { ends[at - 1] }..ends[at]]
        };
        let mut order: Vec<u32> = (0..needed.len() as u32).collect();
        order.par_sort_unstable_by(|&a, &b| {
            collate_cmp(path(a), path(b)).then_with(|| path(a).cmp(path(b))).then_with(|| a.cmp(&b))
        });
        order.into_iter().map(|at| needed[at as usize]).collect()
    }
}

/// Every entry's place in name order, worked out once for an index. Sorting hits by name then compares numbers instead of
/// names: for the hits of a broad search (a letter that matches most of a disk) that is a few milliseconds where comparing
/// the names takes tens.
#[derive(Debug, Default, Clone, PartialEq, Eq)]
pub struct NameOrder {
    /// The place of each entry in the order of all the entries.
    rank: Vec<u32>,
    /// The entry in each place.
    order: Vec<u32>,
    /// The folders in the order of their full paths, once a sort by path asked for it.
    folders: OnceLock<Vec<u32>>,
}

impl Index {
    /// The name order of every entry of this index (see `NameOrder`). It costs one full sort, so keep the result.
    pub fn name_order(&self) -> NameOrder {
        let n = self.len();
        // Where each folder is among the folders, by their paths: files of the same name are ordered by that.
        let mut place = vec![0u32; n];
        for &parent in self.parent.iter().filter(|&&parent| parent != NO_PARENT) {
            place[parent as usize] = 1;
        }
        let mut folders: Vec<u32> = (0..n as u32).filter(|&id| place[id as usize] == 1).collect();
        folders.par_sort_unstable_by(|&a, &b| self.folder_cmp(a, b));
        for (at, &id) in folders.iter().enumerate() {
            place[id as usize] = at as u32 + 1;
        }
        drop(folders);
        let folder = |id: u32| match self.parent[id as usize] {
            NO_PARENT => 0,
            parent => place[parent as usize],
        };
        // As `name_order_cmp`.
        let cmp = |a: u32, b: u32| {
            collate_cmp(self.name_folded(a), self.name_folded(b))
                .then_with(|| folder(a).cmp(&folder(b)))
                .then_with(|| self.name(a).cmp(self.name(b)))
                .then_with(|| a.cmp(&b))
        };
        // By the first characters of the names, kept beside the numbers, which spares most looks at the names. Those that
        // are not all ASCII sort by weights, among themselves first.
        let (ascii, mut other): (Vec<u32>, Vec<u32>) =
            (0..n as u32).into_par_iter().partition(|&id| self.name_folded(id).is_ascii());
        let mut keyed: Vec<u128> = ascii
            .into_par_iter()
            .map(|id| u128::from_be_bytes(name_start(self.name_folded(id))) | u128::from(id))
            .collect();
        keyed.par_sort_unstable_by(|&a, &b| (a >> 32).cmp(&(b >> 32)).then_with(|| cmp(a as u32, b as u32)));
        other.par_sort_unstable_by(|&a, &b| cmp(a, b));
        let mut order: Vec<u32> = Vec::with_capacity(n);
        let mut ascii = keyed.iter().map(|&key| key as u32).peekable();
        for id in other {
            while let Some(before) = ascii.next_if(|&a| cmp(a, id) == Ordering::Less) {
                order.push(before);
            }
            order.push(id);
        }
        order.extend(ascii);
        drop(keyed);
        let mut rank = vec![0u32; n];
        for (place, &id) in order.iter().enumerate() {
            rank[id as usize] = place as u32;
        }
        NameOrder { rank, order, folders: OnceLock::new() }
    }

    /// Whether `list_cmp` knows the order `key` gives.
    pub fn orders_by(&self, key: SortKey) -> bool {
        matches!(
            key,
            SortKey::Name
                | SortKey::Path
                | SortKey::Extension
                | SortKey::Size
                | SortKey::Modified
                | SortKey::Created
                | SortKey::Accessed
                | SortKey::Changed
                | SortKey::RecentlyChanged
                | SortKey::Attributes
                | SortKey::NameLength
        ) && !self.leaves_out(key)
    }

    /// The order of two entries in a list `sort_hits_mixed` put in order, for the keys of `orders_by`. No two are equal.
    pub fn list_cmp(
        &self,
        (key, descending, mix): (SortKey, bool, bool),
        totals: &crate::Sizes,
        a: u32,
        b: u32,
    ) -> Ordering {
        let on_key = || self.compare_on(key, a, b, Some(totals)).unwrap_or(Ordering::Equal);
        let folders_first = || if mix { Ordering::Equal } else { self.is_dir(b).cmp(&self.is_dir(a)) };
        let first = match key {
            SortKey::Name => folders_first(),
            SortKey::Size => folders_first().then_with(on_key),
            SortKey::Path => self.path_cmp(self.parent(a), self.parent(b)).then_with(folders_first),
            SortKey::Extension => on_key().then_with(folders_first),
            _ => on_key(),
        };
        let order = first.then_with(|| self.name_order_cmp(a, b));
        if descending { order.reverse() } else { order }
    }

    /// The order of two folders by their full paths, as `rank_folders` puts them; none comes first.
    fn path_cmp(&self, a: Option<u32>, b: Option<u32>) -> Ordering {
        if a == b {
            return Ordering::Equal;
        }
        let path = |id: Option<u32>| id.map_or_else(Vec::new, |id| self.folded_path(id));
        let (x, y) = (path(a), path(b));
        collate_cmp(&x, &y).then_with(|| x.cmp(&y)).then(a.cmp(&b))
    }

    /// The order two names have in the name order, whatever their kinds: the comparison
    /// `name_order` sorts by (the one `sort_hits_mixed` uses for names, files and folders mixed).
    #[inline(always)]
    fn name_order_cmp(&self, a: u32, b: u32) -> Ordering {
        let (fa, fb) = (self.name_folded(a), self.name_folded(b));
        collate_cmp(fa, fb).then_with(|| self.name_tie(a, b))
    }

    /// Between entries whose names sort the same, as Everything orders them: by the path of their folders, then (in
    /// one folder) by the names as written, in code point order.
    #[inline(always)]
    fn name_tie(&self, a: u32, b: u32) -> Ordering {
        self.folder_cmp(self.parent[a as usize], self.parent[b as usize])
            .then_with(|| self.name(a).cmp(self.name(b)))
            .then_with(|| a.cmp(&b))
    }

    /// Two folders in the order of their full paths: the first folder down from the root where they part decides.
    #[inline(always)]
    fn folder_cmp(&self, a: u32, b: u32) -> Ordering {
        if a == b {
            return Ordering::Equal;
        }
        let up = |id: u32| self.parent[id as usize];
        let depth = |mut id: u32| {
            let mut depth = 0;
            while id != NO_PARENT && depth < 4096 {
                depth += 1;
                id = up(id);
            }
            depth
        };
        // Up from the deeper one until both are as deep, then up from both until they are in the same folder.
        let (x, y) = (depth(a), depth(b));
        let (mut p, mut q) = (a, b);
        for _ in y..x {
            p = up(p);
        }
        for _ in x..y {
            q = up(q);
        }
        if p == q {
            return x.cmp(&y);
        }
        for _ in 1..x.min(y) {
            let (above, beside) = (up(p), up(q));
            if above == beside {
                break;
            }
            (p, q) = (above, beside);
        }
        collate_cmp(self.name_folded(p), self.name_folded(q))
            .then_with(|| self.name(p).cmp(self.name(q)))
            .then_with(|| p.cmp(&q))
    }
}

/// From so many hits on, a list is picked out of an order of everything when it is a good part of it.
pub(crate) const BROAD: usize = 20_000;
const ORDER_MAGIC: &[u8; 8] = b"EVWHNO01";

/// What `hits` are, by number: 0 for an entry that is not among them, 1 for a file, 2 for a folder. Looked up in the order
/// of the numbers, since an order jumps about in the index.
pub(crate) fn kinds(index: &Index, entries: usize, hits: &[u32]) -> Vec<u8> {
    let mut kinds = vec![0u8; entries];
    for &id in hits {
        kinds[id as usize] = 1;
    }
    let part = |(part, kinds): (usize, &mut [u8])| {
        let first = part << 16;
        for (at, kind) in kinds.iter_mut().enumerate().filter(|(_, kind)| **kind == 1) {
            *kind += u8::from(index.is_dir((first + at) as u32));
        }
    };
    kinds.par_chunks_mut(1 << 16).enumerate().for_each(part);
    kinds
}

/// The folders and the files of `kinds` as they stand in `order`, or the other way round; all of them in the second list
/// with `mix`.
pub(crate) fn pick(order: &[u32], kinds: &[u8], descending: bool, mix: bool) -> (Vec<u32>, Vec<u32>) {
    const PART: usize = 1 << 16;
    let some = |ids: &[u32]| {
        let (mut folders, mut files) = (Vec::new(), Vec::with_capacity(ids.len()));
        let mut put = |id: u32| match kinds[id as usize] {
            0 => {}
            2 if !mix => folders.push(id),
            _ => files.push(id),
        };
        if descending {
            ids.iter().rev().for_each(|&id| put(id));
        } else {
            ids.iter().for_each(|&id| put(id));
        }
        (folders, files)
    };
    let mut parts: Vec<(Vec<u32>, Vec<u32>)> = order.par_chunks(PART).map(some).collect();
    if descending {
        parts.reverse();
    }
    let (folders, files): (Vec<_>, Vec<_>) = parts.into_iter().unzip();
    (folders.concat(), files.concat())
}

impl NameOrder {
    /// What the order takes in memory.
    pub fn heap_bytes(&self) -> usize {
        (self.rank.capacity() + self.order.capacity() + self.folders.get().map_or(0, Vec::capacity)) * 4
    }

    /// The order of `index`, which was made from the index this order is of by keeping some entries (`new_id` says
    /// where each went, `NO_PARENT` for one dropped; the kept ones keep their relative order, as `compact_with_map` and
    /// `IndexBuilder::append` leave them) and adding the entries from number `kept` on. The kept ones are already in
    /// order, so one sort of the added ones and one merge give what a full sort of `index` would, in time that follows
    /// the added part rather than the whole.
    pub fn replaced(&self, index: &Index, new_id: &[u32], kept: usize) -> NameOrder {
        let kept_of = |ids: &[u32]| -> Vec<u32> {
            ids.iter()
                .filter_map(|&id| new_id.get(id as usize).copied().filter(|&n| n != NO_PARENT))
                .collect()
        };
        let order = kept_of(&self.order);
        let mut rank = vec![0u32; order.len()];
        for (place, &id) in order.iter().enumerate() {
            rank[id as usize] = place as u32;
        }
        let folders = self.folders.get().map_or_else(OnceLock::new, |folders| kept_of(folders).into());
        let mut out = NameOrder { rank, order, folders };
        let added: Vec<u32> = (kept as u32..index.len() as u32).collect();
        out.insert(index, &added);
        out
    }

    /// How many entries of the index it has a place for.
    pub fn entries(&self) -> usize {
        self.rank.len()
    }

    /// Whether this was made for an index of `entries` entries.
    pub fn fits(&self, entries: usize) -> bool {
        self.rank.len() == entries
    }

    /// Every live entry in the order `Index::sort_hits_mixed` gives with `mix`, for a field the index has; `None` for the
    /// other keys. The names are in order already, so only a number for each entry is compared.
    pub(crate) fn by_field(&self, index: &Index, key: SortKey) -> Option<Vec<u32>> {
        self.by_field_of(index, key, self.order.par_iter().copied())
    }

    /// The same for some of the entries, without those that were deleted.
    pub(crate) fn by_field_of(
        &self,
        index: &Index,
        key: SortKey,
        ids: impl ParallelIterator<Item = u32> + Clone,
    ) -> Option<Vec<u32>> {
        let signed = |value: i64| value as u64 ^ (1 << 63);
        let live = || ids.clone().filter(|&id| !index.is_deleted(id));
        let sorted = |value: &(dyn Fn(u32) -> u64 + Sync)| {
            let mut keyed: Vec<(u64, u32)> = live().map(|id| (value(id), self.rank[id as usize])).collect();
            keyed.par_sort_unstable();
            Some(keyed.into_par_iter().map(|(_, place)| self.order[place as usize]).collect())
        };
        match key {
            SortKey::Size => sorted(&|id| index.size(id)),
            SortKey::Modified => sorted(&|id| signed(index.mtime(id))),
            SortKey::Created => sorted(&|id| signed(index.created(id))),
            SortKey::Accessed => sorted(&|id| signed(index.accessed(id))),
            SortKey::Changed => sorted(&|id| signed(index.changed(id))),
            SortKey::RecentlyChanged => sorted(&|id| signed(index.recently_changed(id))),
            SortKey::Attributes => sorted(&|id| u64::from(index.attributes(id))),
            SortKey::Extension => {
                // Many files, few extensions.
                let mut all: Vec<&[u8]> = live()
                    .fold(HashSet::new, |mut some, id| {
                        some.insert(index.sort_extension(id));
                        some
                    })
                    .reduce(HashSet::new, |mut a, b| {
                        a.extend(b);
                        a
                    })
                    .into_iter()
                    .collect();
                all.par_sort_unstable();
                sorted(&|id| all.binary_search(&index.sort_extension(id)).unwrap_or(0) as u64)
            }
            _ => None,
        }
    }

    /// Adds entries that are not in the order yet (their ids start at `rank.len()`), keeping it
    /// sorted the way it was built. One sort of the new ids and one merge over every entry, so a
    /// service that sees a change can keep its order without rebuilding it from nothing.
    pub fn insert(&mut self, index: &Index, new_ids: &[u32]) {
        let mut added: Vec<u32> = new_ids
            .iter()
            .copied()
            .filter(|&id| (id as usize) >= self.rank.len() && (id as usize) < index.len())
            .collect();
        // An order that does not have the entries before these is not this index's (none was made yet).
        if added.iter().min() != Some(&(self.rank.len() as u32)) {
            return;
        }
        if added.len() < 4096 {
            added.sort_unstable_by(|&a, &b| index.name_order_cmp(a, b));
        } else {
            added.par_sort_unstable_by(|&a, &b| index.name_order_cmp(a, b)); // a mount or a file list
        }
        self.insert_folders(index, &added);
        let mut merged = Vec::with_capacity(self.order.len() + added.len());
        let log = (usize::BITS - self.order.len().leading_zeros()) as usize;
        if added.len() * log < self.order.len() {
            // Few entries among many: where each goes is found by a search, and what lies between is copied.
            let mut from = 0;
            for &id in &added {
                let at = from
                    + self.order[from..].partition_point(|&o| index.name_order_cmp(o, id) == Ordering::Less);
                merged.extend_from_slice(&self.order[from..at]);
                merged.push(id);
                from = at;
            }
            merged.extend_from_slice(&self.order[from..]);
        } else {
            let (mut old, mut new) = (0, 0);
            while old < self.order.len() && new < added.len() {
                if index.name_order_cmp(self.order[old], added[new]) == Ordering::Less {
                    merged.push(self.order[old]);
                    old += 1;
                } else {
                    merged.push(added[new]);
                    new += 1;
                }
            }
            merged.extend_from_slice(&self.order[old..]);
            merged.extend_from_slice(&added[new..]);
        }
        let mut rank = vec![0u32; merged.len()];
        for (place, &id) in merged.iter().enumerate() {
            rank[id as usize] = place as u32;
        }
        self.order = merged;
        self.rank = rank;
    }

    /// Sorts `hits` exactly as `Index::sort_hits_mixed` by `SortKey::Name` would: folders first unless `mix`, and the
    /// whole order reversed when `descending`.
    pub fn sort(&self, index: &Index, hits: &mut [u32], descending: bool, mix: bool) {
        self.sort_top(index, hits, descending, mix, None);
    }

    /// Sorts `hits` by a property exactly as `Index::sort_hits_mixed` would, and says whether `key` is one. Few entries
    /// have any given property, so only those are compared by it; the others, which come before them, are already in
    /// this order.
    pub fn sort_by_property<'p>(
        &self,
        index: &Index,
        hits: &mut [u32],
        key: SortKey,
        descending: bool,
        props: &(dyn Fn(u32) -> Option<PropsRef<'p>> + Sync),
    ) -> bool {
        let Some(field) = key.property() else { return false };
        let has = |id: u32| {
            props(id).is_some_and(|p| match field {
                // As the sort takes them: text that folds to nothing is no text.
                Field::Text(text) => text.get(p).is_some_and(|t| !fold(t.as_bytes()).is_empty()),
                Field::Num(num) => num.get(p).is_some(),
            })
        };
        let (mut with, mut without): (Vec<u32>, Vec<u32>) = hits.par_iter().partition(|&&id| has(id));
        self.sort(index, &mut without, false, true);
        index.sort_hits_mixed(&mut with, key, false, props, None, true);
        for (slot, id) in hits.iter_mut().zip(without.into_iter().chain(with)) {
            *slot = id;
        }
        if descending {
            hits.reverse();
        }
        true
    }

    /// Puts the folders among `added` in their places among those in the order of their paths, if that is kept.
    fn insert_folders(&mut self, index: &Index, added: &[u32]) {
        /// With more than this it is made anew when it is asked for.
        const FEW: usize = 256;
        let Some(folders) = self.folders.get_mut() else { return };
        let new: Vec<u32> = added.iter().copied().filter(|&id| index.is_dir(id)).collect();
        if new.len() > FEW {
            self.folders = OnceLock::new();
            return;
        }
        for id in new {
            let at = folders.partition_point(|&other| index.path_cmp(Some(other), Some(id)).is_lt());
            folders.insert(at, id);
        }
    }

    /// Sorts `hits` by path exactly as `Index::sort_hits_mixed` would. Putting only the first page in order would save
    /// little: most of the time goes to the folders.
    pub fn sort_by_path(&self, index: &Index, hits: &mut [u32], descending: bool, mix: bool) {
        let folders = self.folders.get_or_init(|| {
            let all = (0..index.len() as u32).filter(|&id| index.is_dir(id));
            index.rank_folders(all.collect())
        });
        // An entry in no folder comes before all others.
        let mut folder = vec![0u32; index.len()];
        for (place, &id) in folders.iter().enumerate() {
            folder[id as usize] = place as u32 + 1;
        }
        let keyed = hits.par_iter().map(|&id| {
            let folder = index.parent(id).map_or(0, |parent| folder[parent as usize]);
            let group = u64::from(!mix && !index.is_dir(id));
            (u64::from(folder) << 33) | (group << 32) | u64::from(self.rank[id as usize])
        });
        self.place(keyed.collect(), hits, descending, None);
    }

    /// Sorts `hits` by a number for each, given in the same order, exactly as `Index::sort_hits_by_value` would. Most
    /// have none (0) for a run count or a date run: those are only put in name order.
    pub fn sort_by_value(&self, index: &Index, hits: &mut [u32], values: &[u64], descending: bool) {
        let keyed: Vec<(u64, u32)> = values.iter().copied().zip(hits.iter().copied()).collect();
        let (mut with, without): (Vec<_>, Vec<_>) = keyed.into_par_iter().partition(|&(value, _)| value != 0);
        let mut without: Vec<u32> = without.into_iter().map(|(_, id)| id).collect();
        self.sort(index, &mut without, false, false);
        with.par_sort_unstable_by_key(|&(value, id)| (value, !index.is_dir(id), self.rank[id as usize]));
        for (slot, id) in hits.iter_mut().zip(without.into_iter().chain(with.into_iter().map(|(_, id)| id))) {
            *slot = id;
        }
        if descending {
            hits.reverse();
        }
    }

    /// Sorts only as many entries as the caller can use: the first `top` places when `top` is given and smaller
    /// than the number of hits. Returns whether the whole slice was ordered; a partial order is only true for the
    /// first `top` entries.
    pub fn sort_top(
        &self,
        index: &Index,
        hits: &mut [u32],
        descending: bool,
        mix: bool,
        top: Option<usize>,
    ) -> bool {
        // Many of all: they are picked out of the order there is, which is quicker than sorting even the first page, and
        // then the list is done. Otherwise each page further down would be another sort.
        if hits.len() >= BROAD && hits.len() >= self.order.len() / 16 {
            let (folders, files) = pick(&self.order, &kinds(index, self.rank.len(), hits), descending, mix);
            let picked = if descending { [files, folders].concat() } else { [folders, files].concat() };
            if picked.len() == hits.len() {
                hits.copy_from_slice(&picked);
                return true;
            }
        }
        let keyed = hits.par_iter().map(|&id| {
            let group = u64::from(!mix && !index.is_dir(id));
            (group << 32) | u64::from(self.rank[id as usize])
        });
        self.place(keyed.collect(), hits, descending, top)
    }

    /// Sorts `ids` by a number for each, then by name; all of it the other way round when `descending`.
    pub(crate) fn sort_by_number(
        &self,
        ids: &mut [u32],
        number: impl Fn(u32) -> u64 + Sync,
        descending: bool,
    ) {
        let mut keyed: Vec<(u64, u32)> =
            ids.par_iter().map(|&id| (number(id), self.rank[id as usize])).collect();
        keyed.par_sort_unstable();
        if descending {
            keyed.reverse();
        }
        for (slot, (_, place)) in ids.iter_mut().zip(keyed) {
            *slot = self.order[place as usize];
        }
    }

    /// Keeps the order beside the index file `source`, which was just written from the index it is of.
    pub fn save(&self, path: &Path, source: &Path) -> io::Result<()> {
        let (size, modified) = stamp(source)?;
        crate::savefile::save(path, |file| {
            file.write_all(ORDER_MAGIC)?;
            file.write_all(&size.to_le_bytes())?;
            file.write_all(&modified.to_le_bytes())?;
            self.order.chunks(1 << 16).try_for_each(|ids| {
                file.write_all(&ids.iter().flat_map(|id| id.to_le_bytes()).collect::<Vec<u8>>())
            })
        })
    }

    /// The order `save` kept, when it is the one of the index file `source` with `entries` entries.
    pub fn load(path: &Path, source: &Path, entries: usize) -> Option<NameOrder> {
        const HEAD: usize = 32;
        let (size, modified) = stamp(source).ok()?;
        let data = crate::savefile::load(path, (HEAD + entries * 4) as u64).ok()?;
        let (head, ids) = data.split_at_checked(HEAD)?;
        if ids.len() != entries * 4
            || head[..8] != *ORDER_MAGIC
            || head[8..16] != size.to_le_bytes()
            || head[16..] != modified.to_le_bytes()
        {
            return None;
        }
        let order: Vec<u32> = ids.as_chunks::<4>().0.iter().map(|bytes| u32::from_le_bytes(*bytes)).collect();
        // Every entry once, whatever the file says.
        let mut rank = vec![u32::MAX; entries];
        for (place, &id) in order.iter().enumerate() {
            let slot = rank.get_mut(id as usize).filter(|slot| **slot == u32::MAX)?;
            *slot = place as u32;
        }
        Some(NameOrder { rank, order, folders: OnceLock::new() })
    }

    /// Writes the entries of `keyed` (the lower half is the place in name order, the upper half what comes before it) into
    /// `hits` in order, the first `top` at least; whether all are.
    fn place(&self, mut keyed: Vec<u64>, hits: &mut [u32], descending: bool, top: Option<usize>) -> bool {
        let take = top.filter(|&n| n < keyed.len()).unwrap_or(keyed.len());
        // Only the first `take` are put in order, but every hit is written back: the rest follow them
        // in no particular order, and a later call orders further from them.
        if take < keyed.len() {
            if descending {
                keyed.select_nth_unstable_by(take, |a, b| b.cmp(a));
                keyed[..take].sort_unstable_by(|a, b| b.cmp(a));
            } else {
                keyed.select_nth_unstable(take);
                keyed[..take].sort_unstable();
            }
        } else {
            keyed.par_sort_unstable();
            if descending {
                keyed.reverse();
            }
        }
        for (slot, key) in hits.iter_mut().zip(keyed.iter()) {
            *slot = self.order[(key & 0xffff_ffff) as usize];
        }
        take == hits.len()
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::props::Props;
    use crate::{FLAG_DIR, IndexBuilder, SearchOptions};

    fn sample() -> Index {
        let mut b = IndexBuilder::new();
        let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap(); // 0
        let docs = b.push(b"Docs", root, 0, 5, FLAG_DIR).unwrap(); // 1
        let apps = b.push(b"apps", root, 0, 9, FLAG_DIR).unwrap(); // 2
        b.push(b"zebra.TXT", docs, 30, 1, 0).unwrap(); // 3
        b.push(b"Apple.c", docs, 10, 3, 0).unwrap(); // 4
        b.push(b"banana", docs, 20, 2, 0).unwrap(); // 5
        b.push("Ärger.rs".as_bytes(), apps, 40, 4, 0).unwrap(); // 6
        b.push(b"archive.tar.gz", apps, 10, 4, 0).unwrap(); // 7
        b.push(b"sub", docs, 0, 7, FLAG_DIR).unwrap(); // 8
        b.push(b"inner.c", 8, 5, 6, 0).unwrap(); // 9
        b.build()
    }

    fn sorted(idx: &Index, key: SortKey, desc: bool) -> Vec<u32> {
        let mut ids = idx.search("", SearchOptions::default());
        idx.sort_hits(&mut ids, key, desc);
        ids
    }

    /// Fields left out of the index: the sorts read the disk and give the order of a full index, files before folders by
    /// size, and putting two indexes together leaves out what either does.
    #[cfg(unix)]
    #[test]
    fn a_field_left_out_sorts_as_a_kept_one() {
        let dir = std::env::temp_dir().join(format!("everywhere-sort-omit-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(dir.join("folder")).unwrap();
        for (name, size) in [("a", 30), ("b", 10), ("c", 20), ("d", 10)] {
            std::fs::write(dir.join(name), vec![b'x'; size]).unwrap();
        }
        let (full, _) = crate::walk(&dir, &crate::WalkOptions::default()).unwrap();
        let totals = full.folder_totals();
        let mut small = full.clone();
        small.omit(omit::ALL);
        let ids: Vec<u32> = (0..full.len() as u32).collect();
        for key in [SortKey::Size, SortKey::Modified, SortKey::Created] {
            for descending in [false, true] {
                let sorted = |index: &Index| {
                    let mut ids = ids.clone();
                    index.sort_hits_mixed(&mut ids, key, descending, &|_| None, None, false);
                    let mut multi = ids.clone();
                    let keys = [(key, descending), (SortKey::Name, false)];
                    index.sort_hits_multi(&mut multi, &keys, false, None).unwrap();
                    (ids, multi)
                };
                assert_eq!(sorted(&small), sorted(&full), "{key:?} {descending}");
            }
        }
        let file = ids.iter().copied().find(|&id| full.name(id) == b"a").unwrap();
        // Without the files' sizes there are no folder totals; a file still shows its own.
        assert_eq!(small.shown_size(file, Some(&small.folder_totals())), 30);
        assert_eq!(small.shown_values(file, None), full.shown_values(file, Some(&totals)));
        for (first, second) in [(&small, &full), (&full, &small)] {
            let mut both = crate::IndexBuilder::new();
            both.append(first).unwrap();
            both.append_owned(second.clone()).unwrap();
            let both = both.build();
            assert_eq!((both.omitted(), both.len()), (omit::ALL, full.len() * 2));
            assert_eq!(both.size(file), 30);
        }
        std::fs::remove_dir_all(dir).unwrap();
    }

    /// Every property key: the quick way gives the order of the plain sort, for a value, an empty one and none.
    #[test]
    fn property_sorts_from_the_name_order_are_those_of_the_plain_sort() {
        let index = sample();
        let order = index.name_order();
        let full = |n: i128| {
            let mut p = Props::default();
            for code in 0..=u8::MAX {
                match SortKey::from_code(code).and_then(SortKey::property) {
                    Some(Field::Text(text)) => *text.slot(&mut p) = Some(format!("Text {n}").into()),
                    Some(Field::Num(num)) => drop(num.set(&mut p, n)),
                    None => {}
                }
            }
            p
        };
        let mut blank = full(5);
        blank.title = Some("".into());
        let props: HashMap<u32, Props> =
            [(1, full(9)), (4, full(10)), (5, full(9)), (7, Props::default()), (9, blank)].into();
        let ids: Vec<u32> = (0..index.len() as u32).collect();
        let mut keys = 0;
        for key in (0..=u8::MAX).filter_map(SortKey::from_code) {
            for descending in [false, true] {
                let (mut plain, mut quick) = (ids.clone(), ids.clone());
                let is = order.sort_by_property(&index, &mut quick, key, descending, &|id| {
                    props.get(&id).map(Into::into)
                });
                assert_eq!(is, key.property().is_some());
                if is {
                    index.sort_hits_mixed(
                        &mut plain,
                        key,
                        descending,
                        &|id| props.get(&id).map(Into::into),
                        None,
                        false,
                    );
                    assert_eq!(quick, plain, "{key:?} {descending}");
                    keys += 1;
                }
            }
        }
        assert!(keys > 100, "{keys}");
    }

    #[test]
    fn path_and_value_sorts_from_the_name_order_are_those_of_the_plain_sort() {
        // Folders whose names sort differently with what follows them (`a b/`, `a/`, `a-b/`), and files in all of them.
        let mut b = IndexBuilder::new();
        let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
        let mut folders = vec![root];
        for (n, name) in ["a", "a b", "a-b", "A", "2", "10", "é", "sub"].iter().enumerate() {
            folders.push(b.push(name.as_bytes(), folders[n / 3], 0, 0, FLAG_DIR).unwrap());
        }
        for n in 0..200usize {
            let name = format!("{}{}.txt", ["x", "X", "10 ", "é"][n % 4], n % 23);
            b.push(name.as_bytes(), folders[n * 7 % folders.len()], 0, 0, 0).unwrap();
        }
        let index = b.build();
        let order = index.name_order();
        let all: Vec<u32> = (0..index.len() as u32).rev().collect();
        for part in [1usize, 3] {
            let ids: Vec<u32> = all.iter().copied().step_by(part).collect();
            for descending in [false, true] {
                for mix in [false, true] {
                    let (mut plain, mut quick) = (ids.clone(), ids.clone());
                    index.sort_hits_mixed(&mut plain, SortKey::Path, descending, &|_| None, None, mix);
                    order.sort_by_path(&index, &mut quick, descending, mix);
                    assert_eq!(quick, plain, "path {part} {descending} {mix}");
                }
                let value = |id: u32| if id.is_multiple_of(5) { u64::from(id % 3) } else { 0 };
                let (mut plain, mut quick) = (ids.clone(), ids.clone());
                index.sort_hits_by_value(&mut plain, &value, descending, None);
                let values: Vec<u64> = ids.iter().map(|&id| value(id)).collect();
                order.sort_by_value(&index, &mut quick, &values, descending);
                assert_eq!(quick, plain, "value {part} {descending}");
            }
        }
    }

    #[test]
    fn the_order_of_folders_follows_changes() {
        use crate::{Change, Perm, Stamps};
        let same = |index: &Index, order: &NameOrder| {
            let mut plain: Vec<u32> = (0..index.len() as u32).collect();
            let mut quick = plain.clone();
            index.sort_hits_mixed(&mut plain, SortKey::Path, false, &|_| None, None, false);
            order.sort_by_path(index, &mut quick, false, false);
            assert_eq!(quick, plain);
        };
        let mut index = sample();
        let mut order = index.name_order();
        same(&index, &order);
        for name in ["B", "docs/a", "Docs/sub 10", "Docs/sub 9", "Docs/sub-1", "apps/Ä", "apps/ä"] {
            let change = Change::Upsert {
                path: format!("/{name}").into_bytes(),
                size: 0,
                mtime: 0,
                flags: FLAG_DIR,
                perm: Perm { uid: 0, gid: 0, mode: 0o755 },
                stamps: Stamps::default(),
            };
            let had = index.len() as u32;
            index = index.apply(&[change]).0;
            order.insert(&index, &(had..index.len() as u32).collect::<Vec<_>>());
            assert!(order.folders.get().is_some());
            same(&index, &order);
        }
        index = index.apply(&[Change::Remove { path: b"/Docs/sub".to_vec() }]).0;
        let (small, map) = index.compact_with_map();
        let order = order.replaced(&small, &map, small.len());
        assert!(order.folders.get().is_some());
        same(&small, &order);
    }

    #[test]
    fn name_order_sorts_like_the_name_sort() {
        let idx = sample();
        let order = idx.name_order();
        assert!(order.fits(idx.len()));
        for (descending, mix) in [(false, false), (true, false), (false, true), (true, true)] {
            let mut expected = idx.search("", SearchOptions::default());
            idx.sort_hits_mixed(&mut expected, SortKey::Name, descending, &|_| None, None, mix);
            // From a different starting order and from a part of the entries.
            for part in [0usize, 1, 3] {
                let mut want: Vec<u32> = expected.iter().copied().skip(part).collect();
                let mut got = want.clone();
                got.reverse();
                order.sort(&idx, &mut got, descending, mix);
                idx.sort_hits_mixed(&mut want, SortKey::Name, descending, &|_| None, None, mix);
                assert_eq!(got, want, "descending {descending}, mix {mix}, skipping {part}");
            }
        }
    }

    #[test]
    fn a_few_names_among_many_land_where_a_full_sort_puts_them() {
        use crate::{Change, IndexBuilder, Perm, Stamps};
        let mut b = IndexBuilder::new();
        let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
        for i in 0..3000u32 {
            b.push(format!("file{:04}.txt", (i * 7919) % 3000).as_bytes(), root, 1, 1, 0).unwrap();
        }
        let idx = b.build();
        let mut order = idx.name_order();
        let up = |name: &str| Change::Upsert {
            path: format!("/{name}").into_bytes(),
            size: 0,
            mtime: 0,
            flags: 0,
            perm: Perm::OPEN,
            stamps: Stamps::default(),
        };
        let before = idx.len();
        let (idx, _) = idx.apply(&[up("a"), up("file0100.txt.bak"), up("zz"), up("file1500.txt")]);
        order.insert(&idx, &(before as u32..idx.len() as u32).collect::<Vec<_>>());
        assert_eq!(order, idx.name_order());
    }

    #[test]
    fn a_mount_replaced_gives_the_order_a_full_sort_gives() {
        use crate::{Change, IndexBuilder};
        let idx = sample();
        let order = idx.name_order();
        // Take a folder out (and what is in it), keep the rest, then put other entries in after: what a per-mount
        // rescan does.
        let (rest, _) = idx.apply(&[Change::Remove { path: b"/Docs".to_vec() }]);
        let (compacted, map) = rest.compact_with_map();
        assert!(map.iter().filter(|&&n| n == NO_PARENT).count() >= 5);
        let kept = compacted.len();
        let mut fresh = IndexBuilder::new();
        let top = fresh.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
        let docs = fresh.push(b"Docs", top, 0, 5, FLAG_DIR).unwrap();
        for name in ["zebra.TXT", "Apple.c", "apple.c", "inner.c", "10", "9", "Ärger.rs"] {
            fresh.push(name.as_bytes(), docs, 1, 1, 0).unwrap();
        }
        let fresh = fresh.build();
        let mut b = IndexBuilder::new();
        b.append(&compacted).unwrap();
        b.append(&fresh).unwrap();
        let merged = b.build();
        let got = order.replaced(&merged, &map, kept);
        let want = merged.name_order();
        assert_eq!(got.order, want.order);
        assert_eq!(got.rank, want.rank);
        assert!(got.fits(merged.len()));
        // Nothing added: the kept part alone.
        let alone = order.replaced(&compacted, &map, kept);
        assert_eq!(alone.order, compacted.name_order().order);
        assert!(alone.heap_bytes() >= compacted.len() * 8);
    }

    #[test]
    fn inserted_names_land_where_a_full_sort_puts_them() {
        use crate::{Change, Perm, Stamps};
        let idx = sample();
        let before = idx.len();
        let mut order = idx.name_order();
        let up = |name: &str| Change::Upsert {
            path: format!("/{name}").into_bytes(),
            size: 0,
            mtime: 0,
            flags: 0,
            perm: Perm::OPEN,
            stamps: Stamps::default(),
        };
        // The same entries added to the index and to its order, one entry at a time and together.
        let (idx, _) = idx.apply(&[up("aa"), up("z10"), up("z2")]);
        let added: Vec<u32> = (before as u32..idx.len() as u32).collect();
        order.insert(&idx, &added);
        let want = idx.name_order();
        assert_eq!(order.order, want.order);
        assert_eq!(order.rank, want.rank);
        assert!(order.fits(idx.len()));
        // An id the order already has changes nothing.
        let copy = order.order.clone();
        order.insert(&idx, &[0, 1]);
        assert_eq!(order.order, copy);
    }

    #[test]
    fn a_broad_list_is_picked_out_of_the_name_order() {
        let mut b = IndexBuilder::new();
        let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
        for i in 0..50_000u32 {
            let flags = if i % 7 == 0 { FLAG_DIR } else { 0 };
            b.push(format!("n{}", i.wrapping_mul(2_654_435_761) % 30_000).as_bytes(), root, 1, 1, flags)
                .unwrap();
        }
        let idx = b.build();
        let order = idx.name_order();
        for every in [1, 2] {
            let hits: Vec<u32> = (0..idx.len() as u32).filter(|id| id % every == 0).collect();
            for (descending, mix) in [(false, false), (true, false), (false, true), (true, true)] {
                let (mut got, mut want) = (hits.clone(), hits.clone());
                assert!(order.sort_top(&idx, &mut got, descending, mix, Some(100)), "the whole list at once");
                idx.sort_hits_mixed(&mut want, SortKey::Name, descending, &|_| None, None, mix);
                assert!(got == want, "every {every}, descending {descending}, mix {mix}");
            }
        }
    }

    #[test]
    fn a_kept_name_order_is_read_back_only_for_its_index() {
        let dir = std::env::temp_dir().join(format!("everywhere-name-order-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let (db, kept) = (dir.join("index.db"), dir.join("index.names"));
        let idx = sample();
        let order = idx.name_order();
        idx.save(&db).unwrap();
        order.save(&kept, &db).unwrap();
        assert_eq!(NameOrder::load(&kept, &db, idx.len()), Some(order.clone()));
        assert_eq!(NameOrder::load(&kept, &db, idx.len() + 1), None, "of another number of entries");
        // Well kept, but with an entry twice.
        let mut twice = order.clone();
        twice.order[0] = twice.order[1];
        twice.save(&kept, &db).unwrap();
        assert_eq!(NameOrder::load(&kept, &db, idx.len()), None);
        order.save(&kept, &db).unwrap();
        std::fs::write(&db, b"another index").unwrap();
        assert_eq!(NameOrder::load(&kept, &db, idx.len()), None, "the index was written again since");
        std::fs::remove_dir_all(dir).unwrap();
    }

    #[test]
    fn a_partial_name_order_is_the_start_of_the_whole_order() {
        let idx = sample();
        let order = idx.name_order();
        let all: Vec<u32> = (0..idx.len() as u32).collect();
        for descending in [false, true] {
            let mut full = all.clone();
            order.sort(&idx, &mut full, descending, true);
            for top in 0..=all.len() {
                let mut part = all.clone();
                let complete = order.sort_top(&idx, &mut part, descending, true, Some(top));
                assert_eq!(complete, top >= all.len());
                assert_eq!(part[..top], full[..top]);
                // The rest are still the other hits, none lost or repeated, so a later call can order further.
                let (mut kept, mut every) = (part.clone(), all.clone());
                kept.sort_unstable();
                every.sort_unstable();
                assert_eq!(kept, every, "ordering the first {top} keeps every hit");
            }
        }
    }

    #[test]
    #[ignore = "timing: run by hand, in release"]
    fn benchmark_the_name_order_against_the_comparison_sort() {
        use crate::{Change, Perm, Stamps};
        let mut b = IndexBuilder::with_capacity(400_000, 8 << 20);
        let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
        for i in 0..400_000u32 {
            b.push(format!("file{i:07}.dat").as_bytes(), root, u64::from(i), 0, 0).unwrap();
        }
        let idx = b.build();
        let mut hits = idx.search("", SearchOptions::default());
        let started = std::time::Instant::now();
        idx.sort_hits_mixed(&mut hits, SortKey::Name, false, &|_| None, None, false);
        let compared = started.elapsed();
        let started = std::time::Instant::now();
        let mut order = idx.name_order();
        let built = started.elapsed();
        let started = std::time::Instant::now();
        order.sort(&idx, &mut hits, false, false);
        let prepared = started.elapsed();
        // A hundred new entries, merged into the order the way the service does after changes.
        let before = idx.len();
        let ups: Vec<Change> = (0..100)
            .map(|i| Change::Upsert {
                path: format!("/new{i:03}.dat").into_bytes(),
                size: 0,
                mtime: 0,
                flags: 0,
                perm: Perm::OPEN,
                stamps: Stamps::default(),
            })
            .collect();
        let (extended, _) = idx.apply(&ups);
        let added: Vec<u32> = (before as u32..extended.len() as u32).collect();
        let started = std::time::Instant::now();
        order.insert(&extended, &added);
        let inserted = started.elapsed();
        eprintln!(
            "400k hits: comparison {compared:?}, prepared order {prepared:?}; building it {built:?}, \
             inserting 100 names {inserted:?}"
        );
    }

    #[test]
    fn mixing_files_and_folders_puts_them_in_one_order() {
        let idx = sample();
        let pos = |ids: &[u32], id: u32| ids.iter().position(|&x| x == id).unwrap();
        let mut ids = idx.search("", SearchOptions::default());
        idx.sort_hits(&mut ids, SortKey::Name, false);
        assert!(pos(&ids, 2) < pos(&ids, 4), "folders first: apps before Apple.c");
        idx.sort_hits_mixed(&mut ids, SortKey::Name, false, &|_| None, None, true);
        assert!(pos(&ids, 4) < pos(&ids, 2), "mixed: Apple.c before apps");
    }

    #[test]
    fn size_sort_groups_files_ahead_of_folder_totals_when_descending() {
        let idx = sample();
        let totals = idx.folder_totals();
        for descending in [false, true] {
            for multi in [false, true] {
                let mut ids = idx.search("", SearchOptions::default());
                if multi {
                    idx.sort_hits_multi(
                        &mut ids,
                        &[(SortKey::Size, descending), (SortKey::Name, false)],
                        false,
                        Some(&totals),
                    )
                    .unwrap();
                } else {
                    idx.sort_hits_mixed(&mut ids, SortKey::Size, descending, &|_| None, Some(&totals), false);
                }
                let split = ids.iter().position(|&id| idx.is_dir(id) == descending).unwrap();
                assert!(ids[..split].iter().all(|&id| idx.is_dir(id) != descending));
                assert!(ids[split..].iter().all(|&id| idx.is_dir(id) == descending));
                for group in [&ids[..split], &ids[split..]] {
                    assert!(group.windows(2).all(|w| if descending {
                        totals.at(w[0] as usize) >= totals.at(w[1] as usize)
                    } else {
                        totals.at(w[0] as usize) <= totals.at(w[1] as usize)
                    }));
                }
                if multi {
                    idx.sort_hits_multi(&mut ids, &[(SortKey::Size, descending)], true, Some(&totals))
                        .unwrap();
                } else {
                    idx.sort_hits_mixed(&mut ids, SortKey::Size, descending, &|_| None, Some(&totals), true);
                }
                assert!(ids.windows(2).all(|w| if descending {
                    totals.at(w[0] as usize) >= totals.at(w[1] as usize)
                } else {
                    totals.at(w[0] as usize) <= totals.at(w[1] as usize)
                }));
            }
        }
    }

    #[test]
    fn several_keys_break_ties_in_turn() {
        let idx = sample();
        let pos = |ids: &[u32], id: u32| ids.iter().position(|&x| x == id).unwrap();
        let mut ids = idx.search("", SearchOptions::default());
        // Size, then name: the two 10-byte... entries (Apple.c, archive.tar.gz) stay in name order.
        idx.sort_hits_multi(&mut ids, &[(SortKey::Size, false), (SortKey::Name, true)], true, None).unwrap();
        let sizes: Vec<u64> = ids.iter().map(|&i| idx.size(i)).collect();
        assert!(sizes.windows(2).all(|w| w[0] <= w[1]), "{sizes:?}");
        assert!(pos(&ids, 7) < pos(&ids, 4), "equal sizes: the second key (name, descending) decides");
        idx.sort_hits_multi(&mut ids, &[(SortKey::Size, false), (SortKey::Name, false)], true, None).unwrap();
        assert!(pos(&ids, 4) < pos(&ids, 7));
        // Extension first, with folders first, then size descending.
        idx.sort_hits_multi(&mut ids, &[(SortKey::Extension, false), (SortKey::Size, true)], false, None)
            .unwrap();
        assert!(idx.is_dir(ids[0]));
        assert_eq!(
            idx.sort_hits_multi(&mut ids, &[(SortKey::Title, false)], false, None),
            Err(SortKey::Title)
        );
    }

    #[test]
    fn a_random_sort_keeps_every_entry_and_is_not_always_the_same_order() {
        let idx = sample();
        let mut plain = sorted(&idx, SortKey::Name, false);
        let mut seen = std::collections::HashSet::new();
        for _ in 0..20 {
            let r = sorted(&idx, SortKey::Random, false);
            let mut again = r.clone();
            again.sort_unstable();
            plain.sort_unstable();
            assert_eq!(again, plain, "the same entries");
            seen.insert(r);
            std::thread::sleep(std::time::Duration::from_micros(50));
        }
        assert!(seen.len() > 1, "a new order for a new search");
        assert_eq!(SortKey::from_code(SortKey::Random.code()), Some(SortKey::Random));
        assert_eq!(SortKey::from_name("random"), Some(SortKey::Random));
    }

    #[test]
    fn numbers_from_the_file_system_sort_with_names_breaking_ties() {
        let idx = sample();
        // Entry numbers 3 to 7 stand for files: 4 and 6 share a value, as do 3 and 7.
        let value = |id: u32| match id {
            3 | 7 => 10,
            4 | 6 => 20,
            _ => 5,
        };
        let names = |ids: &[u32]| {
            ids.iter().map(|&i| String::from_utf8_lossy(idx.name(i)).into_owned()).collect::<Vec<_>>()
        };
        let mut ids = vec![3, 4, 5, 6, 7];
        idx.sort_hits_by_value(&mut ids, &value, false, None);
        assert_eq!(names(&ids), ["banana", "archive.tar.gz", "zebra.TXT", "Apple.c", "Ärger.rs"]);
        idx.sort_hits_by_value(&mut ids, &value, true, None);
        assert_eq!(names(&ids), ["Ärger.rs", "Apple.c", "zebra.TXT", "archive.tar.gz", "banana"]);
        assert_eq!(SortKey::from_name("size-on-disk"), Some(SortKey::SizeOnDisk));
        assert_eq!(SortKey::from_code(SortKey::HardLinkCount.code()), Some(SortKey::HardLinkCount));
    }

    #[test]
    fn orders() {
        let idx = sample();
        // Folders first (apps, Docs, sub, and the root, whose name "/" sorts first), then files.
        // Accents do not count: "ärger.rs" sorts as "arger.rs", after "archive.tar.gz".
        assert_eq!(sorted(&idx, SortKey::Name, false), [0, 2, 1, 8, 4, 7, 6, 5, 9, 3]);
        assert_eq!(sorted(&idx, SortKey::Name, true), [3, 9, 5, 6, 7, 4, 8, 1, 2, 0]);
        // Size, ties by name; folders are size 0.
        assert_eq!(sorted(&idx, SortKey::Size, false), [0, 2, 1, 8, 9, 4, 7, 5, 3, 6]);
        assert_eq!(sorted(&idx, SortKey::Modified, false), [0, 3, 5, 4, 7, 6, 1, 9, 8, 2]);
        // By extension: folders first (no extension), then none, c, gz, rs, TXT.
        assert_eq!(sorted(&idx, SortKey::Extension, false), [0, 2, 1, 8, 5, 4, 9, 7, 6, 3]);
        // By folder: "" (the root itself), "/" (entries directly in it), "/docs", "/docs/sub", "/apps"...
        let by_path = sorted(&idx, SortKey::Path, false);
        assert_eq!(by_path[0], 0);
        let pos = |id: u32| by_path.iter().position(|&x| x == id).unwrap();
        assert!(pos(2) < pos(4) && pos(1) < pos(4), "folders in the root come before what is inside docs");
        assert!(pos(2) < pos(1) || pos(1) < pos(2));
        // Everything in apps comes before everything in docs, since "/apps" < "/docs".
        assert!(pos(6) < pos(4) && pos(7) < pos(3) && pos(3) < pos(9));
    }

    #[test]
    fn natural_numbers_and_accents() {
        let mut b = IndexBuilder::new();
        let names = [
            "file10.txt",
            "file2.txt",
            "File1.txt",
            "file02.txt",
            "Zürich",
            "zebra",
            "Ärger",
            "apple",
            "Äpfel",
            "arg",
            "ecole",
            "école",
            "Écu",
            "img9",
            "img10",
            "img1000",
            "img99",
            "a1b",
            "a10b",
            "a2b",
        ];
        for n in names {
            b.push(n.as_bytes(), NO_PARENT, 0, 0, 0).unwrap();
        }
        let idx = b.build();
        let mut ids = idx.search("", SearchOptions::default());
        idx.sort_hits(&mut ids, SortKey::Name, false);
        let got: Vec<String> =
            ids.iter().map(|&id| String::from_utf8_lossy(idx.name(id)).into_owned()).collect();
        assert_eq!(
            got,
            [
                "a1b",
                "a2b",
                "a10b",
                "Äpfel",
                "apple",
                "arg",
                "Ärger",
                "ecole",
                "école",
                "Écu",
                "File1.txt",
                "file02.txt",
                "file2.txt",
                "file10.txt",
                "img9",
                "img10",
                "img99",
                "img1000",
                "zebra",
                "Zürich"
            ]
        );
    }

    /// Everything 1.5.0.1404a sorted `a<char>b.txt` for every character a Windows name can hold in the
    /// order below; `-` and `'` land before `B` because Everything ignores them, so both have the key of
    /// `ab` and fall back to the code point. This is the evidence behind `rank` and `collate_cmp`.
    #[test]
    fn name_order_matches_the_character_order_measured_against_everything() {
        let mut b = IndexBuilder::new();
        let expected = [
            " ", "!", "#", "$", "%", "&", "(", ")", ",", ".", ";", "@", "[", "]", "^", "_", "`", "{", "}",
            "~", "+", "=", "0", "1", "2", "3", "4", "5", "6", "7", "8", "9", "A", "'", "-", "B", "C", "D",
            "E", "F", "G", "H", "I", "J", "K", "L", "M", "N", "O", "P", "Q", "R", "S", "T", "U", "V", "W",
            "X", "Y", "Z",
        ];
        for ch in expected {
            b.push(format!("a{ch}b.txt").as_bytes(), NO_PARENT, 0, 0, 0).unwrap();
        }
        let idx = b.build();
        let mut ids = idx.search("", SearchOptions::default());
        idx.sort_hits(&mut ids, SortKey::Name, false);
        let got: Vec<String> = ids
            .iter()
            .map(|&id| {
                let name = String::from_utf8_lossy(idx.name(id)).into_owned();
                name[1..2].to_owned()
            })
            .collect();
        assert_eq!(got, expected.map(str::to_owned).to_vec());
    }

    /// The name-order failures the Windows differential found, in the order Everything answered them:
    /// `_` before digits and digits as numbers (`_Shared` first), and `_` before a digit-only name
    /// (`__pycache__` before `0`).
    #[test]
    fn name_order_agrees_with_the_differential_rows() {
        let mut b = IndexBuilder::new();
        for name in [
            "_Shared",
            "3ware.inf_amd64_408ceed6ec8ab6cd",
            "1394.inf_amd64_ff5c4e8141fc4520",
            "61883.inf_amd64_9b37c5172d1526af",
            "acpi.inf_amd64_0e85cc129968ed32",
            "__pycache__",
            "0",
            "0a",
            "1b",
        ] {
            b.push(name.as_bytes(), NO_PARENT, 0, 0, 0).unwrap();
        }
        let idx = b.build();
        let mut ids = idx.search("", SearchOptions::default());
        idx.sort_hits(&mut ids, SortKey::Name, false);
        let got: Vec<String> =
            ids.iter().map(|&id| String::from_utf8_lossy(idx.name(id)).into_owned()).collect();
        assert_eq!(
            got,
            [
                "__pycache__",
                "_Shared",
                "0",
                "0a",
                "1b",
                "3ware.inf_amd64_408ceed6ec8ab6cd",
                "1394.inf_amd64_ff5c4e8141fc4520",
                "61883.inf_amd64_9b37c5172d1526af",
                "acpi.inf_amd64_0e85cc129968ed32",
            ]
        );
    }

    /// Names that differ only in case sort by the path of their folders, as Everything 1.5a showed for `photo.jpg` in
    /// five folders; descending is the exact reverse.
    #[test]
    fn equal_names_sort_by_their_folders() {
        let mut b = IndexBuilder::new();
        let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
        let mut ids = Vec::new();
        // Folders added out of path order, so that entry order cannot be what puts them right.
        for (folder, name) in [
            ("k3", "photo.JPG"),
            ("k1", "photo.jpg"),
            ("k4", "pHoto.jpg"),
            ("k0", "PHOTO.jpg"),
            ("k2", "Photo.JPG"),
        ] {
            let dir = b.push(folder.as_bytes(), root, 0, 0, FLAG_DIR).unwrap();
            ids.push(b.push(name.as_bytes(), dir, 1, 0, 0).unwrap());
        }
        let idx = b.build();
        let folder = |id: u32| String::from_utf8_lossy(idx.name(idx.parent(id).unwrap())).into_owned();
        let mut up = ids.clone();
        idx.sort_hits(&mut up, SortKey::Name, false);
        assert_eq!(up.iter().map(|&id| folder(id)).collect::<Vec<_>>(), ["k0", "k1", "k2", "k3", "k4"]);
        let mut down = ids.clone();
        idx.sort_hits(&mut down, SortKey::Name, true);
        assert_eq!(down.iter().map(|&id| folder(id)).collect::<Vec<_>>(), ["k4", "k3", "k2", "k1", "k0"]);
        // The same in the name order kept for a whole index.
        let mut ranked = ids.clone();
        idx.name_order().sort(&idx, &mut ranked, false, true);
        assert_eq!(ranked, up);
    }

    /// The weighted order with stand-in weights: a letter weighs its ASCII lower case, `-` and `'` nothing, other
    /// letters (after the compatibility mapping) their code point after the ASCII ones; digits of any script are numbers.
    #[test]
    fn platform_weights_expand_compatibility_forms_and_read_numbers() {
        use Ordering::{Equal, Greater, Less};
        let weights = |text: &str| -> Option<Vec<u8>> {
            let c = text.chars().next()?;
            Some(match c {
                '-' | '\'' => Vec::new(),
                '0'..='9' => vec![0x10, c as u8],
                c if c.is_ascii() => vec![0x20, c.to_ascii_lowercase() as u8],
                '\u{e4}' => vec![0x20, b'a'],
                c => vec![0x30, (c as u32 >> 8) as u8, c as u32 as u8],
            })
        };
        let fold = |text: &str| -> Option<String> {
            Some(
                text.chars()
                    .map(|c| match c {
                        '\u{663}' => '3',
                        '\u{b2}' => '2',
                        '\u{2460}' => '1',
                        c => c,
                    })
                    .collect(),
            )
        };
        let w = CharWeights::build(&weights, &fold);
        let cmp = |a: &str, b: &str| w.compare(a.as_bytes(), b.as_bytes());
        // Accents weigh as their letter: equal, for the callers' code point tie break.
        assert_eq!(cmp("\u{e4}rger", "arger"), Equal);
        // Hyphens, apostrophes and typographic apostrophes are ignored; typographic double quotes are plain ones.
        assert_eq!(cmp("a-b", "ab"), Equal);
        assert_eq!(cmp("a\u{2019}b", "ab"), Equal);
        assert_eq!(cmp("a\u{201c}b", "a\"b"), Equal);
        // The micro sign is the Greek letter; digits Windows folds (`²`, `①`, `٣`) are numbers.
        assert_eq!(cmp("a\u{b5}b", "a\u{3bc}b"), Equal);
        assert_eq!(cmp("x\u{b2}", "x2"), Equal);
        assert_eq!(cmp("x\u{b2}", "x10"), Less);
        assert_eq!(cmp("x\u{663}", "x10"), Less);
        assert_eq!(cmp("x\u{663}", "x2"), Greater);
        assert_eq!(cmp("\u{2460}", "123"), Less);
        // Numbers before letters, by value, more leading zeros first.
        assert_eq!(cmp("a0b", "aab"), Less);
        assert_eq!(cmp("a9", "a10"), Less);
        assert_eq!(cmp("a00", "a0"), Less);
        // Beyond the Basic Multilingual Plane: after everything.
        assert_eq!(cmp("a\u{1f600}b", "a\u{4e2d}b"), Greater);
        assert_eq!(cmp("ab", "abc"), Less);
    }

    #[test]
    fn natural_comparison_edge_cases() {
        use std::cmp::Ordering::{Equal, Greater, Less};
        assert_eq!(collate_cmp(b"", b""), Equal);
        assert_eq!(collate_cmp(b"a", b""), Greater);
        assert_eq!(collate_cmp(b"a9", b"a10"), Less);
        assert_eq!(collate_cmp(b"a009", b"a10"), Less);
        // Equal numbers put the run with more leading zeros (the longer written one) first.
        assert_eq!(collate_cmp(b"a010", b"a10"), Less);
        assert_eq!(collate_cmp(b"a0", b"a00"), Greater);
        assert_eq!(collate_cmp(b"a02", b"a002"), Greater);
        assert_eq!(collate_cmp(b"1a", b"a1"), Less);
        assert_eq!(collate_cmp(b"x99999999999999999999999", b"x100000000000000000000000"), Less);
        assert_eq!(collate_cmp(b"abc", b"abd"), Less);
        assert_eq!(collate_cmp(b"ab1", b"ab"), Greater);
    }

    /// Everything 1.5.0.1404a sorted these names in this order: numbers by value, and equal numbers by
    /// how they are written with more leading zeros first. Measured, not assumed.
    #[test]
    fn equal_numbers_put_more_leading_zeros_first() {
        let mut b = IndexBuilder::new();
        let expected = [
            "000",
            "00",
            "0",
            "001",
            "01",
            "1",
            "0000000003-0000000000.log",
            "000003.log",
            "a000",
            "a00",
            "a0",
            "a001b",
            "a01a",
            "a01b",
            "a1a",
        ];
        for name in expected {
            b.push(name.as_bytes(), NO_PARENT, 0, 0, 0).unwrap();
        }
        let idx = b.build();
        let mut ids = idx.search("", SearchOptions::default());
        idx.sort_hits(&mut ids, SortKey::Name, false);
        let got: Vec<String> =
            ids.iter().map(|&id| String::from_utf8_lossy(idx.name(id)).into_owned()).collect();
        assert_eq!(got, expected);
    }

    #[test]
    fn additional_media_sort_keys_use_values_and_keep_wire_codes() {
        let mut builder = crate::IndexBuilder::new();
        for name in [b"a".as_slice(), b"b", b"c"] {
            builder.push(name, NO_PARENT, 0, 0, 0).unwrap();
        }
        let index = builder.build();
        let props = [
            Props {
                album_artist: Some("Z".into()),
                comment: Some("Z".into()),
                camera_maker: Some("Z".into()),
                camera_model: Some("Z".into()),
                audio_format: Some("Z".into()),
                sample_rate: 48000,
                channels: 6,
                bits_per_sample: 24,
                bit_depth: 32,
                date_taken: 200,
                iso_speed: 200,
                f_stop: 200,
                focal_length: 200,
                exposure_us: 200,
                lens_model: Some("Z".into()),
                latitude: -100,
                longitude: 200,
                altitude: 200,
                video_format: Some("Z".into()),
                frame_rate: 200,
                frame_count: 200,
                video_tracks: 200,
                audio_tracks: 200,
                authors: Some("Z".into()),
                last_author: Some("Z".into()),
                company: Some("Z".into()),
                page_count: 200,
                slide_count: 200,
                word_count: 200,
                line_count: 200,
                orientation: Some("Z".into()),
                subject: Some("Z".into()),
                keywords: Some("Z".into()),
                category: Some("Z".into()),
                video_bitrate: 200,
                ..Props::default()
            },
            Props {
                album_artist: Some("A".into()),
                comment: Some("A".into()),
                camera_maker: Some("A".into()),
                camera_model: Some("A".into()),
                audio_format: Some("A".into()),
                sample_rate: 44100,
                channels: 2,
                bits_per_sample: 16,
                bit_depth: 24,
                date_taken: 100,
                iso_speed: 100,
                f_stop: 100,
                focal_length: 100,
                exposure_us: 100,
                lens_model: Some("A".into()),
                latitude: -200,
                longitude: 100,
                altitude: 100,
                video_format: Some("A".into()),
                frame_rate: 100,
                frame_count: 100,
                video_tracks: 100,
                audio_tracks: 100,
                authors: Some("A".into()),
                last_author: Some("A".into()),
                company: Some("A".into()),
                page_count: 100,
                slide_count: 100,
                word_count: 100,
                line_count: 100,
                orientation: Some("A".into()),
                subject: Some("A".into()),
                keywords: Some("A".into()),
                category: Some("A".into()),
                video_bitrate: 100,
                ..Props::default()
            },
        ];
        assert_eq!(SortKey::Random.code(), 25);
        for code in 26..=60 {
            let key = SortKey::from_code(code).unwrap();
            assert_eq!(key.code(), code);
            assert!(!key.is_plain());
            let mut ids = vec![0, 1, 2];
            index.sort_hits_props(&mut ids, key, false, &|id| props.get(id as usize).map(Into::into));
            assert_eq!(ids, [2, 1, 0], "{key:?}");
            index.sort_hits_props(&mut ids, key, true, &|id| props.get(id as usize).map(Into::into));
            assert_eq!(ids, [0, 1, 2], "{key:?}");
        }
    }

    #[test]
    fn properties_order_what_the_caller_may_read() {
        use crate::IndexBuilder;
        use crate::props::Props;
        let mut b = IndexBuilder::new();
        let ids: Vec<u32> = ["a.mp3", "b.mp3", "c.mp3", "d.mp3"]
            .iter()
            .map(|n| b.push(n.as_bytes(), NO_PARENT, 0, 0, 0).unwrap())
            .collect();
        let idx = b.build();
        let data = [
            Props {
                title: Some("Zebra".into()),
                year: 1999,
                mood: Some("calm".into()),
                beats_per_minute: 90,
                ..Props::default()
            },
            Props {
                title: Some("apple".into()),
                year: 2005,
                mood: Some("Angry".into()),
                beats_per_minute: 140,
                ..Props::default()
            },
            Props { title: Some("Mango 10".into()), year: 1980, beats_per_minute: 60, ..Props::default() },
        ];
        // d.mp3 has no properties, or ones the caller may not read.
        let get = |id: u32| data.get(id as usize).map(PropsRef::from);
        let sorted = |key, desc| {
            let mut v = ids.clone();
            idx.sort_hits_props(&mut v, key, desc, &get);
            v
        };
        assert_eq!(sorted(SortKey::Year, false), [3, 2, 0, 1]);
        assert_eq!(sorted(SortKey::Year, true), [1, 0, 2, 3]);
        assert_eq!(sorted(SortKey::Title, false), [3, 1, 2, 0]); // missing first, then apple, Mango, Zebra
        // The keys appended for the reader's other properties: text without case, numbers by value.
        assert_eq!(sorted(SortKey::Mood, false), [2, 3, 1, 0]); // missing (by name), then Angry, calm
        assert_eq!(sorted(SortKey::BeatsPerMinute, true), [1, 0, 2, 3]);
        // Without any properties the order falls back to the names.
        let mut v = ids.clone();
        idx.sort_hits(&mut v, SortKey::Year, false);
        assert_eq!(v, [0, 1, 2, 3]);
    }

    #[test]
    fn wire_codes() {
        for k in [SortKey::Name, SortKey::Path, SortKey::Size, SortKey::Modified, SortKey::Extension] {
            assert_eq!(SortKey::from_code(k.code()), Some(k));
        }
        for code in 0..=107 {
            assert_eq!(SortKey::from_code(code).map(SortKey::code), Some(code));
        }
        assert_eq!(SortKey::from_code(107), Some(SortKey::NameLength));
        assert_eq!(SortKey::from_code(108), None);
        // The reader's other properties keep codes 68 to 102, by the names their search functions have.
        assert_eq!(SortKey::from_code(68), Some(SortKey::TotalBitrate));
        assert_eq!(SortKey::from_code(102), Some(SortKey::SignatureName));
        assert_eq!(SortKey::from_code(104), Some(SortKey::To));
        for (key, name, _) in EXTRA {
            assert_eq!(SortKey::from_name(name), Some(key));
            assert!(!key.is_plain());
        }
        // The tag sorts appended after ParentFileId keep codes 62 to 67 and their names.
        for (code, name, key) in [
            (62, "composer", SortKey::Composer),
            (63, "conductor", SortKey::Conductor),
            (64, "copyright", SortKey::Copyright),
            (65, "description", SortKey::Description),
            (66, "encoded-by", SortKey::EncodedBy),
            (67, "publisher", SortKey::Publisher),
        ] {
            assert_eq!(SortKey::from_code(code), Some(key));
            assert_eq!(SortKey::from_name(name), Some(key));
            assert!(!key.is_plain());
        }
        assert_eq!(SortKey::from_name("DM"), Some(SortKey::Modified));
        assert_eq!(SortKey::from_name("nope"), None);
    }

    /// The short beginnings names are first sorted by never say anything else than the names.
    #[test]
    fn name_beginnings_compare_as_the_names() {
        let mut seed = 7u64;
        let mut next = |below: usize| {
            seed = seed.wrapping_mul(6364136223846793005).wrapping_add(1442695040888963407);
            (seed >> 33) as usize % below
        };
        const PARTS: [&str; 18] = [
            "a", "b", "z", "0", "00", "1", "9", "10", "-", "'", "_", ".", " ", "~", "\u{1}", "\u{7f}", "x1",
            "=",
        ];
        let mut names: Vec<String> =
            (0..3000).map(|_| (0..next(9)).map(|_| PARTS[next(PARTS.len())]).collect()).collect();
        for digits in [253, 254, 255, 256, 300] {
            names.push("7".repeat(digits));
            names.push("0".repeat(digits));
            names.push(format!("{}8", "0".repeat(digits)));
        }
        let mut told = 0;
        for (i, a) in names.iter().enumerate() {
            for b in names.iter().skip(i % 7).step_by(7) {
                let (a, b) = (a.as_bytes(), b.as_bytes());
                let short = name_start(a).cmp(&name_start(b));
                told += usize::from(short != Ordering::Equal);
                assert!(short == Ordering::Equal || short == collate_cmp(a, b), "{a:?} {b:?}");
            }
        }
        assert!(told > 1_000_000, "{told}");
    }

    /// Names with and without other characters than ASCII's, put in order apart, come together as the comparison has them.
    #[test]
    fn the_name_order_is_the_one_of_the_comparison() {
        let mut b = crate::IndexBuilder::new();
        let root = b.push(b"/", crate::NO_PARENT, 0, 1, crate::FLAG_DIR).unwrap();
        for folder in ["b", "a", "é", "10", "9"] {
            let folder = b.push(folder.as_bytes(), root, 0, 1, crate::FLAG_DIR).unwrap();
            for name in [
                "eb",
                "éa",
                "ea",
                "E-a",
                "z",
                "ñ",
                "file 10",
                "file 9",
                "file 09",
                "a long name 1",
                "a long name 2",
                "日本",
            ] {
                b.push(name.as_bytes(), folder, 0, 1, 0).unwrap();
            }
        }
        let index = b.build();
        let mut want: Vec<u32> = (0..index.len() as u32).collect();
        want.sort_by(|&a, &b| index.name_order_cmp(a, b));
        assert_eq!(index.name_order().order, want);
    }
}
