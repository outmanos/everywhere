#include "everythingipc.h"

#ifdef Q_OS_WIN

#include "commandline.h"
#include "marks.h"
#include "protocol.h"
#include "resultmodel.h"
#include "searchlists.h"
#include "windowsproperties.h"
#include "viewterms.h"
#include "windowsstandalone.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QRegularExpression>
#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QLocalServer>
#include <QLocalSocket>
#include <QLocale>
#include <QSemaphore>
#include <QThread>
#include <QRunnable>
#include <QSet>
#include <QStringList>
#include <QSysInfo>
#include <QThreadPool>
#include <QtEndian>
#include <QTimer>

#include <windows.h>

#include <cstdio>
#include <cstring>
#include <iterator>
#include <vector>

namespace {
// What Everything's SDK calls these. The numbers are the wire format, not ours to choose.
constexpr quint32 QueryA = 1, QueryW = 2, Query2A = 17, Query2W = 18;
constexpr quint32 GetRunCountA = 19, GetRunCountW = 20, SetRunCountA = 21, SetRunCountW = 22, IncRunCountA = 23, IncRunCountW = 24;
// The run-history numbers of a search's rows, asked with `Client::hashes`.
constexpr quint8 RunCountAlgo = 7, DateRunAlgo = 8;
quint64 little64(const QByteArray &bytes) {
    quint64 value = 0;
    if (bytes.size() == 8) std::memcpy(&value, bytes.constData(), 8);
    return value;
}
constexpr quint32 MaxRows = 100000;     // what "all results" is cut to for the pipe
constexpr quint32 MaxReply = 10000000;  // and for a window message
constexpr qsizetype MaxReplyBytes = qsizetype(1) << 30;
constexpr int MaxPending = 64;

// The version a program sees when it asks. Programs gate features on it, so it names the stable Everything release
// whose IPC this implements, not Everywhere's own version.
constexpr int ReportedMajor = 1, ReportedMinor = 4, ReportedRevision = 1, ReportedBuild = 1032;

enum Request2 : quint32 {
    ReqName = 0x1, ReqPath = 0x2, ReqFull = 0x4, ReqExtension = 0x8, ReqSize = 0x10, ReqCreated = 0x20, ReqModified = 0x40,
    ReqAccessed = 0x80, ReqAttributes = 0x100, ReqFileList = 0x200, ReqRunCount = 0x400, ReqDateRun = 0x800,
    ReqChanged = 0x1000, ReqHlName = 0x2000, ReqHlPath = 0x4000, ReqHlFull = 0x8000, ReqKnown = 0xFFFF
};

HWND windowFrom(quint32 value) { return reinterpret_cast<HWND>(static_cast<LONG_PTR>(static_cast<qint32>(value))); }

// The user a process runs as, or empty.
std::vector<BYTE> userOf(HANDLE process) {
    std::vector<BYTE> out;
    HANDLE token = nullptr;
    if (!OpenProcessToken(process, TOKEN_QUERY, &token)) return out;
    DWORD size = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    if (size) {
        std::vector<BYTE> buffer(size);
        if (GetTokenInformation(token, TokenUser, buffer.data(), size, &size)) {
            auto *user = reinterpret_cast<TOKEN_USER *>(buffer.data());
            const DWORD length = GetLengthSid(user->User.Sid);
            out.assign(reinterpret_cast<BYTE *>(user->User.Sid), reinterpret_cast<BYTE *>(user->User.Sid) + length);
        }
    }
    CloseHandle(token);
    return out;
}

// Whether the window belongs to a process of the user we run as. Results go to that window, and the service has
// answered as this user, so another user's process on the same desktop must not be able to ask.
bool sameUser(HWND window) {
    static const std::vector<BYTE> mine = userOf(GetCurrentProcess());
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (!pid || mine.empty()) return false;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return false;
    const std::vector<BYTE> theirs = userOf(process);
    CloseHandle(process);
    return !theirs.empty() && EqualSid(const_cast<BYTE *>(mine.data()), const_cast<BYTE *>(theirs.data()));
}

bool isElevated() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    TOKEN_ELEVATION elevation{};
    DWORD size = 0;
    const bool ok = GetTokenInformation(token, TokenElevation, &elevation, sizeof elevation, &size);
    CloseHandle(token);
    return ok && elevation.TokenIsElevated;
}

// Everything's sort numbers come in ascending and descending pairs.
struct Sorting {
    quint8 key = ev::SortName;
    bool descending = false;
    quint32 reported = 1;
};
Sorting sortingFor(quint32 type) {
    Sorting out;
    if (type < 1 || type > 26) return out;
    static const quint8 keys[] = {ev::SortName, ev::SortPath, ev::SortSize, ev::SortExtension, ev::SortName, ev::SortCreated, ev::SortModified,
                                  ev::SortAttributes, ev::SortName, ev::SortRunCount, ev::SortRecentlyChanged, ev::SortAccessed, ev::SortDateRun};
    const int pair = static_cast<int>((type + 1) / 2) - 1;
    out.key = keys[pair];
    out.descending = type % 2 == 0;
    // The type-name and file-list sorts have no counterpart here: those fall back to the name, in the order asked.
    const bool fallback = pair == 4 || pair == 8;
    out.reported = fallback ? (out.descending ? 2 : 1) : type;
    return out;
}

class Bytes {
public:
    void u32(quint32 v) { m_data.append(reinterpret_cast<const char *>(&v), 4); }
    void u64(quint64 v) { m_data.append(reinterpret_cast<const char *>(&v), 8); }
    void raw(const QByteArray &v) { m_data.append(v); }
    qsizetype size() const { return m_data.size(); }
    const QByteArray &data() const { return m_data; }

private:
    QByteArray m_data;
};

QByteArray encode(const QString &text, bool unicode) {
    if (unicode) return QByteArray(reinterpret_cast<const char *>(text.utf16()), text.size() * 2);
    return text.toLocal8Bit();
}
quint32 lengthOf(const QByteArray &encoded, bool unicode) { return static_cast<quint32>(unicode ? encoded.size() / 2 : encoded.size()); }
// The string and its terminator.
QByteArray terminated(const QByteArray &encoded, bool unicode) { return encoded + QByteArray(unicode ? 2 : 1, '\0'); }

struct Parts {
    QString name, parent, full, extension;
    bool folder = false, root = false;
};
Parts partsOf(const ev::Row &row) {
    Parts p;
    // The service speaks forward slashes; programs written for Everything get backslashes, as Everything gives them.
    p.full = ev::decodePath(row.path).replace(QLatin1Char('/'), QLatin1Char('\\'));
    p.folder = row.isDir();
    p.root = p.full.size() <= 3 && p.full.endsWith(QLatin1Char('\\'));
    if (p.root) {
        // Everything names a drive root "C:" and gives it no path, and its full path has no trailing separator.
        p.name = p.full.chopped(1);
        p.full = p.name;
    } else {
        p.name = ev::decodePath(row.name());
        p.parent = ev::decodePath(row.parent()).replace(QLatin1Char('/'), QLatin1Char('\\'));
    }
    if (!p.folder) {
        const qsizetype dot = p.name.lastIndexOf(QLatin1Char('.'));
        if (dot >= 0) p.extension = p.name.mid(dot + 1);
    }
    return p;
}
quint64 fileTime(qint64 value) { return value > 0 ? static_cast<quint64>(value) : ~quint64(0); }
// Everything's highlighted text: what the search found is between asterisks, a literal asterisk is doubled.
QString highlighted(const QString &text, const QList<QPair<int, int>> &ranges, qsizetype start = 0) {
    QString out;
    qsizetype at = 0;
    const auto upTo = [&](qsizetype end) {
        out += text.mid(at, end - at).replace(QLatin1Char('*'), QLatin1String("**"));
        at = end;
    };
    for (const auto &r : ranges) {
        const qsizetype from = qMax<qsizetype>(0, r.first - start), to = qMin(text.size(), r.first + r.second - start);
        if (from >= to) continue;
        upTo(from);
        out += QLatin1Char('*');
        upTo(to);
        out += QLatin1Char('*');
    }
    upTo(text.size());
    return out;
}
// The name (0), the folder (1) or the full path of a result. What was found is looked for in the whole path.
QString highlighted(const Parts &p, const QList<Marks::Mark> &marks, int which) {
    const int name = static_cast<int>(p.full.size() - p.name.size());
    const auto ranges = Marks::ranges(p.full, name, marks);
    return which == 0 ? highlighted(p.name, ranges, name) : highlighted(which == 1 ? p.parent : p.full, ranges);
}
}  // namespace

struct EverythingIpc::Request {
    HWND reply = nullptr;
    HWND self = nullptr;
    quint32 replyMessage = 0, searchFlags = 0, offset = 0, max = 0, requestFlags = 0, sort = 1;
    QString search;
    bool v2 = false, unicode = true;
};

