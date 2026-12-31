//! Media and image properties read from file contents: tags (artist, album, title, genre,
//! track, year, comment), audio and video facts (length, bitrate, sample rate, channels,
//! dimensions) and a few EXIF fields (camera, date taken).
//!
//! The parsers read untrusted files, so each is bounded: it reads at most a few megabytes
//! from the start (and sometimes the end) of the file, never allocates from a length the
//! file declares without checking it against the file's size and a fixed cap, never recurses
//! deeply and never loops without a counter. A file that does not parse gives `None`.

mod audio;
mod docs;
mod image;
mod mail;
pub mod marks;
mod matroska;
pub mod metadata;
mod mp4;
mod packed;
mod pe;
pub mod rules;
mod sidecars;
pub mod sources;
mod store;

use packed::read;
pub use packed::{PackedRef, PropsRef};
pub use sidecars::{SidecarIo, Sidecars};
pub use store::{PropSource, PropStore};

use crate::source::ReadAt;

/// Largest piece of a file any parser reads in one go.
const MAX_READ: usize = 8 << 20;

/// What was found in one file, plus the file's size and write time when it was read, which
/// tell a later look whether the record is stale.
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct Props {
    pub size: u64,
    /// `Index::content_date` of the file when they were read.
    pub mtime: i64,
    pub title: Option<Box<str>>,
    pub artist: Option<Box<str>>,
    pub album: Option<Box<str>>,
    pub album_artist: Option<Box<str>>,
    pub genre: Option<Box<str>>,
    pub comment: Option<Box<str>>,
    pub camera_maker: Option<Box<str>>,
    pub camera_model: Option<Box<str>>,
    pub audio_format: Option<Box<str>>,
    pub lens_model: Option<Box<str>>,
    /// The video codec, such as `H.264`.
    pub video_format: Option<Box<str>>,
    pub authors: Option<Box<str>>,
    pub last_author: Option<Box<str>>,
    pub company: Option<Box<str>>,
    pub orientation: Option<Box<str>>,
    pub subject: Option<Box<str>>,
    pub keywords: Option<Box<str>>,
    pub category: Option<Box<str>>,
    /// Track number; 0 when absent.
    pub track: u32,
    pub year: u32,
    pub length_ms: u64,
    /// Kilobits per second of the audio stream; 0 when unknown.
    pub audio_bitrate: u32,
    pub sample_rate: u32,
    pub channels: u8,
    pub bits_per_sample: u8,
    pub width: u32,
    pub height: u32,
    /// Bits per pixel.
    pub bit_depth: u8,
    /// When a photo was taken, as a FILETIME read as if the camera's clock were UTC; 0 when absent.
    pub date_taken: i64,
    /// ISO speed.
    pub iso_speed: u32,
    /// The f-number in hundredths (f/1.8 is 180).
    pub f_stop: u32,
    /// Focal length in hundredths of a millimeter.
    pub focal_length: u32,
    /// Exposure time in microseconds.
    pub exposure_us: u32,
    /// Frames per second in thousandths (29.97 is 29970); 0 when unknown.
    pub frame_rate: u32,
    pub frame_count: u32,
    pub video_tracks: u8,
    pub audio_tracks: u8,
    pub page_count: u32,
    pub slide_count: u32,
    pub word_count: u32,
    pub line_count: u32,
    /// Where a photo was taken: millionths of a degree (north and east are positive) and centimeters above sea level.
    pub latitude: i32,
    pub longitude: i32,
    pub altitude: i32,
    /// Video bitrate in kilobits per second; 0 when unknown.
    pub video_bitrate: u32,
    /// Who wrote the work, and who conducted or produced it.
    pub composer: Option<Box<str>>,
    pub conductor: Option<Box<str>>,
    pub copyright: Option<Box<str>>,
    /// A description, kept apart from `comment`.
    pub description: Option<Box<str>>,
    /// The program or person that encoded the file.
    pub encoded_by: Option<Box<str>>,
    pub publisher: Option<Box<str>>,
    /// Dots per inch from the image's own density metadata; 0 when it has none.
    pub horizontal_resolution: u32,
    pub vertical_resolution: u32,
    // Image and media facts read from EXIF, ID3/Vorbis and Matroska tags. Appended after the fields above,
    // in this order, so the properties file version and the wire record grow in one place.
    /// Contrast, saturation, exposure program, flash mode, light source, metering mode and white balance are
    /// the names the manual lists, such as `Normal`, `Aperture Priority` or `Daylight`.
    pub contrast: Option<Box<str>>,
    pub saturation: Option<Box<str>>,
    pub exposure_program: Option<Box<str>>,
    pub flash_mode: Option<Box<str>>,
    pub light_source: Option<Box<str>>,
    pub metering_mode: Option<Box<str>>,
    pub white_balance: Option<Box<str>>,
    /// The EXIF version, such as `0230`.
    pub exif_version: Option<Box<str>>,
    pub initial_key: Option<Box<str>>,
    pub mood: Option<Box<str>>,
    pub period: Option<Box<str>>,
    pub parental_rating: Option<Box<str>>,
    pub part_of_set: Option<Box<str>>,
    pub director: Option<Box<str>>,
    pub writer: Option<Box<str>>,
    pub producer: Option<Box<str>>,
    pub content_status: Option<Box<str>>,
    pub document_content_type: Option<Box<str>>,
    /// The program that made the file, from EXIF or from a document or media tag.
    pub software: Option<Box<str>>,
    /// 35mm-equivalent focal length in millimeters.
    pub focal_length_35mm: u32,
    /// Maximum aperture as the f-number in hundredths (f/2.9 is 290).
    pub max_aperture: u32,
    /// Subject distance in centimeters.
    pub subject_distance: u32,
    pub beats_per_minute: u32,
    /// Brightness and exposure bias in thousandths of the APEX or EV value.
    pub brightness: i32,
    pub exposure_bias: i32,
    /// Encoded and released dates as FILETIME; 0 when absent.
    pub date_encoded: i64,
    pub date_released: i64,
    /// Total editing time in milliseconds.
    pub total_editing_time_ms: u64,
    /// From a program's version resource: `FileVersion` (from the fixed part when it has one).
    pub product_name: Option<Box<str>>,
    pub product_version: Option<Box<str>>,
    pub file_version: Option<Box<str>>,
    pub trademarks: Option<Box<str>>,
    /// The common name of a program's Authenticode signer, and the signature's timestamp as
    /// FILETIME (0 when absent).
    pub signature_name: Option<Box<str>>,
    pub signature_time: i64,
    /// A document's own dates as FILETIME (0 when absent): when its content was created, when it was last printed and
    /// last saved, as its properties say (not the file system's dates).
    pub date_content_created: i64,
    pub date_printed: i64,
    pub date_saved: i64,
    /// An email's From and To headers, and when it was sent (its Date header) and received (the last server's
    /// Received header), as FILETIME.
    pub from: Option<Box<str>>,
    pub to: Option<Box<str>>,
    pub date_sent: i64,
    pub date_received: i64,
    /// Subtitle tracks of a video (Matroska and MP4).
    pub subtitle_tracks: u8,
    /// Windows' rating, 1 to 99 (0: none), given by a `.metadata.efu`.
    pub rating: u8,
    // Read when a search asks (`subtitle:`, `part-of-a-compilation:` on Linux), not kept in the properties file.
    /// The work's subtitle (ID3 TIT3, a Vorbis or Matroska SUBTITLE tag).
    pub subtitle: Option<Box<str>>,
    /// An audio file marked as part of a compilation (ID3 TCMP, MP4 `cpil`, a Vorbis COMPILATION tag).
    pub compilation: bool,
}

