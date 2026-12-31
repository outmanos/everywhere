//! The protocol between the service and its clients, over a Unix socket.
//!
//! Each message is a frame: a 4-byte little-endian length, then that many bytes.
//! A client sends a request frame and reads one response frame. Integers are
//! little-endian. Both sides treat what they read as untrusted.

use std::io::{self, Read, Write};

/// Where the service listens by default.
pub const DEFAULT_SOCKET: &str = "/run/everywhere/everywhere.sock";
/// Largest request the service accepts.
pub const MAX_REQUEST: usize = 64 * 1024;
/// Items one `Request::ImportRuns` may carry.
pub const MAX_IMPORT_RUNS: usize = 500;
/// Keys `Request::SortOptions` may add to the one of the search.
pub const MAX_THEN_KEYS: usize = 2;
/// `Request::Journal` actions: 0 asks for all of them.
pub const JOURNAL_CREATED: u8 = 1;
pub const JOURNAL_MODIFIED: u8 = 2;
pub const JOURNAL_DELETED: u8 = 3;
/// A file or folder that took another name in the same folder, or went to another folder (`JournalEntry::old`).
pub const JOURNAL_RENAMED: u8 = 4;
pub const JOURNAL_MOVED: u8 = 5;
/// Most entries one `Request::Journal` answers with.
pub const MAX_JOURNAL_ROWS: u32 = 2000;
/// Most entries one `Request::Runs` answers with.
pub const MAX_RUN_ROWS: u32 = 5000;
/// Largest response a client accepts.
pub const MAX_RESPONSE: usize = 64 << 20;
/// Most rows the service returns for one request; ask again with a larger offset for more.
pub const MAX_ROWS: u32 = 5000;
/// The most bytes the paths of the rows in one answer take. One with fewer rows than were asked for because of it is a page
/// like any other: the next begins where it ends.
pub const MAX_ROW_BYTES: usize = 32 << 20;

