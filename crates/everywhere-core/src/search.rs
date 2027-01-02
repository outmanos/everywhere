//! Substring search over the name pool.
//!
//! One `memmem` stream runs over each slice of the pool, so the cost is close to
//! a `memchr` pass over the names plus work proportional to the number of hits.

use memchr::memmem::Finder;
use rayon::prelude::*;

use crate::Index;
use crate::fold::fold;

#[derive(Debug, Clone, Copy, Default)]
pub struct SearchOptions {
    /// Match case exactly. Off by default: letters are compared in folded form.
    pub match_case: bool,
}

impl Index {
    /// Ids of live entries whose name contains every whitespace-separated term, in index
    /// order. An empty query matches everything.
    pub fn search(&self, query: &str, opts: SearchOptions) -> Vec<u32> {
        let n = self.len();
        let mut terms: Vec<Vec<u8>> = query
            .split_whitespace()
            .map(|t| if opts.match_case { t.as_bytes().to_vec() } else { fold(t.as_bytes()) })
            .collect();
        if terms.is_empty() {
            return (0..n as u32).filter(|&id| !self.is_deleted(id)).collect();
        }
        if terms.iter().any(|t| t.contains(&0)) {
            return Vec::new(); // names never contain NUL
        }
        // Scan for the longest term: it is the rarest on average.
        terms.sort_by_key(|t| std::cmp::Reverse(t.len()));
        let rest: Vec<Finder<'_>> = terms[1..].iter().map(Finder::new).collect();
        self.scan(&terms[0], opts.match_case, |name| rest.iter().all(|f| f.find(name).is_some()))
    }

    /// Ids of live entries whose name contains `needle` (already folded unless `match_case`)
    /// and for which `also` accepts the name (in the same folded or exact form).
    pub(crate) fn scan(
        &self,
        needle: &[u8],
        match_case: bool,
        also: impl Fn(&[u8]) -> bool + Sync,
    ) -> Vec<u32> {
        let n = self.len();
        let exact = Finder::new(needle);
        if match_case && !needle.is_ascii() {
            // Folding may join a letter with the ones beside it, so the folded names say nothing of a part of one.
            return (0..n as u32)
                .into_par_iter()
                .filter(|&id| {
                    let name = self.name(id);
                    exact.find(name).is_some() && !self.is_deleted(id) && also(name)
                })
                .collect();
        }
        // A name that has the text as it is written has it folded as well.
        let folded = if match_case { fold(needle) } else { needle.to_vec() };
        let (hay, all) = self.names.pool();
        let first = Finder::new(&folded);
        let chunk = (n / (rayon::current_num_threads() * 8)).max(4096);
        let starts: Vec<usize> = (0..n).step_by(chunk).collect();
        let parts: Vec<Vec<u32>> = starts
            .par_iter()
            .map(|&i0| {
                let i1 = (i0 + chunk).min(n);
                let offs = &all[i0..=i1];
                let end = offs[offs.len() - 1] as usize;
                let mut pos = offs[0] as usize;
                let mut out = Vec::new();
                // The first row not passed yet: `pos` is where its name starts.
                let mut next = 0;
                while pos < end {
                    let Some(hit) = first.find(&hay[pos..end]) else { break };
                    let at = pos + hit;
                    let row = row_at(offs, next, at);
                    let (start, stop) = (offs[row] as usize, offs[row + 1] as usize - 1);
                    let id = (i0 + row) as u32;
                    let taken = || {
                        if match_case {
                            let name = self.name(id);
                            exact.find(name).is_some() && also(name)
                        } else {
                            also(&hay[start..stop])
                        }
                    };
                    if at + folded.len() <= stop && !self.is_deleted(id) && taken() {
                        out.push(id);
                    }
                    pos = stop + 1;
                    next = row + 1;
                }
                out
            })
            .collect();
        let mut out = Vec::with_capacity(parts.iter().map(Vec::len).sum());
        for p in parts {
            out.extend_from_slice(&p);
        }
        out
    }
}

