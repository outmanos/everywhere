#include "stallrecord.h"

#include <QAbstractEventDispatcher>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMetaEnum>
#include <QScreen>
#include <QSysInfo>
#include <QThread>
#include <QTimeZone>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <cxxabi.h>
#include <thread>
#include <vector>

#include <qt_windows.h>
#include <dbghelp.h>
#include <tlhelp32.h>

namespace {
constexpr double Least = 60, Between = 20, Long = 5000;  // milliseconds
constexpr int MostSamples = 150, MostFrames = 96, MostWritten = 5;
constexpr qint64 MostBytes = 1 << 20;
constexpr size_t StackBytes = 512 << 10;

// Written by the main thread, read by the one that watches it. A turn is what the main thread does between two looks at
// its event loop; 0 while it waits for something to do.
std::atomic<bool> g_on{false};
std::atomic<qint64> g_turn{0};
std::atomic<quint32> g_number{0};
std::atomic<const char *> g_receiver{nullptr};
std::atomic<int> g_event{0};
std::atomic<quint32> g_endedNumber{0};
std::atomic<qint64> g_endedTook{0};
int g_depth = 0, g_base = 0;
DWORD g_main = 0;

qint64 ticks() {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return now.QuadPart;
}

double milliseconds(qint64 ticks) {
    static const double each = [] {
        LARGE_INTEGER second;
        QueryPerformanceFrequency(&second);
        return 1000.0 / double(second.QuadPart);
    }();
    return double(ticks) * each;
}

void endTurn() {
    const qint64 begun = g_turn.load();
    if (!begun) return;
    const qint64 took = ticks() - begun;
    if (milliseconds(took) < Least) return;
    g_endedTook = took;
    g_endedNumber = g_number.load();
}

void beginTurn() {
    endTurn();
    g_base = g_depth;
    g_receiver = nullptr;
    g_event = 0;
    ++g_number;
    g_turn = ticks();
}

struct Sample {
    bool shell = false;  // of another thread that is in the shell; otherwise of the main one
    int count = 0;
    quint64 at[MostFrames];
};

class Watcher {
public:
    explicit Watcher(QString file, QByteArray head) : m_file(std::move(file)), m_head(std::move(head)), m_samples(MostSamples), m_copy(StackBytes + (128 << 10)) {}

    void run() {
        m_thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT, FALSE, g_main);
        if (!m_thread) return;
        m_timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        write(m_head);
        for (;;) {
            Sleep(10);
            const quint32 number = g_number;
            const qint64 begun = g_turn;
            if (!begun || milliseconds(ticks() - begun) < Least || number != g_number || ownLoop()) continue;
            follow(number, begun);
        }
    }

private:
    // A menu, or the window's edge in the user's hand: Windows has a loop of its own then, and the window answers.
    static bool ownLoop() {
        GUITHREADINFO info = {};
        info.cbSize = sizeof info;
        return GetGUIThreadInfo(g_main, &info) && (info.flags & (GUI_INMENUMODE | GUI_INMOVESIZE | GUI_POPUPMENUMODE | GUI_SYSTEMMENUMODE));
    }

