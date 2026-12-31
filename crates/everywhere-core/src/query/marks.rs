//! What a search found in a name or path, to be marked where results are shown. The rules are Everything's, as its
//! answers with highlighted names give them (`tools/parity/marks-queries.txt`): plain text wherever it is, the plain
//! parts of a wildcard pattern, all matches of a regular expression, the extension of `ext:`, and nothing of a negated
//! term or of a function that is not about names.

use std::ops::Range;

use super::*;

/// The groups of an expression that are marked, when it has any with such a name; else all it matches is.
const GROUP: &str = "ew_mark";

/// How a text is read before a mark is looked for in it.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum Reading {
    AsIs,
    /// Lower case without accents.
    Folded,
    /// Lower case with its accents.
    Lower,
    /// Without accents, the case kept.
    Unaccented,
}

/// Which part of the path a mark can be in.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum Part {
    Name,
    Stem,
    Extension,
    Folder,
    Path,
}

#[derive(Debug)]
enum Look {
    Text(Vec<u8>),
    /// The expression and the numbers of its groups that are marked.
    Pattern(Regex, Vec<usize>),
    Backtracking(std::sync::Arc<Backtracking>),
    /// One of these extensions; the dot is marked too when the search named several.
    Extension(Vec<Vec<u8>>),
}

#[derive(Debug)]
struct Mark {
    look: Look,
    reading: Reading,
    part: Part,
}

/// What to mark in the results of a search.
#[derive(Debug, Default)]
pub struct Marks(Vec<Mark>);

impl Marks {
    /// An error is one of the search itself; nothing is marked then.
    pub fn new(text: &str, opts: &QueryOptions) -> Result<Marks, QueryError> {
        let mut parser = Parser::new(text, opts);
        parser.highlighting = true;
        let tree = parser.top()?;
        let mut marks = Marks::default();
        marks.add(&tree, true);
        Ok(marks)
    }

    pub fn is_empty(&self) -> bool {
        self.0.is_empty()
    }

    fn add(&mut self, node: &Node, positive: bool) {
        match node {
            Node::And(items) | Node::Or(items) => items.iter().for_each(|item| self.add(item, positive)),
            Node::Not(inner) => self.add(inner, !positive),
            Node::Leaf(Leaf::Text { target, matcher, folded }) if positive => {
                self.text(*target, matcher, if *folded { Reading::Folded } else { Reading::AsIs });
            }
            Node::Leaf(Leaf::TextAccents { target, matcher, keep_case }) if positive => {
                self.text(*target, matcher, if *keep_case { Reading::Unaccented } else { Reading::Lower });
            }
            Node::Leaf(Leaf::Extension { list, contains: false, folded }) if positive => self.0.push(Mark {
                look: Look::Extension(list.clone()),
                reading: if *folded { Reading::Folded } else { Reading::AsIs },
                part: Part::Name,
            }),
            Node::Leaf(Leaf::Extension { list, contains: true, folded }) if positive => {
                let reading = if *folded { Reading::Folded } else { Reading::AsIs };
                let texts = list.iter().filter(|text| !text.is_empty());
                self.0.extend(texts.map(|text| Mark {
                    look: Look::Text(text.clone()),
                    reading,
                    part: Part::Extension,
                }));
            }
            _ => {}
        }
    }

    fn text(&mut self, target: Target, matcher: &Matcher, reading: Reading) {
        let part = match target {
            Target::Name => Part::Name,
            Target::Stem => Part::Stem,
            Target::Location => Part::Folder,
            Target::Path => Part::Path,
            _ => return,
        };
        let look = match matcher {
            Matcher::Contains(text) | Matcher::Equals(text) if !text.is_empty() => Look::Text(text.clone()),
            Matcher::Regex(regex) | Matcher::Wildcard(regex, _) => {
                let groups = regex.capture_names().enumerate();
                let groups = groups.filter(|(_, name)| name.is_some_and(|n| n.starts_with(GROUP)));
                Look::Pattern(regex.clone(), groups.map(|(i, _)| i).collect())
            }
            Matcher::Backtracking(regex) => Look::Backtracking(regex.clone()),
            _ => return,
        };
        self.0.push(Mark { look, reading, part });
    }

    /// The parts of `path` to mark, in order and apart from each other. The name begins at `name`: 0 for a name alone.
    pub fn ranges(&self, path: &[u8], name: usize) -> Vec<Range<usize>> {
        let name = name.min(path.len());
        let mut found: Vec<Range<usize>> = Vec::new();
        // Windows paths may come with either separator; the search has `/`.
        let slashes: Vec<u8> = if cfg!(windows) {
            path.iter().map(|&b| if b == b'\\' { b'/' } else { b }).collect()
        } else {
            path.to_vec()
        };
        for mark in &self.0 {
            let part = match mark.part {
                Part::Name => name..path.len(),
                Part::Stem => {
                    let dot = path[name..].iter().rposition(|&b| b == b'.').filter(|&at| at > 0);
                    name..dot.map_or(path.len(), |at| name + at)
                }
                Part::Extension => {
                    let dot = path[name..].iter().rposition(|&b| b == b'.');
                    dot.map_or(path.len(), |at| name + at + 1)..path.len()
                }
                Part::Folder => 0..name.saturating_sub(1),
                Part::Path => 0..path.len(),
            };
            let start = part.start;
            let (hay, origin) = read(&slashes[part], mark.reading);
            let mut add = |r: Range<usize>| {
                if r.is_empty() {
                    return;
                }
                // Back to the text as it is; a letter that is read as two is marked whole.
                let range = match &origin {
                    None => r,
                    Some(origin) => origin[r.start].start..origin[r.end - 1].end,
                };
                found.push(start + range.start..start + range.end);
            };
            match &mark.look {
                Look::Text(text) => {
                    memchr::memmem::find_iter(&hay, text).for_each(|at| add(at..at + text.len()));
                }
                Look::Pattern(regex, groups) => matches(regex, groups, &hay, &mut add),
                Look::Backtracking(regex) => {
                    if let Ok(hay) = std::str::from_utf8(&hay) {
                        // One that takes too long marks nothing more.
                        regex.re.find_iter(hay).map_while(Result::ok).for_each(|m| add(m.range()));
                    }
                }
                Look::Extension(list) => {
                    if let Some(dot) = hay.iter().rposition(|&b| b == b'.')
                        && list.iter().any(|e| e[..] == hay[dot + 1..])
                    {
                        add(dot + usize::from(list.len() == 1)..hay.len());
                    }
                }
            }
        }
        found.sort_unstable_by_key(|r| (r.start, r.end));
        let mut out: Vec<Range<usize>> = Vec::with_capacity(found.len());
        for r in found {
            match out.last_mut() {
                Some(last) if r.start <= last.end => last.end = last.end.max(r.end),
                _ => out.push(r),
            }
        }
        out
    }
}

