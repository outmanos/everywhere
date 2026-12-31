//! Reading the text of a search into the expression tree.

use super::*;

pub(super) const MODIFIERS: [&str; 133] = [
    // Read by the window, or without an effect here: what follows them is searched as if they were not there.
    "alternaterowcolor",
    "noalternaterowcolor",
    "bookmarkssidebar",
    "nobookmarkssidebar",
    "details",
    "filterssidebar",
    "nofilterssidebar",
    "folderssidebar",
    "nofolderssidebar",
    "ontop",
    "noontop",
    "preview",
    "nopreview",
    "sortmix",
    "nosortmix",
    "sortascending",
    "sortdescending",
    "basename",
    "noascii",
    "noatof",
    "noatoi",
    "nobytestream",
    "noentire",
    "noexact",
    "nofilenamewildcard",
    "nofilenamewildcards",
    "nofileonly",
    "nofilesonly",
    "nofolderonly",
    "nofoldersonly",
    "noindexed",
    "nolen",
    "nopy",
    "nonindexed",
    "notindexed",
    "nodotall",
    "nomultiline",
    "noungreedy",
    "nofromdisk",
    "nohextonumber",
    "notonumber",
    "notointeger",
    "notostring",
    "noallstrings",
    "prefix",
    "noprefix",
    "suffix",
    "nosuffix",
    "startwith",
    "nostartwith",
    "endwith",
    "noendwith",
    "nopunc",
    "nows",
    "ignorepunctuation",
    "ignorepunc",
    "punc",
    "punctuation",
    "noignorepunctuation",
    "noignorepunc",
    "ignorewhitespace",
    "noignorewhitespace",
    "wholewords",
    "nowholewords",
    "dotall",
    "multiline",
    "ungreedy",
    "fastregex",
    "nofastregex",
    "diacritics",
    "nodiacritics",
    "whole",
    "case",
    "nocase",
    "path",
    "nopath",
    "wholeword",
    "ww",
    "nowholeword",
    "noww",
    "wholefilename",
    "wfn",
    "nowholefilename",
    "nowfn",
    "wildcards",
    "nowildcards",
    "regex",
    "noregex",
    "matchpath",
    "nomatchpath",
    "metric",
    "nometric",
    "tointeger",
    "tonumber",
    "tostring",
    "nosubstitute",
    "substitute",
    "#",
    "hextonumber",
    "starall",
    "nostarall",
    "nohighlight",
    "highlight",
    "soundex",
    "nosoundex",
    "pinyin",
    "nopinyin",
    "pinyinjian",
    "pinyinquan",
    "no!",
    "nonot",
    "noreorder",
    "reorder",
    "searchcurrentresults",
    "nosearchcurrentresults",
    "andprecedence",
    "orprecedence",
    "andfilter",
    "orfilter",
    "menubreak",
    "menuseparator",
    "multistring",
    "nomultistring",
    "allstrings",
    "binary",
    "nobinary",
    "hex",
    "nohex",
    "fromdisk",
    "eachline",
    "noeachline",
    "global",
    "noglobal",
];

/// Functions Everything has that this version cannot evaluate yet.
/// What a root carries for a whole volume or network index: its label, or the network index's host.
pub(super) fn root_text(idx: &Index, target: Target, id: u32) -> Option<&str> {
    if target == Target::NetworkIndexHost { idx.network_host(id) } else { idx.volume_label(id) }
}

pub(super) const UNSUPPORTED: &[&str] = &["dupes", "bitrate", "fsi", "childcountfromdisk"];

/// The characters `wholewords:` counts as part of a word, as Everything 1.5.0.1404a does: letters,
/// numbers, marks, format characters, private-use characters, the non-ASCII control characters and,
/// because its table only covers the BMP, every character outside it. Everything also ignores diacritics
/// before it looks for words, so marks rarely reach this test. White space, punctuation and symbols
/// separate words, and `_` is punctuation since Everything 1.5 (the
/// `filename_underscore_word_character` option, off by default). Measured against Everything with a
/// fixture that put every ASCII character and a sample of each Unicode class on both sides of a word; the
/// corner cases it could not settle are noted in the whole-word test below. Unassigned code points are
/// not in the class: the regular expression engine mis-handles them next to private-use ones, and no name
/// on any real file system holds one.
pub(super) const WORD_CHARS: &str = r"\p{L}\p{N}\p{M}\p{Cf}\p{Co}\x{80}-\x{9F}\x{10000}-\x{10FFFF}";

#[derive(Default, Clone, Copy)]
pub(super) struct Mods {
    pub(super) case: Option<bool>,
    pub(super) path: Option<bool>,
    pub(super) whole_word: bool,
    pub(super) whole_name: bool,
    /// Accents count (`diacritics:`): the default ignores them.
    pub(super) diacritics: bool,
    /// Start and end of words, start and end of the name, punctuation and white-space left out.
    pub(super) prefix: bool,
    pub(super) suffix: bool,
    pub(super) start_with: bool,
    pub(super) end_with: bool,
    pub(super) ignore_punctuation: bool,
    pub(super) ignore_whitespace: bool,
    /// Regular expression flags: `.` matches a new line, `^` and `$` match at lines, greedy and lazy swap.
    pub(super) dot_all: bool,
    pub(super) multi_line: bool,
    pub(super) ungreedy: bool,
    pub(super) wildcards: Option<bool>,
    /// Size literals in decimal units (`metric:`) instead of the JEDEC default.
    pub(super) metric: Option<bool>,
    /// Compare a text value as a number (`to-integer:`, `to-number:`).
    pub(super) to_integer: bool,
    pub(super) to_number: bool,
    /// The name or value read as a hexadecimal number (`hex-to-number:`).
    pub(super) hex_to_number: bool,
    pub(super) regex: bool,
    /// `*` matches `/` and `\` too (`star-all:`).
    pub(super) star_all: bool,
    /// Not marked in results (`no-highlight:`).
    pub(super) no_highlight: bool,
    /// Words compared by their sound (`soundex:`).
    pub(super) soundex: bool,
    /// Chinese characters matched by their Pinyin (`pinyin:`, `pinyin-quan:`), or its initials (`pinyin-jian:`).
    pub(super) pinyin: bool,
    pub(super) pinyin_initials: bool,
    /// `global:`: a regular expression's captures are every match's, not the first one's.
    pub(super) global: bool,
    /// The text is bytes: ASCII with `\x00`-`\xff` escapes (`binary:`), or hex digit pairs (`hex:`).
    pub(super) binary: bool,
    pub(super) hex: bool,
    /// A property value is a list of items matched one by one (`multi-string:`), or one string (`no-multi-string:`),
    /// and a search list `a;b` needs all its strings (`all-strings:`) instead of any.
    pub(super) multi_string: bool,
    pub(super) no_multi_string: bool,
    pub(super) all_strings: bool,
    /// Property terms read from the files at search time instead of the stored records (`from-disk:`).
    pub(super) from_disk: bool,
    /// A date or number function's value compared as the text it is shown as (`to-string:`).
    pub(super) to_string: bool,
    /// `$name:` in an `exists:` or `sibling:` value is literal text (`no-substitute:`).
    pub(super) no_substitute: bool,
}

pub(super) struct Parser<'a> {
    pub(super) s: Vec<char>,
    pub(super) i: usize,
    pub(super) opts: &'a QueryOptions,
    /// AND binds tighter than OR: the option, or `and-precedence:` / `or-precedence:` in the search.
    pub(super) and_over_or: bool,
    /// Parsing for the text to mark in results: terms with `no-highlight:` are left out.
    pub(super) highlighting: bool,
    /// Inside `content:<a b>`: what came before the group, put before each of its words.
    pub(super) prefix: Word,
    /// The patterns of the `global:regex:` terms, whose captures are taken from every match.
    pub(super) globals: std::cell::RefCell<Vec<String>>,
    /// How many calls of `term` are inside each other.
    pub(super) nested: usize,
    /// The backtracking expressions made, to see after the search whether one passed its limits.
    pub(super) backtracking: std::cell::RefCell<Vec<std::sync::Arc<Backtracking>>>,
    /// How many regular expressions the search has so far.
    pub(super) regexes: std::cell::Cell<usize>,
    /// The `child:` and `descendant:` terms read, for `child-occurrence-count:`.
    pub(super) children: std::cell::RefCell<Vec<extra::ChildTerm>>,
}

/// A word as typed, with quoted characters marked: operators and colons inside quotes are plain text.
pub(super) type Word = Vec<(char, bool)>;

/// Whether the last name of a word that ends in a colon takes text and no comparison: after `case:`, `file:` or `ext:` a
/// `<` opens a group and a `>` closes one.
fn after_modifier(word: &[(char, bool)]) -> bool {
    let Some((&(':', false), before)) = word.split_last() else { return false };
    let start = before.iter().rposition(|&c| c == (':', false)).map_or(0, |at| at + 1);
    let name: String =
        before[start..].iter().map(|&(c, _)| c.to_ascii_lowercase()).filter(|&c| c != '-').collect();
    // `to-number:>5` compares, and after `no!:` a `!` is text.
    let compares = matches!(&*name, "no!" | "nonot")
        || name.contains("tonumber")
        || name.contains("tointeger")
        || name == "#";
    MODIFIERS.contains(&name.as_str()) && !compares
        || matches!(&*name, "file" | "files" | "folder" | "folders" | "dir" | "ext")
}

