---
id: 480
title: Dropping files on a row as Everything does
status: open
area: window
platform: all
opened: 2027-01-02
priority: high
---

What Everything does:

- In the list only the Path cell takes files. Over the other cells the pointer is the system's own "not allowed" sign.
- The pointer names the folder: "Copy to foo", "Move to foo".
- The whole row is lightly highlighted, besides the cell.
- Among the thumbnails a folder always takes files.

On Windows the folder's own drop target decides, as in Explorer: the same volume moves, another copies, Ctrl and Shift say otherwise. Nothing of that is decided here. On Linux no system call answers that, so Everywhere goes by the drives the files are on.

## Done when

On Windows a drop on a folder does what the same drop in Explorer does, with its text at the pointer; the list and the thumbnails take files only where Everything does.
