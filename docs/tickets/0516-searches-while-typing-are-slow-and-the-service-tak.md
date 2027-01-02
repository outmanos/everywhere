---
id: 516
title: Searches while typing are slow, and the service takes three times Everything's memory
status: open
area: search
platform: windows
opened: 2027-01-02
priority: high
---

On a large Windows index, with the drives indexed and nothing else going on (1.0.1):

- Typing `E: foo` quickly and pressing Backspace sometimes brings up "Cancel current query?". Typing must never ask: the new
  search takes the place of the running one.
- The progress bar shows for searches that Everything answers at once.
- `everywhered` takes 2.5 GB of memory where Everything takes 800 MB for the same drives.

To find out first: what each search of such a typing takes, in the service and in the window (`E:` alone, `E: f`, and back);
whether a search that was replaced goes on running; what the memory is made of after the start, after an hour and after
searches and sorts.

Measured on Windows with 1,060,000 entries (one NTFS drive, folders read one by one), medians of three runs:

| Key to the right list | 1.0.1 and after it | now | Everything |
|---|---|---|---|
| each step of `C: foo` | 56 to 139 ms | 26 to 39 ms | 24 to 54 ms |
| each step of `foo` | 84 to 99 ms | 22 to 37 ms | 28 to 42 ms |

| Private memory | before | now | Everything |
|---|---|---|---|
| a minute after the start | 191 MB | 132 MB | 90 MB |
| after typing | 234 MB | 125 MB | 93 MB |
| after sorting by every column, 7 minutes later | 236 MB | 139 MB | 107 MB |
| highest in the first scan | 349 MB | 246 MB | 154 MB |
| highest in a rescan | 706 MB | 460 MB | 157 MB |

Most of the time was a wait before each search. No progress bar, empty list or question came up in either program.

About 40 MB of ours are the properties of 92,000 files, which Everything does not read by default.

Since those numbers: a scan packs what it has read until the index is made of it and frees it folder by folder (half a million
files: 69 MB at the highest instead of 105), and the store of properties keeps the path of a folder once (161 bytes for a file).

## Done when

Every step of typing and deleting `E: foo` shows its results as fast as Everything on the same index, without a question or a
progress bar; the service takes no more memory than Everything on the same drives, or the ticket says what the rest is and
why it stays; both measured beside Everything on Windows, before and after.
