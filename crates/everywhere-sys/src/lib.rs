//! The few operating system calls Everywhere needs that have no safe wrapper in
//! the standard library. Every `unsafe` block in the project lives here.

#[cfg(target_os = "linux")]
mod linux;

/// Seconds east of UTC in the local time zone at `unix` (seconds since 1970).
#[cfg(not(any(target_os = "linux", windows)))]
pub fn local_utc_offset(_unix: i64) -> i32 {
    0
}

/// A FILETIME as the user's locale writes a date and time; only Windows has one to ask.
#[cfg(not(windows))]
pub fn locale_date_time(_filetime: i64) -> Option<String> {
    None
}

/// The user's locale's thousands separator; Windows and Linux have one to ask.
#[cfg(not(any(windows, target_os = "linux")))]
pub fn locale_thousands_separator() -> Option<String> {
    None
}

/// The thousands separator of the locale the environment names for numbers (`LC_ALL`, `LC_NUMERIC`, `LANG`), as
/// the C library reads it: a narrow no-break space in French, `,` in US English, none in the C locale.
#[cfg(target_os = "linux")]
pub fn locale_thousands_separator() -> Option<String> {
    // SAFETY: newlocale with an empty name reads the environment into a new locale object owned here (null on
    // failure); nl_langinfo_l returns a NUL-terminated string that stays valid until that object is freed, and it
    // is copied before freelocale. Nothing here touches the process's global locale, so it is safe from any thread.
    unsafe {
        let locale = libc::newlocale(libc::LC_NUMERIC_MASK, c"".as_ptr(), std::ptr::null_mut());
        if locale.is_null() {
            return None;
        }
        let text = libc::nl_langinfo_l(libc::THOUSEP, locale);
        let separator =
            (!text.is_null()).then(|| std::ffi::CStr::from_ptr(text).to_string_lossy().into_owned());
        libc::freelocale(locale);
        separator.filter(|s| !s.is_empty())
    }
}

/// Whether the locale the environment names for dates (`LC_ALL`, `LC_TIME`, `LANG`) writes the day before the month,
/// and the first day of its week, 0 for Monday to 6 for Sunday. `None` when that locale is not installed.
#[cfg(target_os = "linux")]
pub fn locale_dates() -> Option<(bool, u8)> {
    // SAFETY: as in `locale_thousands_separator`: the locale object is owned here, and the text of `D_FMT` is copied
    // before it is freed.
    unsafe {
        let locale = libc::newlocale(libc::LC_TIME_MASK, c"".as_ptr(), std::ptr::null_mut());
        if locale.is_null() {
            return None;
        }
        let text = libc::nl_langinfo_l(libc::D_FMT, locale);
        let format = if text.is_null() {
            String::new()
        } else {
            std::ffi::CStr::from_ptr(text).to_string_lossy().into_owned()
        };
        #[cfg(target_env = "gnu")]
        let week = {
            // Of glibc's own (langinfo.h), which the libc crate does not name. The first is a date in place of a
            // pointer, never read through; the second points to one byte.
            const WEEK_1STDAY: libc::nl_item = 0x2_0066;
            const FIRST_WEEKDAY: libc::nl_item = 0x2_0068;
            let reference = libc::nl_langinfo_l(WEEK_1STDAY, locale) as usize as u32;
            let first = libc::nl_langinfo_l(FIRST_WEEKDAY, locale);
            if first.is_null() { 0 } else { week_start(reference, *first.cast::<u8>()) }
        };
        #[cfg(not(target_env = "gnu"))]
        let week = 0;
        libc::freelocale(locale);
        Some((day_before_month(&format), week))
    }
}

/// Whether a `strftime` date format has the day before the month: `%d/%m/%Y` does, `%m/%d/%y`, `%D` and `%F` do not.
#[cfg(target_os = "linux")]
fn day_before_month(format: &str) -> bool {
    let kinds = format
        .split('%')
        .skip(1)
        .filter_map(|p| p.trim_start_matches(['-', '_', '0', 'E', 'O']).chars().next());
    kinds.into_iter().find(|c| "deDFmbBh".contains(*c)).is_some_and(|c| matches!(c, 'd' | 'e'))
}

