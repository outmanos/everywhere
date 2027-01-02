//! Answers requests: searches, their pages and rows, and what is asked about a list.

use super::*;
use crate::further::Further;

/// The rules of a search from its key and the connection's.
pub(super) fn options_of(
    (_, flags, _, utc_offset, match_options): &SearchKey,
    limits: &Limits,
) -> QueryOptions {
    let (flags, match_options) = (*flags, *match_options);
    QueryOptions {
        match_case: flags & MATCH_CASE != 0,
        match_path: flags & MATCH_PATH != 0,
        whole_word: flags & WHOLE_WORD != 0,
        regex: flags & REGEX != 0,
        utc_offset: i64::from(*utc_offset),
        zone: http::zone(*utc_offset),
        day_first: limits.dates.0,
        week_start: limits.dates.1,
        diacritics: match_options & OPT_DIACRITICS != 0,
        prefix: match_options & OPT_PREFIX != 0,
        suffix: match_options & OPT_SUFFIX != 0,
        ignore_punctuation: match_options & OPT_IGNORE_PUNCTUATION != 0,
        ignore_whitespace: match_options & OPT_IGNORE_WHITESPACE != 0,
        and_over_or: match_options & OPT_AND_OVER_OR != 0,
        operator_words: match_options & OPT_OPERATOR_WORDS != 0,
        wildcards_anywhere: match_options & OPT_WILDCARDS_ANYWHERE != 0,
        ..QueryOptions::default()
    }
}

/// The result list of a connection's last search.
/// When a new query only adds conjunctive terms around the previous one, every new hit is in the old hit set.
/// The returned domain makes the search engine look only at those entries, as Everything does for a refinement.
pub(super) fn refinement_domain(
    old_query: &str,
    new_query: &str,
    old_hits: &[u32],
    entries: usize,
) -> Option<std::sync::Arc<Vec<bool>>> {
    if !everywhere_core::query::refines(old_query, new_query) {
        return None;
    }
    let mut domain = vec![false; entries];
    for &id in old_hits {
        if let Some(slot) = domain.get_mut(id as usize) {
            *slot = true;
        }
    }
    Some(std::sync::Arc::new(domain))
}

/// What was asked: the text, the flags but for `FRESH`, the sort, the time zone, the match options.
pub(super) type SearchKey = (String, u8, u8, i32, u8);

pub(super) struct Held {
    pub(super) key: SearchKey,
    pub(super) epoch: u64,
    pub(super) ids: Vec<u32>,
    /// What the client has selected, by entry rather than by position, so it survives a new search or order.
    pub(super) selected: Arc<Mutex<Selected>>,
    /// Whether `ids` is in the search's order. A request that only counts the hits leaves it
    /// false; the first page puts the list in order.
    pub(super) sorted: bool,
    /// When not `sorted`, how many of `ids` are in order (the rows the last page reached).
    pub(super) ordered: usize,
    /// The `batches` count and the folder sizes the list was made with, for `Request::Update`.
    pub(super) version: u64,
    pub(super) totals: Arc<everywhere_core::Sizes>,
    /// What the caller could see then.
    pub(super) visible: Arc<Visibility>,
    /// What they had opened then.
    pub(super) runs: Arc<Runs>,
    /// The size of all of them together then, once it was asked for.
    pub(super) size: Option<u64>,
    /// When the search was made (Unix seconds): `dm:today` is of that day.
    pub(super) made: i64,
    /// Requests (what for, offset, limit) for hashes and numbers that ran out of time: how many files had none yet, and how
    /// far the one was read that it stopped in.
    pub(super) unread: Further,
    /// The numbers that such requests did find (which, entry), with the date of the file's last change.
    pub(super) numbers: HashMap<(u8, u32), (i64, u64)>,
    /// `State::props_asked` when it was made.
    pub(super) props_asked: u64,
}

/// Selected entries, by their numbers in the index of `epoch`. The service knows of each (`State::selections`): when
/// entries get new numbers, so do these.
#[derive(Default)]
pub(super) struct Selected {
    pub(super) epoch: u64,
    pub(super) ids: HashSet<u32>,
}

impl Held {
    /// The memory it takes, the folder sizes and what the caller may see (a byte an entry) counted in full: they may be
    /// of an index no one else looks at any more.
    pub(super) fn bytes(&self) -> usize {
        self.ids.capacity() * 4 + lock(&self.selected).ids.capacity() * 8 + self.totals.len() * 9
    }
}

impl State {
    /// Stops the searches the user has under way on connections called `name`, or on all with 0.
    pub(super) fn cancel_searches(&self, uid: u32, name: u64) {
        for (owner, ctl) in lock(&self.searches).iter() {
            let meant = *owner == uid && (name == 0 || ctl.name.load(Ordering::Relaxed) == name);
            if meant && ctl.busy.load(Ordering::Acquire) {
                ctl.cancel.store(true, Ordering::Release);
            }
        }
    }

