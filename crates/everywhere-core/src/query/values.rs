//! What the terms of a search are read with: their names, numbers, sizes, dates, patterns and texts.

use super::*;

/// Path text with every run of `/` and `\` made one `/`: `a\\b`, `a//b` and `a/\b` all mean `a/b`, and a trailing run is
/// one trailing separator (which leaves out the folder itself and keeps what is inside it). On Windows the two leading
/// separators of a UNC path stay two, so `\\server\share` is a network path and not the local path `server/share`.
pub(super) fn one_separators(value: &str) -> String {
    let mut out = String::with_capacity(value.len());
    let mut rest = value;
    if cfg!(windows) {
        let leading = value.chars().take_while(|c| *c == '/' || *c == '\\').count();
        if leading >= 2 {
            out.push_str("//");
            rest = &value[value.char_indices().nth(leading).map_or(value.len(), |(i, _)| i)..];
        }
    }
    let mut after_separator = false;
    for c in rest.chars() {
        if c == '/' || c == '\\' {
            if !after_separator {
                out.push('/');
            }
            after_separator = true;
        } else {
            out.push(c);
            after_separator = false;
        }
    }
    out
}

/// `and-precedence:` or `or-precedence:` written as a term anywhere in the search (outside quotes) sets the order of AND
/// and OR for the whole search, as Everything's search parsing modifiers do; the last one wins. None when neither is.
pub(super) fn search_precedence(s: &[char]) -> Option<bool> {
    let mut found = None;
    let mut word = String::new();
    let mut quoted = false;
    for &c in s.iter().chain(std::iter::once(&' ')) {
        if c == '"' {
            quoted = !quoted;
            word.push('"');
        } else if c.is_whitespace() && !quoted {
            let plain = word.to_ascii_lowercase().replace('-', "");
            if plain == "andprecedence:" {
                found = Some(true);
            } else if plain == "orprecedence:" {
                found = Some(false);
            }
            word.clear();
        } else {
            word.push(c);
        }
    }
    found
}

pub(super) fn apply_modifier(m: &mut Mods, name: &str) {
    match name {
        "case" => m.case = Some(true),
        "nocase" => m.case = Some(false),
        "path" | "matchpath" => m.path = Some(true),
        "nopath" | "nomatchpath" => m.path = Some(false),
        "wholeword" | "ww" => m.whole_word = true,
        "nowholeword" | "noww" => m.whole_word = false,
        "wholefilename" | "wfn" | "whole" => m.whole_name = true,
        "nowholefilename" | "nowfn" => m.whole_name = false,
        "wildcards" => m.wildcards = Some(true),
        "nowildcards" => m.wildcards = Some(false),
        "metric" => m.metric = Some(true),
        "nometric" => m.metric = Some(false),
        "tointeger" => m.to_integer = true,
        "tostring" => m.to_string = true,
        "nosubstitute" => m.no_substitute = true,
        "substitute" => m.no_substitute = false,
        "tonumber" | "#" => m.to_number = true,
        "regex" => m.regex = true,
        "noregex" => m.regex = false,
        "diacritics" => m.diacritics = true,
        "nodiacritics" => m.diacritics = false,
        "prefix" => m.prefix = true,
        "noprefix" => m.prefix = false,
        "suffix" => m.suffix = true,
        "nosuffix" => m.suffix = false,
        "startwith" => m.start_with = true,
        "nostartwith" => m.start_with = false,
        "endwith" => m.end_with = true,
        "noendwith" => m.end_with = false,
        "nopunc" | "ignorepunctuation" | "ignorepunc" | "punc" | "punctuation" => m.ignore_punctuation = true,
        "noignorepunctuation" | "noignorepunc" => m.ignore_punctuation = false,
        "nows" | "ignorewhitespace" | "ignorewhite" => m.ignore_whitespace = true,
        "noignorewhitespace" => m.ignore_whitespace = false,
        "wholewords" => m.whole_word = true,
        "nowholewords" => m.whole_word = false,
        "dotall" => m.dot_all = true,
        "multiline" => m.multi_line = true,
        "ungreedy" => m.ungreedy = true,
        "nodotall" => m.dot_all = false,
        "nomultiline" => m.multi_line = false,
        "noungreedy" => m.ungreedy = false,
        "nofromdisk" => m.from_disk = false,
        "nohextonumber" => m.hex_to_number = false,
        "notonumber" => m.to_number = false,
        "notointeger" => m.to_integer = false,
        "notostring" => m.to_string = false,
        "noallstrings" => m.all_strings = false,
        // Accepted so a pattern written for Everything is read; this engine has one regular expression speed.
        "fastregex" | "nofastregex" => {}
        "hextonumber" => m.hex_to_number = true,
        "multistring" => (m.multi_string, m.no_multi_string) = (true, false),
        "nomultistring" => (m.multi_string, m.no_multi_string) = (false, true),
        "allstrings" => m.all_strings = true,
        "binary" => m.binary = true,
        "nobinary" => m.binary = false,
        "hex" => m.hex = true,
        "nohex" => m.hex = false,
        "fromdisk" => m.from_disk = true,
        "starall" => m.star_all = true,
        "nostarall" => m.star_all = false,
        "nohighlight" => m.no_highlight = true,
        "highlight" => m.no_highlight = false,
        "soundex" => m.soundex = true,
        "global" => m.global = true,
        "noglobal" => m.global = false,
        "nosoundex" => m.soundex = false,
        "pinyin" | "pinyinquan" => (m.pinyin, m.pinyin_initials) = (true, false),
        "pinyinjian" => (m.pinyin, m.pinyin_initials) = (true, true),
        "nopinyin" => m.pinyin = false,
        // How a filter or bookmark is combined with others and shown in menus: the window reads these; they do not
        // change the search.
        "andfilter" | "orfilter" | "menubreak" | "menuseparator" => {}
        // A `!` after the modifier is text already (`no-!:!readme.txt`): an operator `!` only starts a term.
        // The order terms are tried in and whether the current results are searched again only change how fast
        // an answer comes: this engine plans its own order, and the answer is the same either way.
        // `and-precedence:` and `or-precedence:` are read for the whole search before it is parsed
        // (search_precedence).
        "no!"
        | "nonot"
        | "noreorder"
        | "reorder"
        | "searchcurrentresults"
        | "nosearchcurrentresults"
        | "andprecedence"
        | "orprecedence" => {}
        _ => {}
    }
}

/// The date a function name is about, and the part of it when the name is one of the `-year`,
/// `-month`... family (`date-modified-year:`, `dmyear:`).
pub(super) fn time_function(name: &str) -> Option<(TimeField, Option<TimePart>)> {
    let (field, rest) = [
        ("datemodified", TimeField::Modified),
        ("datecreated", TimeField::Created),
        ("dateaccessed", TimeField::Accessed),
        ("datechanged", TimeField::Changed),
        ("daterecentlychanged", TimeField::Recent),
        ("recentchange", TimeField::Recent),
        ("rc", TimeField::Recent),
        ("dm", TimeField::Modified),
        ("dc", TimeField::Created),
        ("da", TimeField::Accessed),
    ]
    .iter()
    .find_map(|&(prefix, field)| name.strip_prefix(prefix).map(|rest| (field, rest)))?;
    let part = match rest {
        "" | "date" => None,
        "day" => Some(TimePart::Day),
        "dayofweek" | "dow" => Some(TimePart::DayOfWeek),
        "hour" => Some(TimePart::Hour),
        "month" => Some(TimePart::Month),
        "time" => Some(TimePart::TimeOfDay),
        "year" => Some(TimePart::Year),
        _ => return None,
    };
    // Only modified, created and accessed have the family.
    (part.is_none() || !matches!(field, TimeField::Changed | TimeField::Recent)).then_some((field, part))
}

/// Functions that match text read from file contents.
pub(crate) fn prop_text(name: &str) -> Option<PropText> {
    Some(match name {
        "title" => PropText::Title,
        "artist" => PropText::Artist,
        "album" => PropText::Album,
        "albumartist" => PropText::AlbumArtist,
        "genre" => PropText::Genre,
        "comment" => PropText::Comment,
        "cameramaker" => PropText::CameraMaker,
        "cameramodel" => PropText::CameraModel,
        "audioformat" => PropText::AudioFormat,
        "lensmodel" => PropText::LensModel,
        "videoformat" => PropText::VideoFormat,
        "authors" | "author" => PropText::Authors,
        "lastauthor" => PropText::LastAuthor,
        "company" => PropText::Company,
        "orientation" => PropText::Orientation,
        "subject" => PropText::Subject,
        "keywords" => PropText::Keywords,
        "tags" => PropText::Keywords,
        "category" => PropText::Category,
        "composer" => PropText::Composer,
        "conductor" => PropText::Conductor,
        "copyright" => PropText::Copyright,
        "description" => PropText::Description,
        "encodedby" => PropText::EncodedBy,
        "publisher" => PropText::Publisher,
        "contrast" => PropText::Contrast,
        "saturation" => PropText::Saturation,
        "exposureprogram" => PropText::ExposureProgram,
        "flashmode" => PropText::FlashMode,
        "lightsource" => PropText::LightSource,
        "meteringmode" => PropText::MeteringMode,
        "whitebalance" => PropText::WhiteBalance,
        "exifversion" => PropText::ExifVersion,
        "software" => PropText::Software,
        "initialkey" => PropText::InitialKey,
        "mood" => PropText::Mood,
        "period" => PropText::Period,
        "parentalrating" => PropText::ParentalRating,
        "partofset" => PropText::PartOfSet,
        "director" => PropText::Director,
        "writer" => PropText::Writer,
        "producer" => PropText::Producer,
        "contentstatus" => PropText::ContentStatus,
        "documentcontenttype" => PropText::DocumentContentType,
        "productname" => PropText::ProductName,
        "productversion" => PropText::ProductVersion,
        "version" => PropText::FileVersion,
        "trademarks" | "trademark" => PropText::Trademarks,
        "digitalsignaturename" => PropText::SignatureName,
        "from" => PropText::From,
        "to" => PropText::To,
        _ => return None,
    })
}

