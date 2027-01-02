#include "tests.h"

#include "../settingsfile.h"
#include "../mainwindow.h"
#include "../resultmodel.h"
#include "../previewpane.h"
#include "../splitview.h"
#include "../thumbnails.h"

#include <QAbstractButton>
#include <QAbstractItemView>
#include <QAction>
#include <QApplication>
#include <QContextMenuEvent>
#include <QDateTime>
#include <QDialog>
#include <QDir>
#include <QDirIterator>
#include <QFileDialog>
#include <QInputDialog>
#include <QPointer>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QElapsedTimer>
#include <QKeyEvent>
#include <QImage>
#include <QLineEdit>
#include <QListView>
#include <QMenu>
#include <QMenuBar>
#include <QMouseEvent>
#include <QRandomGenerator>
#include <QScrollBar>
#include <QSettings>
#include <QPixmapCache>
#include <QTabBar>
#include <QTableView>
#include <QTemporaryDir>
#include <QClipboard>
#include <QGuiApplication>
#include <QStandardPaths>
#include <QPushButton>
#include <QTableWidget>
#include <QTimer>
#include <QThread>
#include <QWheelEvent>
#include <algorithm>
#include <atomic>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <thread>
#ifdef Q_OS_UNIX
#include <fcntl.h>
#include <malloc.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

// Uses the window as somebody would who does not look: keys, clicks, menus, dialogs and searches by chance. It may well
// ask to delete files, start programs or change settings, so it runs only where tools/window-random.sh puts it: in a
// closed container with a service and files of its own.
#if defined(__SANITIZE_ADDRESS__) && defined(__x86_64__)
#include <sanitizer/asan_interface.h>
#include <sanitizer/common_interface_defs.h>
#include <ucontext.h>
#define DESCRIBE_CRASHES
#endif

namespace {

#ifdef DESCRIBE_CRASHES
// Qt itself is not built with the sanitizer, so its use of something this program freed ends in a crash without a word
// about what it was: the registers mostly still have its address.
struct sigaction s_before;
void describe(int, siginfo_t *info, void *context) {
    const auto &registers = static_cast<ucontext_t *>(context)->uc_mcontext.gregs;
    for (int r = REG_R8; r <= REG_RCX; ++r) {
        auto *at = reinterpret_cast<void *>(registers[r]);
        const char *kind = __asan_locate_address(at, nullptr, 0, nullptr, nullptr);
        if (kind && QByteArray(kind) == "heap" && __asan_address_is_poisoned(at)) __asan_describe_address(at);
    }
    sigaction(SIGSEGV, &s_before, nullptr);
    // A crash happens again on return; a signal sent by the watch below does not.
    if (info->si_code <= 0) raise(SIGSEGV);
}
#endif

#ifdef Q_OS_UNIX
// The service of the container, when the test is to end and start it itself (RESTARTS=yes): EVERYWHERE_RANDOM_SERVICE is the
// program and EVERYWHERE_SERVE its folder and socket. It reads the folder once, when it starts, and follows no changes.
class Service {
public:
    static bool given() { return qEnvironmentVariableIsSet("EVERYWHERE_RANDOM_SERVICE"); }
    // It is ended without a word to its clients, as by a crash.
    void end() {
        if (m_pid <= 0) return;
        ::kill(m_pid, SIGKILL);
        ::waitpid(m_pid, nullptr, 0);
        m_pid = 0;
    }
    void start() {
        end();
        const QByteArray program = qgetenv("EVERYWHERE_RANDOM_SERVICE"), socket = qgetenv("EVERYWHERE_SERVE").split(':').value(1);
        ::unlink(socket.constData());
        m_pid = ::fork();
        if (m_pid == 0) {
            if (const int log = ::open("/tmp/service.log", O_WRONLY | O_CREAT | O_APPEND, 0600); log >= 0) ::dup2(log, 1), ::dup2(log, 2);
            for (int fd = 3; fd < 1024; ++fd) ::close(fd);
            ::execl(program.constData(), program.constData(), "--ignored", "--exact", "service::tests::serve_a_folder", nullptr);
            ::_exit(127);
        }
        ++starts;
    }
    int starts = 0;

private:
    pid_t m_pid = 0;
};
#endif

const char *const Words[] = {"report", "*.txt", "ext:jpg", "a b", "size:>1kb", "regex:^f.*t$", "dm:today", "<a|b> !c", "folder:", "\"", "content:x", "sort:size", "file 1 ", "é日本",
                             "path:docs", "wfn:", "(", "dm:2026-1", "parent:/home", "$stem:", "fuzzy:x", "/", "tags:a", "a:b:c", "%s", "case:R", "dupe:", "width:>1", " ", "*", "?"};

class Player : public QObject {
public:
    // Seeds from 1000 leave the program again and again, from inside whatever is open or waiting at the moment.
    Player(const QString &socket, quint32 seed) : m_socket(socket), m_rng(seed), m_slow(seed % 2), m_leaves(seed >= 1000) {
#ifdef Q_OS_UNIX
        if (Service::given()) m_service.start(), restartLater();
#endif
        open();
    }
    std::atomic<qint64> steps{0};
    void next() {
        // Asked for before the step, since a step that opens a dialog or a menu returns only when that is closed.
        QTimer::singleShot(pick(12) ? 0 : 60, this, [this] { step(); });
    }

private:
    int pick(int n) { return n <= 0 ? 0 : static_cast<int>(m_rng.bounded(n)); }
    void open() {
        m_window = std::make_unique<MainWindow>(m_socket);
        m_window->resize(900, 600);
        m_window->show();
        m_window->activateWindow();
        if (!m_slow) return;
        for (ResultModel *model : m_window->findChildren<ResultModel *>()) model->behaveAsIfSlow();
    }
    void say(const QString &what) { const QWidget *modal = QApplication::activeModalWidget();
        std::printf("%lld %d%s %s\n", static_cast<long long>(steps.load()), m_depth, modal ? qPrintable(QLatin1Char('/') + QString::fromLatin1(modal->metaObject()->className())) : "", qPrintable(what)); }
#ifdef Q_OS_UNIX
    // Whatever is open or waiting at the moment. Often it is back before the window has looked, sometimes only after seconds.
    void restartLater() {
        QTimer::singleShot(200 + pick(6000), qApp, [this] {
            say(QStringLiteral("the service ends"));
            m_service.end();
            QTimer::singleShot(pick(2) ? 0 : pick(4000), qApp, [this] { say(QStringLiteral("the service starts")); m_service.start(); restartLater(); });
        });
    }
    Service m_service;
#endif
    static QString name(const QObject *o) { return QString::fromLatin1(o->metaObject()->className()) + QLatin1Char(' ') + o->objectName(); }

