//! Search functions of Everything 1.5 that its manual does not have (#152): their names, what they ask, and how they are
//! answered. What each does is from the voidtools forum (threads 9788, 10091 and 10176); the names those threads do not
//! explain are not here. `docs/SEARCH_NAMES.md` has the whole list.

use super::*;

/// The function or modifier, as the rest of the parser spells it, that `plain` (lower case, no dashes) is another name of.
pub(super) fn alias(plain: &str) -> Option<&'static str> {
    Some(match plain {
        "extlen" => "extensionlength",
        "stemlen" => "stemlength",
        "namelen" | "basenamelen" | "basenamelength" | "filenamelen" | "filenamelength" => "namelength",
        "fullpathlen" | "pathandnamelen" | "pathandnamelength" | "pathnamelen" | "pathnamelength" => {
            "fullpathlength"
        }
        "pathpartlen" | "locationlen" | "loclen" | "locationlength" => "pathpartlength",
        "basenameutf8bytelength"
        | "basenamelengthinutf8bytes"
        | "namelengthinutf8bytes"
        | "nameleninutf8bytes"
        | "nameutf8bytelength"
        | "filenameleninutf8bytes"
        | "filenamelengthinutf8bytes" => "utf8len",
        "fullpathutf8bytelength" | "pathandnameleninutf8bytes" | "pathandnamelengthinutf8bytes" => {
            "fullpathlengthinutf8bytes"
        }
        "pathpart" | "pp" | "loc" => "location",
        "folderdepth" => "depth",
        "comments" => "comment",
        "folderexist" => "folderexists",
        "fileexist" => "fileexists",
        "isdirectory" => "isfolder",
        "childname" => "child",
        "childfilename" => "childfile",
        "childfoldername" => "childfolder",
        "siblingname" => "sibling",
        "siblingfilename" => "siblingfile",
        "siblingfoldername" => "siblingfolder",
        "char" => "charrange",
        "bom" => "byteordermark",
        "plaintextlinecount" => "textplainlinecount",
        // Names no page of Everything's explains: they answer as these do in Everything 1.5
        // (docs/SEARCH_NAMES.md).
        "albumartists" => "albumartist",
        "contributingartist" | "contributingartists" => "artist",
        "archivefilecount" | "rarfilecount" | "zipfilecount" => "containerfilecount",
        "archivefilename" | "archivefilenames" | "containerfilename" | "rarfilename" | "rarfilenames"
        | "zipfilename" | "zipfilenames" => "containerfilenames",
        "daweekday" => "dateaccesseddayofweek",
        "datecreatedweekday" | "dcweekday" => "datecreateddayofweek",
        "datemodifiedweekday" | "dmweekday" => "datemodifieddayofweek",
        "dayaccessed" => "dateaccesseddate",
        "daycreated" => "datecreateddate",
        "daymodified" => "datemodifieddate",
        "timeaccessed" => "dateaccessedtime",
        "timecreated" => "datecreatedtime",
        "timemodified" => "datemodifiedtime",
        "finddupes" => "dupe",
        "nodupe" | "nodupes" => "distinct",
        "maxcount" => "count",
        "parentfullpath" => "location",
        "plaintextcontent" | "textplaincontent" => "content",
        "unicodecontent" | "wcharcontent" | "utf16lecontent" => "utf16content",
        "nofile" | "nofiles" => "folder",
        "nofolder" | "nofolders" => "file",
        // Modifiers.
        "hexnumber" | "hexnumberrange" => "hextonumber",
        "toint" => "tointeger",
        "removepunctuation" => "ignorepunctuation",
        "exact" => "wholefilename",
        "startswith" => "startwith",
        "endswith" => "endwith",
        "nodiac" | "nodiacritic" => "nodiacritics",
        "nowildcard" => "nowildcards",
        "nosubstitution" => "nosubstitute",
        "nostartswith" => "nostartwith",
        "noendswith" => "noendwith",
        "noignorews" => "noignorewhitespace",
        "nowhole" => "nowholefilename",
        "nopunctuation" => "nopunc",
        "nowhitespace" => "nows",
        _ => return None,
    })
}