/// Search flag: match case exactly.
pub const MATCH_CASE: u8 = 1;
/// Search flag: match text against full paths instead of names.
pub const MATCH_PATH: u8 = 2;
/// Search flag: reverse the order.
pub const DESCENDING: u8 = 4;
/// Search flag: run the search again even if this connection's last search was the same. A
/// client sets it on the first request of a search and leaves it off while fetching more
/// rows of that same search.
pub const FRESH: u8 = 8;
/// Search flag: match whole words only.
pub const WHOLE_WORD: u8 = 16;
/// Search flag: read text as regular expressions.
pub const REGEX: u8 = 32;
/// Search flag (with `FRESH`): carry the selection over to the new results. The service keeps
/// what the client selected (`Request::Selection`) as entries, not positions, and says where
/// they are now.
pub const KEEP_SELECTION: u8 = 64;
/// Send the properties read from file contents (tags, length, dimensions) with each row, for the
/// files the caller may read.
pub const PROPS: u8 = 128;
/// `match_options` of a search: more matching rules than `flags` has room for. Each can also be set for one term by a
/// modifier (`diacritics:`, `prefix:`, `suffix:`, `ignore-punctuation:`, `ignore-whitespace:`).
pub const OPT_DIACRITICS: u8 = 1;
pub const OPT_PREFIX: u8 = 2;
pub const OPT_SUFFIX: u8 = 4;
pub const OPT_IGNORE_PUNCTUATION: u8 = 8;
pub const OPT_IGNORE_WHITESPACE: u8 = 16;
/// Options > Search: AND binds tighter than OR; `AND`, `OR` and `NOT` are operators; a wildcard may match anywhere in a name.
pub const OPT_AND_OVER_OR: u8 = 32;
pub const OPT_OPERATOR_WORDS: u8 = 64;
pub const OPT_WILDCARDS_ANYWHERE: u8 = 128;
/// `sort` value meaning "in index order, unsorted".
pub const SORT_NONE: u8 = 255;
/// `sort` value meaning "by the Windows property the connection named last" (`Request::SortProperty`).
pub const SORT_PROPERTY: u8 = 254;

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Request {
    /// Rows `offset..offset + limit` of the results for `query`, ordered by `sort` (a
    /// `SortKey` code, or `SORT_NONE`). `utc_offset` is the client's local time zone in
    /// seconds east of UTC, for dates in the query.
    Search {
        query: String,
        flags: u8,
        sort: u8,
        utc_offset: i32,
        offset: u32,
        limit: u32,
        match_options: u8,
    },
    /// The positions, inclusive and in the current result list, of the entries the user has
    /// selected.
    Selection {
        ranges: Vec<(u32, u32)>,
    },
    Status,
    /// From now on this connection is sent `Response::Progress` frames, before the answer, while a search
    /// takes a while. Answered with `Done`. `name` is a number of the client's choice for `Cancel`, 0 for none.
    Progress {
        name: u64,
    },
    /// Stops what this user has under way on the connections of that name (`Progress`), or with 0 on all others. Answered
    /// with `Done`. A search that is stopped answers with the error `CANCELLED`.
    Cancel {
        name: u64,
    },
    /// The hashes (`algo` is an `Algo` code, see `Algo::code`) of the files in rows `offset..offset + limit`
    /// of the current result list. Reads the files; the service stops when a search's read limit is reached.
    /// With `algo` `DISK_SIZE`, `FILE_ID`, `PARENT_FILE_ID` or `HARD_LINKS` the answer is that number for each entry instead, as 8
    /// little-endian bytes (empty if unknown).
    Hashes {
        algo: u8,
        offset: u32,
        limit: u32,
    },
    /// The entries at these positions (inclusive ranges) of the current result list were opened from the
    /// program: the service adds one to their run count and notes the time, for this caller only.
    Ran {
        ranges: Vec<(u32, u32)>,
    },
    /// Adds to the caller's own run history: files they opened elsewhere (the importer of another program's
    /// history). Each item is a full path, how often it was opened and when last (a Windows FILETIME). An entry the
    /// history already has keeps the larger count and the later date, so importing twice changes nothing. At most
    /// `MAX_IMPORT_RUNS` items. Answered with `Done`.
    ImportRuns {
        items: Vec<(Vec<u8>, u32, i64)>,
    },
    /// Sets how often the caller opened one file: the count replaces the one the run history has, and 0 forgets the
    /// file. The date it was last opened is kept. An empty path with a count of 0 forgets the caller's whole history,
    /// files that are no longer in the index too. Answered with `Done`.
    SetRunCount {
        path: Vec<u8>,
        count: u32,
    },
    /// The caller's own run history, the last opened first: up to `limit` (`MAX_RUN_ROWS` at most) entries after the
    /// first `offset`. Also of files that are gone, which no search finds. Answered with `Response::Runs`.
    Runs {
        offset: u32,
        limit: u32,
    },
    /// Retention for this caller in days; zero disables automatic expiry.
    SetRunRetention {
        days: u32,
    },
    /// Asks the service to read the disks again and swap the fresh index in. Any user may ask, but only one rescan
    /// is started in a short while (answered with an error that says so). Answered with `Done`.
    Rescan,
    /// Flush state before a managed stop. Only root and the service account may request this.
    FlushState,
    /// Reads one mounted file system again (the mount point as the service indexes it) and swaps just that part of the
    /// index. Answered with `Done`, or an error when the service does not index such a mount.
    RescanMount {
        mount_point: Vec<u8>,
    },
    /// Searches this connection makes in a list of files the client sends, instead of the machine's index. `step` 0
    /// starts a list (`data` is its name), 1 adds a piece of its text (at most one frame), 2 ends it and makes it
    /// the list searched, 3 goes back to the machine's index. The text is an `.efu` file (CSV with a `Filename`
    /// header) or one path per line. The service never opens the listed files: a list is only names.
    FileList {
        step: u8,
        data: Vec<u8>,
    },
    /// What this connection's searches may read from files, in place of the service's defaults. A
    /// value of 0 means the default; the service lowers any value above its own ceiling. `budget_mb`
    /// is the most one search reads in all, `seconds` how long it may take, `file_mb` how much of the
    /// start of a file `content:` looks at, `pattern_mb` the same for regular expressions and whole words.
    Limits {
        budget_mb: u32,
        seconds: u32,
        file_mb: u32,
        pattern_mb: u32,
    },
    /// How this connection's searches are ordered beyond the key of the search itself: `then` is up to
    /// `MAX_THEN_KEYS` more `(SortKey code, descending)` pairs for entries equal on the one before, and `mix` puts
    /// files and folders in one order. Stays until it is sent again; an empty `then` and no `mix` is the default.
    /// Answered with `Done`.
    SortOptions {
        mix: bool,
        then: Vec<(u8, bool)>,
    },
    /// The changes the service saw in the file system, newest first (see `JournalEntry`): up to `limit`
    /// (`MAX_JOURNAL_ROWS` at most) entries older than `before` (an `id`; 0 for the newest) and newer than
    /// `after` (0 for all of them), of one action (`JOURNAL_*`, 0 for any) whose path contains `query` (case does not matter; empty for any). Only changes in
    /// places the caller may see. Answered with `Response::Journal`.
    Journal {
        action: u8,
        query: String,
        before: u64,
        after: u64,
        limit: u32,
    },
    /// The connection's last search again, on the index as it is now, answered with what moved in its list rather than
    /// the list itself (`Response::Update`), so a window can follow changes to the files in place. Answered with an
    /// error when there is no search to update, or when more rows changed than one answer carries (`MAX_ROWS`): the
    /// client then searches again. Afterwards the connection's list is the new one.
    Update,
    /// The Windows property `name` (a canonical name such as `System.Author`) of the entries in rows
    /// `offset..offset + limit` of the current result list, answered with `Response::Hashes`: per entry empty when it
    /// has none, else `PROPERTY_*` and the value (a number or time as 8 little-endian bytes, a flag as one, text as
    /// UTF-8 cut to fit).
    PropertyValues {
        name: String,
        offset: u32,
        limit: u32,
    },
    /// The Windows property a search with `sort` `SORT_PROPERTY` orders by, for this connection (empty: none).
    SortProperty {
        name: String,
    },
    /// How this connection's searches read dates, from the caller's locale, which the Linux service cannot see:
    /// whether `3/4/2026` is April 3 (else March 4), and the first day of the week, 0 for Monday (which it is until
    /// this is sent) to 6 for Sunday. The Windows backend has the caller's locale itself. Answered with `Done`.
    Dates {
        day_first: bool,
        week_start: u8,
    },
    /// What to say about a search that found nothing (`query::hint`). Answered with `Response::Hashes`: empty when there is
    /// nothing to say, else the kind as one byte, the name and what to use instead.
    Hint {
        query: String,
    },
}

/// One file of a run history.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct RunEntry {
    pub path: Vec<u8>,
    pub count: u32,
    /// When it was last opened, a Windows FILETIME; 0 when unknown.
    pub date: i64,
    /// Whether the index has it, in a place the caller may see.
    pub found: bool,
}

/// The kinds of value in a `PropertyValues` answer.
pub const PROPERTY_NUMBER: u8 = b'n';
pub const PROPERTY_TIME: u8 = b't';
pub const PROPERTY_FLAG: u8 = b'b';
pub const PROPERTY_TEXT: u8 = b's';

