//! Prints file system change events with resolved paths. Run as root:
//! `fanotify_probe <mount point> [more mount points of the same file system...]`

#[cfg(target_os = "linux")]
fn main() -> std::io::Result<()> {
    use everywhere_sys::{Fanotify, open_handle, path_of};
    let mounts: Vec<String> = std::env::args().skip(1).collect();
    let mut fan = Fanotify::new()?;
    let mut dirs = Vec::new();
    for m in &mounts {
        println!("watch {m}: {:?}", fan.watch_filesystem(std::path::Path::new(m)));
        dirs.push((m.clone(), std::fs::File::open(m)?));
    }
    loop {
        for e in fan.read_events()? {
            let name = String::from_utf8_lossy(&e.name).into_owned();
            let resolved: Vec<String> = dirs
                .iter()
                .map(|(m, f)| match open_handle(f, &e.dir_handle).and_then(|d| path_of(&d)) {
                    Ok(p) => format!("via {m}: {}", p.display()),
                    Err(err) => format!("via {m}: {err}"),
                })
                .collect();
            println!("mask {:#x} fsid {:02x?} name {name:?} | {}", e.mask, e.fsid, resolved.join(" | "));
        }
    }
}

#[cfg(not(target_os = "linux"))]
fn main() {}
