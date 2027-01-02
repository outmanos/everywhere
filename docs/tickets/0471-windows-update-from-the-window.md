---
id: 471
title: Windows: update from the window
status: open
area: release
platform: windows
opened: 2026-12-31
priority: medium
---

"Check for updates on startup" only says that there is a newer release. Missing: a button that downloads the installer and runs it. It should not run what it cannot check, so it wants signed releases first. With winget (ticket 470) it may not be needed.

## Done when

A newer version is installed from the window with one click after its signature was checked, or it is decided that winget is enough.