    void step() {
        ++steps;
        next();
        ++m_depth;
        act();
        --m_depth;
    }
    void act() {
        QWidget *popup = QApplication::activePopupWidget();
        QWidget *modal = QApplication::activeModalWidget();
        QWidget *top = popup ? popup : modal;
        if (!top) {
            QWidgetList shown;
            for (QWidget *w : QApplication::topLevelWidgets())
                if (w->isVisible() && w->windowType() != Qt::ToolTip) shown << w;
            if (shown.isEmpty()) {
                say(QStringLiteral("everything is closed: shown again"));
                m_window->show();
                return;
            }
            top = shown.at(pick(shown.size()));
        }
        if (m_leaves && !pick(6)) return leaveOrWait();
        // Dialogs inside dialogs inside menus end at some point.
        if (top != m_window.get() && !pick(m_depth > 5 ? 2 : 40)) {
            say(QStringLiteral("close ") + name(top));
            if (auto *dialog = qobject_cast<QDialog *>(top); dialog && pick(2)) dialog->reject();
            else top->close();
            return;
        }
        switch (pick(12)) {
        case 0: return trigger(top);
        case 1:
        case 2: return type(top);
        case 3:
        case 4: return key(top);
        case 5: return wheel(top);
        case 6: return pick(6) ? click(top) : shape(top);
        default: return click(top);
        }
    }
    // File > Exit, or one of the commands that wait for rows of the list, or open a dialog, in a loop of their own.
    void leaveOrWait() {
        const QString wanted = QString::fromLatin1(pick(3) ? pick(4) ? "Find &Next" : "&Go To..." : "E&xit");
        for (QAction *a : m_window->findChildren<QAction *>()) {
            if (a->text() != wanted || !a->isEnabled()) continue;
            say(QStringLiteral("action ") + wanted);
            return a->trigger();
        }
        say(QStringLiteral("no action ") + wanted);
    }
    void trigger(QWidget *top) {
        QList<QAction *> actions;
        for (QAction *a : top->findChildren<QAction *>())
            if (a->isEnabled() && a->isVisible() && !a->isSeparator() && !a->menu()) actions << a;
        if (actions.isEmpty()) return;
        QAction *a = actions.at(pick(actions.size()));
        say(QStringLiteral("action ") + a->text());
        a->trigger();
    }
    // The focus follows a new dialog a moment later; keys never reach the window behind it.
    static QWidget *focused(QWidget *top) {
        QWidget *to = QApplication::focusWidget();
        return to && to->window() == top ? to : top;
    }
    void type(QWidget *top) {
        QWidget *to = focused(top);
        const auto edits = top->findChildren<QLineEdit *>();
        if (!edits.isEmpty() && pick(2)) to = edits.at(pick(edits.size()));
        const QString text = pick(12) ? QString::fromUtf8(Words[pick(std::size(Words))]) : QString(pick(3000), QLatin1Char('x'));
        say(QStringLiteral("type %1 in %2").arg(text.left(30), name(to)));
        if (auto *edit = qobject_cast<QLineEdit *>(to); edit && pick(3)) edit->selectAll();
        QPointer<QWidget> alive = to;
        if (text.size() > 40) return send(alive, 0, Qt::NoModifier, text);
        for (const QChar c : text) send(alive, 0, Qt::NoModifier, QString(c));
    }
    void send(const QPointer<QWidget> &to, int code, Qt::KeyboardModifiers with, const QString &text) {
        QKeyEvent press(QEvent::KeyPress, code, with, text);
        if (to) QApplication::sendEvent(to, &press);
        QKeyEvent release(QEvent::KeyRelease, code, with, text);
        if (to) QApplication::sendEvent(to, &release);
    }
    void key(QWidget *top) {
        static constexpr int Keys[] = {Qt::Key_Return, Qt::Key_Escape, Qt::Key_Tab, Qt::Key_Backtab, Qt::Key_Up, Qt::Key_Down, Qt::Key_Left, Qt::Key_Right, Qt::Key_Home, Qt::Key_End,
                                       Qt::Key_PageUp, Qt::Key_PageDown, Qt::Key_Delete, Qt::Key_Backspace, Qt::Key_Space, Qt::Key_F1, Qt::Key_F2, Qt::Key_F3, Qt::Key_F5, Qt::Key_F11, Qt::Key_Menu};
        static constexpr Qt::KeyboardModifiers With[] = {Qt::NoModifier, Qt::NoModifier, Qt::NoModifier, Qt::ShiftModifier, Qt::ControlModifier, Qt::AltModifier, Qt::ControlModifier | Qt::ShiftModifier};
        const int code = pick(3) ? Keys[pick(std::size(Keys))] : pick(4) ? Qt::Key_A + pick(26) : Qt::Key_0 + pick(10);
        const Qt::KeyboardModifiers with = With[pick(std::size(With))];
        const QPointer<QWidget> to = focused(top);
        const QKeySequence keys(static_cast<int>(with.toInt()) | code);
        say(QStringLiteral("key %1 in %2").arg(keys.toString(), name(to)));
        // The window's shortcuts are actions; an event sent to a widget does not reach them.
        if (with != Qt::NoModifier || code >= Qt::Key_F1)
            for (QAction *a : m_window->findChildren<QAction *>())
                if (!QApplication::activeModalWidget() && !QApplication::activePopupWidget() && a->isEnabled() && a->shortcuts().contains(keys)) return a->trigger();
        send(to, code, with, code >= Qt::Key_0 && code <= Qt::Key_Z ? QString(QChar(code)).toLower() : QString());
    }
    QWidget *part(QWidget *top) {
        QWidgetList parts{top};
        for (QWidget *w : top->findChildren<QWidget *>())
            if (w->isVisible() && w->isEnabled() && w->window() == top && !w->size().isEmpty()) parts << w;
        return parts.at(pick(parts.size()));
    }
    void click(QWidget *top) {
        const QPointer<QWidget> w = part(top);
        const QPointF at(pick(w->width()), pick(w->height()));
        const Qt::MouseButton button = pick(5) ? Qt::LeftButton : Qt::RightButton;
        static constexpr Qt::KeyboardModifiers With[] = {Qt::NoModifier, Qt::NoModifier, Qt::NoModifier, Qt::ShiftModifier, Qt::ControlModifier};
        const Qt::KeyboardModifiers with = With[pick(std::size(With))];
        const int kind = pick(8);
        say(QStringLiteral("click %1 at %2,%3 button %4 kind %5").arg(name(w)).arg(at.x()).arg(at.y()).arg(button).arg(kind));
        auto mouse = [&](QEvent::Type type, QPointF p, Qt::MouseButton changed, Qt::MouseButtons held) {
            if (!w || !w->isVisible()) return;  // no pointer is over what is hidden
            QMouseEvent e(type, p, w->mapToGlobal(p), changed, held, with);
            QApplication::sendEvent(w, &e);
        };
        mouse(QEvent::MouseMove, at, Qt::NoButton, Qt::NoButton);
        mouse(QEvent::MouseButtonPress, at, button, button);
        if (kind == 0) {  // a drag of the pointer, not of a file: the button goes up again before the desktop is asked
            const QPointF there(at.x() + pick(200) - 100, at.y() + pick(200) - 100);
            mouse(QEvent::MouseMove, (at + there) / 2, Qt::NoButton, button);
            mouse(QEvent::MouseButtonRelease, there, button, Qt::NoButton);
            return;
        }
        mouse(QEvent::MouseButtonRelease, at, button, Qt::NoButton);
        if (kind == 1) {
            mouse(QEvent::MouseButtonDblClick, at, button, button);
            mouse(QEvent::MouseButtonRelease, at, button, Qt::NoButton);
        }
        if (button == Qt::RightButton && w && w->isVisible()) {
            QContextMenuEvent e(QContextMenuEvent::Mouse, at.toPoint(), w->mapToGlobal(at.toPoint()), with);
            QApplication::sendEvent(w, &e);
        }
    }
    void wheel(QWidget *top) {
        QWidget *w = part(top);
        const QPointF at(pick(w->width()), pick(w->height()));
        const int turn = (pick(2) ? 120 : -120) * (1 + pick(5));
        const Qt::KeyboardModifiers with = pick(4) ? Qt::NoModifier : Qt::ControlModifier;
        say(QStringLiteral("wheel %1 %2").arg(name(w)).arg(turn));
        QWheelEvent e(at, w->mapToGlobal(at), {}, {0, turn}, Qt::NoButton, with, Qt::NoScrollPhase, false);
        QApplication::sendEvent(w, &e);
    }
    void shape(QWidget *top) {
        switch (pick(5)) {
        case 0:
            // Only from the outermost loop: what runs inside a dialog still belongs to the old window.
            if (m_depth == 1 && !QApplication::activeModalWidget() && !QApplication::activePopupWidget()) {
                say(QStringLiteral("the program is closed and started again"));
                m_window->close();
                m_window.reset();
                open();
            }
            return;
        case 1:
            say(QStringLiteral("close ") + name(top));
            top->close();
            return;
        default:
            say(QStringLiteral("resize ") + name(top));
            top->resize(50 + pick(1500), 50 + pick(1000));
        }
    }

    QString m_socket;
    QRandomGenerator m_rng;
    const bool m_slow;
    const bool m_leaves;
    std::unique_ptr<MainWindow> m_window;
    int m_depth = 0;
};

#ifdef Q_OS_UNIX
// Changes files in a folder of its own while the window that lists it scrolls, selects, sorts and searches. Now and then
// it leaves the files alone until the window has caught up, and then what the window has must be what a new search finds:
// every row it has loaded, how many there are and their size, and the files that were selected.
class Follower : public QObject {
public:
    Follower(const QString &socket, const QString &folder, quint32 seed, int seconds)
        : m_window(socket), m_probe(socket), m_socket(socket), m_folder(folder), m_rng(seed), m_slow(seed % 2), m_seed(seed), m_seconds(seconds) {
        m_window.setCancelAsker([](bool) { return true; });
        m_window.showColumns({ResultModel::Name, ResultModel::Path, ResultModel::Size, ResultModel::Modified, ResultModel::FileId}, false);
        m_window.resize(900, 600);
        m_window.show();
        if (m_slow) model()->behaveAsIfSlow();
        connect(model(), &ResultModel::updateFinished, this, [this](bool ok) { ++(ok ? m_updates : m_refused); });
        // What the window hears of its list, between the steps: a selection that is lost depends on their order.
        const auto rows = [](const ev::Ranges &ranges) {
            qint64 n = 0;
            for (const auto &r : ranges) n += qint64(r.second) - r.first + 1;
            return n;
        };
        const auto heard = [this](const QString &what) {
            QItemSelection now = view()->selectionModel()->selection();
            int selected = 0;
            for (const QItemSelectionRange &r : std::as_const(now)) selected += r.height();
            std::printf("    %s heard: %s; %d of %d selected\n", qPrintable(QTime::currentTime().toString(QStringLiteral("HH:mm:ss.zzz"))), qPrintable(what), selected, model()->rowCount());
        };
        connect(model(), &ResultModel::rowsMoving, this, [=](const ev::Update &u) {
            heard(QStringLiteral("version %1, %2 out, %3 in, %4 changed").arg(u.version).arg(rows(u.removed)).arg(rows(u.inserted)).arg(rows(u.updated)));
        });
        connect(model(), &ResultModel::updateFinished, this, [=](bool ok) { heard(ok ? QStringLiteral("updated") : QStringLiteral("update refused")); });
        connect(model(), &ResultModel::requestSearch, this, [=](quint64, const QString &, quint8 flags) { heard(QStringLiteral("asks to search, flags %1").arg(flags)); });
        connect(model(), &ResultModel::requestSelection, this, [=](quint64, const ev::Ranges &r) { heard(QStringLiteral("tells the service of %1 selected").arg(rows(r))); });
        connect(model(), &ResultModel::selectionTaken, this, [=](bool ok) { heard(ok ? QStringLiteral("selection taken") : QStringLiteral("selection refused")); });
        connect(model(), &ResultModel::selectionRestored, this, [=](const ev::Ranges &r) { heard(QStringLiteral("the service has %1 selected").arg(rows(r))); });
        connect(model(), &ResultModel::searchFinished, this, [=](bool ok) { heard(ok ? QStringLiteral("searched") : QStringLiteral("search failed")); });
        // A list searched again keeps the selection, but where Shift selects from only when that is one file.
        connect(model(), &ResultModel::searchFinished, this, [this] {
            const QItemSelection &now = view()->selectionModel()->selection();
            const ev::Row *one = now.size() == 1 && now[0].top() == now[0].bottom() ? model()->loadedRow(now[0].top()) : nullptr;
            m_anchor = one ? one->path : QByteArray();
        });
        if (Service::given()) m_service.start();
        QDir().mkpath(m_folder + QStringLiteral("/many"));
        for (int i = 0; i < (m_selecting ? 60 : 1500); ++i) write(m_folder + QStringLiteral("/many/file %1.txt").arg(i), pick(3000));
        m_clock.start();
        search();
    }
    std::atomic<qint64> steps{0};
    void next() { QTimer::singleShot(pick(60), this, [this] { step(); }); }

private:
    int pick(int n) { return n <= 0 ? 0 : static_cast<int>(m_rng.bounded(n)); }
    ResultModel *model() { return m_window.model(); }
    QTableView *view() { return m_window.view(); }
    void say(const QString &what) { std::printf("%lld %s\n", static_cast<long long>(steps.load()), qPrintable(what)); }
    // Lets the window work for so long, or until `done`.
    bool wait(int ms, const std::function<bool()> &done = [] { return false; }) {
        QElapsedTimer waited;
        waited.start();
        while (!done()) {
            if (waited.hasExpired(ms)) return false;
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
            QThread::msleep(2);
            ++steps;
        }
        return true;
    }

    void step() {
        ++steps;
        if (m_clock.hasExpired(m_seconds * 1000LL)) {
            compare();
            if (Service::given()) {
                std::printf("%lld selected files kept over a start of the service, %d lost\n", static_cast<long long>(m_kept), m_lost);
                fileList();
            }
            std::printf("ok: %d changes of files, %d updates of the list and %d refused, %d comparisons of %lld rows in %d s from seed %u, %d rescans; the service missed a linked file %d times, and went on during a comparison %d times; it was started %d times; %d actions on %lld selected files, %d of them pasted, %d of the older ones undone, %d steps in a second window, %d undone or done again, %d searches typed, %d other tabs, panes and views, after which %d files were not selected any more\n", m_changes, m_updates, m_refused, m_compared,
                        static_cast<long long>(m_rows), m_seconds, m_seed, m_rescans, m_missed, m_overtaken, m_service.starts, m_actions, static_cast<long long>(m_acted), m_pasted, m_older, m_beside, m_undone, m_typed, m_elsewhere, m_dropped);
            std::_Exit(0);
        }
        if (Service::given() && !pick(25)) restart();
        if (m_selecting) {
            selecting();
            return next();
        }
        switch (pick(20)) {
        case 0: case 1: case 2: case 3: case 4: case 5: case 6: change(1 + pick(pick(8) ? 6 : 300)); break;
        case 7: case 8: case 9: click(); break;
        case 10: case 11: key(); break;
        case 12: pick(3) ? pick(2) ? scroll() : type() : second(); break;
        case 13: pick(3) ? sort() : search(); break;
        case 14: pick(3) ? other() : elsewhere(); break;
        case 16: pick(2) ? act() : elsewhere(); break;
        case 17: pick(6) ? act() : undoOlder(); break;
        case 15: pick(3) ? click() : compare(); break;
        // The list does not follow while it is being scrolled.
        default: wait(pick(900));
        }
        if (m_window.paneCount() == 2 && m_places.size() == 1)
            if (MirrorPane *mirror = m_window.paneMirror(1 - m_window.hostPaneIndex())) compareMirror(mirror, m_places[0]);
        next();
    }

