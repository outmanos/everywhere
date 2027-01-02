#include "slowreads.h"
#include "files.h"

#include "protocol.h"

#include <QMessageBox>
#include <QSaveFile>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>
#include <QStorageInfo>

#include <chrono>
#include <filesystem>

#ifdef Q_OS_WIN
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <winspool.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>
#endif

namespace Files {

namespace fs = std::filesystem;

bool isOdd(const QString &path) {
#ifdef Q_OS_WIN
    Q_UNUSED(path);
    return false;
#else
    for (qsizetype i = 0; i < path.size(); ++i) {
        if (path[i].isHighSurrogate() && i + 1 < path.size() && path[i + 1].isLowSurrogate()) ++i;
        else if (path[i].isSurrogate()) return true;
    }
    return false;
#endif
}

static QString replaced(QString path, QChar with) {
    if (!isOdd(path)) return path;
    for (qsizetype i = 0; i < path.size(); ++i) {
        if (path[i].isHighSurrogate() && i + 1 < path.size() && path[i + 1].isLowSurrogate()) ++i;
        else if (path[i].isSurrogate()) path[i] = with;
    }
    return path;
}

QString shown(QString path) { return replaced(std::move(path), QChar(QChar::ReplacementCharacter)); }
QString searched(QString path) { return replaced(std::move(path), QLatin1Char('?')); }

#ifdef Q_OS_WIN

QUrl url(const QString &path) { return QUrl::fromLocalFile(path); }
QString fromUrl(const QUrl &url) { return url.toLocalFile(); }
bool exists(const QString &path) { return QFileInfo::exists(path); }
bool isFolder(const QString &path) { return QFileInfo(path).isDir() && !QFileInfo(path).isSymLink(); }
bool makeFolders(const QString &path) { return QDir().mkpath(path); }
bool rename(const QString &from, const QString &to) { return QFile::rename(from, to); }
bool copy(const QString &from, const QString &to, Transfer *how) {
    if (!isFolder(from)) return QFile::copy(from, to);
    if (!makeFolders(to)) return false;
    bool ok = true;
    for (const QFileInfo &e : QDir(from).entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System))
        ok = copy(e.absoluteFilePath(), to + QLatin1Char('/') + e.fileName(), how) && ok;
    return ok;
}
struct Originals::Kept {};
Originals::Originals() = default;
Originals::~Originals() = default;
QStringList Originals::remove(const Transfer &) { return {}; }
bool remove(const QString &path) { return isFolder(path) ? QDir(path).removeRecursively() : QFile::remove(path); }
bool trash(const QString &path, QString *where) { return QFile::moveToTrash(path, where); }
bool systemDelete(const QStringList &paths, quintptr window) {
    IFileOperation *operation = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL, IID_IFileOperation, reinterpret_cast<void **>(&operation)))) return false;
    bool ok = SUCCEEDED(operation->SetOwnerWindow(reinterpret_cast<HWND>(window))) && SUCCEEDED(operation->SetOperationFlags(FOFX_SHOWELEVATIONPROMPT));
    for (const QString &path : paths) {
        if (!ok) break;
        IShellItem *item = nullptr;
        ok = SUCCEEDED(SHCreateItemFromParsingName(QDir::toNativeSeparators(path).toStdWString().c_str(), nullptr, IID_IShellItem, reinterpret_cast<void **>(&item)));
        if (!ok) break;
        ok = SUCCEEDED(operation->DeleteItem(item, nullptr));
        item->Release();
    }
    if (ok) operation->PerformOperations();  // what goes wrong, or is called off, Windows says itself
    operation->Release();
    return ok;
}
bool asksBeforeTrash() {
    SHELLSTATEW state{};
    SHGetSetSettings(&state, SSF_NOCONFIRMRECYCLE, FALSE);
    return !state.fNoConfirmRecycle;
}
bool link(const QString &target, const QString &name) { return QFile::link(target, name); }
bool start(const QString &program, const QStringList &arguments, const QString &folder) {
    if (standIn) return standIn(QStringList{program} + arguments);
    return QProcess::startDetached(program, arguments, folder);
}
bool verb(const QString &verb, const QString &path, const QString &parameters) {
    if (standIn) return standIn(parameters.isEmpty() ? QStringList{verb, path} : QStringList{verb, path, parameters});
    const std::wstring what = verb.toStdWString(), file = QDir::toNativeSeparators(path).toStdWString(), given = parameters.toStdWString();
    const std::wstring folder = QDir::toNativeSeparators(QFileInfo(path).absolutePath()).toStdWString();
    SHELLEXECUTEINFOW info{};
    info.cbSize = sizeof info;
    info.fMask = SEE_MASK_FLAG_NO_UI | SEE_MASK_NOASYNC;
    info.lpVerb = what.c_str();
    info.lpFile = file.c_str();
    info.lpParameters = given.empty() ? nullptr : given.c_str();
    info.lpDirectory = folder.c_str();
    info.nShow = SW_SHOWNORMAL;
    return ShellExecuteExW(&info) || GetLastError() == ERROR_CANCELLED;
}
QString defaultPrinter() {
    wchar_t name[1024];
    DWORD size = 1024;
    return GetDefaultPrinterW(name, &size) ? QString::fromWCharArray(name) : QString();
}
Readable::Readable(const QString &path) : m_path(path) {}
Readable::~Readable() = default;

