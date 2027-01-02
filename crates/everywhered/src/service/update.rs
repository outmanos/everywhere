//! A search of the index, and the update of a list a connection holds.

use super::*;
use crate::further::Further;

impl State {
    /// `Request::Update`: the held search again on the index as it is now, answered with what moved in its list
    /// (as the Windows backend does). Entries keep their numbers through live changes, so the two lists compare by
    /// number; an entry in both is sent again when a batch since modified it or its folder size changed. After a
    /// rescan or a compaction (entries renumbered), or past what the change log keeps, the window searches again.
    pub(super) fn update(
        &self,
        caller: &Caller,
        held: &mut Option<Held>,
        limits: &Limits,
        ctl: &Arc<Ctl>,
        view: View<'_>,
    ) -> Response {
        let View { index, version, epoch, .. } = view;
        let Some(h) = held.as_mut() else { return Response::Error("no results".into()) };
        if h.epoch != epoch {
            return Response::Error("the index was read again; search again".into());
        }
        if h.version == version {
            return Response::Update {
                total: h.ids.len() as u64,
                version,
                removed: Vec::new(),
                inserted: Vec::new(),
                updated: Vec::new(),
                rows: Vec::new(),
            };
        }
        let Some(changed) = lock(&self.changes).since(h.version) else {
            return Response::Error("too many changes; search again".into());
        };
        let (query, flags, sort, utc_offset, match_options) = h.key.clone();
        // The old list in its whole order: the rows the window has keep the order they were sent in, the rest is
        // put in order now.
        if let Err(error) = self.order_to(caller, view, limits, ctl, h, usize::MAX) {
            return error;
        }
        if let Some(update) = self.quick_update(caller, h, limits, ctl, view, &changed) {
            return update;
        }
        let modified: HashSet<u32> = changed.modified.into_iter().collect();
        let Some(old) = held.take() else { return Response::Error("no results".into()) };
        // The same search on the index of now, in its whole order. The selection stays as it is (finding it in
        // the new list is the window's business: its rows move with it).
        let answer = self.search_index(
            caller,
            held,
            limits,
            ctl,
            view,
            (query, flags | FRESH, sort, utc_offset, match_options),
            0,
            0,
        );
        if !matches!(answer, Response::Results { .. }) {
            *held = Some(old);
            return answer;
        }
        let Some(new) = held.as_mut() else { return Response::Error("no results".into()) };
        new.selected = old.selected.clone();
        if !new.sorted {
            match self.order_search(caller, view, limits, ctl, sort, flags, &mut new.ids, None) {
                Ok(complete) => new.sorted = complete,
                Err(error) => {
                    *held = Some(old);
                    return error;
                }
            }
        }
        let differs = |id: u32| {
            let i = id as usize;
            modified.contains(&id) || old.totals.get(i) != new.totals.get(i)
        };
        let diff = list_diff(&old.ids, &new.ids, index.len(), &differs);
        if diff.inserted.len() + diff.updated.len() > MAX_ROWS as usize {
            return Response::Error("too many rows changed; search again".into());
        }
        let mut positions: Vec<u32> = diff.inserted.iter().chain(&diff.updated).copied().collect();
        positions.sort_unstable();
        let reader = Reader::new(index, &self.content, *limits, version, Some(caller.clone()), ctl.clone());
        let rows = self.rows(caller, view, flags, &reader, positions.iter().map(|&j| new.ids[j as usize]));
        if rows.len() < positions.len() {
            return Response::Error("too many rows changed; search again".into());
        }
        Response::Update {
            total: new.ids.len() as u64,
            version,
            removed: ranges_of(&diff.removed),
            inserted: ranges_of(&diff.inserted),
            updated: ranges_of(&diff.updated),
            rows,
        }
    }

