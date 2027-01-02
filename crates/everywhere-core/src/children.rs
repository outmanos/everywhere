//! Finds an entry by its folder and name without looking through the index. Only an index that changes often keeps one
//! (`Index::keep_children`): every batch of live changes looks its paths up a few times, and a pass over a million
//! entries for each is what the service would otherwise spend its time on.

use std::hash::{BuildHasher, RandomState};

use crate::{Index, NO_PARENT};

/// How many slots a table for `entries` has: some are free, so that one is soon found, and there is room for more.
fn slots_for(entries: usize) -> usize {
    entries + entries / 3 + 1024
}

/// An open hash table of entry numbers: 4 bytes a slot, at most seven eighths full. Removed entries stay in it until it
/// is made again; who looks something up skips them.
#[derive(Debug, Clone)]
pub(crate) struct Children {
    /// Entry number plus one; 0 is a free slot.
    slots: Vec<u32>,
    used: usize,
    /// The entries without a folder.
    pub(crate) roots: Vec<u32>,
    /// Seeded at random: the names are whatever the accounts of the machine choose.
    hasher: RandomState,
}

impl Children {
    pub(crate) fn of(index: &Index) -> Self {
        let mut table = Self {
            slots: vec![0; slots_for(index.len())],
            used: 0,
            roots: Vec::new(),
            hasher: RandomState::new(),
        };
        for id in 0..index.len() as u32 {
            if !index.is_deleted(id) {
                table.add(index, id);
            }
        }
        table
    }

    fn start(&self, parent: u32, name: &[u8]) -> usize {
        ((u128::from(self.hasher.hash_one((parent, name))) * self.slots.len() as u128) >> 64) as usize
    }

    fn add(&mut self, index: &Index, id: u32) {
        let parent = index.parent[id as usize];
        if parent == NO_PARENT {
            self.roots.push(id);
            return;
        }
        let mut at = self.start(parent, index.name(id));
        while self.slots[at] != 0 {
            at = (at + 1) % self.slots.len();
        }
        self.slots[at] = id + 1;
        self.used += 1;
    }

    /// Whether entry `index.len() - 1`, just added, fits; if not the table has to be made again.
    pub(crate) fn added(&mut self, index: &Index) -> bool {
        if (self.used + 1) * 8 > self.slots.len() * 7 {
            return false;
        }
        self.add(index, index.len() as u32 - 1);
        true
    }

    /// The entries of folder `parent` with this name that are not removed. There is one at most on a disk; a list made
    /// by hand may repeat a name.
    pub(crate) fn named<'a>(
        &'a self,
        index: &'a Index,
        parent: u32,
        name: &'a [u8],
    ) -> impl Iterator<Item = u32> + 'a {
        let start = self.start(parent, name);
        (0..self.slots.len())
            .map(move |step| self.slots[(start + step) % self.slots.len()])
            .take_while(|&slot| slot != 0)
            .map(|slot| slot - 1)
            .filter(move |&id| {
                index.parent[id as usize] == parent && !index.is_deleted(id) && index.name(id) == name
            })
    }

    /// The first entry at `parts` below `folder`.
    pub(crate) fn below(&self, index: &Index, folder: u32, parts: &[&[u8]]) -> Option<u32> {
        let Some((&name, rest)) = parts.split_first() else { return Some(folder) };
        self.named(index, folder, name).filter_map(|id| self.below(index, id, rest)).min()
    }

    pub(crate) fn heap_bytes(&self) -> usize {
        (self.slots.capacity() + self.roots.capacity()) * 4
    }
}