/// One change the service saw while running. The service persists a bounded journal across managed restarts.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct JournalEntry {
    /// Counts up from 1 for as long as the service runs.
    pub id: u64,
    /// When the service saw it, a Windows FILETIME.
    pub time: i64,
    /// `JOURNAL_CREATED`, `JOURNAL_MODIFIED`, `JOURNAL_DELETED`, `JOURNAL_RENAMED` or `JOURNAL_MOVED`.
    pub action: u8,
    pub path: Vec<u8>,
    /// Where a renamed or moved item was before (`path` is where it is now); empty for the other actions.
    pub old: Vec<u8>,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Row {
    pub path: Vec<u8>,
    pub size: u64,
    /// Windows FILETIME.
    pub mtime: i64,
    /// Windows FILETIMEs; 0 when unknown.
    pub created: i64,
    pub accessed: i64,
    pub changed: i64,
    /// When the service's index last added or changed the entry (a FILETIME), 0 if it has not.
    pub recent: i64,
    /// Windows file attribute bits.
    pub attrs: u32,
    /// Tags and media facts; only when asked for with `PROPS`, and only for files the caller may read.
    pub props: Option<crate::props::Props>,
    /// `FLAG_*` bits.
    pub flags: u8,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Response {
    /// `total` counts every result the caller may see; `rows` is the requested window.
    /// `version` is that of the index the search was made on, for every page of it. `selection` is only set on the
    /// first reply of a search made with `KEEP_SELECTION`: where the entries selected before
    /// are now, as inclusive ranges of positions.
    Results {
        total: u64,
        version: u64,
        selection: Vec<(u32, u32)>,
        rows: Vec<Row>,
    },
    /// `entries` is the whole index; `batches` counts change batches applied since the scan.
    Status {
        entries: u64,
        batches: u64,
    },
    /// The request was carried out.
    Done,
    Error(String),
    /// One entry per row asked for: the hash, or empty for a folder, a file the caller may not read, one
    /// that could not be read, or one the service stopped before reaching.
    Hashes(Vec<Vec<u8>>),
    /// How far a slow search is: `done` of `total` files looked at in the step `phase` (`PHASE_QUERYING`,
    /// `PHASE_SORTING`), or how many drives are read (`PHASE_READING`). Sent any number of times before the answer to a connection that asked with
    /// `Request::Progress`; the total is 0 while it is not known.
    Progress {
        done: u64,
        total: u64,
        phase: u8,
    },
    /// The answer to `Request::Journal`, newest first.
    Journal(Vec<JournalEntry>),
    /// The answer to `Request::Runs`; `total` counts the whole history.
    Runs {
        total: u32,
        entries: Vec<RunEntry>,
    },
    /// The answer to `Request::Update`. Applied in order, it turns the old list into the new one: take out the
    /// `removed` positions of the old list, then put rows in at the `inserted` positions of the new list; the rows at
    /// the `updated` positions of the new list are the same entries with other details. All are inclusive ranges in
    /// ascending order. `rows` are the entries at the inserted and the updated positions, in ascending order of
    /// position. `total` and `version` are those of the new list.
    Update {
        total: u64,
        version: u64,
        removed: Vec<(u32, u32)>,
        inserted: Vec<(u32, u32)>,
        updated: Vec<(u32, u32)>,
        rows: Vec<Row>,
    },
}

/// The error text of a search that was stopped with `Request::Cancel`.
pub const CANCELLED: &str = "cancelled";
/// The error text of a `Hashes` request that ran out of time after it had read some of the files. Those are kept, so the same
/// request again gets further.
pub const NOT_ALL_READ: &str = "not all files were read yet; ask again";
pub const PHASE_QUERYING: u8 = 0;
pub const PHASE_SORTING: u8 = 1;
/// The first start: `done` of `total` drives are in the index, and the answer that follows knows only those. (A connection
/// that did not ask for progress waits until all are.)
pub const PHASE_READING: u8 = 2;

/// The `algo` of a `Hashes` request that asks for sizes on disk.
pub const DISK_SIZE: u8 = 4;

/// The `algo` of a `Hashes` request that asks for file numbers (inodes), and for hard link counts. Answers are
/// 8 little-endian bytes per file, like `DISK_SIZE`.
pub const FILE_ID: u8 = 5;
pub const HARD_LINKS: u8 = 6;
/// The same for how often the caller opened the entry from the program, and when last (a FILETIME).
pub const RUN_COUNT: u8 = 7;
pub const DATE_RUN: u8 = 8;
/// The sum of the sizes of the files (folders left out) among `limit` results from `offset`, as one 8-byte
/// little-endian answer. Not capped by `MAX_HASH_ROWS`.
pub const TOTAL_SIZE: u8 = 9;
/// The file ID of each result's indexed parent directory.
pub const PARENT_FILE_ID: u8 = 10;

/// The most rows one `Hashes` request may ask for.
pub const MAX_HASH_ROWS: u32 = 256;

pub fn write_frame(w: &mut impl Write, body: &[u8]) -> io::Result<()> {
    let len = u32::try_from(body.len()).map_err(|_| io::ErrorKind::InvalidInput)?;
    w.write_all(&len.to_le_bytes())?;
    w.write_all(body)?;
    w.flush()
}

/// Reads one frame. `Ok(None)` means the other side closed the connection between frames.
pub fn read_frame(r: &mut impl Read, max: usize) -> io::Result<Option<Vec<u8>>> {
    let mut len = [0u8; 4];
    match r.read(&mut len)? {
        0 => return Ok(None),
        n => r.read_exact(&mut len[n..])?,
    }
    let len = u32::from_le_bytes(len) as usize;
    if len > max {
        return Err(io::Error::new(io::ErrorKind::InvalidData, "frame is too large"));
    }
    let mut body = vec![0u8; len];
    r.read_exact(&mut body)?;
    Ok(Some(body))
}

/// A cursor over a received frame; every read is bounds-checked.
struct Reader<'a>(&'a [u8]);