/// Functions that compare a number read from file contents.
pub(crate) fn prop_num(name: &str) -> Option<PropNum> {
    Some(match name {
        "track" => PropNum::Track,
        "year" => PropNum::Year,
        "length" | "duration" => PropNum::Length,
        "audiobitrate" => PropNum::AudioBitrate,
        "totalbitrate" | "bitrate" => PropNum::TotalBitrate,
        "audiosamplerate" => PropNum::SampleRate,
        "audiochannels" => PropNum::Channels,
        "audiobitspersample" => PropNum::BitsPerSample,
        "bitdepth" | "bpp" => PropNum::BitDepth,
        "width" | "wide" => PropNum::Width,
        "height" => PropNum::Height,
        "isospeed" => PropNum::IsoSpeed,
        "fstop" => PropNum::FStop,
        "aperture" => PropNum::FStop,
        "horizontalresolution" | "xresolution" => PropNum::HorizontalResolution,
        "verticalresolution" | "yresolution" => PropNum::VerticalResolution,
        "35mmfocallength" => PropNum::FocalLength35mm,
        "brightness" => PropNum::Brightness,
        "exposurebias" => PropNum::ExposureBias,
        "maxaperture" => PropNum::MaxAperture,
        "subjectdistance" => PropNum::SubjectDistance,
        "beatsperminute" | "bpm" => PropNum::BeatsPerMinute,
        "totaleditingtime" => PropNum::TotalEditingTime,
        "subtitletrackcount" => PropNum::SubtitleTrackCount,
        // Where Windows has no say: the one a metadata file gives.
        "rating" => PropNum::Rating,
        "focallength" => PropNum::FocalLength,
        "exposuretime" => PropNum::ExposureTime,
        "framerate" => PropNum::FrameRate,
        "framecount" => PropNum::FrameCount,
        "videotrackcount" => PropNum::VideoTrackCount,
        "audiotrackcount" => PropNum::AudioTrackCount,
        "pagecount" => PropNum::PageCount,
        "slidecount" => PropNum::SlideCount,
        "wordcount" => PropNum::WordCount,
        "linecount" => PropNum::LineCount,
        "latitude" => PropNum::Latitude,
        "longitude" => PropNum::Longitude,
        "altitude" => PropNum::Altitude,
        "aspectratio" => PropNum::AspectRatio,
        "videobitrate" => PropNum::VideoBitrate,
        _ => return None,
    })
}

/// The `;` parts of a name search (`owner:`, `type:`), folded unless `case`.
pub(super) fn name_needles(value: &str, case: bool) -> Vec<Vec<u8>> {
    value
        .split(';')
        .map(str::trim)
        .filter(|part| !part.is_empty())
        .map(|part| if case { part.as_bytes().to_vec() } else { fold(part.as_bytes()) })
        .collect()
}

/// Whether a name the backend gave (an owner, a type) contains one of `needles`; with no needles, whether there is one.
pub(super) fn name_matches(name: Option<String>, needles: &[Vec<u8>], case: bool) -> bool {
    name.is_some_and(|name| {
        let hay = if case { name.into_bytes() } else { fold(name.as_bytes()) };
        needles.is_empty() || needles.iter().any(|needle| contains_bytes(&hay, needle))
    })
}

/// The user ids that `owner:` means: a number is that id, text is any account whose name contains it
/// (a `;` list is any of them). Names come from the account database of the machine the search runs on.
pub(super) fn owner_ids(value: &str, case: bool) -> Vec<u32> {
    let accounts = std::fs::read_to_string("/etc/passwd").unwrap_or_default();
    let mut ids = Vec::new();
    for want in value.split(';').map(str::trim).filter(|w| !w.is_empty()) {
        if let Ok(id) = want.parse::<u32>() {
            ids.push(id);
            continue;
        }
        for line in accounts.lines() {
            let mut f = line.split(':');
            let (Some(name), Some(_), Some(id)) =
                (f.next(), f.next(), f.next().and_then(|i| i.parse::<u32>().ok()))
            else {
                continue;
            };
            let hit =
                if case { name.contains(want) } else { name.to_lowercase().contains(&want.to_lowercase()) };
            if hit {
                ids.push(id);
            }
        }
    }
    ids
}

/// A duration as the milliseconds it covers: `5mins`, `1hour2mins5secs`, `1:32`,
/// `1:43:21.987`, `pt1h20m30s`. A value given to the second covers that whole second.
pub(super) fn parse_duration(v: &str) -> Result<(i128, i128), QueryError> {
    let v = v.trim().to_ascii_lowercase();
    let bad = || QueryError(format!("`{v}` is not a length of time"));
    let number = |s: &str| s.parse::<f64>().ok().filter(|n| n.is_finite() && *n >= 0.0).ok_or_else(bad);
    let (mut ms, mut fractional) = (0.0f64, false);
    if let Some(iso) = v.strip_prefix('p') {
        // ISO 8601: P[n]Y[n]M[n]W[n]DT[n]H[n]M[n]S, or the clock form after T.
        let (date, time) = iso.split_once('t').unwrap_or((iso, ""));
        let mut digits = String::new();
        for c in date.chars() {
            if c.is_ascii_digit() || c == '.' {
                digits.push(c);
                continue;
            }
            let n = number(&digits)?;
            digits.clear();
            ms += n * match c {
                'y' => 365.25 * 86_400_000.0,
                'm' => 30.4375 * 86_400_000.0,
                'w' => 7.0 * 86_400_000.0,
                'd' => 86_400_000.0,
                _ => return Err(bad()),
            };
        }
        if !digits.is_empty() {
            return Err(bad());
        }
        if time.contains(':') {
            let parts: Vec<f64> = time.split(':').map(&number).collect::<Result<_, _>>()?;
            for (i, p) in parts.iter().rev().enumerate() {
                ms += p * [1000.0, 60_000.0, 3_600_000.0].get(i).ok_or_else(bad)?;
            }
        } else {
            for c in time.chars() {
                if c.is_ascii_digit() || c == '.' {
                    digits.push(c);
                    continue;
                }
                let n = number(&digits)?;
                digits.clear();
                fractional |= n.fract() != 0.0;
                ms += n * match c {
                    'h' => 3_600_000.0,
                    'm' => 60_000.0,
                    's' => 1000.0,
                    _ => return Err(bad()),
                };
            }
            if !digits.is_empty() {
                return Err(bad());
            }
        }
    } else if v.contains(':') {
        // [[[days:]hours:]minutes:]seconds[.milliseconds]
        let parts: Vec<&str> = v.split(':').collect();
        for (i, p) in parts.iter().rev().enumerate() {
            let n = number(p)?;
            fractional |= i == 0 && p.contains('.');
            ms += n * [1000.0, 60_000.0, 3_600_000.0, 86_400_000.0].get(i).ok_or_else(bad)?;
        }
    } else {
        // Number and unit pairs; a bare number is seconds.
        let mut rest = v.as_str();
        let mut any = false;
        while !rest.is_empty() {
            let end = rest.find(|c: char| !(c.is_ascii_digit() || c == '.')).unwrap_or(rest.len());
            let n = number(&rest[..end])?;
            rest = rest[end..].trim_start();
            let unit_end = rest.find(|c: char| c.is_ascii_digit() || c == '.').unwrap_or(rest.len());
            let scale = match rest[..unit_end].trim() {
                "" | "s" | "sec" | "secs" | "second" | "seconds" => 1000.0,
                "ms" => 1.0,
                "m" | "min" | "mins" | "minute" | "minutes" => 60_000.0,
                "h" | "hr" | "hrs" | "hour" | "hours" => 3_600_000.0,
                "d" | "day" | "days" => 86_400_000.0,
                _ => return Err(bad()),
            };
            fractional |= n.fract() != 0.0;
            ms += n * scale;
            rest = rest[unit_end..].trim_start();
            any = true;
        }
        if !any {
            return Err(bad());
        }
    }
    let lo = ms.round() as i128;
    Ok((lo, if fractional || v.ends_with("ms") { lo } else { lo + 999 }))
}

/// A bit rate in kilobits per second: `320`, `224kbps`, `1.5mbps`.
pub(super) fn parse_bitrate(v: &str) -> Result<(i128, i128), QueryError> {
    let v = v.trim().to_ascii_lowercase();
    let split = v.find(|c: char| !(c.is_ascii_digit() || c == '.')).unwrap_or(v.len());
    let n: f64 = v[..split].parse().map_err(|_| QueryError(format!("`{v}` is not a bit rate")))?;
    let scale = match v[split..].trim() {
        "" | "k" | "kb" | "kbps" | "kbit" | "kbits" | "kb/s" => 1.0,
        "m" | "mb" | "mbps" | "mbit" | "mbits" | "mb/s" => 1000.0,
        "bps" | "b" | "bit" | "bits" => 0.001,
        other => return err(format!("`{other}` is not a bit rate unit")),
    };
    let r = (n * scale).round() as i128;
    Ok((r, r))
}

/// A sample rate in hertz: `44100`, `44.1khz`.
/// An f-number in hundredths: `1.8`, `f/1.8`, `f1.8`.
pub(super) fn parse_f_stop(v: &str) -> Result<(i128, i128), QueryError> {
    let v = v.trim().to_ascii_lowercase();
    let digits = v.trim_start_matches("f/").trim_start_matches('f');
    let n: f64 = digits.parse().map_err(|_| QueryError(format!("`{v}` is not an f-number")))?;
    let r = (n * 100.0).round() as i128;
    Ok((r, r))
}

/// A focal length in hundredths of a millimeter: `50`, `50mm`, `18.5mm`.
pub(super) fn parse_focal_length(v: &str) -> Result<(i128, i128), QueryError> {
    let v = v.trim().to_ascii_lowercase();
    let digits = v.trim_end_matches("mm").trim();
    let n: f64 = digits.parse().map_err(|_| QueryError(format!("`{v}` is not a focal length")))?;
    let r = (n * 100.0).round() as i128;
    Ok((r, r))
}

/// Thousandths of a number, for brightness and exposure bias: `8.4` is 8400, `-1.3` is -1300.
pub(super) fn parse_thousandths(v: &str) -> Result<(i128, i128), QueryError> {
    let v = v.trim();
    let n: f64 = v.parse().map_err(|_| not_a(v, "number"))?;
    let r = (n * 1000.0).round() as i128;
    Ok((r, r))
}

/// A distance in meters, in centimeters: `3.75` is 375.
pub(super) fn parse_distance_cm(v: &str) -> Result<(i128, i128), QueryError> {
    let v = v.trim();
    let digits = v.trim_end_matches('m').trim();
    let n: f64 = digits.parse().map_err(|_| QueryError(format!("`{v}` is not a distance")))?;
    let r = (n * 100.0).round() as i128;
    Ok((r, r))
}

