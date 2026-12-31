#![cfg_attr(not(unix), allow(dead_code))]

//! `es`: command line search. Talks to the Everywhere service.
//!
//! `es [options] search text`. Switches may start with `-` or `/`, as in voidtools ES.
//!
//! Search: `-r <regex>`, `-i`/`-case`, `-ww`/`-whole-word`, `-p`/`-match-path`,
//! `-path <folder>`, `-parent-path <folder>`.
//! Results: `-n <count>`, `-viewport-offset <n>`, `-viewport-count <n>`, `-s` (sort by
//! path), `-sort <name|path|size|extension|date-modified>[-ascending|-descending]`,
//! `-sort-ascending`, `-sort-descending`, `-get-result-count`.
//! Columns: `-name`, `-path-column`, `-full-path`, `-extension`, `-size`, `-dm`.
//! Output: `-csv`, `-tsv`, `-txt`, `-json`, `-efu`, `-m3u`, `-m3u8`, `-header`, `-no-header`.
//! Other: `-socket <path>`, `-version`, `-help`.

use std::process::ExitCode;

/// What the standard ones do, but output that cannot be written (a full disk) ends the program with a word and a status
/// that says so, and a closed pipe (`es ... | head`) quietly, where those would panic.
macro_rules! print {
    ($($text:tt)*) => { $crate::say(&format!($($text)*)) };
}
macro_rules! println {
    () => { $crate::say("\n") };
    ($($text:tt)*) => { $crate::say(&(format!($($text)*) + "\n")) };
}
macro_rules! eprintln {
    ($($text:tt)*) => {{
        $crate::complain(&(format!($($text)*) + "\n"));
    }};
}

/// What a terminal is given for `text`: a `?` for every control character, as `ls` shows it. A file's name can hold
/// what colors the terminal, changes its title or hides a line, and somebody else may have chosen it.
fn printable(text: &[u8], keep: &[char]) -> Vec<u8> {
    let mut out = Vec::with_capacity(text.len());
    for chunk in text.utf8_chunks() {
        for c in chunk.valid().chars() {
            let c = if c.is_control() && !keep.contains(&c) { '?' } else { c };
            out.extend_from_slice(c.encode_utf8(&mut [0; 4]).as_bytes());
        }
        // A terminal that does not read UTF-8 takes these single bytes for control characters too.
        out.extend(chunk.invalid().iter().map(|&b| if (0x80..0xa0).contains(&b) { b'?' } else { b }));
    }
    out
}

/// A message of several lines, for the terminal or as it is.
fn message(text: &str, terminal: bool) -> std::borrow::Cow<'_, [u8]> {
    if terminal { printable(text.as_bytes(), &['\n', '\t']).into() } else { text.as_bytes().into() }
}

fn complain(text: &str) {
    let mut out = std::io::stderr();
    let terminal = std::io::IsTerminal::is_terminal(&out);
    let _ = std::io::Write::write_all(&mut out, &message(text, terminal));
}

fn say(text: &str) {
    use std::io::Write as _;
    let mut out = std::io::stdout().lock();
    let text = message(text, std::io::IsTerminal::is_terminal(&out));
    if let Err(error) = out.write_all(&text).and_then(|()| out.flush()) {
        if error.kind() == std::io::ErrorKind::BrokenPipe {
            let _ = export::finish(false);
            std::process::exit(0);
        }
        eprintln!("es: {error}");
        let _ = export::finish(false);
        std::process::exit(1);
    }
}

mod contentlines;
mod export;
#[cfg(target_os = "linux")]
mod indexsettings;
#[cfg(unix)]
mod maintenance;

use everywhere_core::content::Algo;
use everywhere_core::props::{PropNum, PropText};

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
enum Column {
    Name,
    Folder,
    FullPath,
    Extension,
    Size,
    Modified,
    Created,
    Accessed,
    Changed,
    Attributes,
    RecentlyChanged,
    /// Read from file contents.
    Title,
    Artist,
    Album,
    AlbumArtist,
    Genre,
    Comment,
    Track,
    Year,
    Length,
    AudioBitrate,
    Width,
    Height,
    BitDepth,
    CameraMaker,
    CameraModel,
    AudioFormat,
    SampleRate,
    Channels,
    BitsPerSample,
    DateTaken,
    IsoSpeed,
    FStop,
    FocalLength,
    ExposureTime,
    LensModel,
    VideoFormat,
    FrameRate,
    FrameCount,
    VideoTrackCount,
    AudioTrackCount,
    Authors,
    LastAuthor,
    Company,
    PageCount,
    SlideCount,
    WordCount,
    LineCount,
    Latitude,
    Longitude,
    Altitude,
    HorizontalResolution,
    VerticalResolution,
    Orientation,
    Subject,
    Keywords,
    Category,
    VideoBitrate,
    /// More tags read from file contents.
    Composer,
    Conductor,
    Copyright,
    Description,
    EncodedBy,
    Publisher,
    /// A hash of the file's contents; the service reads the file.
    Hash(Algo),
    /// What the file system allocated for the file; the service looks it up.
    SizeOnDisk,
    /// The file's number on its file system (the inode).
    FileId,
    ParentFileId,
    HardLinkCount,
    /// How often and when last the user opened the file from the program (the window records it).
    RunCount,
    DateRun,
    /// The file list a result comes from (`-filelist`); empty for the machine's index.
    FileListFilename,
}

/// The columns `-<name>-color` and `-<name>-width` name, as voidtools' es names them.
const STYLED_COLUMNS: &[(&str, Column)] = &[
    ("filename", Column::FullPath),
    ("name", Column::Name),
    ("path", Column::Folder),
    ("extension", Column::Extension),
    ("size", Column::Size),
    ("date-created", Column::Created),
    ("date-modified", Column::Modified),
    ("date-accessed", Column::Accessed),
    ("attributes", Column::Attributes),
    ("filelist-filename", Column::FileListFilename),
    ("run-count", Column::RunCount),
    ("date-run", Column::DateRun),
    ("date-recently-changed", Column::RecentlyChanged),
];

/// The column of `-<name>-color` or `-<name>-width` (`-size-color`, or `-sizecolor` as voidtools' page spells it).
fn styled_column(name: &str, suffix: &str) -> Option<Column> {
    let base = name.strip_suffix(suffix)?;
    let base = base.strip_suffix('-').unwrap_or(base);
    let plain = |s: &str| s.replace('-', "");
    STYLED_COLUMNS.iter().find(|(n, _)| plain(n) == plain(base)).map(|&(_, c)| c)
}

/// A 0 to 255 value given as decimal or `0x` hexadecimal.
fn byte_value(v: &str) -> Option<u8> {
    match v.strip_prefix("0x").or_else(|| v.strip_prefix("0X")) {
        Some(hex) => u8::from_str_radix(hex, 16).ok(),
        None => v.parse().ok(),
    }
}

/// A Windows console color attribute (`0xBF`: background B, foreground F, in the console's color order) as an ANSI
/// escape: what voidtools' es colors a column with.
fn console_color(attribute: u8) -> String {
    const ORDER: [u8; 8] = [0, 4, 2, 6, 1, 5, 3, 7];
    let ansi = |c: u8| ORDER[usize::from(c & 7)] + if c & 8 != 0 { 8 } else { 0 };
    let (foreground, background) = (attribute & 0x0F, attribute >> 4);
    if background == 0 {
        format!("\x1b[38;5;{}m", ansi(foreground))
    } else {
        format!("\x1b[38;5;{};48;5;{}m", ansi(foreground), ansi(background))
    }
}