struct IpcWindow {
    static LRESULT CALLBACK proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
        if (message == WM_NCCREATE) {
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW *>(lparam)->lpCreateParams));
            return DefWindowProcW(window, message, wparam, lparam);
        }
        auto *self = reinterpret_cast<EverythingIpc *>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (self && (message == WM_COPYDATA || message == WM_USER))
            return static_cast<LRESULT>(self->handleMessage(message, wparam, lparam));
        return DefWindowProcW(window, message, wparam, lparam);
    }
};

EverythingIpc::EverythingIpc(QString socketPath, QObject *parent)
    : QObject(parent), m_socket(std::move(socketPath)), m_pool(std::make_unique<QThreadPool>()) {
    m_pool->setMaxThreadCount(2);
}

EverythingIpc::~EverythingIpc() { stop(); }

QString EverythingIpc::className(const QString &instance) {
    const QString base = QStringLiteral("EVERYTHING_TASKBAR_NOTIFICATION");
    return instance.isEmpty() ? base : base + QStringLiteral("_(") + instance + QLatin1Char(')');
}

qint64 EverythingIpc::askWindow(const QString &instance, quint32 what) {
    const HWND window = FindWindowW(className(instance).toStdWString().c_str(), nullptr);
    return window ? static_cast<qint64>(SendMessageW(window, WM_USER, what, 0)) : -1;
}

void EverythingIpc::removeUserKey(const QString &subKey) { RegDeleteKeyW(HKEY_CURRENT_USER, subKey.toStdWString().c_str()); }

bool EverythingIpc::start(const QString &instance, QString *error) {
    if (m_window) return true;
    m_class = className(instance);
    const std::wstring name = m_class.toStdWString();
    if (const HWND other = FindWindowW(name.c_str(), nullptr)) {
        // Another window of this program (a second launch with "new window") answers already: nothing to report, and nothing to add.
        bool ours = false;
        DWORD pid = 0;
        GetWindowThreadProcessId(other, &pid);
        if (pid == GetCurrentProcessId()) {
            ours = true;
        } else if (HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
            wchar_t path[MAX_PATH * 2];
            DWORD size = static_cast<DWORD>(std::size(path));
            wchar_t mine[MAX_PATH * 2];
            if (QueryFullProcessImageNameW(process, 0, path, &size) && GetModuleFileNameW(nullptr, mine, static_cast<DWORD>(std::size(mine))))
                ours = QString::fromWCharArray(path).compare(QString::fromWCharArray(mine), Qt::CaseInsensitive) == 0;
            CloseHandle(process);
        }
        if (error) *error = ours ? QString() : QStringLiteral("Everything is running, so it keeps answering programs that use Everything.");
        return false;
    }
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = &IpcWindow::proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = name.c_str();
    if (!RegisterClassExW(&wc)) {
        if (error) *error = QStringLiteral("Programs that use Everything could not be served: the window could not be registered (error %1).").arg(GetLastError());
        return false;
    }
    m_registered = true;
    m_window = CreateWindowExW(0, name.c_str(), L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, wc.hInstance, this);
    if (!m_window) {
        if (error) *error = QStringLiteral("Programs that use Everything could not be served: the window could not be created (error %1).").arg(GetLastError());
        UnregisterClassW(name.c_str(), wc.hInstance);
        m_registered = false;
        return false;
    }
    startPipe(instance);
    return true;
}

void EverythingIpc::stop() {
    stopPipe();
    if (m_window) DestroyWindow(static_cast<HWND>(m_window));
    m_window = nullptr;
    m_pool->waitForDone();
    if (m_registered) UnregisterClassW(m_class.toStdWString().c_str(), GetModuleHandleW(nullptr));
    m_registered = false;
}

qint64 EverythingIpc::handleMessage(quint32 message, quint64 wparam, qint64 lparam) {
    if (message == WM_COPYDATA) return handleCopyData(wparam, lparam);
    switch (static_cast<quint32>(wparam)) {
    case 0: return ReportedMajor;
    case 1: return ReportedMinor;
    case 2: return ReportedRevision;
    case 3: return ReportedBuild;
    case 5: {
        const QString arch = QSysInfo::currentCpuArchitecture();
        return arch == QLatin1String("x86_64") ? 2 : arch == QLatin1String("arm64") ? 4 : arch == QLatin1String("arm") ? 3 : 1;
    }
    case 4:  // Everything_Exit: the program closes once this call has returned
        QMetaObject::invokeMethod(this, [this] { emit exitRequested(); }, Qt::QueuedConnection);
        return 1;
    case 401: return 1;  // the database is loaded: the service has its own
    case 402: return 0;
    case 403: return isElevated() ? 1 : 0;
    case 404: return WindowsStandalone::portableSettings(QCoreApplication::applicationDirPath()) ? 0 : 1;  // settings under %APPDATA%
    case 405:  // rebuild the database, now or when it is ready, and update the folder indexes: a rescan of every index
    case 406:
    case 412: {
        QString error;
        return ev::Client::rescan(m_socket, &error) ? 1 : 0;
    }
    case 407: {  // save the database: what the backend keeps in memory is written out
        QString error;
        return ev::Client::flushState(m_socket, &error) ? 1 : 0;
    }
    case 408: return 1;  // the run history is written at every change
    case 409: return deleteRunHistory() ? 1 : 0;
    case 410: return 1;
    case 411: return 1;
    default: return 0;
    }
}

qint64 EverythingIpc::runCount(const QString &path, qint64 set, bool increment) {
    const QString full = QDir::fromNativeSeparators(path);
    if (set >= 0) {
        QString error;
        return ev::Client::setRunCount(m_socket, full.toUtf8(), static_cast<quint32>(set), &error) ? set : -1;
    }
    // The file's row in a search for its name in its folder; the run history is asked of that row.
    const QFileInfo info(full);
    ev::Client client(m_socket);
    ev::Results found;
    QString error;
    const QString query = QStringLiteral("wfn:\"%1\" parent:\"%2\"").arg(info.fileName(), QDir::toNativeSeparators(info.absolutePath()));
    int at = -1;
    if (client.search(query, ev::Fresh, ev::SortName, 0, 0, 100, &found, &error))
        for (int i = 0; i < found.rows.size() && at < 0; ++i)
            if (ev::decodePath(found.rows[i].path).compare(full, Qt::CaseInsensitive) == 0) at = i;
    if (at < 0) {
        // Not in the index: nothing to read; one opening is still noted, by its path.
        if (!increment) return 0;
        return ev::Client::setRunCount(m_socket, full.toUtf8(), 1, &error) ? 1 : -1;
    }
    const auto row = static_cast<quint32>(at);
    if (increment && !client.ran({{row, row}}, &error)) return -1;
    QVector<QByteArray> counts;
    if (!client.hashes(RunCountAlgo, row, 1, &counts, &error) || counts.isEmpty()) return increment ? -1 : 0;
    return static_cast<qint64>(little64(counts.first()));
}

bool EverythingIpc::deleteRunHistory() {
    // No path and a count of 0 forget everything, also files that are gone.
    QString error;
    return ev::Client::setRunCount(m_socket, QByteArray(), 0, &error);
}

qint64 EverythingIpc::handleCopyData(quint64, qint64 lparam) {
    const auto *data = reinterpret_cast<const COPYDATASTRUCT *>(lparam);
    if (!data || !data->lpData) return FALSE;
    const quint32 kind = static_cast<quint32>(data->dwData);
    if (kind >= GetRunCountA && kind <= IncRunCountW) {
        // A file's run count by its full path; the set call puts the count before the name. Answered at once, as Everything does.
        const bool wide = kind % 2 == 0, set = kind == SetRunCountA || kind == SetRunCountW;
        const auto *bytes = static_cast<const char *>(data->lpData);
        const qsizetype skip = set ? 4 : 0;
        if (static_cast<qsizetype>(data->cbData) < skip) return 0;
        quint32 count = 0;
        if (set) std::memcpy(&count, bytes, 4);
        const qsizetype room = static_cast<qsizetype>(data->cbData) - skip;
        QString path;
        if (wide) {
            const auto *chars = reinterpret_cast<const char16_t *>(bytes + skip);
            qsizetype n = 0;
            while (n < room / 2 && chars[n]) ++n;
            path = QString::fromUtf16(chars, n);
        } else {
            qsizetype n = 0;
            while (n < room && bytes[skip + n]) ++n;
            path = QString::fromLocal8Bit(bytes + skip, n);
        }
        if (path.isEmpty()) return 0;
        if (set) return runCount(path, count, false) >= 0 ? TRUE : FALSE;
        const qint64 result = runCount(path, -1, kind == IncRunCountA || kind == IncRunCountW);
        return result < 0 ? 0 : result;
    }
    const bool v2 = kind == Query2A || kind == Query2W;
    if (!v2 && kind != QueryA && kind != QueryW) return FALSE;
    const bool unicode = kind == QueryW || kind == Query2W;
    const int fixed = v2 ? 28 : 20;
    if (data->cbData < static_cast<DWORD>(fixed)) return FALSE;
    const auto *bytes = static_cast<const char *>(data->lpData);
    quint32 field[7] = {};
    std::memcpy(field, bytes, static_cast<size_t>(fixed));
    Request request;
    request.reply = windowFrom(field[0]);
    request.self = static_cast<HWND>(m_window);
    request.replyMessage = field[1];
    request.searchFlags = field[2];
    request.offset = field[3];
    request.max = field[4];
    request.requestFlags = v2 ? field[5] : 0;
    request.sort = v2 ? field[6] : 1;
    request.v2 = v2;
    request.unicode = unicode;
    const qsizetype room = static_cast<qsizetype>(data->cbData) - fixed;
    if (unicode) {
        const auto *chars = reinterpret_cast<const char16_t *>(bytes + fixed);
        qsizetype n = 0;
        while (n < room / 2 && chars[n]) ++n;
        request.search = QString::fromUtf16(chars, n);
    } else {
        qsizetype n = 0;
        while (n < room && bytes[fixed + n]) ++n;
        request.search = QString::fromLocal8Bit(bytes + fixed, n);
    }
    if (!IsWindow(request.reply) || !sameUser(request.reply)) return FALSE;
    if (m_pending.load() >= MaxPending) return FALSE;
    ++m_pending;
    m_pool->start(QRunnable::create([this, request] {
        answer(request);
        --m_pending;
    }));
    return TRUE;  // the reply comes later, as it does from Everything
}