#else

namespace {

fs::path bytes(const QString &path) { return fs::path(ev::encodePath(path).toStdString()); }

bool isThere(const fs::path &path) {
    std::error_code ec;
    return fs::exists(fs::symlink_status(path, ec));
}

// The trash a file goes to, as the desktops agreed on it: the one in the home folder for what is on the same file system,
// else one at the top of the file's own. `top` becomes that place, empty for the one in the home folder.
QByteArray trashFor(const QByteArray &path, QByteArray *top) {
    struct stat file, at;
    if (::lstat(path.constData(), &file) != 0) return {};
    const QByteArray home = QFile::encodeName(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation));
    if (!QDir().mkpath(QFile::decodeName(home))) return {};
    if (::stat(home.constData(), &at) == 0 && at.st_dev == file.st_dev) return home + "/Trash";
    QByteArray folder = path.left(path.lastIndexOf('/'));
    while (!folder.isEmpty()) {
        const QByteArray up = folder.left(folder.lastIndexOf('/'));
        if (::lstat(up.isEmpty() ? "/" : up.constData(), &at) != 0) return {};
        if (at.st_dev != file.st_dev) break;
        folder = up;
    }
    *top = folder.isEmpty() ? QByteArray("/") : folder;
    return folder + "/.Trash-" + QByteArray::number(::getuid());
}

bool ownFolder(const QByteArray &path) {
    struct stat at;
    ::mkdir(path.constData(), 0700);
    return ::lstat(path.constData(), &at) == 0 && S_ISDIR(at.st_mode) && at.st_uid == ::getuid();
}

}  // namespace

QUrl url(const QString &path) {
    if (!isOdd(path)) return QUrl::fromLocalFile(path);
    return QUrl::fromEncoded("file://" + ev::encodePath(path).toPercentEncoding("/"), QUrl::StrictMode);
}

QString fromUrl(const QUrl &url) {
    const QString path = url.toLocalFile();
    if (!path.contains(QChar(QChar::ReplacementCharacter))) return path;
    return ev::decodePath(QByteArray::fromPercentEncoding(url.path(QUrl::FullyEncoded).toLatin1()));
}

bool exists(const QString &path) { return isOdd(path) ? isThere(bytes(path)) : QFileInfo::exists(path); }

bool isFolder(const QString &path) {
    std::error_code ec;
    return fs::is_directory(fs::symlink_status(bytes(path), ec));
}

