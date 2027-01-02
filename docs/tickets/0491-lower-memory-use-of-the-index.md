---
id: 491
title: Lower memory use of the index
status: open
area: search
platform: all
opened: 2026-12-31
priority: medium
---

Measure what each part of the index takes with millions of files, and keep what is used seldom in less room.

## Done when

The numbers before and after are written down here.

## Numbers

Bytes an entry, before and after names are kept once where folding does not change them, sizes in four bytes, dates as
differences within groups of 64, and attributes, permissions, access lists and recent changes by pages
(`everywhere-dev parts <db>`):

| Index | Before | After |
|---|---|---|
| 5,000,000 made-up names, all dates 0 | 103.9 | 42.0 |
| 508,975 entries of a Linux system, real dates | not measured | 63 |

Beside that the sizes of folders take 4 instead of 8, and finding by path about 5 instead of 6 to 12. The order by name still
takes 8, and each fast sort 4. Searches take the same time but for dates (`dm:`, 509,000 entries: 1.3 to 1.8 ms before, 3.1 to
3.3 after); loading 5,000,000 entries takes 455 ms instead of 284. Orders nobody sorted by for five minutes are let go.