    void wait(double milliseconds) {
        LARGE_INTEGER due;
        due.QuadPart = -qint64(milliseconds * 10000);
        if (m_timer && SetWaitableTimer(m_timer, &due, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(m_timer, 1000);
        else Sleep(DWORD(milliseconds));
    }

    void follow(quint32 number, qint64 begun) {
        const QDateTime when = QDateTime::currentDateTime().addMSecs(-qint64(milliseconds(ticks() - begun)));
        const char *receiver = g_receiver;
        const int event = g_event;
        m_count = 0;
        bool noted = false;
        for (int turn = 0; number == g_number && g_turn; ++turn) {
            if (m_count < MostSamples) take(m_thread, false);
            // What keeps the main thread is often another one that it waits for, with somebody's icon handler in it.
            if (turn % 10 == 0 && number == g_number) takeShellThreads();
            // One that never ends is ended by the user, and the record with it: what is known is written now.
            if (!noted && milliseconds(ticks() - begun) > Long) {
                noted = true;
                report(when, milliseconds(ticks() - begun), receiver, event, true);
            }
            wait(m_count < MostSamples ? Between : 200);
        }
        const double took = milliseconds(g_endedNumber == number ? g_endedTook.load() : ticks() - begun);
        report(when, took, receiver, event, false);
        for (HMODULE module : m_modules) FreeLibrary(module);
        m_modules.clear();
    }

    // The thread stands still only while its stack is copied. Finding the callers takes a lock that the thread may hold
    // itself (it does while it loads a DLL), so that is done on the copy, once the thread runs again.
    void take(HANDLE thread, bool shell) {
        if (m_count >= MostSamples) return;
        alignas(16) CONTEXT context = {};
        context.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
        MEMORY_BASIC_INFORMATION region = {};
        char *const copy = m_copy.data() + (16 - quintptr(m_copy.data()) % 16) % 16;
        quint64 low = 0;
        size_t size = 0;
        if (SuspendThread(thread) == DWORD(-1)) return;
        if (GetThreadContext(thread, &context) && VirtualQuery(reinterpret_cast<void *>(context.Rsp), &region, sizeof region)) {
            low = context.Rsp & ~quint64(15);
            size = size_t(qMin<quint64>(quint64(region.BaseAddress) + region.RegionSize - low, StackBytes));
            std::memcpy(copy, reinterpret_cast<const void *>(low), size);
        }
        ResumeThread(thread);
        if (!size) return;

        // What points into the stack points into the copy from here on.
        const quint64 to = quint64(copy), high = low + size;
        const auto moved = [&](quint64 value) { return value >= low && value < high ? value - low + to : value; };
        for (size_t i = 0; i + 8 <= size; i += 8) {
            quint64 word;
            std::memcpy(&word, copy + i, 8);
            word = moved(word);
            std::memcpy(copy + i, &word, 8);
        }
        DWORD64 *const registers = &context.Rax;  // in the order the unwind data counts them
        for (int i = 0; i < 16; ++i) registers[i] = moved(registers[i]);
        const auto inside = [&](quint64 value) { return value >= to && value + 8 <= to + size; };

        Sample &sample = m_samples[m_count];
        sample.shell = shell;
        sample.count = 0;
        bool inShell = false;
        while (sample.count < MostFrames && context.Rip && inside(context.Rsp)) {
            HMODULE module = nullptr;
            // The module stays until the record is written: this counts as one who uses it.
            if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(context.Rip), &module)) break;
            if (std::find(m_modules.begin(), m_modules.end(), module) == m_modules.end()) m_modules.push_back(module);
            else FreeLibrary(module);
            inShell = inShell || module == m_shell;
            sample.at[sample.count++] = context.Rip;
            DWORD64 base = 0;
            RUNTIME_FUNCTION *function = RtlLookupFunctionEntry(context.Rip, &base, nullptr);
            if (!function) {
                // Only a function that calls nobody has no entry, so this is the first.
                if (sample.count > 1) break;
                std::memcpy(&context.Rip, reinterpret_cast<const void *>(context.Rsp), 8);
                context.Rsp += 8;
                continue;
            }
            if (!(function->UnwindData & 1)) {
                const int frame = reinterpret_cast<const BYTE *>(base + function->UnwindData)[3] & 15;
                if (frame && !inside(registers[frame])) break;
            }
            void *data = nullptr;
            DWORD64 establisher = 0;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, context.Rip, function, &context, &data, &establisher, nullptr);
        }
        if (sample.count && (!shell || inShell)) ++m_count;
    }

    void takeShellThreads() {
        m_shell = GetModuleHandleW(L"shell32.dll");
        if (!m_shell) return;
        const HANDLE all = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        if (all == INVALID_HANDLE_VALUE) return;
        THREADENTRY32 entry = {};
        entry.dwSize = sizeof entry;
        for (BOOL more = Thread32First(all, &entry); more; more = Thread32Next(all, &entry)) {
            if (entry.th32OwnerProcessID != GetCurrentProcessId() || entry.th32ThreadID == g_main || entry.th32ThreadID == GetCurrentThreadId()) continue;
            const HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT, FALSE, entry.th32ThreadID);
            if (!thread) continue;
            take(thread, true);
            CloseHandle(thread);
        }
        CloseHandle(all);
    }

    // The file's name of the module, never its folder, and the function that other programs may call nearest before it.
    QByteArray named(quint64 at) {
        HMODULE module = nullptr;
        for (HMODULE one : m_modules)
            if (quint64(one) <= at && (!module || one > module)) module = one;
        wchar_t path[1024] = {};
        GetModuleFileNameW(module, path, 1023);
        QByteArray line = QFileInfo(QString::fromWCharArray(path)).fileName().toUtf8() + "+0x" + QByteArray::number(at - quint64(module), 16);
        alignas(SYMBOL_INFO) char buffer[sizeof(SYMBOL_INFO) + 1024] = {};
        auto *symbol = reinterpret_cast<SYMBOL_INFO *>(buffer);
        symbol->SizeOfStruct = sizeof *symbol;
        symbol->MaxNameLen = 1000;
        DWORD64 past = 0;
        if (!SymFromAddr(GetCurrentProcess(), at, &past, symbol) || past > 0xffff) return line;
        QByteArray name(symbol->Name);
        int status = 0;
        if (char *plain = abi::__cxa_demangle(name.constData(), nullptr, nullptr, &status)) {
            name = plain;
            std::free(plain);
        }
        return line + "  " + name + "+0x" + QByteArray::number(past, 16);
    }

    void report(const QDateTime &when, double took, const char *receiver, int event, bool going) {
        if (!m_symbols) {
            m_symbols = true;
            SymSetOptions(SYMOPT_DEFERRED_LOADS | SYMOPT_FAIL_CRITICAL_ERRORS | SYMOPT_NO_PROMPTS);
            SymInitialize(GetCurrentProcess(), "", FALSE);  // no folders and no server to look in
        }
        SymRefreshModuleList(GetCurrentProcess());
        const char *type = QMetaEnum::fromType<QEvent::Type>().valueToKey(event);
        QByteArray text = '\n' + when.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz")).toLatin1() + "  " + QByteArray::number(took, 'f', 0) + (going ? " ms and still going, event " : " ms, event ")
                          + (event ? (type ? QByteArray(type) : QByteArray::number(event)) + " for " + (receiver ? receiver : "?") : QByteArray("none of Qt's")) + '\n';
        for (const bool shell : {false, true}) {
            struct Same { int first, times; };
            std::vector<Same> different;
            int all = 0;
            for (int i = 0; i < m_count; ++i) {
                const Sample &one = m_samples[i];
                if (one.shell != shell) continue;
                ++all;
                const auto known = std::find_if(different.begin(), different.end(), [&](const Same &same) {
                    const Sample &other = m_samples[same.first];
                    return other.count == one.count && !std::memcmp(other.at, one.at, size_t(one.count) * 8);
                });
                if (known == different.end()) different.push_back({i, 1});
                else ++known->times;
            }
            std::stable_sort(different.begin(), different.end(), [](const Same &a, const Same &b) { return a.times > b.times; });
            for (int i = 0; i < int(different.size()) && i < MostWritten; ++i) {
                const Sample &one = m_samples[different[i].first], &first = m_samples[different[0].first];
                text += (shell ? " another thread, in the shell, " : " main thread, ") + QByteArray::number(different[i].times) + " of " + QByteArray::number(all) + '\n';
                int same = 0;
                while (i && same < one.count && same < first.count && one.at[one.count - 1 - same] == first.at[first.count - 1 - same]) ++same;
                for (int k = 0; k < one.count - same; ++k) text += "  " + named(one.at[k]) + '\n';
                if (same) text += "  and the last " + QByteArray::number(same) + " of the first stack\n";
            }
        }
        write(text);
    }

    void write(const QByteArray &text) {
        QFile file(m_file);
        if (file.size() + text.size() > MostBytes && file.open(QIODevice::ReadOnly)) {
            // The newer half stays.
            file.seek(file.size() - MostBytes / 2);
            const QByteArray rest = file.readAll();
            file.close();
            if (file.open(QIODevice::WriteOnly)) file.write(m_head + rest.mid(rest.indexOf("\n\n") + 1));
            file.close();
        }
        if (file.open(QIODevice::WriteOnly | QIODevice::Append)) file.write(text);
    }

    QString m_file;
    QByteArray m_head;
    HANDLE m_thread = nullptr, m_timer = nullptr;
    HMODULE m_shell = nullptr;
    bool m_symbols = false;
    int m_count = 0;
    std::vector<Sample> m_samples;
    std::vector<char> m_copy;  // zeros after the copied part, for a frame that is cut
    std::vector<HMODULE> m_modules;
};
}  // namespace