    /// Whether answering may take long: a new search, or reading files or asking the file system about many of them.
    pub(super) fn may_take_long(
        &self,
        request: &Request,
        held: Option<&Held>,
        limits: &Limits,
        epoch: u64,
    ) -> bool {
        let search = |key: &SearchKey, reuse: bool| {
            let (query, flags, sort, ..) = key;
            !reuse
                || self.fields.omit != 0
                || (flags & PROPS != 0 && self.prop_rules.keeps_some())
                || matches!(
                    SortKey::from_code(*sort),
                    Some(
                        SortKey::SizeOnDisk
                            | SortKey::FileId
                            | SortKey::ParentFileId
                            | SortKey::HardLinkCount
                    )
                )
                || (!reuse && everywhere_core::query::reads_files(query, &options_of(key, limits)))
        };
        // The rest of a long list has to be put in order first (`order_to`).
        let orders = |request| held.is_some_and(|h| !h.sorted && Self::places_asked(h, request) > h.ordered);
        match request {
            Request::Search { query, flags, sort, utc_offset, match_options, .. } => {
                let key =
                    (query.clone(), flags & !(FRESH | KEEP_SELECTION), *sort, *utc_offset, *match_options);
                let reuse = flags & FRESH == 0 && held.is_some_and(|h| h.key == key && h.epoch == epoch);
                search(&key, reuse)
            }
            Request::Update => held.is_some_and(|h| search(&h.key, false)),
            Request::Hashes { algo, .. } => {
                self.fields.omit != 0
                    || !matches!(*algo, TOTAL_SIZE | RUN_COUNT | DATE_RUN)
                    || orders(request)
            }
            Request::Selection { .. } | Request::Ran { .. } => orders(request),
            _ => false,
        }
    }

    /// Puts the first `need` entries of a list in order. Those that are stay where they are, since the caller has seen them:
    /// ordering a shorter part after a longer one, or all of it anew, would shuffle rows that were shown.
    pub(super) fn order_to(
        &self,
        caller: &Caller,
        view: View<'_>,
        limits: &Limits,
        ctl: &Arc<Ctl>,
        h: &mut Held,
        need: usize,
    ) -> Result<(), Response> {
        if h.sorted || need <= h.ordered {
            return Ok(());
        }
        // Each time looks at all of the rest, so somebody who goes on through the list gets more of it at once (#350).
        let need = need.max(h.ordered.saturating_mul(4));
        let done = h.ordered.min(h.ids.len());
        let mut rest = h.ids.split_off(done);
        let top = (need < done + rest.len()).then(|| need - done);
        let ordered = self.order_search(caller, view, limits, ctl, h.key.2, h.key.1, &mut rest, top);
        h.ids.extend(rest);
        h.sorted = ordered?;
        h.ordered = need;
        Ok(())
    }

    /// How far a list has to be in order for a request that names entries by their places in it. All the entries from some
    /// place on are the same ones in any order.
    fn places_asked(h: &Held, request: &Request) -> usize {
        match request {
            Request::Selection { ranges } => Self::end_of(h, ranges, true),
            Request::Ran { ranges } => Self::end_of(h, ranges, false),
            Request::Hashes { algo, offset, limit } => {
                let rows = if *algo == TOTAL_SIZE { *limit } else { (*limit).min(MAX_HASH_ROWS) };
                let Some(last) = rows.checked_sub(1) else { return 0 };
                Self::end_of(h, &[(*offset, offset.saturating_add(last))], *algo == TOTAL_SIZE)
            }
            _ => 0,
        }
    }

    fn end_of(h: &Held, ranges: &[(u32, u32)], any_order: bool) -> usize {
        let rest =
            |&(first, last): &(u32, u32)| first as usize <= h.ordered && last as usize + 1 >= h.ids.len();
        if any_order && ranges.iter().any(rest) {
            return 0;
        }
        ranges.iter().map(|&(_, last)| last as usize + 1).max().unwrap_or(0)
    }

