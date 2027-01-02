//! Everywhere engine.
//!
//! So far: the in-memory index, a generic parallel directory walker, an NTFS
//! reader that works from the Master File Table, substring search over file
//! names, and the on-disk index format.

#![forbid(unsafe_code)]

pub mod acl;
pub mod btrfs;
mod children;
mod collation;
mod columns;
pub mod content;
pub mod exclude;
pub mod exfat;
pub mod ext4;
pub mod fat;
pub mod fields;
pub mod filelist;
pub mod filesystem;
mod fold;
mod index;
pub mod listdiff;
#[cfg(target_os = "linux")]
pub mod live;
#[cfg(target_os = "linux")]
pub mod machine;
mod mime;
pub mod mounts;
pub mod ntfs;
pub mod pinyin;
pub mod props;
pub mod proto;
pub mod query;
pub mod savefile;
mod search;
mod sort;
pub mod sortindex;
mod sortterm;
mod source;
mod store;
mod walk;
pub mod xfs;
mod xfslog;
mod zone;

pub use columns::Sizes;
pub use index::{
    ApplyStats, Change, FLAG_DELETED, FLAG_DIR, FLAG_IMPLIED, FLAG_SYMLINK, Index, IndexBuilder,
    LONGEST_PATH, ListRights, NO_PARENT, Perm, PushError, Stamps, Visibility, attr, omit,
};
pub use query::{Beside, ContentTypeOf, QueryError, QueryOptions, Runs};
pub use search::SearchOptions;
pub use sort::{NameOrder, SortKey, set_char_weights};
pub use source::ReadAt;
#[cfg(target_os = "linux")]
pub use source::{DirectFile, stop_reading};
#[cfg(unix)]
pub use walk::change_date;
#[cfg(windows)]
pub use walk::walk_current_thread;
pub use walk::{WalkOptions, WalkStats, walk};
pub use zone::Zone;

/// What `work` gives, or nothing when it panics. For work on what others made (a file, a volume, a request), so that one that
/// a reader fails on does not end the thread that goes on with everybody's. The panic itself is still written to the log.
pub fn contained<T>(work: impl FnOnce() -> T) -> Option<T> {
    std::panic::catch_unwind(std::panic::AssertUnwindSafe(work)).ok()
}

/// A line of a settings file without its comment and the space around it. A `#` starts a comment at the start of the line or
/// after a space: one inside a word belongs to it (`exclude-folder = C:\src\C#`).
pub fn without_comment(line: &str) -> &str {
    let mut before = ' ';
    for (at, c) in line.char_indices() {
        if c == '#' && before.is_whitespace() {
            return line[..at].trim();
        }
        before = c;
    }
    line.trim()
}

/// Version of the engine, as reported by `es -version` and the IPC version calls.
///
/// A release build names its own version in the `EVERYWHERE_VERSION` environment variable (the package workflow
/// does); any other build reports the version of the crate.
pub const VERSION: &str = match option_env!("EVERYWHERE_VERSION") {
    Some(version) if !version.is_empty() => version,
    _ => env!("CARGO_PKG_VERSION"),
};