/// An exposure time in microseconds: `1/250`, `0.5`, `2s`, `250ms`.
pub(super) fn parse_exposure_time(v: &str) -> Result<(i128, i128), QueryError> {
    let v = v.trim().to_ascii_lowercase();
    let bad = || QueryError(format!("`{v}` is not an exposure time"));
    if let Some((num, den)) = v.split_once('/') {
        let den = den.trim().trim_end_matches('s').trim();
        // Whole numbers are divided the way the file's own fraction is, so `1/60` is what a camera wrote.
        if let (Ok(n), Ok(d)) = (num.trim().parse::<u64>(), den.parse::<u64>()) {
            if d == 0 {
                return Err(bad());
            }
            let r = i128::from(n) * 1_000_000 / i128::from(d);
            return Ok((r, r));
        }
        let (n, d): (f64, f64) = (num.trim().parse().map_err(|_| bad())?, den.parse().map_err(|_| bad())?);
        if d == 0.0 {
            return Err(bad());
        }
        let r = (n / d * 1_000_000.0).round() as i128;
        return Ok((r, r));
    }
    let seconds = if let Some(ms) = v.strip_suffix("ms") {
        ms.trim().parse::<f64>().map_err(|_| bad())? / 1000.0
    } else {
        v.trim_end_matches('s').trim().parse::<f64>().map_err(|_| bad())?
    };
    let r = (seconds * 1_000_000.0).round() as i128;
    Ok((r, r))
}

/// A frame rate in thousandths of a frame per second: `30`, `29.97`, `24fps`.
pub(super) fn parse_frame_rate(v: &str) -> Result<(i128, i128), QueryError> {
    let v = v.trim().to_ascii_lowercase();
    let digits = v.trim_end_matches("fps").trim();
    let n: f64 = digits.parse().map_err(|_| QueryError(format!("`{v}` is not a frame rate")))?;
    // A rate a camera or encoder wrote is rounded to hundredths: 29.97 matches 29970 and 29970.03 alike.
    let (lo, hi) = (((n - 0.005) * 1000.0).ceil() as i128, ((n + 0.005) * 1000.0).floor() as i128);
    Ok((lo, hi))
}

/// A latitude or longitude in millionths of a degree: `40.7`, `-74.006`, `40.7N`, `74.006W`, `40 42 46 N`,
/// `40°42'46\"N`. A value matches the range its last written digit stands for: `40.7` is 40.65 to 40.75.
pub(super) fn parse_degrees(v: &str) -> Result<(i128, i128), QueryError> {
    let bad = || QueryError(format!("`{v}` is not a latitude or longitude"));
    let text = v.trim().to_ascii_uppercase();
    let negative = text.starts_with('-') || text.ends_with('S') || text.ends_with('W');
    let numbers: Vec<&str> =
        text.split(|c: char| !(c.is_ascii_digit() || c == '.')).filter(|s| !s.is_empty()).collect();
    if numbers.is_empty() || numbers.len() > 3 {
        return Err(bad());
    }
    let mut micro = 0f64;
    for (i, n) in numbers.iter().enumerate() {
        let x: f64 = n.parse().map_err(|_| bad())?;
        micro += x * 1_000_000.0 / 60f64.powi(i as i32);
    }
    // Half a unit of the last digit written.
    let last = numbers[numbers.len() - 1];
    let decimals = last.split_once('.').map_or(0, |(_, f)| f.len()) as i32;
    let unit = 10f64.powi(-decimals) * 1_000_000.0 / 60f64.powi(numbers.len() as i32 - 1);
    let (lo, hi) = (((micro - unit / 2.0).ceil()) as i128, ((micro + unit / 2.0).floor()) as i128);
    Ok(if negative { (-hi, -lo) } else { (lo, hi) })
}

/// An altitude in centimeters from meters: `100`, `-12.5`, `1500m`; like degrees, a value matches the range its last digit stands for.
pub(super) fn parse_altitude(v: &str) -> Result<(i128, i128), QueryError> {
    let text = v.trim().to_ascii_lowercase();
    let digits = text.trim_end_matches('m').trim();
    let n: f64 = digits.parse().map_err(|_| QueryError(format!("`{v}` is not an altitude")))?;
    let decimals = digits.split_once('.').map_or(0, |(_, f)| f.len()) as i32;
    let half = 0.5 * 10f64.powi(-decimals) * 100.0;
    Ok((((n * 100.0 - half).ceil()) as i128, ((n * 100.0 + half).floor()) as i128))
}

/// An aspect ratio in hundredths: `16:9`, `4/3`, `1.78`, `1.5:1`.
pub(super) fn parse_aspect_ratio(v: &str) -> Result<(i128, i128), QueryError> {
    let bad = || QueryError(format!("`{v}` is not an aspect ratio"));
    let v = v.trim();
    let ratio = match v.split_once([':', '/']) {
        Some((w, h)) => {
            let (w, h): (f64, f64) =
                (w.trim().parse().map_err(|_| bad())?, h.trim().parse().map_err(|_| bad())?);
            if h == 0.0 {
                return Err(bad());
            }
            w / h
        }
        None => v.parse::<f64>().map_err(|_| bad())?,
    };
    let r = (ratio * 100.0).round() as i128;
    Ok((r, r))
}

pub(super) fn parse_sample_rate(v: &str) -> Result<(i128, i128), QueryError> {
    let v = v.trim().to_ascii_lowercase();
    let split = v.find(|c: char| !(c.is_ascii_digit() || c == '.')).unwrap_or(v.len());
    let n: f64 = v[..split].parse().map_err(|_| QueryError(format!("`{v}` is not a sample rate")))?;
    let scale = match v[split..].trim() {
        "" | "hz" => 1.0,
        "k" | "khz" => 1000.0,
        other => return err(format!("`{other}` is not a frequency unit")),
    };
    let r = (n * scale).round() as i128;
    Ok((r, r))
}

/// A value for a date part, as the interval it covers.
pub(super) fn parse_part(part: TimePart, v: &str) -> Result<(i128, i128), QueryError> {
    let v = v.trim().to_ascii_lowercase();
    let bad = || {
        QueryError(format!(
            "cannot read `{v}` as a {}",
            match part {
                TimePart::Day => "day of the month",
                TimePart::DayOfWeek => "day of the week",
                TimePart::Hour => "hour",
                TimePart::Month => "month",
                TimePart::TimeOfDay => "time of day",
                TimePart::Year => "year",
                TimePart::Within(_) => "date",
            }
        ))
    };
    let number = |s: &str, lo: i128, hi: i128| {
        s.parse::<i128>().ok().filter(|n| (lo..=hi).contains(n)).ok_or_else(bad)
    };
    let point = |n: i128| Ok((n, n));
    match part {
        TimePart::Day => point(number(&v, 1, 31)?),
        TimePart::Hour => point(number(&v, 0, 23)?),
        TimePart::Year => point(number(&v, 0, 9999)?),
        TimePart::Month => {
            const MONTHS: [&str; 12] =
                ["jan", "feb", "mar", "apr", "may", "jun", "jul", "aug", "sep", "oct", "nov", "dec"];
            match MONTHS.iter().position(|m| v.len() >= 3 && v.starts_with(m)) {
                Some(i) => point(i as i128 + 1),
                None => point(number(&v, 1, 12)?),
            }
        }
        TimePart::Within(level) => parse_wild(&v, level),
        TimePart::DayOfWeek => {
            const DAYS: [&str; 7] = ["sun", "mon", "tue", "wed", "thu", "fri", "sat"];
            match DAYS.iter().position(|d| v.len() >= 3 && v.starts_with(d)) {
                Some(i) => point(i as i128),
                None => point(number(&v, 0, 6)?),
            }
        }
        TimePart::TimeOfDay => {
            // 17:30, 17:30:15, 10am, 2:15pm: the start of that hour, minute or second, to its end.
            let (clock, pm) = if let Some(c) = v.strip_suffix("pm") {
                (c.trim(), Some(true))
            } else if let Some(c) = v.strip_suffix("am") {
                (c.trim(), Some(false))
            } else {
                (v.as_str(), None)
            };
            let mut fields = Vec::new();
            for (n, f) in clock.split(':').enumerate() {
                fields.push(number(f, 0, if n == 0 { 23 } else { 59 })?);
            }
            if fields.len() > 3 {
                return Err(bad());
            }
            let mut hour = fields[0];
            match pm {
                Some(_) if !(1..=12).contains(&hour) => return Err(bad()),
                Some(true) => hour = hour % 12 + 12,
                Some(false) => hour %= 12,
                None => {}
            }
            let start =
                hour * 3600 + fields.get(1).copied().unwrap_or(0) * 60 + fields.get(2).copied().unwrap_or(0);
            let width = match fields.len() {
                1 => 3600,
                2 => 60,
                _ => 1,
            };
            Ok((start, start + width - 1))
        }
    }
}

/// Windows attribute bits from letters (`rash`) or a number (`0x200`, `32`).
pub(super) fn parse_attributes(v: &str) -> Result<u32, QueryError> {
    use crate::attr::*;
    let v = v.trim();
    if let Some(hex) = v.strip_prefix("0x").or_else(|| v.strip_prefix("0X")) {
        return u32::from_str_radix(hex, 16)
            .map_err(|_| QueryError(format!("`{v}` is not an attribute number")));
    }
    if !v.is_empty() && v.bytes().all(|c| c.is_ascii_digit()) {
        return v.parse().map_err(|_| QueryError(format!("`{v}` is not an attribute number")));
    }
    let mut mask = 0;
    for c in v.chars() {
        mask |= match c.to_ascii_uppercase() {
            'A' => ARCHIVE,
            'C' => COMPRESSED,
            'D' => DIRECTORY,
            'E' => ENCRYPTED,
            'H' => HIDDEN,
            'I' => NOT_CONTENT_INDEXED,
            'L' => REPARSE_POINT,
            'N' => NORMAL,
            'M' => RECALL_ON_DATA_ACCESS,
            'O' => OFFLINE,
            'P' => PINNED,
            'R' => READONLY,
            'S' => SYSTEM,
            'T' => TEMPORARY,
            'U' => UNPINNED,
            'V' => INTEGRITY_STREAM,
            'X' => NO_SCRUB_DATA,
            other => return Err(QueryError(format!("`{other}` is not an attribute letter"))),
        };
    }
    Ok(mask)
}

/// `C:` on its own names a whole volume: the drive root and everything under it, as in Everything.
pub(super) fn is_volume_root(value: &str) -> bool {
    let bytes = value.as_bytes();
    bytes.len() == 2 && bytes[0].is_ascii_alphabetic() && bytes[1] == b':'
}