/// A property that holds text.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum PropText {
    Title,
    Artist,
    Album,
    AlbumArtist,
    Genre,
    Comment,
    CameraMaker,
    CameraModel,
    AudioFormat,
    LensModel,
    VideoFormat,
    Authors,
    LastAuthor,
    Company,
    Orientation,
    Subject,
    Keywords,
    Category,
    Composer,
    Conductor,
    Copyright,
    Description,
    EncodedBy,
    Publisher,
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
}

impl PropText {
    pub fn get<'a>(self, p: impl Into<PropsRef<'a>>) -> Option<&'a str> {
        let p = match p.into() {
            PropsRef::Whole(p) => p,
            PropsRef::Packed(p) => return p.0.text(self),
        };
        match self {
            PropText::Title => p.title.as_deref(),
            PropText::Artist => p.artist.as_deref(),
            PropText::Album => p.album.as_deref(),
            PropText::AlbumArtist => p.album_artist.as_deref(),
            PropText::Genre => p.genre.as_deref(),
            PropText::Comment => p.comment.as_deref(),
            PropText::CameraMaker => p.camera_maker.as_deref(),
            PropText::CameraModel => p.camera_model.as_deref(),
            PropText::AudioFormat => p.audio_format.as_deref(),
            PropText::LensModel => p.lens_model.as_deref(),
            PropText::VideoFormat => p.video_format.as_deref(),
            PropText::Authors => p.authors.as_deref(),
            PropText::LastAuthor => p.last_author.as_deref(),
            PropText::Company => p.company.as_deref(),
            PropText::Orientation => p.orientation.as_deref(),
            PropText::Subject => p.subject.as_deref(),
            PropText::Keywords => p.keywords.as_deref(),
            PropText::Category => p.category.as_deref(),
            PropText::Composer => p.composer.as_deref(),
            PropText::Conductor => p.conductor.as_deref(),
            PropText::Copyright => p.copyright.as_deref(),
            PropText::Description => p.description.as_deref(),
            PropText::EncodedBy => p.encoded_by.as_deref(),
            PropText::Publisher => p.publisher.as_deref(),
            PropText::Contrast => p.contrast.as_deref(),
            PropText::Saturation => p.saturation.as_deref(),
            PropText::ExposureProgram => p.exposure_program.as_deref(),
            PropText::FlashMode => p.flash_mode.as_deref(),
            PropText::LightSource => p.light_source.as_deref(),
            PropText::MeteringMode => p.metering_mode.as_deref(),
            PropText::WhiteBalance => p.white_balance.as_deref(),
            PropText::ExifVersion => p.exif_version.as_deref(),
            PropText::Software => p.software.as_deref(),
            PropText::InitialKey => p.initial_key.as_deref(),
            PropText::Mood => p.mood.as_deref(),
            PropText::Period => p.period.as_deref(),
            PropText::ParentalRating => p.parental_rating.as_deref(),
            PropText::PartOfSet => p.part_of_set.as_deref(),
            PropText::Director => p.director.as_deref(),
            PropText::Writer => p.writer.as_deref(),
            PropText::Producer => p.producer.as_deref(),
            PropText::ContentStatus => p.content_status.as_deref(),
            PropText::DocumentContentType => p.document_content_type.as_deref(),
            PropText::ProductName => p.product_name.as_deref(),
            PropText::ProductVersion => p.product_version.as_deref(),
            PropText::FileVersion => p.file_version.as_deref(),
            PropText::Trademarks => p.trademarks.as_deref(),
            PropText::SignatureName => p.signature_name.as_deref(),
            PropText::From => p.from.as_deref(),
            PropText::To => p.to.as_deref(),
        }
    }
}

/// A property that is a number.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum PropNum {
    Track,
    Year,
    /// Milliseconds.
    Length,
    AudioBitrate,
    /// Kilobits per second over the whole file, from its size and length.
    TotalBitrate,
    SampleRate,
    Channels,
    BitsPerSample,
    Width,
    Height,
    BitDepth,
    /// FILETIME.
    DateTaken,
    IsoSpeed,
    /// Hundredths.
    FStop,
    /// Hundredths of a millimeter.
    FocalLength,
    /// Microseconds.
    ExposureTime,
    /// Thousandths of a frame per second.
    FrameRate,
    FrameCount,
    VideoTrackCount,
    AudioTrackCount,
    PageCount,
    SlideCount,
    WordCount,
    LineCount,
    Latitude,
    Longitude,
    Altitude,
    /// Width over height in hundredths (16:9 is 178).
    AspectRatio,
    /// Kilobits per second of the video stream.
    VideoBitrate,
    /// Dots per inch, from the image's density metadata.
    HorizontalResolution,
    VerticalResolution,
    /// 35mm-equivalent focal length in millimeters.
    FocalLength35mm,
    /// Thousandths of the APEX brightness value.
    Brightness,
    /// Thousandths of an exposure-value step.
    ExposureBias,
    /// The f-number in hundredths.
    MaxAperture,
    /// Centimeters.
    SubjectDistance,
    BeatsPerMinute,
    /// Milliseconds of editing time.
    TotalEditingTime,
    SubtitleTrackCount,
    /// Stars, 1 to 5.
    Rating,
}

