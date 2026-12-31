//! Which entries each batch of live changes touched.

/// What live changes did to the entries, by the number of the index after each batch, so that `Request::Update` can tell
/// which rows of a held list to send again. Bounded: an update reaching past what is kept is refused.
#[derive(Default)]
pub(crate) struct ChangeLog {
    pub(crate) batches: std::collections::VecDeque<(u64, Changed)>,
    pub(crate) ids: usize,
    /// Batches up to this one are no longer kept.
    pub(crate) floor: u64,
}

/// The entries some batches changed; those they added are known by their numbers.
#[derive(Default, Clone)]
pub(crate) struct Changed {
    pub(crate) modified: Vec<u32>,
    pub(crate) removed: Vec<u32>,
}

impl ChangeLog {
    pub(crate) const MAX_BATCHES: usize = 4096;
    pub(crate) const MAX_IDS: usize = 1 << 20;

    pub(crate) fn add(&mut self, batch: u64, changed: Changed) {
        self.ids += changed.modified.len() + changed.removed.len();
        self.batches.push_back((batch, changed));
        while self.batches.len() > Self::MAX_BATCHES || self.ids > Self::MAX_IDS {
            let Some((gone, changed)) = self.batches.pop_front() else { break };
            self.ids -= changed.modified.len() + changed.removed.len();
            self.floor = gone;
        }
    }

    /// What changed after batch `since`, or `None` when that is no longer known.
    pub(crate) fn since(&self, since: u64) -> Option<Changed> {
        if since < self.floor {
            return None;
        }
        let mut all = Changed::default();
        for (_, changed) in self.batches.iter().rev().take_while(|(batch, _)| *batch > since) {
            all.modified.extend_from_slice(&changed.modified);
            all.removed.extend_from_slice(&changed.removed);
        }
        for ids in [&mut all.modified, &mut all.removed] {
            ids.sort_unstable();
            ids.dedup();
        }
        Some(all)
    }
}