pub(super) fn is_function(name: &str) -> bool {
    name == "owner"
        || extra::is_function(name)
        // Asked of Windows; elsewhere `type:` and a few property functions are answered by the service, and
        // `is-running:` is text.
        || name == "type"
        || shell_function_here(name).is_some()
        || (cfg!(windows)
            && (["isrunning", "systemindex", "si"].contains(&name) || (name.starts_with("system.") && name.len() > 7)))
        || regex_match_group(name).is_some()
        || time_function(name).is_some()
        || prop_text(name).is_some()
        || prop_num(name).is_some()
        || ["datetaken", "dimensions"].contains(&name)
        || [
            "name",
            "path",
            "fullpath",
            "location",
            "stem",
            "ext",
            "extension",
            "contenttype",
            "perceivedtype",
            "shortcuttarget",
            "url",
            "kind",
            "volumelabel",
            "networkindexhost",
            "filesignature",
            "characterencoding",
            "containerfilecount",
            "alternatedatastreamnames",
            "adsnames",
            "adsname",
            "alternatedatastreamcount",
            "adscount",
            "containerfilenames",
            "dateencoded",
            "datemediacreated",
            "datereleased",
            "digitalsignaturetimestamp",
            "datecontentcreated",
            "contentcreated",
            "dateprinted",
            "datesaved",
            "datesent",
            "datereceived",
            "size",
            "sizeondisk",
            "hardlinkcount",
            "datedeleted",
            "filelist",
            "filelistfilename",
            "filelistname",
            "filelistfullpath",
            "hardlinkfilenames",
            "hardlinkfilename",
            "fileid",
            "frn",
            "parentfileid",
            "runcount",
            "daterun",
            "dr",
            "parentfrn",
            "attributes",
            "offline",
            "online",
            "attrib",
            "attr",
            "len",
            "namelength",
            "depth",
            "parents",
            "parentcount",
            "parentname",
            "ancestorname",
            "fullpathlength",
            "parent",
            "infolder",
            "in",
            "ancestor",
            "file",
            "files",
            "folder",
            "folders",
            "dir",
            "audio",
            "video",
            "image",
            "pic",
            "executable",
            "doc",
            "exe",
            "zip",
            "child",
            "childfile",
            "childfolder",
            "childcount",
            "childfilecount",
            "childfoldercount",
            "descendant",
            "descendantfile",
            "descendantfolder",
            "descendantcount",
            "descendantfilecount",
            "descendantfoldercount",
            "sibling",
            "siblingfile",
            "siblingfolder",
            "exists",
            "fileexists",
            "folderexists",
            "empty",
            "root",
            "dupe",
            "distinct",
            "unique",
            "dupecount",
            "dupemin",
            "dupemax",
            "dupefrom",
            "distinctsort",
            "count",
            "maxthreads",
            "foldersfirst",
            "nofoldersfirst",
            "foldersfirstascending",
            "foldersfirstdescending",
            "content",
            "utf8content",
            "utf16content",
            "utf16becontent",
            "ansicontent",
            "md5",
            "sha1",
            "sha256",
            "crc",
            "crc32",
            "crc64",
        ]
        .contains(&name)
}

pub(super) fn macro_extensions(name: &str) -> &'static str {
    // Everything's own lists, the same as its default filters.
    match name {
        "audio" => {
            "aac;ac3;adt;adts;aif;aifc;aiff;amr;ape;au;cda;dts;ec3;fla;flac;lpcm;m1a;m2a;m3u;m3u8;m4a;m4b;m4p;mid;midi;mka;mp2;mp3;mpa;mpc;oga;ogg;opus;ra;rmi;snd;wav;wax;weba;wma"
        }
        "video" => {
            "3g2;3gp;3gp2;3gpp;amv;asf;asx;avi;bdmv;bik;d2v;divx;drc;dsa;dsm;dss;dsv;evo;f4v;flc;fli;flic;flv;hdmov;ifo;ivf;m1v;m2p;m2t;m2ts;m2v;m4v;mkv;mod;mov;mp2v;mp4;mp4v;mpe;mpeg;mpg;mpls;mpv2;mpv4;mts;ogm;ogv;ogx;pss;pva;qt;ram;ratdvd;rm;rmm;rmvb;roq;rpm;smil;smk;swf;tod;tp;tpr;ts;tts;uvu;vob;vp6;webm;wm;wmp;wmv;wmx;wvx"
        }
        "image" | "pic" => {
            "ani;apng;avif;avifs;bmp;bpg;cur;dds;gif;heic;heics;heif;heifs;hif;ico;jfi;jfif;jif;jpe;jpeg;jpg;jxl;jxr;pcx;png;psb;psd;svg;tga;tif;tiff;wdp;webp;wmf"
        }
        "doc" => {
            "asm;c;cc;chm;cpp;cs;css;csv;cxx;doc;docm;docx;dot;dotm;dotx;efu;epub;h;hpp;htm;html;hxx;ini;java;js;json;lua;md;mht;mhtml;mobi;odp;ods;odt;pdf;php;pl;potm;potx;ppam;pps;ppsm;ppsx;ppt;pptm;pptx;ps1xml;pssc;pub;py;rtf;sldm;sldx;sql;tsv;txt;vb;vsd;wpd;wps;wri;xlam;xls;xlsb;xlsm;xlsx;xltm;xltx;xml;xsl"
        }
        "exe" | "executable" => "bat;cmd;exe;msi;msp;msu;ps1;scr;vbs",
        _ => {
            "7z;ace;arj;bz2;cab;gz;gzip;jar;r00;r01;r02;r03;r04;r05;r06;r07;r08;r09;r10;r11;r12;r13;r14;r15;r16;r17;r18;r19;r20;r21;r22;r23;r24;r25;r26;r27;r28;r29;rar;tar;tgz;z;zip"
        }
    }
}

/// `&sp:`, `&vert:` and the other entities, so operator characters can be searched for.
/// A regular expression for a wildcard pattern: the whole text must match, `*` and `?` stop at
/// `/`, `**` does not.
/// The plain text any match of the regular expression `pattern` starts with, as one or a few alternatives, when there is some
/// and it is ASCII (so that folded names, which have ASCII letters lowercased, can be searched for it). The second part says
/// whether the alternatives are in folded form (a case-insensitive expression) or exact.
pub(super) fn regex_prefix(pattern: &str, insensitive: bool, mods: &Mods) -> Option<(Vec<Vec<u8>>, bool)> {
    use regex_syntax::hir::literal::{ExtractKind, Extractor};
    let hir = regex_syntax::ParserBuilder::new()
        .case_insensitive(insensitive)
        .dot_matches_new_line(mods.dot_all)
        .multi_line(mods.multi_line)
        .swap_greed(mods.ungreedy)
        .build()
        .parse(pattern)
        .ok()?;
    let mut extractor = Extractor::new();
    extractor.kind(ExtractKind::Prefix).limit_total(16).limit_class(4);
    let sequence = extractor.extract(&hir);
    let literals = sequence.literals()?;
    let mut found: Vec<Vec<u8>> = Vec::new();
    for literal in literals {
        let bytes = literal.as_bytes();
        // An empty or short one matches nearly everything, and a non-ASCII one may fold differently from the expression.
        if bytes.len() < 2 || !bytes.is_ascii() || bytes.contains(&0) {
            return None;
        }
        let bytes = if insensitive { bytes.to_ascii_lowercase() } else { bytes.to_vec() };
        if !found.contains(&bytes) {
            found.push(bytes);
        }
    }
    (!found.is_empty() && found.len() <= 4).then_some((found, insensitive))
}

/// The longest run of characters in a wildcard pattern that are neither `*` nor `?`.
pub(super) fn wildcard_literal(text: &str) -> Vec<u8> {
    text.split(['*', '?']).max_by_key(|part| part.len()).unwrap_or("").as_bytes().to_vec()
}

pub(super) fn wildcard_regex(text: &str, whole: bool) -> Result<Regex, QueryError> {
    wildcard_regex_with(text, whole, false, false)
}

/// With `star_all` (`star-all:`), `*` matches separators as well, as `**` always does.
/// In a path, a pattern that does not begin at the root is for its last parts (`docs/*.txt`, `*.txt`), as in Everything.
pub(super) fn wildcard_regex_with(
    text: &str,
    whole: bool,
    star_all: bool,
    in_path: bool,
) -> Result<Regex, QueryError> {
    // `*notes*` is the text `notes` anywhere in the path.
    if in_path
        && whole
        && let Some(inner) = text.strip_prefix('*').and_then(|rest| rest.strip_suffix('*'))
        && !inner.is_empty()
        && !inner.contains(['*', '?'])
    {
        let pattern = format!("(?s){}", regex::escape(inner));
        return Regex::new(&pattern).map_err(|e| QueryError(format!("bad wildcard pattern: {e}")));
    }
    let mut pattern = String::from(match whole {
        // No Windows path begins with one separator: `\sub\*.txt` is for the last parts too (`\\server\*.txt` is not).
        true if cfg!(windows) && in_path && text.starts_with('/') && !text.starts_with("//") => "(?s)",
        true if in_path && !text.starts_with('/') => "(?s)(?:^|/)",
        true => "(?s)^",
        false => "(?s)",
    });
    let chars: Vec<char> = text.chars().collect();
    let mut i = 0;
    while i < chars.len() {
        match chars[i] {
            '*' if chars.get(i + 1) == Some(&'*') => {
                pattern.push_str(".*");
                i += 1;
            }
            '*' if star_all => pattern.push_str(".*"),
            '*' => pattern.push_str("[^/]*"),
            '?' => pattern.push_str("[^/]"),
            c => pattern.push_str(&regex::escape(c.encode_utf8(&mut [0; 4]))),
        }
        i += 1;
    }
    if whole {
        pattern.push('$');
    }
    Regex::new(&pattern).map_err(|e| QueryError(format!("bad wildcard pattern: {e}")))
}

/// Whether an expression matches a name or path. A name can be any bytes on Linux, and a dot, `?` or `[^a]` is a character:
/// what is no character counts as one, or `caf?.txt` would miss such files.
#[inline]
pub(super) fn matches_text(regex: &Regex, hay: &[u8]) -> bool {
    #[cold]
    fn odd(regex: &Regex, hay: &[u8]) -> bool {
        std::str::from_utf8(hay).is_err() && regex.is_match(String::from_utf8_lossy(hay).as_bytes())
    }
    regex.is_match(hay) || (!hay.is_ascii() && odd(regex, hay))
}

