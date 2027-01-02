//! The search language, following Everything's syntax.
//!
//! A search is terms joined by operators: a space is AND, `|` is OR (and binds
//! tighter than AND, as in Everything's default), `!` is NOT, `< >` group, and
//! double quotes make operators plain text. A term is
//! `[modifier:]... [function:]text`. Plain text matches names; text with `*` or `?`
//! must match the whole name; text with a `/` matches the full path.
//!
//! Each term is evaluated over the whole index into a bitmap, and the operators
//! combine bitmaps, so any expression costs one pass per term.

use std::hash::BuildHasher;
use std::sync::OnceLock;

mod eval;
mod extra;
mod follow;
mod hint;
mod marks;
mod matching;
mod parse;
mod values;
pub use follow::{Beside, Followed};
pub use hint::{Hint, HintKind, hint};
pub use marks::Marks;

pub(crate) use eval::Derived;
use eval::*;
use follow::*;
use parse::*;
use values::*;
pub(crate) use values::{prop_num, prop_text};

use memchr::memmem::Finder;
use rayon::prelude::*;
use regex::bytes::{Regex, RegexBuilder};

use crate::content::{self, Algo, ContentSource, Needle, ShellValue};
use crate::fold::{fold, fold_into, fold_lower, fold_lower_into, unaccent_into, unaccented};
use crate::props::{PropDate, PropNum, PropSource, PropText, Props, PropsRef};
use crate::zone::Zone;
use crate::{FLAG_DIR, Index, NO_PARENT, SortKey};

/// The content type a system registers for an extension (lower case, no dot).
pub type ContentTypeOf = fn(&[u8]) -> Option<&'static str>;

#[derive(Debug, Clone)]
pub struct QueryOptions {
    pub match_case: bool,
    /// Match text against the full path instead of the name.
    pub match_path: bool,
    /// Match whole words only.
    pub whole_word: bool,
    /// Read text as regular expressions.
    pub regex: bool,
    /// Accents count, as `diacritics:` says for one term.
    pub diacritics: bool,
    /// Match only the start of words (`prefix:`), only the end of words (`suffix:`), both being a whole word.
    pub prefix: bool,
    pub suffix: bool,
    /// Leave punctuation and white-space out of names and text before matching (`ignore-punctuation:`, `ignore-whitespace:`).
    pub ignore_punctuation: bool,
    pub ignore_whitespace: bool,
    /// `A B | C` is `(A B) | C` instead of `A (B | C)`: AND binds tighter than OR.
    pub and_over_or: bool,
    /// The words `AND`, `OR` and `NOT` (capitals, outside quotes) are operators, as `&`-less spellings of a space, `|` and `!`.
    pub operator_words: bool,
    /// A wildcard may match anywhere in a name instead of the whole of it.
    pub wildcards_anywhere: bool,
    /// Seconds since 1970 at the moment of the search; relative dates count back from it.
    pub now_unix: i64,
    /// Seconds east of UTC, for `today`, `yesterday` and calendar dates.
    pub utc_offset: i64,
    /// The caller's time zone, where its rules are known: `utc_offset` is only what holds at the moment.
    pub zone: Option<std::sync::Arc<Zone>>,
    /// Who is asking: user id and group ids. Properties read from file contents (tags, lengths,
    /// dimensions) are only matched for files this caller may read. `None` means no limit.
    pub caller: Option<(u32, Vec<u32>)>,
    /// What `caller` may see in this index, when it is known already; else it is worked out if a term needs it.
    pub visible: Option<std::sync::Arc<crate::Visibility>>,
    /// A folder's size for `size:` is the total of the files below it, as `Index::folder_totals` gives
    /// (for a caller, `folder_totals_for`). `None`: folders have no size.
    pub folder_totals: Option<std::sync::Arc<crate::Sizes>>,
    /// For `run-count:` and `date-run:`: what this caller opened from the program, by entry. `None`: nothing.
    pub runs: Option<std::sync::Arc<Runs>>,
    /// The full path of the file list being searched, if one is: for `filelist-filename:` and `filelist-full-path:`.
    pub file_list: Option<String>,
    /// Optional search universe. Structural ancestors can exist without being result candidates.
    pub domain: Option<std::sync::Arc<Vec<bool>>>,
    /// The first day of the week for `thisweek`, `previousweek` and `nextweek`: 0 for Monday to 6 for Sunday.
    pub week_start: u8,
    /// Whether a date written with the year last puts the day first (`15/03/2026`, `15.03.2026`), as the caller's
    /// locale writes short dates; otherwise the month comes first (`03/15/2026`).
    pub day_first: bool,
    /// How `to-string:` writes a date (a FILETIME, UTC): the locale's short date and time where the caller gives it,
    /// otherwise `2026-12-09 14:05` in local time.
    pub date_text: Option<fn(i64) -> Option<String>>,
    /// The content type the system registers for an extension (lower case, no dot), for `content-type:` before the
    /// built-in table (Windows' registry, where the caller gives it).
    pub content_type: Option<ContentTypeOf>,
    /// Every property term reads the files at search time, as `from-disk:` does (a file list's entries, which have no
    /// properties of their own, with Everything's `filelist_properties`).
    pub props_from_disk: bool,
    /// Set from outside to stop the search, which then fails with `CANCELLED`.
    pub stop: Option<std::sync::Arc<std::sync::atomic::AtomicBool>>,
}

/// Entry number to how many times it was opened and when last (a Windows FILETIME).
pub type Runs = std::collections::HashMap<u32, (u32, i64)>;

impl Default for QueryOptions {
    fn default() -> Self {
        let now = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .map_or(0, |d| d.as_secs() as i64);
        Self {
            match_case: false,
            match_path: false,
            whole_word: false,
            regex: false,
            diacritics: false,
            prefix: false,
            suffix: false,
            ignore_punctuation: false,
            ignore_whitespace: false,
            and_over_or: false,
            operator_words: false,
            wildcards_anywhere: false,
            now_unix: now,
            utc_offset: 0,
            zone: None,
            caller: None,
            visible: None,
            folder_totals: None,
            runs: None,
            file_list: None,
            domain: None,
            week_start: 0,
            day_first: false,
            date_text: None,
            content_type: None,
            props_from_disk: false,
            stop: None,
        }
    }
}

impl QueryOptions {
    fn zone(&self) -> Zone {
        self.zone.as_deref().cloned().unwrap_or_else(|| Zone::fixed(self.utc_offset))
    }
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct QueryError(pub String);

impl std::fmt::Display for QueryError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str(&self.0)
    }
}

impl std::error::Error for QueryError {}

/// What is wrong with a regular expression, without the lines that draw where: a status bar has one line.
pub(crate) fn short_regex_error(error: &regex::Error) -> String {
    let text = error.to_string();
    text.lines().last().unwrap_or_default().trim_start_matches("error: ").to_owned()
}

fn err<T>(msg: impl Into<String>) -> Result<T, QueryError> {
    Err(QueryError(msg.into()))
}

