//! What a connection may set, and the limits the administrator's file gives.

use super::*;

/// What one search may read from files: bytes, and how long it may take. Past either the search
/// stops with an error; what was read stays cached, so searching again goes on from there.
/// A client may ask for other values (`Request::Limits`) but never above the ceilings.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(super) struct Limits {
    pub(super) budget: u64,
    pub(super) time: Duration,
    /// `content:` looks at this much of the start of each file.
    pub(super) file: u64,
    /// The same for regular expressions and whole words, which hold what they read in memory.
    pub(super) pattern: u64,
    /// How results are ordered beyond the key of the search (`Request::SortOptions`).
    pub(super) sort: SortExtra,
    /// How dates in a search are read (`Request::Dates`): the day before the month, the first day of the week.
    pub(super) dates: (bool, u8),
}

/// The keys after the first, and whether files and folders mix.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(super) struct SortExtra {
    pub(super) mix: bool,
    pub(super) then: [Option<(SortKey, bool)>; MAX_THEN_KEYS],
}

impl SortExtra {
    pub(super) const NONE: SortExtra = SortExtra { mix: false, then: [None; MAX_THEN_KEYS] };

    /// The keys of a search: its own, then the others.
    pub(super) fn keys(&self, first: SortKey, descending: bool) -> Vec<(SortKey, bool)> {
        std::iter::once((first, descending)).chain(self.then.iter().flatten().copied()).collect()
    }
}

/// Orders `hits` for a search with its own key and what the connection added to it.
pub(super) fn order_hits<'p>(
    index: &Index,
    hits: &mut [u32],
    key: SortKey,
    descending: bool,
    extra: &SortExtra,
    totals: Option<&everywhere_core::Sizes>,
    props: &(dyn Fn(u32) -> Option<everywhere_core::props::PropsRef<'p>> + Sync),
) -> Result<(), String> {
    if extra.then.iter().all(Option::is_none) {
        index.sort_hits_mixed(hits, key, descending, props, totals, extra.mix);
        return Ok(());
    }
    index
        .sort_hits_multi(hits, &extra.keys(key, descending), extra.mix, totals)
        .map_err(|bad| format!("an advanced sort cannot use sort key {}", bad.code()))
}

pub(super) const MB: u64 = 1 << 20;

impl Limits {
    pub(super) const DEFAULT: Limits = Limits {
        budget: 2048 * MB,
        time: Duration::from_secs(15),
        file: 64 * MB,
        pattern: 16 * MB,
        sort: SortExtra::NONE,
        dates: (false, 0),
    };
    pub(super) const CEILING: Limits = Limits {
        budget: 16384 * MB,
        time: Duration::from_secs(120),
        file: 1024 * MB,
        pattern: 256 * MB,
        sort: SortExtra::NONE,
        dates: (false, 0),
    };
}

/// The limits a connection starts with, and the most a client can raise them to.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(super) struct LimitConfig {
    pub(super) default: Limits,
    pub(super) ceiling: Limits,
}

pub(super) const CONFIG_FILE: &str = "/etc/everywhere/everywhered.conf";

impl LimitConfig {
    pub(super) const BUILT_IN: LimitConfig =
        LimitConfig { default: Limits::DEFAULT, ceiling: Limits::CEILING };

    /// What a client asked for: 0 is the default, anything above a ceiling is lowered to it.
    pub(super) fn asked(&self, budget_mb: u32, seconds: u32, file_mb: u32, pattern_mb: u32) -> Limits {
        let pick = |asked: u64, default: u64, ceiling: u64| {
            if asked == 0 { default } else { asked.min(ceiling) }
        };
        let (d, c) = (&self.default, &self.ceiling);
        Limits {
            budget: pick(u64::from(budget_mb) * MB, d.budget, c.budget),
            time: Duration::from_secs(pick(u64::from(seconds), d.time.as_secs(), c.time.as_secs())),
            file: pick(u64::from(file_mb) * MB, d.file, c.file),
            pattern: pick(u64::from(pattern_mb) * MB, d.pattern, c.pattern),
            sort: SortExtra::NONE,
            dates: (false, 0),
        }
    }

    /// Reads `key = value` lines (`#` starts a comment). Unknown keys and values that are not whole
    /// numbers of at least 1 are errors, so a typo is noticed instead of ignored. A default above its
    /// ceiling is lowered to it.
    pub(super) fn parse(text: &str) -> Result<Self, String> {
        let mut out = Self::BUILT_IN;
        for (n, line) in text.lines().enumerate() {
            let line = everywhere_core::without_comment(line);
            if line.is_empty() {
                continue;
            }
            let at = |what: &str| format!("line {}: {what}", n + 1);
            let (key, value) = line.split_once('=').ok_or_else(|| at("expected `key = value`"))?;
            let (key, value) = (key.trim(), value.trim());
            // The page's and the ETP server's settings are read by `http::HttpConfig` and `etp::EtpConfig`.
            if key.starts_with("http-")
                || key.starts_with("etp-")
                || key.starts_with("exclude-")
                || key == "include-only-files"
                || key == "filelist-properties"
                || fields::KEYS.contains(&key)
                || rules::KEYS.contains(&key)
                || key.starts_with("fs.")
                || key.starts_with("volume.")
            {
                continue;
            }
            let number: u64 = value
                .parse()
                .ok()
                .filter(|&v| v >= 1)
                .ok_or_else(|| at(&format!("`{value}` is not a whole number of at least 1")))?;
            match key {
                "read-mb" => out.default.budget = number.saturating_mul(MB),
                "seconds" => out.default.time = Duration::from_secs(number),
                "file-mb" => out.default.file = number.saturating_mul(MB),
                "pattern-mb" => out.default.pattern = number.saturating_mul(MB),
                "max-read-mb" => out.ceiling.budget = number.saturating_mul(MB),
                "max-seconds" => out.ceiling.time = Duration::from_secs(number),
                "max-file-mb" => out.ceiling.file = number.saturating_mul(MB),
                "max-pattern-mb" => out.ceiling.pattern = number.saturating_mul(MB),
                other => return Err(at(&format!("unknown setting `{other}`"))),
            }
        }
        out.default = Limits {
            budget: out.default.budget.min(out.ceiling.budget),
            time: out.default.time.min(out.ceiling.time),
            file: out.default.file.min(out.ceiling.file),
            pattern: out.default.pattern.min(out.ceiling.pattern),
            sort: SortExtra::NONE,
            dates: (false, 0),
        };
        Ok(out)
    }
}

/// `filelist-properties = yes` (or `true`, `1`) in the service's file; off when it is not there.
pub(super) fn list_props_setting(text: &str) -> bool {
    text.lines()
        .filter_map(|line| line.split_once('='))
        .rfind(|(key, _)| key.trim() == "filelist-properties")
        .is_some_and(|(_, value)| matches!(value.trim(), "yes" | "true" | "1"))
}