    /// Puts `hits` in the order the search asks for. A name sort uses the index's prepared name
    /// order when the connection added no further keys; everything else sorts the hits directly.
    #[allow(clippy::too_many_arguments)]
    pub(super) fn order_search(
        &self,
        caller: &Caller,
        view: View<'_>,
        limits: &Limits,
        ctl: &Arc<Ctl>,
        sort: u8,
        flags: u8,
        hits: &mut Vec<u32>,
        top: Option<usize>,
    ) -> Result<bool, Response> {
        let descending = flags & DESCENDING != 0;
        if sort == SORT_NONE {
            if descending {
                hits.reverse();
            }
            return Ok(true);
        }
        let Some(sort_key) = SortKey::from_code(sort) else {
            return Err(Response::Error(format!("unknown sort {sort}")));
        };
        let View { index, version, epoch, .. } = view;
        let totals = self.totals_for(caller, index, version);
        if matches!(
            sort_key,
            SortKey::SizeOnDisk
                | SortKey::FileId
                | SortKey::ParentFileId
                | SortKey::HardLinkCount
                | SortKey::RunCount
                | SortKey::DateRun
        ) {
            // Numbers the file system gives: looked up once per hit, within the search's time limit.
            let reader =
                Reader::new(index, &self.content, *limits, version, Some(caller.clone()), ctl.clone())
                    .knowing(epoch);
            let runs = self.runs_for(caller, index, version);
            ctl.enter(PHASE_SORTING, hits.len() as u64);
            let value = |id: u32| {
                ctl.done.fetch_add(1, Ordering::Relaxed);
                match sort_key {
                    SortKey::RunCount => runs.get(&id).map(|r| u64::from(r.0)),
                    SortKey::DateRun => runs.get(&id).map(|r| r.1 as u64),
                    SortKey::FileId => reader.file_id(id),
                    SortKey::ParentFileId => reader.parent_file_id(id),
                    _ if index.is_dir(id) => None,
                    SortKey::SizeOnDisk => reader.disk_size(id),
                    _ => reader.hard_links(id),
                }
                .unwrap_or(0)
            };
            let values: Vec<u64> = hits.par_iter().map(|&id| value(id)).collect();
            if let Some(why) = reader.stopped() {
                return Err(Response::Error(why));
            }
            let live = view.props.is_some().then(|| self.read());
            if live.is_none() || self.epoch.load(Ordering::Acquire) == epoch {
                let named: &Index = live.as_ref().map_or(index, |live| &live.index);
                let state = self.ready_name_order(named);
                if state.order.fits(named.len()) {
                    state.order.sort_by_value(named, hits, &values, descending);
                    return Ok(true);
                }
            }
            let by_id: HashMap<u32, u64> = hits.iter().copied().zip(values).collect();
            index.sort_hits_by_value(hits, &|id| by_id[&id], descending, Some(&totals));
            return Ok(true);
        }
        if index.leaves_out(sort_key) && limits.sort.then.iter().all(Option::is_none) {
            // So is a field the index leaves out.
            let reader =
                Reader::new(index, &self.content, *limits, version, Some(caller.clone()), ctl.clone());
            ctl.enter(PHASE_SORTING, hits.len() as u64);
            let value = |id: u32| {
                ctl.done.fetch_add(1, Ordering::Relaxed);
                let files_after = sort_key == SortKey::Size && !limits.sort.mix && !index.is_dir(id);
                (
                    files_after,
                    if reader.over() { 0 } else { index.left_out_value(sort_key, id, Some(&totals)) },
                )
            };
            index.sort_hits_by_key(hits, &value, descending, Some(&totals));
            return reader.stopped().map_or(Ok(true), |why| Err(Response::Error(why)));
        }
        // Sorting by a property uses only what this caller may read.
        let held_props;
        let props: &PropStore = match view.props {
            Some(props) => props,
            None => {
                held_props = self.props_for(index, epoch);
                &held_props
            }
        };
        let readable = |id: u32| props.get(id).filter(|_| index.can_read_props(id, caller.0, &caller.1));
        // The orders kept ready are those of the live index. A search that does not hold it holds it here, and sorts by
        // itself when the index has changed since. Changes leave the entries it had their numbers, names and folders
        // (until the next `epoch`), so the name order does for an earlier state too.
        let live = view.props.is_some().then(|| self.read());
        let current = live.is_none() || self.batches.load(Ordering::Acquire) == version;
        if (live.is_none() || self.epoch.load(Ordering::Acquire) == epoch)
            && (matches!(sort_key, SortKey::Name | SortKey::Path) || sort_key.property().is_some())
            && limits.sort.then.iter().all(Option::is_none)
        {
            let named: &Index = live.as_ref().map_or(index, |live| &live.index);
            let state = self.ready_name_order(named);
            if state.order.fits(named.len()) {
                if sort_key == SortKey::Path {
                    state.order.sort_by_path(named, hits, descending, limits.sort.mix);
                    return Ok(true);
                }
                if state.order.sort_by_property(named, hits, sort_key, descending, &readable) {
                    return Ok(true);
                }
                let complete = state.order.sort_top(named, hits, descending, limits.sort.mix, top);
                return Ok(complete);
            }
        }
        let kept =
            current && self.fields.keeps_order(sort_key) && limits.sort.then.iter().all(Option::is_none);
        // An order that is not there yet (the first of its kind since a start or a full rescan) is made from the names'.
        let names =
            (kept && !lock(&self.sort_orders).ready(sort_key, epoch)).then(|| self.ready_name_order(index));
        let cached = kept
            && lock(&self.sort_orders).order(
                index,
                sort_key,
                descending,
                epoch,
                hits,
                Some(&totals),
                limits.sort.mix,
                names.as_ref().map(|state| &state.order),
            );
        drop(names);
        if !cached
            && let Err(why) =
                order_hits(index, hits, sort_key, descending, &limits.sort, Some(&totals), &readable)
        {
            return Err(Response::Error(why));
        }
        Ok(true)
    }

    /// Answers a request on a connection that may be searching a file list instead of the machine's index.
    pub(super) fn answer_conn(
        &self,
        request: Request,
        caller: &Caller,
        held: &mut Option<Held>,
        conn: &mut Conn,
    ) -> Response {
        #[cfg(test)]
        if matches!(&request, Request::Search { query, .. } if query == tests::FATAL) {
            panic!("asked to by a test");
        }
        let (request, then) = match request.with_sort_terms() {
            Ok(found) => found,
            Err(why) => return Response::Error(why),
        };
        match request {
            // Its own keys order this search; without any, those of the connection do again.
            Request::Search { .. } => {
                let own = conn.own_sort.take().unwrap_or(conn.limits.sort);
                let mut sort = own;
                if !then.is_empty() {
                    sort.then = std::array::from_fn(|i| then.get(i).copied());
                    conn.own_sort = Some(own);
                }
                if sort != conn.limits.sort {
                    conn.limits.sort = sort;
                    *held = None;
                }
            }
            Request::SortOptions { .. } => conn.own_sort = None,
            _ => {}
        }
        if let Request::FileList { step, data } = request {
            return self.file_list_request(step, data, held, conn);
        }
        match request {
            Request::FlushState => {
                if caller.0 != 0 && caller.0 != self.service_uid {
                    return Response::Error("only root or the service account may flush state".into());
                }
                return match self.save() {
                    Ok(()) => Response::Done,
                    Err(error) => Response::Error(format!("could not flush state: {error}")),
                };
            }
            Request::Progress { name } => {
                conn.progress = true;
                // With the lock a cancel looks at the names under: one that comes later finds the new name, and what one
                // before it did ends with the request that was meant.
                let searches = lock(&self.searches);
                conn.ctl.name.store(name, Ordering::Relaxed);
                drop(searches);
                return Response::Done;
            }
            Request::Cancel { name } => {
                self.cancel_searches(caller.0, name);
                return Response::Done;
            }
            _ => {}
        }
        if let Some(list) = conn.list.clone() {
            match request {
                Request::Search { .. } => {
                    let stop = &conn.ctl.cancel;
                    if !self.list_props {
                        return Self::search_list(&list, request, held, &conn.limits, stop, None);
                    }
                    let guard = self.read();
                    let version = self.batches.load(Ordering::Acquire);
                    let lent = self.lend(&guard.index, self.epoch.load(Ordering::Acquire));
                    let guard = lent.is_none().then_some(guard);
                    let index: &Index = match (&lent, &guard) {
                        (Some(lent), _) => &lent.index,
                        (None, Some(live)) => &live.index,
                        (None, None) => unreachable!("one of them holds the index"),
                    };
                    let visible = self.visibility(caller, index, version);
                    let reader = Reader::new(
                        index,
                        &self.content,
                        conn.limits,
                        version,
                        Some(caller.clone()),
                        conn.ctl.clone(),
                    );
                    let files = ListReader::new(&list.index, index, &visible, caller, reader);
                    return Self::search_list(&list, request, held, &conn.limits, stop, Some(&files));
                }
                Request::Status => {
                    return Response::Status { entries: list.index.live_len() as u64, batches: 0 };
                }
                Request::Hashes { .. }
                | Request::Ran { .. }
                | Request::ImportRuns { .. }
                | Request::SetRunCount { .. }
                | Request::Runs { .. }
                | Request::Rescan => {
                    return Response::Error("not available in a file list".into());
                }
                Request::Update => return Response::Error("a file list does not change".into()),
                _ => {}
            }
        }
        self.answer_with(request, caller, held, &mut conn.limits, &conn.ctl)
    }