void EverythingIpc::answer(const Request &r) {
    thread_local std::unique_ptr<ev::Client> client;
    thread_local QString clientSocket;
    if (!client || clientSocket != m_socket) {
        client = std::make_unique<ev::Client>(m_socket);
        clientSocket = m_socket;
    }
    quint8 flags = ev::Fresh;
    if (r.searchFlags & 0x1) flags |= ev::MatchCase;
    if (r.searchFlags & 0x2) flags |= ev::WholeWord;
    if (r.searchFlags & 0x4) flags |= ev::MatchPath;
    if (r.searchFlags & 0x8) flags |= ev::Regex;
    Sorting sorting = sortingFor(r.v2 ? r.sort : 1);
    // As in Everything, sort: and the other UI functions in the search are not searched for; sort: and
    // sort-ascending: or sort-descending: decide the order of this answer.
    const ViewTerms::Terms terms = ViewTerms::extract(r.search);
    for (const ViewTerms::SortKey &k : terms.sort) {
        int column = 0, order = -1;
        if (!CommandLine::sortFor(k.name, &column, &order)) continue;
        sorting.key = ResultModel::sortKeyOf(column);
        sorting.descending = k.order != 0 ? k.order < 0 : (order >= 0 ? order == 1 : CommandLine::sortDescendingByDefault(column));
        break;
    }
    // Without sort:, dupe: with a property sorts by it in that property's own order, so each group is together.
    static const QRegularExpression dupe(QStringLiteral("(?:^|\\s)dupe:([\\w-]+)"), QRegularExpression::CaseInsensitiveOption);
    const QRegularExpressionMatch byDupe = dupe.match(terms.rest);
    if (terms.sort.isEmpty() && byDupe.hasMatch()) {
        int column = 0, order = -1;
        if (CommandLine::sortFor(byDupe.captured(1), &column, &order)) {
            sorting.key = ResultModel::sortKeyOf(column);
            sorting.descending = CommandLine::sortDescendingByDefault(column);
        }
    }
    if (terms.sortOrder != 0 && (terms.sort.isEmpty() || terms.sort.first().order == 0)) sorting.descending = terms.sortOrder < 0;
    if (sorting.descending) flags |= ev::Descending;
    QString search = terms.rest, error;
    if (!SearchLists::expand(terms.rest, &search, &error)) search = terms.rest;
    const qint32 utcOffset = QDateTime::currentDateTime().offsetFromUtc();
    const quint32 want = qMin(r.max, MaxReply);
    const bool unicode = r.unicode;
    const quint32 valid = r.requestFlags & ReqKnown;
    const auto marks = Marks::of(r.search, static_cast<int>(r.searchFlags & 0x7F));

    // The rows are written as their pages come and then let go: all files of a computer are hundreds of thousands. An
    // offset is from the start of the reply, and what stands before the texts has its length only at the end.
    struct Entry { quint32 flags, first, second; };
    std::vector<Entry> table;
    Bytes body;
    quint32 folders = 0;
    const auto text = [&](const QString &value) {
        const QByteArray encoded = encode(value, unicode);
        body.u32(lengthOf(encoded, unicode));
        body.raw(terminated(encoded, unicode));
    };
    const auto write = [&](const QList<ev::Row> &rows) {
        const quint32 count = static_cast<quint32>(rows.size()), from = r.offset + static_cast<quint32>(table.size());
        // The run history of the rows, from the same connection's list, when it is asked for.
        QVector<QByteArray> runCounts, datesRun;
        QString ignored;
        if (r.v2 && (valid & ReqRunCount)) client->columnValues(RunCountAlgo, {}, from, count, &runCounts, &ignored);
        if (r.v2 && (valid & ReqDateRun)) client->columnValues(DateRunAlgo, {}, from, count, &datesRun, &ignored);
        for (qsizetype i = 0; i < rows.size(); ++i) {
            const ev::Row &row = rows[i];
            const Parts p = partsOf(row);
            if (p.folder) ++folders;
            Entry entry{(p.folder ? 1u : 0u) | (p.root ? 2u : 0u), static_cast<quint32>(body.size()), 0};
            if (!r.v2) {
                body.raw(terminated(encode(p.name, unicode), unicode));
                entry.second = static_cast<quint32>(body.size());
                body.raw(terminated(encode(p.parent, unicode), unicode));
                table.push_back(entry);
                continue;
            }
            // The order is the order of the SDK's own reader, which is the order of the flags.
            if (valid & ReqName) text(p.name);
            if (valid & ReqPath) text(p.parent);
            if (valid & ReqFull) text(p.full);
            if (valid & ReqExtension) text(p.extension);
            if (valid & ReqSize) body.u64(row.size);
            if (valid & ReqCreated) body.u64(fileTime(row.created));
            if (valid & ReqModified) body.u64(fileTime(row.mtime));
            if (valid & ReqAccessed) body.u64(fileTime(row.accessed));
            if (valid & ReqAttributes) body.u32(row.attrs);
            if (valid & ReqFileList) text(QString());
            if (valid & ReqRunCount) body.u32(static_cast<quint32>(i < runCounts.size() ? little64(runCounts[i]) : 0));
            if (valid & ReqDateRun) {
                const quint64 ran = i < datesRun.size() ? little64(datesRun[i]) : 0;
                body.u64(ran ? ran : ~quint64(0));
            }
            if (valid & ReqChanged) body.u64(fileTime(row.recent));
            if (valid & ReqHlName) text(highlighted(p, marks, 0));
            if (valid & ReqHlPath) text(highlighted(p, marks, 1));
            if (valid & ReqHlFull) text(highlighted(p, marks, 2));
            table.push_back(entry);
        }
    };

    // No rows asked for: the reply is the count. Asking for at least one row would make the service sort the
    // whole match set first, which is what Everything avoids for a count-only request.
    // The connection is kept between requests; one the backend closed meanwhile fails once, so a new one is tried.
    ev::Results found;
    bool searched = client->search(search, flags, sorting.key, utcOffset, r.offset, want, &found, &error);
    if (!searched) {
        client = std::make_unique<ev::Client>(m_socket);
        searched = client->search(search, flags, sorting.key, utcOffset, r.offset, want, &found, &error);
    }
    quint64 total = found.total;
    if (searched && found.rows.size() > static_cast<qsizetype>(want)) found.rows.resize(static_cast<qsizetype>(want));
    if (searched) write(found.rows);
    // The service sends a limited page per request; Everything sends all the rows asked for, so the rest are
    // asked for page by page from the same search.
    while (searched && !found.rows.isEmpty() && table.size() < want && r.offset + quint64(table.size()) < total && body.size() < MaxReplyBytes) {
        const quint32 have = static_cast<quint32>(table.size());
        found = ev::Results();
        searched = client->search(search, static_cast<quint8>(flags & ~ev::Fresh), sorting.key, utcOffset, r.offset + have, want - have, &found, &error);
        if (searched) write(found.rows);
    }
    if (!searched) {
        std::fprintf(stderr, "everywhere: a search for a program that uses Everything failed: %s\n", qPrintable(error));
        table.clear();
        body = Bytes();
        total = folders = 0;
    }
    found = ev::Results();

    const quint32 count = static_cast<quint32>(table.size()), all = static_cast<quint32>(total);
    Bytes out;
    if (r.v2) {
        for (const quint32 v : {all, count, r.offset, valid, sorting.reported}) out.u32(v);
    } else {
        // The service reports one total; the split is the split of the rows returned.
        for (const quint32 v : {folders, all >= folders ? all - folders : 0, all, folders, count - folders, count, r.offset}) out.u32(v);
    }
    const quint32 texts = static_cast<quint32>(out.size()) + count * (r.v2 ? 8 : 12);
    for (const Entry &entry : table) {
        out.u32(entry.flags);
        out.u32(texts + entry.first);
        if (!r.v2) out.u32(texts + entry.second);
    }
    out.raw(body.data());
    body = Bytes();

    QByteArray payload = out.data();
    COPYDATASTRUCT reply{};
    reply.dwData = r.replyMessage;
    reply.cbData = static_cast<DWORD>(payload.size());
    reply.lpData = payload.data();
    DWORD_PTR ignored = 0;
    SendMessageTimeoutW(r.reply, WM_COPYDATA, reinterpret_cast<WPARAM>(r.self), reinterpret_cast<LPARAM>(&reply),
                        SMTO_ABORTIFHUNG | SMTO_BLOCK, 5000, &ignored);
}

