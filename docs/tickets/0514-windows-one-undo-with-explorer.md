---
id: 514
title: Windows: one Undo with Explorer
status: open
area: window
platform: windows
opened: 2027-01-02
priority: high
---

Everywhere keeps its own list of steps. What a folder takes by a drop (ticket 480) is done by Windows and is not in it: Undo then reverses an older step of Everywhere instead.

Wanted is the history Windows keeps, as in Everything: Undo in either program reverses the newest step, whichever program made it. First to find out: whether a program can ask for that undo, and whether renames, moves, copies and deletes made here get into that history. If not, a drop goes into Everywhere's own list.

## Done when

A file dropped from Explorer on a folder here, or renamed, moved or deleted here, comes back by Undo in Everywhere and in Explorer, tried on a real screen; and Undo never reverses an older step in place of the newest.