impl PropNum {
    /// The value, or `None` when the file has none (zero means absent for every property).
    pub fn get<'a>(self, p: impl Into<PropsRef<'a>>) -> Option<i128> {
        let p = p.into();
        let v = match self {
            PropNum::Track => read!(p.track),
            PropNum::Year => read!(p.year),
            PropNum::Length => read!(p.length_ms),
            PropNum::AudioBitrate => read!(p.audio_bitrate),
            PropNum::TotalBitrate => {
                if read!(p.length_ms) == 0 {
                    0
                } else {
                    i128::from(p.stamp().0) * 8 / read!(p.length_ms)
                }
            }
            PropNum::SampleRate => read!(p.sample_rate),
            PropNum::Channels => read!(p.channels),
            PropNum::BitsPerSample => read!(p.bits_per_sample),
            PropNum::Width => read!(p.width),
            PropNum::Height => read!(p.height),
            PropNum::BitDepth => read!(p.bit_depth),
            PropNum::DateTaken => read!(p.date_taken),
            PropNum::IsoSpeed => read!(p.iso_speed),
            PropNum::FStop => read!(p.f_stop),
            PropNum::FocalLength => read!(p.focal_length),
            PropNum::ExposureTime => read!(p.exposure_us),
            PropNum::FrameRate => read!(p.frame_rate),
            PropNum::FrameCount => read!(p.frame_count),
            PropNum::VideoTrackCount => read!(p.video_tracks),
            PropNum::AudioTrackCount => read!(p.audio_tracks),
            PropNum::PageCount => read!(p.page_count),
            PropNum::SlideCount => read!(p.slide_count),
            PropNum::WordCount => read!(p.word_count),
            PropNum::LineCount => read!(p.line_count),
            PropNum::Latitude => read!(p.latitude),
            PropNum::Longitude => read!(p.longitude),
            PropNum::Altitude => read!(p.altitude),
            PropNum::VideoBitrate => read!(p.video_bitrate),
            PropNum::HorizontalResolution => read!(p.horizontal_resolution),
            PropNum::VerticalResolution => read!(p.vertical_resolution),
            PropNum::FocalLength35mm => read!(p.focal_length_35mm),
            PropNum::Brightness => read!(p.brightness),
            PropNum::ExposureBias => read!(p.exposure_bias),
            PropNum::MaxAperture => read!(p.max_aperture),
            PropNum::SubjectDistance => read!(p.subject_distance),
            PropNum::BeatsPerMinute => read!(p.beats_per_minute),
            PropNum::TotalEditingTime => read!(p.total_editing_time_ms),
            PropNum::SubtitleTrackCount => read!(p.subtitle_tracks),
            PropNum::Rating => stars(read!(p.rating) as u64).map_or(0, i128::from),
            PropNum::AspectRatio => {
                if read!(p.height) == 0 {
                    0
                } else {
                    (read!(p.width) * 100 + read!(p.height) / 2) / read!(p.height)
                }
            }
        };
        (v != 0).then_some(v)
    }
}

impl PropText {
    /// Where the value is kept, to set it.
    pub fn slot(self, p: &mut Props) -> &mut Option<Box<str>> {
        match self {
            PropText::Title => &mut p.title,
            PropText::Artist => &mut p.artist,
            PropText::Album => &mut p.album,
            PropText::AlbumArtist => &mut p.album_artist,
            PropText::Genre => &mut p.genre,
            PropText::Comment => &mut p.comment,
            PropText::CameraMaker => &mut p.camera_maker,
            PropText::CameraModel => &mut p.camera_model,
            PropText::AudioFormat => &mut p.audio_format,
            PropText::LensModel => &mut p.lens_model,
            PropText::VideoFormat => &mut p.video_format,
            PropText::Authors => &mut p.authors,
            PropText::LastAuthor => &mut p.last_author,
            PropText::Company => &mut p.company,
            PropText::Orientation => &mut p.orientation,
            PropText::Subject => &mut p.subject,
            PropText::Keywords => &mut p.keywords,
            PropText::Category => &mut p.category,
            PropText::Composer => &mut p.composer,
            PropText::Conductor => &mut p.conductor,
            PropText::Copyright => &mut p.copyright,
            PropText::Description => &mut p.description,
            PropText::EncodedBy => &mut p.encoded_by,
            PropText::Publisher => &mut p.publisher,
            PropText::Contrast => &mut p.contrast,
            PropText::Saturation => &mut p.saturation,
            PropText::ExposureProgram => &mut p.exposure_program,
            PropText::FlashMode => &mut p.flash_mode,
            PropText::LightSource => &mut p.light_source,
            PropText::MeteringMode => &mut p.metering_mode,
            PropText::WhiteBalance => &mut p.white_balance,
            PropText::ExifVersion => &mut p.exif_version,
            PropText::Software => &mut p.software,
            PropText::InitialKey => &mut p.initial_key,
            PropText::Mood => &mut p.mood,
            PropText::Period => &mut p.period,
            PropText::ParentalRating => &mut p.parental_rating,
            PropText::PartOfSet => &mut p.part_of_set,
            PropText::Director => &mut p.director,
            PropText::Writer => &mut p.writer,
            PropText::Producer => &mut p.producer,
            PropText::ContentStatus => &mut p.content_status,
            PropText::DocumentContentType => &mut p.document_content_type,
            PropText::ProductName => &mut p.product_name,
            PropText::ProductVersion => &mut p.product_version,
            PropText::FileVersion => &mut p.file_version,
            PropText::Trademarks => &mut p.trademarks,
            PropText::SignatureName => &mut p.signature_name,
            PropText::From => &mut p.from,
            PropText::To => &mut p.to,
        }
    }
}

