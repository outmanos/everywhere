//! The Everywhere service.
//!
//! Indexes every mounted volume, keeps the index current from file system
//! events, and answers queries on a Unix socket. Each answer is filtered by who
//! is asking: a caller gets only entries inside directories they can list.
//!
//! It starts as root, does the few things that need root (opening the disks,
//! placing the watches, a private mount of each btrfs top level, binding the
//! socket), and then gives root up for good before it reads a single byte from a
//! disk. From then on it runs as an ordinary service user whose one remaining
//! power is to look up and read any file, which matching events to paths needs.
//!
//! The index is kept in the state directory. A restart loads it and answers from
//! it at once, then rescans in the background and swaps the fresh index in,
//! replaying the changes that arrived meanwhile. The same rescan runs when the
//! kernel reports it dropped events.
//!
//! `everywhered [--socket PATH] [--state DIR] [--user NAME]`
//!
//! `--user` names the account to switch to (default `everywhere`). `--user root`
//! keeps root, for development only.

#[cfg(not(any(target_os = "linux", windows)))]
fn main() {
    eprintln!("everywhered: only Linux is supported so far");
    std::process::exit(1);
}

#[cfg(any(windows, test))]
mod local;
#[cfg(any(windows, test))]
mod netindex;
#[cfg(any(windows, test))]
mod standalone;

#[cfg(any(target_os = "linux", windows))]
mod clients;
#[cfg(any(target_os = "linux", windows))]
mod download;
#[cfg(any(target_os = "linux", windows))]
mod etp;
#[cfg(any(target_os = "linux", windows))]
mod further;
#[cfg(any(target_os = "linux", windows))]
mod http;
#[cfg(any(target_os = "linux", windows))]
mod serverlog;

#[cfg(windows)]
mod usn;
#[cfg(windows)]
mod windows_index;
#[cfg(windows)]
mod windows_watch;

#[cfg(windows)]
fn main() -> std::process::ExitCode {
    let mut args = std::env::args_os().skip(1);
    let result = match args.next().and_then(|arg| arg.into_string().ok()).as_deref() {
        Some("--service") if args.next().is_none() => windows_index::service(),
        Some("--install-service") if args.next().is_none() => everywhere_sys::install_index_service(),
        Some("--uninstall-service") if args.next().is_none() => everywhere_sys::uninstall_index_service(),
        Some("--usn-journal") => usn::command(args),
        Some("--index-as-admin") => match args.next().and_then(|arg| arg.into_string().ok()) {
            Some(pipe) if args.next().is_none() => windows_index::helper(&pipe),
            _ => Err(std::io::Error::new(std::io::ErrorKind::InvalidInput, "expected an indexing pipe name")),
        },
        Some(mode) => {
            // Names sort by Windows' own weights, as in Everything.
            everywhere_core::set_char_weights(&everywhere_sys::sort_weights, &everywhere_sys::fold_digits);
            standalone::run(mode, args)
        }
        None => Err(std::io::Error::new(std::io::ErrorKind::InvalidInput, "choose an indexing mode")),
    };
    match result {
        Ok(()) => std::process::ExitCode::SUCCESS,
        Err(error) => {
            eprintln!("everywhered: {error}");
            std::process::ExitCode::FAILURE
        }
    }
}

#[cfg(target_os = "linux")]
fn main() -> std::process::ExitCode {
    let args: Vec<String> = std::env::args_os().skip(1).map(|a| a.to_string_lossy().into_owned()).collect();
    let done = match args.split_first() {
        Some((first, rest)) if first == mountreader::ARGUMENT => mountreader::main(rest),
        _ => service::run(),
    };
    match done {
        Ok(()) => std::process::ExitCode::SUCCESS,
        Err(e) => {
            eprintln!("everywhered: {e}");
            std::process::ExitCode::FAILURE
        }
    }
}

#[cfg(target_os = "linux")]
mod accounts;
#[cfg(target_os = "linux")]
mod facts;
#[cfg(target_os = "linux")]
mod indexlists;
#[cfg(target_os = "linux")]
mod mimetypes;
#[cfg(target_os = "linux")]
mod mountreader;

#[cfg(target_os = "linux")]
mod service;
