//! Where characters outside ASCII sort when the platform does not say (`set_char_weights`, Windows): by the primary
//! weights of Unicode's default collation, one order for every language. `collation.txt` has the characters in that order
//! (made by `tools/collation_table.py`; Unicode License v3, `pinyin-LICENSE.txt`).
//!
//! The ASCII characters stay where Everything puts them (`sort::rank`): punctuation, numbers, letters. Other symbols go
//! between the punctuation and the numbers, other scripts after the Latin letters in Unicode's order (Greek, Cyrillic,
//! Hebrew, Arabic and on to Korean, Japanese and Chinese), Chinese characters by their code points.

use crate::sort::{CharWeights, rank};
use std::collections::HashMap;
use unicode_normalization::UnicodeNormalization;

static TABLE: &str = include_str!("collation.txt");

// The first byte of a weight says what kind it is. Those of one kind are equally long.
const PUNCTUATION: u8 = 0x01;
const SYMBOL: u8 = 0x02;
const DIGIT: u8 = 0x20;
const LETTER: u8 = 0x21;
const HAN: u8 = 0xe0;
const HAN_EXTENSION: u8 = 0xe1;
const UNKNOWN: u8 = 0xe2;
const CONTROL: u8 = 0xf0;

struct Table {
    /// The line of each character that has one, and 0 for the ignored ones.
    line: HashMap<char, u32>,
    /// The ASCII character that shares a line.
    ascii: HashMap<u32, u8>,
    several: HashMap<char, &'static str>,
    zero: u32,
}

impl Table {
    fn read() -> Self {
        let mut out = Table { line: HashMap::new(), ascii: HashMap::new(), several: HashMap::new(), zero: 0 };
        for (n, text) in TABLE.lines().filter(|l| !l.starts_with('#')).enumerate() {
            if let Some(entry) = text.strip_prefix('\t') {
                let mut chars = entry.chars();
                out.several.extend(chars.next().map(|c| (c, chars.as_str())));
                continue;
            }
            let mut rest = text.chars();
            while let Some(mut c) = rest.next() {
                if c == '\\' {
                    let code = rest.by_ref().take(4).fold(0, |v, d| v * 16 + d.to_digit(16).unwrap_or(0));
                    c = char::from_u32(code).unwrap_or('\0');
                }
                out.line.insert(c, n as u32);
                if c.is_ascii() && n > 0 {
                    // Of `a` and `A` either will do: they rank the same.
                    out.ascii.insert(n as u32, c as u8);
                }
            }
        }
        out.zero = out.line.get(&'0').copied().unwrap_or(0);
        out
    }

    fn put(&self, c: char, out: &mut Vec<u8>) {
        let code = c as u32;
        let two = |first: u8, n: u32| [first + (n >> 8) as u8, n as u8];
        let three = |first: u8| [first, (code >> 8) as u8, code as u8];
        let line = self.line.get(&c).copied();
        let ascii = if c.is_ascii() { Some(c as u8) } else { line.and_then(|l| self.ascii.get(&l).copied()) };
        match (ascii, line) {
            (Some(b), _) if b.is_ascii_digit() => out.extend([DIGIT, b]),
            (Some(b), _) if !b.is_ascii_alphabetic() => match rank(b) {
                None => {}
                Some(rank) if rank < 0x100 => out.extend([PUNCTUATION, rank as u8]),
                Some(_) => out.extend([CONTROL, b]),
            },
            (_, Some(0)) => {}
            (_, Some(line)) if line < self.zero => out.extend(two(SYMBOL, line)),
            (_, Some(line)) => out.extend(two(LETTER, line - self.zero)),
            (_, None) => match code {
                0x4e00..=0x9fff => out.extend(three(HAN)),
                0x3400..=0x4dbf => out.extend(three(HAN_EXTENSION)),
                _ => {
                    if let Some(parts) = self.several.get(&c) {
                        parts.chars().for_each(|part| self.put(part, out));
                    } else if std::iter::once(c).nfkd().eq([c]) {
                        out.extend(three(UNKNOWN));
                    } else {
                        // Fully decomposed: none of the parts comes here again.
                        std::iter::once(c).nfkd().for_each(|part| self.put(part, out));
                    }
                }
            },
        }
    }
}