/// Whether a name matches a pattern as `wildcard_regex(pattern, true)` says for a name (which has no separator in it):
/// `*` is any text and `?` one character. Making an expression for each of a million patterns takes a minute.
pub(super) fn wildcard_matches(pattern: &str, name: &[u8]) -> bool {
    let name = String::from_utf8_lossy(name);
    let (mut pattern, mut name) = (pattern, name.as_ref());
    // Where to go on from when the text after the last `*` turns out to start later.
    let mut again: Option<(&str, &str)> = None;
    loop {
        let mut left = pattern.chars();
        match left.next() {
            Some('*') => {
                pattern = left.as_str();
                again = Some((pattern, name));
                continue;
            }
            Some(want) => {
                let mut rest = name.chars();
                if let Some(c) = rest.next()
                    && (want == '?' || want == c)
                {
                    (pattern, name) = (left.as_str(), rest.as_str());
                    continue;
                }
            }
            None if name.is_empty() => return true,
            None => {}
        }
        let Some((after, from)) = again else { return false };
        let mut rest = from.chars();
        if rest.next().is_none() {
            return false;
        }
        (pattern, name) = (after, rest.as_str());
        again = Some((after, name));
    }
}

/// An entry's name without its last extension; a folder has no extension, as `stem:` says.
pub(super) fn stem_of(idx: &Index, id: u32) -> &[u8] {
    let name = idx.name(id);
    match name.iter().rposition(|&b| b == b'.') {
        Some(dot) if dot > 0 && !idx.is_dir(id) => &name[..dot],
        _ => name,
    }
}

/// An entry's last extension without its dot; empty when there is none.
pub(super) fn extension_of(idx: &Index, id: u32) -> &[u8] {
    let name = idx.name(id);
    match name.iter().rposition(|&b| b == b'.') {
        Some(dot) if dot > 0 && !idx.is_dir(id) => &name[dot + 1..],
        _ => &[],
    }
}

/// The captures `$0:`-`$9:` of a regular expression applied to `hay`, empty where a group did not match.
/// With `global:` (as Everything does): `$0` runs from the first match to the end of the last, and the groups of
/// every match follow one another from `$1` on (each whole match, when the expression has no groups).
pub(super) fn captures_of(regex: &Regex, hay: &[u8], global: bool) -> Option<Vec<Vec<u8>>> {
    if !global {
        return regex.captures(hay).map(|captures| {
            (0..=9).map(|i| captures.get(i).map_or_else(Vec::new, |m| m.as_bytes().to_vec())).collect()
        });
    }
    let groups = regex.captures_len();
    let mut out = vec![Vec::new()];
    let (mut start, mut end) = (None, 0);
    for captures in regex.captures_iter(hay) {
        let whole = captures.get(0)?;
        start.get_or_insert(whole.start());
        end = whole.end();
        if groups == 1 {
            out.push(whole.as_bytes().to_vec());
        } else {
            out.extend((1..groups).map(|i| captures.get(i).map_or_else(Vec::new, |m| m.as_bytes().to_vec())));
        }
    }
    out[0] = hay[start?..end].to_vec();
    out.resize(10, Vec::new());
    Some(out)
}

/// Makes every run of `/` and `\` one `/`, keeping the leading `//` of a Windows network path.
pub(super) fn normalize_separators(value: &mut Vec<u8>) {
    let leading =
        if cfg!(windows) { value.iter().take_while(|&&b| b == b'/' || b == b'\\').count() } else { 0 };
    let mut out = Vec::with_capacity(value.len());
    let mut rest = &value[..];
    if leading >= 2 {
        out.extend_from_slice(b"//");
        rest = &value[leading..];
    }
    let mut after_separator = false;
    for &b in rest {
        if b == b'/' || b == b'\\' {
            if !after_separator {
                out.push(b'/');
            }
            after_separator = true;
        } else {
            out.push(b);
            after_separator = false;
        }
    }
    *value = out;
}

pub(super) fn is_absolute_path(value: &[u8]) -> bool {
    value.first() == Some(&b'/')
        || (cfg!(windows) && value.len() >= 2 && value[0].is_ascii_alphabetic() && value[1] == b':')
}

/// Splits an expanded value into the name part and the folder part before it. A value with no
/// separator is a name in the entry's own folder; an absolute one with no folder is at the root.
pub(super) fn split_name(value: &[u8]) -> Option<(&[u8], &[u8], bool)> {
    let absolute = is_absolute_path(value);
    let Some(slash) = value.iter().rposition(|&b| b == b'/') else {
        return (!value.is_empty()).then_some((value, &[][..], absolute));
    };
    let name = &value[slash + 1..];
    (!name.is_empty()).then_some((name, &value[..slash], absolute))
}

/// `text` without its punctuation and symbols and/or its white-space (letters, digits and anything else stay).
pub(super) fn strip(text: &[u8], punctuation: bool, whitespace: bool) -> Vec<u8> {
    let Ok(s) = std::str::from_utf8(text) else { return text.to_vec() };
    s.chars()
        .filter(|&c| {
            let punct =
                c.is_ascii_punctuation() || (!c.is_alphanumeric() && !c.is_whitespace() && !c.is_control());
            !((punctuation && punct) || (whitespace && c.is_whitespace()))
        })
        .collect::<String>()
        .into_bytes()
}

pub(super) fn decode_entities(text: &str) -> String {
    if !text.contains('&') {
        return text.to_owned();
    }
    let mut out = String::new();
    let mut rest = text;
    while let Some(at) = rest.find('&') {
        out.push_str(&rest[..at]);
        rest = &rest[at..];
        let decoded = rest.find(':').and_then(|end| {
            let name = &rest[1..end];
            let ch = match name {
                "sp" => Some(' '),
                "vert" => Some('|'),
                "excl" => Some('!'),
                "lt" => Some('<'),
                "gt" => Some('>'),
                "quot" => Some('"'),
                _ => name
                    .strip_prefix("#x")
                    .and_then(|h| u32::from_str_radix(h, 16).ok())
                    .or_else(|| name.strip_prefix('#').and_then(|d| d.parse().ok()))
                    .and_then(char::from_u32),
            };
            ch.map(|c| (c, end + 1))
        });
        match decoded {
            Some((c, used)) => {
                out.push(c);
                rest = &rest[used..];
            }
            None => {
                out.push('&');
                rest = &rest[1..];
            }
        }
    }
    out.push_str(rest);
    out
}

pub(super) fn parse_count(v: &str) -> Result<(i128, i128), QueryError> {
    let n: i128 = v.trim().parse().map_err(|_| not_a(v, "number"))?;
    Ok((n, n))
}

/// A file ID in decimal, or in hexadecimal with `0x`. Everything's NTFS IDs carry a sequence number in
/// the top 16 bits; here the whole number is the inode.
pub(super) fn parse_file_id(v: &str) -> Result<(i128, i128), QueryError> {
    let v = v.trim();
    let n = match v.strip_prefix("0x").or_else(|| v.strip_prefix("0X")) {
        Some(hex) => i128::from_str_radix(hex, 16),
        None => v.parse(),
    };
    let n = n.map_err(|_| QueryError(format!("`{v}` is not a file ID")))?;
    Ok((n, n))
}

/// Whether `hay` contains `needle`.
pub(super) fn contains_bytes(hay: &[u8], needle: &[u8]) -> bool {
    needle.is_empty() || (needle.len() <= hay.len() && hay.windows(needle.len()).any(|w| w == needle))
}

/// The number at the start of a name or property value, for `to-integer:` and `to-number:`. Text that
/// does not start with a number has none.
/// The same search with each text matcher applied to the items of a `;` list (`multi-string:`).
pub(super) fn items(node: Node) -> Node {
    let wrap = |m: Matcher| Matcher::Items(Box::new(m));
    match node {
        Node::And(nodes) => Node::And(nodes.into_iter().map(items).collect()),
        Node::Or(nodes) => Node::Or(nodes.into_iter().map(items).collect()),
        Node::Not(inner) => Node::Not(Box::new(items(*inner))),
        Node::Leaf(Leaf::Text { target, matcher, folded }) => {
            Node::Leaf(Leaf::Text { target, matcher: wrap(matcher), folded })
        }
        Node::Leaf(Leaf::TextAccents { target, matcher, keep_case }) => {
            Node::Leaf(Leaf::TextAccents { target, matcher: wrap(matcher), keep_case })
        }
        other => other,
    }
}

/// Whether an item of the `;` list `hay` (each trimmed) matches.
pub(super) fn any_item(matcher: &Matcher, hay: &[u8]) -> bool {
    hay.split(|&b| b == b';').any(|item| plain_match(matcher, item.trim_ascii()))
}

/// A matcher tried on one value, without the precomputed searchers the scans use.
pub(super) fn plain_match(matcher: &Matcher, hay: &[u8]) -> bool {
    match matcher {
        Matcher::Contains(needle) => contains_bytes(hay, needle),
        Matcher::Equals(text) => hay == &text[..],
        Matcher::Regex(re) | Matcher::Wildcard(re, _) => matches_text(re, hay),
        Matcher::Backtracking(re) => re.is_match(hay),
        Matcher::Soundex(code, whole) => sounds_like(hay, code, *whole),
        Matcher::Pinyin(text, initials) => text.iter().any(|t| crate::pinyin::matches(hay, t, *initials)),
        Matcher::Items(inner) => any_item(inner, hay),
    }
}

/// The group a `regular-expression-match0:`...`9:` function names.
pub(super) fn regex_match_group(name: &str) -> Option<usize> {
    let digit = name.strip_prefix("regularexpressionmatch").or_else(|| name.strip_prefix("regmatch"))?;
    (digit.len() == 1).then(|| digit.parse().ok()).flatten()
}

/// A text search made into one on a capture group: each name matcher tests the group instead. Matchers that look at
/// accents or stripped names have no group form and are left out (their plain half still decides).
pub(super) fn on_group(node: Node, group: usize) -> Node {
    match node {
        Node::And(nodes) => Node::And(nodes.into_iter().map(|n| on_group(n, group)).collect()),
        Node::Or(nodes) => Node::Or(nodes.into_iter().map(|n| on_group(n, group)).collect()),
        Node::Not(inner) => Node::Not(Box::new(on_group(*inner, group))),
        Node::Leaf(Leaf::Text { matcher, folded, .. }) => {
            Node::Leaf(Leaf::RegexMatch { group, matcher, folded })
        }
        Node::All => Node::All,
        _ => Node::All,
    }
}