    /// `update` for a search and an order that look at each entry by itself (`Index::follows`, `Index::orders_by`), by
    /// looking at the entries that changed and no others: with a window open this runs each second something happens.
    /// `None`, with `h` as it was, when that is not enough.
    pub(super) fn quick_update(
        &self,
        caller: &Caller,
        h: &mut Held,
        limits: &Limits,
        ctl: &Arc<Ctl>,
        view: View<'_>,
        changed: &Changed,
    ) -> Option<Response> {
        /// With more than this a search is as quick; by path, where each comparison writes two paths, sooner.
        const FEW: usize = 4096;
        const FEW_BY_PATH: usize = 512;
        let View { index, version, epoch, .. } = view;
        let (query, flags, sort, ..) = &h.key;
        let by_runs = |key| matches!(key, SortKey::RunCount | SortKey::DateRun);
        let key = SortKey::from_code(*sort).filter(|&key| index.orders_by(key) || by_runs(key))?;
        let entries = index.len() as u32;
        let had = h.totals.len() as u32;
        let touched = changed.modified.len() + changed.removed.len() + (entries - had.min(entries)) as usize;
        let few = if key == SortKey::Path { FEW_BY_PATH } else { FEW };
        if touched > few || limits.sort.then.iter().any(Option::is_some) {
            return None;
        }
        let search = index.follows(query, &options_of(&h.key, limits), h.made)?;
        // What the caller may see of the entries in the list must be what it was.
        let visible = {
            let mut cache = lock(&self.visibility);
            match cache.get(caller) {
                Some((made, now)) if *made == version => now.extends(&h.visible).then(|| now.clone())?,
                _ => {
                    let now = index.visible_after(&h.visible, &changed.modified, caller.0, &caller.1)?;
                    let now = Arc::new(now);
                    cache.insert(caller.clone(), (version, now.clone()));
                    now
                }
            }
        };
        let mut ids: Vec<u32> = changed.modified.iter().chain(&changed.removed).copied().collect();
        // What was opened since, and what took the place of something that had been.
        let runs = self.runs_for(caller, index, version);
        if !Arc::ptr_eq(&runs, &h.runs) {
            ids.extend(runs.iter().filter(|(id, run)| h.runs.get(id) != Some(run)).map(|(&id, _)| id));
            ids.extend(h.runs.keys().filter(|id| !runs.contains_key(id)));
        }
        ids.sort_unstable();
        ids.dedup();
        // The files' sizes as the list has them, for the size of all of it.
        let file_sizes = |totals: &everywhere_core::Sizes, ids: &[u32]| -> HashMap<u32, u64> {
            let files = ids.iter().filter(|&&id| !index.is_dir(id));
            files.filter_map(|&id| Some((id, totals.get(id as usize)?))).collect()
        };
        let sizes = file_sizes(&h.totals, &ids);
        // The sizes of the folders, in the place of those the list was made with unless another connection has them.
        let mut cache = lock(&self.totals);
        if cache.get(caller).is_some_and(|(_, kept)| Arc::ptr_eq(kept, &h.totals)) {
            cache.remove(caller);
        }
        let folders = index.follow_totals(Arc::make_mut(&mut h.totals), Some(&visible), &ids);
        cache.insert(caller.clone(), (version, h.totals.clone()));
        drop(cache);
        ids.extend(folders);
        ids.extend(had..entries);
        if search.counts_children() {
            let around: Vec<u32> = ids.iter().filter_map(|&id| index.parent(id)).collect();
            ids.extend(around);
        }
        ids.sort_unstable();
        ids.dedup();

        // All of them go out of the list, and those the search finds now come in at their places.
        let totals: &everywhere_core::Sizes = &h.totals;
        let descending = flags & DESCENDING != 0;
        let run = |id: u32| {
            let (count, last) = runs.get(&id).copied().unwrap_or_default();
            if key == SortKey::RunCount { u64::from(count) } else { last as u64 }
        };
        let order = |a: u32, b: u32| {
            if !by_runs(key) {
                return index.list_cmp((key, descending, limits.sort.mix), totals, a, b);
            }
            let by_name = || index.list_cmp((SortKey::Name, false, false), totals, a, b);
            let order = run(a).cmp(&run(b)).then_with(by_name);
            if descending { order.reverse() } else { order }
        };
        let mut out: Vec<u32> = if matches!(key, SortKey::Name | SortKey::Path) {
            // Their places do not change with them.
            let place = |id: u32| {
                let at = h.ids.partition_point(|&other| order(other, id).is_lt());
                (h.ids.get(at) == Some(&id)).then_some(at as u32)
            };
            ids.iter().filter(|&&id| id < had).filter_map(|&id| place(id)).collect()
        } else {
            let mut touched = vec![false; entries as usize];
            ids.iter().for_each(|&id| touched[id as usize] = true);
            let places = h.ids.par_iter().enumerate().filter(|&(_, &id)| touched[id as usize]);
            places.map(|(at, _)| at as u32).collect()
        };
        out.sort_unstable();
        let gone: Vec<u32> = out.iter().map(|&at| h.ids[at as usize]).collect();
        take_out(&mut h.ids, &out);
        let mut come = search.among(index, &ids, Beside { totals, visible: Some(&visible), runs: &runs });
        come.retain(|&id| index.is_visible(&visible, id));
        come.sort_unstable_by(|&a, &b| order(a, b));
        let into = put_in(&mut h.ids, &come, |a, b| order(a, b).is_lt());
        h.size = h.size.and_then(|all| {
            let left =
                gone.iter().filter_map(|id| sizes.get(id)).try_fold(all, |all, &n| all.checked_sub(n))?;
            file_sizes(totals, &come).values().try_fold(left, |all, &n| all.checked_add(n))
        });
        let diff = moved(&gone, &out, &come, &into);
        (h.version, h.visible, h.runs) = (version, visible, runs);

        let reader = Reader::new(index, &self.content, *limits, version, Some(caller.clone()), ctl.clone())
            .knowing(epoch);
        let rows = self.rows(caller, view, *flags, &reader, come.iter().copied());
        Some(Response::Update {
            total: h.ids.len() as u64,
            version,
            removed: ranges_of(&diff.removed),
            inserted: ranges_of(&diff.inserted),
            updated: ranges_of(&diff.updated),
            rows,
        })
    }

