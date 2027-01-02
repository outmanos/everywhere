//! What is known of the index while a search runs over it: the bitmaps, and what is looked up once and kept.

use super::*;

/// One bit per entry.
#[derive(Clone)]
pub(super) struct Bits(pub(super) Vec<u64>);

impl Bits {
    pub(super) fn zeros(n: usize) -> Bits {
        Bits(vec![0; n.div_ceil(64)])
    }

    pub(super) fn ones(n: usize) -> Bits {
        let mut b = Bits(vec![u64::MAX; n.div_ceil(64)]);
        b.clear_tail(n);
        b
    }

    pub(super) fn clear_tail(&mut self, n: usize) {
        if !n.is_multiple_of(64)
            && let Some(last) = self.0.last_mut()
        {
            *last &= (1u64 << (n % 64)) - 1;
        }
    }

    pub(super) fn has(&self, id: u32) -> bool {
        self.0[id as usize / 64] >> (id % 64) & 1 == 1
    }

    pub(super) fn set(&mut self, id: u32) {
        self.0[id as usize / 64] |= 1 << (id % 64);
    }

    pub(super) fn from_ids(n: usize, ids: &[u32]) -> Bits {
        let mut b = Bits::zeros(n);
        for &id in ids {
            b.set(id);
        }
        b
    }

    pub(super) fn and(&mut self, other: &Bits) {
        self.0.iter_mut().zip(&other.0).for_each(|(a, b)| *a &= b);
    }

    pub(super) fn or(&mut self, other: &Bits) {
        self.0.iter_mut().zip(&other.0).for_each(|(a, b)| *a |= b);
    }

    pub(super) fn not(&mut self, n: usize) {
        self.0.iter_mut().for_each(|a| *a = !*a);
        self.clear_tail(n);
    }

    pub(super) fn ids(&self) -> Vec<u32> {
        // Each piece of the bits fills its own piece of the list, so a search that finds millions uses every core.
        const WORDS: usize = 4096;
        let counts: Vec<usize> = self
            .0
            .par_chunks(WORDS)
            .map(|words| words.iter().map(|w| w.count_ones() as usize).sum())
            .collect();
        let mut out = vec![0u32; counts.iter().sum()];
        let mut rest = out.as_mut_slice();
        let mut pieces = Vec::with_capacity(counts.len());
        for (chunk, &count) in counts.iter().enumerate() {
            let (piece, tail) = std::mem::take(&mut rest).split_at_mut(count);
            pieces.push((chunk, piece));
            rest = tail;
        }
        pieces.into_par_iter().filter(|(_, piece)| !piece.is_empty()).for_each(|(chunk, piece)| {
            let mut slots = piece.iter_mut();
            for (w, &word) in self.0[chunk * WORDS..].iter().take(WORDS).enumerate() {
                let mut bits = word;
                while bits != 0 {
                    let Some(slot) = slots.next() else { return };
                    *slot = ((chunk * WORDS + w) * 64) as u32 + bits.trailing_zeros();
                    bits &= bits - 1;
                }
            }
        });
        out
    }
}

/// Entries' full paths, folded or exact, for terms that look at the whole path. Only folders
/// get a stored path; an entry's path is its folder's path, a separator and its name.
#[derive(Debug)]
pub(crate) struct PathTable {
    pub(super) slot: Vec<u32>,
    pub(super) paths: Vec<Vec<u8>>,
}

/// A path table bigger than this is not kept on the index.
pub(super) const KEPT_PATHS_BYTES: usize = 64 << 20;

impl PathTable {
    pub(super) fn bytes(&self) -> usize {
        self.slot.len() * 4
            + self.paths.iter().map(|path| path.len() + std::mem::size_of::<Vec<u8>>()).sum::<usize>()
    }
}

/// Things worked out from an index that stay true as long as it does (an index is never changed; a change makes a new
/// one), so a search that needs them finds them ready after the first. They cost memory only once a search asks for them.
#[derive(Debug, Default)]
pub(crate) struct Derived {
    pub(super) folded_paths: OnceLock<PathTable>,
    pub(super) exact_paths: OnceLock<PathTable>,
    /// Folder entry to its `.metadata.efu` entry, for the folders that have one.
    pub(super) metadata_files: OnceLock<std::collections::HashMap<u32, u32>>,
}

impl Derived {
    pub(crate) fn heap_bytes(&self) -> usize {
        let paths = [&self.folded_paths, &self.exact_paths].into_iter().filter_map(OnceLock::get);
        paths.map(PathTable::bytes).sum::<usize>()
            + self.metadata_files.get().map_or(0, |files| files.capacity() * 9)
    }

    pub(crate) fn metadata_files(&self, idx: &Index) -> &std::collections::HashMap<u32, u32> {
        self.metadata_files.get_or_init(|| {
            let name = crate::props::metadata::FILE_NAME.as_bytes();
            let mut found = std::collections::HashMap::new();
            for id in 0..idx.len() as u32 {
                let entry = idx.name(id);
                let same = if cfg!(windows) { entry.eq_ignore_ascii_case(name) } else { entry == name };
                if same
                    && !idx.is_dir(id)
                    && !idx.is_deleted(id)
                    && !idx.is_untouched(id)
                    && let Some(folder) = idx.parent(id)
                {
                    found.insert(folder, id);
                }
            }
            found
        })
    }
}

/// Per-thread work for `exists:` and substituted `sibling:`: the folders already resolved for an
/// entry's parent, compiled wildcard patterns, and the expanded value being built.
#[derive(Default)]
pub(super) struct LookupState {
    pub(super) folders: std::collections::HashMap<(u32, bool, Vec<u8>), Option<u32>>,
    /// Whether a folder holds a name with wildcards: the same for every entry that asks.
    pub(super) held: std::collections::HashMap<(u32, Vec<u8>), bool>,
    pub(super) value: Vec<u8>,
}

impl LookupState {
    /// Entries next to each other ask mostly the same; one for each entry of the index would take gigabytes.
    const REMEMBERED: usize = 4096;

