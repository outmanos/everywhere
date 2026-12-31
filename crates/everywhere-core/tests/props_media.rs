//! Makes real media files with `ffmpeg` and compares what the property readers find with
//! `ffprobe`'s answers. Skipped when either tool is missing, unless
//! `EVERYWHERE_FS_TOOLS_REQUIRED` is set.
#![cfg(unix)]

mod common;

use std::collections::HashMap;
use std::fs::{self, File};
use std::path::Path;
use std::process::Command;

use everywhere_core::ReadAt;
use everywhere_core::props::{Props, extract};

struct Mem(Vec<u8>);

impl ReadAt for Mem {
    fn read_exact_at(&self, buf: &mut [u8], offset: u64) -> std::io::Result<()> {
        self.0.as_slice().read_exact_at(buf, offset)
    }
}

fn have_tools() -> bool {
    let ok = ["ffmpeg", "ffprobe"]
        .iter()
        .all(|t| Command::new(t).arg("-version").output().is_ok_and(|o| o.status.success()));
    if !ok {
        assert!(std::env::var_os("EVERYWHERE_FS_TOOLS_REQUIRED").is_none(), "ffmpeg and ffprobe are needed");
        eprintln!("skipped: ffmpeg or ffprobe is missing");
    }
    ok
}

fn ffmpeg(args: &[&str]) {
    let out = Command::new("ffmpeg").args(["-v", "error", "-y"]).args(args).output().expect("run ffmpeg");
    assert!(out.status.success(), "ffmpeg {args:?}: {}", String::from_utf8_lossy(&out.stderr));
}

/// What ffprobe says: the format's duration and tags, and the first video and audio stream.
#[derive(Default, Debug)]
struct Probe {
    duration_ms: f64,
    video: HashMap<String, String>,
    audio: HashMap<String, String>,
}

fn probe(path: &Path) -> Probe {
    let out = Command::new("ffprobe")
        .args(["-v", "error", "-show_format", "-show_streams", "-of", "compact"])
        .arg(path)
        .output()
        .expect("run ffprobe");
    assert!(out.status.success());
    let mut p = Probe::default();
    for line in String::from_utf8_lossy(&out.stdout).lines() {
        let fields: HashMap<String, String> = line
            .split('|')
            .skip(1)
            .filter_map(|f| f.split_once('='))
            .map(|(k, v)| (k.to_owned(), v.to_owned()))
            .collect();
        if line.starts_with("format|") {
            p.duration_ms =
                fields.get("duration").and_then(|d| d.parse::<f64>().ok()).unwrap_or(0.0) * 1000.0;
        } else if line.starts_with("stream|") {
            match fields.get("codec_type").map(String::as_str) {
                Some("video") if p.video.is_empty() => p.video = fields,
                Some("audio") if p.audio.is_empty() => p.audio = fields,
                _ => {}
            }
        }
    }
    p
}

fn read(path: &Path) -> Props {
    let ext = path.extension().unwrap().to_str().unwrap().to_ascii_lowercase();
    let f = File::open(path).unwrap();
    let len = f.metadata().unwrap().len();
    extract(&f, len, ext.as_bytes()).unwrap_or_else(|| panic!("{} was not read", path.display()))
}

fn num(m: &HashMap<String, String>, key: &str) -> u32 {
    m.get(key).and_then(|v| v.parse().ok()).unwrap_or(0)
}

fn check_media(path: &Path, expect_video: bool) -> Props {
    let (got, want) = (read(path), probe(path));
    let name = path.file_name().unwrap().to_string_lossy();
    let tolerance = (want.duration_ms * 0.03).max(60.0);
    assert!(
        (got.length_ms as f64 - want.duration_ms).abs() <= tolerance,
        "{name}: length {} ms, ffprobe {} ms",
        got.length_ms,
        want.duration_ms
    );
    if !want.audio.is_empty() {
        assert_eq!(got.sample_rate, num(&want.audio, "sample_rate"), "{name}: sample rate");
        assert_eq!(u32::from(got.channels), num(&want.audio, "channels"), "{name}: channels");
    }
    if expect_video {
        assert_eq!(
            (got.width, got.height),
            (num(&want.video, "width"), num(&want.video, "height")),
            "{name}: size"
        );
    }
    got
}

const TAGS: [(&str, &str); 6] = [
    ("title", "A Tïtle for Tests"),
    ("artist", "The Artists"),
    ("album", "Album Name"),
    ("album_artist", "Various Artists"),
    ("genre", "Rock"),
    ("comment", "a short comment"),
];