impl PropNum {
    /// Sets a property that is a plain count or number of units; `false` for one that is worked out from others
    /// (total bitrate, aspect ratio), one a file list writes in another form (see `metadata::set`) or in units it does
    /// not say, or a value that does not fit.
    pub fn set(self, p: &mut Props, value: i128) -> bool {
        fn put<T: TryFrom<i128>>(slot: &mut T, value: i128) -> bool {
            T::try_from(value).map(|v| *slot = v).is_ok()
        }
        match self {
            PropNum::Track => put(&mut p.track, value),
            PropNum::Year => put(&mut p.year, value),
            PropNum::AudioBitrate => put(&mut p.audio_bitrate, value),
            PropNum::SampleRate => put(&mut p.sample_rate, value),
            PropNum::Channels => put(&mut p.channels, value),
            PropNum::BitsPerSample => put(&mut p.bits_per_sample, value),
            PropNum::Width => put(&mut p.width, value),
            PropNum::Height => put(&mut p.height, value),
            PropNum::BitDepth => put(&mut p.bit_depth, value),
            PropNum::IsoSpeed => put(&mut p.iso_speed, value),
            PropNum::FrameCount => put(&mut p.frame_count, value),
            PropNum::VideoTrackCount => put(&mut p.video_tracks, value),
            PropNum::AudioTrackCount => put(&mut p.audio_tracks, value),
            PropNum::SubtitleTrackCount => put(&mut p.subtitle_tracks, value),
            PropNum::PageCount => put(&mut p.page_count, value),
            PropNum::SlideCount => put(&mut p.slide_count, value),
            PropNum::WordCount => put(&mut p.word_count, value),
            PropNum::LineCount => put(&mut p.line_count, value),
            PropNum::VideoBitrate => put(&mut p.video_bitrate, value),
            PropNum::HorizontalResolution => put(&mut p.horizontal_resolution, value),
            PropNum::VerticalResolution => put(&mut p.vertical_resolution, value),
            PropNum::FocalLength35mm => put(&mut p.focal_length_35mm, value),
            PropNum::BeatsPerMinute => put(&mut p.beats_per_minute, value),
            _ => false,
        }
    }
}

/// Windows' 1 to 99 rating as the stars it shows: 1 is one star, 25 two, 50 three, 75 four, 99 five, and the values
/// between go to the nearest. 0 is no rating.
pub(crate) fn stars(rating: u64) -> Option<u8> {
    Some(match rating {
        0 => return None,
        1..=12 => 1,
        13..=37 => 2,
        38..=62 => 3,
        63..=87 => 4,
        _ => 5,
    })
}

/// Which of a file's media dates a search looks at.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub(crate) enum PropDate {
    /// `date-encoded:`: the encoding time.
    Encoded,
    /// `date-released:`: the release time.
    Released,
    /// `digital-signature-timestamp:`: when a program was signed.
    Signature,
    /// `date-content-created:`, `date-printed:`, `date-saved:`: a document's own dates.
    ContentCreated,
    Printed,
    Saved,
    /// `date-sent:`, `date-received:`: an email's dates.
    Sent,
    Received,
}

impl PropDate {
    pub fn of<'a>(self, p: impl Into<PropsRef<'a>>) -> i64 {
        let p = p.into();
        let date = match self {
            PropDate::Encoded => read!(p.date_encoded),
            PropDate::Released => read!(p.date_released),
            PropDate::Signature => read!(p.signature_time),
            PropDate::ContentCreated => read!(p.date_content_created),
            PropDate::Printed => read!(p.date_printed),
            PropDate::Saved => read!(p.date_saved),
            PropDate::Sent => read!(p.date_sent),
            PropDate::Received => read!(p.date_received),
        };
        date as i64 // every one of them is kept as that
    }
}

#[cfg(test)]
impl PropDate {
    pub const ALL: [PropDate; 8] = [
        PropDate::Encoded,
        PropDate::Released,
        PropDate::Signature,
        PropDate::ContentCreated,
        PropDate::Printed,
        PropDate::Saved,
        PropDate::Sent,
        PropDate::Received,
    ];
}

/// A property a file list column or a setting names.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum Field {
    Text(PropText),
    Num(PropNum),
}

/// Every property that holds text, and every one that is a number.
pub const ALL_TEXT: [PropText; 50] = [
    PropText::Title,
    PropText::Artist,
    PropText::Album,
    PropText::AlbumArtist,
    PropText::Genre,
    PropText::Comment,
    PropText::CameraMaker,
    PropText::CameraModel,
    PropText::AudioFormat,
    PropText::LensModel,
    PropText::VideoFormat,
    PropText::Authors,
    PropText::LastAuthor,
    PropText::Company,
    PropText::Orientation,
    PropText::Subject,
    PropText::Keywords,
    PropText::Category,
    PropText::Composer,
    PropText::Conductor,
    PropText::Copyright,
    PropText::Description,
    PropText::EncodedBy,
    PropText::Publisher,
    PropText::Contrast,
    PropText::Saturation,
    PropText::ExposureProgram,
    PropText::FlashMode,
    PropText::LightSource,
    PropText::MeteringMode,
    PropText::WhiteBalance,
    PropText::ExifVersion,
    PropText::Software,
    PropText::InitialKey,
    PropText::Mood,
    PropText::Period,
    PropText::ParentalRating,
    PropText::PartOfSet,
    PropText::Director,
    PropText::Writer,
    PropText::Producer,
    PropText::ContentStatus,
    PropText::DocumentContentType,
    PropText::ProductName,
    PropText::ProductVersion,
    PropText::FileVersion,
    PropText::Trademarks,
    PropText::SignatureName,
    PropText::From,
    PropText::To,
];
pub const ALL_NUM: [PropNum; 40] = [
    PropNum::Track,
    PropNum::Year,
    PropNum::Length,
    PropNum::AudioBitrate,
    PropNum::TotalBitrate,
    PropNum::SampleRate,
    PropNum::Channels,
    PropNum::BitsPerSample,
    PropNum::Width,
    PropNum::Height,
    PropNum::BitDepth,
    PropNum::DateTaken,
    PropNum::IsoSpeed,
    PropNum::FStop,
    PropNum::FocalLength,
    PropNum::ExposureTime,
    PropNum::FrameRate,
    PropNum::FrameCount,
    PropNum::VideoTrackCount,
    PropNum::AudioTrackCount,
    PropNum::PageCount,
    PropNum::SlideCount,
    PropNum::WordCount,
    PropNum::LineCount,
    PropNum::Latitude,
    PropNum::Longitude,
    PropNum::Altitude,
    PropNum::AspectRatio,
    PropNum::VideoBitrate,
    PropNum::HorizontalResolution,
    PropNum::VerticalResolution,
    PropNum::FocalLength35mm,
    PropNum::Brightness,
    PropNum::ExposureBias,
    PropNum::MaxAperture,
    PropNum::SubjectDistance,
    PropNum::BeatsPerMinute,
    PropNum::TotalEditingTime,
    PropNum::SubtitleTrackCount,
    PropNum::Rating,
];

