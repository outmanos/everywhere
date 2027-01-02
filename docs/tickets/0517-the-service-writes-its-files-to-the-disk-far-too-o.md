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

To look at still: what is read, at rest and while files change, beside Everything on Windows.

## Done when

Reads and writes of both programs, at rest and while files change, are written down here side by side, and ours are no
more than Everything's or the ticket says what for.