    // SELECT=yes: only what a selection can be lost by (#422), over and over: the list moves while all or some of it is selected.
    void selecting() {
        switch (pick(12)) {
        case 0: search(); break;
        case 1: m_window.sortBy(pick(4) ? ResultModel::Modified : ResultModel::Size), m_anchor.clear(); break;
        case 2: case 3: case 4:
            for (int i = 1 + pick(6); i > 0; --i) click();
            act();
            break;
        case 5: m_window.refreshKeepingSelection(); break;
        case 6: wait(pick(900)); break;
        default:
            if (pick(3)) change(1 + pick(20));
            if (pick(2)) wait(pick(300));
            {
                say(QStringLiteral("key Ctrl+A"));
                QKeyEvent e(QEvent::KeyPress, Qt::Key_A, Qt::ControlModifier);
                QApplication::sendEvent(view(), &e);
                selected();
                m_anchor.clear();
            }
            for (int i = pick(4); i > 0; --i) wait(pick(400)), change(1 + pick(5));
            compare();
        }
    }

    // A file list that is open stays what is searched when the service is started again.
    void fileList() {
        const QString list = QStringLiteral("/home/user/some.efu");
        QFile file(list);
        if (file.open(QIODevice::WriteOnly)) file.write("Filename,Size\n\"/x/one.txt\",1\n\"/x/two.txt\",2\n");
        file.close();
        m_window.openFileList(list);
        m_window.setQuery(QString());
        m_window.runSearch();
        const auto listed = [this] { return !model()->isSearching() && model()->rowCount() == 2 && model()->loadedRow(0) && model()->loadedRow(0)->path.startsWith("/x/"); };
        if (!wait(10000, listed)) fail(QStringLiteral("a file list has %1 rows").arg(model()->rowCount()));
        for (int gone : {0, 3000}) {
            m_service.end();
            wait(gone);
            m_service.start();
            wait(3000);
            if (!wait(10000, listed)) fail(QStringLiteral("the file list has %1 rows after a start of the service").arg(model()->rowCount()));
            m_window.setQuery(QStringLiteral("two"));
            m_window.runSearch();
            if (!wait(10000, [this] { return !model()->isSearching() && model()->rowCount() == 1; })) fail(QStringLiteral("a search of the file list finds %1").arg(model()->rowCount()));
            m_window.setQuery(QString());
            m_window.runSearch();
            wait(10000, listed);
        }
    }

    // The service ends, and comes back at once or after a while.
    void restart() {
        say(QStringLiteral("the service ends"));
        m_service.end();
        const int serial = ++m_restarts;
        QTimer::singleShot(pick(2) ? 0 : pick(4000), this, [this, serial] {
            if (serial != m_restarts) return;
            say(QStringLiteral("the service starts"));
            m_service.start();
        });
    }

    // Files.
    void write(const QString &path, int size) {
        QFile file(path);
        if (file.open(QIODevice::WriteOnly)) file.write(QByteArray(size, 'x'));
    }
    // The path, and what was under it, is not the entry it was: if there is one again, it need not be selected.
    void remade(const QString &path) {
        QList<QByteArray> all{QFile::encodeName(path)};
        // The folders it is in have another size now, which takes them out of a search by size and back: "/." for themselves only.
        for (QString up = QFileInfo(path).path(); up.size() >= m_folder.size() && up.startsWith(m_folder); up = QFileInfo(up).path()) all << QFile::encodeName(up) + "/.";
        for (const QByteArray &one : std::as_const(all)) {
            m_remade << one;
            for (Place &place : m_places) place.remade << one;
        }
    }
    bool isRemade(const QByteArray &path) const {
        if (ofTrash(path)) return true;  // files that are thrown away and come back take each other's names there
        if (m_window.query().contains(QLatin1String("size:")) && m_remade.contains(path + "/.")) return true;
        for (const QByteArray &p : m_remade)
            if (path == p || (path.startsWith(p) && path[p.size()] == '/')) return true;
        return false;
    }
    // The files are written to the list of steps without the folder they are all in.
    void did(const char *what, const QString &path, const QString &to = QString()) {
        std::printf("    %s %s %s%s%s\n", qPrintable(QTime::currentTime().toString(QStringLiteral("HH:mm:ss.zzz"))), what, qPrintable(path.mid(m_folder.size() + 1)), to.isEmpty() ? "" : " -> ", qPrintable(to.mid(m_folder.size() + 1)));
    }
    void change(int count) {
        QStringList files, folders{m_folder};
        for (QDirIterator it(m_folder, QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot, QDirIterator::Subdirectories); it.hasNext();) {
            it.next();
            if (it.filePath().contains(QLatin1String("/.Trash-"))) continue;
            (it.fileInfo().isDir() ? folders : files) << it.filePath();
        }
        say(QStringLiteral("%1 changes among %2 files").arg(count).arg(files.size()));
        static const char *const Names[] = {"report", "Übung", "file 7", "a b", "zebra", "日本", "File 7", ".hidden"};
        static const char *const Ends[] = {".txt", ".rs", ".TXT", ""};
        for (int i = 0; i < count; ++i) {
            ++m_changes;
            const QString some = files.value(pick(files.size())), folder = folders.at(pick(folders.size()));
            const QString made = folder + QLatin1Char('/') + QString::fromUtf8(Names[pick(std::size(Names))]) + QString::number(pick(40)) + QString::fromUtf8(Ends[pick(std::size(Ends))]);
            // Now and then a folder with what is in it, though not the one all are in.
            const QString whole = folders.size() > 1 && !pick(8) ? folders.at(1 + pick(folders.size() - 1)) : QString();
            switch (files.size() > 3000 ? 7 : pick(10)) {
            case 0: case 1: case 2: did("write", made); write(made, pick(3) ? pick(3000) : 0); touched(made); break;
            case 3: did("folder", made); QDir().mkdir(made); break;
            case 4: case 5: {
                const QString from = whole.isEmpty() ? some : whole;
                did("rename", from, made);
                remade(from);
                remade(made);  // it may take the place of another
                ::rename(QFile::encodeName(from).constData(), QFile::encodeName(made).constData());
                break;
            }
            case 6: did("write", some); write(some, pick(9000)); touched(some); break;
            case 7:
                did("delete", whole.isEmpty() ? some : whole);
                remade(whole.isEmpty() ? some : whole);
                if (whole.isEmpty()) QFile::remove(some);
                else QDir(whole).removeRecursively();
                break;
            case 8: {
                did("date", some);
                QFile file(some);
                if (file.open(QIODevice::Append)) file.setFileTime(QDateTime::fromSecsSinceEpoch(1000000000 + pick(700000000)), QFileDevice::FileModificationTime);
                touched(some);
                break;
            }
            default:
                did("link", some, made);
                if (struct stat info; ::lstat(QFile::encodeName(some).constData(), &info) == 0) m_linked << info.st_ino;
                ::link(QFile::encodeName(some).constData(), QFile::encodeName(made).constData());
                touched(made);
            }
        }
    }
    // A change of its size may take a file out of the list and bring it back, no longer selected.
    void touched(const QString &path) {
        if (m_window.query().contains(QLatin1String("size:"))) remade(path);
    }