    /// A search of the machine's index for `caller`, answered with the page `offset..offset + limit`.
    #[allow(clippy::too_many_arguments)]
    pub(super) fn search_index(
        &self,
        caller: &Caller,
        held: &mut Option<Held>,
        limits: &Limits,
        ctl: &Arc<Ctl>,
        view: View<'_>,
        (query, flags, sort, utc_offset, match_options): (String, u8, u8, i32, u8),
        offset: u32,
        limit: u32,
    ) -> Response {
        let View { index, version, epoch, .. } = view;
        // Fetching more rows of the search just made reuses its result list. Entries
        // keep their numbers while changes are applied, so the list stays usable;
        // it only misses entries that appeared since and lists some that are gone.
        // (Whether the selection is kept is not what the list is: rows of it can be asked for with it or without.)
        let options = flags & !(FRESH | KEEP_SELECTION);
        let key = (query.clone(), options, sort, utc_offset, match_options);
        let reuse = flags & FRESH == 0 && held.as_ref().is_some_and(|h| h.key == key && h.epoch == epoch);
        let mut selection = Vec::new();
        let mut fresh = false;
        // The list before, with its selection, until there is another: the caller still shows it when a search is stopped or
        // is not one.
        let mut before = None;
        // (Before the properties are looked at: more may be read meanwhile.)
        let props_asked = self.props_asked.load(Ordering::Acquire);
        if !reuse {
            let refinement = held
                .as_ref()
                .filter(|h| {
                    // Of this very version: what came or changed since is not in the old list and may be in the new one.
                    h.epoch == epoch
                        && h.version == version
                        && h.props_asked == props_asked
                        && h.key.1 == options
                        && h.key.3 == utc_offset
                        && h.key.4 == match_options
                })
                .and_then(|h| refinement_domain(&h.key.0, &query, &h.ids, index.len()));
            // The selection made on the list being replaced, if this search is to keep it. So does one that only wanted more
            // rows of a list whose index was replaced: the caller learns from the version that it has another list now.
            let keeps = |old: &Held| flags & KEEP_SELECTION != 0 || (flags & FRESH == 0 && old.key == key);
            before = held.take();
            let carried = match &before {
                Some(old) if old.epoch != LIST_EPOCH && keeps(old) => old.selected.clone(),
                _ => Arc::default(),
            };
            let opts = QueryOptions {
                caller: Some(caller.clone()),
                visible: Some(self.visibility(caller, index, version)),
                folder_totals: Some(self.totals_for(caller, index, version)),
                runs: Some(self.runs_for(caller, index, version)),
                domain: refinement,
                stop: Some(Arc::clone(&ctl.cancel)),
                ..options_of(&key, limits)
            };
            let reader =
                Reader::new(index, &self.content, *limits, version, Some(caller.clone()), ctl.clone())
                    .knowing(epoch);
            let found = match view.props {
                Some(props) => index.query_full(&query, &opts, Some(props), Some(&reader)),
                None => {
                    let props = self.props_for(index, epoch);
                    index.query_full(&query, &opts, Some(&**props), Some(&reader))
                }
            };
            let mut hits = match found {
                Ok(hits) => hits,
                Err(e) => {
                    *held = before;
                    return Response::Error(e.0);
                }
            };
            let visible = self.visibility(caller, index, version);
            hits.retain(|&id| index.is_visible(&visible, id));
            // Answered now instead of when the first page asks for the order.
            if sort != SORT_NONE && SortKey::from_code(sort).is_none() {
                *held = before;
                return Response::Error(format!("unknown sort {sort}"));
            }
            // `count:` (the first so many) and the `folders-first:` functions (folders before or after
            // the rest) need the whole list in order, as the Windows backend does it.
            let shaping = result_options(&query, &opts).unwrap_or_default();
            let mut sorted = false;
            if shaping.any() {
                if let Err(error) = self.order_search(caller, view, limits, ctl, sort, flags, &mut hits, None)
                {
                    *held = before;
                    return error;
                }
                if let Some(folders) = shaping.folders {
                    index.place_folders(&mut hits, folders.first(flags & DESCENDING != 0));
                }
                if let Some(count) = shaping.count {
                    hits.truncate(count);
                }
                sorted = true;
            }
            let totals = opts.folder_totals.clone().unwrap_or_default();
            let runs = opts.runs.clone().unwrap_or_default();
            *held = Some(Held {
                key,
                epoch,
                ids: hits,
                selected: carried,
                sorted,
                ordered: 0,
                version,
                totals,
                visible,
                runs,
                size: None,
                made: opts.now_unix,
                unread: Further::default(),
                numbers: HashMap::new(),
                props_asked,
            });
            fresh = true;
        }
        let Some(h) = held.as_mut() else { return Response::Error("no results".into()) };
        // Of another epoch when the index was replaced while this search looked at the one before: `answer_with` asks again.
        // It is not kept locked while the list is put in order, which may wait for the live index: who replaces that one holds
        // it and waits for what is selected.
        let held_selection = h.selected.clone();
        let usable = |selected: &Selected| selected.epoch == epoch && !selected.ids.is_empty();
        let has_selection = usable(&lock(&held_selection));
        // A page needs the order; a request that only counts the hits does not, and
        // ordering a broad search is most of what it costs.
        if !h.sorted && (limit > 0 || has_selection) {
            // Only the rows this request reaches are needed; a broad name sort can order the first
            // page without ordering every match. A partial order is not cached: the next page asks
            // for a longer prefix, and the rest is put in order that far.
            let need = if has_selection {
                usize::MAX
            } else {
                (offset as usize).saturating_add(limit.min(MAX_ROWS) as usize)
            };
            if let Err(error) = self.order_to(caller, view, limits, ctl, h, need) {
                if fresh {
                    *held = before;
                }
                return error;
            }
        }
        drop(before);
        // Where the selected entries are in the (now ordered) list, as ranges of positions.
        let selected = lock(&held_selection);
        if fresh && usable(&selected) {
            for (position, id) in h.ids.iter().enumerate() {
                if !selected.ids.contains(id) {
                    continue;
                }
                let position = position as u32;
                match selection.last_mut() {
                    Some((_, last)) if *last + 1 == position => *last = position,
                    _ => selection.push((position, position)),
                }
            }
        }
        drop(selected);
        let window = h.ids.iter().skip(offset as usize).take(limit.min(MAX_ROWS) as usize);
        let reader = Reader::new(index, &self.content, *limits, version, Some(caller.clone()), ctl.clone());
        let rows = self.rows(caller, view, flags, &reader, window.copied());
        // Of the list, not of the index as it is now: a list that is read page by page stays the same one while files change.
        Response::Results { total: h.ids.len() as u64, version: h.version, selection, rows }
    }
}