// ---- Everything 1.5's version 3 IPC: a named pipe ------------------------------------------------------------------
//
// Each message is a code and a size (two little-endian 32-bit numbers) and that many bytes. A client sends a command
// (_EVERYTHING3_COMMAND_* in the SDK's Everything3.c, MIT) and gets one reply: 200 with its data, or an error code.
// Behavior was compared call by call with Everything 1.5.0.1404a (tools/sdk3/sdk3_check.c against both).

namespace {
enum PipeCommand : quint32 {
    CmdPipeVersion = 0, CmdMajor = 1, CmdMinor = 2, CmdRevision = 3, CmdBuild = 4, CmdTargetMachine = 5, CmdFindProperty = 6,
    CmdSearch = 7, CmdDbLoaded = 8, CmdIndexed = 9, CmdFastSort = 10, CmdPropertyName = 11, CmdCanonicalName = 12,
    CmdPropertyType = 13, CmdResultChange = 14, CmdGetRunCount = 15, CmdSetRunCount = 16, CmdIncRunCount = 17,
    CmdFolderSize = 18, CmdAttributes = 19, CmdAttributesEx = 20, CmdFindFirst = 21, CmdGetResults = 22, CmdSort = 23,
    CmdWaitForChange = 24, CmdRightAligned = 25, CmdSortDescending = 26, CmdDefaultWidth = 27, CmdJournalInfo = 28,
    CmdReadJournal = 29
};
constexpr quint32 ReplyMore = 100, ReplyOk = 200, ReplyBadRequest = 400, ReplyNotFound = 404, ReplyInvalidCommand = 501;
constexpr quint32 MaxPipeMessage = 1u << 20;  // what a request may be; a search is a few hundred bytes

// Search flags (_EVERYTHING3_SEARCH_FLAG_*).
constexpr quint32 SfCase = 0x1, SfWholeWord = 0x2, SfPath = 0x4, SfRegex = 0x8, SfDiacritics = 0x10, SfPrefix = 0x20, SfSuffix = 0x40,
                  SfPunctuation = 0x80, SfWhitespace = 0x100, SfTotalSize = 0x800, Sf64Bit = 0x4000;
constexpr quint32 RequestFormat = 0x1, RequestHighlight = 0x2;

// Value types (EVERYTHING3_PROPERTY_VALUE_TYPE_*).
enum ValueType : quint8 {
    VtNull = 0, VtByte = 1, VtWord = 2, VtDword = 3, VtDwordQ1k = 4, VtUint64 = 5, VtPstring = 8, VtMultistring = 9, VtStringRef = 10,
    VtFolderRef = 14, VtFileOrFolderRef = 15
};
bool isText(quint8 type) { return type == VtPstring || type == VtMultistring || type == VtStringRef || type == VtFolderRef || type == VtFileOrFolderRef; }

struct PropInfo {
    quint32 id;
    const char *name;
    quint8 kind, right, descending;
    quint16 width;
    quint8 valueType;
};
const PropInfo Props3[] = {
#include "everything3props.inc"
};
const PropInfo *propInfo(quint32 id) { return id < std::size(Props3) && Props3[id].id == id ? &Props3[id] : nullptr; }

// The properties whose values are given, with the service's sort key for each (SortNone: not sortable here).
struct Served {
    quint32 id;
    quint8 sort;
};
const Served ServedProps[] = {{0, ev::SortName}, {1, ev::SortPath}, {2, ev::SortSize}, {3, ev::SortExtension}, {4, ev::SortNone},
                              {5, ev::SortModified}, {6, ev::SortCreated}, {7, ev::SortAccessed}, {8, ev::SortAttributes},
                              {9, ev::SortRecentlyChanged}, {10, ev::SortRunCount}, {11, ev::SortDateRun}, {12, ev::SortNone},
                              {13, ev::SortWidth}, {14, ev::SortHeight}, {19, ev::SortSampleRate}, {20, ev::SortChannels},
                              {21, ev::SortBitsPerSample}, {25, ev::SortTitle}, {26, ev::SortArtist}, {27, ev::SortAlbum},
                              {28, ev::SortYear}, {29, ev::SortComment}, {30, ev::SortTrack}, {31, ev::SortGenre}, {240, ev::SortPath}};
const Served *served(quint32 id) {
    for (const Served &s : ServedProps)
        if (s.id == id) return &s;
    return nullptr;
}
// The properties read from files (tags, dimensions), which the service sends only when asked.
bool fromFile(quint32 id) { return id >= 13 && id <= 31; }

// A property's name the way lookups compare it: lower case, without spaces, hyphens or underscores, so "Date Modified",
// "date-modified" and "date_modified" are one name, as in Everything.
QString looseName(const QString &name) {
    QString out;
    for (const QChar c : name)
        if (c != QLatin1Char(' ') && c != QLatin1Char('-') && c != QLatin1Char('_')) out += c.toLower();
    return out;
}
// Windows Property System properties (System.Size) have ids from here on, by their place in WindowsProperties::all().
// Everything gives them ids of their own too, which change between sessions.
constexpr quint32 WinPropBase = 0x10000;
const WindowsProperties::Property *winProp(quint32 id) {
    const auto &all = WindowsProperties::all();
    return id >= WinPropBase && id - WinPropBase < static_cast<quint32>(all.size()) ? &all[static_cast<qsizetype>(id - WinPropBase)] : nullptr;
}
// The value type of a Windows property's values: numbers and dates as 64-bit numbers (dates as FILETIME), yes/no as a
// byte, the rest as text.
quint8 winPropValueType(const WindowsProperties::Property &p) {
    if (p.type == QLatin1String("Number") || p.type == QLatin1String("Date")) return VtUint64;
    if (p.type == QLatin1String("Yes/No")) return VtByte;
    return VtPstring;
}
quint32 findProperty(const QString &name) {
    // A canonical name, alone or as Everything spells it (Property-system:System.Size), any case.
    QString canonical = name.trimmed();
    if (canonical.startsWith(QLatin1String("property-system:"), Qt::CaseInsensitive)) canonical = canonical.mid(16);
    const auto &all = WindowsProperties::all();
    for (qsizetype i = 0; i < all.size(); ++i)
        if (all[i].canonical.compare(canonical, Qt::CaseInsensitive) == 0) return WinPropBase + static_cast<quint32>(i);
    const QString loose = looseName(name);
    // Everything's search names for a few of them.
    static const QHash<QString, quint32> aliases = {{QStringLiteral("ext"), 3}, {QStringLiteral("dm"), 5}, {QStringLiteral("dc"), 6},
                                                    {QStringLiteral("da"), 7}, {QStringLiteral("attrib"), 8}, {QStringLiteral("rc"), 9},
                                                    {QStringLiteral("dr"), 11}};
    if (const auto it = aliases.constFind(loose); it != aliases.constEnd()) return *it;
    for (const PropInfo &p : Props3)
        if (looseName(QString::fromUtf8(p.name)) == loose) return p.id;
    return 0xFFFFFFFFu;
}

class PipeReader {
public:
    explicit PipeReader(const QByteArray &data) : m_data(data) {}
    bool ok() const { return m_ok; }
    bool atEnd() const { return m_at == m_data.size(); }
    quint32 u32() { return static_cast<quint32>(take(4)); }
    quint64 u64() { return take(8); }
    quint64 sizeT(bool wide) { return take(wide ? 8 : 4); }
    quint8 u8() { return static_cast<quint8>(take(1)); }
    quint16 u16() { return static_cast<quint16>(take(2)); }
    // A length as the SDK writes it: one byte, or 0xFF and a word, or 0xFFFF and a double word added on.
    quint64 vlq() {
        const quint64 b = u8();
        if (b < 0xFF) return b;
        const quint64 w = u16();
        if (w < 0xFFFF) return 0xFF + w;
        const quint64 d = u32();
        if (d < 0xFFFFFFFFu) return 0xFF + 0xFFFF + d;
        m_ok = false;
        return 0;
    }
    QByteArray bytes(quint64 n) {
        if (!m_ok || n > static_cast<quint64>(m_data.size() - m_at)) {
            m_ok = false;
            return {};
        }
        const QByteArray out = m_data.mid(m_at, static_cast<qsizetype>(n));
        m_at += static_cast<qsizetype>(n);
        return out;
    }

private:
    quint64 take(int n) {
        if (!m_ok || m_data.size() - m_at < n) {
            m_ok = false;
            return 0;
        }
        quint64 v = 0;
        std::memcpy(&v, m_data.constData() + m_at, static_cast<size_t>(n));
        m_at += n;
        return v;
    }
    const QByteArray &m_data;
    qsizetype m_at = 0;
    bool m_ok = true;
};

class PipeWriter {
public:
    void u8(quint8 v) { m_data.append(static_cast<char>(v)); }
    void u16(quint16 v) { m_data.append(reinterpret_cast<const char *>(&v), 2); }
    void u32(quint32 v) { m_data.append(reinterpret_cast<const char *>(&v), 4); }
    void u64(quint64 v) { m_data.append(reinterpret_cast<const char *>(&v), 8); }
    void sizeT(quint64 v, bool wide) { wide ? u64(v) : u32(static_cast<quint32>(v)); }
    void vlq(quint64 v) {
        if (v < 0xFF) return u8(static_cast<quint8>(v));
        u8(0xFF);
        v -= 0xFF;
        if (v < 0xFFFF) return u16(static_cast<quint16>(v));
        u16(0xFFFF);
        v -= 0xFFFF;
        u32(static_cast<quint32>(v));
    }
    void text(const QString &s) {
        const QByteArray utf8 = s.toUtf8();
        vlq(static_cast<quint64>(utf8.size()));
        m_data.append(utf8);
    }
    QByteArray &data() { return m_data; }

private:
    QByteArray m_data;
};

QString groupedNumber(quint64 n) { return QLocale::system().toString(n); }
QString formattedDate(qint64 fileTime) {
    if (fileTime <= 0) return QString();
    const QDateTime t = QDateTime::fromMSecsSinceEpoch((fileTime - 116444736000000000LL) / 10000).toLocalTime();
    return QLocale::system().toString(t, QLocale::ShortFormat);
}

// The pipe's server: a thread with its own event loop, one QLocalServer, each message answered in turn.
class PipeThread : public QThread {
public:
    PipeThread(EverythingIpc *ipc, QString name) : m_ipc(ipc), m_name(std::move(name)) {}
    bool listening() const { return m_listening; }
    QString error() const { return m_error; }
    void waitStarted() { m_started.acquire(); }

protected:
    void run() override {
        QLocalServer server;
        // Only this user's programs may connect, as with Everything's own pipe.
        server.setSocketOptions(QLocalServer::UserAccessOption);
        server.setMaxPendingConnections(8);
        m_listening = server.listen(m_name);
        if (!m_listening) m_error = server.errorString();
        m_started.release();
        if (!m_listening) return;
        QObject::connect(&server, &QLocalServer::newConnection, &server, [this, &server] {
            while (QLocalSocket *socket = server.nextPendingConnection()) {
                QObject::connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
                QObject::connect(socket, &QLocalSocket::readyRead, socket, [this, socket] {
                    QByteArray &buffer = m_buffers[socket];
                    buffer += socket->readAll();
                    while (buffer.size() >= 8) {
                        quint32 code = 0, size = 0;
                        std::memcpy(&code, buffer.constData(), 4);
                        std::memcpy(&size, buffer.constData() + 4, 4);
                        if (size > MaxPipeMessage) {
                            m_buffers.remove(socket);
                            socket->abort();
                            return;
                        }
                        if (static_cast<quint64>(buffer.size()) < 8ull + size) break;
                        const QByteArray data = buffer.mid(8, size);
                        buffer.remove(0, 8 + static_cast<qsizetype>(size));
                        // READ_JOURNAL: the journal id, where to start and what to send; the changes follow as they come,
                        // each batch a "more data" message, until the client closes the pipe.
                        if (code == CmdReadJournal && data.size() >= 20) {
                            quint64 journal = 0, from = 0;
                            quint32 flags = 0;
                            std::memcpy(&journal, data.constData(), 8);
                            std::memcpy(&from, data.constData() + 8, 8);
                            std::memcpy(&flags, data.constData() + 16, 4);
                            if (journal == 1) {
                                m_readers.insert(socket, {from, flags});
                                if (!m_journalTimer->isActive()) m_journalTimer->start();
                                sendJournal(socket);
                                buffer.clear();
                                return;
                            }
                            const quint32 header[2] = {ReplyNotFound, 0};
                            socket->write(reinterpret_cast<const char *>(header), 8);
                            socket->flush();
                            continue;
                        }
                        // Whether the last result list changed: its search made again and the reply compared. Asking
                        // answers at once; waiting answers when it changes (checked every second), until the pipe closes.
                        if (code == CmdResultChange || code == CmdWaitForChange) {
                            const bool known = m_lists.contains(socket);
                            if (known && code == CmdWaitForChange && !changed(socket)) {
                                m_waiters.insert(socket);
                                if (!m_waitTimer->isActive()) m_waitTimer->start();
                                continue;
                            }
                            answerChange(socket, known && (code == CmdWaitForChange || changed(socket)));
                            continue;
                        }
                        QByteArray reply;
                        const quint32 status = m_ipc->handlePipe(code, data, &reply);
                        // A search, sort or page read is the client's result list from now on.
                        if ((code == CmdSearch || code == CmdSort || code == CmdGetResults) && status == ReplyOk)
                            m_lists.insert(socket, {code, data, qHash(reply)});
                        const quint32 header[2] = {status, static_cast<quint32>(reply.size())};
                        socket->write(reinterpret_cast<const char *>(header), 8);
                        socket->write(reply);
                        socket->flush();
                    }
                });
                QObject::connect(socket, &QObject::destroyed, socket, [this, socket] {
                    m_buffers.remove(socket);
                    m_readers.remove(socket);
                    m_lists.remove(socket);
                    m_waiters.remove(socket);
                });
            }
        });
        QTimer journalTimer;
        journalTimer.setInterval(250);
        m_journalTimer = &journalTimer;
        QObject::connect(&journalTimer, &QTimer::timeout, &journalTimer, [this, &journalTimer] {
            for (QLocalSocket *socket : m_readers.keys()) sendJournal(socket);
            if (m_readers.isEmpty()) journalTimer.stop();
        });
        QTimer waitTimer;
        waitTimer.setInterval(1000);
        m_waitTimer = &waitTimer;
        QObject::connect(&waitTimer, &QTimer::timeout, &waitTimer, [this, &waitTimer] {
            for (QLocalSocket *socket : m_waiters.values())
                if (changed(socket)) {
                    m_waiters.remove(socket);
                    answerChange(socket, true);
                }
            if (m_waiters.isEmpty()) waitTimer.stop();
        });
        exec();
        m_journalTimer = nullptr;
        m_waitTimer = nullptr;
    }