    // The window.
    void search() {
        static const char *const Queries[] = {"", "", "file 1", "ext:txt", "size:>1000", "file:", "folder:", "case:File", "report | zebra", "!7", "regex:[0-9]{2}"};
        const QString query = QStringLiteral("path:\"%1/\" %2").arg(m_folder, QString::fromUtf8(Queries[pick(std::size(Queries))]));
        say(QStringLiteral("search ") + query);
        // The search of the tab just opened, whose list is not here yet: what was selected in that comes back with it.
        const bool again = m_mayLose && model()->isSearching() && query == m_window.query();
        m_window.setQuery(query);
        m_window.runSearch();
        if (!again) m_chosen.clear();
        if (!again) m_known = true;
        m_anchor.clear();
    }
    // Types a search, a key at a time, or pastes it, over the end of the one before; what comes next often comes before the
    // window has begun to search. The folder stays in it: no other file is ever listed.
    void type() {
        QLineEdit *box = m_window.searchBox();
        const QString folder = QStringLiteral("path:\"%1/\" ").arg(m_folder), before = box->text();
        if (!before.startsWith(folder)) return search();
        static const char *const Texts[] = {"file 1", "ext:txt", "report", "zebra | a", "!7", "ile", "folder:", "size:>1000"};
        const auto key = [&](int code, Qt::KeyboardModifiers with, const QString &text) {
            for (const auto kind : {QEvent::KeyPress, QEvent::KeyRelease}) {
                QKeyEvent e(kind, code, with, text);
                QApplication::sendEvent(box, &e);
            }
        };
        const QString text = QString::fromUtf8(Texts[pick(std::size(Texts))]);
        const int back = pick(3) ? pick(static_cast<int>(before.size() - folder.size()) + 1) : static_cast<int>(before.size() - folder.size());
        const int count = pick(4) ? pick(static_cast<int>(text.size()) + 1) : static_cast<int>(text.size());
        const bool paste = !pick(4);
        ++m_typed;
        say(QStringLiteral("%1 \"%2\" after %3 deletions").arg(paste ? QStringLiteral("paste") : QStringLiteral("type"), text.left(count)).arg(back));
        const auto pause = [&] { if (!pick(6)) wait(pick(400)); };
        box->end(false);
        for (int i = 0; i < back; ++i) key(Qt::Key_Backspace, Qt::NoModifier, QStringLiteral("\b")), pause();
        if (paste) {
            QGuiApplication::clipboard()->setText(text.left(count));
            box->paste();
        } else {
            for (const QChar c : text.left(count)) key(0, Qt::NoModifier, QString(c)), pause();
        }
        if (!box->text().startsWith(folder)) return search();  // a completion or a macro made something else of it
        // The same text again may be searched or not. In a new one nothing is selected.
        m_chosen.clear();
        m_known = box->text() != before && isSearch();
        m_anchor.clear();
        if (pick(2)) return;
        say(QStringLiteral("at once"));
        switch (pick(4)) {
        case 0: sort(); break;
        case 1: elsewhere(); break;
        case 2: m_window.refreshKeepingSelection(); break;
        default: change(1 + pick(6)); m_window.refreshKeepingSelection();
        }
    }
    void sort() {
        static constexpr int Columns[] = {ResultModel::Name, ResultModel::Name, ResultModel::Path, ResultModel::Size, ResultModel::Modified, ResultModel::Extension};
        const int column = Columns[pick(std::size(Columns))];
        say(QStringLiteral("sort by ") + ResultModel::columnTitle(column));
        if (pick(3)) m_window.sortBy(column);
        else m_window.setSortOrder(pick(2) ? Qt::AscendingOrder : Qt::DescendingOrder);
        m_anchor.clear();
    }
    void scroll() {
        QScrollBar *bar = view()->verticalScrollBar();
        const int to = pick(3) ? pick(bar->maximum() + 1) : bar->value() + pick(40) - 20;
        say(QStringLiteral("scroll to %1").arg(to));
        bar->setValue(to);
    }
    void other() {
        // The drives are read again while things change: the entries get other numbers. (The service allows one in 30 seconds.)
        if (!m_reread.isValid() || m_reread.hasExpired(60000)) {
            m_reread.start();
            QString why;
            say(QStringLiteral("rescan"));
            ++(ev::Client::rescan(m_socket, &why) ? m_rescans : m_refusedRescans);
        }
        const int what = pick(6);
        say(QStringLiteral("other %1").arg(what));
        switch (what) {
        case 0: m_window.refreshKeepingSelection(); break;
        case 1: m_window.setUpdateMode(m_paused ? 0 : 1); m_paused = !m_paused; break;
        case 2: m_window.resize(300 + pick(1200), 200 + pick(900)); break;
        case 3: m_window.setVisible(!m_window.isVisible()); break;
        // The service takes its time, so more happens while an answer is out.
        default: if (m_slow) model()->holdWorker(pick(900));
        }
    }
    // Another tab, pane or view. Each tab and pane has a selection of its own, which is expected in it when it is back; one
    // pane has tabs or there are two panes. What is not on the screen may lose some of its selection, but gets no other.
    void elsewhere() {
        ++m_elsewhere;
        const int what = pick(6), at = m_window.currentTab();
        if (what < 2) {
            const int mode = pick(4);
            say(QStringLiteral("view %1").arg(mode));
            m_window.setViewMode(mode);
            m_anchor.clear();
            return;
        }
        if (m_window.paneCount() > 1) {
            const Place there = std::exchange(m_places[0], here());
            if (what < 5) {
                say(QStringLiteral("the other pane"));
                MirrorPane *mirror = m_window.paneMirror(1 - m_window.hostPaneIndex());
                if (!mirror) fail(QStringLiteral("a pane has no list"));
                compareMirror(mirror, there);
                emit mirror->resultsActivateRequested();
            } else {
                say(QStringLiteral("close the pane"));
                m_window.runCommand(QStringLiteral("Split View/Close Pane"));
                m_places.clear();
            }
            back(there);
            // Its tab goes to the other pane when a pane is closed.
            while (m_window.paneCount() == 1 && m_window.tabCount() > 1) m_window.closeTab(m_window.tabCount() - 1);
            if (m_places.isEmpty()) m_places.resize(1), search();
            return;
        }
        m_places.resize(m_window.tabCount());
        if (what == 5 && m_window.tabCount() == 1) {
            say(QStringLiteral("split"));
            m_places[0] = here();
            m_window.runCommand(QStringLiteral("Split View/Split Right"));
            if (m_window.paneCount() != 2) fail(QStringLiteral("there are %1 panes").arg(m_window.paneCount()));
            back({});
            search();
        } else if (m_window.tabCount() == 1 || (what == 2 && m_window.tabCount() < 4)) {
            say(QStringLiteral("a new tab"));
            m_places[at] = here();
            m_window.newTab();
            m_places.insert(m_window.currentTab(), Place());
            back({});
            search();
        } else if (what == 3) {
            say(QStringLiteral("close the tab"));
            m_places.removeAt(at);
            m_window.closeTab(at);
            back(m_places.value(m_window.currentTab()));
        } else {
            const int to = (at + 1 + pick(m_window.tabCount() - 1)) % m_window.tabCount();
            say(QStringLiteral("tab %1").arg(to));
            m_places[at] = here();
            m_window.setCurrentTab(to);
            back(m_places[to]);
        }
    }
    struct Place {
        QSet<QByteArray> chosen, remade;
        bool known = false;
        QByteArray focus;
    };
    Place here() const { return {m_chosen, m_remade, m_known, m_focus}; }
    void back(const Place &place) {
        m_chosen = place.chosen;
        m_remade = place.remade;
        m_known = place.known;
        m_focus.clear();
        m_anchor.clear();
        m_mayLose = true;
    }
    // The list of a pane beside has nothing selected that was not selected in it.
    void compareMirror(MirrorPane *mirror, const Place &there) {
        if (!there.known || mirror->model()->isSearching()) return;
        for (const QItemSelectionRange &range : mirror->view()->selectionModel()->selection())
            for (int r = range.top(); r <= range.bottom(); ++r)
                if (const ev::Row *row = mirror->model()->loadedRow(r); row && !there.chosen.contains(row->path))
                    fail(QStringLiteral("selected in the pane beside, but nobody selected it: ") + QString::fromUtf8(row->path));
    }