bool makeFolders(const QString &path) {
    if (!isOdd(path)) return QDir().mkpath(path);
    std::error_code ec;
    fs::create_directories(bytes(path), ec);
    return !ec && fs::is_directory(bytes(path), ec);
}

bool remove(const QString &path) {
    if (!isFolder(path) && !isOdd(path)) return QFile::remove(path);
    if (!isThere(bytes(path))) return false;
    std::error_code ec;
    fs::remove_all(bytes(path), ec);
    return !ec;
}

bool trash(const QString &path, QString *where) {
    // Qt puts nothing into any trash while the account has no such folder.
    QDir().mkpath(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation));
    if (!isOdd(path)) return QFile::moveToTrash(path, where);
    const QByteArray from = ev::encodePath(path);
    QByteArray top;
    const QByteArray can = trashFor(from, &top);
    if (can.isEmpty() || !ownFolder(can) || !ownFolder(can + "/files") || !ownFolder(can + "/info")) return false;
    const QByteArray name = from.mid(from.lastIndexOf('/') + 1);
    const QByteArray place = top.isEmpty() ? from : from.mid(top == "/" ? 1 : top.size() + 1);
    const QByteArray text = "[Trash Info]\nPath=" + place.toPercentEncoding("/") + "\nDeletionDate=" +
                            QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-ddTHH:mm:ss")).toLatin1() + "\n";
    for (int n = 1; n < 10000; ++n) {
        const QByteArray own = n == 1 ? name : name + "." + QByteArray::number(n);
        const QByteArray info = can + "/info/" + own + ".trashinfo", to = can + "/files/" + own;
        if (isThere(fs::path(to.toStdString()))) continue;
        // Made only when it is not there: this is what keeps two programs from taking the same name.
        const int file = ::open(info.constData(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
        if (file < 0) {
            if (errno == EEXIST) continue;
            return false;
        }
        const bool written = ::write(file, text.constData(), static_cast<size_t>(text.size())) == text.size();
        ::close(file);
        if (written && ::rename(from.constData(), to.constData()) == 0) {
            if (where) *where = ev::decodePath(to);
            return true;
        }
        ::unlink(info.constData());
        return false;
    }
    return false;
}

bool link(const QString &target, const QString &name) {
    if (!isOdd(target) && !isOdd(name)) return QFile::link(target, name);
    return ::symlink(ev::encodePath(target).constData(), ev::encodePath(name).constData()) == 0;
}

bool start(const QString &program, const QStringList &arguments, const QString &folder) {
    bool odd = isOdd(folder);
    for (const QString &a : arguments) odd |= isOdd(a);
    if (!folder.isEmpty() && !SlowReads::silent({folder}).isEmpty()) return false;
    if (!odd) return QProcess::startDetached(program, arguments, folder);
    const QString found = program.contains(QLatin1Char('/')) ? program : QStandardPaths::findExecutable(program);
    if (found.isEmpty() || !QFileInfo(found).isExecutable()) return false;
    // Everything is made before the fork: after it only a few functions may be called.
    QList<QByteArray> texts{ev::encodePath(found)};
    for (const QString &a : arguments) texts << ev::encodePath(a);
    std::vector<char *> list;
    for (QByteArray &t : texts) list.push_back(t.data());
    list.push_back(nullptr);
    const QByteArray in = ev::encodePath(folder);
    const pid_t child = ::fork();
    if (child < 0) return false;
    if (child == 0) {
        // Twice, so that the program is nobody's child here and does not stay behind as a dead one.
        ::setsid();
        if (::fork() != 0) ::_exit(0);
        if (!in.isEmpty() && ::chdir(in.constData()) != 0) ::_exit(1);
        ::execv(list[0], list.data());
        ::_exit(1);
    }
    int status = 0;
    while (::waitpid(child, &status, 0) < 0 && errno == EINTR) {}
    return true;
}

Readable::Readable(const QString &path) : m_path(path) {
    if (!isOdd(path)) return;
    m_file = ::open(ev::encodePath(path).constData(), O_PATH | O_CLOEXEC);
    if (m_file >= 0) m_path = QStringLiteral("/proc/self/fd/%1").arg(m_file);
}

Readable::~Readable() {
    if (m_file >= 0) ::close(m_file);
}

#endif

}  // namespace Files

