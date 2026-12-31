#include "sessionend.h"

#include "longaction.h"
#include "mainwindow.h"

#include <QApplication>
#include <QDialog>
#include <QMenu>
#include <QSocketNotifier>
#include <QThread>
#include <QTimer>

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

void SessionEnd::follow([[maybe_unused]] MainWindow *window) {
#ifdef Q_OS_UNIX
    if (g_pipe[0] >= 0 || ::pipe2(g_pipe, O_CLOEXEC | O_NONBLOCK) != 0) return;
    auto *notifier = new QSocketNotifier(g_pipe[0], QSocketNotifier::Read, window);
    auto *leave = new QTimer(window);
    leave->setInterval(20);
    QObject::connect(notifier, &QSocketNotifier::activated, leave, [notifier, leave] {
        notifier->setEnabled(false);
        LongAction::endAll();
        leave->start();
    });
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
    struct sigaction action = {};
    action.sa_handler = told;
    action.sa_flags = SA_RESTART | static_cast<int>(SA_RESETHAND);
    for (const int signal : {SIGTERM, SIGHUP, SIGINT}) ::sigaction(signal, &action, nullptr);
#endif
}
