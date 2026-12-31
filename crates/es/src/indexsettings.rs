//! Administrator-only changes to the fixed service configuration, shared with the GUI.

use std::fs::{self, File, OpenOptions};
use std::io::{self, Read, Write};
use std::os::unix::fs::{MetadataExt, OpenOptionsExt, PermissionsExt};
use std::path::Path;
use std::process::Command;

use everywhere_core::exclude::Excludes;
use everywhere_core::fields::{self, FieldSettings};
use everywhere_core::filesystem::{CONFIG_FILE, KINDS, MAX_CONFIG_BYTES, Policies};
use everywhere_core::props::rules::{self, PropRules};

fn read(path: &Path) -> io::Result<String> {
    let file = match File::open(path) {
        Ok(file) => file,
        Err(e) if e.kind() == io::ErrorKind::NotFound => return Ok(String::new()),
        Err(e) => return Err(e),
    };
    let mut text = String::new();
    file.take(MAX_CONFIG_BYTES as u64 + 1).read_to_string(&mut text)?;
    if text.len() > MAX_CONFIG_BYTES {
        return Err(io::Error::other("configuration exceeds 1 MiB"));
    }
    Ok(text)
}

fn trusted(path: &Path, directory: bool) -> io::Result<()> {
    let m = fs::symlink_metadata(path)?;
    if m.uid() != 0 || m.mode() & 0o022 != 0 || (if directory { !m.is_dir() } else { !m.is_file() }) {
        return Err(io::Error::other(
            "configuration paths must be root-owned, nonsymlink, and not group/world writable",
        ));
    }
    Ok(())
}

fn atomic_write(path: &Path, text: &str) -> io::Result<()> {
    atomic_write_mode(path, text, 0o644)
}

/// `atomic_write`, with the mode a file gets when it is new (an existing file keeps its own).
fn atomic_write_mode(path: &Path, text: &str, new_mode: u32) -> io::Result<()> {
    let parent = path.parent().ok_or_else(|| io::Error::other("missing parent"))?;
    let temporary = parent.join(format!(".filesystem-settings-{}", std::process::id()));
    let permissions =
        fs::metadata(path).map_or_else(|_| fs::Permissions::from_mode(new_mode), |m| m.permissions());
    let mut created = false;
    let result = (|| {
        let mut file = OpenOptions::new().write(true).create_new(true).mode(0o600).open(&temporary)?;
        created = true;
        file.set_permissions(permissions)?;
        file.write_all(text.as_bytes())?;
        file.sync_all()?;
        fs::rename(&temporary, path)?;
        File::open(parent)?.sync_all()
    })();
    // Never remove a pre-existing temporary path we did not create.
    if created {
        let _ = fs::remove_file(&temporary);
    }
    result
}

fn assignments(original: &str, args: &[String]) -> Result<Policies, String> {
    if args.is_empty() || args.len() > 1040 {
        return Err("supply 1..1040 filesystem.option=value assignments".into());
    }
    let mut policies = Policies::parse(original)?;
    for arg in args {
        if arg.len() > 8192 {
            return Err("filesystem assignment too long".into());
        }
        let (key, value) = arg.rsplit_once('=').ok_or("expected filesystem.option=value")?;
        policies.set(key, value)?;
    }
    Ok(policies)
}

/// Changes the administrator's file under its lock, then restarts the service; the old file comes back if the restart
/// fails. Every path on the way must be root's and not writable by others.
fn update_config(
    change: impl FnOnce(&str) -> Result<String, String>,
) -> Result<(), Box<dyn std::error::Error>> {
    update_files(|main, secrets| Ok((change(main)?, secrets.to_owned())))
}

