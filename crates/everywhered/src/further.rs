//! Which requests for hashes and numbers of files are worth making again.

use std::collections::HashMap;

/// Requests that ran out of time, with how many files were left and how far the one it stopped in was read.
#[derive(Default)]
pub(crate) struct Further(HashMap<(u8, u32, u32), (usize, u64)>);

impl Further {
    /// Whether a request that ran out of time is to be made again: while each leaves fewer files, or has read more of the one
    /// it stops in (one that changes all the time is read anew without end). `began` is for the first of them.
    pub(crate) fn gets_further(&mut self, request: (u8, u32, u32), left: (usize, u64), began: bool) -> bool {
        let further = match self.0.remove(&request) {
            Some((files, at)) => left.0 < files || (left.0 == files && left.1 > at),
            None => began,
        };
        if further {
            if self.0.len() >= 1000 {
                self.0.clear();
            }
            self.0.insert(request, left);
        }
        further
    }

    pub(crate) fn remove(&mut self, request: &(u8, u32, u32)) {
        self.0.remove(request);
    }
}
