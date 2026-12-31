// Reads what Everything keeps (its INI, Filters.csv, Bookmarks.csv, Search History.csv, Run History.csv and
// Session.json) and works out what to change here. Nothing is applied until the caller says so: `plan` only reads.
// Windows paths in what is read become paths here (see PathMap).
#pragma once

#include <QByteArray>
#include <QList>
#include <QMap>
#include <QSize>
#include <QString>
#include <QStringList>

#include "appsettings.h"

namespace Importer {

// How a Windows path becomes one here: a drive letter goes to the folder it is mapped to ("e" to "/mnt/music"),
// by default "/mnt/<letter>"; a network path \\server\share\x goes to "/mnt/server/share/x"; backslashes become slashes.
struct PathMap {
    QMap<QString, QString> drives;  // lowercase letter without a colon, to a folder
    QString convert(const QString &path) const;
    // Every Windows path in a search or other text: a drive path (E:\a\b) or network path, quoted or not, also after
    // a function (path:"E:\a b"). Text with no such path is returned as it was.
    QString convertText(const QString &text) const;
    // "E:=/mnt/music;C:=/home/me" and back.
    static PathMap parse(const QString &text);
    QString toText() const;
};

struct RunItem {
    QString path;
    quint32 count = 0;
    qint64 filetime = 0;
};

struct Plan {
    // What was read, one line each, and what could not be used.
    QStringList notes;
    QStringList readFiles;
    bool filtersRead = false;
    QList<Filter> filters;
    QStringList history;  // newest first
    SearchStats historyStats;
    QList<Bookmark> bookmarks;
    QStringList bookmarkFilters;  // the filter each bookmark names, for the caller to find in its list
    QList<RunItem> runs;
    // The tabs of the last session, and which was current; filters are by name until the caller knows its list.
    QList<TabState> tabs;
    QStringList tabFilters;
    int currentTab = 0;
    QSize windowSize;
    // The options with the INI's settings and keys applied to those given.
    Options options;
    int settingsChanged = 0;
    int keysChanged = 0;
    bool empty() const {
        return !filtersRead && history.isEmpty() && bookmarks.isEmpty() && runs.isEmpty() && tabs.isEmpty() && settingsChanged == 0 && keysChanged == 0;
    }
};

// Reads the files (a folder stands for the files it holds). `current` is what the options are now: the plan's
// options are those with the INI's settings put over them.
Plan plan(const QStringList &paths, const PathMap &map, const Options &current, const QList<CommandInfo> &commands);

// The tabs of an Everything session file (Session.json), for -restore-session.
Plan sessionPlan(const QByteArray &bytes);

// Pieces, public for tests.
// The INI's names for the keys of a command (`edit_copy_keys`), and the command here ("Edit/Copy").
const QList<QPair<const char *, const char *>> &nativeCommandKeys();
QList<QStringList> parseCsv(const QByteArray &bytes, bool *complete = nullptr);
constexpr qsizetype BookmarkCsvMaxBytes = 4 * 1024 * 1024;
QList<Bookmark> bookmarksFromCsv(const QByteArray &bytes, const PathMap &map, QString *error = nullptr, QStringList *notes = nullptr);
// An Everything hotkey code (low byte the Windows virtual key, high byte: 1 Ctrl, 2 Alt, 4 Shift, 8 Windows key,
// 0x10 only in the search box, 0x20 only in the result list) as portable text ("Ctrl+Alt+A"); empty if the key is unknown.
// withScope also retains the native search-edit/result-list flags.
QString keyText(int code, bool withScope = false);
// Encode one unscoped, representable shortcut; zero for empty or unsupported sequences.
int keyCode(const QString &text);
// A FILETIME as seconds since 1970 (0 when unset).
qint64 unixOfFiletime(qint64 filetime);

}  // namespace Importer