    /// The steps of sending a file list (see `Request::FileList`).
    pub(super) fn file_list_request(
        &self,
        step: u8,
        data: Vec<u8>,
        held: &mut Option<Held>,
        conn: &mut Conn,
    ) -> Response {
        match step {
            0 => {
                let name: String = String::from_utf8_lossy(&data).chars().take(200).collect();
                conn.building = Some((name, Vec::new()));
                Response::Done
            }
            1 => {
                let Some((_, text)) = conn.building.as_mut() else {
                    return Response::Error("no file list was started".into());
                };
                if text.len() + data.len() > filelist::MAX_BYTES {
                    conn.building = None;
                    return Response::Error("the file list is too large".into());
                }
                text.extend_from_slice(&data);
                Response::Done
            }
            2 => {
                let Some((name, text)) = conn.building.take() else {
                    return Response::Error("no file list was started".into());
                };
                match filelist::parse(&name, &text) {
                    Ok(list) => {
                        conn.list = Some(Arc::new(list));
                        *held = None; // the old results belong to the other index
                        Response::Done
                    }
                    Err(e) => Response::Error(e),
                }
            }
            3 => {
                conn.list = None;
                conn.building = None;
                *held = None;
                Response::Done
            }
            _ => Response::Error("unknown file list step".into()),
        }
    }

    /// A search in a file list: the same language over the list's own index. Everything in a list is there for
    /// its owner to see. Without `files` nothing is read from disk, so the terms that read files are refused;
    /// with it (`filelist-properties = yes`) they read the listed files the caller may read.
    pub(super) fn search_list(
        list: &filelist::FileList,
        request: Request,
        held: &mut Option<Held>,
        limits: &Limits,
        stop: &Arc<AtomicBool>,
        files: Option<&dyn ContentSource>,
    ) -> Response {
        let extra = &limits.sort;
        let Request::Search { query, flags, sort, utc_offset, offset, limit, match_options } = request else {
            return Response::Error("not a search".into());
        };
        let key = (query.clone(), flags & !FRESH, sort, utc_offset, match_options);
        let reuse =
            flags & FRESH == 0 && held.as_ref().is_some_and(|h| h.key == key && h.epoch == LIST_EPOCH);
        if !reuse {
            let domain = held
                .as_ref()
                .filter(|h| {
                    h.epoch == LIST_EPOCH
                        && h.key.1 == flags & !FRESH
                        && h.key.3 == utc_offset
                        && h.key.4 == match_options
                })
                .and_then(|h| refinement_domain(&h.key.0, &query, &h.ids, list.index.len()))
                .unwrap_or_else(|| Arc::clone(&list.listed));
            let opts = QueryOptions {
                folder_totals: Some(list.totals.clone()),
                file_list: Some(list.name.clone()),
                domain: Some(domain),
                props_from_disk: files.is_some(),
                stop: Some(Arc::clone(stop)),
                ..options_of(&key, limits)
            };
            let mut hits = match list.index.query_full(&query, &opts, None, files) {
                Ok(hits) => hits,
                Err(e) => return Response::Error(e.0),
            };
            if sort != SORT_NONE {
                let Some(sort_key) = SortKey::from_code(sort) else {
                    return Response::Error(format!("unknown sort {sort}"));
                };
                if matches!(
                    sort_key,
                    SortKey::SizeOnDisk
                        | SortKey::FileId
                        | SortKey::ParentFileId
                        | SortKey::HardLinkCount
                        | SortKey::RunCount
                        | SortKey::DateRun
                ) {
                    return Response::Error("not available in a file list".into());
                }
                if let Err(why) = order_hits(
                    &list.index,
                    &mut hits,
                    sort_key,
                    flags & DESCENDING != 0,
                    extra,
                    Some(&list.totals),
                    &|_| None,
                ) {
                    return Response::Error(why);
                }
            } else if flags & DESCENDING != 0 {
                hits.reverse();
            }
            *held = Some(Held {
                key,
                epoch: LIST_EPOCH,
                ids: hits,
                selected: Arc::default(),
                sorted: true,
                ordered: 0,
                version: 0,
                totals: Arc::clone(&list.totals),
                visible: Arc::default(), // a list is not updated
                runs: Arc::default(),
                size: None,
                made: 0,
                unread: Further::default(),
                numbers: HashMap::new(),
                props_asked: 0,
            });
        }
        let Some(h) = held.as_ref() else { return Response::Error("no results".into()) };
        let index = &list.index;
        let mut room = MAX_ROW_BYTES;
        let rows = h
            .ids
            .iter()
            .skip(offset as usize)
            .take(limit.min(MAX_ROWS) as usize)
            .map_while(|&id| within(&mut room, index.path_bytes(id)).map(|path| (id, path)))
            .map(|(id, path)| Row {
                props: None,
                path,
                size: list.totals.at(id as usize),
                mtime: index.mtime(id),
                created: index.created(id),
                accessed: index.accessed(id),
                changed: index.changed(id),
                recent: 0,
                attrs: index.attributes(id),
                flags: index.flags(id),
            })
            .collect();
        Response::Results { total: h.ids.len() as u64, version: 0, selection: Vec::new(), rows }
    }