/// The same for the administrator's file and the secrets file beside it (root's, mode 0600: the servers' password
/// hashes, which every other account must not read). Either may be changed; both come back if the restart fails.
fn update_files(
    change: impl FnOnce(&str, &str) -> Result<(String, String), String>,
) -> Result<(), Box<dyn std::error::Error>> {
    let path = Path::new(CONFIG_FILE);
    let secrets_path = Path::new(SECRETS_FILE);
    let parent = path.parent().unwrap();
    trusted(Path::new("/etc"), true)?;
    fs::create_dir_all(parent)?;
    trusted(parent, true)?;
    let lock_path = parent.join(".filesystem-settings.lock");
    if fs::symlink_metadata(&lock_path).is_ok() {
        trusted(&lock_path, false)?;
    }
    let lock =
        OpenOptions::new().read(true).write(true).create(true).truncate(false).mode(0o600).open(lock_path)?;
    lock.lock()?;
    if fs::symlink_metadata(path).is_ok() {
        trusted(path, false)?;
    }
    if fs::symlink_metadata(secrets_path).is_ok() {
        trusted(secrets_path, false)?;
    }
    let original = read(path)?;
    let original_secrets = read(secrets_path)?;
    let (updated, updated_secrets) = change(&original, &original_secrets)?;
    if updated.len() > MAX_CONFIG_BYTES || updated_secrets.len() > MAX_CONFIG_BYTES {
        return Err("updated configuration exceeds 1 MiB".into());
    }
    if updated_secrets != original_secrets {
        atomic_write_mode(secrets_path, &updated_secrets, 0o600)?;
    }
    atomic_write(path, &updated)?;
    if !restart_service() {
        atomic_write(path, &original)?;
        if updated_secrets != original_secrets {
            atomic_write_mode(secrets_path, &original_secrets, 0o600)?;
        }
        restart_service();
        return Err("service restart failed; previous configuration restored".into());
    }
    Ok(())
}

/// The keys the exclusion rules are written with (see `exclude.rs`).
const EXCLUDE_KEYS: &[&str] = &[
    "exclude-list",
    "exclude-folder",
    "exclude-folders",
    "exclude-files",
    "include-only-files",
    "exclude-hidden",
    "exclude-system",
];

/// The file with the lines of these keys taken out and `lines` (which `checked_lines` checked) at the end.
fn replace_lines(original: &str, keys: &[String], lines: &[String]) -> String {
    let mut out: String = original
        .lines()
        .filter(|line| {
            let active = everywhere_core::without_comment(line);
            active.split_once('=').is_none_or(|(k, _)| !keys.iter().any(|key| key == k.trim()))
        })
        .map(|l| format!("{l}\n"))
        .collect();
    if !lines.is_empty() {
        if !out.is_empty() && !out.ends_with("\n\n") {
            out.push('\n');
        }
        for l in lines {
            out.push_str(l);
            out.push('\n');
        }
    }
    out
}

/// Checks the exclusion settings given on standard input (repeats of `exclude-folder` are fine).
fn exclude_lines(keys: &[String], input: &str) -> Result<Vec<String>, String> {
    checked_lines(EXCLUDE_KEYS, keys, input, |text| Excludes::parse(text).map(drop))
}

/// Checks what the index is to keep, given on standard input: fields and fast sorts (`fields.rs`) and properties
/// (`props/rules.rs`).
fn store_lines(keys: &[String], input: &str) -> Result<Vec<String>, String> {
    let allowed = [&fields::KEYS[..], &rules::KEYS[..]].concat();
    checked_lines(&allowed, keys, input, |text| {
        FieldSettings::parse(text)?;
        PropRules::parse(text).map(drop)
    })
}

/// Checks settings given on standard input: only the keys named on the command line, which are among `allowed`, each
/// with a value the service's own reader (`parse`) accepts. Returns them as `key = value` lines.
fn checked_lines(
    allowed: &[&str],
    keys: &[String],
    input: &str,
    parse: impl Fn(&str) -> Result<(), String>,
) -> Result<Vec<String>, String> {
    if input.len() > MAX_SERVER_INPUT {
        return Err("the settings exceed 64 KiB".into());
    }
    if keys.is_empty() || keys.iter().any(|k| !allowed.contains(&k.as_str())) {
        return Err(format!("the keys are among: {}", allowed.join(", ")));
    }
    let mut out = Vec::new();
    for line in input.lines().map(str::trim).filter(|l| !l.is_empty()) {
        let (key, value) = line.split_once('=').ok_or_else(|| format!("expected `key = value`: {line}"))?;
        let (key, value) = (key.trim(), value.trim());
        if !keys.iter().any(|k| k == key) {
            return Err(format!("`{key}` was not named on the command line"));
        }
        let line = format!("{key} = {value}");
        // What the reader would take for a comment cannot be written; a `#` inside a word can.
        if everywhere_core::without_comment(&line) != line.trim()
            || value.chars().any(char::is_control)
            || value.len() > 4096
        {
            return Err(format!("`{key}` has a value that cannot be written"));
        }
        out.push(line);
    }
    // The service's own reader has the last word: the lines must parse as it reads them.
    parse(&out.join("\n")).map_err(|e| format!("not accepted: {e}"))?;
    Ok(out)
}

