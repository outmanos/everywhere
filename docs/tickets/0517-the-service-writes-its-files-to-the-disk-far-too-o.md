---
id: 517
title: The service writes its files to the disk far too often
status: done
area: service
platform: all
opened: 2027-01-02
priority: high
closed: 2027-01-02
---

Every file the service keeps is written whole, and something on a drive changes all day. In 1.0.1:

| File | Linux | Windows |
|---|---|---|
| The index | every 5 minutes | every 30 minutes |
| The index journal (64 MB at the most) | every 5 minutes | every minute |
| Properties of files | every 5 minutes | every 10 seconds |
| Hashes | every 5 minutes | |

An index of five million entries is about 400 MB: over 100 GB a day on Linux, 19 GB on Windows. Everything writes its
database once a day and when it ends, as its settings have it.

Now each file is written as often as makes a gigabyte a day, once a day at the least, and when the service or the window
ends. What a crash loses by that is read from the drives again (the index, properties, hashes) or is history (the journal).

Reads on Linux (a PC with 1.1 million entries): at rest the service uses 20 ms of a processor in 15 seconds, with four files
changed a second 30 ms. Properties are read once for each media file, document and program and again when it changed: 1.5 KB
of a library, 50 KB of an mp3, 200 KB of a PDF, about 40 MB for all of that PC. Everything reads none until it is asked to
index them. That reading now gives way to other programs on Linux too, as it did on Windows.

Beside Everything on Windows (both at the same time, 1,060,000 entries on one NTFS drive, folders read one by one; one run; only
the new version was measured, the table above is from the code):

| | Everywhere reads | writes | Everything and its service read | write |
|---|---|---|---|---|
| The first minute, with the first scan | 164 MB | 93 MB (the index) | 1,060 MB | 97 MB, which is its service handing over the list |
| The first reading of properties, about 11 minutes | 338 MB | 54 MB (once, at its end) | under 1 MB | under 1 MB |
| 10 minutes at rest after it | 0 | 0.2 MB | under 1 MB | under 1 MB |
| 10 minutes with four files written and deleted a second | 0 | 1.9 MB (the journal) | about 1 MB | about 1 MB |

So nothing is read at rest or for changes. What stays above Everything is the first reading of properties, which Everything does
only when it is asked to index them, and the journal, which is written again as a whole every five minutes while files change.


## Done when

Reads and writes of both programs, at rest and while files change, are written down here side by side, and ours are no
more than Everything's or the ticket says what for.
