//! The numbers only the file system has: a file's number, its links and its size on disk. A search for them asks about
//! every file, which takes seconds, so what was said is kept for the next search.

use std::sync::atomic::{AtomicU64, Ordering};
use std::time::Duration;

/// How long they stay after their last use.
pub const KEPT: Duration = Duration::from_secs(300);
/// The most entries they are kept for (96 MB).
pub const MOST: usize = 4 << 20;

/// How long after a change the size on disk may still move without another one: what was written gets its place on the
/// disk only when the system writes it back.
const WRITTEN_BACK: Duration = Duration::from_secs(if cfg!(test) { 0 } else { 120 });

/// Whether a file with this change date (a FILETIME) has its size on disk by now.
pub fn is_settled(changed: i64) -> bool {
    let changed =
        Duration::from_nanos(u64::try_from(changed - UNIX_EPOCH_FILETIME).unwrap_or(0).saturating_mul(100));
    std::time::UNIX_EPOCH.elapsed().is_ok_and(|now| now >= changed + WRITTEN_BACK)
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Fact {
    pub inode: u64,
    pub links: u64,
    /// In units of 512 bytes.
    pub blocks: u64,
}

/// By entry, 24 bytes each: the change date the file had when it was asked about, its number, and the rest. A fact counts
/// only while the index still has that change date, which the live watch keeps, so it is as new as the index's own sizes
/// and dates.
pub struct Facts(Vec<[AtomicU64; 3]>);

/// 1970-01-01 as a FILETIME.
const UNIX_EPOCH_FILETIME: i64 = 116_444_736_000_000_000;

const LINK_BITS: u32 = 20;

impl Facts {
    pub fn new(entries: usize) -> Self {
        Self((0..entries).map(|_| Default::default()).collect())
    }

    /// What is known of entry `id`, whose change date in the index is `changed`.
    pub fn get(&self, id: u32, changed: i64) -> Option<Fact> {
        let [when, inode, rest] = self.0.get(id as usize)?;
        if changed == 0 || when.load(Ordering::Acquire) != changed as u64 {
            return None;
        }
        let rest = rest.load(Ordering::Relaxed);
        Some(Fact {
            inode: inode.load(Ordering::Relaxed),
            links: rest & ((1 << LINK_BITS) - 1),
            blocks: rest >> LINK_BITS,
        })
    }

    pub fn put(&self, id: u32, changed: i64, folder: bool, fact: Fact) {
        // A file with other names is asked about each time: taking one of those away changes the count, and nothing tells
        // of that.
        let fits = fact.links >> LINK_BITS == 0 && fact.blocks >> (64 - LINK_BITS) == 0;
        if !fits || !folder && fact.links != 1 {
            return;
        }
        let Some([when, inode, rest]) = self.0.get(id as usize) else { return };
        inode.store(fact.inode, Ordering::Relaxed);
        rest.store(fact.blocks << LINK_BITS | fact.links, Ordering::Relaxed);
        when.store(changed as u64, Ordering::Release);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_fact_counts_while_the_change_date_is_the_same() {
        let facts = Facts::new(3);
        let fact = Fact { inode: u64::MAX, links: 1, blocks: 1 << 40 };
        assert_eq!(facts.get(1, 5), None);
        facts.put(1, 5, false, fact);
        assert_eq!(facts.get(1, 5), Some(fact));
        assert_eq!(facts.get(1, 6), None);
        assert_eq!((facts.get(0, 5), facts.get(0, 0)), (None, None));
        // One with several names, one that does not fit, and one that came after the table was made.
        facts.put(2, 5, false, Fact { links: 2, ..fact });
        assert_eq!(facts.get(2, 5), None);
        facts.put(2, 5, true, Fact { links: 2, ..fact });
        assert_eq!(facts.get(2, 5), Some(Fact { links: 2, ..fact }));
        facts.put(0, 5, true, Fact { links: 1 << 20, ..fact });
        assert_eq!(facts.get(0, 5), None);
        facts.put(3, 5, false, fact);
        assert_eq!(facts.get(3, 5), None);
    }
}