fn tag_args() -> Vec<String> {
    let mut v = Vec::new();
    for (k, val) in TAGS {
        v.push("-metadata".to_owned());
        v.push(format!("{k}={val}"));
    }
    v.extend(["-metadata".into(), "track=3/12".into(), "-metadata".into(), "date=2019".into()]);
    v
}

fn assert_tags(p: &Props, name: &str) {
    assert_eq!(p.title.as_deref(), Some("A Tïtle for Tests"), "{name}: title");
    assert_eq!(p.artist.as_deref(), Some("The Artists"), "{name}: artist");
    assert_eq!(p.album.as_deref(), Some("Album Name"), "{name}: album");
    assert_eq!(p.genre.as_deref(), Some("Rock"), "{name}: genre");
    assert_eq!(p.album_artist.as_deref(), Some("Various Artists"), "{name}: album artist");
    assert_eq!(p.comment.as_deref(), Some("a short comment"), "{name}: comment");
    assert_eq!(p.track, 3, "{name}: track");
    assert_eq!(p.year, 2019, "{name}: year");
}

fn make(dir: &Path, file: &str, input: &[&str], codec_and_tags: &[&str]) -> std::path::PathBuf {
    let out = dir.join(file);
    let tags = tag_args();
    let mut args: Vec<&str> = input.to_vec();
    args.extend_from_slice(codec_and_tags);
    args.extend(tags.iter().map(String::as_str));
    args.push(out.to_str().unwrap());
    ffmpeg(&args);
    out
}

const SINE: [&str; 4] = ["-f", "lavfi", "-i", "sine=frequency=440:duration=3.2:sample_rate=44100"];
const VIDEO: [&str; 4] = ["-f", "lavfi", "-i", "testsrc=duration=2:size=320x240:rate=10"];

#[test]
fn audio_files() {
    if !have_tools() {
        return;
    }
    let dir = common::scratch("props-audio");
    for (file, codec, tagged, id3v1) in [
        ("cbr.mp3", &["-c:a", "libmp3lame", "-b:a", "128k", "-id3v2_version", "3"][..], true, false),
        (
            "v24.mp3",
            &["-c:a", "libmp3lame", "-b:a", "192k", "-id3v2_version", "4", "-write_id3v1", "1"][..],
            true,
            true,
        ),
        ("vbr.mp3", &["-c:a", "libmp3lame", "-q:a", "4", "-id3v2_version", "3"][..], true, false),
        ("mono.mp3", &["-c:a", "libmp3lame", "-ac", "1", "-ar", "22050", "-b:a", "64k"][..], true, false),
        ("x.flac", &["-c:a", "flac"][..], true, false),
        ("x.ogg", &["-c:a", "libvorbis", "-q:a", "3"][..], true, false),
        ("x.opus", &["-c:a", "libopus", "-b:a", "64k"][..], true, false),
        ("x.m4a", &["-c:a", "aac", "-b:a", "96k"][..], true, false),
        ("x.wav", &["-c:a", "pcm_s16le", "-ac", "2"][..], false, false),
    ] {
        let _ = id3v1;
        let path = make(&dir, file, &SINE, codec);
        let got = check_media(&path, false);
        if tagged {
            assert_tags(&got, file);
        }
        assert!(got.audio_bitrate > 0, "{file}: audio bitrate");
        eprintln!("{file}: {got:?}");
    }
    // A WAV with INFO tags.
    let wav = make(&dir, "tagged.wav", &SINE, &["-c:a", "pcm_s16le"]);
    let got = read(&wav);
    assert_eq!(got.title.as_deref(), Some("A Tïtle for Tests"));
    assert_eq!(got.artist.as_deref(), Some("The Artists"));
    fs::remove_dir_all(&dir).unwrap();
}