impl<'a> Parser<'a> {
    pub(super) fn new(text: &str, opts: &'a QueryOptions) -> Self {
        let s: Vec<char> = text.chars().collect();
        let and_over_or = search_precedence(&s).unwrap_or(opts.and_over_or);
        Parser {
            s,
            i: 0,
            opts,
            and_over_or,
            highlighting: false,
            prefix: Vec::new(),
            globals: Default::default(),
            nested: 0,
            backtracking: Default::default(),
            regexes: Default::default(),
            children: Default::default(),
        }
    }

    /// How many bytes the next regular expression may take, and each thread for the states it goes through. The first few
    /// may take what they do anywhere else; all of a search together must not use up the service's memory.
    fn regex_room(&self) -> (usize, usize) {
        let n = self.regexes.get() + 1;
        self.regexes.set(n);
        ((40 << 20) / n.max(4), (8 << 20) / n.max(4))
    }

    pub(super) fn peek(&self) -> Option<char> {
        self.s.get(self.i).copied()
    }

    pub(super) fn skip_spaces(&mut self) {
        while self.peek().is_some_and(char::is_whitespace) {
            self.i += 1;
        }
    }

    /// Whether the unquoted word `word` (`AND`, `OR`, `NOT`) is here and is an operator, which it is only when the
    /// option says so.
    pub(super) fn operator_word(&self, word: &str) -> bool {
        if !self.opts.operator_words {
            return false;
        }
        let n = word.chars().count();
        self.s.len() >= self.i + n
            && self.s[self.i..self.i + n].iter().copied().eq(word.chars())
            && self.s.get(self.i + n).is_none_or(|c| c.is_whitespace())
    }

    /// Takes a `|` or an `OR` word if one is next.
    pub(super) fn take_or(&mut self) -> bool {
        if self.peek() == Some('|') {
            self.i += 1;
            true
        } else if self.operator_word("OR") {
            self.i += 2;
            true
        } else {
            false
        }
    }

    /// The search as typed. With regular expressions on for the whole search (the Search menu, `-regex`, the SDK's
    /// `Everything_SetRegex`), it is one regular expression and Everything's own syntax is off, as in Everything:
    /// `|`, spaces, quotes, `<` `>`, modifiers and functions are part of the pattern. Otherwise the search syntax.
    pub(super) fn top(&mut self) -> Result<Node, QueryError> {
        if self.opts.regex && self.s.iter().any(|c| !c.is_whitespace()) {
            let word: Word = self.s.iter().map(|&c| (c, true)).collect();
            self.i = self.s.len();
            return self.term(word);
        }
        let mut tree = self.expr(0)?;
        self.fill_occurrences(&mut tree)?;
        Ok(tree)
    }

    /// A whole search: terms with AND and OR in the order the options give.
    pub(super) fn expr(&mut self, depth: usize) -> Result<Node, QueryError> {
        // Groups are read one inside the other, and the stack has an end.
        const DEEPEST: usize = 64;
        if depth > DEEPEST {
            return err(format!("more than {DEEPEST} groups inside each other"));
        }
        if !self.and_over_or {
            return self.and_expr(depth);
        }
        let mut items = vec![self.and_terms(depth)?];
        loop {
            self.skip_spaces();
            if !self.take_or() {
                break;
            }
            items.push(self.and_terms(depth)?);
        }
        Ok(if items.len() == 1 { items.remove(0) } else { Node::Or(items) })
    }

    /// With AND over OR: terms separated by spaces up to an OR.
    pub(super) fn and_terms(&mut self, depth: usize) -> Result<Node, QueryError> {
        let mut items = Vec::new();
        loop {
            self.skip_spaces();
            match self.peek() {
                None => break,
                Some('>') if depth > 0 => break,
                Some('|') => break,
                _ if self.operator_word("OR") => break,
                _ if self.operator_word("AND") => self.i += 3,
                _ => items.push(self.unary(depth)?),
            }
        }
        Ok(match items.len() {
            0 => Node::All,
            1 => items.remove(0),
            _ => Node::And(items),
        })
    }

    /// Terms separated by spaces: AND. What is missing beside a `|` or after a `!` is everything, and a `<` that is not
    /// closed ends with the search: most searches are half-typed for a moment, and Everything reads them so.
    pub(super) fn and_expr(&mut self, depth: usize) -> Result<Node, QueryError> {
        let mut items = Vec::new();
        loop {
            self.skip_spaces();
            match self.peek() {
                None => break,
                Some('>') if depth > 0 => break,
                _ if self.operator_word("AND") => self.i += 3,
                _ => items.push(self.or_expr(depth)?),
            }
        }
        Ok(match items.len() {
            0 => Node::All,
            1 => items.remove(0),
            _ => Node::And(items),
        })
    }

    /// Terms separated by `|`: OR.
    pub(super) fn or_expr(&mut self, depth: usize) -> Result<Node, QueryError> {
        let mut items = vec![self.unary(depth)?];
        loop {
            let saved = self.i;
            self.skip_spaces();
            if self.take_or() {
                self.skip_spaces();
                items.push(self.unary(depth)?);
            } else {
                self.i = saved;
                break;
            }
        }
        Ok(if items.len() == 1 { items.remove(0) } else { Node::Or(items) })
    }

    /// A term or group, after any number of `!` and `NOT`.
    pub(super) fn unary(&mut self, depth: usize) -> Result<Node, QueryError> {
        let mut negated = false;
        loop {
            if self.peek() == Some('!') {
                self.i += 1;
            } else if self.operator_word("NOT") {
                self.i += 3;
                self.skip_spaces();
            } else {
                break;
            }
            negated = !negated;
        }
        let node = self.operand(depth)?;
        Ok(if negated { Node::Not(Box::new(node)) } else { node })
    }

    pub(super) fn operand(&mut self, depth: usize) -> Result<Node, QueryError> {
        // Expressions are compiled here, which can take long too.
        if self.opts.stop.as_ref().is_some_and(|stop| stop.load(std::sync::atomic::Ordering::Relaxed)) {
            return err(crate::proto::CANCELLED);
        }
        match self.peek() {
            Some('<') => {
                self.i += 1;
                let inner = self.expr(depth + 1)?;
                if self.peek() == Some('>') {
                    self.i += 1;
                }
                Ok(inner)
            }
            // Nothing before an `OR`: everything, as before a `|`.
            _ if self.operator_word("OR") => Ok(Node::All),
            _ => {
                let mut word = self.word(depth);
                if self.peek() == Some('<') {
                    // `case:!<a b>`: not what the group finds.
                    let nots = word.iter().rev().take_while(|&&c| c == ('!', false)).count();
                    if word[..word.len() - nots].last() == Some(&(':', false)) {
                        word.truncate(word.len() - nots);
                        return self.prefixed_group(word, nots % 2 == 1, depth);
                    }
                }
                let mut full = self.prefix.clone();
                full.extend(word);
                self.term(full)
            }
        }
    }

    /// `content:<a b>`, as in Everything: the modifiers and function before the group go before each of its words.
    /// With `each-line:` among them, the group's content terms must hold on one line of the file.
    pub(super) fn prefixed_group(
        &mut self,
        word: Word,
        negated: bool,
        depth: usize,
    ) -> Result<Node, QueryError> {
        let with_not = |node| if negated { Node::Not(Box::new(node)) } else { node };
        let outer = self.prefix.len();
        // `file:<case:Foo | size:>1mb>`: the files among what the group finds.
        let name = word.iter().rev().skip(1).take_while(|&&c| c != (':', false)).count();
        let front = word.len() - 1 - name;
        let last: String = word[front..word.len() - 1].iter().map(|&(c, _)| c.to_ascii_lowercase()).collect();
        if matches!(&*last, "file" | "files" | "folder" | "folders" | "dir") {
            self.prefix.extend(word[..front].iter().copied());
            self.i += 1;
            let inner = self.expr(depth + 1);
            self.prefix.truncate(outer);
            let inner = inner?;
            if self.peek() == Some('>') {
                self.i += 1;
            }
            let kind = Node::Leaf(Leaf::Folder(!last.starts_with("file")));
            return Ok(Node::And(vec![kind, with_not(inner)]));
        }
        self.prefix.extend(word.iter().copied());
        let mut each_line = false;
        for part in self.prefix.split(|&c| c == (':', false)) {
            let name: String =
                part.iter().map(|&(c, _)| c.to_ascii_lowercase()).filter(|&c| c != '-').collect();
            match name.as_str() {
                "eachline" => each_line = true,
                "noeachline" => each_line = false,
                _ => {}
            }
        }
        self.i += 1;
        let inner = self.expr(depth + 1);
        self.prefix.truncate(outer);
        let inner = inner?;
        if self.peek() == Some('>') {
            self.i += 1;
        }
        if each_line {
            return Ok(with_not(Node::Leaf(Leaf::ContentLines(Box::new(LineTest::of(&inner)?)))));
        }
        Ok(with_not(inner))
    }

    /// At a `<` right after a function's colon: whether it opens a group (`content:<a b>`) rather than being a
    /// comparison (`size:<10mb`, `dm:<=2020`). A group has its closing `>` and does not start with a number.
    pub(super) fn group_follows(&self) -> bool {
        let next = self.s.get(self.i + 1).copied();
        if next.is_none_or(|c| c == '=' || c.is_ascii_digit() || c.is_whitespace()) {
            return false;
        }
        let mut open = 0usize;
        let mut quoted = false;
        for &c in &self.s[self.i..] {
            match c {
                '"' => quoted = !quoted,
                '<' if !quoted => open += 1,
                '>' if !quoted => {
                    open -= 1;
                    if open == 0 {
                        return true;
                    }
                }
                _ => {}
            }
        }
        false
    }