impl<'a> Reader<'a> {
    fn bytes(&mut self, n: usize) -> Option<&'a [u8]> {
        let (head, rest) = self.0.split_at_checked(n)?;
        self.0 = rest;
        Some(head)
    }
    fn u8(&mut self) -> Option<u8> {
        self.bytes(1).map(|b| b[0])
    }
    fn u32(&mut self) -> Option<u32> {
        Some(u32::from_le_bytes(self.bytes(4)?.try_into().ok()?))
    }
    fn u64(&mut self) -> Option<u64> {
        Some(u64::from_le_bytes(self.bytes(8)?.try_into().ok()?))
    }
    /// A count followed by that many pairs of numbers.
    fn ranges(&mut self) -> Option<Vec<(u32, u32)>> {
        let count = self.u32()? as usize;
        // Each range takes eight bytes, which bounds the allocation by the frame size.
        let mut out = Vec::with_capacity(count.min(self.0.len() / 8));
        for _ in 0..count {
            out.push((self.u32()?, self.u32()?));
        }
        Some(out)
    }
}

fn put_ranges(out: &mut Vec<u8>, ranges: &[(u32, u32)]) {
    out.extend_from_slice(&(ranges.len() as u32).to_le_bytes());
    for (a, b) in ranges {
        out.extend_from_slice(&a.to_le_bytes());
        out.extend_from_slice(&b.to_le_bytes());
    }
}

/// A count, then each row: flags, size, the five times, attributes, properties (length, or `u32::MAX` for none), path.
fn put_rows(out: &mut Vec<u8>, rows: &[Row]) {
    out.extend_from_slice(&(rows.len() as u32).to_le_bytes());
    for row in rows {
        out.push(row.flags);
        out.extend_from_slice(&row.size.to_le_bytes());
        out.extend_from_slice(&row.mtime.to_le_bytes());
        for t in [row.created, row.accessed, row.changed, row.recent] {
            out.extend_from_slice(&t.to_le_bytes());
        }
        out.extend_from_slice(&row.attrs.to_le_bytes());
        match &row.props {
            Some(p) => {
                let mut body = Vec::new();
                p.encode(&mut body);
                out.extend_from_slice(&(body.len() as u32).to_le_bytes());
                out.extend_from_slice(&body);
            }
            None => out.extend_from_slice(&u32::MAX.to_le_bytes()),
        }
        out.extend_from_slice(&(row.path.len() as u32).to_le_bytes());
        out.extend_from_slice(&row.path);
    }
}

impl Reader<'_> {
    fn rows(&mut self) -> Option<Vec<Row>> {
        let count = self.u32()?;
        // Each row is at least 61 bytes, which bounds the allocation by the frame size.
        let mut rows = Vec::with_capacity((count as usize).min(self.0.len() / 61));
        for _ in 0..count {
            let flags = self.u8()?;
            let (size, mtime) = (self.u64()?, self.u64()? as i64);
            let (created, accessed, changed) = (self.u64()? as i64, self.u64()? as i64, self.u64()? as i64);
            let recent = self.u64()? as i64;
            let attrs = self.u32()?;
            let props = match self.u32()? {
                u32::MAX => None,
                n => Some(crate::props::Props::decode(self.bytes(n as usize)?)?),
            };
            let len = self.u32()? as usize;
            rows.push(Row {
                path: self.bytes(len)?.to_vec(),
                size,
                mtime,
                created,
                accessed,
                changed,
                recent,
                attrs,
                props,
                flags,
            });
        }
        Some(rows)
    }
}

impl Request {
    /// The answer to `Request::Hint`.
    pub fn answer_hint(query: &str) -> Response {
        Response::Hashes(crate::query::hint(query).map_or(Vec::new(), |hint| {
            vec![vec![hint.kind as u8], hint.name.into_bytes(), hint.instead.into_bytes()]
        }))
    }