#[test]
fn video_files() {
    if !have_tools() {
        return;
    }
    let dir = common::scratch("props-video");
    let mut av = VIDEO.to_vec();
    av.extend(SINE);
    for (file, codec) in [
        ("x.mp4", &["-c:v", "libx264", "-pix_fmt", "yuv420p", "-c:a", "aac", "-shortest"][..]),
        ("x.mkv", &["-c:v", "libx264", "-pix_fmt", "yuv420p", "-c:a", "libvorbis", "-shortest"][..]),
        ("x.webm", &["-c:v", "libvpx", "-c:a", "libvorbis", "-shortest"][..]),
        ("x.avi", &["-c:v", "mpeg4", "-c:a", "libmp3lame", "-shortest"][..]),
    ] {
        let path = make(&dir, file, &av, codec);
        let got = check_media(&path, true);
        eprintln!("{file}: {got:?}");
    }
    let mp4 = dir.join("x.mp4");
    let got = read(&mp4);
    assert_eq!(got.title.as_deref(), Some("A Tïtle for Tests"));
    assert_eq!(got.artist.as_deref(), Some("The Artists"));
    // 20 frames at 10 per second, one video and one audio track.
    assert_eq!(got.video_format.as_deref(), Some("H.264"));
    assert_eq!((got.frame_count, got.video_tracks, got.audio_tracks), (20, 1, 1));
    assert!(got.video_bitrate > 0 && got.video_bitrate < 100_000, "video bitrate {}", got.video_bitrate);
    assert!((9_900..=10_100).contains(&got.frame_rate), "mp4 rate {}", got.frame_rate);
    let mkv = read(&dir.join("x.mkv"));
    assert_eq!(mkv.video_format.as_deref(), Some("H.264"));
    assert_eq!((mkv.video_tracks, mkv.audio_tracks), (1, 1));
    assert!((9_900..=10_100).contains(&mkv.frame_rate), "mkv rate {}", mkv.frame_rate);
    assert_eq!(read(&dir.join("x.webm")).video_format.as_deref(), Some("VP8"));
    // AVI keeps the tags in a LIST INFO chunk after the headers.
    let avi = read(&dir.join("x.avi"));
    assert_eq!(avi.title.as_deref(), Some(TAGS[0].1));
    assert_eq!(avi.artist.as_deref(), Some(TAGS[1].1));
    assert_eq!(avi.album.as_deref(), Some(TAGS[2].1));
    assert_eq!(avi.genre.as_deref(), Some(TAGS[4].1));
    assert_eq!(avi.comment.as_deref(), Some(TAGS[5].1));
    assert_eq!(avi.year, 2019);
    fs::remove_dir_all(&dir).unwrap();
}

/// Text tags beyond the first six: a composer, conductor, copyright, description, encoder and
/// publisher. ID3v2 has a frame for each; iTunes atoms exist for three of them.
#[test]
fn more_text_tags() {
    if !have_tools() {
        return;
    }
    let dir = common::scratch("props-more-tags");
    let tags = [
        ("composer", "The Composer"),
        ("conductor", "The Conductor"),
        ("copyright", "The Copyright"),
        ("description", "The Description"),
        ("encoded_by", "The Encoder"),
        ("publisher", "The Publisher"),
    ];
    let with_tags = |codec: &[&str], file: &str| {
        let path = dir.join(file);
        let path_text = path.display().to_string();
        let mut args: Vec<&str> = SINE.to_vec();
        args.extend_from_slice(codec);
        let metadata: Vec<String> =
            tags.iter().flat_map(|(key, value)| ["-metadata".to_owned(), format!("{key}={value}")]).collect();
        args.extend(metadata.iter().map(String::as_str));
        args.push(&path_text);
        ffmpeg(&args);
        read(&path)
    };
    let mp3 = with_tags(&["-c:a", "libmp3lame", "-b:a", "128k", "-id3v2_version", "3"], "tags.mp3");
    assert_eq!(mp3.composer.as_deref(), Some("The Composer"));
    assert_eq!(mp3.conductor.as_deref(), Some("The Conductor"));
    assert_eq!(mp3.copyright.as_deref(), Some("The Copyright"));
    assert_eq!(mp3.description.as_deref(), Some("The Description"));
    assert_eq!(mp3.encoded_by.as_deref(), Some("The Encoder"));
    assert_eq!(mp3.publisher.as_deref(), Some("The Publisher"));
    // Ogg keeps Vorbis comments, where the keys are free-form.
    let ogg = with_tags(&["-c:a", "libvorbis"], "tags.ogg");
    assert_eq!(ogg.composer.as_deref(), Some("The Composer"));
    assert_eq!(ogg.copyright.as_deref(), Some("The Copyright"));
    assert_eq!(ogg.publisher.as_deref(), Some("The Publisher"));
    // iTunes atoms: composer, copyright and description (its encoder atom is written from `encoder`).
    let m4a = with_tags(&["-c:a", "aac", "-b:a", "96k"], "tags.m4a");
    assert_eq!(m4a.composer.as_deref(), Some("The Composer"));
    assert_eq!(m4a.copyright.as_deref(), Some("The Copyright"));
    assert_eq!(m4a.description.as_deref(), Some("The Description"));
    // Matroska keeps them as SimpleTag names in a Tags element.
    let mka = with_tags(&["-c:a", "libvorbis"], "tags.mka");
    assert_eq!(mka.composer.as_deref(), Some("The Composer"));
    assert_eq!(mka.conductor.as_deref(), Some("The Conductor"));
    assert_eq!(mka.copyright.as_deref(), Some("The Copyright"));
    assert_eq!(mka.description.as_deref(), Some("The Description"));
    assert_eq!(mka.encoded_by.as_deref(), Some("The Encoder"));
    assert_eq!(mka.publisher.as_deref(), Some("The Publisher"));
    // ffmpeg writes no composer or publisher to a RIFF INFO list (INFO has no conductor), but it writes a copyright and an
    // encoded-by name.
    let wav = with_tags(&["-c:a", "pcm_s16le"], "tags.wav");
    assert_eq!(wav.copyright.as_deref(), Some("The Copyright"));
    assert_eq!(wav.encoded_by.as_deref(), Some("The Encoder"));
    fs::remove_dir_all(&dir).unwrap();
}