/// What is wrong with a value that is no number, size or date: `size:>` has none at all.
fn not_a(value: &str, what: &str) -> QueryError {
    QueryError(match value.trim() {
        "" => format!("a {what} is missing"),
        _ => format!("`{value}` is not a {what}"),
    })
}

// ---- the expression tree -------------------------------------------------------------

#[derive(Debug)]
enum Node {
    All,
    And(Vec<Node>),
    Or(Vec<Node>),
    Not(Box<Node>),
    Leaf(Leaf),
}

/// How a group of content terms is tested on one line, for `each-line:`.
#[derive(Debug)]
enum LineTest {
    Has(Needle),
    All(Vec<LineTest>),
    Any(Vec<LineTest>),
    Not(Box<LineTest>),
}

/// The most of a file read for `each-line:`.
const LINES_READ: u64 = 16 << 20;

impl LineTest {
    /// The group's terms as a test of one line; only content terms (and their AND, OR and NOT) can be.
    fn of(node: &Node) -> Result<LineTest, QueryError> {
        let all = |nodes: &[Node]| nodes.iter().map(LineTest::of).collect::<Result<Vec<_>, _>>();
        Ok(match node {
            Node::Leaf(Leaf::Content(needle)) => LineTest::Has(needle.clone()),
            Node::And(nodes) => LineTest::All(all(nodes)?),
            Node::Or(nodes) => LineTest::Any(all(nodes)?),
            Node::Not(inner) => LineTest::Not(Box::new(LineTest::of(inner)?)),
            Node::All => LineTest::All(Vec::new()),
            _ => return err("`each-line:` takes content terms, such as `each-line:content:<a b>`"),
        })
    }

    fn needles<'a>(&'a self, out: &mut Vec<&'a Needle>) {
        match self {
            LineTest::Has(needle) => out.push(needle),
            LineTest::All(items) | LineTest::Any(items) => items.iter().for_each(|t| t.needles(out)),
            LineTest::Not(inner) => inner.needles(out),
        }
    }

    /// Whether the test holds on a line, given the lines each needle (in `needles` order) is found on. Every
    /// needle is visited, so `next` stays in step.
    fn on(&self, line: usize, found: &[std::collections::HashSet<usize>], next: &mut usize) -> bool {
        match self {
            LineTest::Has(_) => {
                *next += 1;
                found[*next - 1].contains(&line)
            }
            LineTest::All(items) => {
                let mut ok = true;
                for t in items {
                    ok &= t.on(line, found, next);
                }
                ok
            }
            LineTest::Any(items) => {
                let mut ok = false;
                for t in items {
                    ok |= t.on(line, found, next);
                }
                ok
            }
            LineTest::Not(inner) => !inner.on(line, found, next),
        }
    }

    /// Whether some line of `data` (the start of a file) passes.
    fn holds(&self, data: &[u8]) -> bool {
        let mut needles = Vec::new();
        self.needles(&mut needles);
        let found: Vec<std::collections::HashSet<usize>> = needles
            .iter()
            .map(|n| n.matching_lines(data, usize::MAX).into_iter().map(|m| m.number).collect())
            .collect();
        let lines = data.iter().filter(|&&b| b == b'\n').count() + 1;
        let mut seen: std::collections::BTreeSet<usize> = found.iter().flatten().copied().collect();
        // A line where nothing is found answers like any other such line: one is enough to try.
        if let Some(empty) = (1..=lines).find(|l| !seen.contains(l)) {
            seen.insert(empty);
        }
        seen.into_iter().any(|line| self.on(line, &found, &mut 0))
    }
}

/// Excerpts for positive content terms of the selected file's query. Negated terms and child-file
/// predicates do not describe matching text in this file. The caller bounds the bytes read and the lines (at most
/// 100,000).
pub fn content_line_matches(
    text: &str,
    opts: &QueryOptions,
    data: &[u8],
    max_lines: usize,
) -> Result<Vec<content::MatchLine>, QueryError> {
    fn visit<'a>(node: &'a Node, positive: bool, needles: &mut Vec<&'a Needle>) {
        if needles.len() >= 128 {
            return;
        }
        match node {
            Node::And(nodes) | Node::Or(nodes) => {
                for node in nodes {
                    visit(node, positive, needles);
                }
            }
            Node::Not(node) => visit(node, !positive, needles),
            Node::Leaf(Leaf::Content(needle)) if positive => needles.push(needle),
            Node::Leaf(Leaf::ContentLines(test)) if positive => test.needles(needles),
            _ => {}
        }
    }
    let mut parser = Parser::new(text, opts);
    let tree = parser.top()?;
    let mut needles = Vec::new();
    visit(&tree, true, &mut needles);
    let max_lines = max_lines.min(100_000);
    let mut lines = std::collections::BTreeMap::new();
    for needle in needles {
        for line in needle.matching_lines(data, max_lines) {
            lines.entry(line.number).or_insert(line);
            if lines.len() > max_lines {
                lines.pop_last();
            }
        }
    }
    Ok(lines.into_values().take(max_lines).collect())
}

impl Node {
    /// Whether answering needs to read file contents.
    fn reads_files(&self) -> bool {
        match self {
            Node::All => false,
            Node::And(items) | Node::Or(items) => items.iter().any(Node::reads_files),
            Node::Not(inner) => inner.reads_files(),
            Node::Leaf(
                Leaf::Content(_)
                | Leaf::ContentLines(_)
                | Leaf::Digest(..)
                | Leaf::DigestPart(..)
                | Leaf::DiskSize(_)
                | Leaf::HardLinks(_)
                | Leaf::HardLinkNames(..)
                | Leaf::FileId(_)
                | Leaf::ParentFileId(_)
                | Leaf::DateDeleted(_)
                | Leaf::Shell(_)
                | Leaf::FromDisk(_),
            ) => true,
            Node::Leaf(Leaf::Group { props, .. }) => props.iter().any(|p| matches!(p, DupeProp::Digest(_))),
            Node::Leaf(Leaf::Child { inner, .. }) => inner.reads_files(),
            Node::Leaf(Leaf::Sibling { inner, .. }) => inner.reads_files(),
            Node::Leaf(Leaf::Text {
                target:
                    Target::Signature | Target::Encoding | Target::Shortcut | Target::Url | Target::Streams,
                ..
            }) => true,
            Node::Leaf(Leaf::TextAccents {
                target:
                    Target::Signature | Target::Encoding | Target::Shortcut | Target::Url | Target::Streams,
                ..
            }) => true,
            Node::Leaf(Leaf::TextStripped {
                target:
                    Target::Signature | Target::Encoding | Target::Shortcut | Target::Url | Target::Streams,
                ..
            }) => true,
            Node::Leaf(
                Leaf::ContainerCount(_)
                | Leaf::ContainerNames(..)
                | Leaf::StreamCount(_)
                | Leaf::OwnerName(..)
                | Leaf::TypeName(..)
                | Leaf::Running
                | Leaf::Bytes(_)
                | Leaf::SystemIndex(_),
            ) => true,
            Node::Leaf(Leaf::Extra(extra)) => extra.reads_files(),
            Node::Leaf(_) => false,
        }
    }
}

