//! What moved between two orders of a search's hits, for `Request::Update`: a service that keeps a connection's list
//! answers a change of the index with the rows that went, came or changed, rather than the list again.

/// The positions of the old list that go, the positions of the new list that come, and the positions of the new list
/// whose entry stayed but changed. The entries that keep their order against each other stay (the longest such run); one
/// that moved against them goes and comes again.
#[derive(Debug, Default, PartialEq, Eq)]
pub struct ListDiff {
    pub removed: Vec<u32>,
    pub inserted: Vec<u32>,
    pub updated: Vec<u32>,
}

/// Compares two lists of entry numbers (each at most once in a list, all below `entries`); `changed` says whether an
/// entry in both has other details now.
pub fn list_diff(old: &[u32], new: &[u32], entries: usize, changed: &dyn Fn(u32) -> bool) -> ListDiff {
    const NONE: u32 = u32::MAX;
    let mut at_new = vec![NONE; entries];
    for (j, &id) in new.iter().enumerate() {
        if let Some(slot) = at_new.get_mut(id as usize) {
            *slot = j as u32;
        }
    }
    // The entries in both lists, as (old position, new position) in the old order.
    let kept: Vec<(u32, u32)> = old
        .iter()
        .enumerate()
        .filter_map(|(i, &id)| at_new.get(id as usize).filter(|&&j| j != NONE).map(|&j| (i as u32, j)))
        .collect();
    let stays = longest_increasing(&kept.iter().map(|&(_, j)| j).collect::<Vec<_>>());
    let mut goes = vec![true; old.len()];
    let mut filled = vec![false; new.len()];
    for (&(i, j), &stay) in kept.iter().zip(&stays) {
        if stay {
            goes[i as usize] = false;
            filled[j as usize] = true;
        }
    }
    let positions = |flags: &[bool], want: bool| -> Vec<u32> {
        flags.iter().enumerate().filter(|&(_, &f)| f == want).map(|(p, _)| p as u32).collect()
    };
    let updated =
        filled.iter().enumerate().filter(|&(j, &f)| f && changed(new[j])).map(|(j, _)| j as u32).collect();
    ListDiff { removed: positions(&goes, true), inserted: positions(&filled, false), updated }
}

/// Which items of `seq` (distinct numbers) form a longest increasing run, not necessarily adjacent.
fn longest_increasing(seq: &[u32]) -> Vec<bool> {
    // Most updates move nothing: the order is already increasing.
    if seq.windows(2).all(|pair| pair[0] < pair[1]) {
        return vec![true; seq.len()];
    }
    let mut tails: Vec<usize> = Vec::new();
    let mut before = vec![usize::MAX; seq.len()];
    for (k, &value) in seq.iter().enumerate() {
        let at = tails.partition_point(|&t| seq[t] < value);
        if at > 0 {
            before[k] = tails[at - 1];
        }
        if at == tails.len() {
            tails.push(k);
        } else {
            tails[at] = k;
        }
    }
    let mut keep = vec![false; seq.len()];
    let mut k = tails.last().copied().unwrap_or(usize::MAX);
    while k != usize::MAX {
        keep[k] = true;
        k = before[k];
    }
    keep
}

/// Takes the items at these ascending positions out of `list`, in place.
pub fn take_out(list: &mut Vec<u32>, positions: &[u32]) {
    let Some(&first) = positions.first() else { return };
    let mut to = first as usize;
    for (k, &at) in positions.iter().enumerate() {
        let from = at as usize + 1;
        let end = positions.get(k + 1).map_or(list.len(), |&next| next as usize);
        list.copy_within(from..end, to);
        to += end - from;
    }
    list.truncate(to);
}

/// Puts `added` into `list`, in place; both are in the order `before` gives. Returns where they are now.
pub fn put_in(list: &mut Vec<u32>, added: &[u32], before: impl Fn(u32, u32) -> bool) -> Vec<u32> {
    let mut end = list.len();
    list.resize(end + added.len(), 0);
    let mut at = Vec::with_capacity(added.len());
    // From the back: what comes after the last one moves by all of them, what comes before it by one less, and so on.
    for (k, &id) in added.iter().enumerate().rev() {
        let start = list[..end].partition_point(|&other| before(other, id));
        list.copy_within(start..end, start + k + 1);
        list[start + k] = id;
        at.push((start + k) as u32);
        end = start;
    }
    at.reverse();
    at
}

