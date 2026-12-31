//! What to say about a search that found nothing because a part of it is not what it looks like. The results stay as
//! Everything has them: a name it does not know with a `:` after it is plain text.

use super::{MODIFIERS, Parser, QueryOptions, extra, is_function};

/// Why a search may have found nothing.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
#[repr(u8)]
pub enum HintKind {
    /// `name` is no function and was looked for as text; `instead` is one with nearly that name, or empty.
    Unknown = 0,
    /// `name` (`content:regex:`) has a modifier after its function; `instead` has them the right way round.
    Order = 1,
    /// `name` does less than it seems to; `instead` does the rest.
    Other = 2,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Hint {
    pub kind: HintKind,
    /// As typed, without the last colon.
    pub name: String,
    pub instead: String,
}

impl std::fmt::Display for Hint {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        let Hint { kind, name, instead } = self;
        match kind {
            HintKind::Unknown => {
                write!(f, "there is no function `{name}:`, so it was searched for as text.")?
            }
            HintKind::Order => write!(f, "`{name}:` looks for the second word as text.")?,
            HintKind::Other => write!(f, "`{name}:` does not read text files.")?,
        }
        if instead.is_empty() { Ok(()) } else { write!(f, " Did you mean `{instead}:`?") }
    }
}

fn plain(name: &str) -> String {
    let plain = name.to_ascii_lowercase().replace('-', "");
    extra::alias(&plain).map_or(plain, str::to_owned)
}

fn known(name: &str) -> bool {
    let plain = plain(name);
    MODIFIERS.contains(&&*plain) || is_function(&plain)
}

/// A function or modifier one slip away from `name`: two letters the wrong way round, one too many, one missing, or a
/// wrong one.
fn nearest(name: &str) -> Option<String> {
    let name = name.to_ascii_lowercase();
    let n = name.len(); // ASCII: `unknown` looks
    let good = |other: String| (other.len() > 2 && known(&other)).then_some(other);
    let letters = || ('a'..='z').map(|c| c.to_string());
    let swapped =
        (1..n).map(|i| format!("{}{}{}{}", &name[..i - 1], &name[i..=i], &name[i - 1..i], &name[i + 1..]));
    let shorter = (0..n).map(|i| format!("{}{}", &name[..i], &name[i + 1..]));
    let longer = (0..=n).flat_map(|i| letters().map(move |c| (i, c)));
    let other = (0..n).flat_map(|i| letters().map(move |c| (i, c)));
    swapped
        .chain(shorter)
        .chain(longer.map(|(i, c)| format!("{}{c}{}", &name[..i], &name[i..])))
        .chain(other.map(|(i, c)| format!("{}{c}{}", &name[..i], &name[i + 1..])))
        .find_map(good)
}

/// The hint for an unknown `name` with `rest` after its colon: nothing for what is plain text by its look (`http://x`,
/// `C:\x`, `12:30`, `std::vec`, `localhost:80`).
fn unknown(name: &str, rest: &[(char, bool)], group: bool) -> Option<Hint> {
    let word = (3..=40).contains(&name.len())
        && name.starts_with(|c: char| c.is_ascii_alphabetic())
        && name.chars().all(|c| c.is_ascii_alphanumeric() || c == '-');
    let value = rest.first().map_or(group, |&(c, quoted)| quoted || !matches!(c, '/' | '\\' | ':'));
    if !word || !value {
        return None;
    }
    let instead = nearest(name).unwrap_or_default();
    if instead.is_empty() && !rest.is_empty() && rest.iter().all(|(c, _)| c.is_ascii_digit()) {
        return None;
    }
    Some(Hint { kind: HintKind::Unknown, name: name.to_owned(), instead })
}

fn of_word(word: &[(char, bool)], group: bool) -> Option<Hint> {
    let mut rest = word;
    let mut function: Option<String> = None;
    while let Some(colon) = rest.iter().position(|&(c, quoted)| c == ':' && !quoted) {
        let name: String = rest[..colon].iter().map(|&(c, _)| c).collect();
        let modifier = MODIFIERS.contains(&&*plain(&name));
        rest = &rest[colon + 1..];
        if let Some(function) = function.take_if(|name| !extra::leaves_the_rest(&plain(name))) {
            return modifier.then(|| Hint {
                kind: HintKind::Order,
                name: format!("{function}:{name}"),
                instead: format!("{name}:{function}"),
            });
        }
        if modifier {
            continue;
        }
        if matches!(&*plain(&name), "sort" | "sortascending" | "sortdescending") {
            return None; // read before the search is (`Request::with_sort_terms`)
        }
        if !is_function(&plain(&name)) {
            return unknown(&name, rest, group);
        }
        if plain(&name) == "linecount" {
            let instead = "plain-text-line-count".to_owned();
            return Some(Hint { kind: HintKind::Other, name, instead });
        }
        function = Some(name);
    }
    None
}

/// What to say when `query` found nothing; `None` when nothing in it looks like a mistake. Not for a search that is one
/// regular expression.
pub fn hint(query: &str) -> Option<Hint> {
    /// Each unknown name is compared with a few thousand others, and no person types more than this.
    const LONGEST: usize = 2000;
    if query.len() > LONGEST {
        return None;
    }
    let options = QueryOptions::default();
    let mut parser = Parser::new(query, &options);
    while let Some(c) = parser.peek() {
        if c.is_whitespace() || matches!(c, '|' | '!' | '<' | '>') {
            parser.i += 1;
            continue;
        }
        let word = parser.word(1);
        if let Some(hint) = of_word(&word, parser.peek() == Some('<')) {
            return Some(hint);
        }
    }
    None
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_search_that_is_not_understood_gets_a_hint() {
        let of = |query: &str| hint(query).map(|h| (h.kind, h.name, h.instead));
        let is = |kind, name: &str, instead: &str| Some((kind, name.to_owned(), instead.to_owned()));
        use HintKind::*;
        assert_eq!(of("fuzzy:report"), is(Unknown, "fuzzy", ""));
        assert_eq!(of("a <b | !fuzzy:<x y>>"), is(Unknown, "fuzzy", ""));
        assert_eq!(of("case:siez:>1mb"), is(Unknown, "siez", "size"));
        assert_eq!(of("Date-Modifed:today"), is(Unknown, "Date-Modifed", "date-modified"));
        assert_eq!(of("contnt:5"), is(Unknown, "contnt", "content"));
        assert_eq!(of("x content:regex:abc"), is(Order, "content:regex", "regex:content"));
        assert_eq!(of("line-count:>1000 ext:rs"), is(Other, "line-count", "plain-text-line-count"));
        for plain in [
            "",
            "report",
            "http://x",
            "https://a.b/c?d:e",
            "12:30",
            "C:\\temp",
            "c:/temp",
            "std::vector",
            "localhost:8080",
            "\"fuzzy:report\"",
            "note:",
            "ext:rs size:>1mb",
            "regex:content:abc",
            "case:",
            "sort:size x",
            "re: hello",
            "a:b",
            ":",
            "::",
            "é:x",
            "content:http://x",
            "exists:$stem:.pdf",
            "name:12:30",
            "<a|b>",
            "!x",
        ] {
            assert_eq!(of(plain), None, "{plain}");
        }
        assert_eq!(of(&"abq:1 ".repeat(1000)), None);
        for name in ["plain-text-line-count", "regex", "content"] {
            assert!(known(name), "{name}");
        }
    }
}