/// The positive `regex:` terms of a search, in query order: `$0:`-`$9:` take their captures; with whether each is
/// `global:` (its pattern is among `globals`).
fn capture_regexes(tree: &Node, globals: &[String]) -> Vec<(Target, Regex, bool)> {
    fn walk(node: &Node, positive: bool, out: &mut Vec<(Target, Regex, bool)>) {
        match node {
            Node::And(items) | Node::Or(items) => {
                for item in items {
                    walk(item, positive, out);
                }
            }
            Node::Not(inner) => walk(inner, !positive, out),
            Node::Leaf(Leaf::Text { target, matcher: Matcher::Regex(regex), .. }) if positive => {
                out.push((*target, regex.clone(), false));
            }
            _ => {}
        }
    }
    let mut out = Vec::new();
    walk(tree, true, &mut out);
    for (_, regex, global) in &mut out {
        *global = globals.iter().any(|g| g == regex.as_str());
    }
    out
}

/// Which part of an entry a text term looks at.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum Target {
    Name,
    Path,
    /// The parent path, excluding the entry name.
    Location,
    /// The name without its extension.
    Stem,
    /// The name of the folder that holds the entry.
    ParentName,
    /// The name of any folder above the entry, the parent first and so on up.
    AncestorName,
    /// The content type (MIME type) worked out from the extension, folded to lower case.
    ContentType,
    /// Read from a shortcut file: a `.lnk` file's target, a `.url` file's URL.
    Shortcut,
    Url,
    /// The names of the file's alternate data streams (`alternate-data-stream-names:`), as a list.
    Streams,
    /// Worked out from the extension too: Windows' perceived type and kind (`perceived-type:`, `kind:`).
    PerceivedType,
    Kind,
    /// The file system label of the volume the entry is on.
    VolumeLabel,
    /// The host of the network index the entry came from (`network-index-host:`).
    NetworkIndexHost,
    /// The content type the file's first bytes give (`file-signature:`).
    Signature,
    /// The character encoding the file's first bytes suggest (`character-encoding:`).
    Encoding,
    /// A text property read from the file's contents.
    Prop(PropText),
    /// A date or number as the text it is shown as (`to-string:`).
    Shown(Shown),
}

/// How many backtracking steps one name may take in a `regex:` that needs back-references or look-around, and how long
/// a whole search with one may run. The service searches for every user of the machine: a pattern such as `(a+)+$`
/// must end with an error rather than hold a search thread.
const BACKTRACK_STEPS: usize = 100_000;
const BACKTRACK_BUDGET: std::time::Duration = std::time::Duration::from_secs(3);

/// A user's regular expression with what the `regex` crate does not have (back-references such as `(\d)\1`,
/// look-ahead and look-behind), as Everything's PCRE engine has: a backtracking engine, used only for such patterns,
/// with a step limit per name and a time budget per search. Once either is passed it matches nothing more and the
/// search fails.
#[derive(Debug)]
struct Backtracking {
    re: fancy_regex::Regex,
    started: OnceLock<std::time::Instant>,
    failed: std::sync::atomic::AtomicBool,
}

impl Backtracking {
    fn is_match(&self, hay: &[u8]) -> bool {
        use std::sync::atomic::Ordering::Relaxed;
        if self.failed.load(Relaxed) {
            return false;
        }
        if self.started.get_or_init(std::time::Instant::now).elapsed() > BACKTRACK_BUDGET {
            self.failed.store(true, Relaxed);
            return false;
        }
        // The engine reads text: a name that is not UTF-8 (possible on Linux) is read with its bad bytes replaced.
        match self.re.is_match(&String::from_utf8_lossy(hay)) {
            Ok(found) => found,
            Err(_) => {
                self.failed.store(true, Relaxed);
                false
            }
        }
    }

    fn failed(&self) -> bool {
        self.failed.load(std::sync::atomic::Ordering::Relaxed)
    }
}

#[derive(Debug)]
enum Matcher {
    /// The text is somewhere in the target.
    Contains(Vec<u8>),
    /// The target is exactly the text.
    Equals(Vec<u8>),
    Regex(Regex),
    /// A regular expression only a backtracking engine can run (see `Backtracking`).
    Backtracking(std::sync::Arc<Backtracking>),
    /// A wildcard pattern and the longest run of plain text in it, which any name it matches must contain: names are
    /// first narrowed to those that have it, with the same scan a plain word uses, and only those are tried on the pattern.
    Wildcard(Regex, Vec<u8>),
    /// A word that sounds like the search (`soundex:`): its SQL soundex code, and whether the whole word must have it
    /// (`whole-words:`) or only its start.
    Soundex([u8; 4], bool),
    /// The search read against Chinese characters' Pinyin (`pinyin:`), folded, in each way it can be spelled; whether only initials count
    /// (`pinyin-jian:`).
    Pinyin(Vec<Vec<u8>>, bool),
    /// The value is a list separated by `;`, and an item of it must match (`multi-string:`).
    Items(Box<Matcher>),
}

