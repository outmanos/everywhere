use super::*;
use crate::source::unix_to_filetime;
use crate::{Change, IndexBuilder, Perm, Stamps};

/// 2026-11-13 12:00 UTC.
const NOW: i64 = 1_794_571_200;
const DAY: i64 = 86_400;

fn at(y: i64, m: i64, d: i64, hour: i64) -> i64 {
    days_from_civil(y, m, d) * DAY + hour * 3600
}

fn tree() -> Index {
    let mut b = IndexBuilder::new();
    let mut add = |parent: u32, name: &str, size: u64, mtime: i64, dir: bool| {
        b.push(name.as_bytes(), parent, size, unix_to_filetime(mtime, 0), if dir { FLAG_DIR } else { 0 })
            .unwrap()
    };
    let root = add(NO_PARENT, "/", 0, 0, true);
    let home = add(root, "home", 0, 0, true);
    let docs = add(home, "Docs", 0, 0, true);
    add(docs, "Report 2024.PDF", 1500, at(2026, 11, 12, 9), false);
    add(docs, "notes.txt", 10, at(2026, 11, 13, 8), false);
    add(docs, "old.txt", 5_000_000, at(2020, 5, 17, 10), false);
    add(docs, "Ärger.txt", 20, at(2026, 1, 5, 10), false);
    add(docs, "category.txt", 0, at(2025, 12, 31, 23), false);
    let pics = add(home, "pics", 0, 0, true);
    add(pics, "Cat.JPG", 2 * 1024 * 1024, at(2026, 3, 2, 10), false);
    add(pics, "cat.png", 4096, at(2026, 3, 2, 11), false);
    add(pics, "dog.jpeg", 3000, at(2024, 7, 1, 10), false);
    let src = add(home, "src", 0, 0, true);
    add(src, "main.rs", 800, at(2026, 11, 10, 10), false);
    add(src, "lib.rs", 1200, at(2026, 11, 10, 11), false);
    add(src, "a.b.c", 7, at(2026, 11, 1, 10), false);
    add(src, ".hidden", 1, at(2026, 11, 1, 10), false);
    let tmp = add(root, "tmp", 0, 0, true);
    add(tmp, "pipe|name", 2, at(2026, 11, 13, 10), false);
    add(tmp, "foo!bar.txt", 3, at(2026, 11, 13, 11), false);
    add(tmp, "x y.txt", 4, at(2026, 11, 13, 7), false);
    b.build()
}

fn opts() -> QueryOptions {
    QueryOptions { now_unix: NOW, ..QueryOptions::default() }
}

/// A query works the folder paths out and keeps them on the index; growing the index used to
/// carry that table over, one entry short, and the next folder search indexed past its end.
#[test]
fn a_grown_index_does_not_use_the_folder_paths_of_its_old_size() {
    let index = tree();
    let before = index.query("folder:Docs", &opts()).unwrap();
    assert!(!before.is_empty());
    let (grown, _) = index.apply(&[Change::Upsert {
        path: b"/home/Docs/new.txt".to_vec(),
        size: 3,
        mtime: 0,
        flags: 0,
        perm: Perm { uid: 0, gid: 0, mode: 0o644 },
        stamps: Stamps::default(),
    }]);
    let after = grown.query("infolder:/home/Docs", &opts()).unwrap();
    // The five files that were there, and the one the change added.
    assert_eq!(after.len(), 6);
}

#[test]
fn count_threads_and_folders_first_say_how_results_are_given() {
    let index = tree();
    let all = index.query("", &opts()).unwrap().len();
    // They match everything: the other terms decide what is found.
    for text in
        ["count:2", "max-threads:4", "folders-first:", "no-folders-first:", "folders-first-ascending:"]
    {
        assert_eq!(index.query(text, &opts()).unwrap().len(), all, "{text}");
    }
    assert_eq!(index.query("ext:txt count:1", &opts()).unwrap(), index.query("ext:txt", &opts()).unwrap());
    let read = |text: &str| result_options(text, &opts()).unwrap();
    assert_eq!(read("ext:txt"), ResultOptions::default());
    assert_eq!(
        read("count:5 ext:txt max-threads:2 folders-first-descending: count:7"),
        ResultOptions { count: Some(7), threads: Some(2), folders: Some(FoldersFirst::Descending) }
    );
    assert_eq!(read("folders-first:").folders, Some(FoldersFirst::Always));
    // Inside an OR it is not the search's.
    assert_eq!(read("ext:txt | count:3").count, None);
    assert!(result_options("count:many", &opts()).is_err());
    assert!(FoldersFirst::Ascending.first(false) && !FoldersFirst::Ascending.first(true));
    assert!(FoldersFirst::Descending.first(true) && !FoldersFirst::Never.first(false));
}

#[test]
fn full_path_is_another_name_for_the_path_target() {
    let index = tree();
    assert_eq!(index.query("full-path:Docs/notes", &opts()).unwrap().len(), 1);
    assert_eq!(
        index.query("full-path:Docs/notes", &opts()).unwrap(),
        index.query("path:Docs/notes", &opts()).unwrap()
    );
}

#[test]
fn content_type_comes_from_the_extension() {
    let index = tree();
    let q = |text: &str| index.query(text, &opts()).unwrap();
    // Cat.JPG and dog.jpeg.
    assert_eq!(q("content-type:image/jpeg").len(), 2);
    assert_eq!(q("content-type:image/png").len(), 1);
    assert_eq!(q("content-type:image").len(), 3);
    assert_eq!(q("content-type:application/pdf").len(), 1);
    // Four in Docs and two in tmp.
    assert_eq!(q("content-type:text/plain").len(), 6);
    assert_eq!(q("case:content-type:IMAGE/JPEG").len(), 0);
    assert_eq!(q("content-type:not-a/mime").len(), 0);
    // The system's registered types come first; the built-in table answers for the rest.
    let registered: ContentTypeOf = |ext| (ext == b"rs").then_some("text/rust");
    let with = QueryOptions { content_type: Some(registered), ..opts() };
    assert_eq!(index.query("content-type:text/rust", &with).unwrap().len(), 2);
    assert_eq!(index.query("content-type:image/jpeg", &with).unwrap().len(), 2);
}

#[test]
fn volume_labels_match_their_roots() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    let data = b.push(b"/data", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    b.volume_label(root, "System");
    b.volume_label(data, "Backup 2026");
    b.push(b"one.txt", root, 1, 0, 0).unwrap();
    b.push(b"two.txt", data, 2, 0, 0).unwrap();
    let idx = b.build();
    // The root folder itself is on the volume too, so the file term keeps the answers to files.
    assert_eq!(names(&idx, "volume-label:backup file:"), ["two.txt"]);
    assert_eq!(names(&idx, "volume-label:system file:"), ["one.txt"]);
    assert!(names(&idx, "volume-label:missing").is_empty());
    // Case is ignored unless asked for.
    assert!(names(&idx, "case:volume-label:SYSTEM").is_empty());
    assert_eq!(names(&idx, "case:volume-label:System file:"), ["one.txt"]);
}

#[test]
fn several_filters_join_as_the_window_writes_them() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"C:", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    b.push(b"a.mp3", root, 2_000_000, 0, 0).unwrap();
    b.push(b"b.flac", root, 10, 0, 0).unwrap();
    b.push(b"c.txt", root, 3_000_000, 0, 0).unwrap();
    b.push(b"d.flac", root, 5_000_000, 0, 0).unwrap();
    let idx = b.build();
    let mut ors = names(&idx, "file: <<or-filter: ext:mp3> | <or-filter: ext:flac>>");
    ors.sort();
    assert_eq!(ors, ["a.mp3", "b.flac", "d.flac"]);
    let mut both =
        names(&idx, "file: <and-filter: size:>1mb> <<or-filter: ext:mp3> | <or-filter: ext:flac>>");
    both.sort();
    assert_eq!(both, ["a.mp3", "d.flac"]);
}

#[test]
fn network_index_host_matches_the_entries_of_that_index() {
    let mut b = IndexBuilder::new();
    let local = b.push(b"C:", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    let remote = b.push(b"C:", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    let other = b.push(b"D:", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    b.push(b"here.txt", local, 1, 0, 0).unwrap();
    b.push(b"there.txt", remote, 2, 0, 0).unwrap();
    b.push(b"elsewhere.txt", other, 3, 0, 0).unwrap();
    let mut idx = b.build();
    idx.set_network_host(remote, "nas");
    idx.set_network_host(other, "Office-PC");
    // A volume label read later leaves the hosts, and a host is not a label.
    idx.set_volume_labels(vec![(local, "Windows".into()), (remote, "Windows".into())]);
    assert_eq!(names(&idx, "network-index-host:nas file:"), ["there.txt"]);
    assert_eq!(names(&idx, "network-index-host:office-pc file:"), ["elsewhere.txt"]);
    assert!(names(&idx, "network-index-host:windows").is_empty());
    assert_eq!(idx.volume_label(remote), Some("Windows"));
    assert_eq!(idx.volume_label(other), None);
    // Rebuilding keeps them with their roots.
    let idx = idx.compact();
    assert_eq!(names(&idx, "network-index-host:nas file:"), ["there.txt"]);
    assert_eq!(names(&idx, "!network-index-host:nas file:").len(), 2);
}

#[test]
fn sibling_searches_find_entries_with_a_matching_sibling() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    let a = b.push(b"a", root, 0, 0, FLAG_DIR).unwrap();
    let dir_b = b.push(b"b", root, 0, 0, FLAG_DIR).unwrap();
    b.push(b"x.txt", a, 1, 0, 0).unwrap();
    b.push(b"y.txt", a, 2, 0, 0).unwrap();
    b.push(b"z", a, 0, 0, FLAG_DIR).unwrap();
    // b holds a file and a folder with the same name, each the other's sibling.
    b.push(b"x.txt", dir_b, 1, 0, 0).unwrap();
    b.push(b"x.txt", dir_b, 0, 0, FLAG_DIR).unwrap();
    let index = b.build();
    let names = |text: &str| {
        let mut v: Vec<String> = index
            .query(text, &opts())
            .unwrap()
            .iter()
            .map(|&i| String::from_utf8_lossy(index.name(i)).into_owned())
            .collect();
        v.sort();
        v
    };
    // In a, y.txt and the folder z have the file x.txt as a sibling; x.txt itself does not count.
    assert_eq!(names("sibling:x.txt"), ["x.txt", "x.txt", "y.txt", "z"]);
    assert_eq!(names("sibling-file:x.txt"), ["x.txt", "y.txt", "z"]);
    assert_eq!(names("sibling-folder:x.txt"), ["x.txt"]);
    // A pattern that matches both files leaves every entry in a with a matching sibling.
    assert_eq!(names("sibling-file:txt").len(), 4);
    assert_eq!(names("sibling-file:*.txt").len(), 4);
}

#[test]
fn text_functions_substitute_properties_and_captures() {
    // Measured against Everything 1.5a on 2026-12-09.
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    for name in ["a.txt.txt", "b.txt", "txt.TXT", "abc-def.txt", "def-abc.txt", "music.mp3"] {
        b.push(name.as_bytes(), root, 1, 0, 0).unwrap();
    }
    let music = b.push(b"music", root, 0, 0, FLAG_DIR).unwrap();
    b.push(b"music.flac", music, 1, 0, 0).unwrap();
    b.push(b"other.flac", music, 1, 0, 0).unwrap();
    let idx = b.build();
    // The stem holds the extension; a folder has none, and an empty value is in every text.
    assert_eq!(names(&idx, "stem:$extension:"), want(&["", "a.txt.txt", "music", "txt.TXT"]));
    assert_eq!(names(&idx, "case:stem:$extension:"), want(&["", "a.txt.txt", "music"]));
    assert_eq!(names(&idx, "no-substitute:stem:$extension:"), want(&[]));
    assert_eq!(names(&idx, "file: !stem:$ext:").len(), 6);
    assert_eq!(names(&idx, "file: stem:$parent-name:"), want(&["music.flac"]));
    assert_eq!(names(&idx, "stem:$name:"), want(&["", "music"]));
    assert_eq!(names(&idx, "regex:^([a-z]+)-([a-z]+) name:$2:"), want(&["abc-def.txt", "def-abc.txt"]));
    assert_eq!(
        names(&idx, "regex:^([a-z]+)-([a-z]+) sibling:$2:-$1:"),
        want(&["abc-def.txt", "def-abc.txt"])
    );
}

#[test]
fn searches_that_look_at_other_entries_are_not_refined() {
    assert!(!refines("photos", "photos sibling:x.pdf"));
    assert!(!refines("photos", "photos exists:$stem:.pdf"));
    assert!(!refines("photos sibling:x.pdf", "photos sibling:x.pdf jpg"));
    assert!(!refines("photos", "photos child-count:>2"));
    assert!(!refines("photos", "photos folder-exists:x"));
    assert!(refines("photos", "photos jpg"));
}

#[test]
fn a_search_domain_hides_structural_nodes_including_from_duplicate_groups() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    b.push(b"dup", root, 0, 0, FLAG_DIR).unwrap();
    let parent = b.push(b"items", root, 0, 0, FLAG_DIR).unwrap();
    let first = b.push(b"dup", parent, 1, 0, 0).unwrap();
    let second = b.push(b"other", parent, 2, 0, 0).unwrap();
    let index = b.build();
    let mut domain = vec![false; index.len()];
    domain[first as usize] = true;
    domain[second as usize] = true;
    let options = QueryOptions { domain: Some(std::sync::Arc::new(domain)), ..opts() };
    assert_eq!(index.query("", &options).unwrap(), [first, second]);
    assert_eq!(index.query("!missing", &options).unwrap(), [first, second]);
    assert!(index.query("dupe:name", &options).unwrap().is_empty());
    let options = QueryOptions { domain: Some(std::sync::Arc::new(vec![false])), ..opts() };
    assert!(index.query("other", &options).unwrap().is_empty());
}

/// An entry's path written with `/`, as these tests spell paths; Windows renders them with `\`.
fn slashed(idx: &Index, id: u32) -> String {
    let path = idx.path_lossy(id);
    if cfg!(windows) { path.replace('\\', "/") } else { path }
}

/// The matching entries' paths, sorted.
fn run(idx: &Index, query: &str) -> Vec<String> {
    let mut v: Vec<String> = idx
        .query(query, &opts())
        .unwrap_or_else(|e| panic!("{query}: {e}"))
        .iter()
        .map(|&id| slashed(idx, id))
        .collect();
    v.sort();
    v
}

/// `parent-name:`, `ancestor-name:`, `parent-count:` and `full-path-length:`; the first two look
/// at the folders above an entry, which the plain name terms cannot see.
#[test]
fn parent_and_ancestor_terms() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    let home = b.push(b"home", root, 0, 0, FLAG_DIR).unwrap();
    let docs = b.push(b"Documents", home, 0, 0, FLAG_DIR).unwrap();
    b.push(b"note.txt", docs, 0, 0, 0).unwrap();
    let music = b.push(b"Music", home, 0, 0, FLAG_DIR).unwrap();
    b.push(b"song.mp3", music, 0, 0, 0).unwrap();
    let idx = b.build();
    // The folder an entry is in; a folder's own parent is the one above it.
    assert_eq!(run(&idx, "parent-name:documents"), ["/home/Documents/note.txt"]);
    assert_eq!(run(&idx, "parent-name:home"), ["/home/Documents", "/home/Music"]);
    assert!(run(&idx, "parent-name:nowhere").is_empty());
    // Every folder above it: the parent, its parent, and so on.
    assert_eq!(run(&idx, "ancestor-name:documents"), ["/home/Documents/note.txt"]);
    assert_eq!(
        run(&idx, "ancestor-name:home"),
        ["/home/Documents", "/home/Documents/note.txt", "/home/Music", "/home/Music/song.mp3"]
    );
    // The number of folders above an entry (`depth:` in Everything).
    assert_eq!(run(&idx, "parent-count:0"), ["/"]);
    assert_eq!(run(&idx, "parent-count:1"), ["/home"]);
    assert_eq!(run(&idx, "parent-count:2"), ["/home/Documents", "/home/Music"]);
    assert_eq!(run(&idx, "parent-count:>2"), ["/home/Documents/note.txt", "/home/Music/song.mp3"]);
    // Characters in the full path, not bytes.
    assert_eq!(run(&idx, "full-path-length:15"), ["/home/Documents"]);
    assert_eq!(run(&idx, "full-path-length:20"), ["/home/Music/song.mp3"]);
}

/// `name` with asterisks around what `search` marks in it, as Everything gives highlighted names.
fn marked(search: &str, opts: &QueryOptions, path: &str, name: usize) -> String {
    let (mut out, mut at) = (String::new(), name);
    for r in Marks::new(search, opts).unwrap().ranges(path.as_bytes(), name) {
        let (from, to) = (r.start.max(name), r.end);
        if from < to {
            out += &format!("{}*{}*", &path[at..from], &path[from..to]);
            at = to;
        }
    }
    out + &path[at..]
}

/// What is marked in names is what Everything 1.5 marks (`MARKS=yes tools/service-vm.sh everything`).
#[test]
fn marks_are_everythings() {
    for line in include_str!("../../../../tools/parity/marks.tsv").lines().filter(|l| !l.starts_with('#')) {
        let row: Vec<&str> = line.split('\t').collect();
        assert_eq!(
            marked(row[0], &opts(), row[1], row[1].rfind('/').map_or(0, |at| at + 1)),
            row[2],
            "{line}"
        );
    }
    // A search that cannot be read marks nothing; callers go on without.
    assert!(Marks::new("regex:\"(\"", &opts()).is_err());
}

/// The media text properties read from tags are search functions like any other.
#[test]
fn media_text_properties_are_search_functions() {
    for name in ["composer", "conductor", "copyright", "description", "encodedby", "publisher"] {
        assert!(is_function(name), "{name}");
    }
}

fn names(idx: &Index, query: &str) -> Vec<String> {
    let mut v: Vec<String> =
        run(idx, query).iter().map(|p| p.rsplit('/').next().unwrap_or(p).to_owned()).collect();
    v.sort();
    v
}

/// An expected list of names, in the order `names` returns them.
fn want(list: &[&str]) -> Vec<String> {
    let mut v: Vec<String> = list.iter().map(|s| (*s).to_owned()).collect();
    v.sort();
    v
}

#[test]
fn long_and_deep_searches_do_not_exhaust_the_stack() {
    let idx = tree();
    let nested = |open: &str, times: usize| open.repeat(times) + "a";
    for text in [
        nested("!", 60_000),
        nested("NOT ", 16_000),
        nested("<", 60_000),
        nested("!<", 30_000),
        nested("content:<", 7_000),
        nested("child:", 10_000),
        nested("child:<", 9_000),
        nested("ancestor:", 7_000),
        nested("sibling:", 8_000),
        nested("regex:", 10_000),
        nested("case:", 12_000),
        nested("from-disk:", 6_000),
        "regex:".to_owned() + &"(".repeat(30_000) + "a" + &")".repeat(30_000),
        "regex:(?=".to_owned() + &"(".repeat(30_000) + "a" + &")".repeat(30_000) + ")",
        "a|".repeat(30_000) + "a",
        "a ".repeat(30_000),
    ] {
        let opts = QueryOptions { operator_words: true, ..QueryOptions::default() };
        let _ = idx.query(&text, &opts);
    }
    // As many as anybody writes work as before.
    let all = |text: &str| names(&idx, text);
    assert_eq!(all("!!!folder:"), all("!folder:"));
    assert_eq!(all("!!folder:"), all("folder:"));
    assert_eq!(all(&("<".repeat(60) + "folder: " + &">".repeat(60))), all("folder:"));
}

/// Files for `exists:` and `sibling:`: pairs with and without the looked-for target, a case
/// difference, folders with file and folder targets, a subfolder, and two absolute paths.
fn exists_tree() -> Index {
    let mut b = IndexBuilder::new();
    let mut add = |parent: u32, name: &str, dir: bool| {
        b.push(name.as_bytes(), parent, 0, 0, if dir { FLAG_DIR } else { 0 }).unwrap()
    };
    let root = add(NO_PARENT, "/", true);
    let media = add(root, "media", true);
    add(media, "a.mp3", false);
    add(media, "a.jpg", false);
    add(media, "a.pdf", false);
    add(media, "b.mp3", false);
    add(media, "photo.jpg", false);
    add(media, "photo.pdf", false);
    add(media, "other.jpg", false);
    add(media, "exact.jpg", false);
    add(media, "exact.pdf", false);
    add(media, "Case.JPG", false);
    add(media, "Case.PDF", false);
    add(media, "lower.jpg", false);
    add(media, "LOWER.PDF", false);
    add(media, "clip.mp3", false);
    add(media, "media.txt", false);
    let sub = add(media, "sub", true);
    add(sub, "photo.txt", false);
    let backup = add(root, "backup", true);
    let backup_media = add(backup, "media", true);
    add(backup_media, "clip.mp3", false);
    let accents = add(root, "accents", true);
    add(accents, "Ä.jpeg", false);
    add(accents, "a.pdf", false);
    let docs = add(root, "docs", true);
    add(docs, "Album", true);
    add(docs, "Album.zip", false);
    add(docs, "Twin", true);
    add(docs, "Twin.zip", true);
    add(docs, "NoZip", true);
    b.build()
}

/// `exists:` can name a path anywhere; a caller learns nothing about a folder closed to them through it.
#[test]
fn exists_does_not_see_into_folders_closed_to_the_caller() {
    let open = |uid| Perm { uid, gid: uid, mode: 0o755 };
    let mut b = IndexBuilder::new();
    let root = b.push_with(b"/", NO_PARENT, 0, 0, FLAG_DIR, open(0)).unwrap();
    let public = b.push_with(b"public", root, 0, 0, FLAG_DIR, open(1000)).unwrap();
    b.push_with(b"a.jpg", public, 1, 0, 0, open(1000)).unwrap();
    let secret = b.push_with(b"secret", root, 0, 0, FLAG_DIR, Perm { uid: 0, gid: 0, mode: 0o700 }).unwrap();
    b.push_with(b"a.pdf", secret, 1, 0, 0, Perm { uid: 0, gid: 0, mode: 0o600 }).unwrap();
    let idx = b.build();
    let found = |caller: Option<(u32, Vec<u32>)>| {
        let options = QueryOptions { caller, ..QueryOptions::default() };
        idx.query("*.jpg exists:/secret/$stem:.pdf", &options).unwrap().len()
    };
    assert_eq!(found(None), 1, "without a caller (a search of one's own files) the file is found");
    assert_eq!(found(Some((0, vec![0]))), 1, "the owner of the closed folder sees it");
    assert_eq!(found(Some((1000, vec![1000]))), 0, "someone else learns nothing");
}

/// The manual's examples: `$stem:` pairs a file with one next to it, `$1:` with a regex capture,
/// and an absolute path puts the expanded name elsewhere.
#[test]
fn exists_terms_find_files_and_folders_by_substitution() {
    let idx = exists_tree();
    assert_eq!(
        names(&idx, "infolder:/media *.jpg exists:$stem:.pdf"),
        want(&["a.jpg", "Case.JPG", "exact.jpg", "lower.jpg", "photo.jpg"])
    );
    assert_eq!(names(&idx, "infolder:/docs folder: exists:$stem:.zip"), want(&["Album", "Twin"]));
    // `no-substitute:` keeps `$stem:` as text: nothing is called that.
    assert_eq!(names(&idx, "infolder:/media *.jpg no-substitute:exists:$stem:.pdf"), want(&[]));
    assert_eq!(names(&idx, "infolder:/media *.jpg no-substitute:sibling:$stem:.pdf"), want(&[]));
    assert_eq!(names(&idx, "infolder:/media *.jpg substitute:nosubstitute:exists:$stem:.pdf").len(), 5);
    assert_eq!(run(&idx, "regex:^(.*)\\.mp3$ exists:$1:.jpg"), ["/media/a.mp3"]);
    assert_eq!(run(&idx, "regex:^/media/(.*)$ exists:/backup/media/$1:"), ["/media/clip.mp3"]);
}

/// `case:` looks for the exact name (and accents); otherwise case and accents are folded.
/// Wildcards match the name part, the two kinds narrow `exists:`, and a missing target matches nothing.
#[test]
fn exists_checks_case_wildcards_kinds_and_missing_targets() {
    let idx = exists_tree();
    assert_eq!(
        names(&idx, "infolder:/media case:*.jpg case:exists:$stem:.pdf"),
        want(&["a.jpg", "exact.jpg", "photo.jpg"])
    );
    assert_eq!(names(&idx, "infolder:/accents *.jpeg exists:$stem:.pdf"), want(&["Ä.jpeg"]));
    assert!(names(&idx, "infolder:/accents case:*.jpeg case:exists:$stem:.pdf").is_empty());
    assert_eq!(
        names(&idx, "infolder:/media *.jpg exists:$stem:.p?f"),
        want(&["a.jpg", "Case.JPG", "exact.jpg", "lower.jpg", "photo.jpg"])
    );
    assert_eq!(names(&idx, "infolder:/docs folder: file-exists:$stem:.zip"), want(&["Album"]));
    assert_eq!(names(&idx, "infolder:/docs folder: folder-exists:$stem:.zip"), want(&["Twin"]));
    assert!(names(&idx, "infolder:/media *.jpg exists:$stem:.missing").is_empty());
}

/// A relative path with a subfolder starts at the entry's own folder; a value without a
/// substitution is looked up as it is, and every property that names the entry itself finds it.
/// One folder of many files, each asking for a name of its own: a look at every sibling for each would take minutes.
#[test]
fn exists_is_quick_in_a_folder_of_many_files() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    for n in 0..100_000 {
        b.push(format!("file{n}.jpg").as_bytes(), root, 0, 0, 0).unwrap();
        if n % 1000 == 0 {
            b.push(format!("File{n}.PDF").as_bytes(), root, 0, 0, 0).unwrap();
        }
    }
    let idx = b.build();
    let started = std::time::Instant::now();
    let count = |q: &str| idx.query(q, &QueryOptions::default()).unwrap().len();
    assert_eq!(count("exists:$stem:.pdf ext:jpg"), 100);
    assert_eq!(count("case:exists:$stem:.pdf ext:jpg"), 0);
    assert_eq!(count("exists:file5.jpg"), 100_100);
    assert_eq!(count("exists:none.jpg"), 0);
    assert_eq!(count("exists:none*.jpg"), 0);
    assert!(started.elapsed().as_secs() < 10, "{:?}", started.elapsed());
}

/// The quick ways to a name with wildcards give what the expression for each pattern gives.
#[test]
fn wildcards_find_names_that_are_not_utf8() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    for name in [
        &b"caf\xe9.txt"[..],
        "caf\u{fffd}.txt".as_bytes(),
        b"caf?.txt",
        b"caf\xe2\x82.txt",
        "café.txt".as_bytes(),
        b"b\xe9b\xe9",
    ] {
        b.push(name, root, 0, 0, 0).unwrap();
    }
    let idx = b.build();
    for (query, found) in [
        ("*.txt", 5),
        ("caf*", 5),
        ("caf?.txt", 5),
        // Neither the two bytes of é nor those of an unfinished character are two.
        ("caf??.txt", 0),
        ("/**.txt", 5),
        ("ext:txt", 5),
        ("caf\u{fffd}.txt", 1),
        (r"regex:^caf.\.txt$", 5),
        (r"regex:^caf[^a]\.txt$", 5),
        (r"regex:^caf..\.txt$", 0),
        (r"regex:^\w\W\w\W$", 1),
    ] {
        assert_eq!(names(&idx, query).len(), found, "{query}");
    }
}

#[test]
fn wildcard_lookups_agree_with_the_plain_way() {
    let parts = [
        "a", "b", "A", ".", "é", "Word", "wordy.x", "e\u{301}", "ß", "한", "ㅏ", "日", "*", "?", " ", "x.y",
        "\u{fffd}",
    ];
    let mut seed = 7u32;
    let mut pick = |n: usize| {
        seed = seed.wrapping_mul(1_664_525).wrapping_add(1_013_904_223);
        (seed >> 16) as usize % n
    };
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    let mut texts: Vec<String> = Vec::new();
    for n in 0..120 {
        let text: String = (0..1 + pick(5)).map(|_| parts[pick(parts.len())]).collect();
        let mut name = text.clone().into_bytes();
        if n % 20 == 0 {
            name.push(0xff); // not UTF-8
        }
        if name == b"." || name == b".." {
            name.push(b'a'); // no file has these
        }
        b.push(&name, root, 0, 0, if n % 7 == 0 { FLAG_DIR } else { 0 }).unwrap();
        texts.push(text);
    }
    let idx = b.build();
    for pattern in &texts {
        let plain = wildcard_regex(pattern, true).unwrap();
        for id in 1..idx.len() as u32 {
            let name = idx.name(id);
            assert_eq!(wildcard_matches(pattern, name), matches_text(&plain, name), "{pattern:?} {name:?}");
        }
    }
    let ctx = |case: bool, text: &str, id: u32, sibling: bool| {
        // As the search was made before: every entry of the folder, an expression for each pattern.
        let value = text.replace('N', &String::from_utf8_lossy(idx.name(id)));
        let wild = value.contains(['*', '?']);
        let folded = String::from_utf8_lossy(&fold(value.as_bytes())).into_owned();
        let want = if case { value.clone() } else { folded };
        let regex = wildcard_regex(&want, true).unwrap();
        (1..idx.len() as u32).any(|other| {
            let name = if case { idx.name(other) } else { idx.name_folded(other) };
            (!sibling || other != id)
                && if wild { matches_text(&regex, name) } else { contains_bytes(name, want.as_bytes()) }
        })
    };
    for (template, text) in [
        ("$name:*", "N*"),
        ("*$name:", "*N"),
        ("$name:?*", "N?*"),
        ("a*$name:", "a*N"),
        ("é*$name:*.y", "é*N*.y"),
    ] {
        for case in [false, true] {
            for (function, sibling) in [("exists", false), ("sibling", true)] {
                let query = format!("{}{function}:\"{template}\"", if case { "case:" } else { "" });
                let found = idx.query(&query, &QueryOptions::default()).unwrap();
                let want: Vec<u32> = (1..idx.len() as u32)
                    // A name that is not UTF-8 is filled in as it is.
                    .filter(|&id| std::str::from_utf8(idx.name(id)).is_ok())
                    .filter(|&id| ctx(case, text, id, sibling))
                    .collect();
                let found: Vec<u32> = found
                    .into_iter()
                    .filter(|&id| id != root && std::str::from_utf8(idx.name(id)).is_ok())
                    .collect();
                assert_eq!(found, want, "{query}");
            }
        }
    }
    let found = idx.query("sibling:$name:", &QueryOptions::default()).unwrap();
    let want: Vec<u32> = (1..idx.len() as u32)
        .filter(|&id| std::str::from_utf8(idx.name(id)).is_ok() && ctx(false, "N", id, true))
        .collect();
    let valid = |id: &u32| std::str::from_utf8(idx.name(*id)).is_ok();
    assert_eq!(found.into_iter().filter(valid).collect::<Vec<_>>(), want);
}

