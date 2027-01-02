//! Developer CLI for the engine. Not the product's command line (`es` is).
//!
//! ```text
//! everywhere-dev index <root> [--db FILE] [--threads N] [--all-devices]
//! everywhere-dev search <db> [--case] [--limit N] <query...>
//! everywhere-dev bench <root> [--threads N] [--all-devices]
//! everywhere-dev synth <entries> [--folders N] [--db FILE]   an index of made-up names; with --db it is saved, for qbench
//! everywhere-dev q <db> [--sort KEY] [--desc] [--limit N] <query...>   run the search language on a saved index
//! everywhere-dev qbench <db> [--runs N] [query...]   time queries in the engine alone (the set in tools/bench/ipc-bench.ps1 when none given)
//! everywhere-dev parts <db>             what each part of a saved index takes in memory
//! everywhere-dev scan [--db FILE]      index every mounted volume (Linux; run as root for raw reads)
//! everywhere-dev watch --seconds N [--db FILE]   scan, then keep the index current (Linux, root)
//! everywhere-dev ntfs <image or device> [--db FILE] [--root NAME]
//! everywhere-dev btrfs <image or device> [--db FILE] [--snapshots]
//! everywhere-dev ext4 <image or device> [--db FILE] [--root NAME] [--direct]
//! everywhere-dev xfs <image or device> [--db FILE] [--root NAME] [--direct]
//! everywhere-dev fat|exfat <image or device> [--db FILE] [--root NAME]
//! everywhere-dev props <file...>       the properties read from each file, a JSON line each (tools/props-compare.py)
//! ```

use std::path::{Path, PathBuf};
use std::process::ExitCode;
use std::time::{Duration, Instant};

use everywhere_core::btrfs::{
    BtrfsMount, BtrfsOptions, covered_from_mountinfo, mounts_from_mountinfo, read_btrfs,
};
use everywhere_core::exfat::read_exfat;
use everywhere_core::ext4::read_ext4;
use everywhere_core::fat::{FatOptions, read_fat};
use everywhere_core::ntfs::read_ntfs;
use everywhere_core::xfs::read_xfs;
use everywhere_core::{FLAG_DIR, Index, IndexBuilder, NO_PARENT, ReadAt, SearchOptions, WalkOptions, walk};

type Res<T> = Result<T, Box<dyn std::error::Error>>;

/// The searches the Windows benchmark times (`qbench`, `pbench`, tools/bench/ipc-bench.ps1).
const BENCH_QUERIES: [&str; 15] = [
    "e",
    "abc",
    "windows",
    "xylophone",
    "zzqqxxjj",
    "program files",
    "ext:dll",
    "ext:jpg;png;gif",
    "*.txt",
    r"regex:^lib.*\.dll$",
    "size:>10mb",
    "dm:2026 ext:log",
    "folder: node_modules",
    "path:system32 ext:exe",
    "case:whole:Windows",
];

fn ms(d: Duration) -> f64 {
    d.as_secs_f64() * 1000.0
}

/// Pulls `--flag value` out of `args`.
fn take_value(args: &mut Vec<String>, flag: &str) -> Res<Option<String>> {
    let Some(i) = args.iter().position(|a| a == flag) else { return Ok(None) };
    if i + 1 >= args.len() {
        return Err(format!("{flag} needs a value").into());
    }
    args.remove(i);
    Ok(Some(args.remove(i)))
}

fn take_flag(args: &mut Vec<String>, flag: &str) -> bool {
    let before = args.len();
    args.retain(|a| a != flag);
    args.len() != before
}

/// Opens an image or device. With `direct`, reads bypass the page cache, which a
/// mounted btrfs or XFS volume needs (see `DirectFile`).
fn open_source(path: &str, direct: bool) -> Res<Box<dyn ReadAt>> {
    #[cfg(target_os = "linux")]
    if direct {
        return Ok(Box::new(everywhere_core::DirectFile::open(Path::new(path))?));
    }
    let _ = direct;
    Ok(Box::new(std::fs::File::open(path)?))
}

fn walk_options(args: &mut Vec<String>) -> Res<WalkOptions> {
    let threads = take_value(args, "--threads")?.map(|t| t.parse()).transpose()?;
    Ok(WalkOptions { same_device: !take_flag(args, "--all-devices"), threads, ..WalkOptions::default() })
}

fn do_walk(root: &Path, opts: &WalkOptions) -> Res<Index> {
    let (idx, st) = walk(&std::fs::canonicalize(root)?, opts)?;
    let secs = st.elapsed.as_secs_f64();
    println!(
        "walked {} entries ({} dirs, {} errors) in {:.2} s = {:.0} entries/s",
        st.entries,
        st.dirs,
        st.errors,
        secs,
        st.entries as f64 / secs
    );
    Ok(idx)
}