namespace Files {

bool taken(const QString &path) { return exists(path) || QFileInfo(path).isSymLink(); }

#ifdef Q_OS_WIN
bool move(const QString &from, const QString &to, Transfer *how) {
    if (taken(to)) return false;
    if (!isFolder(from)) return rename(from, to);
    if (rename(from, to)) return true;
    // Qt moves no folder to another drive. On the same one it failed for a reason a copy does not change.
    if (QStorageInfo(from).rootPath() == QStorageInfo(QFileInfo(to).absolutePath()).rootPath() || taken(to)) return false;
    if (!copy(from, to, how)) {
        remove(to);  // the part that was copied
        return false;
    }
    return remove(from);
}
#endif

bool changedSince(const QString &path, const QDateTime &when, const QDateTime &began) {
    namespace fs = std::filesystem;
#ifdef Q_OS_WIN
    const fs::path top(path.toStdWString());
#else
    const fs::path top(ev::encodePath(path).toStdString());
#endif
    // (in this order: a pause between the two must not make a file newer than it is)
    const auto passed = std::chrono::milliseconds(when.msecsTo(QDateTime::currentDateTime()));
    const auto limit = fs::file_time_type::clock::now() - passed;
    // (Folders have a date of the copying where the system copies: what is in them tells.)
    const auto files = began.isValid() ? limit - std::chrono::milliseconds(began.msecsTo(when)) : limit;
    std::error_code ec;
    const auto newer = [&](const fs::path &at) {
#ifndef Q_OS_WIN
        // Another file that was put in its place has its own, older date; that it was renamed is in the time of its last change.
        struct stat info;
        if (::lstat(at.c_str(), &info) != 0) return true;
        if (std::chrono::seconds(info.st_ctim.tv_sec) + std::chrono::nanoseconds(info.st_ctim.tv_nsec) >
            std::chrono::milliseconds(when.toMSecsSinceEpoch() + 1)) return true;  // (`when` leaves out what is less)
#endif
        if (fs::is_symlink(fs::symlink_status(at, ec))) return false;
#ifdef Q_OS_WIN
        // (The standard library of MinGW tells whole seconds, so what was written in the second of the copy was missed.)
        const QFileInfo info(QString::fromStdWString(at.wstring()));
        const QDateTime written = info.lastModified();
        if (written.isValid()) return written > (info.isDir() || !began.isValid() ? when : began);
#endif
        const auto time = fs::last_write_time(at, ec);
        return ec || time > (fs::is_directory(at, ec) ? limit : files);
    };
    if (newer(top)) return true;
    if (!isFolder(path)) return false;
    fs::recursive_directory_iterator it(top, ec), end;
    for (; !ec && it != end; it.increment(ec))
        if (newer(it->path())) return true;
    return bool(ec);  // what cannot be looked at may have changed
}

void forgetTrashed(const QString &where) {
#ifdef Q_OS_WIN
    Q_UNUSED(where);
#else
    const QByteArray path = ev::encodePath(where);
    const qsizetype name = path.lastIndexOf('/');
    if (name < 6 || path.mid(name - 6, 6) != "/files") return;
    ::unlink((path.left(name - 6) + "/info/" + path.mid(name + 1) + ".trashinfo").constData());
#endif
}

bool save(QWidget *parent, const QString &title, const QString &path, const QByteArray &contents) {
    QSaveFile out(path);
    if (out.open(QIODevice::WriteOnly) && out.write(contents) == contents.size() && out.commit()) return true;
    QMessageBox::warning(parent, title, out.errorString());
    return false;
}

}  // namespace Files
