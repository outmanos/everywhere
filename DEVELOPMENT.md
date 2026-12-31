# Development

How to build Everywhere, check a change, and find your way around the code. To send a change, see the [contribution guide](CONTRIBUTING.md).

## Build from source

You'll need:

- Rust (the exact version is pinned in `rust-toolchain.toml`)
- Qt 6 with the widgets and network modules
- `qmake6`

Then, from the project folder:

```bash
# 1. Build the service, es and the dev tools
cargo build --release

# 2. Build the GUI
mkdir -p target/gui && cd target/gui && qmake6 ../../gui/everywhere-gui.pro && make && cd ../..

# 3. Install and start the service
sudo packaging/linux/install.sh
```

This puts `everywhere`, `es` and `everywhered` in `/usr/local/bin`, creates a service account, and adds and starts a `systemd` unit called `everywhere.service`. The first index takes a moment.

**On KDE:** if you also have the KDecoration3, CoreAddons and ColorScheme development packages, the build adds an optional module that makes the integrated title bar match your window decoration theme. Without them, you get Qt's own icons.

**To uninstall:** run `sudo packaging/linux/uninstall.sh`. It removes everything this installer added.

### Windows

You'll need:

- Rust, with one of these for linking: the "Desktop development with C++" part of the Visual Studio Build Tools (Rust's default on Windows), or the `x86_64-pc-windows-gnu` toolchain, which uses MinGW
- Qt 6.9.1 for MinGW and its MinGW 13.1 compiler, both from the Qt installer. The script expects them in `C:\Qt`; `-Qt` and `-MinGw` take other folders.

Then, from the project folder:

```powershell
powershell -ExecutionPolicy Bypass -File tools/windows-dev.ps1
```

This builds everything, puts it in `target\stage-dev` and starts it in the tray.

With the Visual Studio tools, `everywhered.exe` and `es.exe` need Microsoft's C++ runtime (`VCRUNTIME140.dll`) to run. If you copy them to a PC without it, set `RUSTFLAGS` to `-C target-feature=+crt-static` before building, which puts it inside the programs.

### Arch package

This builds a package from the code and installs it with `pacman`:

```bash
git clone https://github.com/outmanos/everywhere.git && cd everywhere/packaging/arch && makepkg -si -p PKGBUILD-git && sudo systemctl enable --now everywhere
```

You need `git` and `base-devel`; `makepkg` offers to install the rest. To update, run `git pull && makepkg -si -p PKGBUILD-git` in `everywhere/packaging/arch`, then `sudo systemctl restart everywhere`.

### Other packages

The [package workflow](.github/workflows/packages.yml) builds the Arch package, the `.deb`, the `.rpm`, the tarball and the Windows installer. Pushing a version tag publishes them as a release.

## Checks

Before sending a change, run:

```bash
cargo fmt --check
cargo clippy --workspace --all-targets -- -D warnings
cargo test --workspace
target/gui/everywhere --selftest                        # needs the installed service
QT_QPA_PLATFORM=offscreen target/gui/everywhere --windowtest
```

The file system image tests also need `mkfs.btrfs`, `mkfs.xfs`, `mke2fs`, `mkfs.vfat`, `mtools` and `ffmpeg`.

On Windows, run the folder smoke test from PowerShell 7 as a standard user. Point it at the folder that holds the built GUI, backend, CLI and Qt files:

```powershell
pwsh -File ci/windows-folder-smoke.ps1 -BinaryDirectory stage
```

## Project layout

| Folder | What's in it |
|---|---|
| `crates/everywhere-core` | Index, search engine, query language, file system readers |
| `crates/everywhered` | The service |
| `crates/es` | The command line client |
| `crates/everywhere-sys` | Platform glue |
| `crates/everywhere-dev` | Development tools |
| `gui/` | The Qt 6 app and its tests |
| `packaging/linux/` | Installer, systemd unit, desktop files |
| `tools/bench/` | [Speed measurements](tools/bench/README.md) against other programs, and their results |

## Architecture

- **Service (`everywhered`):** builds the index and follows changes live with fanotify. It reads btrfs, ext4, XFS, FAT, exFAT and NTFS directly. A generic file walker handles everything else (including NTFS mounted read-only) and acts as the fallback. The service runs as its own unprivileged user, and only shows you what your account could open.
- **App (`everywhere`, Qt 6):** tabs and split view (drag tabs around, or files between panes), filters, bookmarks, a preview pane, configurable columns, thumbnails, search and run history, and Everything's command line options.
- **Command line (`es`):** Everything's command line client, with the same switches and output formats.
- **Search language:** Everything's syntax, including regular expressions, dates, sizes, attributes, duplicates, folder contents, `content:` search, and tags and dimensions read from media files.
- **[Content search](https://github.com/outmanos/everywhere/wiki/Content-search):** `content:` queries go through the service. Matching lines show in the preview pane and with `es -matching-lines`.
- **[ETP client](https://github.com/outmanos/everywhere/wiki/ETP-client):** connect to an ETP/FTP server from the Tools menu.
- **Web search page (optional):** off by default, with a single account. It only searches and never sends files. See `packaging/linux/everywhered.conf`.