#[test]
fn more_media_tags() {
    if !have_tools() {
        return;
    }
    let dir = common::scratch("props-media-tags");
    let tags = [
        ("bpm", "120"),
        ("key", "F#m"),
        ("mood", "Chill"),
        ("period", "Baroque"),
        ("part_of_set", "1/2"),
        ("parental_rating", "PG"),
        ("director", "The Director"),
        ("writer", "The Writer"),
        ("producer", "The Producer"),
        ("date_encoded", "2019-03-02"),
        ("date_released", "2020-05-06"),
    ];
    let with_tags = |codec: &[&str], file: &str| {
        let path = dir.join(file);
        let path_text = path.display().to_string();
        let mut args: Vec<&str> = SINE.to_vec();
        args.extend_from_slice(codec);
        let metadata: Vec<String> =
            tags.iter().flat_map(|(key, value)| ["-metadata".to_owned(), format!("{key}={value}")]).collect();
        args.extend(metadata.iter().map(String::as_str));
        args.push(&path_text);
        ffmpeg(&args);
        read(&path)
    };
    let unix = |filetime: i64| (filetime - 116_444_736_000_000_000) / 10_000_000;
    let mp3 = with_tags(&["-c:a", "libmp3lame", "-b:a", "128k", "-id3v2_version", "3"], "tags2.mp3");
    assert_eq!(mp3.beats_per_minute, 120, "mp3 bpm");
    assert_eq!(mp3.initial_key.as_deref(), Some("F#m"), "mp3 key");
    assert_eq!(mp3.mood.as_deref(), Some("Chill"), "mp3 mood");
    assert_eq!(mp3.period.as_deref(), Some("Baroque"), "mp3 period");
    assert_eq!(mp3.part_of_set.as_deref(), Some("1/2"), "mp3 part of set");
    assert_eq!(mp3.parental_rating.as_deref(), Some("PG"), "mp3 parental rating");
    assert_eq!(mp3.director.as_deref(), Some("The Director"), "mp3 director");
    assert_eq!(mp3.writer.as_deref(), Some("The Writer"), "mp3 writer");
    assert_eq!(mp3.producer.as_deref(), Some("The Producer"), "mp3 producer");
    assert_eq!(unix(mp3.date_encoded), 1_551_484_800, "mp3 encoded date");
    assert_eq!(unix(mp3.date_released), 1_588_723_200, "mp3 released date");
    // Vorbis comments carry the same keys.
    let ogg = with_tags(&["-c:a", "libvorbis"], "tags2.ogg");
    assert_eq!(ogg.beats_per_minute, 120, "ogg bpm");
    assert_eq!(ogg.initial_key.as_deref(), Some("F#m"), "ogg key");
    assert_eq!(ogg.mood.as_deref(), Some("Chill"), "ogg mood");
    assert_eq!(unix(ogg.date_released), 1_588_723_200, "ogg released date");
    // Matroska keeps them as SimpleTag names.
    let mka = with_tags(&["-c:a", "libvorbis"], "tags2.mka");
    assert_eq!(mka.beats_per_minute, 120, "mka bpm");
    assert_eq!(mka.initial_key.as_deref(), Some("F#m"), "mka key");
    assert_eq!(mka.mood.as_deref(), Some("Chill"), "mka mood");
    assert_eq!(mka.period.as_deref(), Some("Baroque"), "mka period");
    assert_eq!(mka.director.as_deref(), Some("The Director"), "mka director");
    assert_eq!(mka.writer.as_deref(), Some("The Writer"), "mka writer");
    assert_eq!(mka.producer.as_deref(), Some("The Producer"), "mka producer");
    assert_eq!(unix(mka.date_encoded), 1_551_484_800, "mka encoded date");
    fs::remove_dir_all(&dir).unwrap();
}

