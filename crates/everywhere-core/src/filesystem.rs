//! Shared Linux filesystem indexing settings, used by the service and administrator CLI.

use std::collections::BTreeMap;

pub const CONFIG_FILE: &str = "/etc/everywhere/everywhered.conf";
pub const KINDS: [&str; 4] = ["btrfs", "ext4", "xfs", "zfs"];
pub const MAX_CONFIG_BYTES: usize = 1024 * 1024;

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum ScanMethod {
    #[default]
    Auto,
    Walk,
}

impl ScanMethod {
    pub fn name(self) -> &'static str {
        match self {
            Self::Auto => "auto",
            Self::Walk => "walk",
        }
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Policy {
    pub include: bool,
    pub monitor: bool,
    pub scan: ScanMethod,
    /// Periodic reconciliation, independent of whether notifications are available. Zero disables it.
    pub rescan_seconds: u32,
}

impl Default for Policy {
    fn default() -> Self {
        Self { include: true, monitor: true, scan: ScanMethod::Auto, rescan_seconds: 0 }
    }
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Policies([Policy; 4], BTreeMap<String, BTreeMap<String, String>>);

impl Default for Policies {
    fn default() -> Self {
        let mut values = [Policy::default(); 4];
        // ZFS notification support varies by kernel/module. Reconcile it even when a watch is available.
        values[3].rescan_seconds = 300;
        Self(values, BTreeMap::new())
    }
}

/// How often a network mount is read again when its settings do not say, and the least and most they may say.
pub const NETWORK_RESCAN: u32 = 3600;
const NETWORK_RESCAN_RANGE: (u32, u32) = (300, 86400);

impl Policies {
    /// The account a network mount is read as (`read-as`); `None` for the service's own.
    pub fn read_as(&self, path: &[u8]) -> Option<&str> {
        self.1.get(std::str::from_utf8(path).ok()?)?.get("read-as").map(String::as_str)
    }

    pub fn includes_mount(&self, kind: &str, path: &[u8]) -> bool {
        self.for_mount(kind, path).include
            && !(kind == "zfs" && path.windows(6).any(|part| part == b"/.zfs/"))
    }
    pub fn for_mount(&self, kind: &str, path: &[u8]) -> Policy {
        let mut policy = self.get(kind);
        if let Ok(path) = std::str::from_utf8(path)
            && let Some(values) = self.1.get(path)
        {
            for (option, value) in values {
                let _ = set_policy(&mut policy, option, value);
            }
        }
        if crate::mounts::is_network(kind) {
            // Changes there are not reported to this machine, and there is no disk to read raw.
            (policy.monitor, policy.scan) = (false, ScanMethod::Walk);
            if !values_say_seconds(self, path) {
                policy.rescan_seconds = NETWORK_RESCAN;
            }
            policy.rescan_seconds =
                policy.rescan_seconds.clamp(NETWORK_RESCAN_RANGE.0, NETWORK_RESCAN_RANGE.1);
        }
        policy
    }

    pub fn volume_overrides(&self) -> &BTreeMap<String, BTreeMap<String, String>> {
        &self.1
    }

    pub fn get(&self, kind: &str) -> Policy {
        let kind = match kind {
            "ext2" | "ext3" => "ext4",
            other => other,
        };
        // A network mount is left out until its own settings include it.
        let other = Policy { include: !crate::mounts::is_network(kind), ..Policy::default() };
        KINDS.iter().position(|&k| k == kind).map_or(other, |i| self.0[i])
    }

    /// Only `fs.` keys belong to this parser. Other service configuration is preserved separately.
    pub fn parse(text: &str) -> Result<Self, String> {
        if text.len() > MAX_CONFIG_BYTES {
            return Err("configuration exceeds 1 MiB".into());
        }
        let mut out = Self::default();
        for (line, text) in text.lines().enumerate() {
            let text = crate::without_comment(text);
            if !text.starts_with("fs.") && !text.starts_with("volume.") {
                continue;
            }
            let (key, value) =
                text.split_once('=').ok_or_else(|| format!("line {}: expected key=value", line + 1))?;
            let key = key.trim();
            let assignment = if let Some(key) = key.strip_prefix("fs.") {
                key.to_owned()
            } else {
                let (encoded, option) =
                    key.strip_prefix("volume.").unwrap().rsplit_once('.').ok_or("invalid volume setting")?;
                if encoded.len() > 8192 || encoded.len() % 2 != 0 {
                    return Err("invalid encoded mount point".into());
                }
                let path: Vec<u8> = encoded
                    .as_bytes()
                    .as_chunks::<2>()
                    .0
                    .iter()
                    .map(|pair| {
                        let hi = (pair[0] as char).to_digit(16).ok_or("invalid mount encoding")?;
                        let lo = (pair[1] as char).to_digit(16).ok_or("invalid mount encoding")?;
                        Ok((hi * 16 + lo) as u8)
                    })
                    .collect::<Result<_, &str>>()?;
                format!(
                    "volume:{}:{option}",
                    String::from_utf8(path).map_err(|_| "mount point must be UTF-8")?
                )
            };
            out.set(&assignment, value.trim()).map_err(|e| format!("line {}: {e}", line + 1))?;
        }
        Ok(out)
    }