/// The servers' password hashes: root's file, read by the service before it drops its privileges.
const SECRETS_FILE: &str = "/etc/everywhere/secrets.conf";

/// The most a server's settings may be, as given on standard input.
const MAX_SERVER_INPUT: usize = 64 << 10;

/// The keys a server's settings may have, after its `http-` or `etp-`.
const SERVER_KEYS: &[&str] = &[
    "port",
    "enabled",
    "bind",
    "user",
    "password-sha256",
    "welcome",
    "log",
    "log-max-size",
    "dates",
    "home",
    "default-page",
    "allow-file-download",
];

/// Checks a server's new lines: only its own known keys, each once, with values that stay one line of the file.
/// Returns them as `key = value` lines. Whether the values make a working server is the service's to say.
fn server_lines(prefix: &str, input: &str) -> Result<Vec<String>, String> {
    if input.len() > MAX_SERVER_INPUT {
        return Err("server settings exceed 64 KiB".into());
    }
    let mut seen = std::collections::HashSet::new();
    let mut out = Vec::new();
    for line in input.lines().map(str::trim).filter(|l| !l.is_empty()) {
        let (key, value) = line.split_once('=').ok_or_else(|| format!("expected `key = value`: {line}"))?;
        let (key, value) = (key.trim(), value.trim());
        let known = key
            .strip_prefix(prefix)
            .and_then(|rest| rest.strip_prefix('-'))
            .is_some_and(|rest| SERVER_KEYS.contains(&rest));
        if !known {
            return Err(format!("`{key}` is not a {prefix} server setting"));
        }
        if !seen.insert(key) {
            return Err(format!("`{key}` is given twice"));
        }
        // `#` starts a comment in the file, and a control character could start another line.
        if value.contains('#') || value.chars().any(char::is_control) || value.len() > 4096 {
            return Err(format!("`{key}` has a value that cannot be written"));
        }
        out.push(format!("{key} = {value}"));
    }
    Ok(out)
}

/// The file with every setting line of this server taken out and `lines` put where the first of them was (at the end
/// when there was none). Comments and other lines stay as they were.
fn replace_server_lines(original: &str, prefix: &str, lines: &[String]) -> String {
    let ours = |line: &str| {
        let active = everywhere_core::without_comment(line);
        active.split_once('=').is_some_and(|(key, _)| {
            key.trim()
                .strip_prefix(prefix)
                .and_then(|r| r.strip_prefix('-'))
                .is_some_and(|r| SERVER_KEYS.contains(&r) || r == "password-set")
        })
    };
    let mut out = String::new();
    let mut placed = false;
    for line in original.lines() {
        if ours(line) {
            if !placed {
                for l in lines {
                    out.push_str(l);
                    out.push('\n');
                }
                placed = true;
            }
            continue;
        }
        out.push_str(line);
        out.push('\n');
    }
    if !placed && !lines.is_empty() {
        if !out.is_empty() && !out.ends_with("\n\n") {
            out.push('\n');
        }
        for l in lines {
            out.push_str(l);
            out.push('\n');
        }
    }
    out
}