    // What is on the disk: the number, size and date of each file.
    static constexpr const char *Actions[] = {"delete", "rename", "move", "copy", "trash"};
    QHash<QByteArray, QString> disk() const { return disk(m_folder); }
    static QHash<QByteArray, QString> disk(const QString &folder) {
        QHash<QByteArray, QString> all;
        for (QDirIterator it(folder, QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot, QDirIterator::Subdirectories); it.hasNext();) {
            const QByteArray path = QFile::encodeName(it.next());
            struct stat info;
            if (::lstat(path.constData(), &info) == 0) all.insert(path, S_ISDIR(info.st_mode) ? QString::number(info.st_ino) : QStringLiteral("%1 %2 %3").arg(info.st_ino).arg(info.st_size).arg(info.st_mtime));
        }
        return all;
    }
    static bool within(const QByteArray &path, const QSet<QByteArray> &chosen) {
        if (chosen.contains(path)) return true;
        for (qsizetype slash = path.lastIndexOf('/'); slash > 0; slash = path.lastIndexOf('/', slash - 1))
            if (chosen.contains(path.first(slash))) return true;
        return false;
    }
    // Deletes, renames, moves or copies what is selected, while files change under the dialogs, and looks that no other
    // file was touched.
    void act() {
        QSet<QByteArray> chosen;
        for (const QItemSelectionRange &range : view()->selectionModel()->selection())
            for (int r = range.top(); r <= range.bottom(); ++r) {
                const ev::Row *row = model()->loadedRow(r);
                if (!row || chosen.size() == 300) return;
                chosen << row->path;
            }
        if (chosen.isEmpty()) return;
        // (`many` has most of the files.)
        const QByteArray many = QFile::encodeName(m_folder + QStringLiteral("/many"));
        if (chosen.contains(many) || std::any_of(chosen.cbegin(), chosen.cend(), ofTrash)) return;
        if (!pick(5)) return cutAndPaste(chosen);
        const int what = pick(5), steps = m_window.undoCount(), serial = ++m_actions;
        m_acted += chosen.size();
        const auto &Names = Actions;
        say(QStringLiteral("%1 %2 selected files").arg(QString::fromUtf8(Names[what])).arg(chosen.size()));
        for (const QByteArray &path : std::as_const(chosen)) did("chosen", QFile::decodeName(path));
        const QString made = QStringLiteral("made %1").arg(serial), target = m_folder + QLatin1Char('/') + made;
        const bool into = what == 2 || what == 3;
        if (into) QDir().mkdir(target);
        QHash<QByteArray, QString> before = disk();
        bool asked = false;
        QTimer answers;
        QObject::connect(&answers, &QTimer::timeout, &answers, [&] {
            QWidget *dialog = QApplication::activeModalWidget();
            if (!dialog) return;
            if (!asked) {
                asked = true;
                answers.stop();  // events run below
                // The list changes under the question.
                if (pick(2)) {
                    change(1 + pick(20));
                    if (pick(2)) m_window.refreshKeepingSelection();
                    wait(pick(1500));
                    before = disk();
                }
                if (into) QDir().mkdir(target), before.insert(QFile::encodeName(target), {});
                answers.start(20);
            }
            if (auto *box = qobject_cast<QMessageBox *>(dialog)) {
                if (QAbstractButton *yes = box->button(QMessageBox::Yes)) yes->click();
                else box->accept();
            } else if (auto *name = qobject_cast<QInputDialog *>(dialog)) {
                name->setTextValue(made);
                name->accept();
            } else if (auto *folder = qobject_cast<QFileDialog *>(dialog)) {
                if (auto *edit = folder->findChild<QLineEdit *>(QStringLiteral("fileNameEdit"))) edit->setText(target);
                QMetaObject::invokeMethod(folder, "accept");
            } else if (auto *edit = dialog->findChild<QPlainTextEdit *>()) {
                QStringList names;
                for (int i = 0; i < edit->toPlainText().split(QLatin1Char('\n')).size(); ++i) names << made + QLatin1Char(' ') + QString::number(i);
                edit->setPlainText(names.join(QLatin1Char('\n')));
                static_cast<QDialog *>(dialog)->accept();
            }
        });
        answers.start(20);
        static const char *const Commands[] = {"File/Delete (Permanently)", "File/Rename", "Edit/Move to Folder...", "Edit/Copy to Folder...", "File/Delete"};
        if (!m_window.runCommand(QString::fromUtf8(Commands[what]))) fail(QStringLiteral("no command: ") + QString::fromUtf8(Commands[what]));
        // One name is typed in the list.
        if (QPointer<QLineEdit> field = m_window.findChild<QLineEdit *>(QStringLiteral("renameField")); what == 1 && field && !field->isReadOnly()) {
            // The list changes meanwhile.
            if (pick(2)) {
                change(1 + pick(20));
                if (pick(2)) m_window.refreshKeepingSelection();
                wait(pick(1500));
                before = disk();
            }
            if (!field || field->isReadOnly()) return fail(QStringLiteral("the name was no longer typed after the list changed"));
            field->setText(made);
            QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
            QCoreApplication::sendEvent(field, &enter);
            wait(50);  // what could not be renamed is said, and the field comes back
            if (auto *again = m_window.findChild<QLineEdit *>(QStringLiteral("renameField")); again && !again->isReadOnly()) {
                QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
                QCoreApplication::sendEvent(again, &escape);
            }
        }
        answers.stop();
        const QHash<QByteArray, QString> after = disk();
        const QByteArray token = QFile::encodeName(made);
        for (auto it = before.cbegin(); it != before.cend(); ++it) {
            const auto now = after.constFind(it.key());
            if ((now != after.cend() && (it->isEmpty() || *now == *it)) || (what != 3 && within(it.key(), chosen))) continue;
            fail(QStringLiteral("%1 of other files: %2 was \"%3\" and is \"%4\"").arg(QString::fromUtf8(Names[what]), QString::fromUtf8(it.key()), *it, now == after.cend() ? QStringLiteral("gone") : *now));
        }
        for (auto it = after.cbegin(); it != after.cend(); ++it)
            if (!before.contains(it.key()) && !(what == 4 && ofTrash(it.key())) && (what == 0 || what == 4 || !it.key().contains(token))) fail(QStringLiteral("%1 made ").arg(QString::fromUtf8(Names[what])) + QString::fromUtf8(it.key()));
        // What came into the folder has the name of something that was selected.
        if (into)
            for (const QString &name : QDir(target).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot))
                if (!before.contains(QFile::encodeName(target + QLatin1Char('/') + name)) && std::none_of(chosen.cbegin(), chosen.cend(), [&](const QByteArray &path) { return name.startsWith(QFileInfo(QFile::decodeName(path)).completeBaseName()); }))
                    fail(QStringLiteral("%1 took ").arg(QString::fromUtf8(Names[what])) + name);
        if (what == 0 || what == 4)
            for (const QByteArray &path : std::as_const(chosen))
                if (after.contains(path)) fail(QStringLiteral("not deleted: ") + QString::fromUtf8(path));
        for (const QByteArray &path : std::as_const(chosen)) remade(QFile::decodeName(path));
        remade(target);
        if (what == 1) m_known = false;  // the new names may be in another list
        if (m_window.undoCount() == steps) return;
        QSet<QByteArray> fresh;
        for (auto it = after.cbegin(); it != after.cend(); ++it)
            if (!before.contains(it.key())) fresh << it.key();
        undoAndRedo(before, after, chosen, fresh, what);
    }
    // Cuts or copies what is selected, and pastes it where another row is.
    void cutAndPaste(const QSet<QByteArray> &chosen) {
        const bool cut = pick(2), drop = !pick(3);
        const int steps = m_window.undoCount();
        QStringList sources;
        for (const QByteArray &path : chosen) sources << QFile::decodeName(path);
        if (!drop && !m_window.runCommand(cut ? QStringLiteral("Edit/Cut") : QStringLiteral("Edit/Copy"))) fail(QStringLiteral("no command to cut or copy"));
        // (Now and then the files change before it is pasted.)
        if (!pick(3)) change(1 + pick(20)), wait(pick(700));
        const int row = pick(model()->rowCount());
        const ev::Row *there = model()->waitForRow(row);
        if (!there || ofTrash(there->path)) return;
        const QByteArray target = there->isDir() ? there->path : there->parent();
        if (!target.startsWith(QFile::encodeName(m_folder)) || ofTrash(target)) return;
        ++m_actions;
        ++m_pasted;
        m_acted += chosen.size();
        say(QStringLiteral("%1%2 %3 selected files into %4").arg(drop ? QStringLiteral("drop, ") : QString(), cut ? QStringLiteral("cut") : QStringLiteral("copy")).arg(chosen.size()).arg(QString::fromUtf8(target)));
        for (const QByteArray &path : chosen) did("chosen", QFile::decodeName(path));
        m_window.selectOnly(row);
        m_anchor.clear();  // Shift selects from that row now
        const QHash<QByteArray, QString> before = disk();
        // What could not be pasted is said.
        QTimer answers;
        QObject::connect(&answers, &QTimer::timeout, &answers, [] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) box->accept();
        });
        answers.start(20);
        if (drop) m_window.dropFiles(sources, QFile::decodeName(target), cut);
        else if (!m_window.runCommand(QStringLiteral("Edit/Paste"))) fail(QStringLiteral("no command to paste"));
        answers.stop();
        const QHash<QByteArray, QString> after = disk();
        for (auto it = before.cbegin(); it != before.cend(); ++it)
            if (const auto now = after.constFind(it.key()); (now == after.cend() || *now != *it) && !(cut && within(it.key(), chosen)))
                fail(QStringLiteral("pasting changed other files: %1 was \"%2\" and is \"%3\"").arg(QString::fromUtf8(it.key()), *it, now == after.cend() ? QStringLiteral("gone") : *now));
        QSet<QByteArray> made;
        for (auto it = after.cbegin(); it != after.cend(); ++it) {
            if (before.contains(it.key())) continue;
            made << it.key();
            const QByteArray inside = it.key().startsWith(target + '/') ? it.key().mid(target.size() + 1) : QByteArray();
            const QByteArray name = inside.left(inside.indexOf('/') < 0 ? inside.size() : inside.indexOf('/'));
            if (name.isEmpty() || std::none_of(chosen.cbegin(), chosen.cend(), [&](const QByteArray &path) { return path.endsWith('/' + name); }))
                fail(QStringLiteral("pasting made ") + QString::fromUtf8(it.key()));
        }
        // Nothing that was cut is lost.
        if (cut) {
            const QHash<QString, QByteArray> left = kept(after);
            for (auto it = before.cbegin(); it != before.cend(); ++it)
                if (!left.contains(*it)) fail(QStringLiteral("cut and lost: ") + QString::fromUtf8(it.key()));
        }
        for (const QByteArray &path : chosen + made) remade(QFile::decodeName(path));
        m_known = false;
        if (!cut)
            for (const QByteArray &path : std::as_const(made)) m_copied << after.value(path);
        if (m_window.undoCount() != steps) undoAndRedo(before, after, chosen, made, cut ? 2 : 3);
    }
    // Another window beside this one: it searches, selects, cancels and opens a file list, and what is looked at here must be
    // as right as without it.
    void second() {
        ++m_beside;
        if (!m_second || !pick(12)) {
            say(m_second ? QStringLiteral("second window: a new one") : QStringLiteral("second window: opened"));
            if (m_second) m_second->close();
            m_second = m_window.createWindow();
            m_second->setCancelAsker([](bool) { return true; });
        }
        ResultModel *list = m_second->model();
        switch (pick(6)) {
        case 0:
        case 1: {
            static const char *const Queries[] = {"", "file 1", "ext:txt", "folder:", "content:no", "regex:[0-9]{2}", "\"unclosed <"};
            const QString text = QStringLiteral("path:\"%1/\" %2").arg(m_folder, QString::fromUtf8(Queries[pick(std::size(Queries))]));
            say(QStringLiteral("second window: search ") + text);
            m_second->setQuery(text);
            m_second->runSearch();
            break;
        }
        case 2:
            say(QStringLiteral("second window: cancel"));
            list->cancelSearch();
            break;
        case 3: {
            // As `es` or a window from before the names: every search of the user.
            say(QStringLiteral("second window: cancel all"));
            QString why;
            ev::Client::cancelSearches(m_socket, &why);
            break;
        }
        case 4:
            say(QStringLiteral("second window: select"));
            if (list->rowCount()) m_second->selectOnly(pick(list->rowCount()));
            break;
        default: {
            const QString file = QDir::tempPath() + QStringLiteral("/second.efu");
            if (list->isFileList()) {
                say(QStringLiteral("second window: close the file list"));
                if (!m_second->runCommand(QStringLiteral("File/Close File List"))) fail(QStringLiteral("no command: Close File List"));
                break;
            }
            say(QStringLiteral("second window: a file list"));
            QFile out(file);
            if (out.open(QIODevice::WriteOnly)) out.write("Filename,Size\n\"/x/one.txt\",1\n\"/x/two.txt\",2\n");
            out.close();
            m_second->openFileList(file);
        }
        }
    }
    // Undoes a step of the history that need not be the last one. Whatever was done since, no file is lost by it but copies.
    void undoOlder() {
        if (m_window.undoCount() < 2) return;
        say(QStringLiteral("undo one of %1 steps").arg(m_window.undoCount()));
        const QHash<QString, QByteArray> all = kept(disk());
        const int steps = m_window.undoCount();
        QTimer answers;
        QObject::connect(&answers, &QTimer::timeout, &answers, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog) return;
            auto *table = dialog->findChild<QTableWidget *>();
            if (!table || !table->rowCount()) return;
            answers.stop();
            table->selectionModel()->select(table->model()->index(pick(table->rowCount()), 0), QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
            for (QPushButton *button : dialog->findChildren<QPushButton *>())
                if (button->text() == QLatin1String("&Undo")) return button->click();
        });
        answers.start(20);
        if (!m_window.runCommand(QStringLiteral("Edit/Undo History..."))) fail(QStringLiteral("no command: Undo History"));
        answers.stop();
        if (m_window.undoCount() >= steps) fail(QStringLiteral("the history undid nothing"));
        ++m_older;
        const QHash<QString, QByteArray> left = kept(disk());
        for (auto it = all.cbegin(); it != all.cend(); ++it)
            if (!left.contains(it.key()) && !m_copied.contains(it.key()) && !isNote(it.value())) fail(QStringLiteral("lost: ") + QString::fromUtf8(it.value()));
        // What came back or went has names that were there before.
        const QHash<QByteArray, QString> now = disk();
        for (auto it = all.cbegin(); it != all.cend(); ++it)
            if (now.value(it.value()) != it.key()) remade(QFile::decodeName(it.value()));
        for (auto it = now.cbegin(); it != now.cend(); ++it)
            if (all.value(it.value()) != it.key()) remade(QFile::decodeName(it.key()));
        m_known = false;
    }
    // The inodes of the files, those in the trash of the home folder too, with their contents' size and date.
    QHash<QString, QByteArray> kept(const QHash<QByteArray, QString> &all) const {
        QHash<QString, QByteArray> found;
        for (auto it = all.cbegin(); it != all.cend(); ++it) found.insert(it.value(), it.key());
        const QString trash = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + QStringLiteral("/Trash/files");
        const QHash<QByteArray, QString> thrown = disk(trash);
        for (auto it = thrown.cbegin(); it != thrown.cend(); ++it) found.insert(it.value(), it.key());
        return found;
    }
    // What the trash notes of a file goes when the file comes back.
    static bool isNote(const QByteArray &path) { return path.endsWith(".trashinfo") && path.contains("/info/"); }
    static bool ofTrash(const QByteArray &path) { return path.contains("/.Trash-"); }
    // Undoes the last action and does it again, a few times, now and then with changes in between. Without changes all is as
    // it was; with them nothing is touched that the action did not touch, and no file is lost but copies nobody worked on.
    void undoAndRedo(const QHash<QByteArray, QString> &before, const QHash<QByteArray, QString> &after, const QSet<QByteArray> &chosen, const QSet<QByteArray> &made, int what) {
        bool clean = true;
        QSet<QString> copies;
        if (what == 3)
            for (const QByteArray &path : made) copies << after.value(path), m_copied << after.value(path);
        for (int turn = 0, turns = pick(4); turn < turns; ++turn) {
            const bool undo = turn % 2 == 0;
            if (undo ? !m_window.undoCount() : !m_window.redoCount()) return;
            if (!pick(3)) {
                // What is renamed into a copy within two milliseconds of its end has the date of the copy: no program can tell.
                QThread::msleep(20);
                change(1 + pick(20));
                if (pick(2)) wait(pick(700));
                clean = false;
            }
            const QHash<QByteArray, QString> old = disk();
            const QHash<QString, QByteArray> all = kept(old);
            say(QStringLiteral("%1 the %2%3").arg(undo ? QStringLiteral("undo") : QStringLiteral("redo"), QString::fromUtf8(Actions[what]), clean ? QString() : QStringLiteral(", after changes")));
            ++m_undone;
            const int steps = undo ? m_window.redoCount() : m_window.undoCount();
            if (!(undo ? m_window.undo() : m_window.redo())) fail(QStringLiteral("it did nothing"));
            const QHash<QByteArray, QString> now = disk();
            const QHash<QString, QByteArray> left = kept(now);
            for (auto it = old.cbegin(); it != old.cend(); ++it)
                if (const auto at = now.constFind(it.key()); (at == now.cend() || *at != *it) && !ofTrash(it.key()) && !within(it.key(), undo ? made : chosen))
                    fail(QStringLiteral("other files: %1 was \"%2\" and is \"%3\"").arg(QString::fromUtf8(it.key()), *it, at == now.cend() ? QStringLiteral("gone") : *at));
            // Of the copies only what the action made may be gone, not what came into their places.
            for (auto it = all.cbegin(); it != all.cend(); ++it)
                if (!left.contains(it.key()) && !(undo && copies.contains(it.key())) && !isNote(it.value())) fail(QStringLiteral("lost: ") + QString::fromUtf8(it.value()));
            if (what == 3 && !undo)
                for (auto it = now.cbegin(); it != now.cend(); ++it)
                    if (!all.contains(it.value())) copies << it.value(), m_copied << it.value();
            if (clean) {
                const QHash<QByteArray, QString> &wanted = undo ? before : after;
                for (auto it = wanted.cbegin(); it != wanted.cend(); ++it)
                    if (const auto at = now.constFind(it.key()); !ofTrash(it.key()) && (at == now.cend() || (what != 3 && !it->isEmpty() && *at != *it)))
                        fail(QStringLiteral("not as it was: %1 was \"%2\" and is \"%3\"").arg(QString::fromUtf8(it.key()), *it, at == now.cend() ? QStringLiteral("gone") : *at));
                for (auto it = now.cbegin(); it != now.cend(); ++it)
                    if (!wanted.contains(it.key()) && !ofTrash(it.key())) fail(QStringLiteral("not there before: ") + QString::fromUtf8(it.key()));
            }
            for (const QByteArray &path : chosen + made) remade(QFile::decodeName(path));
            m_known = false;
            // With nothing left to do it on, what comes next would be about an action before this one.
            if ((undo ? m_window.redoCount() : m_window.undoCount()) == steps) return;
        }
    }
    void click() {
        if (m_window.viewMode()) {
            QAbstractItemView *grid = m_window.grid();
            const QPoint at(pick(grid->viewport()->width()), pick(grid->viewport()->height()));
            const QModelIndex there = grid->indexAt(at);
            if (!there.isValid()) return;
            say(QStringLiteral("click thumbnail %1").arg(there.row()));
            const Qt::KeyboardModifiers with = pick(2) ? Qt::NoModifier : Qt::ControlModifier;
            for (const auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
                QMouseEvent e(type, QPointF(at), grid->viewport()->mapToGlobal(QPointF(at)), Qt::LeftButton, type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, with);
                QApplication::sendEvent(grid->viewport(), &e);
            }
            selected();
            m_anchor.clear();
            return;
        }
        const int row = view()->rowAt(pick(view()->viewport()->height()));
        if (row < 0) return;
        static constexpr Qt::KeyboardModifiers With[] = {Qt::NoModifier, Qt::NoModifier, Qt::ShiftModifier, Qt::ShiftModifier, Qt::ControlModifier};
        const Qt::KeyboardModifiers with = With[pick(std::size(With))];
        say(QStringLiteral("click %1 with %2%3%4: %5").arg(row).arg(with.toInt()).arg(model()->isSearching() ? QStringLiteral(", searching") : QString(),
            model()->isUpdating() ? QStringLiteral(", updating") : QString(), model()->loadedRow(row) ? QString::fromUtf8(model()->loadedRow(row)->name()) : QStringLiteral("not here yet")));
        const QPoint at(view()->visualRect(model()->index(row, 0)).left() + 5, view()->visualRect(model()->index(row, 0)).center().y());
        const ev::Row *there = model()->loadedRow(row);
        const QByteArray path = there ? there->path : QByteArray();
        for (const auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
            QMouseEvent e(type, QPointF(at), view()->viewport()->mapToGlobal(QPointF(at)), Qt::LeftButton, type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, with);
            QApplication::sendEvent(view()->viewport(), &e);
        }
        selected();
        // Shift selects from the file last clicked without it, wherever that is by now.
        if (with != Qt::ShiftModifier) m_anchor = path;
        if (with != Qt::ShiftModifier || m_anchor.isEmpty() || isRemade(m_anchor)) return;
        for (int r = 0; r < model()->rowCount(); ++r) {
            const ev::Row *from = model()->loadedRow(r);
            if (!from || from->path != m_anchor) continue;
            const QItemSelection &now = view()->selectionModel()->selection();
            if (now.size() != 1 || now[0].top() != qMin(r, row) || now[0].bottom() != qMax(r, row))
                fail(QStringLiteral("Shift and a click on row %1 selected %2 to %3, not from row %4, where the file clicked before is").arg(row).arg(now.value(0).top()).arg(now.value(0).bottom()).arg(r) + QStringLiteral(": ") + QString::fromUtf8(m_anchor));
            return;
        }
    }
    void key() {
        static constexpr int Keys[] = {Qt::Key_Down, Qt::Key_Down, Qt::Key_Up, Qt::Key_PageDown, Qt::Key_PageUp, Qt::Key_Home, Qt::Key_End, Qt::Key_A};
        const int code = Keys[pick(std::size(Keys))];
        const Qt::KeyboardModifiers with = code == Qt::Key_A ? Qt::ControlModifier : pick(3) ? Qt::NoModifier : Qt::ShiftModifier;
        say(QStringLiteral("key ") + QKeySequence(static_cast<int>(with.toInt()) | code).toString());
        for (const auto type : {QEvent::KeyPress, QEvent::KeyRelease}) {
            QKeyEvent e(type, code, with);
            QApplication::sendEvent(view(), &e);
        }
        selected();
        m_anchor.clear();
    }
    // Notes which files the window shows as selected, from now on expected to stay so. While a search is out the list is
    // about to be another, and the selection may be the one it was asked to keep.
    void selected() {
        m_mayLose = false;
        m_chosen.clear();
        // (What is typed and not searched yet is a new search, with nothing selected.)
        m_known = !model()->isSearching() && !model()->isUpdating() && !m_window.searchWaits();
        const QModelIndex now = view()->currentIndex();
        const ev::Row *focus = m_known && now.isValid() ? model()->loadedRow(now.row()) : nullptr;
        m_focus = focus ? focus->path : QByteArray();
        for (const QItemSelectionRange &range : view()->selectionModel()->selection())
            for (int r = range.top(); r <= range.bottom() && m_known; ++r) {
                const ev::Row *row = model()->loadedRow(r);
                if (row) m_chosen << row->path;
                else m_known = false;
            }
    }

    // Whether the window has what a new search finds.
    void compare() {
        say(QStringLiteral("compare"));
        if (m_paused) m_window.setUpdateMode(0);
        m_paused = false;
        m_window.show();
        // One that follows no changes has seen them when it starts.
        if (Service::given()) {
            ++m_restarts;
            say(QStringLiteral("the service starts"));
            m_service.start();
            wait(10000, [this] { QString why; ev::Results page; return m_probe.search(QString(), ev::Fresh, 0, 0, 0, 1, &page, &why) || !why.startsWith(QLatin1String("cannot reach")); });
        }
        if (!isSearch()) {
            say(QStringLiteral("what was typed is not a search"));
            search();
        }
        // First the service has to have seen everything.
        QHash<QByteArray, QPair<qint64, qint64>> disk;
        QSet<QByteArray> several;  // files that have, or had, more names than one
        for (QDirIterator it(m_folder, QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot, QDirIterator::Subdirectories); it.hasNext();) {
            it.next();
            struct stat info;
            const QByteArray path = QFile::encodeName(it.filePath());
            if (::lstat(path.constData(), &info) != 0) continue;
            if (m_linked.contains(info.st_ino)) several << path;
            disk.insert(path, {S_ISDIR(info.st_mode) ? -1 : info.st_size, info.st_mtim.tv_sec * 10000000LL + info.st_mtim.tv_nsec / 100 + 116444736000000000LL});
        }
        QVector<ev::Row> found;
        quint64 version = 0;
        QString differs, linked;
        QElapsedTimer waited;
        waited.start();
        const bool seen = wait(60000, [&] {
            version = fresh(QStringLiteral("path:\"%1/\"").arg(m_folder), 0, 0, &found);
            differs.clear();
            linked.clear();
            for (const ev::Row &row : std::as_const(found)) {
                const auto at = disk.constFind(row.path);
                if (at == disk.cend()) differs = QStringLiteral("not on the disk: ") + text(row);
                else if (at->second != row.mtime || (at->first >= 0 && quint64(at->first) != row.size)) (several.contains(row.path) ? linked : differs) = QStringLiteral("on the disk of %1 bytes, modified %2: ").arg(at->first).arg(at->second) + text(row);
            }
            return found.size() == disk.size() && differs.isEmpty() && (linked.isEmpty() || waited.hasExpired(10000));
        });
        // The service can miss a change made through another name of a file. That is no fault of the window, which is only
        // compared with what the service finds.
        if (seen && !linked.isEmpty()) {
            ++m_missed;
            say(QStringLiteral("the service missed a change of a file with several names; ") + linked);
        }
        if (!seen) fail(QStringLiteral("the service has %1 entries after a minute, the disk %2; %3").arg(QString::number(found.size()), QString::number(disk.size()), differs));
        for (int tries = 0;; ++tries) {
            if (!wait(60000, [&] { return model()->version() >= version && !m_window.searchWaits() && !model()->isSearching() && !model()->isUpdating(); }))
                fail(QStringLiteral("the list does not follow: it is of version %1, the service at %2; \"%3\" is searched, the status is \"%4\"").arg(QString::number(model()->version()), QString::number(version), m_window.searchQuery(), m_window.statusText()));
            if (Service::given()) wait(700);  // the pages the window looks for the selected files in
            wait(5000, [&] { return !m_window.looksForSelected(); });
            // From here to the end of the rows nothing else runs: what the window has now has to be right now.
            version = fresh(m_window.searchQuery(), m_window.flagsInUse() & ~ev::KeepSelection, m_window.sortKey(), &found);
            if (version == model()->version()) break;
            // The service went on in between: something else changed on the drive, or it saw a file's other name late.
            ++m_overtaken;
            if (tries == 100) fail(QStringLiteral("the service does not come to rest: it is at %1, the list at %2").arg(version).arg(model()->version()));
            wait(100);
        }
        if (model()->rowCount() != found.size()) fail(QStringLiteral("the window has %1 rows, a new search %2").arg(model()->rowCount()).arg(found.size()));
        QSet<QByteArray> here;
        for (int r = 0; r < found.size(); ++r) {
            here << found[r].path;
            if (view()->isRowHidden(r)) fail(QStringLiteral("row %1 is hidden: %2").arg(r).arg(QString::fromUtf8(found[r].path)));
            const ev::Row *row = model()->loadedRow(r);
            if (!row) continue;
            ++m_rows;
            if (text(*row) != text(found[r])) fail(QStringLiteral("row %1 is\n  %2, a new search has\n  %3").arg(r).arg(text(*row), text(found[r])));
        }
        QSet<QByteArray> chosen;
        quint64 size = 0;
        QSet<int> rows;
        const QItemSelection ranges = view()->selectionModel()->selection();
        for (const QItemSelectionRange &range : ranges)
            for (int r = range.top(); r <= range.bottom(); ++r) {
                chosen << found[r].path;
                rows << r;
                if (!found[r].isDir()) size += found[r].size;
            }
        // More than the window finds again by itself (1000) when the list was replaced at that moment: it says that they are gone.
        if (m_known && chosen.isEmpty() && m_chosen.size() > 1000 && m_window.statusText().contains(QLatin1String("no longer selected"))) {
            m_chosen.clear();
            ++m_lost;
        }
        if (m_known) {
            for (const QByteArray &path : std::as_const(chosen))
                if (!m_chosen.contains(path)) fail(QStringLiteral("selected, but nobody selected it: %1; %2 are, %3 were").arg(QString::fromUtf8(path)).arg(chosen.size()).arg(m_chosen.size()));
            for (const QByteArray &path : std::as_const(m_chosen))
                if (here.contains(path) && !chosen.contains(path) && !isRemade(path) && m_mayLose) ++m_dropped;
                else if (here.contains(path) && !chosen.contains(path) && !isRemade(path)) {
                    // A service that was started again does not know what was selected; the window looks for it near where it was.
                    if (!Service::given()) fail(QStringLiteral("no longer selected: %1; %2 are, %3 were, the status is \"%4\", sorted by %5").arg(QString::fromUtf8(path)).arg(chosen.size()).arg(m_chosen.size()).arg(m_window.statusText()).arg(m_window.sortKey()));
                    ++m_lost;
                }
            if (Service::given()) m_kept += chosen.size(), m_chosen = chosen;
            if (std::exchange(m_mayLose, false)) m_chosen = chosen;
            // One that was renamed and came back is another file to the service, and stays unselected.
            m_chosen.removeIf([&](const QByteArray &path) { return here.contains(path) && !chosen.contains(path); });
            // The focus is found again when it is among what is selected, which it is after a click.
            if (chosen.contains(m_focus) && !isRemade(m_focus)) {
                // (It is looked for among rows that may still be on their way.)
                wait(5000, [&] { const int row = view()->currentIndex().row(); return row >= 0 && row < found.size() && found[row].path == m_focus; });
                const int at = view()->currentIndex().row();
                if (at < 0 || at >= found.size() || found[at].path != m_focus) fail(QStringLiteral("the focus is on row %1, not on ").arg(at) + QString::fromUtf8(m_focus));
            }
        }
        // What is asked for apart comes a moment later: the size in the status bar, and the column read from the files.
        if (ranges.isEmpty())
            for (const ev::Row &row : std::as_const(found))
                if (!row.isDir()) size += row.size;
        const auto apart = std::count_if(rows.cbegin(), rows.cend(), [&](int r) { return !rows.contains(r - 1); });
        const QString bytes = found.isEmpty() || apart > 200 ? QString() : ResultModel::formatBytes(size);
        if (!wait(10000, [&] { return m_window.sizeTip() == bytes; })) fail(QStringLiteral("the size is \"%1\", not \"%2\", with %3 of %4 rows selected in %5 ranges; the status is \"%6\"").arg(m_window.sizeTip(), bytes, QStringLiteral("%3"), QStringLiteral("%4"), QStringLiteral("%5"), m_window.statusText()).arg(rows.size()).arg(found.size()).arg(ranges.size()));
        for (int y = 0; y < view()->viewport()->height(); y += 20) {
            const int r = view()->rowAt(y);
            if (r < 0) break;
            struct stat info;
            if (::lstat(found[r].path.constData(), &info) != 0) continue;
            QString cell;
            if (!wait(10000, [&] { cell = model()->index(r, ResultModel::FileId).data().toString(); return cell == QString::number(info.st_ino); }))
                fail(QStringLiteral("the file number of row %1 is \"%2\", not %3: %4").arg(QString::number(r), cell, QString::number(info.st_ino), QString::fromUtf8(found[r].path)));
        }
        // A page that was not here is one of this list.
        for (int i = 0; i < 3 && !found.isEmpty(); ++i) {
            const int r = pick(found.size());
            const ev::Row *row = model()->waitForRow(r);
            if (row && text(*row) != text(found[r])) {
                // The page is of now, and `found` of some seconds ago.
                QVector<ev::Row> now;
                if (fresh(m_window.searchQuery(), m_window.flagsInUse() & ~ev::KeepSelection, m_window.sortKey(), &now) != version) {
                    ++m_overtaken;
                    say(QStringLiteral("the service went on meanwhile: a page is not compared"));
                    break;
                }
            }
            if (!row || text(*row) != text(found[r])) fail(QStringLiteral("row %1 comes as\n  %2, a new search has\n  %3").arg(r).arg(row ? text(*row) : QString(), text(found[r])));
        }
        ++m_compared;
        m_remade.clear();
    }
    // All rows of a search made anew on a connection of its own, and the version of the index it was made on.
    quint64 fresh(const QString &query, quint8 flags, quint8 sort, QVector<ev::Row> *rows) {
        rows->clear();
        ev::Results page;
        QString error;
        do {
            page.rows.clear();
            // It may be busy. (One that is started again has another socket, which the container does not see.)
            for (int i = 0; !m_probe.search(query, rows->isEmpty() ? flags | ev::Fresh : flags, sort, QDateTime::currentDateTime().offsetFromUtc(), rows->size(), 4096, &page, &error); ++i) {
                if (i == 20) fail(QStringLiteral("a new search: ") + error);
                rows->clear();
                QThread::msleep(500);
            }
            *rows += page.rows;
        } while (!page.rows.isEmpty() && quint64(rows->size()) < page.total);
        return page.version;
    }
    // Whether the service takes what is in the search box: "!" and "size:>" are not searches yet, and the window keeps the list
    // it has while that is typed.
    bool isSearch() {
        ev::Results page;
        QString error;
        return m_probe.search(m_window.searchQuery(), ev::Fresh, m_window.sortKey(), 0, 0, 1, &page, &error) || error.startsWith(QLatin1String("cannot reach"));
    }
    static QString text(const ev::Row &r) {
        return QStringLiteral("%1 size %2 modified %3 created %4 accessed %5 changed %6 recent %7 attributes %8 flags %9").arg(QString::fromUtf8(r.path)).arg(r.size).arg(r.mtime).arg(r.created).arg(r.accessed).arg(r.changed).arg(r.recent).arg(r.attrs).arg(r.flags);
    }
    [[noreturn]] void fail(const QString &what) {
        std::printf("FAIL: %s\n  after %d changes, %d updates and %d refused, %d comparisons, from seed %u\n", qPrintable(what), m_changes, m_updates, m_refused, m_compared, m_seed);
        std::_Exit(1);
    }

    Service m_service;
    int m_restarts = 0, m_lost = 0;
    QPointer<MainWindow> m_second;
    int m_beside = 0;  // steps in it
    QSet<QString> m_copied;  // what copies made, as `disk` has it
    qsizetype m_kept = 0;
    MainWindow m_window;
    ev::Client m_probe;
    const QString m_socket, m_folder;
    QRandomGenerator m_rng;
    QElapsedTimer m_reread;
    int m_rescans = 0, m_refusedRescans = 0;
    const bool m_slow, m_selecting = qEnvironmentVariable("SELECT") == QLatin1String("yes");
    const quint32 m_seed;
    const int m_seconds;
    QElapsedTimer m_clock;
    QByteArray m_focus;         // the file the keyboard is at, when it was last noted
    QSet<QByteArray> m_chosen;  // the files selected
    bool m_known = true;        // whether m_chosen is all of them
    QByteArray m_anchor;        // the file Shift selects from
    QSet<QByteArray> m_remade;  // renamed or deleted since the last comparison
    QSet<quint64> m_linked;     // the numbers of the files that got a second name
    bool m_paused = false;
    QList<Place> m_places;      // the selections of the other tabs, or of the other pane
    bool m_mayLose = false;     // since another tab or pane was opened, until something is selected in it
    int m_undone = 0, m_typed = 0, m_pasted = 0, m_older = 0, m_actions = 0, m_elsewhere = 0, m_dropped = 0;
    qint64 m_acted = 0;
    int m_changes = 0, m_updates = 0, m_refused = 0, m_compared = 0, m_missed = 0;
    int m_overtaken = 0;  // how often the service went on between the window's list and a new search
    qint64 m_rows = 0;
};