/// The SQL soundex code of the ASCII letters in `word` (other bytes are skipped when `skip` is set, else they end the word):
/// the first letter, then up to three digits for the consonants that follow (b f p v 1, c g j k q s x z 2, d t 3, l 4,
/// m n 5, r 6), a digit not repeated for neighbors with the same one (H and W between them do not count), vowels and Y
/// separating, padded with 0. None without a letter.
pub(super) fn soundex(word: &[u8], skip: bool) -> Option<[u8; 4]> {
    let mut code = [b'0'; 4];
    let mut len = 0;
    let mut last = 0u8;
    for &b in word {
        if !b.is_ascii_alphabetic() {
            if skip {
                continue;
            }
            break;
        }
        let digit = soundex_digit(b);
        if len == 0 {
            code[0] = b.to_ascii_uppercase();
            len = 1;
            last = digit;
            continue;
        }
        match b.to_ascii_lowercase() {
            b'h' | b'w' => {}
            _ if digit == 0 => last = 0,
            _ if digit != last => {
                if len < 4 {
                    code[len] = digit;
                    len += 1;
                }
                last = digit;
            }
            _ => {}
        }
    }
    (len > 0).then_some(code)
}

pub(super) fn soundex_digit(b: u8) -> u8 {
    match b.to_ascii_lowercase() {
        b'b' | b'f' | b'p' | b'v' => b'1',
        b'c' | b'g' | b'j' | b'k' | b'q' | b's' | b'x' | b'z' => b'2',
        b'd' | b't' => b'3',
        b'l' => b'4',
        b'm' | b'n' => b'5',
        b'r' => b'6',
        _ => 0,
    }
}

/// Whether a word of `hay` (a run of ASCII letters) has the soundex `code`: the whole word with `whole`, else some start
/// of it ("the prefix is matched", so `soundex:david` finds Davidson).
pub(super) fn sounds_like(hay: &[u8], code: &[u8; 4], whole: bool) -> bool {
    let mut i = 0;
    while i < hay.len() {
        if !hay[i].is_ascii_alphabetic() || (i > 0 && hay[i - 1].is_ascii_alphabetic()) {
            i += 1;
            continue;
        }
        let end = hay[i..].iter().position(|b| !b.is_ascii_alphabetic()).map_or(hay.len(), |n| i + n);
        let word = &hay[i..end];
        let found = if whole {
            soundex(word, false).as_ref() == Some(code)
        } else {
            (1..=word.len()).any(|n| soundex(&word[..n], false).as_ref() == Some(code))
        };
        if found {
            return true;
        }
        i = end;
    }
    false
}

/// `hex:`: pairs of hex digits as bytes (spaces between pairs allowed).
pub(super) fn hex_bytes(value: &str) -> Result<Vec<u8>, QueryError> {
    let digits: Vec<u8> = value.bytes().filter(|b| !b.is_ascii_whitespace()).collect();
    if !digits.len().is_multiple_of(2) || !digits.iter().all(u8::is_ascii_hexdigit) {
        return err(format!("`hex:{value}` needs pairs of hex digits"));
    }
    Ok(digits
        .chunks(2)
        .map(|pair| u8::from_str_radix(std::str::from_utf8(pair).unwrap_or("00"), 16).unwrap_or(0))
        .collect())
}

/// `binary:`: the text's own bytes, with `\x00`-`\xff` for any byte (and `\\` for a backslash).
pub(super) fn escaped_bytes(value: &str) -> Result<Vec<u8>, QueryError> {
    let raw = value.as_bytes();
    let mut out = Vec::with_capacity(raw.len());
    let mut i = 0;
    while i < raw.len() {
        if raw[i] == b'\\' && raw.get(i + 1) == Some(&b'\\') {
            out.push(b'\\');
            i += 2;
        } else if raw[i] == b'\\' && matches!(raw.get(i + 1), Some(b'x' | b'X')) {
            let pair = raw.get(i + 2..i + 4).filter(|p| p.iter().all(u8::is_ascii_hexdigit));
            let Some(pair) = pair else {
                return err(format!("`binary:{value}`: `\\x` needs two hex digits"));
            };
            out.push(u8::from_str_radix(std::str::from_utf8(pair).unwrap_or("00"), 16).unwrap_or(0));
            i += 4;
        } else {
            out.push(raw[i]);
            i += 1;
        }
    }
    Ok(out)
}

/// The hexadecimal number a text starts with (`hex-to-number:`): an optional `0x`, then hex digits.
pub(super) fn hex_prefix(bytes: &[u8]) -> Option<f64> {
    let s = std::str::from_utf8(bytes).ok()?.trim_start();
    let s = s.strip_prefix("0x").or_else(|| s.strip_prefix("0X")).unwrap_or(s);
    let digits = s.bytes().take_while(u8::is_ascii_hexdigit).count();
    // More than 16 digits is past what a 64-bit value holds; Everything compares 64-bit integers.
    if digits == 0 || digits > 16 {
        return None;
    }
    u64::from_str_radix(&s[..digits], 16).ok().map(|v| v as f64)
}

/// How much of `v` a hexadecimal number covers: `0x` and the digits after it.
pub(super) fn hex_digits(v: &str) -> usize {
    let prefix = if v.starts_with("0x") || v.starts_with("0X") { 2 } else { 0 };
    prefix + v[prefix..].bytes().take_while(u8::is_ascii_hexdigit).count()
}

pub(super) fn number_prefix(bytes: &[u8], integer: bool) -> Option<f64> {
    let s = std::str::from_utf8(bytes).ok()?.trim_start();
    let mut end = 0;
    for (i, c) in s.char_indices() {
        let ok = (i == 0 && (c == '+' || c == '-')) || c.is_ascii_digit() || (!integer && c == '.');
        if !ok {
            break;
        }
        end = i + c.len_utf8();
    }
    s.get(..end)?.parse::<f64>().ok()
}

pub(super) fn parse_size(v: &str, metric: bool) -> Result<(i128, i128), QueryError> {
    // Also `1,024`, `0x400`, and the `1.` and `1kb.` of a size that is being typed.
    let v = v.trim().to_ascii_lowercase().replace(',', "");
    let v = v.strip_suffix('.').unwrap_or(&v).to_owned();
    if let Some(bytes) = v.strip_prefix("0x").and_then(|hex| i64::from_str_radix(hex, 16).ok()) {
        return Ok((bytes.into(), bytes.into()));
    }
    // Everything's size words, as closed ranges of bytes; the words are categories and stay as they are.
    const KB: i128 = 1024;
    match v.as_str() {
        "empty" => return Ok((0, 0)),
        "tiny" => return Ok((1, 10 * KB)),
        "small" => return Ok((10 * KB + 1, 100 * KB)),
        "medium" => return Ok((100 * KB + 1, KB * KB)),
        "large" => return Ok((KB * KB + 1, 16 * KB * KB)),
        "huge" => return Ok((16 * KB * KB + 1, 128 * KB * KB)),
        "gigantic" => return Ok((128 * KB * KB + 1, i128::MAX / 2)),
        _ => {}
    }
    let split = v.find(|c: char| !(c.is_ascii_digit() || c == '.')).unwrap_or(v.len());
    let (number, unit) = v.split_at(split);
    // JEDEC by default (1024), decimal with `metric:` (1000).
    let k = if metric { 1000.0 } else { 1024.0 };
    let scale: f64 = match unit.trim() {
        "" | "b" | "bytes" => 1.0,
        "k" | "kb" => k,
        "m" | "mb" => k * k,
        "g" | "gb" => k.powi(3),
        "t" | "tb" => k.powi(4),
        "kib" => 1024.0,
        "mib" => 1024.0 * 1024.0,
        "gib" => 1024f64.powi(3),
        "tib" => 1024f64.powi(4),
        other => return err(format!("`{other}` is not a size unit")),
    };
    let n: f64 = number.parse().map_err(|_| not_a(&v, "size"))?;
    let bytes = (n * scale).round() as i128;
    // A whole number of a unit covers that unit, as in Everything: 1kb is 1024 to 2047 bytes (`==1kb` is 1024 only).
    if scale > 1.0 && !number.contains('.') {
        return Ok((bytes, bytes + scale as i128 - 1));
    }
    Ok((bytes, bytes))
}

/// Days since 1970-01-01 of a civil date.
pub(super) fn days_from_civil(y: i64, m: i64, d: i64) -> i64 {
    let y = if m <= 2 { y - 1 } else { y };
    let era = y.div_euclid(400);
    let yoe = y - era * 400;
    let doy = (153 * (if m > 2 { m - 3 } else { m + 9 }) + 2) / 5 + d - 1;
    let doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    era * 146_097 + doe - 719_468
}

/// The civil date of a day count since 1970-01-01.
pub(super) fn civil_from_days(days: i64) -> (i64, i64, i64) {
    let z = days + 719_468;
    let era = z.div_euclid(146_097);
    let doe = z - era * 146_097;
    let yoe = (doe - doe / 1460 + doe / 36_524 - doe / 146_096) / 365;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let day = doy - (153 * mp + 2) / 5 + 1;
    let month = if mp < 10 { mp + 3 } else { mp - 9 };
    (yoe + era * 400 + i64::from(month <= 2), month, day)
}

impl TimeField {
    pub(super) fn key(self) -> SortKey {
        match self {
            TimeField::Modified => SortKey::Modified,
            TimeField::Created => SortKey::Created,
            TimeField::Accessed => SortKey::Accessed,
            TimeField::Changed => SortKey::Changed,
            TimeField::Recent => SortKey::RecentlyChanged,
        }
    }
}

pub(super) fn time_of(idx: &Index, id: u32, field: TimeField) -> i64 {
    match field {
        TimeField::Modified => idx.mtime(id),
        TimeField::Created => idx.created(id),
        TimeField::Accessed => idx.accessed(id),
        TimeField::Changed => idx.changed(id),
        TimeField::Recent => idx.recently_changed(id),
    }
}

/// One part of a FILETIME in the local time zone, `offset` seconds from UTC.
pub(super) fn time_part(filetime: i64, part: TimePart, zone: &Zone) -> i128 {
    let offset = zone.offset(filetime.div_euclid(10_000_000) - 11_644_473_600);
    if let TimePart::Within(level) = part {
        let ms = filetime.div_euclid(10_000) - 11_644_473_600_000 + offset * 1000;
        let (days, ms) = (ms.div_euclid(86_400_000), ms.rem_euclid(86_400_000));
        let (_, month, day) = civil_from_days(days);
        return i128::from(match level {
            1 => (month * 32 + day) * 86_400_000 + ms,
            2 => day * 86_400_000 + ms,
            _ => ms,
        });
    }
    let secs = filetime.div_euclid(10_000_000) - 11_644_473_600 + offset;
    let days = secs.div_euclid(86_400);
    let (year, month, day) = civil_from_days(days);
    i128::from(match part {
        TimePart::Year => year,
        TimePart::Month => month,
        TimePart::Day => day,
        TimePart::DayOfWeek => (days + 4).rem_euclid(7),
        TimePart::Hour => secs.rem_euclid(86_400) / 3600,
        TimePart::TimeOfDay => secs.rem_euclid(86_400),
        TimePart::Within(_) => 0,
    })
}

