use super::*;

use everywhere_core::{IndexBuilder, NO_PARENT, Perm, Stamps};

mod contents;
mod indexing;
mod searches;
mod state;

/// A search for this panics.
pub(super) const FATAL: &str = "panic-for-a-test";

/// A service state over a small index, with its files in a folder of its own.
/// Not a test: a service for one folder, without root and without following changes, which `tools/window-random.sh`
/// runs in a container. `EVERYWHERE_SERVE` is the folder and the socket, with a `:` between them. Instead of a folder it can
/// be a saved index (`tools/bench/large-index.py`), in which a file changes twice a second.
#[test]
#[ignore = "runs until it is stopped; see tools/window-random.sh"]
fn serve_a_folder() {
    let what = std::env::var("EVERYWHERE_SERVE").expect("EVERYWHERE_SERVE");
    let (folder, socket) = what.split_once(':').unwrap();
    let folder = Path::new(folder);
    let saved = folder.is_file();
    let index = if saved {
        let began = Instant::now();
        let mut index = Index::load(folder).unwrap();
        index.keep_children();
        println!("loaded in {} ms", began.elapsed().as_millis());
        index
    } else {
        everywhere_core::walk(folder, &everywhere_core::WalkOptions::default()).unwrap().0
    };
    let first = saved.then(|| index.path_bytes(1));
    let state = Arc::new(state_for_test(index, "serve").0);
    if let Some(first) = first {
        let state = Arc::clone(&state);
        std::thread::spawn(move || {
            let mut i = 0u64;
            loop {
                i += 1;
                std::thread::sleep(Duration::from_millis(500));
                let path = [&first[..], format!("/changed{}.rs", i % 5).as_bytes()].concat();
                let change = if i % 6 == 5 {
                    Change::Remove { path }
                } else {
                    let (size, mtime) = (i * 1000, 133_900_000_000_000_000 + i as i64);
                    Change::Upsert {
                        path,
                        size,
                        mtime,
                        flags: 0,
                        perm: Perm::OPEN,
                        stamps: Default::default(),
                    }
                };
                let began = Instant::now();
                state.apply_moves(&[change], &[]);
                println!("changed in {} us", began.elapsed().as_micros());
            }
        });
    }
    for stream in UnixListener::bind(socket).unwrap().incoming().flatten() {
        let state = Arc::clone(&state);
        std::thread::spawn(move || serve(&state, stream));
    }
}

fn state_for_test(index: Index, name: &str) -> (State, PathBuf) {
    let dir = std::env::temp_dir().join(format!("everywhered-{name}-{}", std::process::id()));
    std::fs::create_dir_all(&dir).unwrap();
    let name_order = RwLock::new(NameOrderState { order: index.name_order(), pending: Vec::new() });
    let state = State {
        live: RwLock::new(Live { index: Arc::new(index), recording: Vec::new(), props_queue: Vec::new() }),
        rebuilding: Mutex::new(()),
        recorders: AtomicU64::new(0),
        linked_later: Mutex::default(),
        lent: Mutex::new(Vec::new()),
        selections: Mutex::default(),
        watcher: Mutex::new(None),
        batches: AtomicU64::new(first_version()),
        epoch: AtomicU64::new(0),
        saved: AtomicU64::new(u64::MAX),
        visibility: Mutex::new(HashMap::new()),
        index_file: dir.join(Saved::INDEX),
        props: RwLock::new(Arc::new(PropStore::new())),
        sidecars: Mutex::new(Sidecars::default()),
        props_epoch: AtomicU64::new(u64::MAX),
        props_looked: AtomicU64::new(u64::MAX),
        marks_look: Mutex::new(None),
        props_dirty: AtomicBool::new(false),
        props_asked: AtomicU64::new(0),
        props_moved: Mutex::default(),
        props_file: dir.join(Saved::PROPS),
        hashes_file: dir.join(Saved::HASHES),
        limit_config: LimitConfig::BUILT_IN,
        excludes: Excludes::default(),
        prop_rules: PropRules::default(),
        shown_props: Mutex::new(HashMap::new()),
        fields: FieldSettings::default(),
        filesystem_policies: Policies::default(),
        runs: Mutex::new(RunStore::default()),
        runs_file: dir.join(Saved::RUNS),
        runs_view: Mutex::new(HashMap::new()),
        content: Mutex::new(ContentCache::default()),
        totals: Mutex::new(HashMap::new()),
        searches: Mutex::new(Vec::new()),
        accounts: Arc::default(),
        props_full: Mutex::default(),
        rescan: Mutex::new(None),
        rescan_all: AtomicBool::new(false),
        changes_lost: AtomicBool::new(false),
        lost_on: Mutex::default(),
        drives_read: Default::default(),
        rescan_mounts: Mutex::new(Vec::new()),
        look_at_lists: Mutex::new(None),
        network: Mutex::new(Vec::new()),
        network_owners: HashMap::new(),
        network_asked: Mutex::new(HashSet::new()),
        indexed_mounts: Mutex::new(Vec::new()),
        mount_numbers: Mutex::default(),
        later_mounts: Mutex::default(),
        list_props: false,
        journal: Mutex::new(Journal::default()),
        journal_file: dir.join(Saved::JOURNAL),
        changes: Mutex::new(ChangeLog::default()),
        sort_orders: Mutex::new(MetadataOrders::default()),
        name_order,
        save_lock: Mutex::new(()),
        stopping: AtomicBool::new(false),
        service_uid: 0,
    };
    (state, dir)
}