#[test]
fn exists_handles_relative_folders_and_plain_values() {
    let idx = exists_tree();
    assert_eq!(names(&idx, "infolder:/media *.jpg exists:sub\\$stem:.txt"), want(&["photo.jpg"]));
    let jpgs = want(&["a.jpg", "Case.JPG", "exact.jpg", "lower.jpg", "other.jpg", "photo.jpg"]);
    assert_eq!(names(&idx, "infolder:/media *.jpg exists:photo.pdf"), jpgs);
    assert_eq!(
        names(&idx, "infolder:/media *.jpg exists:$path:/$name:"),
        names(&idx, "infolder:/media *.jpg")
    );
    assert_eq!(
        names(&idx, "infolder:/media *.jpg exists:$stem:.$extension:"),
        names(&idx, "infolder:/media *.jpg")
    );
    assert_eq!(names(&idx, "infolder:/media *.jpg exists:$full-path:"), names(&idx, "infolder:/media *.jpg"));
    assert_eq!(
        names(&idx, "infolder:/media *.jpg exists:$parent-name:.txt"),
        names(&idx, "infolder:/media *.jpg")
    );
}

/// The manual's `regex:^(.*)\.[^.]*$ sibling:$1:`: each item's regex capture becomes the text a
/// sibling's name must contain.
#[test]
fn sibling_substitution_expands_the_regex_captures() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    let music = b.push(b"music", root, 0, 0, FLAG_DIR).unwrap();
    b.push(b"song.mp3", music, 1, 0, 0).unwrap();
    b.push(b"song.txt", music, 2, 0, 0).unwrap();
    b.push(b"alone.mp3", music, 3, 0, 0).unwrap();
    let idx = b.build();
    assert_eq!(run(&idx, "regex:^(.*)\\.[^.]*$ sibling:$1:"), ["/music/song.mp3", "/music/song.txt"]);
}

/// `global:` as Everything 1.5a showed it for `gxa1b22c333.txt`: `$0` from the first match to the end of the last,
/// then every match's groups (each whole match when there are none).
#[test]
fn global_regex_captures_every_match() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    b.push(b"gxa1b22c333.txt", root, 1, 0, 0).unwrap();
    b.push(b"gxq7.txt", root, 1, 0, 0).unwrap();
    let idx = b.build();
    let q = |text: &str| names(&idx, text);
    let both = want(&["gxa1b22c333.txt", "gxq7.txt"]);
    let long = want(&["gxa1b22c333.txt"]);
    let none: Vec<String> = Vec::new();
    // Without it, the first match only, and no group 1.
    assert_eq!(q("regex:[0-9]+ regmatch0:22"), none);
    assert_eq!(q("regex:[0-9]+ regmatch1:1"), none);
    assert_eq!(q("global:regex:[0-9]+ wfn:regmatch0:1b22c333"), long);
    assert_eq!(q("global:regex:[0-9]+ wfn:regmatch1:1"), long);
    assert_eq!(q("global:regex:[0-9]+ wfn:regmatch2:22"), long);
    assert_eq!(q("global:regex:[0-9]+ wfn:regmatch3:333"), long);
    assert_eq!(q("global:regex:[0-9]+ wfn:regmatch1:7"), want(&["gxq7.txt"]));
    assert_eq!(q("global:regex:[0-9]+ regmatch0:"), both);
    // With groups, each match's groups in turn.
    let groups = "global:regex:([a-c])([0-9]+)";
    assert_eq!(q(&format!("{groups} wfn:regmatch0:a1b22c333")), long);
    assert_eq!(
        q(&format!("{groups} wfn:regmatch1:a wfn:regmatch2:1 wfn:regmatch3:b wfn:regmatch4:22")),
        long
    );
    assert_eq!(q(&format!("{groups} wfn:regmatch5:c wfn:regmatch6:333")), long);
    // `no-global:` before it turns it off.
    assert_eq!(q("no-global:global:regex:[0-9]+ regmatch1:1"), none);
}

#[test]
fn ungreedy_and_no_fast_regex_change_what_a_regex_captures_and_nothing_else() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    b.push(b"x.y.mp3", root, 1, 0, 0).unwrap();
    b.push(b"x", root, 2, 0, 0).unwrap();
    let idx = b.build();
    // Greedy, the group takes "x.y", which does not exist; lazy, it takes "x", which does.
    assert_eq!(run(&idx, "regex:^(.*)\\. exists:$1:"), Vec::<String>::new());
    assert_eq!(run(&idx, "ungreedy:regex:^(.*)\\. exists:$1:"), ["/x.y.mp3"]);
    // Turning the regex optimization off finds the same.
    assert_eq!(run(&idx, "no-fast-regex:regex:^(.*)\\. exists:$1:"), Vec::<String>::new());
    assert_eq!(run(&idx, "no-fast-regex:regex:\\.mp3$"), ["/x.y.mp3"]);
}

fn error(idx: &Index, query: &str) -> String {
    idx.query(query, &opts()).expect_err(query).0
}

#[test]
fn terms_and_operators() {
    let idx = tree();
    assert_eq!(idx.query("", &opts()).unwrap().len(), idx.len());
    assert_eq!(names(&idx, "report pdf"), want(&["Report 2024.PDF"]));
    // OR binds tighter than AND: cat AND (png OR jpg).
    assert_eq!(names(&idx, "cat png|jpg"), want(&["Cat.JPG", "cat.png"]));
    assert_eq!(names(&idx, "cat png | jpg"), want(&["Cat.JPG", "cat.png"]));
    // Grouping changes that: (cat AND png) OR dog.
    assert_eq!(names(&idx, "<cat png>|dog"), want(&["cat.png", "dog.jpeg"]));
    assert_eq!(names(&idx, "notes|old txt"), want(&["notes.txt", "old.txt"]));
    assert_eq!(names(&idx, "cat !png ext:jpg;png;txt"), want(&["Cat.JPG", "category.txt"]));
    assert_eq!(names(&idx, "!<a b> main"), want(&["main.rs"]));
    assert_eq!(names(&idx, "<<cat>|<dog>> !jpeg !category"), want(&["Cat.JPG", "cat.png"]));
    // A name is a substring match, whatever its place.
    assert_eq!(names(&idx, "ort 2024"), want(&["Report 2024.PDF"]));
}

/// The names a search finds with the Options > Search rules changed.
fn names_with(idx: &Index, query: &str, change: impl Fn(&mut QueryOptions)) -> Vec<String> {
    let mut o = opts();
    change(&mut o);
    let mut v: Vec<String> = idx
        .query(query, &o)
        .unwrap_or_else(|e| panic!("{query}: {e}"))
        .iter()
        .map(|&id| slashed(idx, id).rsplit('/').next().unwrap_or("").to_owned())
        .collect();
    v.sort();
    v
}

/// With regular expressions on for the whole search, the search is one regular expression and Everything's own
/// syntax is off, as in Everything: `|`, spaces and parentheses are the pattern's. `regex:` is for one term.
#[test]
fn regex_mode_takes_the_whole_search_as_one_pattern() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    for name in ["gray.txt", "grey.txt", "groy.txt", "alpha", "beta", "a b.txt", "size:1.txt"] {
        b.push(name.as_bytes(), root, 0, 0, 0).unwrap();
    }
    let idx = b.build();
    let regex = |o: &mut QueryOptions| o.regex = true;
    assert_eq!(names_with(&idx, "gr(a|e)y", regex), want(&["gray.txt", "grey.txt"]));
    assert_eq!(names_with(&idx, "^alpha$|^beta$", regex), want(&["alpha", "beta"]));
    assert_eq!(names_with(&idx, "^a b", regex), want(&["a b.txt"]));
    assert_eq!(names_with(&idx, "^size:1", regex), want(&["size:1.txt"]));
    assert_eq!(names_with(&idx, "regex:\"gr(a|e)y\"", |_| {}), want(&["gray.txt", "grey.txt"]));
}

#[test]
fn regex_back_references_and_look_around_as_in_pcre() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    for name in ["report11.txt", "report12.txt", "ab.txt", "ac.txt", "Apple", "bad", "xyzzy"] {
        b.push(name.as_bytes(), root, 0, 0, 0).unwrap();
    }
    let idx = b.build();
    assert_eq!(names(&idx, r"regex:(\d)\1"), want(&["report11.txt"]));
    assert_eq!(names(&idx, r"regex:(z)\1"), want(&["xyzzy"]));
    // Case-insensitive as every search here is unless `case:`: `Apple` starts with an a too. The root ("") matches.
    assert_eq!(names(&idx, "regex:^(?!a)"), want(&["", "bad", "report11.txt", "report12.txt", "xyzzy"]));
    assert_eq!(
        names(&idx, "case:regex:^(?!a)"),
        want(&["", "Apple", "bad", "report11.txt", "report12.txt", "xyzzy"])
    );
    assert_eq!(names(&idx, "regex:a(?=b)"), want(&["ab.txt"]));
    assert_eq!(names(&idx, r"regex:(?<=re)port1(?!1)"), want(&["report12.txt"]));
    // Mixed with plain terms and other functions as any regex is.
    assert_eq!(names(&idx, r"regex:(\d)\1 ext:txt"), want(&["report11.txt"]));
    assert_eq!(names(&idx, r"!regex:(\d)\1 report"), want(&["report12.txt"]));
    // Still an error when neither engine takes the pattern.
    assert!(idx.query(r"regex:(\d", &QueryOptions::default()).is_err());
}

#[test]
fn a_runaway_backtracking_regex_ends_with_an_error() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    let long = format!("{}!", "a".repeat(60));
    for name in [long.as_str(), "ok.txt"] {
        b.push(name.as_bytes(), root, 0, 0, 0).unwrap();
    }
    let idx = b.build();
    // `\1` makes it a backtracking pattern; `(a+)+$` on sixty a's and a ! takes exponential steps.
    let started = std::time::Instant::now();
    let result = idx.query(r"regex:(x)?\1?(a+)+$", &QueryOptions::default());
    assert!(started.elapsed() < BACKTRACK_BUDGET + std::time::Duration::from_secs(2));
    let error = result.expect_err("a pattern past its step limit fails the search");
    assert!(error.0.contains("too much work"), "{error}");
}

/// Names for `soundex:` and `hex-to-number:`.
fn sound_tree() -> Index {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    for name in [
        "Davidson.txt",
        "david.txt",
        "Robert.doc",
        "Rupert.doc",
        "Rubin.doc",
        "0x1500.bin",
        "1F00.bin",
        "zz.bin",
        "300.bin",
    ] {
        b.push(name.as_bytes(), root, 1, 0, 0).unwrap();
    }
    b.build()
}

#[test]
fn search_parsing_modifiers_set_precedence_and_leave_operators_out() {
    let idx = tree();
    // OR before AND by default: (dog | cat) png.
    assert_eq!(names(&idx, "dog | cat png"), want(&["cat.png"]));
    // and-precedence: anywhere in the search makes it dog | (cat png); or-precedence: undoes the option.
    assert_eq!(names(&idx, "and-precedence: dog | cat png"), want(&["cat.png", "dog.jpeg"]));
    assert_eq!(names(&idx, "dog | cat png andprecedence:"), want(&["cat.png", "dog.jpeg"]));
    let tight = |o: &mut QueryOptions| o.and_over_or = true;
    assert_eq!(names_with(&idx, "dog | cat png", tight), want(&["cat.png", "dog.jpeg"]));
    assert_eq!(names_with(&idx, "or-precedence: dog | cat png", tight), want(&["cat.png"]));
    // Quoted, it is text, not a modifier.
    assert_eq!(names(&idx, "\"and-precedence:\" dog | cat png"), Vec::<String>::new());
    // no-!: the `!` is text: foo!bar.txt, where `!bar` alone excludes it.
    assert_eq!(names(&idx, "no-!:!bar"), want(&["foo!bar.txt"]));
    assert_eq!(names(&idx, "nonot:!bar"), want(&["foo!bar.txt"]));
    assert!(!names(&idx, "!bar").contains(&"foo!bar.txt".to_owned()));
    // The order terms are tried in and searching the current results change only the speed.
    // So do the filter and menu modifiers, which the window reads from a filter's search.
    for modifier in [
        "no-reorder:",
        "reorder:",
        "search-current-results:",
        "no-search-current-results:",
        "and-filter:",
        "or-filter:",
        "menu-break:",
        "menu-separator:",
    ] {
        assert_eq!(names(&idx, &format!("{modifier}cat png")), want(&["cat.png"]), "{modifier}");
        assert_eq!(names(&idx, &format!("{modifier} cat")), names(&idx, "cat"), "{modifier}");
    }
}

#[test]
fn comparisons_take_exact_values_negations_and_dash_ranges() {
    let idx = tree();
    // A bare value has its granularity (1kb is 1024 to 2047 bytes); == is exactly the value.
    assert_eq!(names(&idx, "size:1kb"), want(&["Report 2024.PDF", "lib.rs"]));
    assert_eq!(names(&idx, "size:==1kb"), Vec::<String>::new());
    assert_eq!(names(&idx, "size:==1500"), want(&["Report 2024.PDF"]));
    // !value is not the value at its granularity.
    let not = names(&idx, "file: size:!1kb");
    assert!(!not.contains(&"Report 2024.PDF".to_owned()) && !not.contains(&"lib.rs".to_owned()));
    assert!(not.contains(&"notes.txt".to_owned()) && not.contains(&"dog.jpeg".to_owned()));
    assert_eq!(not, names(&idx, "file: size:!=1kb"));
    // start-end is a range, inclusive at the end's granularity.
    assert_eq!(names(&idx, "size:1kb-3kb"), want(&["Report 2024.PDF", "dog.jpeg", "lib.rs"]));
    assert_eq!(names(&idx, "dm:2024-2025"), want(&["category.txt", "dog.jpeg"]));
    // A date with dashes is still one date.
    assert_eq!(names(&idx, "dm:2026-03-02"), want(&["Cat.JPG", "cat.png"]));
    assert!(idx.query("size:big-bigger", &opts()).is_err());
}

#[test]
fn regular_expression_match_functions_test_capture_groups() {
    let idx = tree();
    let both = r"regex:^(\w+)\.(\w+)$";
    assert_eq!(
        names(&idx, &format!("{both} regular-expression-match2:txt")),
        want(&["category.txt", "notes.txt", "old.txt", "Ärger.txt"])
    );
    assert_eq!(
        names(&idx, &format!("{both} regular-expression-match1:o")),
        want(&["category.txt", "dog.jpeg", "notes.txt", "old.txt"])
    );
    assert_eq!(
        names(&idx, &format!("{both} regularexpressionmatch1:o regular-expression-match2:txt")),
        want(&["category.txt", "notes.txt", "old.txt"])
    );
    // Group 0 is the whole match; wildcards and case work as in any text search.
    assert_eq!(names(&idx, &format!("{both} regular-expression-match0:cat.png")), want(&["cat.png"]));
    assert_eq!(names(&idx, &format!("{both} regular-expression-match2:j*g")), want(&["Cat.JPG", "dog.jpeg"]));
    assert_eq!(names(&idx, &format!("{both} case:regular-expression-match2:JPG")), want(&["Cat.JPG"]));
    // A group the expression does not have, or no expression at all, matches nothing.
    assert_eq!(names(&idx, &format!("{both} regular-expression-match3:t")), Vec::<String>::new());
    assert_eq!(names(&idx, "regular-expression-match1:t"), Vec::<String>::new());
}

#[test]
fn perceived_type_and_kind_come_from_the_extension() {
    let idx = tree();
    let pictures = want(&["Cat.JPG", "cat.png", "dog.jpeg"]);
    assert_eq!(names(&idx, "perceived-type:image"), pictures);
    assert_eq!(names(&idx, "kind:picture"), pictures);
    assert_eq!(names(&idx, "case:kind:Picture"), pictures);
    assert_eq!(names(&idx, "case:kind:picture"), Vec::<String>::new());
    assert_eq!(names(&idx, "perceived-type:document"), want(&["Report 2024.PDF"]));
    assert_eq!(names(&idx, "perceivedtype:text ext:rs"), want(&["lib.rs", "main.rs"]));
    // Text files are documents to Windows' kind.
    assert_eq!(names(&idx, "kind:document ext:pdf;rs"), want(&["Report 2024.PDF", "lib.rs", "main.rs"]));
    let folders = names(&idx, "kind:folder");
    assert!(folders.contains(&"pics".to_owned()) && !folders.contains(&"cat.png".to_owned()));
    assert_eq!(names(&idx, "perceived-type:folder"), folders);
    // No common type: a name without a known extension matches neither.
    assert!(!names(&idx, "kind:?*").contains(&"pipe|name".to_owned()));
}

#[test]
fn star_all_lets_a_star_match_separators() {
    let idx = tree();
    assert_eq!(names(&idx, "/home*.png"), Vec::<String>::new());
    assert_eq!(names(&idx, "star-all:/home*.png"), want(&["cat.png"]));
    assert_eq!(names(&idx, "starall:/home/*/cat.*"), want(&["Cat.JPG", "cat.png"]));
    assert_eq!(names(&idx, "nostarall:/home*.png"), Vec::<String>::new());
}

#[test]
fn no_highlight_terms_match_but_are_not_marked() {
    let idx = tree();
    assert_eq!(names(&idx, "no-highlight:notes"), want(&["notes.txt"]));
    assert_eq!(marked("txt no-highlight:notes", &opts(), "notes.txt", 0), "notes.*txt*");
}

#[test]
fn hex_to_number_compares_names_as_hexadecimal() {
    let idx = sound_tree();
    // 0x1500 is 5376 and 1F00 is 7936; zz is no number; 300 is 0x300 (768).
    assert_eq!(names(&idx, "hex-to-number:0x1000..0x2000"), want(&["0x1500.bin", "1F00.bin"]));
    assert_eq!(names(&idx, "hextonumber:>1500"), want(&["1F00.bin"]));
    assert_eq!(names(&idx, "hex-to-number:300"), want(&["300.bin"]));
    // A name is read up to its first non-hex character, so "Da" in David is 0xDA (218).
    assert_eq!(names(&idx, "hex-to-number:<0x400"), want(&["300.bin", "Davidson.txt", "david.txt"]));
    assert!(idx.query("hex-to-number:0xzz", &opts()).is_err());
}

// Measured against Everything 1.5a.
#[test]
fn pinyin_matches_chinese_characters_by_their_reading() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    for name in ["你好.txt", "你们好.txt", "中文文件.txt", "女人.txt", "nihao.txt", "绿色.txt"] {
        b.push(name.as_bytes(), root, 1, 0, 0).unwrap();
    }
    let idx = b.build();
    assert_eq!(names(&idx, "pinyin:nihao"), want(&["nihao.txt", "你好.txt"]));
    assert_eq!(names(&idx, "pinyin-quan:NIHAO"), want(&["nihao.txt", "你好.txt"]));
    assert_eq!(names(&idx, "pinyin:你hao"), want(&["nihao.txt", "你好.txt"]));
    assert_eq!(names(&idx, "pinyin-jian:nh"), want(&["你好.txt"]));
    assert_eq!(names(&idx, "pinyin-jian:zwwj"), want(&["中文文件.txt"]));
    assert_eq!(names(&idx, "pinyin:lu"), want(&["绿色.txt"]));
    // Wildcards and regex are not read under it.
    assert!(names(&idx, "pinyin:ni*").is_empty());
    assert!(names(&idx, "nihao").len() == 1 && names(&idx, "no-pinyin:nihao").len() == 1);
}

#[test]
fn soundex_matches_words_that_sound_alike() {
    assert_eq!(soundex(b"Robert", true), Some(*b"R163"));
    assert_eq!(soundex(b"Rupert", true), Some(*b"R163"));
    assert_eq!(soundex(b"Rubin", true), Some(*b"R150"));
    assert_eq!(soundex(b"Ashcraft", true), Some(*b"A261"));
    assert_eq!(soundex(b"Tymczak", true), Some(*b"T522"));
    assert_eq!(soundex(b"Pfister", true), Some(*b"P236"));
    assert_eq!(soundex(b"123", true), None);
    let idx = sound_tree();
    assert_eq!(names(&idx, "soundex:robert"), want(&["Robert.doc", "Rupert.doc"]));
    // The start of a word is matched: david (D130) is the start of Davidson (D132).
    assert_eq!(names(&idx, "soundex:david"), want(&["Davidson.txt", "david.txt"]));
    assert_eq!(names(&idx, "whole-words:soundex:david"), want(&["david.txt"]));
    assert!(idx.query("soundex:42", &opts()).is_err());
}

#[test]
fn and_over_or_binds_and_tighter() {
    let idx = tree();
    let tight = |o: &mut QueryOptions| o.and_over_or = true;
    // (cat png) OR jpg, not cat AND (png OR jpg).
    assert_eq!(names_with(&idx, "cat png | jpg", tight), want(&["Cat.JPG", "cat.png"]));
    assert_eq!(names_with(&idx, "cat png|jpg", tight), want(&["Cat.JPG", "cat.png"]));
    // Groups still group, and a plain search is unchanged.
    assert_eq!(names_with(&idx, "<cat png>|dog", tight), want(&["cat.png", "dog.jpeg"]));
    assert_eq!(names_with(&idx, "report pdf", tight), want(&["Report 2024.PDF"]));
    assert_eq!(names_with(&idx, "notes|old txt", tight), want(&["notes.txt", "old.txt"]));
    assert_eq!(names_with(&idx, "|cat png", tight), names(&idx, ""));
    assert_eq!(names_with(&idx, "cat png |", tight), names(&idx, ""));
}

#[test]
fn operator_words_are_only_operators_when_asked() {
    let idx = tree();
    let words = |o: &mut QueryOptions| o.operator_words = true;
    assert_eq!(
        names_with(&idx, "cat OR dog", words),
        want(&["Cat.JPG", "cat.png", "category.txt", "dog.jpeg"])
    );
    assert_eq!(names_with(&idx, "cat AND png", words), want(&["cat.png"]));
    assert_eq!(names_with(&idx, "cat NOT png ext:jpg;png;txt", words), want(&["Cat.JPG", "category.txt"]));
    // Quoted, or in lower case, or with the option off, they are words to look for.
    assert_eq!(names_with(&idx, "\"OR\"", words), names(&idx, "OR"));
    assert_eq!(names_with(&idx, "cat or dog", words), names(&idx, "cat or dog"));
    assert_eq!(names(&idx, "cat OR dog"), names_with(&idx, "cat OR dog", |_| {}));
    // Half-typed, as a `|` and a `!` are.
    assert_eq!(names_with(&idx, "OR cat", words), names(&idx, ""));
    assert_eq!(names_with(&idx, "cat OR", words), names(&idx, ""));
    assert_eq!(names_with(&idx, "cat NOT", words), want(&[]));
}

#[test]
fn wildcards_may_match_anywhere_when_asked() {
    let idx = tree();
    let anywhere = |o: &mut QueryOptions| o.wildcards_anywhere = true;
    assert_eq!(names_with(&idx, "ot*.t", anywhere), want(&["notes.txt"]));
    assert_eq!(names(&idx, "ot*.t"), want(&[]));
    assert_eq!(names_with(&idx, "cat.*", anywhere), want(&["Cat.JPG", "cat.png"]));
}

#[test]
fn quotes_and_entities_make_operators_plain_text() {
    let idx = tree();
    assert_eq!(names(&idx, "\"pipe|name\""), want(&["pipe|name"]));
    assert_eq!(names(&idx, "pipe&vert:name"), want(&["pipe|name"]));
    assert_eq!(names(&idx, "&excl:bar"), want(&["foo!bar.txt"]));
    assert_eq!(names(&idx, "\"x y\""), want(&["x y.txt"]));
    assert_eq!(names(&idx, "x&sp:y"), want(&["x y.txt"]));
    assert_eq!(names(&idx, "&#xC4:rger"), want(&["Ärger.txt"]));
    assert_eq!(names(&idx, "&#228:rger"), want(&["Ärger.txt"]));
    // Quotes keep a colon from being read as a function: `ext:` would otherwise apply.
    assert_eq!(names(&idx, "\"ext:jpg\""), want(&[]));
    assert_eq!(names(&idx, "path:\"/home/pics\" cat png"), want(&["cat.png"]));
}

#[test]
fn wildcards_match_whole_names() {
    let idx = tree();
    assert_eq!(
        names(&idx, "*.txt"),
        want(&["Ärger.txt", "category.txt", "foo!bar.txt", "notes.txt", "old.txt", "x y.txt"])
    );
    assert_eq!(names(&idx, "n*s.txt"), want(&["notes.txt"]));
    assert_eq!(names(&idx, "cat.*"), want(&["Cat.JPG", "cat.png"]));
    assert_eq!(names(&idx, "?og.jpeg"), want(&["dog.jpeg"]));
    assert_eq!(names(&idx, "*cat*"), want(&["Cat.JPG", "cat.png", "category.txt"]));
    assert_eq!(names(&idx, "a.b.?"), want(&["a.b.c"]));
    assert_eq!(names(&idx, "ca"), want(&["Cat.JPG", "cat.png", "category.txt"])); // no wildcard: substring
    // A wildcard in a name never crosses a folder; two stars do.
    assert_eq!(run(&idx, "/home/*.txt"), want(&[]));
    assert_eq!(run(&idx, "/home/*/notes.txt"), ["/home/Docs/notes.txt"]);
    assert_eq!(run(&idx, "/home/**.txt").len(), 4);
    assert_eq!(names(&idx, "nowildcards:*"), want(&[]));
    assert_eq!(names(&idx, "wildcards:path:/home/pics/*.png"), want(&["cat.png"]));
    assert_eq!(names(&idx, "stem:ca*"), want(&["Cat.JPG", "cat.png", "category.txt"]));
    assert_eq!(names(&idx, "stem:notes"), want(&["notes.txt"]));
    assert_eq!(names(&idx, "stem:txt"), want(&[]));
}

#[test]
fn starts_ends_punctuation_and_regex_flags() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    for name in [
        "foo bar.txt",
        "bar-foo.txt",
        "foobar.txt",
        "my_foo.txt",
        "The Foo.txt",
        "a.b.c",
        "x-y_z.txt",
        "xyz.txt",
    ] {
        b.push(name.as_bytes(), root, 1, 0, 0).unwrap();
    }
    let idx = b.build();
    let go = |q: &str| names(&idx, q);
    // prefix: starts a word; suffix: ends one; both: a whole word; startwith and endwith: the name itself.
    assert_eq!(
        go("prefix:foo"),
        want(&["The Foo.txt", "bar-foo.txt", "foo bar.txt", "foobar.txt", "my_foo.txt"])
    );
    assert_eq!(go("suffix:foo"), want(&["The Foo.txt", "bar-foo.txt", "foo bar.txt", "my_foo.txt"]));
    assert_eq!(go("prefix:suffix:foo"), want(&["The Foo.txt", "bar-foo.txt", "foo bar.txt", "my_foo.txt"]));
    assert_eq!(go("startwith:foo"), want(&["foo bar.txt", "foobar.txt"]));
    assert_eq!(go("endwith:.txt startwith:the"), want(&["The Foo.txt"]));
    assert_eq!(go("endwith:z.txt"), want(&["x-y_z.txt", "xyz.txt"]));
    assert_eq!(go("case:startwith:Foo"), want(&[]));
    assert_eq!(go("case:startwith:The"), want(&["The Foo.txt"]));
    // Punctuation and white-space left out of names and text.
    assert_eq!(go("ignore-punctuation:xyz"), want(&["x-y_z.txt", "xyz.txt"]));
    assert_eq!(go("ignore-whitespace:foobar"), want(&["foo bar.txt", "foobar.txt"]));
    assert_eq!(go("ignore-punctuation:ignore-whitespace:\"the foo\""), want(&["The Foo.txt"]));
    assert_eq!(go("ignore-punctuation:abc"), want(&["a.b.c"]));
    assert_eq!(go("xyz"), want(&["xyz.txt"]));
    // The wide forms are read, and the regular expression flags work.
    // `_` separates words since Everything 1.5, so `my_foo` matches a whole `foo`.
    assert_eq!(go("whole-words:foo"), want(&["The Foo.txt", "bar-foo.txt", "foo bar.txt", "my_foo.txt"]));
    assert_eq!(go("regex:^foo.bar"), want(&["foo bar.txt"]));
    assert_eq!(go("regex:ungreedy:^.*?o"), go("regex:^.*?o"));
    assert_eq!(go("regex:dotall:multiline:^foo"), want(&["foo bar.txt", "foobar.txt"]));
}

#[test]
fn whole_words_break_at_the_characters_everything_breaks_at() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    let mut add = |name: &str| b.push(name.as_bytes(), root, 1, 0, 0).unwrap();
    for name in [
        "foo",
        "_foo_",
        "foo_",
        "_foo",
        "my_foo.txt",
        "x-foo-x",
        "x.foo.x",
        "x foo x",
        "!foo!",
        "+foo+",
        "~foo~",
        "x·foo·x", // U+00B7, punctuation
        "x©foo©x", // U+00A9, a symbol
        "x€foo€x", // U+20AC, a currency symbol
        // Not a whole word: a letter, a digit or the start of a longer word on either side.
        "xfoo",
        "foox",
        "foobar",
        "x0foo",
        "foo0x",
        "xéfooéx",
        "x日foo日x",
        // Everything's table stops at the BMP, so a character outside it counts as part of the word,
        // and the same goes for format characters, private-use characters and the C1 controls.
        "x😀foo😀x",
        "x\u{200B}foo\u{200B}x",
        "x\u{E000}foo\u{E000}x",
        "x\u{0085}foo\u{0085}x",
    ] {
        add(name);
    }
    let idx = b.build();
    let go = |q: &str| names(&idx, q);
    // Measured against Everything 1.5.0.1404a: `_`, punctuation, symbols and white space separate
    // words; letters, digits and (what its BMP table does not hold) emoji do not. Everything also
    // drops diacritics first, so a combining accent is not a separator there either, which this
    // test cannot express without a name whose accent makes a difference.
    assert_eq!(
        go("wholewords:foo"),
        want(&[
            "foo",
            "_foo_",
            "foo_",
            "_foo",
            "my_foo.txt",
            "x-foo-x",
            "x.foo.x",
            "x foo x",
            "!foo!",
            "+foo+",
            "~foo~",
            "x·foo·x",
            "x©foo©x",
            "x€foo€x",
        ])
    );
    assert_eq!(go("ww:foo").len(), 14);
    // Case is ignored unless `case:` asks for it.
    assert!(go("wholewords:FOO").contains(&"foo".to_owned()));
    assert_eq!(go("case:wholewords:FOO"), want(&[]));
}

