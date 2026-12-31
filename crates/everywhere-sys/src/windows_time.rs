//! Local time on Windows: the time zone's offset from UTC at a moment (with its own daylight saving rule),
//! and a date and time written the way the user's locale writes them.

use std::ffi::c_void;
use std::ptr;

#[repr(C)]
#[derive(Default, Clone, Copy)]
struct SystemTime {
    year: u16,
    month: u16,
    day_of_week: u16,
    day: u16,
    hour: u16,
    minute: u16,
    second: u16,
    milliseconds: u16,
}

#[repr(C)]
#[derive(Default, Clone, Copy)]
struct FileTime {
    low: u32,
    high: u32,
}

const DATE_SHORTDATE: u32 = 0x1;
const TIME_NOSECONDS: u32 = 0x2;
const EPOCH_AS_FILETIME_SECONDS: i64 = 11_644_473_600;

#[link(name = "kernel32")]
unsafe extern "system" {
    fn FileTimeToSystemTime(file_time: *const FileTime, system_time: *mut SystemTime) -> i32;
    fn SystemTimeToTzSpecificLocalTime(
        zone: *const c_void,
        utc: *const SystemTime,
        local: *mut SystemTime,
    ) -> i32;
    fn SystemTimeToFileTime(system_time: *const SystemTime, file_time: *mut FileTime) -> i32;
    fn GetDateFormatEx(
        locale: *const u16,
        flags: u32,
        date: *const SystemTime,
        format: *const u16,
        out: *mut u16,
        length: i32,
        calendar: *const u16,
    ) -> i32;
    fn GetTimeFormatEx(
        locale: *const u16,
        flags: u32,
        time: *const SystemTime,
        format: *const u16,
        out: *mut u16,
        length: i32,
    ) -> i32;
    fn GetLocaleInfoEx(locale: *const u16, kind: u32, out: *mut u16, length: i32) -> i32;
    fn WideCharToMultiByte(
        code_page: u32,
        flags: u32,
        wide: *const u16,
        wide_length: i32,
        out: *mut u8,
        out_length: i32,
        default_char: *const u8,
        used_default: *mut i32,
    ) -> i32;
}

const CP_ACP: u32 = 0;

const LOCALE_STHOUSAND: u32 = 0xF;
const LOCALE_IFIRSTDAYOFWEEK: u32 = 0x100C;
const LOCALE_SSHORTDATE: u32 = 0x1F;

/// The user's locale's thousands separator (`,` in English), as voidtools' es groups digits with.
pub fn locale_thousands_separator() -> Option<String> {
    let mut buffer = [0u16; 8];
    // SAFETY: the buffer is valid for the length given; a null locale is the user's own.
    let n = unsafe { GetLocaleInfoEx(ptr::null(), LOCALE_STHOUSAND, buffer.as_mut_ptr(), 8) };
    // The length counts the terminating zero.
    (n > 0).then(|| String::from_utf16_lossy(&buffer[..(n - 1) as usize]))
}

/// The first day of the week in the user's locale: 0 for Monday to 6 for Sunday.
pub fn locale_first_day_of_week() -> Option<u8> {
    let mut buffer = [0u16; 4];
    // SAFETY: the buffer is valid for the length given; a null locale is the user's own.
    let n = unsafe { GetLocaleInfoEx(ptr::null(), LOCALE_IFIRSTDAYOFWEEK, buffer.as_mut_ptr(), 4) };
    let day: u8 = String::from_utf16_lossy(&buffer[..(n.max(1) - 1) as usize]).parse().ok()?;
    (day < 7).then_some(day)
}

/// Whether the user's locale writes the day before the month in a short date (`dd/MM/yyyy`), so that `15/03/2026`
/// is read as a date the way Everything reads it.
pub fn locale_day_first() -> Option<bool> {
    let mut buffer = [0u16; 84];
    // SAFETY: the buffer is valid for the length given; a null locale is the user's own.
    let n = unsafe { GetLocaleInfoEx(ptr::null(), LOCALE_SSHORTDATE, buffer.as_mut_ptr(), 84) };
    if n <= 0 {
        return None;
    }
    let pattern = String::from_utf16_lossy(&buffer[..(n - 1) as usize]);
    let day = pattern.find('d')?;
    let month = pattern.find('M')?;
    Some(day < month)
}