pub(super) fn filetime_of(unix_secs: i64) -> i128 {
    (i128::from(unix_secs) + 11_644_473_600) * 10_000_000
}

/// How many of the first fields of an ISO 8601 date are `*` (1 to 3), from the first value of `text` (`*-02`,
/// `*-*-*T9:00..*-*-*T17:00`).
pub(super) fn wild_level(text: &str) -> Result<u8, QueryError> {
    let first =
        text.trim_start_matches(['<', '>', '=', '!']).split("..").find(|s| !s.is_empty()).unwrap_or("");
    let date = first.split(['t', 'T']).next().unwrap_or("");
    let level = date.split('-').take_while(|p| *p == "*").count();
    if (1..=3).contains(&level) {
        Ok(level as u8)
    } else {
        Err(QueryError(format!(
            "cannot read the date `{text}`: `*` stands for the year, then the month, then the day"
        )))
    }
}

/// A date that starts with fixed fields and has `*` after them (`2026-*-15`, `2026-03-*`): the fixed part as a date,
/// and the rest with `*` in place of the fixed fields, when it says more than "any". `None` for anything else.
pub(super) fn fixed_then_stars(value: &str) -> Option<(String, Option<String>)> {
    let v = value.trim().to_ascii_lowercase();
    if !v.contains('*') || v.contains("..") || v.starts_with(['<', '>', '=', '!']) {
        return None;
    }
    let (date, time) = match v.split_once('t') {
        Some((d, t)) => (d, Some(t)),
        None => (v.as_str(), None),
    };
    let parts: Vec<&str> = date.split('-').collect();
    let k = parts.iter().take_while(|p| **p != "*").count();
    if k == 0 || k == parts.len() || parts[0].len() != 4 {
        return None;
    }
    let fixed = parts[..k].join("-");
    let rest: Vec<&str> = std::iter::repeat_n("*", k).chain(parts[k..].iter().copied()).collect();
    if rest.iter().all(|p| *p == "*") && time.is_none() {
        return Some((fixed, None));
    }
    let mut rest = rest.join("-");
    if let Some(t) = time {
        rest.push('t');
        rest.push_str(t);
    }
    Some((fixed, Some(rest)))
}

/// Whether a date value is an age back from now (`lastweek`, `past2days`, `3hours`) rather than a date.
pub(super) fn is_age(value: &str) -> bool {
    let v = value.trim().to_ascii_lowercase();
    let v = v.strip_prefix("last").or_else(|| v.strip_prefix("past")).unwrap_or(&v);
    if matches!(v, "week" | "month" | "year" | "day" | "hour" | "minute" | "min" | "second" | "sec") {
        return true;
    }
    let split = v.find(|c: char| !c.is_ascii_digit()).unwrap_or(v.len());
    split > 0
        && split < v.len()
        && matches!(
            &v[split..],
            "s" | "sec"
                | "secs"
                | "second"
                | "seconds"
                | "min"
                | "mins"
                | "minute"
                | "minutes"
                | "h"
                | "hour"
                | "hours"
                | "d"
                | "day"
                | "days"
                | "w"
                | "week"
                | "weeks"
                | "month"
                | "months"
                | "y"
                | "year"
                | "years"
        )
}

/// A two-digit year in Windows' default window, 1950 to 2049 (`26` is 2026, `70` is 1970).
pub(super) fn two_digit_year(yy: i64) -> i64 {
    if yy <= 49 { 2000 + yy } else { 1900 + yy }
}

/// An ISO 8601 date whose first `level` fields are `*`, as the interval it covers of what `TimePart::Within` counts.
pub(super) fn parse_wild(v: &str, level: u8) -> Result<(i128, i128), QueryError> {
    let bad = || QueryError(format!("cannot read the date `{v}`"));
    let lower = v.trim().to_ascii_lowercase();
    let (date, time) = match lower.split_once('t') {
        Some((d, t)) => (d, Some(t)),
        None => (lower.as_str(), None),
    };
    let parts: Vec<&str> = date.split('-').collect();
    let level = usize::from(level);
    if parts.len() > 3
        || parts.len() < level
        || parts.iter().take(level).any(|p| *p != "*")
        || time.is_some() && parts.len() != 3
    {
        return Err(bad());
    }
    // `*` after a number is any value of that field (`*-03-*` is March of any year, any day).
    let fixed: Vec<Option<i64>> = parts[level.min(parts.len())..]
        .iter()
        .map(|p| {
            if *p == "*" {
                return Some(None);
            }
            p.parse::<i64>().ok().filter(|_| !p.is_empty() && p.len() <= 2).map(Some)
        })
        .collect::<Option<_>>()
        .ok_or_else(bad)?;
    // The fields after the stars: month (when the year is a star), day, then the time of day in milliseconds.
    let mut month = (1, 12);
    let mut day = (1, 31);
    let mut field = fixed.iter();
    if level == 1
        && let Some(&Some(m)) = field.next()
    {
        month = (m, m);
    }
    if level <= 2
        && let Some(&Some(d)) = field.next()
    {
        day = (d, d);
    }
    if !(1..=12).contains(&month.0) || !(1..=31).contains(&day.0) {
        return Err(bad());
    }
    let ms = match time {
        Some(t) => {
            let (start, width) = iso_time_ms(t).ok_or_else(bad)?;
            (start, start + width - 1)
        }
        None => (0, 86_399_999),
    };
    let key = |m: i64, d: i64, ms: i64| -> i128 {
        i128::from(match level {
            1 => (m * 32 + d) * 86_400_000 + ms,
            2 => d * 86_400_000 + ms,
            _ => ms,
        })
    };
    Ok((key(month.0, day.0, ms.0), key(month.1, day.1, ms.1)))
}

/// Milliseconds since midnight in an ISO 8601 time (`9`, `09:30`, `093015`, `09:30:15.250`), and how wide the value is
/// (an hour, a minute, a second, a millisecond).
pub(super) fn iso_time_ms(s: &str) -> Option<(i64, i64)> {
    let digits = |s: &str| !s.is_empty() && s.chars().all(|c| c.is_ascii_digit());
    let (hms, frac) = match s.split_once('.') {
        Some((hms, frac)) => (hms, Some(frac)),
        None => (s, None),
    };
    let fields: Vec<&str> = if hms.contains(':') {
        hms.split(':').collect()
    } else {
        if hms.is_empty() || hms.len() > 6 || !hms.len().is_multiple_of(2) {
            return None;
        }
        hms.as_bytes().chunks(2).map(|c| std::str::from_utf8(c).unwrap_or("")).collect()
    };
    if fields.is_empty() || fields.len() > 3 || fields.iter().any(|f| f.is_empty() || f.len() > 2) {
        return None;
    }
    let n = |i: usize| fields.get(i).and_then(|f| f.parse::<i64>().ok());
    let (h, m, sec) = (n(0)?, n(1).unwrap_or(0), n(2).unwrap_or(0));
    if h > 23 || m > 59 || sec > 59 {
        return None;
    }
    let mut ms = (h * 3600 + m * 60 + sec) * 1000;
    let width = match frac {
        None => match fields.len() {
            1 => 3_600_000,
            2 => 60_000,
            _ => 1000,
        },
        Some(frac) => {
            if fields.len() != 3 || frac.len() > 3 || !digits(frac) {
                return None;
            }
            ms += frac.parse::<i64>().ok()? * 10i64.pow(3 - frac.len() as u32);
            1
        }
    };
    Some((ms, width))
}

