//! Connections: who is at the other end, the requests one after the other, and the watch.

use super::*;

/// What one connection keeps besides its last results: its read limits, and the file list it is searching (if
/// any) or is being sent.
pub(super) struct Conn {
    pub(super) limits: Limits,
    /// The connection's own sort options while those of a search's text are in `limits`.
    pub(super) own_sort: Option<SortExtra>,
    pub(super) list: Option<Arc<filelist::FileList>>,
    pub(super) building: Option<(String, Vec<u8>)>,
    /// The client asked for progress frames (`Request::Progress`).
    pub(super) progress: bool,
    pub(super) ctl: Arc<Ctl>,
}

impl Conn {
    pub(super) fn new(limits: Limits) -> Self {
        Self {
            limits,
            own_sort: None,
            list: None,
            building: None,
            progress: false,
            ctl: Arc::new(Ctl::default()),
        }
    }

    /// The memory its file list takes.
    pub(super) fn bytes(&self) -> usize {
        self.list.as_ref().map_or(0, |list| {
            list.index.heap_bytes() + list.listed.len() + std::mem::size_of_val(&list.totals[..])
        }) + self.building.as_ref().map_or(0, |(_, text)| text.capacity())
    }
}

/// Answers the first request of a connection that is one too many with the reason, and closes it.
pub(super) fn refuse(stream: UnixStream) -> io::Result<()> {
    /// More than these at once are closed without a word.
    const AT_ONCE: usize = 16;
    static NOW: AtomicUsize = AtomicUsize::new(0);
    let result = if NOW.fetch_add(1, Ordering::AcqRel) < AT_ONCE {
        (|| {
            stream.set_read_timeout(Some(Duration::from_secs(2)))?;
            stream.set_write_timeout(Some(Duration::from_secs(2)))?;
            read_frame(&mut &stream, MAX_REQUEST)?;
            let why = format!("this account has {CONNECTIONS} connections to the service open already");
            write_frame(&mut &stream, &Response::Error(why).encode())
        })()
    } else {
        Ok(())
    };
    NOW.fetch_sub(1, Ordering::AcqRel);
    result
}

/// The answer to a request that failed on a bug.
const FAILED: &str =
    "the service failed on this request; its log says where (journalctl -u everywhere.service)";

/// What `work` answers, and whether the connection can go on: after a panic what it keeps may be half made.
pub(super) fn answered(work: impl FnOnce() -> Response) -> (Response, bool) {
    match contained(work) {
        Some(response) => (response, true),
        None => (Response::Error(FAILED.into()), false),
    }
}

pub(super) fn serve(state: &State, stream: UnixStream) -> io::Result<()> {
    // The kernel recorded these when the client connected; the client cannot forge them.
    let caller = peer_credentials(&stream)?;
    let who = Who::Local(caller.0);
    let Some(mut seat) = state.accounts.connect(who) else { return refuse(stream) };
    let mut reader = BufReader::new(stream.try_clone()?);
    let mut writer = BufWriter::new(stream);
    let mut held = None;
    let mut conn = Conn::new(state.limit_config.default);
    lock(&state.searches).push((caller.0, conn.ctl.clone()));
    let result = contained(|| -> io::Result<()> {
        while let Some(frame) = read_frame(&mut reader, MAX_REQUEST)? {
            let (mut response, sound) = match Request::decode(&frame) {
                Some(request) => {
                    if !matches!(request, Request::Progress { .. }) {
                        with_the_drives(state, &mut writer, conn.progress)?;
                    }
                    // While it runs, notice when the client goes away, and say how far a search is when the client
                    // asked for that.
                    let watched = match &request {
                        Request::Search { .. } => Some(conn.progress),
                        Request::Update | Request::Hashes { .. } => Some(false),
                        _ => None,
                    };
                    if let Some(progress) = watched {
                        let mut out = writer.get_ref().try_clone()?;
                        let ctl = conn.ctl.clone();
                        let finished = AtomicBool::new(false);
                        std::thread::scope(|scope| {
                            let _running = ctl.running();
                            let watcher = scope.spawn(|| watch(&mut out, &ctl, &finished, progress));
                            let given_up = || ctl.cancel.load(Ordering::Acquire);
                            // A panic must not get past here: the watcher waits for `finished`.
                            let response = answered(|| match state.accounts.search(who, given_up) {
                                Some(_turn) => on_own_threads(|| {
                                    state.answer_conn(request, &caller, &mut held, &mut conn)
                                }),
                                None => Response::Error(CANCELLED.into()),
                            });
                            finished.store(true, Ordering::Release);
                            watcher.thread().unpark();
                            let _ = watcher.join();
                            response
                        })
                    } else {
                        answered(|| state.answer_conn(request, &caller, &mut held, &mut conn))
                    }
                }
                None => (Response::Error("request not understood".into()), true),
            };
            if !seat.keeps(held.as_ref().map_or(0, Held::bytes) + conn.bytes()) {
                // The results are searched again when another page of them is asked for.
                held = None;
                if !seat.keeps(conn.bytes()) {
                    (conn.list, conn.building) = (None, None);
                    seat.keeps(0);
                    response = Response::Error(
                        "this account's connections keep too much in the service's memory: close a file list or a window"
                            .into(),
                    );
                }
            }
            // The rows take ten times what is sent of them, and a client may take its time to read it.
            let bytes = response.encode();
            drop(response);
            write_frame(&mut writer, &bytes)?;
            if !sound {
                break;
            }
        }
        Ok(())
    })
    .unwrap_or(Ok(()));
    lock(&state.searches).retain(|(_, c)| !Arc::ptr_eq(c, &conn.ctl));
    result
}

