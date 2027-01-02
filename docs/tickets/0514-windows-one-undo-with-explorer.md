---
id: 514
title: Windows: one Undo with Explorer
status: open
area: window
platform: windows
opened: 2027-01-02
priority: high
---

Everywhere keeps its own list of steps. Since 2027-01-02 a drop that Windows carried out is in it too, so Undo takes back the newest step made in Everywhere. What was done in Explorer alone is not in it, and a rename or move made here cannot be undone in Explorer.

Wanted is the history Windows keeps, as in Everything: Undo in either program reverses the newest step, whichever program made it. Tried on Windows 11:

- A program can read and trigger the next step: the item "undo" in the background menu of a folder view it opens hidden (`IExplorerBrowser`). By the verb's name it fails, by the number of the item it works. The item tells the kind and the file's name, not its path, in the language of Windows.
- What `IFileOperation` does with `FOFX_ADDUNDORECORD` and `FOF_ALLOWUNDO` is in the history, in the right order with the steps of Explorer. Drops and deletes are in it already; renames, moves and copies made here would have to be done that way.
- Undoing a move replaces, without a question, a newer file that took the old name. Undoing a copy removes it even if it was worked on since (to the Recycle Bin). When a moved file is no longer there, the whole history is lost.

So Everywhere has to look first whether the old place is free, which it can only do for steps whose paths it knows.

## Done when

A file dropped from Explorer on a folder here, or renamed, moved or deleted here, comes back by Undo in Everywhere and in Explorer, tried on a real screen; and Undo never reverses an older step in place of the newest.
