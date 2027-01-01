//! Searches of an index, and of the few entries that changed in a list that is followed.

use super::*;

impl Index {
    /// Ids of live entries matching `text`, in index order.
    pub fn query(&self, text: &str, opts: &QueryOptions) -> Result<Vec<u32>, QueryError> {
        self.query_with(text, opts, None)
    }

    /// Like `query`, with the properties read from file contents that `title:`, `length:`,
    /// `width:` and the like match against.
    pub fn query_with(
        &self,
        text: &str,
        opts: &QueryOptions,
        props: Option<&dyn PropSource>,
    ) -> Result<Vec<u32>, QueryError> {
        self.query_full(text, opts, props, None)
    }

    /// Like `query_with`, and `content:`, `sha256:` and `dupe:sha256` may read the files through `content`.
    /// The search fails if `content` stopped reading before it had looked at every file asked about.
    pub fn query_full(
        &self,
        text: &str,
        opts: &QueryOptions,
        props: Option<&dyn PropSource>,
        content: Option<&dyn ContentSource>,
    ) -> Result<Vec<u32>, QueryError> {
        self.query_tree(text, opts, props, content, false).map(Option::unwrap_or_default)
    }

    /// Whether `text` asks for properties of files, which needs no index to say. Not when there is a mistake in it.
    pub fn asks_properties(text: &str, opts: &QueryOptions) -> bool {
        /// What stands beside a regex without asking for any. Parsing makes the regexes, which can take longer than all
        /// else: not twice when these are the only functions.
        const NEVER: [&str; 9] =
            ["regex", "case", "nocase", "path", "nopath", "file", "folder", "ext", "wholeword"];
        let lower = text.to_ascii_lowercase();
        let mut parts = lower.split(':');
        parts.next_back();
        let named = |part: &str| {
            let name = part.trim_end_matches(|c: char| !(c.is_alphanumeric() || c == '-' || c == '_'));
            let start = name.rfind(|c: char| !(c.is_alphanumeric() || c == '-' || c == '_'));
            name.len() == part.len() && NEVER.contains(&&name[start.map_or(0, |at| at + 1)..])
        };
        if lower.contains("regex:") && parts.all(named) {
            return false;
        }
        Parser::new(text, opts).top().is_ok_and(|tree| tree.reads_props())
    }

    /// The entries `text` can find whatever properties (`artist:`, `width:`) they have, for a caller that has not read
    /// those of all files yet. `None` when it asks for no properties.
    pub fn property_candidates(
        &self,
        text: &str,
        opts: &QueryOptions,
    ) -> Result<Option<Vec<u32>>, QueryError> {
        self.query_tree(text, opts, None, None, true)
    }