    /// An administrator assignment, for example `zfs.monitor=no`.
    pub fn set(&mut self, key: &str, value: &str) -> Result<(), String> {
        if let Some(volume) = key.strip_prefix("volume:") {
            let (path, option) = volume.rsplit_once(':').ok_or("expected volume:/mount-point:option")?;
            if path.len() > 4096
                || !path.starts_with('/')
                || path.contains(['\0', '\n', '\r'])
                || (path != "/" && path.split('/').skip(1).any(|p| p.is_empty() || p == "." || p == ".."))
            {
                return Err("expected an absolute normalized mount point".into());
            }
            if option == "read-as" && value != "default" {
                let plain = |c: char| c.is_alphanumeric() || "_-.$@\\".contains(c);
                if value.is_empty() || value.len() > 256 || !value.chars().all(plain) {
                    return Err("expected the name of an account".into());
                }
            }
            let mut validated = Policy::default();
            set_policy(
                &mut validated,
                option,
                if value == "default" {
                    match option {
                        "include" | "monitor" => "yes",
                        "scan-method" => "auto",
                        "read-as" => "",
                        _ => "0",
                    }
                } else {
                    value
                },
            )?;
            if value == "default" {
                if let Some(values) = self.1.get_mut(path) {
                    values.remove(option);
                    if values.is_empty() {
                        self.1.remove(path);
                    }
                }
            } else {
                if !self.1.contains_key(path) && self.1.len() >= 256 {
                    return Err("at most 256 volume overrides are supported".into());
                }
                let value = match option {
                    "include" => validated.include.to_string(),
                    "monitor" => validated.monitor.to_string(),
                    "scan-method" => validated.scan.name().to_owned(),
                    "read-as" => value.to_owned(),
                    _ => validated.rescan_seconds.to_string(),
                };
                self.1.entry(path.to_owned()).or_default().insert(option.to_owned(), value);
            }
            return Ok(());
        }
        let (kind, option) = key.split_once('.').ok_or("expected filesystem.option")?;
        let i = KINDS.iter().position(|&k| k == kind).ok_or("filesystem must be btrfs, ext4, xfs or zfs")?;
        if option == "read-as" {
            return Err("read-as is set for one mount point".into());
        }
        set_policy(&mut self.0[i], option, value)
    }