    #[cfg(test)]
    pub(super) fn answer(
        &self,
        request: Request,
        caller: &Caller,
        held: &mut Option<Held>,
        limits: &mut Limits,
    ) -> Response {
        self.answer_with(request, caller, held, limits, &Arc::new(Ctl::default()))
    }

    pub(super) fn answer_with(
        &self,
        request: Request,
        caller: &Caller,
        held: &mut Option<Held>,
        limits: &mut Limits,
        ctl: &Arc<Ctl>,
    ) -> Response {
        let keeps = match &request {
            Request::Search { flags, .. } if flags & FRESH != 0 && flags & KEEP_SELECTION != 0 => {
                Some(request.clone())
            }
            _ => None,
        };
        self.read_properties_for(&request, caller, held.as_ref(), limits, ctl);
        let mut response = self.answer_once(request, caller, held, limits, ctl);
        // The index was replaced while this looked at the one before: what is selected has the numbers of the new one, and
        // the answer would say that nothing is. The list is out of date as well, so it is made again (#422).
        if let Some(request) = keeps {
            for _ in 0..3 {
                let again = matches!(response, Response::Results { .. })
                    && held.as_ref().is_some_and(|h| {
                        let selected = lock(&h.selected);
                        h.epoch != LIST_EPOCH && selected.epoch > h.epoch && !selected.ids.is_empty()
                    });
                if !again {
                    break;
                }
                response = self.answer_once(request.clone(), caller, held, limits, ctl);
            }
        }
        response
    }