#[test]
fn narrowing_whole_words_loses_no_name() {
    let texts = [
        "mask",
        "MASK",
        "maſk",
        "mas\u{212A}",
        "mask é",
        "émask",
        "Éa mask",
        "a_mask_é",
        "maskx",
        "m\u{301}ask",
        "é",
        "É mask É",
        "ma sk",
        "MaſK.é.txt",
    ];
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    for name in texts {
        b.push(name.as_bytes(), root, 1, 0, 0).unwrap();
    }
    b.push(b"mask \xFF", root, 1, 0, 0).unwrap();
    let idx = b.build();
    for before in ["", "case:", "diacritics:", "case:diacritics:"] {
        for word in ["mask", "MASK", "k", "é", "É", "mask é", "\u{212A}", "ſ"] {
            // The same expression over whole paths is not narrowed; a separator ends a word there too.
            let narrowed = idx.query(&format!("{before}ww:\"{word}\""), &opts()).unwrap();
            let whole = idx.query(&format!("{before}path:ww:\"{word}\""), &opts()).unwrap();
            assert_eq!(narrowed, whole, "{before}{word}");
        }
    }
}

#[test]
fn whole_words_drop_accents_first_unless_they_count() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    for name in ["café menu.txt", "abc\u{0301}def.txt", "abc-def.txt", "Ärger.txt"] {
        b.push(name.as_bytes(), root, 1, 0, 0).unwrap();
    }
    let idx = b.build();
    let go = |q: &str| names(&idx, q);
    // Everything drops the marks before it looks for words: the mark between `abc` and `def` joins them.
    assert_eq!(go("wholewords:cafe"), want(&["café menu.txt"]));
    assert_eq!(go("wholewords:café"), want(&["café menu.txt"]));
    assert_eq!(go("wholewords:abcdef"), want(&["abc\u{0301}def.txt"]));
    assert_eq!(go("wholewords:abc"), want(&["abc-def.txt"]));
    assert_eq!(go("wholewords:arger"), want(&["Ärger.txt"]));
    // With accents counting, the name is searched as it is written.
    assert_eq!(go("diacritics:wholewords:cafe"), want(&[]));
    assert_eq!(go("diacritics:wholewords:café"), want(&["café menu.txt"]));
}

#[test]
fn accents_are_ignored_unless_diacritics_are_asked_for() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    for name in ["café.txt", "cafe.txt", "CAFÉ-2.txt", "Ärger.txt", "naïve résumé.doc", "straße.txt"] {
        b.push(name.as_bytes(), root, 1, 0, 0).unwrap();
    }
    let idx = b.build();
    let go = |q: &str| names(&idx, q);
    // By default an unaccented query finds accented names and the other way round, in any case.
    assert_eq!(go("cafe"), want(&["CAFÉ-2.txt", "cafe.txt", "café.txt"]));
    assert_eq!(go("café"), want(&["CAFÉ-2.txt", "cafe.txt", "café.txt"]));
    assert_eq!(go("arger"), want(&["Ärger.txt"]));
    assert_eq!(go("naive resume"), want(&["naïve résumé.doc"]));
    assert_eq!(go("wfn:cafe.txt"), want(&["cafe.txt", "café.txt"]));
    assert_eq!(go("caf*.txt"), want(&["CAFÉ-2.txt", "cafe.txt", "café.txt"]));
    assert_eq!(go("path:/cafe.txt"), want(&["cafe.txt", "café.txt"]));
    // `diacritics:` keeps the accents but not the case; `case:` keeps the case but not the accents, as Everything
    // does unless both are asked for.
    assert_eq!(go("diacritics:café"), want(&["CAFÉ-2.txt", "café.txt"]));
    assert_eq!(go("diacritics:cafe"), want(&["cafe.txt"]));
    assert_eq!(go("diacritics:wfn:café.txt"), want(&["café.txt"]));
    assert_eq!(go("diacritics:caf?.txt"), want(&["cafe.txt", "café.txt"]));
    assert_eq!(go("diacritics:path:/café.txt"), want(&["café.txt"]));
    assert_eq!(go("diacritics:café nodiacritics:2"), want(&["CAFÉ-2.txt"]));
    assert_eq!(go("case:café"), want(&["cafe.txt", "café.txt"]));
    assert_eq!(go("case:cafe"), want(&["cafe.txt", "café.txt"]));
    assert_eq!(go("case:CAFÉ"), want(&["CAFÉ-2.txt"]));
    assert_eq!(go("case:CAFE"), want(&["CAFÉ-2.txt"]));
    assert_eq!(go("case:diacritics:café"), want(&["café.txt"]));
    assert_eq!(go("case:caf*.txt"), want(&["cafe.txt", "café.txt"]));
    assert_eq!(go("case:ww:*.txt"), want(&["CAFÉ-2.txt", "cafe.txt", "café.txt", "straße.txt", "Ärger.txt"]));
    // A regular expression sees names as written.
    assert_eq!(go("regex:^caf.\\.txt$"), want(&["cafe.txt", "café.txt"]));
    assert_eq!(go("regex:^cafe"), want(&["cafe.txt"]));
}

#[test]
fn name_length_can_include_the_path() {
    let idx = tree();
    assert_eq!(names(&idx, "path:len:20"), want(&["notes.txt", "Ärger.txt"]));
    assert!(names(&idx, "len:20").is_empty());
    assert_eq!(names(&idx, "path:len:>18 ext:txt"), want(&["category.txt", "notes.txt", "Ärger.txt"]));
}

#[test]
fn native_search_menu_prefixes() {
    let idx = tree();
    assert_eq!(
        names(&idx, "location:/home/Docs"),
        want(&["Report 2024.PDF", "category.txt", "notes.txt", "old.txt", "Ärger.txt"])
    );
    assert_eq!(names(&idx, "location:src"), want(&[".hidden", "a.b.c", "lib.rs", "main.rs"]));
    assert!(names(&idx, "location:notes.txt").is_empty());
    assert_eq!(
        names(&idx, "regex:location:.*Docs$"),
        want(&["Report 2024.PDF", "category.txt", "notes.txt", "old.txt", "Ärger.txt"])
    );
    assert_eq!(names(&idx, "nopunc:foobar"), want(&["foo!bar.txt"]));
    assert_eq!(names(&idx, "nows:xy"), want(&["x y.txt"]));
    assert_eq!(
        names(&idx, "nopunc:location:homeDocs"),
        want(&["Report 2024.PDF", "category.txt", "notes.txt", "old.txt", "Ärger.txt"])
    );
}

#[test]
fn filelist_filename_and_full_path_belong_to_the_list_searched() {
    let idx = tree();
    // Not in a file list: nothing belongs to one.
    assert!(names(&idx, "filelist-filename:my").is_empty());
    let with = QueryOptions { file_list: Some("C:\\lists\\My List.efu".into()), ..opts() };
    let count = |q: &str| idx.query(q, &with).unwrap_or_else(|e| panic!("{q}: {e}")).len();
    let all = count("");
    assert_eq!(count("filelist-filename:\"my list\""), all);
    assert_eq!(count("filelist-filename:MY"), all);
    assert_eq!(count("file-list-name:MY"), all);
    assert_eq!(count("filelist-filename:lists"), 0); // only the name, not the folder
    assert_eq!(count("filelist-full-path:c:/lists/my"), all);
    assert_eq!(count("filelist-full-path:other"), 0);
    assert_eq!(count("filelist-filename:my ext:txt"), count("ext:txt"));
}

#[test]
fn filelist_matches_whole_names_and_whole_paths() {
    let idx = tree();
    // Whole names, any of several, case-insensitive; `cat` alone is not `cat.png`.
    assert_eq!(names(&idx, "filelist:notes.txt;CAT.PNG"), want(&["cat.png", "notes.txt"]));
    assert_eq!(names(&idx, "filelist:cat"), want(&[]));
    // A separator makes it a whole path; both slash kinds; folders by their path.
    assert_eq!(run(&idx, "filelist:/home/Docs/notes.txt;/home/pics"), ["/home/Docs/notes.txt", "/home/pics"]);
    assert_eq!(run(&idx, "filelist:\\home\\src\\main.rs"), ["/home/src/main.rs"]);
    // Wildcards, and quotes keep a `;` and spaces inside a name.
    assert_eq!(names(&idx, "filelist:*.rs;dog.*"), want(&["dog.jpeg", "lib.rs", "main.rs"]));
    assert_eq!(names(&idx, "filelist:\"x y.txt\";\"foo!bar.txt\""), want(&["foo!bar.txt", "x y.txt"]));
    assert_eq!(names(&idx, "filelist:\"a;b.txt\""), want(&[]));
    // Combined with other terms; an empty list matches everything, like an empty term.
    assert_eq!(names(&idx, "filelist:notes.txt;old.txt size:>1000"), want(&["old.txt"]));
}

#[test]
fn modifiers() {
    let idx = tree();
    assert_eq!(names(&idx, "case:cat"), want(&["cat.png", "category.txt"]));
    assert_eq!(names(&idx, "case:Cat"), want(&["Cat.JPG"]));
    assert_eq!(names(&idx, "case:*.PDF"), want(&["Report 2024.PDF"]));
    assert_eq!(names(&idx, "nocase:CAT png"), want(&["cat.png"]));
    assert_eq!(names(&idx, "wfn:cat.png"), want(&["cat.png"]));
    assert_eq!(names(&idx, "wholefilename:CAT.PNG"), want(&["cat.png"]));
    assert_eq!(names(&idx, "ww:cat"), want(&["Cat.JPG", "cat.png"])); // not "category"
    assert_eq!(names(&idx, "regex:^c.t\\."), want(&["Cat.JPG", "cat.png"])); // case-insensitive unless asked
    assert_eq!(names(&idx, "case:regex:^c.t\\."), want(&["cat.png"]));
    assert_eq!(names(&idx, "regex:\\d{4}"), want(&["Report 2024.PDF"]));
    assert_eq!(names(&idx, "regex:^ärger"), want(&["Ärger.txt"]));
    assert_eq!(names(&idx, "case:regex:^C"), want(&["Cat.JPG"]));
    assert_eq!(names(&idx, "case:ext:JPG"), want(&["Cat.JPG"]));
    assert_eq!(names(&idx, "case:ext:jpg"), want(&[]));
    // `path:` as a modifier matches the full path.
    assert_eq!(names(&idx, "path:pics cat"), want(&["Cat.JPG", "cat.png"]));
    assert_eq!(names(&idx, "nopath:home"), want(&["home"])); // the folder is called home
    assert_eq!(names(&idx, "nopath:pics"), want(&["pics"]));
    // With match path on by default, names are looked for in the whole path.
    let o = QueryOptions { match_path: true, ..opts() };
    let hits = idx.query("pics", &o).unwrap();
    assert_eq!(hits.len(), 4);
    assert_eq!(idx.query("nopath:pics", &o).unwrap().len(), 1);
}

/// Rows of the feature matrix that had no check of what they do: the `no-` forms of the matching
/// modifiers, the regular expression flags and syntax, the entities, the type macros, and the date
/// parts of the modified and accessed dates.
#[test]
fn modifier_forms_regex_syntax_entities_macros_and_date_parts() {
    // The `no-` forms turn off an option that is on for the whole search.
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    for name in ["foo bar.txt", "foobar.txt", "my_foo.txt", "xfoox.txt", "x-y_z.txt", "xyz.txt"] {
        b.push(name.as_bytes(), root, 1, 0, 0).unwrap();
    }
    let idx = b.build();
    let on = |o: &mut QueryOptions| {
        (o.prefix, o.suffix, o.whole_word) = (false, false, false);
        (o.ignore_punctuation, o.ignore_whitespace) = (false, false);
    };
    let with = |q: &str, f: &dyn Fn(&mut QueryOptions)| {
        names_with(&idx, q, |o| {
            on(o);
            f(o);
        })
    };
    let plain = |q: &str| with(q, &|_| {});
    assert_ne!(with("foo", &|o| o.prefix = true), plain("foo"));
    assert_eq!(with("no-prefix:foo", &|o| o.prefix = true), plain("foo"));
    assert_ne!(with("foo", &|o| o.suffix = true), plain("foo"));
    assert_eq!(with("no-suffix:foo", &|o| o.suffix = true), plain("foo"));
    assert_ne!(with("foo", &|o| o.whole_word = true), plain("foo"));
    assert_eq!(with("no-whole-words:foo", &|o| o.whole_word = true), plain("foo"));
    assert_eq!(with("xyz", &|o| o.ignore_punctuation = true), want(&["x-y_z.txt", "xyz.txt"]));
    assert_eq!(with("no-ignore-punctuation:xyz", &|o| o.ignore_punctuation = true), want(&["xyz.txt"]));
    assert_eq!(with("foobar", &|o| o.ignore_whitespace = true), want(&["foo bar.txt", "foobar.txt"]));
    assert_eq!(with("no-ignore-whitespace:foobar", &|o| o.ignore_whitespace = true), want(&["foobar.txt"]));

    // Regular expression flags and syntax. A name may hold a line break here, which shows `.` and `^`.
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    for name in ["a", "ab", "abb", "abbb", "ac", "a1", "x\ny"] {
        b.push(name.as_bytes(), root, 1, 0, 0).unwrap();
    }
    let idx = b.build();
    let go = |q: &str| names(&idx, q);
    assert_eq!(go("regex:^x.y$"), want(&[]));
    assert_eq!(go("regex:dot-all:^x.y$"), want(&["x\ny"]));
    assert_eq!(go("regex:^y"), want(&[]));
    assert_eq!(go("regex:multi-line:^y"), want(&["x\ny"]));
    assert_eq!(go("regex:^a[bc]$"), want(&["ab", "ac"]));
    assert_eq!(go("regex:^a[^b]$"), want(&["a1", "ac"]));
    assert_eq!(go("regex:^a[a-z]$"), want(&["ab", "ac"]));
    assert_eq!(go("case:regex:^[a-zA-Z][0-9]$"), want(&["a1"]));
    assert_eq!(go("regex:^ab?$"), want(&["a", "ab"]));
    assert_eq!(go("regex:^ab+$"), want(&["ab", "abb", "abbb"]));
    assert_eq!(go("regex:^ab{2,}$"), want(&["abb", "abbb"]));
    assert_eq!(go("regex:^ab{1,2}$"), want(&["ab", "abb"]));

    // Entities for the characters that are search syntax, and the type macros.
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    for name in ["a<b", "c>d", "say \"hi\"", "song.mp3", "film.mkv", "setup.exe", "pack.zip", "note.txt"] {
        b.push(name.as_bytes(), root, 1, 0, 0).unwrap();
    }
    let idx = b.build();
    assert_eq!(names(&idx, "a&lt:b"), want(&["a<b"]));
    assert_eq!(names(&idx, "c&gt:d"), want(&["c>d"]));
    assert_eq!(names(&idx, "&quot:hi&quot:"), want(&["say \"hi\""]));
    assert_eq!(names(&idx, "audio:"), want(&["song.mp3"]));
    assert_eq!(names(&idx, "video:"), want(&["film.mkv"]));
    assert_eq!(names(&idx, "exe:"), want(&["setup.exe"]));
    assert_eq!(names(&idx, "zip:"), want(&["pack.zip"]));

    // The parts of the date modified (the tree's dates) and of the date accessed.
    let idx = tree();
    assert_eq!(names(&idx, "size:=1500"), want(&["Report 2024.PDF"]));
    assert_eq!(names(&idx, "date-modified-year:2020"), want(&["old.txt"]));
    assert_eq!(names(&idx, "date-modified-month:may"), want(&["old.txt"]));
    assert_eq!(names(&idx, "date-modified-day:17"), want(&["old.txt"]));
    assert_eq!(names(&idx, "date-modified-day-of-week:sunday"), want(&[".hidden", "a.b.c", "old.txt"]));
    assert_eq!(names(&idx, "date-modified-hour:9"), want(&["Report 2024.PDF"]));
    assert_eq!(names(&idx, "date-modified-time:23:00"), want(&["category.txt"]));
    assert_eq!(
        names(&idx, "date-modified-date:2026-11-13"),
        want(&["foo!bar.txt", "notes.txt", "pipe|name", "x y.txt"])
    );
    assert_eq!(names(&idx, "name-length:5"), want(&["a.b.c"]));
    assert_eq!(names(&idx, "name-length:3"), want(&["src", "tmp"]));
    assert_eq!(run(&idx, "ancestor:/home/pics"), run(&idx, "infolder:/home/pics"));
    assert_eq!(names(&idx, "ancestor:/home/pics").len(), 3);
    assert_eq!(names(&idx, "child-file:notes.txt"), want(&["Docs"]));
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    let stamps = crate::Stamps {
        created: unix_to_filetime(1_551_520_800, 0), // 2019-03-02 10:00, a Saturday
        accessed: unix_to_filetime(1_592_231_400, 0), // 2020-06-15 14:30, a Monday
        ..Default::default()
    };
    b.push_full(b"a.txt", root, 1, 0, 0, Perm { uid: 0, gid: 0, mode: 0o644 }, stamps).unwrap();
    b.push(b"b.txt", root, 1, 0, 0).unwrap();
    let idx = b.build();
    assert_eq!(names(&idx, "date-created-date:2019-03-02"), want(&["a.txt"]));
    assert_eq!(names(&idx, "date-accessed-date:2020-06-15"), want(&["a.txt"]));
    assert_eq!(names(&idx, "date-accessed-year:2020"), want(&["a.txt"]));
    assert_eq!(names(&idx, "date-accessed-month:6"), want(&["a.txt"]));
    assert_eq!(names(&idx, "date-accessed-day:15"), want(&["a.txt"]));
    assert_eq!(names(&idx, "date-accessed-day-of-week:monday"), want(&["a.txt"]));
    assert_eq!(names(&idx, "date-accessed-hour:14"), want(&["a.txt"]));
    assert_eq!(names(&idx, "date-accessed-time:14:30"), want(&["a.txt"]));
}

#[test]
fn date_words_and_orders_as_everything_reads_them() {
    // Measured against Everything 1.5a on 2026-12-09, with a dd/MM/yyyy locale.
    const NOW: i64 = 1_796_810_400; // 2026-12-09 10:00 UTC
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    for (name, unix) in [
        ("d2", NOW - 2 * 86_400),
        ("d9", NOW - 9 * 86_400),
        ("d400", NOW - 400 * 86_400),
        ("future", NOW + 30 * 86_400),
        ("y1970", 13_478_400),     // 1970-06-06
        ("y2026b", 1_773_619_199), // 2026-03-15 23:59:59
    ] {
        b.push(name.as_bytes(), root, 1, unix_to_filetime(unix, 0), 0).unwrap();
    }
    let idx = b.build();
    let run = |q: &str, day_first: bool| {
        let o = QueryOptions { now_unix: NOW, day_first, ..opts() };
        let mut got: Vec<String> = idx
            .query(q, &o)
            .unwrap()
            .into_iter()
            .map(|id| String::from_utf8_lossy(idx.name(id)).into_owned())
            .collect();
        got.sort();
        got
    };
    // An age has no end, `past` is `last`, and `<` and `>` compare ages.
    assert_eq!(run("dm:lastweek", false), ["d2", "future"]);
    assert_eq!(run("dm:past3days", false), ["d2", "future"]);
    assert_eq!(run("file: dm:>lastweek", false), ["d400", "d9", "y1970", "y2026b"]);
    assert_eq!(run("dm:<lastyear", false), ["d2", "d9", "future", "y2026b"]);
    // Two-digit years in Windows' window; the day first where the locale writes it first.
    assert_eq!(run("dm:70", false), ["y1970"]);
    assert!(run("dm:69", false).is_empty());
    assert_eq!(run("dm:15/03/2026", true), ["y2026b"]);
    assert_eq!(run("dm:15.3.26", true), ["y2026b"]);
    assert_eq!(run("dm:3/15/2026", false), ["y2026b"]);
    assert!(idx.query("dm:3/15/2026", &QueryOptions { day_first: true, ..opts() }).is_err());
    // A range written backwards is the same range.
    assert_eq!(run("dm:2026-03-16..2026-03-15", false), ["y2026b"]);
}

#[test]
fn iso_dates_with_stars_compare_the_fields_after_them() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    for (name, unix) in [
        ("a.txt", 1_551_520_800), // 2019-03-02 10:00
        ("b.txt", 1_581_759_000), // 2020-02-15 09:30
        ("c.txt", 1_612_375_200), // 2021-02-03 18:00
    ] {
        let stamps = crate::Stamps { created: unix_to_filetime(unix, 0), ..Default::default() };
        b.push_full(name.as_bytes(), root, 1, 0, 0, Perm { uid: 0, gid: 0, mode: 0o644 }, stamps).unwrap();
    }
    let idx = b.build();
    // The manual's examples: February of any year, and between 9:00 and 17:00 on any day.
    assert_eq!(names(&idx, "dc:*-02"), want(&["b.txt", "c.txt"]));
    assert_eq!(names(&idx, "dc:*-*-*T9:00..*-*-*T17:00"), want(&["a.txt", "b.txt"]));
    assert_eq!(names(&idx, "dc:*-03-02"), want(&["a.txt"]));
    assert_eq!(names(&idx, "dc:*-*-02"), want(&["a.txt"]));
    assert_eq!(names(&idx, "dc:*-*-*T18"), want(&["c.txt"]));
    assert_eq!(names(&idx, "dc:*-02-15T09:30"), want(&["b.txt"]));
    // Compared as month, then day, then time: after February, and before the 10th of any month.
    assert_eq!(names(&idx, "dc:>*-02"), want(&["a.txt"]));
    assert_eq!(names(&idx, "dc:<*-*-10"), want(&["a.txt", "c.txt"]));
    assert_eq!(names(&idx, "!dc:*-02"), want(&["", "a.txt"])); // the root has no date
    // A star after a fixed field is any value of that field, as in Everything 1.5a.
    assert_eq!(names(&idx, "dc:2020-*-15"), want(&["b.txt"]));
    assert_eq!(names(&idx, "dc:*-02-*"), want(&["b.txt", "c.txt"]));
    assert_eq!(names(&idx, "dc:2021-*"), want(&["c.txt"]));
    assert_eq!(names(&idx, "dc:2019-*-*T10"), want(&["a.txt"]));
    assert!(idx.query("dc:*-13", &opts()).is_err());
    assert!(idx.query("dc:*-*T10", &opts()).is_err());
}

#[test]
fn slashes_and_backslashes_are_alike_and_repeats_count_once() {
    let idx = tree();
    let plain = run(&idx, "home/docs/notes");
    assert_eq!(plain, ["/home/Docs/notes.txt"]);
    for q in ["home\\docs\\notes", "home//docs//notes", "home\\\\docs\\\\notes", "home/\\docs\\/notes"] {
        assert_eq!(run(&idx, q), plain, "{q}");
    }
    // Two separators at the start: on Windows that is a network path (`\\server\share`), not this one.
    #[cfg(unix)]
    assert_eq!(run(&idx, "/\\home///docs\\notes"), plain);
    // One separator at the end, of either kind, leaves out the folder itself; more of them change nothing.
    let inside = run(&idx, "/home/docs/");
    assert!(!inside.is_empty() && !inside.contains(&"/home/Docs".to_owned()));
    assert!(run(&idx, "/home/docs").contains(&"/home/Docs".to_owned()));
    for q in ["/home/docs\\", "/home/docs//", "/home/docs\\\\", "/home/docs/\\/\\", "\\home\\docs\\"] {
        assert_eq!(run(&idx, q), inside, "{q}");
    }
    assert_eq!(run(&idx, "parent:\\home\\\\docs\\").len(), 5);
    // A regular expression keeps its backslashes.
    assert_eq!(run(&idx, "regex:\\d{4}"), ["/home/Docs/Report 2024.PDF"]);
}

/// A path is found by its last name, and that finds what a look at every path does.
#[test]
fn a_path_found_by_its_name_is_what_every_path_says() {
    let idx = tree();
    let paths: Vec<String> = (0..idx.len() as u32).map(|id| idx.path_lossy(id).replace('\\', "/")).collect();
    for case in [false, true] {
        for path in &paths {
            // Every piece of it that has a folder in it, from any place on.
            for from in path.char_indices().map(|(at, _)| at) {
                for to in (from + 1..=path.len()).filter(|&to| path.is_char_boundary(to)) {
                    let piece = &path[from..to];
                    if !piece.contains('/') || piece == "/" {
                        continue;
                    }
                    let text_of = |s: &str| if case { s.as_bytes().to_vec() } else { fold(s.as_bytes()) };
                    let wanted = text_of(piece);
                    let has = |p: &str| text_of(p).windows(wanted.len()).any(|part| part == wanted);
                    let mut expected: Vec<&String> = paths.iter().filter(|p| has(p)).collect();
                    expected.sort();
                    let text = format!("{}path:\"{piece}\"", if case { "diacritics:case:" } else { "" });
                    let mut found = run(&idx, &text);
                    found.sort();
                    assert_eq!(found.iter().collect::<Vec<_>>(), expected, "{text}");
                }
            }
        }
    }
}

#[test]
fn paths_and_folders() {
    let idx = tree();
    assert_eq!(run(&idx, "/HOME/docs/notes"), ["/home/Docs/notes.txt"]);
    assert_eq!(run(&idx, "case:/home/docs"), want(&[]));
    assert_eq!(run(&idx, "case:/home/Docs/notes").len(), 1);
    assert_eq!(run(&idx, "parent:/home/docs").len(), 5);
    assert_eq!(run(&idx, "parent:/home/docs/").len(), 5);
    assert_eq!(run(&idx, "parent:/tmp"), ["/tmp/foo!bar.txt", "/tmp/pipe|name", "/tmp/x y.txt"]);
    assert_eq!(run(&idx, "parent:/"), ["/home", "/tmp"]);
    assert_eq!(run(&idx, "parent:/nowhere"), want(&[]));
    assert_eq!(
        run(&idx, "infolder:/home/pics"),
        ["/home/pics/Cat.JPG", "/home/pics/cat.png", "/home/pics/dog.jpeg"]
    );
    assert_eq!(run(&idx, "infolder:/home").len(), 15);
    assert_eq!(run(&idx, "infolder:/home/docs ext:pdf"), ["/home/Docs/Report 2024.PDF"]);
    assert_eq!(names(&idx, "folder:"), want(&["", "Docs", "home", "pics", "src", "tmp"]));
    assert_eq!(names(&idx, "folders: !<home|src|tmp|pics>"), want(&["", "Docs"]));
    assert_eq!(names(&idx, "file: a.b"), want(&["a.b.c"]));
    assert_eq!(names(&idx, "!file: o"), want(&["Docs", "home"]));
    assert_eq!(names(&idx, "depth:0"), want(&[""]));
    assert_eq!(names(&idx, "depth:1"), want(&["home", "tmp"]));
    assert_eq!(names(&idx, "parents:>=3 notes"), want(&["notes.txt"]));
    assert_eq!(run(&idx, "depth:2 folder:"), ["/home/Docs", "/home/pics", "/home/src"]);
}

#[test]
fn a_folder_made_again_is_found_by_its_path() {
    let idx = tree();
    let (idx, _) = idx.apply(&[Change::Remove { path: b"/home/pics".to_vec() }]);
    assert_eq!(run(&idx, "parent:/home/pics"), want(&[]));
    let new = |path: &[u8], flags| Change::Upsert {
        path: path.to_vec(),
        size: 1,
        mtime: 1,
        flags,
        perm: Perm { uid: 0, gid: 0, mode: 0o755 },
        stamps: Stamps::default(),
    };
    let (idx, _) = idx.apply(&[new(b"/home/pics", FLAG_DIR), new(b"/home/pics/new.png", 0)]);
    for text in ["parent:/home/pics", "infolder:/home/pics", "/home/pics/ file:"] {
        assert_eq!(run(&idx, text), ["/home/pics/new.png"], "{text}");
    }
}

#[test]
fn a_search_is_followed_while_its_dates_stand_still() {
    let idx = tree();
    let follows = |text: &str, later: i64| {
        let now = QueryOptions { now_unix: NOW + later, ..opts() };
        idx.follows(text, &now, NOW).is_some()
    };
    for text in
        ["dm:today", "dm:2026", "a size:>1kb", "childcount:1 | empty:", "!dm:yesterday", "runcount:>1"]
    {
        assert!(follows(text, 60), "{text}");
    }
    assert!(!follows("dm:today", 86_400));
    assert!(!follows("dm:last5mins", 60));
    for text in ["descendantcount:1", "dupe:", "sibling:a", "a exists:b", "title:a", "content:a", "a count:2"]
    {
        assert!(!follows(text, 0), "{text}");
    }
}