// What a day does, again and again (DAY=yes), with files that have other names each time: they are made, listed, scrolled
// through as rows and as thumbnails, selected, copied, previewed and deleted, in tabs, menus and dialogs. What the window has
// in use after each round must level off.
class Day : public QObject {
public:
    Day(const QString &socket, const QString &folder, int seconds) : m_window(socket), m_folder(folder), m_seconds(seconds) {
        m_window.setCancelAsker([](bool) { return true; });
        m_window.resize(1000, 700);
        m_window.show();
        m_clock.start();
    }
    std::atomic<qint64> steps{0};
    void next() { QTimer::singleShot(0, this, [this] { round(); }); }

private:
    ResultModel *model() { return m_window.model(); }
    bool wait(int ms, const std::function<bool()> &done = [] { return false; }) {
        QElapsedTimer waited;
        waited.start();
        while (!done()) {
            if (waited.hasExpired(ms)) return false;
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
            QThread::msleep(2);
            ++steps;
        }
        return true;
    }
    bool search(const QString &query, int rows = -1) {
        m_window.setQuery(query);
        m_window.runSearch();
        return wait(20000, [&] { return !model()->isSearching() && (rows < 0 || model()->rowCount() == rows); });
    }
    void fail(const QString &what) {
        std::printf("FAIL: %s, in round %d\n", qPrintable(what), m_round);
        std::_Exit(1);
    }
    void scrollThrough() {
        QAbstractItemView *view = m_window.viewMode() ? static_cast<QAbstractItemView *>(m_window.grid()) : m_window.view();
        for (int i = 0; i <= 6; ++i) {
            view->verticalScrollBar()->setValue(view->verticalScrollBar()->maximum() * i / 6);
            wait(60);
        }
    }
    void round() {
        ++m_round;
        const QString here = QStringLiteral("%1/round %2").arg(m_folder).arg(m_round);
        QDir().mkpath(here);
        QImage picture(320, 240, QImage::Format_RGB32);
        for (int i = 0; i < 300; ++i) {
            const QString name = QStringLiteral("%1/file %2 %3").arg(here).arg(m_round).arg(i);
            if (i % 10 == 0) {
                picture.fill(QColor::fromHsv((m_round * 7 + i) % 360, 200, 200));
                picture.save(name + QStringLiteral(".png"));
                continue;
            }
            // Every tenth is a picture that cannot be read.
            QFile file(name + (i % 10 == 1 ? QStringLiteral(".jpg") : QStringLiteral(".txt")));
            if (file.open(QIODevice::WriteOnly)) file.write(QByteArray("words of ") + QByteArray::number(m_round) + ' ' + QByteArray::number(i));
        }
        const QString all = QStringLiteral("file: path:\"%1/\"").arg(here);
        if (!search(all, 300)) {
            // The service sees them a moment later, and the list follows.
            if (!wait(20000, [this] { return model()->rowCount() == 300; })) fail(QStringLiteral("%1 of 300 files are listed").arg(model()->rowCount()));
        }
        for (int column : {ResultModel::Size, ResultModel::Modified, ResultModel::Name}) {
            m_window.sortBy(column);
            wait(5000, [this] { return !model()->isSearching(); });
        }
        scrollThrough();
        m_window.view()->selectAll();
        wait(100);
        m_window.copyPaths(false);
        for (int row : {0, 10, 20}) {
            m_window.selectOnly(row);
            m_window.preview()->preview(model()->loadedRow(row));
            wait(80);
        }
        m_window.setViewMode(2);
        scrollThrough();
        m_window.setViewMode(0);
        m_window.newTab();
        search(QStringLiteral("something else %1").arg(m_round));
        search(QStringLiteral("regex:^file.%1.*[0-9]$").arg(m_round));
        search(QString());
        scrollThrough();
        m_window.closeTab(m_window.tabBar()->count() - 1);
        search(all);
        QTimer::singleShot(50, this, [] { if (QWidget *menu = QApplication::activePopupWidget()) menu->close(); });
        m_window.selectOnly(0);
        m_window.showContextMenuAtCurrent();
        wait(80);
        if (m_round % 10 == 0) {
            QTimer::singleShot(700, this, [] { if (QWidget *dialog = QApplication::activeModalWidget()) dialog->close(); });
            m_window.showOptionsPage(m_round / 10 % 8);
        }
        QDir(here).removeRecursively();
        if (!wait(20000, [this] { return model()->rowCount() == 0; })) fail(QStringLiteral("%1 files are still listed").arg(model()->rowCount()));
        wait(200);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        measure();
        next();
    }
    void measure() {
        QPixmapCache::clear();  // up to 10 MB of its own
        const auto heap = ::mallinfo2();
        m_used << double(heap.uordblks + heap.hblkhd) / 1048576.0;
        QFile status(QStringLiteral("/proc/self/statm"));
        const double resident = status.open(QIODevice::ReadOnly) ? status.readAll().split(' ').value(1).toDouble() * double(::sysconf(_SC_PAGESIZE)) / 1048576.0 : 0;
        const qsizetype handles = QDir(QStringLiteral("/proc/self/fd")).entryList(QDir::AllEntries | QDir::System | QDir::NoDotAndDotDot).size();
        const auto objects = m_window.findChildren<QObject *>().size();
        if (m_round % 10 == 1) std::printf("round %d after %lld s: %.1f MB in use, %.0f MB resident, %lld files open, %lld objects, %lld windows\n", m_round, static_cast<long long>(m_clock.elapsed() / 1000), m_used.last(), resident, static_cast<long long>(handles), static_cast<long long>(objects), static_cast<long long>(QApplication::topLevelWidgets().size()));
        // What there is more of than ten rounds ago, by its class.
        if (m_round % 10 == 1) {
            QMap<QString, int> kinds;
            for (const QWidget *w : QApplication::allWidgets()) ++kinds[QString::fromLatin1(w->metaObject()->className()) + (w->isWindow() ? QStringLiteral(" (window, in %1)").arg(w->parentWidget() ? QString::fromLatin1(w->parentWidget()->metaObject()->className()) : QStringLiteral("nothing")) : QString())];
            for (auto it = kinds.cbegin(); it != kinds.cend(); ++it)
                if (m_round > 20 && it.value() > m_kinds.value(it.key())) std::printf("   %d more %s\n", it.value() - m_kinds.value(it.key()), qPrintable(it.key()));
            m_kinds = kinds;
        }
        if (!m_clock.hasExpired(m_seconds * 1000LL)) return;
        const qsizetype quarter = m_used.size() / 4;
        if (quarter < 3) fail(QStringLiteral("too few rounds to tell"));
        const auto middle = [this](qsizetype from, qsizetype count) {
            QList<double> part = m_used.mid(from, count);
            std::sort(part.begin(), part.end());
            return part[part.size() / 2];
        };
        const double before = middle(quarter, quarter), after = middle(m_used.size() - quarter, quarter), each = (after - before) * 1024 / double(m_used.size() / 2);
        std::printf("%s: %d rounds; %.2f MB in use in the second quarter, %.2f in the last: %.1f KB more each round, %.0f MB resident\n", each < 4 ? "ok" : "FAIL", m_round, before, after, each, resident);
        std::_Exit(each < 4 ? 0 : 1);
    }