    pub(super) fn word(&mut self, depth: usize) -> Word {
        let mut out: Word = Vec::new();
        let mut empty_quotes = false;
        while let Some(c) = self.peek() {
            let prev = out.last().map(|&(p, q)| (p, q));
            // The `>` of `<case:"">` closes the group; that of `<size:>1kb>` does not.
            let value_start = prev == Some((':', false)) && !empty_quotes;
            let compared = value_start && !after_modifier(&out);
            empty_quotes = false;
            if c.is_whitespace() || c == '|' || (c == '>' && depth > 0 && !compared) {
                break;
            }
            if c == '<' && value_start && (after_modifier(&out) || self.group_follows()) {
                break;
            }
            if c == '<' && prev == Some(('!', false)) {
                let nots = out.iter().rev().take_while(|&&c| c == ('!', false)).count();
                if after_modifier(&out[..out.len() - nots]) {
                    break;
                }
            }
            self.i += 1;
            if c == '"' {
                empty_quotes = true;
                while let Some(q) = self.peek() {
                    self.i += 1;
                    if q == '"' {
                        break;
                    }
                    out.push((q, true));
                }
                continue;
            }
            out.push((c, false));
            // `size:>=1mb`: the comparison belongs to the word.
            if value_start && (c == '>' || c == '<') && self.peek() == Some('=') {
                self.i += 1;
                out.push(('=', false));
            }
        }
        out
    }

    /// One word. `file:` and a modifier's `!` leave a word to be read again: each does so on the stack, which has an end.
    pub(super) fn term(&mut self, word: Word) -> Result<Node, QueryError> {
        const DEEPEST: usize = 32;
        if self.nested == DEEPEST {
            return err(format!("more than {DEEPEST} functions before one word"));
        }
        self.nested += 1;
        let node = self.term_inside(word);
        self.nested -= 1;
        node
    }

    fn term_inside(&mut self, word: Word) -> Result<Node, QueryError> {
        let mut mods = Mods {
            whole_word: self.opts.whole_word,
            regex: self.opts.regex,
            diacritics: self.opts.diacritics,
            prefix: self.opts.prefix,
            suffix: self.opts.suffix,
            ignore_punctuation: self.opts.ignore_punctuation,
            ignore_whitespace: self.opts.ignore_whitespace,
            ..Mods::default()
        };
        let mut rest: &[(char, bool)] = &word;
        let mut function: Option<String> = None;
        // `si*:`: the double quotes go to Windows Search with the text, as Everything sends them.
        let mut keep_quotes = false;
        let mut not_is_text = false;
        let mut modifiers = Vec::new();
        while let Some(colon) = rest.iter().position(|&(c, quoted)| c == ':' && !quoted) {
            let prefix: String = rest[..colon].iter().map(|&(c, _)| c.to_ascii_lowercase()).collect();
            // Dashes in names are optional: `date-modified:` is `datemodified:`.
            let mut plain = prefix.replace('-', "");
            if let Some(name) = extra::alias(&plain) {
                plain = name.to_owned();
            }
            if MODIFIERS.contains(&plain.as_str()) {
                not_is_text |= matches!(plain.as_str(), "no!" | "nonot");
                modifiers.push(plain);
                rest = &rest[colon + 1..];
            } else if is_function(&plain) {
                // A Windows property's canonical name keeps its case: Windows looks names up as written.
                function = Some(if plain.starts_with("system.") {
                    rest[..colon].iter().map(|&(c, _)| c).collect()
                } else {
                    plain
                });
                rest = &rest[colon + 1..];
                break;
            } else if let Some(base) =
                plain.strip_suffix('*').filter(|base| cfg!(windows) && matches!(*base, "systemindex" | "si"))
            {
                function = Some(base.to_owned());
                keep_quotes = true;
                rest = &rest[colon + 1..];
                break;
            } else if plain == "sort" && colon + 1 == rest.len() {
                return Ok(Node::All); // by what is not typed yet
            } else if UNSUPPORTED.contains(&plain.as_str()) {
                return err(format!("`{prefix}:` is not supported yet"));
            } else {
                break; // not a modifier or function: part of the text, like `C:\temp`
            }
        }
        // Of two that contradict each other the first counts (`case:nocase:Notes` is `case:Notes`), as in Everything.
        modifiers.iter().rev().for_each(|name| apply_modifier(&mut mods, name));
        // `file:!report`, `on-top:!report`: the word that a modifier leaves can be negated like any other.
        let nots = rest.iter().take_while(|&&c| c == ('!', false)).count();
        let after = &rest[nots..];
        if nots > 0
            && rest.len() < word.len()
            && !self.opts.regex
            && !not_is_text
            && function.as_deref().is_none_or(extra::leaves_the_rest)
        {
            let before = &word[..word.len() - rest.len()];
            let mut word = self.term([before, after].concat())?;
            if nots % 2 == 1 {
                word = Node::Not(Box::new(word));
            }
            let Some(function) = &function else { return Ok(word) };
            let kind = self.build(Some(function), "", mods)?;
            return Ok(Node::And(vec![kind, word]));
        }
        // `file:size:>1mb`, `folder:regex:^a`: what follows is a search of its own, as in Everything.
        if let Some(name) = function.as_deref()
            && matches!(name, "file" | "files" | "folder" | "folders" | "dir")
            && rest.contains(&(':', false))
        {
            let last = word[..word.len() - rest.len() - 1].iter().rposition(|&c| c == (':', false));
            let before = &word[..last.map_or(0, |at| at + 1)];
            let kind = self.build(Some(name), "", mods)?;
            return Ok(Node::And(vec![kind, self.term([before, rest].concat())?]));
        }
        // `filelist:` separates its names with `;` outside double quotes: mark those, so a quoted `;` stays text.
        let marked = function.as_deref() == Some("filelist");
        let value: String = if keep_quotes {
            let (mut text, mut inside) = (String::new(), false);
            for &(c, quoted) in rest {
                if quoted != inside {
                    text.push('"');
                    inside = quoted;
                }
                text.push(c);
            }
            if inside {
                text.push('"');
            }
            decode_entities(&text)
        } else {
            decode_entities(
                &rest
                    .iter()
                    .map(|&(c, quoted)| if marked && c == ';' && !quoted { '\u{1f}' } else { c })
                    .collect::<String>(),
            )
        };
        // A modifier on its own, such as `case:`, changes nothing and matches everything.
        // But no name is nothing at all (`wfn:`, `wfn:file:`), unless it is an expression, which everything matches.
        let kind =
            matches!(function.as_deref(), None | Some("file" | "files" | "folder" | "folders" | "dir"));
        if kind && value.is_empty() && mods.whole_name && !mods.regex {
            return Ok(Node::Not(Box::new(Node::All)));
        }
        if function.is_none() && value.is_empty() {
            return Ok(Node::All);
        }
        if mods.no_highlight && self.highlighting {
            return Ok(Node::All);
        }
        if mods.binary || mods.hex {
            let bytes = if mods.hex { hex_bytes(&value)? } else { escaped_bytes(&value)? };
            // In file contents the bytes are looked for as they are; elsewhere they are the text, which must be UTF-8.
            if let Some(name) = function.as_deref().filter(|f| f.ends_with("content")) {
                let Some(needle) = Needle::bytes(bytes) else {
                    return err(format!("`{name}:` needs bytes to look for"));
                };
                return Ok(Node::Leaf(Leaf::Content(if mods.start_with {
                    needle.at_start()
                } else {
                    needle
                })));
            }
            let text = String::from_utf8(bytes)
                .map_err(|_| QueryError("those bytes are not UTF-8 text".to_owned()))?;
            let text_mods = Mods { binary: false, hex: false, regex: false, wildcards: Some(false), ..mods };
            return self
                .build(function.as_deref(), &text, text_mods)
                .map(|node| from_disk(node, mods.from_disk || self.opts.props_from_disk));
        }
        if let Some(
            name @ ("child" | "childfile" | "childfolder" | "descendant" | "descendantfile"
            | "descendantfolder"),
        ) = function.as_deref()
        {
            self.children.borrow_mut().push(extra::ChildTerm {
                below: name.starts_with("descendant"),
                files: !name.ends_with("folder"),
                folders: !name.ends_with("file"),
                value: value.clone(),
                mods,
                case: mods.case.unwrap_or(self.opts.match_case),
            });
        }
        let node = match self.build(function.as_deref(), &value, mods) {
            // `size:1;1024`, `len:5;6`: a list of values, where the function does not read a list by itself.
            Err(e) if value.contains(';') => {
                let one = |v: &str| self.build(function.as_deref(), v, mods);
                let list =
                    value.split(';').filter(|v| !v.trim().is_empty()).map(one).collect::<Result<Vec<_>, _>>();
                Node::Or(list.ok().filter(|list| !list.is_empty()).ok_or(e)?)
            }
            node => node?,
        };
        Ok(from_disk(node, mods.from_disk || self.opts.props_from_disk))
    }

