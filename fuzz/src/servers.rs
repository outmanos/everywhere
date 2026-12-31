//! What the targets `http` and `etp` have in common: a small index with names that would be markup or line ends if a server
//! did not take care, and a session that answers searches of it.
use std::sync::OnceLock;

use everywhere_core::proto::{DESCENDING, MATCH_CASE, MATCH_PATH, REGEX, Request, Response, Row, WHOLE_WORD};
use everywhere_core::{FLAG_DIR, Index, IndexBuilder, NO_PARENT, QueryOptions, SortKey};

/// In a name and in searches: no reply may hold it as it is.
pub const MARK: &str = "<evil>";

fn index() -> &'static Index {
    static INDEX: OnceLock<Index> = OnceLock::new();
    INDEX.get_or_init(|| {
        let mut b = IndexBuilder::new();
        let root = b.push(b"/nowhere", NO_PARENT, 0, 1, FLAG_DIR).unwrap();
        for name in ["a.txt", "<evil>\"&'.txt", "line\r\nend 200 OK.txt", "R\u{e9}sum\u{e9}.pdf", "\u{1F600}"] {
            b.push(name.as_bytes(), root, 1000, 133_000_000_000_000_000, 0).unwrap();
        }
        b.push(&[0xff, b'.', 0xfe], root, u64::MAX, i64::MIN, 0).unwrap();
        b.push(b"folder", root, 0, i64::MAX, FLAG_DIR).unwrap();
        b.build()
    })
}

/// The service's answer to one request of a server.
pub fn answer(request: Request) -> Response {
    let (request, _) = match request.with_sort_terms() {
        Ok(found) => found,
        Err(why) => return Response::Error(why),
    };
    let Request::Search { query, flags, sort, offset, limit, .. } = request else { return Response::Done };
    let opts = QueryOptions {
        match_case: flags & MATCH_CASE != 0,
        match_path: flags & MATCH_PATH != 0,
        whole_word: flags & WHOLE_WORD != 0,
        regex: flags & REGEX != 0,
        now_unix: 1_790_000_000,
        ..QueryOptions::default()
    };
    let index = index();
    let mut hits = match index.query(&query, &opts) {
        Ok(hits) => hits,
        Err(why) => return Response::Error(why.to_string()),
    };
    if let Some(key) = SortKey::from_code(sort) {
        index.sort_hits(&mut hits, key, flags & DESCENDING != 0);
    }
    let rows = hits.iter().skip(offset as usize).take(limit as usize).map(|&id| Row {
        path: index.path_bytes(id),
        size: index.size(id),
        mtime: index.mtime(id),
        created: i64::MAX,
        accessed: -1,
        changed: 0,
        recent: 0,
        attrs: u32::MAX,
        props: None,
        flags: if index.is_dir(id) { FLAG_DIR } else { 0 },
    });
    Response::Results { total: hits.len() as u64, version: 1, selection: Vec::new(), rows: rows.collect() }
}
