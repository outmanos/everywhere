# Roadmap

Where Everywhere is heading. This is a direction, not a promise: items move as people ask for things and as time allows. The [Parity page](https://github.com/outmanos/everywhere/wiki/Parity) in the wiki lists every Everything feature and whether Everywhere has it.

## Now

- Close the few gaps left in the Parity list, and keep comparing the answers with Everything's own.
- Check the GUI on more desktops. It is mostly tested on KDE Plasma (Wayland); GNOME, other compositors and X11 need real test passes.

## Next

- Read an `Everything.db` directly, so an Everything user can move over without exporting a file list first.
- Have the drafted translations checked by fluent speakers. Every language can be chosen in Options.
- Validate installer modes, UAC, and cross-user ACL isolation on native Windows. Add fast NTFS and USN journal indexing with caller-specific permission checks.
- Package managers: the AUR once it takes new accounts again, and winget on Windows, so that updates come with the rest of the system. Until then the packages are on the releases page. Flathub and Snap are not planned: their sandbox does not let the service read the drives.
- Make searches inside files faster. `ripgrep` is still well ahead there (see the [methodology](https://everywhere.outmanos.com/benchmarks.html)).
- Content search extras: full-context highlighting, paging past the excerpt limits and previews of remote files.

## Later, if asked for

- More content search features (smart case, more encodings, compressed files), if a real need shows up.
- A GNOME-specific look for the experimental title bar mode.

## Ideas welcome

Open an issue with what you miss from Everything, or from your file manager.