/// A search function answered by a Windows shell property: the property's canonical name, the files it applies to, and
/// what is wanted of its value.
#[derive(Debug)]
struct Shell {
    name: String,
    files: ShellFiles,
    want: ShellWant,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum ShellFiles {
    /// Files and folders.
    All,
    /// Programs and libraries.
    Programs,
    /// Audio and video files.
    Media,
    /// Pictures and video files.
    Pictures,
    /// Files Windows keeps a rating for: pictures, audio, video and documents.
    Rated,
}

#[derive(Debug)]
enum ShellWant {
    Text(Vec<Vec<u8>>, bool),
    /// Any value, as text (a number as its digits; a time is not matched as text).
    Any(Vec<Vec<u8>>, bool),
    Bool(bool),
    Date(Cmp),
    /// Stars from 1 to 5; `None` for any rating.
    Stars(Option<Cmp>),
}

/// With `from-disk:`, the property terms of `node` read the files at search time.
fn from_disk(node: Node, on: bool) -> Node {
    if !on {
        return node;
    }
    match node {
        Node::And(items) => Node::And(items.into_iter().map(|n| from_disk(n, true)).collect()),
        Node::Or(items) => Node::Or(items.into_iter().map(|n| from_disk(n, true)).collect()),
        Node::Not(inner) => Node::Not(Box::new(from_disk(*inner, true))),
        Node::Leaf(leaf) if leaf.reads_props() => Node::Leaf(Leaf::FromDisk(Box::new(leaf))),
        other => other,
    }
}

/// `node` with everything that properties or file contents answer taken for met (`met`) or, under a NOT, for not met: it
/// finds all that `node` can find, whatever is in the files.
fn whatever_files_hold(node: Node, met: bool) -> Node {
    match node {
        Node::And(items) => Node::And(items.into_iter().map(|n| whatever_files_hold(n, met)).collect()),
        Node::Or(items) => Node::Or(items.into_iter().map(|n| whatever_files_hold(n, met)).collect()),
        Node::Not(inner) => Node::Not(Box::new(whatever_files_hold(*inner, !met))),
        Node::Leaf(leaf) if leaf.reads_props() => if_met(met),
        Node::Leaf(leaf) => {
            let node = Node::Leaf(leaf);
            if node.reads_files() { if_met(met) } else { node }
        }
        Node::All => Node::All,
    }
}

fn if_met(met: bool) -> Node {
    if met { Node::All } else { Node::Not(Box::new(Node::All)) }
}

impl Node {
    /// Whether a term of it is answered from the properties read from file contents.
    fn reads_props(&self) -> bool {
        match self {
            Node::And(items) | Node::Or(items) => items.iter().any(Node::reads_props),
            Node::Not(inner) => inner.reads_props(),
            Node::Leaf(leaf) => leaf.reads_props(),
            Node::All => false,
        }
    }
}

impl Leaf {
    /// Whether the term is answered from the properties read from file contents.
    fn reads_props(&self) -> bool {
        match self {
            Leaf::PropNum(..) | Leaf::DateTaken(_) | Leaf::PropDate(..) | Leaf::Dimensions(..) => true,
            Leaf::Text { target, .. }
            | Leaf::TextAccents { target, .. }
            | Leaf::TextStripped { target, .. } => {
                matches!(target, Target::Prop(_))
            }
            _ => false,
        }
    }
}

/// Properties read at search time, by entry, for `from-disk:`.
struct DiskProps(std::collections::HashMap<u32, Props>);

impl PropSource for DiskProps {
    fn matching(&self, test: &(dyn Fn(u32, PropsRef<'_>) -> bool + Sync)) -> Vec<u32> {
        self.0.iter().filter(|(id, p)| test(**id, (*p).into())).map(|(&id, _)| id).collect()
    }
    fn get(&self, id: u32) -> Option<PropsRef<'_>> {
        self.0.get(&id).map(PropsRef::from)
    }
}

/// The search functions that Windows' property system answers, by their folded names.
/// The ones of those the Linux service answers itself (`ContentSource::shell`): the machine's name, and media tags read
/// from the file when the search runs. The others are Windows features with no counterpart (cloud and offline files,
/// sharing) or have no reader here yet.
const LINUX_SHELL: &[&str] = &["computer", "subtitle", "partofacompilation"];

/// A property-system function this platform answers.
fn shell_function_here(name: &str) -> Option<(&'static str, ShellFiles, char)> {
    shell_function(name).filter(|_| cfg!(windows) || LINUX_SHELL.contains(&name))
}

fn shell_function(name: &str) -> Option<(&'static str, ShellFiles, char)> {
    Some(match name {
        "status" => ("System.StorageProviderUIStatus", ShellFiles::All, 't'),
        "offlinestatus" => ("System.OfflineStatus", ShellFiles::All, 't'),
        "offlineavailability" => ("System.OfflineAvailability", ShellFiles::All, 't'),
        "computer" => ("System.ComputerName", ShellFiles::All, 't'),
        "sharedwith" => ("System.SharedWith", ShellFiles::All, 't'),
        "language" => ("System.Language", ShellFiles::Programs, 't'),
        "subtitle" => ("System.Media.SubTitle", ShellFiles::Media, 't'),
        "parentalratingreason" => ("System.ParentalRatingReason", ShellFiles::Media, 't'),
        "partofacompilation" => ("System.Music.IsCompilation", ShellFiles::Media, 'b'),
        "protected" => ("System.DRM.IsProtected", ShellFiles::Media, 'b'),
        "dateacquired" => ("System.DateAcquired", ShellFiles::Pictures, 'd'),
        "rating" => ("System.Rating", ShellFiles::Rated, 'r'),
        "people" => ("System.Photo.PeopleNames", ShellFiles::Pictures, 't'),
        _ => return None,
    })
}

#[derive(Debug)]
enum Leaf {
    /// `folded`: the matcher was built from folded text and is matched against folded names.
    Text {
        target: Target,
        matcher: Matcher,
        folded: bool,
    },
    /// Matches names (or whole paths) with their accents but not their case: the second half of a `diacritics:` term,
    /// after the accent-ignoring match has narrowed the entries.
    TextAccents {
        target: Target,
        matcher: Matcher,
        /// The other way round: case kept and accents dropped, for a search that matches case but not diacritics.
        keep_case: bool,
    },
    /// Matches names (or full paths) with punctuation and/or white-space taken out of them.
    TextStripped {
        target: Target,
        matcher: Matcher,
        punctuation: bool,
        whitespace: bool,
        folded: bool,
    },
    /// File extension is one of these (folded). `contains` selects `extension:` semantics.
    Extension {
        list: Vec<Vec<u8>>,
        contains: bool,
        /// The list is folded, so it is compared with folded names.
        folded: bool,
    },
    Size(Cmp),
    /// Bytes taken on disk, looked up when the search runs.
    DiskSize(Cmp),
    /// How many names the file has, looked up when the search runs.
    HardLinks(Cmp),
    /// Any name of the file contains this text (folded, so lower case unless `case:`): `hard-link-filenames:`.
    HardLinkNames(Vec<u8>, bool),
    /// The file's number on its file system (the inode), looked up when the search runs; folders have one too.
    FileId(Cmp),
    /// How often the caller opened the entry from the program, and when last.
    RunCount(Cmp),
    DateRun(Cmp),
    /// The number of the folder the entry is in.
    ParentFileId(Cmp),
    /// A number read from the file's contents.
    PropNum(PropNum, Cmp),
    /// When a photo was taken.
    DateTaken(Cmp),
    /// A date read from a media tag: the encoded or the released date.
    PropDate(PropDate, Cmp),
    /// Width and height both within their ranges.
    Dimensions(Cmp, Cmp),
    /// A date compared as a whole: modified, created, accessed or changed.
    Time(TimeField, Cmp),
    /// One part of a date, in the local time zone: its year, month, hour and so on.
    TimePart {
        field: TimeField,
        part: TimePart,
        zone: Zone,
        cmp: Cmp,
    },
    /// Has all of these Windows attribute bits.
    Attributes(u32),
    /// `offline:` (true) or `online:` (false): whether Windows marks the entry's content as not on this disk.
    Offline(bool),
    /// Owned by one of these users (ids).
    Owner(Vec<u32>),
    NameLength {
        cmp: Cmp,
        path: bool,
    },
    Depth(Cmp),
    Parent {
        path: Vec<u8>,
        exact: bool,
    },
    InFolder {
        path: Vec<u8>,
        exact: bool,
    },
    Folder(bool),
    /// Folders with a child (file, folder, or both) matching `inner`.
    Child {
        inner: Box<Node>,
        files: bool,
        folders: bool,
        /// Anywhere below, not only directly inside.
        all: bool,
    },
    /// Entries with a sibling (a file or folder in the same parent folder) matching `inner`.
    Sibling {
        inner: Box<Node>,
        /// Whether a sibling file counts, and whether a sibling folder counts.
        files: bool,
        folders: bool,
    },
    /// `sibling:` with a `$...:` substitution: the name differs per entry, so it is expanded and
    /// looked for among the entry's siblings when the search runs.
    SiblingText {
        value: Template,
        case: bool,
        files: bool,
        folders: bool,
    },
    /// `name:`, `stem:` or `parent-name:` with a `$...:` substitution (`stem:$extension:`): the text looked for
    /// differs per entry, so it is expanded for each and looked for in its name, stem or parent's name.
    TemplateText {
        target: Target,
        value: Template,
        case: bool,
    },
    /// A file or folder with the expanded value's name exists (`exists:`, `file-exists:`,
    /// `folder-exists:`).
    Exists {
        value: Template,
        /// Match case and diacritics.
        case: bool,
        files: bool,
        folders: bool,
    },
    /// Folders whose number of child files and/or folders satisfies `cmp`.
    Count {
        files: bool,
        folders: bool,
        /// Everything below, not only what is directly inside.
        all: bool,
        cmp: Cmp,
    },
    Root,
    /// Entries that share the given properties with others among the other terms' results
    /// (`dupe:`), the first of each such group (`distinct:`), or those that share with none
    /// (`unique:`).
    Group {
        kind: Grouping,
        props: Vec<DupeProp>,
        exact: bool,
    },
    /// A capture group of the search's `regex:` term (`regular-expression-match1:`; 0 is the whole match).
    RegexMatch {
        group: usize,
        matcher: Matcher,
        folded: bool,
    },
    /// A text value or name compared as a number (`to-integer:`, `to-number:`).
    NumberText {
        target: Target,
        cmp: NumberCmp,
        integer: bool,
        /// Read as hexadecimal (`hex-to-number:`), with or without `0x`.
        hex: bool,
    },
    /// The number of entries a container file lists (`container-file-count:`).
    ContainerCount(Cmp),
    /// Any name inside a container file contains one of these needles (folded unless `case`).
    ContainerNames(Vec<Vec<u8>>, bool),
    /// The number of alternate data streams a file has (`alternate-data-stream-count:`).
    StreamCount(Cmp),
    /// `date-deleted:`: when a file in the Recycle Bin was deleted, from the `$I` file beside its `$R` file.
    DateDeleted(Cmp),
    /// A function Everything's manual does not have.
    Extra(extra::Extra),
    /// One of those that reads the file.
    Bytes(extra::BytesTest),
    /// A search function Windows' property system answers.
    Shell(Shell),
    /// A property term answered from the files themselves, read at search time (`from-disk:`).
    FromDisk(Box<Leaf>),
    /// `owner:` on Windows: the owner's account name (`PC\user`) contains one of these needles (folded unless `case`),
    /// asked of the file system for each entry the search reaches.
    OwnerName(Vec<Vec<u8>>, bool),
    /// `type:` on Windows: the type Explorer shows (`Text Document`) contains one of these needles (folded unless
    /// `case`).
    TypeName(Vec<Vec<u8>>, bool),
    /// `is-running:` on Windows: the file is the program of a running process.
    Running,
    /// `system-index:` on Windows: the Windows Search index has the entry for this query (Advanced Query Syntax).
    SystemIndex(String),
    /// Files whose contents hold this text (`content:`).
    Content(Needle),
    /// `each-line:content:<a b>`: files with a line on which the group's content terms hold together.
    ContentLines(Box<LineTest>),
    /// Files whose contents have this hash (`sha256:`).
    Digest(Algo, Vec<u8>),
    /// Hexadecimal digits somewhere in the hash.
    DigestPart(Algo, String),
    /// `dupe-count:`, `dupe-min:`, `dupe-max:` and `dupe-from:`, which refine a `dupe:` in the same search.
    DupeOption(DupeOpt),
    /// `count:`, `max-threads:` and the `folders-first:` functions: how the results are given. They match everything.
    ResultOption(ResultOpt),
}

#[derive(Debug, Clone, Copy)]
enum ResultOpt {
    Count(usize),
    Threads(u32),
    Folders(FoldersFirst),
}

/// Where folders go among the files (`folders-first:`, `no-folders-first:`, `folders-first-ascending:`,
/// `folders-first-descending:`): before them always, never (after them), or only when the order is ascending or
/// descending.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum FoldersFirst {
    Always,
    Never,
    Ascending,
    Descending,
}

impl FoldersFirst {
    /// Whether folders go first in an order that is `descending` or not.
    pub fn first(self, descending: bool) -> bool {
        match self {
            FoldersFirst::Always => true,
            FoldersFirst::Never => false,
            FoldersFirst::Ascending => !descending,
            FoldersFirst::Descending => descending,
        }
    }
}

/// How a search's results are to be given, from the functions in it that say so; the last of each kind counts.
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub struct ResultOptions {
    /// `count:`: at most this many results, the first in their order.
    pub count: Option<usize>,
    /// `max-threads:`: the most threads this search may use; 0 is one per processor.
    pub threads: Option<u32>,
    pub folders: Option<FoldersFirst>,
}

impl ResultOptions {
    pub fn any(&self) -> bool {
        self.count.is_some() || self.folders.is_some()
    }
}

/// A `$property-name:` or `$0:`-`$9:` substitution in an `exists:` or `sibling:` value.
#[derive(Debug, Clone, Copy)]
enum Substitution {
    Name,
    Stem,
    Extension,
    Path,
    FullPath,
    ParentName,
    Capture(u8),
}

/// A value split into plain text and substitutions; the substitutions are filled in for each entry.
#[derive(Debug)]
enum TemplatePart {
    Text(String),
    Sub(Substitution),
}

#[derive(Debug)]
struct Template {
    parts: Vec<TemplatePart>,
}

impl Template {
    /// `substitute`: whether `$name:` is a substitution (`no-substitute:` turns it off).
    fn parse(value: &str, substitute: bool) -> Self {
        if !substitute {
            return Template { parts: vec![TemplatePart::Text(value.to_owned())] };
        }
        let bytes = value.as_bytes();
        let mut parts = Vec::new();
        let mut start = 0;
        let mut i = 0;
        while i < bytes.len() {
            if bytes[i] == b'$'
                && let Some(end) = value[i + 1..].find(':')
            {
                let stop = i + 1 + end;
                if let Some(sub) = substitution(&value[i + 1..stop]) {
                    if start < i {
                        parts.push(TemplatePart::Text(value[start..i].to_owned()));
                    }
                    parts.push(TemplatePart::Sub(sub));
                    i = stop + 1;
                    start = i;
                    continue;
                }
            }
            i += 1;
        }
        if start < value.len() || parts.is_empty() {
            parts.push(TemplatePart::Text(value[start..].to_owned()));
        }
        Template { parts }
    }