/// The functions only this module knows, apart from the families `family` and `dupe_of` read.
const NAMES: &[&str] = &[
    "extensionlength",
    "stemlength",
    "pathpartlength",
    "utf8len",
    "fullpathlengthinutf8bytes",
    "siblingcount",
    "siblingfilecount",
    "siblingfoldercount",
    "childoccurrencecount",
    "descendantoccurrencecount",
    "extensionfrequency",
    "namefrequency",
    "sizefrequency",
    "totalchildsize",
    "totalsize",
    "charrange",
    "byteordermark",
    "validutf8",
    "isfolder",
    "textplainlinecount",
];

pub(super) fn is_function(plain: &str) -> bool {
    NAMES.contains(&plain)
        || QUIET.contains(&plain)
        || format_of(plain).is_some()
        || family(plain).is_some()
        || dupe_of(plain).is_some()
        || edge(plain).is_some()
}

/// Names whose value is for the window, or for how contents are read, and that find everything whatever it is.
const QUIET: &[&str] = &[
    "addcol",
    "addcolumn",
    "addcolumns",
    "addlayout",
    "columns",
    "layout",
    "removecolumn",
    "removecolumns",
    "removelayout",
    "thumbnails",
    "contentmaxsize",
    "contentmaxthreads",
    "contentoffset",
    "contentrange",
    "isindexed",
    "regexmatches",
    "regexmatches19",
    "regmatches19",
    "regularexpressionmatches",
    "regularexpressionmatches19",
];

/// `is-jpg:` and its like: the files that begin as that format does, whatever they are called.
fn format_of(plain: &str) -> Option<&'static str> {
    Some(match plain {
        "isbmp" => "image/bmp",
        "isgif" => "image/gif",
        "isico" => "image/x-icon",
        "isjpg" | "isjpeg" => "image/jpeg",
        "ispng" => "image/png",
        "istif" | "istiff" => "image/tiff",
        "iswebp" => "image/webp",
        _ => return None,
    })
}

/// Functions that leave what follows their colon as a word of the search.
pub(super) fn leaves_the_rest(plain: &str) -> bool {
    matches!(
        plain,
        "file"
            | "files"
            | "folder"
            | "folders"
            | "dir"
            | "foldersfirst"
            | "nofoldersfirst"
            | "foldersfirstascending"
            | "foldersfirstdescending"
    ) || format_of(plain).is_some()
}

/// Functions an entry can have no value for: `!value` finds those too, and `unknown` finds only them.
fn may_be_unknown(name: &str) -> bool {
    super::prop_num(name).is_some()
        || [
            "datetaken",
            "dateencoded",
            "datemediacreated",
            "datecontentcreated",
            "contentcreated",
            "dateprinted",
            "datesaved",
            "datesent",
            "datereceived",
            "datereleased",
            "digitalsignaturetimestamp",
            "datedeleted",
            "alternatedatastreamcount",
            "adscount",
            "containerfilecount",
            "sizeondisk",
            "dimensions",
        ]
        .contains(&name)
}

/// Whose value a function of a family asks about.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum Whose {
    Child { files: bool, folders: bool },
    Parent,
    Ancestor,
}