impl Column {
    fn needs_props(self) -> bool {
        !matches!(
            self,
            Column::Name
                | Column::Folder
                | Column::FullPath
                | Column::Extension
                | Column::Size
                | Column::Modified
                | Column::Created
                | Column::Accessed
                | Column::Changed
                | Column::Attributes
                | Column::RecentlyChanged
                | Column::Hash(_)
                | Column::SizeOnDisk
                | Column::FileId
                | Column::ParentFileId
                | Column::HardLinkCount
                | Column::RunCount
                | Column::DateRun
                | Column::FileListFilename
        )
    }
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
enum Format {
    /// No format switch: columns padded to their widths, as voidtools' es prints to a console.
    Plain,
    Txt,
    Csv,
    Tsv,
    Json,
    Efu,
    M3u,
    M3u8,
}

#[derive(Debug)]
struct Options {
    socket: String,
    limit: Option<u64>,
    offset: u64,
    flags: u8,
    sort: u8,
    descending: bool,
    regex: bool,
    paths: Vec<(&'static str, String)>,
    columns: Vec<Column>,
    format: Format,
    header: Option<bool>,
    count_only: bool,
    /// Print the total of the results' sizes, not the results.
    total_size: bool,
    /// Print the total size of this folder, not search.
    folder_size: Option<String>,
    /// `-size-format`: 0 automatic units, 1 bytes, 2 KB, 3 MB, 4 GB.
    size_format: u8,
    /// `-date-format`: 0 automatic, 1 ISO-8601, 2 FILETIME, 3 ISO-8601 in UTC, 4 user locale,
    /// 5 ISO-8601 with fractional seconds, 6 the same in UTC.
    date_format: u8,
    /// `-footer`: the result count and total size after the results.
    footer: bool,
    /// `-double-quote`: wrap paths and names in double quotes in text output.
    double_quote: bool,
    /// Text in CSV is always quoted unless `-no-double-quote` is given.
    csv_double_quote: bool,
    /// EFU's Attributes column was added after the columns were asked for, as voidtools' es adds it: it holds only
    /// whether the entry is a folder (16 or 0).
    efu_folder_attributes: bool,
    /// `-no-folder-append-path-separator`: leave the separator off folder names.
    folder_separator: bool,
    /// Sizes in text output with the locale's thousands separator, as voidtools' es writes them; `-no-digit-grouping`
    /// turns it off. Exports keep plain numbers.
    digit_grouping: bool,
    /// `-instance NAME`: the window `-exit` closes (the default one without it). Searches go to the user's one backend.
    instance: Option<String>,
    /// `-highlight`: mark the matched plain text in results.
    highlight: bool,
    /// `-highlight-color`: the 0 to 255 terminal color of the mark.
    highlight_color: u8,
    /// `-diacritics` and the rest of the matching rules a search can ask for (`proto::OPT_*`).
    match_options: u8,
    text: String,
    matching_lines: bool,
    content_lines: Option<String>,
    /// `-content-max-bytes N` and `-content-max-lines N`: how much of the file -content-lines reads, and how many
    /// matching lines it prints (1 MiB and 200 unless asked; the preview's whole-file view asks for more).
    content_max_bytes: u64,
    content_max_lines: usize,
    /// `-filelist FILE`: search this list instead of the machine's index.
    file_list: Option<String>,
    /// `-export-efu FILE`: write the results to FILE instead of stdout.
    export_efu: Option<String>,
    /// `-create-file-list FILE PATH` and its filters; no service is needed for these.
    create_file_list: Option<String>,
    create_file_list_path: Option<String>,
    include_only_folders: Vec<String>,
    include_only_files: Vec<String>,
    exclude_folders: Vec<String>,
    exclude_files: Vec<String>,
    no_subfolders: bool,
    no_folders: bool,
    no_files: bool,
    /// Whether a format switch was given; `-export-efu` alone means EFU.
    format_given: bool,
    /// `-h`, `-help`, `--help` or `-?`: print the switch list and exit.
    help: bool,
    /// Search terms the switches add (`/a` attributes), joined to the search like the folder filters.
    terms: Vec<String>,
    /// `-utf8-bom`: an exported file starts with a byte order mark.
    utf8_bom: bool,
    /// `-no-result-error`: exit with 9 when nothing is found.
    no_result_error: bool,
    /// `-timeout MS`: how long to keep trying to reach the backend.
    timeout_ms: u64,
    /// A request instead of a search: `-save-db`, `-reindex`, the run-count switches.
    action: Option<Action>,
    /// `-<column>-color`: console color attributes for text output.
    colors: Vec<(Column, u8)>,
    /// `-<column>-width`: the least width of a column in text output.
    widths: Vec<(Column, usize)>,
    /// `-pause`, `-more`: wait for Enter after each page of text output.
    pause: bool,
    /// The Index Journal switches.
    journal: Journal,
}

/// What `-journal` and its switches ask for.
#[derive(Debug, Default, PartialEq, Eq)]
struct Journal {
    /// `-journal`/`-j`: list changes; `-watch`: wait for one.
    list: bool,
    watch: bool,
    /// `-get-journal-id`, `-get-journal-pos`.
    get_id: bool,
    get_pos: bool,
    /// `-action-filter`: the actions shown (`JOURNAL_*`), none for all.
    actions: Vec<u8>,
    added_only: bool,
    removed_only: bool,
    /// Change ids, inclusive from and exclusive to.
    from_id: Option<u64>,
    to_id: Option<u64>,
    /// FILETIMEs, inclusive from and exclusive to; local dates are turned into these when the run starts.
    from_time: Option<JournalTime>,
    to_time: Option<JournalTime>,
}

/// A moment the journal switches name.
#[derive(Debug, Clone, PartialEq, Eq)]
enum JournalTime {
    /// A date and time in local time, as given (`YYYY-MM-DD` or `YYYY-MM-DDTHH:MM:SS`).
    Date(String),
    /// The start of a local day, days from today (0 today, -1 yesterday, 1 tomorrow).
    Day(i64),
    Now,
}

/// The journal's id: this backend keeps one journal, so it is always 1.
const JOURNAL_ID: u64 = 1;

/// What `es` asks of the backend instead of searching.
#[derive(Debug, PartialEq, Eq)]
enum Action {
    SaveDb,
    Reindex,
    SetRunCount(String, u32),
    IncRunCount(String),
    GetRunCount(String),
    /// `-get-everything-version`: the Everything version Everywhere answers as.
    EverythingVersion,
    /// `-exit`: close the running window (the one `-instance` names) and wait for it to be gone.
    Exit,
}

/// The version Everywhere reports to programs written for Everything (its IPC says the same): they gate
/// features on it.
const EVERYTHING_VERSION: &str = "1.4.1.1032";

/// An error with the exit code voidtools' es gives for it: 4 a missing or bad parameter, 5 an export file that
/// cannot be made, 6 an unknown switch, 7 a failed query or a reply that cannot be read, 8 no backend to reach,
/// 9 no results with `-no-result-error`.
#[derive(Debug)]
struct Exit(u8, String);

impl std::fmt::Display for Exit {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str(&self.1)
    }
}

impl std::error::Error for Exit {}

/// `/a` with DIR's attribute letters, as search terms: `/ad` folders, `/a-d` files, `/ahs` hidden and system,
/// `/a-h` not hidden. `None` when the name is not such a switch.
fn dir_attributes(name: &str) -> Option<Vec<String>> {
    let letters = name.strip_prefix('a').filter(|l| !l.is_empty())?;
    let (mut out, mut not) = (Vec::new(), false);
    for c in letters.chars() {
        if c == '-' {
            if not {
                return None;
            }
            not = true;
            continue;
        }
        let term = match c.to_ascii_uppercase() {
            'D' => (if not { "file:" } else { "folder:" }).to_owned(),
            // Device: DIR's V, which the search's own letters spend on the integrity stream.
            'V' => format!("{}attrib:0x40", if not { "!" } else { "" }),
            l @ ('R' | 'H' | 'S' | 'A' | 'X' | 'N' | 'T' | 'L' | 'C' | 'O' | 'I' | 'E' | 'U' | 'P' | 'M') => {
                format!("{}attrib:{l}", if not { "!" } else { "" })
            }
            _ => return None,
        };
        out.push(term);
        not = false;
    }
    (!not).then_some(out)
}

/// The arguments still to read; `-add-columns` puts its column switches back in front.
struct Args(std::collections::VecDeque<String>);

impl Iterator for Args {
    type Item = String;
    fn next(&mut self) -> Option<String> {
        self.0.pop_front()
    }
}

/// The switch list `-help` and its spellings print; kept in step with `SWITCHES` by a test.
const HELP: &str = "\
Usage: es [switches...] [search text]

Prints the files and folders of the running Everywhere backend (everywhered)
that match the search text, which uses the Everything search syntax.

Connection:
  -socket PATH         the backend to connect to (a Unix socket path on Linux,
                       a pipe name on Windows); default /run/everywhere/everywhere.sock
  -version             print the version and exit
  -exit, -quit         close the running Everywhere window and wait until it is gone
  -instance NAME       the window -exit closes, as started with everywhere -instance NAME
  -h, -help, --help, -?  print this list and exit

Search:
  -i, -case            match case
  -ww, -whole-word     match whole words
  -a, -diacritics      match diacritics; by default accents are ignored
  -prefix, -suffix     match at the start or end of names and words
  -ignore-punctuation  match with punctuation taken out
  -ignore-whitespace   match with white space taken out
  -r, -regex TEXT      treat TEXT as a regular expression and search for it
  -p, -match-path      match the text against whole paths, not names
  -path FOLDER         only what is inside FOLDER
  -parent-path PATH    only what is inside the folder PATH is in
  -parent FOLDER       only what is directly inside FOLDER
  -search TEXT         add TEXT to the search
  /ad, /a-d            folders only, files only
  /aRHSA...            DIR's attribute letters (R H S D A V X N T L C O I E U P M);
                       a dash before one leaves it out (/a-h: not hidden)
  -search* ...         the rest of the line is the search, switches and all
  -matching-lines      for content: matches, print the matching lines
  -content-lines FILE  print the matching lines of the query in FILE
  -content-max-bytes N, -content-max-lines N   read at most N bytes of it (1 MiB, up to 64 MiB) and print at most
                       N lines (200, up to 100000)
  -match-options N     matching rules as a number, 0 to 255 (the OPT_* bits)

Limits and totals:
  -n N, -count N, -max-results N   at most N results; all of them without it
  -o N, -offset N, -viewport-offset N   skip the first N results
  -viewport-count N    the result limit under its window name
  -get-result-count    print how many results there are, not the results
  -get-total-size      print the total size of the results
  -get-folder-size FOLDER  print the size of FOLDER

Sorting:
  -s                   sort by path
  -sort PROPERTY       sort by a property: name, path, size, date-modified,
                       date-created, date-accessed, extension, title, artist,
                       album, genre, length, date-taken, run-count, random and
                       the rest of the columns below; a -descending or
                       -ascending suffix sets the direction
  -sort-ascending      sort from small or old to large or new
  -sort-descending     sort from large or new to small or old
  /on /os /oe /od      DIR's order: name, size, extension, date modified;
  /o-n /o-s /o-e /o-d  the same, largest or newest first

Columns (one switch per column; the whole path is printed when none is given):
  -add-columns LIST    columns by name, separated by semicolons (size;date-modified)
  -filelist-filename   the file list a result comes from (with -filelist)
  -COLUMN-color N      a console color for a column in text output: 0x00 to 0xFF,
                       background in the high half, text in the low (0x0d)
  -COLUMN-width N      the least width of a column in text output, 0 to 65535
                       (COLUMN: filename name path extension size date-created
                       date-modified date-accessed attributes filelist-filename
                       run-count date-run date-recently-changed)
  -pause, -more        wait for Enter after each page of text
  -no-digit-grouping   write sizes in text output without the thousands separator
  -name -path-column -full-path -extension -size -date-modified -date-created
  -date-accessed -date-changed -date-recently-changed -attributes -size-on-disk
  -file-id -parent-file-id -hard-link-count -run-count -date-run
  -title -artist -album -album-artist -genre -comment -composer -conductor
  -copyright -description -encoded-by -publisher -track -year -length
  -audio-bitrate -audio-format -audio-sample-rate -audio-channels
  -audio-bits-per-sample -video-format -video-bitrate -width -height -bit-depth
  -frame-rate -frame-count -video-track-count -audio-track-count
  -camera-maker -camera-model -lens-model -date-taken -iso-speed -f-stop
  -focal-length -exposure-time -orientation -latitude -longitude -altitude
  -horizontal-resolution -vertical-resolution
  -authors -last-author -company -page-count -slide-count -word-count
  -line-count -subject -keywords -category -md5 -sha1 -sha256 -crc32
  -crc64

Format:
  -txt (default) -csv -tsv -json -efu -m3u, -m3u8
  -export-efu FILE     write the results to FILE (EFU unless another format is given)
  -export-csv FILE -export-tsv FILE -export-json FILE -export-txt FILE
  -export-m3u FILE -export-m3u8 FILE   write the results to FILE in that format
  -utf8-bom            start an exported file with a UTF-8 byte order mark

Index and run history (no search is made):
  -save-db             have the backend write what it keeps in memory
  -reindex             have the backend scan every index again
  -get-run-count FILE  print how often FILE was opened
  -set-run-count FILE N   set it to N
  -inc-run-count FILE  add one opening, now

The service (Linux; what changes its settings needs sudo and restarts it):
  -index-help          how the settings below are written
  -index-settings      print how each file system is indexed; followed by -json, as JSON
  -rescan PATH         read the file system mounted at PATH again; every one without PATH
  -restart-service     restart the service
  -set-index-settings NAME=VALUE ...   how a file system or a volume is indexed
  -set-server-settings NAME   the http or etp server's settings, as lines from standard input
  -set-exclude-settings KEY ...   what is left out of the index, likewise
  -set-store-settings KEY ...     which fields and properties are kept, likewise

Index Journal (what the backend saw change; a line is ID DATE ACTION PATH):
  -journal, -j [FILTER]   list the changes, oldest first; FILTER matches names
                       (wildcards * and ?), case ignored
  -action-filter LIST  only these: file-create folder-create ...-delete ...-modify
                       ...-rename ...-move (separated by semicolons)
  -added-filename-only, -removed-filename-only   match created or deleted names
  -from-change-id N -to-change-id N   changes from N, up to N (not included)
  -from-journal-pos J N -to-journal-pos J N -after-journal-pos J N
  -from-journal-id J -to-journal-id J (there is one journal, id 1)
  -from-date DATE -to-date DATE   local date, YYYY-MM-DD[THH:MM[:SS]]
  -from-yesterday -from-today -from-now -to-today -to-tomorrow -to-now
  -changed-today -changed-yesterday
  -watch               wait for a matching change and print its position
  -get-journal-id      print the journal's id
  -get-journal-pos     print the journal's id and the next change's id

Settings:
  -save-settings       keep the other switches on this line for every run
                       (%APPDATA%\\Everywhere\\es-settings.txt on Windows,
                       ~/.config/everywhere/es-settings.txt elsewhere)
  -clear-settings      forget them
  -get-everything-version   print the Everything version Everywhere answers as
  -argv                accepted; arguments are read the same way from PowerShell

Exit codes:
  -no-result-error     exit with 9 when nothing is found
  -timeout MS          keep trying to reach the backend for MS milliseconds, and wait no longer for its first answer
  -ipc1 -ipc2 -ipc3    accepted; there is one way to talk to the backend
  0 found, 1 other error, 4 a missing or bad parameter, 5 the export file cannot be
  made, 6 an unknown switch, 7 the query failed, 8 no backend to reach, 9 nothing found

File lists:
  -filelist FILE       search FILE instead of the machine's index
  -create-file-list FILE FOLDER   write FOLDER's entries as an EFU file list
  -create-file-list-include-only-folders FILTER   only folders whose name matches
  -create-file-list-include-only-files FILTER     only files whose name matches
  -create-file-list-exclude-folders FILTER        leave out matching folders
  -create-file-list-exclude-files FILTER          leave out matching files
  -create-file-list-no-subfolders                 only FOLDER's own entries
  -create-file-list-no-folders                    files only
  -create-file-list-no-files                      folders only
  -header, -no-header  include or leave out the column names in text output
  -size-format N       0 with units, 1 bytes, 2 KB, 3 MB, 4 GB (default 1)
  -date-format N       0 automatic, 1 ISO-8601, 2 FILETIME, 3 ISO-8601 in UTC,
                       4 user locale, 5 ISO-8601 with fractional seconds, 6 that in UTC
  -double-quote        wrap paths and names in double quotes in text output
  -footer              print the count and total size below the results
  -no-folder-append-path-separator  leave the separator off folder names
  -highlight           mark the matched text in the name and path columns
  -highlight-color N   the mark's color, 0 to 255 or 0x00 to 0xFF (default 11)

Examples:
  es -n 10 -sort date-modified-descending *.pdf
  es -csv -size -sha256 size:>1gb
  es -path /home/user -n 20 report
";

/// Every switch name `es` understands, for telling `/n` from `/home`.
const SWITCHES: &[&str] = &[
    "export-efu",
    "filelist",
    "create-file-list",
    "create-file-list-include-only-folders",
    "create-file-list-include-only-files",
    "create-file-list-exclude-folders",
    "create-file-list-exclude-files",
    "create-file-list-no-subfolders",
    "create-file-list-no-folders",
    "create-file-list-no-files",
    "matching-lines",
    "content-lines",
    "content-max-bytes",
    "content-max-lines",
    "match-options",
    "version",
    "h",
    "help",
    "?",
    "n",
    "count",
    "max-results",
    "viewport-offset",
    "offset",
    "o",
    "viewport-count",
    "i",
    "case",
    "ww",
    "whole-word",
    "whole-words",
    "a",
    "diacritics",
    "prefix",
    "suffix",
    "ignore-punctuation",
    "ignore-whitespace",
    "p",
    "match-path",
    "r",
    "regex",
    "path",
    "parent-path",
    "s",
    "sort-ascending",
    "sort-descending",
    "sort",
    "name",
    "path-column",
    "full-path",
    "extension",
    "ext",
    "size",
    "date-modified",
    "dm",
    "date-created",
    "dc",
    "date-accessed",
    "da",
    "date-changed",
    "attributes",
    "attribs",
    "attrib",
    "date-recently-changed",
    "rc",
    "title",
    "artist",
    "album",
    "album-artist",
    "genre",
    "comment",
    "track",
    "year",
    "length",
    "audio-bitrate",
    "width",
    "height",
    "iso-speed",
    "f-stop",
    "focal-length",
    "exposure-time",
    "lens-model",
    "video-format",
    "frame-rate",
    "frame-count",
    "video-track-count",
    "audio-track-count",
    "authors",
    "last-author",
    "company",
    "page-count",
    "slide-count",
    "word-count",
    "line-count",
    "latitude",
    "longitude",
    "altitude",
    "horizontal-resolution",
    "vertical-resolution",
    "orientation",
    "subject",
    "keywords",
    "category",
    "video-bitrate",
    "composer",
    "conductor",
    "copyright",
    "description",
    "encoded-by",
    "publisher",
    "bit-depth",
    "camera-maker",
    "camera-model",
    "audio-format",
    "audio-sample-rate",
    "audio-channels",
    "audio-bits-per-sample",
    "date-taken",
    "md5",
    "sha1",
    "sha256",
    "crc32",
    "crc64",
    "txt",
    "csv",
    "tsv",
    "json",
    "efu",
    "m3u",
    "m3u8",
    "header",
    "no-header",
    "get-result-count",
    "get-folder-size",
    "socket",
    "rc",
    "get-total-size",
    "size-format",
    "date-format",
    "footer",
    "double-quote",
    "no-folder-append-path-separator",
    "highlight",
    "highlight-color",
    "size-on-disk",
    "file-id",
    "parent-file-id",
    "parentfrn",
    "frn",
    "hard-link-count",
    "run-count",
    "date-run",
    "parent",
    "export-csv",
    "export-json",
    "export-m3u",
    "export-m3u8",
    "export-tsv",
    "export-txt",
    "utf8-bom",
    "no-result-error",
    "timeout",
    "ipc1",
    "ipc2",
    "ipc3",
    "search*",
    "on",
    "o-n",
    "os",
    "o-s",
    "oe",
    "o-e",
    "od",
    "o-d",
    "add-columns",
    "save-db",
    "reindex",
    "set-run-count",
    "inc-run-count",
    "get-run-count",
    "filelist-filename",
    "pause",
    "more",
    "argv",
    "no-digit-grouping",
    "instance",
    "exit",
    "quit",
    "search",
    "get-everything-version",
    "save-settings",
    "clear-settings",
    "journal",
    "j",
    "watch",
    "get-journal-id",
    "get-journal-pos",
    "added-filename-only",
    "removed-filename-only",
    "action-filter",
    "from-change-id",
    "to-change-id",
    "from-journal-pos",
    "to-journal-pos",
    "after-journal-pos",
    "from-journal-id",
    "to-journal-id",
    "from-date",
    "to-date",
    "from-yesterday",
    "from-today",
    "from-now",
    "to-today",
    "to-tomorrow",
    "to-now",
    "changed-today",
    "changed-yesterday",
];

fn parse(args: impl Iterator<Item = String>) -> Result<Option<Options>, String> {
    use everywhere_core::SortKey;
    use everywhere_core::proto::{DESCENDING, MATCH_CASE, MATCH_PATH, REGEX, WHOLE_WORD};
    // The sort direction when a switch says it; otherwise the sort's own (large and new first for sizes and dates).
    let mut direction: Option<bool> = None;
    // `-folder-append-path-separator` and its `no-` form; otherwise on for the export formats.
    let mut folder_separator: Option<bool> = None;
    let mut o = Options {
        socket: everywhere_core::proto::DEFAULT_SOCKET.to_owned(),
        limit: None,
        offset: 0,
        flags: 0,
        sort: SortKey::Name.code(),
        descending: false,
        regex: false,
        paths: Vec::new(),
        columns: Vec::new(),
        format: Format::Plain,
        header: None,
        count_only: false,
        total_size: false,
        folder_size: None,
        size_format: 1,
        date_format: 0,
        footer: false,
        double_quote: false,
        csv_double_quote: true,
        efu_folder_attributes: false,
        folder_separator: true,
        digit_grouping: true,
        instance: None,
        highlight: false,
        highlight_color: 11,
        match_options: 0,
        text: String::new(),
        matching_lines: false,
        content_lines: None,
        content_max_bytes: 1 << 20,
        content_max_lines: 200,
        file_list: None,
        export_efu: None,
        create_file_list: None,
        create_file_list_path: None,
        include_only_folders: Vec::new(),
        include_only_files: Vec::new(),
        exclude_folders: Vec::new(),
        exclude_files: Vec::new(),
        no_subfolders: false,
        no_folders: false,
        no_files: false,
        format_given: false,
        help: false,
        terms: Vec::new(),
        utf8_bom: false,
        no_result_error: false,
        timeout_ms: 0,
        action: None,
        colors: Vec::new(),
        widths: Vec::new(),
        pause: false,
        journal: Journal::default(),
    };
    let mut words: Vec<String> = Vec::new();
    let mut args = Args(args.collect());
    let number = |name: &str, v: Option<String>| -> Result<u64, String> {
        v.ok_or(format!("-{name} needs a number"))?.parse().map_err(|_| format!("-{name} needs a number"))
    };
    while let Some(arg) = args.next() {
        if arg == "--" {
            words.extend(args);
            break;
        }
        // A `/name` is a switch only when it is a switch name and comes before the search text;
        // otherwise it is a path, which is how every search for a folder starts on Linux.
        let slash = arg.strip_prefix('/').filter(|n| {
            words.is_empty()
                && (SWITCHES.contains(n)
                    || dir_attributes(n).is_some()
                    || styled_column(n, "color").is_some()
                    || styled_column(n, "width").is_some())
        });
        let switch = arg.strip_prefix('-').or(slash);
        // A second dash is allowed, so `es --help` works as the hint in the list says.
        let name = switch.map(|n| n.strip_prefix('-').unwrap_or(n));
        let Some(name) = name.filter(|n| !n.is_empty()) else {
            words.push(arg);
            continue;
        };
        match name {
            "matching-lines" => o.matching_lines = true,
            "content-lines" => {
                o.content_lines = Some(args.next().ok_or("-content-lines needs a file path")?);
                o.matching_lines = true;
            }
            "content-max-bytes" => {
                o.content_max_bytes = number(name, args.next())?;
                if o.content_max_bytes == 0 || o.content_max_bytes > 64 << 20 {
                    return Err("-content-max-bytes is 1 to 67108864".into());
                }
            }
            "content-max-lines" => {
                o.content_max_lines =
                    number(name, args.next())?.try_into().map_err(|_| "-content-max-lines is 1 to 100000")?;
                if o.content_max_lines == 0 || o.content_max_lines > 100_000 {
                    return Err("-content-max-lines is 1 to 100000".into());
                }
            }
            "match-options" => {
                o.match_options =
                    number(name, args.next())?.try_into().map_err(|_| "-match-options is 0 to 255")?
            }
            "export-efu" => {
                o.export_efu = Some(args.next().ok_or("-export-efu needs a filename")?);
            }
            "filelist" => o.file_list = Some(args.next().ok_or("-filelist needs a filename")?),
            "create-file-list" => {
                o.create_file_list = Some(args.next().ok_or("-create-file-list needs a filename")?);
                o.create_file_list_path = Some(args.next().ok_or("-create-file-list needs a folder")?);
            }
            "create-file-list-include-only-folders" => {
                o.include_only_folders
                    .push(args.next().ok_or("-create-file-list-include-only-folders needs a filter")?);
            }
            "create-file-list-include-only-files" => {
                o.include_only_files
                    .push(args.next().ok_or("-create-file-list-include-only-files needs a filter")?);
            }
            "create-file-list-exclude-folders" => {
                o.exclude_folders
                    .push(args.next().ok_or("-create-file-list-exclude-folders needs a filter")?);
            }
            "create-file-list-exclude-files" => {
                o.exclude_files.push(args.next().ok_or("-create-file-list-exclude-files needs a filter")?);
            }
            "create-file-list-no-subfolders" => o.no_subfolders = true,
            "create-file-list-no-folders" => o.no_folders = true,
            "create-file-list-no-files" => o.no_files = true,
            "version" => return Ok(None),
            "h" | "help" | "?" => o.help = true,
            "n" | "count" | "max-results" => o.limit = Some(number(name, args.next())?),
            "viewport-offset" | "offset" | "o" => o.offset = number(name, args.next())?,
            "viewport-count" => o.limit = Some(number(name, args.next())?),
            "i" | "case" => o.flags |= MATCH_CASE,
            "ww" | "whole-word" | "whole-words" => o.flags |= WHOLE_WORD,
            "a" | "diacritics" => o.match_options |= everywhere_core::proto::OPT_DIACRITICS,
            "prefix" => o.match_options |= everywhere_core::proto::OPT_PREFIX,
            "suffix" => o.match_options |= everywhere_core::proto::OPT_SUFFIX,
            "ignore-punctuation" => o.match_options |= everywhere_core::proto::OPT_IGNORE_PUNCTUATION,
            "ignore-whitespace" => o.match_options |= everywhere_core::proto::OPT_IGNORE_WHITESPACE,
            "p" | "match-path" => o.flags |= MATCH_PATH,
            "r" | "regex" => {
                o.regex = true;
                o.flags |= REGEX;
                words.push(args.next().ok_or(format!("-{name} needs a search"))?);
            }
            "path" => o.paths.push(("infolder", args.next().ok_or("-path needs a folder")?)),
            // What is in the folder the path is in; `-parent` is what is directly in the path itself.
            "parent-path" => {
                let path = args.next().ok_or("-parent-path needs a path")?;
                let trimmed = path.trim_end_matches(['/', '\\']);
                let parent = match trimmed.rfind(['/', '\\']) {
                    Some(0) => trimmed[..1].to_owned(),
                    Some(at) => trimmed[..at].to_owned(),
                    None => trimmed.to_owned(),
                };
                o.paths.push(("infolder", parent));
            }
            "parent" => o.paths.push(("parent", args.next().ok_or("-parent needs a folder")?)),
            "s" => {
                o.sort = SortKey::Path.code();
                direction = Some(false);
            }
            "sort-ascending" => direction = Some(false),
            "sort-descending" => direction = Some(true),
            "sort" => {
                let spec = args.next().ok_or("-sort needs a property")?;
                let (prop, descending) = match spec.rsplit_once('-') {
                    Some((p, "descending")) => (p, Some(true)),
                    Some((p, "ascending")) => (p, Some(false)),
                    _ => (spec.as_str(), None),
                };
                o.sort = SortKey::from_name(prop).ok_or(format!("cannot sort by `{prop}`"))?.code();
                // Without a direction the one given before stays (voidtools' es keeps it).
                direction = descending.or(direction);
            }
            "name" => o.columns.push(Column::Name),
            "path-column" => o.columns.push(Column::Folder),
            "full-path" | "full-path-and-name" | "filename-column" => o.columns.push(Column::FullPath),
            "extension" | "ext" => o.columns.push(Column::Extension),
            "size" => o.columns.push(Column::Size),
            "date-modified" | "dm" => o.columns.push(Column::Modified),
            "date-created" | "dc" => o.columns.push(Column::Created),
            "date-accessed" | "da" => o.columns.push(Column::Accessed),
            "date-changed" => o.columns.push(Column::Changed),
            "attributes" | "attribs" | "attrib" => o.columns.push(Column::Attributes),
            "date-recently-changed" | "rc" => o.columns.push(Column::RecentlyChanged),
            "title" => o.columns.push(Column::Title),
            "artist" => o.columns.push(Column::Artist),
            "album" => o.columns.push(Column::Album),
            "album-artist" => o.columns.push(Column::AlbumArtist),
            "genre" => o.columns.push(Column::Genre),
            "comment" => o.columns.push(Column::Comment),
            "composer" => o.columns.push(Column::Composer),
            "conductor" => o.columns.push(Column::Conductor),
            "copyright" => o.columns.push(Column::Copyright),
            "description" => o.columns.push(Column::Description),
            "encoded-by" => o.columns.push(Column::EncodedBy),
            "publisher" => o.columns.push(Column::Publisher),
            "track" => o.columns.push(Column::Track),
            "year" => o.columns.push(Column::Year),
            "length" => o.columns.push(Column::Length),
            "audio-bitrate" => o.columns.push(Column::AudioBitrate),
            "width" => o.columns.push(Column::Width),
            "height" => o.columns.push(Column::Height),
            "bit-depth" => o.columns.push(Column::BitDepth),
            "camera-maker" => o.columns.push(Column::CameraMaker),
            "camera-model" => o.columns.push(Column::CameraModel),
            "audio-format" => o.columns.push(Column::AudioFormat),
            "audio-sample-rate" => o.columns.push(Column::SampleRate),
            "audio-channels" => o.columns.push(Column::Channels),
            "audio-bits-per-sample" => o.columns.push(Column::BitsPerSample),
            "date-taken" => o.columns.push(Column::DateTaken),

            "iso-speed" => o.columns.push(Column::IsoSpeed),
            "f-stop" => o.columns.push(Column::FStop),
            "focal-length" => o.columns.push(Column::FocalLength),
            "exposure-time" => o.columns.push(Column::ExposureTime),
            "lens-model" => o.columns.push(Column::LensModel),
            "video-format" => o.columns.push(Column::VideoFormat),
            "frame-rate" => o.columns.push(Column::FrameRate),
            "frame-count" => o.columns.push(Column::FrameCount),
            "video-track-count" => o.columns.push(Column::VideoTrackCount),
            "audio-track-count" => o.columns.push(Column::AudioTrackCount),
            "authors" => o.columns.push(Column::Authors),
            "last-author" => o.columns.push(Column::LastAuthor),
            "company" => o.columns.push(Column::Company),
            "page-count" => o.columns.push(Column::PageCount),
            "slide-count" => o.columns.push(Column::SlideCount),
            "word-count" => o.columns.push(Column::WordCount),
            "line-count" => o.columns.push(Column::LineCount),
            "latitude" => o.columns.push(Column::Latitude),
            "longitude" => o.columns.push(Column::Longitude),
            "altitude" => o.columns.push(Column::Altitude),
            "horizontal-resolution" => o.columns.push(Column::HorizontalResolution),
            "vertical-resolution" => o.columns.push(Column::VerticalResolution),
            "orientation" => o.columns.push(Column::Orientation),
            "subject" => o.columns.push(Column::Subject),
            "keywords" => o.columns.push(Column::Keywords),
            "category" => o.columns.push(Column::Category),
            "video-bitrate" => o.columns.push(Column::VideoBitrate),
            "size-on-disk" => o.columns.push(Column::SizeOnDisk),
            "file-id" | "frn" => o.columns.push(Column::FileId),
            "parent-file-id" | "parentfrn" => o.columns.push(Column::ParentFileId),
            "hard-link-count" => o.columns.push(Column::HardLinkCount),
            "run-count" => o.columns.push(Column::RunCount),
            "date-run" => o.columns.push(Column::DateRun),
            "md5" => o.columns.push(Column::Hash(Algo::Md5)),
            "sha1" => o.columns.push(Column::Hash(Algo::Sha1)),
            "sha256" => o.columns.push(Column::Hash(Algo::Sha256)),
            "crc32" => o.columns.push(Column::Hash(Algo::Crc32)),
            "crc64" => o.columns.push(Column::Hash(Algo::Crc64)),
            "txt" => {
                o.format = Format::Txt;
                o.format_given = true;
            }
            "csv" => {
                o.format = Format::Csv;
                o.format_given = true;
            }
            "tsv" => {
                o.format = Format::Tsv;
                o.format_given = true;
            }
            "json" => {
                o.format = Format::Json;
                o.format_given = true;
            }
            "efu" => {
                o.format = Format::Efu;
                o.format_given = true;
            }
            "m3u" => {
                o.format = Format::M3u;
                o.format_given = true;
            }
            "m3u8" => {
                o.format = Format::M3u8;
                o.format_given = true;
            }
            "header" => o.header = Some(true),
            "no-header" => o.header = Some(false),
            "get-result-count" => o.count_only = true,
            "get-total-size" => o.total_size = true,
            "get-folder-size" => o.folder_size = Some(args.next().ok_or("-get-folder-size needs a folder")?),
            "size-format" => {
                let v = args.next().ok_or("-size-format needs a number")?;
                // Any number is taken, as voidtools' es takes it: those other than 0, 2, 3 and 4 show bytes.
                let f: i64 = v.parse().map_err(|_| format!("Invalid integer parameter: {v}"))?;
                o.size_format = u8::try_from(f).ok().filter(|f| *f <= 4).unwrap_or(1);
            }
            "date-format" => {
                let v = args.next().ok_or("-date-format needs a number")?;
                o.date_format = v.parse().ok().filter(|f| *f <= 6).ok_or("-date-format is 0 to 6")?;
            }
            "footer" => o.footer = true,
            "double-quote" => (o.double_quote, o.csv_double_quote) = (true, true),
            "no-double-quote" => (o.double_quote, o.csv_double_quote) = (false, false),
            "no-folder-append-path-separator" => folder_separator = Some(false),
            "folder-append-path-separator" => folder_separator = Some(true),
            "highlight" => o.highlight = true,
            "highlight-color" => {
                let v = args.next().ok_or("-highlight-color needs a color")?;
                o.highlight_color = match v.strip_prefix("0x") {
                    Some(hex) => u8::from_str_radix(hex, 16).ok(),
                    None => v.parse().ok(),
                }
                .ok_or("-highlight-color is 0 to 255, or 0x00 to 0xFF")?;
            }
            "socket" => o.socket = args.next().ok_or("-socket needs a path")?,
            // The results written to a file in a format: `-export-csv FILE` and the rest, as `-export-efu`.
            "export-csv" | "export-json" | "export-m3u" | "export-m3u8" | "export-tsv" | "export-txt" => {
                o.export_efu = Some(args.next().ok_or(format!("-{name} needs a filename"))?);
                o.format = match name {
                    "export-csv" => Format::Csv,
                    "export-json" => Format::Json,
                    "export-tsv" => Format::Tsv,
                    "export-txt" => Format::Txt,
                    "export-m3u" => Format::M3u,
                    _ => Format::M3u8,
                };
                o.format_given = true;
            }
            "utf8-bom" => o.utf8_bom = true,
            "no-result-error" => o.no_result_error = true,
            "timeout" => o.timeout_ms = number(name, args.next())?,
            // One protocol: Everything's IPC versions are all this one.
            "ipc1" | "ipc2" | "ipc3" => {}
            // `-search*`: the rest of the line is the search, switches and all.
            "search*" => {
                words.extend(args.by_ref());
            }
            // DIR's order switches: name, size, extension, date modified; a dash for largest or newest first.
            "on" | "o-n" | "os" | "o-s" | "oe" | "o-e" | "od" | "o-d" => {
                o.sort = match name.trim_start_matches("o").trim_start_matches('-') {
                    "s" => SortKey::Size,
                    "e" => SortKey::Extension,
                    "d" => SortKey::Modified,
                    _ => SortKey::Name,
                }
                .code();
                direction = Some(name.starts_with("o-"));
            }
            // A list of columns, separated by semicolons or commas: each is read as its own switch.
            "add-columns" => {
                let list = args.next().ok_or("-add-columns needs column names")?;
                for column in list.split([';', ',']).map(str::trim).filter(|c| !c.is_empty()).rev() {
                    args.0.push_front(format!("-{column}"));
                }
            }
            "save-db" => o.action = Some(Action::SaveDb),
            "reindex" => o.action = Some(Action::Reindex),
            "set-run-count" => {
                let file = args.next().ok_or("-set-run-count needs a filename and a count")?;
                let count = number(name, args.next())?
                    .try_into()
                    .map_err(|_| "-set-run-count is at most 4294967295")?;
                o.action = Some(Action::SetRunCount(file, count));
            }
            "inc-run-count" => {
                o.action = Some(Action::IncRunCount(args.next().ok_or("-inc-run-count needs a filename")?))
            }
            "get-run-count" => {
                o.action = Some(Action::GetRunCount(args.next().ok_or("-get-run-count needs a filename")?))
            }
            "filelist-filename" => o.columns.push(Column::FileListFilename),
            "pause" | "more" => o.pause = true,
            // Arguments are read the same way however es is started (PowerShell 7.3's native passing included).
            "argv" => {}
            "no-digit-grouping" => o.digit_grouping = false,
            "instance" => o.instance = Some(args.next().ok_or("-instance needs a name")?),
            "exit" | "quit" => o.action = Some(Action::Exit),
            // `-search TEXT`: added to the search.
            "search" => words.push(args.next().ok_or("-search needs a search")?),
            "get-everything-version" => o.action = Some(Action::EverythingVersion),
            // Handled before the switches are read (see `settings_args`).
            "save-settings" | "clear-settings" => {}
            // The Index Journal.
            "journal" | "j" => o.journal.list = true,
            "watch" => o.journal.watch = true,
            "get-journal-id" => o.journal.get_id = true,
            "get-journal-pos" => o.journal.get_pos = true,
            "added-filename-only" => o.journal.added_only = true,
            "removed-filename-only" => o.journal.removed_only = true,
            "action-filter" => {
                use everywhere_core::proto::{
                    JOURNAL_CREATED, JOURNAL_DELETED, JOURNAL_MODIFIED, JOURNAL_MOVED, JOURNAL_RENAMED,
                };
                let list = args.next().ok_or("-action-filter needs actions")?;
                for action in list.split([';', ',']).map(str::trim).filter(|a| !a.is_empty()) {
                    // A rename or a move the backend could not pair is a removal of the old name and the creation of
                    // the new one (the Linux service records only those).
                    let kinds: &[u8] = match action.trim_start_matches("file-").trim_start_matches("folder-")
                    {
                        "create" => &[JOURNAL_CREATED],
                        "delete" => &[JOURNAL_DELETED],
                        "modify" => &[JOURNAL_MODIFIED],
                        "rename" => &[JOURNAL_RENAMED, JOURNAL_CREATED, JOURNAL_DELETED],
                        "move" => &[JOURNAL_MOVED, JOURNAL_CREATED, JOURNAL_DELETED],
                        _ => return Err(format!("-action-filter: unknown action {action}")),
                    };
                    o.journal.actions.extend_from_slice(kinds);
                }
            }
            "from-change-id" => o.journal.from_id = Some(number(name, args.next())?),
            "to-change-id" => o.journal.to_id = Some(number(name, args.next())?),
            "from-journal-pos" | "to-journal-pos" | "after-journal-pos" => {
                let _journal = number(name, args.next())?;
                let change = number(name, args.next())?;
                match name {
                    "from-journal-pos" => o.journal.from_id = Some(change),
                    "to-journal-pos" => o.journal.to_id = Some(change),
                    _ => o.journal.from_id = Some(change + 1),
                }
            }
            // There is one journal: a later one has no changes yet, and nothing comes before this one.
            "from-journal-id" => {
                if number(name, args.next())? > JOURNAL_ID {
                    o.journal.from_id = Some(u64::MAX);
                }
            }
            "to-journal-id" => {
                if number(name, args.next())? <= JOURNAL_ID {
                    o.journal.to_id = Some(0);
                }
            }
            "from-date" => {
                o.journal.from_time = Some(JournalTime::Date(args.next().ok_or("-from-date needs a date")?))
            }
            "to-date" => {
                o.journal.to_time = Some(JournalTime::Date(args.next().ok_or("-to-date needs a date")?))
            }
            "from-yesterday" => o.journal.from_time = Some(JournalTime::Day(-1)),
            "from-today" => o.journal.from_time = Some(JournalTime::Day(0)),
            "from-now" => o.journal.from_time = Some(JournalTime::Now),
            "to-today" => o.journal.to_time = Some(JournalTime::Day(0)),
            "to-tomorrow" => o.journal.to_time = Some(JournalTime::Day(1)),
            "to-now" => o.journal.to_time = Some(JournalTime::Now),
            "changed-today" => {
                o.journal.from_time = Some(JournalTime::Day(0));
                o.journal.to_time = Some(JournalTime::Day(1));
            }
            "changed-yesterday" => {
                o.journal.from_time = Some(JournalTime::Day(-1));
                o.journal.to_time = Some(JournalTime::Day(0));
            }
            other if styled_column(other, "color").is_some() => {
                let v = args.next().ok_or(format!("-{other} needs a color"))?;
                let color = byte_value(&v).ok_or(format!("-{other} is 0 to 255, or 0x00 to 0xFF"))?;
                o.colors.push((styled_column(other, "color").unwrap_or(Column::Name), color));
            }
            other if styled_column(other, "width").is_some() => {
                let width = number(other, args.next())?;
                let width = usize::try_from(width)
                    .ok()
                    .filter(|w| *w <= 65_535)
                    .ok_or(format!("-{other} is 0 to 65535"))?;
                o.widths.push((styled_column(other, "width").unwrap_or(Column::Name), width));
            }
            other if dir_attributes(other).is_some() => {
                o.terms.extend(dir_attributes(other).unwrap_or_default())
            }
            other => return Err(format!("unknown switch -{other}")),
        }
    }
    o.descending = direction.unwrap_or_else(|| {
        everywhere_core::SortKey::from_code(o.sort).is_some_and(everywhere_core::SortKey::descends)
    });
    if o.descending {
        o.flags |= DESCENDING;
    }
    // Everything that is not a switch is the search.
    o.text = words.join(" ");
    // A regular expression is one `regex:` term, so the folder and attribute filters keep their search syntax
    // (with the search-wide option the whole search would be the expression).
    if o.regex {
        o.flags &= !REGEX;
        if !o.text.is_empty() {
            o.text = format!("regex:\"{}\"", o.text.replace('"', "&quot:"));
        }
    }
    for term in &o.terms {
        if !o.text.is_empty() {
            o.text.push(' ');
        }
        o.text.push_str(term);
    }
    // Everything's `-export-efu` writes EFU unless another format was chosen.
    if o.export_efu.is_some() && !o.format_given {
        o.format = Format::Efu;
    }
    // Folder filters join the search as terms; the path is quoted so spaces and operators stay text.
    for (function, path) in &o.paths {
        let quoted = path.replace('"', "&quot:");
        if !o.text.is_empty() {
            o.text.push(' ');
        }
        // A regex search takes its text as regular expression, so the filter turns it off for itself.
        o.text.push_str(&format!("noregex:{function}:\"{quoted}\""));
    }
    if let Some(folder) = &o.folder_size {
        // The folder itself: a folder whose whole path is this.
        o.text = format!("folder: noregex:path:wfn:\"{}\"", folder.replace('"', "&quot:"));
        o.limit = Some(1);
    }
    if o.matching_lines
        && (!matches!(o.format, Format::Plain | Format::Txt | Format::Json)
            || o.count_only
            || o.total_size
            || o.folder_size.is_some())
    {
        return Err("matching lines supports text or JSON, without count/size modes".into());
    }
    resolve_columns(&mut o);
    // With an offset, Everything counts it in the most results (`-n 2 -o 1` shows one), and voidtools' es shows that.
    if o.offset > 0
        && let Some(limit) = o.limit
    {
        o.limit = Some(limit.saturating_sub(o.offset));
    }
    o.folder_separator = folder_separator.unwrap_or(o.format != Format::Plain);
    Ok(Some(o))
}

/// The columns as voidtools' es 1.1.1.40 settles them. EFU has no name or path column. The filename column is
/// added unless a full path, name or path column was asked for: last in plain output, first in a format. Text and
/// playlists hold only the filename. EFU starts with Filename, Size and Date Modified (what Everything indexes by
/// default), then Date Created and Attributes when asked for, then the rest; an Attributes column not asked for
/// comes after them and says only whether the entry is a folder.
fn resolve_columns(o: &mut Options) {
    if o.format == Format::Efu {
        o.columns.retain(|c| !matches!(c, Column::Name | Column::Folder));
    }
    if !o.columns.iter().any(|c| matches!(c, Column::FullPath | Column::Name | Column::Folder)) {
        if o.format == Format::Plain {
            o.columns.push(Column::FullPath);
        } else {
            o.columns.insert(0, Column::FullPath);
        }
    }
    match o.format {
        Format::Txt | Format::M3u | Format::M3u8 => o.columns = vec![Column::FullPath],
        Format::Efu => {
            for c in [Column::Size, Column::Modified] {
                if !o.columns.contains(&c) {
                    o.columns.push(c);
                }
            }
            let standard =
                [Column::FullPath, Column::Size, Column::Modified, Column::Created, Column::Attributes];
            let mut ordered: Vec<Column> =
                standard.iter().copied().filter(|c| o.columns.contains(c)).collect();
            let first_others = ordered.len();
            ordered.extend(o.columns.iter().copied().filter(|c| !standard.contains(c)));
            if !ordered.contains(&Column::Attributes) {
                ordered.insert(first_others, Column::Attributes);
                o.efu_folder_attributes = true;
            }
            o.columns = ordered;
        }
        _ => {}
    }
    if o.header.is_none() {
        o.header = Some(matches!(o.format, Format::Csv | Format::Tsv | Format::Efu));
    }
    if matches!(o.format, Format::Json | Format::M3u | Format::M3u8) {
        o.header = Some(false);
    }
}

/// A size the way `-size-format` asks: 0 automatic units, 2 to 4 whole KB, MB or GB (rounded up),
/// anything else bytes.
/// A shell wildcard (`*`, `?`) matched against a file or folder name, ignoring ASCII case.
fn wildcard_match(pattern: &str, text: &str) -> bool {
    let p: Vec<char> = pattern.to_lowercase().chars().collect();
    let t: Vec<char> = text.to_lowercase().chars().collect();
    let (mut pi, mut ti) = (0usize, 0usize);
    let mut star: Option<usize> = None;
    let mut star_text = 0usize;
    while ti < t.len() {
        if pi < p.len() && (p[pi] == '?' || p[pi] == t[ti]) {
            pi += 1;
            ti += 1;
        } else if pi < p.len() && p[pi] == '*' {
            star = Some(pi);
            star_text = ti;
            pi += 1;
        } else if let Some(at) = star {
            pi = at + 1;
            star_text += 1;
            ti = star_text;
        } else {
            return false;
        }
    }
    while pi < p.len() && p[pi] == '*' {
        pi += 1;
    }
    pi == p.len()
}

fn name_matches(filters: &[String], name: &str) -> bool {
    filters.iter().any(|filter| wildcard_match(filter, name))
}

fn name_included(filters: &[String], name: &str) -> bool {
    filters.is_empty() || name_matches(filters, name)
}

#[cfg(windows)]
fn file_times(meta: &std::fs::Metadata) -> (u64, u64) {
    use std::os::windows::fs::MetadataExt;
    (meta.last_write_time(), meta.creation_time())
}

#[cfg(not(windows))]
fn file_times(meta: &std::fs::Metadata) -> (u64, u64) {
    fn filetime(time: std::io::Result<std::time::SystemTime>) -> u64 {
        const UNIX_EPOCH_AS_FILETIME: u64 = 116_444_736_000_000_000;
        time.ok().and_then(|t| t.duration_since(std::time::UNIX_EPOCH).ok()).map_or(0, |d| {
            UNIX_EPOCH_AS_FILETIME + d.as_secs() * 10_000_000 + u64::from(d.subsec_nanos()) / 100
        })
    }
    (filetime(meta.modified()), filetime(meta.created()))
}

#[cfg(windows)]
fn file_attributes(meta: &std::fs::Metadata) -> u32 {
    use std::os::windows::fs::MetadataExt;
    meta.file_attributes()
}

#[cfg(not(windows))]
fn file_attributes(meta: &std::fs::Metadata) -> u32 {
    if meta.is_dir() { 0x10 } else { 0x80 }
}

type ListedFile = (std::path::PathBuf, u64, u64, u64, u32);

fn list_folder(
    options: &Options,
    folder: &std::path::Path,
    into: &mut Vec<ListedFile>,
) -> std::io::Result<()> {
    for item in std::fs::read_dir(folder)? {
        let item = item?;
        let path = item.path();
        let name = item.file_name().to_string_lossy().into_owned();
        let meta = item.metadata()?;
        let dir = meta.is_dir();
        if dir {
            if !options.no_folders
                && name_included(&options.include_only_folders, &name)
                && !name_matches(&options.exclude_folders, &name)
            {
                let (modified, created) = file_times(&meta);
                into.push((path.clone(), 0, modified, created, file_attributes(&meta)));
            }
            if !options.no_subfolders {
                list_folder(options, &path, into)?;
            }
        } else if !options.no_files
            && name_included(&options.include_only_files, &name)
            && !name_matches(&options.exclude_files, &name)
        {
            let (modified, created) = file_times(&meta);
            into.push((path, meta.len(), modified, created, file_attributes(&meta)));
        }
    }
    Ok(())
}

/// `-create-file-list FILE FOLDER`: write an EFU list of FOLDER's entries without asking the service.
fn create_file_list(options: &Options, file: &str, folder: &str) -> Result<(), Box<dyn std::error::Error>> {
    use std::io::Write as _;
    let root = std::path::absolute(folder)?;
    let output = std::path::absolute(file)?;
    let mut entries = Vec::new();
    list_folder(options, &root, &mut entries)?;
    // A list written inside the folder it lists must not contain itself.
    entries.retain(|entry| {
        entry.0 != output && !entry.0.to_string_lossy().eq_ignore_ascii_case(&output.to_string_lossy())
    });
    entries.sort_by(|a, b| a.0.cmp(&b.0));
    let mut out = std::io::BufWriter::new(export::create(std::path::Path::new(file))?);
    writeln!(out, "Filename,Size,Date Modified,Date Created,Attributes")?;
    for (path, size, modified, created, attributes) in entries {
        #[cfg(unix)]
        let name = std::os::unix::ffi::OsStrExt::as_bytes(path.as_os_str());
        #[cfg(not(unix))]
        let name = path.to_string_lossy();
        #[cfg(not(unix))]
        let name = name.as_bytes();
        out.write_all(&csv_name(name))?;
        writeln!(out, ",{size},{modified},{created},{attributes}")?;
    }
    out.flush()?;
    Ok(())
}

/// The number a text starts with, its digits grouped in threes with `separator` (`1536 KB` is `1,536 KB`).
fn group_digits(text: &str, separator: &str) -> String {
    let digits = text.bytes().take_while(u8::is_ascii_digit).count();
    let mut out = String::with_capacity(text.len() + digits / 3 * separator.len());
    for (i, c) in text[..digits].chars().enumerate() {
        if i > 0 && (digits - i) % 3 == 0 {
            out.push_str(separator);
        }
        out.push(c);
    }
    out.push_str(&text[digits..]);
    out
}

/// The user's locale's thousands separator, `,` where there is none to ask.
fn thousands_separator() -> &'static str {
    static SEPARATOR: std::sync::OnceLock<String> = std::sync::OnceLock::new();
    SEPARATOR.get_or_init(|| {
        everywhere_sys::locale_thousands_separator().filter(|s| !s.is_empty()).unwrap_or_else(|| ",".into())
    })
}

