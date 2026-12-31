//! Folding for names: what makes `Ärger` match `arger` and `ärger`.
//!
//! Names are arbitrary bytes. Valid UTF-8 is folded letter by letter to lower case and, for the folding searches
//! use by default, stripped of accents (`é` is `e`, `ü` is `u`), which is how Everything searches unless told to
//! match diacritics. Anything that is not valid UTF-8 passes through unchanged (ASCII letters in it are still
//! folded). A letter whose lower case is more than one letter is left alone, and the final sigma is treated as the
//! ordinary one, which is what simple case folding does.
//!
//! Without diacritics, letters are also folded as Everything folds them (measured against Everything 1.5a): a
//! letter's compatibility form (`ﬁ` is `fi`, `ǆ` is `dž`, `ª` is `a`, a fullwidth `Ａ` is `A`) and any character
//! whose compatibility form is one character (`①` is `1`, a no-break space is a space, `µ` is `μ`), but not symbols
//! that stand for several (`…`, `™`, `½`, `Ⅳ` stay); and the letters in `letter()`, which have no decomposition.

use unicode_normalization::{
    UnicodeNormalization,
    char::{decompose_compatible, is_combining_mark},
};

/// What Everything folds a letter without a decomposition to, when diacritics do not count.
fn letter(c: char) -> Option<&'static str> {
    Some(match c {
        'ß' | 'ẞ' => "ss",
        'æ' | 'Æ' => "ae",
        'œ' | 'Œ' => "oe",
        'ø' | 'Ø' => "o",
        'ł' | 'Ł' | 'ŀ' | 'Ŀ' => "l",
        'đ' | 'Đ' | 'ð' | 'Ð' => "d",
        'þ' | 'Þ' => "th",
        'ħ' | 'Ħ' => "h",
        'ı' | 'ɨ' => "i",
        'ŋ' | 'Ŋ' | 'ŉ' => "n",
        'ŧ' | 'Ŧ' => "t",
        'ƀ' => "b",
        // The apostrophe letter is not there at all; the quotation marks used as apostrophes are one.
        'ʼ' => "",
        '\u{2018}' | '\u{2019}' | '\u{201a}' | '\u{201b}' => "'",
        _ => return None,
    })
}

/// `c` as Everything compares it when diacritics do not count, before case and marks are folded.
fn unaccent(c: char, out: &mut String) {
    if let Some(s) = letter(c) {
        // `Æ` is `AE` where case counts; elsewhere it is folded after this.
        if c.is_uppercase() {
            out.push_str(&s.to_ascii_uppercase())
        } else {
            out.push_str(s)
        }
        return;
    }
    let mut parts = ['\0'; 4];
    let mut n = 0;
    decompose_compatible(c, |d| {
        if !is_combining_mark(d) {
            if n < parts.len() {
                parts[n] = d;
            }
            n += 1;
        }
    });
    if n == 1 || (n > 1 && n <= parts.len() && c.is_alphabetic() && !c.is_numeric()) {
        out.extend(&parts[..n]);
    } else {
        out.push(c);
    }
}

/// One letter to lower case, by simple case folding.
fn lower_char(c: char) -> char {
    let mut lower = c.to_lowercase();
    match (lower.next(), lower.next()) {
        (Some('ς'), None) | (None, _) => 'σ',
        (Some(l), None) => l,
        _ => c,
    }
}

fn fold_str(s: &str, accents: bool, out: &mut Vec<u8>) {
    let mut buf = [0u8; 4];
    let mut put = |c: char| {
        // A name never contains NUL and folding never produces one.
        out.extend_from_slice(lower_char(c).encode_utf8(&mut buf).as_bytes());
    };
    if accents {
        s.chars().for_each(&mut put);
    } else {
        // Decomposed, the accents are separate marks that can be dropped; composed again, what is left (Hangul
        // and the like) is as it was written.
        let mut plain = String::with_capacity(s.len());
        s.chars().for_each(|c| unaccent(c, &mut plain));
        plain.nfd().filter(|&c| !is_combining_mark(c)).nfc().for_each(&mut put);
    }
}

fn fold_with(name: &[u8], accents: bool, out: &mut Vec<u8>) {
    if name.is_ascii() {
        out.extend(name.iter().map(u8::to_ascii_lowercase));
        return;
    }
    let mut rest = name;
    while !rest.is_empty() {
        match std::str::from_utf8(rest) {
            Ok(s) => return fold_str(s, accents, out),
            Err(e) => {
                let (good, bad) = rest.split_at(e.valid_up_to());
                fold_str(std::str::from_utf8(good).unwrap_or_default(), accents, out);
                let skip = e.error_len().unwrap_or(bad.len()).min(bad.len());
                out.extend(bad[..skip].iter().map(u8::to_ascii_lowercase));
                rest = &bad[skip..];
            }
        }
    }
}

