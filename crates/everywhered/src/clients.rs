//! What one client of the HTTP page and of the ETP server may hold: a share of the connections, each only as long as it
//! says or takes something. Both listen to a network, and nobody has logged in yet when a connection is made.

use std::cell::Cell;
use std::collections::HashMap;
use std::io::{self, Read, Write};
use std::net::{IpAddr, Ipv6Addr, TcpListener, TcpStream};
use std::sync::{Arc, Mutex, PoisonError};
use std::time::{Duration, Instant};

/// Connections at once to one of the servers, and those one address may have of them.
const MAX_CONNECTIONS: usize = 32;
const MAX_OF_ONE: usize = 12;

/// An answer may take this long, and a second more for each `SLOWEST` bytes of it.
const ANSWER_TIME: Duration = Duration::from_secs(30);
const SLOWEST: u64 = 16 << 10;

/// The connections of each address.
#[derive(Default)]
struct Clients(Mutex<HashMap<IpAddr, usize>>);

/// One connection's place, given back when it is dropped, also by a thread that panics.
struct Place(Arc<Clients>, IpAddr);

impl Clients {
    fn enter(self: &Arc<Self>, address: IpAddr) -> Option<Place> {
        // A home network has a whole /64 of IPv6 addresses.
        let who = match address.to_canonical() {
            IpAddr::V6(a) => IpAddr::V6(Ipv6Addr::from(u128::from(a) >> 64 << 64)),
            v4 => v4,
        };
        let mut of = self.0.lock().unwrap_or_else(PoisonError::into_inner);
        if of.values().sum::<usize>() >= MAX_CONNECTIONS || of.get(&who).is_some_and(|&n| n >= MAX_OF_ONE) {
            return None;
        }
        *of.entry(who).or_default() += 1;
        Some(Place(self.clone(), who))
    }
}

impl Drop for Place {
    fn drop(&mut self) {
        let mut of = self.0.0.lock().unwrap_or_else(PoisonError::into_inner);
        if let Some(n) = of.get_mut(&self.1) {
            *n -= 1;
            if *n == 0 {
                of.remove(&self.1);
            }
        }
    }
}

/// Gives each connection to `listener` a thread that does `work`, until the process ends. One too many is told `busy`.
pub(crate) fn serve(
    name: &str,
    listener: TcpListener,
    busy: &'static [u8],
    work: impl Fn(TcpStream) + Send + Sync + 'static,
) {
    let (clients, work) = (Arc::new(Clients::default()), Arc::new(work));
    let _ = std::thread::Builder::new().name(name.into()).spawn(move || {
        loop {
            let Ok((mut stream, from)) = listener.accept() else {
                // Out of files, say: it may pass, and asking again at once would take a processor.
                std::thread::sleep(Duration::from_millis(100));
                continue;
            };
            let Some(place) = clients.enter(from.ip()) else {
                let _ = stream.set_nonblocking(true).and_then(|()| stream.write_all(busy));
                continue;
            };
            let work = work.clone();
            // Without a thread for it the connection is closed.
            let _ = std::thread::Builder::new().spawn(move || {
                let _place = place;
                let _ = everywhere_core::contained(|| work(stream));
            });
        }
    });
}

/// A connection with a time by which what is awaited must have come in whole, however slowly it comes, and by which an
/// answer must have been taken.
pub(crate) struct Timed {
    pub(crate) stream: TcpStream,
    read_until: Cell<Instant>,
    write_until: Cell<Option<Instant>>,
}

impl Timed {
    /// The first request must be there within `time`.
    pub(crate) fn new(stream: TcpStream, time: Duration) -> Self {
        Timed { stream, read_until: Cell::new(Instant::now() + time), write_until: Cell::new(None) }
    }

    /// The next request must be there within `time` from now.
    pub(crate) fn expect(&self, time: Duration) {
        self.read_until.set(Instant::now() + time);
        self.write_until.set(None);
    }
}

fn left(until: Instant) -> io::Result<Option<Duration>> {
    let left = until.saturating_duration_since(Instant::now());
    if left.is_zero() {
        Err(io::ErrorKind::TimedOut.into())
    } else {
        Ok(Some(left.max(Duration::from_millis(1))))
    }
}

impl Read for &Timed {
    fn read(&mut self, buf: &mut [u8]) -> io::Result<usize> {
        self.stream.set_read_timeout(left(self.read_until.get())?)?;
        (&self.stream).read(buf)
    }
}

impl Write for &Timed {
    fn write(&mut self, buf: &[u8]) -> io::Result<usize> {
        let until = self.write_until.get().unwrap_or_else(|| Instant::now() + ANSWER_TIME);
        self.stream.set_write_timeout(left(until)?)?;
        // In pieces, for what was taken to count while a long answer goes out.
        let n = (&self.stream).write(&buf[..buf.len().min(SLOWEST as usize)])?;
        self.write_until.set(Some(until + Duration::from_secs(1) * n as u32 / SLOWEST as u32));
        Ok(n)
    }

    fn flush(&mut self) -> io::Result<()> {
        (&self.stream).flush()
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::net::Ipv4Addr;

    #[test]
    fn one_address_gets_its_share_and_no_more() {
        let clients = Arc::new(Clients::default());
        let one = IpAddr::from([10, 0, 0, 1]);
        let mut held: Vec<_> = (0..MAX_OF_ONE).map(|_| clients.enter(one).unwrap()).collect();
        assert!(clients.enter(one).is_none());
        assert!(
            clients.enter(IpAddr::V6(Ipv4Addr::new(10, 0, 0, 1).to_ipv6_mapped())).is_none(),
            "the same one"
        );
        assert!(clients.enter(IpAddr::from([10, 0, 0, 2])).is_some());
        held.pop();
        assert!(clients.enter(one).is_some(), "a place that was given back");
        // All of a /64 are one.
        for n in 0..MAX_OF_ONE as u16 {
            held.push(clients.enter(IpAddr::from([0x2001, 0xdb8, 0, 0, n, n, n, n])).unwrap());
        }
        assert!(clients.enter(IpAddr::from([0x2001, 0xdb8, 0, 0, 99, 9, 9, 9])).is_none());
        held.extend(
            (held.len()..MAX_CONNECTIONS).map(|n| clients.enter(IpAddr::from([10, 1, 1, n as u8])).unwrap()),
        );
        assert!(clients.enter(IpAddr::from([10, 2, 2, 2])).is_none(), "all are taken");
        drop(held);
        assert!(clients.0.lock().unwrap().is_empty());
    }

    /// A request that comes a byte at a time ends at its time, though each byte came soon after the one before.
    #[test]
    fn a_request_a_byte_at_a_time_is_not_waited_for() {
        let listener = TcpListener::bind("127.0.0.1:0").unwrap();
        let mut slow = TcpStream::connect(listener.local_addr().unwrap()).unwrap();
        let timed = Timed::new(listener.accept().unwrap().0, Duration::from_millis(400));
        let writer = std::thread::spawn(move || {
            while slow.write_all(b"x").is_ok() {
                std::thread::sleep(Duration::from_millis(50));
            }
        });
        let began = Instant::now();
        let error = (&timed).read_to_end(&mut Vec::new()).unwrap_err();
        assert!(matches!(error.kind(), io::ErrorKind::TimedOut | io::ErrorKind::WouldBlock), "{error}");
        assert!(began.elapsed() < Duration::from_secs(5));
        drop(timed);
        writer.join().unwrap();
    }
}