    fn query_tree(
        &self,
        text: &str,
        opts: &QueryOptions,
        props: Option<&dyn PropSource>,
        content: Option<&dyn ContentSource>,
        candidates: bool,
    ) -> Result<Option<Vec<u32>>, QueryError> {
        let mut parser = Parser::new(text, opts);
        let mut tree = parser.top()?;
        if candidates {
            if !tree.reads_props() {
                return Ok(None);
            }
            tree = whatever_files_hold(tree, true);
        }
        if content.is_none() && tree.reads_files() {
            return err("searching file contents is not available here");
        }
        let mut ctx = Context::new(
            self,
            props,
            opts.caller.as_ref(),
            content,
            opts.folder_totals.as_deref().map(Vec::as_slice),
            opts.runs.as_deref(),
            opts.domain.as_deref().map(Vec::as_slice),
        );
        ctx.captures = capture_regexes(&tree, &parser.globals.borrow());
        if let Some(visible) = &opts.visible {
            let _ = ctx.visibility.set(visible.clone());
        }
        ctx.date_text = opts.date_text;
        ctx.content_type = opts.content_type;
        ctx.zone = opts.zone();
        ctx.stop = opts.stop.as_deref();
        // `max-threads:N` (N > 0) runs this search on a pool of its own with that many threads; otherwise the shared
        // pool, one thread per processor.
        let threads = match &tree {
            Node::And(items) => items.iter().find_map(|item| match item {
                Node::Leaf(Leaf::ResultOption(ResultOpt::Threads(n))) => Some(*n),
                _ => None,
            }),
            Node::Leaf(Leaf::ResultOption(ResultOpt::Threads(n))) => Some(*n),
            _ => None,
        }
        .filter(|&n| n > 0);
        let pool = match threads {
            Some(n) => Some(
                rayon::ThreadPoolBuilder::new()
                    .num_threads(n as usize)
                    .build()
                    .map_err(|e| QueryError(format!("cannot start {n} search threads: {e}")))?,
            ),
            None => None,
        };
        let mut hits = match &pool {
            Some(pool) => pool.install(|| ctx.eval(&tree)),
            None => ctx.eval(&tree),
        };
        if ctx.stopped() {
            return err(crate::proto::CANCELLED);
        }
        if let Some(why) = content.and_then(|c| c.stopped()) {
            return err(why);
        }
        if parser.backtracking.borrow().iter().any(|re| re.failed()) {
            return err(format!(
                "the regular expression needs too much work: over {BACKTRACK_STEPS} steps on a name or {} seconds in all",
                BACKTRACK_BUDGET.as_secs()
            ));
        }
        // Removed entries stay in the index until it is compacted; they never match.
        hits.and(ctx.live());
        Ok(Some(hits.ids()))
    }
}

/// A search that looks at each entry by itself, at what the index has of it and the names of the folders it is in, so that
/// a change to one entry changes what it finds of that entry only (`Index::follows`).
#[derive(Debug)]
pub struct Followed(Node);

/// What an entry is looked at with, beside itself, by `Followed::among`.
#[derive(Clone, Copy, Debug)]
pub struct Beside<'a> {
    /// The sizes of the folders.
    pub totals: &'a [u64],
    /// What the caller may see; all of it without.
    pub visible: Option<&'a crate::Visibility>,
    pub runs: &'a Runs,
}

/// How many files and folders are directly in some folders.
pub(super) type Children = std::collections::HashMap<u32, (u32, u32)>;

impl Followed {
    /// Whether an entry that came, went or changed can put the folder it is in into the list or take it out.
    pub fn counts_children(&self) -> bool {
        fn counts(node: &Node) -> bool {
            match node {
                Node::And(items) | Node::Or(items) => items.iter().any(counts),
                Node::Not(inner) => counts(inner),
                Node::Leaf(leaf) => matches!(leaf, Leaf::Count { .. }),
                Node::All => false,
            }
        }
        counts(&self.0)
    }

    /// Those of the entries `ids`, which are in order, the search finds.
    pub fn among(&self, index: &Index, ids: &[u32], beside: Beside<'_>) -> Vec<u32> {
        let children =
            if self.counts_children() { index.children_of(ids, beside.visible) } else { Children::new() };
        let finds = |id: &u32| {
            !index.is_deleted(*id) && holds(index, &self.0, *id, Some((beside, &children))) == Some(true)
        };
        ids.iter().copied().filter(finds).collect()
    }
}