/// Appends the folded form of `name` to `out`: lower case, without accents.
pub(crate) fn fold_into(name: &[u8], out: &mut Vec<u8>) {
    fold_with(name, false, out);
}

pub(crate) fn fold(name: &[u8]) -> Vec<u8> {
    let mut out = Vec::with_capacity(name.len());
    fold_into(name, &mut out);
    out
}

/// Lower case with the accents kept: for a search that matches diacritics but not case.
pub(crate) fn fold_lower_into(name: &[u8], out: &mut Vec<u8>) {
    fold_with(name, true, out);
}

pub(crate) fn fold_lower(name: &[u8]) -> Vec<u8> {
    let mut out = Vec::with_capacity(name.len());
    fold_lower_into(name, &mut out);
    out
}

/// The case kept and the accents dropped: for a search that matches case but not diacritics.
pub(crate) fn unaccent_into(name: &[u8], out: &mut Vec<u8>) {
    let mut rest = name;
    while !rest.is_empty() {
        let (good, bad) = match std::str::from_utf8(rest) {
            Ok(s) => (s, &rest[rest.len()..]),
            Err(e) => {
                let (good, bad) = rest.split_at(e.valid_up_to());
                (std::str::from_utf8(good).unwrap_or_default(), bad)
            }
        };
        if good.is_ascii() {
            out.extend_from_slice(good.as_bytes());
        } else {
            let mut plain = String::with_capacity(good.len());
            good.chars().for_each(|c| unaccent(c, &mut plain));
            out.extend(plain.nfd().filter(|&c| !is_combining_mark(c)).nfc().collect::<String>().bytes());
        }
        let skip = std::str::from_utf8(bad)
            .map_or_else(|e| e.error_len().unwrap_or(bad.len()), |_| 0)
            .min(bad.len());
        out.extend_from_slice(&bad[..skip]);
        rest = &bad[skip..];
    }
}

pub(crate) fn unaccented(name: &[u8]) -> Vec<u8> {
    let mut out = Vec::with_capacity(name.len());
    unaccent_into(name, &mut out);
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn folds_letters_and_keeps_bytes() {
        assert_eq!(fold(b"ReadMe.TXT"), b"readme.txt");
        // Case is folded and accents are dropped; the lower-only form keeps them.
        assert_eq!(fold("Ärger ÉCOLE Ωmega Straße".as_bytes()), "arger ecole ωmega strasse".as_bytes());
        assert_eq!(fold_lower("Ärger ÉCOLE Ωmega Straße".as_bytes()), "ärger école ωmega straße".as_bytes());
        assert_eq!(fold("café résumé NAÏVE".as_bytes()), "cafe resume naive".as_bytes());
        assert_eq!(fold("ΟΔΥΣΣΕΥΣ".as_bytes()), "οδυσσευσ".as_bytes()); // final sigma folds to the plain one
        assert_eq!(fold("Ⱥ".as_bytes()), "ⱥ".as_bytes()); // the folded form is longer in bytes
        assert_eq!(fold("İ".as_bytes()), "i".as_bytes()); // an I with a dot above, without the dot
        assert_eq!(fold("日本語 ABC".as_bytes()), "日本語 abc".as_bytes());
        assert_eq!(fold("한국어".as_bytes()), "한국어".as_bytes()); // Hangul comes back as it was
        // Letters without a decomposition fold as Everything folds them, and so do compatibility forms.
        assert_eq!(
            fold("Øre Łódź Straße Encyclopædia".as_bytes()),
            "ore lodz strasse encyclopaedia".as_bytes()
        );
        assert_eq!(
            fold("ﬁle Ａ ª ① \u{a0} µ donʼt it\u{2019}s".as_bytes()),
            "file a a 1   μ dont it's".as_bytes()
        );
        // Symbols that stand for several characters stay.
        assert_eq!(fold("… ™ ½ Ⅳ".as_bytes()), "… ™ ½ ⅳ".as_bytes());
        // With diacritics they all stay.
        assert_eq!(fold_lower("Øre Straße ﬁ".as_bytes()), "øre straße ﬁ".as_bytes());
        // Invalid UTF-8 survives, with ASCII letters folded around it.
        assert_eq!(fold(b"AB\xFF\xFEC\xC3"), b"ab\xFF\xFEc\xC3");
        assert_eq!(fold(b""), b"");
    }
}