    MainWindow m_window;
    const QString m_folder;
    const int m_seconds;
    QElapsedTimer m_clock;
    int m_round = 0;
    QList<double> m_used;
    QMap<QString, int> m_kinds;
};
#endif

}  // namespace

int randomTest(const QString &socket, const QString &how) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (qEnvironmentVariable("EVERYWHERE_RANDOM_CONTAINER") != QLatin1String("1")) {
        std::puts("FAIL: this clicks on everything there is; it runs only through tools/window-random.sh");
        return 2;
    }
    const int seconds = how.section(QLatin1Char(','), 0, 0).toInt();
    const quint32 seed = how.section(QLatin1Char(','), 1, 1).toUInt();
    qApp->setProperty("isolatedGuiTest", true);
    QApplication::setQuitOnLastWindowClosed(false);
    QTemporaryDir settings;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    Thumbnails::setCacheFolder(settings.path() + QStringLiteral("/thumbnails"));
#ifdef DESCRIBE_CRASHES
    struct sigaction mine = {};
    mine.sa_sigaction = describe;
    mine.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigaction(SIGSEGV, &mine, &s_before);
#endif
    const QString folder = how.section(QLatin1Char(','), 2);
    std::unique_ptr<Player> player;
    const std::atomic<qint64> *steps = nullptr;
    if (folder.isEmpty()) {
        // Every other seed has a slow service and the window made anew whenever a search starts and ends.
        if (seed % 2) AppSettings().setValue(QStringLiteral("onTopMode"), 2);
        player = std::make_unique<Player>(socket, seed);
        steps = &player->steps;
        player->next();
    }
