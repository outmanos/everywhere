#pragma once

#include <QDateTime>
#include <QString>
#include <QStringList>
#include <QUrl>

#include <functional>
#include <memory>

// What the window does to files. A name on Linux is any bytes, and Qt's functions reach only names that are UTF-8: the
// others become text with ev::decodePath (each odd byte a character of its own) and are acted on here by their bytes.
// Usual names go to Qt's functions as ever.
class QWidget;

namespace Files {

// Whether a path has bytes that are not UTF-8.
bool isOdd(const QString &path);
// The path as it can be shown: a replacement character for each odd byte.
QString shown(QString path);

// The path as a search has it: a question mark, which is any one character, for each odd byte.
QString searched(QString path);

QUrl url(const QString &path);
QString fromUrl(const QUrl &url);

// Something of that name is there; for an odd name also a link that leads nowhere.
bool exists(const QString &path);
// Something has that name, also a link that leads nowhere.
bool taken(const QString &path);
// A folder itself, not a link to one.
bool isFolder(const QString &path);
bool makeFolders(const QString &path);
// Only on the same file system. Fails when something has the new name.
bool rename(const QString &from, const QString &to);
// What a copy tells while it goes on, and what became of it.
struct Transfer;
// The originals of moves to another drive. They go when that drive has written the copies, not before: one that is
// pulled out or fails until then would take the files with it. One for all moves of an action, as this takes a moment.
class Originals {
public:
    Originals();
    ~Originals();
    Originals(const Originals &) = delete;
    Originals &operator=(const Originals &) = delete;
    // Waits for the drives and removes the originals; what stayed and why, one line each. `how` is asked meanwhile: ten
    // seconds after it was cancelled, or when a drive reports an error, the originals stay beside the copies.
    QStringList remove(const Transfer &how);

private:
    friend bool move(const QString &, const QString &, Transfer *);
    struct Kept;
    std::unique_ptr<Kept> m_kept;
};

struct Transfer {
    // Called with the name of the file being copied, how many bytes of it are and how many it has; false ends the copy.
    std::function<bool(const QString &, qint64, qint64)> step;
    QString error;        // why it ended
    QStringList leftOut;  // what is not in the copy and why, one line each
    bool cancelled = false;
    Originals *originals = nullptr;  // of a move: who removes them; without one it is done at once
};
// A copy of a file, or of a folder with all that is in it. Fails when something has the new name; what was copied is
// taken away again when it was cancelled or the target is full.
bool copy(const QString &from, const QString &to, Transfer *how = nullptr);
// Removes for good; a folder with all that is in it, a link by itself.
bool remove(const QString &path);
// Moves to the trash of the desktop; `where` becomes the place in it.
bool trash(const QString &path, QString *where);
#ifdef Q_OS_WIN
// Windows deletes them for good, with its own question and its own messages; false when it cannot be given one of them,
// and then nothing was done.
bool systemDelete(const QStringList &paths, quintptr window);
// Whether the Recycle Bin is set to ask first.
bool asksBeforeTrash();
#endif
// Takes the note about it away after what was at `where` in the trash was moved out; else the desktop goes on listing it.
void forgetTrashed(const QString &where);
// Moves a file or folder, also to another file system: then the original goes only when all of it was copied. Fails when
// something has the new name.
bool move(const QString &from, const QString &to, Transfer *how = nullptr);
// Whether a file, or anything in a folder, was written after `when`. For copies that were made from `began` to `when`: also
// one that was written meanwhile (they have the dates of what they are copies of).
bool changedSince(const QString &path, const QDateTime &when, const QDateTime &began = {});
bool link(const QString &target, const QString &name);
// Starts a program with such arguments, on its own.
bool start(const QString &program, const QStringList &arguments, const QString &folder = {});
#ifdef Q_OS_WIN
// Has Windows do what it has for the kind of a file under a verb: "edit", "print", "printto" (with the name of the printer)
// or "runas". False when there is nothing for it; a question of Windows that was answered with No is no failure.
bool verb(const QString &verb, const QString &path, const QString &parameters = {});
QString defaultPrinter();
// Takes what `start` and `verb` are to do instead of them, for the tests: the program or verb, then what it is given.
inline std::function<bool(const QStringList &)> standIn;
#endif

// A path under which Qt can read a file while this lives; the file's own one unless the name is odd.
class Readable {
public:
    explicit Readable(const QString &path);
    ~Readable();
    Readable(const Readable &) = delete;
    Readable &operator=(const Readable &) = delete;
    const QString &path() const { return m_path; }

private:
    QString m_path;
    int m_file = -1;
};

// Writes the file a dialog exports to, in place of an old one once it is whole, and says so under `title` when it cannot.
bool save(QWidget *parent, const QString &title, const QString &path, const QByteArray &contents);

}  // namespace Files
