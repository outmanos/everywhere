//! Work that must not hold up the searches. What is put into a pool of threads waits until they have done what they have
//! begun, so a search would wait for the end of a drive being read, or of a new index being sorted.

/// A pool with half of the processors.
fn pool(name: &'static str) -> Option<rayon::ThreadPool> {
    let threads = std::thread::available_parallelism().map_or(1, |n| n.get().div_ceil(2));
    rayon::ThreadPoolBuilder::new()
        .num_threads(threads)
        .thread_name(move |n| format!("everywhere-{name}{n}"))
        .build()
        .ok()
}

/// Runs `work`, and what it does in parallel, beside the threads searches use.
pub(crate) fn in_background<T: Send>(work: impl FnOnce() -> T + Send) -> T {
    static POOL: std::sync::OnceLock<Option<rayon::ThreadPool>> = std::sync::OnceLock::new();
    match POOL.get_or_init(|| pool("bg")) {
        Some(pool) => pool.install(work),
        None => work(),
    }
}

/// The same for a scan, on threads of its own: what is made in the background may be waited for by a search (an ordering),
/// and would wait for the whole scan.
#[cfg_attr(not(windows), allow(dead_code))]
pub(crate) fn as_scan<T: Send>(work: impl FnOnce() -> T + Send) -> T {
    match pool("scan") {
        Some(pool) => pool.install(work),
        None => work(),
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use rayon::prelude::*;
    use std::sync::atomic::{AtomicBool, Ordering};
    use std::time::Duration;

    #[test]
    fn neither_a_search_nor_an_ordering_waits_for_a_scan() {
        let (begun, done) = (AtomicBool::new(false), AtomicBool::new(false));
        std::thread::scope(|scope| {
            scope.spawn(|| {
                as_scan(|| {
                    (0..rayon::current_num_threads() * 20).into_par_iter().with_max_len(1).for_each(|_| {
                        begun.store(true, Ordering::SeqCst);
                        std::thread::sleep(Duration::from_millis(100));
                    });
                });
                done.store(true, Ordering::SeqCst);
            });
            while !begun.load(Ordering::SeqCst) {
                std::thread::sleep(Duration::from_millis(1));
            }
            let sum = || (0..100_000u64).into_par_iter().sum::<u64>();
            assert_eq!(sum(), in_background(sum));
            assert!(!done.load(Ordering::SeqCst), "it waited for the scan");
        });
    }
}
