#![no_main]
//! A search text, its `sort:` taken out, read and run over a small index, and what is said of a search that was not understood. Any account may
//! send one to the service. The first byte is the matching options.
use std::sync::{Arc, OnceLock, atomic::AtomicBool};

use everywhere_core::proto::Request;
use everywhere_core::{FLAG_DIR, Index, IndexBuilder, NO_PARENT, QueryOptions, query};
use libfuzzer_sys::fuzz_target;

/// Names that are not on any disk, so nothing is read when a search asks for contents or properties.
fn index() -> &'static Index {
    static INDEX: OnceLock<Index> = OnceLock::new();
    INDEX.get_or_init(|| {
        let mut b = IndexBuilder::new();
        let root = b.push(b"/nowhere", NO_PARENT, 0, 1, FLAG_DIR).unwrap();
        for d in 0..4u8 {
            let folder = b.push(&[b'd', b'0' + d], root, 0, 130_000_000_000_000_000, FLAG_DIR).unwrap();
            for (i, name) in ["Report 2020.docx", "report.pdf", "Résumé.txt", "日本語.txt", ".x", "a.tar.gz", "\u{1F600}"]
                .iter()
                .enumerate()
            {
                b.push(name.as_bytes(), folder, 1 << (i * 5), 133_000_000_000_000_000 + i as i64, 0).unwrap();
            }
            b.push(&[0xff, b'.', 0xfe], folder, 3, 0, 0).unwrap();
        }
        b.build()
    })
}

fuzz_target!(|data: &[u8]| {
    let Some((&bits, text)) = data.split_first() else { return };
    let Ok(text) = std::str::from_utf8(text) else { return };
    let opts = QueryOptions {
        match_case: bits & 1 != 0,
        match_path: bits & 2 != 0,
        whole_word: bits & 4 != 0,
        regex: bits & 8 != 0,
        diacritics: bits & 16 != 0,
        and_over_or: bits & 32 != 0,
        operator_words: bits & 64 != 0,
        day_first: bits & 128 != 0,
        now_unix: 1_790_000_000,
        stop: Some(Arc::new(AtomicBool::new(false))),
        ..QueryOptions::default()
    };
    let _ = index().query(text, &opts);
    let _ = query::hint(text);
    let request = Request::Search {
        query: text.into(),
        flags: bits,
        sort: 0,
        utc_offset: 0,
        offset: 0,
        limit: 1,
        match_options: 0,
    };
    let _ = request.with_sort_terms();
});