    pub(super) fn build(&self, function: Option<&str>, value: &str, mods: Mods) -> Result<Node, QueryError> {
        let case = mods.case.unwrap_or(self.opts.match_case);
        let leaf = |l| Ok(Node::Leaf(l));
        if let Some(name) = function
            && !(mods.to_string || mods.to_integer || mods.to_number || mods.hex_to_number)
            && let Some(node) = self.special_value(name, value, mods)?
        {
            return Ok(node);
        }
        if mods.to_string
            && let Some(shown) = function.and_then(shown_of)
        {
            return self.text(Target::Shown(shown), value, Mods { to_string: false, ..mods }, case);
        }
        // Substitution in the text functions Everything 1.5a substitutes in (not `wfn:`, `ext:` or `path:`).
        if let Some(target) = match function {
            Some("name") => Some(Target::Name),
            Some("stem") => Some(Target::Stem),
            Some("parentname") => Some(Target::ParentName),
            _ => None,
        } && !(mods.to_integer || mods.to_number || mods.hex_to_number || mods.regex)
        {
            let template = Template::parse(value, !mods.no_substitute);
            if !template.is_literal() {
                return leaf(Leaf::TemplateText { target, value: template, case });
            }
        }
        match function {
            None | Some("name") => {
                if mods.to_integer || mods.to_number || mods.hex_to_number {
                    return leaf(Leaf::NumberText {
                        target: Target::Name,
                        cmp: self.number_constraint(value, mods.to_integer, mods.hex_to_number)?,
                        integer: mods.to_integer,
                        hex: mods.hex_to_number,
                    });
                }
                if matches!(function, Some("name")) {
                    // `name:` always looks at the name: a separator or a drive letter in it is literal text.
                    return self.text(Target::Name, value, mods, case);
                }
                // Everything reads `C:` on its own as the whole volume, the drive root included. A path
                // that ends with a separator names only what is inside that folder, so the volume root
                // (stored with its separator) must be left out; for other folders its path has no
                // trailing separator and does not match anyway.
                let trailing_separator = !mods.regex && (value.ends_with('/') || value.ends_with('\\'));
                let to_path = mods.path.unwrap_or(self.opts.match_path)
                    || value.contains('/')
                    || (!mods.regex && value.contains('\\'))
                    || (!mods.regex && cfg!(windows) && is_volume_root(value));
                let node = self.text(if to_path { Target::Path } else { Target::Name }, value, mods, case)?;
                if to_path && trailing_separator {
                    Ok(Node::And(vec![node, Node::Not(Box::new(Node::Leaf(Leaf::Root)))]))
                } else {
                    Ok(node)
                }
            }
            // Whole names, or whole paths for the ones with a separator; wildcards allowed.
            // Everything in a file list belongs to it; nothing in the machine's own index does.
            Some(name @ ("filelistfilename" | "filelistname" | "filelistfullpath")) => {
                let Some(list) = &self.opts.file_list else { return Ok(Node::Not(Box::new(Node::All))) };
                let list = list.replace('\\', "/");
                let subject = if name != "filelistfullpath" {
                    list.rsplit('/').next().unwrap_or("")
                } else {
                    list.as_str()
                };
                let wanted = value.replace('\\', "/");
                let found = if case {
                    subject.contains(&wanted)
                } else {
                    subject.to_lowercase().contains(&wanted.to_lowercase())
                };
                Ok(if found { Node::All } else { Node::Not(Box::new(Node::All)) })
            }
            Some("filelist") => {
                let mut nodes = Vec::new();
                for item in value.split('\u{1f}').map(str::trim).filter(|i| !i.is_empty()) {
                    let item = item.replace('\\', "/");
                    let path = item.contains('/');
                    let whole = Mods { whole_name: true, path: Some(path), ..mods };
                    nodes.push(self.text(
                        if path { Target::Path } else { Target::Name },
                        &item,
                        whole,
                        case,
                    )?);
                }
                Ok(match nodes.len() {
                    0 => Node::All,
                    1 => nodes.remove(0),
                    _ => Node::Or(nodes),
                })
            }
            Some("path") => self.text(Target::Path, value, mods, case),
            // Everything's name for the same target.
            Some("fullpath") => self.text(Target::Path, value, mods, case),
            Some("location") => self.text(Target::Location, value, mods, case),
            Some("stem") => {
                if mods.to_integer || mods.to_number || mods.hex_to_number {
                    return leaf(Leaf::NumberText {
                        target: Target::Stem,
                        cmp: self.number_constraint(value, mods.to_integer, mods.hex_to_number)?,
                        integer: mods.to_integer,
                        hex: mods.hex_to_number,
                    });
                }
                self.text(Target::Stem, value, mods, case)
            }
            Some("ext") => {
                // `ext:.jpg` is `ext:jpg`, and a list that is being typed ends with a `;`.
                let value =
                    value.strip_suffix(';').filter(|v| !v.is_empty() && !v.ends_with(';')).unwrap_or(value);
                let list = value
                    .split(';')
                    .map(|e| e.strip_prefix('.').filter(|e| !e.is_empty()).unwrap_or(e))
                    .map(|e| if case { e.as_bytes().to_vec() } else { fold(e.as_bytes()) })
                    .collect();
                leaf(Leaf::Extension { list, contains: false, folded: !case })
            }
            Some("extension") => {
                let list = vec![if case { value.as_bytes().to_vec() } else { fold(value.as_bytes()) }];
                leaf(Leaf::Extension { list, contains: true, folded: !case })
            }
            // Everything works the content type out from the extension.
            Some("contenttype") => self.text(Target::ContentType, value, mods, case),
            Some("perceivedtype") => self.text(Target::PerceivedType, value, mods, case),
            Some("kind") => self.text(Target::Kind, value, mods, case),
            Some("volumelabel") => self.text(Target::VolumeLabel, value, mods, case),
            Some("networkindexhost") => self.text(Target::NetworkIndexHost, value, mods, case),
            Some("filesignature") => self.text(Target::Signature, value, mods, case),
            Some("characterencoding") => self.text(Target::Encoding, value, mods, case),
            Some("shortcuttarget") => self.text(Target::Shortcut, value, mods, case),
            Some("url") => self.text(Target::Url, value, mods, case),
            // A list of names: whole: and the like look at each name.
            Some("alternatedatastreamnames" | "adsnames" | "adsname") => {
                Ok(items(self.text(Target::Streams, value, mods, case)?))
            }
            Some("alternatedatastreamcount" | "adscount") => {
                leaf(Leaf::StreamCount(self.constraint(value, parse_count)?))
            }
            Some("containerfilecount") => leaf(Leaf::ContainerCount(self.constraint(value, parse_count)?)),
            Some("containerfilenames") => {
                let needles: Vec<Vec<u8>> =
                    value
                        .split(';')
                        .map(|part| {
                            if case { part.trim().as_bytes().to_vec() } else { fold(part.trim().as_bytes()) }
                        })
                        .collect();
                leaf(Leaf::ContainerNames(needles, case))
            }
            Some(
                macro_name @ ("audio" | "video" | "image" | "pic" | "doc" | "exe" | "executable" | "zip"),
            ) => {
                let list = macro_extensions(macro_name).split(';').map(|e| e.as_bytes().to_vec()).collect();
                leaf(Leaf::Extension { list, contains: false, folded: true })
            }
            // Folders have no size of their own in the index: they are the ones whose size is unknown.
            Some("size") if value.trim().eq_ignore_ascii_case("unknown") => {
                // With folder sizes every size is known.
                if self.opts.folder_totals.is_some() {
                    Ok(Node::Not(Box::new(Node::All)))
                } else {
                    leaf(Leaf::Folder(true))
                }
            }
            Some("size") => leaf(Leaf::Size(self.size_constraint(value, mods)?)),
            Some("runcount") => {
                let cmp = if value.trim().is_empty() {
                    Cmp { lo: Some(1), hi: None, negate: false }
                } else {
                    self.constraint(value, parse_count)?
                };
                leaf(Leaf::RunCount(cmp))
            }
            Some("daterun" | "dr") => {
                let cmp = if value.trim().is_empty() {
                    Cmp { lo: Some(1), hi: None, negate: false }
                } else {
                    self.date_constraint(value)?
                };
                leaf(Leaf::DateRun(cmp))
            }
            Some("parentfileid" | "parentfrn") => {
                leaf(Leaf::ParentFileId(self.constraint(value, parse_file_id)?))
            }
            Some("fileid" | "frn") => leaf(Leaf::FileId(self.constraint(value, parse_file_id)?)),
            Some("hardlinkfilenames" | "hardlinkfilename") => {
                let text = if case { value.as_bytes().to_vec() } else { value.to_lowercase().into_bytes() };
                leaf(Leaf::HardLinkNames(text, case))
            }
            Some("hardlinkcount") => leaf(Leaf::HardLinks(self.constraint(value, parse_count)?)),
            Some("datedeleted") => leaf(Leaf::DateDeleted(self.date_constraint(value)?)),
            Some("sizeondisk") => leaf(Leaf::DiskSize(self.size_constraint(value, mods)?)),
            Some(name) if time_function(name).is_some() => {
                let (field, part) = time_function(name).unwrap_or((TimeField::Modified, None));
                let zone = || self.opts.zone();
                match part {
                    // A fixed year (or year and month) and then `*`: that period, and the fields after the stars
                    // compared as below (`2026-*-15` is the 15th of any month of 2026).
                    None if let Some((fixed, rest)) = fixed_then_stars(value) => {
                        let period = Node::Leaf(Leaf::Time(field, self.date_constraint(&fixed)?));
                        let Some(rest) = rest else { return Ok(period) };
                        let level = wild_level(&rest)?;
                        let within = Node::Leaf(Leaf::TimePart {
                            field,
                            part: TimePart::Within(level),
                            zone: zone(),
                            cmp: self.constraint(&rest, |v| parse_wild(v, level))?,
                        });
                        Ok(Node::And(vec![period, within]))
                    }
                    // ISO 8601 with `*` for the year, the month or the day: compared on the fields after them.
                    None if value.contains('*') => {
                        let level = wild_level(value)?;
                        leaf(Leaf::TimePart {
                            field,
                            part: TimePart::Within(level),
                            zone: zone(),
                            cmp: self.constraint(value, |v| parse_wild(v, level))?,
                        })
                    }
                    None => leaf(Leaf::Time(field, self.date_constraint(value)?)),
                    Some(part) => leaf(Leaf::TimePart {
                        field,
                        part,
                        zone: zone(),
                        cmp: self.constraint(value, |v| parse_part(part, v))?,
                    }),
                }
            }
            // Windows keeps no owner in the index: the account is read for each entry the search reaches.
            Some("owner") if cfg!(windows) => leaf(Leaf::OwnerName(name_needles(value, case), case)),
            Some("type") => leaf(Leaf::TypeName(name_needles(value, case), case)),
            Some("isrunning") => leaf(Leaf::Running),
            Some("systemindex" | "si") => {
                if value.trim().is_empty() {
                    err("`system-index:` needs a search".to_owned())
                } else {
                    leaf(Leaf::SystemIndex(value.to_owned()))
                }
            }
            Some(name) if let Some((prop, files, kind)) = shell_function_here(name) => {
                let want = match kind {
                    'b' => ShellWant::Bool(!matches!(
                        value.trim().to_ascii_lowercase().as_str(),
                        "0" | "no" | "false"
                    )),
                    'd' => ShellWant::Date(self.date_constraint(value)?),
                    'r' if value.trim().is_empty() => ShellWant::Stars(None),
                    'r' => ShellWant::Stars(Some(self.constraint(value, parse_count)?)),
                    _ => ShellWant::Text(name_needles(value, case), case),
                };
                leaf(Leaf::Shell(Shell { name: prop.to_owned(), files, want }))
            }
            // Any Windows property by its canonical name (`System.Author:smith`), Everything's Windows Property System
            // properties: its value as Windows shows it, matched as text, for files and folders.
            Some(name) if cfg!(windows) && name.to_ascii_lowercase().starts_with("system.") => {
                leaf(Leaf::Shell(Shell {
                    name: name.to_owned(),
                    files: ShellFiles::All,
                    want: ShellWant::Any(name_needles(value, case), case),
                }))
            }
            Some("owner") => {
                let uids = owner_ids(value, case);
                leaf(Leaf::Owner(uids))
            }
            Some("attributes" | "attrib" | "attr") => leaf(Leaf::Attributes(parse_attributes(value)?)),
            Some(name @ ("offline" | "online")) => {
                let no = matches!(value.trim().to_ascii_lowercase().as_str(), "0" | "no" | "false");
                leaf(Leaf::Offline((name == "offline") != no))
            }
            Some("len" | "namelength") => leaf(Leaf::NameLength {
                cmp: self.constraint(value, parse_count)?,
                path: mods.path.unwrap_or(self.opts.match_path),
            }),
            Some("depth" | "parents") => leaf(Leaf::Depth(self.constraint(value, parse_count)?)),
            Some("parentcount") => leaf(Leaf::Depth(self.constraint(value, parse_count)?)),
            Some("fullpathlength") => {
                leaf(Leaf::NameLength { cmp: self.constraint(value, parse_count)?, path: true })
            }
            Some("parentname") => self.text(Target::ParentName, value, mods, case),
            Some("ancestorname") => self.text(Target::AncestorName, value, mods, case),
            Some("parent") => leaf(Leaf::Parent { path: self.folder_path(value, case), exact: case }),
            Some("infolder" | "in" | "ancestor") => {
                leaf(Leaf::InFolder { path: self.folder_path(value, case), exact: case })
            }
            Some(
                name @ ("child" | "childfile" | "childfolder" | "descendant" | "descendantfile"
                | "descendantfolder"),
            ) => {
                let inner = self.text(Target::Name, value, mods, case)?;
                leaf(Leaf::Child {
                    inner: Box::new(inner),
                    files: !name.ends_with("folder"),
                    folders: !name.ends_with("file"),
                    all: name.starts_with("descendant"),
                })
            }
            Some(name @ ("sibling" | "siblingfile" | "siblingfolder")) => {
                let (files, folders) = (!name.ends_with("folder"), !name.ends_with("file"));
                let template = Template::parse(value, !mods.no_substitute);
                if template.is_literal() {
                    let inner = self.text(Target::Name, value, mods, case)?;
                    leaf(Leaf::Sibling { inner: Box::new(inner), files, folders })
                } else {
                    leaf(Leaf::SiblingText { value: template, case, files, folders })
                }
            }
            Some(name @ ("exists" | "fileexists" | "folderexists")) => leaf(Leaf::Exists {
                value: Template::parse(value, !mods.no_substitute),
                case,
                files: name != "folderexists",
                folders: name != "fileexists",
            }),
            Some(
                name @ ("childcount"
                | "childfilecount"
                | "childfoldercount"
                | "descendantcount"
                | "descendantfilecount"
                | "descendantfoldercount"),
            ) => leaf(Leaf::Count {
                files: !name.ends_with("foldercount"),
                folders: !name.ends_with("filecount"),
                all: name.starts_with("descendant"),
                cmp: self.constraint(value, parse_count)?,
            }),
            Some("empty") => leaf(Leaf::Count {
                files: true,
                folders: true,
                all: false,
                cmp: Cmp { lo: Some(0), hi: Some(0), negate: false },
            }),
            Some("root") => leaf(Leaf::Root),
            Some(name @ ("dupe" | "distinct" | "unique")) => {
                let kind = match name {
                    "dupe" => Grouping::Dupe,
                    "distinct" => Grouping::Distinct,
                    _ => Grouping::Unique,
                };
                let mut props = Vec::new();
                for prop in value.split(';').map(|p| p.trim().to_ascii_lowercase().replace('-', "")) {
                    props.push(match prop.as_str() {
                        "" | "name" => DupeProp::Name,
                        "stem" => DupeProp::Stem,
                        "ext" | "extension" => DupeProp::Extension,
                        "size" => DupeProp::Size,
                        "attrib" | "attributes" => DupeProp::Attributes,
                        "dm" | "datemodified" => DupeProp::Time(TimeField::Modified),
                        "dc" | "datecreated" => DupeProp::Time(TimeField::Created),
                        "da" | "dateaccessed" => DupeProp::Time(TimeField::Accessed),
                        "datechanged" => DupeProp::Time(TimeField::Changed),
                        "daterecentlychanged" | "rc" => DupeProp::Time(TimeField::Recent),
                        "path" => DupeProp::Path,
                        other => match Algo::parse(other) {
                            Some(algo) => DupeProp::Digest(algo),
                            None => return err(format!("`{name}:{other}` is not supported yet")),
                        },
                    });
                }
                leaf(Leaf::Group { kind, props, exact: case })
            }
            Some(name @ ("content" | "utf8content" | "utf16content" | "utf16becontent" | "ansicontent")) => {
                if mods.regex || mods.whole_word {
                    // Text read as a pattern or a whole word is looked for in UTF-8 and one-byte text.
                    return match Needle::pattern(value, case, mods.regex, mods.whole_word) {
                        Ok(needle) => leaf(Leaf::Content(needle)),
                        Err(e) => err(format!("`{name}:` {e}")),
                    };
                }
                let encodings = match name {
                    "utf8content" => content::UTF8,
                    "utf16content" => content::UTF16LE,
                    "utf16becontent" => content::UTF16BE,
                    "ansicontent" => content::ANSI,
                    _ => content::UTF8 | content::UTF16LE | content::UTF16BE,
                };
                match Needle::new(value, encodings, case) {
                    Some(needle) => leaf(Leaf::Content(needle)),
                    None => err(format!("`{name}:` needs text to look for")),
                }
            }
            Some(name @ ("md5" | "sha1" | "sha256" | "crc" | "crc32" | "crc64")) => {
                let algo = Algo::parse(name).unwrap_or(Algo::Sha256);
                let hex = value.trim();
                let want = (hex.len() == algo.bytes() * 2 && hex.is_ascii())
                    .then(|| {
                        (0..hex.len())
                            .step_by(2)
                            .map(|i| u8::from_str_radix(&hex[i..i + 2], 16).ok())
                            .collect::<Option<Vec<u8>>>()
                    })
                    .flatten();
                match want {
                    Some(want) => leaf(Leaf::Digest(algo, want)),
                    // Every file has one; fewer digits are looked for anywhere in it.
                    None if hex.is_empty() => leaf(Leaf::Folder(false)),
                    None if hex.len() < algo.bytes() * 2 && hex.bytes().all(|b| b.is_ascii_hexdigit()) => {
                        leaf(Leaf::DigestPart(algo, hex.to_ascii_lowercase()))
                    }
                    None => err(format!("`{name}:` needs at most {} hexadecimal digits", algo.bytes() * 2)),
                }
            }
            Some("dupecount" | "dupemin" | "dupemax") => {
                let n = parse_count(value)?.0;
                let n = usize::try_from(n).map_err(|_| QueryError(format!("`{value}` is not a count")))?;
                leaf(Leaf::DupeOption(match function {
                    Some("dupecount") => DupeOpt::Count(n),
                    Some("dupemin") => DupeOpt::Min(n),
                    _ => DupeOpt::Max(n),
                }))
            }
            // How the results are given, not which: the caller reads them with `result_options`.
            Some("count") => {
                let n = parse_count(value)?.0;
                let n = usize::try_from(n).map_err(|_| QueryError(format!("`{value}` is not a count")))?;
                leaf(Leaf::ResultOption(ResultOpt::Count(n)))
            }
            Some("maxthreads") => {
                let n = parse_count(value)?.0;
                let n = u32::try_from(n).map_err(|_| QueryError(format!("`{value}` is not a count")))?;
                leaf(Leaf::ResultOption(ResultOpt::Threads(n)))
            }
            Some(
                function @ ("foldersfirst"
                | "nofoldersfirst"
                | "foldersfirstascending"
                | "foldersfirstdescending"),
            ) => {
                let option = Node::Leaf(Leaf::ResultOption(ResultOpt::Folders(match function {
                    "foldersfirst" => FoldersFirst::Always,
                    "nofoldersfirst" => FoldersFirst::Never,
                    "foldersfirstascending" => FoldersFirst::Ascending,
                    _ => FoldersFirst::Descending,
                })));
                if value.is_empty() {
                    return Ok(option);
                }
                Ok(Node::And(vec![option, self.build(None, value, mods)?]))
            }
            Some("distinctsort") => {
                let mut keys = Vec::new();
                for spec in value.split(';').map(str::trim).filter(|s| !s.is_empty()) {
                    let (name, descending) = match spec.rsplit_once('-') {
                        Some((n, "descending")) => (n, true),
                        Some((n, "ascending")) => (n, false),
                        _ => (spec, false),
                    };
                    let Some(key) = crate::SortKey::from_name(name) else {
                        return err(format!("`distinct-sort:{spec}` is not a property to sort by"));
                    };
                    if !key.is_plain() {
                        return err(format!("`distinct-sort:{name}` is not supported yet"));
                    }
                    keys.push((key, descending));
                }
                if keys.is_empty() {
                    return err("`distinct-sort:` needs a property".to_owned());
                }
                leaf(Leaf::DupeOption(DupeOpt::DistinctSort(keys)))
            }
            Some("dupefrom") => {
                let path = self.folder_path(value, case);
                let pattern = if value.contains('*') || value.contains('?') {
                    Some(wildcard_regex(&String::from_utf8_lossy(&path), true)?)
                } else {
                    None
                };
                leaf(Leaf::DupeOption(DupeOpt::From { path, pattern, exact: case }))
            }
            Some(name) if regex_match_group(name).is_some() => {
                let group = regex_match_group(name).unwrap_or(0);
                Ok(on_group(self.text(Target::Name, value, mods, case)?, group))
            }
            Some(name) if prop_text(name).is_some() => {
                let prop = prop_text(name).unwrap_or(PropText::Title);
                if mods.to_integer || mods.to_number || mods.hex_to_number {
                    return leaf(Leaf::NumberText {
                        target: Target::Prop(prop),
                        cmp: self.number_constraint(value, mods.to_integer, mods.hex_to_number)?,
                        integer: mods.to_integer,
                        hex: mods.hex_to_number,
                    });
                }
                // With no value the function finds the files that have one (`!digital-signature-name:` is
                // the unsigned programs).
                let value = if value.trim().is_empty() { "?*" } else { value };
                // A list separated by `;` matches any of its values (all of them with `all-strings:`); with
                // `no-multi-string:` the `;` is text.
                let parts: Vec<&str> = if mods.no_multi_string {
                    vec![value]
                } else {
                    value.split(';').map(str::trim).collect()
                };
                let mut nodes = Vec::new();
                for part in parts {
                    let node = self.text(Target::Prop(prop), part, mods, case)?;
                    nodes.push(if mods.multi_string { items(node) } else { node });
                }
                Ok(match nodes.len() {
                    1 => nodes.remove(0),
                    _ if mods.all_strings => Node::And(nodes),
                    _ => Node::Or(nodes),
                })
            }
            Some(name) if prop_num(name).is_some() => {
                let prop = prop_num(name).unwrap_or(PropNum::Track);
                let cmp = match prop {
                    PropNum::Length => self.constraint(value, parse_duration)?,
                    PropNum::AudioBitrate | PropNum::TotalBitrate => self.constraint(value, parse_bitrate)?,
                    PropNum::SampleRate => self.constraint(value, parse_sample_rate)?,
                    PropNum::VideoBitrate => self.constraint(value, parse_bitrate)?,
                    PropNum::FStop => self.constraint(value, parse_f_stop)?,
                    PropNum::MaxAperture => self.constraint(value, parse_f_stop)?,
                    PropNum::Brightness | PropNum::ExposureBias => {
                        self.constraint(value, parse_thousandths)?
                    }
                    PropNum::SubjectDistance => self.constraint(value, parse_distance_cm)?,
                    PropNum::TotalEditingTime => self.constraint(value, parse_duration)?,
                    PropNum::FrameRate => self.constraint(value, parse_frame_rate)?,
                    PropNum::Latitude | PropNum::Longitude => self.constraint(value, parse_degrees)?,
                    PropNum::Altitude => self.constraint(value, parse_altitude)?,
                    PropNum::AspectRatio => self.constraint(value, parse_aspect_ratio)?,
                    PropNum::FocalLength => self.constraint(value, parse_focal_length)?,
                    PropNum::ExposureTime => self.constraint(value, parse_exposure_time)?,
                    PropNum::Rating if value.trim().is_empty() => {
                        Cmp { lo: Some(1), hi: None, negate: false }
                    }
                    _ => self.constraint(value, parse_count)?,
                };
                leaf(Leaf::PropNum(prop, cmp))
            }
            Some("datetaken") => leaf(Leaf::DateTaken(self.date_constraint(value)?)),
            Some("dateencoded" | "datemediacreated") => {
                leaf(Leaf::PropDate(PropDate::Encoded, self.date_constraint(value)?))
            }
            Some(
                name @ ("datecontentcreated" | "contentcreated" | "dateprinted" | "datesaved" | "datesent"
                | "datereceived"),
            ) => {
                let which = match name {
                    "dateprinted" => PropDate::Printed,
                    "datesaved" => PropDate::Saved,
                    "datesent" => PropDate::Sent,
                    "datereceived" => PropDate::Received,
                    _ => PropDate::ContentCreated,
                };
                leaf(Leaf::PropDate(which, self.date_constraint(value)?))
            }
            Some("datereleased") => leaf(Leaf::PropDate(PropDate::Released, self.date_constraint(value)?)),
            Some("digitalsignaturetimestamp") => {
                leaf(Leaf::PropDate(PropDate::Signature, self.date_constraint(value)?))
            }
            Some("dimensions") => {
                // `1920x1080`, `>3840x2160` (both sides greater) or `320x200..640x480`.
                let pair = |t: &str| -> Result<(String, String), QueryError> {
                    let (w, h) = t
                        .trim()
                        .split_once(['x', 'X'])
                        .ok_or_else(|| QueryError(format!("`{t}` is not <width>x<height>")))?;
                    Ok((w.trim().to_owned(), h.trim().to_owned()))
                };
                let (wtext, htext) = if let Some((a, b)) = value.split_once("..") {
                    let (aw, ah) = pair(a)?;
                    let (bw, bh) = pair(b)?;
                    (format!("{aw}..{bw}"), format!("{ah}..{bh}"))
                } else {
                    let op: String =
                        value.chars().take_while(|c| matches!(c, '<' | '>' | '=' | '!')).collect();
                    if value.trim().is_empty() {
                        (String::new(), String::new())
                    } else {
                        let (w, h) = pair(&value[op.len()..])?;
                        (format!("{op}{w}"), format!("{op}{h}"))
                    }
                };
                leaf(Leaf::Dimensions(
                    self.constraint(&wtext, parse_count)?,
                    self.constraint(&htext, parse_count)?,
                ))
            }
            Some(name @ ("file" | "files" | "folder" | "folders" | "dir")) => {
                let kind = Node::Leaf(Leaf::Folder(name.starts_with("folder") || name == "dir"));
                if value.trim().is_empty() {
                    return Ok(kind);
                }
                // `folder:name` is `folder:` and the term `name`, as `folder: name` is.
                Ok(Node::And(vec![kind, self.build(None, value, mods)?]))
            }
            Some(other) => match self.extra(other, value, mods, case)? {
                Some(node) => Ok(node),
                None => err(format!("`{other}:` is not supported yet")),
            },
        }
    }