#[test]
fn extension_size_length() {
    let idx = tree();
    assert_eq!(names(&idx, "ext:jpg;png"), want(&["Cat.JPG", "cat.png"]));
    assert_eq!(names(&idx, "ext:JPG"), want(&["Cat.JPG"]));
    assert_eq!(names(&idx, "ext:pe"), want(&[])); // exact, not contains
    assert_eq!(names(&idx, "extension:pe"), want(&["dog.jpeg"])); // contains
    assert_eq!(names(&idx, "ext:c"), want(&["a.b.c"]));
    assert_eq!(names(&idx, "ext:hidden"), want(&[".hidden"]));
    assert_eq!(names(&idx, "image:"), want(&["Cat.JPG", "cat.png", "dog.jpeg"]));
    assert_eq!(
        names(&idx, "doc:"),
        want(&[
            "Report 2024.PDF",
            "Ärger.txt",
            "a.b.c",
            "category.txt",
            "foo!bar.txt",
            "notes.txt",
            "old.txt",
            "x y.txt"
        ])
    );
    assert_eq!(names(&idx, "audio:|video:"), want(&[]));
    assert_eq!(names(&idx, "size:>1mb"), want(&["Cat.JPG", "old.txt"]));
    assert_eq!(names(&idx, "size:>=2mb size:<4mb"), want(&["Cat.JPG"]));
    assert_eq!(names(&idx, "size:1000..2000"), want(&["Report 2024.PDF", "lib.rs"]));
    assert_eq!(names(&idx, "size:4kb"), want(&["cat.png"]));
    assert_eq!(names(&idx, "size:0"), want(&["category.txt"]));
    assert_eq!(names(&idx, "size:empty"), want(&["category.txt"]));
    assert_eq!(names(&idx, "size:<=3 file:"), want(&[".hidden", "foo!bar.txt", "pipe|name", "category.txt"]));
    assert_eq!(names(&idx, "size:!=0 size:<5"), want(&[".hidden", "foo!bar.txt", "pipe|name", "x y.txt"]));
    assert_eq!(names(&idx, "size:..9 ext:c"), want(&["a.b.c"]));
    assert_eq!(names(&idx, "size:1500"), want(&["Report 2024.PDF"]));
    // Folders have no size to compare.
    assert!(!names(&idx, "size:>=0").contains(&"home".to_owned()));
    assert_eq!(names(&idx, "len:>14"), want(&["Report 2024.PDF"]));
    assert_eq!(names(&idx, "len:5 file:"), want(&["a.b.c"]));
    assert_eq!(names(&idx, "len:6 ext:rs"), want(&["lib.rs"]));
    assert_eq!(names(&idx, "len:5 doc:"), want(&["a.b.c"]));
    // Length counts letters, not bytes: "Ärger.txt" is nine.
    assert_eq!(names(&idx, "len:9 ext:txt"), want(&["Ärger.txt", "notes.txt"]));
}

#[test]
fn dates() {
    let idx = tree();
    assert_eq!(names(&idx, "dm:today"), want(&["foo!bar.txt", "notes.txt", "pipe|name", "x y.txt"]));
    assert_eq!(names(&idx, "dm:yesterday"), want(&["Report 2024.PDF"]));
    assert_eq!(names(&idx, "date-modified:2026-03"), want(&["Cat.JPG", "cat.png"]));
    assert_eq!(names(&idx, "dm:2026-03-02 ext:png"), want(&["cat.png"]));
    assert_eq!(names(&idx, "dm:2026-03-03"), want(&[]));
    assert_eq!(names(&idx, "dm:20260302 ext:png"), want(&["cat.png"]));
    assert_eq!(names(&idx, "dm:2026/03/02 ext:jpg"), want(&["Cat.JPG"]));
    assert_eq!(names(&idx, "dm:2020"), want(&["old.txt"]));
    assert_eq!(names(&idx, "dm:2025"), want(&["category.txt"]));
    assert_eq!(names(&idx, "dm:2024"), want(&["dog.jpeg"]));
    assert_eq!(names(&idx, "dm:>=2026-11-10 ext:rs"), want(&["lib.rs", "main.rs"]));
    assert_eq!(names(&idx, "dm:>2026-11-10 ext:rs"), want(&[])); // after the whole day
    assert_eq!(names(&idx, "dm:<2021 file:"), want(&["old.txt"]));
    assert_eq!(names(&idx, "dm:2025..2026-02 file:"), want(&["Ärger.txt", "category.txt"]));
    assert_eq!(
        names(&idx, "dm:2026-11-12.. file:"),
        want(&["Report 2024.PDF", "foo!bar.txt", "notes.txt", "pipe|name", "x y.txt"])
    );
    assert_eq!(names(&idx, "dm:..2020 file:"), want(&["old.txt"]));
    // Durations count back from now (NOW is noon on the 13th).
    assert_eq!(
        names(&idx, "dm:2days file:"),
        want(&["Report 2024.PDF", "foo!bar.txt", "notes.txt", "pipe|name", "x y.txt"])
    );
    assert_eq!(names(&idx, "dm:4hours file:"), want(&["foo!bar.txt", "notes.txt", "pipe|name"]));
    assert_eq!(names(&idx, "dm:10days ext:rs"), want(&["lib.rs", "main.rs"]));
    // The calendar follows the local time zone: at UTC+10 it is already the 14th at 14:00 on
    // the 13th, so `today` is the 14th and nothing was modified then.
    let east = QueryOptions { utc_offset: 10 * 3600, now_unix: NOW + 3 * 3600, ..opts() };
    assert!(idx.query("dm:today", &east).unwrap().is_empty());
    assert_eq!(idx.query("dm:yesterday", &east).unwrap().len(), 4);
}

/// In winter, a day in summer is the 24 hours it was then, and the days the clock changes have 23 and 25.
#[test]
fn a_date_is_read_with_the_clock_of_that_day() {
    let zone = Zone::from_rules(|t| if (1_774_746_000..1_792_890_000).contains(&t) { 7200 } else { 3600 });
    let now = 1_798_000_000; // 2026-12-23
    let hours = |text: &str| {
        let (lo, hi) = parse_date(text, now, &zone, 0, false).unwrap();
        ((lo - filetime_of(1_774_738_800)) / 36_000_000_000, (hi + 1 - lo) / 36_000_000_000)
    };
    // Hours from 2026-03-29 00:00 local time, and how many.
    assert_eq!(hours("2026-03-29"), (0, 23));
    assert_eq!(hours("2026-03-30"), (23, 24));
    assert_eq!(hours("2026-07-18"), (111 * 24 - 1, 24));
    assert_eq!(hours("2026-10-25"), (210 * 24 - 1, 25));
    assert_eq!(hours("2026-10-26"), (211 * 24, 24));
    assert_eq!(hours("2026-07").1, 31 * 24);
    assert_eq!(hours("2026-07-18T20:00"), (111 * 24 + 19, 0));
    assert_eq!(time_part(filetime_of(1_784_398_929) as i64, TimePart::Hour, &zone), 20, "18:22 UTC in July");
}

/// The date value formats the manual lists: month and year, two-digit years, YYMMDD, ISO 8601
/// with a time, FILETIME and Excel serials.
#[test]
fn date_value_formats() {
    let idx = tree();
    // MM/YYYY and YYYY/MM both name a month.
    assert_eq!(names(&idx, "dm:03/2026"), want(&["Cat.JPG", "cat.png"]));
    assert_eq!(names(&idx, "dm:2026/03"), want(&["Cat.JPG", "cat.png"]));
    // A two-digit year is in the current century; YYMMDD is a whole date.
    assert_eq!(names(&idx, "dm:20"), want(&["old.txt"]));
    assert_eq!(names(&idx, "dm:260302 ext:png"), want(&["cat.png"]));
    // ISO 8601 extended and basic, with a time of any width.
    assert_eq!(names(&idx, "dm:2026-03-02T10"), want(&["Cat.JPG"]));
    assert_eq!(names(&idx, "dm:20260302T11"), want(&["cat.png"]));
    assert_eq!(names(&idx, "dm:2026-03-02T10:00"), want(&["Cat.JPG"]));
    assert_eq!(names(&idx, "dm:2026-03-02T10:30"), want(&[]));
    assert_eq!(names(&idx, "dm:2026-03-02T10:00:00"), want(&["Cat.JPG"]));
    // FILETIME, decimal and hexadecimal.
    let filetime = filetime_of(at(2026, 11, 13, 8));
    assert_eq!(names(&idx, &format!("dm:{filetime}")), want(&["notes.txt"]));
    assert_eq!(names(&idx, &format!("dm:0x{filetime:x}")), want(&["notes.txt"]));
    // Excel serials: the epoch runs from 10000 (1927-05-18) to 99999 (2173-10-13); a fraction is
    // the time of day, so 10:00 is 10/24.
    let serial = |y, m, d| days_from_civil(y, m, d) - days_from_civil(1899, 12, 30);
    assert_eq!(serial(1927, 5, 18), 10_000);
    assert_eq!(serial(2173, 10, 13), 99_999);
    let march = serial(2026, 3, 2);
    assert_eq!(names(&idx, &format!("dm:{march}")), want(&["Cat.JPG", "cat.png"]));
    assert_eq!(names(&idx, &format!("dm:{march}.4166667")), want(&["Cat.JPG"]));
    // A number that is none of these is still an error, not a guess.
    assert!(idx.query("dm:123", &opts()).is_err());
}

#[test]
fn date_constants() {
    let idx = tree();
    // NOW is a Friday; the weekday names are the most recent such days.
    let weekday = |days: i64| {
        ["sunday", "monday", "tuesday", "wednesday", "thursday", "friday", "saturday"]
            [((NOW.div_euclid(DAY) + days + 4).rem_euclid(7)) as usize]
    };
    assert_eq!(weekday(0), "friday");
    assert_eq!(names(&idx, &format!("dm:{}", weekday(0))), names(&idx, "dm:today"));
    assert_eq!(names(&idx, &format!("dm:{}", weekday(-1))), names(&idx, "dm:yesterday"));
    // The most recent Wednesday was the 11th, when nothing was modified.
    assert_eq!(names(&idx, "dm:wed file:"), want(&[]));
    assert_eq!(names(&idx, "dm:march"), want(&["Cat.JPG", "cat.png"]));
    assert_eq!(names(&idx, "dm:december"), want(&["category.txt"])); // not yet this year: last December
    assert_eq!(names(&idx, "dm:mtd ext:rs"), want(&["lib.rs", "main.rs"]));
    assert_eq!(
        names(&idx, "dm:ytd file:"),
        want(&[
            "Report 2024.PDF",
            "notes.txt",
            "Ärger.txt",
            "Cat.JPG",
            "cat.png",
            "main.rs",
            "lib.rs",
            "a.b.c",
            ".hidden",
            "pipe|name",
            "foo!bar.txt",
            "x y.txt"
        ])
    );
    assert_eq!(names(&idx, "dm:qtd file:").len(), 9); // October to now: the nine files of November
    assert!(!names(&idx, "dm:ytd").contains(&"category.txt".to_owned()));
    // An entry whose date could not be read is stored as 0.
    let mut b = IndexBuilder::new();
    b.push(b"known", NO_PARENT, 1, unix_to_filetime(NOW, 0), 0).unwrap();
    b.push(b"unknown", NO_PARENT, 1, 0, 0).unwrap();
    let undated = b.build();
    assert_eq!(names(&undated, "dm:unknown"), want(&["unknown"]));
    assert_eq!(names(&undated, "dm:today"), want(&["known"]));
    assert_eq!(names(&idx, "dm:unknown"), want(&[]));
    // Dashes in function names are optional.
    assert_eq!(names(&idx, "date-modified:today"), names(&idx, "datemodified:today"));
}

/// `to-string:` compares a date or number as the text it is shown as: the caller's date format, or ISO.
#[test]
fn to_string_compares_dates_and_numbers_as_text() {
    let idx = tree();
    assert_eq!(names(&idx, "tostring:dm:2020-05-17"), want(&["old.txt"]));
    assert_eq!(names(&idx, "to-string:date-modified:-03-02 "), want(&["Cat.JPG", "cat.png"]));
    assert_eq!(names(&idx, "tostring:dm:\"10:00\" path:pics"), want(&["Cat.JPG", "dog.jpeg"]));
    assert_eq!(names(&idx, "tostring:size:5000000"), want(&["old.txt"]));
    assert_eq!(
        names(&idx, "tostring:size:*00"),
        want(&["Report 2024.PDF", "dog.jpeg", "lib.rs", "main.rs", "old.txt"])
    );
    assert_eq!(names(&idx, "tostring:regex:size:^1.00$"), want(&["Report 2024.PDF", "lib.rs"]));
    // Folders have no size to show.
    assert_eq!(names(&idx, "tostring:size:0 folder:"), want(&[]));
    // The caller's date format, as Everything shows dates (here day/month/year).
    let dmy: fn(i64) -> Option<String> = |at| {
        let secs = (at - 116_444_736_000_000_000) / 10_000_000;
        let (y, m, d) = civil_from_days(secs.div_euclid(86_400));
        Some(format!(
            "{d:02}/{m:02}/{y} {:02}:{:02}",
            secs.rem_euclid(86_400) / 3600,
            secs.rem_euclid(3600) / 60
        ))
    };
    let shown = QueryOptions { date_text: Some(dmy), ..opts() };
    let run_with = |q: &str| -> Vec<String> {
        let mut v: Vec<String> = idx
            .query(q, &shown)
            .unwrap()
            .iter()
            .map(|&id| String::from_utf8_lossy(idx.name(id)).into_owned())
            .collect();
        v.sort();
        v
    };
    assert_eq!(run_with("tostring:date-modified:/03/"), ["Cat.JPG", "cat.png"]);
    assert_eq!(run_with("tostring:dm:17/05/2020"), ["old.txt"]);
    // Without it the value is a date range, as before.
    assert_eq!(names(&idx, "dm:2020-05-17"), want(&["old.txt"]));
}

#[test]
fn calendar_periods_and_the_ones_back_from_now() {
    let idx = tree();
    // NOW is Friday 2026-11-13 at noon, so the week is Monday the 9th to Sunday the 15th.
    assert_eq!(names(&idx, "dm:thisyear"), names(&idx, "dm:2026"));
    assert_eq!(names(&idx, "dm:previousyear"), names(&idx, "dm:2025"));
    assert_eq!(names(&idx, "dm:prevyear"), names(&idx, "dm:2025"));
    assert_eq!(names(&idx, "dm:thismonth"), names(&idx, "dm:2026-11"));
    assert_eq!(names(&idx, "dm:previousmonth"), names(&idx, "dm:2026-10"));
    assert_eq!(names(&idx, "dm:thisweek"), names(&idx, "dm:2026-11-09..2026-11-15"));
    assert_eq!(names(&idx, "dm:previousweek"), names(&idx, "dm:2026-11-02..2026-11-08"));
    // Another first day of the week (the locale's): the week holding Friday the 13th moves with it.
    let day = |text: &str| parse_date(text, NOW, &Zone::fixed(0), 0, false).unwrap();
    for (start, first, last) in [
        (0, "2026-11-09", "2026-11-15"),
        (6, "2026-11-08", "2026-11-14"),
        (5, "2026-11-07", "2026-11-13"),
        (4, "2026-11-13", "2026-11-19"),
    ] {
        assert_eq!(
            parse_date("thisweek", NOW, &Zone::fixed(0), start, false).unwrap(),
            (day(first).0, day(last).1),
            "week from day {start}"
        );
    }
    assert_eq!(
        parse_date("previousweek", NOW, &Zone::fixed(0), 6, false).unwrap(),
        (day("2026-11-01").0, day("2026-11-07").1)
    );
    for future in ["dm:tomorrow", "dm:nextweek", "dm:nextmonth", "dm:nextyear"] {
        assert_eq!(names(&idx, future), want(&[]), "{future}");
    }
    // Back from now: a week is seven days, and a month or a year is by the calendar.
    assert_eq!(names(&idx, "dm:lastweek"), names(&idx, "dm:7days"));
    assert_eq!(names(&idx, "dm:last2days"), names(&idx, "dm:2days"));
    assert_eq!(names(&idx, "dm:last1week"), names(&idx, "dm:lastweek"));
    assert_eq!(names(&idx, "dm:last1month"), names(&idx, "dm:lastmonth"));
    assert_eq!(names(&idx, "dm:last12months"), names(&idx, "dm:lastyear"));
    let inside = names(&idx, "dm:2026-10-14..2026-11-13");
    let month = names(&idx, "dm:lastmonth");
    assert!(inside.iter().all(|n| month.contains(n)), "{inside:?} in {month:?}");
}

#[test]
fn a_function_with_a_term_after_its_colon_means_both() {
    let idx = tree();
    assert_eq!(names(&idx, "folder:docs"), names(&idx, "folder: docs"));
    assert_eq!(names(&idx, "folder:docs"), want(&["Docs"]));
    assert_eq!(names(&idx, "file:notes"), names(&idx, "file: notes"));
    assert_eq!(names(&idx, "file:notes"), want(&["notes.txt"]));
    assert_eq!(names(&idx, "folders:docs"), want(&["Docs"]));
    assert_eq!(names(&idx, "folder:"), want(&["", "Docs", "home", "pics", "src", "tmp"]));
}

#[test]
fn children_counts_roots_and_duplicates() {
    let mut b = IndexBuilder::new();
    let mut add = |parent: u32, name: &str, size: u64, mtime: i64, dir: bool| {
        b.push(name.as_bytes(), parent, size, unix_to_filetime(mtime, 0), if dir { FLAG_DIR } else { 0 })
            .unwrap()
    };
    let root = add(NO_PARENT, "/", 0, 0, true);
    let (a, bb, c) = (add(root, "a", 0, 0, true), add(root, "b", 0, 0, true), add(root, "c", 0, 0, true));
    add(root, "void", 0, 0, true); // an empty folder
    add(a, "photo.jpg", 100, 50, false);
    add(a, "note.txt", 5, 60, false);
    add(bb, "photo.jpg", 200, 70, false);
    add(bb, "other.txt", 5, 60, false);
    add(c, "Photo.JPG", 100, 50, false);
    add(c, "x.bin", 100, 80, false);
    add(c, "sub", 0, 0, true);
    let idx = b.build();

    assert_eq!(names(&idx, "root:"), want(&[""]));
    assert_eq!(names(&idx, "empty:"), want(&["void", "sub"]));
    assert_eq!(names(&idx, "child-count:0"), want(&["void", "sub"]));
    assert_eq!(names(&idx, "child-count:>=2"), want(&["", "a", "b", "c"]));
    assert_eq!(names(&idx, "childcount:3"), want(&["c"]));
    assert_eq!(names(&idx, "child-file-count:2 child-folder-count:0"), want(&["a", "b"]));
    assert_eq!(names(&idx, "child-folder-count:>=1"), want(&["", "c"]));
    assert_eq!(names(&idx, "child-count:1..2"), want(&["a", "b"]));
    // Folders that hold a matching child.
    assert_eq!(names(&idx, "child:photo"), want(&["a", "b", "c"]));
    assert_eq!(names(&idx, "child:*.txt"), want(&["a", "b"]));
    assert_eq!(names(&idx, "child-folder:sub"), want(&["c"]));
    assert_eq!(names(&idx, "child-file:sub"), want(&[]));
    assert_eq!(names(&idx, "folder: !child:*.jpg"), want(&["", "void", "sub"]));
    assert_eq!(names(&idx, "child:"), want(&["", "a", "b", "c"]));

    // Anywhere below, not only directly inside.
    assert_eq!(names(&idx, "descendant:photo"), want(&["", "a", "b", "c"]));
    assert_eq!(names(&idx, "descendant:x.bin"), want(&["", "c"]));
    assert_eq!(names(&idx, "descendant-folder:sub"), want(&["", "c"]));
    assert_eq!(names(&idx, "descendant-file:sub"), want(&[]));
    assert_eq!(names(&idx, "descendant-file:other"), want(&["", "b"]));
    assert_eq!(names(&idx, "descendant-count:0"), want(&["void", "sub"]));
    assert_eq!(names(&idx, "descendant-file-count:6"), want(&[""]));
    assert_eq!(names(&idx, "descendant-folder-count:5"), want(&[""]));
    assert_eq!(names(&idx, "descendant-count:3"), want(&["c"]));

    // Duplicates among the results of the other terms.
    assert_eq!(names(&idx, "dupe:"), want(&["photo.jpg", "photo.jpg", "Photo.JPG"]));
    assert_eq!(run(&idx, "case:dupe:"), ["/a/photo.jpg", "/b/photo.jpg"]);
    assert_eq!(
        run(&idx, "dupe:size"),
        ["/a/note.txt", "/a/photo.jpg", "/b/other.txt", "/c/Photo.JPG", "/c/x.bin"]
    );
    assert_eq!(run(&idx, "dupe:size;name"), ["/a/photo.jpg", "/c/Photo.JPG"]);
    assert_eq!(run(&idx, "ext:jpg dupe:size"), ["/a/photo.jpg", "/c/Photo.JPG"]);
    assert_eq!(run(&idx, "dupe:size ext:jpg"), ["/a/photo.jpg", "/c/Photo.JPG"]); // order of terms does not matter
    assert_eq!(
        run(&idx, "dupe:extension"),
        ["/a/note.txt", "/a/photo.jpg", "/b/other.txt", "/b/photo.jpg", "/c/Photo.JPG"]
    );
    assert_eq!(run(&idx, "dupe:stem"), ["/a/photo.jpg", "/b/photo.jpg", "/c/Photo.JPG"]);
    assert_eq!(run(&idx, "dupe:dm"), ["/a/note.txt", "/a/photo.jpg", "/b/other.txt", "/c/Photo.JPG"]);
    assert_eq!(
        run(&idx, "file: dupe:path"),
        ["/a/note.txt", "/a/photo.jpg", "/b/other.txt", "/b/photo.jpg", "/c/Photo.JPG", "/c/x.bin"]
    );
    assert_eq!(run(&idx, "dupe:size dupe:name"), ["/a/photo.jpg", "/c/Photo.JPG"]);
    assert!(error(&idx, "dupe:colour").contains("not supported"));
}

#[test]
fn size_words() {
    let mut b = IndexBuilder::new();
    const KB: u64 = 1024;
    let files: [(&str, u64); 14] = [
        ("zero", 0),
        ("one", 1),
        ("t10k", 10 * KB),
        ("s10k1", 10 * KB + 1),
        ("s100k", 100 * KB),
        ("m100k1", 100 * KB + 1),
        ("m1m", KB * KB),
        ("l1m1", KB * KB + 1),
        ("l16m", 16 * KB * KB),
        ("h16m1", 16 * KB * KB + 1),
        ("h128m", 128 * KB * KB),
        ("g128m1", 128 * KB * KB + 1),
        ("g1t", KB * KB * KB * KB),
        ("g10t", 10 * KB * KB * KB * KB),
    ];
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    b.push(b"dir", root, 0, 0, FLAG_DIR).unwrap();
    for (name, size) in files {
        b.push(name.as_bytes(), root, size, 0, 0).unwrap();
    }
    let idx = b.build();
    assert_eq!(names(&idx, "size:empty"), want(&["zero"]));
    assert_eq!(names(&idx, "size:tiny"), want(&["one", "t10k"]));
    assert_eq!(names(&idx, "size:small"), want(&["s10k1", "s100k"]));
    assert_eq!(names(&idx, "size:medium"), want(&["m100k1", "m1m"]));
    assert_eq!(names(&idx, "size:large"), want(&["l1m1", "l16m"]));
    assert_eq!(names(&idx, "size:huge"), want(&["h16m1", "h128m"]));
    assert_eq!(names(&idx, "size:gigantic"), want(&["g128m1", "g1t", "g10t"]));
    // They work with the comparison operators and ranges, whichever end they stand at.
    assert_eq!(names(&idx, "size:>large"), want(&["h16m1", "h128m", "g128m1", "g1t", "g10t"]));
    assert_eq!(names(&idx, "size:<=small"), want(&["zero", "one", "t10k", "s10k1", "s100k"]));
    assert_eq!(names(&idx, "size:>gigantic"), want(&[]));
    assert_eq!(names(&idx, "size:small..medium"), want(&["s10k1", "s100k", "m100k1", "m1m"]));
    assert_eq!(names(&idx, "size:!=tiny file:").len(), 12);
    assert_eq!(names(&idx, "size:TINY"), want(&["one", "t10k"]));
    // Folders have no size of their own, so theirs is unknown.
    assert_eq!(names(&idx, "size:unknown"), want(&["", "dir"]));
}

#[test]
fn metric_sizes_are_decimal() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    for (name, size) in [("s999", 999u64), ("s1000", 1000), ("s1023", 1023), ("s1024", 1024), ("s1500", 1500)]
    {
        b.push(name.as_bytes(), root, size, 0, 0).unwrap();
    }
    let idx = b.build();
    // The default is JEDEC, where a kilobyte is 1024 bytes.
    assert_eq!(names(&idx, "size:>=1kb"), want(&["s1024", "s1500"]));
    // A comparison is to the exact value, a plain size covers its unit.
    assert_eq!(names(&idx, "size:>1kb"), want(&["s1500"]));
    assert_eq!(names(&idx, "size:1kb"), want(&["s1024", "s1500"]));
    assert_eq!(names(&idx, "size:1000..1kb"), want(&["s1000", "s1023", "s1024"]));
    // `metric:` makes it 1000.
    assert_eq!(names(&idx, "metric:size:>=1kb"), want(&["s1000", "s1023", "s1024", "s1500"]));
    assert_eq!(names(&idx, "metric:size:<1kb"), want(&["s999"]));
    // The first of the two counts.
    assert_eq!(names(&idx, "no-metric:metric:size:>=1kb"), want(&["s1024", "s1500"]));
    // Only the unit changes; plain bytes are the same either way.
    assert_eq!(names(&idx, "metric:size:>=1024"), want(&["s1024", "s1500"]));
}

#[test]
fn multi_string_modifiers_match_list_items() {
    use crate::props::PropStore;
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    let open = Perm { uid: 1000, gid: 1000, mode: 0o644 };
    let mut add = |name: &str| b.push_with(name.as_bytes(), root, 10, 0, 0, open).unwrap();
    let both = add("both.pdf");
    let john = add("john.pdf");
    let jane = add("jane.pdf");
    let idx = b.build();
    let mut store = PropStore::new();
    let mut put = |id, authors: &str| {
        store.insert(&idx, id, Props { authors: Some(authors.into()), ..Props::default() });
    };
    put(both, "John Smith; Jane Doe");
    put(john, "John Smith");
    put(jane, "Jane Doe");
    store.attach(&idx);
    let q = |text: &str| {
        let mut v: Vec<String> = idx
            .query_with(text, &opts(), Some(&store))
            .unwrap_or_else(|e| panic!("{text}: {e}"))
            .iter()
            .map(|&i| String::from_utf8_lossy(idx.name(i)).into_owned())
            .collect();
        v.sort();
        v
    };
    // Any of the strings, or with all-strings: every one of them (the manual's example).
    assert_eq!(q("author:john;\"jane doe\""), ["both.pdf", "jane.pdf", "john.pdf"]);
    assert_eq!(q("all-strings:author:john;\"jane doe\""), ["both.pdf"]);
    // multi-string: matches each item on its own, so a whole-value pattern finds an item of a list.
    assert_eq!(q("regex:author:\"^Jane Doe$\""), ["jane.pdf"]);
    assert_eq!(q("multistring:regex:author:\"^Jane Doe$\""), ["both.pdf", "jane.pdf"]);
    assert_eq!(q("multi-string:wfn:author:\"john smith\""), ["both.pdf", "john.pdf"]);
    // no-multi-string: the `;` is text, matched against the whole value.
    assert_eq!(q("nomultistring:author:\"smith; jane\""), ["both.pdf"]);
    // Without it the `;` splits the search: smith or jane.
    assert_eq!(q("author:\"smith; jane\""), ["both.pdf", "jane.pdf", "john.pdf"]);
    assert_eq!(q("nomultistring:author:\"doe; john\""), Vec::<String>::new());
}

#[test]
fn casts_compare_names_and_properties_as_numbers() {
    use crate::props::PropStore;
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    let open = Perm { uid: 1000, gid: 1000, mode: 0o644 };
    let mut add = |name: &str| b.push_with(name.as_bytes(), root, 10, 0, 0, open).unwrap();
    let ten = add("a.mp3");
    let nine = add("b.mp3");
    add("42 - track.mp3");
    let idx = b.build();
    let mut store = PropStore::new();
    let mut put = |id, album: &str| {
        store.insert(&idx, id, Props { album: Some(album.into()), ..Props::default() });
    };
    put(ten, "10");
    put(nine, "9.5");
    store.attach(&idx);
    let q = |text: &str| {
        let mut v: Vec<String> = idx
            .query_with(text, &opts(), Some(&store))
            .unwrap()
            .iter()
            .map(|&i| String::from_utf8_lossy(idx.name(i)).into_owned())
            .collect();
        v.sort();
        v
    };
    // `to-integer:` reads 9.5 as 9, `to-number:` keeps the fraction.
    assert_eq!(q("to-integer:album:>9"), ["a.mp3"]);
    assert_eq!(q("to-number:album:>9.5"), ["a.mp3"]);
    // `#:` is another name for `to-number:`.
    assert_eq!(q("#:album:>=9.5"), ["a.mp3", "b.mp3"]);
    assert_eq!(q("to-integer:album:10..11"), ["a.mp3"]);
    // A name is read as the number it starts with.
    assert_eq!(q("to-integer:name:>40"), ["42 - track.mp3"]);
    assert_eq!(q("to-number:name:>42"), want(&[]));
    // Names that do not start with a number never match.
    assert_eq!(q("to-integer:name:>0"), ["42 - track.mp3"]);
}

/// File contents by entry number, and how many files were opened.
struct Files(Vec<Option<&'static [u8]>>, std::sync::atomic::AtomicUsize);

/// A byte slice as a positioned reader, for the container parser in these tests.
struct Mem<'a>(&'a [u8]);

impl crate::source::ReadAt for Mem<'_> {
    fn read_exact_at(&self, buf: &mut [u8], offset: u64) -> std::io::Result<()> {
        crate::source::ReadAt::read_exact_at(self.0, buf, offset)
    }
}