/// Whether the entry matches; `None` if that needs more than `Followed` looks at, whatever the entry.
pub(super) fn holds(
    idx: &Index,
    node: &Node,
    id: u32,
    beside: Option<(Beside<'_>, &Children)>,
) -> Option<bool> {
    // What the index leaves out has to be read from the disk.
    let kept = |key| (!idx.leaves_out(key)).then_some(());
    let leaf = match node {
        Node::All => return Some(true),
        // Every term is looked at: whether the search is of this kind must not depend on the entry.
        Node::And(items) => {
            return items.iter().try_fold(true, |all, n| Some(holds(idx, n, id, beside)? && all));
        }
        Node::Or(items) => {
            return items.iter().try_fold(false, |any, n| Some(holds(idx, n, id, beside)? || any));
        }
        Node::Not(inner) => return holds(idx, inner, id, beside).map(|yes| !yes),
        Node::Leaf(leaf) => leaf,
    };
    Some(match leaf {
        Leaf::Text {
            target,
            matcher:
                matcher @ (Matcher::Contains(_) | Matcher::Equals(_) | Matcher::Regex(_) | Matcher::Wildcard(..)),
            folded,
        } => {
            let name_of = |id: u32| if *folded { idx.name_folded(id) } else { idx.name(id) };
            match target {
                Target::Name => plain_match(matcher, name_of(id)),
                Target::Path => plain_match(matcher, &path_text(idx, Some(id), *folded)),
                Target::Location => plain_match(matcher, &path_text(idx, idx.parent(id), *folded)),
                Target::ParentName => idx.parent(id).is_some_and(|p| plain_match(matcher, name_of(p))),
                Target::AncestorName => std::iter::successors(idx.parent(id), |&p| idx.parent(p))
                    .any(|p| plain_match(matcher, name_of(p))),
                _ => return None,
            }
        }
        Leaf::Extension { list, contains, folded } => has_extension(idx, id, list, *contains, *folded),
        Leaf::Folder(want) => idx.is_dir(id) == *want,
        Leaf::Size(cmp) => {
            kept(SortKey::Size)?;
            cmp.holds(i128::from(beside.and_then(|(b, _)| b.totals.get(id as usize).copied()).unwrap_or(0)))
        }
        Leaf::Time(field, cmp) => {
            kept(field.key())?;
            cmp.holds(i128::from(time_of(idx, id, *field)))
        }
        Leaf::TimePart { field, part, zone, cmp } => {
            kept(field.key())?;
            let t = time_of(idx, id, *field);
            t != 0 && cmp.holds(time_part(t, *part, zone))
        }
        Leaf::Attributes(mask) => idx.attributes(id) & mask == *mask,
        Leaf::NameLength { cmp, path: false } => cmp.holds(idx.name_length(id) as i128),
        Leaf::NameLength { cmp, path: true } => {
            let path = path_text(idx, Some(id), false);
            cmp.holds(path.iter().filter(|&&b| b & 0xC0 != 0x80).count() as i128)
        }
        Leaf::Depth(cmp) => {
            cmp.holds(std::iter::successors(idx.parent(id), |&p| idx.parent(p)).count() as i128)
        }
        Leaf::Parent { path, exact } => {
            idx.parent(id).is_some_and(|p| path_text(idx, Some(p), !exact) == *path)
        }
        Leaf::InFolder { path, exact } => std::iter::successors(idx.parent(id), |&p| idx.parent(p))
            .any(|p| path_text(idx, Some(p), !exact) == *path),
        // Those further down (`all`) stay with a new search: to count them is to go through every entry, as it does.
        Leaf::Count { files, folders, all: false, cmp } => {
            idx.is_dir(id)
                && beside.is_some_and(|(b, children)| {
                    let (f, d) = children.get(&id).copied().unwrap_or_default();
                    b.visible.is_none_or(|v| idx.is_open(v, id))
                        && cmp.holds(i128::from(if *files { f } else { 0 } + if *folders { d } else { 0 }))
                })
        }
        Leaf::RunCount(cmp) => cmp.holds(i128::from(run_of(beside, id).0)),
        Leaf::DateRun(cmp) => run_of(beside, id).1 != 0 && cmp.holds(i128::from(run_of(beside, id).1)),
        // Properties too: they are read from the files some time after the change, which is no change of the index, and who
        // may see them hangs on the file's own rights.
        _ => return None,
    })
}

pub(super) fn run_of(beside: Option<(Beside<'_>, &Children)>, id: u32) -> (u32, i64) {
    beside.and_then(|(b, _)| b.runs.get(&id).copied()).unwrap_or_default()
}

impl Index {
    /// How many files and folders the caller may see are in each of the folders `ids`, which are in order.
    pub(super) fn children_of(&self, ids: &[u32], visible: Option<&crate::Visibility>) -> Children {
        let mut wanted = Bits::zeros(self.len());
        ids.iter().filter(|&&id| self.is_dir(id)).for_each(|&id| wanted.set(id));
        let inside = self.parent.par_iter().enumerate().filter(|&(id, &parent)| {
            parent != NO_PARENT && wanted.has(parent) && self.flags[id] & crate::FLAG_DELETED == 0
        });
        let inside: Vec<u32> = inside.map(|(id, _)| id as u32).collect();
        let mut children = Children::new();
        for id in inside.into_iter().filter(|&id| visible.is_none_or(|v| self.is_visible(v, id))) {
            let (files, folders) = children.entry(self.parent[id as usize]).or_default();
            *if self.is_dir(id) { folders } else { files } += 1;
        }
        children
    }

    /// The path of an entry in folded names, as the paths of folders are compared.
    pub(crate) fn folded_path(&self, id: u32) -> Vec<u8> {
        path_text(self, Some(id), true)
    }
}

/// The path of an entry as `Context::path_of` writes it; of none, nothing.
pub(super) fn path_text(idx: &Index, id: Option<u32>, folded: bool) -> Vec<u8> {
    let mut chain: Vec<u32> = std::iter::successors(id, |&p| idx.parent(p)).collect();
    chain.reverse();
    let mut path = Vec::new();
    for (level, &id) in chain.iter().enumerate() {
        if level > 0 && path.last() != Some(&b'/') {
            path.push(b'/');
        }
        path.extend_from_slice(if folded { idx.name_folded(id) } else { idx.name(id) });
    }
    path
}

/// The dates the search compares with, some of which move with the time of day (`dm:today`, `dm:last5mins`).
pub(super) fn dates_of(node: &Node, out: &mut Vec<Cmp>) {
    match node {
        Node::And(items) | Node::Or(items) => items.iter().for_each(|n| dates_of(n, out)),
        Node::Not(inner) => dates_of(inner, out),
        Node::Leaf(Leaf::Time(_, cmp) | Leaf::DateRun(cmp)) => out.push(*cmp),
        _ => {}
    }
}

impl Index {
    /// The search for `text`, if a list of what it found at the time `made` (Unix seconds) can be kept up to date by looking
    /// at the entries that changed since and no others.
    pub fn follows(&self, text: &str, opts: &QueryOptions, made: i64) -> Option<Followed> {
        let tree = Parser::new(text, opts).top().ok()?;
        if !self.is_empty() {
            holds(self, &tree, 0, None)?;
        }
        let mut dates = Vec::new();
        dates_of(&tree, &mut dates);
        if !dates.is_empty() {
            let then = QueryOptions { now_unix: made, ..opts.clone() };
            let mut before = Vec::new();
            dates_of(&Parser::new(text, &then).top().ok()?, &mut before);
            if dates != before {
                return None;
            }
        }
        Some(Followed(tree))
    }
}

/// Whether the entry is a file with one of these extensions (`Leaf::Extension`).
pub(super) fn has_extension(idx: &Index, id: u32, list: &[Vec<u8>], contains: bool, folded: bool) -> bool {
    if idx.is_dir(id) {
        return false;
    }
    let name = if folded { idx.name_folded(id) } else { idx.name(id) };
    let dot = name.iter().rposition(|&c| c == b'.');
    let ext = dot.map_or(&[][..], |dot| &name[dot + 1..]);
    list.iter().any(|e| {
        if e.is_empty() && dot.is_some() {
            // `name.` has an empty extension, which is not none.
            false
        } else if contains {
            e.is_empty() && ext.is_empty() || !e.is_empty() && Finder::new(e).find(ext).is_some()
        } else if e.iter().any(|c| matches!(c, b'*' | b'?')) {
            std::str::from_utf8(e).is_ok_and(|e| wildcard_matches(e, ext))
        } else {
            ext == &e[..]
        }
    })
}