/// The property a name says: the search function's name, or a column's title, in any case and with or without
/// spaces (`Album Artist`, `album-artist`, `ALBUMARTIST`). `Tags` is the keywords; `Bit Rate`, as the column, the audio
/// bitrate.
pub fn field_named(name: &str) -> Option<Field> {
    let key: String =
        name.chars().filter(|c| !matches!(c, ' ' | '-' | '_')).flat_map(char::to_lowercase).collect();
    if let Some(text) = crate::query::prop_text(&key) {
        return Some(Field::Text(text));
    }
    match key.as_str() {
        "datetaken" => Some(Field::Num(PropNum::DateTaken)),
        // The window's Bit Rate column and its sort are the audio bitrate (`bitrate:` searches the total).
        "bitrate" => Some(Field::Num(PropNum::AudioBitrate)),
        _ => crate::query::prop_num(&key).map(Field::Num),
    }
}

impl PropNum {
    /// Copies what this property is made of from one record to another.
    fn copy(self, from: &Props, to: &mut Props) {
        match self {
            PropNum::Track => to.track = from.track,
            PropNum::Year => to.year = from.year,
            PropNum::Length => to.length_ms = from.length_ms,
            PropNum::AudioBitrate => to.audio_bitrate = from.audio_bitrate,
            PropNum::TotalBitrate => to.length_ms = from.length_ms,
            PropNum::SampleRate => to.sample_rate = from.sample_rate,
            PropNum::Channels => to.channels = from.channels,
            PropNum::BitsPerSample => to.bits_per_sample = from.bits_per_sample,
            PropNum::Width => to.width = from.width,
            PropNum::Height => to.height = from.height,
            PropNum::BitDepth => to.bit_depth = from.bit_depth,
            PropNum::DateTaken => to.date_taken = from.date_taken,
            PropNum::IsoSpeed => to.iso_speed = from.iso_speed,
            PropNum::FStop => to.f_stop = from.f_stop,
            PropNum::FocalLength => to.focal_length = from.focal_length,
            PropNum::ExposureTime => to.exposure_us = from.exposure_us,
            PropNum::FrameRate => to.frame_rate = from.frame_rate,
            PropNum::FrameCount => to.frame_count = from.frame_count,
            PropNum::VideoTrackCount => to.video_tracks = from.video_tracks,
            PropNum::AudioTrackCount => to.audio_tracks = from.audio_tracks,
            PropNum::PageCount => to.page_count = from.page_count,
            PropNum::SlideCount => to.slide_count = from.slide_count,
            PropNum::WordCount => to.word_count = from.word_count,
            PropNum::LineCount => to.line_count = from.line_count,
            PropNum::Latitude => to.latitude = from.latitude,
            PropNum::Longitude => to.longitude = from.longitude,
            PropNum::Altitude => to.altitude = from.altitude,
            PropNum::AspectRatio => {
                to.width = from.width;
                to.height = from.height;
            }
            PropNum::VideoBitrate => to.video_bitrate = from.video_bitrate,
            PropNum::HorizontalResolution => to.horizontal_resolution = from.horizontal_resolution,
            PropNum::VerticalResolution => to.vertical_resolution = from.vertical_resolution,
            PropNum::FocalLength35mm => to.focal_length_35mm = from.focal_length_35mm,
            PropNum::Brightness => to.brightness = from.brightness,
            PropNum::ExposureBias => to.exposure_bias = from.exposure_bias,
            PropNum::MaxAperture => to.max_aperture = from.max_aperture,
            PropNum::SubjectDistance => to.subject_distance = from.subject_distance,
            PropNum::BeatsPerMinute => to.beats_per_minute = from.beats_per_minute,
            PropNum::TotalEditingTime => to.total_editing_time_ms = from.total_editing_time_ms,
            PropNum::SubtitleTrackCount => to.subtitle_tracks = from.subtitle_tracks,
            PropNum::Rating => to.rating = from.rating,
        }
    }
}

/// The properties of `props` that `kept` says yes to, with its size and write time; the rest are left out.
pub fn keep(props: &Props, kept: impl Fn(Field) -> bool) -> Props {
    // The dates searched by their own functions are not on the Properties page's list, so they are always kept.
    let mut out = Props {
        size: props.size,
        mtime: props.mtime,
        date_encoded: props.date_encoded,
        date_released: props.date_released,
        signature_time: props.signature_time,
        date_content_created: props.date_content_created,
        date_printed: props.date_printed,
        date_saved: props.date_saved,
        date_sent: props.date_sent,
        date_received: props.date_received,
        ..Props::default()
    };
    for text in ALL_TEXT {
        if kept(Field::Text(text)) {
            *text.slot(&mut out) = text.get(props).map(Into::into);
        }
    }
    for num in ALL_NUM {
        if kept(Field::Num(num)) {
            num.copy(props, &mut out);
        }
    }
    out
}

/// Puts every property `from` has over `to`.
pub fn merge(to: &mut Props, from: &Props) {
    for text in ALL_TEXT {
        if let Some(value) = text.get(from) {
            *text.slot(to) = Some(value.into());
        }
    }
    for num in ALL_NUM {
        if num.get(from).is_some() {
            num.copy(from, to);
        }
    }
}

/// Bounded access to one file.
pub(crate) struct Input<'a> {
    src: &'a dyn ReadAt,
    pub len: u64,
}

impl Input<'_> {
    /// Exactly `n` bytes at `off`, or `None` when they are not all in the file or `n` is past the cap.
    pub fn at(&self, off: u64, n: usize) -> Option<Vec<u8>> {
        if n > MAX_READ || off.checked_add(n as u64)? > self.len {
            return None;
        }
        let mut buf = vec![0; n];
        self.src.read_exact_at(&mut buf, off).ok()?;
        Some(buf)
    }

    /// Up to `n` bytes at `off`: fewer at the end of the file.
    pub fn at_most(&self, off: u64, n: usize) -> Option<Vec<u8>> {
        let n = n.min(MAX_READ).min(usize::try_from(self.len.checked_sub(off)?).unwrap_or(usize::MAX));
        self.at(off, n)
    }

    /// The last `n` bytes, or the whole file if it is shorter.
    pub fn tail(&self, n: usize) -> Option<Vec<u8>> {
        let n = n.min(MAX_READ);
        let start = self.len.saturating_sub(n as u64);
        self.at(start, (self.len - start) as usize)
    }
}

/// Whether files with this (lowercase) extension are worth reading for properties.
pub fn is_candidate(ext: &[u8]) -> bool {
    kind(ext).is_some()
}