/// glibc counts a week's days from the weekday of a reference date, a Sunday (19971130) or a Monday (19971201).
#[cfg(all(target_os = "linux", target_env = "gnu"))]
fn week_start(reference: u32, first: u8) -> u8 {
    let from = if reference == 19_971_201 { 0 } else { 6 };
    (from + first.clamp(1, 7) - 1) % 7
}

#[cfg(all(test, target_os = "linux", target_env = "gnu"))]
mod tests {
    #[test]
    fn a_locale_says_which_comes_first_the_day_or_the_month() {
        for day_first in ["%d/%m/%Y", "%d.%m.%y", "%-d.%-m.%Y", "%e. %B %Y", "%A %d %b %Y"] {
            assert!(super::day_before_month(day_first), "{day_first}");
        }
        for other in ["%m/%d/%Y", "%D", "%F", "%Y-%m-%d", "%Y年%m月%d日", "%b %d %Y", ""] {
            assert!(!super::day_before_month(other), "{other}");
        }
        assert_eq!(
            [(19_971_130, 1), (19_971_130, 2), (19_971_130, 7), (19_971_201, 1)]
                .map(|(r, f)| super::week_start(r, f)),
            [6, 0, 5, 0]
        );
        assert!(super::locale_dates().is_none_or(|(_, week)| week < 7));
    }
}

/// The file system label of the volume holding `path`. Only Linux reads one for now.
#[cfg(not(target_os = "linux"))]
pub fn filesystem_label(_path: &std::path::Path) -> Option<String> {
    None
}
#[cfg(target_os = "linux")]
pub use linux::*;

#[cfg(windows)]
mod windows_pipe;
#[cfg(windows)]
pub use windows_pipe::{
    LocalPipe, as_pipe_client, open_index_broker, pipe_client_is_here, pipe_is_closed, process_is_elevated,
    set_pipe_nonblocking,
};
#[cfg(windows)]
mod windows_index;
#[cfg(windows)]
pub use windows_index::{
    DriveKind, VolumeRoot, enable_backup_privilege, fixed_ntfs_roots, index_service_pid,
    index_service_stopping, install_index_service, run_index_service, uninstall_index_service, volume_roots,
};
#[cfg(windows)]
mod windows_beneath;
#[cfg(windows)]
pub use windows_beneath::{DriveRoot, FolderEntry, list_folder, open_in};
#[cfg(windows)]
mod windows_file;
#[cfg(windows)]
pub use windows_file::{
    FileInfo, account_name, file_info, file_owner_sid, hard_link_paths, read_when_idle, release_freed_memory,
    running_program_paths, shell_type_name, stream_names,
};
#[cfg(windows)]
mod windows_close;
#[cfg(windows)]
pub use windows_close::{close_programs_in, runs_as_desktop_user, window_runs_from};
#[cfg(windows)]
mod windows_shell;
#[cfg(windows)]
pub use windows_shell::{ShellValue, registered_content_type, shell_property};
#[cfg(windows)]
mod windows_search;
#[cfg(windows)]
pub use windows_search::system_index_paths;
#[cfg(windows)]
mod windows_collate;
#[cfg(windows)]
pub use windows_collate::{fold_digits, sort_weights};
#[cfg(windows)]
mod windows_time;
#[cfg(windows)]
pub use windows_time::{
    ansi_bytes, local_utc_offset, locale_date_time, locale_day_first, locale_first_day_of_week,
    locale_thousands_separator,
};
#[cfg(windows)]
mod windows_usn;
#[cfg(windows)]
pub use windows_usn::{
    USN_CLOSE, USN_DATA_CHANGE, USN_FILE_CREATE, USN_FILE_DELETE, USN_RENAME_NEW_NAME, USN_RENAME_OLD_NAME,
    UsnJournal, UsnRecord, open_volume, usn_create, usn_delete, usn_path, usn_query, usn_read,
};
#[cfg(windows)]
mod windows_watch;
#[cfg(windows)]
pub use windows_watch::{ADDED, MODIFIED, REMOVED, RENAMED_FROM, RENAMED_TO, RecursiveWatch};
