//! Windows' own sort weights, which Everything sorts names by: the primary weights of a text (letters without case,
//! accents, kana type or width) and its digits folded to ASCII.

use std::ptr;

#[link(name = "kernel32")]
unsafe extern "system" {
    fn LCMapStringEx(
        locale: *const u16,
        flags: u32,
        source: *const u16,
        source_len: i32,
        out: *mut u16,
        out_len: i32,
        version: *const u8,
        reserved: *const u8,
        handle: isize,
    ) -> i32;
    fn FoldStringW(flags: u32, source: *const u16, source_len: i32, out: *mut u16, out_len: i32) -> i32;
}

const LCMAP_SORTKEY: u32 = 0x400;
const NORM_IGNORECASE: u32 = 0x1;
const NORM_IGNORENONSPACE: u32 = 0x2;
const NORM_IGNOREKANATYPE: u32 = 0x1_0000;
const NORM_IGNOREWIDTH: u32 = 0x2_0000;
const MAP_FOLDDIGITS: u32 = 0x80;

/// The primary part of the invariant locale's sort key for `text`: the bytes before the first separator (1).
/// Empty for text Windows ignores when sorting, such as `-` and `'`.
pub fn sort_weights(text: &str) -> Option<Vec<u8>> {
    let wide: Vec<u16> = text.encode_utf16().collect();
    let mut out = vec![0u16; 64 + wide.len() * 16];
    let flags =
        LCMAP_SORTKEY | NORM_IGNORECASE | NORM_IGNORENONSPACE | NORM_IGNOREKANATYPE | NORM_IGNOREWIDTH;
    // An empty locale name is the invariant locale. With LCMAP_SORTKEY the output is bytes and its length is
    // counted in bytes.
    // SAFETY: the source is valid for its length; the output buffer is valid for the byte length given.
    let n = unsafe {
        LCMapStringEx(
            [0u16].as_ptr(),
            flags,
            wide.as_ptr(),
            wide.len() as i32,
            out.as_mut_ptr(),
            (out.len() * 2) as i32,
            ptr::null(),
            ptr::null(),
            0,
        )
    };
    if n <= 0 {
        return None;
    }
    let bytes: Vec<u8> = out.iter().flat_map(|w| w.to_le_bytes()).take(n as usize).collect();
    Some(bytes.iter().take_while(|&&b| b != 1).copied().collect())
}

/// `text` with every digit Windows knows (Arabic-Indic, superscript and so on) made an ASCII digit.
pub fn fold_digits(text: &str) -> Option<String> {
    let wide: Vec<u16> = text.encode_utf16().collect();
    let mut out = vec![0u16; wide.len() * 4 + 8];
    // SAFETY: the source is valid for its length; the output buffer is valid for the length given in characters.
    let n = unsafe {
        FoldStringW(MAP_FOLDDIGITS, wide.as_ptr(), wide.len() as i32, out.as_mut_ptr(), out.len() as i32)
    };
    (n > 0).then(|| String::from_utf16_lossy(&out[..n as usize]))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn weights_ignore_case_accents_and_hyphens() {
        let a = sort_weights("a").unwrap();
        assert!(!a.is_empty());
        assert_eq!(sort_weights("A").unwrap(), a);
        assert_eq!(sort_weights("\u{e4}").unwrap(), a);
        assert_eq!(sort_weights("-").unwrap(), Vec::<u8>::new());
        assert!(sort_weights("b").unwrap() > a);
        assert_eq!(fold_digits("x\u{663}").as_deref(), Some("x3"));
        assert_eq!(fold_digits("\u{b2}").as_deref(), Some("2"));
    }
}
