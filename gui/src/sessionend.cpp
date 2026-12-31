#include "sessionend.h"

#include "longaction.h"
#include "mainwindow.h"

#include <QApplication>
#include <QDialog>
#include <QMenu>
#include <QSocketNotifier>
#include <QThread>
#include <QTimer>

#include <functional>

#ifdef Q_OS_UNIX
#include <csignal>
#include <fcntl.h>
#include <unistd.h>

namespace {
int g_pipe[2] = {-1, -1};

void told(int) {
    const char one = 1;
    [[maybe_unused]] const ssize_t written = ::write(g_pipe[1], &one, 1);
}
}  // namespace
#endif

#ifdef Q_OS_WIN
#include <qt_windows.h>

namespace {
std::function<void()> g_leave;

// Setup and the uninstaller ask as Windows' Restart Manager does (ENDSESSION_CLOSEAPP). A window of our own hears it
// when the program is only in the tray, where Qt's have none.
LRESULT CALLBACK asked(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_QUERYENDSESSION) return TRUE;
    if (message == WM_ENDSESSION && w && (l & ENDSESSION_CLOSEAPP) && g_leave) {
        g_leave();
        return 0;
    }
    return DefWindowProcW(window, message, w, l);
}
}  // namespace
#endif

void SessionEnd::follow([[maybe_unused]] MainWindow *window) {
    auto *leave = new QTimer(window);
    leave->setInterval(20);
    const auto told = [leave] {
        if (leave->isActive()) return;
        LongAction::endAll();
        leave->start();
    };
    // What opened a dialog, or shows how far it is, comes to its end first; it may open another one that says how it went.
    QObject::connect(leave, &QTimer::timeout, window, [window, leave] {
        if (QWidget *popup = QApplication::activePopupWidget()) popup->close();
        auto *open = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        for (QWidget *top : QApplication::topLevelWidgets())
            if (auto *dialog = qobject_cast<QDialog *>(top); !open && dialog && dialog->isVisible()) open = dialog;
        if (open) open->reject();
        if (QThread::currentThread()->loopLevel() > 1 || LongAction::running()) return;
        leave->stop();
        window->exitProgram();
    });
#ifdef Q_OS_WIN
    if (g_leave) return;
    g_leave = told;
    WNDCLASSW kind = {};
    kind.lpfnWndProc = asked;
    kind.hInstance = GetModuleHandleW(nullptr);
    kind.lpszClassName = L"EverywhereSessionEnd";
    RegisterClassW(&kind);
    const HWND listener = CreateWindowExW(0, kind.lpszClassName, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, kind.hInstance, nullptr);
    QObject::connect(window, &QObject::destroyed, qApp, [listener] {
        g_leave = nullptr;
        DestroyWindow(listener);
    });
#endif
#ifdef Q_OS_UNIX
    if (g_pipe[0] >= 0 || ::pipe2(g_pipe, O_CLOEXEC | O_NONBLOCK) != 0) return;
    auto *notifier = new QSocketNotifier(g_pipe[0], QSocketNotifier::Read, window);
    QObject::connect(notifier, &QSocketNotifier::activated, leave, [notifier, told] {
        notifier->setEnabled(false);
        told();
    });
    struct sigaction action = {};
    action.sa_handler = ::told;
    action.sa_flags = SA_RESTART | static_cast<int>(SA_RESETHAND);
    for (const int signal : {SIGTERM, SIGHUP, SIGINT}) ::sigaction(signal, &action, nullptr);
#endif
}