/// Memory, save/load and query timings for an index.
fn report(idx: &Index, queries: &[&str]) -> Res<()> {
    let n = idx.len().max(1);
    println!(
        "memory: {:.1} MB, {:.1} bytes/entry",
        idx.heap_bytes() as f64 / 1048576.0,
        idx.heap_bytes() as f64 / n as f64
    );
    let order = idx.name_order();
    println!(
        "name order: {:.1} MB more ({:.1} bytes/entry)",
        order.heap_bytes() as f64 / 1048576.0,
        order.heap_bytes() as f64 / n as f64
    );

    let db = std::env::temp_dir().join(format!("everywhere-bench-{}.db", std::process::id()));
    let t = Instant::now();
    idx.save(&db)?;
    let save = t.elapsed();
    let size = std::fs::metadata(&db)?.len();
    let t = Instant::now();
    let loaded = Index::load(&db)?;
    let load = t.elapsed();
    std::fs::remove_file(&db)?;
    println!(
        "db: {:.1} MB, save {:.0} ms, load {:.0} ms = {:.0} ms per million entries",
        size as f64 / 1048576.0,
        ms(save),
        ms(load),
        ms(load) * 1e6 / n as f64
    );
    if loaded.len() != idx.len() {
        return Err("loaded index has a different entry count".into());
    }

    println!("{:<16} {:>10} {:>10} {:>10}", "query", "hits", "best ms", "median ms");
    for q in queries {
        let mut times = Vec::new();
        let mut hits = 0;
        for _ in 0..7 {
            let t = Instant::now();
            hits = idx.search(q, SearchOptions::default()).len();
            times.push(ms(t.elapsed()));
        }
        times.sort_by(f64::total_cmp);
        let shown = if q.is_empty() { "(empty)" } else { q };
        println!("{shown:<16} {hits:>10} {:>10.2} {:>10.2}", times[0], times[3]);
    }
    Ok(())
}

/// A synthetic index: one root, some folders, and file names made of two words, a number and an extension.
fn synth(entries: u32, folders: u32) -> Res<Index> {
    const WORDS: [&str; 32] = [
        "report",
        "invoice",
        "photo",
        "backup",
        "notes",
        "draft",
        "final",
        "music",
        "video",
        "project",
        "config",
        "readme",
        "index",
        "main",
        "test",
        "data",
        "archive",
        "screenshot",
        "holiday",
        "budget",
        "letter",
        "resume",
        "setup",
        "driver",
        "library",
        "kernel",
        "module",
        "cache",
        "export",
        "import",
        "log",
        "tmp",
    ];
    const EXTS: [&str; 16] = [
        ".txt", ".pdf", ".jpg", ".png", ".rs", ".cpp", ".h", ".zip", ".mp3", ".mkv", ".docx", ".xlsx",
        ".json", ".toml", ".log", "",
    ];
    let mix = |mut x: u64| {
        x ^= x >> 33;
        x = x.wrapping_mul(0xff51_afd7_ed55_8ccd);
        x ^= x >> 33;
        x = x.wrapping_mul(0xc4ce_b9fe_1a85_ec53);
        x ^ (x >> 33)
    };
    let mut b = IndexBuilder::with_capacity(entries as usize, entries as usize * 26);
    let root = b.push(b"/synthetic", NO_PARENT, 0, 0, FLAG_DIR)?;
    let dirs = folders.min(entries.saturating_sub(1));
    for d in 0..dirs {
        b.push(format!("dir{d}").as_bytes(), root, 0, 0, FLAG_DIR)?;
    }
    let mut name = String::new();
    for i in (1 + dirs)..entries {
        use std::fmt::Write;
        let h = mix(u64::from(i));
        name.clear();
        let sep = if h >> 5 & 1 == 1 { '_' } else { '-' };
        write!(
            name,
            "{}{sep}{}{}{}",
            WORDS[(h & 31) as usize],
            WORDS[(h >> 6 & 31) as usize],
            h >> 11 & 0xffff,
            EXTS[(h >> 27 & 15) as usize]
        )?;
        // Dates of the ten years before 2026.
        let mtime = 133_800_000_000_000_000 - (h >> 13) as i64 % 3_150_000_000_000_000;
        b.push(name.as_bytes(), 1 + (h >> 40) as u32 % dirs.max(1), h >> 44, mtime, 0)?;
    }
    Ok(b.build())
}