/// A size as voidtools' es shows it in plain output: 0 automatic units, 2 to 4 whole KB, MB or GB (rounded up), any
/// other bytes; whole numbers grouped in threes unless `grouping` is off.
fn format_size(size: u64, format: u8, grouping: bool) -> String {
    let group =
        |n: u64| if grouping { group_digits(&n.to_string(), thousands_separator()) } else { n.to_string() };
    match format {
        0 => {
            if size < 1000 {
                return format!("{size}  B");
            }
            // The first unit the size is under 1000 of, with two decimals kept (cut, not rounded).
            let (mut unit, mut name) = (1024u128, "KB");
            for next in ["MB", "GB", "TB", "PB"] {
                if u128::from(size) / unit < 1000 {
                    break;
                }
                (unit, name) = (unit * 1024, next);
            }
            let hundredths = u128::from(size) * 100 / unit;
            let text = match hundredths {
                0 => "0".to_owned(),
                1..10 => format!("0.0{hundredths}"),
                10..100 => format!("0.{hundredths}"),
                100..1000 => format!("{}.{:02}", hundredths / 100, hundredths % 100),
                1000..10_000 => format!("{}.{}", hundredths / 100, hundredths / 10 % 10),
                10_000..100_000 => (hundredths / 100).to_string(),
                _ => group((hundredths / 100) as u64),
            };
            format!("{text} {name}")
        }
        2 => format!("{} KB", group(size.div_ceil(1 << 10))),
        3 => format!("{} MB", group(size.div_ceil(1 << 20))),
        4 => format!("{} GB", group(size.div_ceil(1 << 30))),
        _ => group(size),
    }
}

/// One result, taken apart.
struct Entry<'a> {
    path: &'a [u8],
    size: u64,
    mtime: i64,
    created: i64,
    accessed: i64,
    changed: i64,
    recent: i64,
    attrs: u32,
    props: Option<&'a everywhere_core::props::Props>,
    /// Hashes by `Algo::code`, for the columns that ask for them.
    hashes: [Option<&'a [u8]>; 5],
    /// Bytes on disk, file number and hard link count, for the columns that ask for them (`NUMBERS`).
    numbers: [Option<u64>; 6],
    dir: bool,
}

impl Entry<'_> {
    fn name(&self) -> &[u8] {
        match self.path.iter().rposition(|&c| c == b'/') {
            Some(2) if cfg!(windows) && self.path.len() == 3 && self.path[1] == b':' => self.path,
            Some(at) if self.path.len() > 1 => &self.path[at + 1..],
            _ => self.path,
        }
    }

    fn parent(&self) -> &[u8] {
        match self.path.iter().rposition(|&c| c == b'/') {
            Some(0) if self.path.len() > 1 => b"/",
            Some(2) if cfg!(windows) && self.path.get(1) == Some(&b':') => {
                if self.path.len() == 3 {
                    b""
                } else {
                    &self.path[..3]
                }
            }
            Some(at) if self.path.len() > 1 => &self.path[..at],
            _ => b"",
        }
    }

    fn extension(&self) -> &[u8] {
        let name = self.name();
        match name.iter().rposition(|&c| c == b'.') {
            Some(dot) if !self.dir => &name[dot + 1..],
            _ => b"",
        }
    }
}

/// A Windows FILETIME in the chosen `-date-format`: `YYYY-MM-DD HH:MM` in local time by default,
/// seconds for ISO-8601, the raw value for FILETIME, UTC for the UTC forms and fractional seconds
/// for the full resolution forms.
fn format_time(filetime: i64, offset: impl Fn(i64) -> i64, format: u8) -> String {
    if filetime <= 0 {
        return String::new();
    }
    if format == 2 {
        return filetime.to_string();
    }
    // 4: the user's locale, where the system has one to ask (Windows); elsewhere the automatic form below.
    if format == 4
        && let Some(text) = everywhere_sys::locale_date_time(filetime)
    {
        return text;
    }
    let utc = format == 3 || format == 6;
    let unix = filetime / 10_000_000 - 11_644_473_600;
    let unix = unix + if utc { 0 } else { offset(unix) };
    let (days, secs) = (unix.div_euclid(86_400), unix.rem_euclid(86_400));
    // Civil date from days since 1970-01-01.
    let z = days + 719_468;
    let era = z.div_euclid(146_097);
    let doe = z - era * 146_097;
    let yoe = (doe - doe / 1460 + doe / 36_524 - doe / 146_096) / 365;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let day = doy - (153 * mp + 2) / 5 + 1;
    let month = if mp < 10 { mp + 3 } else { mp - 9 };
    let year = yoe + era * 400 + i64::from(month <= 2);
    let (hour, minute, second) = (secs / 3600, secs % 3600 / 60, secs % 60);
    if format == 5 || format == 6 {
        // The last seven digits of the FILETIME are the fraction of the second, in 100 ns units.
        let fraction = filetime.rem_euclid(10_000_000);
        let zone = if utc { "Z" } else { "" };
        return format!(
            "{year:04}-{month:02}-{day:02}T{hour:02}:{minute:02}:{second:02}.{fraction:07}{zone}"
        );
    }
    if format == 1 || format == 3 {
        let zone = if utc { "Z" } else { "" };
        return format!("{year:04}-{month:02}-{day:02}T{hour:02}:{minute:02}:{second:02}{zone}");
    }
    // The automatic format (and 4 where there is no locale to ask) shows minutes.
    format!("{year:04}-{month:02}-{day:02} {hour:02}:{minute:02}")
}

/// Seconds east of UTC here at `unix`: a file of July shows summer time in December too, as other programs show it.
fn local_offset(unix: i64) -> i64 {
    i64::from(everywhere_sys::local_utc_offset(unix))
}

/// Attributes as Everything shows them in `es`: letters, such as `RHD`.
fn attribute_letters(attrs: u32) -> String {
    const LETTERS: [(u32, char); 17] = [
        (0x1, 'R'),
        (0x2, 'H'),
        (0x4, 'S'),
        (0x10, 'D'),
        (0x20, 'A'),
        (0x8000, 'V'),
        (0x20000, 'X'),
        (0x80, 'N'),
        (0x100, 'T'),
        (0x400, 'L'),
        (0x800, 'C'),
        (0x1000, 'O'),
        (0x2000, 'I'),
        (0x4000, 'E'),
        (0x100000, 'U'),
        (0x80000, 'P'),
        (0x400000, 'M'),
    ];
    LETTERS.iter().filter(|&&(bit, _)| attrs & bit != 0).map(|&(_, c)| c).collect()
}

fn prop_text(e: &Entry<'_>, which: PropText) -> Vec<u8> {
    e.props.and_then(|p| which.get(p)).unwrap_or_default().as_bytes().to_vec()
}