#[derive(Clone, Copy)]
enum Kind {
    Mp3,
    Flac,
    Ogg,
    Wav,
    Mp4,
    Jpeg,
    Png,
    Tiff,
    Gif,
    Bmp,
    Ico,
    /// Truevision TGA, whose only marker (in version 2) is in the footer: the header is checked field by field.
    Tga,
    Webp,
    Matroska,
    Avi,
    /// Word, Excel and PowerPoint.
    Ooxml,
    /// OpenDocument text and spreadsheets, and presentations (where the page count is the slide count).
    Odf,
    OdfSlides,
    Epub,
    Pdf,
    /// Windows programs and libraries.
    Pe,
    /// Email messages.
    Eml,
}

fn kind(ext: &[u8]) -> Option<Kind> {
    Some(match ext {
        b"mp3" => Kind::Mp3,
        b"flac" => Kind::Flac,
        b"ogg" | b"oga" | b"opus" => Kind::Ogg,
        b"wav" | b"wave" => Kind::Wav,
        b"m4a" | b"m4b" | b"m4v" | b"mp4" | b"mov" | b"3gp" => Kind::Mp4,
        b"jpg" | b"jpeg" | b"jpe" => Kind::Jpeg,
        b"png" => Kind::Png,
        b"tif" | b"tiff" => Kind::Tiff,
        b"gif" => Kind::Gif,
        b"bmp" => Kind::Bmp,
        b"ico" => Kind::Ico,
        b"tga" | b"targa" | b"icb" | b"vda" | b"vst" => Kind::Tga,
        b"webp" => Kind::Webp,
        b"mkv" | b"mka" | b"webm" => Kind::Matroska,
        b"avi" => Kind::Avi,
        b"docx" | b"docm" | b"dotx" | b"xlsx" | b"xlsm" | b"xltx" | b"pptx" | b"pptm" | b"potx" => {
            Kind::Ooxml
        }
        b"odt" | b"ods" | b"ott" | b"ots" | b"odg" => Kind::Odf,
        b"odp" | b"otp" => Kind::OdfSlides,
        b"epub" => Kind::Epub,
        b"pdf" => Kind::Pdf,
        b"eml" => Kind::Eml,
        b"exe" | b"dll" | b"sys" | b"ocx" | b"cpl" | b"scr" | b"drv" | b"ax" | b"efi" => Kind::Pe,
        _ => return None,
    })
}

/// Reads the properties of a file of `len` bytes whose name ends in `ext` (lowercase, without
/// the dot). `None` when the extension is not one we read or the contents are not that format.
pub fn extract(src: &dyn ReadAt, len: u64, ext: &[u8]) -> Option<Props> {
    let kind = kind(ext)?;
    crate::contained(|| read_kind(src, len, kind))?
}

fn read_kind(src: &dyn ReadAt, len: u64, kind: Kind) -> Option<Props> {
    let input = Input { src, len };
    let mut p = Props::default();
    let found = match kind {
        Kind::Mp3 => audio::mp3(&input, &mut p),
        Kind::Flac => audio::flac(&input, &mut p),
        Kind::Ogg => audio::ogg(&input, &mut p),
        Kind::Wav => audio::wav(&input, &mut p),
        Kind::Mp4 => mp4::read(&input, &mut p),
        Kind::Jpeg => image::jpeg(&input, &mut p),
        Kind::Png => image::png(&input, &mut p),
        Kind::Tiff => image::tiff(&input, &mut p),
        Kind::Gif => image::gif(&input, &mut p),
        Kind::Bmp => image::bmp(&input, &mut p),
        Kind::Ico => image::ico(&input, &mut p),
        Kind::Tga => image::tga(&input, &mut p),
        Kind::Webp => image::webp(&input, &mut p),
        Kind::Matroska => matroska::read(&input, &mut p),
        Kind::Avi => matroska::avi(&input, &mut p),
        Kind::Ooxml => docs::ooxml(&input, &mut p),
        Kind::Odf => docs::odf(&input, &mut p, false),
        Kind::OdfSlides => docs::odf(&input, &mut p, true),
        Kind::Epub => docs::epub(&input, &mut p),
        Kind::Pdf => docs::pdf(&input, &mut p),
        Kind::Pe => pe::read(&input, &mut p),
        Kind::Eml => mail::read(&input, &mut p),
    };
    found?;
    // A sound file is one track, as in the formats that count them.
    if p.audio_tracks == 0 && p.sample_rate != 0 {
        p.audio_tracks = 1;
    }
    Some(p)
}

// ---- helpers shared by the parsers ------------------------------------------------------

/// Text for a property: trimmed, without NULs, empty and over-long values dropped.
pub(crate) fn clean(s: &str) -> Option<Box<str>> {
    let s = s.trim_matches(|c: char| c.is_whitespace() || c == '\0');
    (!s.is_empty()).then(|| s.chars().take(512).collect::<String>().into_boxed_str())
}

pub(crate) fn latin1(b: &[u8]) -> String {
    b.iter().map(|&c| char::from(c)).collect()
}

pub(crate) fn utf16(b: &[u8], big_endian: bool) -> String {
    let units = b.as_chunks::<2>().0.iter().map(|c| {
        if big_endian { u16::from_be_bytes([c[0], c[1]]) } else { u16::from_le_bytes([c[0], c[1]]) }
    });
    char::decode_utf16(units).map(|r| r.unwrap_or('\u{fffd}')).collect()
}

/// The first run of digits in `s` as a number (`3/12` gives 3, `2019-03-02` gives 2019).
pub(crate) fn leading_number(s: &str) -> u32 {
    let digits: String = s.trim().chars().take_while(char::is_ascii_digit).take(9).collect();
    digits.parse().unwrap_or(0)
}

/// A FILETIME for a civil date and time read as UTC.
pub(crate) fn filetime_of(y: i64, mo: i64, d: i64, h: i64, mi: i64, s: i64) -> i64 {
    if !(1..=12).contains(&mo) || !(1..=31).contains(&d) || !(1601..=30_000).contains(&y) {
        return 0;
    }
    if !(0..=23).contains(&h) || !(0..=59).contains(&mi) || !(0..=60).contains(&s) {
        return 0;
    }
    // Days from civil, as in the query parser.
    let y2 = if mo <= 2 { y - 1 } else { y };
    let era = y2.div_euclid(400);
    let yoe = y2 - era * 400;
    let doy = (153 * (if mo > 2 { mo - 3 } else { mo + 9 }) + 2) / 5 + d - 1;
    let doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    let days = era * 146_097 + doe - 719_468;
    crate::source::unix_to_filetime(days * 86_400 + h * 3600 + mi * 60 + s, 0)
}