/// `child-size:`, `child-file-dm:`, `parent-size:`, `ancestor-attr:`: whose value, and the function that asks for it.
fn family(plain: &str) -> Option<(Whose, &'static str)> {
    let value = |rest: &str| {
        Some(match rest {
            "size" => "size",
            "attr" | "attrib" | "attribute" | "attributes" => "attributes",
            "dm" | "datemodified" => "datemodified",
            "dc" | "datecreated" => "datecreated",
            "da" | "dateaccessed" => "dateaccessed",
            "rc" | "daterecentlychanged" => "daterecentlychanged",
            "daterun" => "daterun",
            "runcount" => "runcount",
            _ => return None,
        })
    };
    if let Some(rest) = plain.strip_prefix("child") {
        let (whose, rest) = if let Some(rest) = rest.strip_prefix("file") {
            (Whose::Child { files: true, folders: false }, rest)
        } else if let Some(rest) = rest.strip_prefix("folder") {
            (Whose::Child { files: false, folders: true }, rest)
        } else {
            (Whose::Child { files: true, folders: true }, rest)
        };
        return Some((whose, value(rest)?));
    }
    if let Some(rest) = plain.strip_prefix("parent") {
        return value(rest)
            .filter(|f| ["size", "datemodified", "datecreated"].contains(f))
            .map(|f| (Whose::Parent, f));
    }
    let rest = plain.strip_prefix("ancestor")?;
    let function = match rest {
        "child" => "child",
        "childfile" => "childfile",
        "childfolder" => "childfolder",
        "sibling" => "sibling",
        "siblingfile" => "siblingfile",
        "siblingfolder" => "siblingfolder",
        _ => value(rest).filter(|&f| f == "attributes")?,
    };
    Some((Whose::Ancestor, function))
}

/// `size-dupe:`, `dupe-size:`: what `dupe:` is asked to compare.
fn dupe_of(plain: &str) -> Option<&'static str> {
    let what = plain.strip_prefix("dupe").or_else(|| plain.strip_suffix("dupe"))?;
    Some(match what {
        "name" => "name",
        "namepart" | "stem" => "stem",
        "path" => "path",
        "size" => "size",
        "attr" | "attrib" | "attribute" | "attributes" => "attributes",
        "dm" | "datemodified" => "dm",
        "dc" | "datecreated" => "dc",
        "da" | "dateaccessed" => "da",
        _ => return None,
    })
}

/// `first-4-bytes:`, `last-byte:`: how many bytes, and whether they are the last.
fn edge(plain: &str) -> Option<(usize, bool)> {
    let (rest, last) = match plain.strip_prefix("first") {
        Some(rest) => (rest, false),
        None => (plain.strip_prefix("last")?, true),
    };
    let count = rest.strip_suffix("bytes").or_else(|| rest.strip_suffix("byte"))?;
    let count = if count.is_empty() { 1 } else { count.parse::<usize>().ok()? };
    (count.is_power_of_two() && count <= 512).then_some((count, last))
}

/// Which length a term compares.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub(super) enum LengthOf {
    Name,
    Stem,
    Extension,
    /// The path without the name.
    Location,
    Path,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub(super) enum FrequencyOf {
    Name,
    Extension,
    Size,
}

/// A term answered from the index.
#[derive(Debug)]
pub(super) enum Extra {
    /// In characters, or in bytes of UTF-8.
    Length { of: LengthOf, bytes: bool, cmp: Cmp },
    /// Entries whose parent folder, or any folder above, matches `inner`.
    Above { inner: Box<Node>, any: bool },
    /// How many others are in the same folder.
    Siblings { files: bool, folders: bool, cmp: Cmp },
    /// How many of the entries in a folder (or anywhere below it) the search's `child:` (`descendant:`) terms find.
    Occurrences { below: bool, cmp: Cmp, of: Vec<Occurrence> },
    /// How many entries of the whole index have the same name, extension or size.
    Frequency { of: FrequencyOf, cmp: Cmp },
    /// The size of the files directly in a folder, together.
    ChildSize(Cmp),
    /// The name has a character in the range.
    Chars(Cmp),
}

/// One `child:` or `descendant:` term, as `Occurrences` counts it.
#[derive(Debug)]
pub(super) struct Occurrence {
    pub inner: Node,
    pub files: bool,
    pub folders: bool,
}

/// A `child:` or `descendant:` term as it was typed, kept until the whole search is read.
pub(super) struct ChildTerm {
    pub below: bool,
    pub files: bool,
    pub folders: bool,
    pub value: String,
    pub mods: Mods,
    pub case: bool,
}

