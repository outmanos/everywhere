//! The log files of the HTTP and ETP servers (`http-log`, `etp-log` in the config file): one line per request or
//! command, with the local date and time and the client's address. A log that grows past its maximum size keeps its
//! newer half.

use std::io::Write;
use std::path::PathBuf;
use std::sync::Mutex;

/// Where a server logs and how large the file may grow: what the config file says.
#[derive(Debug, Clone, PartialEq, Eq)]
pub(crate) struct LogSettings {
    pub path: PathBuf,
    pub max_bytes: u64,
}

impl LogSettings {
    /// Everything's default maximum size.
    pub const DEFAULT_KB: u64 = 4096;

    /// The settings from a `PREFIX-log` path and an optional `PREFIX-log-max-size` in KB; `at` names the line of a
    /// mistake.
    pub fn from(path: &str, max_kb: Option<&str>) -> Result<Self, String> {
        let path = PathBuf::from(path);
        if !path.is_absolute() {
            return Err(format!("`{}` is not a full path", path.display()));
        }
        let kb = match max_kb {
            Some(text) => text
                .parse::<u64>()
                .ok()
                .filter(|&kb| (1..=1 << 20).contains(&kb))
                .ok_or_else(|| format!("`{text}` KB is not between 1 KB and 1 GB"))?,
            None => Self::DEFAULT_KB,
        };
        Ok(Self { path, max_bytes: kb << 10 })
    }
}

/// A log file written by the threads of one server.
pub(crate) struct ServerLog {
    settings: LogSettings,
    lock: Mutex<()>,
}

impl ServerLog {
    pub fn new(settings: LogSettings) -> Self {
        Self { settings, lock: Mutex::new(()) }
    }

    /// Adds a line: the local date and time, then `text` (line breaks in it become spaces). A failure to write is not
    /// an error of the request; the log is only a record.
    pub fn write(&self, text: &str) {
        let _one_at_a_time = self.lock.lock().unwrap_or_else(|e| e.into_inner());
        let line = format!("{} {}\n", now_text(), text.replace(['\r', '\n'], " "));
        let path = &self.settings.path;
        let size = std::fs::metadata(path).map_or(0, |m| m.len());
        if size + line.len() as u64 > self.settings.max_bytes {
            // The newer half stays, from the start of a line.
            if let Ok(old) = std::fs::read(path) {
                let half = old.len() / 2;
                let start = old[half..].iter().position(|&b| b == b'\n').map_or(old.len(), |i| half + i + 1);
                let _ = std::fs::write(path, &old[start..]);
            }
        }
        if let Some(folder) = path.parent() {
            let _ = std::fs::create_dir_all(folder);
        }
        if let Ok(mut file) = std::fs::OpenOptions::new().create(true).append(true).open(path) {
            let _ = file.write_all(line.as_bytes());
        }
    }
}

/// Now, as the local `YYYY-MM-DD HH:MM:SS`.
fn now_text() -> String {
    crate::http::follow_time_zone();
    let unix =
        std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map_or(0, |d| d.as_secs() as i64);
    let local = unix + i64::from(everywhere_sys::local_utc_offset(unix));
    let (days, seconds) = (local.div_euclid(86_400), local.rem_euclid(86_400));
    // Days since 1970 to a civil date (Howard Hinnant's algorithm).
    let z = days + 719_468;
    let era = z.div_euclid(146_097);
    let doe = z - era * 146_097;
    let yoe = (doe - doe / 1460 + doe / 36_524 - doe / 146_096) / 365;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let day = doy - (153 * mp + 2) / 5 + 1;
    let month = if mp < 10 { mp + 3 } else { mp - 9 };
    let year = yoe + era * 400 + i64::from(month <= 2);
    format!(
        "{year:04}-{month:02}-{day:02} {:02}:{:02}:{:02}",
        seconds / 3600,
        seconds / 60 % 60,
        seconds % 60
    )
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_log_records_lines_and_keeps_its_newer_half() {
        let path = std::env::temp_dir().join(format!("everywhere-serverlog-{}.log", std::process::id()));
        let _ = std::fs::remove_file(&path);
        assert!(LogSettings::from("relative.log", None).is_err());
        assert!(LogSettings::from(path.to_str().unwrap(), Some("0")).is_err());
        let settings = LogSettings::from(path.to_str().unwrap(), Some("1")).unwrap();
        assert_eq!(settings.max_bytes, 1024);
        let log = ServerLog::new(settings);
        log.write("127.0.0.1 GET / 200");
        let text = std::fs::read_to_string(&path).unwrap();
        assert!(
            text.ends_with(" 127.0.0.1 GET / 200\n")
                && text.as_bytes()[4] == b'-'
                && text.as_bytes()[13] == b':'
        );
        for i in 0..100 {
            log.write(&format!("line {i:03} with two\nparts"));
        }
        let text = std::fs::read_to_string(&path).unwrap();
        assert!(text.len() <= 1024 && text.contains("line 099 with two parts") && !text.contains("line 000"));
        assert!(text.lines().all(|l| l.len() > 20), "whole lines only");
        let _ = std::fs::remove_file(&path);
    }
}
