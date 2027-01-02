---
id: 468
title: Faster: listing every match with es, contents, and broad searches
status: open
area: search
platform: all
opened: 2026-12-31
priority: medium
---

Where others are faster, by the published benchmarks:

- `es` with tens of thousands of matches: almost 90% of the time goes into sending and printing rows. Send only the columns that are printed, fetch the next page while the last one is printed, and make a folder's path once, not for each file.
- `content:` in files that are in memory: ripgrep is about 2.4 times faster.
- Windows, the first 100 rows of a broad search (one letter, a common word): Everything is faster. Measure again before any work.

The benchmark stays the same meanwhile.

## Done when

Each of the three has been profiled, and is faster or has the reason written down. The numbers are measured again with a released version, whichever way they come out.