    /// Replaces just indexing policies, preserving all unrelated service configuration.
    pub fn replace_in(&self, original: &str) -> String {
        let mut out = original
            .lines()
            .filter(|line| !line.trim_start().starts_with("fs.") && !line.trim_start().starts_with("volume."))
            .collect::<Vec<_>>()
            .join("\n");
        if !out.is_empty() {
            out.push('\n');
        }
        for kind in KINDS {
            let p = self.get(kind);
            out.push_str(&format!("fs.{kind}.include={}\nfs.{kind}.monitor={}\nfs.{kind}.scan-method={}\nfs.{kind}.rescan-seconds={}\n", if p.include { "yes" } else { "no" }, if p.monitor { "yes" } else { "no" }, p.scan.name(), p.rescan_seconds));
        }
        for (path, values) in &self.1 {
            let encoded: String = path.as_bytes().iter().map(|b| format!("{b:02x}")).collect();
            for (option, value) in values {
                out.push_str(&format!("volume.{encoded}.{option}={value}\n"));
            }
        }
        out
    }
}

fn set_policy(p: &mut Policy, option: &str, value: &str) -> Result<(), String> {
    let boolean = || match value {
        "yes" | "true" | "1" => Ok(true),
        "no" | "false" | "0" => Ok(false),
        _ => Err("expected yes or no"),
    };
    match option {
        "include" => p.include = boolean()?,
        "monitor" => p.monitor = boolean()?,
        "scan-method" => {
            p.scan = match value {
                "auto" => ScanMethod::Auto,
                "walk" => ScanMethod::Walk,
                _ => return Err("scan-method must be auto or walk".into()),
            }
        }
        "rescan-seconds" => {
            p.rescan_seconds =
                value.parse::<u32>().ok().filter(|&v| v <= 86400).ok_or("rescan-seconds must be 0..86400")?
        }
        "read-as" => {} // kept beside the policy (`Policies::read_as`)
        _ => return Err("unknown filesystem option".into()),
    }
    Ok(())
}

fn values_say_seconds(policies: &Policies, path: &[u8]) -> bool {
    std::str::from_utf8(path)
        .ok()
        .and_then(|path| policies.1.get(path))
        .is_some_and(|values| values.contains_key("rescan-seconds"))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn policies_parse_validate_and_preserve_other_configuration() {
        let original = "# administrator note\nhttp-password-sha256 = private\nfs.zfs.monitor=yes\n";
        let mut settings = Policies::parse(original).unwrap();
        assert_eq!(settings.get("zfs").rescan_seconds, 300);
        settings.set("zfs.monitor", "no").unwrap();
        settings.set("ext4.include", "no").unwrap();
        settings.set("btrfs.scan-method", "walk").unwrap();
        let updated = settings.replace_in(original);
        assert!(updated.starts_with("# administrator note\nhttp-password-sha256 = private\n"));
        assert_eq!(updated.matches("fs.zfs.monitor=").count(), 1);
        assert_eq!(Policies::parse(&updated).unwrap(), settings);
        assert!(!settings.get("ext3").include);
        assert!(settings.get("ntfs").include);
        for bad in [
            "fs.zfs.typo=1",
            "fs.unknown.include=yes",
            "fs.zfs.monitor=maybe",
            "fs.zfs.rescan-seconds=-1",
            "fs.zfs.rescan-seconds=86401",
            "fs.zfs.scan-method=raw",
            "fs.zfs.include",
        ] {
            assert!(Policies::parse(bad).is_err(), "{bad}");
        }
        assert!(Policies::parse(&"x".repeat(MAX_CONFIG_BYTES + 1)).is_err());
    }

    #[test]
    fn network_mounts_are_left_out_until_they_are_named() {
        let mut p = Policies::default();
        assert!(!p.includes_mount("nfs4", b"/mnt/nas") && !p.includes_mount("fuse.sshfs", b"/mnt/nas"));
        p.set("volume:/mnt/nas:include", "yes").unwrap();
        p.set("volume:/mnt/nas:read-as", "alice").unwrap();
        assert!(p.includes_mount("nfs4", b"/mnt/nas") && !p.includes_mount("nfs4", b"/mnt/two"));
        let policy = p.for_mount("cifs", b"/mnt/nas");
        assert_eq!((policy.monitor, policy.rescan_seconds), (false, NETWORK_RESCAN));
        for (set, is) in [("60", 300), ("0", 300), ("7200", 7200)] {
            p.set("volume:/mnt/nas:rescan-seconds", set).unwrap();
            assert_eq!(p.for_mount("cifs", b"/mnt/nas").rescan_seconds, is);
        }
        assert_eq!((p.read_as(b"/mnt/nas"), p.read_as(b"/mnt/two")), (Some("alice"), None));
        let back = Policies::parse(&p.replace_in("")).unwrap();
        assert_eq!((back.read_as(b"/mnt/nas"), &back), (Some("alice"), &p));
        for bad in ["", "a b", "a#b", "a\nb", "a:b", "/x"] {
            assert!(p.set("volume:/mnt/nas:read-as", bad).is_err(), "{bad:?}");
        }
        assert!(p.set("ext4.read-as", "alice").is_err());
        p.set("volume:/mnt/nas:read-as", "default").unwrap();
        assert_eq!(p.read_as(b"/mnt/nas"), None);
    }

    #[test]
    fn volume_overrides_inherit_defaults_and_round_trip_unusual_mount_names() {
        let mut policies = Policies::default();
        let mount = "/pool/a.b=c:# & space";
        policies.set(&format!("volume:{mount}:monitor"), "no").unwrap();
        policies.set(&format!("volume:{mount}:rescan-seconds"), "9").unwrap();
        policies.set("zfs.include", "no").unwrap();
        policies.set(&format!("volume:{mount}:include"), "yes").unwrap();
        let p = policies.for_mount("zfs", mount.as_bytes());
        assert!(p.include && !p.monitor && p.rescan_seconds == 9);
        assert!(!policies.includes_mount("zfs", b"/another"));
        assert!(policies.includes_mount("zfs", mount.as_bytes()));
        assert!(!policies.includes_mount("zfs", b"/pool/.zfs/snapshot/old"));
        assert_eq!(Policies::parse(&policies.replace_in("")).unwrap(), policies);
        policies.set(&format!("volume:{mount}:monitor"), "default").unwrap();
        assert!(policies.for_mount("zfs", mount.as_bytes()).monitor);
        for key in
            ["volume:relative:include", "volume:/a/../b:include", "volume:/a/:include", "volume:/a:typo"]
        {
            assert!(policies.set(key, "no").is_err());
        }
        assert!(Policies::parse("fs.fs.zfs.include=no").is_err());
    }
}