/// A term that reads the file.
#[derive(Debug)]
pub(super) enum BytesTest {
    /// The first (or last) bytes, as hexadecimal digits, start (or end) with these.
    Edge {
        count: usize,
        last: bool,
        digits: String,
    },
    /// The mark at the start that says how the text is written.
    Mark(Vec<Vec<u8>>, bool),
    ValidUtf8(bool),
    Lines(Cmp),
}

/// A character as itself, in single quotes, or as its number (`0x1F600`, `65`).
fn parse_char(v: &str) -> Result<(i128, i128), QueryError> {
    let v = v.trim();
    let one = |v: &str| {
        let mut chars = v.chars();
        chars.next().filter(|_| chars.next().is_none())
    };
    let quoted = v.strip_prefix('\'').and_then(|v| v.strip_suffix('\'')).and_then(one);
    let hex = v.strip_prefix("0x").or_else(|| v.strip_prefix("0X"));
    let n = match (quoted, hex) {
        (Some(c), _) => Some(i128::from(u32::from(c))),
        (_, Some(hex)) => i128::from_str_radix(hex, 16).ok(),
        _ => v.parse().ok().or_else(|| one(v).map(|c| i128::from(u32::from(c)))),
    };
    n.map(|n| (n, n)).ok_or_else(|| QueryError(format!("`{v}` is not a character")))
}