#ifdef Q_OS_UNIX
    std::unique_ptr<Follower> follower;
    std::unique_ptr<Day> day;
    if (!folder.isEmpty()) {
        if (!QDir(folder).exists() || !QDir(folder).isEmpty(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot)) {
            std::puts("FAIL: the files that change are made in an empty folder");
            return 2;
        }
        if (qEnvironmentVariable("DAY") == QLatin1String("yes")) {
            day = std::make_unique<Day>(socket, folder, seconds);
            steps = &day->steps;
            day->next();
        } else {
            follower = std::make_unique<Follower>(socket, folder, seed, seconds);
            steps = &follower->steps;
            follower->next();
        }
    }
#endif
    if (!steps) return 2;
    QElapsedTimer clock;
    clock.start();
    std::atomic<bool> done{false};
#ifdef Q_OS_UNIX
    const pthread_t window = pthread_self();
#endif
    const int patience = qEnvironmentVariableIntValue("EVERYWHERE_RANDOM_PATIENCE") ?: 60;
    std::thread watch([&] {
        qint64 seen = -1;
        for (int still = 0; !done;) {
            std::this_thread::sleep_for(std::chrono::seconds(1));
            const qint64 now = *steps;
            still = now == seen ? still + 1 : 0;
            seen = now;
            if (still == patience) {
                std::atomic<bool> answers{false};
                QMetaObject::invokeMethod(qApp, [&] { answers = true; }, Qt::QueuedConnection);
                std::this_thread::sleep_for(std::chrono::seconds(2));
                std::printf("FAIL: the window has not answered for %d s (its event loop %s)\n", patience, answers ? "runs" : "is stuck");
#ifdef DESCRIBE_CRASHES
                // Where the window is, a few times: a loop that goes round shows as different places.
                struct sigaction show = {};
                show.sa_handler = [](int) { __sanitizer_print_stack_trace(); };
                sigaction(SIGUSR1, &show, nullptr);
                for (int i = 0; i < 6; ++i) {
                    pthread_kill(window, SIGUSR1);
                    std::this_thread::sleep_for(std::chrono::milliseconds(300 + 37 * i));
                }
#endif
#ifdef Q_OS_UNIX
                // The report is then about the thread that is stuck.
                pthread_kill(window, SIGSEGV);
                std::this_thread::sleep_for(std::chrono::seconds(30));
#endif
                std::abort();
            }
        }
    });
    if (player) QTimer::singleShot(seconds * 1000, qApp, [&] { done = true; std::printf("ok: %lld steps in %d s from seed %u\n", static_cast<long long>(player->steps.load()), seconds, seed); std::_Exit(0); });
    // File > Exit ends the loop, and the next one begins.
    while (!clock.hasExpired(seconds * 1000LL + (player ? 60000 : 170000))) QApplication::exec();
    watch.join();
    return 1;
}
