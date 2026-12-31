//! `sort:` in a search, for every program that asks: `es`, the servers and the SDK. The window reads it itself, since it
//! also shows the column.

use crate::proto::{DESCENDING, MAX_THEN_KEYS, REGEX, Request};
use crate::{Index, SortKey};

/// The search without its `sort:`, `sort-ascending:` and `sort-descending:`, and what they say.
struct Found {
    rest: String,
    key: Option<SortKey>,
    descending: Option<bool>,
    then: Vec<(SortKey, bool)>,
}

/// A sort's name and its direction, if it has one: `size-descending`.
fn sort_of(text: &str) -> Result<(SortKey, Option<bool>), String> {
    let text = text.trim_matches('"').to_ascii_lowercase();
    let (column, descending) = match text.rsplit_once('-') {
        Some((column, "descending")) => (column, Some(true)),
        Some((column, "ascending")) => (column, Some(false)),
        _ => (&*text, None),
    };
    let key = SortKey::from_name(column).ok_or_else(|| format!("cannot sort by `{column}`"))?;
    Ok((key, descending))
}

/// The words of a search that are not inside quotes, a `<group>` or a `!`, as (start, end). A `<` or `>` that belongs to
/// a value (`size:>1mb`) is no group.
fn words(query: &str) -> Vec<(usize, usize)> {
    let bytes = query.as_bytes();
    let (mut out, mut quoted, mut depth) = (Vec::new(), false, 0usize);
    let mut start: Option<(usize, usize)> = None;
    for (i, c) in query.char_indices() {
        if !quoted && c.is_whitespace() {
            if let Some((from, 0)) = start.take() {
                out.push((from, i));
            }
            continue;
        }
        let before = i.checked_sub(1).map(|i| bytes[i]);
        start.get_or_insert((i, depth));
        match c {
            '"' => quoted = !quoted,
            '<' if !quoted && before.is_none_or(|b| b.is_ascii_whitespace() || b"!<|(".contains(&b)) => {
                depth += 1
            }
            '>' if !quoted && before != Some(b':') && bytes.get(i + 1) != Some(&b'=') => {
                depth = depth.saturating_sub(1)
            }
            _ => {}
        }
    }
    if let Some((from, 0)) = start {
        out.push((from, query.len()));
    }
    out.retain(|&(from, _)| !matches!(bytes[from], b'!' | b'"' | b'<'));
    out
}

fn find(query: &str) -> Result<Found, String> {
    let mut found = Found { rest: String::new(), key: None, descending: None, then: Vec::new() };
    let mut from = 0;
    for (start, end) in words(query) {
        let Some((name, value)) = query[start..end].split_once(':') else { continue };
        match (&*name.to_ascii_lowercase().replace('-', ""), value) {
            ("sort", value) if !value.is_empty() => {
                let mut keys = value.split(';').filter(|v| !v.is_empty());
                let (key, descending) = sort_of(keys.next().unwrap_or_default())?;
                (found.key, found.descending) = (Some(key), descending.or(found.descending));
                found.then.clear();
                for name in keys.take(MAX_THEN_KEYS) {
                    let (key, descending) = sort_of(name)?;
                    found.then.push((key, descending.unwrap_or(key.descends())));
                }
                // Only what the index itself has orders by more than one key; else the first counts.
                if !Index::multi_sortable(key)
                    || found.then.iter().any(|&(key, _)| !Index::multi_sortable(key))
                {
                    found.then.clear();
                }
            }
            ("sortascending", "") => found.descending = Some(false),
            ("sortdescending", "") => found.descending = Some(true),
            _ => continue,
        }
        found.rest.push_str(&query[from..start]);
        from = end;
    }
    found.rest.push_str(&query[from..]);
    Ok(found)
}

impl Request {
    /// A search with what `sort:` in its text says in its place, and the keys after the first; any other request as it is.
    /// The error is for the user.
    pub fn with_sort_terms(mut self) -> Result<(Request, Vec<(SortKey, bool)>), String> {
        let mut then = Vec::new();
        if let Request::Search { query, flags, sort, .. } = &mut self
            && *flags & REGEX == 0
            && query.to_ascii_lowercase().contains("sort")
        {
            let found = find(query)?;
            if let Some(key) = found.key {
                *sort = key.code();
                *flags &= !DESCENDING;
                if key.descends() {
                    *flags |= DESCENDING;
                }
            }
            if let Some(descending) = found.descending {
                *flags = *flags & !DESCENDING | if descending { DESCENDING } else { 0 };
            }
            if found.key.is_some() || found.descending.is_some() {
                *query = found.rest.trim().to_owned();
            }
            then = found.then;
        }
        Ok((self, then))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn asked(text: &str) -> Result<(String, Option<SortKey>, bool), String> {
        parts(text).map(|(found, _)| found)
    }

    type Found = ((String, Option<SortKey>, bool), Vec<(SortKey, bool)>);

    fn parts(text: &str) -> Result<Found, String> {
        let request = Request::Search {
            query: text.into(),
            flags: 0,
            sort: SortKey::Name.code(),
            utc_offset: 0,
            offset: 0,
            limit: 1,
            match_options: 0,
        };
        let (Request::Search { query, flags, sort, .. }, then) = request.with_sort_terms()? else { panic!() };
        Ok(((query, SortKey::from_code(sort), flags & DESCENDING != 0), then))
    }

    #[test]
    fn a_sort_in_the_search_is_taken_out_of_it() {
        let is = |rest: &str, key, down| Ok((rest.to_owned(), Some(key), down));
        assert_eq!(asked("notes sort:size"), is("notes", SortKey::Size, true));
        assert_eq!(asked("sort:SIZE-ascending size:>1mb"), is("size:>1mb", SortKey::Size, false));
        assert_eq!(asked("a sort:\"path\" b"), is("a  b", SortKey::Path, false));
        assert_eq!(asked("sort:path-descending;size"), is("", SortKey::Path, true));
        assert_eq!(asked("sort:dm sort-ascending: x"), is("x", SortKey::Modified, false));
        assert_eq!(asked("x sort-descending:"), is("x", SortKey::Name, true));
        assert_eq!(asked("size:<1mb sort:ext é"), is("size:<1mb  é", SortKey::Extension, false));
        let then = |text: &str| parts(text).unwrap().1;
        assert_eq!(then("x sort:ext;size;name-descending"), [(SortKey::Size, true), (SortKey::Name, true)]);
        assert_eq!(
            then("sort:name-length;path;dm;size"),
            [(SortKey::Path, false), (SortKey::Modified, true)]
        );
        assert_eq!(then("sort:title;size"), []);
        assert!(asked("sort:size;colour").is_err());
        assert!(asked("sort:colour").unwrap_err().contains("colour"));
        for text in
            ["\"sort:size\"", "<a sort:size>", "!sort:size", "sort:", "resort", "my sort", "a|sort:size", ""]
        {
            assert_eq!(asked(text), is(text, SortKey::Name, false), "{text}");
        }
    }
}