/// The settings of one server as they are kept: the hash goes to the secrets file, and the settings file only says a
/// password is set (`<prefix>-password-set = yes`, which the service ignores). `lines` come from `server_lines`; a
/// hash of `keep` leaves the one there is (in the secrets file, or still in the settings file from before the secrets
/// file existed). Returns the settings lines, and the secrets file's new text.
fn split_password(
    prefix: &str,
    original: &str,
    secrets: &str,
    lines: &[String],
) -> Result<(Vec<String>, String), String> {
    let key = format!("{prefix}-password-sha256");
    let hash_of = |text: &str| {
        text.lines().find_map(|line| {
            let (k, v) = everywhere_core::without_comment(line).split_once('=')?;
            (k.trim() == key).then(|| v.trim().to_owned())
        })
    };
    let mut hash = None;
    let mut kept = Vec::new();
    for line in lines {
        match line.strip_prefix(&format!("{key} = ")) {
            Some("keep") => {
                hash =
                    Some(hash_of(secrets).or_else(|| hash_of(original)).ok_or("no password is set to keep")?)
            }
            Some("") => {}
            Some(value) => {
                if value.len() != 64 || !value.bytes().all(|b| b.is_ascii_hexdigit()) {
                    return Err(format!("{key} is 64 hexadecimal digits"));
                }
                hash = Some(value.to_ascii_lowercase());
            }
            None => kept.push(line.clone()),
        }
    }
    let mut new_secrets: String = secrets
        .lines()
        .filter(|l| everywhere_core::without_comment(l).split_once('=').is_none_or(|(k, _)| k.trim() != key))
        .map(|l| format!("{l}\n"))
        .collect();
    if let Some(hash) = hash {
        new_secrets.push_str(&format!("{key} = {hash}\n"));
        kept.push(format!("{prefix}-password-set = yes"));
    }
    Ok((kept, new_secrets))
}

/// The settings of single mounts as the fields of a JSON object.
fn volumes_json(policies: &Policies) -> String {
    let text = |value: &str| crate::json_string(value.as_bytes());
    let volumes = policies.volume_overrides().iter().map(|(path, values)| {
        let fields = values.iter().map(|(key, value)| {
            let quoted = matches!(key.as_str(), "scan-method" | "read-as");
            format!("{}:{}", text(key), if quoted { text(value) } else { value.clone() })
        });
        format!("{}:{{{}}}", text(path), fields.collect::<Vec<_>>().join(","))
    });
    volumes.collect::<Vec<_>>().join(",")
}

/// Whether `/etc/passwd` (its text) has an account of this name.
fn is_account(passwd: &str, name: &str) -> bool {
    passwd.lines().any(|line| line.split(':').next() == Some(name))
}

/// Restarts the service and says whether it is still running a moment later: systemd reports a restart as done when
/// the process starts, before the service has read its settings.
fn restart_service() -> bool {
    let systemctl = |args: &[&str]| {
        Command::new("/usr/bin/systemctl").env_clear().args(args).status().is_ok_and(|s| s.success())
    };
    if !systemctl(&["restart", "everywhere.service"]) {
        return false;
    }
    std::thread::sleep(std::time::Duration::from_secs(2));
    systemctl(&["is-active", "--quiet", "everywhere.service"])
}

