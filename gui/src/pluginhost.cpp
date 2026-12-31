#include "pluginhost.h"

#include "pluginhostapi.h"

#include "settingsfile.h"

#include "i18n.h"

#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QPushButton>
#include <QVBoxLayout>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QSettings>

#include <windows.h>
#include <commctrl.h>
#include <uxtheme.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

namespace Plugins {

QStringList folders() {
    return {QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("Plugins")),
            QDir(QFileInfo(AppSettings().fileName()).absolutePath()).filePath(QStringLiteral("Plugins"))};
}

QString settingsFile() { return QDir(QFileInfo(AppSettings().fileName()).absolutePath()).filePath(QStringLiteral("Plugins.ini")); }

QList<Found> discover(const QStringList &on) {
    QList<Found> out;
    for (const QString &folder : folders()) {
        const QFileInfoList dlls = QDir(folder).entryInfoList({QStringLiteral("*.dll")}, QDir::Files, QDir::Name | QDir::IgnoreCase);
        for (const QFileInfo &dll : dlls) {
            QFile file(dll.absoluteFilePath());
            if (!file.open(QIODevice::ReadOnly) || file.size() > (256 << 20)) continue;
            QCryptographicHash hash(QCryptographicHash::Sha256);
            hash.addData(&file);
            Found f;
            f.path = QDir::toNativeSeparators(dll.absoluteFilePath());
            f.fileName = dll.fileName();
            f.sha256 = QString::fromLatin1(hash.result().toHex());
            f.on = on.contains(f.key(), Qt::CaseInsensitive);
            out << f;
        }
    }
    return out;
}

// ---- The host process ---------------------------------------------------------------------------------------------
//
// The messages and the host functions follow `everything_plugin.h` in voidtools' MIT plug-in sources. A plug-in asks
// for each host function by name when it is initialized and refuses to load if one is missing; the names asked for
// and not found are reported, so the list says what a plug-in still needs.

