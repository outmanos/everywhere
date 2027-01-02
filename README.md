<p align="center"><img src="gui/resources/everywhere-gradient.svg" alt="" width="128"></p>

<h1 align="center">Everywhere</h1>

<p align="center">Instant file name search for Linux, in the spirit of <a href="https://www.voidtools.com/">voidtools Everything</a>.</p>

<p align="center">
  <a href="https://github.com/outmanos/everywhere/releases/latest"><img src="https://img.shields.io/github/v/release/outmanos/everywhere.svg?color=1558d6" alt="release"></a>
  <a href="https://github.com/outmanos/everywhere/actions/workflows/ci.yml"><img src="https://github.com/outmanos/everywhere/actions/workflows/ci.yml/badge.svg?branch=main" alt="CI"></a>
  <a href="https://github.com/outmanos/everywhere/actions/workflows/packages.yml"><img src="https://github.com/outmanos/everywhere/actions/workflows/packages.yml/badge.svg" alt="Packages"></a>
  <a href="LICENSE"><img src="https://img.shields.io/github/license/outmanos/everywhere.svg" alt="license"></a>
</p>

<p align="center">
  <a href="https://github.com/outmanos/everywhere/releases/latest"><img src="https://img.shields.io/badge/Linux-deb,_rpm,_tar.gz-1558d6" alt="Linux deb, rpm, tar.gz"></a>
  <a href="#arch-based-systems"><img src="https://img.shields.io/badge/Arch-package-1558d6" alt="Arch, CachyOS, Manjaro"></a>
  <a href="https://github.com/outmanos/everywhere/releases/latest"><img src="https://img.shields.io/badge/Windows-installer_(beta)-1558d6" alt="Windows installer, beta"></a>
</p>

<p align="center"><img src="docs/screenshot.png" alt="The Everywhere window with the results for &quot;aurora&quot;, half in the dark theme and half in the light one"></p>

Everywhere keeps an index of every local file system and answers searches as you type. It uses Everything's search language, so you can use the queries, command line switches and keyboard shortcuts you're already familiar with.