fn search(state: &State, caller: &Caller, held: &mut Option<Held>, query: &str, sort: u8) -> Response {
    let mut limits = Limits::DEFAULT;
    state.answer(
        Request::Search {
            query: query.into(),
            flags: FRESH,
            sort,
            utc_offset: 0,
            offset: 0,
            limit: 100,
            match_options: 0,
        },
        caller,
        held,
        &mut limits,
    )
}

fn paths(r: Response) -> Vec<String> {
    match r {
        Response::Results { rows, .. } => {
            rows.iter().map(|r| String::from_utf8_lossy(&r.path).into_owned()).collect()
        }
        other => panic!("not results: {other:?}"),
    }
}

/// An index of the files in `dir` and the folders above it, built from the real thing.
fn index_of(dir: &Path) -> Index {
    let mut b = IndexBuilder::new();
    let mut parent = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    for part in dir.components().skip(1) {
        parent = b.push(part.as_os_str().as_bytes(), parent, 0, 0, FLAG_DIR).unwrap();
    }
    let mut names: Vec<_> = std::fs::read_dir(dir).unwrap().map(|e| e.unwrap()).collect();
    names.sort_by_key(|e| e.file_name());
    for e in names {
        let meta = e.metadata().unwrap();
        b.push(e.file_name().as_bytes(), parent, meta.len(), 0, 0).unwrap();
    }
    b.build()
}

/// A small MP3 that carries an ID3v2 tag, without needing a tool to make one.
fn tagged_mp3(title: &str, composer: &str) -> Vec<u8> {
    fn frame(id: &[u8; 4], text: &str) -> Vec<u8> {
        let mut body = vec![3u8]; // UTF-8
        body.extend_from_slice(text.as_bytes());
        let mut frame = id.to_vec();
        frame.extend_from_slice(&(body.len() as u32).to_be_bytes());
        frame.extend_from_slice(&[0, 0]);
        frame.extend_from_slice(&body);
        frame
    }
    let frames: Vec<u8> = [frame(b"TIT2", title), frame(b"TCOM", composer)].concat();
    let size = frames.len() as u32;
    let mut file = b"ID3\x03\x00\x00".to_vec();
    file.extend_from_slice(&[
        ((size >> 21) & 0x7f) as u8,
        ((size >> 14) & 0x7f) as u8,
        ((size >> 7) & 0x7f) as u8,
        (size & 0x7f) as u8,
    ]);
    file.extend_from_slice(&frames);
    // Two MPEG frames (MPEG-1 Layer III, 128 kbit/s, 44.1 kHz, stereo) so the reader believes
    // the first frame header; without a frame it drops the tags it already read.
    let mut frame = vec![0xFF, 0xFB, 0x90, 0x00];
    frame.resize(417, 0);
    file.extend_from_slice(&frame);
    file.extend_from_slice(&frame);
    file
}

fn made(path: &str) -> Change {
    Change::Upsert {
        path: path.as_bytes().to_vec(),
        size: 1,
        mtime: 0,
        flags: 0,
        perm: Perm::OPEN,
        stamps: Stamps::default(),
    }
}