fn matches(regex: &Regex, groups: &[usize], hay: &[u8], add: &mut impl FnMut(Range<usize>)) {
    if groups.is_empty() {
        return regex.find_iter(hay).for_each(|m| add(m.range()));
    }
    // From the end of the marked text on, not of the match: the space between two words belongs to both.
    let (mut at, mut groups_of) = (0, regex.capture_locations());
    while at <= hay.len() && regex.captures_read_at(&mut groups_of, hay, at).is_some() {
        let mut end = at;
        for (from, to) in groups.iter().filter_map(|&g| groups_of.get(g)) {
            add(from..to);
            end = end.max(to);
        }
        at = end.max(at + 1);
    }
}

/// The text as a mark looks at it, and for each byte of it the bytes it comes from (nothing when they are the same).
fn read(text: &[u8], reading: Reading) -> (Vec<u8>, Option<Vec<Range<usize>>>) {
    let into: fn(&[u8], &mut Vec<u8>) = match reading {
        Reading::AsIs if std::str::from_utf8(text).is_ok() => return (text.to_vec(), None),
        Reading::AsIs => |letter, out| out.extend_from_slice(letter),
        Reading::Folded => fold_into,
        Reading::Lower => fold_lower_into,
        Reading::Unaccented => unaccent_into,
    };
    let mut out = Vec::with_capacity(text.len());
    if text.is_ascii() {
        into(text, &mut out);
        return (out, None);
    }
    let mut origin: Vec<Range<usize>> = Vec::with_capacity(text.len());
    let mut at = 0;
    for chunk in text.utf8_chunks() {
        let mut letters = chunk.valid().char_indices().map(|(i, c)| (at + i, c)).peekable();
        let end = at + chunk.valid().len();
        while let Some((from, _)) = letters.next() {
            // The parts of a Korean syllable are read as the one letter they make.
            while letters.next_if(|&(_, c)| ('\u{1160}'..='\u{11FF}').contains(&c)).is_some() {}
            let to = letters.peek().map_or(end, |&(i, _)| i);
            into(&text[from..to], &mut out);
            if out.len() == origin.len() {
                // An accent of its own belongs to the letter before it.
                let letter = origin.last().map(|r| r.start);
                origin.iter_mut().rev().take_while(|r| Some(r.start) == letter).for_each(|r| r.end = to);
            }
            origin.resize(out.len(), from..to);
        }
        at = end + chunk.invalid().len();
        if at > end {
            // What is no letter counts as one, as `matches_text` has it.
            out.extend_from_slice("\u{FFFD}".as_bytes());
            origin.resize(out.len(), end..at);
        }
    }
    (out, Some(origin))
}

/// A wildcard pattern as `wildcard_regex_with` reads it, its plain parts as the groups that are marked. `*` takes as little
/// as it can, so that the first of several places is the marked one.
pub(super) fn wildcard_marks(text: &str, whole: bool, in_path: bool) -> Result<Regex, QueryError> {
    let inner = text.strip_prefix('*').and_then(|rest| rest.strip_suffix('*'));
    let mut pattern = String::from(match whole {
        true if in_path && inner.is_some_and(|i| !i.is_empty() && !i.contains(['*', '?'])) => {
            return wildcard_marks(inner.unwrap_or(""), false, false);
        }
        true if in_path && !text.starts_with('/') => "(?s)(?:^|/)",
        true => "(?s)^",
        false => "(?s)",
    });
    let (mut plain, mut groups) = (String::new(), 0);
    let mut close = |plain: &mut String, pattern: &mut String| {
        if !plain.is_empty() {
            pattern.push_str(&group(&regex::escape(plain), groups));
            groups += 1;
            plain.clear();
        }
    };
    let mut chars = text.chars().peekable();
    while let Some(c) = chars.next() {
        match c {
            '*' => {
                close(&mut plain, &mut pattern);
                let any = chars.next_if_eq(&'*').is_some() || !in_path;
                pattern.push_str(if any { ".*?" } else { "[^/]*?" });
            }
            '?' => {
                close(&mut plain, &mut pattern);
                pattern.push_str("[^/]");
            }
            c => plain.push(c),
        }
    }
    close(&mut plain, &mut pattern);
    if groups == 0 {
        pattern.push_str(&group("", 0)); // `*`: nothing is marked
    }
    if whole {
        pattern.push('$');
    }
    Regex::new(&pattern).map_err(|e| QueryError(format!("bad wildcard pattern: {e}")))
}

/// A part of an expression that is marked.
pub(super) fn group(pattern: &str, number: usize) -> String {
    format!("(?P<{GROUP}{number}>{pattern})")
}