    /// Whether the value is plain text, which keeps the old, faster path for `sibling:`.
    fn is_literal(&self) -> bool {
        !self.parts.iter().any(|part| matches!(part, TemplatePart::Sub(_)))
    }

    fn has_wildcard(&self) -> bool {
        self.parts.iter().any(|part| matches!(part, TemplatePart::Text(text) if text.contains(['*', '?'])))
    }

    fn uses_captures(&self) -> bool {
        self.parts.iter().any(|part| matches!(part, TemplatePart::Sub(Substitution::Capture(_))))
    }

    /// Folded text every name that the expanded value matches has in it, whatever is filled in. `in_folder`: the value may
    /// be a path, of which only the last part is a name.
    fn fixed_text(&self, in_folder: bool) -> Vec<Vec<u8>> {
        let mut out = Vec::new();
        for part in self.parts.iter().rev() {
            match part {
                TemplatePart::Text(text) => {
                    let slash = if in_folder { text.rfind(['/', '\\']) } else { None };
                    let name = &text[slash.map_or(0, |at| at + 1)..];
                    let pieces = name.split(['*', '?']).map(|piece| {
                        // Only these ends are folded the same whatever stands next to them.
                        fold(piece.trim_matches(|c: char| !c.is_ascii()).as_bytes())
                    });
                    out.extend(pieces.filter(|piece| !piece.is_empty()));
                    if slash.is_some() {
                        break;
                    }
                }
                // These may end the folder part themselves.
                TemplatePart::Sub(Substitution::Path | Substitution::FullPath | Substitution::Capture(_))
                    if in_folder =>
                {
                    break;
                }
                TemplatePart::Sub(_) => {}
            }
        }
        out
    }
}

/// The substitution a `$...:` names, if it is one this engine knows. Unknown ones stay plain text.
fn substitution(name: &str) -> Option<Substitution> {
    let plain = name.to_ascii_lowercase().replace('-', "");
    Some(match plain.as_str() {
        "name" => Substitution::Name,
        "stem" => Substitution::Stem,
        "ext" | "extension" => Substitution::Extension,
        "path" => Substitution::Path,
        "fullpath" => Substitution::FullPath,
        "parentname" => Substitution::ParentName,
        _ => {
            let bytes = plain.as_bytes();
            return (bytes.len() == 1 && bytes[0].is_ascii_digit())
                .then(|| Substitution::Capture(bytes[0] - b'0'));
        }
    })
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum Grouping {
    Dupe,
    Distinct,
    Unique,
}

#[derive(Debug)]
enum DupeOpt {
    /// Show at most this many entries of each group.
    Count(usize),
    Min(usize),
    Max(usize),
    /// `distinct-sort:`: the entry of each group that sorts first on these keys (true: descending) is the one shown.
    DistinctSort(Vec<(crate::SortKey, bool)>),
    /// Only groups with an entry in this folder or below. A pattern with wildcards matches folder paths.
    From {
        path: Vec<u8>,
        pattern: Option<Regex>,
        exact: bool,
    },
}

/// What a grouping search may do besides finding groups.
#[derive(Default)]
struct GroupOptions {
    count: Option<usize>,
    min: usize,
    max: Option<usize>,
    from: Option<Bits>,
    sort: Vec<(crate::SortKey, bool)>,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum DupeProp {
    Name,
    Attributes,
    Stem,
    Extension,
    Size,
    Time(TimeField),
    /// The folder an entry is in.
    Path,
    /// The hash of the file's contents.
    Digest(Algo),
}

/// A value that `to-string:` compares as text.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum Shown {
    Time(TimeField),
    Size,
    Num(PropNum),
    Date(PropDate),
    DateTaken,
}

/// The value a function names, for `to-string:`.
fn shown_of(name: &str) -> Option<Shown> {
    if let Some((field, None)) = time_function(name) {
        return Some(Shown::Time(field));
    }
    Some(match name {
        "size" => Shown::Size,
        "datetaken" => Shown::DateTaken,
        "dateencoded" | "datemediacreated" => Shown::Date(PropDate::Encoded),
        "datereleased" => Shown::Date(PropDate::Released),
        "digitalsignaturetimestamp" => Shown::Date(PropDate::Signature),
        "datecontentcreated" | "contentcreated" => Shown::Date(PropDate::ContentCreated),
        "dateprinted" => Shown::Date(PropDate::Printed),
        "datesaved" => Shown::Date(PropDate::Saved),
        "datesent" => Shown::Date(PropDate::Sent),
        "datereceived" => Shown::Date(PropDate::Received),
        other => Shown::Num(prop_num(other)?),
    })
}

/// Which of an entry's dates a search looks at.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum TimeField {
    Modified,
    Created,
    Accessed,
    Changed,
    /// When this index last added or changed the entry.
    Recent,
}

/// The piece of a date that `date-modified-year:` and its relatives compare.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum TimePart {
    Day,
    DayOfWeek,
    Hour,
    Month,
    TimeOfDay,
    Year,
    /// What is left of a date once its first 1, 2 or 3 fields are `*` (`*-02`, `*-*-*T9:00`), as one number in
    /// milliseconds: month, day and time of day; day and time; or the time of day.
    Within(u8),
}