    bool changed(QLocalSocket *socket) {
        const auto list = m_lists.constFind(socket);
        if (list == m_lists.constEnd()) return false;
        QByteArray reply;
        return m_ipc->handlePipe(list->code, list->data, &reply) == ReplyOk && qHash(reply) != list->hash;
    }

    void answerChange(QLocalSocket *socket, bool changed) {
        const quint32 message[3] = {ReplyOk, 4, changed ? 1u : 0u};
        socket->write(reinterpret_cast<const char *>(message), 12);
        socket->flush();
    }

    void sendJournal(QLocalSocket *socket) {
        auto reader = m_readers.find(socket);
        if (reader == m_readers.end()) return;
        const QByteArray changes = m_ipc->pipeJournal(&reader->next, reader->flags);
        if (changes.isEmpty()) return;
        const quint32 header[2] = {ReplyMore, static_cast<quint32>(changes.size())};
        socket->write(reinterpret_cast<const char *>(header), 8);
        socket->write(changes);
        socket->flush();
    }

private:
    EverythingIpc *m_ipc;
    QString m_name;
    bool m_listening = false;
    QString m_error;
    QSemaphore m_started;
    QHash<QLocalSocket *, QByteArray> m_buffers;
    struct Reader {
        quint64 next;
        quint32 flags;
    };
    QHash<QLocalSocket *, Reader> m_readers;  // connections reading the journal
    QTimer *m_journalTimer = nullptr;
    struct List {
        quint32 code;
        QByteArray data;
        size_t hash;
    };
    QHash<QLocalSocket *, List> m_lists;  // each connection's last search, and what it answered
    QSet<QLocalSocket *> m_waiters;       // connections waiting for their list to change
    QTimer *m_waitTimer = nullptr;
};

// Whether some program already serves a pipe of this name (a running Everything).
bool pipeExists(const QString &name) {
    const std::wstring full = (QStringLiteral("\\\\.\\pipe\\") + name).toStdWString();
    return WaitNamedPipeW(full.c_str(), 1) || GetLastError() != ERROR_FILE_NOT_FOUND;
}
}  // namespace

