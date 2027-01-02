---
id: 469
title: Windows: the service follows no link when it looks up a changed path
status: done
area: security
platform: windows
opened: 2026-12-31
unconfirmed:
  - windows: a service started again while the window asks for changes
closed: 2027-01-02
---

In the Service mode the service asks the disk what is at each path the USN journal names. It did so by path: an account could turn a folder of its own into a junction between the change and the look, and the service read through it with its own rights. What that gives away is small (names on other volumes, wrong entries in the index, a visit to a server), and it takes an account on the computer. Found by reading the code. Version 1.0.0 has it.

Also: a moved folder with too much in it for one answer was read again up to 16 times before the drive was read as a whole.

## Done

Paths are opened from the root of the drive, and a link anywhere in one is refused (`everywhere-sys`, `windows_beneath.rs`). What is in a new folder is read from its handle. A folder too large for an answer is given up at once. The test `the_service_looks_at_what_changed_and_follows_no_link` swaps a folder for a junction between the change and the look.