/// A closed interval on a number line, optionally inverted.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
struct Cmp {
    lo: Option<i128>,
    hi: Option<i128>,
    negate: bool,
}

impl Cmp {
    fn holds(&self, v: i128) -> bool {
        (self.lo.is_none_or(|l| v >= l) && self.hi.is_none_or(|h| v <= h)) != self.negate
    }
}

/// A comparison of a real number, for `to-integer:` and `to-number:`.
#[derive(Debug, Clone, Copy)]
struct NumberCmp {
    lo: Option<f64>,
    hi: Option<f64>,
    lo_inclusive: bool,
    hi_inclusive: bool,
    negate: bool,
}

impl NumberCmp {
    fn holds(&self, v: f64) -> bool {
        let above = self.lo.is_none_or(|l| if self.lo_inclusive { v >= l } else { v > l });
        let below = self.hi.is_none_or(|h| if self.hi_inclusive { v <= h } else { v < h });
        (above && below) != self.negate
    }
}

/// Whether every hit of `new` is a hit of `old`, seen from the text alone: `new` is `old` with conjunctive terms added
/// before it, after it or between two of its terms (a filter switched for one that adds to it: `F1 text` to
/// `F1 more text`). Text with `|`, `OR`, groups or quotes where the terms are added, and the functions whose hits depend
/// on the other hits (`count:`, `dupe:`, `distinct:`, `unique:`), never count.
pub fn refines(old: &str, new: &str) -> bool {
    // A group opens with `<` at the start of a term and closes with `>` at its end (`size:>1mb` is a comparison).
    fn plain(text: &str) -> bool {
        !text.contains('|')
            && !text.split_whitespace().any(|t| {
                t.eq_ignore_ascii_case("or") || t.trim_start_matches('!').starts_with('<') || t.ends_with('>')
            })
    }
    // Functions that look at other entries than the one tested (its siblings, children, a file it names, the rest of
    // its group): searched within the last hits only, they would miss those entries.
    fn set_wide(text: &str) -> bool {
        let lower = text.to_lowercase().replace('-', "");
        [
            "count:",
            "dupe",
            "distinct:",
            "unique:",
            "sibling",
            "exists:",
            "child",
            "descendant",
            "empty:",
            "parent",
            "ancestor",
            "frequency:",
        ]
        .iter()
        .any(|f| lower.contains(f))
    }
    if old.trim().is_empty() || new.len() <= old.len() || set_wide(old) || set_wide(new) {
        return false;
    }
    let added = |rest: &str| plain(rest) && rest.matches('"').count().is_multiple_of(2);
    if new.strip_prefix(old).is_some_and(|rest| rest.starts_with(char::is_whitespace) && added(rest))
        || new.strip_suffix(old).is_some_and(|rest| rest.ends_with(char::is_whitespace) && added(rest))
    {
        return true;
    }
    // Between two terms: only when the old text has nothing that joins its terms other than AND.
    if !plain(old) || old.contains('"') {
        return false;
    }
    old.char_indices().filter(|&(_, c)| c.is_whitespace()).any(|(at, _)| {
        let (head, tail) = old.split_at(at);
        new.len() > head.len() + tail.len()
            && new.starts_with(head)
            && new.ends_with(tail)
            && !head.trim().is_empty()
            && {
                let middle = &new[head.len()..new.len() - tail.len()];
                middle.starts_with(char::is_whitespace) && !middle.trim().is_empty() && added(middle)
            }
    })
}