impl ContentSource for Files {
    fn digests(&self, id: u32) -> Option<crate::content::Digests> {
        self.1.fetch_add(1, std::sync::atomic::Ordering::Relaxed);
        crate::content::digest_reader(&mut self.0[id as usize]?, &|| false).ok().flatten()
    }
    fn contains(&self, id: u32, needle: &Needle) -> Option<bool> {
        self.1.fetch_add(1, std::sync::atomic::Ordering::Relaxed);
        crate::content::scan(&mut self.0[id as usize]?, needle, u64::MAX, &|| false).ok().flatten()
    }
    fn head(&self, id: u32, len: usize) -> Option<Vec<u8>> {
        self.1.fetch_add(1, std::sync::atomic::Ordering::Relaxed);
        let data: &[u8] = self.0.get(id as usize).copied().flatten()?;
        Some(data[..data.len().min(len)].to_vec())
    }
    fn tail(&self, id: u32, len: usize) -> Option<Vec<u8>> {
        let data: &[u8] = self.0.get(id as usize).copied().flatten()?;
        Some(data[data.len().saturating_sub(len)..].to_vec())
    }
    fn text_facts(&self, id: u32) -> Option<crate::content::TextFacts> {
        crate::content::text_facts(&mut self.0.get(id as usize).copied().flatten()?, &|| false).ok().flatten()
    }
    fn container_count(&self, id: u32) -> Option<u64> {
        self.1.fetch_add(1, std::sync::atomic::Ordering::Relaxed);
        let data: &[u8] = self.0.get(id as usize).copied().flatten()?;
        crate::content::container_entries(&Mem(data), data.len() as u64, false).map(|(count, _)| count)
    }
    fn container_names(&self, id: u32) -> Option<Vec<String>> {
        self.1.fetch_add(1, std::sync::atomic::Ordering::Relaxed);
        let data: &[u8] = self.0.get(id as usize).copied().flatten()?;
        crate::content::container_entries(&Mem(data), data.len() as u64, true).map(|(_, names)| names)
    }
    // The plain text file is a text document; the program b.png pretends to be is running.
    fn type_name(&self, id: u32) -> Option<String> {
        let data: &[u8] = self.0.get(id as usize).copied().flatten()?;
        Some(if data == b"plain text" { "Text Document".into() } else { "Other File".into() })
    }
    fn running(&self, id: u32) -> bool {
        id == 2
    }
    // The plain text file belongs to a person, the others to the system.
    fn owner(&self, id: u32) -> Option<String> {
        let data: &[u8] = self.0.get(id as usize).copied().flatten()?;
        Some(if data == b"plain text" { r"PC-1\Ann Lee".into() } else { r"NT AUTHORITY\SYSTEM".into() })
    }
    // The plain text file has two streams, other files none.
    // Properties "read" from a file that holds `title:<text>`.
    fn props(&self, id: u32) -> Option<Props> {
        let data: &[u8] = self.0.get(id as usize).copied().flatten()?;
        let title = std::str::from_utf8(data.strip_prefix(b"title:")?).ok()?;
        Some(Props { title: Some(title.into()), ..Props::default() })
    }
    // Shell properties by what the file holds: a song, a program, a photo; every entry is on PC-1.
    fn shell(&self, id: u32, name: &str, _fast: bool) -> Option<ShellValue> {
        let data: Option<&[u8]> = self.0.get(id as usize).copied().flatten();
        Some(match (name, data) {
            ("System.ComputerName", _) => ShellValue::Text("PC-1 (this PC)".into()),
            ("System.StorageProviderUIStatus", Some(b"song")) => {
                ShellValue::Text("Available when online".into())
            }
            ("System.Media.SubTitle", Some(b"song")) => ShellValue::Text("Live at the Hall".into()),
            ("System.Music.IsCompilation", Some(b"song")) => ShellValue::Bool(true),
            ("System.Music.IsCompilation", Some(b"other song")) => ShellValue::Bool(false),
            ("System.DRM.IsProtected", Some(b"other song")) => ShellValue::Bool(true),
            ("System.ParentalRatingReason", Some(b"song")) => ShellValue::Text("Language".into()),
            ("System.OfflineStatus", None) => ShellValue::Text("Offline (not connected)".into()),
            ("System.OfflineAvailability", None) => ShellValue::Text("Always available".into()),
            ("System.SharedWith", None) => ShellValue::Text("Ann Lee; Bo".into()),
            ("System.Language", Some(b"program")) => ShellValue::Text("English (United States)".into()),
            ("System.DateAcquired", Some(b"photo")) => {
                ShellValue::Time(crate::props::filetime_of(2022, 6, 1, 10, 0, 0))
            }
            ("System.Rating", Some(b"photo")) => ShellValue::Number(75),
            ("System.Rating", Some(b"song")) => ShellValue::Number(99),
            ("System.Rating", Some(b"other song")) => ShellValue::Number(0),
            ("System.Photo.PeopleNames", Some(b"photo")) => ShellValue::Text("Jane Doe; John".into()),
            ("System.Author", Some(b"photo")) => ShellValue::Text("Ann Lee".into()),
            ("System.Image.HorizontalSize", Some(b"photo")) => ShellValue::Number(1920),
            _ => return None,
        })
    }
    fn streams(&self, id: u32) -> Option<Vec<String>> {
        let data: &[u8] = self.0.get(id as usize).copied().flatten()?;
        Some(if data == b"plain text" { vec!["Zone.Identifier".into(), "notes".into()] } else { vec![] })
    }
    fn disk_size(&self, id: u32) -> Option<u64> {
        self.1.fetch_add(1, std::sync::atomic::Ordering::Relaxed);
        Some((self.0[id as usize]?.len() as u64).div_ceil(4096) * 4096)
    }
    fn hard_links(&self, id: u32) -> Option<u64> {
        self.1.fetch_add(1, std::sync::atomic::Ordering::Relaxed);
        // The two `.txt` files that hold "abc" stand for one file with two names.
        self.0[id as usize].map(|t| if t == b"abc" { 2 } else { 1 })
    }
    fn file_id(&self, id: u32) -> Option<u64> {
        self.1.fetch_add(1, std::sync::atomic::Ordering::Relaxed);
        // Entry numbers stand for inodes, shifted so the two differ.
        Some(u64::from(id) + 100)
    }
    fn hard_link_paths(&self, id: u32) -> Option<Vec<Vec<u8>>> {
        self.1.fetch_add(1, std::sync::atomic::Ordering::Relaxed);
        // a.txt and b.txt hold "abc": two names of one file; the others have only their own.
        let t = self.0[id as usize]?;
        Some(if t == b"abc" {
            vec![b"/A.TXT".to_vec(), b"/b.txt".to_vec()]
        } else {
            vec![format!("/own{id}").into_bytes()]
        })
    }
    fn parent_file_id(&self, id: u32) -> Option<u64> {
        self.1.fetch_add(1, std::sync::atomic::Ordering::Relaxed);
        // Every file here is in the root, whose number is 100; the root has no parent.
        (id != 0).then_some(100)
    }
    fn stopped(&self) -> Option<String> {
        None
    }
}

/// A zip file that stores these names, for the container tests.
fn stored_zip(names: &[&str]) -> Vec<u8> {
    let (mut out, mut dir) = (Vec::new(), Vec::new());
    for name in names {
        let at = out.len() as u32;
        out.extend_from_slice(b"PK\x03\x04");
        out.extend_from_slice(&[20, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0]);
        out.extend_from_slice(&0u32.to_le_bytes());
        out.extend_from_slice(&0u32.to_le_bytes());
        out.extend_from_slice(&(name.len() as u16).to_le_bytes());
        out.extend_from_slice(&[0, 0]);
        out.extend_from_slice(name.as_bytes());
        dir.extend_from_slice(b"PK\x01\x02");
        dir.extend_from_slice(&[20, 0, 20, 0, 0, 0, 0, 0, 0, 0, 0, 0]); // versions, flags, method, times
        dir.extend_from_slice(&0u32.to_le_bytes()); // crc
        dir.extend_from_slice(&0u32.to_le_bytes()); // packed
        dir.extend_from_slice(&0u32.to_le_bytes()); // size
        dir.extend_from_slice(&(name.len() as u16).to_le_bytes());
        dir.extend_from_slice(&[0, 0, 0, 0, 0, 0, 0, 0]); // extra, comment, disk, internal attrs
        dir.extend_from_slice(&0u32.to_le_bytes()); // external attrs
        dir.extend_from_slice(&at.to_le_bytes());
        dir.extend_from_slice(name.as_bytes());
    }
    let dir_at = out.len() as u32;
    out.extend_from_slice(&dir);
    out.extend_from_slice(b"PK\x05\x06\0\0\0\0");
    out.extend_from_slice(&(names.len() as u16).to_le_bytes());
    out.extend_from_slice(&(names.len() as u16).to_le_bytes());
    out.extend_from_slice(&(dir.len() as u32).to_le_bytes());
    out.extend_from_slice(&dir_at.to_le_bytes());
    out.extend_from_slice(&[0, 0]);
    out
}

#[test]
fn content_facts_are_read_from_the_first_bytes() {
    let mut b = IndexBuilder::new();
    let mut add = |parent: u32, name: &str, text: Option<&'static [u8]>| {
        let size = text.map_or(0, |t| t.len() as u64);
        let id = b.push(name.as_bytes(), parent, size, 0, if text.is_none() { FLAG_DIR } else { 0 }).unwrap();
        (id, text)
    };
    let root = add(NO_PARENT, "/", None).0;
    let mut files = vec![None];
    let jpeg: &'static [u8] = b"\xFF\xD8\xFF\xE0\x00\x10JFIF\0";
    let png: &'static [u8] = b"\x89PNG\r\n\x1A\n\x00\x00\x00\rIHDR";
    let utf16: &'static [u8] = b"\xFF\xFEh\x00i\x00";
    let ansi: &'static [u8] = b"plain text";
    let zip: &'static [u8] = Box::leak(stored_zip(&["docs/", "docs/report.txt"]).into_boxed_slice());
    for (name, text) in [("a.jpg", jpeg), ("b.png", png), ("c.txt", utf16), ("d.txt", ansi), ("e.zip", zip)] {
        let (id, _) = add(root, name, Some(text));
        assert_eq!(id as usize, files.len());
        files.push(Some(text));
    }
    let idx = b.build();
    let src = Files(files, std::sync::atomic::AtomicUsize::new(0));
    let run = |q: &str| -> Vec<String> {
        let mut v: Vec<String> = idx
            .query_full(q, &opts(), None, Some(&src))
            .unwrap_or_else(|e| panic!("{q}: {e}"))
            .iter()
            .map(|&id| slashed(&idx, id))
            .collect();
        v.sort();
        v
    };
    assert_eq!(run("file-signature:image/jpeg"), ["/a.jpg"]);
    assert_eq!(run("file-signature:image/png"), ["/b.png"]);
    assert_eq!(run("file-signature:application/zip"), ["/e.zip"]);
    assert_eq!(run("file-signature:image"), ["/a.jpg", "/b.png"]);
    assert_eq!(run("character-encoding:\"utf-16 (le)\""), ["/c.txt"]);
    assert_eq!(run("character-encoding:ansi path:/d.txt"), ["/d.txt"]);
    assert_eq!(run("container-file-count:2"), ["/e.zip"]);
    assert_eq!(run("container-file-count:>1"), ["/e.zip"]);
    assert_eq!(run("container-filenames:report"), ["/e.zip"]);
    assert_eq!(run("container-filenames:missing"), Vec::<String>::new());
    assert_eq!(run("alternate-data-stream-count:2"), ["/d.txt"]);
    assert_eq!(run("adscount:0"), ["/a.jpg", "/b.png", "/c.txt", "/e.zip"]);
    assert_eq!(run("alternate-data-stream-names:zone"), ["/d.txt"]);
    assert_eq!(run("adsname:notes"), ["/d.txt"]);
    assert_eq!(run("whole:adsnames:zone.identifier"), ["/d.txt"]);
    assert_eq!(run("whole:adsnames:zone"), Vec::<String>::new());
    assert_eq!(run("whole:adsnames:notes"), ["/d.txt"]);
    // The type is asked of the content source: Explorer on Windows, the shared MIME database on Linux.
    assert_eq!(run("type:\"text doc\""), ["/d.txt"]);
    assert_eq!(run("case:type:text"), Vec::<String>::new());
    assert_eq!(run("type:document;other").len(), 5);
    assert_eq!(run("type:folder"), Vec::<String>::new());
    // On Windows the owner is asked of the file system for each entry.
    #[cfg(windows)]
    {
        assert_eq!(run("owner:ann"), ["/d.txt"]);
        assert_eq!(run(r#"owner:"pc-1\ann lee""#), ["/d.txt"]);
        assert_eq!(run("case:owner:ann"), Vec::<String>::new());
        assert_eq!(run("owner:system"), ["/a.jpg", "/b.png", "/c.txt", "/e.zip"]);
        assert_eq!(run("owner:nobody"), Vec::<String>::new());
        assert_eq!(run("owner:ann;system").len(), 5);
        assert_eq!(run("is-running:"), ["/b.png"]);
        assert_eq!(run("!isrunning: file:").len(), 4);
    }
    // File lists cannot read contents; the search says so instead of answering wrongly.
    assert!(idx.query_full("file-signature:image/jpeg", &opts(), None, None).is_err());
}

#[test]
fn date_deleted_is_read_from_the_recycle_bin_info_file() {
    let mut b = IndexBuilder::new();
    let mut files: Vec<Option<&'static [u8]>> = Vec::new();
    let mut add = |parent: u32, name: &str, text: Option<&'static [u8]>| {
        let size = text.map_or(0, |t| t.len() as u64);
        let id = b.push(name.as_bytes(), parent, size, 0, if text.is_none() { FLAG_DIR } else { 0 }).unwrap();
        assert_eq!(id as usize, files.len());
        files.push(text);
        id
    };
    // `$I` files: version 2 and version 1, the size, then the deletion time.
    let info = |version: i64, at: i64| -> &'static [u8] {
        let mut out = Vec::new();
        for n in [version, 1234, at] {
            out.extend_from_slice(&n.to_le_bytes());
        }
        out.extend_from_slice(&[0; 8]);
        Box::leak(out.into_boxed_slice())
    };
    let when = |y, m, d| crate::props::filetime_of(y, m, d, 12, 0, 0);
    let root = add(NO_PARENT, "/", None);
    let bin = add(root, "$Recycle.Bin", None);
    let user = add(bin, "S-1-5-21-1000", None);
    add(user, "$RAB12CD.txt", Some(b"old text"));
    add(user, "$IAB12CD.txt", Some(info(2, when(2024, 3, 5))));
    add(user, "$RXY98ZW", None);
    add(user, "$IXY98ZW", Some(info(1, when(2023, 1, 9))));
    add(user, "$RNOINFO.txt", Some(b"no info file"));
    let elsewhere = add(root, "docs", None);
    add(elsewhere, "$RAB12CD.txt", Some(b"not in a bin"));
    add(elsewhere, "$IAB12CD.txt", Some(info(2, when(2024, 3, 5))));
    let idx = b.build();
    let src = Files(files, std::sync::atomic::AtomicUsize::new(0));
    let run = |q: &str| -> Vec<String> {
        let mut v: Vec<String> = idx
            .query_full(q, &opts(), None, Some(&src))
            .unwrap_or_else(|e| panic!("{q}: {e}"))
            .iter()
            .map(|&id| slashed(&idx, id))
            .collect();
        v.sort();
        v
    };
    assert_eq!(run("date-deleted:2024-03-05"), ["/$Recycle.Bin/S-1-5-21-1000/$RAB12CD.txt"]);
    assert_eq!(run("date-deleted:2023"), ["/$Recycle.Bin/S-1-5-21-1000/$RXY98ZW"], "a deleted folder too");
    assert_eq!(run("date-deleted:>2000").len(), 2, "not without an info file, nor outside a Recycle Bin");
    assert_eq!(run("date-deleted:2022"), Vec::<String>::new());
    assert_eq!(crate::content::recycled_at(b"short"), None);
    assert_eq!(crate::content::recycled_at(&[7; 24]), None, "not a known version");
}
/// `from-disk:` reads the properties from the files now, instead of the stored records.
#[test]
fn from_disk_reads_properties_from_the_files() {
    let mut b = IndexBuilder::new();
    let mut files: Vec<Option<&'static [u8]>> = Vec::new();
    let mut add = |parent: u32, name: &str, text: Option<&'static [u8]>| {
        let size = text.map_or(0, |t| t.len() as u64);
        let id = b.push(name.as_bytes(), parent, size, 0, if text.is_none() { FLAG_DIR } else { 0 }).unwrap();
        files.push(text);
        id
    };
    let root = add(NO_PARENT, "/", None);
    let song = add(root, "song.mp3", Some(b"title:Blue Monday"));
    // Not a kind whose properties are read, whatever it holds.
    add(root, "notes.txt", Some(b"title:Blue Monday"));
    add(root, "other.mp3", Some(b"title:Red"));
    let idx = b.build();
    // The stored record is out of date.
    let mut store = crate::props::PropStore::new();
    store.insert(&idx, song, Props { title: Some("Old Title".into()), ..Props::default() });
    let src = Files(files, std::sync::atomic::AtomicUsize::new(0));
    let run = |q: &str| -> Vec<String> {
        let mut v: Vec<String> = idx
            .query_full(q, &opts(), Some(&store), Some(&src))
            .unwrap_or_else(|e| panic!("{q}: {e}"))
            .iter()
            .map(|&id| slashed(&idx, id))
            .collect();
        v.sort();
        v
    };
    assert_eq!(run("title:blue"), Vec::<String>::new());
    assert_eq!(run("title:old"), ["/song.mp3"]);
    assert_eq!(run("from-disk:title:blue"), ["/song.mp3"]);
    assert_eq!(run("from-disk:title:old"), Vec::<String>::new());
    assert_eq!(run("!from-disk:title:blue file:"), ["/notes.txt", "/other.mp3"]);
    assert_eq!(run("from-disk:title:red other"), ["/other.mp3"], "with another term first");
    // Without a way to read files, the search says so.
    assert!(idx.query_full("from-disk:title:blue", &opts(), Some(&store), None).is_err());
}

/// What a search for properties can find is known without them, so only those files are read for it.
#[test]
fn candidates_for_properties_are_what_the_rest_finds() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    for name in ["a.mp3", "b.mp3", "note.txt"] {
        b.push(name.as_bytes(), root, 1, 0, 0).unwrap();
    }
    let idx = b.build();
    let run = |q: &str| -> Option<Vec<String>> {
        let ids = idx.property_candidates(q, &opts()).unwrap_or_else(|e| panic!("{q}: {e}"))?;
        Some(ids.iter().map(|&id| slashed(&idx, id)).collect())
    };
    let some = |names: &[&str]| Some(names.iter().map(|n| (*n).to_owned()).collect::<Vec<_>>());
    assert_eq!(run("mp3"), None, "asks for none");
    assert_eq!(run("artist:x a.mp3"), some(&["/a.mp3"]));
    assert_eq!(run("ext:mp3 !artist:x"), some(&["/a.mp3", "/b.mp3"]));
    assert_eq!(run("!<artist:x ext:mp3>").unwrap().len(), 4, "a song by somebody else is found as well");
    assert_eq!(run("!<artist:x|ext:mp3>"), some(&["/", "/note.txt"]), "no song is, whoever it is by");
    assert_eq!(run("note|<artist:x b.mp3>"), some(&["/b.mp3", "/note.txt"]));
    assert_eq!(run("ext:mp3 content:y width:>5"), some(&["/a.mp3", "/b.mp3"]));
}

/// `content:<a b>` puts the function before each word of the group; `each-line:` wants them on one line.
#[test]
fn each_line_matches_a_content_group_on_one_line() {
    let mut b = IndexBuilder::new();
    let mut files: Vec<Option<&'static [u8]>> = Vec::new();
    let mut add = |parent: u32, name: &str, text: Option<&'static [u8]>| {
        let size = text.map_or(0, |t| t.len() as u64);
        let id = b.push(name.as_bytes(), parent, size, 0, if text.is_none() { FLAG_DIR } else { 0 }).unwrap();
        files.push(text);
        id
    };
    let root = add(NO_PARENT, "/", None);
    add(root, "same.txt", Some(b"zebra quokka together\nother line\n"));
    add(root, "split.txt", Some(b"zebra here\r\nquokka there\r\n"));
    add(root, "none.txt", Some(b"nothing to see\n"));
    let idx = b.build();
    let src = Files(files, std::sync::atomic::AtomicUsize::new(0));
    let run = |q: &str| -> Vec<String> {
        let mut v: Vec<String> = idx
            .query_full(q, &opts(), None, Some(&src))
            .unwrap_or_else(|e| panic!("{q}: {e}"))
            .iter()
            .map(|&id| slashed(&idx, id))
            .collect();
        v.sort();
        v
    };
    // Without each-line: the whole file counts.
    assert_eq!(run("content:<zebra quokka>"), ["/same.txt", "/split.txt"]);
    assert_eq!(run("content:<zebra|nothing>"), ["/none.txt", "/same.txt", "/split.txt"]);
    // With it, the words must be on one line (the manual's example).
    assert_eq!(run("eachline:content:<zebra quokka>"), ["/same.txt"]);
    assert_eq!(run("each-line:content:<zebra !together>"), ["/split.txt"]);
    assert_eq!(run("eachline:content:<quokka|nothing>"), ["/none.txt", "/same.txt", "/split.txt"]);
    // A comparison after a colon is not a group.
    assert_eq!(run("size:<30 content:zebra"), ["/split.txt"]);
}

/// On Windows, the functions its property system answers ask it for each entry they apply to. On Linux the service
/// answers `computer:`, `subtitle:` and `part-of-a-compilation:` the same way; the others are plain text there.
#[test]
fn shell_property_functions_ask_windows() {
    let mut b = IndexBuilder::new();
    let mut files: Vec<Option<&'static [u8]>> = Vec::new();
    let mut add = |parent: u32, name: &str, text: Option<&'static [u8]>| {
        let size = text.map_or(0, |t| t.len() as u64);
        let id = b.push(name.as_bytes(), parent, size, 0, if text.is_none() { FLAG_DIR } else { 0 }).unwrap();
        files.push(text);
        id
    };
    let root = add(NO_PARENT, "/", None);
    add(root, "song.mp3", Some(b"song"));
    add(root, "other.flac", Some(b"other song"));
    add(root, "tool.exe", Some(b"program"));
    add(root, "photo.jpg", Some(b"photo"));
    // A text file that says it is a song is not asked about media properties.
    add(root, "song.txt", Some(b"song"));
    add(root, "docs", None);
    let idx = b.build();
    let src = Files(files, std::sync::atomic::AtomicUsize::new(0));
    let run = |q: &str| -> Vec<String> {
        let mut v: Vec<String> = idx
            .query_full(q, &opts(), None, Some(&src))
            .unwrap_or_else(|e| panic!("{q}: {e}"))
            .iter()
            .map(|&id| slashed(&idx, id))
            .collect();
        v.sort();
        v
    };
    assert_eq!(run("computer:pc-1").len(), 7, "files and folders");
    assert_eq!(run("subtitle:hall"), ["/song.mp3"]);
    assert_eq!(run("part-of-a-compilation:"), ["/song.mp3"]);
    assert_eq!(run("part-of-a-compilation:no"), ["/other.flac"]);
    if !cfg!(windows) {
        for windows_only in ["status:online", "language:english", "date-acquired:2022-06", "protected:"] {
            assert_eq!(run(windows_only), Vec::<String>::new(), "{windows_only} is text on Linux");
        }
        assert_eq!(run("rating:4"), Vec::<String>::new(), "only what a metadata file gives");
        return;
    }
    assert_eq!(run("status:online"), ["/song.mp3", "/song.txt"], "for any file");
    assert_eq!(run("language:english"), ["/tool.exe"]);
    assert_eq!(run("language:french"), Vec::<String>::new());
    assert_eq!(run("date-acquired:2022-06"), ["/photo.jpg"]);
    assert_eq!(run("protected:"), ["/other.flac"]);
    assert_eq!(run("parental-rating-reason:lang"), ["/song.mp3"]);
    assert_eq!(run("offline-status:offline"), ["/", "/docs"]);
    assert_eq!(run("offline-availability:always"), ["/", "/docs"]);
    assert_eq!(run("shared-with:ann"), ["/", "/docs"]);
    assert_eq!(run("shared-with:cy"), Vec::<String>::new());
    // Windows' 1 to 99 rating in stars; a text file is not asked, and 0 is no rating.
    assert_eq!(run("rating:4"), ["/photo.jpg"]);
    assert_eq!(run("rating:>=4"), ["/photo.jpg", "/song.mp3"]);
    assert_eq!(run("rating:"), ["/photo.jpg", "/song.mp3"]);
    assert_eq!(run("file: !rating:"), ["/other.flac", "/song.txt", "/tool.exe"]);
    assert_eq!(run("people:john"), ["/photo.jpg"]);
    // Any Windows property by its canonical name, as Windows writes it (#35): text, and a number by its digits.
    assert_eq!(run("System.Author:lee"), ["/photo.jpg"]);
    assert_eq!(run("System.Image.HorizontalSize:1920"), ["/photo.jpg"]);
    assert_eq!(run("file: !System.Author:"), ["/other.flac", "/song.mp3", "/song.txt", "/tool.exe"]);
    assert_eq!(run("people:\"jane doe\""), ["/photo.jpg"]);
}

/// A Shell Link file: the header with `flags`, then `body` (link information and strings).
fn shell_link(flags: u32, body: &[u8]) -> &'static [u8] {
    let mut out = vec![0u8; 0x4C];
    out[0] = 0x4C;
    out[4..20].copy_from_slice(&[1, 0x14, 2, 0, 0, 0, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46]);
    out[0x14..0x18].copy_from_slice(&flags.to_le_bytes());
    out.extend_from_slice(body);
    Box::leak(out.into_boxed_slice())
}

/// Link information with a local base path or a network share, and a path suffix.
fn link_info(local: Option<&str>, share: Option<&str>, suffix: &str) -> Vec<u8> {
    let header = 0x1Cusize;
    let mut strings = Vec::new();
    let mut field = [0u32; 4]; // local base path, network link, suffix offsets; flags
    if let Some(path) = local {
        field[0] = (header + strings.len()) as u32;
        strings.extend_from_slice(path.as_bytes());
        strings.push(0);
        field[3] |= 1;
    }
    if let Some(name) = share {
        field[1] = (header + strings.len()) as u32;
        let mut network = vec![0u8; 0x14];
        network[8..12].copy_from_slice(&0x14u32.to_le_bytes());
        network.extend_from_slice(name.as_bytes());
        network.push(0);
        let size = network.len() as u32;
        network[0..4].copy_from_slice(&size.to_le_bytes());
        strings.extend_from_slice(&network);
        field[3] |= 2;
    }
    field[2] = (header + strings.len()) as u32;
    strings.extend_from_slice(suffix.as_bytes());
    strings.push(0);
    let mut out = Vec::new();
    out.extend_from_slice(&((header + strings.len()) as u32).to_le_bytes());
    out.extend_from_slice(&(header as u32).to_le_bytes());
    out.extend_from_slice(&field[3].to_le_bytes());
    out.extend_from_slice(&0u32.to_le_bytes()); // volume id offset (not read)
    out.extend_from_slice(&field[0].to_le_bytes());
    out.extend_from_slice(&field[1].to_le_bytes());
    out.extend_from_slice(&field[2].to_le_bytes());
    out.extend_from_slice(&strings);
    out
}

#[test]
fn shortcut_target_and_url_are_read_from_shortcut_files() {
    let local = shell_link(0x2, &link_info(Some(r"C:\Tools\app.exe"), None, ""));
    let network = shell_link(0x2, &link_info(None, Some(r"\\server\share"), r"docs\plan.docx"));
    // A relative path only, in UTF-16: a name string, then the relative path.
    let mut strings = Vec::new();
    for text in ["My tool", r"..\bin\run.cmd"] {
        let units: Vec<u16> = text.encode_utf16().collect();
        strings.extend_from_slice(&(units.len() as u16).to_le_bytes());
        strings.extend(units.iter().flat_map(|u| u.to_le_bytes()));
    }
    let relative = shell_link(0x4 | 0x8 | 0x80, &strings);
    // Shell items only, with the path in an environment variable block (a variable no process has stays as it is).
    let mut block = Vec::new();
    block.extend_from_slice(&0x314u32.to_le_bytes());
    block.extend_from_slice(&0xA000_0001u32.to_le_bytes());
    let path = r"%NO_SUCH_EVERYWHERE_VARIABLE%\system32\mstsc.exe";
    let mut ansi = path.as_bytes().to_vec();
    ansi.resize(260, 0);
    block.extend_from_slice(&ansi);
    let mut wide: Vec<u8> = path.encode_utf16().flat_map(u16::to_le_bytes).collect();
    wide.resize(520, 0);
    block.extend_from_slice(&wide);
    block.extend_from_slice(&0u32.to_le_bytes());
    let mut items = vec![2u8, 0, 0, 0]; // an empty shell item list: its size, then the terminator
    items.extend_from_slice(&block);
    let expanded = shell_link(0x1 | 0x80 | 0x200, &items);
    let url: &'static [u8] = b"\xEF\xBB\xBF[DEFAULT]\r\nBASEURL=https://wrong.example/\r\n[InternetShortcut]\r\nURL=https://example.com/page\r\n";
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    let mut files = vec![None];
    for (name, text) in [
        ("app.lnk", local),
        ("Plan.LNK", network),
        ("run.lnk", relative),
        ("mstsc.lnk", expanded),
        ("site.url", url),
        ("not-a-link.bin", local),
        ("broken.lnk", &local[..0x50]),
    ] {
        b.push(name.as_bytes(), root, text.len() as u64, 0, 0).unwrap();
        files.push(Some(text));
    }
    let idx = b.build();
    let src = Files(files, std::sync::atomic::AtomicUsize::new(0));
    let run = |q: &str| -> Vec<String> {
        let mut v: Vec<String> = idx
            .query_full(q, &opts(), None, Some(&src))
            .unwrap_or_else(|e| panic!("{q}: {e}"))
            .iter()
            .map(|&id| slashed(&idx, id))
            .collect();
        v.sort();
        v
    };
    assert_eq!(run(r"shortcut-target:tools\app.exe"), ["/app.lnk"]);
    assert_eq!(run(r"shortcut-target:\\server\share\docs\plan"), ["/Plan.LNK"]);
    assert_eq!(run(r"shortcut-target:bin\run.cmd"), ["/run.lnk"]);
    assert_eq!(run("shortcut-target:mstsc"), ["/mstsc.lnk"]);
    assert_eq!(run(r"shortcut-target:%no_such_everywhere_variable%\system32\mstsc.exe"), ["/mstsc.lnk"]);
    assert_eq!(run("shortcut-target:?*"), ["/Plan.LNK", "/app.lnk", "/mstsc.lnk", "/run.lnk"]);
    assert_eq!(run("url:example.com/page"), ["/site.url"]);
    assert_eq!(run("url:wrong"), Vec::<String>::new());
    // Only shortcut files are read: the same bytes under another name are not a shortcut.
    let before = src.1.load(std::sync::atomic::Ordering::Relaxed);
    assert_eq!(run("shortcut-target:app.exe"), ["/app.lnk"]);
    let opened = src.1.load(std::sync::atomic::Ordering::Relaxed) - before;
    assert_eq!(opened, 5, "the five .lnk files, not the .bin or .url");
}