#[test]
fn image_files() {
    if !have_tools() {
        return;
    }
    let dir = common::scratch("props-images");
    for (file, codec) in [
        ("x.png", &["-frames:v", "1", "-c:v", "png"][..]),
        ("x.jpg", &["-frames:v", "1", "-c:v", "mjpeg"][..]),
        ("x.gif", &["-frames:v", "1", "-c:v", "gif"][..]),
        ("x.bmp", &["-frames:v", "1", "-c:v", "bmp"][..]),
        ("x.webp", &["-frames:v", "1", "-c:v", "libwebp"][..]),
    ] {
        let out = dir.join(file);
        let mut args = VIDEO.to_vec();
        args.extend_from_slice(codec);
        args.push(out.to_str().unwrap());
        ffmpeg(&args);
        let (got, want) = (read(&out), probe(&out));
        assert_eq!(
            (got.width, got.height),
            (num(&want.video, "width"), num(&want.video, "height")),
            "{file}"
        );
        assert_eq!((got.width, got.height), (320, 240), "{file}");
        assert!(got.bit_depth > 0 || file.ends_with("webp"), "{file}: bit depth {}", got.bit_depth);
    }
    // EXIF: put an APP1 segment with a maker, a model and a date after the start of a JPEG.
    let jpg = fs::read(dir.join("x.jpg")).unwrap();
    let exif = exif_segment();
    let mut with = jpg[..2].to_vec();
    with.extend_from_slice(&exif);
    with.extend_from_slice(&jpg[2..]);
    let path = dir.join("photo.jpg");
    fs::write(&path, &with).unwrap();
    let got = read(&path);
    assert_eq!(got.camera_maker.as_deref(), Some("ACME"));
    assert_eq!(got.camera_model.as_deref(), Some("Model One"));
    assert_eq!((got.width, got.height), (320, 240));
    // 2019-03-02 10:15:20 read as UTC.
    let unix = (got.date_taken - 116_444_736_000_000_000) / 10_000_000;
    assert_eq!(unix, 1_551_521_720);
    assert_eq!((got.iso_speed, got.f_stop, got.focal_length, got.exposure_us), (800, 180, 5000, 4000));
    assert_eq!(got.lens_model.as_deref(), Some("ACME 50mm f/1.8"));
    // 40 42' 46" N is 40.712777; 74 0' 21.6" W is -74.006; 10.5 m.
    assert!((got.latitude - 40_712_777).abs() <= 2, "latitude {}", got.latitude);
    assert!((got.longitude + 74_006_000).abs() <= 2, "longitude {}", got.longitude);
    assert_eq!(got.altitude, 1050);
    assert_eq!(got.orientation.as_deref(), Some("Rotate 90 clockwise"));
    // Real PNG and JPEG files with a density, and a TIFF with an image directory.
    let png = fs::read(dir.join("x.png")).unwrap();
    let mut with_phys = png[..33].to_vec();
    with_phys.extend_from_slice(&png_phys(11_811)); // 300 dots per inch, in pixels per metre
    with_phys.extend_from_slice(&png[33..]);
    let path = dir.join("dpi.png");
    fs::write(&path, &with_phys).unwrap();
    let got = read(&path);
    assert_eq!((got.width, got.height), (320, 240));
    assert_eq!((got.horizontal_resolution, got.vertical_resolution), (300, 300));

    let jpg = fs::read(dir.join("x.jpg")).unwrap();
    let mut with_jfif = jpg[..2].to_vec();
    with_jfif.extend_from_slice(&jfif_segment(300, 300));
    with_jfif.extend_from_slice(&jpg[2..]);
    let path = dir.join("dpi.jpg");
    fs::write(&path, &with_jfif).unwrap();
    let got = read(&path);
    assert_eq!((got.horizontal_resolution, got.vertical_resolution), (300, 300));

    let path = dir.join("scan.tif");
    fs::write(&path, tiff_with_resolution(320, 240, 300, 300)).unwrap();
    let got = read(&path);
    assert_eq!((got.width, got.height), (320, 240));
    assert_eq!((got.horizontal_resolution, got.vertical_resolution), (300, 300));

    // The rest of the photo facts: EXIF tags and the names the manual lists.
    let jpg = fs::read(dir.join("x.jpg")).unwrap();
    let meta = image_metadata_segment();
    let mut with_meta = jpg[..2].to_vec();
    with_meta.extend_from_slice(&meta);
    with_meta.extend_from_slice(&jpg[2..]);
    let path = dir.join("meta.jpg");
    fs::write(&path, &with_meta).unwrap();
    let got = read(&path);
    assert_eq!(got.focal_length_35mm, 77);
    assert_eq!(got.brightness, 8400);
    assert_eq!(got.exposure_bias, -1300);
    assert_eq!(got.max_aperture, 290);
    assert_eq!(got.subject_distance, 375);
    assert_eq!(got.contrast.as_deref(), Some("Hard"));
    assert_eq!(got.saturation.as_deref(), Some("Low saturation"));
    assert_eq!(got.exposure_program.as_deref(), Some("Aperture Priority"));
    assert_eq!(got.flash_mode.as_deref(), Some("Flash, compulsory"));
    assert_eq!(got.light_source.as_deref(), Some("Daylight"));
    assert_eq!(got.metering_mode.as_deref(), Some("Pattern"));
    assert_eq!(got.white_balance.as_deref(), Some("Manual"));
    assert_eq!(got.exif_version.as_deref(), Some("0230"));
    assert_eq!(got.software.as_deref(), Some("TestCam"));
    fs::remove_dir_all(&dir).unwrap();
}