/// Whether a search for `text` reads files (`content:`, `sha256:`, `size-on-disk:`), which takes long. A search that is
/// wrong reads none.
pub fn reads_files(text: &str, opts: &QueryOptions) -> bool {
    Parser::new(text, opts).top().is_ok_and(|tree| tree.reads_files())
}

/// How the results of `text` are to be given (`count:`,`max-threads:`, the `folders-first:` functions), from the
/// terms of the search as a whole: one inside a group or an OR does not count.
pub fn result_options(text: &str, opts: &QueryOptions) -> Result<ResultOptions, QueryError> {
    let mut parser = Parser::new(text, opts);
    let tree = parser.top()?;
    let mut out = ResultOptions::default();
    let items: &[Node] = match &tree {
        Node::And(items) => items,
        other => std::slice::from_ref(other),
    };
    for item in items {
        if let Node::Leaf(Leaf::ResultOption(option)) = item {
            match *option {
                ResultOpt::Count(n) => out.count = Some(n),
                ResultOpt::Threads(n) => out.threads = Some(n),
                ResultOpt::Folders(f) => out.folders = Some(f),
            }
        }
    }
    Ok(out)
}

// These tests spell paths with `/`, as the index on Unix has them. The search language on Windows (`\\`
// separators, drive roots) has not been worked on yet, so they run on Unix only.
#[cfg(test)]
mod tests;

#[cfg(test)]
mod content_excerpt_tests {
    use super::*;
    #[test]
    fn excerpts_only_use_positive_content_terms_and_deduplicate() {
        let bytes = b"alpha beta\nalpha\nbeta";
        let opts = QueryOptions::default();
        let lines = content_line_matches("content:alpha | content:beta", &opts, bytes, 200).unwrap();
        assert_eq!(lines.iter().map(|l| l.number).collect::<Vec<_>>(), [1, 2, 3]);
        assert!(content_line_matches("!content:alpha", &opts, bytes, 200).unwrap().is_empty());
        assert!(content_line_matches("child:content:alpha", &opts, bytes, 200).unwrap().is_empty());
        assert!(content_line_matches("name:alpha", &opts, bytes, 200).unwrap().is_empty());
        assert_eq!(content_line_matches("!!content:alpha", &opts, bytes, 200).unwrap().len(), 2);
        assert!(content_line_matches("regex:content:\"(\"", &opts, bytes, 200).is_err());
    }
}

#[cfg(all(test, unix))]
mod unix_path_tests {
    use super::*;
    use crate::{FLAG_DIR, IndexBuilder, NO_PARENT};

    #[test]
    fn name_never_becomes_a_path_search() {
        let mut builder = IndexBuilder::new();
        let root = builder.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
        let home = builder.push(b"home", root, 0, 0, FLAG_DIR).unwrap();
        let one = builder.push(b"one.txt", home, 1, 0, 0).unwrap();
        let index = builder.build();
        let opts = QueryOptions::default();
        assert_eq!(index.query("home/one", &opts).unwrap(), vec![one]);
        assert!(index.query("name:home/one", &opts).unwrap().is_empty());
        // With Match Path on, the plain text is looked for in the path, and what name: has still in the name.
        let in_path = QueryOptions { match_path: true, ..QueryOptions::default() };
        assert_eq!(index.query("home one", &in_path).unwrap(), vec![one]);
        assert!(index.query("name:home one", &in_path).unwrap().is_empty());
    }
}

#[cfg(all(test, windows))]
mod windows_path_tests {
    use super::*;
    use crate::{FLAG_DIR, IndexBuilder, NO_PARENT};