#[test]
fn binary_and_hex_search_bytes() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    let mut files = vec![None];
    let png: &'static [u8] = b"\x89PNG\r\n\x1A\n\x00\x00\x00\rIHDR";
    let inside: &'static [u8] = b"text \x89PNG\r\n\x1A\n then";
    let data: &'static [u8] = b"\x00\x00\x01\x10abc123";
    let upper: &'static [u8] = b"ABC123";
    for (name, text) in [("a.png", png), ("b.txt", inside), ("c.bin", data), ("Hello.txt", upper)] {
        b.push(name.as_bytes(), root, text.len() as u64, 0, 0).unwrap();
        files.push(Some(text));
    }
    let idx = b.build();
    let src = Files(files, std::sync::atomic::AtomicUsize::new(0));
    let run = |q: &str| -> Vec<String> {
        let mut v: Vec<String> = idx
            .query_full(q, &opts(), None, Some(&src))
            .unwrap_or_else(|e| panic!("{q}: {e}"))
            .iter()
            .map(|&id| slashed(&idx, id))
            .collect();
        v.sort();
        v
    };
    // The manual's examples: bytes with \x escapes, plain ASCII, and a file signature at the start only.
    assert_eq!(run(r"binary:content:\x00\x00\x01\x10"), ["/c.bin"]);
    assert_eq!(run("binary:content:abc123"), ["/c.bin"]);
    assert_eq!(run("hex:content:89504E47"), ["/a.png", "/b.txt"]);
    assert_eq!(run("hex:startwith:content:89504E47"), ["/a.png"]);
    assert_eq!(run(r"binary:startwith:content:\x89PNG"), ["/a.png"]);
    // Bytes are bytes: no case folding.
    assert_eq!(run("hex:content:616263"), ["/c.bin"]);
    // Without content:, the bytes are the text of a name: 48656C6C6F is "Hello".
    assert_eq!(run("hex:48656C6C6F"), ["/Hello.txt"]);
    assert_eq!(run(r"binary:\x48ello"), ["/Hello.txt"]);
    assert!(idx.query_full("hex:4", &opts(), None, Some(&src)).is_err());
    assert!(idx.query_full("hex:zz", &opts(), None, Some(&src)).is_err());
    assert!(idx.query_full(r"binary:content:\x4", &opts(), None, Some(&src)).is_err());
    assert!(idx.query_full("hex:FF", &opts(), None, Some(&src)).is_err());
}

#[test]
fn contents_are_searched_and_hashed() {
    let mut b = IndexBuilder::new();
    let mut add = |parent: u32, name: &str, text: Option<&'static [u8]>| {
        let size = text.map_or(0, |t| t.len() as u64);
        let id = b.push(name.as_bytes(), parent, size, 0, if text.is_none() { FLAG_DIR } else { 0 }).unwrap();
        (id, text)
    };
    let root = add(NO_PARENT, "/", None).0;
    let mut files = vec![None];
    for (name, text) in [
        ("a.txt", &b"abc"[..]),
        ("b.txt", b"abc"),
        ("c.txt", b"Hello World"),
        ("d.bin", b"xyz"),
        ("e.txt", b"abd"),
        ("f.txt", b"a longer file"),
    ] {
        let (id, _) = add(root, name, Some(text));
        assert_eq!(id as usize, files.len());
        files.push(Some(text));
    }
    let idx = b.build();
    let src = Files(files, std::sync::atomic::AtomicUsize::new(0));
    let run = |q: &str| -> Vec<String> {
        let mut v: Vec<String> = idx
            .query_full(q, &opts(), None, Some(&src))
            .unwrap_or_else(|e| panic!("{q}: {e}"))
            .iter()
            .map(|&id| slashed(&idx, id))
            .collect();
        v.sort();
        v
    };
    let reads = || src.1.swap(0, std::sync::atomic::Ordering::Relaxed);

    assert_eq!(run("content:hello"), ["/c.txt"]);
    assert_eq!(reads(), 6); // every file, no folders
    assert_eq!(run("case:content:hello"), Vec::<String>::new());
    assert_eq!(run("content:\"abc\""), ["/a.txt", "/b.txt"]);
    assert_eq!(run("!content:abc ext:txt"), ["/c.txt", "/e.txt", "/f.txt"]);
    reads();
    // The cheap terms narrow the files first: only the one .bin file is opened.
    assert_eq!(run("content:xyz ext:bin"), ["/d.bin"]);
    assert_eq!(reads(), 1);
    // Size on disk is whole blocks and is looked up only for files, narrowed first.
    assert_eq!(run("size-on-disk:4096 ext:bin"), ["/d.bin"]);
    assert_eq!(reads(), 1);
    assert_eq!(run("size-on-disk:>4kb"), Vec::<String>::new());
    assert_eq!(run("size-on-disk:>3kb ext:bin"), ["/d.bin"]); // 4096 is over 3072, though within 3 to 4 KB
    assert_eq!(run("sizeondisk:0"), Vec::<String>::new());
    assert_eq!(run("size-on-disk:4kb size:>5"), ["/c.txt", "/f.txt"]);
    assert!(idx.query_full("size-on-disk:1", &opts(), None, None).is_err());
    assert_eq!(run("hard-link-count:2"), ["/a.txt", "/b.txt"]);
    assert_eq!(run("hardlinkcount:>1 ext:txt"), ["/a.txt", "/b.txt"]);
    reads();
    assert_eq!(run("hard-link-count:1 ext:bin"), ["/d.bin"]);
    assert_eq!(reads(), 1);
    assert!(idx.query_full("hard-link-count:1", &opts(), None, None).is_err());
    // File IDs: folders have one; decimal, hex with 0x, a range and the `frn:` spelling.
    assert_eq!(run("file-id:100"), ["/"]);
    assert_eq!(run("file-id:101"), ["/a.txt"]);
    assert_eq!(run("frn:0x65"), ["/a.txt"]);
    assert_eq!(run("file-id:102..103"), ["/b.txt", "/c.txt"]);
    assert_eq!(run("fileid:>103 ext:txt"), ["/e.txt", "/f.txt"]);
    // Any name of the file: a.txt and b.txt are two names of one file; case follows `case:`.
    assert_eq!(run("hard-link-filenames:b.txt"), ["/a.txt", "/b.txt"]);
    assert_eq!(run("hard-link-filename:A.TXT"), ["/a.txt", "/b.txt"]);
    assert_eq!(run("case:hard-link-filenames:a.txt"), Vec::<String>::new());
    assert_eq!(run("hard-link-filenames:own4"), ["/d.bin"]);
    assert_eq!(run("hard-link-filenames:/own"), ["/c.txt", "/d.bin", "/e.txt", "/f.txt"]);
    assert!(idx.query_full("hard-link-filenames:x", &opts(), None, None).is_err());
    assert_eq!(run("parent-file-id:100 ext:bin"), ["/d.bin"]);
    assert_eq!(run("parentfrn:0x64").len(), 6);
    assert_eq!(run("parent-file-id:7"), Vec::<String>::new());
    assert!(idx.query_full("parent-file-id:1", &opts(), None, None).is_err());
    assert!(idx.query_full("file-id:abc", &opts(), None, Some(&src)).is_err());
    assert!(idx.query_full("file-id:1", &opts(), None, None).is_err());
    reads();
    assert_eq!(run("ext:bin|ext:txt content:abd"), ["/e.txt"]);
    assert_eq!(run("content:abd|content:xyz"), ["/d.bin", "/e.txt"]);
    // SHA-256 of "abc".
    let abc = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
    assert_eq!(run(&format!("sha256:{abc}")), ["/a.txt", "/b.txt"]);
    assert_eq!(run(&format!("SHA256:{}", abc.to_uppercase())), ["/a.txt", "/b.txt"]);
    assert_eq!(run("md5:900150983cd24fb0d6963f7d28e17f72"), ["/a.txt", "/b.txt"]);
    assert_eq!(run("sha1:a9993e364706816aba3e25717850c26c9cd0d89d"), ["/a.txt", "/b.txt"]);
    assert_eq!(run("crc32:352441c2"), ["/a.txt", "/b.txt"]);
    assert_eq!(run("crc64:2CD8094A1A277627"), ["/a.txt", "/b.txt"]);
    reads();
    // Duplicates by contents: only files of the same size are read.
    assert_eq!(run("dupe:sha256"), ["/a.txt", "/b.txt"]);
    assert_eq!(reads(), 4); // a, b, d and e share a size (3); c and f are alone
    assert_eq!(run("dupe:crc64"), ["/a.txt", "/b.txt"]);
    reads();
    assert_eq!(run("dupe:size;sha1"), ["/a.txt", "/b.txt"]);
    assert_eq!(run("file: unique:md5"), ["/c.txt", "/d.bin", "/e.txt", "/f.txt"]);
    assert_eq!(run("file: distinct:md5"), ["/a.txt", "/c.txt", "/d.bin", "/e.txt", "/f.txt"]);
    assert_eq!(run("ext:txt dupe:crc32"), ["/a.txt", "/b.txt"]);
}

#[test]
fn what_was_opened_from_the_program_is_found_by_count_and_date() {
    let idx = tree();
    let find =
        |q: &str| idx.query(&format!("{q} file:"), &opts()).unwrap_or_else(|e| panic!("{q}: {e}")).len();
    let named = |name: &str| (0..idx.len() as u32).find(|&id| idx.name(id) == name.as_bytes()).unwrap();
    let (notes, old) = (named("notes.txt"), named("old.txt"));
    let mut runs = Runs::new();
    runs.insert(notes, (3, unix_to_filetime(at(2026, 11, 13, 8), 0)));
    runs.insert(old, (1, unix_to_filetime(at(2020, 5, 17, 10), 0)));
    let with = QueryOptions { runs: Some(std::sync::Arc::new(runs)), ..opts() };
    let names = |q: &str| {
        let mut v: Vec<String> = idx
            .query(q, &with)
            .unwrap_or_else(|e| panic!("{q}: {e}"))
            .iter()
            .map(|&id| slashed(&idx, id))
            .collect();
        v.sort();
        v
    };
    assert_eq!(names("run-count:3"), ["/home/Docs/notes.txt"]);
    assert_eq!(names("run-count:>=1 file:"), ["/home/Docs/notes.txt", "/home/Docs/old.txt"]);
    assert_eq!(names("run-count: file:"), ["/home/Docs/notes.txt", "/home/Docs/old.txt"]);
    assert_eq!(names("runcount:>1"), ["/home/Docs/notes.txt"]);
    assert_eq!(names("date-run:2020"), ["/home/Docs/old.txt"]);
    assert_eq!(names("dr:2026-11-13"), ["/home/Docs/notes.txt"]);
    assert_eq!(names("date-run: file:"), ["/home/Docs/notes.txt", "/home/Docs/old.txt"]);
    // Items never opened have no date, so no date range holds for them.
    assert!(names("date-run:<2000").is_empty());
    // Without a history nothing was opened.
    assert_eq!(find("run-count:>0"), 0);
    assert_eq!(find("run-count:0"), find(""));
}

#[test]
fn folders_share_their_size_with_folders() {
    let mut b = crate::IndexBuilder::new();
    let root = b.push(b"/x", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    let folder = b.push(b"folder", root, 0, 0, FLAG_DIR).unwrap();
    b.push(b"in", folder, 7, 0, 0).unwrap();
    b.push(b"bare", root, 0, 0, FLAG_DIR).unwrap();
    b.push(b"nothing", root, 0, 0, 0).unwrap();
    b.push(b"empty", root, 0, 0, FLAG_DIR).unwrap();
    let idx = b.build();
    let with = QueryOptions { folder_totals: Some(std::sync::Arc::new(idx.folder_totals())), ..opts() };
    assert_eq!(idx.query("dupe:size", &with).unwrap(), [0, 1, 3, 5]);
    assert!(idx.query("dupe:size", &opts()).unwrap().is_empty());
}

#[test]
fn folders_have_the_size_of_what_they_hold() {
    let idx = tree();
    let with = QueryOptions { folder_totals: Some(std::sync::Arc::new(idx.folder_totals())), ..opts() };
    let names = |q: &str| {
        let mut v: Vec<String> = idx
            .query(q, &with)
            .unwrap_or_else(|e| panic!("{q}: {e}"))
            .iter()
            .map(|&id| slashed(&idx, id))
            .collect();
        v.sort();
        v
    };
    // Docs holds 1500 + 10 + 5,000,000 + 20 + 0 bytes; pics 2 MiB + 4096 + 3000.
    assert_eq!(names("folder: size:>5000000"), ["/", "/home", "/home/Docs"]);
    assert_eq!(names("folder: size:2mb..3mb"), ["/home/pics"]);
    assert_eq!(names("folder: size:5001530"), ["/home/Docs"]);
    // Files still match as before, and no size is unknown.
    assert_eq!(names("size:5000000"), ["/home/Docs/old.txt"]);
    assert!(names("size:unknown").is_empty());
    // Without totals folders have no size, as before.
    assert!(run(&idx, "folder: size:>5000000").is_empty());
}

#[test]
fn duplicate_options_distinct_and_unique() {
    let mut b = IndexBuilder::new();
    let mut add = |parent: u32, name: &str, size: u64, dir: bool| {
        b.push(name.as_bytes(), parent, size, 0, if dir { FLAG_DIR } else { 0 }).unwrap()
    };
    let root = add(NO_PARENT, "/", 0, true);
    let (a, bb, c) = (add(root, "a", 0, true), add(root, "b", 0, true), add(root, "c", 0, true));
    add(a, "photo.jpg", 100, false);
    add(a, "note.txt", 5, false);
    add(bb, "photo.jpg", 200, false);
    add(bb, "other.txt", 5, false);
    add(c, "Photo.JPG", 100, false);
    add(c, "x.bin", 100, false);
    let idx = b.build();

    // dupe-min and dupe-max choose groups by how many there are.
    assert_eq!(run(&idx, "dupe:size dupe-min:3"), ["/a/photo.jpg", "/c/Photo.JPG", "/c/x.bin"]);
    assert_eq!(run(&idx, "dupe:size dupe-max:2"), ["/a/note.txt", "/b/other.txt"]);
    assert_eq!(run(&idx, "dupe:size dupe-min:2 dupe-max:2"), ["/a/note.txt", "/b/other.txt"]);
    assert_eq!(run(&idx, "dupe:size dupe-min:4"), Vec::<String>::new());
    assert_eq!(run(&idx, "dupe-max:3 dupe:name"), ["/a/photo.jpg", "/b/photo.jpg", "/c/Photo.JPG"]); // order of terms does not matter
    // dupe-count limits how many of each group are shown.
    assert_eq!(
        run(&idx, "dupe:size dupe-count:2"),
        ["/a/note.txt", "/a/photo.jpg", "/b/other.txt", "/c/Photo.JPG"]
    );
    assert_eq!(run(&idx, "dupe:size dupe-count:1"), ["/a/note.txt", "/a/photo.jpg"]);
    // dupe-from keeps the groups that have an entry in the folder, or in a folder matching a pattern.
    assert_eq!(run(&idx, "dupe:size dupe-from:/b"), ["/a/note.txt", "/b/other.txt"]);
    assert_eq!(run(&idx, "dupe:size dupe-from:/c"), ["/a/photo.jpg", "/c/Photo.JPG", "/c/x.bin"]);
    assert_eq!(run(&idx, "dupe:size dupe-from:/c/"), ["/a/photo.jpg", "/c/Photo.JPG", "/c/x.bin"]);
    assert_eq!(run(&idx, "dupe:size dupe-from:/[bc]"), Vec::<String>::new()); // a pattern needs a wildcard to be one
    assert_eq!(
        run(&idx, "dupe:size dupe-from:/?"),
        ["/a/note.txt", "/a/photo.jpg", "/b/other.txt", "/c/Photo.JPG", "/c/x.bin"]
    );
    assert_eq!(run(&idx, "dupe:size dupe-from:/nowhere"), Vec::<String>::new());
    assert_eq!(run(&idx, "dupe:size dupe-from:/B"), ["/a/note.txt", "/b/other.txt"]);
    assert_eq!(run(&idx, "dupe:size case:dupe-from:/B"), Vec::<String>::new()); // `case:` applies to its own term
    assert_eq!(run(&idx, "dupe:size case:dupe-from:/b"), ["/a/note.txt", "/b/other.txt"]);
    // An option with nothing to refine changes nothing.
    assert_eq!(run(&idx, "ext:txt dupe-min:9").len(), 2);

    // distinct: the first of each group; unique: those with no match.
    assert_eq!(run(&idx, "file: distinct:"), ["/a/note.txt", "/a/photo.jpg", "/b/other.txt", "/c/x.bin"]);
    assert_eq!(run(&idx, "file: distinct:ext"), ["/a/note.txt", "/a/photo.jpg", "/c/x.bin"]);
    assert_eq!(run(&idx, "file: distinct:size"), ["/a/note.txt", "/a/photo.jpg", "/b/photo.jpg"]);
    // distinct-sort: decides which of a group is shown.
    assert_eq!(
        run(&idx, "file: distinct: distinct-sort:size-descending"),
        ["/a/note.txt", "/b/other.txt", "/b/photo.jpg", "/c/x.bin"]
    );
    assert_eq!(
        run(&idx, "file: distinct:name distinct-sort:name;size-descending"),
        ["/a/note.txt", "/b/other.txt", "/b/photo.jpg", "/c/x.bin"]
    );
    assert_eq!(
        run(&idx, "file: distinct: distinct-sort:path-descending"),
        ["/a/note.txt", "/b/other.txt", "/c/Photo.JPG", "/c/x.bin"]
    );
    // Equal on every key: the earliest in the index.
    assert_eq!(
        run(&idx, "file: distinct:ext distinct-sort:size"),
        ["/a/note.txt", "/a/photo.jpg", "/c/x.bin"]
    );
    assert!(idx.query("distinct-sort:title distinct:", &opts()).is_err());
    assert!(idx.query("distinct-sort: distinct:", &opts()).is_err());
    assert!(idx.query("distinct-sort:nothing distinct:", &opts()).is_err());
    assert_eq!(
        run(&idx, "file: case:distinct:"),
        ["/a/note.txt", "/a/photo.jpg", "/b/other.txt", "/c/Photo.JPG", "/c/x.bin"]
    );
    assert_eq!(run(&idx, "file: unique:"), ["/a/note.txt", "/b/other.txt", "/c/x.bin"]);
    assert_eq!(run(&idx, "file: unique:size"), ["/b/photo.jpg"]);
    assert_eq!(
        run(&idx, "file: unique:name;size"),
        ["/a/note.txt", "/b/other.txt", "/b/photo.jpg", "/c/x.bin"]
    );
    assert_eq!(run(&idx, "ext:jpg unique:size"), ["/b/photo.jpg"]);
    // Names that occur once: the root and three folders, and note.txt, other.txt and x.bin.
    assert_eq!(run(&idx, "unique:name").len(), 7);
    // Reading contents needs a source of them, which plain `query` has none of.
    for query in [
        "dupe:size;sha256",
        "unique:md5",
        "distinct:crc32",
        "sha1:0000000000000000000000000000000000000000",
        "content:abc",
    ] {
        assert!(error(&idx, query).contains("not available here"), "{query}");
    }
    assert!(error(&idx, "dupe:crc65").contains("not supported yet"));
    assert!(error(&idx, "dupe-count:x").contains("number"));
}

#[test]
fn unicode_and_deleted() {
    let idx = tree();
    assert_eq!(names(&idx, "ärger"), want(&["Ärger.txt"]));
    assert_eq!(names(&idx, "ÄRGER"), want(&["Ärger.txt"]));
    assert_eq!(names(&idx, "case:ÄRGER"), want(&[]));
    assert_eq!(names(&idx, "*ÄRGER*"), want(&["Ärger.txt"]));
    let (idx, _) = idx.apply(&[
        Change::Remove { path: "/home/pics".into() },
        Change::Upsert {
            path: "/tmp/new cat.txt".into(),
            size: 1,
            mtime: 0,
            flags: 0,
            perm: Perm::OPEN,
            stamps: Default::default(),
        },
    ]);
    // Removed entries and everything below them are gone, whatever the term looks at.
    assert_eq!(names(&idx, "cat"), want(&["category.txt", "new cat.txt"]));
    assert_eq!(names(&idx, "!cat ext:png"), want(&[]));
    assert_eq!(run(&idx, "infolder:/home").len(), 11);
    assert_eq!(names(&idx, "size:>1mb"), want(&["old.txt"]));
    assert_eq!(names(&idx, "*.jpg"), want(&[]));
    assert_eq!(names(&idx, "regex:png"), want(&[]));
    assert_eq!(names(&idx, "path:pics"), want(&[]));
}

#[test]
fn duplicates_can_group_attributes_and_combine_keys() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    for (name, size, attrs) in [("a", 1, 0x20), ("b", 1, 0x20), ("c", 2, 0x20), ("d", 1, 0x2)] {
        b.push_full(
            name.as_bytes(),
            root,
            size,
            0,
            0,
            Perm { uid: 0, gid: 0, mode: 0o644 },
            crate::Stamps { attrs, ..Default::default() },
        )
        .unwrap();
    }
    let idx = b.build();
    assert_eq!(names(&idx, "file: dupe:attributes"), want(&["a", "b", "c"]));
    assert_eq!(names(&idx, "file: dupe:size;attributes"), want(&["a", "b"]));
    assert_eq!(names(&idx, "file: unique:attributes"), want(&["d"]));
    assert_eq!(names(&idx, "file: dupe:attrib"), want(&["a", "b", "c"]));
}

/// Offline: the content is not on this disk (the offline attribute, or a cloud file fetched when opened or read).
#[test]
fn offline_and_online_come_from_the_attributes() {
    use crate::{IndexBuilder, Stamps};
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    for (name, attrs) in
        [("here.txt", 0x20), ("cloud.doc", 0x40_0020), ("opened.doc", 0x4_0020), ("tape.bak", 0x1020)]
    {
        let stamps = Stamps { attrs, ..Stamps::default() };
        b.push_full(name.as_bytes(), root, 1, 0, 0, Perm { uid: 0, gid: 0, mode: 0o644 }, stamps).unwrap();
    }
    let idx = b.build();
    assert_eq!(names(&idx, "offline:"), want(&["cloud.doc", "opened.doc", "tape.bak"]));
    assert_eq!(names(&idx, "online:no"), want(&["cloud.doc", "opened.doc", "tape.bak"]));
    assert_eq!(names(&idx, "online: file:"), want(&["here.txt"]));
    assert_eq!(names(&idx, "offline:no file:"), want(&["here.txt"]));
}

#[test]
fn created_accessed_changed_and_attributes() {
    use crate::{FLAG_SYMLINK, IndexBuilder, Stamps};
    let ft = |secs: i64| unix_to_filetime(secs, 0);
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    let add = |b: &mut IndexBuilder, name: &str, flags: u8, mode: u16, stamps: Stamps| {
        b.push_full(name.as_bytes(), root, 1, 0, flags, Perm { uid: 0, gid: 0, mode }, stamps).unwrap();
    };
    let none = Stamps::default();
    add(
        &mut b,
        "a.txt",
        0,
        0o644,
        Stamps { created: ft(NOW), accessed: ft(1_592_231_400), changed: ft(NOW), attrs: 0, recent: 0 },
    );
    add(&mut b, "b.txt", 0, 0o444, Stamps { created: ft(1_551_520_800), ..none });
    add(&mut b, ".hidden", 0, 0o644, none);
    add(&mut b, "link", FLAG_SYMLINK, 0o777, none);
    add(&mut b, "dir", FLAG_DIR, 0o755, none);
    add(&mut b, "win.sys", 0, 0o644, Stamps { attrs: 0x2006, ..none }); // system, hidden, not indexed
    let idx = b.build();
    assert_eq!(names(&idx, "dc:today"), want(&["a.txt"]));
    assert_eq!(names(&idx, "date-created:2019"), want(&["b.txt"]));
    assert_eq!(names(&idx, "da:2020-06"), want(&["a.txt"]));
    assert_eq!(names(&idx, "dateaccessed:2020"), want(&["a.txt"]));
    assert_eq!(names(&idx, "datechanged:today"), want(&["a.txt"]));
    assert_eq!(names(&idx, "dc:unknown file:").len(), 3);
    assert_eq!(names(&idx, "dcyear:2019"), want(&["b.txt"]));
    assert_eq!(names(&idx, "date-created-year:2018..2019"), want(&["b.txt"]));
    assert_eq!(names(&idx, "dcmonth:march"), want(&["b.txt"]));
    assert_eq!(names(&idx, "dcmonth:3"), want(&["b.txt"]));
    assert_eq!(names(&idx, "dcday:2"), want(&["b.txt"]));
    assert_eq!(names(&idx, "dchour:10"), want(&["b.txt"]));
    assert_eq!(names(&idx, "dcdow:saturday"), want(&["b.txt"]));
    assert_eq!(names(&idx, "dctime:9am..11am"), want(&["b.txt"]));
    assert_eq!(names(&idx, "dctime:10:00"), want(&["b.txt"]));
    assert_eq!(names(&idx, "dctime:11am..11:59am"), want(&[]));
    assert_eq!(names(&idx, "dctime:12pm file:"), want(&["a.txt"]));
    assert_eq!(names(&idx, "dahour:14"), want(&["a.txt"]));
    // A time zone east of UTC moves the hour.
    let east = QueryOptions { utc_offset: 3600, ..opts() };
    assert_eq!(idx.query("dchour:11", &east).unwrap().len(), 1);
    // Attributes: stored ones win; otherwise they come from the kind, mode and name.
    assert_eq!(names(&idx, "attributes:r"), want(&["b.txt"]));
    assert_eq!(names(&idx, "attrib:h"), want(&[".hidden", "win.sys"]));
    assert_eq!(names(&idx, "attr:l"), want(&["link"]));
    assert_eq!(names(&idx, "attributes:d"), want(&["", "dir"]));
    assert_eq!(names(&idx, "attributes:0x10"), want(&["", "dir"]));
    assert_eq!(names(&idx, "attributes:hs"), want(&["win.sys"]));
    assert_eq!(names(&idx, "attributes:0x2000"), want(&["win.sys"]));
    assert_eq!(names(&idx, "attributes:n"), want(&["a.txt"]));
    assert!(error(&idx, "attributes:q").contains("attribute"));
    assert!(error(&idx, "dcmonth:smarch").contains("month"));
    assert!(error(&idx, "dchour:25").contains("hour"));
    assert!(error(&idx, "dctime:25:00").contains("time"));
    // Owners: by number, and by name (root is user 0 everywhere). Unix owners; Windows owners are accounts.
    #[cfg(unix)]
    {
        assert_eq!(names(&idx, "owner:0 file:").len(), 5);
        assert_eq!(names(&idx, "owner:4242"), want(&[]));
        assert_eq!(names(&idx, "owner:root file:").len(), 5);
        assert_eq!(names(&idx, "owner:nosuchaccountexists"), want(&[]));
    }
    // Sorting by a date, and grouping by one.
    let by = |key| {
        let mut ids: Vec<u32> = (0..idx.len() as u32).collect();
        idx.sort_hits(&mut ids, key, false);
        ids.iter().map(|&i| String::from_utf8_lossy(idx.name(i)).into_owned()).collect::<Vec<_>>()
    };
    let created = by(crate::SortKey::Created);
    assert_eq!(created.last().map(String::as_str), Some("a.txt"));
    assert_eq!(created[created.len() - 2], "b.txt");
    assert_eq!(names(&idx, "dupe:dc file:"), want(&[".hidden", "link", "win.sys"]));
}

/// The tag and picture properties that had no search of their own in a test.
#[test]
fn more_tags_and_picture_facts_are_search_functions() {
    use crate::props::PropStore;
    use crate::{IndexBuilder, Perm};
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    let open = Perm { uid: 1000, gid: 1000, mode: 0o644 };
    let song = b.push_with(b"song.flac", root, 1000, 0, 0, open).unwrap();
    let photo = b.push_with(b"photo.jpg", root, 1000, 0, 0, open).unwrap();
    let text = b.push_with(b"notes.txt", root, 1000, 0, 0, open).unwrap();
    b.push_with(b"other.bin", root, 1000, 0, 0, open).unwrap();
    let idx = b.build();
    let mut store = PropStore::new();
    let song_props = Props {
        album_artist: Some("The Band".into()),
        bits_per_sample: 24,
        audio_format: Some("FLAC".into()),
        comment: Some("live take".into()),
        composer: Some("Clara Schumann".into()),
        conductor: Some("Karl Böhm".into()),
        copyright: Some("2001 Label".into()),
        description: Some("second movement".into()),
        encoded_by: Some("encoder 1.0".into()),
        publisher: Some("Label Records".into()),
        beats_per_minute: 96,
        ..Props::default()
    };
    store.insert(&idx, song, song_props);
    let photo_props = Props {
        camera_model: Some("Model X100".into()),
        horizontal_resolution: 300,
        vertical_resolution: 72,
        ..Props::default()
    };
    store.insert(&idx, photo, photo_props);
    store.insert(&idx, text, Props { line_count: 42, ..Props::default() });
    store.attach(&idx);
    let q = |query: &str| {
        let mut v: Vec<String> = idx
            .query_with(query, &opts(), Some(&store))
            .unwrap_or_else(|e| panic!("{query}: {e}"))
            .iter()
            .map(|&i| String::from_utf8_lossy(idx.name(i)).into_owned())
            .collect();
        v.sort();
        v
    };
    for query in [
        "album-artist:band",
        "audio-bits-per-sample:24",
        "audio-format:flac",
        "comment:live",
        "composer:schumann",
        "conductor:böhm",
        "copyright:2001",
        "description:movement",
        "encoded-by:encoder",
        "publisher:records",
        "beats-per-minute:96",
    ] {
        assert_eq!(q(query), want(&["song.flac"]), "{query}");
    }
    assert_eq!(q("camera-model:x100"), want(&["photo.jpg"]));
    assert_eq!(q("horizontal-resolution:300"), want(&["photo.jpg"]));
    assert_eq!(q("vertical-resolution:72"), want(&["photo.jpg"]));
    assert_eq!(q("vertical-resolution:300"), want(&[]));
    assert_eq!(q("line-count:42"), want(&["notes.txt"]));
    assert_eq!(q("line-count:>42"), want(&[]));
}