    /// An absolute folder path as stored, without a trailing separator.
    pub(super) fn folder_path(&self, value: &str, case: bool) -> Vec<u8> {
        let normalized = one_separators(value);
        let value = normalized.as_str();
        let drive_root = cfg!(windows) && value.len() == 3 && value.as_bytes()[1] == b':';
        let trimmed = if value.len() > 1 && !drive_root { value.trim_end_matches('/') } else { value };
        if case { trimmed.as_bytes().to_vec() } else { fold(trimmed.as_bytes()) }
    }

    pub(super) fn text(
        &self,
        target: Target,
        value: &str,
        mods: Mods,
        case: bool,
    ) -> Result<Node, QueryError> {
        if value.is_empty() {
            return Ok(Node::All);
        }
        let leaf = |matcher, folded| Ok(Node::Leaf(Leaf::Text { target, matcher, folded }));
        // As in Everything, Pinyin outranks the other text modifiers: case, whole words, wildcards and regex are not read.
        if mods.pinyin {
            return leaf(
                Matcher::Pinyin(
                    crate::pinyin::spellings(&fold(value.as_bytes()), mods.pinyin_initials),
                    mods.pinyin_initials,
                ),
                true,
            );
        }
        if mods.soundex {
            let Some(code) = soundex(value.as_bytes(), true) else {
                return err("`soundex:` needs a word of the letters A to Z");
            };
            return leaf(Matcher::Soundex(code, mods.whole_word), true);
        }
        // A user's regular expression and a whole-word search are case-insensitive by flag and
        // see names as they are, so Unicode case rules apply to them directly.
        if mods.regex {
            let (size, states) = self.regex_room();
            let re = match RegexBuilder::new(value)
                .size_limit(size)
                .dfa_size_limit(states)
                .case_insensitive(!case)
                .dot_matches_new_line(mods.dot_all)
                .multi_line(mods.multi_line)
                .swap_greed(mods.ungreedy)
                .build()
            {
                Ok(re) => re,
                Err(plain) => {
                    // Back-references and look-around: the backtracking engine, with the same flags written inline.
                    // Its captures are not taken for `regmatch` and the like.
                    let flags: String =
                        [(!case, 'i'), (mods.dot_all, 's'), (mods.multi_line, 'm'), (mods.ungreedy, 'U')]
                            .iter()
                            .filter_map(|&(on, flag)| on.then_some(flag))
                            .collect();
                    let pattern =
                        if flags.is_empty() { value.to_owned() } else { format!("(?{flags}){value}") };
                    let re = fancy_regex::RegexBuilder::new(&pattern)
                        .backtrack_limit(BACKTRACK_STEPS)
                        .delegate_size_limit(size)
                        .delegate_dfa_size_limit(states)
                        .build()
                        .map_err(|_| {
                            QueryError(format!("bad regular expression: {}", short_regex_error(&plain)))
                        })?;
                    let matcher = std::sync::Arc::new(Backtracking {
                        re,
                        started: OnceLock::new(),
                        failed: Default::default(),
                    });
                    self.backtracking.borrow_mut().push(matcher.clone());
                    return leaf(Matcher::Backtracking(matcher), false);
                }
            };
            if mods.global {
                self.globals.borrow_mut().push(re.as_str().to_owned());
            }
            let regex_leaf = Node::Leaf(Leaf::Text { target, matcher: Matcher::Regex(re), folded: false });
            // Names are first narrowed with a plain-text scan for what every match must start with (`lib` in
            // `^lib.*\.dll$`), and the expression is tried only on those.
            if target == Target::Name
                && !self.highlighting
                && let Some((needles, folded)) = regex_prefix(value, !case, &mods)
            {
                let scans = needles
                    .into_iter()
                    .map(|needle| {
                        Node::Leaf(Leaf::Text { target, matcher: Matcher::Contains(needle), folded })
                    })
                    .collect::<Vec<_>>();
                let narrowed =
                    if scans.len() == 1 { scans.into_iter().next().unwrap() } else { Node::Or(scans) };
                return Ok(Node::And(vec![narrowed, regex_leaf]));
            }
            return Ok(regex_leaf);
        }
        let normalized = matches!(target, Target::Path | Target::Location).then(|| one_separators(value));
        let value = normalized.as_deref().unwrap_or(value);
        let has_wildcards = mods.wildcards.unwrap_or(true) && (value.contains('*') || value.contains('?'));
        // `wildcards:notes` is a pattern without a wildcard in it: the whole name, as in Everything.
        let pattern = mods.wildcards == Some(true)
            && !(value.is_empty() || self.opts.wildcards_anywhere || mods.start_with || mods.end_with);
        let mods = Mods { whole_name: mods.whole_name || pattern, ..mods };
        // The whole name is more than whole words, or its start or end.
        let mods = if mods.whole_name {
            Mods {
                whole_word: false,
                prefix: false,
                suffix: false,
                start_with: false,
                end_with: false,
                ..mods
            }
        } else {
            mods
        };
        // A wildcard pattern already matches whole names, so whole words leave it as it is (`ww:*.mp3`).
        if mods.whole_word && !has_wildcards {
            // As Everything does, accents are dropped before words are looked for unless they count: `wholewords:cafe`
            // finds `café`, and `abc` + a combining mark + `def` is the one word `abcdef`.
            let folded = !case && !mods.diacritics;
            let word = if folded {
                regex::escape(&String::from_utf8_lossy(&fold(value.as_bytes())))
            } else {
                regex::escape(value)
            };
            // Case is for the word only: the classes hold both cases of every letter, and folding them again costs more than
            // the search.
            let flag = if case { "" } else { "i" };
            // Only a letter or digit at the edge of the word can go on beside it: `.` is a whole word anywhere.
            let in_words = Regex::new(&format!("^[{WORD_CHARS}]")).expect("a fixed class");
            let goes_on = |c: Option<char>| c.is_none_or(|c| in_words.is_match(c.to_string().as_bytes()));
            let head =
                if goes_on(value.chars().next()) { format!("(?:^|[^{WORD_CHARS}])") } else { String::new() };
            let tail =
                if goes_on(value.chars().last()) { format!("(?:$|[^{WORD_CHARS}])") } else { String::new() };
            // `ww:endwith:s`: a whole word, and at the end of the name.
            let head = if mods.start_with { "^".to_owned() } else { head };
            let tail = if mods.end_with { "$".to_owned() } else { tail };
            let word = if self.highlighting { marks::group(&word, 0) } else { word };
            let re = Regex::new(&format!("{head}(?{flag}:{word}){tail}"));
            let words = Node::Leaf(Leaf::Text {
                target,
                matcher: Matcher::Regex(re.map_err(|e| QueryError(format!("bad whole word search: {e}")))?),
                folded,
            });
            // Names are first narrowed with a plain-text scan, as those for a regular expression are.
            if target == Target::Name && !self.highlighting && !value.is_empty() {
                let has = |text: &[u8], folded| {
                    Node::Leaf(Leaf::Text { target, matcher: Matcher::Contains(text.to_vec()), folded })
                };
                let run = value.split(|c: char| !c.is_ascii()).max_by_key(|run| run.len()).unwrap_or("");
                if case {
                    return Ok(Node::And(vec![has(value.as_bytes(), false), words]));
                }
                if !run.is_empty() {
                    let run = run.to_ascii_lowercase();
                    let mut narrowed = has(run.as_bytes(), true);
                    // The one letter the expression takes for an ASCII one that folding leaves as it is.
                    if run.contains('s') {
                        narrowed = Node::Or(vec![narrowed, has("ſ".as_bytes(), true)]);
                    }
                    return Ok(Node::And(vec![narrowed, words]));
                }
            }
            return Ok(words);
        }
        // Starts and ends of names and words: a pattern over the folded names, the text taken literally.
        if mods.prefix || mods.suffix || mods.start_with || mods.end_with {
            let literal = if case {
                value.to_owned()
            } else {
                String::from_utf8_lossy(&fold(value.as_bytes())).into_owned()
            };
            // As for whole words: `_` is no part of a word (`suffix:ort` finds `REPORT_2022`), as in Everything.
            let edge = format!("[^{WORD_CHARS}]");
            let head = if mods.start_with {
                "^".to_owned()
            } else if mods.prefix {
                format!("(?:^|{edge})")
            } else {
                String::new()
            };
            let tail = if mods.end_with {
                "$".to_owned()
            } else if mods.suffix {
                format!("(?:$|{edge})")
            } else {
                String::new()
            };
            let edged = |literal: &str| {
                let literal = regex::escape(literal);
                let literal = if self.highlighting { marks::group(&literal, 0) } else { literal };
                Regex::new(&format!("{head}{literal}{tail}"))
                    .map(Matcher::Regex)
                    .map_err(|e| QueryError(format!("bad pattern: {e}")))
            };
            let found = Node::Leaf(Leaf::Text { target, matcher: edged(&literal)?, folded: !case });
            if mods.diacritics && !case && matches!(target, Target::Name | Target::Path | Target::Location) {
                let matcher = edged(&String::from_utf8_lossy(&fold_lower(value.as_bytes())))?;
                let accents = Node::Leaf(Leaf::TextAccents { target, matcher, keep_case: false });
                if self.highlighting {
                    return Ok(accents);
                }
                return Ok(Node::And(vec![found, accents]));
            }
            return Ok(found);
        }
        // The matcher for already folded text: wildcards, the whole name, or a part of it.
        let build = |text: String| -> Result<Matcher, QueryError> {
            let wildcards = mods.wildcards.unwrap_or(true) && (value.contains('*') || value.contains('?'));
            if wildcards && self.highlighting {
                let in_path = matches!(target, Target::Path | Target::Location);
                let regex = marks::wildcard_marks(&text, !self.opts.wildcards_anywhere, in_path)?;
                return Ok(Matcher::Regex(regex));
            }
            if wildcards {
                return Ok(Matcher::Wildcard(
                    wildcard_regex_with(
                        &text,
                        !self.opts.wildcards_anywhere,
                        mods.star_all,
                        matches!(target, Target::Path | Target::Location),
                    )?,
                    wildcard_literal(&text),
                ));
            }
            Ok(if mods.whole_name {
                Matcher::Equals(text.into_bytes())
            } else {
                Matcher::Contains(text.into_bytes())
            })
        };
        let text = if case {
            value.to_owned()
        } else {
            String::from_utf8_lossy(&fold(value.as_bytes())).into_owned()
        };
        // Punctuation and white-space left out of both sides: no index has the names that way, so every name is
        // looked at.
        if (mods.ignore_punctuation || mods.ignore_whitespace)
            && matches!(target, Target::Name | Target::Path | Target::Location)
        {
            let (punctuation, whitespace) = (mods.ignore_punctuation, mods.ignore_whitespace);
            let stripped =
                String::from_utf8_lossy(&strip(text.as_bytes(), punctuation, whitespace)).into_owned();
            return Ok(Node::Leaf(Leaf::TextStripped {
                target,
                matcher: build(stripped)?,
                punctuation,
                whitespace,
                folded: !case,
            }));
        }
        let matcher = build(text)?;
        // Matching case without diacritics, as Everything does (`case:cafe` finds `café`, not `Café`): the folded
        // match finds the candidates and a second one on the names without accents, case kept, decides.
        if case && !mods.diacritics && matches!(target, Target::Name | Target::Path | Target::Location) {
            let folded = build(String::from_utf8_lossy(&fold(value.as_bytes())).into_owned())?;
            let plain = build(String::from_utf8_lossy(&unaccented(value.as_bytes())).into_owned())?;
            let exact = Node::Leaf(Leaf::TextAccents { target, matcher: plain, keep_case: true });
            if self.highlighting {
                return Ok(exact);
            }
            return Ok(Node::And(vec![
                Node::Leaf(Leaf::Text { target, matcher: folded, folded: true }),
                exact,
            ]));
        }
        // Matching diacritics without matching case: the accent-ignoring match finds the candidates (it can only
        // find too many), and a second one with the accents kept decides.
        if mods.diacritics && !case && matches!(target, Target::Name | Target::Path | Target::Location) {
            let lower = String::from_utf8_lossy(&fold_lower(value.as_bytes())).into_owned();
            let accents = build(lower)?;
            let exact = Node::Leaf(Leaf::TextAccents { target, matcher: accents, keep_case: false });
            if self.highlighting {
                return Ok(exact);
            }
            return Ok(Node::And(vec![Node::Leaf(Leaf::Text { target, matcher, folded: true }), exact]));
        }
        leaf(matcher, !case)
    }