    fn answer_once(
        &self,
        request: Request,
        caller: &Caller,
        held: &mut Option<Held>,
        limits: &mut Limits,
        ctl: &Arc<Ctl>,
    ) -> Response {
        let live = self.read();
        let version = self.batches.load(Ordering::Acquire);
        let epoch = self.epoch.load(Ordering::Acquire);
        // One that may take long gives the live index back at once.
        let lent = self
            .may_take_long(&request, held.as_ref(), limits, epoch)
            .then(|| self.lend(&live.index, epoch))
            .flatten();
        let live = lent.is_none().then_some(live);
        let index: &Index = match (&lent, &live) {
            (Some(lent), _) => &lent.index,
            (None, Some(live)) => &live.index,
            (None, None) => unreachable!("one of them holds the index"),
        };
        let view = View { index, version, epoch, props: lent.as_ref().map(|lent| &*lent.props) };
        // A rescan renumbers entries. Non-search requests must never use the previous list's IDs.
        if matches!(request, Request::Hashes { .. } | Request::Ran { .. } | Request::Selection { .. })
            && held.as_ref().is_some_and(|h| h.epoch != LIST_EPOCH && h.epoch != epoch)
        {
            return Response::Error("results expired after an index rescan; search again".into());
        }
        if let Some(h) = held.as_mut() {
            let need = Self::places_asked(h, &request);
            if let Err(error) = self.order_to(caller, view, limits, ctl, h, need) {
                return error;
            }
        }
        match request {
            // Handled before the index is locked (see `answer_conn`); here only a caller that skipped it ends up.
            Request::FileList { .. } => Response::Error("file lists need a connection".into()),
            Request::Progress { .. } | Request::Cancel { .. } | Request::FlushState => {
                Response::Error("progress and cancel need a connection".into())
            }
            Request::Status => Response::Status { entries: index.live_len() as u64, batches: version },
            Request::Ran { ranges } => {
                let Some(h) = held.as_ref() else { return Response::Error("no results".into()) };
                // The list holds only what the caller may see, so they cannot record an entry they cannot.
                let when = now_filetime();
                let mut store = lock(&self.runs);
                let mut left = 10_000usize;
                for (first, last) in ranges {
                    for position in (first as usize)..=(last as usize).min(h.ids.len().saturating_sub(1)) {
                        if left == 0 || h.ids.is_empty() {
                            break;
                        }
                        left -= 1;
                        store.note(caller.0, index.path_bytes(h.ids[position]), when);
                    }
                }
                Response::Done
            }
            Request::Limits { budget_mb, seconds, file_mb, pattern_mb } => {
                let (sort, dates) = (limits.sort, limits.dates);
                *limits = self.limit_config.asked(budget_mb, seconds, file_mb, pattern_mb);
                (limits.sort, limits.dates) = (sort, dates);
                Response::Done
            }
            Request::Journal { action, query, before, after, limit } => {
                let visible = self.visibility(caller, index, version);
                let wanted = query.to_lowercase();
                let limit = limit.min(MAX_JOURNAL_ROWS) as usize;
                if lock(&self.journal).off {
                    return Response::Error(
                        "the Index Journal is turned off (journal = no, Options > Indexes)".into(),
                    );
                }
                let mut out = Vec::new();
                // Newest first, in chunks so the lookups are done together: each walks the index once to find the volume
                // roots. The journal is let go in between, since the changes on the disk go into it as they are applied.
                let mut next = Some(if before == 0 { u64::MAX } else { before });
                while let Some(before) = next.filter(|_| out.len() < limit) {
                    let mut chunk = Vec::new();
                    let mut at = Some(before);
                    while let Some(before) = at.filter(|_| chunk.len() < Journal::AT_ONCE) {
                        at = lock(&self.journal).look(before, after, action, &wanted, &mut chunk);
                    }
                    next = at;
                    if chunk.is_empty() {
                        break;
                    }
                    // What the caller may see: the entry if it is there, else what was in the folder it was in.
                    // The entry, the folder it is in, and for a rename or move the folder it was in (shown
                    // only to a caller who may see that folder), looked up together.
                    let n = chunk.len();
                    let mut paths: Vec<&[u8]> = chunk.iter().map(|e| e.path.as_slice()).collect();
                    paths.extend(chunk.iter().map(|e| match e.path.iter().rposition(|&b| b == b'/') {
                        Some(0) | None => &b"/"[..],
                        Some(at) => &e.path[..at],
                    }));
                    paths.extend(chunk.iter().map(|e| match e.old.iter().rposition(|&b| b == b'/') {
                        Some(0) => &b"/"[..],
                        Some(at) => &e.old[..at],
                        None => &b""[..],
                    }));
                    let all_found = index.find_paths(&paths);
                    let (found, rest) = all_found.split_at(n);
                    let (parent_found, old_parent_found) = rest.split_at(n);
                    for (i, e) in chunk.into_iter().enumerate() {
                        // An entry no longer there is shown to whoever may look inside the folder it was in.
                        let seen = match (found[i], parent_found[i]) {
                            (Some(id), _) => index.is_visible(&visible, id),
                            (None, Some(parent)) => index.is_open(&visible, parent),
                            (None, None) => false,
                        };
                        let old_seen = e.old.is_empty()
                            || old_parent_found[i].is_some_and(|id| index.is_open(&visible, id));
                        if seen && old_seen && out.len() < limit {
                            out.push(e);
                        }
                    }
                }
                Response::Journal(out)
            }
            Request::SortOptions { mix, then } => {
                let mut extra = SortExtra { mix, then: [None; MAX_THEN_KEYS] };
                for (slot, (code, descending)) in extra.then.iter_mut().zip(then) {
                    let Some(key) = SortKey::from_code(code) else {
                        return Response::Error(format!("unknown sort {code}"));
                    };
                    if !Index::multi_sortable(key) {
                        return Response::Error(format!("an advanced sort cannot use sort key {code}"));
                    }
                    *slot = Some((key, descending));
                }
                // (The same again is no reason to lose the list, and what is selected in it.)
                if limits.sort != extra {
                    limits.sort = extra;
                    *held = None;
                }
                Response::Done
            }
            Request::Hint { query } => Request::answer_hint(&query),
            Request::Dates { day_first, week_start } => {
                limits.dates = (day_first, week_start);
                *held = None;
                Response::Done
            }
            Request::ImportRuns { items } => {
                lock(&self.runs).import(caller.0, items);
                Response::Done
            }
            Request::Runs { offset, limit } => {
                let none = HashMap::new();
                let (total, mut entries) = {
                    let store = lock(&self.runs);
                    run_page(store.users.get(&caller.0).unwrap_or(&none).iter(), offset, limit)
                };
                // Whether a file is there is said only of what a search would show this caller.
                let visible = self.visibility(caller, index, version);
                let paths: Vec<&[u8]> = entries.iter().map(|e| e.path.as_slice()).collect();
                let found: Vec<bool> = index
                    .find_paths(&paths)
                    .into_iter()
                    .map(|id| id.is_some_and(|id| index.is_visible(&visible, id)))
                    .collect();
                entries.iter_mut().zip(found).for_each(|(e, found)| e.found = found);
                Response::Runs { total, entries }
            }
            Request::Rescan => {
                let mut asked = lock(&self.rescan);
                let Some((tx, last)) = asked.as_mut() else {
                    return Response::Error("rescans are not available".into());
                };
                if last.is_some_and(|t| t.elapsed() < RESCAN_GAP) {
                    return Response::Error("a rescan was asked for a moment ago".into());
                }
                *last = Some(Instant::now());
                let network = lock(&self.network).iter().map(|m| m.mount.mount_point.clone()).collect();
                *lock(&self.network_asked) = network;
                self.rescan_all.store(true, Ordering::Release);
                let _ = tx.send(());
                Response::Done
            }
            Request::RescanMount { mount_point } => {
                if lock(&self.network).iter().any(|m| m.mount.mount_point == mount_point) {
                    lock(&self.network_asked).insert(mount_point);
                    return Response::Done;
                }
                if !lock(&self.indexed_mounts).contains(&mount_point) {
                    return Response::Error("the service does not index that mount point".into());
                }
                let asked = lock(&self.rescan);
                let Some((tx, _)) = asked.as_ref() else {
                    return Response::Error("rescans are not available".into());
                };
                {
                    let mut pending = lock(&self.rescan_mounts);
                    if !pending.contains(&mount_point) {
                        pending.push(mount_point);
                    }
                }
                let _ = tx.send(());
                Response::Done
            }
            Request::SetRunRetention { days } => {
                if days > 36500 {
                    return Response::Error("retention exceeds 36500 days".into());
                }
                lock(&self.runs).set_retention(caller.0, days, now_filetime());
                Response::Done
            }
            Request::SetRunCount { path, count } => {
                lock(&self.runs).set(caller.0, path, count);
                Response::Done
            }
            Request::Hashes { algo, offset, limit } => {
                let reader =
                    Reader::new(index, &self.content, *limits, version, Some(caller.clone()), ctl.clone());
                if algo == TOTAL_SIZE {
                    let Some(h) = held.as_mut() else { return Response::Error("no results".into()) };
                    // Asked again after each change, for a list that may have every entry (`quick_update`).
                    let whole = offset == 0
                        && limit as usize >= h.ids.len()
                        && (h.epoch, h.version) == (view.epoch, version)
                        && !index.leaves_out(SortKey::Size);
                    if let Some(size) = h.size.filter(|_| whole) {
                        return Response::Hashes(vec![size.to_le_bytes().to_vec()]);
                    }
                    let ids = h.ids.get(offset as usize..).unwrap_or_default();
                    let mut total = 0u64;
                    for part in ids[..ids.len().min(limit as usize)].chunks(16 * 1024) {
                        // Sizes left out of the index are read from the disk, within the search's time.
                        if index.leaves_out(SortKey::Size) && reader.over() {
                            return Response::Error(reader.stopped().unwrap_or_default());
                        }
                        total = total.saturating_add(index.total_size(part));
                    }
                    if whole {
                        h.size = Some(total).filter(|&size| size < u64::MAX);
                    }
                    return Response::Hashes(vec![total.to_le_bytes().to_vec()]);
                }
                if matches!(algo, DISK_SIZE | FILE_ID | PARENT_FILE_ID | HARD_LINKS | RUN_COUNT | DATE_RUN) {
                    let Some(h) = held.as_mut() else { return Response::Error("no results".into()) };
                    // The list holds what the caller may see, and these numbers need nothing more. A folder
                    // has a file number but no size on disk or link count of the kind a file has.
                    let runs =
                        matches!(algo, RUN_COUNT | DATE_RUN).then(|| self.runs_for(caller, index, version));
                    let known = &h.numbers;
                    let rows = h.ids.iter().skip(offset as usize).take(limit.min(MAX_HASH_ROWS) as usize);
                    let found: Vec<(u32, Option<u64>)> = rows
                        .map(|&id| {
                            let before = known.get(&(algo, id)).filter(|n| n.0 == index.stamps(id).changed);
                            let number = match algo {
                                RUN_COUNT => runs.as_ref().and_then(|r| r.get(&id)).map(|r| u64::from(r.0)),
                                DATE_RUN => runs.as_ref().and_then(|r| r.get(&id)).map(|r| r.1 as u64),
                                _ if before.is_some() => before.map(|n| n.1),
                                FILE_ID => reader.file_id(id),
                                PARENT_FILE_ID => reader.parent_file_id(id),
                                _ if index.is_dir(id) => None,
                                DISK_SIZE => reader.disk_size(id),
                                _ => reader.hard_links(id),
                            };
                            (id, number)
                        })
                        .collect();
                    // One that was stopped, or ran out of time, has not looked at the rest: those are not without a number.
                    let without = found.iter().filter(|(_, number)| number.is_none()).count();
                    let again = match reader.stopped() {
                        Some(why) if why == CANCELLED => Some(why),
                        Some(_)
                            if h.unread.gets_further(
                                (algo, offset, limit),
                                (without, 0),
                                without < found.len(),
                            ) =>
                        {
                            Some(everywhere_core::proto::NOT_ALL_READ.into())
                        }
                        _ => None,
                    };
                    if let Some(why) = again {
                        if h.numbers.len() > 64 * MAX_HASH_ROWS as usize {
                            h.numbers.clear();
                        }
                        for (id, number) in found {
                            if let Some(number) = number {
                                h.numbers.insert((algo, id), (index.stamps(id).changed, number));
                            }
                        }
                        return Response::Error(why);
                    }
                    h.unread.remove(&(algo, offset, limit));
                    let numbers = found.into_iter().map(|(id, number)| {
                        h.numbers.remove(&(algo, id));
                        number.map_or_else(Vec::new, |n| n.to_le_bytes().to_vec())
                    });
                    return Response::Hashes(numbers.collect());
                }
                let code = algo;
                let (Some(algo), Some(h)) = (Algo::from_code(algo), held.as_mut()) else {
                    return Response::Error("no results".into());
                };
                let asked: Vec<u32> = h
                    .ids
                    .iter()
                    .skip(offset as usize)
                    .take(limit.min(MAX_HASH_ROWS) as usize)
                    .copied()
                    .collect();
                // The small ones first: one that takes longer than there is time must not keep the others from being read.
                let mut turns: Vec<usize> = (0..asked.len()).collect();
                turns.sort_by_key(|&at| index.size(asked[at]));
                let mut hashes = vec![Vec::new(); asked.len()];
                let mut unread = 0;
                for at in turns {
                    // Only a file the caller may read; the answer for another would give away
                    // whether it holds what some other file holds.
                    let id = asked[at];
                    if index.is_dir(id) || !index.can_read(id, caller.0, &caller.1) {
                        continue;
                    }
                    match reader.digests_in_parts(id) {
                        Some(found) => hashes[at] = found.get(algo).to_vec(),
                        None => unread += 1,
                    }
                }
                // Empty for a file that cannot be read.
                let stopped_at = reader.stopped_at.load(Ordering::Relaxed);
                let began = reader.hashed.load(Ordering::Relaxed) > 0 || stopped_at > 0;
                let stopped = reader.stopped();
                match stopped {
                    Some(why) if why == CANCELLED => Response::Error(why),
                    Some(_) if h.unread.gets_further((code, offset, limit), (unread, stopped_at), began) => {
                        Response::Error(everywhere_core::proto::NOT_ALL_READ.into())
                    }
                    _ => {
                        h.unread.remove(&(code, offset, limit));
                        Response::Hashes(hashes)
                    }
                }
            }
            // Windows Property System values; Linux has none.
            Request::PropertyValues { .. } | Request::SortProperty { .. } => {
                Response::Error("Windows properties are not available here".into())
            }
            Request::Selection { ranges } => {
                if let Some(h) = held.as_mut() {
                    let mut ids = HashSet::new();
                    for (first, last) in ranges {
                        let end = (last as usize).min(h.ids.len().saturating_sub(1));
                        if (first as usize) <= end && !h.ids.is_empty() {
                            ids.extend(&h.ids[first as usize..=end]);
                        }
                    }
                    h.selected = Arc::new(Mutex::new(Selected { epoch: h.epoch, ids }));
                    if h.epoch != LIST_EPOCH {
                        let mut known = lock(&self.selections);
                        known.retain(|s| s.strong_count() > 0);
                        known.push(Arc::downgrade(&h.selected));
                    }
                }
                Response::Done
            }
            Request::Update => self.update(caller, held, limits, ctl, view),
            Request::Search { query, flags, sort, utc_offset, offset, limit, match_options } => self
                .search_index(
                    caller,
                    held,
                    limits,
                    ctl,
                    view,
                    (query, flags, sort, utc_offset, match_options),
                    offset,
                    limit,
                ),
        }
    }