/// While the first start still reads drives: a connection that asked for progress is told so, and its answer knows what is
/// read already. Others wait for all of them, as they could not know that a file may be missing from the answer.
fn with_the_drives(state: &State, writer: &mut BufWriter<UnixStream>, told: bool) -> io::Result<()> {
    while let Some((done, total)) = state.drives_left() {
        if told {
            let frame = Response::Progress { done: done as u64, total: total as u64, phase: PHASE_READING };
            return write_frame(writer, &frame.encode());
        }
        if hung_up(writer.get_ref()) {
            return Err(io::ErrorKind::BrokenPipe.into());
        }
        std::thread::sleep(Duration::from_millis(50));
    }
    Ok(())
}

/// Starts a server once every drive is read: its clients cannot be told that something may be missing.
pub(super) fn once_read(
    state: &Arc<State>,
    serve: impl FnOnce(Arc<State>) + Send + 'static,
) -> io::Result<()> {
    let state = Arc::clone(state);
    std::thread::Builder::new().name("everywhere-wait".into()).spawn(move || {
        while state.drives_left().is_some() {
            std::thread::sleep(Duration::from_millis(100));
        }
        serve(state);
    })?;
    Ok(())
}

/// Stops the request when the client has closed its connection. With `progress`, sends `Response::Progress` frames, a
/// few times a second, once the search has run for a quarter of a second.
pub(super) fn watch(out: &mut UnixStream, ctl: &Ctl, finished: &AtomicBool, progress: bool) {
    let started = Instant::now();
    let mut sent_at = Instant::now();
    while !finished.load(Ordering::Acquire) {
        std::thread::park_timeout(Duration::from_millis(20));
        if finished.load(Ordering::Acquire) {
            return;
        }
        if hung_up(out) {
            ctl.cancel.store(true, Ordering::Release);
            return;
        }
        if !progress
            || started.elapsed() < Duration::from_millis(250)
            || sent_at.elapsed() < Duration::from_millis(100)
        {
            continue;
        }
        sent_at = Instant::now();
        let frame = Response::Progress {
            done: ctl.done.load(Ordering::Relaxed),
            total: ctl.total.load(Ordering::Relaxed),
            phase: ctl.phase.load(Ordering::Relaxed),
        };
        let _ = write_frame(out, &frame.encode());
    }
}

/// Looks up an account's user and group id in `/etc/passwd`.
pub(super) fn account(name: &str) -> io::Result<(u32, u32)> {
    let passwd = std::fs::read_to_string("/etc/passwd")?;
    let found = passwd.lines().find_map(|line| {
        let mut f = line.split(':');
        (f.next()? == name).then_some(())?;
        Some((f.nth(1)?.parse().ok()?, f.next()?.parse().ok()?))
    });
    found.ok_or_else(|| io::Error::other(format!("no such user: {name}")))
}

/// An account's user id and every group it is in: the identity the search page answers as.
pub(super) fn identity(name: &str) -> io::Result<Caller> {
    let (uid, gid) = account(name)?;
    let mut gids = vec![gid];
    for line in std::fs::read_to_string("/etc/group").unwrap_or_default().lines() {
        let mut f = line.split(':');
        let (Some(_), Some(_), Some(id), Some(members)) =
            (f.next(), f.next(), f.next().and_then(|i| i.parse::<u32>().ok()), f.next())
        else {
            continue;
        };
        if members.split(',').any(|m| m == name) && !gids.contains(&id) {
            gids.push(id);
        }
    }
    Ok((uid, gids))
}

/// Searches for the HTTP page and the ETP server: the service answering as one account, with a
/// connection's own state per session, as a client's socket has.
pub(super) fn answer_as(state: Arc<State>, caller: Caller) -> Arc<http::Sessions> {
    /// These clients cannot say that they have stopped waiting, so no search goes on for ever.
    const LONGEST: Duration = Duration::from_secs(120);
    Arc::new(move || {
        let (state, caller) = (Arc::clone(&state), caller.clone());
        let mut held: Option<Held> = None;
        let mut conn = Conn::new(state.limit_config.default);
        Box::new(move |request| {
            let ctl = Arc::clone(&conn.ctl);
            let _running = ctl.running();
            let finished = AtomicBool::new(false);
            let started = Instant::now();
            std::thread::scope(|scope| {
                let watcher = scope.spawn(|| {
                    while !finished.load(Ordering::Acquire) {
                        match LONGEST.checked_sub(started.elapsed()) {
                            Some(left) if !left.is_zero() => std::thread::park_timeout(left),
                            _ => return ctl.cancel.store(true, Ordering::Release),
                        }
                    }
                });
                let given_up = || ctl.cancel.load(Ordering::Acquire);
                let (response, sound) =
                    answered(|| match state.accounts.search(Who::Remote(caller.0), given_up) {
                        Some(_turn) => {
                            on_own_threads(|| state.answer_conn(request, &caller, &mut held, &mut conn))
                        }
                        None => Response::Error(CANCELLED.into()),
                    });
                if !sound {
                    held = None;
                }
                finished.store(true, Ordering::Release);
                watcher.thread().unpark();
                response
            })
        })
    })
}