    pub fn encode(&self) -> Vec<u8> {
        match self {
            Request::Search { query, flags, sort, utc_offset, offset, limit, match_options } => {
                let mut out = vec![1, *flags, *sort, *match_options];
                out.extend_from_slice(&utc_offset.to_le_bytes());
                out.extend_from_slice(&offset.to_le_bytes());
                out.extend_from_slice(&limit.to_le_bytes());
                out.extend_from_slice(query.as_bytes());
                out
            }
            Request::SetRunRetention { days } => {
                let mut out = vec![16];
                out.extend_from_slice(&days.to_le_bytes());
                out
            }
            Request::FlushState => vec![17],
            Request::Update => vec![18],
            Request::PropertyValues { name, offset, limit } => {
                let mut out = vec![19];
                out.extend_from_slice(&offset.to_le_bytes());
                out.extend_from_slice(&limit.to_le_bytes());
                out.extend_from_slice(name.as_bytes());
                out
            }
            Request::Dates { day_first, week_start } => vec![21, u8::from(*day_first), *week_start],
            Request::Hint { query } => [&[23], query.as_bytes()].concat(),
            Request::SortProperty { name } => {
                let mut out = vec![20];
                out.extend_from_slice(name.as_bytes());
                out
            }
            Request::Status => vec![2],
            Request::Progress { name: 0 } => vec![8],
            Request::Cancel { name: 0 } => vec![9],
            Request::Progress { name } => [&[8], &name.to_le_bytes()[..]].concat(),
            Request::Cancel { name } => [&[9], &name.to_le_bytes()[..]].concat(),
            Request::ImportRuns { items } => {
                let mut out = vec![10];
                out.extend_from_slice(&(items.len() as u32).to_le_bytes());
                for (path, count, date) in items {
                    out.extend_from_slice(&(path.len() as u32).to_le_bytes());
                    out.extend_from_slice(path);
                    out.extend_from_slice(&count.to_le_bytes());
                    out.extend_from_slice(&date.to_le_bytes());
                }
                out
            }
            Request::SetRunCount { path, count } => {
                let mut out = vec![11];
                out.extend_from_slice(&(path.len() as u32).to_le_bytes());
                out.extend_from_slice(path);
                out.extend_from_slice(&count.to_le_bytes());
                out
            }
            Request::Runs { offset, limit } => {
                let mut out = vec![22];
                out.extend_from_slice(&offset.to_le_bytes());
                out.extend_from_slice(&limit.to_le_bytes());
                out
            }
            Request::Rescan => vec![12],
            Request::RescanMount { mount_point } => {
                let mut out = vec![15];
                out.extend_from_slice(&(mount_point.len() as u32).to_le_bytes());
                out.extend_from_slice(mount_point);
                out
            }
            Request::Journal { action, query, before, after, limit } => {
                // Without a lower bound as it was before there was one, which the window's side still writes.
                let mut out = vec![if *after == 0 { 14 } else { 24 }, *action];
                out.extend_from_slice(&before.to_le_bytes());
                if *after != 0 {
                    out.extend_from_slice(&after.to_le_bytes());
                }
                out.extend_from_slice(&limit.to_le_bytes());
                out.extend_from_slice(query.as_bytes());
                out
            }
            Request::SortOptions { mix, then } => {
                let mut out = vec![13, u8::from(*mix), then.len() as u8];
                for (key, descending) in then {
                    out.extend_from_slice(&[*key, u8::from(*descending)]);
                }
                out
            }
            Request::Selection { ranges } => {
                let mut out = vec![3];
                put_ranges(&mut out, ranges);
                out
            }
            Request::Hashes { algo, offset, limit } => {
                let mut out = vec![4, *algo];
                out.extend_from_slice(&offset.to_le_bytes());
                out.extend_from_slice(&limit.to_le_bytes());
                out
            }
            Request::Ran { ranges } => {
                let mut out = vec![6];
                put_ranges(&mut out, ranges);
                out
            }
            Request::FileList { step, data } => {
                let mut out = vec![7, *step];
                out.extend_from_slice(data);
                out
            }
            Request::Limits { budget_mb, seconds, file_mb, pattern_mb } => {
                let mut out = vec![5];
                for v in [budget_mb, seconds, file_mb, pattern_mb] {
                    out.extend_from_slice(&v.to_le_bytes());
                }
                out
            }
        }
    }

    pub fn decode(body: &[u8]) -> Option<Request> {
        let mut r = Reader(body);
        match r.u8()? {
            1 => {
                let (flags, sort, match_options) = (r.u8()?, r.u8()?, r.u8()?);
                let utc_offset = r.u32()? as i32;
                let (offset, limit) = (r.u32()?, r.u32()?);
                Some(Request::Search {
                    query: String::from_utf8(r.0.to_vec()).ok()?,
                    flags,
                    sort,
                    utc_offset,
                    offset,
                    limit,
                    match_options,
                })
            }
            2 if r.0.is_empty() => Some(Request::Status),
            // (A client from before the names sends none.)
            tag @ (8 | 9) => {
                let name = if r.0.is_empty() { 0 } else { r.u64()? };
                let request = if tag == 8 { Request::Progress { name } } else { Request::Cancel { name } };
                r.0.is_empty().then_some(request)
            }
            10 => {
                let n = r.u32()? as usize;
                if n > MAX_IMPORT_RUNS {
                    return None;
                }
                let mut items = Vec::with_capacity(n.min(r.0.len() / 16));
                for _ in 0..n {
                    let len = r.u32()? as usize;
                    let path = r.bytes(len)?.to_vec();
                    items.push((path, r.u32()?, r.u64()? as i64));
                }
                r.0.is_empty().then_some(Request::ImportRuns { items })
            }
            12 if r.0.is_empty() => Some(Request::Rescan),
            15 => {
                let len = r.u32()? as usize;
                let mount_point = r.bytes(len)?.to_vec();
                r.0.is_empty().then_some(Request::RescanMount { mount_point })
            }
            tag @ (14 | 24) => {
                let (action, before) = (r.u8()?, r.u64()?);
                let after = if tag == 24 { r.u64()? } else { 0 };
                let limit = r.u32()?;
                let query = String::from_utf8(r.0.to_vec()).ok()?;
                Some(Request::Journal { action, before, after, limit, query })
            }
            13 => {
                let (mix, n) = (r.u8()? != 0, r.u8()? as usize);
                if n > MAX_THEN_KEYS {
                    return None;
                }
                let mut then = Vec::with_capacity(n);
                for _ in 0..n {
                    then.push((r.u8()?, r.u8()? != 0));
                }
                r.0.is_empty().then_some(Request::SortOptions { mix, then })
            }
            22 => {
                let (offset, limit) = (r.u32()?, r.u32()?);
                r.0.is_empty().then_some(Request::Runs { offset, limit })
            }
            17 if r.0.is_empty() => Some(Request::FlushState),
            18 if r.0.is_empty() => Some(Request::Update),
            19 => {
                let (offset, limit) = (r.u32()?, r.u32()?);
                Some(Request::PropertyValues { name: String::from_utf8(r.0.to_vec()).ok()?, offset, limit })
            }
            20 => Some(Request::SortProperty { name: String::from_utf8(r.0.to_vec()).ok()? }),
            21 => {
                let (day_first, week_start) = (r.u8()? != 0, r.u8()?);
                (r.0.is_empty() && week_start < 7).then_some(Request::Dates { day_first, week_start })
            }
            23 => Some(Request::Hint { query: String::from_utf8(r.0.to_vec()).ok()? }),
            16 => {
                let days = r.u32()?;
                (r.0.is_empty() && days <= 36500).then_some(Request::SetRunRetention { days })
            }
            11 => {
                let len = r.u32()? as usize;
                let path = r.bytes(len)?.to_vec();
                let count = r.u32()?;
                r.0.is_empty().then_some(Request::SetRunCount { path, count })
            }
            3 => {
                let ranges = r.ranges()?;
                r.0.is_empty().then_some(Request::Selection { ranges })
            }
            4 => {
                let (algo, offset, limit) = (r.u8()?, r.u32()?, r.u32()?);
                r.0.is_empty().then_some(Request::Hashes { algo, offset, limit })
            }
            7 => {
                let step = r.u8()?;
                Some(Request::FileList { step, data: r.0.to_vec() })
            }
            6 => {
                let ranges = r.ranges()?;
                r.0.is_empty().then_some(Request::Ran { ranges })
            }
            5 => {
                let (budget_mb, seconds, file_mb, pattern_mb) = (r.u32()?, r.u32()?, r.u32()?, r.u32()?);
                r.0.is_empty().then_some(Request::Limits { budget_mb, seconds, file_mb, pattern_mb })
            }
            _ => None,
        }
    }
}