QString EverythingIpc::pipeName(const QString &instance) {
    return instance.isEmpty() ? QStringLiteral("Everything IPC") : QStringLiteral("Everything IPC (%1)").arg(instance);
}

void EverythingIpc::startPipe(const QString &instance) {
    const QString name = pipeName(instance);
    if (pipeExists(name)) {
        std::fprintf(stderr, "everywhere: \"%s\" is served by another program (Everything), so Everywhere does not answer it\n", qPrintable(name));
        return;
    }
    auto *thread = new PipeThread(this, name);
    thread->start();
    thread->waitStarted();
    if (!thread->listening()) {
        std::fprintf(stderr, "everywhere: Everything's pipe could not be served: %s\n", qPrintable(thread->error()));
        thread->wait();
        delete thread;
        return;
    }
    m_pipe = thread;
}

void EverythingIpc::stopPipe() {
    if (!m_pipe) return;
    m_pipe->quit();
    m_pipe->wait();
    delete m_pipe;
    m_pipe = nullptr;
}

quint32 EverythingIpc::handlePipe(quint32 command, const QByteArray &data, QByteArray *reply) {
    PipeReader in(data);
    PipeWriter out;
    auto dword = [&](quint32 v) {
        out.u32(v);
        *reply = out.data();
        return ReplyOk;
    };
    auto property = [&]() -> const PropInfo * {
        const quint32 id = in.u32();
        return in.ok() && in.atEnd() ? propInfo(id) : nullptr;
    };
    const QString path = QString::fromUtf8(data);
    switch (command) {
    case CmdPipeVersion: return dword(1);
    case CmdMajor: return dword(1);
    case CmdMinor: return dword(5);
    case CmdRevision: return dword(0);
    case CmdBuild: return dword(1404);  // the Everything whose pipe this follows; programs gate features on it
    case CmdTargetMachine: {
        const QString arch = QSysInfo::currentCpuArchitecture();
        return dword(arch == QLatin1String("x86_64") ? 2 : arch == QLatin1String("arm64") ? 4 : arch == QLatin1String("arm") ? 3 : 1);
    }
    case CmdFindProperty: {
        const quint32 id = findProperty(path);
        return id == 0xFFFFFFFFu ? ReplyNotFound : dword(id);
    }
    case CmdDbLoaded: return dword(1);
    case CmdIndexed:
    case CmdFastSort:
    case CmdPropertyType:
    case CmdRightAligned:
    case CmdSortDescending:
    case CmdDefaultWidth: {
        if (data.size() == 4) {
            if (const WindowsProperties::Property *w = winProp(qFromLittleEndian<quint32>(data.constData()))) {
                const bool number = winPropValueType(*w) != VtPstring;
                switch (command) {
                case CmdIndexed:
                case CmdFastSort: return dword(0);  // read from Windows when asked, as in Everything
                case CmdPropertyType: return dword(7);  // EVERYTHING3_PROPERTY_TYPE_PROPERTY_SYSTEM
                case CmdRightAligned: return dword(number && w->type != QLatin1String("Date") ? 1 : 0);
                case CmdSortDescending: return dword(number ? 1 : 0);
                default: return dword(w->type == QLatin1String("Date") ? 153 : number ? 96 : 192);
                }
            }
        }
        const PropInfo *p = property();
        if (!p) return ReplyNotFound;
        switch (command) {
        // What every index here holds: names, sizes, dates and attributes. The service orders by name and path from a
        // ready order, and by the rest on demand.
        case CmdIndexed: return dword(p->id <= 3 || (p->id >= 5 && p->id <= 9) || p->id == 240 ? 1 : 0);
        case CmdFastSort: return dword(p->id <= 1 || p->id == 240 ? 1 : 0);
        case CmdPropertyType: return dword(p->kind);
        case CmdRightAligned: return dword(p->right);
        case CmdSortDescending: return dword(p->descending);
        default: return dword(p->width);
        }
    }
    case CmdPropertyName:
    case CmdCanonicalName: {
        if (data.size() == 4) {
            if (const WindowsProperties::Property *w = winProp(qFromLittleEndian<quint32>(data.constData()))) {
                *reply = (command == CmdPropertyName ? w->display : QStringLiteral("Property-system:") + w->canonical).toUtf8();
                return ReplyOk;
            }
        }
        const PropInfo *p = property();
        if (!p) return ReplyNotFound;
        *reply = QByteArray(p->name);
        return ReplyOk;
    }
    // Answered by the pipe's thread, which keeps each connection's last search.
    case CmdResultChange:
    case CmdWaitForChange: return dword(0);
    case CmdGetRunCount:
    case CmdIncRunCount: {
        const qint64 count = runCount(path, -1, command == CmdIncRunCount);
        return dword(count < 0 ? 0 : static_cast<quint32>(count));
    }
    case CmdSetRunCount: {
        if (data.size() < 4) return ReplyBadRequest;
        quint32 count = 0;
        std::memcpy(&count, data.constData() + data.size() - 4, 4);
        return runCount(QString::fromUtf8(data.left(data.size() - 4)), count, false) < 0 ? ReplyNotFound : ReplyOk;
    }
    case CmdFolderSize:
    case CmdAttributes:
    case CmdAttributesEx: {
        ev::Row row;
        if (!pipeEntry(path, &row)) return ReplyNotFound;
        if (command == CmdFolderSize) {
            out.u64(row.size);
            *reply = out.data();
            return ReplyOk;
        }
        if (command == CmdAttributes) return dword(row.attrs | (row.isDir() ? FILE_ATTRIBUTE_DIRECTORY : 0));
        out.u64(fileTime(row.created));
        out.u64(fileTime(row.accessed));
        out.u64(fileTime(row.mtime));
        out.u64(row.size);
        out.u32(row.attrs | (row.isDir() ? FILE_ATTRIBUTE_DIRECTORY : 0));
        *reply = out.data();
        return ReplyOk;
    }
    case CmdJournalInfo: {
        // The service's change journal: one journal, its ids counted from 1; the newest one it holds says where it is.
        ev::Client client(m_socket);
        QList<ev::JournalEntry> newest;
        QString error;
        if (!client.journal(0, QString(), 0, 1, &newest, &error)) return ReplyNotFound;
        const quint64 next = newest.isEmpty() ? 0 : newest.first().id + 1;
        out.u64(1);
        out.u64(0);
        out.u64(next);
        out.u64(0);
        out.u64(0);
        *reply = out.data();
        return ReplyOk;
    }
    case CmdFindFirst: return pipeFind(data, reply);
    case CmdSearch:
    case CmdGetResults:
    case CmdSort: return pipeSearch(data, reply);
    default: return ReplyInvalidCommand;
    }
}