    /// Parses `[op]value` or `value..value` into an interval.
    pub(super) fn constraint(
        &self,
        text: &str,
        parse: impl Fn(&str) -> Result<(i128, i128), QueryError>,
    ) -> Result<Cmp, QueryError> {
        // Nothing after the colon: every value but none and zero, as in Everything.
        if text.trim().is_empty() {
            return Ok(Cmp { lo: Some(0), hi: Some(0), negate: true });
        }
        if let Some((a, b)) = text.split_once("..") {
            let first = if a.is_empty() { None } else { Some(parse(a)?) };
            let last = if b.is_empty() { None } else { Some(parse(b)?) };
            // A range written backwards is the same range (`today..yesterday`), as in Everything.
            if let (Some(first), Some(last)) = (first, last)
                && first.0 > last.1
            {
                return Ok(Cmp { lo: Some(last.0), hi: Some(first.1), negate: false });
            }
            return Ok(Cmp { lo: first.map(|r| r.0), hi: last.map(|r| r.1), negate: false });
        }
        // `==` is exactly the value (`size:==1kb` is 1024 bytes, where `size:1kb` is 1024 to 2047); `!` is not the value
        // at its granularity, as `!=` is here.
        let (op, value) = ["==", "!=", ">=", "<=", ">", "<", "=", "!"]
            .iter()
            .find_map(|op| text.strip_prefix(op).map(|v| (*op, v)))
            .unwrap_or(("", text));
        let (lo, hi) = match parse(value) {
            Ok(range) => range,
            // Three numbers are a date that there is not (`2026-01-32`), not January 2026 to the year 32.
            Err(e)
                if value.chars().all(|c| c == '-' || c.is_ascii_digit())
                    && (value.split('-').count() == 3
                        || value.split_once('-').is_some_and(|(a, b)| a.len() == 4 && b.len() < 3)) =>
            {
                return Err(e);
            }
            // `start-end` is a range too, when the value as a whole is not one value (a date has dashes of its own).
            Err(e) if op.is_empty() => {
                let range = value.char_indices().filter(|&(i, c)| c == '-' && i > 0).find_map(|(i, _)| {
                    let (a, b) = (&value[..i], &value[i + 1..]);
                    // A range runs forward: `2026-13` is a bad month, not the years 2026 down to 13.
                    let (lo, hi) = (parse(a).ok()?.0, parse(b).ok()?.1);
                    (lo <= hi).then_some((lo, hi))
                });
                let Some((lo, hi)) = range else { return Err(e) };
                return Ok(Cmp { lo: Some(lo), hi: Some(hi), negate: false });
            }
            Err(e) => return Err(e),
        };
        Ok(match op {
            ">" => Cmp { lo: Some(hi.saturating_add(1)), hi: None, negate: false },
            ">=" => Cmp { lo: Some(lo), hi: None, negate: false },
            "<" => Cmp { lo: None, hi: Some(lo.saturating_sub(1)), negate: false },
            "<=" => Cmp { lo: None, hi: Some(hi), negate: false },
            "!=" | "!" => Cmp { lo: Some(lo), hi: Some(hi), negate: true },
            "==" => Cmp { lo: Some(lo), hi: Some(lo), negate: false },
            _ => Cmp { lo: Some(lo), hi: Some(hi), negate: false },
        })
    }

