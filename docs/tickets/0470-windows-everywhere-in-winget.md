---
id: 470
title: Windows: Everywhere in winget
status: open
area: release
platform: windows
opened: 2026-12-31
priority: medium
---

winget takes a manifest in microsoft/winget-pkgs with the address and the SHA-256 of the installer of a release. Inno Setup is known to it, silent installing included. `winget upgrade` then updates Everywhere without a download by hand.

## Done when

`winget install` and `winget upgrade` work on a clean computer, with the service too, and the release workflow says how the manifest is made.