/// An f-number, focal length or exposure time as photographers write them: `f/1.8`, `50 mm`, `1/250`.
/// Where a hash goes in a row's hashes.
fn hash_slot(algo: Algo) -> usize {
    match algo {
        Algo::Md5 => 0,
        Algo::Sha1 => 1,
        Algo::Sha256 => 2,
        Algo::Crc32 => 3,
        Algo::Crc64 => 4,
    }
}

fn photo_number(e: &Entry<'_>, which: PropNum) -> Vec<u8> {
    let Some(v) = e.props.and_then(|p| which.get(p)) else { return Vec::new() };
    let hundredths = |v: i128| {
        let (whole, frac) = (v / 100, v % 100);
        if frac == 0 {
            whole.to_string()
        } else if frac % 10 == 0 {
            format!("{whole}.{}", frac / 10)
        } else {
            format!("{whole}.{frac:02}")
        }
    };
    match which {
        PropNum::FStop => format!("f/{}", hundredths(v)),
        PropNum::FocalLength => format!("{} mm", hundredths(v)),
        // Millionths of a degree with a direction, as 40.712800 N; centimeters as meters.
        PropNum::Latitude => format!("{:.6} {}", v.abs() as f64 / 1e6, if v < 0 { 'S' } else { 'N' }),
        PropNum::Longitude => format!("{:.6} {}", v.abs() as f64 / 1e6, if v < 0 { 'W' } else { 'E' }),
        PropNum::Altitude => format!("{:.1} m", v as f64 / 100.0),
        PropNum::HorizontalResolution | PropNum::VerticalResolution => format!("{v} dpi"),
        // Thousandths of a frame per second, shown to two places: 29.97, 30.
        PropNum::FrameRate => format!("{} fps", hundredths(v / 10)),
        PropNum::ExposureTime if v < 1_000_000 => format!("1/{}", (1_000_000 + v / 2) / v),
        PropNum::ExposureTime => format!("{} s", hundredths(v / 10_000)),
        _ => v.to_string(),
    }
    .into_bytes()
}

fn prop_num(e: &Entry<'_>, which: PropNum) -> Vec<u8> {
    e.props.and_then(|p| which.get(p)).map(|v| v.to_string().into_bytes()).unwrap_or_default()
}

/// `3:27` or `1:02:03`; empty when unknown.
fn format_length(ms: u64) -> String {
    if ms == 0 {
        return String::new();
    }
    let s = ms / 1000;
    if s >= 3600 {
        format!("{}:{:02}:{:02}", s / 3600, s % 3600 / 60, s % 60)
    } else {
        format!("{}:{:02}", s / 60, s % 60)
    }
}

/// A name as a field of a list: its bytes as they are, in quotes.
fn csv_name(name: &[u8]) -> Vec<u8> {
    let mut out = vec![b'"'];
    for &b in name {
        out.extend_from_slice(if b == b'"' { b"\"\"" } else { std::slice::from_ref(&b) });
    }
    out.push(b'"');
    out
}

fn json_string(bytes: &[u8]) -> String {
    let mut out = String::from("\"");
    for c in String::from_utf8_lossy(bytes).chars() {
        match c {
            '"' => out.push_str("\\\""),
            '\\' => out.push_str("\\\\"),
            '\n' => out.push_str("\\n"),
            '\r' => out.push_str("\\r"),
            '\t' => out.push_str("\\t"),
            c if c.is_control() => out.push_str(&format!("\\u{:04x}", c as u32)),
            c => out.push(c),
        }
    }
    out.push('"');
    out
}

/// Line ends: CR LF on Windows, as voidtools' es writes them.
const NL: &str = if cfg!(windows) { "\r\n" } else { "\n" };

/// What a column holds for one result, before it is written in a format.
enum Value {
    Text(Vec<u8>),
    Size(Option<u64>),
    Number(Option<u64>),
    /// A FILETIME; 0 or less when unknown.
    Time(i64),
    Attributes(u32),
}

/// A text cell for CSV, TSV or EFU: in double quotes (inner ones doubled) when `always` or when it holds the
/// separator, a double quote or a line break.
fn quoted(text: Vec<u8>, separator: u8, always: bool) -> Vec<u8> {
    if !always && !text.iter().any(|&b| b == separator || b == b'"' || b == b'\r' || b == b'\n') {
        return text;
    }
    let mut out = Vec::with_capacity(text.len() + 2);
    out.push(b'"');
    for b in text {
        if b == b'"' {
            out.push(b'"');
        }
        out.push(b);
    }
    out.push(b'"');
    out
}

/// A column's least width in plain output and whether it is right aligned, from the property formats of
/// voidtools' es (sizes and numbers on the right).
fn column_layout(c: Column) -> (usize, bool) {
    match c {
        Column::Name => (30, false),
        Column::Folder | Column::FullPath | Column::FileListFilename => (47, false),
        Column::Extension | Column::Attributes => (4, false),
        Column::Size | Column::SizeOnDisk => (14, true),
        Column::Modified
        | Column::Created
        | Column::Accessed
        | Column::Changed
        | Column::RecentlyChanged
        | Column::DateRun
        | Column::DateTaken => (19, false),
        Column::RunCount => (7, true),
        Column::HardLinkCount | Column::BitDepth => (2, true),
        Column::Width | Column::Height | Column::Year => (4, true),
        Column::Track => (3, true),
        Column::Channels => (1, true),
        Column::Length => (8, true),
        Column::FileId | Column::ParentFileId => (34, true),
        Column::Hash(Algo::Md5) => (32, false),
        Column::Hash(Algo::Sha1) => (40, false),
        Column::Hash(Algo::Sha256) => (64, false),
        Column::Hash(Algo::Crc32) => (8, false),
        Column::Hash(Algo::Crc64) => (16, false),
        Column::AudioBitrate | Column::VideoBitrate | Column::SampleRate | Column::BitsPerSample => {
            (10, true)
        }
        Column::IsoSpeed
        | Column::FStop
        | Column::FocalLength
        | Column::ExposureTime
        | Column::FrameRate
        | Column::FrameCount
        | Column::VideoTrackCount
        | Column::AudioTrackCount
        | Column::PageCount
        | Column::SlideCount
        | Column::WordCount
        | Column::LineCount
        | Column::Latitude
        | Column::Longitude
        | Column::Altitude
        | Column::HorizontalResolution
        | Column::VerticalResolution => (10, true),
        _ => (32, false),
    }
}

/// A column's key in JSON, as voidtools' es names it: the property's name in lower case with underscores.
fn json_key(c: Column) -> &'static str {
    match c {
        Column::Name => "name",
        Column::Folder => "path",
        Column::FullPath => "filename",
        Column::Extension => "extension",
        Column::Size => "size",
        Column::Modified => "date_modified",
        Column::Created => "date_created",
        Column::Accessed => "date_accessed",
        Column::Changed => "date_changed",
        Column::Attributes => "attributes",
        Column::RecentlyChanged => "date_recently_changed",
        Column::Title => "title",
        Column::Artist => "artist",
        Column::Album => "album",
        Column::AlbumArtist => "album_artist",
        Column::Genre => "genre",
        Column::Comment => "comment",
        Column::Composer => "composer",
        Column::Conductor => "conductor",
        Column::Copyright => "copyright",
        Column::Description => "description",
        Column::EncodedBy => "encoded_by",
        Column::Publisher => "publisher",
        Column::Track => "track",
        Column::Year => "year",
        Column::Length => "length",
        Column::AudioBitrate => "audio_bitrate",
        Column::Width => "width",
        Column::Height => "height",
        Column::BitDepth => "bit_depth",
        Column::CameraMaker => "camera_maker",
        Column::CameraModel => "camera_model",
        Column::AudioFormat => "audio_format",
        Column::SampleRate => "audio_sample_rate",
        Column::Channels => "audio_channels",
        Column::BitsPerSample => "audio_bits_per_sample",
        Column::DateTaken => "date_taken",

        Column::IsoSpeed => "iso_speed",
        Column::FStop => "f_stop",
        Column::FocalLength => "focal_length",
        Column::ExposureTime => "exposure_time",
        Column::LensModel => "lens_model",
        Column::VideoFormat => "video_format",
        Column::FrameRate => "frame_rate",
        Column::FrameCount => "frame_count",
        Column::VideoTrackCount => "video_track_count",
        Column::AudioTrackCount => "audio_track_count",
        Column::Authors => "authors",
        Column::LastAuthor => "last_author",
        Column::Company => "company",
        Column::PageCount => "page_count",
        Column::SlideCount => "slide_count",
        Column::WordCount => "word_count",
        Column::LineCount => "line_count",
        Column::Latitude => "latitude",
        Column::Longitude => "longitude",
        Column::Altitude => "altitude",
        Column::HorizontalResolution => "horizontal_resolution",
        Column::VerticalResolution => "vertical_resolution",
        Column::Orientation => "orientation",
        Column::Subject => "subject",
        Column::Keywords => "keywords",
        Column::Category => "category",
        Column::VideoBitrate => "video_bitrate",
        Column::SizeOnDisk => "size_on_disk",
        Column::FileId => "file_id",
        Column::ParentFileId => "parent_file_id",
        Column::HardLinkCount => "hard_link_count",
        Column::RunCount => "run_count",
        Column::DateRun => "date_run",
        Column::Hash(Algo::Md5) => "md5",
        Column::Hash(Algo::Sha1) => "sha1",
        Column::Hash(Algo::Sha256) => "sha256",
        Column::Hash(Algo::Crc32) => "crc32",
        Column::Hash(Algo::Crc64) => "crc64",
        Column::FileListFilename => "filelist_filename",
    }
}

fn title(c: Column) -> &'static str {
    match c {
        Column::Name => "Name",
        Column::Folder => "Path",
        Column::FullPath => "Filename",
        Column::Extension => "Extension",
        Column::Size => "Size",
        Column::Modified => "Date Modified",
        Column::Created => "Date Created",
        Column::Accessed => "Date Accessed",
        Column::Changed => "Date Changed",
        Column::Attributes => "Attributes",
        Column::RecentlyChanged => "Date Recently Changed",
        Column::Title => "Title",
        Column::Artist => "Artist",
        Column::Album => "Album",
        Column::AlbumArtist => "Album Artist",
        Column::Genre => "Genre",
        Column::Comment => "Comment",
        Column::Composer => "Composer",
        Column::Conductor => "Conductor",
        Column::Copyright => "Copyright",
        Column::Description => "Description",
        Column::EncodedBy => "Encoded By",
        Column::Publisher => "Publisher",
        Column::Track => "Track",
        Column::Year => "Year",
        Column::Length => "Length",
        Column::AudioBitrate => "Audio Bitrate",
        Column::Width => "Width",
        Column::Height => "Height",
        Column::BitDepth => "Bit Depth",
        Column::CameraMaker => "Camera Maker",
        Column::CameraModel => "Camera Model",
        Column::AudioFormat => "Audio Format",
        Column::SampleRate => "Audio Sample Rate",
        Column::Channels => "Audio Channels",
        Column::BitsPerSample => "Audio Bits Per Sample",
        Column::DateTaken => "Date Taken",

        Column::IsoSpeed => "ISO Speed",
        Column::FStop => "F-stop",
        Column::FocalLength => "Focal Length",
        Column::ExposureTime => "Exposure Time",
        Column::LensModel => "Lens Model",
        Column::VideoFormat => "Video Format",
        Column::FrameRate => "Frame Rate",
        Column::FrameCount => "Frame Count",
        Column::VideoTrackCount => "Video Track Count",
        Column::AudioTrackCount => "Audio Track Count",
        Column::Authors => "Authors",
        Column::LastAuthor => "Last Author",
        Column::Company => "Company",
        Column::PageCount => "Page Count",
        Column::SlideCount => "Slide Count",
        Column::WordCount => "Word Count",
        Column::LineCount => "Line Count",
        Column::Latitude => "Latitude",
        Column::Longitude => "Longitude",
        Column::Altitude => "Altitude",
        Column::HorizontalResolution => "Horizontal Resolution",
        Column::VerticalResolution => "Vertical Resolution",
        Column::Orientation => "Orientation",
        Column::Subject => "Subject",
        Column::Keywords => "Keywords",
        Column::Category => "Category",
        Column::VideoBitrate => "Video Bitrate",
        Column::SizeOnDisk => "Size on Disk",
        Column::FileId => "File ID",
        Column::ParentFileId => "Parent File ID",
        Column::HardLinkCount => "Hard Link Count",
        Column::RunCount => "Run Count",
        Column::DateRun => "Date Run",
        Column::FileListFilename => "File List Filename",
        Column::Hash(Algo::Md5) => "MD5",
        Column::Hash(Algo::Sha1) => "SHA-1",
        Column::Hash(Algo::Sha256) => "SHA-256",
        Column::Hash(Algo::Crc32) => "CRC-32",
        Column::Hash(Algo::Crc64) => "CRC-64",
    }
}

/// Writes results in the chosen format.
struct Printer<'a, W: std::io::Write> {
    out: W,
    opts: &'a Options,
    /// `local_offset`.
    offset: fn(i64) -> i64,
    first: bool,
    /// For `-footer`: how many results were printed, and the total of their sizes.
    rows: u64,
    total_size: u64,
    /// What to mark with `-highlight`, and the row it is marked in: its path, and where the name begins.
    marks: everywhere_core::query::Marks,
    current: (Vec<u8>, usize),
    /// The results go to the console (not to an export file): column colors apply.
    console: bool,
    /// Lines written, for `-pause`.
    lines: u64,
}

impl<W: std::io::Write> Printer<'_, W> {
    fn start(&mut self) -> std::io::Result<()> {
        let o = self.opts;
        if o.matching_lines {
            return if o.format == Format::Json { write!(self.out, "[") } else { Ok(()) };
        }
        if o.header == Some(true) {
            let cells: Vec<(Column, Vec<u8>)> =
                o.columns.iter().map(|&c| (c, title(c).as_bytes().to_vec())).collect();
            self.line(cells)?;
        }
        Ok(())
    }

    /// One line of cells as voidtools' es writes it: separated by a comma (CSV, EFU, JSON), a tab (TSV) or a space;
    /// in plain output each cell but the last is padded to its column's width, a long cell taking from the padding
    /// of the cells after it. Lines end with CR LF on Windows.
    fn line(&mut self, cells: Vec<(Column, Vec<u8>)>) -> std::io::Result<()> {
        let o = self.opts;
        let separator: &[u8] = match o.format {
            Format::Csv | Format::Efu | Format::Json => b",",
            Format::Tsv => b"\t",
            _ => b" ",
        };
        let mut line = Vec::new();
        let mut overflow = 0usize;
        let count = cells.len();
        for (i, (c, mut text)) in cells.into_iter().enumerate() {
            if i > 0 {
                line.extend_from_slice(separator);
            }
            if o.format != Format::Plain {
                line.extend_from_slice(&text);
                continue;
            }
            let length = String::from_utf8_lossy(&text).chars().count();
            let (mut width, right) = column_layout(c);
            if let Some(&(_, w)) = o.widths.iter().rev().find(|(column, _)| *column == c) {
                width = w;
            }
            let fill = |overflow: &mut usize| {
                let mut n = width.saturating_sub(length);
                let taken = n.min(*overflow);
                n -= taken;
                *overflow -= taken;
                vec![b' '; n]
            };
            let last = i + 1 == count;
            if self.console && o.highlight && matches!(c, Column::Name | Column::Folder | Column::FullPath) {
                text = self.highlight(c, &text);
            }
            let text = self.colored(c, text);
            if !last && right && length < width {
                line.extend_from_slice(&fill(&mut overflow));
            }
            line.extend_from_slice(&text);
            if !last && !right && length < width {
                line.extend_from_slice(&fill(&mut overflow));
            }
            overflow += length.saturating_sub(width);
        }
        if o.format == Format::Json {
            let start: &[u8] = if self.first { b"[{" } else { b",\r\n{" };
            let start: Vec<u8> = if cfg!(windows) {
                start.to_vec()
            } else {
                String::from_utf8_lossy(start).replace('\r', "").into_bytes()
            };
            self.out.write_all(&start)?;
            self.out.write_all(&line)?;
            self.first = false;
            return self.out.write_all(b"}");
        }
        line.extend_from_slice(NL.as_bytes());
        #[cfg(windows)]
        if o.format == Format::M3u {
            // M3U is written in the system's ANSI code page, M3U8 in UTF-8.
            line = everywhere_sys::ansi_bytes(&String::from_utf8_lossy(&line));
        }
        self.out.write_all(&line)?;
        if matches!(o.format, Format::Plain | Format::Txt) { self.paged() } else { Ok(()) }
    }

    /// A cell's text in the chosen format, as voidtools' es writes each kind of value.
    fn cell(&self, c: Column, value: Value) -> Vec<u8> {
        let o = self.opts;
        let time = |t: i64| format_time(t, self.offset, o.date_format);
        if o.format == Format::Json {
            let shown = match value {
                Value::Text(t) => json_string(&t),
                Value::Size(n) | Value::Number(n) => n.map_or_else(|| "null".to_owned(), |n| n.to_string()),
                Value::Time(t) if t <= 0 => "null".to_owned(),
                Value::Time(t) if matches!(o.date_format, 0 | 2) => t.to_string(),
                Value::Time(t) => json_string(time(t).as_bytes()),
                Value::Attributes(a) => a.to_string(),
            };
            return format!("{}:{shown}", json_string(json_key(c).as_bytes())).into_bytes();
        }
        let value = match value {
            Value::Text(t) if self.console => Value::Text(printable(&t, &[])),
            value => value,
        };
        match value {
            Value::Text(t) => match o.format {
                Format::Csv => quoted(t, b',', o.csv_double_quote),
                Format::Tsv => quoted(t, b'\t', o.double_quote),
                Format::Efu => quoted(t, b',', true),
                _ if o.double_quote => [b"\"".as_slice(), &t, b"\""].concat(),
                _ => t,
            },
            Value::Size(n) if o.format == Format::Plain => {
                n.map(|n| format_size(n, o.size_format, o.digit_grouping)).unwrap_or_default().into_bytes()
            }
            Value::Size(n) | Value::Number(n) => n.map(|n| n.to_string()).unwrap_or_default().into_bytes(),
            Value::Time(t) if t <= 0 => Vec::new(),
            Value::Time(t)
                if matches!(o.format, Format::Plain | Format::Csv | Format::Tsv) || o.date_format != 0 =>
            {
                time(t).into_bytes()
            }
            Value::Time(t) => t.to_string().into_bytes(),
            Value::Attributes(a) if o.format == Format::Plain => attribute_letters(a).into_bytes(),
            Value::Attributes(a) => a.to_string().into_bytes(),
        }
    }

    fn row(&mut self, e: &Entry<'_>) -> std::io::Result<()> {
        self.rows = self.rows.saturating_add(1);
        self.total_size = self.total_size.saturating_add(e.size);
        let o = self.opts;
        if self.console && !self.marks.is_empty() {
            self.current = (e.path.to_vec(), e.path.len() - e.name().len());
        }
        let cells: Vec<(Column, Vec<u8>)> =
            o.columns.iter().map(|&c| (c, self.cell(c, self.value(c, e)))).collect();
        self.line(cells)
    }

    /// The value a column holds for one result.
    fn value(&self, c: Column, e: &Entry<'_>) -> Value {
        let o = self.opts;
        let text = |bytes: Vec<u8>| Value::Text(bytes);
        let number = |which: PropNum| {
            Value::Number(e.props.and_then(|p| which.get(p)).and_then(|v| u64::try_from(v).ok()))
        };
        match c {
            Column::Name => text(e.name().to_vec()),
            Column::Folder => text(shown_path(e.parent())),
            Column::FullPath => {
                let mut path = shown_path(e.path);
                // Folders end with the separator in the export formats, unless the switch takes it away.
                if e.dir && o.folder_separator && path.last() != Some(&SEPARATOR) {
                    path.push(SEPARATOR);
                }
                text(path)
            }
            Column::Extension => text(e.extension().to_vec()),
            Column::Size => Value::Size(Some(e.size)),
            Column::SizeOnDisk => Value::Size(e.numbers[0]),
            Column::Modified => Value::Time(e.mtime),
            Column::Created => Value::Time(e.created),
            Column::Accessed => Value::Time(e.accessed),
            Column::Changed => Value::Time(e.changed),
            Column::RecentlyChanged => Value::Time(e.recent),
            Column::DateRun => Value::Time(e.numbers[4].map_or(0, |n| n as i64)),
            Column::DateTaken => Value::Time(e.props.map_or(0, |p| p.date_taken)),
            Column::Attributes if o.efu_folder_attributes => Value::Attributes(if e.dir { 0x10 } else { 0 }),
            Column::Attributes => Value::Attributes(e.attrs),
            Column::FileId => Value::Number(e.numbers[1]),
            Column::ParentFileId => Value::Number(e.numbers[5]),
            Column::HardLinkCount => Value::Number(e.numbers[2]),
            Column::RunCount => Value::Number(e.numbers[3]),
            Column::Track => number(PropNum::Track),
            Column::Year => number(PropNum::Year),
            Column::AudioBitrate => number(PropNum::AudioBitrate),
            Column::Width => number(PropNum::Width),
            Column::Height => number(PropNum::Height),
            Column::BitDepth => number(PropNum::BitDepth),
            Column::SampleRate => number(PropNum::SampleRate),
            Column::Channels => number(PropNum::Channels),
            Column::BitsPerSample => number(PropNum::BitsPerSample),
            _ => text(self.shown(c, e)),
        }
    }

    /// The other columns, written as text.
    fn shown(&self, c: Column, e: &Entry<'_>) -> Vec<u8> {
        let o = self.opts;
        match c {
            Column::Name => {
                let mut name = e.name().to_vec();
                // Folder names end with the separator unless the switch takes it away.
                if e.dir && o.folder_separator {
                    name.push(SEPARATOR);
                }
                name
            }
            Column::Folder => shown_path(e.parent()),
            Column::FullPath => shown_path(e.path),
            Column::Extension => e.extension().to_vec(),
            Column::Size => format_size(e.size, o.size_format, o.digit_grouping).into_bytes(),
            Column::Modified => format_time(e.mtime, self.offset, o.date_format).into_bytes(),
            Column::Created => format_time(e.created, self.offset, o.date_format).into_bytes(),
            Column::Accessed => format_time(e.accessed, self.offset, o.date_format).into_bytes(),
            Column::Changed => format_time(e.changed, self.offset, o.date_format).into_bytes(),
            Column::Attributes => attribute_letters(e.attrs).into_bytes(),
            Column::RecentlyChanged => format_time(e.recent, self.offset, o.date_format).into_bytes(),
            Column::Title => prop_text(e, PropText::Title),
            Column::Artist => prop_text(e, PropText::Artist),
            Column::Album => prop_text(e, PropText::Album),
            Column::AlbumArtist => prop_text(e, PropText::AlbumArtist),
            Column::Genre => prop_text(e, PropText::Genre),
            Column::Comment => prop_text(e, PropText::Comment),
            Column::Composer => prop_text(e, PropText::Composer),
            Column::Conductor => prop_text(e, PropText::Conductor),
            Column::Copyright => prop_text(e, PropText::Copyright),
            Column::Description => prop_text(e, PropText::Description),
            Column::EncodedBy => prop_text(e, PropText::EncodedBy),
            Column::Publisher => prop_text(e, PropText::Publisher),
            Column::Track => prop_num(e, PropNum::Track),
            Column::Year => prop_num(e, PropNum::Year),
            Column::Length => e.props.map(|p| format_length(p.length_ms)).unwrap_or_default().into_bytes(),
            Column::AudioBitrate => prop_num(e, PropNum::AudioBitrate),
            Column::Width => prop_num(e, PropNum::Width),
            Column::Height => prop_num(e, PropNum::Height),
            Column::BitDepth => prop_num(e, PropNum::BitDepth),
            Column::CameraMaker => prop_text(e, PropText::CameraMaker),
            Column::CameraModel => prop_text(e, PropText::CameraModel),
            Column::AudioFormat => prop_text(e, PropText::AudioFormat),
            Column::SampleRate => prop_num(e, PropNum::SampleRate),
            Column::Channels => prop_num(e, PropNum::Channels),
            Column::BitsPerSample => prop_num(e, PropNum::BitsPerSample),
            Column::DateTaken => e
                .props
                .map(|p| format_time(p.date_taken, self.offset, o.date_format))
                .unwrap_or_default()
                .into_bytes(),
            Column::IsoSpeed => prop_num(e, PropNum::IsoSpeed),
            Column::FStop => photo_number(e, PropNum::FStop),
            Column::FocalLength => photo_number(e, PropNum::FocalLength),
            Column::ExposureTime => photo_number(e, PropNum::ExposureTime),
            Column::LensModel => prop_text(e, PropText::LensModel),
            Column::VideoFormat => prop_text(e, PropText::VideoFormat),
            Column::FrameRate => photo_number(e, PropNum::FrameRate),
            Column::FrameCount => prop_num(e, PropNum::FrameCount),
            Column::VideoTrackCount => prop_num(e, PropNum::VideoTrackCount),
            Column::AudioTrackCount => prop_num(e, PropNum::AudioTrackCount),
            Column::Authors => prop_text(e, PropText::Authors),
            Column::LastAuthor => prop_text(e, PropText::LastAuthor),
            Column::Company => prop_text(e, PropText::Company),
            Column::PageCount => prop_num(e, PropNum::PageCount),
            Column::SlideCount => prop_num(e, PropNum::SlideCount),
            Column::WordCount => prop_num(e, PropNum::WordCount),
            Column::LineCount => prop_num(e, PropNum::LineCount),
            Column::Latitude => photo_number(e, PropNum::Latitude),
            Column::Longitude => photo_number(e, PropNum::Longitude),
            Column::Altitude => photo_number(e, PropNum::Altitude),
            Column::HorizontalResolution => photo_number(e, PropNum::HorizontalResolution),
            Column::VerticalResolution => photo_number(e, PropNum::VerticalResolution),
            Column::Orientation => prop_text(e, PropText::Orientation),
            Column::Subject => prop_text(e, PropText::Subject),
            Column::Keywords => prop_text(e, PropText::Keywords),
            Column::Category => prop_text(e, PropText::Category),
            Column::VideoBitrate => e
                .props
                .and_then(|p| PropNum::VideoBitrate.get(p))
                .map(|v| format!("{v} kbps").into_bytes())
                .unwrap_or_default(),
            Column::SizeOnDisk => e.numbers[0]
                .map(|n| format_size(n, o.size_format, o.digit_grouping))
                .unwrap_or_default()
                .into_bytes(),
            Column::FileId => e.numbers[1].map(|n| n.to_string()).unwrap_or_default().into_bytes(),
            Column::ParentFileId => e.numbers[5].map(|n| n.to_string()).unwrap_or_default().into_bytes(),
            Column::HardLinkCount => e.numbers[2].map(|n| n.to_string()).unwrap_or_default().into_bytes(),
            Column::RunCount => e.numbers[3].map(|n| n.to_string()).unwrap_or_default().into_bytes(),
            Column::DateRun => e.numbers[4]
                .map(|n| format_time(n as i64, self.offset, o.date_format))
                .unwrap_or_default()
                .into_bytes(),
            Column::Hash(a) => e.hashes[hash_slot(a)]
                .map(|h| h.iter().map(|b| format!("{b:02x}")).collect::<String>().into_bytes())
                .unwrap_or_default(),
            Column::FileListFilename => {
                let name = o.file_list.clone().unwrap_or_default();
                if cfg!(windows) { name.replace('/', "\\") } else { name }.into_bytes()
            }
        }
    }

    /// A text cell in its column's `-<column>-color`, when the results go to the console.
    fn colored(&self, c: Column, value: Vec<u8>) -> Vec<u8> {
        if !self.console {
            return value;
        }
        let Some(&(_, color)) = self.opts.colors.iter().rev().find(|(column, _)| *column == c) else {
            return value;
        };
        let mut out = console_color(color).into_bytes();
        out.extend_from_slice(&value);
        out.extend_from_slice(b"\x1b[0m");
        out
    }

    /// `-pause`, `-more`: after each page of lines, wait for Enter (the end of the input goes on).
    fn paged(&mut self) -> std::io::Result<()> {
        if !self.opts.pause {
            return Ok(());
        }
        self.lines += 1;
        let page =
            std::env::var("LINES").ok().and_then(|l| l.parse::<u64>().ok()).filter(|&l| l > 1).unwrap_or(25)
                - 1;
        if self.lines.is_multiple_of(page) {
            self.out.flush()?;
            eprint!("-- More -- (Enter)");
            let mut answer = String::new();
            std::io::stdin().read_line(&mut answer)?;
            eprint!("\r                  \r");
        }
        Ok(())
    }

    /// A cell of the row with what the search found in it marked in the highlight color, as ANSI escapes.
    fn highlight(&self, column: Column, bytes: &[u8]) -> Vec<u8> {
        let (path, name) = &self.current;
        // Marked in the whole path, and shown in the part of it that the cell has. Quotes may be around it.
        let part = match column {
            Column::Name => *name..path.len(),
            Column::Folder => 0..name.saturating_sub(1),
            _ => 0..path.len(),
        };
        let mut marked = vec![false; bytes.len()];
        let shown = shown_path(&path[part.clone()]);
        if !shown.is_empty()
            && let Some(at) = bytes.windows(shown.len()).position(|w| w == shown)
        {
            for range in self.marks.ranges(path, *name) {
                let (from, to) = (range.start.max(part.start), range.end.min(part.end));
                if from < to {
                    marked[at + from - part.start..at + to - part.start].fill(true);
                }
            }
        }
        let mut out = Vec::with_capacity(bytes.len() + 16);
        let mut inside = false;
        for (i, &b) in bytes.iter().enumerate() {
            if marked[i] != inside {
                if marked[i] {
                    out.extend_from_slice(format!("\x1b[1;38;5;{}m", self.opts.highlight_color).as_bytes());
                } else {
                    out.extend_from_slice(b"\x1b[0m");
                }
                inside = marked[i];
            }
            out.push(b);
        }
        if inside {
            out.extend_from_slice(b"\x1b[0m");
        }
        out
    }

    fn finish(&mut self) -> std::io::Result<()> {
        let o = self.opts;
        if o.matching_lines && o.format == Format::Json {
            return writeln!(self.out, "\n]");
        }
        if o.format == Format::Json {
            // Nothing at all when there were no results, as voidtools' es.
            return if self.first { Ok(()) } else { write!(self.out, "]{NL}") };
        }
        // The footer sits below the results, where machine formats would break.
        if o.footer && matches!(o.format, Format::Plain | Format::Txt | Format::Csv | Format::Tsv) {
            let size = format_size(self.total_size, o.size_format, o.digit_grouping);
            let items = if self.rows == 1 { "item" } else { "items" };
            write!(self.out, "{NL}{} {items}, total size {size}{NL}", self.rows)?;
        }
        Ok(())
    }
}