/// The row whose name holds position `at`, in ascending `offs`, from row `from` on. A common needle's next hit is a row or
/// two further, so it looks there first and then in steps that double.
fn row_at(offs: &[u32], from: usize, at: usize) -> usize {
    let (mut low, mut step) = (from, 1);
    while offs.get(low + step).is_some_and(|&o| o as usize <= at) {
        low += step;
        step *= 2;
    }
    let high = (low + step).min(offs.len());
    low + offs[low..high].partition_point(|&o| o as usize <= at) - 1
}

#[cfg(test)]
mod tests {
    use crate::{IndexBuilder, NO_PARENT, SearchOptions};

    fn sample() -> crate::Index {
        let mut b = IndexBuilder::new();
        for name in ["root", "Report-2024.pdf", "report_final.PDF", "notes.txt", "port", "re", "a b"] {
            b.push(name.as_bytes(), NO_PARENT, 0, 0, 0).unwrap();
        }
        b.build()
    }

    #[test]
    fn substring_and_case() {
        let idx = sample();
        let o = SearchOptions::default();
        assert_eq!(idx.search("report", o), [1, 2]);
        assert_eq!(idx.search("PORT", o), [1, 2, 4]);
        assert_eq!(idx.search("Report", SearchOptions { match_case: true }), [1]);
        assert_eq!(idx.search("", o).len(), idx.len());
        assert!(idx.search("zzz", o).is_empty());
    }

    #[test]
    fn terms_are_anded_and_do_not_span_names() {
        let idx = sample();
        let o = SearchOptions::default();
        assert_eq!(idx.search("pdf report", o), [1, 2]);
        assert_eq!(idx.search("pdf 2024", o), [1]);
        // "txt" ends one name and "port" is the next; a match must not cross the boundary.
        assert!(idx.search("txtport", o).is_empty());
        assert!(idx.search("txt\0port", o).is_empty());
    }

    #[test]
    fn many_entries_cross_chunk_boundaries() {
        let mut b = IndexBuilder::new();
        for i in 0..50_000u32 {
            b.push(format!("file{i}.dat").as_bytes(), NO_PARENT, 0, 0, 0).unwrap();
        }
        let idx = b.build();
        let hits = idx.search("file4999", SearchOptions::default());
        let want: Vec<u32> = (0..50_000).filter(|i| format!("file{i}.dat").contains("file4999")).collect();
        assert_eq!(hits, want);
    }

    #[test]
    fn the_row_of_a_position_is_found_from_any_row_before_it() {
        let offs: Vec<u32> = (0..200u32).map(|i| i * 3 + i % 2).collect();
        for at in 0..*offs.last().unwrap() as usize {
            let want = offs.partition_point(|&o| o as usize <= at) - 1;
            for from in 0..=want {
                assert_eq!(super::row_at(&offs, from, at), want, "{at} from {from}");
            }
        }
    }

    #[test]
    fn unicode_names_match_regardless_of_case() {
        let mut b = IndexBuilder::new();
        let names =
            ["Ärger.txt", "ÄRGER im Büro", "ärger", "Ⱥbc", "ⱥbc extra", "plain", "日本語テスト", "x\u{FF}y"];
        for name in names {
            b.push(name.as_bytes(), NO_PARENT, 0, 0, 0).unwrap();
        }
        // Enough ASCII names that the index spans several chunks of work.
        for i in 0..30_000 {
            b.push(format!("filler{i}").as_bytes(), NO_PARENT, 0, 0, 0).unwrap();
        }
        b.push("ÄRGER am Ende".as_bytes(), NO_PARENT, 0, 0, 0).unwrap();
        let idx = b.build();
        let o = SearchOptions::default();
        let last = idx.len() as u32 - 1;
        assert_eq!(idx.search("ärger", o), [0, 1, 2, last]);
        assert_eq!(idx.search("ÄRGER", o), [0, 1, 2, last]);
        assert_eq!(idx.search("ärger", SearchOptions { match_case: true }), [2]);
        assert_eq!(idx.search("ÄRGER", SearchOptions { match_case: true }), [1, last]);
        // The folded form of `Ⱥ` is longer than the original: offsets must still line up.
        assert_eq!(idx.search("ⱥbc", o), [3, 4]);
        assert_eq!(idx.search("ⱥbc extra", o), [4]);
        assert_eq!(idx.search("filler29999", o), [30_007]);
        assert_eq!(idx.search("日本語", o), [6]);
        assert_eq!(idx.search("büro", o), [1]);
    }
}