/// An APP1 segment holding little-endian TIFF with Make, Model and an Exif IFD with DateTimeOriginal.
fn exif_segment() -> Vec<u8> {
    let maker = b"ACME\0";
    let model = b"Model One\0";
    let date = b"2019:03:02 10:15:20\0";
    // Layout: header (8) | IFD0: count(2) + 4 entries + next(4) | maker | model | Exif IFD | date and rationals | GPS IFD | GPS data
    let ifd0 = 8usize;
    let ifd0_len = 2 + 5 * 12 + 4;
    let maker_at = ifd0 + ifd0_len;
    let model_at = maker_at + maker.len();
    let exif_ifd = model_at + model.len();
    let exif_len = 2 + 6 * 12 + 4;
    let lens = b"ACME 50mm f/1.8\0";
    let date_at = exif_ifd + exif_len;
    let exposure_at = date_at + date.len();
    let fnumber_at = exposure_at + 8;
    let focal_at = fnumber_at + 8;
    let lens_at = focal_at + 8;
    let gps_ifd = lens_at + lens.len();
    let gps_len = 2 + 6 * 12 + 4;
    let lat_at = gps_ifd + gps_len;
    let lon_at = lat_at + 24;
    let alt_at = lon_at + 24;
    let mut t = Vec::new();
    t.extend_from_slice(b"II*\0");
    t.extend_from_slice(&(ifd0 as u32).to_le_bytes());
    t.extend_from_slice(&5u16.to_le_bytes());
    let entry = |tag: u16, ty: u16, count: u32, value: u32| {
        let mut e = Vec::new();
        e.extend_from_slice(&tag.to_le_bytes());
        e.extend_from_slice(&ty.to_le_bytes());
        e.extend_from_slice(&count.to_le_bytes());
        e.extend_from_slice(&value.to_le_bytes());
        e
    };
    t.extend(entry(0x010F, 2, maker.len() as u32, maker_at as u32));
    t.extend(entry(0x0110, 2, model.len() as u32, model_at as u32));
    t.extend(entry(0x8769, 4, 1, exif_ifd as u32));
    t.extend(entry(0x8825, 4, 1, gps_ifd as u32));
    t.extend(entry(0x0112, 3, 1, 6)); // Orientation: rotate 90 clockwise
    t.extend_from_slice(&0u32.to_le_bytes());
    t.extend_from_slice(maker);
    t.extend_from_slice(model);
    t.extend_from_slice(&6u16.to_le_bytes());
    t.extend(entry(0x829A, 5, 1, exposure_at as u32)); // ExposureTime 1/250
    t.extend(entry(0x829D, 5, 1, fnumber_at as u32)); // FNumber 18/10
    t.extend(entry(0x8827, 3, 1, 800)); // ISOSpeedRatings
    t.extend(entry(0x9003, 2, date.len() as u32, date_at as u32));
    t.extend(entry(0x920A, 5, 1, focal_at as u32)); // FocalLength 50/1
    t.extend(entry(0xA434, 2, lens.len() as u32, lens_at as u32));
    t.extend_from_slice(&0u32.to_le_bytes());
    t.extend_from_slice(date);
    for (num, den) in [(1u32, 250u32), (18, 10), (50, 1)] {
        t.extend_from_slice(&num.to_le_bytes());
        t.extend_from_slice(&den.to_le_bytes());
    }
    t.extend_from_slice(lens);
    // GPS: 40 deg 42 min 46 sec N, 74 deg 0 min 21.6 sec W (216/10), 10.5 m above sea level.
    t.extend_from_slice(&6u16.to_le_bytes());
    t.extend(entry(0x0001, 2, 2, u32::from(b'N')));
    t.extend(entry(0x0002, 5, 3, lat_at as u32));
    t.extend(entry(0x0003, 2, 2, u32::from(b'W')));
    t.extend(entry(0x0004, 5, 3, lon_at as u32));
    t.extend(entry(0x0005, 1, 1, 0));
    t.extend(entry(0x0006, 5, 1, alt_at as u32));
    t.extend_from_slice(&0u32.to_le_bytes());
    for (num, den) in [(40u32, 1u32), (42, 1), (46, 1), (74, 1), (0, 1), (216, 10), (21, 2)] {
        t.extend_from_slice(&num.to_le_bytes());
        t.extend_from_slice(&den.to_le_bytes());
    }
    let mut seg = vec![0xFF, 0xE1];
    seg.extend_from_slice(&((t.len() + 8) as u16).to_be_bytes());
    seg.extend_from_slice(b"Exif\0\0");
    seg.extend_from_slice(&t);
    seg
}