/// Asks for hashes or numbers of files: many, or large ones, take more than the time there is for one answer.
#[cfg(any(unix, windows))]
fn ask_until_read(
    stream: &mut (impl std::io::Read + std::io::Write),
    request: &everywhere_core::proto::Request,
) -> Result<Option<everywhere_core::proto::Response>, Box<dyn std::error::Error>> {
    use everywhere_core::proto::{MAX_RESPONSE, NOT_ALL_READ, Response, read_frame, write_frame};
    loop {
        write_frame(stream, &request.encode())?;
        let frame = read_frame(stream, MAX_RESPONSE)?.ok_or("the service closed the connection")?;
        match Response::decode(&frame) {
            Some(Response::Error(why)) if why == NOT_ALL_READ => {}
            other => return Ok(other),
        }
    }
}

#[cfg(any(unix, windows))]
fn run() -> Result<(), Box<dyn std::error::Error>> {
    use everywhere_core::FLAG_DIR;
    use everywhere_core::proto::{
        FRESH, MAX_HASH_ROWS, MAX_RESPONSE, MAX_ROWS, PROPS, Request, Response, read_frame, write_frame,
    };
    let Some(args) = settings_args(arguments().skip(1).collect())? else {
        return Ok(());
    };
    let parsed = parse(args.into_iter()).map_err(|e| {
        Exit(if e.starts_with("unknown switch") || e.contains("not supported yet") { 6 } else { 4 }, e)
    })?;
    let Some(o) = parsed else {
        println!("{}", everywhere_core::VERSION);
        return Ok(());
    };
    if o.help {
        print!("{HELP}");
        return Ok(());
    }
    if o.action == Some(Action::EverythingVersion) {
        println!("{EVERYTHING_VERSION}");
        return Ok(());
    }
    if o.action == Some(Action::Exit) {
        return exit_window(&o);
    }
    if let Some(path) = &o.content_lines {
        return contentlines::print_file(&o, path);
    }
    if let (Some(file), Some(folder)) = (&o.create_file_list, &o.create_file_list_path) {
        return create_file_list(&o, file, folder);
    }
    // `-timeout`: the backend may be starting; it is tried again until the time is up.
    let started_at = std::time::Instant::now();
    let mut stream = loop {
        #[cfg(unix)]
        let connection = std::os::unix::net::UnixStream::connect(&o.socket);
        #[cfg(windows)]
        let connection = {
            let prefix = r"\\.\pipe\";
            let name = o.socket.strip_prefix(prefix).unwrap_or(&o.socket);
            if name.is_empty() || !name.bytes().all(|byte| byte.is_ascii_alphanumeric() || byte == b'-') {
                return Err(Exit(4, "provide a local Everywhere pipe name with -socket".into()).into());
            }
            std::fs::OpenOptions::new().read(true).write(true).open(format!("{prefix}{name}"))
        };
        match connection {
            Ok(stream) => break stream,
            Err(_) if started_at.elapsed().as_millis() < u128::from(o.timeout_ms) => {
                std::thread::sleep(std::time::Duration::from_millis(100));
            }
            Err(e) => {
                return Err(
                    Exit(8, format!("cannot reach the Everywhere backend at {}: {e}", o.socket)).into()
                );
            }
        }
    };
    // One that takes the connection and says nothing is not reached either. (What it is told is what it assumes anyway.)
    #[cfg(unix)]
    if o.timeout_ms > 0 {
        let left = std::time::Duration::from_millis(o.timeout_ms).saturating_sub(started_at.elapsed());
        stream.set_read_timeout(Some(left.max(std::time::Duration::from_millis(100))))?;
        stream.set_write_timeout(Some(std::time::Duration::from_secs(5)))?;
        write_frame(&mut stream, &Request::Dates { day_first: false, week_start: 0 }.encode())
            .and_then(|()| read_frame(&mut stream, MAX_RESPONSE))
            .ok()
            .flatten()
            .ok_or_else(|| Exit(8, format!("the Everywhere backend at {} does not answer", o.socket)))?;
        stream.set_read_timeout(None)?;
        stream.set_write_timeout(None)?;
    }
    if let Some(action) = &o.action {
        return run_action(&mut stream, action);
    }
    let j = &o.journal;
    if j.list || j.watch || j.get_id || j.get_pos {
        return run_journal(&mut stream, &o);
    }
    // The service cannot see this locale: whether 3/4/2026 is in March or April, and the first day of the week.
    #[cfg(target_os = "linux")]
    if let Some((day_first, week_start)) = everywhere_sys::locale_dates().filter(|dates| *dates != (false, 0))
    {
        write_frame(&mut stream, &Request::Dates { day_first, week_start }.encode())
            .map_err(|e| Exit(7, format!("the request could not be sent: {e}")))?;
        read_frame(&mut stream, MAX_RESPONSE)
            .map_err(|e| Exit(7, format!("the reply could not be read: {e}")))?
            .ok_or_else(|| Exit(7, "the service closed the connection".into()))?;
    }
    if let Some(list) = &o.file_list {
        const MOST: u64 = 256 << 20;
        if std::fs::metadata(list).map(|m| m.len() > MOST).unwrap_or(false) {
            return Err("the file list is larger than 256 MB".into());
        }
        let text = std::fs::read(list).map_err(|e| format!("cannot read {list}: {e}"))?;
        let mut step = |which: u8, data: Vec<u8>| -> Result<(), Box<dyn std::error::Error>> {
            write_frame(&mut stream, &Request::FileList { step: which, data }.encode())?;
            let frame = read_frame(&mut stream, MAX_RESPONSE)?.ok_or("the service closed the connection")?;
            match Response::decode(&frame) {
                Some(Response::Done) => Ok(()),
                Some(Response::Error(error)) => Err(error.into()),
                _ => Err("unexpected reply while opening the file list".into()),
            }
        };
        step(0, list.clone().into_bytes())?;
        for piece in text.chunks(60 * 1024) {
            step(1, piece.to_vec())?;
        }
        step(2, Vec::new())?;
    }
    let now =
        std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map_or(0, |d| d.as_secs() as i64);
    let utc_offset = everywhere_sys::local_utc_offset(now);

    let output: Box<dyn std::io::Write> = match &o.export_efu {
        Some(path) => {
            let file = export::create(std::path::Path::new(path))
                .map_err(|e| Exit(5, format!("cannot write {path}: {e}")))?;
            let mut out = std::io::BufWriter::new(file);
            if o.utf8_bom {
                std::io::Write::write_all(&mut out, b"\xEF\xBB\xBF")?;
            }
            Box::new(out)
        }
        None => Box::new(std::io::stdout()),
    };
    let marks = if o.highlight { marks_of(&o) } else { Default::default() };
    let mut printer = Printer {
        out: output,
        opts: &o,
        offset: local_offset,
        first: true,
        rows: 0,
        total_size: 0,
        marks,
        current: Default::default(),
        console: o.export_efu.is_none() && std::io::IsTerminal::is_terminal(&std::io::stdout()),
        lines: 0,
    };
    let mut offset = o.offset;
    let mut shown = 0u64;
    let mut started = false;
    let mut sum = 0u64;
    // The list that the service keeps for the pages after the first.
    let mut list = None;
    loop {
        let want = match (o.count_only, o.limit) {
            (true, _) => 0,
            (false, _) if o.total_size && o.limit.is_none() => MAX_ROWS,
            (false, Some(limit)) => (limit - shown).min(u64::from(MAX_ROWS)) as u32,
            (false, None) => MAX_ROWS,
        };
        let request = Request::Search {
            // Folders first in an ascending sort and last in a descending one, as Everything orders them; a
            // folders-first function in the search comes later and wins.
            query: format!("folders-first-ascending: {}", o.text),
            // Only the first request asks for the search to be run; the rest page through it.
            flags: o.flags
                | if started { 0 } else { FRESH }
                | if o.columns.iter().any(|c| c.needs_props()) { PROPS } else { 0 },
            sort: o.sort,
            utc_offset,
            offset: offset.min(u64::from(u32::MAX)) as u32,
            limit: want,
            match_options: o.match_options,
        };
        let failed = |what: String| Exit(7, what);
        write_frame(&mut stream, &request.encode())
            .map_err(|e| failed(format!("the query could not be sent: {e}")))?;
        let frame = read_frame(&mut stream, MAX_RESPONSE)
            .map_err(|e| failed(format!("the reply could not be read: {e}")))?
            .ok_or_else(|| failed("the service closed the connection".into()))?;
        let response = Response::decode(&frame)
            .ok_or_else(|| failed("the service sent a reply this client does not understand".into()))?;
        match response {
            Response::Results { total, version, rows, .. } => {
                // It made another when the index was replaced (a drive was read again): its rows have other places.
                if *list.get_or_insert(version) != version {
                    return Err(failed("the results changed while they were read; try again".into()).into());
                }
                if total == 0
                    && !started
                    && o.flags & everywhere_core::proto::REGEX == 0
                    && let Some(hint) = everywhere_core::query::hint(&o.text)
                {
                    eprintln!("es: {hint}");
                }
                if o.no_result_error && total == 0 && !started {
                    if o.count_only {
                        println!("0");
                    }
                    return Err(Exit(9, "no results".into()).into());
                }
                if o.count_only {
                    println!("{total}");
                    return Ok(());
                }
                if o.folder_size.is_some() {
                    return match rows.first() {
                        Some(row) => {
                            println!("{}", format_size(row.size, o.size_format, o.digit_grouping));
                            Ok(())
                        }
                        None => Err("folder not found".into()),
                    };
                }
                if o.total_size {
                    sum += rows.iter().map(|r| r.size).fold(0u64, u64::saturating_add);
                    offset += rows.len() as u64;
                    if rows.is_empty() || offset >= total || o.limit.is_some_and(|l| offset - o.offset >= l) {
                        println!("{}", format_size(sum, o.size_format, o.digit_grouping));
                        return Ok(());
                    }
                    started = true;
                    continue;
                }
                if !started {
                    printer.start()?;
                    started = true;
                }
                // Hashes make the service read each file, so they are asked for only when a column wants one.
                let mut hashes: Vec<[Vec<u8>; 5]> = vec![Default::default(); rows.len()];
                for algo in [Algo::Md5, Algo::Sha1, Algo::Sha256, Algo::Crc32, Algo::Crc64] {
                    if !o.columns.contains(&Column::Hash(algo)) {
                        continue;
                    }
                    for start in (0..rows.len()).step_by(MAX_HASH_ROWS as usize) {
                        let count = (rows.len() - start).min(MAX_HASH_ROWS as usize);
                        let request = Request::Hashes {
                            algo: algo.code(),
                            offset: (offset + start as u64).min(u64::from(u32::MAX)) as u32,
                            limit: count as u32,
                        };
                        let answer = ask_until_read(&mut stream, &request)?;
                        match answer {
                            Some(Response::Hashes(list)) => {
                                for (i, h) in list.into_iter().enumerate().take(count) {
                                    hashes[start + i][hash_slot(algo)] = h;
                                }
                            }
                            Some(Response::Error(message)) => return Err(message.into()),
                            _ => return Err("unexpected reply".into()),
                        }
                    }
                }
                // Numbers the service looks up per file, asked for only when a column wants one.
                let mut numbers: Vec<[Option<u64>; 6]> = vec![[None; 6]; rows.len()];
                for (slot, (column, code)) in [
                    (Column::SizeOnDisk, everywhere_core::proto::DISK_SIZE),
                    (Column::FileId, everywhere_core::proto::FILE_ID),
                    (Column::HardLinkCount, everywhere_core::proto::HARD_LINKS),
                    (Column::RunCount, everywhere_core::proto::RUN_COUNT),
                    (Column::DateRun, everywhere_core::proto::DATE_RUN),
                    (Column::ParentFileId, everywhere_core::proto::PARENT_FILE_ID),
                ]
                .into_iter()
                .enumerate()
                {
                    if !o.columns.contains(&column) {
                        continue;
                    }
                    for start in (0..rows.len()).step_by(MAX_HASH_ROWS as usize) {
                        let count = (rows.len() - start).min(MAX_HASH_ROWS as usize);
                        let request = Request::Hashes {
                            algo: code,
                            offset: (offset + start as u64).min(u64::from(u32::MAX)) as u32,
                            limit: count as u32,
                        };
                        match ask_until_read(&mut stream, &request)? {
                            Some(Response::Hashes(list)) => {
                                for (i, n) in list.into_iter().enumerate().take(count) {
                                    numbers[start + i][slot] = n.try_into().ok().map(u64::from_le_bytes);
                                }
                            }
                            Some(Response::Error(message)) => return Err(message.into()),
                            _ => return Err("unexpected reply".into()),
                        }
                    }
                }
                for ((row, hashes), numbers) in rows.iter().zip(&hashes).zip(&numbers) {
                    let hash = |a: Algo| Some(hashes[hash_slot(a)].as_slice()).filter(|h| !h.is_empty());
                    if o.matching_lines {
                        if row.flags & FLAG_DIR == 0 {
                            #[cfg(unix)]
                            let path = {
                                use std::os::unix::ffi::OsStrExt;
                                std::path::Path::new(std::ffi::OsStr::from_bytes(&row.path))
                            };
                            #[cfg(windows)]
                            let path = std::path::Path::new(std::str::from_utf8(&row.path)?);
                            if let Err(error) = contentlines::write_matches(&mut printer, path) {
                                eprintln!("es: {}: {error}", path.display());
                            }
                        }
                        continue;
                    }
                    printer.row(&Entry {
                        hashes: [
                            hash(Algo::Md5),
                            hash(Algo::Sha1),
                            hash(Algo::Sha256),
                            hash(Algo::Crc32),
                            hash(Algo::Crc64),
                        ],
                        numbers: *numbers,
                        path: &row.path,
                        size: row.size,
                        mtime: row.mtime,
                        created: row.created,
                        accessed: row.accessed,
                        changed: row.changed,
                        recent: row.recent,
                        attrs: row.attrs,
                        props: row.props.as_ref(),
                        dir: row.flags & FLAG_DIR != 0,
                    })?;
                }
                offset += rows.len() as u64;
                shown += rows.len() as u64;
                if rows.is_empty() || offset >= total || o.limit.is_some_and(|l| shown >= l) {
                    break;
                }
            }
            Response::Error(message) => return Err(message.into()),
            Response::Status { .. }
            | Response::Done
            | Response::Hashes(_)
            | Response::Journal(_)
            | Response::Runs { .. }
            | Response::Update { .. }
            | Response::Progress { .. } => {
                return Err("unexpected reply".into());
            }
        }
    }
    printer.finish()?;
    std::io::Write::flush(&mut printer.out)?;
    Ok(())
}

