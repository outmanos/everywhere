//! Not a test but a measurement (#145): what many property records take, and how fast searches and sorts read them.
//! `cargo test --release -p everywhere-core --test props_speed -- --ignored --nocapture`

use everywhere_core::props::{PropSource, PropStore, Props};
use everywhere_core::{FLAG_DIR, IndexBuilder, NO_PARENT, QueryOptions, SortKey};
use std::time::Instant;

fn resident() -> f64 {
    let status = std::fs::read_to_string("/proc/self/status").unwrap_or_default();
    let line = status.lines().find_map(|l| l.strip_prefix("RssAnon:"));
    line.and_then(|l| l.trim().split(' ').next()?.parse::<f64>().ok()).unwrap_or(0.0) / 1024.0
}

/// The best of five, in milliseconds.
fn best(mut work: impl FnMut()) -> f64 {
    let mut times: Vec<f64> = (0..5)
        .map(|_| {
            let at = Instant::now();
            work();
            at.elapsed().as_secs_f64() * 1000.0
        })
        .collect();
    times.sort_by(f64::total_cmp);
    times[0]
}

#[test]
#[ignore = "a measurement"]
fn what_half_a_million_records_take() {
    const FILES: u32 = 500_000;
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    let mut folder = root;
    for i in 0..FILES {
        if i % 100 == 0 {
            folder = b.push(format!("album {i:06}").as_bytes(), root, 0, 0, FLAG_DIR).unwrap();
        }
        let name = if i % 2 == 0 { format!("IMG_{i:06}.jpg") } else { format!("{i:06} song.mp3") };
        b.push(name.as_bytes(), folder, 4_000_000, i64::from(i), 0).unwrap();
    }
    let index = b.build();
    let before = resident();
    let mut store = PropStore::new();
    for id in 0..index.len() as u32 {
        if index.is_dir(id) {
            continue;
        }
        let mixed = id.wrapping_mul(2_654_435_761);
        let props = if index.name(id).ends_with(b"jpg") {
            Props {
                camera_maker: Some("Canon".into()),
                camera_model: Some(format!("Canon EOS {}D", mixed % 90).into()),
                lens_model: Some("EF24-105mm f/4L IS USM".into()),
                orientation: Some("Normal".into()),
                software: Some("Digital Photo Professional".into()),
                exposure_program: Some("Aperture Priority".into()),
                metering_mode: Some("Pattern".into()),
                width: 6000 - mixed % 4000,
                height: 4000,
                bit_depth: 24,
                date_taken: 131_000_000_000_000_000 + i64::from(mixed) * 10_000_000,
                iso_speed: 100 << (mixed % 7),
                f_stop: 400,
                focal_length: 5000,
                exposure_us: 8000,
                ..Props::default()
            }
        } else {
            Props {
                title: Some(format!("Song {mixed:08x}").into()),
                artist: Some(format!("Artist {}", mixed % 2000).into()),
                album: Some(format!("Album {}", mixed % 9000).into()),
                genre: Some("Electronic".into()),
                audio_format: Some("MP3".into()),
                track: mixed % 20 + 1,
                year: 1960 + mixed % 60,
                length_ms: 180_000 + u64::from(mixed % 200_000),
                audio_bitrate: 320,
                sample_rate: 44_100,
                channels: 2,
                ..Props::default()
            }
        };
        store.insert(&index, id, Props { size: index.size(id), mtime: index.content_date(id), ..props });
    }
    println!(
        "{} records: {:.0} MB by its own count, {:.0} MB resident",
        store.len(),
        store.heap_bytes() as f64 / 1e6,
        resident() - before
    );
    for query in [
        "title:song",
        "artist:\"artist 12\"",
        "iso-speed:>=800",
        "width:>3000",
        "camera-model:89d",
        "director:x",
    ] {
        let mut found = 0;
        let time = best(|| {
            let hits = index.query_full(query, &QueryOptions::default(), Some(&store), None);
            found = hits.map_or_else(|e| panic!("{}", e.0), |hits| hits.len());
        });
        println!("{query}: {found} in {time:.1} ms");
    }
    let order = index.name_order();
    for key in [SortKey::Title, SortKey::Artist, SortKey::Width, SortKey::DateTaken] {
        let time = best(|| {
            let mut ids: Vec<u32> = (0..index.len() as u32).collect();
            assert!(order.sort_by_property(&index, &mut ids, key, false, &|id| store.get(id)));
        });
        println!("sort by {key:?}: {time:.0} ms");
    }
    let file = std::env::temp_dir().join(format!("everywhere-props-speed-{}", std::process::id()));
    println!("saved in {:.0} ms", best(|| store.save(&file).unwrap()));
    println!("loaded in {:.0} ms", best(|| drop(PropStore::load(&file).unwrap())));
    std::fs::remove_file(&file).unwrap();
}