fn find(query: &str, flags: u8) -> Request {
    Request::Search {
        query: query.into(),
        flags,
        sort: SortKey::Name.code(),
        utc_offset: 0,
        offset: 0,
        limit: 50,
        match_options: 0,
    }
}

/// Puts `n` entries of each kind in the state, marked as not saved.
fn fill(state: &State, n: u32) {
    let live = state.read();
    let mut props = state.props.write().unwrap();
    let props = Arc::make_mut(&mut props);
    let mut runs = lock(&state.runs);
    let mut content = lock(&state.content);
    let mut journal = lock(&state.journal);
    (*props, *runs, *content) = (PropStore::new(), RunStore::default(), ContentCache::default());
    *journal = Journal::default();
    let digests = digest_reader(&mut &b"abc"[..], &|| false).unwrap().unwrap();
    for i in 0..n {
        let path = format!("/some/folder/file-{i}.txt").into_bytes();
        props.insert(&live.index, i, Props { title: Some("t".into()), ..Props::default() });
        journal.add(JOURNAL_CREATED, &path);
        content.digests.insert(path.clone(), (5, 5, digests));
        runs.users.entry(1000).or_default().insert(path, (3, now_filetime()));
    }
    (runs.dirty, content.dirty, journal.dirty) = (true, true, true);
    state.props_dirty.store(true, Ordering::Release);
}

/// How many entries came back of the index, properties, journal, run history and hashes.
fn counts(saved: &Saved) -> [usize; 5] {
    [
        saved.index.as_ref().map_or(0, Index::len),
        saved.props.len(),
        saved.journal.entries.len(),
        saved.runs.users.values().map(HashMap::len).sum(),
        saved.hashes.digests.len(),
    ]
}

const SAVED: [&str; 5] = [Saved::INDEX, Saved::PROPS, Saved::JOURNAL, Saved::RUNS, Saved::HASHES];

/// An index of `n` files in one folder.
fn many_files(n: u32) -> Index {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    for i in 1..n {
        b.push(format!("file-{i}.txt").as_bytes(), root, 1, 0, 0).unwrap();
    }
    b.build()
}

/// A client for the ETP server: sends lines, reads each reply (a multi-line one ends at `NNN text`).
struct EtpClient {
    reader: std::io::BufReader<std::net::TcpStream>,
    writer: std::net::TcpStream,
}

impl EtpClient {
    fn connect(port: u16) -> Self {
        let s = std::net::TcpStream::connect(("127.0.0.1", port)).unwrap();
        s.set_read_timeout(Some(Duration::from_secs(10))).unwrap();
        Self { reader: std::io::BufReader::new(s.try_clone().unwrap()), writer: s }
    }

    fn read_reply(&mut self) -> String {
        use std::io::BufRead;
        let mut all = String::new();
        loop {
            let mut line = String::new();
            if self.reader.read_line(&mut line).unwrap() == 0 {
                return all;
            }
            all.push_str(&line);
            // The last line of a reply has a space after the code (`200 End.`), earlier ones a dash.
            if line.len() >= 4 && line.as_bytes()[3] == b' ' && line[..3].bytes().all(|b| b.is_ascii_digit())
            {
                return all;
            }
        }
    }

    fn say(&mut self, line: &str) -> String {
        use std::io::Write;
        self.writer.write_all(format!("{line}\r\n").as_bytes()).unwrap();
        self.read_reply()
    }
}

/// A WAV header with this sample rate and number of channels, and `extra` bytes after it.
fn wav(rate: u32, channels: u16, extra: usize) -> Vec<u8> {
    let mut wav = Vec::new();
    wav.extend_from_slice(b"RIFF\x24\0\0\0WAVEfmt \x10\0\0\0\x01\0");
    wav.extend_from_slice(&channels.to_le_bytes());
    wav.extend_from_slice(&rate.to_le_bytes());
    wav.extend_from_slice(&(rate * u32::from(channels)).to_le_bytes());
    wav.extend_from_slice(&channels.to_le_bytes());
    wav.extend_from_slice(b"\x08\0data\0\0\0\0");
    wav.resize(wav.len() + extra, 0);
    wav
}