#[test]
fn properties_read_from_file_contents() {
    use crate::props::PropStore;
    use crate::{IndexBuilder, Perm};
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    let open = Perm { uid: 1000, gid: 1000, mode: 0o644 };
    let private = Perm { uid: 1000, gid: 1000, mode: 0o600 };
    let mut add = |name: &str, perm| b.push_with(name.as_bytes(), root, 1000, 0, 0, perm).unwrap();
    let song = add("song.mp3", open);
    let secret = add("secret.mp3", private);
    let photo = add("photo.jpg", open);
    let clip = add("clip.mp4", open);
    let report = add("report.docx", open);
    let mail = add("note.eml", open);
    add("plain.txt", open);
    let idx = b.build();
    let mut store = PropStore::new();
    let mut put = |id, f: &dyn Fn(&mut Props)| {
        let mut p = Props::default();
        f(&mut p);
        store.insert(&idx, id, p);
    };
    put(song, &|p| {
        p.title = Some("Blue Monday".into());
        p.artist = Some("New Order; Someone Else".into());
        p.album = Some("Power, Corruption & Lies".into());
        p.genre = Some("Electronic".into());
        p.track = 3;
        p.year = 1983;
        p.length_ms = 449_000;
        p.audio_bitrate = 320;
        p.sample_rate = 44_100;
        p.channels = 2;
        p.size = 1000;
        p.beats_per_minute = 120;
        p.initial_key = Some("F#m".into());
        p.mood = Some("Upbeat".into());
        p.period = Some("Baroque".into());
        p.part_of_set = Some("1/2".into());
        p.date_encoded = unix_to_filetime(at(2019, 3, 2, 0), 0);
    });
    put(secret, &|p| {
        p.artist = Some("New Order".into());
        p.year = 1983;
    });
    put(mail, &|p| {
        p.from = Some("Jean Dupont <jean@example.org>".into());
        p.to = Some("Ann <ann@example.com>, Bo <bo@example.com>".into());
        p.date_sent = unix_to_filetime(at(2020, 4, 1, 9), 0);
        p.date_received = unix_to_filetime(at(2020, 4, 2, 9), 0);
    });
    put(report, &|p| {
        p.content_status = Some("Final".into());
        p.date_content_created = unix_to_filetime(at(2021, 1, 5, 0), 0);
        p.date_printed = unix_to_filetime(at(2022, 7, 1, 0), 0);
        p.date_saved = unix_to_filetime(at(2023, 9, 9, 0), 0);
        p.document_content_type = Some("my content type".into());
        p.software = Some("Microsoft Office Word".into());
        p.total_editing_time_ms = 25 * 60_000;
        p.product_name = Some("Office Suite".into());
        p.product_version = Some("16.0 beta".into());
        p.file_version = Some("16.0.1234.5".into());
        p.trademarks = Some("Office is a trademark".into());
        p.signature_name = Some("Example Signer".into());
        p.signature_time = unix_to_filetime(at(2024, 7, 8, 9), 0);
    });
    put(photo, &|p| {
        p.width = 4000;
        p.height = 3000;
        p.bit_depth = 24;
        p.camera_maker = Some("ACME".into());
        p.iso_speed = 800;
        p.f_stop = 180;
        p.focal_length = 5000;
        p.exposure_us = 16_666; // 1/60
        p.lens_model = Some("ACME 50mm f/1.8".into());
        p.date_taken = unix_to_filetime(at(2019, 3, 2, 10), 0);
        p.focal_length_35mm = 77;
        p.brightness = 8_400;
        p.exposure_bias = -1_300;
        p.max_aperture = 290;
        p.subject_distance = 375;
        p.contrast = Some("Hard".into());
        p.saturation = Some("Low saturation".into());
        p.exposure_program = Some("Aperture Priority".into());
        p.flash_mode = Some("Flash, compulsory".into());
        p.light_source = Some("Daylight".into());
        p.metering_mode = Some("Pattern".into());
        p.white_balance = Some("Manual".into());
        p.exif_version = Some("0230".into());
        p.software = Some("TestCam".into());
    });
    put(clip, &|p| {
        p.subtitle_tracks = 2;
        p.width = 1920;
        p.height = 1080;
        p.length_ms = 90_500;
        p.size = 1_000_000;
        p.video_format = Some("H.264".into());
        p.frame_rate = 29_970;
        p.frame_count = 2_712;
        p.video_tracks = 1;
        p.audio_tracks = 2;
        p.authors = Some("Ann Lee".into());
        p.last_author = Some("Bo".into());
        p.company = Some("ACME Corp".into());
        p.page_count = 12;
        p.slide_count = 30;
        p.word_count = 4000;
        p.orientation = Some("Rotate 90 clockwise".into());
        p.subject = Some("Quarterly plan".into());
        p.keywords = Some("finance, q3".into());
        p.category = Some("Reports".into());
        p.video_bitrate = 4_500;
        p.latitude = 40_712_800; // 40.7128 N
        p.longitude = -74_006_000; // 74.006 W
        p.altitude = 1_050; // 10.5 m
        p.parental_rating = Some("PG".into());
        p.rating = 75;
        p.director = Some("Jane Doe".into());
        p.writer = Some("John Bo".into());
        p.producer = Some("Ann Lee".into());
        p.date_released = unix_to_filetime(at(2020, 5, 6, 0), 0);
    });
    store.attach(&idx);
    let q = |text: &str, caller: Option<(u32, Vec<u32>)>| {
        let o = QueryOptions { caller, ..opts() };
        let mut v: Vec<String> = idx
            .query_with(text, &o, Some(&store))
            .unwrap()
            .iter()
            .map(|&i| String::from_utf8_lossy(idx.name(i)).into_owned())
            .collect();
        v.sort();
        v
    };
    let owner = Some((1000, vec![1000]));
    let other = Some((2000, vec![2000]));
    assert_eq!(q("artist:order", owner.clone()), want(&["secret.mp3", "song.mp3"]));
    // Properties of a file the caller cannot read are not matched, so they cannot be guessed at.
    assert_eq!(q("artist:order", other.clone()), want(&["song.mp3"]));
    assert_eq!(q("artist:order", Some((0, vec![]))), want(&["secret.mp3", "song.mp3"]));
    assert_eq!(q("artist:order", None), want(&["secret.mp3", "song.mp3"]));
    assert_eq!(q("artist:someone", None), want(&["song.mp3"]));
    assert_eq!(q("artist:\"nobody\";someone", None), want(&["song.mp3"]));
    assert_eq!(q("whole:artist:\"new order\"", None), want(&["secret.mp3"]));
    assert_eq!(q("case:artist:order", None), want(&[]));
    assert_eq!(q("title:monday album:lies", None), want(&["song.mp3"]));
    assert_eq!(q("regex:genre:^elec", None), want(&["song.mp3"]));
    assert_eq!(q("album-artist:x", None), want(&[]));
    assert_eq!(q("year:1983", None), want(&["secret.mp3", "song.mp3"]));
    assert_eq!(q("year:1980..1989 track:>2", None), want(&["song.mp3"]));
    assert_eq!(q("length:7:29", None), want(&["song.mp3"]));
    assert_eq!(q("length:>7mins", None), want(&["song.mp3"]));
    assert_eq!(q("duration:1min30secs..2mins", None), want(&["clip.mp4"]));
    assert_eq!(q("length:7mins29secs", None), want(&["song.mp3"]));
    assert_eq!(q("length:0hours1min30secs..1minute31seconds", None), want(&["clip.mp4"]));
    assert_eq!(q("length:pt1m30s", None), want(&["clip.mp4"]));
    assert_eq!(q("length:1:30.5", None), want(&["clip.mp4"]));
    assert_eq!(q("audio-bitrate:320", None), want(&["song.mp3"]));
    assert_eq!(q("audiobitrate:>224kbps", None), want(&["song.mp3"]));
    assert_eq!(q("total-bitrate:88", None), want(&["clip.mp4"])); // 1,000,000 bytes over 90.5 s
    assert_eq!(q("audio-sample-rate:44.1khz", None), want(&["song.mp3"]));
    assert_eq!(q("audio-channels:2", None), want(&["song.mp3"]));
    assert_eq!(q("width:>1920", None), want(&["photo.jpg"]));
    assert_eq!(q("wide:1920 height:1080", None), want(&["clip.mp4"]));
    assert_eq!(q("dimensions:1920x1080", None), want(&["clip.mp4"]));
    assert_eq!(q("dimensions:>1920x1080", None), want(&["photo.jpg"]));
    assert_eq!(q("dimensions:1000x1000..2000x2000", None), want(&["clip.mp4"]));
    assert_eq!(q("bit-depth:24 camera-maker:acme", None), want(&["photo.jpg"]));
    // EXIF numbers: ISO, f-number, focal length and exposure time, in the units people write.
    assert_eq!(q("iso-speed:>=800", None), want(&["photo.jpg"]));
    assert_eq!(q("iso-speed:100..400", None), want(&[]));
    assert_eq!(q("f-stop:1.8", None), want(&["photo.jpg"]));
    assert_eq!(q("f-stop:f/1.8", None), want(&["photo.jpg"]));
    assert_eq!(q("f-stop:<2", None), want(&["photo.jpg"]));
    assert_eq!(q("aperture:1.8", None), want(&["photo.jpg"]));
    assert_eq!(q("focal-length:50mm", None), want(&["photo.jpg"]));
    assert_eq!(q("focal-length:>35", None), want(&["photo.jpg"]));
    assert_eq!(q("exposure-time:1/60", None), want(&["photo.jpg"]));
    // The rest of the photo facts, from EXIF and the software tag.
    assert_eq!(q("35mm-focal-length:77", None), want(&["photo.jpg"]));
    assert_eq!(q("brightness:>8", None), want(&["photo.jpg"]));
    assert_eq!(q("exposure-bias:<0", None), want(&["photo.jpg"]));
    assert_eq!(q("max-aperture:2.9", None), want(&["photo.jpg"]));
    assert_eq!(q("subject-distance:3.75", None), want(&["photo.jpg"]));
    assert_eq!(q("contrast:hard", None), want(&["photo.jpg"]));
    assert_eq!(q("saturation:low", None), want(&["photo.jpg"]));
    assert_eq!(q("exposure-program:\"aperture priority\"", None), want(&["photo.jpg"]));
    assert_eq!(q("flash-mode:compulsory", None), want(&["photo.jpg"]));
    assert_eq!(q("light-source:daylight", None), want(&["photo.jpg"]));
    assert_eq!(q("metering-mode:pattern", None), want(&["photo.jpg"]));
    assert_eq!(q("white-balance:manual", None), want(&["photo.jpg"]));
    assert_eq!(q("exif-version:0230", None), want(&["photo.jpg"]));
    assert_eq!(q("software:testcam", None), want(&["photo.jpg"]));
    // Media tags: the beat, the key, the mood and the set, and the video credits and dates.
    assert_eq!(q("bpm:120", None), want(&["song.mp3"]));
    assert_eq!(q("beats-per-minute:150..180", None), want(&[]));
    assert_eq!(q("initial-key:F#m", None), want(&["song.mp3"]));
    assert_eq!(q("mood:upbeat", None), want(&["song.mp3"]));
    assert_eq!(q("period:baroque", None), want(&["song.mp3"]));
    assert_eq!(q("part-of-set:1/2", None), want(&["song.mp3"]));
    assert_eq!(q("parental-rating:PG", None), want(&["clip.mp4"]));
    if !cfg!(windows) {
        for rated in ["rating:4", "rating:>3", "rating:"] {
            assert_eq!(q(rated, None), want(&["clip.mp4"]), "{rated}");
        }
        assert_eq!(q("rating:75", None), want(&[]), "stars, not Windows' number");
    }
    assert_eq!(q("director:jane", None), want(&["clip.mp4"]));
    assert_eq!(q("writer:john", None), want(&["clip.mp4"]));
    assert_eq!(q("producer:ann", None), want(&["clip.mp4"]));
    assert_eq!(q("date-encoded:2019", None), want(&["song.mp3"]));
    assert_eq!(q("subtitle-track-count:2", None), want(&["clip.mp4"]));
    assert_eq!(q("subtitle-track-count:>2", None), want(&[]));
    assert_eq!(q("date-released:2020", None), want(&["clip.mp4"]));
    // Document properties.
    assert_eq!(q("content-status:final", None), want(&["report.docx"]));
    assert_eq!(q("date-content-created:2021", None), want(&["report.docx"]));
    assert_eq!(q("date-printed:2022-07", None), want(&["report.docx"]));
    assert_eq!(q("date-saved:2023", None), want(&["report.docx"]));
    assert_eq!(q("date-printed:2023", None), want(&[]));
    // Email.
    assert_eq!(q("from:dupont", None), want(&["note.eml"]));
    assert_eq!(q("to:bo@example.com", None), want(&["note.eml"]));
    assert_eq!(q("to:jean", None), want(&[]));
    assert_eq!(q("date-sent:2020-04-01", None), want(&["note.eml"]));
    assert_eq!(q("date-received:2020-04-02", None), want(&["note.eml"]));
    assert_eq!(q("date-received:2020-04-01", None), want(&[]));
    assert_eq!(q("document-content-type:\"my content type\"", None), want(&["report.docx"]));
    assert_eq!(q("total-editing-time:>20mins", None), want(&["report.docx"]));
    assert_eq!(q("software:word", None), want(&["report.docx"]));
    assert_eq!(q("product-name:suite", None), want(&["report.docx"]));
    assert_eq!(q("product-version:beta", None), want(&["report.docx"]));
    assert_eq!(q("version:16.0.1234", None), want(&["report.docx"]));
    assert_eq!(q("trademarks:trademark", None), want(&["report.docx"]));
    assert_eq!(q("digital-signature-name:example", None), want(&["report.docx"]));
    assert_eq!(q("digital-signature-timestamp:2024", None), want(&["report.docx"]));
    assert_eq!(q("digital-signature-timestamp:<2024", None), want(&[]));
    assert_eq!(q("version:17", None), want(&[]));
    assert_eq!(q("digital-signature-name:", None), want(&["report.docx"]));
    assert_eq!(q("*.docx !digital-signature-name:", None), want(&[]));
    assert_eq!(q("*.mp3 !digital-signature-name:", None), want(&["secret.mp3", "song.mp3"]));
    assert_eq!(q("exposure-time:<1/30", None), want(&["photo.jpg"]));
    assert_eq!(q("exposure-time:1/250", None), want(&[]));
    assert_eq!(q("lens-model:f/1.8", None), want(&["photo.jpg"]));
    // Video: codec, frame rate (29.97 and 29.970 are the same), frame count, track counts.
    assert_eq!(q("video-format:h.264", None), want(&["clip.mp4"]));
    assert_eq!(q("frame-rate:29.97", None), want(&["clip.mp4"]));
    assert_eq!(q("frame-rate:30", None), want(&[]));
    assert_eq!(q("frame-rate:>25fps", None), want(&["clip.mp4"]));
    assert_eq!(q("frame-count:>2000", None), want(&["clip.mp4"]));
    assert_eq!(q("audio-track-count:2 video-track-count:1", None), want(&["clip.mp4"]));
    assert_eq!(q("orientation:rotate", None), want(&["clip.mp4"]));
    assert_eq!(q("subject:plan keywords:q3 category:reports", None), want(&["clip.mp4"]));
    assert_eq!(q("tags:q3", None), want(&["clip.mp4"]));
    assert_eq!(q("video-bitrate:>4000 video-bitrate:<5mbps", None), want(&["clip.mp4"]));
    assert_eq!(q("video-bitrate:1000", None), want(&[]));
    // Aspect ratio from the width and height: 4000x3000 is 4:3, 1920x1080 is 16:9.
    assert_eq!(q("aspect-ratio:4:3", None), want(&["photo.jpg"]));
    assert_eq!(q("aspect-ratio:1.33", None), want(&["photo.jpg"]));
    assert_eq!(q("aspect-ratio:16/9", None), want(&["clip.mp4"]));
    assert_eq!(q("aspect-ratio:>1.5", None), want(&["clip.mp4"]));
    assert_eq!(q("aspect-ratio:1:1", None), want(&[]));
    // Places: decimal, with a direction letter, sexagesimal, and ranges.
    assert_eq!(q("latitude:40.7128", None), want(&["clip.mp4"]));
    assert_eq!(q("latitude:40.71", None), want(&["clip.mp4"]));
    assert_eq!(q("latitude:40.8", None), want(&[]));
    assert_eq!(q("latitude:40..41 longitude:-75..-74", None), want(&["clip.mp4"]));
    assert_eq!(q("longitude:74.006W", None), want(&["clip.mp4"]));
    assert_eq!(q("longitude:74.006E", None), want(&[]));
    assert_eq!(q("latitude:40°42'46\"N", None), want(&["clip.mp4"]));
    assert_eq!(q("latitude:>0", None), want(&["clip.mp4"]));
    assert_eq!(q("altitude:10.5", None), want(&["clip.mp4"]));
    assert_eq!(q("altitude:>=10m", None), want(&["clip.mp4"]));
    assert_eq!(q("altitude:>11", None), want(&[]));
    // Documents: authors, last author, company, and the counts.
    assert_eq!(q("authors:lee last-author:bo", None), want(&["clip.mp4"]));
    assert_eq!(q("author:ann company:\"acme corp\"", None), want(&["clip.mp4"]));
    assert_eq!(q("page-count:10..20 slide-count:>=30 word-count:>3000", None), want(&["clip.mp4"]));
    assert_eq!(q("page-count:13", None), want(&[]));
    assert_eq!(q("authors:zed", None), want(&[]));
    assert_eq!(q("date-taken:2019-03", None), want(&["photo.jpg"]));
    assert_eq!(q("date-taken:2020", None), want(&[]));
    assert_eq!(q("ext:mp3 !artist:someone", None), want(&["secret.mp3"]));
    assert!(error(&idx, "length:soon").contains("length of time"));
    assert!(error(&idx, "dimensions:big").contains("width"));
    assert!(error(&idx, "audio-bitrate:fast").contains("bit rate"));
    // Without a store nothing has properties.
    assert_eq!(idx.query("year:1983", &opts()).unwrap().len(), 0);
    // A rescan renumbers entries: the records follow by path.
    let (moved, _) = idx.compact().apply(&[]);
    let mut store2 = PropStore::new();
    store2.insert(&idx, song, Props { year: 1983, ..Props::default() });
    store2.attach(&moved);
    assert_eq!(moved.query_with("year:1983", &opts(), Some(&store2)).unwrap().len(), 1);
}

#[test]
fn recently_changed_follows_what_the_index_applied() {
    let idx = tree();
    let before = idx.len();
    assert_eq!(names(&idx, "rc:>=2020"), want(&[])); // nothing has changed since it was read
    assert_eq!(
        names(&idx, "date-recently-changed:unknown file:").len(),
        idx.len() - names(&idx, "folder:").len()
    );
    let up = |path: &str, size: u64| Change::Upsert {
        path: path.into(),
        size,
        mtime: 0,
        flags: 0,
        perm: Perm::OPEN,
        stamps: Default::default(),
    };
    // One existing file is rewritten and one new file appears.
    let (idx, _) = idx.apply(&[up("/home/Docs/notes.txt", 9), up("/home/Docs/brand new.txt", 1)]);
    assert_eq!(idx.len(), before + 1);
    assert_eq!(names(&idx, "rc:>=2020"), want(&["notes.txt", "brand new.txt"]));
    // Today, whenever the test runs: the time is the clock's, not the query's.
    let year = crate::source::UNIX_EPOCH_FILETIME;
    assert!(idx.recently_changed(idx.search("brand new", crate::SearchOptions::default())[0]) > year);
    let mut hits = idx.query("rc:>=2020", &opts()).unwrap();
    idx.sort_hits(&mut hits, crate::SortKey::RecentlyChanged, true);
    assert_eq!(hits.len(), 2);
    // It survives compaction and is carried to a freshly read index by path.
    assert_eq!(names(&idx.compact(), "rc:>=2020").len(), 2);
    let fresh = tree().with_recent_from(&idx);
    assert_eq!(names(&fresh, "rc:>=2020"), want(&["notes.txt"]));
    // Parts of the date are not offered for it.
    assert!(idx.query("rcyear:2026", &opts()).is_ok()); // text, not a function
}

#[test]
fn the_characters_of_a_word_are_the_same_in_both_cases() {
    let word = Regex::new(&format!("^[{WORD_CHARS}]$")).unwrap();
    let folded = RegexBuilder::new(&format!("^[{WORD_CHARS}]$")).case_insensitive(true).build().unwrap();
    for c in (0..=0x10_FFFF).filter_map(char::from_u32) {
        let text = c.to_string();
        assert_eq!(word.is_match(text.as_bytes()), folded.is_match(text.as_bytes()), "{c:?}");
    }
}

/// The rules Everything 1.5 was seen to follow when each function was asked the same few values
/// (docs/parity/DIFFERENTIAL.md).
#[test]
fn empty_negated_and_unknown_values_are_read_as_everything_reads_them() {
    use crate::props::PropStore;
    use crate::{IndexBuilder, Perm};
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    let open = Perm { uid: 1000, gid: 1000, mode: 0o644 };
    let dir = b.push(b"box", root, 0, 0, FLAG_DIR).unwrap();
    b.push(b"empty", root, 0, 0, FLAG_DIR).unwrap();
    let song = b.push_with(b"song.mp3", root, 1000, 0, 0, open).unwrap();
    let photo = b.push_with(b"photo.jpg", dir, 0, 0, 0, open).unwrap();
    b.push_with(b"plain", root, 5, 0, 0, open).unwrap();
    let idx = b.build();
    let mut store = PropStore::new();
    store.insert(
        &idx,
        song,
        Props { track: 3, date_encoded: unix_to_filetime(at(2019, 3, 2, 0), 0), ..Props::default() },
    );
    store.insert(&idx, photo, Props { width: 40, height: 30, ..Props::default() });
    store.attach(&idx);
    let find = |q: &str| {
        let mut found: Vec<String> = idx
            .query_with(q, &opts(), Some(&store))
            .unwrap_or_else(|e| panic!("{q}: {e}"))
            .iter()
            .map(|&id| String::from_utf8_lossy(idx.name(id)).into_owned())
            .collect();
        found.sort();
        found
    };
    let all = find("");
    let but = |name: &str| all.iter().filter(|n| *n != name).cloned().collect::<Vec<_>>();
    // Nothing after the colon: whatever has a value that is not zero.
    assert_eq!(find("track:"), ["song.mp3"]);
    assert_eq!(find("dimensions:"), ["photo.jpg"]);
    assert_eq!(find("date-encoded:"), ["song.mp3"]);
    assert_eq!(find("file: size:"), ["plain", "song.mp3"]);
    assert_eq!(find("child-count: !root:"), ["box"]);
    assert_eq!(find("extension:"), ["photo.jpg", "song.mp3"]);
    // `!value` takes what has no value too, and `unknown` only that.
    assert_eq!(find("track:!3"), but("song.mp3"));
    assert_eq!(find("track:!=3"), but("song.mp3"));
    assert_eq!(find("track:!4"), all);
    assert_eq!(find("track:unknown"), but("song.mp3"));
    assert_eq!(find("dimensions:Unknown"), but("photo.jpg"));
    assert_eq!(find("date-encoded:unknown"), but("song.mp3"));
    // What the window reads leaves the rest of the word, or takes it all.
    assert_eq!(find("on-top:song"), ["song.mp3"]);
    assert_eq!(find("folders-first:song"), ["song.mp3"]);
    assert_eq!(find("add-columns:size song"), ["song.mp3"]);
    assert_eq!(find("on-top:!song"), but("song.mp3"));
    assert_eq!(find("case:nocase:!song"), but("song.mp3"));
    assert_eq!(find("case:!!song"), ["song.mp3"]);
    assert_eq!(find(&format!("case:{}song", "!".repeat(200_001))), but("song.mp3"));
    assert_eq!(find("file:!song"), ["photo.jpg", "plain"]);
    assert_eq!(find("folder:!box !root:"), ["empty"]);
    assert_eq!(find("on-top:folders-first:!song"), but("song.mp3"));
    assert_eq!(find("file:\"!song\""), Vec::<String>::new());
    // Names that are others under another name.
    assert_eq!(find("no-folders:song"), ["song.mp3"]);
    assert_eq!(find("no-files: !root:"), ["box", "empty"]);
    assert_eq!(find("day-created:"), Vec::<String>::new());
    assert_eq!(find("to-int:1"), Vec::<String>::new());
}

/// What Everything 1.5 finds for these was asked of it (`tools/service-vm.sh everything`).
#[test]
fn half_typed_searches_find_what_everything_finds() {
    let idx = tree();
    let all = names(&idx, "");
    for query in ["|", "||", "| |", "cat |", "| cat", "<", "<|>", "<cat |", "<cat |>", "!|", "cat | | dog"] {
        assert_eq!(names(&idx, query), all, "{query}");
    }
    for query in ["!", "! !", "cat !", "! cat", "<!>", "cat <dog !>"] {
        assert_eq!(names(&idx, query), want(&[]), "{query}");
    }
    for query in ["<cat png", "<<cat png>", "<cat png> <", "cat <png", "cat png | !"] {
        assert_eq!(names(&idx, query), want(&["cat.png"]), "{query}");
    }
    assert_eq!(names(&idx, "<cat png|jpg"), want(&["Cat.JPG", "cat.png"]));
}

#[test]
fn values_and_groups_are_read_as_everything_reads_them() {
    let idx = tree();
    let same = |a: &str, b: &str| assert_eq!(names(&idx, a), names(&idx, b), "{a} is {b}");
    assert!(!names(&idx, "ext:txt").is_empty());
    same("ext:.txt", "ext:txt");
    same("ext:t?t", "ext:txt");
    same("ext:txt;", "ext:txt");
    same("ext:p*;.jpg", "ext:png;pdf;jpg");
    same("ext:*", "file:");
    same("len:7;8", "len:7..8");
    same("size:1;1,024", "<size:1|size:1024>");
    for size in ["1,024b", "0x400", "1024."] {
        same(&format!("size:{size}"), "size:1024");
    }
    same("size:1kib", "size:1kb");
    same("size:>1kb.", "size:>1kb");
    same("dm:2026-", "dm:2026");
    same("dm:2026-03-", "dm:2026-03");
    same("dm:2025..2026.", "dm:2025..2026");
    same("dm:lasthour", "dm:1hour");
    same("dm:>lastday", "dm:>1day");
    // A pattern is a whole name, with a wildcard in it or without one.
    assert_eq!(names(&idx, "wildcards:cat.png"), want(&["cat.png"]));
    assert_eq!(names(&idx, "wildcards:cat"), want(&[]));
    // In a path it is for the last parts of one, unless it begins at the root.
    let paths = |query: &str| run(&idx, query);
    let some = paths("ext:txt");
    let (folder, file) = some[0].rsplit_once('/').unwrap();
    let last = folder.rsplit('/').next().unwrap();
    for query in ["path:*.txt", "path:wfn:*.txt", "path:**.txt"] {
        assert_eq!(paths(query), some, "{query}");
    }
    assert!(paths(&format!("{last}/*.txt")).contains(&some[0]), "{last}/*.txt");
    assert!(paths(&format!("{last}\\{file}*")).contains(&some[0]));
    assert!(!paths(&format!("{}/*.txt", &last[1..])).contains(&some[0]), "whole parts");
    // (No Windows path begins with one separator, so there it is for the last parts, as in Everything.)
    assert_eq!(paths("/*.txt"), if cfg!(windows) { some.clone() } else { paths("parent:/ ext:txt") });
    // Of two opposite modifiers the first counts, and `regex:!` leaves out what the expression finds.
    same("case:nocase:Cat", "case:Cat");
    same("nocase:<case:Cat>", "cat");
    same("path:nopath:src", "path:src");
    same("regex:noregex:c.t", "regex:c.t");
    same("regex:!^c", "!regex:^c");
    same("regex:!ext:txt", "!ext:txt");
    // `wfn:` is more than `ww:`, and only a letter at the edge of a word can go on beside it.
    assert_eq!(names(&idx, "ww:wfn:cat"), want(&[]));
    assert_eq!(names(&idx, "wfn:startwith:cat"), want(&[]));
    assert_eq!(names(&idx, "wfn:"), want(&[]));
    same("ww:.", "\".\"");
    assert!(names(&idx, "ww:endwith:g").iter().all(|name| name.ends_with('g')));
    assert_eq!(names(&idx, "ww:startwith:cat"), names(&idx, "ww:cat startwith:cat"));
    // `*text*` is text anywhere in the path; a group after a modifier need not be closed; `""` is everything.
    same("path:*src*", "path:src");
    same("nowildcards:<startwith:c | endwith:g", "startwith:c | endwith:g");
    same("<size:>0 | nopath:ext:> cat", "<size:>0 | ext:\"\"> cat");
    same("case:!!\"\"", "");
    same("case:!", "!");
    same("case:!<Cat | png>", "!<case:Cat | case:png>");
    same("file:!<cat | png>", "file: !cat !png");
    same("nocase:!!<cat | png", "cat|png");
    same("sort:", "");
    same("wildcards:startwith:c", "startwith:c");
    same("<case:\"\">", "");
    // After `file:` and `folder:` comes a search like any other.
    same("file:size:>1kb", "file: size:>1kb");
    same("file:case:Cat", "file: case:Cat");
    same("folder:regex:^s", "folder: regex:^s");
    same("case:file:ext:JPG", "file: case:ext:JPG");
    same("file:folder:s", "nothing-has-this-name");
    // Before a group, `file:` and `folder:` hold for all that is in it.
    same("file:<case:Cat | dog>", "file: <case:Cat | dog>");
    same("folder:<startwith:s | len:3>", "folder: <startwith:s | len:3>");
    same("!file:<cat | dog>", "!<file: <cat | dog>>");
}

#[test]
fn mistakes_are_reported() {
    let idx = tree();
    assert!(error(&idx, "crc64:0123456789abcdef0").contains("16 hexadecimal digits"));
    assert!(error(&idx, "sha256:xyz").contains("hexadecimal"));
    assert!(error(&idx, "content:").contains("needs text"));
    assert!(error(&idx, "regex:content:(").contains("regular expression"));
    assert_eq!(error(&idx, "regex:(unclosed"), "bad regular expression: unclosed group");
    assert_eq!(error(&idx, "regex:content:("), "`content:` not a regular expression: unclosed group");
    assert_eq!(error(&idx, "regex:a{5,2}").lines().count(), 1);
    assert_eq!(error(&idx, "size:>"), "a size is missing");
    assert_eq!(error(&idx, "len:>"), "a number is missing");
    assert_eq!(error(&idx, "dm:>"), "a date is missing");
    assert!(error(&idx, "size:abc").contains("size"));
    assert!(error(&idx, "size:10zz").contains("unit"));
    assert!(error(&idx, "dm:someday").contains("date"));
    assert!(error(&idx, "dm:2026-13").contains("date"));
    assert!(error(&idx, "dm:2026-01-32").contains("date"));
    assert!(error(&idx, "size:1;abc").contains("size"));
    assert!(error(&idx, "depth:x").contains("number"));
    // Text that merely looks like a function is searched for as text.
    assert_eq!(names(&idx, "readme:v2"), want(&[]));
    assert_eq!(names(&idx, "C:\\temp"), want(&[]));
    // An operator character at the start of a bare word at top level is just text.
    assert_eq!(names(&idx, ">"), want(&[]));
}