    /// `map`, emptied when it has grown to what is worth remembering.
    pub(super) fn small<K, V>(
        map: &mut std::collections::HashMap<K, V>,
    ) -> &mut std::collections::HashMap<K, V> {
        if map.len() >= Self::REMEMBERED {
            map.clear();
        }
        map
    }
}

/// Entries in the order of a hash of their folder and folded name: the hash in the top half, the entry's number in the rest.
pub(super) struct Names {
    pub(super) hasher: std::hash::RandomState,
    pub(super) slots: Vec<u64>,
}

impl Names {
    const HASH: u64 = 0xffff_ffff << 32;
}

pub(super) struct Context<'a> {
    pub(super) idx: &'a Index,
    pub(super) n: usize,
    /// Used only when the table is too big to keep on the index (see `paths`).
    pub(super) folded_paths: OnceLock<PathTable>,
    pub(super) exact_paths: OnceLock<PathTable>,
    pub(super) depths: OnceLock<Vec<u16>>,
    pub(super) live: OnceLock<Bits>,
    /// Per folder: how many live files and live folders it holds.
    pub(super) counts: OnceLock<(Vec<u32>, Vec<u32>)>,
    /// Per folder: how many files and folders are anywhere below it.
    pub(super) descendants: OnceLock<(Vec<u32>, Vec<u32>)>,
    /// Folder paths to their entries, for the folders `exists:` resolves.
    pub(super) folder_ids_folded: OnceLock<std::collections::HashMap<Vec<u8>, u32>>,
    pub(super) folder_ids_exact: OnceLock<std::collections::HashMap<Vec<u8>, u32>>,
    /// Live children by parent, for `exists:` and substituted `sibling:`.
    pub(super) children: OnceLock<Vec<Vec<u32>>>,
    /// The live entries by folder and folded name, for `exists:`.
    pub(super) names: OnceLock<Names>,
    /// Regular expressions of other terms, whose captures `$0:`-`$9:` recall.
    pub(super) captures: Vec<(Target, Regex, bool)>,
    /// What the caller may see, for lookups that reach past the entry's own folder (`exists:` names any path).
    pub(super) visibility: OnceLock<std::sync::Arc<crate::Visibility>>,
    /// The live entries the caller may see: what a term may look at beside the entry it tests.
    pub(super) seen: OnceLock<Bits>,
    /// Properties read from file contents, and who may see them.
    pub(super) props: Option<&'a dyn PropSource>,
    pub(super) caller: Option<&'a (u32, Vec<u32>)>,
    /// Where hashes and file text come from, when the search may read file contents.
    pub(super) content: Option<&'a dyn ContentSource>,
    /// Folders count the files below them in `size:`.
    pub(super) totals: Option<&'a crate::Sizes>,
    pub(super) runs: Option<&'a Runs>,
    pub(super) domain: Option<&'a [bool]>,
    /// How `to-string:` writes dates, and the offset it writes them in when it does so itself.
    pub(super) date_text: Option<fn(i64) -> Option<String>>,
    pub(super) zone: Zone,
    pub(super) content_type: Option<ContentTypeOf>,
    pub(super) stop: Option<&'a std::sync::atomic::AtomicBool>,
}

impl<'a> Context<'a> {
    /// Whether the search was told to stop: what it finds from here on is thrown away.
    pub(super) fn stopped(&self) -> bool {
        self.stop.is_some_and(|stop| stop.load(std::sync::atomic::Ordering::Relaxed))
    }

    pub(super) fn new(
        idx: &'a Index,
        props: Option<&'a dyn PropSource>,
        caller: Option<&'a (u32, Vec<u32>)>,
        content: Option<&'a dyn ContentSource>,
        totals: Option<&'a crate::Sizes>,
        runs: Option<&'a Runs>,
        domain: Option<&'a [bool]>,
    ) -> Self {
        Self {
            totals,
            runs,
            domain,
            props,
            caller,
            content,
            idx,
            n: idx.len(),
            folded_paths: OnceLock::new(),
            exact_paths: OnceLock::new(),
            depths: OnceLock::new(),
            live: OnceLock::new(),
            counts: OnceLock::new(),
            descendants: OnceLock::new(),
            folder_ids_folded: OnceLock::new(),
            folder_ids_exact: OnceLock::new(),
            children: OnceLock::new(),
            names: OnceLock::new(),
            captures: Vec::new(),
            visibility: OnceLock::new(),
            seen: OnceLock::new(),
            date_text: None,
            zone: Zone::fixed(0),
            content_type: None,
            stop: None,
        }
    }

    /// The text `to-string:` compares for entry `id`: a date as it is shown, a number in digits.
    pub(super) fn shown_text(&self, shown: Shown, id: u32) -> Option<String> {
        let date = |at: i64| (at > 0).then(|| self.date_as_text(at)).flatten();
        match shown {
            Shown::Time(field) => date(time_of(self.idx, id, field)),
            Shown::Size => (!self.idx.is_dir(id)).then(|| self.idx.size(id).to_string()),
            _ => {
                let p = self.props?.get(id)?;
                if !self.props_readable(id) {
                    return None;
                }
                match shown {
                    Shown::Num(num) => num.get(p).map(|v| v.to_string()),
                    Shown::Date(which) => date(which.of(p)),
                    Shown::DateTaken => date(PropNum::DateTaken.get(p).unwrap_or(0) as i64),
                    Shown::Time(_) | Shown::Size => None,
                }
            }
        }
    }

    pub(super) fn date_as_text(&self, at: i64) -> Option<String> {
        if let Some(text) = self.date_text {
            return text(at);
        }
        let unix = (at - 116_444_736_000_000_000).div_euclid(10_000_000);
        let secs = unix + self.zone.offset(unix);
        let (y, m, d) = civil_from_days(secs.div_euclid(86_400));
        let minute = secs.rem_euclid(86_400) / 60;
        Some(format!("{y:04}-{m:02}-{d:02} {:02}:{:02}", minute / 60, minute % 60))
    }

