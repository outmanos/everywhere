//! `pinyin:`: Chinese characters matched by their Pinyin, as Everything does. The readings come from Unicode's Unihan
//! database (`pinyin.txt`, made by `tools/pinyin_table.py`; Unicode License v3, `pinyin-LICENSE.txt`).
//!
//! Measured against Everything 1.5a: the search is looked for anywhere in the name; each Chinese character in the name
//! is matched by one of its readings (`pinyin:`, `pinyin-quan:`) or by the first letter of one (`pinyin-jian:`), and
//! every other character by itself. A match starts at the start of a character's reading and may end inside the last
//! one (`nih` finds 你好, `ihao` does not). Tones are not written, and ü is written u (`lu` finds 绿).

use std::collections::HashMap;
use std::sync::OnceLock;

static TABLE: &str = include_str!("pinyin.txt");

/// Each character's readings, read from the table on first use.
fn readings() -> &'static HashMap<char, Vec<&'static str>> {
    static MAP: OnceLock<HashMap<char, Vec<&'static str>>> = OnceLock::new();
    MAP.get_or_init(|| {
        let mut map: HashMap<char, Vec<&'static str>> = HashMap::with_capacity(48_000);
        for line in TABLE.lines().filter(|l| !l.starts_with('#')) {
            let Some((syllable, chars)) = line.split_once('\t') else { continue };
            for c in chars.chars() {
                map.entry(c).or_default().push(syllable);
            }
        }
        map
    })
}

/// The readings of `c`, without tones; empty for a character that has none.
pub fn readings_of(c: char) -> &'static [&'static str] {
    readings().get(&c).map_or(&[], Vec::as_slice)
}

/// The ways to spell `needle` with its Chinese characters written as Pinyin (initials with `initials`), as Everything
/// reads `pinyin:你hao` as `nihao`. At most 64; a character with more readings than fit keeps its first.
pub fn spellings(needle: &[u8], initials: bool) -> Vec<Vec<u8>> {
    let Ok(text) = std::str::from_utf8(needle) else { return vec![needle.to_vec()] };
    let mut out = vec![String::new()];
    for c in text.chars() {
        let mut ways: Vec<String> = readings_of(c)
            .iter()
            .map(|r| if initials { r[..1].to_owned() } else { (*r).to_owned() })
            .collect();
        ways.dedup();
        if ways.is_empty() {
            out.iter_mut().for_each(|s| s.push(c));
            continue;
        }
        if out.len() * ways.len() > 64 {
            ways.truncate(1);
        }
        out = out.iter().flat_map(|s| ways.iter().map(move |w| format!("{s}{w}"))).collect();
    }
    out.into_iter().map(String::into_bytes).collect()
}

/// Whether `hay` (a name, folded to lower case) contains `needle` (folded too), its Chinese characters read as Pinyin:
/// whole readings, or with `initials` (`pinyin-jian:`) only their first letters.
pub fn matches(hay: &[u8], needle: &[u8], initials: bool) -> bool {
    if needle.is_empty() {
        return true;
    }
    if hay.is_ascii() {
        return hay.windows(needle.len()).any(|w| w == needle);
    }
    let (Ok(hay), Ok(needle)) = (std::str::from_utf8(hay), std::str::from_utf8(needle)) else { return false };
    let wanted: Vec<char> = needle.chars().collect();
    let m = wanted.len();
    // The positions in the search reached after each character of the name, as a set; a new match may start anywhere.
    let mut now = vec![false; m + 1];
    let mut next = vec![false; m + 1];
    for c in hay.chars() {
        now[0] = true;
        next.iter_mut().for_each(|x| *x = false);
        let readings = readings_of(c);
        for j in 0..m {
            if !now[j] {
                continue;
            }
            if wanted[j] == c {
                next[j + 1] = true;
            }
            for reading in readings {
                if initials {
                    if reading.starts_with(wanted[j]) {
                        next[j + 1] = true;
                    }
                    continue;
                }
                // The rest of the search holds the whole reading, or ends inside it.
                let mut k = j;
                let mut whole = true;
                for r in reading.chars() {
                    if k == m {
                        return true;
                    }
                    if wanted[k] != r {
                        whole = false;
                        break;
                    }
                    k += 1;
                }
                if whole {
                    next[k] = true;
                }
            }
        }
        if next[m] {
            return true;
        }
        std::mem::swap(&mut now, &mut next);
    }
    false
}

#[cfg(test)]
mod tests {
    use super::*;

    fn quan(hay: &str, needle: &str) -> bool {
        matches(hay.as_bytes(), needle.as_bytes(), false)
    }

    fn jian(hay: &str, needle: &str) -> bool {
        matches(hay.as_bytes(), needle.as_bytes(), true)
    }

    #[test]
    fn the_table_has_the_readings() {
        assert_eq!(readings_of('你'), ["ni"]);
        assert!(readings_of('行').contains(&"xing") && readings_of('行').contains(&"hang"));
        assert!(readings_of('女').contains(&"nu"));
        assert!(readings_of('a').is_empty());
        assert!(readings().len() > 40_000);
    }

    // The cases measured against Everything 1.5a.
    #[test]
    fn full_readings_as_everything_matches_them() {
        for (hay, needle) in [
            ("你好.txt", "nihao"),
            ("你好世界", "ni"),
            ("你好.txt", "nih"),
            ("你们好.txt", "hao"),
            ("中文文件.txt", "zhongwen"),
            ("女人.txt", "nu"),
            ("行动.txt", "hang"),
            ("行动.txt", "xing"),
            ("hello你好.txt", "hellonihao"),
            ("你好.txt", "你hao"),
            ("你好.txt", "nihao.txt"),
            ("你好世界", "nihaoshijie"),
            ("你好世界", "nihaosh"),
            ("绿色.txt", "lu"),
            ("abc中.txt", "abczhong"),
            ("银行.txt", "yinhang"),
            ("银行.txt", "yinxing"),
            ("nihao.txt", "ihao"),
        ] {
            assert!(quan(hay, needle), "{needle} in {hay}");
        }
        for (hay, needle) in [
            ("你好.txt", "ihao"),
            ("你好.txt", "nh"),
            ("女人.txt", "nv"),
            ("绿色.txt", "lv"),
            ("你好.txt", "nihaotxt"),
            ("你好.txt", "ni*"),
            ("你好.txt", "ni hao"),
        ] {
            assert!(!quan(hay, needle), "{needle} not in {hay}");
        }
    }

    #[test]
    fn chinese_characters_in_the_search_are_read_as_pinyin() {
        assert_eq!(spellings("你hao".as_bytes(), false), [b"nihao".to_vec()]);
        assert_eq!(spellings("你h".as_bytes(), true), [b"nh".to_vec()]);
        assert_eq!(spellings("行".as_bytes(), false).len(), 3);
        assert_eq!(spellings(b"abc", false), [b"abc".to_vec()]);
    }

    #[test]
    fn initials_as_everything_matches_them() {
        assert!(jian("你好.txt", "nh"));
        assert!(jian("女人.txt", "n"));
        assert!(jian("中文文件.txt", "zwwj"));
        assert!(jian("你好世界", "nhsj"));
        assert!(jian("abc中.txt", "abcz"));
        assert!(jian("nihao.txt", "nihao"), "other characters are themselves");
        assert!(!jian("你好.txt", "nihao"));
        assert!(!jian("中文.txt", "zhw"));
    }
}