QByteArray EverythingIpc::pipeJournal(quint64 *next, quint32 flags) {
    ev::Client client(m_socket);
    QString error;
    if (*next == UINT64_MAX) {
        QList<ev::JournalEntry> newest;
        if (client.journal(0, QString(), 0, 1, &newest, &error)) *next = newest.isEmpty() ? 1 : newest.first().id + 1;
        return {};
    }
    // The journal answers newest first, a page at a time: pages back to *next, then oldest first.
    QList<ev::JournalEntry> fresh;
    quint64 before = 0;
    for (int pages = 0; pages < 20; ++pages) {
        QList<ev::JournalEntry> page;
        if (!client.journal(0, QString(), before, 2000, &page, &error) || page.isEmpty()) break;
        bool reached = false;
        for (const ev::JournalEntry &entry : page) {
            if (entry.id < *next) { reached = true; break; }
            fresh.prepend(entry);
        }
        if (reached || page.size() < 2000) break;
        before = page.last().id;
    }
    if (fresh.isEmpty()) return {};
    // EVERYTHING3_READ_JOURNAL_FLAG_* and EVERYTHING3_JOURNAL_CHANGE_TYPE_* (Everything3.h).
    constexpr quint32 ChangeId = 0x1, Timestamp = 0x2, SourceTimestamp = 0x4, OldParentModified = 0x8, OldPath = 0x10, OldName = 0x20,
                      Size = 0x40, Created = 0x80, Modified = 0x100, Accessed = 0x200, Attributes = 0x400, NewParentModified = 0x800,
                      NewPath = 0x1000, NewName = 0x2000;
    constexpr quint64 Unknown = UINT64_MAX;
    PipeWriter out;
    const auto split = [](const QByteArray &path) {
        QString full = QDir::toNativeSeparators(QString::fromUtf8(path));
        while (full.size() > 3 && full.endsWith(QLatin1Char('\\'))) full.chop(1);
        const qsizetype slash = full.lastIndexOf(QLatin1Char('\\'));
        return slash < 0 ? QPair<QString, QString>(QString(), full) : QPair<QString, QString>(full.left(slash), full.mid(slash + 1));
    };
    const auto parentModified = [](const QString &parent) {
        const QFileInfo info(parent);
        return info.exists() ? static_cast<quint64>(info.lastModified().toMSecsSinceEpoch()) * 10000 + 116444736000000000ULL : Unknown;
    };
    for (qsizetype i = 0; i < fresh.size(); ++i) {
        const ev::JournalEntry &entry = fresh.at(i);
        const bool moved = entry.action == 4 || entry.action == 5;  // JOURNAL_RENAMED, JOURNAL_MOVED
        const auto [oldParent, oldName] = split(moved && !entry.old.isEmpty() ? entry.old : entry.path);
        const auto [newParent, newName] = split(entry.path);
        // Sizes and dates are read from the item now: where a later change in this batch renamed or moved it, there.
        QByteArray where = entry.path;
        for (qsizetype later = i + 1; later < fresh.size(); ++later) {
            const ev::JournalEntry &next = fresh.at(later);
            if ((next.action == 4 || next.action == 5) && next.old == where) where = next.path;
        }
        const QFileInfo now(QDir::toNativeSeparators(QString::fromUtf8(where)));
        const bool folder = now.exists() ? now.isDir() : false;
        quint8 type = 0;
        switch (entry.action) {
        case 1: type = folder ? 1 : 6; break;
        case 2: type = folder ? 5 : 10; break;
        case 3: type = 7; break;  // gone: whether it was a folder is not kept
        case 4: type = oldParent.compare(newParent, Qt::CaseInsensitive) == 0 ? (folder ? 3 : 8) : (folder ? 4 : 9); break;
        case 5: type = oldParent.compare(newParent, Qt::CaseInsensitive) == 0 ? (folder ? 3 : 8) : (folder ? 4 : 9); break;
        default: continue;
        }
        const quint64 when = entry.filetime > 0 ? static_cast<quint64>(entry.filetime) : Unknown;
        out.u8(type);
        if (flags & ChangeId) out.u64(entry.id);
        if (flags & Timestamp) out.u64(when);
        if (flags & SourceTimestamp) out.u64(when);
        if (flags & OldParentModified) out.u64(parentModified(oldParent));
        if (flags & OldPath) out.text(oldParent);
        if (flags & OldName) out.text(oldName);
        if (type != 2 && type != 7) {
            const auto fileTime = [&now](QFileDevice::FileTime which) {
                const QDateTime t = now.fileTime(which);
                return t.isValid() ? static_cast<quint64>(t.toMSecsSinceEpoch()) * 10000 + 116444736000000000ULL : Unknown;
            };
            if (!folder && (flags & Size)) out.u64(now.exists() ? static_cast<quint64>(now.size()) : Unknown);
            if (flags & Created) out.u64(fileTime(QFileDevice::FileBirthTime));
            if (flags & Modified) out.u64(fileTime(QFileDevice::FileModificationTime));
            if (flags & Accessed) out.u64(fileTime(QFileDevice::FileAccessTime));
            if (flags & Attributes) {
                const DWORD attributes = GetFileAttributesW(reinterpret_cast<const wchar_t *>(now.absoluteFilePath().utf16()));
                out.u32(attributes == INVALID_FILE_ATTRIBUTES ? 0 : attributes);
            }
        }
        if (type == 3 || type == 8) {
            if (flags & NewName) out.text(newName);
        } else if (type == 4 || type == 9) {
            if (flags & NewParentModified) out.u64(parentModified(newParent));
            if (flags & NewPath) out.text(newParent);
            if (flags & NewName) out.text(newName);
        }
    }
    *next = fresh.last().id + 1;
    return out.data();
}

bool EverythingIpc::pipeEntry(const QString &path, ev::Row *out) {
    QString full = QDir::toNativeSeparators(path);
    while (full.size() > 3 && full.endsWith(QLatin1Char('\\'))) full.chop(1);
    const qsizetype slash = full.lastIndexOf(QLatin1Char('\\'));
    if (slash < 0) return false;
    // The entries named so in that folder; the one whose full path it is.
    const QString folder = full.left(slash + 1), name = full.mid(slash + 1);
    const QString query = name.isEmpty() ? QStringLiteral("\"%1\"").arg(full)
                                         : QStringLiteral("\"%1\" wfn:\"%2\"").arg(folder, name);
    ev::Client client(m_socket);
    ev::Results found;
    QString error;
    if (!client.search(query, ev::Fresh, ev::SortName, 0, 0, 100, &found, &error)) return false;
    for (const ev::Row &row : found.rows) {
        if (partsOf(row).full.compare(full.endsWith(QLatin1Char('\\')) ? full.chopped(1) : full, Qt::CaseInsensitive) == 0) {
            *out = row;
            return true;
        }
    }
    return false;
}

quint32 EverythingIpc::pipeFind(const QByteArray &data, QByteArray *reply) {
    // FindFirstFile's pattern: a folder and a name that may hold * and ?.
    const QString pattern = QDir::toNativeSeparators(QString::fromUtf8(data));
    const qsizetype slash = pattern.lastIndexOf(QLatin1Char('\\'));
    if (slash < 0) return ReplyNotFound;
    const QString folder = pattern.left(slash), spec = pattern.mid(slash + 1);
    const QRegularExpression match(QRegularExpression::wildcardToRegularExpression(spec.isEmpty() ? QStringLiteral("*") : spec,
                                                                                   QRegularExpression::UnanchoredWildcardConversion),
                                   QRegularExpression::CaseInsensitiveOption);
    const QRegularExpression anchored(QRegularExpression::anchoredPattern(match.pattern()), QRegularExpression::CaseInsensitiveOption);
    ev::Client client(m_socket);
    ev::Results found;
    QString error;
    const QString query = QStringLiteral("parent:\"%1\"").arg(folder);
    if (!client.search(query, ev::Fresh, ev::SortName, 0, 0, MaxRows, &found, &error)) return ReplyNotFound;
    PipeWriter out;
    int count = 0;
    for (const ev::Row &row : found.rows) {
        const Parts p = partsOf(row);
        if (!anchored.match(p.name).hasMatch()) continue;
        out.u64(fileTime(row.created));
        out.u64(fileTime(row.accessed));
        out.u64(fileTime(row.mtime));
        out.u64(row.size);
        out.u32(row.attrs | (p.folder ? FILE_ATTRIBUTE_DIRECTORY : 0));
        out.text(p.name);
        ++count;
    }
    if (count == 0) return ReplyNotFound;
    *reply = out.data();
    return ReplyOk;
}

