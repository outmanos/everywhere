//! Name order on Windows against Everything 1.5a: the order it gave the names in `name_order_everything.txt`
//! (sorted by name, exported 2026-12-09), which Windows' own sort weights reproduce (#39).
#![cfg(windows)]

use everywhere_core::{FLAG_DIR, IndexBuilder, NO_PARENT, SortKey};

#[test]
fn non_ascii_names_sort_as_in_everything() {
    let started = std::time::Instant::now();
    everywhere_core::set_char_weights(&everywhere_sys::sort_weights, &everywhere_sys::fold_digits);
    let built = started.elapsed();
    let expected: Vec<String> = include_str!("name_order_everything.txt")
        .lines()
        .filter(|l| !l.is_empty())
        .map(str::to_owned)
        .collect();
    let mut b = IndexBuilder::new();
    let root = b.push(b"C:", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    // Added in reverse so that entry order cannot be what puts them right.
    for name in expected.iter().rev() {
        b.push(format!("{name}.txt").as_bytes(), root, 0, 0, 0).unwrap();
    }
    let idx = b.build();
    let mut ids: Vec<u32> = (1..idx.len() as u32).collect();
    idx.sort_hits(&mut ids, SortKey::Name, false);
    let got: Vec<String> = ids
        .iter()
        .map(|&id| String::from_utf8_lossy(idx.name(id)).trim_end_matches(".txt").to_owned())
        .collect();
    // Known differences: Everything reads `Ⅻ` as the number 12 and puts `«` between `+` and `=`; Windows' weights
    // do neither.
    let known = ["\u{216b}", "a\u{ab}b"];
    let strip = |v: &[String]| v.iter().filter(|n| !known.contains(&n.as_str())).cloned().collect::<Vec<_>>();
    assert_eq!(strip(&got), strip(&expected));
    assert!(built.as_millis() < 2000, "building the weights took {built:?}");
}
