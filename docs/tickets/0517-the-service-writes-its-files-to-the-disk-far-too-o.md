---
id: 517
title: The service writes its files to the disk far too often
status: open
area: service
platform: all
opened: 2027-01-02
priority: high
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

To look at still: the reads beside Everything on Windows.

## Done when

Reads and writes of both programs, at rest and while files change, are written down here side by side, and ours are no
more than Everything's or the ticket says what for.