/// The page of a run history that `Request::Runs` asks for: the last opened first, then by path. The caller fills in
/// `found`.
pub fn run_page<'a>(
    history: impl Iterator<Item = (&'a Vec<u8>, &'a (u32, i64))>,
    offset: u32,
    limit: u32,
) -> (u32, Vec<RunEntry>) {
    let mut all: Vec<(&Vec<u8>, &(u32, i64))> = history.collect();
    all.sort_unstable_by(|a, b| b.1.1.cmp(&a.1.1).then_with(|| a.0.cmp(b.0)));
    let page = all.iter().skip(offset as usize).take(limit.min(MAX_RUN_ROWS) as usize);
    let entries = page
        .map(|(path, (count, date))| RunEntry {
            path: (*path).clone(),
            count: *count,
            date: *date,
            found: false,
        })
        .collect();
    (all.len() as u32, entries)
}

impl Response {
    pub fn encode(&self) -> Vec<u8> {
        let mut out = Vec::new();
        match self {
            Response::Results { total, version, selection, rows } => {
                out.push(1);
                out.extend_from_slice(&total.to_le_bytes());
                out.extend_from_slice(&version.to_le_bytes());
                put_ranges(&mut out, selection);
                put_rows(&mut out, rows);
            }
            Response::Update { total, version, removed, inserted, updated, rows } => {
                out.push(8);
                out.extend_from_slice(&total.to_le_bytes());
                out.extend_from_slice(&version.to_le_bytes());
                for ranges in [removed, inserted, updated] {
                    put_ranges(&mut out, ranges);
                }
                put_rows(&mut out, rows);
            }
            Response::Status { entries, batches } => {
                out.push(2);
                out.extend_from_slice(&entries.to_le_bytes());
                out.extend_from_slice(&batches.to_le_bytes());
            }
            Response::Error(message) => {
                out.push(3);
                out.extend_from_slice(message.as_bytes());
            }
            Response::Done => out.push(4),
            Response::Progress { done, total, phase } => {
                out.push(6);
                out.push(*phase);
                out.extend_from_slice(&done.to_le_bytes());
                out.extend_from_slice(&total.to_le_bytes());
            }
            Response::Journal(entries) => {
                out.push(7);
                out.extend_from_slice(&(entries.len() as u32).to_le_bytes());
                for e in entries {
                    out.extend_from_slice(&e.id.to_le_bytes());
                    out.extend_from_slice(&e.time.to_le_bytes());
                    out.push(e.action);
                    out.extend_from_slice(&(e.path.len() as u32).to_le_bytes());
                    out.extend_from_slice(&e.path);
                    out.extend_from_slice(&(e.old.len() as u32).to_le_bytes());
                    out.extend_from_slice(&e.old);
                }
            }
            Response::Runs { total, entries } => {
                out.push(9);
                out.extend_from_slice(&total.to_le_bytes());
                out.extend_from_slice(&(entries.len() as u32).to_le_bytes());
                for e in entries {
                    out.extend_from_slice(&e.count.to_le_bytes());
                    out.extend_from_slice(&e.date.to_le_bytes());
                    out.push(u8::from(e.found));
                    out.extend_from_slice(&(e.path.len() as u32).to_le_bytes());
                    out.extend_from_slice(&e.path);
                }
            }
            Response::Hashes(list) => {
                out.push(5);
                out.extend_from_slice(&(list.len() as u32).to_le_bytes());
                for h in list {
                    out.push(h.len() as u8);
                    out.extend_from_slice(h);
                }
            }
        }
        out
    }