pub(crate) fn unicode_weights() -> CharWeights {
    let table = Table::read();
    let weights = |text: &str| {
        let mut out = Vec::new();
        text.chars().for_each(|c| table.put(c, &mut out));
        Some(out)
    };
    // A digit of any script has the weight of the ASCII one.
    let digits = |text: &str| {
        Some(
            text.chars()
                .map(|c| match table.line.get(&c).and_then(|line| table.ascii.get(line)) {
                    Some(b) if b.is_ascii_digit() => char::from(*b),
                    _ => c,
                })
                .collect(),
        )
    };
    CharWeights::build(&weights, &digits)
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::fold::fold;
    use std::cmp::Ordering::{Equal, Less};

    /// The rule: ASCII as Everything has it, symbols before numbers, scripts in Unicode's order, letters with their
    /// alphabet, accents aside.
    #[test]
    fn names_outside_ascii_sort_by_unicodes_default_order() {
        let w = unicode_weights();
        let cmp = |a: &str, b: &str| w.compare(&fold(a.as_bytes()), &fold(b.as_bytes()));
        let order = [
            "_x",
            "+x",
            "\u{ab}x",
            "\u{2603}x",
            "\u{20ac}x",
            "2x",
            "\u{663}x",
            "10x",
            "\u{e6}on",
            "apple",
            "\u{c4}rger",
            "Berlin",
            "\u{181}x",
            "czar",
            "\u{10d}ze",
            "\u{e9}clair",
            "eden",
            "Z\u{fc}rich",
            "\u{3b1}",
            "\u{392}",
            "\u{3c9}",
            "\u{430}\u{43d}\u{43d}\u{430}",
            "\u{411}\u{43e}\u{440}\u{438}\u{441}",
            "\u{435}\u{43b}\u{44c}",
            "\u{451}\u{43c}",
            "\u{436}\u{443}\u{43a}",
            "\u{44f}",
            "\u{5d0}",
            "\u{5d1}",
            "\u{627}",
            "\u{628}",
            "\u{e01}",
            "\u{ac00}\u{b098}",
            "\u{ac04}",
            "\u{b098}",
            "\u{3042}",
            "\u{30a4}",
            "\u{3046}",
            "\u{4e00}",
            "\u{4e2d}",
            "\u{3400}",
            "\u{1f600}",
        ];
        for (i, a) in order.iter().enumerate() {
            for b in &order[i + 1..] {
                assert_eq!((cmp(a, b), cmp(b, a)), (Less, Less.reverse()), "{a} {b}");
            }
        }
        for (a, b) in [
            ("\u{e9}", "e"),
            ("\u{391}\u{301}", "\u{3b1}"),
            ("\u{ff21}\u{ff0d}", "a"),
            ("\u{3000}", " "),
            ("x\u{b2}", "x2"),
            ("\u{ad}a", "a"),
        ] {
            assert_eq!(cmp(a, b), Equal, "{a} {b}");
        }
    }

    /// Two ASCII names are compared without the table, so it has to agree, or a sort would have no order to find.
    #[test]
    fn the_table_agrees_with_the_order_of_ascii_names() {
        let w = unicode_weights();
        for a in 1..0x80u8 {
            for b in 1..0x80u8 {
                for (x, y) in
                    [([a, b'a'], [b, b'a']), ([b'a', a], [b'a', b]), ([a, b], [b, a]), ([b'1', a], [b'1', b])]
                {
                    assert_eq!(w.compare(&x, &y), crate::sort::collate_cmp(&x, &y), "{x:?} {y:?}");
                }
            }
        }
    }
}