/// A content source that only notes which threads read files.
struct Threads(std::sync::Mutex<std::collections::HashSet<std::thread::ThreadId>>);

impl ContentSource for Threads {
    fn digests(&self, _: u32) -> Option<crate::content::Digests> {
        None
    }
    fn contains(&self, _: u32, _: &Needle) -> Option<bool> {
        self.0.lock().unwrap().insert(std::thread::current().id());
        // Long enough that idle workers pick up the other files.
        std::thread::sleep(std::time::Duration::from_millis(2));
        Some(true)
    }
    fn disk_size(&self, _: u32) -> Option<u64> {
        None
    }
    fn hard_links(&self, _: u32) -> Option<u64> {
        None
    }
    fn file_id(&self, _: u32) -> Option<u64> {
        None
    }
    fn parent_file_id(&self, _: u32) -> Option<u64> {
        None
    }
    fn hard_link_paths(&self, _: u32) -> Option<Vec<Vec<u8>>> {
        None
    }
    fn stopped(&self) -> Option<String> {
        None
    }
}

#[test]
fn max_threads_limits_the_threads_a_search_uses() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    for i in 0..200 {
        b.push(format!("f{i}.txt").as_bytes(), root, 1, 0, 0).unwrap();
    }
    let idx = b.build();
    let seen = |query: &str| {
        let src = Threads(std::sync::Mutex::new(std::collections::HashSet::new()));
        assert_eq!(idx.query_full(query, &opts(), None, Some(&src)).unwrap().len(), 200);
        src.0.into_inner().unwrap().len()
    };
    assert_eq!(seen("max-threads:1 content:x"), 1);
    assert!(seen("content:x max-threads:2") <= 2);
    // 0 is one per processor, as without the function.
    let processors = std::thread::available_parallelism().map_or(1, usize::from);
    assert!(seen("max-threads:0 content:x") <= processors.max(rayon::current_num_threads()));
    // Without the limit, more than one thread reads where there is more than one processor: the limit is what
    // made the difference above.
    if rayon::current_num_threads() > 1 {
        assert!(seen("content:x") > 1);
    }
}

#[test]
fn many_entries_and_threads() {
    // Enough entries that every parallel path crosses chunk boundaries.
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    let dirs: Vec<u32> =
        (0..50).map(|d| b.push(format!("dir{d}").as_bytes(), root, 0, 0, FLAG_DIR).unwrap()).collect();
    for i in 0..60_000u32 {
        b.push(
            format!("File{i}.{}", ["txt", "rs", "PNG"][(i % 3) as usize]).as_bytes(),
            dirs[(i % 50) as usize],
            u64::from(i),
            0,
            0,
        )
        .unwrap();
    }
    let idx = b.build();
    let o = opts();
    assert_eq!(
        idx.query("file123 ext:rs", &o).unwrap().len(),
        (0..60_000u32).filter(|i| i % 3 == 1 && i.to_string().starts_with("123")).count()
    );
    assert_eq!(idx.query("*.png", &o).unwrap().len(), 20_000);
    assert_eq!(
        idx.query("regex:\\.rs$ size:>=59990", &o).unwrap().len(),
        (59_990..60_000).filter(|i| i % 3 == 1).count()
    );
    assert_eq!(idx.query("parent:/dir7", &o).unwrap().len(), 1200);
    assert_eq!(idx.query("path:/dir7/file7.", &o).unwrap().len(), 1);
    assert_eq!(idx.query("infolder:/dir49 !ext:txt", &o).unwrap().len(), 800);
    assert_eq!(idx.query("depth:2", &o).unwrap().len(), 60_000);
}

/// A folder may be listed to an account that may not look inside it. No function may tell what is in there.
#[test]
fn what_a_closed_folder_holds_is_not_told_through_other_entries() {
    let mut b = IndexBuilder::new();
    let closed = Perm { uid: 1, gid: 1, mode: 0o700 };
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    let private = b.push_with(b"private", root, 0, 0, FLAG_DIR, closed).unwrap();
    let below = b.push(b"below", private, 0, 0, FLAG_DIR).unwrap();
    b.push(b"secret.txt", private, 77, 5, 0).unwrap();
    b.push(b"deep.txt", below, 78, 6, 0).unwrap();
    b.push(b"secret.txt", root, 77, 5, 0).unwrap();
    b.push(b"open.txt", root, 1, 7, 0).unwrap();
    let idx = b.build();
    let of = |uid: u32, query: &str| -> Vec<String> {
        let caller = Some((uid, vec![uid]));
        let visible = idx.visible_to(uid, &[uid]);
        let hits = idx.query_full(query, &QueryOptions { caller, ..QueryOptions::default() }, None, None);
        let hits = hits.unwrap_or_else(|e| panic!("{query}: {}", e.0));
        hits.into_iter()
            .filter(|&id| idx.is_visible(&visible, id))
            .map(|id| idx.path_lossy(id).replace('\\', "/"))
            .collect()
    };
    for (query, owner) in [
        ("child:secret folder:private", vec!["/private"]),
        ("child-file:secret folder:private", vec!["/private"]),
        ("descendant:deep folder:private", vec!["/private"]),
        ("child-count:2 folder:private", vec!["/private"]),
        ("descendant-count:3 folder:private", vec!["/private"]),
        ("dupe:name secret", vec!["/private/secret.txt", "/secret.txt"]),
        ("dupe:size;dm", vec!["/private/secret.txt", "/secret.txt"]),
    ] {
        assert_eq!(of(1, query), owner, "{query} as the owner");
        assert_eq!(of(2, query), [""; 0], "{query} as another account");
    }
    for query in ["empty: folder:private", "child-count:0 folder:private"] {
        assert_eq!(of(2, query), [""; 0], "how much it holds is not known");
    }
    assert_eq!(of(2, "unique:name secret"), ["/secret.txt"], "nor is it told by an entry that is left out");
    assert_eq!(of(2, "distinct:name secret"), ["/secret.txt"]);
}

/// The functions of `query/extra.rs`, on this tree:
/// `/` > `docs` (`caf\u{e9}.txt` 10 bytes, `b.tar.gz` 20, `sub` > `B.TXT` 10) and `empty`, `\u{1F600}.png` 5.
#[test]
fn functions_the_manual_does_not_have() {
    let mut b = IndexBuilder::new();
    let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
    let docs = b.push(b"docs", root, 0, 0, FLAG_DIR).unwrap();
    b.push("caf\u{e9}.txt".as_bytes(), docs, 10, 100, 0).unwrap();
    b.push(b"b.tar.gz", docs, 20, 200, 0).unwrap();
    let sub = b.push(b"sub", docs, 0, 0, FLAG_DIR).unwrap();
    b.push(b"B.TXT", sub, 10, 100, 0).unwrap();
    b.push(b"empty", root, 0, 0, FLAG_DIR).unwrap();
    b.push("\u{1F600}.png".as_bytes(), root, 5, 300, 0).unwrap();
    let idx = b.build();
    let files: Vec<Option<&'static [u8]>> = vec![
        None,
        None,
        Some(b"\xEF\xBB\xBFone\ntwo"),
        Some(b"\x1f\x8b\x08\xff"),
        None,
        Some(b"caf\xE9"),
        None,
        Some(b"\x89PNG\0\n"),
    ];
    let src = Files(files, std::sync::atomic::AtomicUsize::new(0));
    let q = |text: &str| -> Vec<String> {
        let opts = QueryOptions::default();
        let hits = idx.query_full(text, &opts, None, Some(&src));
        let hits = hits.unwrap_or_else(|e| panic!("{text}: {}", e.0));
        hits.into_iter().map(|id| String::from_utf8_lossy(idx.name(id)).into_owned()).collect()
    };
    let (cafe, smile) = ("caf\u{e9}.txt", "\u{1F600}.png");
    let mut wrong = Vec::new();
    for (text, want) in [
        // Lengths, in characters and in bytes of UTF-8.
        ("file: ext-len:2", vec!["b.tar.gz"]),
        ("file: extension-length:3 stem-len:4", vec![cafe]),
        ("stem-length:5", vec!["b.tar.gz", "empty"]),
        ("basename-length:8", vec![cafe, "b.tar.gz"]),
        ("utf8-len:9", vec![cafe]),
        ("name-length:5 utf8-len:8", vec![smile]),
        ("name-len:5 utf8-len:8", vec![smile]),
        ("starts-with:b file:", vec!["b.tar.gz", "B.TXT"]),
        ("ends-with:.gz", vec!["b.tar.gz"]),
        ("exact:b.txt", vec!["B.TXT"]),
        ("path-part-len:1", vec!["docs", "empty", smile]),
        ("location-length:5 file:", vec![cafe, "b.tar.gz"]),
        ("full-path-len:14", vec![cafe, "b.tar.gz"]),
        ("full-path-length-in-utf8-bytes:15", vec![cafe, "B.TXT"]),
        // What a folder holds.
        ("child-size:20", vec!["docs"]),
        ("child-file-size:10", vec!["docs", "sub"]),
        ("child-size:5", vec!["/"]),
        ("child-file-dm:1601", vec!["/", "docs", "sub"]),
        ("child-date-modified:2000", vec![]),
        ("child-name:b", vec!["docs", "sub"]),
        ("child-folder-name:b", vec!["docs"]),
        ("total-child-size:30", vec!["docs"]),
        ("total-child-size:0", vec!["empty"]),
        ("total-child-size:<1kb", vec!["/", "docs", "sub", "empty"]),
        // What is above and beside an entry.
        ("ancestor-child:gz", vec![cafe, "b.tar.gz", "sub", "B.TXT"]),
        ("ancestor-child-folder:sub file:", vec![cafe, "b.tar.gz", "B.TXT"]),
        ("ancestor-sibling:caf", vec!["B.TXT"]),
        ("sibling-count:2", vec!["docs", cafe, "b.tar.gz", "sub", "empty", smile]),
        ("sibling-count:0", vec!["B.TXT"]),
        ("sibling-folder-count:2", vec![smile]),
        ("sibling-file-count:1", vec!["docs", cafe, "b.tar.gz", "empty"]),
        // How often something occurs.
        ("child:<b> child-occurrence-count:2", vec!["docs"]),
        ("descendant:b descendant-occurrence-count:>=3", vec!["/", "docs"]),
        ("child:t !child-occurrence-count:1", vec!["docs"]),
        ("extension-frequency:2", vec![cafe, "B.TXT"]),
        ("size-frequency:2", vec![cafe, "B.TXT"]),
        ("name-frequency:>1", vec![]),
        ("name-frequency:1 b", vec!["b.tar.gz", "B.TXT"]),
        ("size-dupe:", vec![cafe, "B.TXT"]),
        ("dupe-size:", vec![cafe, "B.TXT"]),
        // Characters.
        ("char-range:0x1F600..0x1F64F", vec![smile]),
        ("char:\u{e9}", vec![cafe]),
        ("char:'A'-'Z'", vec!["B.TXT"]),
        ("char:>0x7f", vec![cafe, smile]),
        // The file's bytes.
        ("first-2-bytes:1f8b", vec!["b.tar.gz"]),
        ("first-4-bytes:89", vec![smile]),
        ("last-byte:FF", vec!["b.tar.gz"]),
        ("last-2-bytes:\"77 6f\"", vec![cafe]),
        ("byte-order-mark:utf-8", vec![cafe]),
        ("bom:none", vec!["b.tar.gz", "B.TXT", smile]),
        ("valid-utf8:yes", vec![cafe]),
        ("valid-utf8:no file:", vec!["b.tar.gz", "B.TXT", smile]),
        ("text-plain-line-count:2", vec![cafe]),
        ("plain-text-line-count:1", vec!["b.tar.gz", "B.TXT"]),
        // Other names of what is known, and modifiers turned off again.
        ("folder-depth:3", vec!["B.TXT"]),
        ("is-directory:yes", vec!["/", "docs", "sub", "empty"]),
        ("is-folder: b", vec!["sub"]),
        ("is-directory:sub b", vec!["b.tar.gz", "B.TXT"]),
        ("is-folder:0 b", vec!["b.tar.gz", "B.TXT"]),
        ("pp:sub file:", vec!["B.TXT"]),
        ("no-diac:cafe", vec![cafe]),
        ("no-wildcard:no-whole:b.t", vec!["b.tar.gz", "B.TXT"]),
    ] {
        let found = q(text);
        if found != want {
            wrong.push(format!("{text}: {found:?}, not {want:?}"));
        }
    }
    assert!(wrong.is_empty(), "{}", wrong.join("\n"));
    for wrong in ["ext-len:x", "first-4-bytes:xyz", "first-3-bytes:00", "char:ab", "child-size:big"] {
        let found = idx.query_full(wrong, &QueryOptions::default(), None, Some(&src));
        // A name that is no function is text, and nothing has that text.
        assert!(found.map_or(true, |hits| hits.is_empty()), "{wrong}");
    }
    assert!(!refines("sub", "sub parent-size:0"));
    assert!(!refines("sub", "sub extension-frequency:2"));
}

/// Reads the feature matrix named in `EVERYWHERE_PROBE_MATRIX` and writes the names of its rows that this
/// engine understands as search functions or modifiers to the file named in `EVERYWHERE_PROBE_OUT`. Run by
/// the parity tooling; ignored otherwise because it writes a file.
#[test]
#[ignore]
fn recognized_names_for_the_matrix() {
    let (Some(out), Some(matrix)) =
        (std::env::var_os("EVERYWHERE_PROBE_OUT"), std::env::var_os("EVERYWHERE_PROBE_MATRIX"))
    else {
        return;
    };
    let text = std::fs::read_to_string(matrix).unwrap();
    let mut found = Vec::new();
    for line in text.lines() {
        for section in ["search_functions", "search_modifiers"] {
            let Some(rest) = line.strip_prefix(&format!("| `{section}:")) else { continue };
            let key = rest.split('`').next().unwrap_or("");
            let plain = key.replace(['-', '_'], "");
            let plain = extra::alias(&plain).map_or(plain, str::to_owned);
            if is_function(&plain) || MODIFIERS.contains(&plain.as_str()) {
                found.push(format!("{section}:{key}"));
            }
        }
    }
    std::fs::write(out, found.join("\n")).unwrap();
}

#[test]
fn many_regular_expressions_share_what_one_may_take() {
    let of = |one: &dyn Fn(usize) -> String, n: usize| {
        let text = (0..n).map(one).collect::<Vec<_>>().join("|");
        result_options(&text, &QueryOptions::default()).map(|_| ())
    };
    let large = |n: usize| format!("regex:\"(x|y{{{}}}){{1,300}}\"", 50 + n);
    assert!(of(&large, 4).is_ok());
    let why = of(&large, 200).unwrap_err();
    assert!(why.0.contains("size limit"), "{}", why.0);
    // Ordinary ones are none too many.
    assert!(of(&|n| format!("regex:\"^file-\\d+ {n}.*\\.(jpe?g|png)$\""), 300).is_ok());
}

/// Names one after another call for one another: neither many of them nor a long list of values may use up the stack of a
/// thread as small as the service's, or take long.
#[test]
fn long_searches_end() {
    let idx = tree();
    let run = std::thread::Builder::new().stack_size(2 << 20).spawn(move || {
        for one in [
            "file:",
            "folder:",
            "file:!",
            "file:case:",
            "case:!",
            "file:<",
            "nocase:<",
            "file:folder:!!",
            "path:<file:",
            "case:!<",
            "case:a!!!!!!",
            "!",
        ] {
            for tail in ["", "a", "size:>1", "\"\""] {
                let start = std::time::Instant::now();
                let _ = idx.query(&format!("{}{tail}", one.repeat(60_000 / one.len())), &opts());
                assert!(start.elapsed().as_secs() < 5, "{one} {tail}: {:?}", start.elapsed());
            }
        }
        let _ = idx.query(&format!("size:{}", "1;".repeat(20_000)), &opts());
        let _ = idx.query(&format!("size:{}x", "1;".repeat(20_000)), &opts());
    });
    run.unwrap().join().unwrap();
}

/// Random searches over random files, asked twice: as a new search, and as a list that is followed decides about each file.
/// What is marked in the files found is in order and whole letters, and there is something when one word found them.
/// RANDOM_SEED and RANDOM_SECONDS as for the other random tests.
#[test]
fn followed_lists_find_what_new_searches_find() {
    let number = |name: &str, or: u64| std::env::var(name).ok().and_then(|v| v.parse().ok()).unwrap_or(or);
    let (seconds, first) = (number("RANDOM_SECONDS", 0), number("RANDOM_SEED", 1));
    const TEXTS: [&str; 34] = [
        "a",
        "e",
        "s",
        "txt",
        "cat",
        "Cat",
        "cafe",
        "café",
        "CAFÉ",
        "strasse",
        "straße",
        "ae",
        "Æ",
        "docs",
        "sub",
        ".",
        "",
        "\"a b\"",
        "*",
        "?",
        "*.txt",
        "c*t",
        "?a*",
        "*a*",
        "docs/*",
        "sub/*.txt",
        "/top",
        "/",
        "1",
        "12",
        "ſ",
        "\\d+",
        "^a",
        "İ",
    ];
    const MODIFIERS: [&str; 24] = [
        "case:",
        "nocase:",
        "path:",
        "nopath:",
        "ww:",
        "wfn:",
        "startwith:",
        "endwith:",
        "prefix:",
        "suffix:",
        "regex:",
        "diacritics:",
        "wildcards:",
        "nowildcards:",
        "file:",
        "folder:",
        "ignorepunctuation:",
        "ignorewhitespace:",
        "stem:",
        "ext:",
        "extension:",
        "parent:",
        "infolder:",
        "ancestorname:",
    ];
    const FUNCTIONS: [&str; 40] = [
        "size:0",
        "size:>1kb",
        "size:!0",
        "size:unknown",
        "size:",
        "size:tiny",
        "dm:2026",
        "dm:today",
        "dm:",
        "dm:unknown",
        "dm:!2026",
        "dc:2025..2026",
        "len:3",
        "len:>5",
        "len:!3",
        "path-length:>9",
        "depth:2",
        "depth:>2",
        "attrib:h",
        "attrib:d",
        "file:",
        "folder:",
        "empty:",
        "childcount:0",
        "childcount:>1",
        "childfilecount:1",
        "childfoldercount:!0",
        "runcount:>1",
        "runcount:0",
        "daterun:2026",
        "ext:",
        "ext:txt;j*",
        "extension:",
        "root:",
        "parent:/top",
        "infolder:/top",
        "name:a",
        "dmhour:10",
        "dmdow:monday",
        "len:3;5",
    ];
    let letters: Vec<Vec<u8>> = [
        "a", "b", "A", "é", "e\u{301}", "ß", "ss", "Æ", "ſ", "İ", " ", "-", "_", ".", ".txt", ".JPG", "1",
        "2", "cat", "café", "日",
    ]
    .iter()
    .map(|s| s.as_bytes().to_vec())
    .chain([vec![0xff], vec![b'a', 0xc3]])
    .collect();
    let began = std::time::Instant::now();
    let (mut seed, mut compared, mut marks_seen) = (first, 0, 0);
    // Before a word, these leave it one that is looked for in names or paths.
    const ONE: [&str; 12] = [
        "case:",
        "nocase:",
        "path:",
        "nopath:",
        "ww:",
        "wfn:",
        "startwith:",
        "endwith:",
        "prefix:",
        "suffix:",
        "diacritics:",
        "regex:",
    ];
    while seed < first + 10 || began.elapsed().as_secs() < seconds {
        let mut random = seed.wrapping_mul(0x9e37_79b9_7f4a_7c15) | 1;
        let mut next = |n: usize| {
            random ^= random << 13;
            random ^= random >> 7;
            random ^= random << 17;
            (random >> 20) as usize % n
        };
        let mut b = IndexBuilder::new();
        let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
        let mut folders = vec![(root, b"/".to_vec())];
        for name in ["top", "Docs", "sub"] {
            let (up, path) = folders[next(folders.len())].clone();
            let path = [path.as_slice(), if path.len() > 1 { b"/" } else { b"" }, name.as_bytes()].concat();
            folders.push((b.push(name.as_bytes(), up, 0, 0, FLAG_DIR).unwrap(), path));
        }
        let change = |next: &mut dyn FnMut(usize) -> usize| {
            let mut name = Vec::new();
            for _ in 0..1 + next(4) {
                name.extend_from_slice(&letters[next(letters.len())]);
            }
            if name.iter().all(|&c| c == b'.') {
                name.push(b'a');
            }
            let (id, folder) = &folders[next(folders.len())];
            let path =
                [folder.as_slice(), if folder.len() > 1 { b"/" } else { b"" }, name.as_slice()].concat();
            let size = [0, 1, 700, 2000, 5_000_000][next(5)];
            let day = if next(4) == 0 { 0 } else { unix_to_filetime(NOW - next(500) as i64 * DAY / 2, 0) };
            (*id, name, path, size, day, if next(6) == 0 { FLAG_DIR } else { 0 })
        };
        for _ in 0..40 {
            let (id, name, _, size, day, flags) = change(&mut next);
            b.push(&name, id, if flags == 0 { size } else { 0 }, day, flags).unwrap();
        }
        let mut idx = b.build();
        for _ in 0..next(3) {
            let changes: Vec<Change> = (0..15)
                .map(|n| {
                    let (_, _, path, size, mtime, flags) = change(&mut next);
                    if n % 3 == 0 {
                        return Change::Remove { path };
                    }
                    let perm = Perm { uid: 0, gid: 0, mode: 0o755 };
                    Change::Upsert { path, size, mtime, flags, perm, stamps: Stamps::default() }
                })
                .collect();
            idx = idx.apply(&changes).0;
        }
        let ids: Vec<u32> = (0..idx.len() as u32).collect();
        let totals = std::sync::Arc::new(idx.folder_totals());
        let visible = std::sync::Arc::new(idx.visible_to(0, &[0]));
        let runs: Runs = ids
            .iter()
            .filter(|&&id| id % 5 == 0)
            .map(|&id| (id, (id % 4, unix_to_filetime(NOW, 0))))
            .collect();
        let runs = std::sync::Arc::new(runs);
        for _ in 0..150 {
            fn search(next: &mut dyn FnMut(usize) -> usize, depth: usize) -> String {
                match next(if depth < 3 { 10 } else { 6 }) {
                    0 | 1 => TEXTS[next(TEXTS.len())].to_owned(),
                    2 => FUNCTIONS[next(FUNCTIONS.len())].to_owned(),
                    3..=5 => {
                        let mods: String =
                            (0..1 + next(2)).map(|_| MODIFIERS[next(MODIFIERS.len())]).collect();
                        mods + ["", "", "", "!"][next(4)] + TEXTS[next(TEXTS.len())]
                    }
                    6 => format!("!{}", search(next, depth + 1)),
                    7 => format!("{} {}", search(next, depth + 1), search(next, depth + 1)),
                    8 => format!("{} | {}", search(next, depth + 1), search(next, depth + 1)),
                    _ => format!("{}<{}>", ["", MODIFIERS[next(18)]][next(2)], search(next, depth + 1)),
                }
            }
            let text = search(&mut next, 0);
            let mut on = || next(5) == 0;
            let opts = QueryOptions {
                match_case: on(),
                match_path: on(),
                whole_word: on(),
                diacritics: on(),
                prefix: on() && on(),
                suffix: on() && on(),
                ignore_punctuation: on() && on(),
                ignore_whitespace: on() && on(),
                wildcards_anywhere: on(),
                and_over_or: on(),
                folder_totals: Some(totals.clone()),
                runs: Some(runs.clone()),
                visible: Some(visible.clone()),
                ..opts()
            };
            let (Ok(new), Some(followed)) = (idx.query(&text, &opts), idx.follows(&text, &opts, NOW)) else {
                continue;
            };
            let kept =
                followed.among(&idx, &ids, Beside { totals: &totals, visible: Some(&visible), runs: &runs });
            compared += 1;
            let marks = Marks::new(&text, &opts).unwrap_or_else(|e| panic!("seed {seed}: `{text}`: {e:?}"));
            let word = ONE.iter().find_map(|m| text.strip_prefix(m)).unwrap_or(&text);
            let one = !opts.ignore_punctuation
                && !opts.ignore_whitespace
                && ["a", "s", "cat", "café", "ae", "straße", "ſ", "İ", "*.txt", "c*t", "?a*", "*a*", "1"]
                    .contains(&word);
            for &id in &new {
                let path = path_text(&idx, Some(id), false);
                let start = path.len() - idx.name(id).len();
                let ranges = marks.ranges(&path, start);
                let shown = String::from_utf8_lossy(&path);
                let fine = ranges.iter().all(|r| r.start < r.end && r.end <= path.len())
                    && ranges.windows(2).all(|w| w[0].end < w[1].start)
                    && std::str::from_utf8(&path).map_or(true, |p| {
                        ranges.iter().all(|r| p.is_char_boundary(r.start) && p.is_char_boundary(r.end))
                    });
                assert!(fine, "seed {seed}: `{text}` marks {ranges:?} in {shown:?}");
                assert!(!one || !ranges.is_empty(), "seed {seed}: `{text}` marks nothing in {shown:?}");
                marks_seen += usize::from(one);
            }
            if new != kept {
                let paths = |ids: &[u32], not: &[u32]| {
                    ids.iter()
                        .filter(|id| !not.contains(id))
                        .map(|&id| String::from_utf8_lossy(&path_text(&idx, Some(id), false)).into_owned())
                        .take(4)
                        .collect::<Vec<_>>()
                };
                let flags = (
                    opts.match_case,
                    opts.match_path,
                    opts.whole_word,
                    opts.diacritics,
                    opts.wildcards_anywhere,
                    opts.prefix,
                    opts.suffix,
                    opts.ignore_punctuation,
                    opts.ignore_whitespace,
                );
                panic!(
                    "seed {seed}: `{text}` {flags:?}: only a new search {:?}, only the followed list {:?}",
                    paths(&new, &kept),
                    paths(&kept, &new)
                );
            }
        }
        seed += 1;
    }
    println!("{compared} searches compared, {marks_seen} files found by one word");
    assert!(compared > 500 && marks_seen > 500, "{compared} {marks_seen}");
}

/// #417: a whole name that is not typed yet is no name; an expression that is not typed yet matches all.
#[test]
fn a_whole_name_of_nothing() {
    let idx = tree();
    for nothing in ["wfn:", "wfn:file:"] {
        assert_eq!(names(&idx, nothing), Vec::<String>::new(), "{nothing}");
    }
    assert_eq!(names(&idx, "wfn:regex:"), names(&idx, ""));
}

#[test]
fn a_text_says_whether_it_asks_for_properties() {
    let asks = |text| Index::asks_properties(text, &QueryOptions::default());
    for text in [
        "artist:x",
        "a|!width:>5",
        "regex:^a artist:x",
        "regex:a|composer:b",
        "regex:é artist:x",
        "path:regex:a length:>5",
    ] {
        assert!(asks(text), "{text}");
    }
    for text in
        ["", "a", "size:>5", "regex:^a", "regex:\"a:b\"", "case:regex:a|regex:b", "regex:é:", "artist"]
    {
        assert!(!asks(text), "{text}");
    }
}

/// A text that is looked for in paths is found without the table of every folder's path: the same entries as by looking at
/// each path in full.
#[test]
fn a_text_in_paths_is_found_as_by_looking_at_every_path() {
    let parts = ["a", "b", "ab", "foo", "Foo.txt", "ba", "x e:", "e", "fo", "o.b"];
    let mut random = 0x9e37_79b9_7f4a_7c15_u64;
    let mut next = |n: usize| {
        random ^= random << 13;
        random ^= random >> 7;
        random ^= random << 17;
        (random >> 20) as usize % n
    };
    for root in ["/", "E:/", "C:/"] {
        let mut b = IndexBuilder::new();
        let mut folders = vec![b.push(root.as_bytes(), NO_PARENT, 0, 0, FLAG_DIR).unwrap()];
        for i in 0..400 {
            let folder = folders[next(folders.len())];
            let name = format!(
                "{}{}",
                parts[next(parts.len())],
                if next(3) == 0 { i.to_string() } else { String::new() }
            );
            let dir = next(3) == 0;
            let id = b.push(name.as_bytes(), folder, 0, 0, if dir { FLAG_DIR } else { 0 }).unwrap();
            if dir {
                folders.push(id);
            }
        }
        let index = b.build();
        let whole = |id: u32| {
            let mut path = String::from_utf8(index.name(id).to_vec()).unwrap();
            let mut above = index.parent(id);
            while let Some(parent) = above {
                let name = std::str::from_utf8(index.name(parent)).unwrap();
                path = format!("{name}{}{path}", if name.ends_with('/') { "" } else { "/" });
                above = index.parent(parent);
            }
            path
        };
        let paths: Vec<(u32, String)> = (0..index.len() as u32).map(|id| (id, whole(id))).collect();
        let mut texts: Vec<String> =
            ["e:", "/", "e:/", "/a", "a/", "/f", "oo/", "foo", "b/a", "e:/fo", "/ab/", "Foo.txt", "/foo/"]
                .map(String::from)
                .into();
        for _ in 0..300 {
            let path = &paths[next(paths.len())].1;
            let from = next(path.len());
            texts.push(path[from..(from + 1 + next(9)).min(path.len())].to_string());
        }
        for text in texts.iter().filter(|text| !text.contains(' ')) {
            for case in [false, true] {
                let opts = QueryOptions { match_path: true, match_case: case, ..QueryOptions::default() };
                let fold = |text: &str| if case { text.to_string() } else { text.to_lowercase() };
                let wanted: Vec<u32> = paths
                    .iter()
                    .filter(|(_, path)| fold(path).contains(&fold(text)))
                    .map(|&(id, _)| id)
                    .collect();
                let bits = index.query(&format!("path:\"{text}\""), &opts).unwrap();
                // (A text that ends with a separator leaves the roots out: see `Leaf::Root`.)
                let wanted: Vec<u32> = wanted
                    .into_iter()
                    .filter(|&id| !text.ends_with('/') || index.parent(id).is_some())
                    .collect();
                assert_eq!(bits, wanted, "{text:?} in {root}, case {case}");
            }
        }
    }
}