/// Where `-save-settings` keeps the switches: `%APPDATA%\Everywhere\es-settings.txt` on Windows,
/// `$XDG_CONFIG_HOME/everywhere/es-settings.txt` (or `~/.config/...`) elsewhere.
fn settings_file() -> Option<std::path::PathBuf> {
    use std::path::PathBuf;
    #[cfg(windows)]
    return std::env::var_os("APPDATA").map(|d| PathBuf::from(d).join("Everywhere").join("es-settings.txt"));
    #[cfg(not(windows))]
    return std::env::var_os("XDG_CONFIG_HOME")
        .map(PathBuf::from)
        .or_else(|| std::env::var_os("HOME").map(|h| PathBuf::from(h).join(".config")))
        .map(|base| base.join("everywhere").join("es-settings.txt"));
}

/// The arguments to read: the switches `-save-settings` kept, then the command line's own. `None` when the
/// command line only saved its switches (`-save-settings`) or deleted the saved ones (`-clear-settings`).
fn settings_args(given: Vec<String>) -> Result<Option<Vec<String>>, Box<dyn std::error::Error>> {
    let is = |arg: &str, name: &str| arg.trim_start_matches(['-', '/']) == name;
    let file = settings_file();
    if given.iter().any(|a| is(a, "clear-settings")) {
        if let Some(file) = &file {
            match std::fs::remove_file(file) {
                Err(e) if e.kind() != std::io::ErrorKind::NotFound => return Err(e.into()),
                _ => {}
            }
        }
        return Ok(None);
    }
    if given.iter().any(|a| is(a, "save-settings")) {
        let file = file.ok_or("there is no folder for settings")?;
        if let Some(folder) = file.parent() {
            std::fs::create_dir_all(folder)?;
        }
        let kept: Vec<&str> = given.iter().map(String::as_str).filter(|a| !is(a, "save-settings")).collect();
        std::fs::write(&file, kept.iter().map(|a| format!("{a}\n")).collect::<String>())?;
        return Ok(None);
    }
    let mut args: Vec<String> = file
        .and_then(|f| std::fs::read_to_string(f).ok())
        .map(|text| text.lines().filter(|l| !l.is_empty()).map(str::to_owned).collect())
        .unwrap_or_default();
    args.extend(given);
    Ok(Some(args))
}

/// Seconds since 1970 of a local date `YYYY-MM-DD`, with an optional time `THH:MM[:SS]` (or after a space).
fn local_date(text: &str, offset: impl Fn(i64) -> i64) -> Option<i64> {
    let (date, time) = text.split_once(['T', ' ']).unwrap_or((text, "00:00:00"));
    let mut d = date.split('-').map(|p| p.parse::<i64>().ok());
    let (year, month, day) = (d.next()??, d.next()??, d.next()??);
    let mut t = time.split(':').map(|p| p.parse::<i64>().ok());
    let (hour, minute, second) =
        (t.next()??, t.next().flatten().unwrap_or(0), t.next().flatten().unwrap_or(0));
    if !(1..=12).contains(&month) || !(1..=31).contains(&day) || hour > 23 || minute > 59 || second > 60 {
        return None;
    }
    // Days since 1970-01-01 from the civil date.
    let y = if month <= 2 { year - 1 } else { year };
    let era = y.div_euclid(400);
    let yoe = y - era * 400;
    let doy = (153 * (month + if month > 2 { -3 } else { 9 }) + 2) / 5 + day - 1;
    let doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    let days = era * 146_097 + doe - 719_468;
    let local = days * 86_400 + hour * 3600 + minute * 60 + second;
    Some(local - offset(local - offset(local)))
}

/// The Index Journal switches: list the changes the backend saw (oldest first), wait for one, or print the journal's
/// position. A line is `change-id date action path`.
#[cfg(any(unix, windows))]
fn run_journal(
    stream: &mut (impl std::io::Read + std::io::Write),
    o: &Options,
) -> Result<(), Box<dyn std::error::Error>> {
    use everywhere_core::proto::{
        JOURNAL_CREATED, JOURNAL_DELETED, JOURNAL_MODIFIED, JOURNAL_MOVED, JOURNAL_RENAMED, JournalEntry,
        MAX_JOURNAL_ROWS, MAX_RESPONSE, Request, Response, read_frame, write_frame,
    };
    let j = &o.journal;
    let filter = o.text.trim().to_lowercase();
    // A plain name filter also narrows what the service looks at (it matches the whole path, so nothing is lost).
    let narrow = if filter.contains(['*', '?']) { String::new() } else { filter.clone() };
    let mut ask = |before: u64, after: u64, limit: u32, query: &str| -> Result<Vec<JournalEntry>, Exit> {
        let request = Request::Journal { action: 0, query: query.to_owned(), before, after, limit };
        write_frame(&mut *stream, &request.encode())
            .map_err(|e| Exit(7, format!("the request could not be sent: {e}")))?;
        let reply = read_frame(&mut *stream, MAX_RESPONSE)
            .map_err(|e| Exit(7, format!("the reply could not be read: {e}")))?
            .and_then(|frame| Response::decode(&frame));
        match reply {
            Some(Response::Journal(list)) => Ok(list),
            Some(Response::Error(message)) => Err(Exit(7, message)),
            _ => Err(Exit(7, "the service sent no journal".into())),
        }
    };
    let newest = ask(0, 0, 1, "")?.first().map_or(0, |e| e.id);
    if j.get_id {
        println!("{JOURNAL_ID}");
        return Ok(());
    }
    if j.get_pos {
        println!("{JOURNAL_ID} {}", newest + 1);
        return Ok(());
    }
    let since_1970 = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap_or_default();
    let now = since_1970.as_secs() as i64;
    let offset = i64::from(everywhere_sys::local_utc_offset(now));
    let filetime = |unix: i64| (unix + 11_644_473_600) * 10_000_000;
    let moment = |t: &JournalTime| -> Result<i64, Exit> {
        Ok(match t {
            // To the tick: a change made earlier in this second is before now.
            JournalTime::Now => filetime(now) + i64::from(since_1970.subsec_nanos() / 100),
            JournalTime::Day(d) => {
                let local = ((now + offset).div_euclid(86_400) + d) * 86_400;
                filetime(local - local_offset(local - offset))
            }
            JournalTime::Date(text) => filetime(
                local_date(text, local_offset).ok_or_else(|| Exit(4, format!("`{text}` is not a date")))?,
            ),
        })
    };
    let from_time = j.from_time.as_ref().map(moment).transpose()?;
    let to_time = j.to_time.as_ref().map(moment).transpose()?;
    let matches = |e: &JournalEntry| {
        let name =
            String::from_utf8_lossy(e.path.rsplit(|&b| b == b'/').next().unwrap_or(&e.path)).to_lowercase();
        let named = filter.is_empty()
            || if filter.contains(['*', '?']) {
                wildcard_match(&filter, &name)
            } else {
                name.contains(&filter)
            };
        j.from_id.is_none_or(|id| e.id >= id)
            && j.to_id.is_none_or(|id| e.id < id)
            && from_time.is_none_or(|t| e.time >= t)
            && to_time.is_none_or(|t| e.time < t)
            && (j.actions.is_empty() || j.actions.contains(&e.action))
            // A rename or move adds its new name and removes its old one.
            && (!j.added_only || [JOURNAL_CREATED, JOURNAL_RENAMED, JOURNAL_MOVED].contains(&e.action))
            && (!j.removed_only || [JOURNAL_DELETED, JOURNAL_RENAMED, JOURNAL_MOVED].contains(&e.action))
            && named
    };
    if j.watch {
        // From the next change on, unless a start was given; the position of the first that matches.
        let start = j.from_id.unwrap_or(newest + 1);
        // Up to here it was looked through: the service is asked only for what came since.
        let mut seen = start.saturating_sub(1);
        let began = std::time::Instant::now();
        loop {
            let asked = std::time::Instant::now();
            if let Some(newest) = ask(0, seen, 1, "")?.first().map(|e| e.id) {
                // The first that matches is on the last page.
                let (mut found, mut before) = (None, newest + 1);
                loop {
                    let page = ask(before, seen, MAX_JOURNAL_ROWS, &narrow)?;
                    found = page.iter().rev().find(|e| matches(e)).map(|e| e.id).or(found);
                    match page.last() {
                        Some(oldest) if page.len() == MAX_JOURNAL_ROWS as usize => before = oldest.id,
                        _ => break,
                    }
                }
                if let Some(id) = found {
                    println!("{JOURNAL_ID} {id}");
                    return Ok(());
                }
                seen = newest;
            }
            if o.timeout_ms > 0 && began.elapsed().as_millis() >= u128::from(o.timeout_ms) {
                return Err(Exit(9, "no change".into()).into());
            }
            // Changes this account may not see are looked through again each time; that must not keep the service busy.
            std::thread::sleep(asked.elapsed().saturating_mul(10).max(std::time::Duration::from_millis(200)));
        }
    }
    // Newest first, a page at a time, back to where the bounds begin.
    let (mut all, mut before) = (Vec::new(), 0u64);
    loop {
        let page = ask(before, 0, MAX_JOURNAL_ROWS, &narrow)?;
        let Some(oldest) = page.last().map(|e| (e.id, e.time)) else { break };
        all.extend(page);
        if oldest.0 <= 1
            || j.from_id.is_some_and(|id| oldest.0 <= id)
            || from_time.is_some_and(|t| oldest.1 < t)
        {
            break;
        }
        before = oldest.0;
    }
    all.retain(|e| matches(e));
    let date_format = if o.date_format == 0 { 1 } else { o.date_format };
    let mut out = std::io::BufWriter::new(std::io::stdout().lock());
    let terminal = std::io::IsTerminal::is_terminal(out.get_ref());
    for e in all.iter().rev() {
        let action = match e.action {
            JOURNAL_CREATED => "Create",
            JOURNAL_DELETED => "Delete",
            JOURNAL_MODIFIED => "Modify",
            JOURNAL_RENAMED => "Rename",
            JOURNAL_MOVED => "Move",
            _ => "Change",
        };
        let path = if terminal { printable(&e.path, &[]) } else { e.path.clone() };
        let path = String::from_utf8_lossy(&path);
        #[cfg(windows)]
        let path = path.replace('/', "\\");
        std::io::Write::write_all(
            &mut out,
            format!("{} {} {action} {path}\n", e.id, format_time(e.time, local_offset, date_format))
                .as_bytes(),
        )?;
    }
    std::io::Write::flush(&mut out)?;
    Ok(())
}

/// The separator paths are printed with: a backslash on Windows, as Everything's es prints them.
const SEPARATOR: u8 = if cfg!(windows) { b'\\' } else { b'/' };

/// What `-highlight` marks: what the search finds with the switches it was given; nothing for a search with a mistake in it.
fn marks_of(o: &Options) -> everywhere_core::query::Marks {
    use everywhere_core::proto::{
        MATCH_CASE, MATCH_PATH, OPT_DIACRITICS, OPT_PREFIX, OPT_SUFFIX, REGEX, WHOLE_WORD,
    };
    let opts = everywhere_core::QueryOptions {
        match_case: o.flags & MATCH_CASE != 0,
        match_path: o.flags & MATCH_PATH != 0,
        whole_word: o.flags & WHOLE_WORD != 0,
        regex: o.flags & REGEX != 0,
        diacritics: o.match_options & OPT_DIACRITICS != 0,
        prefix: o.match_options & OPT_PREFIX != 0,
        suffix: o.match_options & OPT_SUFFIX != 0,
        ..Default::default()
    };
    everywhere_core::query::Marks::new(&o.text, &opts).unwrap_or_default()
}

/// A path from the backend (forward slashes on Windows too) as it is printed.
fn shown_path(path: &[u8]) -> Vec<u8> {
    path.iter().map(|&b| if b == b'/' { SEPARATOR } else { b }).collect()
}

/// A file's path as the backend writes paths: absolute, with forward slashes on Windows too.
#[cfg(any(unix, windows))]
fn wire_path(file: &str) -> Result<Vec<u8>, Box<dyn std::error::Error>> {
    let full = std::path::absolute(file)?;
    #[cfg(unix)]
    return Ok(std::os::unix::ffi::OsStrExt::as_bytes(full.as_os_str()).to_vec());
    #[cfg(windows)]
    return Ok(full.to_string_lossy().replace('\\', "/").into_bytes());
}

/// Whether a window listens under `name` (the name the window's single-instance server takes: a pipe on Windows, a
/// socket in the account's own runtime folder elsewhere). Connecting sends nothing, so the window takes it for no request.
fn window_listening(name: &str) -> bool {
    #[cfg(windows)]
    {
        match std::fs::OpenOptions::new().read(true).write(true).open(format!(r"\\.\pipe\{name}")) {
            Ok(_) => true,
            // ERROR_PIPE_BUSY: there, answering someone else.
            Err(e) => e.raw_os_error() == Some(231),
        }
    }
    #[cfg(unix)]
    {
        let own = std::env::var_os("XDG_RUNTIME_DIR").map_or_else(
            || {
                let user =
                    std::fs::metadata("/proc/self").map_or(0, |m| std::os::unix::fs::MetadataExt::uid(&m));
                std::path::PathBuf::from(format!("/run/user/{user}"))
            },
            std::path::PathBuf::from,
        );
        std::os::unix::net::UnixStream::connect(own.join(name)).is_ok()
    }
}

/// `-exit`: the window `-instance` names (the user's default one without it) is asked to exit, through the window
/// program's own hand-over (`everywhere -no-first-instance -exit -wait`), which returns once the window is gone. None
/// running is voidtools' exit code 8, the IPC window not found.
fn exit_window(o: &Options) -> Result<(), Box<dyn std::error::Error>> {
    let name = match &o.instance {
        Some(name) => name.clone(),
        #[cfg(windows)]
        None => format!("everywhere-gui-{}", std::env::var("USERNAME").unwrap_or_default()),
        #[cfg(unix)]
        // The window names it by the user's id; /proc/self belongs to that user.
        None => format!(
            "everywhere-gui-{}",
            std::os::unix::fs::MetadataExt::uid(&std::fs::metadata("/proc/self")?)
        ),
    };
    if name.is_empty() || !name.chars().all(|c| c.is_alphanumeric() || "-_.".contains(c)) {
        return Err(Exit(4, format!("`{name}` is not an instance name")).into());
    }
    if !window_listening(&name) {
        return Err(Exit(8, format!("no Everywhere window is running as {name}")).into());
    }
    let program =
        std::env::current_exe()?.with_file_name(if cfg!(windows) { "everywhere.exe" } else { "everywhere" });
    let mut command = std::process::Command::new(&program);
    command.args(["-no-first-instance", "-exit", "-wait"]);
    if o.instance.is_some() {
        command.args(["-instance", &name]);
    }
    let status = command.status().map_err(|e| Exit(8, format!("cannot start {}: {e}", program.display())))?;
    if !status.success() {
        return Err(Exit(7, format!("{} -exit failed: {status}", program.display())).into());
    }
    Ok(())
}

/// `-save-db`, `-reindex` and the run-count switches: one request, or a search for the file and one request.
#[cfg(any(unix, windows))]
fn run_action(
    stream: &mut (impl std::io::Read + std::io::Write),
    action: &Action,
) -> Result<(), Box<dyn std::error::Error>> {
    use everywhere_core::SortKey;
    use everywhere_core::proto::{
        FRESH, MAX_RESPONSE, RUN_COUNT, Request, Response, read_frame, write_frame,
    };
    let mut ask = |request: Request| -> Result<Response, Exit> {
        write_frame(&mut *stream, &request.encode())
            .map_err(|e| Exit(7, format!("the request could not be sent: {e}")))?;
        read_frame(&mut *stream, MAX_RESPONSE)
            .map_err(|e| Exit(7, format!("the reply could not be read: {e}")))?
            .and_then(|frame| Response::decode(&frame))
            .ok_or_else(|| Exit(7, "the service sent no reply this client understands".into()))
    };
    let done = |reply: Response| match reply {
        Response::Done => Ok(()),
        Response::Error(message) => Err(Exit(7, message)),
        _ => Err(Exit(7, "unexpected reply".into())),
    };
    match action {
        // Answered before connecting.
        Action::EverythingVersion => println!("{EVERYTHING_VERSION}"),
        Action::Exit => {}
        Action::SaveDb => done(ask(Request::FlushState)?)?,
        Action::Reindex => done(ask(Request::Rescan)?)?,
        Action::SetRunCount(file, count) => {
            done(ask(Request::SetRunCount { path: wire_path(file)?, count: *count })?)?
        }
        Action::GetRunCount(file) | Action::IncRunCount(file) => {
            let increment = matches!(action, Action::IncRunCount(_));
            let wire = wire_path(file)?;
            let full = std::path::absolute(file)?;
            let quoted = |text: String| text.replace('"', "&quot:");
            let name = quoted(full.file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_default());
            let folder = quoted(full.parent().map(|p| p.display().to_string()).unwrap_or_default());
            let query = format!("wfn:\"{name}\" parent:\"{folder}\"");
            let request = Request::Search {
                query,
                flags: FRESH,
                sort: SortKey::Name.code(),
                utc_offset: 0,
                offset: 0,
                limit: 100,
                match_options: 0,
            };
            let rows = match ask(request)? {
                Response::Results { rows, .. } => rows,
                Response::Error(message) => return Err(Exit(7, message).into()),
                _ => return Err(Exit(7, "unexpected reply".into()).into()),
            };
            let same =
                |a: &[u8]| if cfg!(windows) { a.eq_ignore_ascii_case(&wire) } else { a == wire.as_slice() };
            let Some(at) = rows.iter().position(|row| same(&row.path)) else {
                // Not in the index: nothing to read; one opening is still noted, by its path.
                if increment {
                    done(ask(Request::SetRunCount { path: wire, count: 1 })?)?;
                } else {
                    println!("0");
                }
                return Ok(());
            };
            let at = at as u32;
            if increment {
                done(ask(Request::Ran { ranges: vec![(at, at)] })?)?;
            } else {
                let count = match ask(Request::Hashes { algo: RUN_COUNT, offset: at, limit: 1 })? {
                    Response::Hashes(list) => list
                        .first()
                        .and_then(|n| <[u8; 8]>::try_from(n.as_slice()).ok())
                        .map_or(0, u64::from_le_bytes),
                    Response::Error(message) => return Err(Exit(7, message).into()),
                    _ => return Err(Exit(7, "unexpected reply".into()).into()),
                };
                println!("{count}");
            }
        }
    }
    Ok(())
}

#[cfg(not(any(unix, windows)))]
fn run() -> Result<(), Box<dyn std::error::Error>> {
    let Some(o) = parse(arguments().skip(1))? else {
        println!("{}", everywhere_core::VERSION);
        return Ok(());
    };
    if o.help {
        print!("{HELP}");
        return Ok(());
    }
    if let Some(path) = &o.content_lines {
        return contentlines::print_file(&o, path);
    }
    if let (Some(file), Some(folder)) = (&o.create_file_list, &o.create_file_list_path) {
        return create_file_list(&o, file, folder);
    }
    Err("the Everywhere service is not available on this platform yet".into())
}

/// What the program was started with. A search is text, so an argument that is not UTF-8 ends the program with a word
/// about it (`std::env::args` would panic).
fn arguments() -> impl Iterator<Item = String> {
    std::env::args_os().map(|argument| {
        argument.into_string().unwrap_or_else(|odd| {
            eprintln!("es: not UTF-8: {}; a ? finds any one character", odd.to_string_lossy());
            std::process::exit(1)
        })
    })
}

fn main() -> ExitCode {
    #[cfg(unix)]
    match maintenance::run(&arguments().skip(1).collect::<Vec<_>>()) {
        Ok(true) => return ExitCode::SUCCESS,
        Ok(false) => {}
        Err(error) => {
            eprintln!("es: {error}");
            return ExitCode::FAILURE;
        }
    }
    #[cfg(target_os = "linux")]
    match indexsettings::run(&arguments().skip(1).collect::<Vec<_>>()) {
        Ok(true) => return ExitCode::SUCCESS,
        Ok(false) => {}
        Err(error) => {
            eprintln!("es: {error}");
            return ExitCode::FAILURE;
        }
    }
    let outcome = run();
    // (Nothing found is an answer too: the list is empty.)
    let whole = outcome.as_ref().map_or_else(|e| matches!(e.downcast_ref(), Some(Exit(9, _))), |()| true);
    match export::finish(whole).map_err(Into::into).and(outcome) {
        Ok(()) => ExitCode::SUCCESS,
        // A closed pipe (`es ... | head`) is a normal way to stop.
        Err(e)
            if e.downcast_ref::<std::io::Error>()
                .is_some_and(|e| e.kind() == std::io::ErrorKind::BrokenPipe) =>
        {
            ExitCode::SUCCESS
        }
        // voidtools' es exit codes; no results with -no-result-error says nothing.
        Err(e) => match e.downcast_ref::<Exit>() {
            Some(Exit(9, _)) => ExitCode::from(9),
            Some(Exit(code, message)) => {
                eprintln!("es: {message}");
                ExitCode::from(*code)
            }
            None => {
                eprintln!("es: {e}");
                ExitCode::from(1)
            }
        },
    }
}

#[cfg(test)]
mod tests {
    #[test]
    fn additional_media_columns_and_sort_names() {
        let switches = [
            "album-artist",
            "comment",
            "camera-maker",
            "camera-model",
            "audio-format",
            "audio-sample-rate",
            "audio-channels",
            "audio-bits-per-sample",
            "bit-depth",
            "date-taken",
            "iso-speed",
            "f-stop",
            "focal-length",
            "exposure-time",
            "lens-model",
            "latitude",
            "longitude",
            "altitude",
            "video-format",
            "frame-rate",
            "frame-count",
            "video-track-count",
            "audio-track-count",
            "authors",
            "last-author",
            "company",
            "page-count",
            "slide-count",
            "word-count",
            "line-count",
            "orientation",
            "subject",
            "keywords",
            "category",
            "video-bitrate",
        ];
        for (offset, switch) in switches.iter().enumerate() {
            let options =
                parse([format!("-{switch}"), "-sort".into(), switch.to_string(), "song".into()].into_iter())
                    .unwrap()
                    .unwrap();
            // The filename column comes after the one asked for.
            assert_eq!(options.columns.len(), 2);
            assert!(options.columns[0].needs_props());
            assert_eq!(options.sort, 26 + offset as u8);
            assert_eq!(options.text, "song");
        }
    }