/// A tag date such as `2019-03-02`, `2019-03-02T10:15:20` or `2019:03:02 10:15:20`, as FILETIME; 0 when
/// it cannot be read.
pub(crate) fn tag_date(s: &str) -> i64 {
    let numbers: Vec<i64> = s
        .split(|c: char| !c.is_ascii_digit())
        .filter(|part| !part.is_empty())
        .filter_map(|part| part.parse().ok())
        .take(6)
        .collect();
    match numbers.as_slice() {
        [y, mo, d, rest @ ..] if numbers.len() >= 3 => {
            let (h, mi, sec) = (
                rest.first().copied().unwrap_or(0),
                rest.get(1).copied().unwrap_or(0),
                rest.get(2).copied().unwrap_or(0),
            );
            filetime_of(*y, *mo, *d, h, mi, sec)
        }
        _ => 0,
    }
}

/// When a work was released, as FILETIME; 0 when it cannot be read. Many tags have only the year, or the year and the month:
/// then it is the first day of them, at noon, so that the searcher's clock, which a date is read by, does not move it to the
/// year before.
pub(crate) fn release_date(s: &str) -> i64 {
    let mut numbers = s.split(|c: char| !c.is_ascii_digit()).filter(|part| !part.is_empty());
    let mut next = || numbers.next().and_then(|part| part.parse::<i64>().ok());
    let Some(year) = next() else { return 0 };
    let month = next().unwrap_or(1);
    [tag_date(s), filetime_of(year, month, 1, 12, 0, 0), filetime_of(year, 1, 1, 12, 0, 0)]
        .into_iter()
        .find(|&at| at != 0)
        .unwrap_or(0)
}

/// The date of a work: its year, and when it was released if no tag of its own said so.
pub(crate) fn dated(text: &str, p: &mut Props) {
    if p.year == 0 {
        p.year = leading_number(text);
    }
    if p.date_released == 0 {
        p.date_released = release_date(text);
    }
}

/// A duration such as `20mins`, `1h2m3s` or a number of seconds, in milliseconds.
pub(crate) fn duration_ms(text: &str) -> Option<u64> {
    let text = text.trim().to_ascii_lowercase();
    if let Ok(seconds) = text.parse::<u64>() {
        return seconds.checked_mul(1_000);
    }
    let mut total: u64 = 0;
    let (mut number, mut unit) = (String::new(), String::new());
    for ch in text.chars().chain([' ']) {
        if ch.is_ascii_digit() || ch == '.' {
            number.push(ch);
        } else if ch.is_ascii_alphabetic() {
            unit.push(ch);
        } else if !number.is_empty() {
            let n: f64 = number.parse().ok()?;
            let scale = match unit.as_str() {
                "h" | "hr" | "hrs" | "hour" | "hours" => 3_600_000.0,
                "m" | "min" | "mins" | "minute" | "minutes" => 60_000.0,
                "s" | "sec" | "secs" | "second" | "seconds" => 1_000.0,
                "ms" | "millisecond" | "milliseconds" => 1.0,
                _ => return None,
            };
            total = total.checked_add((n * scale).round() as u64)?;
            number.clear();
            unit.clear();
        }
    }
    (total > 0).then_some(total)
}

