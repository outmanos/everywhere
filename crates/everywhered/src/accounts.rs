//! What one account may take of the service at once: connections, searches running side by side, and memory for the
//! results and file lists its connections keep. Without it one account could keep the others from searching (#184).

use std::collections::HashMap;
use std::sync::{Arc, Condvar, Mutex, MutexGuard};
use std::time::Duration;

/// Connections open at once. A window has one for each tab, and a script may start many `es` side by side.
pub(crate) const CONNECTIONS: usize = 128;
/// Searches running at once; more wait for their turn. Each has as many threads as there are processors, so with this many
/// of one account a search of another still gets its share of them.
pub(crate) const SEARCHES: usize = 4;
/// Memory for what the connections keep between requests: enough for the largest file list.
pub(crate) const BYTES: usize = 1 << 30;

/// Who is counted: an account's own programs, or those who search as that account over the network.
#[derive(Clone, Copy, PartialEq, Eq, Hash)]
pub(crate) enum Who {
    Local(u32),
    Remote(u32),
}

impl Who {
    /// Root can stop the service anyway.
    fn is_limited(self) -> bool {
        self != Who::Local(0)
    }
}

#[derive(Default)]
struct Used {
    connections: usize,
    searches: usize,
    bytes: usize,
}

#[derive(Default)]
pub(crate) struct Accounts {
    used: Mutex<HashMap<Who, Used>>,
    /// Told when a search has ended.
    ended: Condvar,
}

impl Accounts {
    fn used(&self) -> MutexGuard<'_, HashMap<Who, Used>> {
        self.used.lock().unwrap_or_else(|e| e.into_inner())
    }

    /// Changes what `who` is counted with, and forgets an account that uses nothing any more.
    fn change<T>(&self, who: Who, change: impl FnOnce(&mut Used) -> T) -> T {
        let mut all = self.used();
        let used = all.entry(who).or_default();
        let out = change(used);
        if (used.connections, used.searches, used.bytes) == (0, 0, 0) {
            all.remove(&who);
        }
        out
    }

    /// What all connections keep.
    pub(crate) fn bytes(&self) -> usize {
        self.used().values().map(|used| used.bytes).sum()
    }

    /// Counts a connection; `None` when the account has too many.
    pub(crate) fn connect(self: &Arc<Self>, who: Who) -> Option<Seat> {
        self.change(who, |used| {
            let room = used.connections < CONNECTIONS || !who.is_limited();
            used.connections += usize::from(room);
            room
        })
        .then(|| Seat { accounts: Arc::clone(self), who, bytes: 0 })
    }

    /// Waits until the account has fewer than its number of searches running and counts one more; `None` when `given_up`
    /// says so first.
    pub(crate) fn search(&self, who: Who, given_up: impl Fn() -> bool) -> Option<Turn<'_>> {
        let mut all = self.used();
        loop {
            if given_up() {
                return None;
            }
            let used = all.entry(who).or_default();
            if used.searches < SEARCHES || !who.is_limited() {
                used.searches += 1;
                return Some(Turn { accounts: self, who });
            }
            all =
                self.ended.wait_timeout(all, Duration::from_millis(50)).unwrap_or_else(|e| e.into_inner()).0;
        }
    }
}

/// An open connection.
pub(crate) struct Seat {
    accounts: Arc<Accounts>,
    who: Who,
    bytes: usize,
}

impl Seat {
    /// Says how much this connection keeps now; false when the account's connections together keep too much.
    pub(crate) fn keeps(&mut self, bytes: usize) -> bool {
        let before = std::mem::replace(&mut self.bytes, bytes);
        self.accounts.change(self.who, |used| {
            used.bytes = used.bytes - before + bytes;
            used.bytes <= BYTES || !self.who.is_limited()
        })
    }
}

impl Drop for Seat {
    fn drop(&mut self) {
        self.accounts.change(self.who, |used| {
            used.connections -= 1;
            used.bytes -= self.bytes;
        });
    }
}

/// A running search.
pub(crate) struct Turn<'a> {
    accounts: &'a Accounts,
    who: Who,
}

impl Drop for Turn<'_> {
    fn drop(&mut self) {
        self.accounts.change(self.who, |used| used.searches -= 1);
        self.accounts.ended.notify_all();
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn an_account_at_its_limits_leaves_the_others_theirs() {
        let accounts = Arc::new(Accounts::default());
        let (ann, bob) = (Who::Local(1000), Who::Local(1001));
        let mut seats: Vec<Seat> = (0..CONNECTIONS).map(|_| accounts.connect(ann).unwrap()).collect();
        assert!(accounts.connect(ann).is_none());
        assert!(accounts.connect(bob).is_some() && accounts.connect(Who::Remote(1000)).is_some());
        assert!(seats[0].keeps(BYTES) && !seats[1].keeps(1) && seats[1].keeps(0));
        let mut other = accounts.connect(bob).unwrap();
        assert!(other.keeps(BYTES));

        let turns: Vec<Turn> = (0..SEARCHES).map(|_| accounts.search(ann, || false).unwrap()).collect();
        assert!(accounts.search(ann, || true).is_none(), "it can be given up while it waits");
        assert!(accounts.search(bob, || false).is_some());
        std::thread::scope(|scope| {
            let waiting = scope.spawn(|| accounts.search(ann, || false).is_some());
            std::thread::sleep(Duration::from_millis(30));
            assert!(!waiting.is_finished());
            drop(turns);
            assert!(waiting.join().unwrap());
        });
        seats.pop();
        assert!(accounts.connect(ann).is_some());
        drop((seats, other));
        assert!(accounts.used().is_empty(), "nothing is remembered of an account that has left");
        // Root is not limited.
        let root: Vec<Option<Seat>> = (0..CONNECTIONS * 2).map(|_| accounts.connect(Who::Local(0))).collect();
        assert!(root.iter().all(Option::is_some));
    }
}