    #[test]
    fn the_tag_columns_have_sort_names() {
        for (offset, switch) in
            ["composer", "conductor", "copyright", "description", "encoded-by", "publisher"]
                .iter()
                .enumerate()
        {
            let options =
                parse([format!("-{switch}"), "-sort".into(), switch.to_string(), "song".into()].into_iter())
                    .unwrap()
                    .unwrap();
            assert_eq!(options.columns.len(), 2);
            assert_eq!(options.sort, 62 + offset as u8, "{switch}");
            assert_eq!(options.text, "song");
        }
    }

    use super::*;

    fn opts(args: &[&str]) -> Result<Option<Options>, String> {
        parse(args.iter().map(|s| (*s).to_owned()))
    }

    /// The tags read from file contents can be printed as columns, and the JSON keys are snake case.
    #[test]
    fn more_media_tag_columns() {
        let props = everywhere_core::props::Props {
            composer: Some("The Composer".into()),
            conductor: Some("The Conductor".into()),
            copyright: Some("CR".into()),
            description: Some("A description".into()),
            encoded_by: Some("The Encoder".into()),
            publisher: Some("The Publisher".into()),
            ..Default::default()
        };
        let entry = Entry {
            path: b"/a.mp3",
            size: 1,
            mtime: 0,
            created: 0,
            accessed: 0,
            changed: 0,
            recent: 0,
            attrs: 0,
            props: Some(&props),
            dir: false,
            hashes: [None; 5],
            numbers: [None; 6],
        };
        let render = |format: &[&str]| {
            let mut args = format.to_vec();
            args.extend([
                "-composer",
                "-conductor",
                "-copyright",
                "-description",
                "-encoded-by",
                "-publisher",
            ]);
            let o = opts(&args).unwrap().unwrap();
            let mut printer = Printer {
                out: Vec::new(),
                opts: &o,
                offset: |_| 0,
                first: true,
                rows: 0,
                total_size: 0,
                marks: Default::default(),
                current: Default::default(),
                console: true,
                lines: 0,
            };
            printer.start().unwrap();
            printer.row(&entry).unwrap();
            printer.finish().unwrap();
            String::from_utf8(printer.out).unwrap()
        };
        let path = String::from_utf8(shown_path(b"/a.mp3")).unwrap();
        assert_eq!(
            render(&[]),
            format!(
                "{:<32} {:<32} {:<32} {:<32} {:<32} {:<32} {path}{NL}",
                "The Composer", "The Conductor", "CR", "A description", "The Encoder", "The Publisher"
            )
        );
        assert_eq!(
            render(&["-json"]),
            format!(
                "[{{\"filename\":{},\"composer\":\"The Composer\",\"conductor\":\"The Conductor\",\"copyright\":\"CR\",\"description\":\"A description\",\"encoded_by\":\"The Encoder\",\"publisher\":\"The Publisher\"}}]{NL}",
                json_string(path.as_bytes())
            )
        );
    }

    #[test]
    fn switches_and_text() {
        let o = opts(&["-n", "5", "-sort", "size-descending", "-i", "foo", "bar"]).unwrap().unwrap();
        assert_eq!((o.limit, o.sort, o.descending, o.text.as_str()), (Some(5), 2, true, "foo bar"));
        assert!(
            o.flags & everywhere_core::proto::MATCH_CASE != 0
                && o.flags & everywhere_core::proto::DESCENDING != 0
        );
        assert_eq!(o.columns, [Column::FullPath]);
        // A slash switch before the text; a path is text, even one named like a switch.
        let o = opts(&["/n", "3", "/home/user"]).unwrap().unwrap();
        assert_eq!((o.limit, o.text.as_str()), (Some(3), "/home/user"));
        let o = opts(&["/home/user", "/n"]).unwrap().unwrap();
        assert_eq!((o.limit, o.text.as_str()), (None, "/home/user /n"));
        let o = opts(&["/size"]).unwrap().unwrap();
        assert_eq!(o.columns, [Column::Size, Column::FullPath]);
        assert_eq!(opts(&["/etc"]).unwrap().unwrap().text, "/etc");
        let o = opts(&["-s", "-size", "-dm", "-csv", "x"]).unwrap().unwrap();
        assert_eq!(
            (o.sort, o.columns.clone(), o.format),
            (1, vec![Column::FullPath, Column::Size, Column::Modified], Format::Csv)
        );
        // The expression is one `regex:` term, so the folder filter keeps its search syntax.
        let o = opts(&["-r", "^a b$", "-path", "/home/my \"dir\""]).unwrap().unwrap();
        assert_eq!(o.text, "regex:\"^a b$\" noregex:infolder:\"/home/my &quot:dir&quot:\"");
        assert!(o.flags & everywhere_core::proto::REGEX == 0);
        assert!(opts(&["-version"]).unwrap().is_none());
    }

    /// The switches of voidtools' es added for the command line interface rows: folders, attributes, DIR's order,
    /// exports, the requests that are not searches, and the exit-code switches.
    #[test]
    fn dir_attributes_order_exports_and_requests() {
        use everywhere_core::SortKey;
        // -parent is what is directly in the folder, -parent-path what is in the folder the path is in.
        let o = opts(&["-parent", "/a/b", "x"]).unwrap().unwrap();
        assert_eq!(o.text, "x noregex:parent:\"/a/b\"");
        let o = opts(&["-parent-path", "/a/b/c.txt"]).unwrap().unwrap();
        assert_eq!(o.text, "noregex:infolder:\"/a/b\"");
        // DIR's attribute letters, each with and without a dash; /ad folders, /a-d files.
        assert_eq!(dir_attributes("ad"), Some(vec!["folder:".to_owned()]));
        assert_eq!(dir_attributes("a-d"), Some(vec!["file:".to_owned()]));
        assert_eq!(dir_attributes("aHS"), Some(vec!["attrib:H".to_owned(), "attrib:S".to_owned()]));
        assert_eq!(dir_attributes("a-h"), Some(vec!["!attrib:H".to_owned()]));
        assert_eq!(dir_attributes("aV"), Some(vec!["attrib:0x40".to_owned()]));
        for letter in "RHSAXNTLCOIEUPM".chars() {
            assert_eq!(
                dir_attributes(&format!("a{letter}")),
                Some(vec![format!("attrib:{letter}")]),
                "{letter}"
            );
            assert_eq!(
                dir_attributes(&format!("a-{letter}")),
                Some(vec![format!("!attrib:{letter}")]),
                "{letter}"
            );
        }
        assert_eq!(dir_attributes("a"), None);
        // A column whose name is made of attribute letters is still that column.
        assert_eq!(opts(&["-altitude"]).unwrap().unwrap().columns, [Column::Altitude, Column::FullPath]);
        assert_eq!(
            opts(&["-horizontal-resolution", "-vertical-resolution"]).unwrap().unwrap().columns,
            [Column::HorizontalResolution, Column::VerticalResolution, Column::FullPath]
        );
        assert_eq!(dir_attributes("a--h"), None);
        assert_eq!(dir_attributes("ah-"), None);
        let o = opts(&["/a-h", "/ad", "report"]).unwrap().unwrap();
        assert_eq!(o.text, "report !attrib:H folder:");
        // DIR's order: N S E D, a dash for descending.
        for (switch, key, descending) in [
            ("/on", SortKey::Name, false),
            ("/o-n", SortKey::Name, true),
            ("/os", SortKey::Size, false),
            ("/o-s", SortKey::Size, true),
            ("/oe", SortKey::Extension, false),
            ("/o-e", SortKey::Extension, true),
            ("/od", SortKey::Modified, false),
            ("/o-d", SortKey::Modified, true),
        ] {
            let o = opts(&[switch]).unwrap().unwrap();
            assert_eq!((o.sort, o.descending), (key.code(), descending), "{switch}");
        }
        // The exports: a file and a format, and a byte order mark when asked.
        for (switch, format) in [
            ("-export-csv", Format::Csv),
            ("-export-json", Format::Json),
            ("-export-tsv", Format::Tsv),
            ("-export-txt", Format::Txt),
            ("-export-m3u", Format::M3u),
            ("-export-m3u8", Format::M3u8),
        ] {
            let o = opts(&[switch, "out.file"]).unwrap().unwrap();
            assert_eq!((o.export_efu.as_deref(), o.format), (Some("out.file"), format), "{switch}");
        }
        assert!(opts(&["-utf8-bom"]).unwrap().unwrap().utf8_bom);
        // -add-columns reads each name as its column switch.
        let o = opts(&["-add-columns", "size;date-modified,name"]).unwrap().unwrap();
        assert_eq!(o.columns, [Column::Size, Column::Modified, Column::Name]);
        // Requests that are not searches.
        assert_eq!(opts(&["-save-db"]).unwrap().unwrap().action, Some(Action::SaveDb));
        assert_eq!(opts(&["-reindex"]).unwrap().unwrap().action, Some(Action::Reindex));
        assert_eq!(
            opts(&["-set-run-count", "f.txt", "5"]).unwrap().unwrap().action,
            Some(Action::SetRunCount("f.txt".into(), 5))
        );
        assert_eq!(
            opts(&["-inc-run-count", "f.txt"]).unwrap().unwrap().action,
            Some(Action::IncRunCount("f.txt".into()))
        );
        assert_eq!(
            opts(&["-get-run-count", "f.txt"]).unwrap().unwrap().action,
            Some(Action::GetRunCount("f.txt".into()))
        );
        // -search* takes the rest of the line as the search; the IPC versions are accepted.
        assert_eq!(opts(&["-search*", "-n", "5", "x"]).unwrap().unwrap().text, "-n 5 x");
        for ipc in ["-ipc1", "-ipc2", "-ipc3"] {
            assert!(opts(&[ipc, "x"]).unwrap().is_some(), "{ipc}");
        }
        let o = opts(&["-no-result-error", "-timeout", "1500"]).unwrap().unwrap();
        assert!(o.no_result_error && o.timeout_ms == 1500);
        assert!(opts(&["-whole-words"]).unwrap().unwrap().flags & everywhere_core::proto::WHOLE_WORD != 0);
    }

    /// Column colors and widths, the file list column, the journal switches, settings and the rest of voidtools' es.
    /// `-sort` takes every column of the window by its title, and sorts by it as the window does.
    #[test]
    fn every_column_of_the_window_sorts() {
        let model = include_str!("../../../gui/src/resultmodel.cpp");
        let protocol = include_str!("../../../gui/src/protocol.h");
        let list = |start: &str| {
            let from = model.find(start).expect(start) + start.len();
            &model[from..from + model[from..].find("};").unwrap()]
        };
        let titles: Vec<&str> =
            list("titles[ColumnCount] = {").split('"').skip(1).step_by(2).filter(|t| !t.is_empty()).collect();
        let keys: Vec<&str> = list("keys[ColumnCount] = {").split(',').map(str::trim).collect();
        assert_eq!(titles.len(), keys.len());
        assert!(titles.len() > 100, "{}", titles.len());
        for (title, key) in
            titles.into_iter().zip(keys).chain([("Rating", "ev::SortRating"), ("Tags", "ev::SortKeywords")])
        {
            let name = title.to_ascii_lowercase().replace(' ', "-");
            let sort = everywhere_core::SortKey::from_name(&name);
            if ["md5", "sha-1", "sha-256", "crc-32"].contains(&name.as_str()) {
                assert_eq!(sort, None, "{name}");
                continue;
            }
            let key = key.strip_prefix("ev::").unwrap();
            let line =
                protocol.lines().find_map(|line| line.trim().strip_prefix(&format!("{key} = "))).expect(key);
            let code: u8 = line.split(',').next().unwrap().trim().parse().unwrap();
            assert_eq!(sort.map(everywhere_core::SortKey::code), Some(code), "{name}");
        }
    }

    #[test]
    fn column_styles_journal_and_the_rest() {
        use everywhere_core::proto::{JOURNAL_CREATED, JOURNAL_DELETED, JOURNAL_MODIFIED};
        // Every column voidtools names takes a color and a width, with or without the dash (-sizecolor).
        for (name, column) in STYLED_COLUMNS {
            let o =
                opts(&[&format!("-{name}-color"), "0x0d", &format!("-{name}-width"), "30"]).unwrap().unwrap();
            assert_eq!(
                (o.colors.as_slice(), o.widths.as_slice()),
                (&[(*column, 0x0d)][..], &[(*column, 30usize)][..]),
                "{name}"
            );
        }
        assert_eq!(opts(&["-sizecolor", "12"]).unwrap().unwrap().colors, [(Column::Size, 12)]);
        assert!(opts(&["-size-color", "300"]).is_err());
        assert!(opts(&["-size-width", "70000"]).is_err());
        // Console colors: foreground in the low half, background in the high half, in the console's order.
        assert_eq!(console_color(0x0d), "\x1b[38;5;13m");
        assert_eq!(console_color(0x1e), "\x1b[38;5;11;48;5;4m");
        assert_eq!(console_color(0x04), "\x1b[38;5;1m");
        assert!(opts(&["-filelist-filename"]).unwrap().unwrap().columns.contains(&Column::FileListFilename));
        for switch in ["-pause", "-more"] {
            assert!(opts(&[switch]).unwrap().unwrap().pause, "{switch}");
        }
        for switch in ["-argv", "-no-digit-grouping"] {
            assert!(opts(&[switch, "x"]).unwrap().is_some(), "{switch}");
        }
        assert_eq!(
            opts(&["-get-everything-version"]).unwrap().unwrap().action,
            Some(Action::EverythingVersion)
        );
        // The journal: what to list, filters and bounds.
        let o = opts(&[
            "-journal",
            "-action-filter",
            "file-create;folder-delete",
            "-added-filename-only",
            "report",
        ])
        .unwrap()
        .unwrap();
        assert!(o.journal.list && o.journal.added_only && o.text == "report");
        assert_eq!(o.journal.actions, [JOURNAL_CREATED, JOURNAL_DELETED]);
        assert_eq!(
            opts(&["-j", "-action-filter", "file-modify;file-rename"]).unwrap().unwrap().journal.actions,
            [JOURNAL_MODIFIED, everywhere_core::proto::JOURNAL_RENAMED, JOURNAL_CREATED, JOURNAL_DELETED]
        );
        assert!(opts(&["-j", "-action-filter", "file-sing"]).is_err());
        assert!(opts(&["-j", "-removed-filename-only", "-watch"]).unwrap().unwrap().journal.removed_only);
        let j = opts(&["-j", "-from-change-id", "5", "-to-change-id", "9"]).unwrap().unwrap().journal;
        assert_eq!((j.from_id, j.to_id), (Some(5), Some(9)));
        let j = opts(&["-j", "-from-journal-pos", "1", "5", "-to-journal-pos", "1", "9"])
            .unwrap()
            .unwrap()
            .journal;
        assert_eq!((j.from_id, j.to_id), (Some(5), Some(9)));
        assert_eq!(opts(&["-j", "-after-journal-pos", "1", "5"]).unwrap().unwrap().journal.from_id, Some(6));
        assert_eq!(opts(&["-j", "-from-journal-id", "2"]).unwrap().unwrap().journal.from_id, Some(u64::MAX));
        assert_eq!(opts(&["-j", "-from-journal-id", "1"]).unwrap().unwrap().journal.from_id, None);
        assert_eq!(opts(&["-j", "-to-journal-id", "1"]).unwrap().unwrap().journal.to_id, Some(0));
        for (switch, from, to) in [
            ("-from-today", Some(JournalTime::Day(0)), None),
            ("-from-yesterday", Some(JournalTime::Day(-1)), None),
            ("-from-now", Some(JournalTime::Now), None),
            ("-to-today", None, Some(JournalTime::Day(0))),
            ("-to-tomorrow", None, Some(JournalTime::Day(1))),
            ("-to-now", None, Some(JournalTime::Now)),
            ("-changed-today", Some(JournalTime::Day(0)), Some(JournalTime::Day(1))),
            ("-changed-yesterday", Some(JournalTime::Day(-1)), Some(JournalTime::Day(0))),
        ] {
            let j = opts(&["-j", switch]).unwrap().unwrap().journal;
            assert_eq!((j.from_time, j.to_time), (from, to), "{switch}");
        }
        let j = opts(&["-j", "-from-date", "2026-11-13", "-to-date", "2026-11-14T08:30"])
            .unwrap()
            .unwrap()
            .journal;
        assert_eq!(
            (j.from_time, j.to_time),
            (
                Some(JournalTime::Date("2026-11-13".into())),
                Some(JournalTime::Date("2026-11-14T08:30".into()))
            )
        );
        let o = opts(&["-get-journal-id", "-get-journal-pos"]).unwrap().unwrap();
        assert!(o.journal.get_id && o.journal.get_pos);
        // Local dates: midnight UTC, and an hour east of it.
        assert_eq!(local_date("1970-01-02", |_| 0), Some(86_400));
        assert_eq!(local_date("2000-03-01", |_| 0), Some(951_868_800));
        assert_eq!(
            local_date("2000-03-01T12:30:15", |_| 3600),
            Some(951_868_800 + 12 * 3600 + 30 * 60 + 15 - 3600)
        );
        assert_eq!(local_date("2000-03-01 12:30", |_| 0), Some(951_868_800 + 12 * 3600 + 30 * 60));
        assert_eq!(local_date("2026-13-01", |_| 0), None);
        assert_eq!(local_date("nonsense", |_| 0), None);
    }

    /// Widths pad a column (numbers on the right), colors wrap it on the console and not in an export file.
    #[test]
    fn widths_and_colors_in_text_output() {
        let entry = Entry {
            hashes: [None; 5],
            numbers: [None; 6],
            path: b"/d/ab.txt",
            size: 7,
            mtime: 0,
            created: 0,
            accessed: 0,
            changed: 0,
            recent: 0,
            attrs: 0,
            props: None,
            dir: false,
        };
        let render = |args: &[&str], console: bool| {
            let o = opts(args).unwrap().unwrap();
            let mut printer = Printer {
                out: Vec::new(),
                opts: &o,
                offset: |_| 0,
                first: true,
                rows: 0,
                total_size: 0,
                marks: Default::default(),
                current: Default::default(),
                console,
                lines: 0,
            };
            printer.start().unwrap();
            printer.row(&entry).unwrap();
            String::from_utf8(printer.out).unwrap()
        };
        // The last column is never padded, as in voidtools' es.
        assert_eq!(render(&["-size", "-name", "-size-width", "4"], true), format!("   7 ab.txt{NL}"));
        assert_eq!(render(&["-name", "-size", "-name-width", "8"], true), format!("ab.txt   7{NL}"));
        assert_eq!(
            render(&["-name", "-name-color", "0x0d"], true),
            format!("\x1b[38;5;13mab.txt\x1b[0m{NL}")
        );
        assert_eq!(render(&["-name", "-name-color", "0x0d"], false), format!("ab.txt{NL}"));
        assert_eq!(render(&["-header", "-name", "-name-width", "8"], true), format!("Name{NL}ab.txt{NL}"));
        let path = String::from_utf8(shown_path(b"/d/ab.txt")).unwrap();
        assert_eq!(
            render(&["-filelist", "list.efu", "-filelist-filename"], true),
            format!("{:<47} {path}{NL}", "list.efu")
        );
    }

    #[test]
    fn a_name_cannot_give_the_terminal_orders() {
        assert_eq!(printable("a\x1b[31m\u{9b}2J\x7f\n\tä€".as_bytes(), &[]), "a?[31m?2J???ä€".as_bytes());
        assert_eq!(printable(b"\xff\x9b2J", &[]), b"\xff?2J");
        assert_eq!(&*message("es: a\x1bb\n", true), b"es: a?b\n");
        assert_eq!(&*message("es: a\x1bb\n", false), b"es: a\x1bb\n");
    }

    #[test]
    fn help_is_a_switch_and_lists_the_switches() {
        for word in ["-h", "-help", "--help", "-?"] {
            assert!(opts(&[word]).unwrap().unwrap().help, "{word}");
        }
        // A search can be printed with the help; the run then stops before connecting.
        assert!(opts(&["-help", "foo"]).unwrap().unwrap().help);
        for switch in [
            "-socket",
            "-n",
            "-get-result-count",
            "-sort",
            "-csv",
            "-json",
            "-efu",
            "-export-efu",
            "-create-file-list",
            "-m3u",
            "-sha256",
            "-size-format",
            "-path",
            "-parent-path",
            "-regex",
            "--help",
        ] {
            assert!(HELP.contains(switch), "the help leaves out {switch}");
        }
    }

    /// Every switch the code reads is in the help, and every switch of the help is in the manual page and the
    /// completions, which `tools/cli_docs.py` makes from it.
    #[test]
    fn the_help_the_manual_page_and_the_completions_have_every_switch() {
        // Passed on to other programs, not read here.
        const NOT_OURS: [&str; 3] = ["--quiet", "-no-first-instance", "-wait"];
        let is_switch = |s: &str| {
            let name = s.trim_start_matches('-');
            s.starts_with('-')
                && name.starts_with(|c: char| c.is_ascii_lowercase())
                && name.bytes().all(|c| c.is_ascii_lowercase() || c.is_ascii_digit() || c == b'-')
        };
        let has = |text: &str, switch: &str| {
            text.match_indices(switch).any(|(at, _)| {
                let edge = |c: Option<char>| c.is_none_or(|c| !c.is_ascii_alphanumeric() && c != '-');
                edge(text[..at].chars().next_back()) && edge(text[at + switch.len()..].chars().next())
            })
        };
        for source in [include_str!("main.rs"), include_str!("indexsettings.rs")] {
            let code = source.split("#[cfg(test)]").next().unwrap();
            for switch in code.split('"').filter(|s| is_switch(s) && !NOT_OURS.contains(s)) {
                assert!(has(HELP, switch), "the help leaves out {switch}");
            }
        }
        let page = include_str!("../../../packaging/linux/man/es.1").replace("\\-", "-");
        let shells = [
            include_str!("../../../packaging/linux/completions/es.bash"),
            include_str!("../../../packaging/linux/completions/_es"),
        ];
        let fish = include_str!("../../../packaging/linux/completions/es.fish");
        let done = HELP.split("Not done yet").next().unwrap();
        for word in done.split(|c: char| c.is_whitespace() || c == ',').filter(|w| is_switch(w)) {
            assert!(has(&page, word), "run tools/cli_docs.py: the manual page leaves out {word}");
            // Everything's own examples of a value ("a -descending suffix") are no switches.
            if ["-descending", "-ascending"].contains(&word) {
                continue;
            }
            for text in shells {
                assert!(has(text, word), "run tools/cli_docs.py: a completion leaves out {word}");
            }
            let name = format!("'{}'", word.trim_start_matches('-'));
            assert!(fish.contains(&name), "run tools/cli_docs.py: fish's completion leaves out {word}");
        }
        let sorts = shells[0].split("-sort)").nth(1).and_then(|s| s.split('\'').nth(1)).unwrap();
        for sort in sorts.split(' ') {
            assert!(opts(&["-sort", sort]).is_ok(), "-sort is completed with {sort}");
        }
    }