namespace {
constexpr DWORD PmInit = 1, PmGetPluginVersion = 2, PmGetName = 3, PmGetDescription = 4, PmGetAuthor = 5, PmGetVersion = 6, PmGetLink = 7,
                PmStart = 8, PmStop = 9, PmKill = 10, PmAddOptionsPages = 12, PmLoadOptionsPage = 13, PmSaveOptionsPage = 14,
                PmGetOptionsPageMinmax = 15, PmSizeOptionsPage = 16, PmOptionsPageProc = 17, PmKillOptionsPage = 18, PmSaveSettings = 19;
using PluginProc = void *(WINAPI *)(DWORD msg, void *data);

// A plug-in's settings as it reads them at start (Everything passes its sorted list; the plug-in only hands it back).
struct SettingsIn {
    std::map<std::string, std::string> values;
};
// Where a plug-in writes its settings when asked to save them.
struct SettingsOut {
    std::vector<std::pair<std::string, std::string>> values;
};

void *WINAPI memAlloc(uintptr_t size) { return std::malloc(size ? size : 1); }
void *WINAPI memCalloc(uintptr_t size) { return std::calloc(1, size ? size : 1); }
void WINAPI memFree(void *p) { std::free(p); }
void WINAPI zeroMemory(void *p, uintptr_t size) { std::memset(p, 0, size); }
void WINAPI copyMemory(void *dst, const void *src, uintptr_t size) { std::memcpy(dst, src, size); }
void WINAPI moveMemory(void *dst, const void *src, uintptr_t size) { std::memmove(dst, src, size); }
BYTE *WINAPI stringAllocN(const BYTE *s, uintptr_t n) {
    auto *out = static_cast<BYTE *>(memAlloc(n + 1));
    if (n) std::memcpy(out, s, n);
    out[n] = 0;
    return out;
}
BYTE *WINAPI stringAlloc(const BYTE *s) { return stringAllocN(s, s ? std::strlen(reinterpret_cast<const char *>(s)) : 0); }
uintptr_t WINAPI stringLength(const BYTE *s) { return s ? std::strlen(reinterpret_cast<const char *>(s)) : 0; }
unsigned long long WINAPI systemTime() {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    return (static_cast<unsigned long long>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
}
HANDLE WINAPI eventCreate() { return CreateEventW(nullptr, TRUE, FALSE, nullptr); }
void *WINAPI threadCreate(DWORD(WINAPI *proc)(void *), void *param) { return CreateThread(nullptr, 0, proc, param, 0, nullptr); }
void WINAPI threadWaitAndClose(void *thread) {
    if (!thread) return;
    WaitForSingleObject(static_cast<HANDLE>(thread), INFINITE);
    CloseHandle(static_cast<HANDLE>(thread));
}
const BYTE *WINAPI localizationString(int) { return reinterpret_cast<const BYTE *>(""); }

int WINAPI getSettingInt(void *list, const BYTE *name, int current) {
    const auto *in = static_cast<const SettingsIn *>(list);
    if (!in || !name) return current;
    const auto it = in->values.find(reinterpret_cast<const char *>(name));
    if (it == in->values.end()) return current;
    char *end = nullptr;
    const long value = std::strtol(it->second.c_str(), &end, 10);
    return end && *end == 0 && !it->second.empty() ? static_cast<int>(value) : current;
}
// The plug-in's current string is replaced (and freed) only when the setting exists.
BYTE *WINAPI getSettingString(void *list, const BYTE *name, BYTE *current) {
    const auto *in = static_cast<const SettingsIn *>(list);
    if (!in || !name) return current;
    const auto it = in->values.find(reinterpret_cast<const char *>(name));
    if (it == in->values.end()) return current;
    memFree(current);
    return stringAllocN(reinterpret_cast<const BYTE *>(it->second.data()), it->second.size());
}
void WINAPI setSettingInt(void *stream, const BYTE *name, int value) {
    if (stream && name) static_cast<SettingsOut *>(stream)->values.emplace_back(reinterpret_cast<const char *>(name), std::to_string(value));
}
void WINAPI setSettingString(void *stream, const BYTE *name, const BYTE *value) {
    if (stream && name)
        static_cast<SettingsOut *>(stream)->values.emplace_back(reinterpret_cast<const char *>(name), value ? reinterpret_cast<const char *>(value) : "");
}

// A plug-in adding its Options page (defined with the pages below).
void *WINAPI addOptionsPage(void *, void *user, const BYTE *name);

const std::map<std::string, void *> &hostFunctions() {
    static const std::map<std::string, void *> table = {
        {"mem_alloc", reinterpret_cast<void *>(&memAlloc)},
        {"mem_calloc", reinterpret_cast<void *>(&memCalloc)},
        {"mem_free", reinterpret_cast<void *>(&memFree)},
        {"os_zero_memory", reinterpret_cast<void *>(&zeroMemory)},
        {"os_copy_memory", reinterpret_cast<void *>(&copyMemory)},
        {"os_move_memory", reinterpret_cast<void *>(&moveMemory)},
        {"os_get_system_time_as_file_time", reinterpret_cast<void *>(&systemTime)},
        {"os_event_create", reinterpret_cast<void *>(&eventCreate)},
        {"os_thread_create", reinterpret_cast<void *>(&threadCreate)},
        {"os_thread_wait_and_close", reinterpret_cast<void *>(&threadWaitAndClose)},
        {"utf8_string_alloc_utf8_string", reinterpret_cast<void *>(&stringAlloc)},
        {"utf8_string_alloc_utf8_string_n", reinterpret_cast<void *>(&stringAllocN)},
        {"utf8_string_get_length_in_bytes", reinterpret_cast<void *>(&stringLength)},
        {"localization_get_string", reinterpret_cast<void *>(&localizationString)},
        {"plugin_get_setting_int", reinterpret_cast<void *>(&getSettingInt)},
        {"plugin_get_setting_string", reinterpret_cast<void *>(&getSettingString)},
        {"plugin_set_setting_int", reinterpret_cast<void *>(&setSettingInt)},
        {"plugin_set_setting_string", reinterpret_cast<void *>(&setSettingString)},
        {"ui_options_add_plugin_page", reinterpret_cast<void *>(&addOptionsPage)},
    };
    static const bool more = [] {
        Api::add(const_cast<std::map<std::string, void *> &>(table));
        return true;
    }();
    Q_UNUSED(more);
    return table;
}

// The names the plug-in being initialized asked for and did not get.
std::vector<std::string> g_missing;
void *WINAPI lookup(const BYTE *name) {
    if (!name) return nullptr;
    const std::string wanted(reinterpret_cast<const char *>(name), strnlen(reinterpret_cast<const char *>(name), 256));
    const auto it = hostFunctions().find(wanted);
    if (it != hostFunctions().end()) return it->second;
    g_missing.push_back(wanted);
    return nullptr;
}

QString text(PluginProc proc, DWORD msg) {
    const auto *s = static_cast<const char *>(proc(msg, nullptr));
    return s ? QString::fromUtf8(s, static_cast<qsizetype>(strnlen(s, 4096))) : QString();
}

void say(const QJsonObject &o) {
    const QByteArray line = QJsonDocument(o).toJson(QJsonDocument::Compact) + '\n';
    std::fwrite(line.constData(), 1, static_cast<size_t>(line.size()), stdout);
    std::fflush(stdout);
}

DWORD g_mainThread = 0;
constexpr UINT CommandMessage = WM_APP + 0x2D8;
HWND g_commands = nullptr;  // message-only: the window's commands are posted to it, and plug-in pages take it for Options
DWORD WINAPI watchInput(void *) {
    // The window closes the pipe (or exits) to stop the host; other lines are commands for the plug-ins' pages.
    char line[4096];
    while (std::fgets(line, sizeof line, stdin)) {
        if (std::strncmp(line, "stop", 4) == 0) break;
        PostMessageW(g_commands, CommandMessage, 0, reinterpret_cast<LPARAM>(new std::string(line)));
    }
    PostThreadMessageW(g_mainThread, WM_QUIT, 0, 0);
    return 0;
}

struct Running {
    QString path, section;
    HMODULE module;
    PluginProc proc;
};
std::vector<Running> *g_running = nullptr;
QSettings *g_ini = nullptr;

// ---- Options pages: a plug-in's own page, a window of this process placed inside the window's Options dialog ----------

struct LoadPage {
    void *user;
    HWND page, tooltip;
};
struct PageProc {
    void *user;
    HWND options, page;
    int msg;
    WPARAM wParam;
    LPARAM lParam;
    LRESULT result;
    int handled;
};
struct SavePage {
    void *user;
    HWND page;
    int enableApply;
};
struct PageMinmax {
    void *user;
    HWND page;
    int wide, high;
};
struct SizePage {
    void *user;
    HWND page;
};
struct Page {
    size_t plugin;
    void *user;
    QString name;
    HWND hwnd = nullptr, tooltip = nullptr;
    HBRUSH brush = nullptr, editBrush = nullptr;
    HFONT font = nullptr;
    COLORREF background = 0, text = 0, base = 0, baseText = 0;  // the dialog's window and text colors, and its edits'
    bool dark = false;
};
std::vector<Page> g_pages;
size_t g_addingPlugin = 0;
bool g_pagesAdded = false;

void *WINAPI addOptionsPage(void *, void *user, const BYTE *name) {
    g_pages.push_back({g_addingPlugin, user, QString::fromUtf8(reinterpret_cast<const char *>(name ? name : reinterpret_cast<const BYTE *>("")))});
    return reinterpret_cast<void *>(g_pages.size());
}
PluginProc procOf(const Page &p) { return (*g_running)[p.plugin].proc; }

LRESULT CALLBACK pageProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    const auto at = static_cast<size_t>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (at == 0 || at > g_pages.size()) return DefWindowProcW(hwnd, message, wParam, lParam);
    Page &p = g_pages[at - 1];
    switch (message) {
    case WM_GETFONT: return reinterpret_cast<LRESULT>(p.font);
    case WM_ERASEBKGND: {
        RECT r;
        GetClientRect(hwnd, &r);
        FillRect(reinterpret_cast<HDC>(wParam), &r, p.brush);
        return 1;
    }
    // Labels and check boxes on the dialog's own colors (the Options window's theme, light or dark).
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
    case WM_CTLCOLORDLG:
        SetTextColor(reinterpret_cast<HDC>(wParam), p.text);
        SetBkColor(reinterpret_cast<HDC>(wParam), p.background);
        return reinterpret_cast<LRESULT>(p.brush);
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX:
        SetTextColor(reinterpret_cast<HDC>(wParam), p.baseText);
        SetBkColor(reinterpret_cast<HDC>(wParam), p.base);
        return reinterpret_cast<LRESULT>(p.editBrush);
    default: break;
    }
    PageProc d{p.user, g_commands, hwnd, static_cast<int>(message), wParam, lParam, 0, 0};
    procOf(p)(PmOptionsPageProc, &d);
    return d.handled ? d.result : DefWindowProcW(hwnd, message, wParam, lParam);
}

// A turned-off label is drawn embossed in white by Windows, which on a dark page reads as smudged: drawn here in gray.
LRESULT CALLBACK darkLabel(HWND h, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR) {
    if (message == WM_ENABLE) InvalidateRect(h, nullptr, TRUE);
    if (message != WM_PAINT || IsWindowEnabled(h)) return DefSubclassProc(h, message, wParam, lParam);
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(h, &ps);
    RECT r;
    GetClientRect(h, &r);
    const HWND parent = GetParent(h);
    const auto brush = reinterpret_cast<HBRUSH>(SendMessageW(parent, WM_CTLCOLORSTATIC, reinterpret_cast<WPARAM>(dc), reinterpret_cast<LPARAM>(h)));
    FillRect(dc, &r, brush);
    SetTextColor(dc, RGB(0x80, 0x80, 0x80));
    SetBkMode(dc, TRANSPARENT);
    HGDIOBJ old = SelectObject(dc, reinterpret_cast<HFONT>(SendMessageW(h, WM_GETFONT, 0, 0)));
    const int length = GetWindowTextLengthW(h);
    std::wstring text(static_cast<size_t>(length) + 1, L'\0');
    GetWindowTextW(h, text.data(), length + 1);
    const LONG style = GetWindowLongW(h, GWL_STYLE);
    UINT format = DT_WORDBREAK | ((style & SS_NOPREFIX) ? DT_NOPREFIX : 0);
    if ((style & SS_TYPEMASK) == SS_RIGHT) format |= DT_RIGHT;
    else if ((style & SS_TYPEMASK) == SS_CENTER) format |= DT_CENTER;
    DrawTextW(dc, text.c_str(), length, &r, format);
    SelectObject(dc, old);
    EndPaint(h, &ps);
    return 0;
}

// A dark dialog gets the page's controls drawn dark too: the system's dark themes for buttons, check boxes, edits and
// tool tips, which Windows gives only to a window allowed dark mode (uxtheme's unnamed functions, as in
// mainwindow_results.cpp; Windows 10 1903 and later, nothing happens on older ones).
void darken(HWND page, HWND tooltip) {
    using SetPreferredAppMode = int(WINAPI *)(int);
    using AllowDarkModeForWindow = bool(WINAPI *)(HWND, bool);
    static const HMODULE uxtheme = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!uxtheme) return;
    static const auto setMode = reinterpret_cast<SetPreferredAppMode>(reinterpret_cast<void *>(GetProcAddress(uxtheme, MAKEINTRESOURCEA(135))));
    static const auto allow = reinterpret_cast<AllowDarkModeForWindow>(reinterpret_cast<void *>(GetProcAddress(uxtheme, MAKEINTRESOURCEA(133))));
    using Refresh = void(WINAPI *)();
    static const auto refresh = reinterpret_cast<Refresh>(reinterpret_cast<void *>(GetProcAddress(uxtheme, MAKEINTRESOURCEA(104))));
    // 2: dark whatever the system's mode, as the dialog is; then the theme's policy read again so buttons see it.
    static const bool once = (setMode && setMode(2), refresh && (refresh(), true), true);
    Q_UNUSED(once);
    auto dark = [](HWND h) {
        if (allow) allow(h, true);
        wchar_t cls[32] = {};
        GetClassNameW(h, cls, 32);
        const bool field = _wcsicmp(cls, L"Edit") == 0 || _wcsicmp(cls, L"ComboBox") == 0;
        SetWindowTheme(h, field ? L"DarkMode_CFD" : L"DarkMode_Explorer", nullptr);
        SendMessageW(h, WM_THEMECHANGED, 0, 0);
        if (_wcsicmp(cls, L"Static") == 0) SetWindowSubclass(h, darkLabel, 0, 0);
    };
    if (tooltip) dark(tooltip);
    EnumChildWindows(
        page,
        [](HWND h, LPARAM l) -> BOOL {
            (*reinterpret_cast<decltype(dark) *>(l))(h);
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&dark));
}
bool isDark(COLORREF c) { return GetRValue(c) * 299 + GetGValue(c) * 587 + GetBValue(c) * 114 < 128000; }