    #[test]
    fn name_never_becomes_a_path_search() {
        let mut builder = IndexBuilder::new();
        let drive = builder.push(b"C:/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
        builder.push(b"one.txt", drive, 1, 0, 0).unwrap();
        let index = builder.build();
        let opts = QueryOptions::default();
        assert_eq!(index.query("name:C:", &opts).unwrap(), vec![drive]);
        assert!(index.query("name:C:/Windows", &opts).unwrap().is_empty());
    }

    #[test]
    fn a_leading_double_separator_is_a_network_path() {
        let mut builder = IndexBuilder::new();
        let root = builder.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
        let windows = builder.push(b"Windows", root, 0, 0, FLAG_DIR).unwrap();
        let index = builder.build();
        let opts = QueryOptions::default();
        assert_eq!(index.query("/Windows", &opts).unwrap(), vec![windows]);
        assert!(index.query("\\\\Windows", &opts).unwrap().is_empty());
    }

    /// As Everything 1.5.0.1404a answers these with Match Path.
    #[cfg(windows)]
    #[test]
    fn patterns_for_paths_with_drives_and_backslashes() {
        let mut builder = IndexBuilder::new();
        let c = builder.push(b"C:/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
        builder.push(b"top.txt", c, 1, 0, 0).unwrap();
        let users = builder.push(b"Users", c, 0, 0, FLAG_DIR).unwrap();
        builder.push(b"notes.txt", users, 1, 0, 0).unwrap();
        let sub = builder.push(b"sub", users, 0, 0, FLAG_DIR).unwrap();
        builder.push(b"notes.txt", sub, 1, 0, 0).unwrap();
        let index = builder.build();
        let opts = QueryOptions { match_path: true, ..QueryOptions::default() };
        let found = |query: &str| -> Vec<String> {
            let mut v: Vec<String> = index
                .query(query, &opts)
                .unwrap()
                .iter()
                .map(|&id| index.path_lossy(id).replace('/', "\\"))
                .collect();
            v.sort();
            v
        };
        let (top, one, two) = (r"C:\top.txt", r"C:\Users\notes.txt", r"C:\Users\sub\notes.txt");
        assert_eq!(found("*.txt"), [one, two, top]);
        assert_eq!(found(r"C:\*.txt"), [top]);
        assert_eq!(found(r"c:\users\**.txt"), [one, two]);
        assert_eq!(found(r"sub\*.txt"), [two]);
        assert_eq!(found(r"\sub\*.txt"), [two]);
        assert!(found(r"\\sub\*.txt").is_empty());
        assert_eq!(found(r"*\notes.txt"), [one, two]);
    }

    fn found(index: &Index, query: &str) -> Vec<String> {
        let mut v: Vec<String> = index
            .query(query, &QueryOptions::default())
            .unwrap_or_else(|e| panic!("{query}: {e}"))
            .iter()
            .map(|&id| index.path_lossy(id).replace('\\', "/"))
            .collect();
        v.sort();
        v
    }

    fn want(list: &[&str]) -> Vec<String> {
        let mut v: Vec<String> = list.iter().map(|s| (*s).to_owned()).collect();
        v.sort();
        v
    }

    /// `exists:` and substituted `sibling:` with drive roots: a relative target beside each item, an
    /// absolute target whose path came from a regex capture, a subfolder, and the manual's sibling example.
    #[test]
    fn exists_and_sibling_substitution_with_drive_paths() {
        let mut builder = IndexBuilder::new();
        let c = builder.push(b"C:/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
        let media = builder.push(b"media", c, 0, 0, FLAG_DIR).unwrap();
        builder.push(b"a.jpg", media, 1, 0, 0).unwrap();
        builder.push(b"a.pdf", media, 2, 0, 0).unwrap();
        builder.push(b"photo.jpg", media, 3, 0, 0).unwrap();
        builder.push(b"photo.pdf", media, 4, 0, 0).unwrap();
        builder.push(b"other.jpg", media, 5, 0, 0).unwrap();
        builder.push(b"Case.JPG", media, 6, 0, 0).unwrap();
        builder.push(b"Case.PDF", media, 7, 0, 0).unwrap();
        builder.push(b"lower.jpg", media, 8, 0, 0).unwrap();
        builder.push(b"LOWER.PDF", media, 9, 0, 0).unwrap();
        builder.push(b"exact.jpg", media, 10, 0, 0).unwrap();
        builder.push(b"exact.pdf", media, 11, 0, 0).unwrap();
        builder.push(b"clip.mp3", media, 12, 0, 0).unwrap();
        builder.push(b"media.txt", media, 21, 0, 0).unwrap();
        let sub = builder.push(b"sub", media, 0, 0, FLAG_DIR).unwrap();
        builder.push(b"photo.txt", sub, 13, 0, 0).unwrap();
        let accents = builder.push(b"accents", c, 0, 0, FLAG_DIR).unwrap();
        builder.push("Ä.jpeg".as_bytes(), accents, 14, 0, 0).unwrap();
        builder.push(b"a.pdf", accents, 15, 0, 0).unwrap();
        let docs = builder.push(b"docs", c, 0, 0, FLAG_DIR).unwrap();
        builder.push(b"Album", docs, 0, 0, FLAG_DIR).unwrap();
        builder.push(b"Album.zip", docs, 16, 0, 0).unwrap();
        builder.push(b"Twin", docs, 0, 0, FLAG_DIR).unwrap();
        builder.push(b"Twin.zip", docs, 0, 0, FLAG_DIR).unwrap();
        builder.push(b"NoZip", docs, 0, 0, FLAG_DIR).unwrap();
        let music = builder.push(b"music", c, 0, 0, FLAG_DIR).unwrap();
        builder.push(b"song.mp3", music, 17, 0, 0).unwrap();
        builder.push(b"song.txt", music, 18, 0, 0).unwrap();
        builder.push(b"alone.mp3", music, 19, 0, 0).unwrap();
        let e = builder.push(b"E:/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
        let backup = builder.push(b"Backup", e, 0, 0, FLAG_DIR).unwrap();
        let backup_media = builder.push(b"media", backup, 0, 0, FLAG_DIR).unwrap();
        builder.push(b"clip.mp3", backup_media, 20, 0, 0).unwrap();
        let index = builder.build();

        assert_eq!(
            found(&index, "infolder:C:/media *.jpg exists:$stem:.pdf"),
            want(&[
                "C:/media/a.jpg",
                "C:/media/Case.JPG",
                "C:/media/exact.jpg",
                "C:/media/lower.jpg",
                "C:/media/photo.jpg"
            ])
        );
        assert_eq!(
            found(&index, "infolder:C:/media case:*.jpg case:exists:$stem:.pdf"),
            want(&["C:/media/a.jpg", "C:/media/exact.jpg", "C:/media/photo.jpg"])
        );
        assert_eq!(
            found(&index, "infolder:C:/accents *.jpeg exists:$stem:.pdf"),
            want(&["C:/accents/Ä.jpeg"])
        );
        assert!(found(&index, "infolder:C:/accents case:*.jpeg case:exists:$stem:.pdf").is_empty());
        assert_eq!(
            found(&index, "infolder:C:/media *.jpg exists:$stem:.p?f"),
            want(&[
                "C:/media/a.jpg",
                "C:/media/Case.JPG",
                "C:/media/exact.jpg",
                "C:/media/lower.jpg",
                "C:/media/photo.jpg"
            ])
        );
        assert_eq!(
            found(&index, "infolder:C:/docs folder: exists:$stem:.zip"),
            want(&["C:/docs/Album", "C:/docs/Twin"])
        );
        assert_eq!(
            found(&index, "infolder:C:/docs folder: file-exists:$stem:.zip"),
            want(&["C:/docs/Album"])
        );
        assert_eq!(
            found(&index, "infolder:C:/docs folder: folder-exists:$stem:.zip"),
            want(&["C:/docs/Twin"])
        );
        assert!(found(&index, "infolder:C:/media *.jpg exists:$stem:.missing").is_empty());
        let jpgs = want(&[
            "C:/media/a.jpg",
            "C:/media/Case.JPG",
            "C:/media/exact.jpg",
            "C:/media/lower.jpg",
            "C:/media/other.jpg",
            "C:/media/photo.jpg",
        ]);
        assert_eq!(found(&index, "infolder:C:/media *.jpg exists:photo.pdf"), jpgs);
        assert_eq!(
            found(&index, "infolder:C:/media *.jpg exists:$path:/$name:"),
            found(&index, "infolder:C:/media *.jpg")
        );
        assert_eq!(
            found(&index, "infolder:C:/media *.jpg exists:$stem:.$extension:"),
            found(&index, "infolder:C:/media *.jpg")
        );
        assert_eq!(
            found(&index, "infolder:C:/media *.jpg exists:$full-path:"),
            found(&index, "infolder:C:/media *.jpg")
        );
        assert_eq!(
            found(&index, "infolder:C:/media *.jpg exists:$parent-name:.txt"),
            found(&index, "infolder:C:/media *.jpg")
        );
        assert_eq!(
            found(&index, "regex:^C:/media/(.*)$ exists:E:/Backup/media/$1:"),
            want(&["C:/media/clip.mp3"])
        );
        assert_eq!(
            found(&index, "infolder:C:/media *.jpg exists:sub\\$stem:.txt"),
            want(&["C:/media/photo.jpg"])
        );
        assert_eq!(
            found(&index, "infolder:C:/music regex:^(.*)\\.[^.]*$ sibling:$1:"),
            want(&["C:/music/song.mp3", "C:/music/song.txt"])
        );
    }
}