    /// The rows of `ids` as `caller` sees them, with properties when `flags` asks (`PROPS`).
    /// There can be fewer than `ids` when their paths are very long (`MAX_ROW_BYTES`).
    pub(super) fn rows(
        &self,
        caller: &Caller,
        view: View<'_>,
        flags: u8,
        reader: &Reader<'_>,
        ids: impl Iterator<Item = u32>,
    ) -> Vec<Row> {
        let index = view.index;
        let held_props;
        let props: Option<&PropStore> = match view.props {
            _ if flags & PROPS == 0 => None,
            Some(props) => Some(props),
            None => {
                held_props = self.props_for(index, view.epoch);
                Some(&held_props)
            }
        };
        let totals = self.totals_for(caller, index, view.version);
        let mut room = MAX_ROW_BYTES;
        ids.map_while(|id| within(&mut room, index.path_bytes(id)).map(|path| (id, path)))
            .map(|(id, path)| {
                let (size, mtime, created, accessed) = index.shown_values(id, Some(&totals));
                let kept = props
                    .as_ref()
                    .and_then(|p| p.get(id))
                    .filter(|p| !p.is_empty() && index.can_read_props(id, caller.0, &caller.1));
                let kept = kept.map(|p| p.to_props());
                let shown = if props.is_some() && self.prop_rules.keeps_some() {
                    self.shown_props(reader, id, kept)
                } else {
                    kept
                };
                Row {
                    props: shown,
                    path,
                    size,
                    mtime,
                    created,
                    accessed,
                    changed: index.changed(id),
                    recent: index.recently_changed(id),
                    attrs: index.attributes(id),
                    flags: index.flags(id),
                }
            })
            .collect()
    }