    #[test]
    fn mistakes() {
        assert!(opts(&["-n"]).unwrap_err().contains("number"));
        assert!(opts(&["-n", "x"]).unwrap_err().contains("number"));
        assert!(opts(&["-sort", "colour"]).unwrap_err().contains("colour"));
        assert!(opts(&["-date-format"]).unwrap_err().contains("number"));
        assert!(opts(&["-footer"]).unwrap().unwrap().footer);
        assert!(opts(&["-frobnicate"]).unwrap_err().contains("unknown switch"));
        assert!(opts(&["-path"]).is_err());
    }

    #[test]
    fn file_list_switches_are_parsed() {
        let o = opts(&[
            "-create-file-list",
            "out.efu",
            "/tmp/tree",
            "-create-file-list-include-only-files",
            "*.txt",
            "-create-file-list-exclude-folders",
            "skip*",
            "-create-file-list-no-subfolders",
        ])
        .unwrap()
        .unwrap();
        assert_eq!(o.create_file_list.as_deref(), Some("out.efu"));
        assert_eq!(o.create_file_list_path.as_deref(), Some("/tmp/tree"));
        assert_eq!(o.include_only_files, ["*.txt"]);
        assert_eq!(o.exclude_folders, ["skip*"]);
        assert!(o.no_subfolders);
        let o = opts(&["-export-efu", "results.efu", "foo"]).unwrap().unwrap();
        assert_eq!(o.export_efu.as_deref(), Some("results.efu"));
        assert_eq!(o.format, Format::Efu);
        assert_eq!(o.text, "foo");
        let o = opts(&["-filelist", "list.efu", "foo"]).unwrap().unwrap();
        assert_eq!(o.file_list.as_deref(), Some("list.efu"));
        assert_eq!(o.text, "foo");
        let o = opts(&["-export-efu", "results.csv", "-csv", "foo"]).unwrap().unwrap();
        assert_eq!(o.format, Format::Csv);
        assert!(opts(&["-create-file-list"]).is_err());
        assert!(opts(&["-create-file-list", "out.efu"]).is_err());
    }

    #[test]
    fn a_file_list_is_written_with_its_filters() {
        let root = std::env::temp_dir().join(format!("everywhere-es-list-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        std::fs::create_dir_all(root.join("sub")).unwrap();
        std::fs::write(root.join("a.txt"), b"a").unwrap();
        std::fs::write(root.join("b.jpg"), b"bb").unwrap();
        std::fs::write(root.join("sub").join("c.txt"), b"ccc").unwrap();
        std::fs::write(root.join("sub").join("d.jpg"), b"dddd").unwrap();
        let out = root.with_extension("efu");
        let o = opts(&[
            "-create-file-list",
            out.to_str().unwrap(),
            root.to_str().unwrap(),
            "-create-file-list-include-only-files",
            "*.txt",
            "-create-file-list-no-folders",
        ])
        .unwrap()
        .unwrap();
        create_file_list(&o, out.to_str().unwrap(), root.to_str().unwrap()).unwrap();
        export::finish(true).unwrap();
        let text = std::fs::read_to_string(&out).unwrap();
        let names: Vec<&str> = text.lines().skip(1).map(|line| line.split(',').next().unwrap()).collect();
        assert_eq!(names.len(), 2, "{text}");
        assert!(text.contains("a.txt") && text.contains("c.txt"), "{text}");
        assert!(!text.contains("b.jpg") && !text.contains("d.jpg"), "{text}");
        assert!(text.starts_with("Filename,Size,Date Modified,Date Created,Attributes\n"));
        let shallow = root.with_extension("shallow.efu");
        let o = opts(&[
            "-create-file-list",
            shallow.to_str().unwrap(),
            root.to_str().unwrap(),
            "-create-file-list-no-subfolders",
            "-create-file-list-no-folders",
        ])
        .unwrap()
        .unwrap();
        create_file_list(&o, shallow.to_str().unwrap(), root.to_str().unwrap()).unwrap();
        export::finish(true).unwrap();
        let text = std::fs::read_to_string(&shallow).unwrap();
        assert_eq!(text.lines().count(), 3, "{text}");
        assert!(text.contains("a.txt") && text.contains("b.jpg"), "{text}");
        // Folders only, those whose name matches.
        std::fs::create_dir_all(root.join("other")).unwrap();
        let folders = root.with_extension("folders.efu");
        let o = opts(&[
            "-create-file-list",
            folders.to_str().unwrap(),
            root.to_str().unwrap(),
            "-create-file-list-no-files",
            "-create-file-list-include-only-folders",
            "su*",
        ])
        .unwrap()
        .unwrap();
        create_file_list(&o, folders.to_str().unwrap(), root.to_str().unwrap()).unwrap();
        export::finish(true).unwrap();
        let text = std::fs::read_to_string(&folders).unwrap();
        assert_eq!(text.lines().count(), 2, "{text}");
        assert!(text.contains("sub") && !text.contains("other"), "{text}");
        // Excluded folders and files are left out; what is inside an excluded folder is still listed.
        let excluded = root.with_extension("excluded.efu");
        let o = opts(&[
            "-create-file-list",
            excluded.to_str().unwrap(),
            root.to_str().unwrap(),
            "-create-file-list-exclude-folders",
            "sub",
            "-create-file-list-exclude-files",
            "*.jpg",
        ])
        .unwrap()
        .unwrap();
        create_file_list(&o, excluded.to_str().unwrap(), root.to_str().unwrap()).unwrap();
        export::finish(true).unwrap();
        let text = std::fs::read_to_string(&excluded).unwrap();
        let names: Vec<String> = text
            .lines()
            .skip(1)
            .map(|line| line.split(',').next().unwrap().trim_matches('"').replace('\\', "/"))
            .collect();
        assert_eq!(names.len(), 3, "{text}");
        assert!(
            names.iter().any(|n| n.ends_with("/other")) && names.iter().any(|n| n.ends_with("/sub/c.txt")),
            "{text}"
        );
        assert!(!names.iter().any(|n| n.ends_with("/sub") || n.ends_with(".jpg")), "{text}");
        let _ = std::fs::remove_dir_all(&root);
        let _ = std::fs::remove_file(&out);
        let _ = std::fs::remove_file(&shallow);
        let _ = std::fs::remove_file(&folders);
        let _ = std::fs::remove_file(&excluded);
    }

    #[test]
    fn entry_parts() {
        let file = Entry {
            path: b"/home/user/a.tar.gz",
            size: 1,
            mtime: 0,
            created: 0,
            accessed: 0,
            changed: 0,
            recent: 0,
            attrs: 0,
            props: None,
            dir: false,
            hashes: [None; 5],
            numbers: [None; 6],
        };
        assert_eq!(
            (file.name(), file.parent(), file.extension()),
            (&b"a.tar.gz"[..], &b"/home/user"[..], &b"gz"[..])
        );
        let top = Entry {
            path: b"/etc",
            size: 0,
            mtime: 0,
            created: 0,
            accessed: 0,
            changed: 0,
            recent: 0,
            attrs: 0,
            props: None,
            dir: true,
            hashes: [None; 5],
            numbers: [None; 6],
        };
        assert_eq!((top.name(), top.parent(), top.extension()), (&b"etc"[..], &b"/"[..], &b""[..]));
        let root = Entry {
            path: b"/",
            size: 0,
            mtime: 0,
            created: 0,
            accessed: 0,
            changed: 0,
            recent: 0,
            attrs: 0,
            props: None,
            dir: true,
            hashes: [None; 5],
            numbers: [None; 6],
        };
        assert_eq!((root.name(), root.parent()), (&b"/"[..], &b""[..]));
        let hidden = Entry {
            path: b"/x/.bashrc",
            size: 0,
            mtime: 0,
            created: 0,
            accessed: 0,
            changed: 0,
            recent: 0,
            attrs: 0,
            props: None,
            dir: false,
            hashes: [None; 5],
            numbers: [None; 6],
        };
        assert_eq!(hidden.extension(), b"bashrc");
    }

    #[test]
    fn times() {
        // 2026-11-13 12:00:00 UTC as a FILETIME.
        let ft = (1_794_571_200 + 11_644_473_600) * 10_000_000;
        assert_eq!(format_time(ft, |_| 0, 0), "2026-11-13 12:00");
        assert_eq!(format_time(ft, |_| 3600 * 13, 0), "2026-11-14 01:00");
        assert_eq!(format_time(ft, |_| -3600 * 13, 0), "2026-11-12 23:00");
        assert_eq!(format_time(0, |_| 0, 0), "");
        assert_eq!(format_time((86_400 * 59 + 11_644_473_600) * 10_000_000, |_| 0, 0), "1970-03-01 00:00");
        // ISO-8601 keeps the seconds, the UTC forms drop the offset, FILETIME prints the value,
        // and the full resolution forms add the fraction of the second.
        assert_eq!(format_time(ft, |_| 3600, 1), "2026-11-13T13:00:00");
        assert_eq!(format_time(ft, |_| 0, 3), "2026-11-13T12:00:00Z");
        assert_eq!(format_time(ft, |_| 0, 2), ft.to_string());
        assert_eq!(format_time(ft + 1_234_567, |_| 0, 5), "2026-11-13T12:00:00.1234567");
        assert_eq!(format_time(ft + 1_234_567, |_| 3600, 6), "2026-11-13T12:00:00.1234567Z");
        // 4 is the user's locale where the system has one to ask (Windows); elsewhere the automatic form.
        match everywhere_sys::locale_date_time(ft) {
            Some(text) => {
                assert_eq!(format_time(ft, |_| 0, 4), text);
                assert!(text.contains("2026") || text.contains("26"), "{text}");
            }
            None => assert_eq!(format_time(ft, |_| 0, 4), "2026-11-13 12:00"),
        }
    }

    #[test]
    fn output_switches() {
        let o =
            opts(&["-date-format", "2", "-footer", "-double-quote", "-no-folder-append-path-separator", "x"])
                .unwrap()
                .unwrap();
        assert_eq!(o.date_format, 2);
        assert!(o.footer && o.double_quote && !o.folder_separator);
        let o = opts(&["x"]).unwrap().unwrap();
        assert_eq!(o.date_format, 0);
        // Folders end with the separator in the export formats only; CSV text is quoted unless told not to.
        assert!(!o.footer && !o.double_quote && !o.folder_separator && o.csv_double_quote);
        assert!(opts(&["-csv", "x"]).unwrap().unwrap().folder_separator);
        assert!(!opts(&["-csv", "-no-double-quote", "x"]).unwrap().unwrap().csv_double_quote);
        assert!(opts(&["-date-format", "7", "x"]).unwrap_err().contains("0 to 6"));
        assert!(opts(&["-date-format", "x", "x"]).unwrap_err().contains("0 to 6"));
        let o = opts(&["-highlight", "-highlight-color", "0xC8", "x"]).unwrap().unwrap();
        assert!(o.highlight);
        assert_eq!(o.highlight_color, 200);
        assert!(!opts(&["x"]).unwrap().unwrap().highlight);
        assert!(opts(&["-highlight-color", "256", "x"]).unwrap_err().contains("0 to 255"));
        assert!(opts(&["-highlight-color", "red", "x"]).unwrap_err().contains("0 to 255"));
    }

    #[test]
    fn digit_grouping_search_instance_and_exit_switches() {
        assert_eq!(group_digits("1536", ","), "1,536");
        assert_eq!(group_digits("1234567 KB", "."), "1.234.567 KB");
        assert_eq!(group_digits("999", ","), "999");
        assert_eq!(group_digits("1.50 KB", ","), "1.50 KB");
        assert_eq!(group_digits("", ","), "");
        let read = |args: &[&str]| parse(args.iter().map(|a| a.to_string())).unwrap().unwrap();
        assert!(read(&["x"]).digit_grouping && !read(&["-no-digit-grouping", "x"]).digit_grouping);
        let o = read(&["report", "-search", "final", "-instance", "two", "-exit"]);
        assert_eq!(o.text, "report final");
        assert_eq!(o.instance.as_deref(), Some("two"));
        assert!(o.action == Some(Action::Exit) && read(&["-quit"]).action == Some(Action::Exit));
        assert!(parse(["-search"].map(String::from).into_iter()).is_err());
    }

    #[test]
    fn sizes_follow_size_format() {
        assert_eq!(format_size(1536, 1, false), "1536");
        assert_eq!(format_size(1536, 2, false), "2 KB");
        assert_eq!(format_size(0, 2, false), "0 KB");
        assert_eq!(format_size(1 << 20, 3, false), "1 MB");
        assert_eq!(format_size((1 << 20) + 1, 3, false), "2 MB");
        assert_eq!(format_size(5 << 30, 4, false), "5 GB");
        assert_eq!(format_size(999, 0, false), "999  B");
        assert_eq!(format_size(1000, 0, false), "0.97 KB");
        assert_eq!(format_size(1536, 0, false), "1.50 KB");
        assert_eq!(format_size(15 * 1024 + 512, 0, false), "15.5 KB");
        assert_eq!(format_size(150 * 1024, 0, false), "150 KB");
        assert_eq!(format_size(1000 * 1024, 0, false), "0.97 MB");
        assert_eq!(format_size(3 << 30, 0, false), "3.00 GB");
        let o = parse(["-size-format", "2", "x"].map(String::from).into_iter()).unwrap().unwrap();
        assert_eq!(o.size_format, 2);
        // Any number is taken; those that are not a size format show bytes.
        assert_eq!(
            parse(["-size-format", "9"].map(String::from).into_iter()).unwrap().unwrap().size_format,
            1
        );
        assert!(parse(["-size-format", "x"].map(String::from).into_iter()).is_err());
    }

    /// #66: -content-lines reads 1 MiB and prints 200 lines unless asked for more, as the preview's whole-file view does.
    #[test]
    fn content_lines_bounds_can_be_raised() {
        let path = std::env::temp_dir().join(format!("es-content-bounds-{}.txt", std::process::id()));
        let mut text = String::new();
        for i in 0..300 {
            text.push_str(&format!("needle {i}\n"));
        }
        text.push_str(&"x".repeat(1 << 20));
        text.push_str("\nneedle far\n");
        std::fs::write(&path, &text).unwrap();
        let file = path.to_string_lossy().into_owned();
        let args = |extra: &[&str]| {
            let mut list = vec!["-content-lines".to_owned(), file.clone()];
            list.extend(extra.iter().map(|a| a.to_string()));
            list.push("content:needle".to_owned());
            parse(list.into_iter()).unwrap().unwrap()
        };
        let lines = contentlines::read_matches(&args(&[]), &path).unwrap();
        assert_eq!(lines.len(), 200, "200 lines by default");
        let lines = contentlines::read_matches(&args(&["-content-max-lines", "1000"]), &path).unwrap();
        assert_eq!(lines.len(), 300, "the far one is past the first MiB");
        let lines = contentlines::read_matches(
            &args(&["-content-max-lines", "1000", "-content-max-bytes", "4194304"]),
            &path,
        )
        .unwrap();
        assert_eq!(lines.len(), 301);
        assert_eq!(lines.last().unwrap().number, 302);
        for bad in [["-content-max-lines", "0"], ["-content-max-bytes", "99999999999"]] {
            let mut list = vec!["-content-lines".to_owned(), file.clone()];
            list.extend(bad.iter().map(|a| a.to_string()));
            assert!(parse(list.into_iter()).is_err());
        }
        std::fs::remove_file(&path).unwrap();
    }

    #[test]
    fn output_formats() {
        // Paths and folder names are printed with backslashes on Windows.
        let sep = |s: &str| if cfg!(windows) { s.replace('/', "\\") } else { s.to_string() };
        let render = |args: &[&str], entries: &[Entry<'_>]| {
            let o = opts(args).unwrap().unwrap();
            let marks = if o.highlight { marks_of(&o) } else { Default::default() };
            let mut printer = Printer {
                out: Vec::new(),
                opts: &o,
                offset: |_| 0,
                first: true,
                rows: 0,
                total_size: 0,
                marks,
                current: Default::default(),
                console: true,
                lines: 0,
            };
            printer.start().unwrap();
            for e in entries {
                printer.row(e).unwrap();
            }
            printer.finish().unwrap();
            String::from_utf8(printer.out).unwrap()
        };
        let ft = (1_794_571_200 + 11_644_473_600) * 10_000_000;
        let es = [
            Entry {
                path: b"/home/a \"b\".txt",
                size: 42,
                mtime: ft,
                created: ft,
                accessed: 0,
                changed: 0,
                recent: 0,
                attrs: 0x20,
                props: None,
                dir: false,
                hashes: [None; 5],
                numbers: [None; 6],
            },
            Entry {
                path: b"/home/d",
                size: 0,
                mtime: ft,
                created: 0,
                accessed: 0,
                changed: 0,
                recent: 0,
                attrs: 0x10,
                props: None,
                dir: true,
                hashes: [None; 5],
                numbers: [None; 6],
            },
        ];
        let n = |text: &str| sep(text).replace('\n', NL);
        let json_sep = if cfg!(windows) { "\\\\" } else { "/" };
        assert_eq!(render(&[], &es), n("/home/a \"b\".txt\n/home/d\n"));
        assert_eq!(
            render(&["-name", "-size", "-header"], &es),
            n(&format!("{:<30} Size\n{:<30} 42\n{:<30} 0\n", "Name", "a \"b\".txt", "d"))
        );
        assert_eq!(
            render(&["-csv", "-size", "-dm", "-name"], &es),
            n("Size,Date Modified,Name\n42,2026-11-13 12:00,\"a \"\"b\"\".txt\"\n0,2026-11-13 12:00,\"d\"\n")
        );
        assert_eq!(
            render(&["-tsv", "-no-header", "-name", "-extension"], &es),
            n("\"a \"\"b\"\".txt\"\ttxt\nd\t\n")
        );
        assert_eq!(
            render(&["-efu"], &es),
            n(&format!(
                "Filename,Size,Date Modified,Attributes\n\"/home/a \"\"b\"\".txt\",42,{ft},0\n\"/home/d/\",0,{ft},16\n"
            ))
        );
        assert_eq!(
            render(&["-efu", "-attributes"], &es).lines().nth(1),
            Some(&*n(&format!("\"/home/a \"\"b\"\".txt\",42,{ft},32")))
        );
        assert_eq!(render(&["-m3u"], &es), n("/home/a \"b\".txt\n/home/d/\n"));
        assert_eq!(
            render(&["-json", "-name", "-size"], &es),
            format!("[{{\"name\":\"a \\\"b\\\".txt\",\"size\":42}},{NL}{{\"name\":\"d\",\"size\":0}}]{NL}")
        );
        assert_eq!(
            render(&["-json", "-dm"], &es).lines().next().map(str::to_owned),
            Some(format!(
                "[{{\"filename\":\"{json_sep}home{json_sep}a \\\"b\\\".txt\",\"date_modified\":{ft}}},"
            ))
        );
        assert_eq!(render(&["-json"], &[]), "");
        // The output switches: quoted paths, a footer, and dates in the formats asked for.
        assert_eq!(render(&["-name"], &es), n("a \"b\".txt\nd\n"));
        assert_eq!(render(&["-double-quote"], &es), n("\"/home/a \"b\".txt\"\n\"/home/d\"\n"));
        assert_eq!(render(&["-footer"], &es), n("/home/a \"b\".txt\n/home/d\n\n2 items, total size 42\n"));
        assert_eq!(
            render(&["-date-format", "1", "-dm"], &es),
            n("2026-11-13T12:00:00 /home/a \"b\".txt\n2026-11-13T12:00:00 /home/d\n")
        );
        assert_eq!(
            render(&["-date-format", "2", "-dm"], &es),
            n(&format!("{ft}  /home/a \"b\".txt\n{ft}  /home/d\n"))
        );
        // Highlighting marks the plain search text in the name and path columns only, on the console.
        assert_eq!(render(&["-highlight", "-name", "a"], &es), n("\x1b[1;38;5;11ma\x1b[0m \"b\".txt\nd\n"));
        assert_eq!(
            render(&["-highlight", "-highlight-color", "196", "-name", "b"], &es),
            n("a \"\x1b[1;38;5;196mb\x1b[0m\".txt\nd\n")
        );
        // As the search finds it: by the switches, and in the folder only what was found in the path.
        let on = |text: &str| format!("\x1b[1;38;5;11m{text}\x1b[0m");
        let marked = |args: &[&str]| render(&[&["-highlight"], args].concat(), &es[..1]);
        assert_eq!(marked(&["-case", "-name", "B"]), n("a \"b\".txt\n"));
        assert_eq!(marked(&["-name", "a*.tx?"]), n(&format!("{} \"b\"{}t\n", on("a"), on(".tx"))));
        assert_eq!(marked(&["-name", "-regex", "^a|t$"]), n(&format!("{} \"b\".tx{}\n", on("a"), on("t"))));
        assert!(!marked(&["-path-column", "hom"]).contains('\x1b'));
        assert!(marked(&["-match-path", "-path-column", "hom"]).contains('\x1b'));
        assert_eq!(
            render(&["-json", "-highlight", "-name", "a"], &es),
            format!("[{{\"name\":\"a \\\"b\\\".txt\"}},{NL}{{\"name\":\"d\"}}]{NL}")
        );
        let mut es = es;
        es[0].numbers[5] = Some(123);
        assert_eq!(
            render(&["-json", "-name", "-parent-file-id"], &es),
            format!(
                "[{{\"name\":\"a \\\"b\\\".txt\",\"parent_file_id\":123}},{NL}{{\"name\":\"d\",\"parent_file_id\":null}}]{NL}"
            )
        );
    }
}