fn split(value: i64) -> FileTime {
    FileTime { low: value as u32, high: (value >> 32) as u32 }
}

/// A FILETIME (UTC) as the local wall-clock time of the current time zone, with its rule for that date.
fn local(filetime: i64) -> Option<SystemTime> {
    if filetime <= 0 {
        return None;
    }
    let (mut utc, mut there) = (SystemTime::default(), SystemTime::default());
    let ft = split(filetime);
    // SAFETY: each call reads the structure it is given and writes the one it is given, both valid for that;
    // a null zone means the current time zone.
    unsafe {
        if FileTimeToSystemTime(&ft, &mut utc) == 0
            || SystemTimeToTzSpecificLocalTime(ptr::null(), &utc, &mut there) == 0
        {
            return None;
        }
    }
    Some(there)
}

/// Seconds east of UTC in the local time zone at `unix` (seconds since 1970).
pub fn local_utc_offset(unix: i64) -> i32 {
    let filetime = (unix + EPOCH_AS_FILETIME_SECONDS).saturating_mul(10_000_000);
    let Some(there) = local(filetime) else { return 0 };
    let mut back = FileTime::default();
    // SAFETY: reads `there` and writes `back`, both valid.
    if unsafe { SystemTimeToFileTime(&there, &mut back) } == 0 {
        return 0;
    }
    let local = (i64::from(back.high) << 32) | i64::from(back.low);
    ((local - filetime) / 10_000_000) as i32
}

/// A FILETIME as the user's locale writes a short date and a time without seconds, in local time.
pub fn locale_date_time(filetime: i64) -> Option<String> {
    let there = local(filetime)?;
    let mut date = [0u16; 128];
    let mut time = [0u16; 128];
    // SAFETY: the buffers are valid for the lengths given; a null locale is the user's own, a null format and
    // calendar the locale's defaults.
    let (d, t) = unsafe {
        (
            GetDateFormatEx(
                ptr::null(),
                DATE_SHORTDATE,
                &there,
                ptr::null(),
                date.as_mut_ptr(),
                128,
                ptr::null(),
            ),
            GetTimeFormatEx(ptr::null(), TIME_NOSECONDS, &there, ptr::null(), time.as_mut_ptr(), 128),
        )
    };
    if d <= 1 || t <= 1 {
        return None;
    }
    // The lengths count the terminating zero.
    Some(format!(
        "{} {}",
        String::from_utf16_lossy(&date[..(d - 1) as usize]),
        String::from_utf16_lossy(&time[..(t - 1) as usize])
    ))
}

/// Text in the system's ANSI code page, as M3U playlists are written; characters it lacks become `?`.
pub fn ansi_bytes(text: &str) -> Vec<u8> {
    let wide: Vec<u16> = text.encode_utf16().collect();
    if wide.is_empty() {
        return Vec::new();
    }
    let Ok(len) = i32::try_from(wide.len()) else { return text.as_bytes().to_vec() };
    // SAFETY: the input is valid for `len` units; a null output asks for the size.
    let need = unsafe {
        WideCharToMultiByte(CP_ACP, 0, wide.as_ptr(), len, ptr::null_mut(), 0, ptr::null(), ptr::null_mut())
    };
    if need <= 0 {
        return text.as_bytes().to_vec();
    }
    let mut out = vec![0u8; need as usize];
    // SAFETY: the output buffer is valid for `need` bytes.
    let n = unsafe {
        WideCharToMultiByte(
            CP_ACP,
            0,
            wide.as_ptr(),
            len,
            out.as_mut_ptr(),
            need,
            ptr::null(),
            ptr::null_mut(),
        )
    };
    out.truncate(n.max(0) as usize);
    out
}

#[cfg(test)]
mod tests {
    #[test]
    fn the_locale_names_a_first_day_of_the_week() {
        assert!(super::locale_first_day_of_week().is_some_and(|day| day < 7));
    }
}