quint32 EverythingIpc::pipeSearch(const QByteArray &data, QByteArray *reply) {
    PipeReader in(data);
    const quint32 flags = in.u32();
    const bool wide = flags & Sf64Bit;
    const QString text = QString::fromUtf8(in.bytes(in.vlq()));
    const quint64 viewportOffset = in.sizeT(wide), viewportCount = in.sizeT(wide);
    struct Pair {
        quint32 id, flags;
    };
    QVector<Pair> sorts, requests;
    for (quint64 n = in.vlq(); in.ok() && n > 0 && sorts.size() < 64; --n) sorts.push_back({in.u32(), in.u32()});
    for (quint64 n = in.vlq(); in.ok() && n > 0 && requests.size() < 512; --n) requests.push_back({in.u32(), in.u32()});
    if (!in.ok() || !in.atEnd()) return ReplyBadRequest;

    quint8 evFlags = ev::Fresh;
    if (flags & SfCase) evFlags |= ev::MatchCase;
    if (flags & SfWholeWord) evFlags |= ev::WholeWord;
    if (flags & SfPath) evFlags |= ev::MatchPath;
    if (flags & SfRegex) evFlags |= ev::Regex;
    const int matchOptions = ((flags & SfDiacritics) ? 1 : 0) | ((flags & SfPrefix) ? 2 : 0) | ((flags & SfSuffix) ? 4 : 0) |
                             ((flags & SfPunctuation) ? 8 : 0) | ((flags & SfWhitespace) ? 16 : 0);
    // The first sort the service can make decides the order (Everything's default: by name, ascending).
    quint8 sortKey = ev::SortName;
    for (const Pair &s : sorts) {
        const Served *sv = served(s.id);
        if (!sv || sv->sort == ev::SortNone) continue;
        sortKey = sv->sort;
        if (s.flags & 0x1) evFlags |= ev::Descending;
        break;
    }
    bool wantFileProps = false, wantRuns = false, wantDateRun = false;
    for (const Pair &r : requests) {
        wantFileProps = wantFileProps || fromFile(r.id);
        wantRuns = wantRuns || r.id == 10;
        wantDateRun = wantDateRun || r.id == 11;
    }
    if (wantFileProps) evFlags |= ev::WantProps;
    QString search = text, error;
    if (!SearchLists::expand(text, &search, &error)) search = text;
    const qint32 utcOffset = QDateTime::currentDateTime().offsetFromUtc();
    const quint32 want = static_cast<quint32>(qMin<quint64>(viewportCount, MaxRows));
    const quint32 offset = static_cast<quint32>(qMin<quint64>(viewportOffset, 0xFFFFFFFFu));

    ev::Client client(m_socket);
    client.setMatchOverride(matchOptions);
    ev::Results found;
    if (!client.search(search, evFlags, sortKey, utcOffset, offset, want, &found, &error)) return ReplyBadRequest;
    while (found.rows.size() < static_cast<qsizetype>(want) && static_cast<quint64>(offset) + found.rows.size() < found.total) {
        ev::Results more;
        const quint32 have = static_cast<quint32>(found.rows.size());
        if (!client.search(search, static_cast<quint8>(evFlags & ~ev::Fresh), sortKey, utcOffset, offset + have, want - have, &more, &error) ||
            more.rows.isEmpty())
            break;
        found.rows += more.rows;
    }
    if (found.rows.size() > static_cast<qsizetype>(want)) found.rows.resize(static_cast<qsizetype>(want));
    const quint32 count = static_cast<quint32>(found.rows.size());
    QVector<QByteArray> runCounts, datesRun;
    // The Windows properties asked for: read by the service for these rows.
    QHash<quint32, QVector<QByteArray>> winValues;
    for (const Pair &r : requests)
        if (const WindowsProperties::Property *w = winProp(r.id); w && count > 0 && !winValues.contains(r.id)) {
            QVector<QByteArray> values;
            client.columnValues(0, w->canonical, offset, count, &values, &error);
            winValues.insert(r.id, values);
        }
    if (count > 0 && wantRuns) client.columnValues(RunCountAlgo, {}, offset, count, &runCounts, &error);
    if (count > 0 && wantDateRun) client.columnValues(DateRunAlgo, {}, offset, count, &datesRun, &error);

    // The folders among all the results, which the service does not count apart: a second count.
    quint64 folders = 0;
    {
        ev::Client counter(m_socket);
        counter.setMatchOverride(matchOptions);
        ev::Results folderCount;
        if (counter.search(QStringLiteral("folder: <%1>").arg(search), static_cast<quint8>(evFlags & ~ev::WantProps), sortKey, utcOffset, 0, 0,
                           &folderCount, &error))
            folders = qMin(folderCount.total, found.total);
    }
    // The size of every file in the results, when asked: the rows read page by page, without their properties.
    const bool totalSize = flags & SfTotalSize;
    quint64 total = 0;
    if (totalSize) {
        ev::Client summer(m_socket);
        summer.setMatchOverride(matchOptions);
        quint32 at = 0;
        for (;;) {
            ev::Results page;
            if (!summer.search(search, static_cast<quint8>((at == 0 ? ev::Fresh : 0) | (evFlags & ~(ev::Fresh | ev::WantProps))), sortKey, utcOffset, at,
                               MaxRows, &page, &error) ||
                page.rows.isEmpty())
                break;
            for (const ev::Row &row : page.rows)
                if (!row.isDir()) total += row.size;
            at += static_cast<quint32>(page.rows.size());
            if (at >= page.total || at >= 10u * MaxRows) break;
        }
    }

    PipeWriter out;
    out.u32((flags & (wide ? ~0u : ~Sf64Bit)) & (totalSize ? ~0u : ~SfTotalSize));
    out.sizeT(folders, wide);
    out.sizeT(found.total - folders, wide);
    if (totalSize) out.u64(total);
    out.sizeT(offset, wide);
    out.sizeT(count, wide);
    out.vlq(static_cast<quint64>(sorts.size()));
    for (const Pair &s : sorts) {
        out.u32(s.id);
        out.u32(s.flags);
    }
    // Each requested property and the type of its values; one the service cannot give has none.
    QVector<quint8> types;
    out.vlq(static_cast<quint64>(requests.size()));
    for (const Pair &r : requests) {
        const PropInfo *p = propInfo(r.id);
        const WindowsProperties::Property *w = winProp(r.id);
        // Formatted and highlighted values are always text.
        const quint8 type = w ? ((r.flags & (RequestFormat | RequestHighlight)) ? quint8(VtPstring) : winPropValueType(*w))
                            : !served(r.id) || !p ? VtNull : (r.flags & (RequestFormat | RequestHighlight)) ? quint8(VtPstring) : p->valueType;
        types.push_back(type);
        out.u32(r.id);
        out.u32(r.flags);
        out.u8(type);
    }
    const auto marks = Marks::of(text, static_cast<int>(flags & 0x7F));
    for (quint32 i = 0; i < count; ++i) {
        const ev::Row &row = found.rows[static_cast<qsizetype>(i)];
        const Parts p = partsOf(row);
        out.u8((p.folder ? 1 : 0) | (p.root ? 2 : 0));
        const qsizetype at = static_cast<qsizetype>(i);
        const quint64 runs = at < runCounts.size() ? little64(runCounts[at]) : 0;
        const quint64 ran = at < datesRun.size() ? little64(datesRun[at]) : 0;
        for (qsizetype k = 0; k < requests.size(); ++k) {
            const quint32 id = requests[k].id;
            const quint8 type = types[k];
            if (type == VtNull) continue;
            if (const auto values = winValues.constFind(id); values != winValues.constEnd()) {
                const QByteArray bytes = at < values->size() ? values->at(at) : QByteArray();
                const QByteArray value = bytes.mid(1);
                const char kind = bytes.isEmpty() ? 0 : bytes.at(0);
                if (type == VtPstring) {
                    const QString shown = ResultModel::propertyValue(bytes).toString();
                    out.text((requests[k].flags & RequestHighlight) ? highlighted(shown, Marks::ranges(shown, 0, marks)) : shown);
                } else if (type == VtByte) {
                    out.u8(kind == ev::PropertyFlag && !value.isEmpty() ? (value.at(0) ? 1 : 0) : 0xFF);
                } else {
                    out.u64((kind == ev::PropertyNumber || kind == ev::PropertyTime) && value.size() == 8 ? qFromLittleEndian<quint64>(value.constData()) : ~quint64(0));
                }
                continue;
            }
            // The value as text, for text properties and for formatted or highlighted requests.
            auto asText = [&]() -> QString {
                const ev::Props &m = row.props;
                switch (id) {
                case 0: return p.name;
                case 1: return p.parent;
                case 3: return p.extension;
                case 240: return p.full;
                case 25: return m.title;
                case 26: return m.artist;
                case 27: return m.album;
                case 29: return m.comment;
                case 31: return m.genre;
                case 2: return groupedNumber(row.size);
                case 5: return formattedDate(row.mtime);
                case 6: return formattedDate(row.created);
                case 7: return formattedDate(row.accessed);
                case 9: return formattedDate(row.recent);
                case 11: return formattedDate(static_cast<qint64>(ran));
                case 10: return groupedNumber(runs);
                default: return QString();
                }
            };
            if (requests[k].flags & RequestHighlight) {
                const QString value = asText();
                out.text(id <= 1 ? highlighted(p, marks, static_cast<int>(id)) : id == 240 ? highlighted(p, marks, 2) : highlighted(value, Marks::ranges(value, 0, marks)));
                continue;
            }
            if ((requests[k].flags & RequestFormat) || isText(type)) {
                out.text(asText());
                continue;
            }
            const ev::Props &m = row.props;
            auto orMissing = [](quint64 v) { return v ? static_cast<quint32>(v) : 0xFFFFFFFFu; };
            switch (id) {
            case 2: out.u64(row.size); break;
            case 5: out.u64(fileTime(row.mtime)); break;
            case 6: out.u64(fileTime(row.created)); break;
            case 7: out.u64(fileTime(row.accessed)); break;
            case 8: out.u32(row.attrs | (p.folder ? FILE_ATTRIBUTE_DIRECTORY : 0)); break;
            case 9: out.u64(fileTime(row.recent)); break;
            case 10: out.u32(static_cast<quint32>(runs)); break;
            case 11: out.u64(ran ? ran : ~quint64(0)); break;
            case 13: out.u32(orMissing(m.width)); break;
            case 14: out.u32(orMissing(m.height)); break;
            case 19: out.u32(orMissing(m.sampleRate)); break;
            case 20: out.u32(orMissing(m.channels)); break;
            case 21: out.u32(orMissing(m.bitsPerSample)); break;
            case 28: out.u32(orMissing(m.year)); break;
            case 30: out.u32(orMissing(m.track)); break;
            default:
                // A value of a type not written above: its size in zeros keeps the record readable.
                if (type == VtByte) out.u8(0);
                else if (type == VtWord) out.u16(0);
                else if (type == VtUint64) out.u64(~quint64(0));
                else out.u32(0xFFFFFFFFu);
            }
        }
    }
    *reply = out.data();
    return ReplyOk;
}

#endif