impl Parser<'_> {
    /// The node of one of this module's functions; `None` for a name that is not one.
    pub(super) fn extra(
        &self,
        name: &str,
        value: &str,
        mods: Mods,
        case: bool,
    ) -> Result<Option<Node>, QueryError> {
        let count = || self.constraint(value, parse_count);
        let extra = |e| Ok(Some(Node::Leaf(Leaf::Extra(e))));
        let read = |t| Ok(Some(Node::Leaf(Leaf::Bytes(t))));
        let length = |of, bytes| extra(Extra::Length { of, bytes, cmp: count()? });
        match name {
            // A yes or no, as Everything reads it: anything that is not yes means the files.
            "isfolder" => {
                let yes = matches!(value.trim().to_ascii_lowercase().as_str(), "" | "1" | "yes" | "true");
                return Ok(Some(Node::Leaf(Leaf::Folder(yes))));
            }
            "extensionlength" => return length(LengthOf::Extension, false),
            "stemlength" => return length(LengthOf::Stem, false),
            "pathpartlength" => return length(LengthOf::Location, false),
            "utf8len" => return length(LengthOf::Name, true),
            "fullpathlengthinutf8bytes" => return length(LengthOf::Path, true),
            "siblingcount" | "siblingfilecount" | "siblingfoldercount" => {
                return extra(Extra::Siblings {
                    files: name != "siblingfoldercount",
                    folders: name != "siblingfilecount",
                    cmp: count()?,
                });
            }
            "childoccurrencecount" | "descendantoccurrencecount" => {
                let below = name.starts_with("descendant");
                return extra(Extra::Occurrences { below, cmp: count()?, of: Vec::new() });
            }
            "extensionfrequency" => {
                return extra(Extra::Frequency { of: FrequencyOf::Extension, cmp: count()? });
            }
            "namefrequency" => return extra(Extra::Frequency { of: FrequencyOf::Name, cmp: count()? }),
            "sizefrequency" => return extra(Extra::Frequency { of: FrequencyOf::Size, cmp: count()? }),
            "totalchildsize" => return extra(Extra::ChildSize(self.size_constraint(value, mods)?)),
            // A folder's size with everything below it, which is what `size:` compares for a folder.
            "totalsize" => {
                let size = self.build(Some("size"), value, mods)?;
                return Ok(Some(Node::And(vec![Node::Leaf(Leaf::Folder(true)), size])));
            }
            "charrange" => return extra(Extra::Chars(self.constraint(value, parse_char)?)),
            "byteordermark" => return read(BytesTest::Mark(name_needles(value, case), case)),
            "validutf8" => {
                let no = matches!(value.trim().to_ascii_lowercase().as_str(), "0" | "no" | "false");
                return read(BytesTest::ValidUtf8(!no));
            }
            "textplainlinecount" => return read(BytesTest::Lines(count()?)),
            _ => {}
        }
        if let Some((count, last)) = edge(name) {
            let digits: String =
                value.chars().filter(|c| !c.is_whitespace()).collect::<String>().to_ascii_lowercase();
            if digits.is_empty() || !digits.bytes().all(|b| b.is_ascii_hexdigit()) {
                return err(format!("`{name}:` needs hexadecimal digits"));
            }
            return read(BytesTest::Edge { count, last, digits });
        }
        if let Some(what) = dupe_of(name) {
            let props = if value.is_empty() { what.to_owned() } else { format!("{what};{value}") };
            return self.build(Some("dupe"), &props, mods).map(Some);
        }
        let Some((whose, function)) = family(name) else { return Ok(None) };
        let mut inner = self.build(Some(function), value, mods)?;
        // Everything leaves the hidden and system attributes of a volume's root out: every root has them.
        if whose == Whose::Ancestor
            && let Node::Leaf(Leaf::Attributes(mask)) = &inner
            && mask & (crate::attr::HIDDEN | crate::attr::SYSTEM) != 0
        {
            inner = Node::And(vec![inner, Node::Not(Box::new(Node::Leaf(Leaf::Root)))]);
        }
        let inner = Box::new(inner);
        match whose {
            Whose::Child { files, folders } => {
                Ok(Some(Node::Leaf(Leaf::Child { inner, files, folders, all: false })))
            }
            Whose::Parent => extra(Extra::Above { inner, any: false }),
            Whose::Ancestor => extra(Extra::Above { inner, any: true }),
        }
    }

    /// What Everything finds for an empty value, `!value` and `unknown` (asked of 1.5 itself, docs/parity/DIFFERENTIAL.md);
    /// `None` when the value is an ordinary one.
    pub(super) fn special_value(
        &self,
        name: &str,
        value: &str,
        mods: Mods,
    ) -> Result<Option<Node>, QueryError> {
        let v = value.trim();
        let not = |node| Ok(Some(Node::Not(Box::new(node))));
        if QUIET.contains(&name) {
            return Ok(Some(Node::All));
        }
        if let Some(mime) = format_of(name) {
            let mut all = vec![self.build(Some("filesignature"), mime, Mods::default())?];
            if !v.is_empty() {
                all.push(self.build(None, value, mods)?);
            }
            return Ok(Some(Node::And(all)));
        }
        if v.is_empty() {
            return match name {
                "ancestor" => Ok(Some(Node::All)),
                "filelist" => not(Node::All),
                "extension" => self
                    .build(Some("extensionlength"), ">0", Mods::default())
                    .map(|node| Some(Node::And(vec![Node::Leaf(Leaf::Folder(false)), node]))),
                "volumelabel"
                | "networkindexhost"
                | "filesignature"
                | "characterencoding"
                | "shortcuttarget"
                | "url"
                | "alternatedatastreamnames"
                | "adsnames"
                | "adsname" =>
                // (a `*` would stop at the `/` of a content type or URL)
                {
                    self.build(Some(name), ".", Mods { regex: true, ..mods }).map(Some)
                }
                _ => Ok(None),
            };
        }
        if !may_be_unknown(name) {
            return Ok(None);
        }
        if v.eq_ignore_ascii_case("unknown") {
            let known = if name == "dimensions" { "0x0..99999999x99999999" } else { ".." };
            return not(self.build(Some(name), known, mods)?);
        }
        match v.strip_prefix('!') {
            Some(other) => {
                let other = other.strip_prefix('=').unwrap_or(other);
                if other.trim().is_empty() {
                    return Ok(None);
                }
                not(self.build(Some(name), other, mods)?)
            }
            None => Ok(None),
        }
    }

    /// Gives the `child-occurrence-count:` terms the `child:` terms of the whole search to count.
    pub(super) fn fill_occurrences(&self, node: &mut Node) -> Result<(), QueryError> {
        match node {
            Node::And(items) | Node::Or(items) => {
                items.iter_mut().try_for_each(|item| self.fill_occurrences(item))
            }
            Node::Not(inner) => self.fill_occurrences(inner),
            Node::Leaf(Leaf::Extra(Extra::Occurrences { below, of, .. })) => {
                for term in self.children.borrow().iter().filter(|t| t.below == *below) {
                    of.push(Occurrence {
                        inner: self.text(Target::Name, &term.value, term.mods, term.case)?,
                        files: term.files,
                        folders: term.folders,
                    });
                }
                Ok(())
            }
            _ => Ok(()),
        }
    }
}

