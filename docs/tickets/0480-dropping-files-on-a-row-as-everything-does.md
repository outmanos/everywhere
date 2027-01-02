---
id: 480
title: Dropping files on a row as Everything does
status: done
area: window
platform: all
opened: 2027-01-02
closed: 2027-01-02
---

What Everything does:

- In the list a folder's row takes files into it, without a key. With Ctrl (copy) or Shift (move) a Path cell takes them into the folder it names. Over the other cells the pointer is the system's own "not allowed" sign.
- The pointer names the folder: "Copy to foo", "Move to foo".
- The whole row is lightly highlighted, besides the cell.
- Among the thumbnails a folder always takes files.

On Windows the folder's own drop target decides, as in Explorer: the same volume moves, another copies, Ctrl and Shift say otherwise. Nothing of that is decided here. On Linux no system call answers that, so Everywhere goes by the drives the files are on.

## Done

On Windows the folder's own drop target decides and writes the text at the pointer; Options > Results > Dragging files still says what a drop without a key does. On Linux the rule by drives stays. The Path cell, the marked row and the thumbnails are the same on both. Tried on a real Windows screen from two drives, with Ctrl, Shift and the right button, with 20 files, and with each choice of the option: every file was where it belonged.