/// What `take_out` and `put_in` did together, when the entries `gone` went out at the positions `out` of the old list and
/// those of `come` came in at the positions `into` of the new one: an entry that is between the same others as before
/// stayed, and counts as changed.
pub fn moved(gone: &[u32], out: &[u32], come: &[u32], into: &[u32]) -> ListDiff {
    let was: std::collections::HashMap<u32, usize> =
        gone.iter().enumerate().map(|(k, &id)| (id, k)).collect();
    let mut stays = vec![false; gone.len()];
    let mut diff = ListDiff::default();
    // The first of `gone` an entry can still be without having passed one that stayed.
    let mut next = 0;
    for (k, (id, &at)) in come.iter().zip(into).enumerate() {
        // How many of the entries nobody touched are before it, then and now.
        match was.get(id) {
            Some(&j) if j >= next && out[j] as usize - j == at as usize - k => {
                (stays[j], next) = (true, j + 1);
                diff.updated.push(at);
            }
            _ => diff.inserted.push(at),
        }
    }
    diff.removed = out.iter().zip(&stays).filter(|&(_, &stayed)| !stayed).map(|(&at, _)| at).collect();
    diff
}

/// Ascending positions as inclusive ranges.
pub fn ranges_of(positions: &[u32]) -> Vec<(u32, u32)> {
    let mut out: Vec<(u32, u32)> = Vec::new();
    for &p in positions {
        match out.last_mut() {
            Some((_, last)) if *last + 1 == p => *last = p,
            _ => out.push((p, p)),
        }
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    /// Applies a `ListDiff` as a window does: the removed positions out of the old list, then the new list's entries in
    /// at the inserted positions.
    fn applied(old: &[u32], new: &[u32], diff: &ListDiff) -> Vec<u32> {
        let mut list: Vec<u32> = old
            .iter()
            .enumerate()
            .filter(|(i, _)| !diff.removed.contains(&(*i as u32)))
            .map(|(_, &id)| id)
            .collect();
        for &j in &diff.inserted {
            list.insert(j as usize, new[j as usize]);
        }
        list
    }

    #[test]
    fn items_are_taken_out_and_put_in_where_they_belong() {
        let mut seed = 5u64;
        let mut next = |below: usize| {
            seed = seed.wrapping_mul(6_364_136_223_846_793_005).wrapping_add(1_442_695_040_888_963_407);
            (seed >> 33) as usize % below
        };
        for _ in 0..500 {
            let len = next(20);
            let mut list: Vec<u32> = (0..len as u32).map(|n| n * 2).collect();
            let gone: Vec<u32> = (0..len as u32).filter(|_| next(3) == 0).collect();
            let added: Vec<u32> = (0..20).map(|n| n * 2 + 1).filter(|_| next(4) == 0).collect();
            let mut want: Vec<u32> = list.iter().copied().filter(|n| !gone.contains(&(n / 2))).collect();
            take_out(&mut list, &gone);
            assert_eq!(list, want);
            want.extend(&added);
            want.sort_unstable();
            let at = put_in(&mut list, &added, |a, b| a < b);
            assert_eq!(list, want);
            assert_eq!(at.iter().map(|&i| list[i as usize]).collect::<Vec<_>>(), added);
        }
    }

    #[test]
    fn a_list_diff_turns_the_old_list_into_the_new_one() {
        let none = |_: u32| false;
        let diff = list_diff(&[1, 2, 3, 4], &[1, 3, 4, 5], 6, &none);
        assert_eq!(diff, ListDiff { removed: vec![1], inserted: vec![3], updated: vec![] });
        // An entry that moved against the others goes and comes again.
        let diff = list_diff(&[1, 2, 3], &[2, 3, 1], 4, &none);
        assert_eq!(diff, ListDiff { removed: vec![0], inserted: vec![2], updated: vec![] });
        // One that stayed in its place with other details is updated.
        let diff = list_diff(&[1, 2], &[1, 2], 3, &|id| id == 2);
        assert_eq!(diff, ListDiff { removed: vec![], inserted: vec![], updated: vec![1] });
        assert_eq!(ranges_of(&[0, 1, 2, 5, 7, 8]), [(0, 2), (5, 5), (7, 8)]);
        // Lists made from one another by taking some out, adding others and moving a few: applying the diff gives the
        // new list.
        let mut seed = 7u64;
        let mut next = move || {
            seed = seed.wrapping_mul(6_364_136_223_846_793_005).wrapping_add(1_442_695_040_888_963_407);
            (seed >> 33) as usize
        };
        for _ in 0..200 {
            let old: Vec<u32> = (0..next() % 60).map(|i| i as u32).collect();
            let mut new: Vec<u32> = old.iter().copied().filter(|_| next() % 5 != 0).collect();
            for _ in 0..next() % 4 {
                if new.len() > 1 {
                    let (a, b) = (next() % new.len(), next() % new.len());
                    let id = new.remove(a);
                    new.insert(b.min(new.len()), id);
                }
            }
            for id in 100..100 + (next() % 5) as u32 {
                let at = next() % (new.len() + 1);
                new.insert(at, id);
            }
            let diff = list_diff(&old, &new, 200, &none);
            assert_eq!(applied(&old, &new, &diff), new, "{old:?} -> {new:?}: {diff:?}");
        }
    }
}