    /// A comparison of sizes. A plain size covers its unit (`size:1kb` is 1024 to 2047 bytes), but a comparison or a range is
    /// to the exact value (size words keep their range), as in Everything: `size:>1kb` takes 1025 bytes, `size:1kb..1mb`
    /// stops at 1048576.
    pub(super) fn size_constraint(&self, text: &str, mods: Mods) -> Result<Cmp, QueryError> {
        let metric = mods.metric.unwrap_or(false);
        let bounds = text.starts_with(['<', '>']) || text.contains("..");
        self.constraint(text, |v| {
            let word = v.trim().starts_with(|c: char| c.is_ascii_alphabetic());
            parse_size(v, metric).map(|(lo, hi)| if bounds && !word { (lo, lo) } else { (lo, hi) })
        })
    }

    /// A date comparison. An age (`lastweek`, `past3days`, `2hours`) compared with `<` or `>` is compared as an age,
    /// as Everything does: `>lastweek` is older than a week, `<lastyear` newer than a year ago.
    pub(super) fn date_constraint(&self, text: &str) -> Result<Cmp, QueryError> {
        let (now, zone, week, day_first) =
            (self.opts.now_unix, self.opts.zone(), self.opts.week_start, self.opts.day_first);
        let parse = |v: &str| parse_date(v, now, &zone, week, day_first);
        let t = text.trim();
        for (op, older, inclusive) in
            [(">=", true, true), ("<=", false, true), (">", true, false), ("<", false, false)]
        {
            if let Some(rest) = t.strip_prefix(op)
                && is_age(rest)
            {
                let (start, _) = parse(rest)?;
                return Ok(if older {
                    Cmp { lo: None, hi: Some(if inclusive { start } else { start - 1 }), negate: false }
                } else {
                    Cmp { lo: Some(if inclusive { start } else { start + 1 }), hi: None, negate: false }
                });
            }
        }
        self.constraint(text, parse)
    }