/// A date or duration as the interval of file times it covers.
pub(super) fn parse_date(
    v: &str,
    now: i64,
    zone: &Zone,
    week_start: u8,
    day_first: bool,
) -> Result<(i128, i128), QueryError> {
    let v = v.trim().to_ascii_lowercase();
    // `past` is `last`, as in Everything.
    let v = match v.strip_prefix("past") {
        Some(rest) => format!("last{rest}"),
        None => v,
    };
    // An age has no end: what is newer than a week ago, dates in the future included, as in Everything.
    const LATER: i128 = i128::MAX / 4;
    // `last2days` is `2days`.
    let v = match v.strip_prefix("last") {
        Some(rest) if rest.starts_with(|c: char| c.is_ascii_digit()) => rest.to_owned(),
        Some(rest @ ("day" | "hour" | "minute" | "min" | "second" | "sec")) => format!("1{rest}"),
        _ => v,
    };
    // `2020-`, `2020-03-`, `2019.` and `2026-01-12t` are dates that are being typed.
    let v = match v.strip_suffix(['-', '/', '.', 't']) {
        Some(rest)
            if rest.ends_with(|c: char| c.is_ascii_digit())
                && rest.starts_with(|c: char| c.is_ascii_digit()) =>
        {
            rest.to_owned()
        }
        _ => v,
    };
    // The local calendar day containing `t`, as unix seconds [start, end).
    let midnight = |day: i64| zone.utc(day * 86_400);
    let offset = zone.offset(now);
    let day = |t: i64| {
        let day = (t + zone.offset(t)).div_euclid(86_400);
        (midnight(day), midnight(day + 1))
    };
    let span = |(start, end): (i64, i64)| Ok((filetime_of(start), filetime_of(end) - 1));
    let (year, month, _) = civil_from_days((now + offset).div_euclid(86_400));
    let month_start = |y: i64, m: i64| midnight(days_from_civil(y, m, 1));
    let next_month = |y: i64, m: i64| if m == 12 { month_start(y + 1, 1) } else { month_start(y, m + 1) };
    let today = (now + offset).div_euclid(86_400);
    // The calendar week (from `week_start`, Monday by default), month or year `delta` places from the current one.
    // Day 0 (1970-01-01) was a Thursday, three days after a Monday.
    let week = |delta: i64| {
        let first = today - (today + 3 - i64::from(week_start)).rem_euclid(7) + 7 * delta;
        span((midnight(first), midnight(first + 7)))
    };
    let month_of = |delta: i64| {
        let index = year * 12 + (month - 1) + delta;
        let (y, m) = (index.div_euclid(12), index.rem_euclid(12) + 1);
        span((month_start(y, m), next_month(y, m)))
    };
    let year_of = |delta: i64| span((month_start(year + delta, 1), month_start(year + delta + 1, 1)));
    // Now, `n` calendar months earlier: the same day of the month (the last day if it has none) at the same time.
    let months_back = |n: i64| {
        let (y, m, d) = civil_from_days(today);
        let index = y * 12 + (m - 1) - n;
        let (y, m) = (index.div_euclid(12), index.rem_euclid(12) + 1);
        let length = days_from_civil(if m == 12 { y + 1 } else { y }, if m == 12 { 1 } else { m + 1 }, 1)
            - days_from_civil(y, m, 1);
        zone.utc(days_from_civil(y, m, d.min(length)) * 86_400 + (now + offset).rem_euclid(86_400))
    };
    match v.as_str() {
        "today" => return span(day(now)),
        "yesterday" => return span((midnight(today - 1), midnight(today))),
        "tomorrow" => return span((midnight(today + 1), midnight(today + 2))),
        // The calendar period that holds today, the one before it and the one after it.
        "thisweek" => return week(0),
        "previousweek" | "prevweek" => return week(-1),
        "nextweek" => return week(1),
        "thismonth" => return month_of(0),
        "previousmonth" | "prevmonth" => return month_of(-1),
        "nextmonth" => return month_of(1),
        "thisyear" => return year_of(0),
        "previousyear" | "prevyear" => return year_of(-1),
        "nextyear" => return year_of(1),
        // Back from now by a week, a month or a year, which is not the same as the calendar period before this one.
        "lastweek" => return Ok((filetime_of(now - 7 * 86_400), LATER)),
        "lastmonth" => return Ok((filetime_of(months_back(1)), LATER)),
        "lastyear" => return Ok((filetime_of(months_back(12)), LATER)),
        // The date of the most recent such day, today included.
        "sunday" | "sun" | "monday" | "mon" | "tuesday" | "tue" | "wednesday" | "wed" | "thursday"
        | "thu" | "friday" | "fri" | "saturday" | "sat" => {
            const DAYS: [&str; 7] = ["sun", "mon", "tue", "wed", "thu", "fri", "sat"];
            let target = DAYS.iter().position(|d| v.starts_with(d)).unwrap_or(0) as i64;
            let back = ((today + 4).rem_euclid(7) - target).rem_euclid(7);
            return span((midnight(today - back), midnight(today - back + 1)));
        }
        // A month this year, or last year if it has not come yet.
        "january" | "jan" | "february" | "feb" | "march" | "mar" | "april" | "apr" | "may" | "june"
        | "jun" | "july" | "jul" | "august" | "aug" | "september" | "sep" | "october" | "oct"
        | "november" | "nov" | "december" | "dec" => {
            const MONTHS: [&str; 12] =
                ["jan", "feb", "mar", "apr", "may", "jun", "jul", "aug", "sep", "oct", "nov", "dec"];
            let m = MONTHS.iter().position(|n| v.starts_with(n)).unwrap_or(0) as i64 + 1;
            let y = if m <= month { year } else { year - 1 };
            return span((month_start(y, m), next_month(y, m)));
        }
        // To date: from the start of the month, quarter or year until now.
        "mtd" => return span((month_start(year, month), now)),
        "qtd" => return span((month_start(year, (month - 1) / 3 * 3 + 1), now)),
        "ytd" => return span((month_start(year, 1), now)),
        "unknown" => return Ok((0, 0)),
        _ => {}
    }
    // Calendar dates: YYYY, YYYY-MM, YYYY-MM-DD, with `-` or `/`, or YYYYMMDD.
    let digits = |s: &str| s.chars().all(|c| c.is_ascii_digit()) && !s.is_empty();
    let parts: Vec<&str> = v.split(['-', '/', '.']).collect();
    let number = |s: &str| s.parse::<i64>().map_err(|_| QueryError(format!("cannot read the date `{v}`")));
    let calendar = |y: i64, m: i64, d: Option<i64>| {
        if !(1..=12).contains(&m) || d.is_some_and(|d| !(1..=31).contains(&d)) {
            return err(format!("cannot read the date `{v}`"));
        }
        let start = days_from_civil(y, m, d.unwrap_or(1));
        let end = match d {
            Some(_) => midnight(start + 1),
            None => next_month(y, m),
        };
        span((midnight(start), end))
    };
    // A Windows FILETIME in hexadecimal (`0x...`); decimals are below, where they cannot be
    // confused with the shorter forms.
    if let Some(hex) = v.strip_prefix("0x")
        && let Ok(value) = u64::from_str_radix(hex, 16)
    {
        let value = i128::from(value);
        return Ok((value, value));
    }
    // An ISO 8601 date with a time: `20260302T10`, `2026-03-02T10:00:00.500`.
    let iso_date = |s: &str| -> Option<(i64, i64, i64)> {
        if digits(s) {
            return match s.len() {
                4 => Some((s.parse().ok()?, 1, 1)),
                8 => Some((s[..4].parse().ok()?, s[4..6].parse().ok()?, s[6..].parse().ok()?)),
                _ => None,
            };
        }
        let p: Vec<&str> = s.split('-').collect();
        if p.is_empty() || p.len() > 3 || p[0].len() != 4 || !p.iter().all(|p| digits(p)) {
            return None;
        }
        let n = |i: usize| p.get(i).and_then(|p| p.parse::<i64>().ok());
        Some((n(0)?, n(1).unwrap_or(1), n(2).unwrap_or(1)))
    };
    // Milliseconds since midnight, and how wide that value is (an hour, a minute, a second, a millisecond).
    let iso_time = iso_time_ms;
    if let Some((date, time)) = v.split_once('t')
        && let Some((y, m, d)) = iso_date(date)
        && let Some((ms, width)) = iso_time(time)
        && (1..=12).contains(&m)
        && (1..=31).contains(&d)
    {
        let second = zone.utc(days_from_civil(y, m, d) * 86_400 + ms / 1000);
        let start = filetime_of(second) + i128::from(ms % 1000) * 10_000; // a millisecond is 10,000 ticks
        let ticks = i128::from(width) * 10_000;
        return Ok((start, start + ticks - 1));
    }
    // An Excel date serial: a day count in 10000..99999, with an optional fraction of the day.
    if let Some((whole, frac)) = v.split_once('.')
        && whole.len() == 5
        && digits(whole)
        && digits(frac)
    {
        let (y, m, d) = civil_from_days(days_from_civil(1899, 12, 30) + number(whole)?);
        let seconds = (format!("0.{frac}").parse::<f64>().unwrap_or(0.0) * 86_400.0).round() as i64;
        let start = filetime_of(zone.utc(days_from_civil(y, m, d) * 86_400 + seconds));
        return Ok((start, start + 10_000_000 - 1)); // that second
    }
    if parts.iter().all(|p| digits(p)) {
        match (parts.len(), parts[0].len()) {
            // One digit is a year of this decade.
            (1, 1) => {
                let y = year - year % 10 + number(parts[0])?;
                return span((month_start(y, 1), month_start(y + 1, 1)));
            }
            // A two-digit year, in Windows' window.
            (1, 2) => {
                let y = two_digit_year(number(parts[0])?);
                return span((month_start(y, 1), month_start(y + 1, 1)));
            }
            (1, 4) => {
                let y = number(parts[0])?;
                return span((month_start(y, 1), month_start(y + 1, 1)));
            }
            // An Excel serial without a time of day.
            (1, 5) => {
                let (y, m, d) = civil_from_days(days_from_civil(1899, 12, 30) + number(parts[0])?);
                return calendar(y, m, Some(d));
            }
            // YYMMDD, as in the manual's example (260702 is 2026-07-02).
            (1, 6) => {
                return calendar(
                    two_digit_year(number(&parts[0][..2])?),
                    number(&parts[0][2..4])?,
                    Some(number(&parts[0][4..])?),
                );
            }
            (1, 8) => {
                return calendar(
                    number(&parts[0][..4])?,
                    number(&parts[0][4..6])?,
                    Some(number(&parts[0][6..])?),
                );
            }
            // A Windows FILETIME in decimal: 9 digits or more, so it cannot be a year or a date.
            (1, n) if n >= 9 => {
                let value: i128 =
                    parts[0].parse().map_err(|_| QueryError(format!("cannot read the date `{v}`")))?;
                return Ok((value, value));
            }
            // MM/YYYY (the month first) as well as YYYY/MM.
            (2, 1 | 2) if parts[1].len() == 4 => {
                return calendar(number(parts[1])?, number(parts[0])?, None);
            }
            (2, 4) => return calendar(number(parts[0])?, number(parts[1])?, None),
            (3, 4) => return calendar(number(parts[0])?, number(parts[1])?, Some(number(parts[2])?)),
            // The year last, the day and month in the locale's order (`15/03/2026`, `3/15/26`).
            (3, 1 | 2) if matches!(parts[2].len(), 2 | 4) => {
                let year = number(parts[2])?;
                let year = if parts[2].len() == 2 { two_digit_year(year) } else { year };
                let (a, b) = (number(parts[0])?, number(parts[1])?);
                let (d, m) = if day_first { (a, b) } else { (b, a) };
                return calendar(year, m, Some(d));
            }
            _ => {}
        }
    }
    // A duration back from now: `2days`, `10mins`.
    let split = v.find(|c: char| !c.is_ascii_digit()).unwrap_or(v.len());
    if split > 0 && split < v.len() {
        let (n, unit) = v.split_at(split);
        let seconds: i64 = match unit {
            "s" | "sec" | "secs" | "second" | "seconds" => 1,
            "min" | "mins" | "minute" | "minutes" => 60,
            "h" | "hour" | "hours" => 3600,
            "d" | "day" | "days" => 86_400,
            "w" | "week" | "weeks" => 7 * 86_400,
            "month" | "months" | "y" | "year" | "years" => 0,
            _ => return err(format!("cannot read the date `{v}`")),
        };
        let n = number(n)?;
        // Months and years go back by the calendar, as `lastmonth` and `lastyear` do.
        if seconds == 0 {
            let months = n.saturating_mul(if unit.starts_with('m') { 1 } else { 12 }).min(12_000);
            return Ok((filetime_of(months_back(months)), LATER));
        }
        return Ok((filetime_of(now - n.saturating_mul(seconds)), LATER));
    }
    if v.trim().is_empty() {
        return Err(not_a(&v, "date"));
    }
    err(format!("cannot read the date `{v}`"))
}
