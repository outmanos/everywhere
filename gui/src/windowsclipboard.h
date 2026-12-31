#pragma once

#include <QtGlobal>

#ifdef Q_OS_WIN

#include <QString>
#include <QStringList>

// Puts a file selection on the Windows clipboard the way Explorer does, so every program that can
// paste files (Explorer included) handles it natively: its own copy engine, its own " - Copy" names,
// its own move handling, its own confirmation UI.
namespace WindowsClipboard {
bool copyFiles(const QStringList &paths, bool move, QString *error);
// True when the Windows clipboard currently holds a cut (move) file selection.
bool isCutSelection();
}  // namespace WindowsClipboard

#endif