> **This is early software!** It works and it's well-tested, but it definitely needs your input if I missed anything.
>
>Nearly all of Everything's features that make sense to have on Linux are present. This [Parity page](https://github.com/outmanos/everywhere/wiki/Parity) in the wiki lists what is done and what isn't.
>
>There is a Windows version, but it is in beta (see [Status](#status)). Please read the [Disclaimer](#disclaimer).
>
> For extended documentation, please check the [wiki](https://github.com/outmanos/everywhere/wiki). Future dev plans are in the [roadmap](ROADMAP.md).

## Install

Download the latest version from the [releases page](https://github.com/outmanos/everywhere/releases).

### Arch-based systems

On Arch, CachyOS and Manjaro, this installs the latest release as a package:

```bash
cd "$(mktemp -d)" && curl -fsSLO https://github.com/outmanos/everywhere/releases/latest/download/PKGBUILD && makepkg -si
```

Then start the service:

```bash
sudo systemctl enable --now everywhere
```

**To update:** run the first command again, then `sudo systemctl restart everywhere`.

**Prefer to build it yourself?** See [Arch package](DEVELOPMENT.md#arch-package).

**Why isn't it on the AUR?** It's meant to be, but the AUR [isn't accepting new accounts right now](https://aur.archlinux.org/register) after a wave of malicious packages, so new developers can't publish there.

### Other Linux distributions

There's a `.deb`, an `.rpm` and a tarball. You can also [build from source](DEVELOPMENT.md#build-from-source).

### Windows

Download the installer from the [releases page](https://github.com/outmanos/everywhere/releases).

The installer asks how you want to index your files. The recommended way is the **Everywhere Service**, which starts with Windows while the app runs as your normal user. Like Everything's service, it lists file names from the whole computer, including folders your account can't open. [More about the Windows options](https://github.com/outmanos/everywhere/wiki/Installing#windows-beta)

## Use

Open the GUI app, or search from the terminal with `es`:

```bash
everywhere -s "ext:rs"                      # open the window with a search
es -n 10 some text                          # show the first 10 matches
es -matching-lines 'ext:txt content:needle' # search inside files and show matching lines
es -json 'size:>100mb'                      # files over 100 MB, as JSON
```

Searches work the same way they do in Everything, so [Everything's search syntax guide](https://www.voidtools.com/support/everything/searching/) applies here too. Run `es --help` to see all the options.

## How it works

Everywhere reads the names, sizes and dates of your files once, keeps them in memory and answers every search from there. After that it only follows what changes.

### On Linux

- **Reading:** the kernel lists folders the same way on every file system, but going through millions of them one by one is slow. So Everywhere reads the file tables of **ext2/3/4, btrfs, XFS, NTFS, FAT and exFAT** straight from the drive, without writing to it. On other local file systems, such as ZFS or F2FS, it goes through the folders instead: the first index takes longer, and searching is just as fast.
- **Following changes:** the kernel reports what is created, renamed or deleted (`fanotify`), so there's no nightly scan. File systems that can't report everything, such as ZFS, are also read again every few minutes.
- **Permissions:** one service keeps the index for everyone on the computer, and each account only sees the names it's allowed to list.

### On Windows

- **Reading:** with the service or as an administrator, Everywhere reads the file table of each **NTFS** drive directly, like Everything does. Without those rights, it goes through the folders your account can open.
- **Following changes:** it follows the change journal that NTFS keeps. Without those rights, Windows reports the changes in the folders it watches.
- **Permissions:** with the service or as an administrator, the list has every name on the drive, including folders your account can't open.

The wiki has the [details and limits for each file system](https://github.com/outmanos/everywhere/wiki/File-systems).

## Coming from Everything?

Your habits will mostly carry over: the search language, `es` switches, keyboard shortcuts and command line options follow Everything's.

You can bring your setup too: **File → Import Everything Settings** reads your settings, shortcuts, filters, bookmarks, history and tabs. You pick what you want before anything changes. File lists (`.efu`) open with **File → Open File List**.

[How to move from Everything](https://github.com/outmanos/everywhere/wiki/Coming-from-Everything) explains it step by step.

## Status

- **Linux** is the main platform and gets tested day to day. The app is mostly tested on KDE Plasma (Wayland), so it may look or behave differently on other desktops.
- **Windows** is in beta. It reads NTFS drives directly and follows their change journal, when installed with the service or run as an administrator. Otherwise it goes through the folders your account can open.
- **Matching Everything:** the [Parity page](https://github.com/outmanos/everywhere/wiki/Parity) tracks every feature. Something only counts as done once a test or a person has checked it, and it works on Linux.
- **Still missing:** reading `Everything.db` directly, and translations checked by fluent speakers. See the [roadmap](ROADMAP.md) for what's planned.

## Translations

Pick your language under **Tools → Options → General → Language**. The translations were drafted with AI so that everyone can use Everywhere in their own language, and they need fluent speakers to get them right. If that's you, please see [how to help with translations](CONTRIBUTING.md#translations).

## Contributing

Bug reports, ideas, code, documentation and translations are all welcome. Start with the [contribution guide](CONTRIBUTING.md) and [code of conduct](CODE_OF_CONDUCT.md), or open an [issue](https://github.com/outmanos/everywhere/issues). To build and test Everywhere, see [Development](DEVELOPMENT.md).

## Disclaimer

This is the first project I started from scratch with the help of AI. Effectively "vibecoded". Although I've been a developer professionally for about a decade, I don't have professional experience with Rust. So please keep that in mind while using this piece of software.

## Acknowledgements

Everywhere is an independent, clean-room project inspired by [Everything](https://www.voidtools.com/), created by David Carpenter at voidtools. It contains no Everything code and is not affiliated with or endorsed by voidtools. "Everything" is voidtools' name for its product; Everywhere uses it only to say what it is compatible with. Thank you to voidtools for a tool that set the bar.

## License

Everywhere is free software under the [GNU GPL](LICENSE), version 3 or later.