    /// Entries whose properties satisfy `test`, among those the caller may read.
    pub(super) fn props_bits(&self, test: impl Fn(PropsRef<'_>) -> bool + Sync) -> Bits {
        let mut out = Bits::zeros(self.n);
        if let Some(src) = self.props {
            // The source may follow a later version of the index than this one, with entries past its end.
            for id in src.matching(&|id, p| (id as usize) < self.n && self.props_readable(id) && test(p)) {
                out.set(id);
            }
        }
        out
    }

    /// Entries that have not been removed.
    pub(super) fn live(&self) -> &Bits {
        self.live.get_or_init(|| {
            let mut live = Bits::zeros(self.n);
            live.0.par_chunks_mut(256).enumerate().for_each(|(chunk, words)| {
                for (w, word) in words.iter_mut().enumerate() {
                    for b in 0..64 {
                        let id = (chunk * 256 + w) * 64 + b;
                        if id < self.n
                            && self.idx.flags[id] & (crate::FLAG_DELETED | crate::FLAG_IMPLIED) == 0
                            && self.domain.is_none_or(|domain| domain.get(id).copied().unwrap_or(false))
                        {
                            *word |= 1 << b;
                        }
                    }
                }
            });
            live
        })
    }

    /// The live entries the caller may see. A folder may be listed to an account that may not look inside it, so a term
    /// about its children, about how many it has, or about others that share a name or size, asks only these: with
    /// the rest it would tell what is in there.
    pub(super) fn seen(&self) -> &Bits {
        self.seen.get_or_init(|| {
            let mut seen = self.live().clone();
            if self.caller.is_some() {
                seen.and(&self.par_bits(|| (), |_, id| self.sees(id)));
            }
            seen
        })
    }

    pub(super) fn counts(&self) -> &(Vec<u32>, Vec<u32>) {
        self.counts.get_or_init(|| {
            let (mut files, mut folders) = (vec![0u32; self.n], vec![0u32; self.n]);
            for id in 0..self.n {
                let parent = self.idx.parent[id];
                if parent == NO_PARENT
                    || self.idx.flags[id] & crate::FLAG_DELETED != 0
                    || !self.sees(id as u32)
                {
                    continue;
                }
                if self.idx.flags[id] & FLAG_DIR != 0 {
                    folders[parent as usize] += 1;
                } else {
                    files[parent as usize] += 1;
                }
            }
            (files, folders)
        })
    }

    /// How many files and folders are anywhere below each folder: one pass from the last entry back, since a
    /// parent always comes before its children.
    pub(super) fn descendant_counts(&self) -> &(Vec<u32>, Vec<u32>) {
        self.descendants.get_or_init(|| {
            let (mut files, mut folders) = (vec![0u32; self.n], vec![0u32; self.n]);
            for id in (0..self.n).rev() {
                let parent = self.idx.parent[id];
                if parent == NO_PARENT
                    || self.idx.flags[id] & crate::FLAG_DELETED != 0
                    || !self.sees(id as u32)
                {
                    continue;
                }
                let p = parent as usize;
                if self.idx.flags[id] & FLAG_DIR != 0 {
                    folders[p] = folders[p].saturating_add(1 + folders[id]);
                    files[p] = files[p].saturating_add(files[id]);
                } else {
                    files[p] = files[p].saturating_add(1);
                }
            }
            (files, folders)
        })
    }

    /// Marks the entries of the folders that match (`path`, or `pattern` when there are wildcards)
    /// and everything below them.
    pub(super) fn in_folder(&self, path: &[u8], pattern: Option<&Regex>, exact: bool) -> Bits {
        let idx = self.idx;
        let table = self.paths(!exact);
        let hits: Vec<bool> = table
            .paths
            .iter()
            .map(|p| match pattern {
                Some(re) => matches_text(re, p),
                None => p == path,
            })
            .collect();
        if !hits.contains(&true) {
            return Bits::zeros(self.n);
        }
        // Mark the folders and everything below; parents come first, so one pass is enough.
        let mut inside = vec![false; self.n];
        for id in 0..self.n {
            let slot = table.slot[id];
            inside[id] = (slot != u32::MAX && hits[slot as usize])
                || (idx.parent[id] != NO_PARENT && inside[idx.parent[id] as usize]);
        }
        self.par_bits(
            || (),
            |_, id| {
                let p = idx.parent[id as usize];
                p != NO_PARENT && inside[p as usize]
            },
        )
    }

    /// Entries whose name or text value, read as a number, satisfies `cmp` (`to-integer:`, `to-number:`).
    pub(super) fn number_text(&self, target: Target, cmp: &NumberCmp, integer: bool, hex: bool) -> Bits {
        let idx = self.idx;
        let read = |bytes: &[u8]| if hex { hex_prefix(bytes) } else { number_prefix(bytes, integer) };
        let test = |bytes: &[u8]| read(bytes).is_some_and(|v| cmp.holds(v));
        match target {
            Target::Name => self.par_bits(|| (), |_, id| test(idx.name(id))),
            Target::Stem => self.par_bits(
                || (),
                |_, id| {
                    let name = idx.name(id);
                    let stem = match name.iter().rposition(|&c| c == b'.') {
                        Some(dot) if dot > 0 && !idx.is_dir(id) => &name[..dot],
                        _ => name,
                    };
                    test(stem)
                },
            ),
            Target::Prop(prop) => self
                .props_bits(|p| prop.get(p).and_then(|v| read(v.as_bytes())).is_some_and(|n| cmp.holds(n))),
            _ => Bits::zeros(self.n),
        }
    }

    /// Entries that have a sibling among `matched`: another entry in the same parent folder. `files` and
    /// `folders` say which kinds of sibling count.
    pub(super) fn siblings(&self, matched: &Bits, files: bool, folders: bool) -> Bits {
        let idx = self.idx;
        let mut count = vec![0u16; self.n];
        let mut first = vec![u32::MAX; self.n];
        for id in matched.ids() {
            let parent = idx.parent[id as usize];
            if parent == NO_PARENT || idx.flags[id as usize] & crate::FLAG_DELETED != 0 {
                continue;
            }
            let kind_ok = if idx.is_dir(id) { folders } else { files };
            if !kind_ok {
                continue;
            }
            let p = parent as usize;
            count[p] = count[p].saturating_add(1);
            if first[p] == u32::MAX {
                first[p] = id;
            }
        }
        self.par_bits(
            || (),
            |_, id| {
                let parent = idx.parent[id as usize];
                if parent == NO_PARENT || idx.flags[id as usize] & crate::FLAG_DELETED != 0 {
                    return false;
                }
                let p = parent as usize;
                count[p] >= 2 || (count[p] == 1 && first[p] != id)
            },
        )
    }

    /// Whether the caller may see the entry (everything, for a search with no caller). `exists:` can name a file
    /// anywhere, so without this it would tell a user that a file exists in a folder closed to them.
    pub(super) fn sees(&self, id: u32) -> bool {
        self.visibility().is_none_or(|v| self.idx.is_visible(v, id))
    }

    /// Whether the caller may look inside the folder: how much a closed one holds is not known to them.
    pub(super) fn opens(&self, id: u32) -> bool {
        self.visibility().is_none_or(|v| self.idx.is_open(v, id))
    }

    pub(super) fn visibility(&self) -> Option<&crate::Visibility> {
        let (uid, gids) = self.caller?;
        Some(self.visibility.get_or_init(|| std::sync::Arc::new(self.idx.visible_to(*uid, gids))))
    }

    /// For a `$R...` entry in a Recycle Bin (`$Recycle.Bin`, or a folder in it), the `$I...` file beside it that the
    /// caller may read, which holds when it was deleted.
    pub(super) fn recycled_info(&self, id: u32) -> Option<u32> {
        let name = self.idx.name_folded(id);
        let rest = name.strip_prefix(b"$r")?;
        let parent = self.idx.parent[id as usize];
        if parent == NO_PARENT {
            return None;
        }
        let bin = |folder: u32| self.idx.name_folded(folder) == b"$recycle.bin";
        let grand = self.idx.parent[parent as usize];
        if !bin(parent) && (grand == NO_PARENT || !bin(grand)) {
            return None;
        }
        self.children()[parent as usize].iter().copied().find(|&sib| {
            let other = self.idx.name_folded(sib);
            other.len() == name.len()
                && other.starts_with(b"$i")
                && &other[2..] == rest
                && !self.idx.is_dir(sib)
                && self.readable(sib)
        })
    }

    /// A property term over the files of `cand` whose properties are read, read from those files now (`from-disk:`).
    pub(super) fn props_from_disk(&self, inner: &Leaf, cand: &Bits) -> Bits {
        let Some(src) = self.content else { return Bits::zeros(self.n) };
        let ids: Vec<u32> = cand
            .ids()
            .into_iter()
            .filter(|&id| {
                if self.idx.is_dir(id) || !self.readable(id) {
                    return false;
                }
                let name = self.idx.name_folded(id);
                name.iter()
                    .rposition(|&c| c == b'.')
                    .is_some_and(|dot| crate::props::is_candidate(&name[dot + 1..]))
            })
            .collect();
        src.begin(ids.len() as u64);
        let read: std::collections::HashMap<u32, Props> = ids
            .par_iter()
            .filter_map(|&id| {
                let props = src.props(id);
                src.step();
                props.map(|p| (id, p))
            })
            .collect();
        let disk = DiskProps(read);
        let sub = Context::new(
            self.idx,
            Some(&disk),
            self.caller,
            self.content,
            self.totals,
            self.runs,
            self.domain,
        );
        let mut out = sub.leaf(inner);
        out.and(cand);
        out
    }

    /// Whether a shell property's search function applies to entry `id`, from its extension.
    pub(super) fn shell_applies(&self, id: u32, files: ShellFiles) -> bool {
        let folder = self.idx.is_dir(id);
        if files == ShellFiles::All {
            return true;
        }
        let name = self.idx.name_folded(id);
        let ext = name.iter().rposition(|&c| c == b'.').map_or(&[][..], |dot| &name[dot + 1..]);
        match files {
            ShellFiles::Programs => {
                !folder
                    && matches!(
                        ext,
                        b"exe"
                            | b"dll"
                            | b"sys"
                            | b"ocx"
                            | b"cpl"
                            | b"scr"
                            | b"drv"
                            | b"ax"
                            | b"efi"
                            | b"mui"
                    )
            }
            ShellFiles::Media => matches!(crate::mime::perceived_type(ext, folder), "Audio" | "Video"),
            ShellFiles::Pictures => matches!(crate::mime::perceived_type(ext, folder), "Image" | "Video"),
            ShellFiles::Rated => {
                matches!(crate::mime::perceived_type(ext, folder), "Image" | "Video" | "Audio" | "Document")
            }
            ShellFiles::All => true,
        }
    }

    /// Live children by parent, in index order.
    pub(super) fn children(&self) -> &Vec<Vec<u32>> {
        self.children.get_or_init(|| {
            let mut children = vec![Vec::new(); self.n];
            for id in 0..self.n {
                let parent = self.idx.parent[id];
                if parent != NO_PARENT && self.idx.flags[id] & crate::FLAG_DELETED == 0 {
                    children[parent as usize].push(id as u32);
                }
            }
            children
        })
    }

    /// The table `named` looks in. It is made on all cores, so a search asks for it before it goes to work on them itself: one
    /// waiting for it inside such a pass would wait for its own work.
    pub(super) fn names(&self) -> &Names {
        self.names.get_or_init(|| {
            let idx = self.idx;
            // Seeded at random: the names are whatever the accounts of the machine choose.
            let hasher = std::hash::RandomState::new();
            let mut slots: Vec<u64> = (0..self.n as u32)
                .into_par_iter()
                .filter(|&id| idx.flags[id as usize] & crate::FLAG_DELETED == 0)
                .map(|id| {
                    (hasher.hash_one((idx.parent[id as usize], idx.name_folded(id))) & Names::HASH)
                        | u64::from(id)
                })
                .collect();
            slots.par_sort_unstable();
            Names { hasher, slots }
        })
    }

    /// The entries of `folder` whose folded name is `name`.
    pub(super) fn named<'b>(
        &'b self,
        names: &'b Names,
        folder: u32,
        name: &'b [u8],
    ) -> impl Iterator<Item = u32> + 'b {
        let hash = names.hasher.hash_one((folder, name)) & Names::HASH;
        names.slots[names.slots.partition_point(|&slot| slot < hash)..]
            .iter()
            .take_while(move |&&slot| slot & Names::HASH == hash)
            .map(|&slot| slot as u32)
            .filter(move |&id| self.idx.parent[id as usize] == folder && self.idx.name_folded(id) == name)
    }

    /// By folder, the entries of the kinds that the caller may see and that have all of `fixed` in their folded name, in the
    /// order of that name. Made on all cores, so asked for before such a pass, as `names`.
    pub(super) fn holding(&self, fixed: &[Vec<u8>], files: bool, folders: bool) -> Vec<Vec<u32>> {
        let idx = self.idx;
        if self.caller.is_some() {
            self.visibility(); // worked out once, not by every thread
        }
        let holding = self.par_bits(
            || (),
            |_, id| {
                let name = idx.name_folded(id);
                idx.flags[id as usize] & crate::FLAG_DELETED == 0
                    && (if idx.is_dir(id) { folders } else { files })
                    && fixed.iter().all(|text| contains_bytes(name, text))
                    && self.sees(id)
            },
        );
        let mut children: Vec<Vec<u32>> = vec![Vec::new(); self.n];
        for id in holding.ids() {
            if let Some(parent) = idx.parent(id) {
                children[parent as usize].push(id);
            }
        }
        children.par_iter_mut().filter(|ids| ids.len() > 1).for_each(|ids| {
            if !self.stopped() {
                ids.sort_unstable_by(|&a, &b| idx.name_folded(a).cmp(idx.name_folded(b)));
            }
        });
        children
    }

    /// Those of `ids` (of one folder, from `holding`) whose folded name begins with what `pattern` has before its first
    /// wildcard: all that can match it.
    pub(super) fn beginning<'b>(&self, ids: &'b [u32], pattern: &[u8]) -> &'b [u32] {
        let idx = self.idx;
        let end = pattern.iter().position(|&b| b == b'*' || b == b'?').unwrap_or(pattern.len());
        // Up to an ASCII character: folding does not join that with what follows.
        let end = pattern[..end].iter().rposition(u8::is_ascii).map_or(0, |at| at + 1);
        let start = fold(&pattern[..end]);
        let from = ids.partition_point(|&id| idx.name_folded(id) < &start[..]);
        let count = ids[from..].partition_point(|&id| idx.name_folded(id).starts_with(&start));
        &ids[from..from + count]
    }

    /// The entries of one folder (`ids`, from `holding`) that can have `want`, a text or a pattern, in their name: found by its
    /// rarest four letters. `None` when it has no four plain letters in a row: any of them can.
    /// `grams` keeps the table for the next one who asks: each four letters of each name, with the entry's place in `ids`.
    pub(super) fn with_letters(
        &self,
        ids: &[u32],
        grams: &OnceLock<Vec<u64>>,
        want: &[u8],
    ) -> Option<Vec<u32>> {
        let letters = |text: &[u8], add: &mut dyn FnMut(u64)| {
            for four in text.windows(4).filter(|four| four.is_ascii()) {
                add(u64::from(u32::from_be_bytes([four[0], four[1], four[2], four[3]])) << 32);
            }
        };
        let grams = grams.get_or_init(|| {
            let mut out = Vec::new();
            for (place, &id) in ids.iter().enumerate() {
                letters(self.idx.name_folded(id), &mut |four| out.push(four | place as u64));
            }
            out.sort_unstable();
            out.dedup();
            out
        });
        let mut rarest: Option<&[u64]> = None;
        for piece in want.split(|&b| b == b'*' || b == b'?') {
            letters(&fold(piece), &mut |four| {
                let from = grams.partition_point(|&gram| gram < four);
                let count = grams[from..].partition_point(|&gram| gram >> 32 == four >> 32);
                if rarest.is_none_or(|rarest| count < rarest.len()) {
                    rarest = Some(&grams[from..from + count]);
                }
            });
        }
        Some(rarest?.iter().map(|&gram| ids[gram as u32 as usize]).collect())
    }

    /// Every folder's path to its entry, built once for `exists:`.
    pub(super) fn folder_ids(&self, folded: bool) -> &std::collections::HashMap<Vec<u8>, u32> {
        let cell = if folded { &self.folder_ids_folded } else { &self.folder_ids_exact };
        cell.get_or_init(|| {
            let table = self.paths(folded);
            let mut ids = std::collections::HashMap::with_capacity(table.paths.len());
            for id in 0..self.n {
                if self.idx.is_dir(id as u32) {
                    ids.insert(table.paths[table.slot[id] as usize].clone(), id as u32);
                }
            }
            ids
        })
    }

    pub(super) fn folder_id(&self, path: &[u8], folded: bool) -> Option<u32> {
        let ids = self.folder_ids(folded);
        if folded { ids.get(&fold(path)).copied() } else { ids.get(path).copied() }
    }

    /// The folder an `exists:` value's folder part names, from the entry's own folder when it is relative.
    pub(super) fn resolve_folder(
        &self,
        item_parent: u32,
        folder: &[u8],
        absolute: bool,
        folded: bool,
    ) -> Option<u32> {
        if folder.is_empty() {
            return if absolute {
                self.folder_id(b"/", folded)
            } else {
                (item_parent != NO_PARENT).then_some(item_parent)
            };
        }
        let mut path = if absolute {
            folder.to_vec()
        } else {
            if item_parent == NO_PARENT {
                return None;
            }
            let table = self.paths(false);
            let mut path = table.paths[table.slot[item_parent as usize] as usize].to_vec();
            if path.last() != Some(&b'/') {
                path.push(b'/');
            }
            path.extend_from_slice(folder);
            path
        };
        if cfg!(windows) && path.len() == 2 && path[1] == b':' {
            path.push(b'/');
        }
        self.folder_id(&path, folded)
    }

    /// Writes an entry's `exists:` or `sibling:` value into `out`, with its properties and captures filled in.
    pub(super) fn expand(&self, template: &Template, id: u32, captures: &[Vec<u8>], out: &mut Vec<u8>) {
        out.clear();
        let idx = self.idx;
        let mut path = Vec::new();
        for part in &template.parts {
            match part {
                TemplatePart::Text(text) => out.extend_from_slice(text.as_bytes()),
                TemplatePart::Sub(sub) => match sub {
                    Substitution::Name => out.extend_from_slice(idx.name(id)),
                    Substitution::Stem => out.extend_from_slice(stem_of(idx, id)),
                    Substitution::Extension => out.extend_from_slice(extension_of(idx, id)),
                    Substitution::Path => {
                        if let Some(parent) = idx.parent(id) {
                            let table = self.paths(false);
                            self.path_of(table, parent, false, &mut path);
                            out.extend_from_slice(&path);
                        }
                    }
                    Substitution::FullPath => {
                        let table = self.paths(false);
                        self.path_of(table, id, false, &mut path);
                        out.extend_from_slice(&path);
                    }
                    Substitution::ParentName => {
                        if let Some(parent) = idx.parent(id) {
                            out.extend_from_slice(idx.name(parent));
                        }
                    }
                    Substitution::Capture(n) => {
                        if let Some(capture) = captures.get(usize::from(*n)) {
                            out.extend_from_slice(capture);
                        }
                    }
                },
            }
        }
    }

    /// The captures of the first positive `regex:` term that matches the entry; empty when none does.
    pub(super) fn regex_captures(&self, id: u32) -> Vec<Vec<u8>> {
        for (target, regex, global) in &self.captures {
            let found = match target {
                Target::Name => captures_of(regex, self.idx.name(id), *global),
                Target::Stem => captures_of(regex, stem_of(self.idx, id), *global),
                Target::ParentName => {
                    self.idx.parent(id).and_then(|parent| captures_of(regex, self.idx.name(parent), *global))
                }
                Target::Path | Target::Location => {
                    let entry = if *target == Target::Path { Some(id) } else { self.idx.parent(id) };
                    let Some(entry) = entry else { continue };
                    let table = self.paths(false);
                    let mut path = Vec::new();
                    self.path_of(table, entry, false, &mut path);
                    captures_of(regex, &path, *global)
                }
                _ => None,
            };
            if let Some(captures) = found {
                return captures;
            }
        }
        Vec::new()
    }

    /// `exists:`, `file-exists:` and `folder-exists:`: does the expanded name exist in the folder it
    /// names, relative to the entry's own folder unless it is absolute?
    pub(super) fn exists(
        &self,
        value: &Template,
        case: bool,
        files: bool,
        folders: bool,
        within: Option<&Bits>,
    ) -> Bits {
        let idx = self.idx;
        let names = self.names();
        let folded = !case;
        let wants_captures = value.uses_captures();
        let holding = value.has_wildcard().then(|| self.holding(&value.fixed_text(true), files, folders));
        self.par_bits_within(within, LookupState::default, |state, id| {
            let captures = if wants_captures { self.regex_captures(id) } else { Vec::new() };
            self.expand(value, id, &captures, &mut state.value);
            normalize_separators(&mut state.value);
            let Some((name, folder, absolute)) = split_name(&state.value) else { return false };
            let item_parent = idx.parent[id as usize];
            let target = if folder.is_empty() {
                if absolute {
                    self.folder_id(b"/", folded)
                } else {
                    (item_parent != NO_PARENT).then_some(item_parent)
                }
            } else {
                let key = (if absolute { NO_PARENT } else { item_parent }, absolute, folder.to_vec());
                *LookupState::small(&mut state.folders)
                    .entry(key)
                    .or_insert_with(|| self.resolve_folder(item_parent, folder, absolute, folded))
            };
            let Some(target) = target else { return false };
            let kind = |child: u32| if idx.is_dir(child) { folders } else { files };
            let wildcard = name.iter().any(|&b| b == b'*' || b == b'?');
            if wildcard {
                let pattern = if case { name.to_vec() } else { fold(name) };
                let key = (target, pattern);
                if let Some(&held) = state.held.get(&key) {
                    return held;
                }
                let text = String::from_utf8_lossy(&key.1);
                let matches = |child: u32| {
                    wildcard_matches(&text, if case { idx.name(child) } else { idx.name_folded(child) })
                };
                let held = match &holding {
                    // The name of an entry without a folder may be a separator, which divides the value elsewhere.
                    Some(holding) if item_parent != NO_PARENT => {
                        self.beginning(&holding[target as usize], &key.1).iter().any(|&child| matches(child))
                    }
                    // The wildcard is in what was filled in: a file with a `*` in its name.
                    _ => self.children()[target as usize]
                        .iter()
                        .any(|&child| kind(child) && matches(child) && self.sees(child)),
                };
                LookupState::small(&mut state.held).insert(key, held);
                held
            } else {
                self.named(names, target, &fold(name))
                    .any(|child| kind(child) && (folded || idx.name(child) == name) && self.sees(child))
            }
        })
    }

    /// `sibling:` with substitutions: the expanded value is a name part, matched against the entry's
    /// siblings as `sibling:` matches a plain one (a wildcard whole name, or text inside the name).
    /// Entries whose name, stem or parent's name contains `value` as expanded for each (empty: every entry).
    pub(super) fn template_text(
        &self,
        target: Target,
        value: &Template,
        case: bool,
        within: Option<&Bits>,
    ) -> Bits {
        let idx = self.idx;
        let wants_captures = value.uses_captures();
        self.par_bits_within(within, LookupState::default, |state, id| {
            // An entry without a parent has no parent name to look in or to fill in.
            if matches!(target, Target::ParentName) && idx.parent(id).is_none() {
                return false;
            }
            let captures = if wants_captures { self.regex_captures(id) } else { Vec::new() };
            self.expand(value, id, &captures, &mut state.value);
            let text: &[u8] = match target {
                Target::Stem => stem_of(idx, id),
                Target::ParentName => idx.parent(id).map_or(&[][..], |parent| idx.name(parent)),
                _ => idx.name(id),
            };
            if case {
                contains_bytes(text, &state.value)
            } else {
                contains_bytes(&fold(text), &fold(&state.value))
            }
        })
    }

    pub(super) fn sibling_text(
        &self,
        value: &Template,
        case: bool,
        files: bool,
        folders: bool,
        within: Option<&Bits>,
    ) -> Bits {
        let idx = self.idx;
        /// In a folder of fewer, looking at each name is as quick.
        const MANY: usize = 64;
        let children = self.holding(&value.fixed_text(false), files, folders);
        let grams: Vec<OnceLock<Vec<u64>>> = children.iter().map(|_| OnceLock::new()).collect();
        let wants_captures = value.uses_captures();
        self.par_bits_within(within, LookupState::default, |state, id| {
            let Some(parent) = idx.parent(id) else { return false };
            let siblings = &children[parent as usize][..];
            if siblings.is_empty() {
                return false;
            }
            let captures = if wants_captures { self.regex_captures(id) } else { Vec::new() };
            self.expand(value, id, &captures, &mut state.value);
            let want = if case { state.value.clone() } else { fold(&state.value) };
            let name_of = |child: u32| if case { idx.name(child) } else { idx.name_folded(child) };
            if want.iter().any(|&b| b == b'*' || b == b'?') {
                let text = String::from_utf8_lossy(&want);
                let mut siblings = self.beginning(siblings, &want);
                let fewer = (siblings.len() > MANY)
                    .then(|| self.with_letters(&children[parent as usize], &grams[parent as usize], &want))
                    .flatten();
                if let Some(fewer) = fewer.as_deref().filter(|fewer| fewer.len() < siblings.len()) {
                    siblings = fewer;
                }
                siblings.iter().any(|&child| child != id && wildcard_matches(&text, name_of(child)))
            } else {
                let fewer = (siblings.len() > MANY)
                    .then(|| self.with_letters(siblings, &grams[parent as usize], &want))
                    .flatten();
                let find = memchr::memmem::Finder::new(&want);
                let siblings = fewer.as_deref().unwrap_or(siblings);
                siblings.iter().any(|&child| child != id && find.find(name_of(child)).is_some())
            }
        })
    }

    /// Groups the entries of `candidates` by the properties and keeps what `kind` asks for.
    pub(super) fn grouped(
        &self,
        kind: Grouping,
        props: &[DupeProp],
        exact: bool,
        candidates: &Bits,
        opts: &GroupOptions,
    ) -> Bits {
        let idx = self.idx;
        // Folders have no date or extension to share, and a size only where their totals are known.
        let wants_digest = props.iter().any(|p| matches!(p, DupeProp::Digest(_)));
        let files_only = wants_digest
            || props.iter().any(|p| match p {
                DupeProp::Size => self.totals.is_none(),
                DupeProp::Time(_) | DupeProp::Extension => true,
                _ => false,
            });
        let table = props.contains(&DupeProp::Path).then(|| self.paths(!exact));
        let ids: Vec<u32> = candidates
            .ids()
            .into_iter()
            .filter(|&id| (!files_only || !idx.is_dir(id)) && (!wants_digest || self.readable(id)))
            .collect();
        // Files of different sizes cannot have the same contents, so a file whose size is its own
        // is not read.
        let mut same_size = std::collections::HashMap::<u64, u32>::new();
        if wants_digest {
            ids.iter().for_each(|&id| *same_size.entry(idx.size(id)).or_default() += 1);
        }
        if wants_digest && let Some(src) = self.content {
            // A size left out of the index is read again each time, and may have changed.
            src.begin(
                ids.iter().filter(|&&id| same_size.get(&idx.size(id)).is_some_and(|&n| n >= 2)).count()
                    as u64,
            );
        }
        // What an entry is compared by goes into two hashes with keys of their own, 128 bits together, instead of being
        // kept: entries with the same ones are the same for certain, for all that matters.
        let hashers = [std::hash::RandomState::new(), std::hash::RandomState::new()];
        let mut keyed: Vec<([u64; 2], u32)> = ids
            .par_iter()
            .map_init(Vec::new, |key: &mut Vec<u8>, &id| {
                key.clear();
                let name = if exact { idx.name(id) } else { idx.name_folded(id) };
                let dot = name.iter().rposition(|&c| c == b'.').filter(|_| !idx.is_dir(id));
                for prop in props {
                    match prop {
                        DupeProp::Name => key.extend_from_slice(name),
                        DupeProp::Stem => key.extend_from_slice(dot.map_or(name, |d| &name[..d])),
                        DupeProp::Extension => key.extend_from_slice(dot.map_or(&[][..], |d| &name[d + 1..])),
                        DupeProp::Size => {
                            // Folders are compared with folders.
                            key.push(u8::from(idx.is_dir(id)));
                            key.extend_from_slice(&idx.shown_size(id, self.totals).to_be_bytes());
                        }
                        DupeProp::Attributes => key.extend_from_slice(&idx.attributes(id).to_be_bytes()),
                        DupeProp::Time(f) => key.extend_from_slice(&time_of(idx, id, *f).to_be_bytes()),
                        DupeProp::Digest(algo) => {
                            if same_size.get(&idx.size(id)).is_none_or(|&n| n < 2) {
                                key.push(1);
                                key.extend_from_slice(&id.to_be_bytes());
                            } else {
                                let digests = self.content.and_then(|c| c.digests(id));
                                if let Some(c) = self.content {
                                    c.step();
                                }
                                let digests = digests?;
                                key.push(0);
                                key.extend_from_slice(digests.get(*algo));
                            }
                        }
                        DupeProp::Path => {
                            if let Some(t) = table {
                                let parent = idx.parent[id as usize];
                                if parent != NO_PARENT {
                                    key.extend_from_slice(&t.paths[t.slot[parent as usize] as usize]);
                                }
                            }
                        }
                    }
                    key.push(0); // keeps `ab`+`c` apart from `a`+`bc`
                }
                Some((hashers.each_ref().map(|hasher| hasher.hash_one(&key[..])), id))
            })
            .flatten_iter()
            .collect();
        // The entries of a group in index order.
        keyed.par_sort_unstable();
        let mut out = Bits::zeros(self.n);
        let mut start = 0;
        while start < keyed.len() {
            let mut end = start + 1;
            while end < keyed.len() && keyed[end].0 == keyed[start].0 {
                end += 1;
            }
            let group = &keyed[start..end];
            match kind {
                Grouping::Distinct => {
                    // The first of the group in `distinct-sort:` order; the earliest in the index when none is given or they tie.
                    let first = group.iter().map(|g| g.1).reduce(|best, id| {
                        let order = opts.sort.iter().find_map(|&(key, descending)| {
                            let o = idx.compare_on(key, id, best, self.totals)?;
                            let o = if descending { o.reverse() } else { o };
                            (o != std::cmp::Ordering::Equal).then_some(o)
                        });
                        if order == Some(std::cmp::Ordering::Less) { id } else { best }
                    });
                    out.set(first.unwrap_or(group[0].1));
                }
                Grouping::Unique => {
                    if group.len() == 1 {
                        out.set(group[0].1);
                    }
                }
                Grouping::Dupe => {
                    let wanted = group.len() >= opts.min.max(2)
                        && opts.max.is_none_or(|m| group.len() <= m)
                        && opts.from.as_ref().is_none_or(|from| group.iter().any(|(_, id)| from.has(*id)));
                    if wanted {
                        // The first entries of the group, in index order.
                        group.iter().take(opts.count.unwrap_or(usize::MAX)).for_each(|(_, id)| out.set(*id));
                    }
                }
            }
            start = end;
        }
        out
    }

    /// The folder paths, kept on the index for the searches after this one unless they would take too much memory
    /// (every folder's path is stored in full, so a very large index has a very large table), in which case this search
    /// keeps them for its own length only, as it always did.
    pub(super) fn paths(&self, folded: bool) -> &PathTable {
        let (kept, own) = if folded {
            (&self.idx.derived.folded_paths, &self.folded_paths)
        } else {
            (&self.idx.derived.exact_paths, &self.exact_paths)
        };
        if let Some(table) = kept.get().or_else(|| own.get()) {
            return table;
        }
        let table = self.build_paths(folded);
        if table.bytes() <= KEPT_PATHS_BYTES { kept.get_or_init(|| table) } else { own.get_or_init(|| table) }
    }

    pub(super) fn build_paths(&self, folded: bool) -> PathTable {
        {
            let idx = self.idx;
            let mut table = PathTable { slot: vec![u32::MAX; self.n], paths: Vec::new() };
            for id in 0..self.n {
                if idx.flags[id] & FLAG_DIR == 0 {
                    continue;
                }
                let parent = idx.parent[id];
                let mut path = if parent == NO_PARENT {
                    Vec::new()
                } else {
                    table.paths[table.slot[parent as usize] as usize].clone()
                };
                if parent != NO_PARENT && path.last() != Some(&b'/') {
                    path.push(b'/');
                }
                if folded {
                    fold_into(idx.name(id as u32), &mut path);
                } else {
                    path.extend_from_slice(idx.name(id as u32));
                }
                table.slot[id] = table.paths.len() as u32;
                table.paths.push(path);
            }
            table
        }
    }

    /// Writes an entry's path into `buf`.
    pub(super) fn path_of(&self, table: &PathTable, id: u32, folded: bool, buf: &mut Vec<u8>) {
        buf.clear();
        let parent = self.idx.parent[id as usize];
        if parent != NO_PARENT {
            buf.extend_from_slice(&table.paths[table.slot[parent as usize] as usize]);
            if buf.last() != Some(&b'/') {
                buf.push(b'/');
            }
        }
        if folded {
            buf.extend_from_slice(self.idx.name_folded(id));
        } else {
            buf.extend_from_slice(self.idx.name(id));
        }
    }

    pub(super) fn text_path_of(
        &self,
        table: &PathTable,
        id: u32,
        folded: bool,
        target: Target,
        buf: &mut Vec<u8>,
    ) {
        if target == Target::Location {
            if let Some(parent) = self.idx.parent(id) {
                self.path_of(table, parent, folded, buf);
            } else {
                buf.clear();
            }
        } else {
            self.path_of(table, id, folded, buf);
        }
    }

    pub(super) fn depths(&self) -> &[u16] {
        self.depths.get_or_init(|| {
            let mut d = vec![0u16; self.n];
            for id in 0..self.n {
                let p = self.idx.parent[id];
                if p != NO_PARENT {
                    d[id] = d[p as usize].saturating_add(1);
                }
            }
            d
        })
    }

    /// Entries for which `test` holds, found in parallel.
    /// `par_bits`, testing only the entries in `within` when it is given (the others are left out).
    pub(super) fn par_bits_within<S: Send>(
        &self,
        within: Option<&Bits>,
        init: impl Fn() -> S + Sync + Send,
        test: impl Fn(&mut S, u32) -> bool + Sync + Send,
    ) -> Bits {
        self.par_bits(init, |state, id| within.is_none_or(|w| w.has(id)) && test(state, id))
    }

    pub(super) fn par_bits<S: Send>(
        &self,
        init: impl Fn() -> S + Sync + Send,
        test: impl Fn(&mut S, u32) -> bool + Sync + Send,
    ) -> Bits {
        let n = self.n;
        let mut out = Bits::zeros(n);
        out.0.par_chunks_mut(256).enumerate().for_each_init(&init, |state, (chunk, words)| {
            for (w, word) in words.iter_mut().enumerate() {
                if self.stopped() {
                    return;
                }
                let base = (chunk * 256 + w) * 64;
                let mut bits = 0u64;
                for b in 0..64 {
                    let id = base + b;
                    if id < n && test(state, id as u32) {
                        bits |= 1 << b;
                    }
                }
                *word = bits;
            }
        });
        out
    }
}