    /// A shown row's properties when only some are kept: those, with the rest read from the file now, as Everything
    /// gathers a property it does not index. What was read is remembered until the file changes; whether this caller
    /// may read it is asked each time.
    pub(super) fn shown_props(&self, reader: &Reader<'_>, id: u32, kept: Option<Props>) -> Option<Props> {
        const REMEMBERED: usize = 4096;
        let index = reader.index;
        let readable = reader.caller.as_ref().is_none_or(|(uid, gids)| index.can_read(id, *uid, gids));
        if !readable || Self::property_extension(index, id).is_none() || !reader.acl_allows(id) {
            return kept;
        }
        let path = index.path_bytes(id);
        let (size, mtime) = (index.size(id), index.mtime(id));
        let known = lock(&self.shown_props)
            .get(&path)
            .filter(|(s, m, _)| (*s, *m) == (size, mtime))
            .map(|(_, _, props)| props.clone());
        let read = match known {
            Some(props) => props,
            None => {
                let props = reader.tags(id);
                if props.is_none() && reader.over() {
                    return kept; // not looked at: the time is up
                }
                let props = props.unwrap_or_default();
                let mut shown = lock(&self.shown_props);
                if shown.len() >= REMEMBERED {
                    shown.clear();
                }
                shown.insert(path, (size, mtime, props.clone()));
                props
            }
        };
        let mut out = everywhere_core::props::keep(&read, |field| !self.prop_rules.keeps(field, false));
        if let Some(kept) = kept {
            everywhere_core::props::merge(&mut out, &kept);
        }
        (out.size, out.mtime) = (size, mtime);
        Some(out).filter(|p| !p.is_empty())
    }
}

/// `path`, unless it does not fit in the `room` an answer has left.
fn within(room: &mut usize, path: Vec<u8>) -> Option<Vec<u8>> {
    *room = room.checked_sub(path.len())?;
    Some(path)
}