void destroyPage(Page &p) {
    if (!p.hwnd) return;
    DestroyWindow(p.hwnd);
    p.hwnd = nullptr;
    procOf(p)(PmKillOptionsPage, p.user);
    if (p.brush) DeleteObject(p.brush);
    if (p.editBrush) DeleteObject(p.editBrush);
    if (p.font) DeleteObject(p.font);
    p.brush = nullptr;
    p.editBrush = nullptr;
    p.font = nullptr;
}
HWND g_activePage = nullptr;
bool g_loadingPage = false;  // a page filling in its controls: the change notices that sends are not the user's

// A line from the window: "<sequence> <verb> <arguments>"; each is answered with {"reply": sequence, ...}.
//   pages                                 the pages the running plug-ins add (asked of them once)
//   load <page> <parent> <w> <h> <bg> <fg> <base> <base text>  makes the page inside `parent` (a window of the window's process), w x h pixels
//   size <page> <w> <h>                   lays it out again at a new size
//   save <page>                           the page's values taken, the plug-in's settings saved to Plugins.ini
//   kill <page>                           the page closed
void command(const std::string &line) {
    std::istringstream in(line);
    long long sequence = 0;
    std::string verb;
    in >> sequence >> verb;
    QJsonObject reply{{QStringLiteral("reply"), sequence}};
    size_t id = 0;
    auto page = [&]() -> Page * {
        in >> id;
        return id < g_pages.size() ? &g_pages[id] : nullptr;
    };
    if (verb == "pages") {
        if (!g_pagesAdded) {
            g_pagesAdded = true;
            for (size_t i = 0; i < g_running->size(); ++i) {
                g_addingPlugin = i;
                (*g_running)[i].proc(PmAddOptionsPages, &g_addingPlugin);
            }
        }
        QJsonArray list;
        for (size_t i = 0; i < g_pages.size(); ++i)
            list << QJsonObject{{QStringLiteral("id"), static_cast<qint64>(i)}, {QStringLiteral("plugin"), (*g_running)[g_pages[i].plugin].path},
                                {QStringLiteral("name"), g_pages[i].name}};
        reply.insert(QStringLiteral("pages"), list);
    } else if (verb == "load") {
        Page *p = page();
        unsigned long long parent = 0;
        int w = 0, h = 0;
        unsigned long background = 0xFFFFFF, text = 0, base = 0xFFFFFF, baseText = 0;
        in >> parent >> w >> h >> background >> text >> base >> baseText;
        if (p && IsWindow(reinterpret_cast<HWND>(parent))) {
            destroyPage(*p);
            const UINT dpi = GetDpiForWindow(reinterpret_cast<HWND>(parent));
            NONCLIENTMETRICSW metrics{};
            metrics.cbSize = sizeof metrics;
            SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof metrics, &metrics, 0, dpi ? dpi : 96);
            p->font = CreateFontIndirectW(&metrics.lfMessageFont);
            p->background = static_cast<COLORREF>(background);
            p->text = static_cast<COLORREF>(text);
            p->base = static_cast<COLORREF>(base);
            p->baseText = static_cast<COLORREF>(baseText);
            p->editBrush = CreateSolidBrush(p->base);
            p->brush = CreateSolidBrush(p->background);
            p->hwnd = CreateWindowExW(WS_EX_CONTROLPARENT, L"EverywherePluginPage", L"", WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN, 0, 0, w, h,
                                      reinterpret_cast<HWND>(parent), nullptr, GetModuleHandleW(nullptr), nullptr);
            SetWindowLongPtrW(p->hwnd, GWLP_USERDATA, static_cast<LONG_PTR>(id + 1));
            p->tooltip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, CW_USEDEFAULT, CW_USEDEFAULT,
                                         CW_USEDEFAULT, CW_USEDEFAULT, p->hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
            SendMessageW(p->tooltip, TTM_SETMAXTIPWIDTH, 0, MulDiv(400, static_cast<int>(dpi ? dpi : 96), 96));
            g_loadingPage = true;
            LoadPage load{p->user, p->hwnd, p->tooltip};
            procOf(*p)(PmLoadOptionsPage, &load);
            p->dark = isDark(p->background);
            if (p->dark) darken(p->hwnd, p->tooltip);
            PageMinmax minmax{p->user, p->hwnd, 0, 0};
            procOf(*p)(PmGetOptionsPageMinmax, &minmax);
            SizePage size{p->user, p->hwnd};
            procOf(*p)(PmSizeOptionsPage, &size);
            g_loadingPage = false;
            g_activePage = p->hwnd;
            reply.insert(QStringLiteral("ok"), true);
            reply.insert(QStringLiteral("hwnd"), static_cast<qint64>(reinterpret_cast<quintptr>(p->hwnd)));
            reply.insert(QStringLiteral("min_w"), minmax.wide);
            reply.insert(QStringLiteral("min_h"), minmax.high);
        }
    } else if (verb == "size") {
        Page *p = page();
        int w = 0, h = 0;
        in >> w >> h;
        if (p && p->hwnd) {
            SetWindowPos(p->hwnd, nullptr, 0, 0, w, h, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOMOVE);
            SizePage size{p->user, p->hwnd};
            procOf(*p)(PmSizeOptionsPage, &size);
            InvalidateRect(p->hwnd, nullptr, TRUE);
            reply.insert(QStringLiteral("ok"), true);
        }
    } else if (verb == "save") {
        Page *p = page();
        if (p && p->hwnd) {
            SavePage save{p->user, p->hwnd, 0};
            procOf(*p)(PmSaveOptionsPage, &save);
            // Kept at once, as Everything writes its settings when Options are applied.
            const Running &r = (*g_running)[p->plugin];
            SettingsOut out;
            r.proc(PmSaveSettings, &out);
            g_ini->beginGroup(r.section);
            for (const auto &[key, value] : out.values) g_ini->setValue(QString::fromStdString(key), QString::fromStdString(value));
            g_ini->endGroup();
            g_ini->sync();
            reply.insert(QStringLiteral("ok"), true);
            reply.insert(QStringLiteral("enable_apply"), save.enableApply != 0);
        }
    } else if (verb == "kill") {
        Page *p = page();
        if (p) {
            if (g_activePage == p->hwnd) g_activePage = nullptr;
            destroyPage(*p);
            reply.insert(QStringLiteral("ok"), true);
        }
    }
    say(reply);
}

