#pragma once

#include <QtGlobal>

#ifdef Q_OS_WIN

#include <QList>
#include <QPoint>
#include <QStringList>

#include <functional>

class QAction;
class QWidget;

// The Windows context menu of files and folders (what Explorer shows, its "Show more options" menu on Windows 11), with
// the window's own items put directly under its Open, as Everything does.
namespace ShellMenu {
// Shows the menu for `paths` at `global` and runs what is chosen: a shell verb, or one of `ours` (triggered). Windows only
// offers Rename and leaves the renaming to the program: that is `rename`. False when Windows gives no menu for them (not
// found, or very many in different folders), and nothing was shown.
bool exec(QWidget *owner, const QStringList &paths, const QList<QAction *> &ours, const QPoint &global, bool extended, const std::function<void()> &rename);
// For tests, which cannot look into a menu of Windows: the window draws its own while this is set.
inline bool off = false;
inline QStringList asked;  // then: the files Properties was asked for
// Whether that menu has an Open of its own. It has none for files together with folders of other places.
bool opens(const QStringList &paths);
// Opens Windows' Properties sheet for `paths` (one sheet for them all, as Explorer's Alt+Enter), in any folders.
// False when they are not all found on this machine, and nothing was shown.
bool properties(const QStringList &paths);
// The texts of that menu, top level, separators as empty strings, without showing it (for tests).
QStringList texts(QWidget *owner, const QStringList &paths, const QList<QAction *> &ours, bool extended);
// Passes the menu messages of an open shell menu to it, so its own submenus (Open with, Send to) fill in. True when
// the message was the menu's.
bool handleMessage(void *message, qintptr *result);
}  // namespace ShellMenu

#endif
