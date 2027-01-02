#pragma once

#include <QtGlobal>

#ifdef Q_OS_WIN

#include <Qt>
#include <QString>
#include <QStringList>

#include <optional>

class QDropEvent;

// Puts a file selection on the Windows clipboard the way Explorer does, so every program that can
// paste files (Explorer included) handles it natively: its own copy engine, its own " - Copy" names,
// its own move handling, its own confirmation UI.
namespace WindowsClipboard {
bool copyFiles(const QStringList &paths, bool move, QString *error);
// True when the Windows clipboard currently holds a cut (move) file selection.
bool isCutSelection();
// Drags files as Explorer does, until they are dropped: the picture of them is the shell's, which also says what a drop
// would do. False when the shell cannot have them all (a path it does not know); nothing was dragged then.
bool dragFiles(quintptr window, const QStringList &paths, Qt::DropActions actions);
// Files are dragged over a folder of ours: what the folder itself, the system's, would do with them, which also says so at
// the pointer. `preferred` is what a drop without a key does: 0 moves, 1 copies, 2 is the folder's choice. Nothing when the
// system has no such folder, or what is dragged is not its own.
std::optional<Qt::DropAction> folderOver(quintptr window, const QDropEvent &event, const QString &folder, int preferred);
void folderLeave();
// And what it did with them. `meant` is what it said before that it would do, nothing when a menu asked: it can go on after
// this, and says of a move within a drive that it did nothing, as there is nothing left to do for where they came from.
struct Dropped { Qt::DropAction done, meant; };
std::optional<Dropped> folderDrop(quintptr window, const QDropEvent &event, const QString &folder, int preferred);
}  // namespace WindowsClipboard

#endif