fn run() -> Res<()> {
    let mut args: Vec<String> = std::env::args().skip(1).collect();
    let cmd = if args.is_empty() { String::new() } else { args.remove(0) };
    match cmd.as_str() {
        "index" => {
            let opts = walk_options(&mut args)?;
            let db =
                take_value(&mut args, "--db")?.map_or_else(|| PathBuf::from("everywhere.db"), PathBuf::from);
            let root = args.first().ok_or("index needs a root folder")?;
            let idx = do_walk(Path::new(root), &opts)?;
            idx.save(&db)?;
            println!("saved {}", db.display());
        }
        "search" => {
            let match_case = take_flag(&mut args, "--case");
            let limit: usize = take_value(&mut args, "--limit")?.map_or(Ok(20), |l| l.parse())?;
            if args.is_empty() {
                return Err("search needs a db file".into());
            }
            let db = args.remove(0);
            let t = Instant::now();
            let idx = Index::load(Path::new(&db))?;
            let load = t.elapsed();
            let t = Instant::now();
            let hits = idx.search(&args.join(" "), SearchOptions { match_case });
            let took = t.elapsed();
            for &id in hits.iter().take(limit) {
                println!("{}", idx.path_lossy(id));
            }
            eprintln!(
                "{} of {} entries, load {:.0} ms, search {:.2} ms",
                hits.len(),
                idx.len(),
                ms(load),
                ms(took)
            );
        }
        "q" => {
            let desc = take_flag(&mut args, "--desc");
            let limit: usize = take_value(&mut args, "--limit")?.map_or(Ok(10), |l| l.parse())?;
            let sort = take_value(&mut args, "--sort")?
                .map(|k| everywhere_core::SortKey::from_name(&k).ok_or("unknown sort key"))
                .transpose()?;
            if args.is_empty() {
                return Err("q needs a db file".into());
            }
            let db = args.remove(0);
            let idx = Index::load(Path::new(&db))?;
            let opts = everywhere_core::QueryOptions::default();
            let text = args.join(" ");
            let t = Instant::now();
            let mut hits = idx.query(&text, &opts)?;
            let searched = t.elapsed();
            let t = Instant::now();
            if let Some(key) = sort {
                idx.sort_hits(&mut hits, key, desc);
            }
            let sorted = t.elapsed();
            for &id in hits.iter().take(limit) {
                println!("{}", idx.path_lossy(id));
            }
            eprintln!(
                "{} of {} entries: search {:.1} ms, sort {:.1} ms",
                hits.len(),
                idx.len(),
                ms(searched),
                ms(sorted)
            );
        }
        "qbench" => {
            // The engine alone: no window, no service, no reply to pack. Compare with tools/bench/ipc-bench.ps1 to see what the
            // trip between the processes costs.
            let runs: usize = take_value(&mut args, "--runs")?.map_or(Ok(21), |r| r.parse())?;
            if args.is_empty() {
                return Err("qbench needs a db file".into());
            }
            let db = args.remove(0);
            let idx = Index::load(Path::new(&db))?;
            let opts = everywhere_core::QueryOptions::default();
            let queries: Vec<String> = if args.is_empty() {
                BENCH_QUERIES.iter().map(|q| q.to_string()).collect()
            } else {
                args.clone()
            };
            println!(
                "{} entries, index arrays {:.1} MB, median and 95th percentile of {runs} runs after 3 warm-up runs",
                idx.len(),
                idx.heap_bytes() as f64 / 1048576.0
            );
            for text in &queries {
                let mut times = Vec::new();
                let mut count = 0;
                let mut check = 0u64;
                // The first has to make what the later ones find kept, as after a change to the index.
                let mut first = 0.0;
                for run in 0..runs + 3 {
                    let t = Instant::now();
                    let hits = idx.query(text, &opts)?;
                    let took = ms(t.elapsed());
                    count = hits.len();
                    // Something to compare before and after a change to the engine: the same hits give the same number.
                    check = hits
                        .iter()
                        .fold(0u64, |a, &id| a.wrapping_mul(1_000_003).wrapping_add(u64::from(id)));
                    if run == 0 {
                        first = took;
                    }
                    if run >= 3 {
                        times.push(took);
                    }
                }
                times.sort_by(|a, b| a.total_cmp(b));
                println!(
                    "{:<26} {:>9.2} ms  p95 {:>8.2}  first {first:>8.2}  [{} results, check {:016x}]",
                    text,
                    times[times.len() / 2],
                    times[(times.len() - 1) * 95 / 100],
                    count,
                    check
                );
            }
        }
        "pbench" => {
            // The same searches through a running backend's pipe or socket: what `qbench` measures plus the service's
            // work for a request (sorting the page, packing rows) and the trip between the processes, but no window.
            // Two requests per query, as tools/bench/ipc-bench.ps1 makes: the count alone, then the first 100 rows
            // sorted by name.
            use everywhere_core::proto::{FRESH, MAX_RESPONSE, Request, Response, read_frame, write_frame};
            let runs: usize = take_value(&mut args, "--runs")?.map_or(Ok(21), |r| r.parse())?;
            if args.is_empty() {
                return Err("pbench needs a pipe name (\\\\.\\pipe\\...) or a socket path".into());
            }
            let endpoint = args.remove(0);
            #[cfg(windows)]
            let mut stream = std::fs::OpenOptions::new().read(true).write(true).open(&endpoint)?;
            #[cfg(unix)]
            let mut stream = std::os::unix::net::UnixStream::connect(&endpoint)?;
            let queries: Vec<String> = if args.is_empty() {
                BENCH_QUERIES.iter().map(|q| q.to_string()).collect()
            } else {
                args.clone()
            };
            let mut ask = |query: &str, limit: u32| -> Res<(f64, u64)> {
                let request = Request::Search {
                    query: query.into(),
                    flags: FRESH,
                    sort: everywhere_core::SortKey::Name.code(),
                    utc_offset: 0,
                    offset: 0,
                    limit,
                    match_options: 0,
                };
                let t = Instant::now();
                write_frame(&mut stream, &request.encode())?;
                let frame =
                    read_frame(&mut stream, MAX_RESPONSE)?.ok_or("the backend closed the connection")?;
                let took = ms(t.elapsed());
                match Response::decode(&frame) {
                    Some(Response::Results { total, .. }) => Ok((took, total)),
                    Some(Response::Error(error)) => Err(error.into()),
                    _ => Err("unexpected reply".into()),
                }
            };
            println!(
                "median and 95th percentile of {runs} runs after 3 warm-up runs: count only | first 100 rows"
            );
            for text in &queries {
                let mut line = format!("{text:<26}");
                let mut total = 0;
                for limit in [0u32, 100] {
                    let mut times = Vec::new();
                    for run in 0..runs + 3 {
                        let (took, n) = ask(text, limit)?;
                        total = n;
                        if run >= 3 {
                            times.push(took);
                        }
                    }
                    times.sort_by(|a, b| a.total_cmp(b));
                    line += &format!(
                        " {:>8.2} ms p95 {:>7.2} |",
                        times[times.len() / 2],
                        times[(times.len() - 1) * 95 / 100]
                    );
                }
                println!("{line} [{total} results]");
            }
        }
        "bench" => {
            let opts = walk_options(&mut args)?;
            let root = args.first().ok_or("bench needs a root folder")?;
            let idx = do_walk(Path::new(root), &opts)?;
            report(&idx, &["", "a", "e", "lib", "config", ".rs", "readme", "src main", "zzzzqq"])?;
        }
        "order-bench" => {
            // What a rescan of one mount costs the name order: a full sort of everything, or the mount's entries
            // sorted and merged into the order the rest already has.
            let entries: u32 = args.first().ok_or("order-bench needs an entry count")?.parse()?;
            let rest = synth(entries, 1000)?;
            let mount = synth((entries / args.get(1).map_or(20, |d| d.parse().unwrap_or(20))).max(1), 1000)?;
            let order = rest.name_order();
            let mut b = everywhere_core::IndexBuilder::new();
            b.append(&rest)?;
            b.append(&mount)?;
            let merged = b.build();
            let kept = rest.len();
            let identity: Vec<u32> = (0..kept as u32).collect();
            let t = Instant::now();
            let full = merged.name_order();
            let full_ms = ms(t.elapsed());
            let t = Instant::now();
            let fast = order.replaced(&merged, &identity, kept);
            let fast_ms = ms(t.elapsed());
            println!(
                "{} entries of which {} are the mount: full sort {:.0} ms, merge {:.0} ms, same order {}; the order takes {:.1} MB",
                merged.len(),
                mount.len(),
                full_ms,
                fast_ms,
                fast == full,
                full.heap_bytes() as f64 / 1048576.0
            );
        }
        "sidecar-bench" => {
            // What `.metadata.efu` files cost the service: finding them in an index, reading them (in memory here, so
            // this is the parsing and the lookup of the names they give, not the disk), and laying their values over
            // the properties of every file.
            use everywhere_core::props::{Props, SidecarIo, Sidecars};
            struct Memory(Vec<u8>);
            impl SidecarIo for Memory {
                fn stamp(&self, _: &[u8]) -> Option<(u64, i64)> {
                    Some((self.0.len() as u64, 1))
                }
                fn read(&self, _: &[u8]) -> Option<Vec<u8>> {
                    Some(self.0.clone())
                }
            }
            let entries: u32 = args
                .first()
                .ok_or("sidecar-bench needs an entry count and a metadata file count")?
                .parse()?;
            let files: u32 = args.get(1).ok_or("sidecar-bench needs a metadata file count")?.parse()?;
            const PER_FOLDER: u32 = 20;
            let folders = (entries / PER_FOLDER).max(1);
            let mut b = IndexBuilder::new();
            let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR)?;
            for f in 0..folders {
                let folder = b.push(format!("folder-{f}").as_bytes(), root, 0, 0, FLAG_DIR)?;
                if f < files {
                    b.push(b".metadata.efu", folder, 200, 1, 0)?;
                }
                for i in 0..PER_FOLDER {
                    b.push(format!("file-{i}.txt").as_bytes(), folder, 10, 1, 0)?;
                }
            }
            let idx = b.build();
            // Each metadata file names three of its folder's files and gives each a title and a comment.
            let text = b"Filename,Title,Comment\nfile-1.txt,One,first\nfile-2.txt,Two,second\nfile-3.txt,Three,third\n".to_vec();
            let io = Memory(text);
            let t = Instant::now();
            let found = idx.metadata_files().len();
            let find_ms = ms(t.elapsed());
            let mut sidecars = Sidecars::default();
            let t = Instant::now();
            let first = sidecars.refresh(&idx, 1, &io);
            let first_ms = ms(t.elapsed());
            // The next index (some change somewhere): every file is unchanged, so only the lookup of what they name is
            // done again.
            let t = Instant::now();
            let again = sidecars.refresh(&idx, 2, &io);
            let again_ms = ms(t.elapsed());
            let t = Instant::now();
            let mut set = 0u32;
            for id in 0..idx.len() as u32 {
                let mut props = Props::default();
                if sidecars.overlay(&idx, id, &mut props) {
                    set += 1;
                }
            }
            let overlay_ms = ms(t.elapsed());
            let t = Instant::now();
            let mut readable = 0u32;
            for id in 0..idx.len() as u32 {
                if idx.can_read_props(id, 1000, &[1000]) {
                    readable += 1;
                }
            }
            let gate_ms = ms(t.elapsed());
            println!(
                "{} entries, {found} metadata files: find them {find_ms:.1} ms; first refresh {first_ms:.1} ms ({} entries to read); \
                 refresh of the next index {again_ms:.1} ms ({} to read); overlay over every entry {overlay_ms:.0} ms ({set} set); \
                 can_read_props over every entry {gate_ms:.0} ms ({readable} readable)",
                idx.len(),
                first.len(),
                again.len()
            );
        }
        "parts" => {
            let idx = Index::load(Path::new(args.first().ok_or("parts needs a db file")?))?;
            let n = idx.len().max(1) as f64;
            let order = idx.name_order();
            let totals = idx.folder_totals();
            let more = [("folder sizes", totals.heap_bytes()), ("order by name", order.heap_bytes())];
            for (what, bytes) in idx.parts().into_iter().chain(more).filter(|(_, bytes)| *bytes > 0) {
                println!(
                    "{what:<20} {:>8.1} MB {:>6.2} bytes each",
                    bytes as f64 / 1048576.0,
                    bytes as f64 / n
                );
            }
        }
        "synth" => {
            let entries: u32 = args.first().ok_or("synth needs an entry count")?.parse()?;
            let t = Instant::now();
            let folders = take_value(&mut args, "--folders")?.map_or(Ok(1000), |n| n.parse())?;
            let idx = synth(entries, folders)?;
            println!("built {} synthetic entries in {:.0} ms", idx.len(), ms(t.elapsed()));
            if let Some(db) = take_value(&mut args, "--db")? {
                // For `qbench` at sizes no disk here has.
                return Ok(idx.save(Path::new(&db))?);
            }
            report(
                &idx,
                &[
                    "",
                    "r",
                    "re",
                    "rep",
                    "report",
                    "report_",
                    "report_in",
                    "x",
                    "invoice-b",
                    ".pdf",
                    "pdf report",
                    "zzzzqq",
                ],
            )?;
        }
        "ntfs" => {
            let db = take_value(&mut args, "--db")?;
            let root = take_value(&mut args, "--root")?.unwrap_or_else(|| "X:".into());
            let src = std::fs::File::open(args.first().ok_or("ntfs needs an image file or a device")?)?;
            let (idx, st) = read_ntfs(&src, root.as_bytes())?;
            let secs = st.elapsed.as_secs_f64();
            println!(
                "read {} entries from {} MFT records ({} in use, {} bad, {} orphans) in {:.2} s = {:.0} entries/s",
                st.entries,
                st.records,
                st.in_use,
                st.bad_records,
                st.orphans,
                secs,
                st.entries as f64 / secs
            );
            match db {
                Some(db) => idx.save(Path::new(&db))?,
                None => report(&idx, &["", "a", "e", "lib", "config", ".dll", "readme", "zzzzqq"])?,
            }
        }
        "ext4" => {
            let db = take_value(&mut args, "--db")?;
            let root = take_value(&mut args, "--root")?;
            let direct = take_flag(&mut args, "--direct");
            let device = args.first().ok_or("ext4 needs an image file or a device")?;
            let src = open_source(device, direct)?;
            let (idx, st) = read_ext4(&*src, root.as_deref().unwrap_or(device).as_bytes())?;
            let secs = st.elapsed.as_secs_f64();
            println!(
                "read {} entries from {} inodes in {} groups, {} directory blocks in {:.2} s = {:.0} entries/s{}",
                st.entries,
                st.inodes,
                st.groups,
                st.dir_blocks,
                secs,
                st.entries as f64 / secs,
                if st.journal_pending { " (journal not replayed: may be stale)" } else { "" }
            );
            match db {
                Some(db) => idx.save(Path::new(&db))?,
                None => report(&idx, &["", "a", "e", "lib", "config", ".rs", "readme", "zzzzqq"])?,
            }
        }
        "xfs" => {
            let db = take_value(&mut args, "--db")?;
            let root = take_value(&mut args, "--root")?;
            let direct = take_flag(&mut args, "--direct");
            let device = args.first().ok_or("xfs needs an image file or a device")?;
            let src = open_source(device, direct)?;
            let (idx, st) = read_xfs(&*src, root.as_deref().unwrap_or(device).as_bytes())?;
            let secs = st.elapsed.as_secs_f64();
            println!(
                "read {} entries from {} inodes in {} allocation groups, {} directory blocks in {:.2} s = {:.0} entries/s{}",
                st.entries,
                st.inodes,
                st.allocation_groups,
                st.dir_blocks,
                secs,
                st.entries as f64 / secs,
                match (st.log_pending, st.unsound) {
                    (true, _) => " (log not read: may be stale)".into(),
                    (_, 0) => format!(", {} transactions from the log", st.transactions),
                    (_, n) => format!(" ({n} parts do not match: may be incomplete)"),
                }
            );
            match db {
                Some(db) => idx.save(Path::new(&db))?,
                None => report(&idx, &["", "a", "e", "lib", "config", ".rs", "readme", "zzzzqq"])?,
            }
        }
        "props" => {
            for path in &args {
                let file = std::fs::File::open(path)?;
                let ext = path.rsplit_once('.').map_or("", |(_, ext)| ext).to_lowercase();
                let p = everywhere_core::props::extract(&file, file.metadata()?.len(), ext.as_bytes())
                    .unwrap_or_default();
                print!("{{\"path\":{}", json(path));
                for (name, text) in [
                    ("title", &p.title),
                    ("artist", &p.artist),
                    ("album", &p.album),
                    ("album_artist", &p.album_artist),
                    ("genre", &p.genre),
                    ("comment", &p.comment),
                    ("composer", &p.composer),
                    ("authors", &p.authors),
                    ("subject", &p.subject),
                    ("keywords", &p.keywords),
                    ("audio_format", &p.audio_format),
                    ("video_format", &p.video_format),
                    ("camera_maker", &p.camera_maker),
                    ("camera_model", &p.camera_model),
                    ("lens_model", &p.lens_model),
                    ("orientation", &p.orientation),
                    ("exif_version", &p.exif_version),
                    ("software", &p.software),
                    ("producer", &p.producer),
                    ("publisher", &p.publisher),
                    ("file_version", &p.file_version),
                    ("last_author", &p.last_author),
                    ("company", &p.company),
                    ("category", &p.category),
                    ("description", &p.description),
                    ("copyright", &p.copyright),
                    ("content_status", &p.content_status),
                ] {
                    if let Some(text) = text {
                        print!(",\"{name}\":{}", json(text));
                    }
                }
                for (name, number) in [
                    ("track", u64::from(p.track)),
                    ("year", u64::from(p.year)),
                    ("length_ms", p.length_ms),
                    ("audio_bitrate", u64::from(p.audio_bitrate)),
                    ("video_bitrate", u64::from(p.video_bitrate)),
                    ("sample_rate", u64::from(p.sample_rate)),
                    ("channels", u64::from(p.channels)),
                    ("bits_per_sample", u64::from(p.bits_per_sample)),
                    ("width", u64::from(p.width)),
                    ("height", u64::from(p.height)),
                    ("bit_depth", u64::from(p.bit_depth)),
                    ("frame_rate", u64::from(p.frame_rate)),
                    ("video_tracks", u64::from(p.video_tracks)),
                    ("audio_tracks", u64::from(p.audio_tracks)),
                    ("page_count", u64::from(p.page_count)),
                    ("slide_count", u64::from(p.slide_count)),
                    ("word_count", u64::from(p.word_count)),
                    ("line_count", u64::from(p.line_count)),
                    ("total_editing_time_ms", p.total_editing_time_ms),
                    ("horizontal_resolution", u64::from(p.horizontal_resolution)),
                    ("vertical_resolution", u64::from(p.vertical_resolution)),
                    ("iso_speed", u64::from(p.iso_speed)),
                    ("f_stop", u64::from(p.f_stop)),
                    ("focal_length", u64::from(p.focal_length)),
                    ("focal_length_35mm", u64::from(p.focal_length_35mm)),
                    ("exposure_us", u64::from(p.exposure_us)),
                    ("max_aperture", u64::from(p.max_aperture)),
                    ("subject_distance", u64::from(p.subject_distance)),
                ] {
                    print!(",\"{name}\":{number}");
                }
                for (name, number) in [
                    ("latitude", i64::from(p.latitude)),
                    ("longitude", i64::from(p.longitude)),
                    ("altitude", i64::from(p.altitude)),
                    ("brightness", i64::from(p.brightness)),
                    ("exposure_bias", i64::from(p.exposure_bias)),
                    ("date_taken", p.date_taken),
                    ("date_released", p.date_released),
                    ("date_content_created", p.date_content_created),
                    ("date_saved", p.date_saved),
                    ("date_printed", p.date_printed),
                ] {
                    print!(",\"{name}\":{number}");
                }
                println!("}}");
            }
        }
        kind @ ("fat" | "exfat") => {
            let db = take_value(&mut args, "--db")?;
            let root = take_value(&mut args, "--root")?;
            let device = args.first().ok_or("fat and exfat need an image file or a device")?;
            let src = open_source(device, false)?;
            let read = if kind == "fat" { read_fat } else { read_exfat };
            let (idx, st) =
                read(&*src, root.as_deref().unwrap_or(device).as_bytes(), &FatOptions::default())?;
            println!(
                "read {} entries in {} directories, {} KB clusters, in {:.3} s",
                st.entries,
                st.dirs,
                st.cluster_bytes / 1024,
                st.elapsed.as_secs_f64()
            );
            match db {
                Some(db) => idx.save(Path::new(&db))?,
                None => report(&idx, &["", "a", "e", "lib", "config", ".rs", "readme", "zzzzqq"])?,
            }
        }
        #[cfg(target_os = "linux")]
        "scan" => {
            let db = take_value(&mut args, "--db")?;
            let started = Instant::now();
            let mountinfo = std::fs::read_to_string("/proc/self/mountinfo")?;
            let (idx, reports) = everywhere_core::machine::index_machine(&mountinfo)?;
            println!("{:<22} {:<8} {:<5} {:>9} {:>8}  note", "mount", "type", "how", "entries", "seconds");
            for r in &reports {
                let how = if r.method == everywhere_core::machine::Method::Raw { "raw" } else { "walk" };
                let note = r.note.as_deref().unwrap_or("");
                println!(
                    "{:<22} {:<8} {:<5} {:>9} {:>8.2}  {note}",
                    r.mount_point,
                    r.fstype,
                    how,
                    r.entries,
                    r.elapsed.as_secs_f64()
                );
            }
            println!("total: {} entries in {:.2} s", idx.len(), started.elapsed().as_secs_f64());
            match db {
                Some(db) => idx.save(Path::new(&db))?,
                None => report(&idx, &["", "a", "lib", "config", "readme", "zzzzqq"])?,
            }
        }
        #[cfg(target_os = "linux")]
        "watch" => {
            use everywhere_core::live::{LiveWatcher, watch_targets};
            use std::io::Write;
            let db = take_value(&mut args, "--db")?;
            let seconds: u64 = take_value(&mut args, "--seconds")?.ok_or("watch needs --seconds")?.parse()?;
            let mountinfo = std::fs::read_to_string("/proc/self/mountinfo")?;

            // btrfs is watched through a mount of its top level. The service will do this in a
            // private mount namespace; here it is a plain read-only mount, removed on exit.
            struct TopMounts(Vec<(String, PathBuf)>);
            impl Drop for TopMounts {
                fn drop(&mut self) {
                    for (_, dir) in &self.0 {
                        let _ = std::process::Command::new("umount").arg(dir).status();
                        let _ = std::fs::remove_dir(dir);
                    }
                }
            }
            let mut tops = TopMounts(Vec::new());
            for m in everywhere_core::mounts::parse_mountinfo(&mountinfo) {
                if m.fstype == "btrfs" && !tops.0.iter().any(|(dev, _)| *dev == m.source) {
                    let dir = PathBuf::from(format!("/run/everywhere-dev-top-{}", tops.0.len()));
                    std::fs::create_dir_all(&dir)?;
                    let mounted = std::process::Command::new("mount")
                        .args(["-o", "ro,subvolid=5", &m.source])
                        .arg(&dir)
                        .status()?;
                    if !mounted.success() {
                        return Err(format!("could not mount the top level of {}", m.source).into());
                    }
                    tops.0.push((m.source, dir));
                }
            }
            let targets = watch_targets(&mountinfo, &|dev| {
                tops.0.iter().find(|(d, _)| d == dev).map(|(_, p)| p.clone())
            });

            // Watch first, then commit, then scan: nothing can fall between the scan and the watch.
            let watcher = LiveWatcher::start(&targets)?;
            watcher.pending_writes().commit()?;
            let started = Instant::now();
            let (mut idx, _) = everywhere_core::machine::index_machine(&mountinfo)?;
            println!(
                "scanned {} entries in {:.2} s; watching {} file systems",
                idx.len(),
                started.elapsed().as_secs_f64(),
                targets.len()
            );
            std::io::stdout().flush()?;

            let deadline = Instant::now() + Duration::from_secs(seconds);
            let (mut events, mut total, mut worst) = (0usize, everywhere_core::ApplyStats::default(), 0.0f64);
            let mut overflowed = false;
            loop {
                let left = deadline.saturating_duration_since(Instant::now());
                let poll = watcher.poll(left.min(Duration::from_millis(200)))?;
                overflowed |= poll.overflowed;
                if !poll.changes.is_empty() {
                    let t = Instant::now();
                    let (next, st) = idx.apply(&poll.changes);
                    idx = next;
                    worst = worst.max(ms(t.elapsed()));
                    events += poll.events;
                    total.added += st.added;
                    total.updated += st.updated;
                    total.removed += st.removed;
                    total.unresolved += st.unresolved;
                } else if left.is_zero() {
                    break;
                }
            }
            println!(
                "{events} events: {} added, {} updated, {} removed, {} with an unknown parent; slowest batch {worst:.1} ms{}",
                total.added,
                total.updated,
                total.removed,
                total.unresolved,
                if overflowed { "; EVENTS WERE DROPPED" } else { "" }
            );
            let idx = idx.compact();
            println!("{} entries", idx.len());
            if let Some(db) = db {
                idx.save(Path::new(&db))?;
            }
        }
        "btrfs" => {
            let db = take_value(&mut args, "--db")?;
            let skip_snapshots = !take_flag(&mut args, "--snapshots");
            let device = args.first().ok_or("btrfs needs an image file or a device")?;
            // Index the subvolumes as they are mounted; an unmounted volume is indexed from its top.
            let mountinfo = std::fs::read_to_string("/proc/self/mountinfo").unwrap_or_default();
            let mut mounts = mounts_from_mountinfo(&mountinfo, device);
            let opts = BtrfsOptions {
                skip_snapshots,
                covered_paths: covered_from_mountinfo(&mountinfo, device),
                ..BtrfsOptions::default()
            };
            if mounts.is_empty() {
                mounts
                    .push(BtrfsMount { subvol_path: b"/".to_vec(), mount_point: device.as_bytes().to_vec() });
            }
            // A mounted volume must be read past the page cache; see `DirectFile`.
            #[cfg(target_os = "linux")]
            let src: Box<dyn ReadAt> = {
                use std::os::unix::fs::FileTypeExt;
                if std::fs::metadata(device)?.file_type().is_block_device() {
                    Box::new(everywhere_core::DirectFile::open(Path::new(device))?)
                } else {
                    Box::new(std::fs::File::open(device)?)
                }
            };
            #[cfg(not(target_os = "linux"))]
            let src: Box<dyn ReadAt> = Box::new(std::fs::File::open(device)?);
            let (idx, st) = read_btrfs(&[&*src], &mounts, &opts)?;
            let secs = st.elapsed.as_secs_f64();
            println!(
                "read {} entries from {} subvolumes, {} tree blocks ({} snapshots skipped, {} retries) in {:.2} s = {:.0} entries/s",
                st.entries,
                st.trees,
                st.nodes,
                st.skipped_snapshots,
                st.retries,
                secs,
                st.entries as f64 / secs
            );
            match db {
                Some(db) => idx.save(Path::new(&db))?,
                None => report(&idx, &["", "a", "e", "lib", "config", ".rs", "readme", "zzzzqq"])?,
            }
        }
        _ => {
            return Err(
                "usage: everywhere-dev index|search|bench|synth|scan|watch|ntfs|btrfs|ext4|xfs ... (see the source header)"
                    .into(),
            );
        }
    }
    Ok(())
}

/// `text` as a JSON string.
fn json(text: &str) -> String {
    let mut out = String::from("\"");
    for c in text.chars() {
        match c {
            '"' | '\\' => out.extend(['\\', c]),
            c if c < ' ' => out.push_str(&format!("\\u{:04x}", c as u32)),
            c => out.push(c),
        }
    }
    out + "\""
}

fn main() -> ExitCode {
    match run() {
        Ok(()) => ExitCode::SUCCESS,
        Err(e) => {
            eprintln!("everywhere-dev: {e}");
            ExitCode::FAILURE
        }
    }
}