#[test]
fn damaged_and_hostile_files_give_nothing_or_something_sane() {
    // Truncations and bit flips of real files must neither panic nor hang.
    if !have_tools() {
        return;
    }
    let dir = common::scratch("props-damaged");
    let mp3 = make(&dir, "a.mp3", &SINE, &["-c:a", "libmp3lame", "-b:a", "128k", "-id3v2_version", "3"]);
    let mut av = VIDEO.to_vec();
    av.extend(SINE);
    let mp4 =
        make(&dir, "a.mp4", &av, &["-c:v", "libx264", "-pix_fmt", "yuv420p", "-c:a", "aac", "-shortest"]);
    let mkv = make(
        &dir,
        "a.mkv",
        &av,
        &["-c:v", "libx264", "-pix_fmt", "yuv420p", "-c:a", "libvorbis", "-shortest"],
    );
    let ogg = make(&dir, "a.ogg", &SINE, &["-c:a", "libvorbis"]);
    let flac = make(&dir, "a.flac", &SINE, &["-c:a", "flac"]);
    for path in [mp3, mp4, mkv, ogg, flac] {
        let good = fs::read(&path).unwrap();
        let ext = path.extension().unwrap().to_str().unwrap().to_owned();
        let mut seed = 0x2545F4914F6CDD1Du64;
        let mut rng = || {
            seed ^= seed << 13;
            seed ^= seed >> 7;
            seed ^= seed << 17;
            seed
        };
        for round in 0..300 {
            let mut bad = good.clone();
            match round % 3 {
                0 => bad.truncate((rng() as usize) % good.len()),
                1 => {
                    for _ in 0..8 {
                        let i = (rng() as usize) % bad.len().min(4096);
                        bad[i] = rng() as u8;
                    }
                }
                _ => {
                    // Corrupt the sizes near the start of the file, where the structure is.
                    for _ in 0..4 {
                        let i = (rng() as usize) % bad.len().min(256);
                        bad[i] = 0xFF;
                    }
                }
            }
            let len = bad.len() as u64;
            let _ = extract(&Mem(bad), len, ext.as_bytes());
        }
    }
    fs::remove_dir_all(&dir).unwrap();
}

/// CRC-32, as PNG chunks carry it.
fn crc32(bytes: &[u8]) -> u32 {
    let mut c = 0xFFFF_FFFFu32;
    for &b in bytes {
        c ^= u32::from(b);
        for _ in 0..8 {
            c = if c & 1 != 0 { 0xEDB8_8320 ^ (c >> 1) } else { c >> 1 };
        }
    }
    c ^ 0xFFFF_FFFF
}

/// An APP0 JFIF segment with the density in dots per inch.
fn jfif_segment(x: u16, y: u16) -> Vec<u8> {
    let mut seg = vec![0xFF, 0xE0, 0x00, 0x10];
    seg.extend_from_slice(b"JFIF\0");
    seg.extend_from_slice(&[1, 1, 1]); // version 1.1, unit: dots per inch
    seg.extend_from_slice(&x.to_be_bytes());
    seg.extend_from_slice(&y.to_be_bytes());
    seg.extend_from_slice(&[0, 0]); // no thumbnail
    seg
}

/// A pHYs chunk: the same density on both axes, in pixels per metre.
fn png_phys(ppm: u32) -> Vec<u8> {
    let mut data = b"pHYs".to_vec();
    data.extend_from_slice(&ppm.to_be_bytes());
    data.extend_from_slice(&ppm.to_be_bytes());
    data.push(1); // the unit is the metre
    let mut chunk = 9u32.to_be_bytes().to_vec();
    chunk.extend_from_slice(&data);
    chunk.extend_from_slice(&crc32(&data).to_be_bytes());
    chunk
}

