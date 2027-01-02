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

## Done when

Every step of typing and deleting `E: foo` shows its results as fast as Everything on the same index, without a question or a
progress bar; the service takes no more memory than Everything on the same drives, or the ticket says what the rest is and
why it stays; both measured beside Everything on Windows, before and after.