void StallApplication::record(const QString &file) {
    if (g_on || file.isEmpty()) return;
    QDir().mkpath(QFileInfo(file).absolutePath());
    const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(GetModuleHandleW(nullptr));
    const auto *header = reinterpret_cast<const IMAGE_NT_HEADERS *>(reinterpret_cast<const char *>(dos) + dos->e_lfanew);
    QByteArray head = "\nEverywhere " + applicationVersion().toUtf8() + ", built " + QDateTime::fromSecsSinceEpoch(header->FileHeader.TimeDateStamp, QTimeZone::UTC).toString(Qt::ISODate).toLatin1()
                      + ", Qt " + qVersion() + ", " + QSysInfo::prettyProductName().toUtf8() + ' ' + QSysInfo::kernelVersion().toLatin1() + ", " + QByteArray::number(QThread::idealThreadCount()) + " processors, screens";
    for (const QScreen *screen : screens())
        head += ' ' + QByteArray::number(screen->size().width()) + 'x' + QByteArray::number(screen->size().height()) + '@' + QByteArray::number(screen->devicePixelRatio());
    g_main = GetCurrentThreadId();
    g_on = true;
    connect(QAbstractEventDispatcher::instance(), &QAbstractEventDispatcher::awake, this, beginTurn);
    connect(QAbstractEventDispatcher::instance(), &QAbstractEventDispatcher::aboutToBlock, this, [] {
        endTurn();
        g_turn = 0;
    });
    // It ends with the program: nothing waits for it.
    std::thread([file, head = head + '\n'] { (new Watcher(file, head))->run(); }).detach();
}

bool StallApplication::notify(QObject *receiver, QEvent *event) {
    if (!g_on || GetCurrentThreadId() != g_main) return QApplication::notify(receiver, event);
    // Only the outermost one: what it sets off is in the stack.
    if (g_depth == g_base) {
        g_receiver = receiver->metaObject()->className();
        g_event = event->type();
    }
    ++g_depth;
    const bool done = QApplication::notify(receiver, event);
    --g_depth;
    g_base = qMin(g_base, g_depth);
    return done;
}
