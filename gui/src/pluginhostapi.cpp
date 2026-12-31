#include "pluginhostapi.h"

#include "behavior.h"
#include "protocol.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QLocale>

// winsock2 before windows.h's own winsock.
#include <winsock2.h>
#include <ws2tcpip.h>
#include <shlobj.h>
#include <commctrl.h>

#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

namespace Plugins::Api {
namespace {

using u8 = BYTE;
using Qword = unsigned long long;

QString g_settingsFolder, g_socket;
DWORD g_mainThread = 0;
HWND g_events = nullptr;  // a message-only window on the main thread: finished searches are posted to it
HWND g_optionsWindow = nullptr;
std::function<void()> g_applyEnabled;
constexpr UINT DbEventMessage = WM_APP + 0x2D7;

// ---- Strings and buffers -------------------------------------------------------------------------------------------

struct Buf {
    u8 *buf;
    uintptr_t len;
    uintptr_t size;  // 0: buf points to a constant outside
    u8 stack[MAX_PATH];
};

const char *cs(const u8 *s) { return s ? reinterpret_cast<const char *>(s) : ""; }
QString qs(const u8 *s) { return QString::fromUtf8(cs(s)); }

void WINAPI bufInit(Buf *b) {
    b->buf = b->stack;
    b->len = 0;
    b->size = MAX_PATH;
    b->stack[0] = 0;
}
void WINAPI bufKill(Buf *b) {
    if (b->buf != b->stack && b->size) std::free(b->buf);
    bufInit(b);
}
// Room for `length` bytes and the terminator; what is there stays.
void reserve(Buf *b, uintptr_t length) {
    if (b->size && length < b->size) return;
    const uintptr_t size = length + 1 > MAX_PATH ? length + 1 + length / 2 : MAX_PATH;
    auto *grown = static_cast<u8 *>(std::malloc(size));
    if (!grown) std::abort();
    const uintptr_t keep = qMin(b->len, length);
    if (b->buf && keep) std::memcpy(grown, b->buf, keep);
    grown[keep] = 0;
    if (b->buf != b->stack && b->size) std::free(b->buf);
    b->buf = grown;
    b->size = size;
}
void WINAPI bufGrowLength(Buf *b, uintptr_t length) {
    reserve(b, length);
    b->len = length;
    b->buf[length] = 0;
}
void set(Buf *b, const char *s, uintptr_t n) {
    if (b->buf == b->stack || !b->size || n >= b->size) {
        // Not into itself: copy first when the text is inside the buffer.
        std::string copy(s, n);
        reserve(b, n);
        std::memcpy(b->buf, copy.data(), n);
    } else {
        std::memmove(b->buf, s, n);
    }
    b->len = n;
    b->buf[n] = 0;
}
void set(Buf *b, const std::string &s) { set(b, s.data(), s.size()); }
void set(Buf *b, const QString &s) { set(b, s.toStdString()); }
void set(Buf *b, const QByteArray &s) { set(b, s.constData(), static_cast<uintptr_t>(s.size())); }
void WINAPI bufEmpty(Buf *b) { set(b, "", 0); }
void WINAPI bufCopy(Buf *b, const u8 *s) { set(b, std::string(cs(s))); }

// Everything's printf: %s (UTF-8), %c, %d %i %u %x %X with h, l, ll, I64, I32, I and z sizes, %p, flags - 0 + and
// space, width and precision (or *).
std::string format(const char *f, va_list ap) {
    std::string out;
    if (!f) return out;
    while (*f) {
        if (*f != '%') {
            out += *f++;
            continue;
        }
        ++f;
        if (*f == '%') {
            out += '%';
            ++f;
            continue;
        }
        std::string spec = "%";
        while (*f == '-' || *f == '0' || *f == '+' || *f == ' ' || *f == '#') spec += *f++;
        if (*f == '*') {
            spec += std::to_string(va_arg(ap, int));
            ++f;
        } else {
            while (*f >= '0' && *f <= '9') spec += *f++;
        }
        if (*f == '.') {
            spec += *f++;
            if (*f == '*') {
                spec += std::to_string(va_arg(ap, int));
                ++f;
            } else {
                while (*f >= '0' && *f <= '9') spec += *f++;
            }
        }
        int bits = 32;
        if (f[0] == 'I' && f[1] == '6' && f[2] == '4') bits = 64, f += 3;
        else if (f[0] == 'I' && f[1] == '3' && f[2] == '2') bits = 32, f += 3;
        else if (f[0] == 'I' || f[0] == 'z' || f[0] == 't' || f[0] == 'j') bits = 64, f += 1;
        else if (f[0] == 'l' && f[1] == 'l') bits = 64, f += 2;
        else if (f[0] == 'l' || f[0] == 'h' || f[0] == 'L' || f[0] == 'w') {
            if (f[0] == 'h' && f[1] == 'h') ++f;
            ++f;
        }
        const char conv = *f ? *f++ : 0;
        char tmp[512];
        switch (conv) {
        case 'd':
        case 'i':
            spec += "lld";
            std::snprintf(tmp, sizeof tmp, spec.c_str(), bits == 64 ? va_arg(ap, long long) : static_cast<long long>(va_arg(ap, int)));
            out += tmp;
            break;
        case 'u':
        case 'x':
        case 'X':
        case 'o':
            spec += "ll";
            spec += conv;
            std::snprintf(tmp, sizeof tmp, spec.c_str(),
                          bits == 64 ? va_arg(ap, unsigned long long) : static_cast<unsigned long long>(va_arg(ap, unsigned int)));
            out += tmp;
            break;
        case 'c':
            out += static_cast<char>(va_arg(ap, int));
            break;
        case 'p':
            std::snprintf(tmp, sizeof tmp, "%p", va_arg(ap, void *));
            out += tmp;
            break;
        case 's':
        case 'S': {
            const char *s = va_arg(ap, const char *);
            if (!s) s = "";
            // Width and precision on a string: applied here, since the text can be longer than tmp.
            const size_t dot = spec.find('.');
            const bool left = spec.find('-') != std::string::npos;
            size_t width = 0, precision = std::string::npos;
            {
                const std::string w = spec.substr(1, dot == std::string::npos ? std::string::npos : dot - 1);
                const size_t digits = w.find_first_of("123456789");
                if (digits != std::string::npos) width = std::strtoul(w.c_str() + digits, nullptr, 10);
                if (dot != std::string::npos) precision = std::strtoul(spec.c_str() + dot + 1, nullptr, 10);
            }
            std::string text(s, strnlen(s, precision == std::string::npos ? SIZE_MAX : precision));
            if (text.size() < width && !left) out.append(width - text.size(), ' ');
            out += text;
            if (text.size() < width && left) out.append(width - text.size(), ' ');
            break;
        }
        default:
            break;
        }
    }
    return out;
}

void WINAPI bufVprintf(Buf *b, const u8 *f, va_list ap) { set(b, format(cs(f), ap)); }
void bufPrintf(Buf *b, const u8 *f, ...) {
    va_list ap;
    va_start(ap, f);
    set(b, format(cs(f), ap));
    va_end(ap);
}
void debugPrintf(const u8 *, ...) {}
void debugColorPrintf(DWORD, const u8 *, ...) {}
int WINAPI debugIsVerbose() { return 0; }

QString groupDigits(Qword n) {
    QString digits = QString::number(n);
    for (int at = digits.size() - 3; at > 0; at -= 3) digits.insert(at, QLatin1Char(','));
    return digits;
}
void WINAPI bufFormatQword(Buf *b, Qword n) { set(b, groupDigits(n)); }
void WINAPI bufFormatSize(Buf *b, Qword n) { set(b, groupDigits((n + 1023) / 1024) + QStringLiteral(" KB")); }
QDateTime fromFiletime(Qword ft) { return QDateTime::fromMSecsSinceEpoch(static_cast<qint64>(ft / 10000) - 11644473600000LL, QTimeZone::UTC).toLocalTime(); }
void WINAPI bufFormatFiletime(Buf *b, Qword ft) {
    if (!ft || ft == ~0ULL) {
        bufEmpty(b);
        return;
    }
    set(b, QLocale::system().toString(fromFiletime(ft), QLocale::ShortFormat));
}
void WINAPI bufFormatTitle(Buf *b, const u8 *program, const u8 *search, const u8 *fmt) {
    QMap<QChar, QString> values;
    values[QLatin1Char('s')] = qs(search);
    values[QLatin1Char('t')] = qs(program);
    set(b, Behavior::formatTitle(qs(fmt), values).trimmed());
}
void WINAPI bufFormatPeername(Buf *b, uintptr_t socket) {
    sockaddr_storage address{};
    int length = sizeof address;
    char host[INET6_ADDRSTRLEN] = {};
    if (getpeername(static_cast<SOCKET>(socket), reinterpret_cast<sockaddr *>(&address), &length) == 0) {
        if (address.ss_family == AF_INET) inet_ntop(AF_INET, &reinterpret_cast<sockaddr_in *>(&address)->sin_addr, host, sizeof host);
        else if (address.ss_family == AF_INET6) inet_ntop(AF_INET6, &reinterpret_cast<sockaddr_in6 *>(&address)->sin6_addr, host, sizeof host);
    }
    set(b, std::string(host));
}
void WINAPI bufEscapeHtml(Buf *b, const u8 *s) {
    std::string out;
    for (const char *p = cs(s); *p; ++p) {
        switch (*p) {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '"': out += "&quot;"; break;
        case '\'': out += "&#39;"; break;
        default: out += *p;
        }
    }
    set(b, out);
}
bool isSep(char c) { return c == '\\' || c == '/'; }
void WINAPI bufPathCatFilename(Buf *b, const u8 *path, const u8 *name) {
    std::string out = cs(path);
    if (!out.empty() && !isSep(out.back()) && *cs(name)) out += '\\';
    out += cs(name);
    set(b, out);
}
// "." and ".." taken out, separators made single backslashes; ".." never goes above the start.
void WINAPI bufPathCanonicalize(Buf *b) {
    std::vector<std::string> parts;
    std::string part;
    const std::string in(reinterpret_cast<const char *>(b->buf), b->len);
    auto flush = [&] {
        if (part == "..") {
            if (!parts.empty()) parts.pop_back();
        } else if (!part.empty() && part != ".") {
            parts.push_back(part);
        }
        part.clear();
    };
    for (char c : in) {
        if (isSep(c)) flush();
        else part += c;
    }
    flush();
    std::string out;
    for (const std::string &p : parts) {
        if (!out.empty()) out += '\\';
        out += p;
    }
    set(b, out);
}
void WINAPI stringPathPart(const u8 *file, Buf *b) {
    const std::string s = cs(file);
    const size_t at = s.find_last_of("\\/");
    set(b, at == std::string::npos ? std::string() : s.substr(0, at));
}
// The `\\?\` form, so the path is taken as written (no relative parts, no device names).
void WINAPI stringWin32Namespace(const u8 *path, Buf *b) {
    std::string s = cs(path);
    for (char &c : s)
        if (c == '/') c = '\\';
    if (s.rfind("\\\\?\\", 0) == 0) set(b, s);
    else if (s.rfind("\\\\", 0) == 0) set(b, "\\\\?\\UNC\\" + s.substr(2));
    else set(b, "\\\\?\\" + s);
}
u8 *WINAPI stringExtension(const u8 *name) {
    const char *s = cs(name), *dot = nullptr;
    for (const char *p = s; *p; ++p) {
        if (*p == '.') dot = p;
        else if (isSep(*p)) dot = nullptr;
    }
    return reinterpret_cast<u8 *>(const_cast<char *>(dot ? dot + 1 : s + std::strlen(s)));
}
int WINAPI stringIsUrlScheme(const u8 *u) {
    const char *s = cs(u);
    if (!std::isalpha(static_cast<unsigned char>(*s))) return 0;
    const char *p = s + 1;
    while (std::isalnum(static_cast<unsigned char>(*p)) || *p == '+' || *p == '-' || *p == '.') ++p;
    // A drive letter is not a scheme.
    return p - s > 1 && p[0] == ':' && p[1] == '/' && p[2] == '/';
}
int WINAPI stringCompareNocaseSla(const u8 *a, const u8 *lowerB) {
    const char *s = cs(a), *t = cs(lowerB);
    for (;; ++s, ++t) {
        const int x = std::tolower(static_cast<unsigned char>(*s)), y = static_cast<unsigned char>(*t);
        if (x != y) return x < y ? -1 : 1;
        if (!x) return 0;
    }
}
int WINAPI stringCompare(const u8 *a, const u8 *b) {
    const int c = std::strcmp(cs(a), cs(b));
    return c < 0 ? -1 : c > 0 ? 1 : 0;
}
// Names in the order people expect: case and accents ignored, digit runs by value.
int WINAPI stringCompareNice(const u8 *a, uintptr_t an, const u8 *b, uintptr_t bn) {
    const QString x = QString::fromUtf8(reinterpret_cast<const char *>(a), static_cast<qsizetype>(an));
    const QString y = QString::fromUtf8(reinterpret_cast<const char *>(b), static_cast<qsizetype>(bn));
    const int c = CompareStringEx(LOCALE_NAME_USER_DEFAULT, NORM_IGNORECASE | SORT_DIGITSASNUMBERS, reinterpret_cast<LPCWSTR>(x.utf16()),
                                  static_cast<int>(x.size()), reinterpret_cast<LPCWSTR>(y.utf16()), static_cast<int>(y.size()), nullptr, nullptr, 0);
    return c == CSTR_LESS_THAN ? -1 : c == CSTR_GREATER_THAN ? 1 : 0;
}
u8 *WINAPI stringSkipWs(const u8 *p) {
    while (p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) ++p;
    return const_cast<u8 *>(p);
}
u8 *WINAPI stringRealloc(u8 *old, const u8 *s) {
    const size_t n = std::strlen(cs(s));
    auto *out = static_cast<u8 *>(std::malloc(n + 1));
    std::memcpy(out, cs(s), n + 1);
    std::free(old);
    return out;
}
int WINAPI stringParseCheck(const u8 **pp, const u8 *word) {
    const size_t n = std::strlen(cs(word));
    if (std::strncmp(cs(*pp), cs(word), n) != 0) return 0;
    *pp += n;
    return 1;
}
Qword WINAPI stringParseQword(const u8 **pp) {
    Qword n = 0;
    while (**pp >= '0' && **pp <= '9') n = n * 10 + static_cast<Qword>(*(*pp)++ - '0');
    return n;
}
DWORD WINAPI stringToDword(const u8 *s) { return static_cast<DWORD>(std::strtoul(cs(s), nullptr, 10)); }
// One comma separated item, quotes taken off; returns where the next item starts, or null after the last.
const u8 *WINAPI stringParseCsvItem(const u8 *s, Buf *b) {
    const char *p = cs(s);
    std::string item;
    while (*p == ' ' || *p == '\t') ++p;
    if (!*p) {
        bufEmpty(b);
        return nullptr;
    }
    bool quoted = false;
    for (; *p; ++p) {
        if (*p == '"') {
            if (quoted && p[1] == '"') item += *++p;
            else quoted = !quoted;
        } else if (*p == ',' && !quoted) {
            ++p;
            break;
        } else {
            item += *p;
        }
    }
    while (!item.empty() && (item.back() == ' ' || item.back() == '\t')) item.pop_back();
    set(b, item);
    return reinterpret_cast<const u8 *>(p);
}
int WINAPI unicodeIsDigit(int c) { return c >= '0' && c <= '9'; }
int WINAPI unicodeHexChar(int v) { return "0123456789ABCDEF"[v & 15]; }
int WINAPI unicodeBase64Index(int c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}
uintptr_t WINAPI safeMulPointer(uintptr_t a) { return a > SIZE_MAX / sizeof(void *) ? SIZE_MAX : a * sizeof(void *); }
uintptr_t WINAPI safeAdd(uintptr_t a, uintptr_t b) { return a > SIZE_MAX - b ? SIZE_MAX : a + b; }
void WINAPI sortMt(void **base, uintptr_t count, int(WINAPI *compare)(const void *, const void *)) {
    std::stable_sort(base, base + count, [compare](void *a, void *b) { return compare(a, b) < 0; });
}
void WINAPI versionText(Buf *b) {
    const QString v = QCoreApplication::applicationVersion();
    set(b, v.isEmpty() ? QStringLiteral("0.0.0") : v);
}

// The words a plug-in shows, by Everything's localization id; the formats keep Everything's arguments.
const u8 *WINAPI localizationString(int id) {
    static const std::map<int, const char *> words = {
        {0, "Everywhere"},
        {4, "OK"},
        {97, "Search"},
        {101, "Name"},
        {102, "Path"},
        {103, "Size"},
        {104, "Date Modified"},
        {112, "Text Files (*.txt)"},
        {113, "All Files (*.*)"},
        {114, "KB"},
        {172, "Cancel"},
        {177, "ETP server"},
        {178, "HTTP server"},
        {260, "Listen on port:"},
        {262, "Password:"},
        {268, "Log to file"},
        {270, "Log file:"},
        {272, "Start the ETP server on startup"},
        {277, "Save ETP server log"},
        {278, "Listen on port:"},
        {280, "Username:"},
        {282, "Password:"},
        {284, "Log to file"},
        {286, "Log file:"},
        {291, "Maximum log size:"},
        {293, "Save HTTP server log"},
        {350, "Allow file download"},
        {352, "Allow file download"},
        {358, "Username:"},
        {1070, "Index of"},
        {1071, "Up one folder"},
        {1072, "%s result"},
        {1073, "%s results"},
        {1074, "%s to %s of %s results"},
        {1075, "Previous"},
        {1076, "Next"},
        {1077, "Bind to interfaces:"},
        {1079, "$s?{$s - }$t"},
        {1080, "Browse..."},
        {1081, "Serve pages from:"},
        {1083, "Browse..."},
        {1085, "Default page:"},
        {1087, "Browse..."},
        {1089, "Maximum log size:"},
        {1090, "Restore defaults"},
        {1092, "Choose the folder to serve pages from"},
        {1093, "Choose the default page"},
        {1094, "Bind to interfaces:"},
        {1096, "Maximum log size:"},
        {1097, "Browse..."},
        {1098, "Restore defaults"},
        {1100, "ETP server error: %s"},
        {1101, "HTTP server error: %s"},
        {1102, "ETP client error: %s"},
        {1103, "Disconnected: %s"},
        {1114, "listen failed: %d"},
        {1115, "bind failed: %d"},
        {1116, "connect failed: %d"},
        {1117, "getaddrinfo failed: %d"},
        {1118, "The server closed the connection."},
        {1119, "socket failed: %d"},
        {1120, "WSAStartup failed: %d"},
        {1121, "Unsupported Winsock version: %d"},
        {1122, "recv failed: %d"},
        {1123, "send failed: %d"},
        {1124, "No more addresses."},
        {1125, "Wrong username or password."},
        {1156, "Enable ETP server"},
        {1158, "Enable HTTP server"},
        {2398, "Search the index from a web browser."},
        {2399, "Search the index from another computer over ETP."},
        {2400, "Everywhere server"},
    };
    const auto it = words.find(id);
    return reinterpret_cast<const u8 *>(it == words.end() ? "" : it->second);
}

// ---- Files ------------------------------------------------------------------------------------------------------------

std::wstring wide(const u8 *s) { return qs(s).toStdWString(); }
QString appData(const u8 *name) { return QDir::toNativeSeparators(QDir(g_settingsFolder).filePath(qs(name))); }
void WINAPI appDataCat(const u8 *name, Buf *b) { set(b, appData(name)); }
int WINAPI localAppDataCat(const u8 *name, Buf *b) {
    set(b, appData(name));
    return 1;
}
void WINAPI localAppDataMake(const u8 *name, const u8 *extension, Buf *b) { set(b, appData(name) + qs(extension)); }
HANDLE WINAPI openFile(const u8 *name) {
    return CreateFileW(wide(name).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                       FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
}
void WINAPI makePathToFile(const u8 *name) {
    const QString folder = QFileInfo(qs(name)).absolutePath();
    if (!folder.isEmpty()) QDir().mkpath(folder);
}
// A log over `max` bytes keeps its newest part, `delta` bytes under the limit.
void WINAPI resizeFile(const u8 *name, uintptr_t max, uintptr_t delta) {
    if (!max) return;
    QFile file(qs(name));
    if (!file.open(QIODevice::ReadWrite) || static_cast<quint64>(file.size()) <= max) return;
    const qint64 keep = static_cast<qint64>(max > delta ? max - delta : 0);
    file.seek(file.size() - keep);
    const QByteArray tail = file.read(keep);
    file.resize(0);
    file.seek(0);
    file.write(tail);
}
struct Stream {
    HANDLE file;
};
void *WINAPI streamAppendFile(const u8 *name) {
    HANDLE h = CreateFileW(wide(name).c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    return h == INVALID_HANDLE_VALUE ? nullptr : new Stream{h};
}
void WINAPI streamClose(void *s) {
    if (!s) return;
    CloseHandle(static_cast<Stream *>(s)->file);
    delete static_cast<Stream *>(s);
}
void streamWritePrintf(void *s, const u8 *f, ...) {
    if (!s) return;
    va_list ap;
    va_start(ap, f);
    const std::string text = format(cs(f), ap);
    va_end(ap);
    DWORD written = 0;
    WriteFile(static_cast<Stream *>(s)->file, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
}
void WINAPI streamFlush(void *s) {
    if (s) FlushFileBuffers(static_cast<Stream *>(s)->file);
}
// A text file as UTF-8 (UTF-16 with a byte order mark converted, a UTF-8 one taken off).
void *WINAPI basicStringFromFile(const u8 *name) {
    QFile file(qs(name));
    if (!file.open(QIODevice::ReadOnly) || file.size() > (64 << 20)) return nullptr;
    QByteArray bytes = file.readAll();
    if (bytes.startsWith("\xEF\xBB\xBF")) bytes.remove(0, 3);
    else if (bytes.startsWith("\xFF\xFE"))
        bytes = QString::fromUtf16(reinterpret_cast<const char16_t *>(bytes.constData() + 2), (bytes.size() - 2) / 2).toUtf8();
    auto *out = static_cast<uintptr_t *>(std::malloc(sizeof(uintptr_t) + static_cast<size_t>(bytes.size()) + 1));
    *out = static_cast<uintptr_t>(bytes.size());
    std::memcpy(out + 1, bytes.constData(), static_cast<size_t>(bytes.size()) + 1);
    return out;
}
void WINAPI basicStringFree(void *s) { std::free(s); }
int WINAPI registryString(HKEY root, const u8 *key, const u8 *value, Buf *b) {
    wchar_t data[1024];
    DWORD size = sizeof data;
    if (RegGetValueW(root, wide(key).c_str(), wide(value).c_str(), RRF_RT_REG_SZ, nullptr, data, &size) != ERROR_SUCCESS) return 0;
    set(b, QString::fromWCharArray(data));
    return 1;
}
void WINAPI volumeLabel(const u8 *root, Buf *b) {
    wchar_t label[MAX_PATH + 1] = {};
    std::wstring path = wide(root);
    if (!path.empty() && path.back() != L'\\') path += L'\\';
    if (!GetVolumeInformationW(path.c_str(), label, MAX_PATH + 1, nullptr, nullptr, nullptr, nullptr, 0)) label[0] = 0;
    set(b, QString::fromWCharArray(label));
}
int WINAPI filetimeToLocal(SYSTEMTIME *out, Qword ft) {
    FILETIME utc{static_cast<DWORD>(ft), static_cast<DWORD>(ft >> 32)};
    SYSTEMTIME st;
    return FileTimeToSystemTime(&utc, &st) && SystemTimeToTzSpecificLocalTime(nullptr, &st, out);
}

// ---- INI text ---------------------------------------------------------------------------------------------------------

struct Ini {
    std::map<std::string, std::string> values;  // keys in lower case
};
struct ConstString {
    const u8 *text;
    uintptr_t len;
};
std::string lower(std::string s) {
    for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}
std::string trim(const std::string &s) {
    const size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}
void *WINAPI iniOpen(u8 *text, const u8 *section) {
    auto *ini = new Ini;
    const std::string wanted = lower(cs(section));
    bool inside = false;
    const char *p = cs(text);
    while (*p) {
        const char *end = std::strchr(p, '\n');
        const std::string line = trim(std::string(p, end ? static_cast<size_t>(end - p) : std::strlen(p)));
        p = end ? end + 1 : p + std::strlen(p);
        if (line.empty() || line[0] == ';' || line[0] == '#') continue;
        if (line.front() == '[' && line.back() == ']') {
            inside = lower(trim(line.substr(1, line.size() - 2))) == wanted;
            continue;
        }
        const size_t eq = line.find('=');
        if (inside && eq != std::string::npos) ini->values[lower(trim(line.substr(0, eq)))] = trim(line.substr(eq + 1));
    }
    return ini;
}
void WINAPI iniClose(void *ini) { delete static_cast<Ini *>(ini); }
int WINAPI iniFind(void *ini, const u8 *key, ConstString *value) {
    const auto *i = static_cast<Ini *>(ini);
    const auto it = i ? i->values.find(lower(cs(key))) : decltype(i->values.end()){};
    if (!i || it == i->values.end()) return 0;
    value->text = reinterpret_cast<const u8 *>(it->second.c_str());
    value->len = it->second.size();
    return 1;
}

// ---- Winsock ------------------------------------------------------------------------------------------------------------

int WINAPI wsStartup(WORD version, WSADATA *data) { return WSAStartup(version, data); }
int WINAPI wsCleanup() { return WSACleanup(); }
int WINAPI wsLastError() { return WSAGetLastError(); }
int WINAPI wsAsyncSelect(uintptr_t s, HWND hwnd, unsigned int msg, long events) { return WSAAsyncSelect(static_cast<SOCKET>(s), hwnd, msg, events); }
int WINAPI wsGetaddrinfo(const char *node, const char *service, const ADDRINFOA *hints, ADDRINFOA **res) { return getaddrinfo(node, service, hints, res); }
void WINAPI wsFreeaddrinfo(ADDRINFOA *ai) { freeaddrinfo(ai); }
uintptr_t WINAPI wsSocket(int af, int type, int protocol) { return socket(af, type, protocol); }
int WINAPI wsBind(uintptr_t s, const sockaddr *name, int length) { return bind(static_cast<SOCKET>(s), name, length); }
int WINAPI wsListen(uintptr_t s, int backlog) { return listen(static_cast<SOCKET>(s), backlog); }
uintptr_t WINAPI wsAccept(uintptr_t s, sockaddr *address, int *length) { return accept(static_cast<SOCKET>(s), address, length); }
int WINAPI wsShutdown(uintptr_t s, int how) { return shutdown(static_cast<SOCKET>(s), how); }
int WINAPI wsClose(uintptr_t s) { return closesocket(static_cast<SOCKET>(s)); }
void WINAPI netNoDelay(uintptr_t s) {
    BOOL on = TRUE;
    setsockopt(static_cast<SOCKET>(s), IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char *>(&on), sizeof on);
}
void WINAPI netKeepAlive(uintptr_t s) {
    BOOL on = TRUE;
    setsockopt(static_cast<SOCKET>(s), SOL_SOCKET, SO_KEEPALIVE, reinterpret_cast<const char *>(&on), sizeof on);
}
int WINAPI netRecv(uintptr_t s, void *buf, uintptr_t len) {
    return recv(static_cast<SOCKET>(s), static_cast<char *>(buf), static_cast<int>(qMin<uintptr_t>(len, INT_MAX)), 0);
}
int WINAPI netSend(uintptr_t s, const void *data, uintptr_t len) {
    return send(static_cast<SOCKET>(s), static_cast<const char *>(data), static_cast<int>(qMin<uintptr_t>(len, INT_MAX)), 0);
}

// ---- Windows and dialog controls ----------------------------------------------------------------------------------------

void WINAPI registerClass(UINT style, const u8 *name, WNDPROC proc, uintptr_t extra, HICON icon, HICON small, HCURSOR cursor) {
    const std::wstring className = wide(name);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof wc;
    wc.style = style;
    wc.lpfnWndProc = proc;
    wc.cbWndExtra = static_cast<int>(extra);
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hIcon = icon;
    wc.hIconSm = small;
    wc.hCursor = cursor;
    wc.lpszClassName = className.c_str();
    RegisterClassExW(&wc);
}
HWND WINAPI createWindow(DWORD exStyle, const u8 *className, const u8 *title, DWORD style, int x, int y, int w, int h, HWND parent, HMENU menu,
                         HINSTANCE instance, LPVOID param) {
    return CreateWindowExW(exStyle, wide(className).c_str(), wide(title).c_str(), style, x, y, w, h, parent, menu,
                           instance ? instance : GetModuleHandleW(nullptr), param);
}
HWND control(const wchar_t *cls, HWND parent, int id, DWORD style, DWORD exStyle, const QString &text) {
    HWND hwnd = CreateWindowExW(exStyle, cls, reinterpret_cast<LPCWSTR>(text.utf16()), WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0, parent,
                                reinterpret_cast<HMENU>(static_cast<intptr_t>(id)), GetModuleHandleW(nullptr), nullptr);
    if (hwnd) SendMessageW(hwnd, WM_SETFONT, SendMessageW(parent, WM_GETFONT, 0, 0), TRUE);
    return hwnd;
}
HWND WINAPI createCheckbox(HWND parent, int id, DWORD style, int checked, const u8 *text) {
    HWND h = control(L"BUTTON", parent, id, WS_TABSTOP | BS_AUTOCHECKBOX | style, 0, qs(text));
    if (h) SendMessageW(h, BM_SETCHECK, checked ? BST_CHECKED : BST_UNCHECKED, 0);
    return h;
}
HWND WINAPI createStatic(HWND parent, int id, DWORD style, const u8 *text) { return control(L"STATIC", parent, id, style, 0, qs(text)); }
HWND WINAPI createEdit(HWND parent, int id, DWORD style, const u8 *text) {
    return control(L"EDIT", parent, id, WS_TABSTOP | ES_AUTOHSCROLL | style, WS_EX_CLIENTEDGE, qs(text));
}
HWND WINAPI createNumberEdit(HWND parent, int id, DWORD style, __int64 number) {
    return control(L"EDIT", parent, id, WS_TABSTOP | ES_AUTOHSCROLL | ES_NUMBER | style, WS_EX_CLIENTEDGE, QString::number(number));
}
HWND WINAPI createPasswordEdit(HWND parent, int id, DWORD style, const u8 *text) {
    return control(L"EDIT", parent, id, WS_TABSTOP | ES_AUTOHSCROLL | ES_PASSWORD | style, WS_EX_CLIENTEDGE, qs(text));
}
HWND WINAPI createButton(HWND parent, int id, DWORD style, const u8 *text) {
    return control(L"BUTTON", parent, id, WS_TABSTOP | BS_PUSHBUTTON | style, 0, qs(text));
}
void WINAPI addTooltip(HWND tooltip, HWND parent, int id, const u8 *text) {
    if (!tooltip) return;
    std::wstring t = wide(text);
    TOOLINFOW ti{};
    ti.cbSize = sizeof ti;
    ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    ti.hwnd = parent;
    ti.uId = reinterpret_cast<UINT_PTR>(GetDlgItem(parent, id));
    ti.lpszText = t.data();
    SendMessageW(tooltip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&ti));
}
// Plug-ins lay out pages in logical pixels (96 a inch) and scale by these: the screen's pixels a logical inch.
int WINAPI logicalWide() { return static_cast<int>(GetDpiForSystem()); }
int WINAPI logicalHigh() { return static_cast<int>(GetDpiForSystem()); }
int dpiOf(HWND hwnd) {
    const UINT dpi = hwnd ? GetDpiForWindow(hwnd) : 0;
    return dpi ? static_cast<int>(dpi) : static_cast<int>(GetDpiForSystem());
}
void WINAPI setDlgRect(HWND parent, int id, int x, int y, int w, int h) {
    const int dpi = dpiOf(parent);
    SetWindowPos(GetDlgItem(parent, id), nullptr, MulDiv(x, dpi, 96), MulDiv(y, dpi, 96), MulDiv(w, dpi, 96), MulDiv(h, dpi, 96), SWP_NOZORDER | SWP_NOACTIVATE);
}
int WINAPI setDlgText(HWND dlg, int id, const u8 *s) { return SetDlgItemTextW(dlg, id, wide(s).c_str()); }
void WINAPI getDlgText(HWND dlg, int id, Buf *b) {
    HWND item = GetDlgItem(dlg, id);
    const int n = item ? GetWindowTextLengthW(item) : 0;
    std::wstring text(static_cast<size_t>(n) + 1, L'\0');
    if (item) GetWindowTextW(item, text.data(), n + 1);
    set(b, QString::fromWCharArray(text.c_str()));
}
void WINAPI enableDlgItem(HWND parent, int id, int enable) {
    if (parent == g_optionsWindow && id == 1001) {
        // The Options window's Apply button, which the page asks to enable after a change.
        if (enable && g_applyEnabled) g_applyEnabled();
        return;
    }
    EnableWindow(GetDlgItem(parent, id), enable);
}
// The width of a label in logical pixels, an & (the access key mark) not counted.
int WINAPI expandDialogText(HWND parent, const u8 *text, int current) {
    HDC dc = GetDC(parent);
    HGDIOBJ old = SelectObject(dc, reinterpret_cast<HGDIOBJ>(SendMessageW(parent, WM_GETFONT, 0, 0)));
    SIZE size{};
    std::wstring t = wide(text);
    std::erase(t, L'&');
    GetTextExtentPoint32W(dc, t.c_str(), static_cast<int>(t.size()), &size);
    SelectObject(dc, old);
    ReleaseDC(parent, dc);
    return qMax(current, MulDiv(static_cast<int>(size.cx), 96, dpiOf(parent)));
}
int WINAPI browseForFolder(HWND parent, const u8 *title, const u8 *, Buf *b) {
    const std::wstring t = wide(title);
    BROWSEINFOW bi{};
    bi.hwndOwner = parent;
    bi.lpszTitle = t.c_str();
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    PIDLIST_ABSOLUTE list = SHBrowseForFolderW(&bi);
    if (!list) return 0;
    wchar_t path[MAX_PATH] = {};
    const bool ok = SHGetPathFromIDListW(list, path);
    CoTaskMemFree(list);
    if (ok) set(b, QString::fromWCharArray(path));
    return ok;
}
// The filter is pairs of nul-terminated strings, as Windows' file dialogs take them.
int fileDialog(bool save, HWND parent, const u8 *title, const u8 *initial, const u8 *filter, uintptr_t filterLen, DWORD index, const u8 *ext,
               DWORD *outIndex, Buf *b) {
    const std::wstring t = wide(title), e = wide(ext);
    const std::wstring f = QString::fromUtf8(reinterpret_cast<const char *>(filter), static_cast<qsizetype>(filterLen)).toStdWString() + L'\0';
    wchar_t file[32768] = {};
    const std::wstring start = wide(initial);
    wcsncpy(file, start.c_str(), 32767);
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = parent;
    ofn.lpstrFilter = f.c_str();
    ofn.nFilterIndex = index;
    ofn.lpstrFile = file;
    ofn.nMaxFile = 32768;
    ofn.lpstrTitle = t.c_str();
    ofn.lpstrDefExt = e.empty() ? nullptr : e.c_str();
    ofn.Flags = OFN_EXPLORER | OFN_HIDEREADONLY | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    if (!(save ? GetSaveFileNameW(&ofn) : GetOpenFileNameW(&ofn))) return 0;
    if (outIndex) *outIndex = ofn.nFilterIndex;
    set(b, QString::fromWCharArray(file));
    return 1;
}
int WINAPI saveFileName(HWND parent, const u8 *title, const u8 *initial, u8 *filter, uintptr_t len, DWORD index, const u8 *ext, DWORD *out, Buf *b) {
    return fileDialog(true, parent, title, initial, filter, len, index, ext, out, b);
}
int WINAPI openFileName(HWND parent, const u8 *title, const u8 *initial, const u8 *filter, uintptr_t len, DWORD index, const u8 *ext, DWORD *out,
                        Buf *b) {
    return fileDialog(false, parent, title, initial, filter, len, index, ext, out, b);
}
int taskDialog(HWND parent, UINT flags, const u8 *caption, const u8 *mainTask, const u8 *f, ...) {
    va_list ap;
    va_start(ap, f);
    QString text = QString::fromStdString(format(cs(f), ap));
    va_end(ap);
    if (mainTask && *mainTask) text = qs(mainTask) + QStringLiteral("\n\n") + text;
    return MessageBoxW(parent, reinterpret_cast<LPCWSTR>(text.utf16()), wide(caption).c_str(), flags);
}

// ---- The index ----------------------------------------------------------------------------------------------------------

// Work for a backend connection, done on a thread of its own (a connection's socket stays on the thread it was made in).
class Worker {
public:
    Worker() : m_thread([this] { run(); }) {}
    ~Worker() {
        {
            std::lock_guard lock(m_mutex);
            m_stop = true;
        }
        m_wake.notify_all();
        m_thread.join();
    }
    void post(std::function<void(ev::Client &)> job) {
        {
            std::lock_guard lock(m_mutex);
            m_jobs.push_back(std::move(job));
        }
        m_wake.notify_all();
    }
    void wait(std::function<void(ev::Client &)> job) {
        std::mutex done;
        std::condition_variable finished;
        bool over = false;
        post([&](ev::Client &client) {
            job(client);
            std::lock_guard lock(done);
            over = true;
            finished.notify_all();
        });
        std::unique_lock lock(done);
        finished.wait(lock, [&] { return over; });
    }

private:
    void run() {
        ev::Client client(g_socket);
        for (;;) {
            std::function<void(ev::Client &)> job;
            {
                std::unique_lock lock(m_mutex);
                m_wake.wait(lock, [this] { return m_stop || !m_jobs.empty(); });
                if (m_jobs.empty()) return;
                job = std::move(m_jobs.front());
                m_jobs.pop_front();
            }
            job(client);
        }
    }
    std::mutex m_mutex;
    std::condition_variable m_wake;
    std::deque<std::function<void(ev::Client &)>> m_jobs;
    bool m_stop = false;
    std::thread m_thread;
};

constexpr quint32 PageRows = 256;
constexpr quint32 MaxFolderRows = 1000000;
qint32 utcOffset() { return QDateTime::currentDateTime().offsetFromUtc(); }

// A row's name and folder as Everything gives them: backslashes, a drive's own name "C:", its entries' folder "C:".
QByteArray backslashes(QByteArray path) {
    path.replace('/', '\\');
    return path;
}
QByteArray rowName(const ev::Row &row) {
    QByteArray p = backslashes(row.path);
    while (p.size() > 1 && p.endsWith('\\')) p.chop(1);
    const qsizetype at = p.lastIndexOf('\\');
    return at < 0 ? p : p.mid(at + 1);
}
QByteArray rowFolder(const ev::Row &row) {
    QByteArray p = backslashes(row.path);
    while (p.size() > 1 && p.endsWith('\\')) p.chop(1);
    const qsizetype at = p.lastIndexOf('\\');
    return at < 0 ? QByteArray() : p.left(at);
}
struct Fd {
    Qword size, created, modified, accessed;
    DWORD attributes;
};
Fd rowFd(const ev::Row &row) {
    DWORD attributes = row.attrs;
    if (row.isDir()) attributes |= FILE_ATTRIBUTE_DIRECTORY;
    return {row.size, static_cast<Qword>(row.created), static_cast<Qword>(row.mtime), static_cast<Qword>(row.accessed), attributes};
}
// A path as a quoted search term (no name on Windows holds a quote).
QString quoted(QString path) {
    path.replace(QLatin1Char('/'), QLatin1Char('\\'));
    path.remove(QLatin1Char('"'));
    return QLatin1Char('"') + path + QLatin1Char('"');
}
QString withRoot(QString path) {
    path.replace(QLatin1Char('/'), QLatin1Char('\\'));
    if (path.size() == 2 && path[1] == QLatin1Char(':')) path += QLatin1Char('\\');
    return path;
}

Worker *g_db = nullptr;
int g_db_ref = 0;
Worker &db() {
    if (!g_db) g_db = new Worker;
    return *g_db;
}

// Whether `path` is in the index as a folder (or a file), as the caller may see it.
bool exists(const u8 *path, bool folder) {
    const QString p = withRoot(qs(path));
    if (p.isEmpty()) return folder;
    bool found = false;
    db().wait([&](ev::Client &client) {
        ev::Results results;
        QString error;
        // A drive is asked for among the roots: a term ending in a separator means what is inside it.
        const bool drive = p.size() == 3 && p[1] == QLatin1Char(':');
        if (drive && !folder) return;
        const QString query = drive ? QStringLiteral("root:") : (folder ? QStringLiteral("folder: wfn:") : QStringLiteral("file: wfn:")) + quoted(p);
        if (!client.search(query, ev::Fresh, ev::SortName, utcOffset(), 0, drive ? 64 : 4, &results, &error)) return;
        for (const ev::Row &row : results.rows) {
            QByteArray rp = backslashes(row.path);
            if (rp.size() > 3 && rp.endsWith('\\')) rp.chop(1);
            found = found || QString::fromUtf8(rp).compare(p, Qt::CaseInsensitive) == 0 || QString::fromUtf8(rp).compare(p + QLatin1Char('\\'), Qt::CaseInsensitive) == 0;
        }
    });
    return found;
}
int WINAPI dbFolderExists(void *, const u8 *path) { return exists(path, true); }
int WINAPI dbFileExists(void *, const u8 *path) { return exists(path, false); }
void *WINAPI dbAddRef() {
    ++g_db_ref;
    return &db();
}
void WINAPI dbRelease(void *) { --g_db_ref; }

struct DbFind {
    std::vector<std::pair<QByteArray, Fd>> items;
    size_t at = 0;
};
void fill(DbFind *f, Buf *name, Fd *fd) {
    set(name, f->items[f->at].first);
    *fd = f->items[f->at].second;
}
// What is directly in `path` ("" for the drives), or null when there is nothing.
void *WINAPI dbFindFirst(void *, const u8 *path, Buf *name, Fd *fd) {
    auto *f = new DbFind;
    const QString p = withRoot(qs(path));
    const QString query = p.isEmpty() ? QStringLiteral("root:") : QStringLiteral("parent:") + quoted(p.endsWith(QLatin1Char('\\')) ? p : p + QLatin1Char('\\'));
    db().wait([&](ev::Client &client) {
        QString error;
        quint32 at = 0;
        for (;;) {
            ev::Results page;
            if (!client.search(query, at == 0 ? ev::Fresh : 0, ev::SortName, utcOffset(), at, PageRows * 16, &page, &error) || page.rows.isEmpty()) break;
            for (const ev::Row &row : page.rows) f->items.emplace_back(rowName(row), rowFd(row));
            at += static_cast<quint32>(page.rows.size());
            if (at >= page.total || at >= MaxFolderRows) break;
        }
    });
    if (f->items.empty()) {
        delete f;
        return nullptr;
    }
    fill(f, name, fd);
    return f;
}
int WINAPI dbFindNext(void *h, Buf *name, Fd *fd) {
    auto *f = static_cast<DbFind *>(h);
    if (!f || ++f->at >= f->items.size()) return 0;
    fill(f, name, fd);
    return 1;
}
void WINAPI dbFindClose(void *h) { delete static_cast<DbFind *>(h); }
uintptr_t WINAPI dbFindCount(void *h) { return h ? static_cast<DbFind *>(h)->items.size() : 0; }

// Everything's built-in properties by type number; a property is its number.
struct Property {
    int type;
};
const Property g_properties[] = {{0}, {1}, {2}, {3}, {4}, {5}, {6}, {7}, {8}, {9}, {10}, {11}, {12}};
const Property *WINAPI propertyBuiltin(int type) { return type >= 0 && type <= 12 ? &g_properties[type] : nullptr; }
int WINAPI propertyType(const Property *p) { return p ? p->type : -1; }
quint8 sortKey(const Property *p) {
    switch (p ? p->type : 0) {
    case 1: return ev::SortPath;
    case 2: return ev::SortSize;
    case 3: return ev::SortExtension;
    case 5: return ev::SortModified;
    case 6: return ev::SortCreated;
    case 7: return ev::SortAccessed;
    case 8: return ev::SortAttributes;
    case 9: return ev::SortRecentlyChanged;
    case 10: return ev::SortRunCount;
    case 11: return ev::SortDateRun;
    default: return ev::SortName;
    }
}

using QueryEvent = void(WINAPI *)(void *user, int type);
struct DbQuery {
    QueryEvent event;
    void *user;
    Worker worker;
    std::mutex mutex;  // guards what follows
    QString search;
    quint8 flags = 0, sort = ev::SortName;
    int match = 0;
    bool none = false;  // an empty search with "hide empty search results": no results, nothing asked
    quint64 total = 0, generation = 0;
    std::map<quint32, QVector<ev::Row>> pages;
};
std::set<DbQuery *> g_queries;
std::mutex g_queriesMutex;

void *WINAPI queryCreate(void *, QueryEvent event, void *user) {
    auto *q = new DbQuery;
    q->event = event;
    q->user = user;
    std::lock_guard lock(g_queriesMutex);
    g_queries.insert(q);
    return q;
}
void WINAPI queryDestroy(void *h) {
    auto *q = static_cast<DbQuery *>(h);
    {
        std::lock_guard lock(g_queriesMutex);
        g_queries.erase(q);
    }
    delete q;
}
void WINAPI queryCancel(void *) {}
// Runs the search again from the top on the query's thread, then tells the plug-in, on the host's main thread, with `type`.
void runQuery(DbQuery *q, int type) {
    quint64 generation;
    {
        std::lock_guard lock(q->mutex);
        generation = ++q->generation;
        q->pages.clear();
        q->total = 0;
    }
    q->worker.post([q, type, generation](ev::Client &client) {
        QString search, error;
        quint8 flags, sort;
        int match;
        bool none;
        {
            std::lock_guard lock(q->mutex);
            if (generation != q->generation) return;
            search = q->search;
            flags = q->flags;
            sort = q->sort;
            match = q->match;
            none = q->none;
        }
        client.setMatchOverride(match);
        ev::Results results;
        const bool ok = !none && client.search(search, static_cast<quint8>(flags | ev::Fresh), sort, utcOffset(), 0, PageRows, &results, &error);
        {
            std::lock_guard lock(q->mutex);
            if (generation != q->generation) return;
            q->total = ok ? results.total : 0;
            if (ok) q->pages[0] = results.rows;
        }
        PostMessageW(g_events, DbEventMessage, reinterpret_cast<WPARAM>(q), static_cast<LPARAM>(type));
    });
}
void WINAPI querySearch(void *h, int matchCase, int wholeWord, int matchPath, int diacritics, int prefix, int suffix, int punctuation, int whitespace,
                        int regex, int, int, int, const u8 *search, int, const Property *sort, int ascending, const Property *, int, const Property *, int,
                        int, int, int, int, int, int, int, int, int, int) {
    auto *q = static_cast<DbQuery *>(h);
    {
        std::lock_guard lock(q->mutex);
        q->search = qs(search);
        q->flags = static_cast<quint8>((matchCase ? ev::MatchCase : 0) | (wholeWord ? ev::WholeWord : 0) | (matchPath ? ev::MatchPath : 0) |
                                       (regex ? ev::Regex : 0) | (ascending ? 0 : ev::Descending));
        q->sort = sortKey(sort);
        q->match = (diacritics ? 1 : 0) | (prefix ? 2 : 0) | (suffix ? 4 : 0) | (punctuation ? 8 : 0) | (whitespace ? 16 : 0);
        q->none = false;
    }
    runQuery(q, 5);  // EVERYTHING_PLUGIN_DB_QUERY_EVENT_QUERY_COMPLETE
}
// The same with a filter, which is searched together with the text (as a group, so its OR does not reach the text).
void WINAPI querySearch2(void *h, int matchCase, int wholeWord, int matchPath, int diacritics, int prefix, int suffix, int punctuation, int whitespace,
                         int regex, int hideEmpty, int, int, const u8 *search, DWORD, const u8 *filter, const u8 *, const Property *, int, int, int,
                         const Property *sort, int ascending, const Property *, int, const Property *, int, int, int, int, int, int, int, int, int, int,
                         int, int, int, int, int) {
    auto *q = static_cast<DbQuery *>(h);
    const QString text = qs(search).trimmed(), filterText = qs(filter).trimmed();
    {
        std::lock_guard lock(q->mutex);
        q->search = filterText.isEmpty() ? text : text.isEmpty() ? filterText : QStringLiteral("<%1> <%2>").arg(filterText, text);
        q->flags = static_cast<quint8>((matchCase ? ev::MatchCase : 0) | (wholeWord ? ev::WholeWord : 0) | (matchPath ? ev::MatchPath : 0) |
                                       (regex ? ev::Regex : 0) | (ascending ? 0 : ev::Descending));
        q->sort = sortKey(sort);
        q->match = (diacritics ? 1 : 0) | (prefix ? 2 : 0) | (suffix ? 4 : 0) | (punctuation ? 8 : 0) | (whitespace ? 16 : 0);
        q->none = hideEmpty && text.isEmpty();
    }
    runQuery(q, 5);
}
void WINAPI querySort(void *h, const Property *sort, int ascending, const Property *, int, const Property *, int, int, int, int, int) {
    auto *q = static_cast<DbQuery *>(h);
    {
        std::lock_guard lock(q->mutex);
        q->sort = sortKey(sort);
        q->flags = static_cast<quint8>((q->flags & ~ev::Descending) | (ascending ? 0 : ev::Descending));
    }
    runQuery(q, 6);  // EVERYTHING_PLUGIN_DB_QUERY_EVENT_SORT_COMPLETE
}
int WINAPI queryIsFastSort(void *, const Property *) { return 1; }
uintptr_t WINAPI queryCount(const void *h) {
    auto *q = static_cast<DbQuery *>(const_cast<void *>(h));
    std::lock_guard lock(q->mutex);
    return static_cast<uintptr_t>(q->total);
}
// The row at `index`, read from the backend a page at a time.
bool row(DbQuery *q, uintptr_t index, ev::Row *out) {
    const quint32 page = static_cast<quint32>(index / PageRows);
    {
        std::lock_guard lock(q->mutex);
        if (index >= q->total) return false;
        const auto it = q->pages.find(page);
        if (it != q->pages.end()) {
            const qsizetype at = static_cast<qsizetype>(index % PageRows);
            if (at >= it->second.size()) return false;
            *out = it->second.at(at);
            return true;
        }
    }
    QVector<ev::Row> rows;
    quint64 generation;
    {
        std::lock_guard lock(q->mutex);
        generation = q->generation;
    }
    q->worker.wait([&](ev::Client &client) {
        QString search, error;
        quint8 flags, sort;
        {
            std::lock_guard lock(q->mutex);
            if (generation != q->generation) return;
            search = q->search;
            flags = q->flags;
            sort = q->sort;
        }
        ev::Results results;
        if (client.search(search, flags, sort, utcOffset(), page * PageRows, PageRows, &results, &error)) rows = results.rows;
    });
    std::lock_guard lock(q->mutex);
    if (generation != q->generation) return false;
    q->pages[page] = rows;
    const qsizetype at = static_cast<qsizetype>(index % PageRows);
    if (at >= rows.size()) return false;
    *out = rows.at(at);
    return true;
}
void WINAPI queryName(void *h, uintptr_t index, Buf *b) {
    ev::Row r;
    if (row(static_cast<DbQuery *>(h), index, &r)) set(b, rowName(r));
    else bufEmpty(b);
}
void WINAPI queryPath(void *h, uintptr_t index, Buf *b) {
    ev::Row r;
    if (row(static_cast<DbQuery *>(h), index, &r)) set(b, rowFolder(r));
    else bufEmpty(b);
}
void WINAPI queryFd(void *h, uintptr_t index, Fd *fd) {
    ev::Row r;
    *fd = row(static_cast<DbQuery *>(h), index, &r) ? rowFd(r) : Fd{};
}
int WINAPI queryIsFolder(void *h, uintptr_t index) {
    ev::Row r;
    return row(static_cast<DbQuery *>(h), index, &r) && r.isDir();
}

Qword WINAPI queryRecentlyChanged(void *h, uintptr_t index) {
    ev::Row r;
    return row(static_cast<DbQuery *>(h), index, &r) ? static_cast<Qword>(r.recent) : 0;
}
// Rows come from the index, not from file lists.
void WINAPI queryFileListName(void *, uintptr_t, Buf *b) { bufEmpty(b); }
int WINAPI dbGetIndexedFd(void *, const u8 *path, Fd *fd) {
    const QString p = withRoot(qs(path));
    if (p.isEmpty()) return 0;
    bool found = false;
    db().wait([&](ev::Client &client) {
        ev::Results results;
        QString error;
        const bool drive = p.size() == 3 && p[1] == QLatin1Char(':');
        if (!client.search(drive ? QStringLiteral("root:") : QStringLiteral("wfn:") + quoted(p), ev::Fresh, ev::SortName, utcOffset(), 0, drive ? 64 : 4,
                           &results, &error))
            return;
        for (const ev::Row &r : results.rows) {
            QByteArray rp = backslashes(r.path);
            if (rp.size() > 3 && rp.endsWith('\\')) rp.chop(1);
            const QString have = QString::fromUtf8(rp);
            if (!found && (have.compare(p, Qt::CaseInsensitive) == 0 || have.compare(p + QLatin1Char('\\'), Qt::CaseInsensitive) == 0)) {
                *fd = rowFd(r);
                found = true;
            }
        }
    });
    return found;
}
// Folder sizes are in the index.
int WINAPI dbIsIndexFolderSize(void *) { return 1; }

struct AnsiBuf {
    char *buf;
    uintptr_t len;
    uintptr_t size;
    char stack[MAX_PATH];
};
void WINAPI ansiInit(AnsiBuf *b) {
    b->buf = b->stack;
    b->len = 0;
    b->size = MAX_PATH;
    b->stack[0] = 0;
}
void WINAPI ansiKill(AnsiBuf *b) {
    if (b->buf != b->stack && b->size) std::free(b->buf);
    ansiInit(b);
}
// In the system's ANSI code page, as an old FTP client reads names.
void WINAPI ansiCopy(AnsiBuf *b, const u8 *s) {
    const std::wstring w = wide(s);
    const int n = WideCharToMultiByte(CP_ACP, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    ansiKill(b);
    if (static_cast<uintptr_t>(n) + 1 > b->size) {
        b->buf = static_cast<char *>(std::malloc(static_cast<size_t>(n) + 1));
        b->size = static_cast<uintptr_t>(n) + 1;
    }
    WideCharToMultiByte(CP_ACP, 0, w.c_str(), static_cast<int>(w.size()), b->buf, n, nullptr, nullptr);
    b->buf[n] = 0;
    b->len = static_cast<uintptr_t>(n);
}
void WINAPI bufCopyN(Buf *b, const u8 *s, uintptr_t n) { set(b, reinterpret_cast<const char *>(s), n); }
// Copies `s` to `d` and returns where its terminator went, for appending.
u8 *WINAPI stringCopy(u8 *d, const u8 *s) {
    const size_t n = std::strlen(cs(s));
    std::memcpy(d, cs(s), n + 1);
    return d + n;
}
int WINAPI stringToInt(const u8 *s) { return static_cast<int>(std::strtol(cs(s), nullptr, 10)); }
Qword WINAPI stringToQword(const u8 *s) { return std::strtoull(cs(s), nullptr, 10); }
int WINAPI unicodeIsAsciiWs(int c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f'; }
void WINAPI parseSockaddrIn(const u8 *s, sockaddr_in *address) {
    std::memset(address, 0, sizeof *address);
    address->sin_family = AF_INET;
    inet_pton(AF_INET, cs(s), &address->sin_addr);
}
void WINAPI parseSockaddrIn6(const u8 *s, sockaddr_in6 *address) {
    std::memset(address, 0, sizeof *address);
    address->sin6_family = AF_INET6;
    std::string host = cs(s);
    if (host.size() > 1 && host.front() == '[' && host.back() == ']') host = host.substr(1, host.size() - 2);
    inet_pton(AF_INET6, host.c_str(), &address->sin6_addr);
}
int WINAPI setFilePointer(HANDLE h, Qword position, int method) {
    LARGE_INTEGER at;
    at.QuadPart = static_cast<LONGLONG>(position);
    return SetFilePointerEx(h, at, nullptr, static_cast<DWORD>(method)) ? 1 : 0;
}
int WINAPI wsConnect(uintptr_t s, const sockaddr *name, int length) { return connect(static_cast<SOCKET>(s), name, length); }
int WINAPI wsGetpeername(uintptr_t s, sockaddr *name, int *length) { return getpeername(static_cast<SOCKET>(s), name, length); }
int WINAPI wsGetsockname(uintptr_t s, sockaddr *name, int *length) { return getsockname(static_cast<SOCKET>(s), name, length); }
unsigned short WINAPI wsNtohs(unsigned short n) { return ntohs(n); }

template <typename F>
void *fn(F f) {
    return reinterpret_cast<void *>(f);
}
}  // namespace

namespace {
// A window, not a thread message, so the event also arrives while a dialog of the plug-in runs its own message loop.
LRESULT CALLBACK eventsProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message != DbEventMessage) return DefWindowProcW(hwnd, message, wParam, lParam);
    auto *q = reinterpret_cast<DbQuery *>(wParam);
    {
        std::lock_guard lock(g_queriesMutex);
        if (!g_queries.count(q)) return 0;
    }
    if (q->event) q->event(q->user, static_cast<int>(lParam));
    return 0;
}
}  // namespace

void start(const QString &settingsFolder, const QString &socket, DWORD mainThread) {
    g_settingsFolder = settingsFolder;
    g_socket = socket;
    g_mainThread = mainThread;
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = eventsProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"EverywherePluginHostEvents";
    RegisterClassExW(&wc);
    g_events = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
}

void setOptionsWindow(HWND options, std::function<void()> applyEnabled) {
    g_optionsWindow = options;
    g_applyEnabled = std::move(applyEnabled);
}

void stop() {
    delete g_db;
    g_db = nullptr;
    if (g_events) DestroyWindow(g_events);
    g_events = nullptr;
}

void add(std::map<std::string, void *> &t) {
    const std::pair<const char *, void *> more[] = {
        {"utf8_buf_init", fn(&bufInit)},
        {"utf8_buf_kill", fn(&bufKill)},
        {"utf8_buf_empty", fn(&bufEmpty)},
        {"utf8_buf_grow_length", fn(&bufGrowLength)},
        {"utf8_buf_copy_utf8_string", fn(&bufCopy)},
        {"utf8_buf_printf", fn(&bufPrintf)},
        {"utf8_buf_vprintf", fn(&bufVprintf)},
        {"utf8_buf_format_title", fn(&bufFormatTitle)},
        {"utf8_buf_format_qword", fn(&bufFormatQword)},
        {"utf8_buf_format_size", fn(&bufFormatSize)},
        {"utf8_buf_format_filetime", fn(&bufFormatFiletime)},
        {"utf8_buf_format_peername", fn(&bufFormatPeername)},
        {"utf8_buf_escape_html", fn(&bufEscapeHtml)},
        {"utf8_buf_path_cat_filename", fn(&bufPathCatFilename)},
        {"utf8_buf_path_canonicalize", fn(&bufPathCanonicalize)},
        {"utf8_string_get_path_part", fn(&stringPathPart)},
        {"utf8_string_get_win32_file_namespace", fn(&stringWin32Namespace)},
        {"utf8_string_get_extension", fn(&stringExtension)},
        {"utf8_string_is_url_scheme_name_with_double_forward_slash", fn(&stringIsUrlScheme)},
        {"utf8_string_compare_nocase_s_sla", fn(&stringCompareNocaseSla)},
        {"utf8_string_compare", fn(&stringCompare)},
        {"utf8_string_compare_nice_n_n", fn(&stringCompareNice)},
        {"utf8_string_skip_ascii_ws", fn(&stringSkipWs)},
        {"utf8_string_realloc_utf8_string", fn(&stringRealloc)},
        {"utf8_string_parse_check", fn(&stringParseCheck)},
        {"utf8_string_parse_qword", fn(&stringParseQword)},
        {"utf8_string_to_dword", fn(&stringToDword)},
        {"utf8_string_parse_csv_item", fn(&stringParseCsvItem)},
        {"utf8_basic_string_get_text_plain_file", fn(&basicStringFromFile)},
        {"utf8_basic_string_free", fn(&basicStringFree)},
        {"unicode_is_digit", fn(&unicodeIsDigit)},
        {"unicode_hex_char", fn(&unicodeHexChar)},
        {"unicode_base64_index", fn(&unicodeBase64Index)},
        {"safe_uintptr_mul_sizeof_pointer", fn(&safeMulPointer)},
        {"safe_uintptr_add", fn(&safeAdd)},
        {"os_sort_MT", fn(&sortMt)},
        {"debug_printf", fn(&debugPrintf)},
        {"debug_color_printf", fn(&debugColorPrintf)},
        {"debug_is_verbose", fn(&debugIsVerbose)},
        {"version_get_text", fn(&versionText)},
        {"localization_get_string", fn(&localizationString)},
        {"os_get_app_data_path_cat_filename", fn(&appDataCat)},
        {"os_get_local_app_data_path_cat_filename", fn(&localAppDataCat)},
        {"os_get_local_app_data_path_cat_make_filename", fn(&localAppDataMake)},
        {"os_open_file", fn(&openFile)},
        {"os_make_sure_path_to_file_exists", fn(&makePathToFile)},
        {"os_resize_file", fn(&resizeFile)},
        {"os_registry_get_string", fn(&registryString)},
        {"os_get_volume_label", fn(&volumeLabel)},
        {"os_filetime_to_localtime", fn(&filetimeToLocal)},
        {"output_stream_append_file", fn(&streamAppendFile)},
        {"output_stream_close", fn(&streamClose)},
        {"output_stream_write_printf", fn(&streamWritePrintf)},
        {"output_stream_flush", fn(&streamFlush)},
        {"ini_open", fn(&iniOpen)},
        {"ini_close", fn(&iniClose)},
        {"ini_find_keyvalue", fn(&iniFind)},
        {"os_winsock_WSAStartup", fn(&wsStartup)},
        {"os_winsock_WSACleanup", fn(&wsCleanup)},
        {"os_winsock_WSAGetLastError", fn(&wsLastError)},
        {"os_winsock_WSAAsyncSelect", fn(&wsAsyncSelect)},
        {"os_winsock_getaddrinfo", fn(&wsGetaddrinfo)},
        {"os_winsock_freeaddrinfo", fn(&wsFreeaddrinfo)},
        {"os_winsock_socket", fn(&wsSocket)},
        {"os_winsock_bind", fn(&wsBind)},
        {"os_winsock_listen", fn(&wsListen)},
        {"os_winsock_accept", fn(&wsAccept)},
        {"os_winsock_shutdown", fn(&wsShutdown)},
        {"os_winsock_closesocket", fn(&wsClose)},
        {"network_set_tcp_nodelay", fn(&netNoDelay)},
        {"network_set_keepalive", fn(&netKeepAlive)},
        {"network_recv", fn(&netRecv)},
        {"network_send", fn(&netSend)},
        {"os_register_class", fn(&registerClass)},
        {"os_create_window", fn(&createWindow)},
        {"os_create_checkbox", fn(&createCheckbox)},
        {"os_create_static", fn(&createStatic)},
        {"os_create_edit", fn(&createEdit)},
        {"os_create_number_edit", fn(&createNumberEdit)},
        {"os_create_password_edit", fn(&createPasswordEdit)},
        {"os_create_button", fn(&createButton)},
        {"os_add_tooltip", fn(&addTooltip)},
        {"os_get_logical_wide", fn(&logicalWide)},
        {"os_get_logical_high", fn(&logicalHigh)},
        {"os_set_dlg_rect", fn(&setDlgRect)},
        {"os_set_dlg_text", fn(&setDlgText)},
        {"os_get_dlg_text", fn(&getDlgText)},
        {"os_enable_or_disable_dlg_item", fn(&enableDlgItem)},
        {"os_expand_dialog_text_logical_wide_no_prefix", fn(&expandDialogText)},
        {"os_browse_for_folder", fn(&browseForFolder)},
        {"os_get_save_file_name", fn(&saveFileName)},
        {"os_get_open_file_name", fn(&openFileName)},
        {"ui_task_dialog_show", fn(&taskDialog)},
        {"db_add_local_ref", fn(&dbAddRef)},
        {"db_release", fn(&dbRelease)},
        {"db_folder_exists", fn(&dbFolderExists)},
        {"db_file_exists", fn(&dbFileExists)},
        {"db_find_first_file", fn(&dbFindFirst)},
        {"db_find_next_file", fn(&dbFindNext)},
        {"db_find_close", fn(&dbFindClose)},
        {"db_find_get_count", fn(&dbFindCount)},
        {"db_query_create", fn(&queryCreate)},
        {"db_query_destroy", fn(&queryDestroy)},
        {"db_query_cancel", fn(&queryCancel)},
        {"db_query_search", fn(&querySearch)},
        {"db_query_sort", fn(&querySort)},
        {"db_query_is_fast_sort", fn(&queryIsFastSort)},
        {"db_query_get_result_count", fn(&queryCount)},
        {"db_query_get_result_name", fn(&queryName)},
        {"db_query_get_result_path", fn(&queryPath)},
        {"db_query_get_result_indexed_fd", fn(&queryFd)},
        {"db_query_is_folder_result", fn(&queryIsFolder)},
        {"property_get_builtin_type", fn(&propertyBuiltin)},
        {"property_get_type", fn(&propertyType)},
        // What the ETP server plug-in asks for beyond the HTTP server's.
        {"db_query_search2", fn(&querySearch2)},
        {"db_query_get_result_date_recently_changed", fn(&queryRecentlyChanged)},
        {"db_query_get_result_file_list_filename", fn(&queryFileListName)},
        {"db_get_indexed_fd", fn(&dbGetIndexedFd)},
        {"db_is_index_folder_size", fn(&dbIsIndexFolderSize)},
        {"ansi_buf_init", fn(&ansiInit)},
        {"ansi_buf_kill", fn(&ansiKill)},
        {"ansi_buf_copy_utf8_string", fn(&ansiCopy)},
        {"utf8_buf_copy_utf8_string_n", fn(&bufCopyN)},
        {"utf8_string_copy_utf8_string", fn(&stringCopy)},
        {"utf8_string_to_int", fn(&stringToInt)},
        {"utf8_string_to_qword", fn(&stringToQword)},
        {"utf8_string_parse_sockaddr_in", fn(&parseSockaddrIn)},
        {"utf8_string_parse_sockaddr_in6", fn(&parseSockaddrIn6)},
        {"unicode_is_ascii_ws", fn(&unicodeIsAsciiWs)},
        {"debug_error_printf", fn(&debugPrintf)},
        {"os_set_file_pointer", fn(&setFilePointer)},
        {"os_winsock_connect", fn(&wsConnect)},
        {"os_winsock_getpeername", fn(&wsGetpeername)},
        {"os_winsock_getsockname", fn(&wsGetsockname)},
        {"os_winsock_ntohs", fn(&wsNtohs)},
    };
    for (const auto &[name, f] : more) t[name] = f;
}

}  // namespace Plugins::Api