impl Extra {
    pub(super) fn reads_files(&self) -> bool {
        matches!(self, Extra::Above { inner, .. } if inner.reads_files())
    }
}

/// How many characters the bytes of UTF-8 are.
fn characters(text: &[u8]) -> usize {
    text.iter().filter(|&&b| b & 0xC0 != 0x80).count()
}

impl Context<'_> {
    pub(super) fn extra(&self, extra: &Extra) -> Bits {
        let idx = self.idx;
        match extra {
            Extra::Length { of, bytes, cmp } => {
                let holds =
                    |text: &[u8]| cmp.holds(if *bytes { text.len() } else { characters(text) } as i128);
                if matches!(of, LengthOf::Path | LengthOf::Location) {
                    let table = self.paths(false);
                    return self.par_bits(Vec::new, |buf, id| {
                        self.path_of(table, id, false, buf);
                        if *of == LengthOf::Path {
                            return holds(buf);
                        }
                        let end = buf.len() - idx.name(id).len();
                        // Without the separator before the name, but for the one that is the root.
                        holds(&buf[..if end > 1 { end - 1 } else { end }])
                    });
                }
                self.par_bits(
                    || (),
                    |_, id| {
                        let name = idx.name(id);
                        // A name that begins with its only dot is all extension.
                        let dot = name.iter().rposition(|&c| c == b'.').filter(|_| !idx.is_dir(id));
                        holds(match (of, dot) {
                            (LengthOf::Stem, Some(dot)) => &name[..dot],
                            (LengthOf::Extension, Some(dot)) => &name[dot + 1..],
                            (LengthOf::Extension, None) => &[],
                            _ => name,
                        })
                    },
                )
            }
            Extra::Above { inner, any } => {
                let mut matched = self.eval(inner);
                matched.and(self.seen());
                let mut out = Bits::zeros(self.n);
                // A folder comes before what is in it, so what is known of it is final by then.
                for id in 0..self.n as u32 {
                    let parent = idx.parent[id as usize];
                    if parent != NO_PARENT && (matched.has(parent) || (*any && out.has(parent))) {
                        out.set(id);
                    }
                }
                out
            }
            Extra::Siblings { files, folders, cmp } => {
                let (file_counts, folder_counts) = self.counts();
                self.par_bits(
                    || (),
                    |_, id| {
                        let parent = idx.parent[id as usize];
                        if parent == NO_PARENT {
                            return false;
                        }
                        let p = parent as usize;
                        let (own_file, own_folder) = (!idx.is_dir(id), idx.is_dir(id));
                        let files =
                            if *files { file_counts[p].saturating_sub(u32::from(own_file)) } else { 0 };
                        let folders =
                            if *folders { folder_counts[p].saturating_sub(u32::from(own_folder)) } else { 0 };
                        cmp.holds(i128::from(files) + i128::from(folders))
                    },
                )
            }
            Extra::Occurrences { below, cmp, of } => {
                let mut counts = vec![0u32; self.n];
                for term in of {
                    let mut matched = self.eval(&term.inner);
                    matched.and(self.seen());
                    for id in matched.ids() {
                        let parent = idx.parent[id as usize];
                        if parent != NO_PARENT && (if idx.is_dir(id) { term.folders } else { term.files }) {
                            counts[parent as usize] += 1;
                        }
                    }
                }
                if *below {
                    for id in (0..self.n).rev() {
                        let parent = idx.parent[id];
                        if parent != NO_PARENT {
                            counts[parent as usize] = counts[parent as usize].saturating_add(counts[id]);
                        }
                    }
                }
                self.par_bits(
                    || (),
                    |_, id| idx.is_dir(id) && self.opens(id) && cmp.holds(i128::from(counts[id as usize])),
                )
            }
            Extra::Frequency { of, cmp } => {
                let key = |id: u32| -> Option<Vec<u8>> {
                    let name = idx.name_folded(id);
                    match of {
                        _ if idx.is_dir(id) => None,
                        // Only the case does not count: `Straße` and `strasse` are two names.
                        FrequencyOf::Name => {
                            Some(String::from_utf8_lossy(idx.name(id)).to_lowercase().into_bytes())
                        }
                        FrequencyOf::Extension => {
                            let dot = name.iter().rposition(|&c| c == b'.');
                            Some(dot.map_or(Vec::new(), |d| name[d + 1..].to_vec()))
                        }
                        FrequencyOf::Size => (!idx.leaves_out(crate::SortKey::Size))
                            .then(|| idx.size(id).to_le_bytes().to_vec()),
                    }
                };
                let mut counts: std::collections::HashMap<Vec<u8>, u32> = std::collections::HashMap::new();
                for id in self.seen().ids() {
                    if let Some(key) = key(id) {
                        *counts.entry(key).or_default() += 1;
                    }
                }
                self.par_bits(
                    || (),
                    |_, id| {
                        key(id).is_some_and(|k| cmp.holds(i128::from(counts.get(&k).copied().unwrap_or(0))))
                    },
                )
            }
            Extra::ChildSize(cmp) => {
                // With sizes left out of the index there is nothing to add up, as for a folder's own size.
                if idx.leaves_out(crate::SortKey::Size) {
                    return Bits::zeros(self.n);
                }
                let mut sums = vec![0u64; self.n];
                for id in self.seen().ids() {
                    let parent = idx.parent[id as usize];
                    if parent != NO_PARENT && !idx.is_dir(id) {
                        sums[parent as usize] = sums[parent as usize].saturating_add(idx.size(id));
                    }
                }
                self.par_bits(
                    || (),
                    |_, id| idx.is_dir(id) && self.opens(id) && cmp.holds(i128::from(sums[id as usize])),
                )
            }
            Extra::Chars(cmp) => self.par_bits(
                || (),
                |_, id| {
                    String::from_utf8_lossy(idx.name(id)).chars().any(|c| cmp.holds(i128::from(u32::from(c))))
                },
            ),
        }
    }

    /// Whether the file `id` passes, read through `src`.
    pub(super) fn bytes_test(&self, src: &dyn ContentSource, id: u32, test: &BytesTest) -> bool {
        match test {
            BytesTest::Edge { count, last, digits } => {
                let bytes = if *last { src.tail(id, *count) } else { src.head(id, *count) };
                bytes.is_some_and(|bytes| {
                    let hex: String = bytes.iter().map(|b| format!("{b:02x}")).collect();
                    if *last { hex.ends_with(digits) } else { hex.starts_with(digits) }
                })
            }
            BytesTest::Mark(needles, case) => src.head(id, 3).is_some_and(|head| {
                let mark = match head.as_slice() {
                    [0xEF, 0xBB, 0xBF] => "UTF-8",
                    [0xFE, 0xFF, ..] => "UTF-16 (BE)",
                    [0xFF, 0xFE, ..] => "UTF-16 (LE)",
                    _ => "none",
                };
                name_matches(Some(mark.to_owned()), needles, *case)
            }),
            BytesTest::ValidUtf8(want) => src.text_facts(id).is_some_and(|facts| facts.utf8 == *want),
            BytesTest::Lines(cmp) => {
                src.text_facts(id).and_then(|facts| facts.lines).is_some_and(|n| cmp.holds(i128::from(n)))
            }
        }
    }
}
