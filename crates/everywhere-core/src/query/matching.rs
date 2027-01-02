//! Running the expression tree over the index: every term into a bitmap.

use super::*;

impl Context<'_> {
    pub(super) fn eval(&self, node: &Node) -> Bits {
        self.eval_in(node, self.live())
    }

    /// Whether the caller may see the properties of entry `id`: they may read the file, and each `.metadata.efu` above it,
    /// whose values the properties may hold.
    pub(super) fn props_readable(&self, id: u32) -> bool {
        self.caller.is_none_or(|(uid, gids)| self.idx.can_read_props(id, *uid, gids))
    }

    /// Whether the caller may read the file's contents.
    pub(super) fn readable(&self, id: u32) -> bool {
        self.caller.is_none_or(|(uid, gids)| self.idx.can_read(id, *uid, gids))
    }

    /// Whether the term asks for a size or date the index leaves out.
    pub(super) fn reads_left_out(&self, leaf: &Leaf) -> bool {
        match leaf {
            Leaf::Size(_) => self.idx.leaves_out(SortKey::Size),
            Leaf::Time(field, _) | Leaf::TimePart { field, .. } => match field {
                TimeField::Modified => self.idx.leaves_out(SortKey::Modified),
                TimeField::Created => self.idx.leaves_out(SortKey::Created),
                TimeField::Accessed => self.idx.leaves_out(SortKey::Accessed),
                TimeField::Changed | TimeField::Recent => false,
            },
            _ => false,
        }
    }

    /// Such a term, among the entries of `cand` and within the search's time.
    pub(super) fn left_out(&self, leaf: &Leaf, cand: &Bits) -> Bits {
        let idx = self.idx;
        let holds = |id: u32| match leaf {
            Leaf::Size(c) => {
                (self.totals.is_some() || !idx.is_dir(id))
                    && c.holds(i128::from(idx.shown_size(id, self.totals)))
            }
            Leaf::Time(field, c) => c.holds(i128::from(time_of(idx, id, *field))),
            Leaf::TimePart { field, part, zone, cmp } => {
                let t = time_of(idx, id, *field);
                t != 0 && cmp.holds(time_part(t, *part, zone))
            }
            _ => false,
        };
        let over = || self.content.is_some_and(|src| src.over());
        self.par_bits_within(Some(cand), || (), |_, id| !over() && holds(id))
    }

    /// Terms that read file contents, among the files of `cand` the caller may read.
    pub(super) fn reading(&self, leaf: &Leaf, cand: &Bits) -> Bits {
        let mut out = Bits::zeros(self.n);
        let Some(src) = self.content else { return out };
        // Looking at a file's size on disk or number reads nothing, so it needs no permission to read it.
        let needs_read = !matches!(
            leaf,
            Leaf::DiskSize(_)
                | Leaf::HardLinks(_)
                | Leaf::HardLinkNames(..)
                | Leaf::FileId(_)
                | Leaf::ParentFileId(_)
                | Leaf::TypeName(..)
                | Leaf::Running
                // Windows itself checks the right to read the owner.
                | Leaf::OwnerName(..)
        );
        // A folder has an ID, an owner and a type, but no contents, size on disk or link count of the kind a file has.
        let folders = matches!(
            leaf,
            Leaf::FileId(_)
                | Leaf::ParentFileId(_)
                | Leaf::OwnerName(..)
                | Leaf::TypeName(..)
                | Leaf::DateDeleted(_)
                | Leaf::SystemIndex(_)
        );
        // Only what is in a Recycle Bin has a deleted date: its `$I` file is the one read.
        let deleted = matches!(leaf, Leaf::DateDeleted(_));
        let ids: Vec<u32> = cand
            .ids()
            .into_iter()
            .filter(|&id| {
                if deleted {
                    return self.recycled_info(id).is_some();
                }
                if let Leaf::Shell(shell) = leaf {
                    return self.shell_applies(id, shell.files) && self.readable(id);
                }
                (folders || !self.idx.is_dir(id)) && (!needs_read || self.readable(id))
            })
            .collect();
        src.begin(ids.len() as u64);
        let hits: Vec<u32> = ids
            .par_iter()
            .copied()
            .filter(|&id| {
                let hit = match leaf {
                    Leaf::Content(needle) => src.contains(id, needle) == Some(true),
                    Leaf::ContentLines(test) => {
                        let len = self.idx.size(id).min(LINES_READ) as usize;
                        src.head(id, len).is_some_and(|data| test.holds(&data))
                    }
                    Leaf::Digest(algo, want) => {
                        src.digests(id).is_some_and(|d| d.get(*algo) == want.as_slice())
                    }
                    Leaf::DigestPart(algo, part) => src.digests(id).is_some_and(|d| {
                        d.get(*algo).iter().map(|b| format!("{b:02x}")).collect::<String>().contains(part)
                    }),
                    Leaf::DiskSize(c) => src.disk_size(id).is_some_and(|n| c.holds(i128::from(n))),
                    Leaf::ParentFileId(c) => src.parent_file_id(id).is_some_and(|n| c.holds(i128::from(n))),
                    Leaf::FileId(c) => src.file_id(id).is_some_and(|n| c.holds(i128::from(n))),
                    Leaf::HardLinks(c) => src.hard_links(id).is_some_and(|n| c.holds(i128::from(n))),
                    Leaf::ContainerCount(c) => {
                        src.container_count(id).is_some_and(|n| c.holds(i128::from(n)))
                    }
                    Leaf::StreamCount(c) => src.streams(id).is_some_and(|s| c.holds(s.len() as i128)),
                    Leaf::Shell(shell) => {
                        match (src.shell(id, &shell.name, shell.files == ShellFiles::All), &shell.want) {
                            (
                                Some(ShellValue::Text(text)),
                                ShellWant::Text(needles, case) | ShellWant::Any(needles, case),
                            ) => name_matches(Some(text), needles, *case),
                            (Some(ShellValue::Number(n)), ShellWant::Any(needles, case)) => {
                                name_matches(Some(n.to_string()), needles, *case)
                            }
                            (Some(ShellValue::Bool(yes)), ShellWant::Any(needles, case)) => {
                                name_matches(Some(if yes { "yes" } else { "no" }.to_owned()), needles, *case)
                            }
                            (Some(ShellValue::Bool(yes)), ShellWant::Bool(want)) => yes == *want,
                            (Some(ShellValue::Time(at)), ShellWant::Date(c)) => c.holds(i128::from(at)),
                            (Some(ShellValue::Number(n)), ShellWant::Stars(c)) => crate::props::stars(n)
                                .is_some_and(|s| c.as_ref().is_none_or(|c| c.holds(i128::from(s)))),
                            _ => false,
                        }
                    }
                    Leaf::DateDeleted(c) => self
                        .recycled_info(id)
                        .and_then(|info| src.head(info, 24))
                        .and_then(|head| crate::content::recycled_at(&head))
                        .is_some_and(|at| c.holds(i128::from(at))),
                    Leaf::OwnerName(needles, case) => name_matches(src.owner(id), needles, *case),
                    Leaf::TypeName(needles, case) => name_matches(src.type_name(id), needles, *case),
                    Leaf::Running => src.running(id),
                    Leaf::Bytes(test) => self.bytes_test(src, id, test),
                    Leaf::SystemIndex(query) => src.system_index(id, query) == Some(true),
                    Leaf::ContainerNames(needles, case) => src.container_names(id).is_some_and(|names| {
                        names.iter().any(|name| {
                            let hay = if *case { name.as_bytes().to_vec() } else { fold(name.as_bytes()) };
                            needles.iter().any(|needle| contains_bytes(&hay, needle))
                        })
                    }),
                    Leaf::HardLinkNames(text, case) => src.hard_link_paths(id).is_some_and(|paths| {
                        paths.iter().any(|p| {
                            if *case {
                                p.windows(text.len().max(1)).any(|w| w == text.as_slice())
                            } else {
                                p.to_ascii_lowercase()
                                    .windows(text.len().max(1))
                                    .any(|w| w == text.as_slice())
                            }
                        })
                    }),
                    _ => false,
                };
                src.step();
                hit
            })
            .collect();
        hits.into_iter().for_each(|id| out.set(id));
        out
    }

    /// Like `eval`, for terms that read files: only the files in `cand` are read.
    pub(super) fn eval_in(&self, node: &Node, cand: &Bits) -> Bits {
        if self.stopped() {
            return Bits::zeros(self.n);
        }
        match node {
            Node::All => Bits::ones(self.n),
            Node::Leaf(
                leaf @ (Leaf::Content(_)
                | Leaf::ContentLines(_)
                | Leaf::Digest(..)
                | Leaf::DigestPart(..)
                | Leaf::DiskSize(_)
                | Leaf::HardLinks(_)
                | Leaf::HardLinkNames(..)
                | Leaf::FileId(_)
                | Leaf::ParentFileId(_)
                | Leaf::ContainerCount(_)
                | Leaf::ContainerNames(..)
                | Leaf::StreamCount(_)
                | Leaf::DateDeleted(_)
                | Leaf::Bytes(_)
                | Leaf::Shell(_)
                | Leaf::OwnerName(..)
                | Leaf::TypeName(..)
                | Leaf::Running
                | Leaf::SystemIndex(_)),
            ) => self.reading(leaf, cand),
            Node::Leaf(leaf) if self.reads_left_out(leaf) => self.left_out(leaf, cand),
            Node::Leaf(Leaf::FromDisk(inner)) => self.props_from_disk(inner, cand),
            Node::Leaf(Leaf::SiblingText { value, case, files, folders }) => {
                self.sibling_text(value, *case, *files, *folders, Some(cand))
            }
            Node::Leaf(Leaf::Exists { value, case, files, folders }) => {
                self.exists(value, *case, *files, *folders, Some(cand))
            }
            Node::Leaf(Leaf::TemplateText { target, value, case }) => {
                self.template_text(*target, value, *case, Some(cand))
            }
            Node::Leaf(Leaf::Text {
                target:
                    target @ (Target::Signature
                    | Target::Encoding
                    | Target::Shortcut
                    | Target::Url
                    | Target::Streams),
                matcher,
                folded,
            }) => self.text_in(*target, matcher, *folded, Some(cand)),
            Node::Leaf(Leaf::TextAccents {
                target:
                    target @ (Target::Signature
                    | Target::Encoding
                    | Target::Shortcut
                    | Target::Url
                    | Target::Streams),
                matcher,
                ..
            }) => self.text_in(*target, matcher, true, Some(cand)),
            Node::Leaf(Leaf::TextAccents { target, matcher, keep_case }) => {
                self.text_accents(*target, matcher, *keep_case, Some(cand))
            }
            Node::And(items) => {
                // A grouping term looks at what the other terms found, so it goes last; its
                // options (`dupe-min:` and the like) are read from the same search.
                let is_group = |n: &&Node| matches!(n, Node::Leaf(Leaf::Group { .. }));
                let is_option = |n: &&Node| matches!(n, Node::Leaf(Leaf::DupeOption(_)));
                let mut acc: Option<Bits> = None;
                // Terms that read file contents wait for the cheap ones to narrow the files down.
                let plain = |n: &&Node| !is_group(n) && !is_option(n);
                // Matching a path means building the path of every entry, so those terms go after the cheap ones and look
                // only at the entries that are left.
                // So do sizes and dates the index leaves out: each is a look at the disk.
                let costly = |n: &&Node| {
                    matches!(n, Node::Leaf(leaf) if self.reads_left_out(leaf))
                        || matches!(
                            n,
                            Node::Leaf(Leaf::Text { target: Target::Path | Target::Location, .. })
                                | Node::Leaf(Leaf::Text {
                                    target: Target::Name,
                                    matcher: Matcher::Regex(_),
                                    ..
                                })
                                | Node::Leaf(
                                    Leaf::SiblingText { .. }
                                        | Leaf::Exists { .. }
                                        | Leaf::TemplateText { .. }
                                        // The folded match beside it has found the few names worth folding again.
                                        | Leaf::TextAccents { .. }
                                )
                        )
                };
                for item in items.iter().filter(plain).filter(|n| !n.reads_files()).filter(|n| !costly(n)) {
                    let bits = self.eval_in(item, cand);
                    match &mut acc {
                        Some(a) => a.and(&bits),
                        None => acc = Some(bits),
                    }
                }
                // The path terms first, then those expanded per entry.
                let is_text = |n: &&Node| matches!(n, Node::Leaf(Leaf::Text { .. }));
                let costly_items = items.iter().filter(plain).filter(|n| !n.reads_files()).filter(costly);
                for item in costly_items.clone().filter(is_text).chain(costly_items.filter(|n| !is_text(n))) {
                    // Expanded per entry: only the entries the other terms left are looked at.
                    if !matches!(item, Node::Leaf(Leaf::Text { .. })) {
                        let mut narrowed = cand.clone();
                        if let Some(a) = &acc {
                            narrowed.and(a);
                        }
                        let bits = self.eval_in(item, &narrowed);
                        match &mut acc {
                            Some(a) => a.and(&bits),
                            None => acc = Some(bits),
                        }
                    } else if let Node::Leaf(Leaf::Text { target, matcher, folded }) = item {
                        let bits =
                            self.text_in(*target, matcher, *folded, Some(acc.as_ref().unwrap_or(cand)));
                        match &mut acc {
                            Some(a) => a.and(&bits),
                            None => acc = Some(bits),
                        }
                    }
                }
                for item in items.iter().filter(|n| n.reads_files() && !is_group(n)) {
                    let mut narrowed = cand.clone();
                    if let Some(a) = &acc {
                        narrowed.and(a);
                    }
                    let bits = self.eval_in(item, &narrowed);
                    match &mut acc {
                        Some(a) => a.and(&bits),
                        None => acc = Some(bits),
                    }
                }
                let mut acc = acc.unwrap_or_else(|| self.live().clone());
                let mut opts = GroupOptions::default();
                for item in items.iter().filter(is_option) {
                    if let Node::Leaf(Leaf::DupeOption(opt)) = item {
                        match opt {
                            DupeOpt::Count(n) => opts.count = Some(*n),
                            DupeOpt::Min(n) => opts.min = *n,
                            DupeOpt::Max(n) => opts.max = Some(*n),
                            DupeOpt::DistinctSort(keys) => opts.sort.clone_from(keys),
                            DupeOpt::From { path, pattern, exact } => {
                                opts.from = Some(self.in_folder(path, pattern.as_ref(), *exact));
                            }
                        }
                    }
                }
                for item in items.iter().filter(is_group) {
                    if let Node::Leaf(Leaf::Group { kind, props, exact }) = item {
                        acc.and(self.seen());
                        acc = self.grouped(*kind, props, *exact, &acc, &opts);
                    }
                }
                acc
            }
            Node::Or(items) => {
                let mut acc = self.eval_in(&items[0], cand);
                for item in &items[1..] {
                    acc.or(&self.eval_in(item, cand));
                }
                acc
            }
            Node::Not(inner) => {
                let mut b = self.eval_in(inner, cand);
                b.not(self.n);
                b
            }
            Node::Leaf(leaf) => self.leaf(leaf),
        }
    }

    pub(super) fn leaf(&self, leaf: &Leaf) -> Bits {
        let idx = self.idx;
        match leaf {
            Leaf::Folder(want) => self.par_bits(|| (), |_, id| idx.is_dir(id) == *want),
            Leaf::Root => self.par_bits(|| (), |_, id| idx.parent[id as usize] == NO_PARENT),
            Leaf::Count { files, folders, all, cmp } => {
                let (file_counts, folder_counts) =
                    if *all { self.descendant_counts() } else { self.counts() };
                self.par_bits(
                    || (),
                    |_, id| {
                        let i = id as usize;
                        let n = if *files { file_counts[i] } else { 0 }
                            + if *folders { folder_counts[i] } else { 0 };
                        idx.is_dir(id) && self.opens(id) && cmp.holds(i128::from(n))
                    },
                )
            }
            Leaf::Child { inner, files, folders, all } if *all => {
                let mut matched = self.eval(inner);
                matched.and(self.seen());
                let mut out = Bits::zeros(self.n);
                // From the last entry back: when an entry is reached, everything below it has been seen.
                for id in (0..self.n as u32).rev() {
                    let parent = idx.parent[id as usize];
                    if parent == NO_PARENT || idx.flags[id as usize] & crate::FLAG_DELETED != 0 {
                        continue;
                    }
                    let kind_ok = if idx.is_dir(id) { *folders } else { *files };
                    if (matched.has(id) && kind_ok) || out.has(id) {
                        out.set(parent);
                    }
                }
                out
            }
            Leaf::Child { inner, files, folders, .. } => {
                let mut children = self.eval(inner);
                children.and(self.seen());
                let mut out = Bits::zeros(self.n);
                for id in children.ids() {
                    let parent = idx.parent[id as usize];
                    let dir = idx.is_dir(id);
                    if parent != NO_PARENT && (if dir { *folders } else { *files }) {
                        out.set(parent);
                    }
                }
                out
            }
            Leaf::Sibling { inner, files, folders } => {
                let mut matched = self.eval(inner);
                matched.and(self.seen());
                self.siblings(&matched, *files, *folders)
            }
            Leaf::SiblingText { value, case, files, folders } => {
                self.sibling_text(value, *case, *files, *folders, None)
            }
            Leaf::Exists { value, case, files, folders } => self.exists(value, *case, *files, *folders, None),
            Leaf::TemplateText { target, value, case } => self.template_text(*target, value, *case, None),
            Leaf::NumberText { target, cmp, integer, hex } => self.number_text(*target, cmp, *integer, *hex),
            Leaf::RegexMatch { group, matcher, folded } => self.par_bits(
                || (),
                |_, id| {
                    let captures = self.regex_captures(id);
                    captures.get(*group).is_some_and(|text| {
                        if *folded { plain_match(matcher, &fold(text)) } else { plain_match(matcher, text) }
                    })
                },
            ),
            Leaf::OwnerName(needles, case) => {
                let Some(src) = self.content else { return Bits::zeros(self.n) };
                self.par_bits(|| (), |_, id| name_matches(src.owner(id), needles, *case))
            }
            Leaf::TypeName(needles, case) => {
                let Some(src) = self.content else { return Bits::zeros(self.n) };
                self.par_bits(|| (), |_, id| name_matches(src.type_name(id), needles, *case))
            }
            Leaf::Running => {
                let Some(src) = self.content else { return Bits::zeros(self.n) };
                self.par_bits(|| (), |_, id| src.running(id))
            }
            Leaf::DateDeleted(_) | Leaf::Shell(_) | Leaf::SystemIndex(_) => {
                self.reading(leaf, &Bits::ones(self.n))
            }
            Leaf::FromDisk(inner) => self.props_from_disk(inner, &Bits::ones(self.n)),
            Leaf::StreamCount(c) => {
                let Some(src) = self.content else { return Bits::zeros(self.n) };
                self.par_bits(|| (), |_, id| src.streams(id).is_some_and(|s| c.holds(s.len() as i128)))
            }
            Leaf::ContainerCount(c) => {
                let Some(src) = self.content else { return Bits::zeros(self.n) };
                self.par_bits(|| (), |_, id| src.container_count(id).is_some_and(|n| c.holds(i128::from(n))))
            }
            Leaf::ContainerNames(needles, case) => {
                let Some(src) = self.content else { return Bits::zeros(self.n) };
                self.par_bits(
                    || (),
                    |_, id| {
                        let Some(names) = src.container_names(id) else { return false };
                        names.iter().any(|name| {
                            let hay = if *case { name.as_bytes().to_vec() } else { fold(name.as_bytes()) };
                            needles.iter().any(|needle| contains_bytes(&hay, needle))
                        })
                    },
                )
            }
            Leaf::Group { kind, props, exact } => {
                self.grouped(*kind, props, *exact, self.seen(), &GroupOptions::default())
            }
            // An option with no grouping term to refine matches everything.
            Leaf::DupeOption(_) | Leaf::ResultOption(_) => Bits::ones(self.n),
            Leaf::Content(_)
            | Leaf::ContentLines(_)
            | Leaf::Digest(..)
            | Leaf::DigestPart(..)
            | Leaf::DiskSize(_)
            | Leaf::HardLinks(_)
            | Leaf::HardLinkNames(..)
            | Leaf::FileId(_)
            | Leaf::ParentFileId(_)
            | Leaf::Bytes(_) => self.reading(leaf, self.live()),
            Leaf::Extra(extra) => self.extra(extra),
            Leaf::Size(c) if self.totals.is_some() => {
                let totals = self.totals.unwrap_or(&[]);
                // A file's own size (read from the disk when sizes are left out); a folder's total.
                self.par_bits(
                    || (),
                    |_, id| {
                        let size = if idx.is_dir(id) { totals[id as usize] } else { idx.size(id) };
                        c.holds(i128::from(size))
                    },
                )
            }
            Leaf::Size(c) => {
                self.par_bits(|| (), |_, id| !idx.is_dir(id) && c.holds(i128::from(idx.size(id))))
            }
            Leaf::RunCount(c) => {
                let runs = self.runs;
                self.par_bits(
                    || (),
                    |_, id| c.holds(i128::from(runs.and_then(|r| r.get(&id)).map_or(0, |r| r.0))),
                )
            }
            Leaf::DateRun(c) => {
                let runs = self.runs;
                self.par_bits(
                    || (),
                    |_, id| {
                        runs.and_then(|r| r.get(&id)).is_some_and(|r| r.1 != 0 && c.holds(i128::from(r.1)))
                    },
                )
            }
            Leaf::PropNum(prop, c) => self.props_bits(|p| prop.get(p).is_some_and(|v| c.holds(v))),
            Leaf::DateTaken(c) => self.props_bits(|p| PropNum::DateTaken.get(p).is_some_and(|v| c.holds(v))),
            Leaf::PropDate(which, c) => self.props_bits(|p| {
                let date = which.of(p);
                date != 0 && c.holds(i128::from(date))
            }),
            Leaf::Dimensions(w, h) => self.props_bits(|p| {
                PropNum::Width.get(p).is_some_and(|v| w.holds(v))
                    && h.holds(PropNum::Height.get(p).unwrap_or(0))
            }),
            Leaf::Time(f, c) => self.par_bits(|| (), |_, id| c.holds(i128::from(time_of(idx, id, *f)))),
            Leaf::TimePart { field, part, zone, cmp } => self.par_bits(
                || (),
                |_, id| {
                    let t = time_of(idx, id, *field);
                    t != 0 && cmp.holds(time_part(t, *part, zone))
                },
            ),
            Leaf::Owner(uids) => {
                // The owners come from a short table, so ask it once per distinct owner, not per entry.
                let owned: Vec<bool> = idx.perms.iter().map(|p| uids.contains(&p.uid)).collect();
                self.par_bits(|| (), |_, id| owned[usize::from(idx.perm[id as usize])])
            }
            Leaf::Attributes(mask) => self.par_bits(|| (), |_, id| idx.attributes(id) & mask == *mask),
            Leaf::Offline(want) => {
                use crate::attr::{OFFLINE, RECALL_ON_DATA_ACCESS, RECALL_ON_OPEN};
                let away = OFFLINE | RECALL_ON_OPEN | RECALL_ON_DATA_ACCESS;
                self.par_bits(|| (), |_, id| (idx.attributes(id) & away != 0) == *want)
            }
            Leaf::NameLength { cmp, path } => {
                if *path {
                    let table = self.paths(false);
                    self.par_bits(Vec::new, |buf, id| {
                        self.path_of(table, id, false, buf);
                        cmp.holds(buf.iter().filter(|&&b| b & 0xC0 != 0x80).count() as i128)
                    })
                } else {
                    self.par_bits(|| (), |_, id| cmp.holds(idx.name_length(id) as i128))
                }
            }
            Leaf::Depth(c) => {
                let depths = self.depths();
                self.par_bits(|| (), |_, id| c.holds(i128::from(depths[id as usize])))
            }
            Leaf::Extension { list, contains, folded } => {
                self.par_bits(|| (), |_, id| has_extension(idx, id, list, *contains, *folded))
            }
            Leaf::Parent { path, exact } => {
                let table = self.paths(!exact);
                // More than one folder can have the path: a removed one keeps its number, and names may differ in case.
                let hits: Vec<bool> = table.paths.iter().map(|p| p == path).collect();
                self.par_bits(
                    || (),
                    |_, id| {
                        let p = idx.parent[id as usize];
                        p != NO_PARENT && hits.get(table.slot[p as usize] as usize) == Some(&true)
                    },
                )
            }
            Leaf::InFolder { path, exact } => self.in_folder(path, None, *exact),
            Leaf::Text { target, matcher, folded } => self.text(*target, matcher, *folded),
            Leaf::TextAccents { target, matcher, keep_case } => {
                self.text_accents(*target, matcher, *keep_case, None)
            }
            Leaf::TextStripped { target, matcher, punctuation, whitespace, folded } => {
                self.text_stripped(*target, matcher, (*punctuation, *whitespace), *folded)
            }
        }
    }

    /// Entries whose name or path matches once punctuation and/or white-space is taken out of it.
    pub(super) fn text_stripped(
        &self,
        target: Target,
        matcher: &Matcher,
        (punctuation, whitespace): (bool, bool),
        folded: bool,
    ) -> Bits {
        let idx = self.idx;
        let finder = match matcher {
            Matcher::Contains(needle) => Some(Finder::new(needle)),
            _ => None,
        };
        let test = |hay: &[u8]| match matcher {
            Matcher::Contains(_) => finder.as_ref().is_some_and(|f| f.find(hay).is_some()),
            Matcher::Equals(text) => hay == &text[..],
            Matcher::Regex(re) | Matcher::Wildcard(re, _) => matches_text(re, hay),
            Matcher::Backtracking(re) => re.is_match(hay),
            Matcher::Soundex(code, whole) => sounds_like(hay, code, *whole),
            Matcher::Pinyin(text, initials) => text.iter().any(|t| crate::pinyin::matches(hay, t, *initials)),
            Matcher::Items(inner) => any_item(inner, hay),
        };
        if matches!(target, Target::Path | Target::Location) {
            let table = self.paths(folded);
            return self.par_bits(
                || (Vec::new(), Vec::new()),
                |(path, plain), id| {
                    self.text_path_of(table, id, folded, target, path);
                    plain.clear();
                    plain.extend_from_slice(&strip(path, punctuation, whitespace));
                    test(plain)
                },
            );
        }
        if matches!(target, Target::ContentType | Target::PerceivedType | Target::Kind) {
            return self.par_bits(Vec::new, |plain, id| {
                plain.clear();
                let text = self.derived_text(target, id);
                let text = if folded { fold(text) } else { text.to_vec() };
                plain.extend_from_slice(&strip(&text, punctuation, whitespace));
                test(plain)
            });
        }
        if matches!(target, Target::VolumeLabel | Target::NetworkIndexHost) {
            return self.par_bits(Vec::new, |plain, id| {
                plain.clear();
                let Some(label) = root_text(idx, target, id) else { return false };
                plain.extend_from_slice(&strip(label.as_bytes(), punctuation, whitespace));
                test(plain)
            });
        }
        if let Target::Shown(shown) = target {
            return self.par_bits(Vec::new, |plain, id| {
                plain.clear();
                let Some(text) = self.shown_text(shown, id) else { return false };
                let text = if folded { fold(text.as_bytes()) } else { text.into_bytes() };
                plain.extend_from_slice(&strip(&text, punctuation, whitespace));
                test(plain)
            });
        }
        if matches!(
            target,
            Target::Signature | Target::Encoding | Target::Shortcut | Target::Url | Target::Streams
        ) {
            return self.par_bits(Vec::new, |plain, id| {
                let Some(fact) = self.content_fact(id, target) else { return false };
                plain.clear();
                plain.extend_from_slice(&strip(&fact, punctuation, whitespace));
                test(plain)
            });
        }
        self.par_bits(Vec::new, |plain, id| {
            let name = if folded { idx.name_folded(id) } else { idx.name(id) };
            plain.clear();
            plain.extend_from_slice(&strip(name, punctuation, whitespace));
            test(plain)
        })
    }

    /// Entries whose lower-cased name or path, accents kept, matches (see `Leaf::TextAccents`). With `within`, only those
    /// are looked at.
    pub(super) fn text_accents(
        &self,
        target: Target,
        matcher: &Matcher,
        keep_case: bool,
        within: Option<&Bits>,
    ) -> Bits {
        let idx = self.idx;
        let fold_lower_into = |text: &[u8], out: &mut Vec<u8>| {
            if keep_case { unaccent_into(text, out) } else { fold_lower_into(text, out) }
        };
        let fold_lower = |text: &[u8]| {
            let mut out = Vec::with_capacity(text.len());
            fold_lower_into(text, &mut out);
            out
        };
        let finder = match matcher {
            Matcher::Contains(needle) => Some(Finder::new(needle)),
            _ => None,
        };
        let test = |hay: &[u8]| match matcher {
            Matcher::Contains(_) => finder.as_ref().is_some_and(|f| f.find(hay).is_some()),
            Matcher::Equals(text) => hay == &text[..],
            Matcher::Regex(re) | Matcher::Wildcard(re, _) => matches_text(re, hay),
            Matcher::Backtracking(re) => re.is_match(hay),
            Matcher::Soundex(code, whole) => sounds_like(hay, code, *whole),
            Matcher::Pinyin(text, initials) => text.iter().any(|t| crate::pinyin::matches(hay, t, *initials)),
            Matcher::Items(inner) => any_item(inner, hay),
        };
        if matches!(target, Target::Path | Target::Location) {
            let table = self.paths(false);
            return self.par_bits_within(
                within,
                || (Vec::new(), Vec::new()),
                |(path, lower), id| {
                    self.text_path_of(table, id, false, target, path);
                    lower.clear();
                    fold_lower_into(path, lower);
                    test(lower)
                },
            );
        }
        if matches!(target, Target::ContentType | Target::PerceivedType | Target::Kind) {
            return self.par_bits_within(
                within,
                || (),
                |_, id| test(&fold_lower(self.derived_text(target, id))),
            );
        }
        if matches!(target, Target::VolumeLabel | Target::NetworkIndexHost) {
            return self.par_bits_within(within, Vec::new, |buf, id| {
                buf.clear();
                let Some(label) = root_text(idx, target, id) else { return false };
                fold_lower_into(label.as_bytes(), buf);
                test(buf)
            });
        }
        if let Target::Shown(shown) = target {
            return self.par_bits_within(within, Vec::new, |buf, id| {
                buf.clear();
                let Some(text) = self.shown_text(shown, id) else { return false };
                fold_lower_into(text.as_bytes(), buf);
                test(buf)
            });
        }
        if matches!(
            target,
            Target::Signature | Target::Encoding | Target::Shortcut | Target::Url | Target::Streams
        ) {
            return self.par_bits_within(within, Vec::new, |buf, id| {
                let Some(fact) = self.content_fact(id, target) else { return false };
                buf.clear();
                fold_lower_into(&fact, buf);
                test(buf)
            });
        }
        self.par_bits_within(within, Vec::new, |buf, id| {
            buf.clear();
            fold_lower_into(idx.name(id), buf);
            test(buf)
        })
    }

    pub(super) fn text(&self, target: Target, matcher: &Matcher, folded: bool) -> Bits {
        self.text_in(target, matcher, folded, None)
    }

    /// Like `text`; with `within`, only those entries are looked at (the others cannot match), which saves the work of building
    /// the path of every entry when the other terms of a search have already narrowed them.
    pub(super) fn text_in(
        &self,
        target: Target,
        matcher: &Matcher,
        folded: bool,
        within: Option<&Bits>,
    ) -> Bits {
        let idx = self.idx;
        // The common case, plain text in names, is the substring scan over the name pool.
        if let (Target::Name, Matcher::Contains(needle)) = (target, matcher) {
            return Bits::from_ids(self.n, &idx.scan(needle, !folded, |_| true));
        }
        // A wildcard in names: the scan finds the names with its plain text, and the pattern is tried on those.
        if let (Target::Name, Matcher::Wildcard(re, literal)) = (target, matcher)
            && literal.len() >= 2
            && !literal.contains(&0)
        {
            return Bits::from_ids(self.n, &idx.scan(literal, !folded, |name| matches_text(re, name)));
        }
        let finder = match matcher {
            Matcher::Contains(needle) => Some(Finder::new(needle)),
            _ => None,
        };
        let test = |hay: &[u8]| match matcher {
            Matcher::Contains(_) => finder.as_ref().is_some_and(|f| f.find(hay).is_some()),
            Matcher::Equals(text) => hay == &text[..],
            Matcher::Regex(re) | Matcher::Wildcard(re, _) => matches_text(re, hay),
            Matcher::Backtracking(re) => re.is_match(hay),
            Matcher::Soundex(code, whole) => sounds_like(hay, code, *whole),
            Matcher::Pinyin(text, initials) => text.iter().any(|t| crate::pinyin::matches(hay, t, *initials)),
            Matcher::Items(inner) => any_item(inner, hay),
        };
        let name_of = |id: u32| if folded { idx.name_folded(id) } else { idx.name(id) };
        match target {
            Target::Name => {
                self.par_bits(|| (), |_, id| within.is_none_or(|w| w.has(id)) && test(name_of(id)))
            }
            Target::Stem => self.par_bits(
                || (),
                |_, id| {
                    let name = name_of(id);
                    let stem = match name.iter().rposition(|&c| c == b'.') {
                        Some(dot) if dot > 0 && !idx.is_dir(id) => &name[..dot],
                        _ => name,
                    };
                    test(stem)
                },
            ),
            Target::ParentName | Target::AncestorName => self.par_bits(
                || (),
                |_, id| {
                    if within.is_some_and(|w| !w.has(id)) {
                        return false;
                    }
                    let mut parent = idx.parent[id as usize];
                    while parent != NO_PARENT {
                        if test(name_of(parent)) {
                            return true;
                        }
                        if target == Target::ParentName {
                            return false;
                        }
                        parent = idx.parent[parent as usize];
                    }
                    false
                },
            ),
            Target::Path | Target::Location
                if let Some(found) = self.path_contains(matcher, folded, target, within) =>
            {
                found
            }
            Target::Path | Target::Location => {
                let table = self.paths(folded);
                self.par_bits(Vec::new, |buf, id| {
                    if within.is_some_and(|w| !w.has(id)) {
                        return false;
                    }
                    self.text_path_of(table, id, folded, target, buf);
                    test(buf)
                })
            }
            Target::Prop(prop) => self.props_bits(|p| {
                prop.get(p)
                    .is_some_and(|v| if folded { test(&fold(v.as_bytes())) } else { test(v.as_bytes()) })
            }),
            Target::ContentType | Target::PerceivedType | Target::Kind => self.par_bits(
                || (),
                |_, id| {
                    within.is_none_or(|w| w.has(id)) && {
                        let text = self.derived_text(target, id);
                        if folded { test(&fold(text)) } else { test(text) }
                    }
                },
            ),
            Target::VolumeLabel | Target::NetworkIndexHost => self.par_bits(
                || (),
                |_, id| {
                    if within.is_some_and(|w| !w.has(id)) {
                        return false;
                    }
                    let Some(label) = root_text(idx, target, id) else { return false };
                    if folded { test(&fold(label.as_bytes())) } else { test(label.as_bytes()) }
                },
            ),
            Target::Shown(shown) => self.par_bits(
                || (),
                |_, id| {
                    if within.is_some_and(|w| !w.has(id)) {
                        return false;
                    }
                    let Some(text) = self.shown_text(shown, id) else { return false };
                    if folded { test(&fold(text.as_bytes())) } else { test(text.as_bytes()) }
                },
            ),
            Target::Signature | Target::Encoding | Target::Shortcut | Target::Url | Target::Streams => self
                .par_bits(Vec::new, |buf, id| {
                    if within.is_some_and(|w| !w.has(id)) {
                        return false;
                    }
                    let Some(fact) = self.content_fact(id, target) else { return false };
                    if folded {
                        buf.clear();
                        fold_into(&fact, buf);
                        test(buf)
                    } else {
                        test(&fact)
                    }
                }),
        }
    }

    /// The entries whose path (or whose folder's path) has the text, without the table of every folder's path, which a change
    /// to the index lets go: a search like `E:` made it anew each time. The text can end only in a name or at the
    /// separator behind a folder; whatever is below such an entry has it in its path too.
    fn path_contains(
        &self,
        matcher: &Matcher,
        folded: bool,
        target: Target,
        within: Option<&Bits>,
    ) -> Option<Bits> {
        let idx = self.idx;
        let Matcher::Contains(needle) = matcher else { return None };
        if needle.is_empty() || needle.contains(&0) {
            return None;
        }
        let name_of = |id| if folded { idx.name_folded(id) } else { idx.name(id) };
        // Its own path has the text, or only what is in it has (the text ends at the separator).
        let (own, above): (Vec<u32>, Vec<u32>) = match needle.iter().rposition(|&c| c == b'/') {
            None => (idx.scan(needle, !folded, |_| true), Vec::new()),
            Some(at) => {
                let inside = at + 1 == needle.len();
                let text = if inside { &needle[..at] } else { &needle[..] };
                let cut = text.iter().rposition(|&c| c == b'/');
                let last = &text[cut.map_or(0, |cut| cut + 1)..];
                // (Names of roots have separators in them: `/`, `C:/`. There are few.)
                let fits = |name: &[u8]| match cut {
                    _ if name.contains(&b'/') => true,
                    Some(_) if inside => name == last,
                    Some(_) => name.starts_with(last),
                    None => name.ends_with(last),
                };
                let mut candidates: Vec<u32> = if last.is_empty() {
                    (0..self.n as u32).filter(|&id| idx.is_dir(id)).collect()
                } else {
                    idx.scan(last, !folded, fits)
                };
                candidates.extend((0..self.n as u32).filter(|&id| idx.parent(id).is_none()));
                let finder = Finder::new(needle);
                let hits: Vec<(u32, bool)> = candidates
                    .into_par_iter()
                    .filter_map(|id| {
                        // As much of the path as the text can reach, from the entry up.
                        let mut tail = name_of(id).to_vec();
                        let mut above = idx.parent(id);
                        while let Some(parent) = above
                            && tail.len() <= needle.len() + name_of(id).len()
                        {
                            let name = name_of(parent);
                            let mut longer = Vec::with_capacity(name.len() + 1 + tail.len());
                            longer.extend_from_slice(name);
                            if name.last() != Some(&b'/') {
                                longer.push(b'/');
                            }
                            longer.extend_from_slice(&tail);
                            tail = longer;
                            above = idx.parent(parent);
                        }
                        if finder.find(&tail).is_some() {
                            return Some((id, true));
                        }
                        if !inside || !idx.is_dir(id) {
                            return None;
                        }
                        tail.push(b'/');
                        finder.find(&tail).map(|_| (id, false))
                    })
                    .collect();
                let ids = |own| hits.iter().filter(|hit| hit.1 == own).map(|hit| hit.0).collect();
                (ids(true), ids(false))
            }
        };
        let own = Bits::from_ids(self.n, &own);
        // The folders everything below which has the text: an entry comes after the folder it is in.
        let mut whole = Bits::from_ids(self.n, &above);
        for id in 0..self.n as u32 {
            if idx.is_dir(id) && (own.has(id) || idx.parent(id).is_some_and(|parent| whole.has(parent))) {
                whole.set(id);
            }
        }
        // Of a folder the text ends behind, its own path has the text only when one above it says so.
        Some(self.par_bits_within(
            within,
            || (),
            |_, id| match (target, idx.parent(id)) {
                (Target::Location, None) => false,
                (Target::Location, Some(parent)) => {
                    own.has(parent) || idx.parent(parent).is_some_and(|folder| whole.has(folder))
                }
                (_, parent) => own.has(id) || parent.is_some_and(|parent| whole.has(parent)),
            },
        ))
    }

    /// The content type or encoding of entry `id`, read from the first bytes of the file.
    pub(super) fn content_fact(&self, id: u32, target: Target) -> Option<Vec<u8>> {
        let src = self.content?;
        match target {
            Target::Signature => {
                crate::content::signature(&src.head(id, 16)?).map(|text| text.as_bytes().to_vec())
            }
            // Only shortcut files are read: `.lnk` for the target, `.url` for the URL.
            Target::Streams => Some(src.streams(id)?.join(";").into_bytes()),
            Target::Shortcut | Target::Url => {
                let ext: &[u8] = if target == Target::Url { b".url" } else { b".lnk" };
                if self.idx.is_dir(id) || !self.idx.name_folded(id).ends_with(ext) {
                    return None;
                }
                let head = src.head(id, 64 * 1024)?;
                let text = if target == Target::Url {
                    crate::content::url_of(&head)
                } else {
                    crate::content::shortcut_target(&head)
                };
                text.map(String::into_bytes)
            }
            _ => Some(crate::content::encoding(&src.head(id, 64)?).as_bytes().to_vec()),
        }
    }

    /// The content type of entry `id`, from its folded extension, for `content-type:`.
    /// The text a target worked out from the name has: the content type, perceived type or kind.
    pub(super) fn derived_text(&self, target: Target, id: u32) -> &'static [u8] {
        let name = self.idx.name_folded(id);
        let ext = name.iter().rposition(|&c| c == b'.').map_or(&[][..], |dot| &name[dot + 1..]);
        let folder = self.idx.is_dir(id);
        match target {
            Target::PerceivedType => crate::mime::perceived_type(ext, folder).as_bytes(),
            Target::Kind => crate::mime::kind(ext, folder).as_bytes(),
            _ => self.content_type_of(id),
        }
    }

    pub(super) fn content_type_of(&self, id: u32) -> &'static [u8] {
        let name = self.idx.name_folded(id);
        let ext = name.iter().rposition(|&c| c == b'.').map_or(&[][..], |dot| &name[dot + 1..]);
        self.content_type
            .and_then(|registered| registered(ext))
            .or_else(|| crate::mime::content_type(ext))
            .map_or(&[][..], str::as_bytes)
    }
}