    pub fn decode(body: &[u8]) -> Option<Response> {
        let mut r = Reader(body);
        match r.u8()? {
            1 => {
                let (total, version) = (r.u64()?, r.u64()?);
                let selection = r.ranges()?;
                let rows = r.rows()?;
                r.0.is_empty().then_some(Response::Results { total, version, selection, rows })
            }
            8 => {
                let (total, version) = (r.u64()?, r.u64()?);
                let (removed, inserted, updated) = (r.ranges()?, r.ranges()?, r.ranges()?);
                let rows = r.rows()?;
                r.0.is_empty().then_some(Response::Update {
                    total,
                    version,
                    removed,
                    inserted,
                    updated,
                    rows,
                })
            }
            2 => {
                let status = Response::Status { entries: r.u64()?, batches: r.u64()? };
                r.0.is_empty().then_some(status)
            }
            3 => Some(Response::Error(String::from_utf8_lossy(r.0).into_owned())),
            4 if r.0.is_empty() => Some(Response::Done),
            6 => {
                let phase = r.u8()?;
                let progress = Response::Progress { done: r.u64()?, total: r.u64()?, phase };
                r.0.is_empty().then_some(progress)
            }
            7 => {
                let count = r.u32()? as usize;
                // Each entry is at least 25 bytes, which bounds the allocation by the frame size.
                let mut entries = Vec::with_capacity(count.min(r.0.len() / 25));
                for _ in 0..count {
                    let (id, time, action) = (r.u64()?, r.u64()? as i64, r.u8()?);
                    let len = r.u32()? as usize;
                    let path = r.bytes(len)?.to_vec();
                    let len = r.u32()? as usize;
                    entries.push(JournalEntry { id, time, action, path, old: r.bytes(len)?.to_vec() });
                }
                r.0.is_empty().then_some(Response::Journal(entries))
            }
            9 => {
                let (total, count) = (r.u32()?, r.u32()? as usize);
                // Each entry is at least 17 bytes, which bounds the allocation by the frame size.
                let mut entries = Vec::with_capacity(count.min(r.0.len() / 17));
                for _ in 0..count {
                    let (count, date, found) = (r.u32()?, r.u64()? as i64, r.u8()? != 0);
                    let len = r.u32()? as usize;
                    entries.push(RunEntry { path: r.bytes(len)?.to_vec(), count, date, found });
                }
                r.0.is_empty().then_some(Response::Runs { total, entries })
            }
            5 => {
                let count = r.u32()? as usize;
                let mut list = Vec::with_capacity(count.min(r.0.len()));
                for _ in 0..count {
                    let n = r.u8()? as usize;
                    list.push(r.bytes(n)?.to_vec());
                }
                r.0.is_empty().then_some(Response::Hashes(list))
            }
            _ => None,
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn messages_round_trip() {
        let requests = [
            Request::Search {
                query: "caf\u{e9} *.txt".into(),
                flags: MATCH_CASE | FRESH | REGEX | KEEP_SELECTION,
                sort: 2,
                utc_offset: -3600 * 5,
                offset: 7,
                limit: 100,
                match_options: OPT_DIACRITICS | OPT_IGNORE_WHITESPACE,
            },
            Request::FlushState,
            Request::SetRunRetention { days: 30 },
            Request::Status,
            Request::Progress { name: 0 },
            Request::Progress { name: 7 },
            Request::Cancel { name: 0 },
            Request::Cancel { name: u64::MAX },
            Request::ImportRuns {
                items: vec![(b"/a/b".to_vec(), 3, 134_391_413_068_081_400), (Vec::new(), 0, 0)],
            },
            Request::SetRunCount { path: b"/a/b".to_vec(), count: 7 },
            Request::Runs { offset: 5000, limit: 100 },
            Request::Rescan,
            Request::RescanMount { mount_point: b"/home".to_vec() },
            Request::Selection { ranges: vec![(3, 7), (100, 100)] },
            Request::Selection { ranges: Vec::new() },
            Request::Hashes { algo: 3, offset: 40, limit: 256 },
            Request::Ran { ranges: vec![(0, 0), (5, 9)] },
            Request::FileList { step: 1, data: b"Filename,Size\r\n".to_vec() },
            Request::FileList { step: 3, data: Vec::new() },
            Request::Limits { budget_mb: 2048, seconds: 15, file_mb: 0, pattern_mb: u32::MAX },
            Request::SortOptions { mix: true, then: vec![(2, true), (3, false)] },
            Request::SortOptions { mix: false, then: vec![] },
            Request::Journal {
                action: JOURNAL_DELETED,
                query: "caf\u{e9}".into(),
                before: 77,
                after: 0,
                limit: 500,
            },
            Request::Journal { action: 0, query: "x".into(), before: 0, after: 78, limit: 1 },
            Request::Update,
            Request::PropertyValues { name: "System.Author".into(), offset: 256, limit: 256 },
            Request::SortProperty { name: "System.Title".into() },
            Request::Hint { query: "fuzzy:x".into() },
            Request::SortProperty { name: String::new() },
            Request::Dates { day_first: true, week_start: 6 },
        ];
        // Seeds of the fuzz target `protocol` (fuzz/make-corpus.sh); the first byte says that no length is in front.
        let seeds = std::env::var_os("EVERYWHERE_PROTOCOL_SEEDS").map(std::path::PathBuf::from);
        let seed = |name: String, body: Vec<u8>| {
            if let Some(dir) = &seeds {
                std::fs::write(dir.join(name), [vec![1], body].concat()).unwrap();
            }
        };
        for (i, r) in requests.into_iter().enumerate() {
            seed(format!("request{i}"), r.encode());
            assert_eq!(Request::decode(&r.encode()), Some(r));
        }
        let rows = vec![
            Row {
                path: b"/home/a b".to_vec(),
                size: u64::MAX,
                mtime: -5,
                created: 7,
                accessed: -8,
                changed: 9,
                recent: 11,
                attrs: 0x20,
                props: Some(crate::props::Props {
                    title: Some("T".into()),
                    year: 1999,
                    ..Default::default()
                }),
                flags: 1,
            },
            Row {
                path: vec![0xFF, 0xFE],
                size: 0,
                mtime: 0,
                created: 0,
                accessed: 0,
                changed: 0,
                recent: 0,
                attrs: 0,
                props: None,
                flags: 0,
            },
        ];
        let responses = [
            Response::Update {
                total: 40,
                version: 12,
                removed: vec![(3, 3), (9, 11)],
                inserted: vec![(0, 1)],
                updated: vec![(7, 7)],
                rows: rows.clone(),
            },
            Response::Update {
                total: 0,
                version: 0,
                removed: Vec::new(),
                inserted: Vec::new(),
                updated: Vec::new(),
                rows: Vec::new(),
            },
            Response::Results { total: 123_456, version: 9, selection: vec![(0, 0), (5, 9)], rows },
            Response::Results { total: 0, version: 0, selection: Vec::new(), rows: Vec::new() },
            Response::Status { entries: 9, batches: 2 },
            Response::Done,
            Response::Progress { done: 5, total: 900, phase: PHASE_SORTING },
            Response::Hashes(vec![vec![1, 2, 3, 4], Vec::new(), vec![9; 32]]),
            Response::Journal(vec![
                JournalEntry {
                    id: 3,
                    time: 134_000_000_000_000_000,
                    action: JOURNAL_CREATED,
                    path: b"/a/b".to_vec(),
                    old: Vec::new(),
                },
                JournalEntry { id: 2, time: 0, action: JOURNAL_DELETED, path: Vec::new(), old: Vec::new() },
                JournalEntry {
                    id: 1,
                    time: 5,
                    action: JOURNAL_MOVED,
                    path: b"/c/b".to_vec(),
                    old: b"/a/b".to_vec(),
                },
            ]),
            Response::Journal(Vec::new()),
            Response::Runs {
                total: 9,
                entries: vec![
                    RunEntry { path: b"/a".to_vec(), count: 3, date: 134_391_413_068_081_400, found: true },
                    RunEntry { path: Vec::new(), count: 0, date: 0, found: false },
                ],
            },
            Response::Error("nope".into()),
        ];
        for (i, r) in responses.into_iter().enumerate() {
            seed(format!("response{i}"), r.encode());
            assert_eq!(Response::decode(&r.encode()), Some(r));
        }
    }

    #[test]
    fn damaged_messages_are_rejected() {
        let row = Row {
            path: b"/x".to_vec(),
            size: 1,
            mtime: 1,
            created: 0,
            accessed: 0,
            changed: 0,
            recent: 0,
            attrs: 0,
            props: None,
            flags: 0,
        };
        let good =
            Response::Results { total: 1, version: 1, selection: vec![(0, 0)], rows: vec![row] }.encode();
        for cut in 0..good.len() {
            assert_eq!(Response::decode(&good[..cut]), None, "cut at {cut}");
        }
        let mut extra = good.clone();
        extra.push(0);
        assert_eq!(Response::decode(&extra), None);
        // Counts far beyond the data must not allocate for it.
        let mut huge_rows = vec![1u8];
        huge_rows.extend_from_slice(&[0; 16]);
        huge_rows.extend_from_slice(&0u32.to_le_bytes());
        huge_rows.extend_from_slice(&u32::MAX.to_le_bytes());
        assert_eq!(Response::decode(&huge_rows), None);
        let mut huge_selection = vec![1u8];
        huge_selection.extend_from_slice(&[0; 16]);
        huge_selection.extend_from_slice(&u32::MAX.to_le_bytes());
        assert_eq!(Response::decode(&huge_selection), None);
        let mut huge_ranges = vec![3u8];
        huge_ranges.extend_from_slice(&u32::MAX.to_le_bytes());
        assert_eq!(Request::decode(&huge_ranges), None);
        assert_eq!(Request::decode(&[]), None);
        assert_eq!(Request::decode(&[99]), None);
        assert_eq!(Request::decode(&[8, 0]), None);
        // A search whose query is not UTF-8.
        let mut bad_query = vec![1u8, 0, 0, 0];
        bad_query.extend_from_slice(&[0; 12]);
        bad_query.push(0xFF);
        assert_eq!(Request::decode(&bad_query), None);
        let search = Request::Search {
            query: "x".into(),
            flags: 0,
            sort: 0,
            utc_offset: 0,
            offset: 0,
            limit: 1,
            match_options: 0,
        }
        .encode();
        for cut in 0..search.len() - 1 {
            assert_eq!(Request::decode(&search[..cut]), None, "cut at {cut}");
        }
        let selection = Request::Selection { ranges: vec![(1, 2)] }.encode();
        for cut in 0..selection.len() {
            assert_eq!(Request::decode(&selection[..cut]), None, "cut at {cut}");
        }
    }

    #[test]
    fn frames() {
        let mut wire = Vec::new();
        write_frame(&mut wire, b"hello").unwrap();
        write_frame(&mut wire, b"").unwrap();
        let mut r = &wire[..];
        assert_eq!(read_frame(&mut r, 10).unwrap().unwrap(), b"hello");
        assert_eq!(read_frame(&mut r, 10).unwrap().unwrap(), b"");
        assert!(read_frame(&mut r, 10).unwrap().is_none());
        assert!(read_frame(&mut &wire[..], 4).is_err()); // over the limit
        assert!(read_frame(&mut &wire[..6], 10).is_err()); // cut off mid-frame
    }
}