/// A little-endian TIFF with one image directory holding the size and the resolution.
fn tiff_with_resolution(width: u32, height: u32, x: u32, y: u32) -> Vec<u8> {
    let entries = 5usize;
    let ifd = 8usize;
    let ifd_len = 2 + entries * 12 + 4;
    let x_at = (ifd + ifd_len) as u32;
    let y_at = x_at + 8;
    let mut t = Vec::new();
    t.extend_from_slice(b"II*\0");
    t.extend_from_slice(&(ifd as u32).to_le_bytes());
    t.extend_from_slice(&(entries as u16).to_le_bytes());
    let mut entry = |tag: u16, ty: u16, count: u32, value: u32| {
        t.extend_from_slice(&tag.to_le_bytes());
        t.extend_from_slice(&ty.to_le_bytes());
        t.extend_from_slice(&count.to_le_bytes());
        t.extend_from_slice(&value.to_le_bytes());
    };
    entry(256, 3, 1, width); // ImageWidth, SHORT
    entry(257, 3, 1, height); // ImageLength, SHORT
    entry(282, 5, 1, x_at); // XResolution, RATIONAL at the offset
    entry(283, 5, 1, y_at); // YResolution, RATIONAL at the offset
    entry(296, 3, 1, 2); // ResolutionUnit, inch
    t.extend_from_slice(&0u32.to_le_bytes()); // no next directory
    t.extend_from_slice(&x.to_le_bytes());
    t.extend_from_slice(&1u32.to_le_bytes());
    t.extend_from_slice(&y.to_le_bytes());
    t.extend_from_slice(&1u32.to_le_bytes());
    t.extend_from_slice(&[0u8; 16]); // some content after the metadata
    t
}

/// An APP1 segment with little-endian TIFF holding the photo facts the manual names.
fn image_metadata_segment() -> Vec<u8> {
    const ENTRIES: usize = 14;
    let ifd = 8usize;
    let ifd_len = 2 + ENTRIES * 12 + 4;
    let mut data = (ifd + ifd_len) as u32;
    let mut tiff = Vec::new();
    tiff.extend_from_slice(b"II*\0");
    tiff.extend_from_slice(&(ifd as u32).to_le_bytes());
    tiff.extend_from_slice(&(ENTRIES as u16).to_le_bytes());
    let mut entry = |tag: u16, ty: u16, count: u32, value: [u8; 4]| {
        tiff.extend_from_slice(&tag.to_le_bytes());
        tiff.extend_from_slice(&ty.to_le_bytes());
        tiff.extend_from_slice(&count.to_le_bytes());
        tiff.extend_from_slice(&value);
    };
    // Out-of-line data comes right after the directory: the software name, then the rationals.
    let software_at = data;
    data += 8;
    let brightness_at = data;
    data += 8;
    let bias_at = data;
    data += 8;
    let aperture_at = data;
    data += 8;
    let distance_at = data;

    entry(0x0131, 2, 8, software_at.to_le_bytes());
    entry(0x9000, 7, 4, *b"0230");
    entry(0x8822, 3, 1, [3, 0, 0, 0]); // Aperture Priority
    entry(0x9203, 10, 1, brightness_at.to_le_bytes());
    entry(0x9204, 10, 1, bias_at.to_le_bytes());
    entry(0x9205, 5, 1, aperture_at.to_le_bytes());
    entry(0x9206, 5, 1, distance_at.to_le_bytes());
    entry(0x9207, 3, 1, [5, 0, 0, 0]); // Pattern
    entry(0x9208, 3, 1, [1, 0, 0, 0]); // Daylight
    entry(0x9209, 3, 1, [9, 0, 0, 0]); // Flash, compulsory
    entry(0xA403, 3, 1, [1, 0, 0, 0]); // Manual white balance
    entry(0xA405, 3, 1, [77, 0, 0, 0]); // 35mm equivalent
    entry(0xA408, 3, 1, [2, 0, 0, 0]); // Hard contrast
    entry(0xA409, 3, 1, [1, 0, 0, 0]); // Low saturation
    tiff.extend_from_slice(&0u32.to_le_bytes()); // no next directory
    tiff.extend_from_slice(b"TestCam\0");
    tiff.extend_from_slice(&8400i32.to_le_bytes());
    tiff.extend_from_slice(&1000i32.to_le_bytes());
    tiff.extend_from_slice(&(-1300i32).to_le_bytes());
    tiff.extend_from_slice(&1000i32.to_le_bytes());
    tiff.extend_from_slice(&3074u32.to_le_bytes());
    tiff.extend_from_slice(&1000u32.to_le_bytes());
    tiff.extend_from_slice(&375u32.to_le_bytes());
    tiff.extend_from_slice(&100u32.to_le_bytes());

    let mut segment = vec![0xFF, 0xE1];
    segment.extend_from_slice(&((tiff.len() + 6 + 2) as u16).to_be_bytes());
    segment.extend_from_slice(b"Exif\0\0");
    segment.extend_from_slice(&tiff);
    segment
}