    /// Parses a number comparison for `to-integer:` and `to-number:`: an operator and a number, or a range.
    pub(super) fn number_constraint(
        &self,
        text: &str,
        integer: bool,
        hex: bool,
    ) -> Result<NumberCmp, QueryError> {
        let number = |v: &str, integer: bool| -> Result<f64, QueryError> {
            let v = v.trim();
            if hex {
                return hex_prefix(v.as_bytes())
                    .filter(|_| hex_digits(v) == v.len())
                    .ok_or_else(|| QueryError(format!("`{v}` is not a hexadecimal number")));
            }
            let n: f64 = v.parse().map_err(|_| not_a(v, "number"))?;
            if integer && n.fract() != 0.0 {
                return err(format!("`{v}` is not an integer"));
            }
            Ok(n)
        };
        if let Some((a, b)) = text.split_once("..") {
            let lo = if a.is_empty() { None } else { Some(number(a, integer)?) };
            let hi = if b.is_empty() { None } else { Some(number(b, integer)?) };
            return Ok(NumberCmp { lo, hi, lo_inclusive: true, hi_inclusive: true, negate: false });
        }
        let (op, value) = ["!=", ">=", "<=", ">", "<", "="]
            .iter()
            .find_map(|op| text.strip_prefix(op).map(|v| (*op, v)))
            .unwrap_or(("=", text));
        let n = number(value, integer)?;
        let (lo, hi, lo_inclusive, hi_inclusive, negate) = match op {
            ">" => (Some(n), None, false, true, false),
            ">=" => (Some(n), None, true, true, false),
            "<" => (None, Some(n), true, false, false),
            "<=" => (None, Some(n), true, true, false),
            "!=" => (Some(n), Some(n), true, true, true),
            _ => (Some(n), Some(n), true, true, false),
        };
        Ok(NumberCmp { lo, hi, lo_inclusive, hi_inclusive, negate })
    }
}