pub fn run(args: &[String]) -> Result<bool, Box<dyn std::error::Error>> {
    let Some(first) = args.first() else { return Ok(false) };
    match first.as_str() {
        "-restart-service" => {
            if args.len() != 1 {
                return Err("usage: sudo es -restart-service".into());
            }
            if !everywhere_sys::is_root() {
                return Err("administrator privileges required; use sudo es -restart-service".into());
            }
            if !restart_service() {
                return Err("could not restart the Everywhere service".into());
            }
            println!("Everywhere service restarted.");
        }
        "-index-help" => println!(
            "es -index-settings [-json]\nes -rescan [mount-point]\nsudo es -restart-service\nsudo es -set-index-settings filesystem.option=value ...\nsudo es -set-server-settings http|etp < key = value lines (replaces that server's lines)\nsudo es -set-exclude-settings key... < key = value lines (replaces the lines of those keys: what is kept out of the index)\nsudo es -set-store-settings key... < key = value lines (the same for index-size, index-date-modified, index-date-created, index-date-accessed, index-attributes, fast-sort, journal, journal-max-size, recent-changes, indexed-properties, property-folders, property-no-files, properties-max-size, properties-only-folders, properties-exclude-folders, properties-only-files, properties-exclude-files and file-list)\nFilesystems: btrfs ext4 xfs zfs\nOptions: include=yes|no monitor=yes|no scan-method=auto|walk rescan-seconds=0..86400\nFilesystem settings are defaults. Per-volume overrides use volume:/mount-point:option=value (default clears an override). Changes restart the service.\nNetwork and FUSE mounts (nfs cifs smb3 ceph 9p virtiofs fuse.*) are left out until named: volume:/mount-point:include=yes. They are read again every hour, or every rescan-seconds=300..86400.\n  volume:/mount-point:read-as=ACCOUNT reads one with the rights of that account, and shows its files to that account and root only.\nExamples: sudo es -set-index-settings zfs.monitor=no zfs.rescan-seconds=60\n          sudo es -set-index-settings volume:/mnt/nas:include=yes volume:/mnt/nas:read-as=alice"
        ),
        "-index-settings" => {
            if args.len() > 2 || args.get(1).is_some_and(|s| s != "-json") {
                return Err("usage: es -index-settings [-json]".into());
            }
            let policies = Policies::parse(&read(Path::new(CONFIG_FILE))?)?;
            if args.len() == 2 {
                let mut records: Vec<_> = KINDS.iter().map(|kind| { let p = policies.get(kind); format!("\"{kind}\":{{\"include\":{},\"monitor\":{},\"scan-method\":\"{}\",\"rescan-seconds\":{}}}", p.include, p.monitor, p.scan.name(), p.rescan_seconds) }).collect();
                records.push(format!("\"volumes\":{{{}}}", volumes_json(&policies)));
                println!("{{{}}}", records.join(","));
            } else {
                println!("Filesystem\tInclude\tMonitor\tScan method\tRescan seconds");
                for kind in KINDS {
                    let p = policies.get(kind);
                    println!("{kind}\t{}\t{}\t{}\t{}", p.include, p.monitor, p.scan.name(), p.rescan_seconds);
                }
                for (path, values) in policies.volume_overrides() {
                    for (key, value) in values {
                        println!("volume:{path}:{key}={value}");
                    }
                }
            }
        }
        "-set-index-settings" => {
            if !everywhere_sys::is_root() {
                return Err("administrator privileges required; use sudo es -set-index-settings filesystem.option=value ...".into());
            }
            let passwd = read(Path::new("/etc/passwd"))?;
            update_config(|original| {
                let settings = assignments(original, &args[1..])?;
                for path in settings.volume_overrides().keys() {
                    let account = settings.read_as(path.as_bytes());
                    if let Some(name) = account.filter(|name| *name == "root" || !is_account(&passwd, name)) {
                        return Err(format!(
                            "{path} cannot be read as `{name}`: name an account of this computer other than root"
                        ));
                    }
                }
                Ok(settings.replace_in(original))
            })?;
            println!("Filesystem settings applied; Everywhere service restarted.");
        }
        "-set-server-settings" => {
            let usage = "usage: sudo es -set-server-settings http|etp < lines (key = value, one per line)";
            let prefix = match args.get(1).map(String::as_str) {
                Some(p @ ("http" | "etp")) if args.len() == 2 => p,
                _ => return Err(usage.into()),
            };
            if !everywhere_sys::is_root() {
                return Err(format!("administrator privileges required; {usage}").into());
            }
            // Read from standard input, not the command line, so a password's hash is not in the process list.
            let mut input = String::new();
            io::stdin().take(MAX_SERVER_INPUT as u64 + 1).read_to_string(&mut input)?;
            let lines = server_lines(prefix, &input)?;
            // The server answers as this account (what it shows is what the account could see), so it must exist.
            let passwd = read(Path::new("/etc/passwd"))?;
            if let Some(user) = lines.iter().find_map(|l| l.strip_prefix(&format!("{prefix}-user = ")))
                && !is_account(&passwd, user)
            {
                return Err(format!(
                    "`{user}` is not an account on this computer; the server answers as a local account"
                )
                .into());
            }
            update_files(|original, secrets| {
                let (lines, secrets) = split_password(prefix, original, secrets, &lines)?;
                Ok((replace_server_lines(original, prefix, &lines), secrets))
            })?;
            println!("Server settings applied; Everywhere service restarted.");
        }
        command @ ("-set-exclude-settings" | "-set-store-settings") => {
            let usage = format!(
                "usage: sudo es {command} key... < lines (the keys named replace those lines of the file)"
            );
            if args.len() < 2 {
                return Err(usage.into());
            }
            if !everywhere_sys::is_root() {
                return Err(format!("administrator privileges required; {usage}").into());
            }
            let mut input = String::new();
            io::stdin().take(MAX_SERVER_INPUT as u64 + 1).read_to_string(&mut input)?;
            let keys = &args[1..];
            let excluding = command == "-set-exclude-settings";
            let lines = if excluding { exclude_lines(keys, &input) } else { store_lines(keys, &input) }?;
            update_config(|original| Ok(replace_lines(original, keys, &lines)))?;
            println!(
                "{} settings applied; Everywhere service restarted.",
                if excluding { "Exclusion" } else { "Index" }
            );
        }
        "-rescan" => {
            use everywhere_core::proto::{
                DEFAULT_SOCKET, MAX_RESPONSE, Request, Response, read_frame, write_frame,
            };
            use std::os::unix::net::UnixStream;
            if args.len() > 2 {
                return Err("usage: es -rescan [mount-point]".into());
            }
            let request = args.get(1).map_or(Request::Rescan, |mount| Request::RescanMount {
                mount_point: mount.as_bytes().to_vec(),
            });
            let mut stream = UnixStream::connect(DEFAULT_SOCKET)?;
            stream.set_read_timeout(Some(std::time::Duration::from_secs(10)))?;
            write_frame(&mut stream, &request.encode())?;
            match read_frame(&mut stream, MAX_RESPONSE)?.and_then(|bytes| Response::decode(&bytes)) {
                Some(Response::Done) => println!("Rescan requested."),
                Some(Response::Error(e)) => return Err(e.into()),
                _ => return Err("unexpected rescan response".into()),
            }
        }
        _ => return Ok(false),
    }
    Ok(true)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_settings_of_a_network_mount_are_valid_json() {
        let mut policies = Policies::default();
        for (option, value) in [("include", "yes"), ("read-as", "7up"), ("rescan-seconds", "7200")] {
            policies.set(&format!("volume:/mnt/nas:{option}"), value).unwrap();
        }
        assert_eq!(
            volumes_json(&policies),
            r#""/mnt/nas":{"include":true,"read-as":"7up","rescan-seconds":7200}"#
        );
    }

    #[test]
    fn a_password_hash_goes_to_the_secrets_file_and_the_settings_only_say_one_is_set() {
        let hash = "ab".repeat(32);
        let lines = vec!["http-port = 8080".to_owned(), format!("http-password-sha256 = {hash}")];
        let (kept, secrets) = split_password("http", "", "etp-password-sha256 = cd\n", &lines).unwrap();
        assert_eq!(kept, ["http-port = 8080", "http-password-set = yes"]);
        assert_eq!(secrets, format!("etp-password-sha256 = cd\nhttp-password-sha256 = {hash}\n"));
        // `keep` leaves the hash there is: in the secrets file, or still in the settings file from before.
        let keep = vec!["http-port = 80".to_owned(), "http-password-sha256 = keep".to_owned()];
        let (kept, again) = split_password("http", "", &secrets, &keep).unwrap();
        assert_eq!(
            (kept, again),
            (vec!["http-port = 80".to_owned(), "http-password-set = yes".to_owned()], secrets.clone())
        );
        let old = format!("http-password-sha256 = {hash}\n");
        let (_, moved) = split_password("http", &old, "", &keep).unwrap();
        assert_eq!(moved, format!("http-password-sha256 = {hash}\n"));
        assert!(split_password("http", "", "", &keep).is_err());
        // An empty hash takes it away; the other server's stays; a hash that is not hex is refused.
        let none = vec!["http-password-sha256 = ".to_owned()];
        let (kept, left) = split_password("http", "", &secrets, &none).unwrap();
        assert!(kept.is_empty());
        assert_eq!(left, "etp-password-sha256 = cd\n");
        assert!(split_password("http", "", "", &["http-password-sha256 = xyz".to_owned()]).is_err());
        // The marker is the service's to ignore and the page's to read; it cannot be given from outside.
        assert!(server_lines("http", "http-password-set = yes").is_err());
        let file = replace_server_lines("http-password-set = yes\nhttp-port = 1\n", "http", &kept);
        assert!(!file.contains("password-set"));
    }

    #[test]
    fn exclusion_settings_replace_only_the_named_keys_and_must_parse() {
        let keys: Vec<String> = ["exclude-folder", "exclude-hidden"].map(String::from).to_vec();
        let lines = exclude_lines(
            &keys,
            "exclude-folder = /proc\nexclude-folder = /home/*/.cache\nexclude-hidden = yes\n",
        )
        .unwrap();
        assert_eq!(
            lines,
            ["exclude-folder = /proc", "exclude-folder = /home/*/.cache", "exclude-hidden = yes"]
        );
        let file = "# the limits\nmax-mb = 1\nexclude-folder = /old\nexclude-files = *.log\nexclude-hidden = no # was\n";
        let new = replace_lines(file, &keys, &lines);
        assert!(
            new.contains("max-mb = 1\n")
                && new.contains("exclude-files = *.log\n")
                && new.contains("# the limits")
        );
        assert!(!new.contains("/old") && !new.contains("= no"));
        assert!(new.ends_with("exclude-hidden = yes\n"));
        // No lines: the keys are cleared. A key not named, an unknown key, a relative folder and a comment are refused.
        assert_eq!(replace_lines(file, &keys, &[]), "# the limits\nmax-mb = 1\nexclude-files = *.log\n");
        assert!(exclude_lines(&keys, "exclude-files = *.tmp").is_err());
        assert!(exclude_lines(&["max-mb".to_owned()], "max-mb = 1").is_err());
        assert!(exclude_lines(&keys, "exclude-folder = relative").is_err());
        assert!(exclude_lines(&keys, "exclude-folder = /a # b").is_err());
        assert!(exclude_lines(&keys, "exclude-folder = #a").is_err());
        assert_eq!(exclude_lines(&keys, "exclude-folder = /src/C#").unwrap(), ["exclude-folder = /src/C#"]);
        assert!(exclude_lines(&[], "").is_err());
    }

    #[test]
    fn store_settings_take_the_field_and_fast_sort_keys_only() {
        let keys: Vec<String> = ["index-size", "fast-sort"].map(String::from).to_vec();
        let lines = store_lines(&keys, "index-size = no\nfast-sort = extension\n").unwrap();
        let file = "read-mb = 1\nindex-size = yes\nindex-date-created = no\n";
        assert_eq!(
            replace_lines(file, &keys, &lines),
            "read-mb = 1\nindex-date-created = no\n\nindex-size = no\nfast-sort = extension\n"
        );
        assert!(store_lines(&keys, "index-size = perhaps").is_err());
        assert!(store_lines(&keys, "fast-sort = title").is_err());
        assert!(store_lines(&keys, "index-attributes = no").is_err(), "not named");
        assert!(store_lines(&["read-mb".to_owned()], "read-mb = 1").is_err());
        let list = ["indexed-properties".to_owned()];
        assert_eq!(store_lines(&list, "indexed-properties = Title; Width").unwrap().len(), 1);
        assert!(store_lines(&list, "indexed-properties = Title; Widht").is_err());
        let lists = ["file-list".to_owned()];
        assert_eq!(store_lines(&lists, "file-list = /a/one.efu\nfile-list = /b c/two.txt").unwrap().len(), 2);
        assert!(
            store_lines(&lists, "file-list = one.efu").is_err()
                && store_lines(&lists, "file-list = /a #b").is_err()
        );
        assert!(exclude_lines(&keys, "index-size = no").is_err());
    }

    #[test]
    fn server_settings_replace_only_that_servers_known_lines() {
        let lines =
            server_lines("http", "http-port = 8080\n\n http-enabled=yes \nhttp-password-sha256 = ab12\n")
                .unwrap();
        assert_eq!(lines, ["http-port = 8080", "http-enabled = yes", "http-password-sha256 = ab12"]);
        // Another server's key, an unknown one, a repeat, and values that would break the file are refused.
        for bad in [
            "etp-port = 21",
            "http-evil = 1",
            "read-mb = 1",
            "http-port = 1\nhttp-port = 2",
            "http-user = a#b",
            "http-user = a\u{7}b",
            "no equals sign",
        ] {
            assert!(server_lines("http", bad).is_err(), "{bad:?}");
        }
        assert!(server_lines("http", &"x".repeat(MAX_SERVER_INPUT + 1)).is_err());
        let original = "# limits\nread-mb = 10\nhttp-port = 80   # old\n#http-bind = 0.0.0.0\nhttp-user = old\netp-port = 21\n";
        let new = vec!["http-port = 8080".to_owned(), "http-enabled = no".to_owned()];
        assert_eq!(
            replace_server_lines(original, "http", &new),
            "# limits\nread-mb = 10\nhttp-port = 8080\nhttp-enabled = no\n#http-bind = 0.0.0.0\netp-port = 21\n",
            "in place of the first, the others gone, comments and the other server kept"
        );
        assert_eq!(
            replace_server_lines("read-mb = 10\n", "etp", &new[..1]),
            "read-mb = 10\n\nhttp-port = 8080\n"
        );
        assert_eq!(
            replace_server_lines("http-port = 80\nread-mb = 1\n", "http", &[]),
            "read-mb = 1\n",
            "cleared"
        );
    }

    #[test]
    fn a_server_user_is_a_local_account() {
        let passwd = "root:x:0:0::/root:/bin/sh\nann:x:1000:1000::/home/ann:/bin/sh\n";
        assert!(is_account(passwd, "ann") && is_account(passwd, "root"));
        assert!(!is_account(passwd, "admin") && !is_account(passwd, "an") && !is_account(passwd, ""));
    }

    #[test]
    fn restart_is_fixed_target_and_requires_administrator() {
        assert!(run(&["-restart-service".into(), "other.service".into()]).is_err());
        if !everywhere_sys::is_root() {
            let error = run(&["-restart-service".into()]).unwrap_err().to_string();
            assert!(error.contains("administrator privileges required"));
        }
    }

    #[test]
    fn atomic_updates_keep_permissions_and_leave_foreign_temporary_files_alone() {
        let base = std::env::temp_dir().join(format!("es-index-settings-{}", std::process::id()));
        fs::create_dir_all(&base).unwrap();
        let path = base.join("config");
        fs::write(&path, "original").unwrap();
        fs::set_permissions(&path, fs::Permissions::from_mode(0o600)).unwrap();
        atomic_write(&path, "updated").unwrap();
        assert_eq!(read(&path).unwrap(), "updated");
        assert_eq!(fs::metadata(&path).unwrap().mode() & 0o777, 0o600);
        let collision = base.join(format!(".filesystem-settings-{}", std::process::id()));
        fs::write(&collision, "foreign").unwrap();
        assert!(atomic_write(&path, "replacement").is_err());
        assert_eq!(read(&path).unwrap(), "updated");
        assert_eq!(read(&collision).unwrap(), "foreign");
        let link = base.join("link");
        std::os::unix::fs::symlink(&path, &link).unwrap();
        assert!(trusted(&link, false).is_err());
        fs::remove_dir_all(base).unwrap();
    }

    #[test]
    fn all_assignments_validate_before_any_write() {
        let original = "http-password-sha256=private\nfs.ext4.monitor=no\n";
        let p = assignments(original, &["zfs.include=no".into(), "btrfs.scan-method=walk".into()]).unwrap();
        assert!(!p.get("zfs").include && !p.get("ext4").monitor);
        assert!(p.replace_in(original).contains("http-password-sha256=private\n"));
        for args in [
            vec![],
            vec!["zfs.include=no".into(), "ext4.typo=yes".into()],
            vec!["zfs.rescan-seconds=86401".into()],
        ] {
            assert!(assignments(original, &args).is_err());
        }
        assert!(trusted(Path::new("/tmp"), true).is_err());
    }
}