LRESULT CALLBACK commandsProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message != CommandMessage) return DefWindowProcW(hwnd, message, wParam, lParam);
    std::unique_ptr<std::string> line(reinterpret_cast<std::string *>(lParam));
    command(*line);
    return 0;
}
}  // namespace

int runHost(const QStringList &dlls, const QString &settings) {
    g_mainThread = GetCurrentThreadId();
    // Pages are laid out for the screen they are on, inside a window that is per-monitor aware too.
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    // The common controls of today (version 6: visual styles, custom draw, dark themes) for the plug-ins' windows. The
    // program has no manifest asking for them, so they come from the one Windows keeps in shell32 for this.
    {
        wchar_t shell32[MAX_PATH] = {};
        GetSystemDirectoryW(shell32, MAX_PATH);
        wcscat_s(shell32, L"\\shell32.dll");
        ACTCTXW context{};
        context.cbSize = sizeof context;
        context.dwFlags = ACTCTX_FLAG_RESOURCE_NAME_VALID;
        context.lpSource = shell32;
        context.lpResourceName = MAKEINTRESOURCEW(124);
        const HANDLE actctx = CreateActCtxW(&context);
        ULONG_PTR cookie = 0;
        if (actctx != INVALID_HANDLE_VALUE) ActivateActCtx(actctx, &cookie);  // for the life of the host
    }
    INITCOMMONCONTROLSEX controls{sizeof controls, ICC_STANDARD_CLASSES | ICC_BAR_CLASSES | ICC_TAB_CLASSES};
    InitCommonControlsEx(&controls);
    {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof wc;
        wc.lpfnWndProc = commandsProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"EverywherePluginHostCommands";
        RegisterClassExW(&wc);
        g_commands = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
        WNDCLASSEXW page{};
        page.cbSize = sizeof page;
        page.lpfnWndProc = pageProc;
        page.hInstance = GetModuleHandleW(nullptr);
        page.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        page.lpszClassName = L"EverywherePluginPage";
        RegisterClassExW(&page);
    }
    // Qt's sockets (the backend's pipe) want an application object.
    static int argc = 1;
    static char name[] = "everywhere";
    static char *argv[] = {name, nullptr};
    QCoreApplication app(argc, argv);
#ifdef EVERYWHERE_VERSION
    QCoreApplication::setApplicationVersion(QStringLiteral(EVERYWHERE_VERSION));
#endif
    Api::start(QFileInfo(settings).absolutePath(), qEnvironmentVariable("EVERYWHERE_PLUGIN_SOCKET"), g_mainThread);
    MSG msg;
    PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE);  // the thread's message queue, before anyone posts to it
    // Settings are Everything's Plugins.ini: a section per DLL, named after its file.
    QSettings ini(settings, QSettings::IniFormat);
    std::vector<Running> running;
    g_running = &running;
    g_ini = &ini;
    Api::setOptionsWindow(g_commands, [] {
        if (!g_loadingPage) say(QJsonObject{{QStringLiteral("event"), QStringLiteral("apply")}});
    });
    for (const QString &path : dlls) {
        QJsonObject report{{QStringLiteral("path"), path}, {QStringLiteral("loaded"), false}};
        const std::wstring wide = QDir::toNativeSeparators(path).toStdWString();
        // The DLL's own folder and System32 only, not the current folder or PATH.
        HMODULE module = LoadLibraryExW(wide.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32 | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        if (!module) {
            report.insert(QStringLiteral("error"), QStringLiteral("The DLL could not be loaded (error %1).").arg(GetLastError()));
            say(report);
            continue;
        }
        const auto proc = reinterpret_cast<PluginProc>(reinterpret_cast<void *>(GetProcAddress(module, "everything_plugin_proc")));
        if (!proc) {
            report.insert(QStringLiteral("error"), QStringLiteral("It is not an Everything plug-in (no everything_plugin_proc)."));
            FreeLibrary(module);
            say(report);
            continue;
        }
        g_missing.clear();
        const bool initialized = proc(PmInit, reinterpret_cast<void *>(&lookup)) != nullptr;
        QJsonArray missing;
        for (const std::string &name : g_missing) missing << QString::fromStdString(name);
        report.insert(QStringLiteral("missing"), missing);
        report.insert(QStringLiteral("name"), text(proc, PmGetName));
        report.insert(QStringLiteral("description"), text(proc, PmGetDescription));
        report.insert(QStringLiteral("author"), text(proc, PmGetAuthor));
        report.insert(QStringLiteral("version"), text(proc, PmGetVersion));
        report.insert(QStringLiteral("link"), text(proc, PmGetLink));
        if (!initialized || reinterpret_cast<uintptr_t>(proc(PmGetPluginVersion, nullptr)) != 1) {
            report.insert(QStringLiteral("error"), initialized ? QStringLiteral("It was made for another version of the plug-in interface.")
                                                               : QStringLiteral("It needs host functions Everywhere does not have yet."));
            if (initialized) proc(PmKill, nullptr);
            FreeLibrary(module);
            say(report);
            continue;
        }
        const QString section = QFileInfo(path).fileName();
        SettingsIn in;
        ini.beginGroup(section);
        for (const QString &key : ini.childKeys()) in.values[key.toStdString()] = ini.value(key).toString().toStdString();
        ini.endGroup();
        if (!proc(PmStart, &in)) {
            report.insert(QStringLiteral("error"), QStringLiteral("It did not start."));
            proc(PmKill, nullptr);
            FreeLibrary(module);
            say(report);
            continue;
        }
        report.insert(QStringLiteral("loaded"), true);
        running.push_back({path, section, module, proc});
        say(report);
    }
    say(QJsonObject{{QStringLiteral("ready"), true}});
    CloseHandle(CreateThread(nullptr, 0, &watchInput, nullptr, 0, nullptr));
    // Plug-ins may make windows and timers on this thread, so it runs a message loop until told to stop.
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        // Tab and the access keys move between a page's controls.
        if (g_activePage && IsWindow(g_activePage) && IsDialogMessageW(g_activePage, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    for (Page &p : g_pages) destroyPage(p);
    for (auto it = running.rbegin(); it != running.rend(); ++it) {
        it->proc(PmStop, nullptr);
        SettingsOut out;
        it->proc(PmSaveSettings, &out);
        ini.beginGroup(it->section);
        for (const auto &[key, value] : out.values) ini.setValue(QString::fromStdString(key), QString::fromStdString(value));
        ini.endGroup();
        it->proc(PmKill, nullptr);
        FreeLibrary(it->module);
    }
    ini.sync();
    Api::stop();
    return 0;
}

// ---- The window's side ----------------------------------------------------------------------------------------------

namespace {
Manager *g_instance = nullptr;
}

Manager::Manager(QObject *parent) : QObject(parent) { g_instance = this; }

Manager::~Manager() {
    stop();
    if (g_instance == this) g_instance = nullptr;
}

Manager *Manager::instance() { return g_instance; }

bool Manager::running() const { return m_process && m_process->state() != QProcess::NotRunning; }

void Manager::apply(bool enabled, const QStringList &on) {
    QStringList dlls;
    if (enabled && !qApp->property("everywhereSafeMode").toBool())
        for (const Found &f : discover(on))
            if (f.on) dlls << f.path;
    if (dlls == m_running && (running() || dlls.isEmpty())) return;
    stop();
    m_running = dlls;
    if (dlls.isEmpty()) {
        emit changed();
        return;
    }
    m_process = new QProcess(this);
    m_process->setProcessChannelMode(QProcess::SeparateChannels);
    connect(m_process, &QProcess::readyReadStandardOutput, this, &Manager::read);
    connect(m_process, &QProcess::finished, this, [this] {
        // A plug-in that crashed or hung its host: each one still listed as running is said to have stopped.
        for (Loaded &l : m_loaded)
            if (l.loaded) {
                l.loaded = false;
                if (l.error.isEmpty()) l.error = QStringLiteral("The plug-in host stopped.");
            }
        m_ready = true;
        emit changed();
    });
    // The host searches the index through the window's backend.
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("EVERYWHERE_PLUGIN_SOCKET"), m_socket);
    m_process->setProcessEnvironment(environment);
    m_process->start(QCoreApplication::applicationFilePath(), QStringList{QStringLiteral("--plugin-host"), settingsFile()} + dlls);
}

void Manager::read() {
    m_buffer += m_process->readAllStandardOutput();
    qsizetype end;
    while ((end = m_buffer.indexOf('\n')) >= 0) {
        const QJsonObject o = QJsonDocument::fromJson(m_buffer.left(end)).object();
        m_buffer.remove(0, end + 1);
        if (o.contains(QStringLiteral("reply"))) {
            m_replies.insert(o.value(QStringLiteral("reply")).toInteger(), o);
            continue;
        }
        if (o.value(QStringLiteral("event")).toString() == QStringLiteral("apply")) {
            emit pageApplyEnabled();
            continue;
        }
        if (o.value(QStringLiteral("ready")).toBool()) {
            m_ready = true;
            continue;
        }
        Loaded l;
        l.path = o.value(QStringLiteral("path")).toString();
        l.loaded = o.value(QStringLiteral("loaded")).toBool();
        l.name = o.value(QStringLiteral("name")).toString();
        l.description = o.value(QStringLiteral("description")).toString();
        l.author = o.value(QStringLiteral("author")).toString();
        l.version = o.value(QStringLiteral("version")).toString();
        l.link = o.value(QStringLiteral("link")).toString();
        l.error = o.value(QStringLiteral("error")).toString();
        for (const QJsonValue &v : o.value(QStringLiteral("missing")).toArray()) l.missing << v.toString();
        m_loaded << l;
    }
    emit changed();
}

void Manager::stop() {
    if (!m_process) return;
    m_process->disconnect(this);
    if (m_process->state() != QProcess::NotRunning) {
        // Plug-ins save their settings and close when the host's input says stop.
        m_process->write("stop\n");
        m_process->closeWriteChannel();
        if (!m_process->waitForFinished(5000)) {
            m_process->kill();
            m_process->waitForFinished(2000);
        }
    }
    delete m_process;
    m_process = nullptr;
    m_loaded.clear();
    m_running.clear();
    m_ready = false;
    m_buffer.clear();
}

QJsonObject Manager::request(const QString &command, int ms) {
    if (!running()) return {};
    const qint64 sequence = ++m_sequence;
    m_process->write(QByteArray::number(sequence) + ' ' + command.toUtf8() + '\n');
    QElapsedTimer timer;
    timer.start();
    while (!m_replies.contains(sequence) && running() && timer.elapsed() < ms) {
        // Not a blocking wait: the host's windows are made inside ours, which takes this thread's messages.
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        if (m_process && m_process->bytesAvailable()) read();
        else Sleep(1);
    }
    return m_replies.take(sequence);
}

QList<PageInfo> Manager::pages() {
    QList<PageInfo> out;
    for (const QJsonValue &v : request(QStringLiteral("pages")).value(QStringLiteral("pages")).toArray()) {
        const QJsonObject o = v.toObject();
        out << PageInfo{o.value(QStringLiteral("id")).toInt(), o.value(QStringLiteral("plugin")).toString(), o.value(QStringLiteral("name")).toString()};
    }
    return out;
}

namespace {
// The dialog around a plug-in's page: the page is a window of the host process inside `m_host`.
class PageDialog : public QDialog {
public:
    PageDialog(QWidget *parent, PageInfo page) : QDialog(parent), m_page(std::move(page)) {
        setWindowTitle(m_page.name);
        m_host = new QWidget;
        m_host->setAttribute(Qt::WA_NativeWindow);
        m_host->setAttribute(Qt::WA_DontCreateNativeAncestors);
        m_host->setMinimumSize(320, 240);
        m_host->installEventFilter(this);
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::Apply);
        buttons->button(QDialogButtonBox::Ok)->setText(I18n::text("OK"));
        buttons->button(QDialogButtonBox::Cancel)->setText(I18n::text("Cancel"));
        m_apply = buttons->button(QDialogButtonBox::Apply);
        m_apply->setText(I18n::text("&Apply"));
        m_apply->setEnabled(false);
        auto *layout = new QVBoxLayout(this);
        layout->addWidget(m_host, 1);
        layout->addWidget(buttons);
        connect(buttons, &QDialogButtonBox::accepted, this, [this] {
            save();
            accept();
        });
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        connect(m_apply, &QPushButton::clicked, this, [this] { save(); });
        if (Manager *m = Manager::instance()) connect(m, &Manager::pageApplyEnabled, this, [this] { m_apply->setEnabled(true); });
        resize(560, 520);
    }
    ~PageDialog() override {
        if (m_loaded)
            if (Manager *m = Manager::instance()) m->request(QStringLiteral("kill %1").arg(m_page.id));
    }
    bool load() {
        Manager *m = Manager::instance();
        if (!m) return false;
        const QColor bg = palette().color(QPalette::Window), fg = palette().color(QPalette::WindowText);
        auto colorref = [](const QColor &c) { return static_cast<quint32>(c.red() | (c.green() << 8) | (c.blue() << 16)); };
        const QSize px = pixels();
        const QJsonObject r = m->request(QStringLiteral("load %1 %2 %3 %4 %5 %6 %7 %8")
                                             .arg(m_page.id)
                                             .arg(static_cast<quint64>(m_host->winId()))
                                             .arg(px.width())
                                             .arg(px.height())
                                             .arg(colorref(bg))
                                             .arg(colorref(fg))
                                             .arg(colorref(palette().color(QPalette::Base)))
                                             .arg(colorref(palette().color(QPalette::Text))));
        m_loaded = r.value(QStringLiteral("ok")).toBool();
        if (m_loaded) {
            // The plug-in's smallest size, in logical pixels as Qt's are.
            m_host->setMinimumSize(qMax(320, r.value(QStringLiteral("min_w")).toInt()), qMax(240, r.value(QStringLiteral("min_h")).toInt()));
            m_pageWindow = static_cast<quintptr>(r.value(QStringLiteral("hwnd")).toInteger());
        }
        return m_loaded;
    }
    quintptr pageWindow() const { return m_pageWindow; }
    void save() {
        Manager *m = Manager::instance();
        if (!m || !m_loaded) return;
        const QJsonObject r = m->request(QStringLiteral("save %1").arg(m_page.id));
        m_apply->setEnabled(r.value(QStringLiteral("enable_apply")).toBool());
    }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override {
        if (watched == m_host && event->type() == QEvent::Resize && m_loaded)
            if (Manager *m = Manager::instance()) {
                const QSize px = pixels();
                m->request(QStringLiteral("size %1 %2 %3").arg(m_page.id).arg(px.width()).arg(px.height()));
            }
        return QDialog::eventFilter(watched, event);
    }

private:
    QSize pixels() const { return m_host->size() * m_host->devicePixelRatioF(); }
    PageInfo m_page;
    QWidget *m_host = nullptr;
    QPushButton *m_apply = nullptr;
    bool m_loaded = false;
    quintptr m_pageWindow = 0;
};
}  // namespace

bool showPage(QWidget *parent, const PageInfo &page) {
    PageDialog dialog(parent, page);
    dialog.show();
    if (!dialog.load()) return false;
    dialog.exec();
    return true;
}

bool Manager::waitReady(int ms) {
    QElapsedTimer timer;
    timer.start();
    while (!m_ready && m_process && timer.elapsed() < ms) {
        if (!m_process->waitForReadyRead(100)) QCoreApplication::processEvents();
        else read();
    }
    return m_ready;
}

}  // namespace Plugins