/// Vorbis comment block (FLAC, Ogg Vorbis, Opus): vendor string, then `KEY=value` entries.
pub(crate) fn vorbis_comments(data: &[u8], p: &mut Props) {
    let rd = |at: usize| -> Option<usize> { Some(crate::source::u32_at(data, at)? as usize) };
    let Some(vendor) = rd(0) else { return };
    let Some(mut pos) = 4usize.checked_add(vendor) else { return };
    let Some(count) = rd(pos) else { return };
    pos += 4;
    for _ in 0..count.min(512) {
        let Some(len) = rd(pos) else { return };
        pos += 4;
        let Some(entry) = pos.checked_add(len).and_then(|end| data.get(pos..end)) else { return };
        pos += len;
        let text = String::from_utf8_lossy(entry);
        let Some((key, value)) = text.split_once('=') else { continue };
        let set = |slot: &mut Option<Box<str>>| {
            // A repeated key (two artists) is joined.
            if let Some(v) = clean(value) {
                *slot = match slot.take() {
                    Some(old) => clean(&format!("{old}; {v}")),
                    None => Some(v),
                };
            }
        };
        match key.to_ascii_uppercase().as_str() {
            "TITLE" => set(&mut p.title),
            "ARTIST" => set(&mut p.artist),
            "ALBUM" => set(&mut p.album),
            "ALBUMARTIST" | "ALBUM ARTIST" => set(&mut p.album_artist),
            "GENRE" => set(&mut p.genre),
            // In Vorbis comments DESCRIPTION is the conventional comment field, not a separate one.
            "COMMENT" | "DESCRIPTION" => set(&mut p.comment),
            "COMPOSER" => set(&mut p.composer),
            "CONDUCTOR" => set(&mut p.conductor),
            "COPYRIGHT" => set(&mut p.copyright),
            "ENCODED-BY" | "ENCODEDBY" | "ENCODED_BY" => set(&mut p.encoded_by),
            "PUBLISHER" => set(&mut p.publisher),
            "TRACKNUMBER" | "TRACK" if p.track == 0 => p.track = leading_number(value),
            "DATE" | "YEAR" => dated(value, p),
            "BPM" | "BEATS_PER_MINUTE" => p.beats_per_minute = leading_number(value),
            "INITIALKEY" | "INITIAL KEY" | "INITIAL_KEY" | "KEY" => set(&mut p.initial_key),
            "MOOD" => set(&mut p.mood),
            "PERIOD" => set(&mut p.period),
            "PARENTALRATING" | "PARENTAL RATING" | "PARENTAL_RATING" => set(&mut p.parental_rating),
            "SUBTITLE" => set(&mut p.subtitle),
            "COMPILATION" => p.compilation = leading_number(value) != 0,
            "PARTOFSET" | "PART OF SET" | "PART_OF_SET" | "PARTNUMBER" => set(&mut p.part_of_set),
            "DIRECTOR" => set(&mut p.director),
            "WRITER" | "WRITTENBY" | "WRITTEN BY" => set(&mut p.writer),
            "PRODUCER" => set(&mut p.producer),
            "SOFTWARE" | "ENCODER" | "ENCODEDUSING" => set(&mut p.software),
            "DATE_ENCODED" | "DATEENCODED" | "ENCODED" => p.date_encoded = tag_date(value),
            "DATE_RELEASED" | "DATERELEASED" | "RELEASED" => p.date_released = release_date(value),
            _ => {}
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_reader_that_panics_gives_nothing() {
        struct Trap;
        impl ReadAt for Trap {
            fn read_exact_at(&self, _: &mut [u8], _: u64) -> std::io::Result<()> {
                panic!("a file made to do this")
            }
        }
        assert!(extract(&Trap, 1000, b"mp3").is_none());
    }

    #[test]
    fn vorbis_subtitle_and_compilation() {
        let mut data = 0u32.to_le_bytes().to_vec();
        let entries = ["SUBTITLE=Second Part", "COMPILATION=1"];
        data.extend_from_slice(&(entries.len() as u32).to_le_bytes());
        for e in entries {
            data.extend_from_slice(&(e.len() as u32).to_le_bytes());
            data.extend_from_slice(e.as_bytes());
        }
        let mut p = Props::default();
        vorbis_comments(&data, &mut p);
        assert_eq!(p.subtitle.as_deref(), Some("Second Part"));
        assert!(p.compilation);
    }

    /// A list of kept properties leaves out the others, but not the dates searched by their own functions, which are
    /// not on the list.
    #[test]
    fn keeping_listed_properties_keeps_the_unlisted_dates() {
        let full = Props {
            title: Some("T".into()),
            artist: Some("A".into()),
            date_encoded: 1,
            date_released: 2,
            signature_time: 3,
            date_content_created: 4,
            date_printed: 5,
            date_saved: 6,
            ..Props::default()
        };
        let kept = keep(&full, |field| field == Field::Text(PropText::Title));
        assert_eq!((kept.title.as_deref(), kept.artist.as_deref()), (Some("T"), None));
        assert_eq!(
            (kept.date_encoded, kept.date_released, kept.signature_time),
            (1, 2, 3),
            "media and signature dates"
        );
        assert_eq!(
            (kept.date_content_created, kept.date_printed, kept.date_saved),
            (4, 5, 6),
            "document dates"
        );
    }

    /// A sized reader over a byte buffer (`Input` holds a `&dyn ReadAt`, and `[u8]` is unsized).
    struct Bytes(Vec<u8>);

    impl ReadAt for Bytes {
        fn read_exact_at(&self, buf: &mut [u8], offset: u64) -> std::io::Result<()> {
            ReadAt::read_exact_at(self.0.as_slice(), buf, offset)
        }
    }

    /// A PCM WAV header with the given byte rate and no samples.
    fn wav(byte_rate: u32) -> Bytes {
        let mut bytes = Vec::new();
        bytes.extend_from_slice(b"RIFF");
        bytes.extend_from_slice(&u32::MAX.to_le_bytes());
        bytes.extend_from_slice(b"WAVE");
        bytes.extend_from_slice(b"fmt ");
        bytes.extend_from_slice(&16u32.to_le_bytes());
        bytes.extend_from_slice(&1u16.to_le_bytes());
        bytes.extend_from_slice(&1u16.to_le_bytes());
        bytes.extend_from_slice(&8000u32.to_le_bytes());
        bytes.extend_from_slice(&byte_rate.to_le_bytes());
        bytes.extend_from_slice(&1u16.to_le_bytes());
        bytes.extend_from_slice(&8u16.to_le_bytes());
        bytes.extend_from_slice(b"data");
        bytes.extend_from_slice(&0u32.to_le_bytes());
        Bytes(bytes)
    }

    /// Found by `fuzz_targets/props.rs`: eight times the declared byte rate overflows `u32`.
    #[test]
    fn a_declared_wav_byte_rate_beyond_u32_is_not_an_overflow() {
        let bytes = wav(u32::MAX);
        let input = Input { src: &bytes, len: bytes.0.len() as u64 };
        let mut props = Props::default();
        assert_eq!(audio::wav(&input, &mut props), Some(()));
        assert_eq!(props.audio_bitrate, 34_359_738);
        assert_eq!(props.length_ms, 0);
    }

    /// A key given hundreds of times makes one value, no longer than another.
    #[test]
    fn a_repeated_vorbis_key_is_joined_up_to_the_length_of_a_value() {
        let of = |times: u32| {
            let mut data = [0u32.to_le_bytes(), times.to_le_bytes()].concat();
            for _ in 0..times {
                data.extend_from_slice(&107u32.to_le_bytes());
                data.extend_from_slice(format!("ARTIST={}", "a".repeat(100)).as_bytes());
            }
            let mut p = Props::default();
            vorbis_comments(&data, &mut p);
            p.artist.map(|artist| artist.len())
        };
        assert_eq!((of(1), of(2), of(500)), (Some(100), Some(202), Some(512)));
    }

    #[test]
    fn a_release_date_can_be_a_year() {
        let noon = |y, mo, d| filetime_of(y, mo, d, 12, 0, 0);
        for (text, at) in [
            ("2003", noon(2003, 1, 1)),
            ("2004-05", noon(2004, 5, 1)),
            ("2004-05-06", filetime_of(2004, 5, 6, 0, 0, 0)),
            ("2004-05-99", noon(2004, 5, 1)),
            ("2004-05-06T07:08:09Z", filetime_of(2004, 5, 6, 7, 8, 9)),
            ("1999-00-00", noon(1999, 1, 1)),
            ("1999; 2003", noon(1999, 1, 1)),
        ] {
            assert_eq!(release_date(text), at, "{text}");
        }
        for text in ["", "soon", "0", "99", "20040506", "9223372036854775807", "99999999999999999999-1-1"] {
            assert_eq!(release_date(text), 0, "{text}");
        }
        // A tag of its own says it better than the date does, before it or after.
        let of = |entries: [&str; 2]| {
            let mut data = [0u32.to_le_bytes(), 2u32.to_le_bytes()].concat();
            for e in entries {
                data.extend_from_slice(&(e.len() as u32).to_le_bytes());
                data.extend_from_slice(e.as_bytes());
            }
            let mut p = Props::default();
            vorbis_comments(&data, &mut p);
            (p.year, p.date_released)
        };
        assert_eq!(of(["DATE=2003", "RELEASED=2005-06-07"]), (2003, filetime_of(2005, 6, 7, 0, 0, 0)));
        assert_eq!(of(["RELEASED=2005", "DATE=2003-04-05"]), (2003, noon(2005, 1, 1)));
    }
}
