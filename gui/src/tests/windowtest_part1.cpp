#include "files.h"
#include "i18n.h"
#include <QApplication>
#include <QSystemTrayIcon>
#include <QContextMenuEvent>
#include <QMessageBox>
#include <QStatusTipEvent>
#include <QDialogButtonBox>
#include <QLayout>
#include <QSpinBox>
#include <QStyleOptionViewItem>
#include <QToolTip>
#include <QBuffer>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QDateTimeEdit>
#include <QStackedWidget>
#include <QLabel>
#include <QCommandLineParser>
#include <QElapsedTimer>
#include <QDir>
#include <QEventLoop>
#include <QIcon>
#include <QGuiApplication>
#include <QStyleHints>
#include <QPalette>
#include <QKeyEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QComboBox>
#include <QCompleter>
#include <QCheckBox>
#include <QScrollBar>
#include <QListView>
#include <QPushButton>
#include <QRadioButton>
#include <QGroupBox>
#include <QProgressBar>
#include <QMenuBar>
#include <QStatusBar>
#include <QMouseEvent>
#include <QTabBar>
#include <QRegularExpression>
#include <QThread>
#include <QInputDialog>
#include <QTimer>
#include <cstdio>
#include <sys/stat.h>

#include "gridview.h"
#include "mainwindow.h"
#include "slowreads.h"
#include "windowsstandalone.h"
#ifdef Q_OS_WIN
#include "everythingipc.h"
#endif
#include "splitview.h"
#include "titlebar.h"
#include <QSplitter>
#include <QStorageInfo>
#include <QToolButton>

#include <QFile>
#include <QFileDialog>
#include <QJsonDocument>
#include <QTableWidget>
#include <QJsonObject>
#include <functional>
#include <QFileInfo>
#include <QFormLayout>
#include <QHeaderView>
#include <QLineEdit>
#include <QListWidget>
#include <QItemSelectionModel>
#include <QMenu>
#include <QDockWidget>
#include <QListWidget>
#include <QTreeWidget>
#include <QSettings>
#include <QScrollBar>
#include <QTableView>
#include <QClipboard>
#include <QStandardItemModel>
#include <QPainter>
#include <QImage>
#include <QTemporaryDir>

#include <sys/stat.h>

#include "behavior.h"
#include "settingsfile.h"
#include "tooltips.h"
#include "choices.h"
#include "commandline.h"
#include "hotkey.h"
#include "indexpages.h"
#include <tuple>
#include <vector>
#include <QElapsedTimer>
#include "bookmarkeditor.h"
#include "bookmarksdialog.h"
#include "advancedsearch.h"
#include "searchlists.h"
#include "toolsdialogs.h"
#include "editdialogs.h"
#include "filtersdialog.h"
#include "historydialog.h"
#include "filtereditor.h"
#include "importdialog.h"
#include "importer.h"
#include "look.h"
#include "omissionsdialog.h"
#include "optionsdialog.h"
#include "previewpane.h"
#include "thumbnails.h"

// Qt's own test code uses this to send a key through the shortcuts, as the keyboard would.
extern Q_GUI_EXPORT bool qt_sendShortcutOverrideEvent(QObject *o, ulong timestamp, int k, Qt::KeyboardModifiers mods, const QString &text, bool autorep, ushort count);
#include "appicon.h"
#include "tests.h"
#include "windowtest_p.h"

void section01(WindowTestContext &ctx) {
    [[maybe_unused]] const QString &socket = ctx.socket;
    [[maybe_unused]] QTemporaryDir &settingsDir = ctx.settingsDir;
    [[maybe_unused]] int &failures = ctx.failures;
    [[maybe_unused]] const auto &check = ctx.check;
    [[maybe_unused]] MainWindow &window = ctx.window;
    [[maybe_unused]] QString &error = ctx.error;
    [[maybe_unused]] const auto &settle = ctx.settle;
    [[maybe_unused]] QTableView *view = ctx.view;
    [[maybe_unused]] ResultModel *model = ctx.model;
    [[maybe_unused]] const int total = ctx.total;
    {
        auto waitFor = [&](const std::function<bool()> &done, int ms = 20000) {
            QEventLoop loop;
            QTimer poll;
            poll.setInterval(50);
            QObject::connect(&poll, &QTimer::timeout, &loop, [&] { if (done()) loop.quit(); });
            QTimer::singleShot(ms, &loop, &QEventLoop::quit);
            poll.start();
            if (!done()) loop.exec();
            return done();
        };
        window.show();
        check(window.paneCount() == 1 && window.hostPaneIndex() == 0, "the window starts with one pane");
        const QString first = window.searchText();
        window.splitView(Qt::Horizontal);
        check(window.paneCount() == 2 && window.hostPaneIndex() == 1 && window.paneMirror(0) && !window.paneMirror(1), "Split Right makes a second pane, which the work moves into");
        check(window.paneMirror(0)->tabs()->count() == 1 && window.paneMirror(0)->query()->text() == first, "the first pane shows its tab and its search");
        // All of the search's rows (over a thousand on a Linux system; a Windows machine may have fewer .rs files).
        check(waitFor([&] { return window.paneMirror(0)->model()->rowCount() >= qMin(total, 1001); }), "and its results, from a list of its own");
        check(window.paneMirror(0)->model()->rowCount() == model->rowCount() || window.model()->rowCount() > 0, "alongside the working pane's");
        window.splitView(Qt::Horizontal);
        check(window.paneCount() == 2, "the split view stops at its limit of two panes");
        // Work in the second pane, then go back to the first by clicking it.
        window.setQuery(QStringLiteral("ext:h"));
        QMetaObject::invokeMethod(window.paneMirror(0), "activateRequested", Qt::DirectConnection, Q_ARG(int, -1));
        check(window.hostPaneIndex() == 0 && window.searchText() == first, "clicking the other pane moves the work there, with its search");
        check(window.paneMirror(1) && window.paneMirror(1)->query()->text() == QStringLiteral("ext:h"), "and the pane left shows what was typed in it");
        // ext:h has over a thousand matches on a Linux system; the Windows test folder has fewer (#53).
        check(waitFor([&] { return window.paneMirror(1)->model()->rowCount() > 0; }), "with its results");
        // A tab dragged into the other pane.
        window.newTab();
        check(window.tabCount() == 2 && window.paneTabCount(0) == 2, "a pane can have tabs of its own");
        window.dropTab(1, window.paneIdAt(0), 1, static_cast<int>(DropZone::Center));
        check(window.paneCount() == 2 && window.paneTabCount(0) == 1 && window.paneTabCount(1) == 2 && window.hostPaneIndex() == 1, "a tab dropped on the other pane moves there, and that pane takes the work");
        // The last tab of a pane dropped on the other pane closes the emptied pane.
        window.dropTab(1, window.paneIdAt(0), 0, static_cast<int>(DropZone::Center));
        check(window.paneCount() == 1 && window.tabCount() == 3, "a pane left without tabs goes");
        // An edge splits.
        window.dropTab(0, window.paneIdAt(0), 1, static_cast<int>(DropZone::Right));
        check(window.paneCount() == 2 && window.paneTabCount(0) == 2 && window.paneTabCount(1) == 1 && window.hostPaneIndex() == 1, "a tab dropped on a pane's edge makes a pane of its own");
        // The layout is two columns by default: a pane is not stacked until it has a second row.
        window.splitView(Qt::Vertical);
        check(window.paneCount() == 2, "a layout with one row does not stack panes");
        {
            // Moving the only tab of one pane to an edge of the other: the pane it leaves makes room.
            const int a = window.paneIdAt(0), b2 = window.paneIdAt(1);
            const int z = static_cast<int>(DropZone::Right), bottom = static_cast<int>(DropZone::Bottom);
            check(!window.dropZoneAllowed(0, z, a, 2) && window.dropZoneAllowed(0, static_cast<int>(DropZone::Left), b2, 1) && !window.dropZoneAllowed(0, bottom, b2, 1) && window.dropZoneAllowed(1, static_cast<int>(DropZone::Left), b2, 1) == false,
                  "an edge takes a tab when the layout has room, or when the pane the tab leaves makes room");
        }
        Options rows = Options::load();
        rows.splitRows = 2;
        window.applyOptions(rows);
        check(window.dropZoneAllowed(0, static_cast<int>(DropZone::Bottom), window.paneIdAt(1), 1), "and a bottom edge once the layout has a second row");
        window.splitView(Qt::Vertical);
        check(window.paneCount() == 3 && window.columnPaneCounts() == QList<int>({1, 2}), "with a second row a pane can be stacked");
        window.closePane();
        check(window.paneCount() == 2 && window.paneTabCount(0) + window.paneTabCount(1) == 4, "Close Pane gives its tabs to the one beside it");
        window.unsplit();
        window.applyOptions(Options::load());
        check(window.paneCount() == 1 && window.tabCount() == 4, "Merge All Panes puts every tab in the first pane");
        while (window.tabCount() > 1) window.closeTab(window.tabCount() - 1);
        // Closing the only tab of a pane closes the pane, and the tab does not move to the other one.
        window.splitView(Qt::Horizontal);
        const int tabsBefore = window.paneTabCount(0) + window.paneTabCount(1);
        window.closeTab(0);
        check(window.paneCount() == 1 && window.tabCount() == tabsBefore - 1, "closing the only tab of a pane closes the pane");
        // The panes come back with the tabs of the last run.
        const QString before = window.searchText();
        window.splitView(Qt::Horizontal);
        window.setQuery(QStringLiteral("ext:md"));
        Options twoRows = Options::load();
        twoRows.splitRows = 2;
        window.applyOptions(twoRows);
        window.splitView(Qt::Vertical);
        window.saveSession();
        {
            MainWindow reopened(socket);
            check(reopened.paneCount() == 3 && reopened.columnPaneCounts() == QList<int>({1, 2}) && reopened.paneMirror(0) && reopened.paneMirror(0)->query()->text() == before && reopened.hostPaneIndex() == 2 &&
                      reopened.searchText() == QStringLiteral("ext:md"),
                  "the panes, their layout and their searches are back in the next run");
        }
        window.applyOptions(Options::load());
        window.unsplit();
        window.saveSession();
        {
            MainWindow reopened(socket);
            check(reopened.paneCount() == 1, "and a window that was merged opens as one pane");
        }
        // The size of the panes is kept too.
        window.splitView(Qt::Horizontal);
        window.paneSplitter()->setSizes({700, 300});
        window.saveSession();
        {
            MainWindow reopened(socket);
            reopened.resize(1000, 600);
            reopened.show();
            QCoreApplication::processEvents();
            const QList<int> sizes = reopened.paneSplitter()->sizes();
            check(reopened.paneCount() == 2 && sizes.size() == 2 && sizes[0] > sizes[1] * 2 && sizes[0] < sizes[1] * 3, "and so is how wide each of them is");
        }
        window.unsplit();
        while (window.tabCount() > 1) window.closeTab(window.tabCount() - 1);
        // The split view's commands have their keys.
        {
            QMap<QString, QStringList> keys;
            for (const CommandInfo &c : window.commands()) keys.insert(c.id, c.defaults);
            check(keys.value(QStringLiteral("Split View/Split Right")) == QStringList{QStringLiteral("Ctrl+\\")} && keys.value(QStringLiteral("Split View/Next Pane")).size() == 1 &&
                      keys.contains(QStringLiteral("Split View/Close Pane")) && keys.contains(QStringLiteral("Split View/Move Tab to Next Pane")),
                  "the split view's commands are in the keyboard list with keys");
            QMenu *menu = nullptr;
            for (QAction *top : window.menuBar()->actions())
                if (top->menu()) for (QAction *a : top->menu()->actions()) if (a->menu() && a->text() == QLatin1String("Split View")) menu = a->menu();
            QAction *right = menu && !menu->actions().isEmpty() ? menu->actions().first() : nullptr, *merge = right ? menu->actions().last() : nullptr;
            bool offered = false, both = false;
            if (right) {
                emit menu->aboutToShow();
                offered = right->isEnabled() && !merge->isEnabled();
                emit menu->aboutToHide();
                right->trigger();
                both = window.paneCount() == 2 && merge->isEnabled();
                merge->trigger();
                while (window.tabCount() > 1) window.closeTab(window.tabCount() - 1);
            }
            check(offered && both && window.paneCount() == 1, "View > Split View splits the window and merges it again");
        }
        window.splitView(Qt::Horizontal);
        window.focusPane(1);
        check(window.hostPaneIndex() == 0, "Next Pane moves the work to the other pane");
        window.moveTabToPane(1);
        check(window.paneCount() == 1 && window.tabCount() == 2, "Move Tab to Next Pane takes the tab along (and the pane it leaves goes)");
        window.closeTab(1);
        // Empty searches in two tabs are both called New Tab when they come back.
        window.setQuery(QString());
        window.newTab();
        window.setQuery(QString());
        window.saveSession();
        {
            MainWindow reopened(socket);
            check(reopened.tabCount() == 2 && reopened.tabText(0) == QStringLiteral("New Tab") && reopened.tabText(1) == QStringLiteral("New Tab"), "tabs with empty searches come back with their names");
        }
        window.closeTab(1);
        window.setQuery(first);
        while (window.tabCount() > 1) window.closeTab(window.tabCount() - 1);
        // One pane only when the option says so.
        Options one = Options::load();
        one.splitColumns = 1;
        one.splitRows = 1;
        window.applyOptions(one);
        window.splitView(Qt::Horizontal);
        check(window.paneCount() == 1, "one column and one row turn the split view off");
        window.applyOptions(Options::load());
        window.setQuery(first);
        // Files dragged out of a list and dropped on its rows, in the working list and in the list of another pane.
        {
            window.resize(1200, 700);
            ResultModel *m = window.model();
            check(waitFor([&] { return m->rowCount() > 10; }), "the list has rows to drag");
            const QModelIndex i0 = m->index(0, 0);
            check((m->flags(i0) & Qt::ItemIsDragEnabled) && (m->flags(i0) & Qt::ItemIsDropEnabled) && window.view()->dragEnabled() && window.view()->acceptDrops(), "rows can be dragged and dropped on");
            QMimeData *mime = m->mimeData({m->index(0, 0), m->index(0, 1), m->index(1, 0)});
            check(mime && mime->urls().size() == 2 && mime->urls()[0].toLocalFile() == QFile::decodeName(m->row(0)->path) && mime->urls()[1].toLocalFile() == QFile::decodeName(m->row(1)->path),
                  "a drag carries the files of the rows once each");
            delete mime;
            QTemporaryDir files;
            const QString source = files.filePath(QStringLiteral("dragged.txt"));
            QFile out(source);
            check(out.open(QIODevice::WriteOnly) && out.write("x") == 1, "a file to drag");
            out.close();
            QDir(files.path()).mkdir(QStringLiteral("a"));
            QDir(files.path()).mkdir(QStringLiteral("b"));
            QStringList droppedSources;
            QString droppedFolder;
            bool droppedMove = true, dropped = false;
            window.setFileDropsEnabled(false);  // the row is somebody else's real file: only the signal is looked at
            const auto c = QObject::connect(m, &ResultModel::filesDropped, m, [&](const QStringList &s, const QString &f, bool move) { droppedSources = s; droppedFolder = f; droppedMove = move; dropped = true; });
            QMimeData drop;
            drop.setUrls({QUrl::fromLocalFile(source)});
            const QModelIndex pathCell = m->index(0, ResultModel::Path);
            check(m->canDropMimeData(&drop, Qt::CopyAction, -1, -1, pathCell) && m->canDropMimeData(&drop, Qt::CopyAction, -1, -1, i0) == m->row(0)->isDir() && !m->canDropMimeData(&drop, Qt::CopyAction, -1, -1, QModelIndex()), "in the list the Path cell takes files, and a folder everywhere");
            const auto slashes = [](const QString &path) { return QDir::cleanPath(QDir::fromNativeSeparators(path)); };  // either slash on Windows
            check(window.view()->viewport()->acceptDrops() && window.grid()->viewport()->acceptDrops(), "files can be dropped on the list and on the thumbnails");
            {
                // (Qt passes on a movement only after the files came in.)
                const auto comesIn = [&](Qt::KeyboardModifiers keys) {
                    QDragEnterEvent enter(window.view()->visualRect(pathCell).center(), Qt::CopyAction | Qt::MoveAction, &drop, Qt::LeftButton, keys);
                    QApplication::sendEvent(window.view()->viewport(), &enter);
                };
                bool listTakes = false;
                const auto says = [&](Qt::KeyboardModifiers keys) {
                    comesIn(keys);
                    QDragMoveEvent move(window.view()->visualRect(pathCell).center(), Qt::CopyAction | Qt::MoveAction, &drop, Qt::LeftButton, keys);
                    move.ignore();
                    QApplication::sendEvent(window.view()->viewport(), &move);
                    listTakes = move.isAccepted();
                    if (keys == Qt::NoModifier) {
                        // What it would do where no key is needed, as among the thumbnails.
                        move.accept();
                        m->sayDropAction(&move, pathCell, window.view());
                    }
                    return move.isAccepted() ? move.dropAction() : Qt::IgnoreAction;
                };
                window.view()->scrollToTop();
                {
                    comesIn({});
                    const QRect name = window.view()->visualRect(i0);
                    QDragMoveEvent over(name.center(), Qt::CopyAction | Qt::MoveAction, &drop, Qt::LeftButton, Qt::ControlModifier);
                    QApplication::sendEvent(window.view()->viewport(), &over);
                    const auto at = [&](QPoint point) { return window.view()->viewport()->grab().toImage().pixelColor(point * window.view()->viewport()->devicePixelRatio()); };
                    const QPoint spot(name.right() - 3, name.top() + 3);
                    const QColor plain = at(spot);
                    const bool folderRow = m->row(0)->isDir(), refused = over.isAccepted() == folderRow;
                    says(Qt::NoModifier);
                    check(listTakes == folderRow && (at(spot) != plain) == folderRow, "without Ctrl or Shift only a folder takes files in the list");
                    const bool marked = says(Qt::ControlModifier) == Qt::CopyAction && at(spot) != plain;
                    QApplication::sendEvent(window.view()->viewport(), &over);
                    check(refused && marked && (at(spot) != plain) == folderRow, "over the Path cell the whole row is marked; the Name cell takes nothing and leaves no mark (but for a folder)");
                    m->dropIn(ResultModel::DropIn::Thumbnails);
                    int folder = -1, file = -1;
                    for (int n = 0; n < qMin(200, m->rowCount()); ++n)
                        if (const ev::Row *r = m->waitForRow(n)) (r->isDir() ? folder : file) = n;
                    const auto takes = [&](int n) { return n < 0 || m->canDropMimeData(&drop, Qt::CopyAction, -1, -1, m->index(n, 0)); };
                    check((folder >= 0 || file >= 0) && takes(folder) && (file < 0 || !takes(file)), "among the thumbnails a folder takes files, and a file does not");
                    if (folder >= 0) {
                        const QModelIndex name = m->index(folder, 0), itsPath = m->index(folder, ResultModel::Path);
                        const QString own = ev::decodePath(m->waitForRow(folder)->path), parent = ev::decodePath(m->waitForRow(folder)->parent());
                        m->dropIn(ResultModel::DropIn::List);
                        const bool into = m->dropFolder(name) == own && m->dropFolder(itsPath) == own && m->dropFolder(m->index(folder, ResultModel::Size)) == own;
                        m->dropIn(ResultModel::DropIn::ListByKey);
                        check(into && m->dropFolder(name) == own && m->dropFolder(itsPath) == parent, "a folder's row takes files into it, and with a key its Path cell into the one it is in");
                        QMimeData itself;
                        itself.setUrls({Files::url(own)});
                        check(!m->canDropMimeData(&itself, Qt::MoveAction, -1, -1, name), "but not itself");
                    }
                    m->dropIn(ResultModel::DropIn::ListByKey);
                }
                ResultModel::setDropDefault(0);
                const bool moves = says(Qt::NoModifier) == Qt::MoveAction && says(Qt::ControlModifier) == Qt::CopyAction;
                ResultModel::setDropDefault(1);
                check(moves && says(Qt::NoModifier) == Qt::CopyAction && says(Qt::ShiftModifier) == Qt::MoveAction, "the mouse says whether a drop on a row will move or copy");
                ResultModel::setDropDefault(2);
                const QString here = files.path();
#ifndef Q_OS_WIN
                // A drive of its own where the file is, then another place of the same drive.
                const QByteArray root = "1 0 8:1 / / rw - btrfs /dev/one rw\n2 1 8:2 / " + QFile::encodeName(here) + " rw - btrfs /dev/";
                m->waitForRow(0);
                SlowReads::pretend(root + "two rw\n", {});
                const bool copies = says(Qt::NoModifier) == Qt::CopyAction;
                SlowReads::pretend(root + "one rw\n", {});
                m->waitForRow(0);
                check(copies && says(Qt::NoModifier) == Qt::MoveAction, "with System default by the drives the files are on");
                SlowReads::pretend({}, {});
#endif
                check(SlowReads::sameDrive({source}, here), "a file is on the drive of its folder");
                ResultModel::setDropDefault(Options::load().dragAction);
                QDropEvent let(window.view()->visualRect(pathCell).center(), Qt::CopyAction | Qt::MoveAction, &drop, Qt::LeftButton, Qt::ShiftModifier);
                let.ignore();
                comesIn(Qt::ShiftModifier);
                says(Qt::ShiftModifier);
                QApplication::sendEvent(window.view()->viewport(), &let);
                check(let.isAccepted() && let.dropAction() == Qt::TargetMoveAction && waitFor([&] { return dropped; }, 3000), "and where the files came from is not told to remove them");
                dropped = false;
                {
                    // As the button is let go none is held any more: what the last movement said counts.
                    const QPoint on = window.view()->visualRect(pathCell).center();
                    QDragEnterEvent enter(on, Qt::CopyAction | Qt::MoveAction, &drop, Qt::RightButton, Qt::NoModifier);
                    QApplication::sendEvent(window.view()->viewport(), &enter);
                    QDragMoveEvent move(on, Qt::CopyAction | Qt::MoveAction, &drop, Qt::RightButton, Qt::NoModifier);
                    QApplication::sendEvent(window.view()->viewport(), &move);
                    const ev::Row *over = m->row(0);
                    const QString parent = over ? slashes(ev::decodePath(over->parent())) : QString();
                    QDropEvent released(on, Qt::CopyAction | Qt::MoveAction, &drop, Qt::NoButton, Qt::NoModifier);
                    QApplication::sendEvent(window.view()->viewport(), &released);
                    check(!parent.isEmpty() && released.isAccepted() && waitFor([&] { return dropped; }, 3000) && slashes(droppedFolder) == parent, "a Path cell still takes files for the folder it names after letting go of the right button");
                    dropped = false;
                }
            }
            const bool droppedOk = m->dropMimeData(&drop, Qt::CopyAction, -1, -1, pathCell);
            // The folder the drop was made on, read before waiting: the list may refresh meanwhile and
            // put another file in row 0.
            const ev::Row *target = m->row(0);
            const QString targetFolder = target ? slashes(QFile::decodeName(target->parent())) : QString();
            check(droppedOk && waitFor([&] { return dropped; }, 3000) && droppedSources.size() == 1 &&
                      slashes(droppedSources.value(0)) == slashes(source) && !droppedMove && !targetFolder.isEmpty() &&
                      slashes(droppedFolder) == targetFolder,
                  "dropping files on a Path cell asks for them to go to the folder it names");
            QObject::disconnect(c);
            window.setFileDropsEnabled(true);
            window.dropFiles({source}, files.filePath(QStringLiteral("a")), false);
            check(QFile::exists(source) && QFile::exists(files.filePath(QStringLiteral("a/dragged.txt"))), "copied into the folder");
            window.dropFiles({files.filePath(QStringLiteral("a/dragged.txt"))}, files.filePath(QStringLiteral("b")), true);
            check(!QFile::exists(files.filePath(QStringLiteral("a/dragged.txt"))) && QFile::exists(files.filePath(QStringLiteral("b/dragged.txt"))), "or moved there");
            check(window.undo() && QFile::exists(files.filePath(QStringLiteral("a/dragged.txt"))), "and a move can be undone");
            {
                // What Windows' own folder took: a newer step than the ones before, and nothing in its old place is replaced.
                const QString from = files.filePath(QStringLiteral("taken.txt")), to = files.filePath(QStringLiteral("b/taken.txt"));
                const auto write = [](const QString &path, const QByteArray &text) { QFile f(path); return f.open(QIODevice::WriteOnly) && f.write(text) == text.size(); };
                check(write(from, "old") && QFile::rename(from, to), "a file the system moves");
                window.onFilesTaken({{from, to}}, true);
                check(window.undo() && QFile::exists(from) && !QFile::exists(to) && QFile::exists(files.filePath(QStringLiteral("a/dragged.txt"))), "a drop the system carried out is undone, and no older step in its place");
                check(QFile::rename(from, to) && write(from, "new"), "another file in the old place");
                window.onFilesTaken({{from, to}}, true);
                window.undo();
                QFile kept(from);
                check(kept.open(QIODevice::ReadOnly) && kept.readAll() == "new" && QFile::exists(to), "and a file that came to the old place since stays");
                kept.close();
                const auto until = QDeadlineTimer(1200);
                while (!until.hasExpired()) QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
                check(window.statusIsProblem(), "which is said for longer than the list takes to be read again");
                const int steps = window.undoCount();
                window.sayDone(QString(), false);
                window.onFilesTaken({{from, QString()}}, true);
                window.undo();
                check(window.undoCount() == steps && !window.statusIsProblem() && QFile::exists(from) && QFile::exists(to), "Undo after a drop onto a name that was there does nothing, without a word, and no older step is in its place");
                QFile::remove(from);
                QFile::remove(to);
            }
            // What a plain drop does is an option: move, copy, or what the desktop does; a key held still decides.
            {
                const QStringList one{source};
                const QString into = files.filePath(QStringLiteral("a"));
                Options drag = Options::load();
                drag.dragAction = 0;
                window.applyOptions(drag);
                check(window.dropMoves(one, into, false, false) && window.dropMoves(one, into, true, true) && !window.dropMoves(one, into, false, true), "dragging files can always move, and a key held decides");
                drag.dragAction = 1;
                window.applyOptions(drag);
                check(!window.dropMoves(one, into, true, false) && window.dropMoves(one, into, true, true), "the option can make it copy");
                drag.dragAction = 2;
                window.applyOptions(drag);
                const bool sameDrive = window.dropMoves(one, into, false, false);
                const bool otherDrive = QStorageInfo(QStringLiteral("/dev/shm")).device() == QStorageInfo(files.path()).device() || !window.dropMoves(one, QStringLiteral("/dev/shm"), true, false);
                check(Options().dragAction == 2 && sameDrive && otherDrive && !window.dropMoves(one, into, true, true) == false, "and System default, which it is at first, moves on the same drive and copies to another");
                window.applyOptions(Options::load());
            }
#ifndef Q_OS_WIN
            // The close button of a tab, drawn here on Breeze and where the desktop has no style of its own.
            if (const QString style = QApplication::style()->name().toLower(); style == QLatin1String("fusion") || style == QLatin1String("breeze")) {
                bool clear = true;
                for (const bool dark : {false, true}) {
                    PaneTabBar bar;
                    QPalette colors = bar.palette();
                    const QColor ground(dark ? "#202326" : "#eff0f1"), ink(dark ? "#fcfcfc" : "#232629");
                    for (const auto role : {QPalette::Window, QPalette::Button, QPalette::Base}) colors.setColor(role, ground);
                    for (const auto role : {QPalette::WindowText, QPalette::ButtonText, QPalette::Text}) colors.setColor(role, ink);
                    bar.setPalette(colors);
                    bar.setTabsClosable(true);
                    bar.addTab(QStringLiteral("a"));
                    bar.addTab(QStringLiteral("b"));
                    QWidget *button = bar.tabButton(1, QTabBar::RightSide) ? bar.tabButton(1, QTabBar::RightSide) : bar.tabButton(1, QTabBar::LeftSide);
                    if (!button) { clear = false; break; }
                    button->setPalette(colors);
                    const auto picture = [&](bool under) {
                        button->setAttribute(Qt::WA_UnderMouse, under);
                        QImage image(button->sizeHint(), QImage::Format_RGB32);
                        image.fill(ground);
                        button->resize(image.size());
                        button->render(&image, QPoint(), QRegion(), QWidget::RenderFlags());
                        return image;
                    };
                    const QImage still = picture(false), under = picture(true);
                    const int side = still.width();
                    // Beside the cross, and in its middle.
                    const QPoint edge(side / 2, 2), middle(side / 2, side / 2);
                    const auto apart = [](QColor a, QColor b) { return qAbs(qGray(a.rgb()) - qGray(b.rgb())); };
                    const bool good = apart(still.pixelColor(middle), ground) > 90 && apart(under.pixelColor(edge), ground) > 20 && apart(under.pixelColor(middle), under.pixelColor(edge)) > 40;
                    if (!good) std::printf("  close button, dark %d: cross %d, disc %d, cross on it %d\n", dark, apart(still.pixelColor(middle), ground), apart(under.pixelColor(edge), ground), apart(under.pixelColor(middle), under.pixelColor(edge)));
                    clear = clear && good;
                }
                check(clear, "the close button of a tab stands out, also under the mouse, in dark and in light");
            }
#endif
            // The other pane's list takes part: a click in it selects there, then the pane takes over with the selection.
            window.splitView(Qt::Horizontal);
            MirrorPane *mirror = window.paneMirror(0);
            // (Its own list: it shows that of an earlier search until then, and what is clicked in that need not be in it.)
            check(mirror && waitFor([&] { return !mirror->model()->isSearching() && !window.model()->isSearching() && mirror->model()->rowCount() > 10 && mirror->model()->loadedRow(3); }), "the list of the other pane has rows");
            check(mirror->view()->dragEnabled() && mirror->view()->acceptDrops() && mirror->view()->selectionMode() == QAbstractItemView::ExtendedSelection, "and can be dragged from and dropped on, and selected in");
            window.show();
            QCoreApplication::processEvents();
            QTableView *mv = mirror->view();
            const QPoint at = mv->visualRect(mv->model()->index(3, 0)).center();
            QMouseEvent press(QEvent::MouseButtonPress, QPointF(at), mv->viewport()->mapToGlobal(QPointF(at)), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QMouseEvent release(QEvent::MouseButtonRelease, QPointF(at), mv->viewport()->mapToGlobal(QPointF(at)), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(mv->viewport(), &press);
            check(mv->selectionModel()->isRowSelected(3, QModelIndex()) && window.hostPaneIndex() == 1, "a click in the list of another pane selects the row there");
            QApplication::sendEvent(mv->viewport(), &release);
            check(waitFor([&] { return window.hostPaneIndex() == 0; }, 3000) && waitFor([&] { return window.view()->selectionModel()->isRowSelected(3, QModelIndex()); }), "and the pane then takes over with that row selected");
            window.unsplit();
            while (window.tabCount() > 1) window.closeTab(window.tabCount() - 1);
            window.setQuery(first);
        }
    }
    // A rectangle drawn from empty space and dragged below the list scrolls it, and the rows it passes are selected.
    {
        window.show();
        const QString was = window.searchText();
        window.setQuery(QString());
        settle([&] { window.runSearch(); });
        QCoreApplication::processEvents();
        QWidget *area = view->viewport();
        const QPoint start(area->width() - 4, view->rowViewportPosition(1) + 2);
        const bool empty = model->rowCount() > 200 && !view->indexAt(start).isValid();
        if (!empty)
            std::printf("  rectangle: %d rows, header %d of %d wide\n", model->rowCount(), view->horizontalHeader()->length(), area->width());
        auto send = [&](QEvent::Type type, QPoint at, Qt::MouseButtons buttons) {
            QMouseEvent event(type, QPointF(at), area->mapToGlobal(QPointF(at)), type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton, buttons, Qt::NoModifier);
            QApplication::sendEvent(area, &event);
        };
        view->verticalScrollBar()->setValue(0);
        const int visible = view->rowAt(area->height() - 1);
        send(QEvent::MouseButtonPress, start, Qt::LeftButton);
        send(QEvent::MouseMove, QPoint(start.x() - 200, area->height() + 40), Qt::LeftButton);
        QElapsedTimer held;
        held.start();
        while (held.elapsed() < 800) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        const int scrolled = view->verticalScrollBar()->value();
        const int selected = int(view->selectionModel()->selectedRows().size());
        send(QEvent::MouseButtonRelease, QPoint(start.x() - 200, area->height() + 40), Qt::NoButton);
        held.restart();
        while (held.elapsed() < 200) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        const int after = view->verticalScrollBar()->value();
        held.restart();
        while (held.elapsed() < 300) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        std::printf("  rectangle: %d visible, scrolled to %d, %d selected\n", visible, scrolled, selected);
        check(empty && scrolled > 0 && selected > visible && view->selectionModel()->isRowSelected(1, QModelIndex()),
              "a rectangle dragged below the list scrolls it and selects the rows it passes, from the first one");
        check(empty && view->verticalScrollBar()->value() == after, "and the scrolling stops when the button is let go");
        view->selectionModel()->clearSelection();
        view->verticalScrollBar()->setValue(0);
        window.setQuery(was);
        settle([&] { window.runSearch(); });
    }
    // In the details a press on the icon or on text drags the file, beside the text it selects rows.
    {
        window.resize(1400, 700);
        window.selectOnly(0);
        QTableView *list = window.view();
        QCoreApplication::processEvents();
        const QRect name = list->visualRect(model->index(1, ResultModel::Name)), path = list->visualRect(model->index(1, ResultModel::Path));
        list->setColumnWidth(ResultModel::Name, 700);
        const auto drags = [&](QPoint at) {
            QMouseEvent press(QEvent::MouseButtonPress, QPointF(at), list->viewport()->mapToGlobal(QPointF(at)), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            window.selectOnly(0);
            window.detailsMouse(&press);
            const bool drag = list->dragEnabled();
            QMouseEvent release(QEvent::MouseButtonRelease, QPointF(at), list->viewport()->mapToGlobal(QPointF(at)), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
            window.detailsMouse(&release);
            return drag;
        };
        const QPoint icon(name.left() + 8, name.center().y()), text(name.left() + 30, name.center().y()), beside(name.left() + 690, name.center().y());
        const QPoint folder(list->visualRect(model->index(1, ResultModel::Path)).left() + 8, path.center().y());
        check(drags(icon) && drags(text) && drags(folder) && !drags(beside), "a press on an icon or on text drags the file, and one beside the text selects rows");
    }
    // Thumbnails, as Everything does (measured 2026-12-09, #57): a press on a picture that is not selected selects only
    // it and a move drags it at once; a press on empty space draws a rectangle that selects the pictures it covers.
    {
        window.show();
        window.setThumbnailSize(128);
        QCoreApplication::processEvents();
        QListView *grid = window.grid();
        QWidget *area = grid->viewport();
        auto send = [&](QEvent::Type type, QPoint at, Qt::MouseButtons buttons) {
            QMouseEvent event(type, QPointF(at), area->mapToGlobal(QPointF(at)), type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton, buttons, Qt::NoModifier);
            QApplication::sendEvent(area, &event);
        };
        window.setGridDryDrags(true);
        const int before = window.gridDrags();
        window.selectOnly(0);
        const QPoint picture = grid->visualRect(model->index(2, ResultModel::Name)).center();
        send(QEvent::MouseButtonPress, picture, Qt::LeftButton);
        const bool pressed = grid->selectionModel()->selectedRows().size() == 1 && grid->selectionModel()->isRowSelected(2, QModelIndex());
        send(QEvent::MouseMove, picture + QPoint(QApplication::startDragDistance() * 3, QApplication::startDragDistance() * 3), Qt::LeftButton);
        const bool dragged = window.gridDrags() == before + 1;
        // Called off by Escape, with the button still down.
        send(QEvent::MouseMove, grid->visualRect(model->index(0, ResultModel::Name)).center(), Qt::LeftButton);
        const bool kept = grid->selectionModel()->selectedRows().size() == 1 && grid->selectionModel()->isRowSelected(2, QModelIndex());
        send(QEvent::MouseButtonRelease, picture, Qt::NoButton);
        check(pressed && dragged, "in thumbnails a press on a picture that is not selected selects only it, and a move drags it at once");
        check(kept, "and after a drag that was called off, moving on selects nothing");
        {
            const QImage cell = static_cast<GridView *>(grid)->cellPicture().toImage();
            bool drawn = false;
            for (int y = 0; y < cell.height() && !drawn; ++y)
                for (int x = 0; x < cell.width() && !drawn; ++x) drawn = qAlpha(cell.pixel(x, y)) > 0;
            check(drawn, "and what has no thumbnail is dragged by its cell");
        }
        // Empty space: the strip right of the last picture in a row, or below the last row.
        QPoint empty(-1, -1);
        for (int y = 2; y < area->height() && empty.x() < 0; y += 8)
            for (int x = area->width() - 3; x > area->width() / 2 && empty.x() < 0; x -= 8)
                if (!grid->indexAt(QPoint(x, y)).isValid()) empty = QPoint(x, y);
        const QPoint to = grid->visualRect(model->index(0, ResultModel::Name)).center();
        if (empty.x() >= 0) {
            send(QEvent::MouseButtonPress, empty, Qt::LeftButton);
            send(QEvent::MouseMove, to, Qt::LeftButton);
            QCoreApplication::processEvents();
            send(QEvent::MouseButtonRelease, to, Qt::NoButton);
        }
        const int covered = int(grid->selectionModel()->selectedRows().size());
        check(empty.x() >= 0 && window.gridDrags() == before + 1 && covered > 1 && grid->selectionModel()->isRowSelected(0, QModelIndex()),
              "and a press on empty space draws a rectangle that selects the pictures it covers, with no drag");
        window.setGridDryDrags(false);
        grid->selectionModel()->clearSelection();
        window.setThumbnailSize(0);
        QCoreApplication::processEvents();
    }
}

void section02(WindowTestContext &ctx) {
    [[maybe_unused]] const QString &socket = ctx.socket;
    [[maybe_unused]] QTemporaryDir &settingsDir = ctx.settingsDir;
    [[maybe_unused]] int &failures = ctx.failures;
    [[maybe_unused]] const auto &check = ctx.check;
    [[maybe_unused]] MainWindow &window = ctx.window;
    [[maybe_unused]] QString &error = ctx.error;
    [[maybe_unused]] const auto &settle = ctx.settle;
    [[maybe_unused]] QTableView *view = ctx.view;
    [[maybe_unused]] ResultModel *model = ctx.model;
    [[maybe_unused]] const int total = ctx.total;
    {
        window.show();
        QCoreApplication::processEvents();
        TitleMenuBar *bar = window.titleBar();
        check(bar && window.menuBar() == bar && !bar->integrated() && !window.windowFlags().testFlag(Qt::FramelessWindowHint) && !Options().menuBarInTitleBar, "the menu bar stays in the window with the system's title bar by default");
        Options asked = Options::load();
        asked.menuBarInTitleBar = true;
        window.applyOptions(asked);
        // The desktop's way of dressing the bar is read from its settings: KDE's layout and colors.
        QTemporaryDir desktop;
        {
            QFile rc(desktop.filePath(QStringLiteral("kwinrc")));
            check(rc.open(QIODevice::WriteOnly) && rc.write("[org.kde.kdecoration2]\nButtonsOnLeft=M\nButtonsOnRight=HIAX\n") > 0, "a KDE window decoration setting to read");
            rc.close();
            QFile globals(desktop.filePath(QStringLiteral("kdeglobals")));
            check(globals.open(QIODevice::WriteOnly) && globals.write("[WM]\nactiveBackground=71,80,87\nactiveForeground=252,252,252\ninactiveBackground=42,46,50\ninactiveForeground=102,106,115\n") > 0, "and its colors");
            globals.close();
        }
        const TitleTheme kde = TitleTheme::kde(desktop.filePath(QStringLiteral("kwinrc")), desktop.filePath(QStringLiteral("kdeglobals")));
        check(kde.kind == TitleTheme::Kde && kde.left == QStringList{QStringLiteral("menu")} && kde.right == QStringList({QStringLiteral("minimize"), QStringLiteral("maximize"), QStringLiteral("close")}) &&
                  kde.activeBackground == QColor(71, 80, 87) && kde.inactiveForeground == QColor(102, 106, 115),
              "KDE's buttons (the help button has none here) and title bar colors are read");
        bar->setTheme(kde);
        window.updateTitleBar();
        bar->setWindowActive(true);
        QCoreApplication::processEvents();
        auto xIn = [&](QWidget *w) { return w->mapTo(bar, QPoint()).x(); };
        check(bar->integrated() && window.windowFlags().testFlag(Qt::FramelessWindowHint), "turning the option on makes the menu bar the title bar");
        check(bar->iconButton() && bar->minimizeButton() && bar->maximizeButton() && bar->closeButton() && bar->minimizeButton()->isVisible() && bar->closeButton()->isVisible(), "with the icon, minimize, maximize and close buttons");
        check(xIn(bar->iconButton()) < xIn(bar->minimizeButton()) && xIn(bar->minimizeButton()) < xIn(bar->maximizeButton()) && xIn(bar->maximizeButton()) < xIn(bar->closeButton()) && xIn(bar->closeButton()) > bar->width() / 2, "the icon at the left and the buttons at the right, in KDE's order");
        check(bar->palette().color(QPalette::Window) == QColor(71, 80, 87) && bar->palette().color(QPalette::WindowText) == QColor(252, 252, 252), "the bar has KDE's active title bar colors");
        bar->setWindowActive(false);
        check(bar->palette().color(QPalette::Window) == QColor(42, 46, 50), "and the inactive ones when the window is not the active one");
        bar->setWindowActive(true);
        QWidget *left = window.resizeGrips()->grip(Qt::LeftEdge), *corner = window.resizeGrips()->grip(Qt::BottomEdge | Qt::RightEdge);
        check(left && left->isVisible() && left->width() == window.resizeGrips()->thickness() && left->cursor().shape() == Qt::SizeHorCursor &&
                  corner && corner->isVisible() && corner->cursor().shape() == Qt::SizeFDiagCursor,
              "and resize grips along the edges and corners");
        // Other layouts: buttons on the left, as some set KDE up; GNOME's setting.
        {
            QFile rc(desktop.filePath(QStringLiteral("kwinrc")));
            check(rc.open(QIODevice::WriteOnly | QIODevice::Truncate) && rc.write("[org.kde.kdecoration2]\nButtonsOnLeft=XIA\nButtonsOnRight=M\n") > 0, "another layout to read");
            rc.close();
            bar->setTheme(TitleTheme::kde(desktop.filePath(QStringLiteral("kwinrc")), desktop.filePath(QStringLiteral("kdeglobals"))));
            QCoreApplication::processEvents();
            check(bar->closeButton() && bar->iconButton() && xIn(bar->closeButton()) < xIn(bar->minimizeButton()) && xIn(bar->minimizeButton()) < xIn(bar->maximizeButton()) && xIn(bar->maximizeButton()) < bar->width() / 2 && xIn(bar->iconButton()) > bar->width() / 2, "buttons on the left follow the desktop's setting");
            const TitleTheme gnome = TitleTheme::gnome(QStringLiteral("appmenu:close"));
            check(gnome.kind == TitleTheme::Gnome && gnome.left.isEmpty() && gnome.right == QStringList{QStringLiteral("close")} && TitleTheme::gnome(QStringLiteral("close,minimize:maximize")).left == QStringList({QStringLiteral("close"), QStringLiteral("minimize")}),
                  "GNOME's button layout is read (its app menu is not a window icon)");
            bar->setTheme(gnome);
            check(bar->closeButton() && !bar->minimizeButton() && !bar->iconButton() && !bar->palette().color(QPalette::Window).isValid() == false, "and gives GNOME's buttons: close only by default");
            bar->setTheme(kde);
        }
        Options noTitle = Options::load();
        noTitle.menuBarInTitleBar = false;
        window.applyOptions(noTitle);
        check(!bar->integrated() && !window.windowFlags().testFlag(Qt::FramelessWindowHint) && !left->isVisible(), "turning the option off brings back the system title bar and removes the grips");
        window.applyOptions(asked);
        check(bar->integrated() && window.windowFlags().testFlag(Qt::FramelessWindowHint), "and on again");
        const bool savedMenu = QSettings().value(QStringLiteral("menuBarVisible"), true).toBool();
        window.setMenuBarShown(false);
        check(!bar->integrated() && !window.windowFlags().testFlag(Qt::FramelessWindowHint), "a hidden menu leaves the system title bar in place");
        window.setMenuBarShown(true);
        check(bar->integrated(), "and showing the menu again moves it back into the title bar");
        window.setMenuBarShown(savedMenu);
        window.applyOptions(Options::load());
    }
}

void section03(WindowTestContext &ctx) {
    [[maybe_unused]] const QString &socket = ctx.socket;
    [[maybe_unused]] QTemporaryDir &settingsDir = ctx.settingsDir;
    [[maybe_unused]] int &failures = ctx.failures;
    [[maybe_unused]] const auto &check = ctx.check;
    [[maybe_unused]] MainWindow &window = ctx.window;
    [[maybe_unused]] QString &error = ctx.error;
    [[maybe_unused]] const auto &settle = ctx.settle;
    [[maybe_unused]] QTableView *view = ctx.view;
    [[maybe_unused]] ResultModel *model = ctx.model;
    [[maybe_unused]] const int total = ctx.total;
    {
        const bool wasVisible = window.isVisible();
        const bool saved = QSettings().value(QStringLiteral("menuBarVisible"), true).toBool();
        auto send = [](QWidget *target, QEvent::Type type, int code, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
            QKeyEvent event(type, code, modifiers);
            QApplication::sendEvent(target, &event);
            QCoreApplication::processEvents();
        };
        auto alt = [&](QWidget *target) {
            send(target, QEvent::KeyPress, Qt::Key_Alt, Qt::AltModifier);
            send(target, QEvent::KeyRelease, Qt::Key_Alt);
        };
        window.show(); window.searchBox()->setFocus();
        window.setMenuBarShown(false);
        alt(window.searchBox());
        check(!window.menuBar()->isHidden() && !QSettings().value(QStringLiteral("menuBarVisible")).toBool(), "Alt reveals a hidden menu without saving a visibility change");
        send(window.menuBar(), QEvent::KeyPress, Qt::Key_Escape);
        check(window.menuBar()->isHidden(), "Escape dismisses the temporary menu");
        send(window.searchBox(), QEvent::KeyPress, Qt::Key_Alt, Qt::AltModifier);
        send(window.searchBox(), QEvent::ShortcutOverride, Qt::Key_Up, Qt::AltModifier);
        send(window.searchBox(), QEvent::KeyRelease, Qt::Key_Alt);
        check(window.menuBar()->isHidden(), "an Alt shortcut chord does not become a menu-toggle tap");
        send(window.searchBox(), QEvent::KeyPress, Qt::Key_F10);
        check(!window.menuBar()->isHidden(), "F10 also recovers the hidden menu");
        alt(window.menuBar());
        check(window.menuBar()->isHidden(), "a second Alt tap dismisses the temporary menu");
        {
            MainWindow reopened(socket);
            check(reopened.menuBar()->isHidden(), "a saved hidden-menu choice is honored when creating a window");
        }
        window.applyActions({QStringLiteral("menu")});
        window.applyActions({QStringLiteral("no-menu")});
        alt(window.searchBox());
        check(!window.menuBar()->isHidden(), "a command-line hidden menu remains recoverable with Alt");
        window.setMenuBarShown(saved);
        if (!wasVisible) window.hide();
    }
}

void section04(WindowTestContext &ctx) {
    [[maybe_unused]] const QString &socket = ctx.socket;
    [[maybe_unused]] QTemporaryDir &settingsDir = ctx.settingsDir;
    [[maybe_unused]] int &failures = ctx.failures;
    [[maybe_unused]] const auto &check = ctx.check;
    [[maybe_unused]] MainWindow &window = ctx.window;
    [[maybe_unused]] QString &error = ctx.error;
    [[maybe_unused]] const auto &settle = ctx.settle;
    [[maybe_unused]] QTableView *view = ctx.view;
    [[maybe_unused]] ResultModel *model = ctx.model;
    [[maybe_unused]] const int total = ctx.total;
    {
        const Options original = window.options();
        const bool shown = window.isVisible(), dockShown = !window.filtersDock()->isHidden();
        Options fixture = original;
        Filter filter(QStringLiteral("Sidebar audit fixture"), QStringLiteral("ext:sidebar-audit-fixture")); filter.view = 64;
        const int row = fixture.filters.size(); fixture.filters.append(filter);
        window.applyOptions(fixture); window.setFilter(0); window.show(); window.filtersDock()->show(); QCoreApplication::processEvents();
        auto *list = qobject_cast<QListWidget *>(window.filtersDock()->widget());
        const QPoint hit = list->visualItemRect(list->item(row)).center();
        for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease, QEvent::MouseButtonDblClick}) {
            QMouseEvent event(type, QPointF(hit), list->viewport()->mapToGlobal(QPointF(hit)), Qt::RightButton, type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::RightButton, Qt::NoModifier);
            QApplication::sendEvent(list->viewport(), &event);
        }
        check(window.filterBox()->currentIndex() == 0 && list->currentRow() == row && window.thumbnailSize() == original.thumbnailSize,
              "right-click and double-right-click do not activate a sidebar filter or apply its temporary view");
        auto popup = [&](const QPoint &at, int command, const std::function<void(QMenu *)> &inspect = {}, const std::function<void()> &modal = {}, bool pane = false, bool keyboard = false) {
            bool routed = false;
            QTimer::singleShot(0, &window, [&] {
                auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
                if (!menu) return;
                routed = menu->objectName() == QStringLiteral("filterSidebarMenu");
                if (inspect) inspect(menu);
                QAction *chosen = nullptr;
                for (auto *action : menu->actions()) if (action->data().toInt() == command && command) chosen = action;
                menu->close();
                if (chosen && chosen->isEnabled()) { if (modal) QTimer::singleShot(0, &window, modal); chosen->trigger(); }
            });
            if (keyboard) { QContextMenuEvent event(QContextMenuEvent::Keyboard, at, list->viewport()->mapToGlobal(at)); QApplication::sendEvent(list->viewport(), &event); }
            else QMetaObject::invokeMethod(pane ? static_cast<QObject *>(window.filtersDock()) : list, "customContextMenuRequested", Qt::DirectConnection, Q_ARG(QPoint, at));
            return routed;
        };
        bool order = false;
        check(popup(hit, 0, [&](QMenu *menu) {
            QList<int> ids; for (auto *action : menu->actions()) ids << action->data().toInt();
            order = ids == QList<int>{40222,0,40309,0,40310,0,40067,40147,40068,0,40116};
            for (auto *action : menu->actions()) if (!action->isSeparator()) order &= !action->statusTip().isEmpty();
        }) && order, "the Filters sidebar has the canonical item menu and separator order");
        check(popup(hit, 40309) && QApplication::clipboard()->text() == filter.query && window.filterBox()->currentIndex() == 0,
              "sidebar Copy copies the target search expression without activating it");
        for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
            QMouseEvent event(type, QPointF(hit), list->viewport()->mapToGlobal(QPointF(hit)), Qt::LeftButton, type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(list->viewport(), &event);
        }
        check(window.filterBox()->currentIndex() == 0, "sidebar activation waits until the input event returns before rebuilding the list");
        QCoreApplication::processEvents();
        check(window.filterBox()->currentIndex() == row && window.thumbnailSize() == 64,
              "left-clicking the context-highlighted row subsequently activates its filter");
        window.setFilter(0);
        bool edited = false;
        check(popup(hit, 40222, {}, [&] {
            auto *dialog = qobject_cast<FilterEditor *>(QApplication::activeModalWidget()); edited = dialog != nullptr; if (dialog) dialog->reject();
        }) && edited && window.filterBox()->currentIndex() == 0, "Cancel in the sidebar Edit route leaves the active filter alone");
        check(popup(hit, 40222, {}, [&] { if (auto *dialog = qobject_cast<FilterEditor *>(QApplication::activeModalWidget())) dialog->accept(); }) && window.filterBox()->currentIndex() == row && window.thumbnailSize() == 64,
              "accepted sidebar Edit activates the edited filter after its mouse event has finished");
        check(popup(hit, 40222, {}, [&] {
            if (auto *dialog = qobject_cast<FilterEditor *>(QApplication::activeModalWidget())) { dialog->viewBox()->setCurrentIndex(dialog->viewBox()->findData(128)); dialog->accept(); }
        }) && window.thumbnailSize() == 128 && Options::load().thumbnailSize == original.thumbnailSize,
              "editing the active sidebar filter reapplies its view while persisting the underlying base view");
        Options other = window.options(); other.filters.append(Filter(QStringLiteral("Other sidebar fixture"), QStringLiteral("ext:other-sidebar-fixture")));
        window.applyOptions(other);
        const QPoint otherHit = list->visualItemRect(list->item(row + 1)).center();
        check(popup(otherHit, 40310, {}, [&] { if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) box->button(QMessageBox::Yes)->click(); }) &&
                  window.filterCount() == row + 1 && window.filterBox()->currentIndex() == row && window.thumbnailSize() == 128 && Options::load().thumbnailSize == original.thumbnailSize,
              "deleting another sidebar filter keeps the active temporary view out of saved base settings");
        for (auto answer : {QMessageBox::No, QMessageBox::Cancel}) {
            bool confirmation = false;
            popup(hit, 40310, {}, [&] {
                auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
                confirmation = box && box->standardButtons() == (QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel);
                if (box) box->button(answer)->click();
            });
            check(confirmation && window.filterCount() == row + 1, "sidebar Delete has native Yes/No/Cancel and preserves the filter unless Yes is chosen");
        }
        check(popup(hit, 40310, {}, [&] { if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) box->button(QMessageBox::Yes)->click(); }) &&
                  window.filterCount() == row && window.filterBox()->currentIndex() == 0 && window.thumbnailSize() == original.thumbnailSize,
              "confirmed sidebar deletion removes its fixture and restores the active filter's temporary view");
        bool empty = false, pane = false;
        check(popup(QPoint(20, list->viewport()->height() - 2), 0, [&](QMenu *menu) {
            QList<int> ids; for (auto *action : menu->actions()) ids << action->data().toInt();
            empty = ids == QList<int>{40067,40147,40068,0,40116};
        }) && empty, "empty sidebar space omits row-only commands as E0 does");
        check(popup(QPoint(20, 5), 0, [&](QMenu *menu) {
            QList<int> ids; bool noKeys = true;
            for (auto *action : menu->actions()) { ids << action->data().toInt(); noKeys &= action->shortcut().isEmpty(); }
            pane = ids == QList<int>{40067,40147,40068,0,40116,0,40035,40039,0,40192,40303,40195,40055} && noKeys;
        }, {}, true) && pane, "sidebar pane context retains canonical bars and panes without unrelated shortcut columns");
        check(popup(QPoint(), 0, [&](QMenu *menu) { order = menu->actions().first()->data().toInt() == 40222 && !menu->actions()[4]->isEnabled(); }, {}, false, true) && order,
              "keyboard context targets the current filter and preserves E1's reserved first-filter deletion gate");
        window.applyOptions(original); original.save(); window.filtersDock()->setVisible(dockShown);
        settle([&] { window.runSearch(); });
        if (!shown) window.hide();
    }
}

void section05(WindowTestContext &ctx) {
    [[maybe_unused]] const QString &socket = ctx.socket;
    [[maybe_unused]] QTemporaryDir &settingsDir = ctx.settingsDir;
    [[maybe_unused]] int &failures = ctx.failures;
    [[maybe_unused]] const auto &check = ctx.check;
    [[maybe_unused]] MainWindow &window = ctx.window;
    [[maybe_unused]] QString &error = ctx.error;
    [[maybe_unused]] const auto &settle = ctx.settle;
    [[maybe_unused]] QTableView *view = ctx.view;
    [[maybe_unused]] ResultModel *model = ctx.model;
    [[maybe_unused]] const int total = ctx.total;
    {
        const Options original = window.options(); const QString query = window.query();
        const QSize oldSize = window.size(); const bool shown = window.isVisible();
        const QByteArray originalHeader = view->horizontalHeader()->saveState();
        window.resize(1800, 900); window.show(); window.activateWindow(); QCoreApplication::processEvents();
        window.showColumns({ResultModel::Name, ResultModel::Path, ResultModel::Size, ResultModel::Modified});
        auto *header = view->horizontalHeader();
        auto point = [&](int column) { return column < 0 ? QPoint(header->length() + 20, 8) : QPoint(header->sectionViewportPosition(column) + qMin(5, header->sectionSize(column) - 1), 8); };
        auto popup = [&](int column, int command, const std::function<void(QMenu *)> &inspect = {}, const std::function<void()> &modal = {}) {
            bool routed = false;
            QTimer::singleShot(0, &window, [&] {
                auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
                if (!menu) return;
                routed = menu->objectName() == QStringLiteral("columnHeaderMenu");
                if (inspect) inspect(menu);
                QAction *chosen = nullptr;
                std::function<void(QMenu *)> find = [&](QMenu *into) { for (QAction *a : into->actions()) { if (command && a->data().toInt() == command && !a->menu()) chosen = a; if (a->menu()) find(a->menu()); } };
                find(menu); menu->close();
                if (chosen && chosen->isEnabled()) { if (modal) QTimer::singleShot(0, &window, modal); chosen->trigger(); }
            });
            QMetaObject::invokeMethod(header, "customContextMenuRequested", Qt::DirectConnection, Q_ARG(QPoint, point(column)));
            return routed;
        };
        {
            // Dragging a header, as with the mouse: Size goes before Path.
            auto mouse = [&](QEvent::Type type, int x, Qt::MouseButton button, Qt::MouseButtons buttons) {
                const QPointF at(x, 8);
                QMouseEvent event(type, at, header->viewport()->mapToGlobal(at), button, buttons, Qt::NoModifier);
                QApplication::sendEvent(header->viewport(), &event);
            };
            const int from = header->sectionViewportPosition(ResultModel::Size) + header->sectionSize(ResultModel::Size) / 2;
            const int to = header->sectionViewportPosition(ResultModel::Path) + 10;
            const int sorted = header->sortIndicatorSection();
            mouse(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
            for (int step = 1; step <= 10; ++step) mouse(QEvent::MouseMove, from + (to - from) * step / 10, Qt::NoButton, Qt::LeftButton);
            mouse(QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
            const QList<int> order = {ResultModel::Name, ResultModel::Size, ResultModel::Path, ResultModel::Modified};
            check(window.shownColumns() == order && header->sortIndicatorSection() == sorted, "a column header dragged to another place moves the column and does not sort");
            check(Options::load().columns == order, "and the order is kept");
            window.showColumns({ResultModel::Name, ResultModel::Path, ResultModel::Size, ResultModel::Modified});
        }
        {
            const QColor dark(0x2d, 0x2d, 0x2d), blue(0, 120, 212);
            check(Behavior::visibleSelection(QColor(0x3a, 0x3a, 0x3c), dark).lightness() >= 0x60 && Behavior::visibleSelection(blue, dark) == blue,
                  "a selection as dark as the background is made lighter, and Windows' blue is left as it is");
        }
        bool compact = false;
        check(popup(ResultModel::Name, 0, [&](QMenu *menu) {
            QStringList texts; bool noKeys = true;
            for (QAction *a : menu->actions()) { texts << a->text(); noKeys &= a->shortcut().isEmpty(); }
            compact = texts == QStringList({QStringLiteral("&Size Column to Fit"), QStringLiteral("Size &All Columns to Fit"), QString(),
                QStringLiteral("Search &for Name"), QStringLiteral("Find Name &Duplicates"), QStringLiteral("Clear Find D&uplicates"), QString(),
                QStringLiteral("Add &Columns..."), QStringLiteral("Column by Category"), QStringLiteral("Recent Colu&mns"), QStringLiteral("&Organize Columns..."), QString(),
                QStringLiteral("Name"), QStringLiteral("Path"), QStringLiteral("Size"), QStringLiteral("Extension"), QStringLiteral("Type"),
                QStringLiteral("Date Modified"), QStringLiteral("Date Created"), QStringLiteral("Date Accessed"), QStringLiteral("Attributes"), QStringLiteral("Run Count")}) && noKeys;
            compact &= !menu->actions()[12]->isEnabled() && menu->actions()[12]->isChecked() && !menu->actions()[5]->isEnabled();
        }) && compact, "Name header uses the canonical compact menu, access letters, separators, protected Name and duplicate-mode gate");
        bool blank = false;
        check(popup(-1, 0, [&](QMenu *menu) { blank = menu->actions().size() == 18 && menu->actions()[0]->data().toInt() == 41012 && menu->actions()[1]->data().toInt() == 41066; }) && blank,
              "blank header space offers fitting and column management without row-specific search actions");
        view->setColumnWidth(ResultModel::Size, 1);
        check(popup(ResultModel::Size, 52000 + ResultModel::Size) && view->columnWidth(ResultModel::Size) > 1, "Size Column to Fit sizes the clicked column");
        check(popup(-1, 41066), "Size All Columns to Fit Window reaches the existing sizing command");
        check(popup(ResultModel::Size, 51000 + ResultModel::Size) && header->isSectionHidden(ResultModel::Size) && !Options::load().columns.contains(ResultModel::Size),
              "Remove Column hides and persists only the clicked column");
        bool recent = false;
        check(popup(ResultModel::Name, ResultModel::Size, [&](QMenu *menu) {
            for (QAction *a : menu->actions()) if (a->data().toInt() == 10116) recent = a->isEnabled() && a->menu() && !a->menu()->actions().isEmpty();
        }) && recent && !header->isSectionHidden(ResultModel::Size), "a removed column enables Recent Columns and its submenu restores it");
        // Column by Category: every column there is, none twice in a category, and a click shows it.
        QSet<int> offered;
        QStringList twice, missing;
        for (const auto &[name, columns] : Choices::columnCategories()) {
            if (QSet<int>(columns.cbegin(), columns.cend()).size() != columns.size()) twice << name;
            for (int c : columns) offered.insert(c);
        }
        for (int c = 0; c < ResultModel::ColumnCount; ++c)
            if (!ResultModel::isWindowsPropertyColumn(c) && !ResultModel::columnTitle(c).isEmpty() && !offered.contains(c)) missing << ResultModel::columnTitle(c);
        if (!missing.isEmpty() || !twice.isEmpty()) std::printf("  in no category: %s; twice in: %s\n", qPrintable(missing.join(QStringLiteral(", "))), qPrintable(twice.join(QStringLiteral(", "))));
        const auto pick = [&] {
            popup(ResultModel::Name, 0, [&](QMenu *menu) {
                auto *kinds = menu->findChild<QMenu *>(QStringLiteral("columnsByCategory"));
                for (QAction *kind : kinds ? kinds->actions() : QList<QAction *>())
                    if (kind->text() == QStringLiteral("Content"))
                        for (QAction *a : kind->menu()->actions())
                            if (a->data().toInt() == ResultModel::Md5) QTimer::singleShot(0, &window, [a = QPointer<QAction>(a)] { if (a) a->trigger(); });
                QCoreApplication::processEvents();
            });
            return !header->isSectionHidden(ResultModel::Md5);
        };
        const bool added = pick(), taken = !pick();
        check(missing.isEmpty() && twice.isEmpty() && added && taken, "Column by Category has every column under what it is about, and shows and hides it");
        window.setQuery(QStringLiteral("abc")); window.searchBox()->setSelection(0, 3); window.view()->setFocus();
        const bool searchRoute = popup(ResultModel::Size, 54000 + ResultModel::Size);
        QCoreApplication::processEvents();
        check(searchRoute && window.query() == QStringLiteral("abc size:") && window.focusWidget() == window.searchBox(),
              "header Search for appends a separated prefix and focuses the search without replacing selected text");
        window.setQuery(QStringLiteral("ext:rs"));
        check(popup(ResultModel::Size, 53000 + ResultModel::Size) && window.query() == QStringLiteral("ext:rs") && window.findDuplicateProperty() == QStringLiteral("size"),
              "header Find Duplicates changes the search mode while leaving query text alone");
        window.newTab();
        check(window.findDuplicateProperty().isEmpty(), "a new tab starts without the original tab's duplicate mode");
        window.closeTab(window.currentTab());
        check(window.findDuplicateProperty() == QStringLiteral("size"), "returning to the original tab restores its duplicate mode");
        bool clear = false;
        check(popup(ResultModel::Name, 40302, [&](QMenu *menu) { clear = menu->actions()[5]->isEnabled(); }) && clear && window.findDuplicateProperty().isEmpty(),
              "Clear Find Duplicates enables only after a mode is selected and clears that mode");
        settle([&] { window.sortBy(ResultModel::Name); });  // Find Size Duplicates sorted by size
        bool picker = false;
        check(popup(ResultModel::Name, 41087, {}, [&] {
            if (auto *dialog = qobject_cast<SelectPropertyDialog *>(QApplication::activeModalWidget())) {
                picker = dialog->table()->selectionMode() == QAbstractItemView::ExtendedSelection;
                dialog->table()->clearSelection();
                for (int r = 0; r < dialog->table()->rowCount(); ++r) if (dialog->table()->item(r, 0)->data(Qt::UserRole).toInt() == ResultModel::Title || dialog->table()->item(r, 0)->data(Qt::UserRole).toInt() == ResultModel::Artist)
                    dialog->table()->selectionModel()->select(dialog->table()->model()->index(r, 0), QItemSelectionModel::Select | QItemSelectionModel::Rows);
                dialog->accept();
            }
        }) && picker && !header->isSectionHidden(ResultModel::Title) && !header->isSectionHidden(ResultModel::Artist),
              "Add Columns opens the native multi-property picker and adds all selected properties");
        bool extra = false;
        check(popup(ResultModel::Name, 0, [&](QMenu *menu) { extra = menu->actions().size() == 25 && menu->actions()[22]->isSeparator() && menu->actions()[23]->text() == QStringLiteral("Artist") && menu->actions()[24]->text() == QStringLiteral("Title"); }) && extra,
              "visible uncommon columns follow one final separator without exposing the whole catalog");
        bool organizer = false, context = false;
        check(popup(ResultModel::Name, 41088, {}, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog) return;
            auto *list = dialog->findChild<QListWidget *>(QStringLiteral("organizedColumns"));
            organizer = dialog->windowTitle() == QStringLiteral("Organize Columns") && list;
            if (list) {
                QTimer::singleShot(0, &window, [&] {
                    if (auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget())) {
                        QList<int> ids; for (QAction *a : menu->actions()) ids << a->data().toInt();
                        context = ids == QList<int>{1001,0,1004,1005,0,1006,1007,1008,0,1003,0,1002};
                        menu->close();
                    }
                });
                QMetaObject::invokeMethod(list, "customContextMenuRequested", Qt::DirectConnection, Q_ARG(QPoint, list->visualItemRect(list->item(0)).center()));
                auto nested = [&](const QPoint &at, int id, const std::function<void(QMenu *)> &inspect = {}) {
                    QTimer::singleShot(0, &window, [&] {
                        if (auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget())) {
                            if (inspect) inspect(menu);
                            QAction *chosen = nullptr; for (QAction *a : menu->actions()) if (id && a->data().toInt() == id) chosen = a;
                            menu->close(); if (chosen && chosen->isEnabled()) chosen->trigger();
                        }
                    });
                    QMetaObject::invokeMethod(list, "customContextMenuRequested", Qt::DirectConnection, Q_ARG(QPoint, at));
                };
                bool blank = false;
                nested(QPoint(10, list->viewport()->height() - 3), 0, [&](QMenu *menu) {
                    QList<int> ids; for (QAction *a : menu->actions()) ids << a->data().toInt(); blank = ids == QList<int>{1008,0,1002};
                });
                check(blank, "blank organizer space has only Paste, separator and Add");
                nested(list->visualItemRect(list->item(0)).center(), 1007);
                check(QApplication::clipboard()->text() == QStringLiteral("Name\r\n"), "organizer Copy uses native column names and CRLF text");
                auto button = [&](const QString &text) -> QPushButton * { for (auto *b : dialog->findChildren<QPushButton *>()) if (b->text() == text) return b; return nullptr; };
                list->clearSelection(); list->item(0)->setSelected(true); list->item(1)->setSelected(true);
                check(!button(QStringLiteral("&Edit..."))->isEnabled() && !button(QStringLiteral("Move &Up"))->isEnabled() && button(QStringLiteral("&Move Down"))->isEnabled(),
                      "organizer multi-selection gates Edit and movement at list boundaries");
                button(QStringLiteral("&Move Down"))->click();
                check(list->item(1)->text() == QStringLiteral("Name") && list->item(2)->text() == QStringLiteral("Path"), "Move Down preserves a selected column block's order");
                button(QStringLiteral("&Reset"))->click();
                check(list->count() == Options().columns.size() && list->item(0)->text() == QStringLiteral("Name"), "Reset stages the native default column set");
                nested(list->visualItemRect(list->item(0)).center(), 1006);
                check(list->count() == Options().columns.size() - 1, "organizer Cut removes only its selected column");
                nested(QPoint(10, list->viewport()->height() - 3), 1008);
                check(list->count() == Options().columns.size() && list->item(list->count() - 1)->text() == QStringLiteral("Name"), "organizer Paste restores recognized column records");
                bool keyboard = false;
                QTimer::singleShot(0, &window, [&] { if (auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget())) { keyboard = menu->actions().first()->data().toInt() == 1001; menu->close(); } });
                QContextMenuEvent keyMenu(QContextMenuEvent::Keyboard, QPoint(-1, -1), list->viewport()->mapToGlobal(QPoint(-1, -1))); QApplication::sendEvent(list->viewport(), &keyMenu);
                check(keyboard, "keyboard organizer context targets the current row instead of blank space");
            }
            dialog->reject();
        }) && organizer && context && !header->isSectionHidden(ResultModel::Title),
              "Organize Columns opens its canonical nested context menu and Cancel leaves header columns unchanged");
        check(popup(ResultModel::Name, 41088, {}, [&] {
            if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
                if (auto *list = dialog->findChild<QListWidget *>(QStringLiteral("organizedColumns"))) delete list->takeItem(0);
                dialog->accept();
            }
        }) && window.shownColumns().first() == ResultModel::Name, "the mandatory Name column returns first when omitted by the organizer");
        check(popup(ResultModel::Name, 41088, {}, [&] {
            if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
                if (auto *list = dialog->findChild<QListWidget *>(QStringLiteral("organizedColumns"))) list->clear();
                dialog->accept();
            }
        }) && window.shownColumns() == QList<int>{ResultModel::Name}, "accepting an empty organizer keeps only the mandatory Name column");
        window.applyOptions(original); original.save(); header->restoreState(originalHeader); window.setQuery(query); window.resize(oldSize);
        settle([&] { window.runSearch(); }); if (!shown) window.hide();
    }
}

void section06(WindowTestContext &ctx) {
    [[maybe_unused]] const QString &socket = ctx.socket;
    [[maybe_unused]] QTemporaryDir &settingsDir = ctx.settingsDir;
    [[maybe_unused]] int &failures = ctx.failures;
    [[maybe_unused]] const auto &check = ctx.check;
    [[maybe_unused]] MainWindow &window = ctx.window;
    [[maybe_unused]] QString &error = ctx.error;
    [[maybe_unused]] const auto &settle = ctx.settle;
    [[maybe_unused]] QTableView *view = ctx.view;
    [[maybe_unused]] ResultModel *model = ctx.model;
    [[maybe_unused]] const int total = ctx.total;
    {
        auto *tray = window.findChild<QMenu *>(QStringLiteral("trayMenu"));
        QStringList labels;
        if (tray) for (QAction *action : tray->actions()) labels << (action->isSeparator() ? QString() : action->text());
        check(labels == QStringList({QStringLiteral("&Show Window"), QStringLiteral("&New Window"), QString(),
                                    QStringLiteral("&Connect to ETP Server..."), QStringLiteral("&Open File List..."), QStringLiteral("File List &Editor..."),
                                    QString(), QStringLiteral("&Options..."), QString(), QStringLiteral("E&xit")}),
              "tray entries, separators and access letters follow the measured native menu");
        if (tray && tray->actions().size() == 10) {
            const QList<QAction *> actions = tray->actions();
            check(tray->defaultAction() == actions[0] && actions[0]->font().bold() && actions[3]->isEnabled(), "Show Window is the bold tray default and ETP Connect is available");
            bool noShortcuts = true;
            for (QAction *action : actions) noShortcuts &= action->shortcuts().isEmpty();
            check(noShortcuts, "tray entries do not inherit main-window keyboard shortcuts");
            const bool visible = window.isVisible();
            window.hide(); actions[0]->trigger();
            check(window.isVisible() && !window.isMinimized(), "tray Show Window restores the existing window");
            if (!visible) window.hide();
            actions[7]->trigger();
            auto *options = window.findChild<OptionsDialog *>();
            check(options && options->isVisible(), "tray Options opens the existing settings workflow");
            if (options) options->reject();
            actions[5]->trigger();
            auto *editor = window.findChild<FileListEditor *>();
            check(editor && editor->isVisible(), "tray File List Editor opens the existing editor");
            if (editor) editor->close();
            const bool nativeDisabled = QCoreApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
            QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
            bool pickerOpened = false;
            QTimer::singleShot(100, &window, [&] {
                if (auto *picker = qobject_cast<QFileDialog *>(QApplication::activeModalWidget())) {
                    pickerOpened = picker->windowTitle() == QLatin1String("Open File List");
                    picker->reject();
                }
            });
            actions[4]->trigger();
            check(pickerOpened, "tray Open File List opens the shared chooser and permits Cancel");
            QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs, nativeDisabled);
            const Options before = window.options();
            Options toggled = before; toggled.showTrayIcon = !before.showTrayIcon; window.applyOptions(toggled); window.applyOptions(before);
            check(window.findChildren<QMenu *>(QStringLiteral("trayMenu")).size() == 1 && tray->actions() == actions,
                  "tray visibility changes reuse the same menu and connections");
        }
    }
}

void section07(WindowTestContext &ctx) {
    [[maybe_unused]] const QString &socket = ctx.socket;
    [[maybe_unused]] QTemporaryDir &settingsDir = ctx.settingsDir;
    [[maybe_unused]] int &failures = ctx.failures;
    [[maybe_unused]] const auto &check = ctx.check;
    [[maybe_unused]] MainWindow &window = ctx.window;
    [[maybe_unused]] QString &error = ctx.error;
    [[maybe_unused]] const auto &settle = ctx.settle;
    [[maybe_unused]] QTableView *view = ctx.view;
    [[maybe_unused]] ResultModel *model = ctx.model;
    [[maybe_unused]] const int total = ctx.total;
    {
        const QLocale l;
        check(ResultModel::formatSizeAuto(378) == QStringLiteral("378 bytes") && ResultModel::formatSizeAuto(1) == QStringLiteral("1 byte") &&
                  ResultModel::formatSizeAuto(1536) == l.toString(1.5, 'f', 2) + QStringLiteral(" KB") &&
                  ResultModel::formatSizeAuto(2638827906662ULL) == l.toString(2.39, 'f', 2) + QStringLiteral(" TB"),
              "sizes in the status bar keep reducing: bytes, KB, MB, GB, TB");
    }
}

void section08(WindowTestContext &ctx) {
    [[maybe_unused]] const QString &socket = ctx.socket;
    [[maybe_unused]] QTemporaryDir &settingsDir = ctx.settingsDir;
    [[maybe_unused]] int &failures = ctx.failures;
    [[maybe_unused]] const auto &check = ctx.check;
    [[maybe_unused]] MainWindow &window = ctx.window;
    [[maybe_unused]] QString &error = ctx.error;
    [[maybe_unused]] const auto &settle = ctx.settle;
    [[maybe_unused]] QTableView *view = ctx.view;
    [[maybe_unused]] ResultModel *model = ctx.model;
    [[maybe_unused]] const int total = ctx.total;
    {
        Options o = window.options();
        o.totalSizeInStatusBar = false;
        o.searchTimeInStatusBar = false;
        window.applyOptions(o);
        window.show();
        QCoreApplication::processEvents();
        check(window.statusBar()->isVisible() && !window.sizeCellVisible() && !window.timingCellVisible(), "both cells can be turned off in Options > View");
        o.totalSizeInStatusBar = true;
        o.searchTimeInStatusBar = true;
        window.applyOptions(o);
        check(window.sizeCellVisible() && window.timingCellVisible(), "and back on");
    }
}

void section09(WindowTestContext &ctx) {
    [[maybe_unused]] const QString &socket = ctx.socket;
    [[maybe_unused]] QTemporaryDir &settingsDir = ctx.settingsDir;
    [[maybe_unused]] int &failures = ctx.failures;
    [[maybe_unused]] const auto &check = ctx.check;
    [[maybe_unused]] MainWindow &window = ctx.window;
    [[maybe_unused]] QString &error = ctx.error;
    [[maybe_unused]] const auto &settle = ctx.settle;
    [[maybe_unused]] QTableView *view = ctx.view;
    [[maybe_unused]] ResultModel *model = ctx.model;
    [[maybe_unused]] const int total = ctx.total;
    {
        Options quiet;
        quiet.refreshSeconds = 60;
        window.applyOptions(quiet);
    }
}

void section10(WindowTestContext &ctx) {
    [[maybe_unused]] const QString &socket = ctx.socket;
    [[maybe_unused]] QTemporaryDir &settingsDir = ctx.settingsDir;
    [[maybe_unused]] int &failures = ctx.failures;
    [[maybe_unused]] const auto &check = ctx.check;
    [[maybe_unused]] MainWindow &window = ctx.window;
    [[maybe_unused]] QString &error = ctx.error;
    [[maybe_unused]] const auto &settle = ctx.settle;
    [[maybe_unused]] QTableView *view = ctx.view;
    [[maybe_unused]] ResultModel *model = ctx.model;
    [[maybe_unused]] const int total = ctx.total;
    {
        // The right-click menu of the tab bar, as E0 lists it (the pointer is over the first tab, so the Close items follow).
        QStringList names;
        QTimer::singleShot(300, [&] {
            if (auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget())) {
                for (QAction *a : menu->actions()) names << (a->isSeparator() ? QString() : a->text().remove(QLatin1Char('&')));
                menu->close();
            }
        });
        QMetaObject::invokeMethod(&window, "tabMenu", Q_ARG(QPoint, QPoint(2, 2)));
        check(names == QStringList({QStringLiteral("New Tab"), QString(), QStringLiteral("Duplicate Tab"), QStringLiteral("Move Tab to New Window"), QString(), QStringLiteral("Reopen Closed Tab"), QString(),
                                    QStringLiteral("Menu Bar"), QStringLiteral("Filter Bar"), QStringLiteral("Status Bar"), QString(), QStringLiteral("Folders"),
                                    QStringLiteral("Bookmarks"), QStringLiteral("Filters"), QStringLiteral("Preview"), QString(), QStringLiteral("Close Tab"),
                                    QStringLiteral("Close Other Tabs"), QStringLiteral("Close Tabs to the Right"), QString(), QStringLiteral("Split View")}),
              "the tab bar menu lists what E0's does, then Everywhere's split view");
    }
}

void section11(WindowTestContext &ctx) {
    [[maybe_unused]] const QString &socket = ctx.socket;
    [[maybe_unused]] QTemporaryDir &settingsDir = ctx.settingsDir;
    [[maybe_unused]] int &failures = ctx.failures;
    [[maybe_unused]] const auto &check = ctx.check;
    [[maybe_unused]] MainWindow &window = ctx.window;
    [[maybe_unused]] QString &error = ctx.error;
    [[maybe_unused]] const auto &settle = ctx.settle;
    [[maybe_unused]] QTableView *view = ctx.view;
    [[maybe_unused]] ResultModel *model = ctx.model;
    [[maybe_unused]] const int total = ctx.total;
    {
        // The right-click menu of the status bar, as E0 lists it.
        QStringList names;
        QTimer::singleShot(300, [&] {
            if (auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget())) {
                for (QAction *a : menu->actions()) names << (a->isSeparator() ? QString() : a->text().remove(QLatin1Char('&')));
                menu->close();
            }
        });
        QMetaObject::invokeMethod(&window, "statusMenu", Q_ARG(QPoint, QPoint(20, 20)));
        const QStringList head = {QStringLiteral("Open File List..."), QStringLiteral("Close File List"), QString(), QStringLiteral("Connect to ETP Server..."),
                                  QStringLiteral("Disconnect from ETP Server"), QString(), QStringLiteral("Update Indexes"), QStringLiteral("Pause Updates"),
                                  QStringLiteral("Stop Updating"), QString(), QStringLiteral("Enable Result Omissions"), QStringLiteral("Enable Temporary Result Omissions"),
                                  QString(), QStringLiteral("Match Case"), QStringLiteral("Match Diacritics"), QStringLiteral("Match Whole Words"), QStringLiteral("Match Path"),
                                  QString(), QStringLiteral("Match Prefix"), QStringLiteral("Match Suffix"), QStringLiteral("Ignore Punctuation"),
                                  QStringLiteral("Ignore White-space"), QString(), QStringLiteral("Regular Expressions"), QString()};
        check(names.mid(0, head.size()) == head && names.size() > head.size() && names[head.size()] == QStringLiteral("Everything"),
              "the status bar menu lists what E0's does, filters last");
    }
}

void section12(WindowTestContext &ctx) {
    [[maybe_unused]] const QString &socket = ctx.socket;
    [[maybe_unused]] QTemporaryDir &settingsDir = ctx.settingsDir;
    [[maybe_unused]] int &failures = ctx.failures;
    [[maybe_unused]] const auto &check = ctx.check;
    [[maybe_unused]] MainWindow &window = ctx.window;
    [[maybe_unused]] QString &error = ctx.error;
    [[maybe_unused]] const auto &settle = ctx.settle;
    [[maybe_unused]] QTableView *view = ctx.view;
    [[maybe_unused]] ResultModel *model = ctx.model;
    [[maybe_unused]] const int total = ctx.total;
    {
        // Options > Search and History as E0 lists them, and what the search rules do against the live service.
        Options start;
        start.operatorPrecedence = 1;
        start.operatorWords = true;
        start.wholeFilenameWildcards = false;
        start.replaceSlashes = true;
        start.searchAsYouType = false;
        start.historySuggestionsAlways = true;
        start.historyDaysOn = true;
        start.historyDays = 30;
        start.runHistoryDaysOn = true;
        start.runHistoryDays = 7;
        start.historySort = 2;
        OptionsDialog dialog(start, socket);
        const Options back = dialog.options();
        check(back.operatorPrecedence == 1 && back.operatorWords && !back.wholeFilenameWildcards && back.replaceSlashes && !back.searchAsYouType && back.historySuggestionsAlways &&
                  back.historyDaysOn && back.historyDays == 30 && back.runHistoryDaysOn && back.runHistoryDays == 7 && back.historySort == 2,
              "the Search and History options go through the dialog unchanged");
        QStringList boxes;
        for (QCheckBox *b : dialog.findChildren<QCheckBox *>()) boxes << QString(b->text()).remove(QLatin1Char('&'));
        const QStringList wanted = {QStringLiteral("Search as you type"), QStringLiteral("Match whole filename when using wildcards"), QStringLiteral("Allow literal operators"),
                                    QStringLiteral("Replace forward slashes with backslashes"), QStringLiteral("Enable search history"), QStringLiteral("Keep search history for"),
                                    QStringLiteral("Always show search suggestions"), QStringLiteral("Enable run history"), QStringLiteral("Keep run history for")};
        bool all = true;
        for (const QString &w : wanted) all &= boxes.contains(w);
        check(all, "the Search and History pages have E0's checkboxes");
        QStringList labels;
        for (QLabel *l : dialog.findChildren<QLabel *>()) labels << QString(l->text()).remove(QLatin1Char('&'));
        check(labels.contains(QStringLiteral("Search delay:")) && labels.contains(QStringLiteral("Operator precedence:")) && labels.contains(QStringLiteral("Sort all search history results by:")),
              "and its labelled fields");
        int searchCleared = 0, runCleared = 0;
        QObject::connect(&dialog, &OptionsDialog::clearSearchHistoryRequested, [&] { ++searchCleared; });
        QObject::connect(&dialog, &OptionsDialog::clearRunHistoryRequested, [&] { ++runCleared; });
        for (QPushButton *b : dialog.findChildren<QPushButton *>()) {
            const QString text = QString(b->text()).remove(QLatin1Char('&'));
            if (text == QLatin1String("Clear Now")) b->click();
            if (text == QLatin1String("Clear Now") && !b->isEnabled()) searchCleared = -100;
        }
        check(searchCleared == 1 && runCleared == 1, "Clear Now asks to clear the search history and the run history");

        auto count = [&](const QString &query) {
            window.setQuery(query);
            settle([&] { window.runSearch(); });
            return window.model()->rowCount();
        };
        Options rules = window.options();
        rules.searchAsYouType = true;
        rules.operatorWords = false; rules.operatorPrecedence = 0; rules.wholeFilenameWildcards = true; rules.replaceSlashes = false;
        settle([&] { window.applyOptions(rules); });
        const int rs = count(QStringLiteral("ext:rs")), toml = count(QStringLiteral("ext:toml"));
        check(rs > 0 && toml > 0, "the live index has Rust and TOML files to test with");
        const int plainOr = count(QStringLiteral("ext:rs OR ext:toml"));
        rules.operatorWords = true;
        settle([&] { window.applyOptions(rules); });
        check(window.model()->rowCount() != plainOr || count(QStringLiteral("ext:rs OR ext:toml")) >= rs + toml - 1, "with operator words on, OR joins two searches");
        check(count(QStringLiteral("ext:rs OR ext:toml")) >= rs + toml && count(QStringLiteral("ext:rs AND ext:rs")) == rs && count(QStringLiteral("ext:rs NOT ext:rs")) == 0,
              "AND and NOT work as operators when asked");
        check(plainOr < rs + toml, "and they are plain words when not");
        rules.operatorWords = false;
        settle([&] { window.applyOptions(rules); });
        const int orFirst = count(QStringLiteral("ext:rs main | ext:toml"));
        rules.operatorPrecedence = 1;
        settle([&] { window.applyOptions(rules); });
        const int andFirst = count(QStringLiteral("ext:rs main | ext:toml"));
        check(orFirst <= rs && andFirst >= toml && andFirst > orFirst, "AND > OR makes `a b | c` mean (a b) | c");
        rules.operatorPrecedence = 0;
        settle([&] { window.applyOptions(rules); });
        const int whole = count(QStringLiteral("ain*.r"));
        rules.wholeFilenameWildcards = false;
        settle([&] { window.applyOptions(rules); });
        check(whole == 0 && count(QStringLiteral("ain*.r")) > 0, "a wildcard matches anywhere in a name when whole filename is off");
        rules.wholeFilenameWildcards = true;
        rules.replaceSlashes = true;
        settle([&] { window.applyOptions(rules); });
        window.setQuery(QStringLiteral("a/b"));
        check(window.searchText() == QStringLiteral("a/b") && window.fullSearchText() == QStringLiteral("a\\b"), "a slash in the search is sent as a backslash when asked");
        rules.replaceSlashes = false;
        rules.searchAsYouType = false;
        rules.historySuggestionsAlways = false;
        settle([&] { window.applyOptions(rules); });
        QCompleter *manualSearchSuggestions = window.searchBox()->completer();
        check(manualSearchSuggestions != nullptr, "manual-search mode offers suggestions even when Always show search suggestions is off");
        if (manualSearchSuggestions) {
            QEvent hide(QEvent::Hide);
            QApplication::sendEvent(manualSearchSuggestions->popup(), &hide);
            QApplication::processEvents();
        }
        check(window.searchBox()->completer() == manualSearchSuggestions && manualSearchSuggestions,
              "closing suggestions keeps them available in manual-search mode");
        window.setQuery(QStringLiteral("ext:toml"));
        for (int i = 0; i < 12; ++i) { QCoreApplication::processEvents(QEventLoop::AllEvents, 50); QThread::msleep(50); }
        check(!window.model()->isSearching() && window.model()->rowCount() != toml, "without search as you type, typing does not search");
        settle([&] { QMetaObject::invokeMethod(window.searchBox(), "returnPressed"); });
        check(window.model()->rowCount() == toml, "Enter runs it");
        rules.searchAsYouType = true;
        settle([&] { window.applyOptions(rules); });
        check(!window.searchBox()->completer(), "returning to live search restores suggestions only when requested");
        rules.historySuggestionsAlways = true;
        settle([&] { window.applyOptions(rules); });
        check(window.searchBox()->completer() != nullptr, "Always show search suggestions retains them during live search");
        rules.historySuggestionsAlways = false;
        settle([&] { window.applyOptions(rules); });
    }
}

void section13(WindowTestContext &ctx) {
    [[maybe_unused]] const QString &socket = ctx.socket;
    [[maybe_unused]] QTemporaryDir &settingsDir = ctx.settingsDir;
    [[maybe_unused]] int &failures = ctx.failures;
    [[maybe_unused]] const auto &check = ctx.check;
    [[maybe_unused]] MainWindow &window = ctx.window;
    [[maybe_unused]] QString &error = ctx.error;
    [[maybe_unused]] const auto &settle = ctx.settle;
    [[maybe_unused]] QTableView *view = ctx.view;
    [[maybe_unused]] ResultModel *model = ctx.model;
    [[maybe_unused]] const int total = ctx.total;
    {
        // Options > Home as E0 lists it: every choice may be "(Use last value)".
        Options start;
        start.homeSearchLast = false;
        start.homeSearch = QStringLiteral("ext:md");
        start.homeFilterLast = true;
        start.homeColumnsLast = false;
        start.homeColumns = {ResultModel::Name, ResultModel::Size, ResultModel::Path};
        start.homeSortLast = false;
        start.sortColumn = ResultModel::Size;
        start.sortOrder = 1;
        start.homeView = 64;
        start.homeIndex = 1;
        start.homeFileList = QStringLiteral("/tmp/none.efu");
        start.homeRules = {2, 0, 0, 1, 0, 0, 0, 0, 1};
        OptionsDialog dialog(start, socket);
        const Options back = dialog.options();
        check(back.homeSearch == start.homeSearch && !back.homeSearchLast && back.homeFilterLast && !back.homeColumnsLast && back.homeColumns == start.homeColumns && !back.homeSortLast &&
                  back.sortColumn == ResultModel::Size && back.sortOrder == 1 && back.homeView == 64 && back.homeIndex == 1 && back.homeFileList == start.homeFileList && back.homeRules == start.homeRules,
              "the Home page keeps columns, sort, view, index and the rules in E0's order");
        Options last;
        OptionsDialog lastDialog(last, socket);
        const Options lastBack = lastDialog.options();
        check(lastBack.homeSearchLast == last.homeSearchLast && lastBack.homeFilterLast && lastBack.homeColumnsLast && lastBack.homeSortLast && lastBack.homeView == -1 && lastBack.homeIndex == -1,
              "the defaults are the E0 ones: the last value");
        QStringList labels;
        for (QLabel *l : dialog.findChildren<QLabel *>()) labels << QString(l->text()).remove(QLatin1Char('&'));
        bool all = true;
        for (const QString &w : {QStringLiteral("Match case:"), QStringLiteral("Match diacritics:"), QStringLiteral("Match whole words:"), QStringLiteral("Match path:"), QStringLiteral("Match prefix:"),
                                 QStringLiteral("Match suffix:"), QStringLiteral("Ignore punctuation:"), QStringLiteral("Ignore white-space:"), QStringLiteral("Regular expressions:"),
                                 QStringLiteral("Search:"), QStringLiteral("Filter:"), QStringLiteral("Columns:"), QStringLiteral("Sort:"), QStringLiteral("View:"), QStringLiteral("Index:"),
                                 QStringLiteral("File list:"), QStringLiteral("ETP server:"), QStringLiteral("Link type:")})
            all &= labels.contains(w);
        check(all, "the Home page has E0's fields in its words");
        dialog.showPage(7);
        QStringList ruleKeys;
        bool buddies = true;
        for (QLabel *label : dialog.findChild<QStackedWidget *>()->currentWidget()->findChildren<QLabel *>()) {
            if (ruleKeys.size() < 9) ruleKeys << label->text();
            if (label->text().contains(QLatin1Char('&'))) buddies &= label->buddy() != nullptr;
        }
        check(ruleKeys == QStringList({QStringLiteral("Match &case:"), QStringLiteral("Match &diacritics:"), QStringLiteral("Match &whole words:"), QStringLiteral("Match &path:"),
                  QStringLiteral("&Match prefix:"), QStringLiteral("Matc&h suffix:"), QStringLiteral("I&gnore punctuation:"), QStringLiteral("Ign&ore white-space:"), QStringLiteral("Regular e&xpressions:")}) && buddies,
              "Home matching rules keep native access letters in order and every keyed label has a buddy");
        // A new tab and Home follow them.
        const int tabsBefore = window.tabCount();
        Options o = window.options();
        o.homeSearchLast = false;
        o.homeSearch = QStringLiteral("ext:toml");
        o.homeFilterLast = true;
        o.homeSortLast = false;
        o.sortColumn = ResultModel::Size;
        o.sortOrder = 1;
        o.homeColumnsLast = true;
        o.homeView = -1;
        o.homeIndex = -1;
        settle([&] { window.applyOptions(o); });
        window.setQuery(QStringLiteral("something else"));
        settle([&] { window.newTab(); });
        check(window.query() == QStringLiteral("ext:toml") && window.sortColumn() == ResultModel::Size, "a new tab starts with the Home search and sort");
        o.homeSearchLast = true;
        o.homeSortLast = true;
        settle([&] { window.applyOptions(o); });
        window.setQuery(QStringLiteral("kept"));
        settle([&] { window.newTab(); });
        check(window.query() == QStringLiteral("kept"), "or with the search it was made from");
        while (window.tabCount() > tabsBefore) settle([&] { window.closeTab(window.tabCount() - 1); });
        o.homeSearchLast = false;
        o.homeSearch = QString();
        window.setQuery(QString());
        settle([&] { window.applyOptions(o); });
    }
    // The middle button, as in Everything: on a tab it closes the tab, beside the tabs it opens one, in the search box
    // it clears the search.
    {
        window.show();
        auto middle = [&](QWidget *target, QPoint at) {
            for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
                QMouseEvent event(type, QPointF(at), target->mapToGlobal(QPointF(at)), Qt::MiddleButton,
                                  type == QEvent::MouseButtonPress ? Qt::MiddleButton : Qt::NoButton, Qt::NoModifier);
                QApplication::sendEvent(target, &event);
            }
            QCoreApplication::processEvents();
        };
        const int tabsBefore = window.tabCount();
        settle([&] { window.newTab(); });
        QCoreApplication::processEvents();
        const int two = window.tabCount();
        QWidget *space = window.tabSpace();
        check(space->isVisible() && space->width() > 0, "with tabs, the tab row has empty space beside the tabs");
        settle([&] { middle(space, space->rect().center()); });
        check(window.tabCount() == two + 1, "a middle click beside the tabs opens a tab");
        QTabBar *bar = window.tabBar();
        settle([&] { middle(bar, bar->tabRect(bar->count() - 1).center()); });
        check(window.tabCount() == two, "a middle click on a tab closes it");
        while (window.tabCount() > tabsBefore) settle([&] { window.closeTab(window.tabCount() - 1); });
        window.setQuery(QStringLiteral("middle-click-probe"));
        QLineEdit *box = window.searchBox();
        middle(box, box->rect().center());
        check(box->text().isEmpty(), "a middle click in the search box clears it");
        settle([&] { window.setQuery(QString()); });
    }
    // A name too long for the Name column ends in an ellipsis on the right, with or without highlighted words.
    {
        Behavior::HighlightDelegate names;
        QStandardItemModel cells(1, 1);
        const QString longName = QStringLiteral("a-very-long-file-name-that-does-not-fit-in-the-column-at-all.txt");
        cells.setItem(0, 0, new QStandardItem(longName));
        const QModelIndex cell = cells.index(0, 0);
        auto picture = [&](QStyledItemDelegate &delegate, int width, Qt::TextElideMode mode) {
            QImage image(width, 24, QImage::Format_ARGB32);
            image.fill(Qt::white);
            QStyleOptionViewItem option;
            option.rect = image.rect();
            option.font = view->font();
            option.fontMetrics = QFontMetrics(option.font);
            option.palette = view->palette();
            option.textElideMode = mode;
            option.state = QStyle::State_Enabled;
            QPainter painter(&image);
            delegate.paint(&painter, option, cell);
            return image;
        };
        Behavior::ResultDelegate plain;  // the same drawing without highlighting
        // The view cuts other columns in the middle; the name is cut at its end.
        const QImage drawn = picture(names, 160, Qt::ElideMiddle);
        check(drawn == picture(plain, 160, Qt::ElideRight) && drawn != picture(plain, 160, Qt::ElideMiddle), "a long name ends in an ellipsis");
        names.setMarks(Marks::of(QStringLiteral("file"), 0));
        picture(names, 160, Qt::ElideMiddle);
        const bool cut = names.lastHighlightCut();
        picture(names, 2000, Qt::ElideMiddle);
        check(cut && !names.lastHighlightCut(), "and so does one with highlighted words, only when it does not fit");
    }
    // A first launch opens the window as wide as its columns and a little more, room to start a selection rectangle.
    {
        AppSettings settings;
        const QVariant saved = settings.value(QStringLiteral("size"));
        settings.remove(QStringLiteral("size"));
        settings.sync();
        {
            MainWindow fresh(socket);
            const int room = fresh.width() - fresh.columnsFitWidth();
            check(room == 24, "a first launch opens the window as wide as its columns and a little room");
        }
        if (saved.isValid()) settings.setValue(QStringLiteral("size"), saved);
    }
#ifdef Q_OS_WIN
    // The search box is drawn 1 unit inside its top edge, the filter dropdown 1 unit inside both: one unit shorter and
    // top-aligned, their frames line up.
    {
        QLineEdit *box = window.searchBox();
        QComboBox *filter = window.filterBox();
        const QRect boxRect(box->mapTo(&window, QPoint(0, 0)), box->size());
        const QRect filterRect(filter->mapTo(&window, QPoint(0, 0)), filter->size());
        check(boxRect.height() == filterRect.height() - 1 && boxRect.top() == filterRect.top(), "the search box is as tall as the filter dropdown and in line with it");
        // The history arrow is the glyph alone: nothing of the dropdown's fill or frame in its corners or edges.
        const QPixmap arrow = window.searchHistoryArrow()->icon().pixmap(QSize(20, 20));
        const QImage image = arrow.toImage().convertToFormat(QImage::Format_ARGB32);
        bool edgesClear = true, glyph = false;
        for (int y = 0; y < image.height(); ++y)
            for (int x = 0; x < image.width(); ++x) {
                const int alpha = qAlpha(image.pixel(x, y));
                if (alpha && (x < 2 || y < 2 || x >= image.width() - 2 || y >= image.height() - 2)) edgesClear = false;
                if (alpha) glyph = true;
            }
        check(glyph && edgesClear, "the history arrow is drawn without the dropdown's fill or frame");
    }
#endif
    // The history arrow only opens the list: no search in it is current, and the box keeps what is typed.
    {
        QLineEdit *box = window.searchBox();
        // The offscreen platform does not always make the window active, and then nothing in it has the focus.
        window.activateWindow();
        QApplication::setActiveWindow(&window);
        box->setFocus();
        settle([&] { window.setQuery(QStringLiteral("history-arrow-probe")); });
        window.rememberSearch(false);
        settle([&] { window.setQuery(QStringLiteral("typed")); });
        window.searchHistoryArrow()->trigger();
        QCoreApplication::processEvents();
        QAbstractItemView *popup = box->completer() ? box->completer()->popup() : nullptr;
        check(popup && popup->isVisible() && !popup->currentIndex().isValid() && box->text() == QStringLiteral("typed"),
              "the history arrow only opens the list, and the box keeps what is typed");
        // Down then goes through the list, where the keyboard is while it is open, not through the results.
        {
            QWidget *target = QApplication::activePopupWidget();
            if (target && target->focusWidget()) target = target->focusWidget();
            const QModelIndex resultBefore = view->currentIndex();
            QKeyEvent down(QEvent::KeyPress, Qt::Key_Down, Qt::NoModifier);
            if (target) QCoreApplication::sendEvent(target, &down);
            QCoreApplication::processEvents();
            if (!box->hasFocus() || !popup || popup->currentIndex().row() != 0)
                std::printf("  Down in the history list: focus %d, shown %d, row %d\n", box->hasFocus(), popup && popup->isVisible(), popup ? popup->currentIndex().row() : -2);
            check(popup && popup->isVisible() && popup->currentIndex().row() == 0 && view->currentIndex() == resultBefore && box->hasFocus(),
                  "and Down goes to the list's first search, not to the results");
        }
        // A press on the arrow while the list is open closes it first, and the click does not open it again; the next does.
        {
            QToolButton *button = nullptr;
            for (QToolButton *b : box->findChildren<QToolButton *>())
                if (b->defaultAction() == window.searchHistoryArrow()) button = b;
            const auto click = [&] {
                const QPointF at = button->rect().center();
                QMouseEvent press(QEvent::MouseButtonPress, at, button->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
                QCoreApplication::sendEvent(button, &press);
                QMouseEvent release(QEvent::MouseButtonRelease, at, button->mapToGlobal(at), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
                QCoreApplication::sendEvent(button, &release);
                QCoreApplication::processEvents();
            };
            if (popup) popup->hide();
            if (button) click();
            const bool closed = popup && !popup->isVisible();
            if (button) click();
            check(button && closed && popup->isVisible(), "a click on the history arrow closes the open list, and the next one opens it");
            // The second of two quick clicks is a double click, and it comes to the open list, beside which it is.
            if (button && popup->isVisible()) {
                const QPointF there = button->mapToGlobal(QPointF(button->rect().center()));
                QMouseEvent quick(QEvent::MouseButtonDblClick, popup->mapFromGlobal(there), there, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
                QCoreApplication::sendEvent(popup, &quick);
            }
            check(button && !popup->isVisible(), "and so does a quick second click close it");
        }
        if (popup) popup->hide();
        settle([&] { window.setQuery(QString()); });
    }
}

void section14(WindowTestContext &ctx) {
    [[maybe_unused]] const QString &socket = ctx.socket;
    [[maybe_unused]] QTemporaryDir &settingsDir = ctx.settingsDir;
    [[maybe_unused]] int &failures = ctx.failures;
    [[maybe_unused]] const auto &check = ctx.check;
    [[maybe_unused]] MainWindow &window = ctx.window;
    [[maybe_unused]] QString &error = ctx.error;
    [[maybe_unused]] const auto &settle = ctx.settle;
    [[maybe_unused]] QTableView *view = ctx.view;
    [[maybe_unused]] ResultModel *model = ctx.model;
    [[maybe_unused]] const int total = ctx.total;
    {
        // Options > Keyboard as E0 lists it: three hotkeys, a filter, the commands, and the shortcuts of the one chosen.
        Options start;
        start.hotkeyNewWindow = QStringLiteral("Ctrl+Alt+N");
        start.globalHotkey = QStringLiteral("Ctrl+Alt+S");
        start.hotkeyToggle = QStringLiteral("Ctrl+Alt+T");
        OptionsDialog dialog(start, socket);
        dialog.setCommands(window.commands());
        check(dialog.options().hotkeyNewWindow == start.hotkeyNewWindow && dialog.options().globalHotkey == start.globalHotkey && dialog.options().hotkeyToggle == start.hotkeyToggle,
              "the three hotkeys go through the Keyboard page");
        auto *filter = dialog.findChild<QLineEdit *>(QStringLiteral("keyFilter"));
        auto *list = dialog.findChild<QListWidget *>(QStringLiteral("keyList"));
        auto *shortcuts = dialog.findChild<QListWidget *>(QStringLiteral("shortcutList"));
        check(filter && list && shortcuts && list->count() == window.commands().size(), "every command is listed");
        QStringList words;
        for (int i = 0; i < list->count(); ++i) words << list->item(i)->text();
        check(words == [&] { QStringList s = words; std::sort(s.begin(), s.end(), [](const QString &a, const QString &b) { return a.compare(b, Qt::CaseInsensitive) < 0; }); return s; }() &&
                  words.contains(QStringLiteral("File | Close Tab")), "in E0's words and order");
        filter->setText(QStringLiteral("close tab"));
        check(list->count() >= 1 && list->count() < window.commands().size() && list->currentItem() && list->currentItem()->text().contains(QStringLiteral("Close Tab"), Qt::CaseInsensitive), "the filter narrows them");
        for (int i = 0; i < list->count(); ++i) if (list->item(i)->text() == QStringLiteral("File | Close Tab")) list->setCurrentRow(i);
        check(shortcuts->count() >= 1 && shortcuts->item(0)->text() == QStringLiteral("Ctrl+W (Global)"), "a command shows its shortcuts with where they work");
        QString title;
        bool shortcutBuddies = false;
        QTimer::singleShot(200, [&] {
            if (auto *d = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
                title = d->windowTitle();
                QStringList captions;
                bool buddies = true;
                for (QLabel *label : d->findChildren<QLabel *>()) {
                    captions << label->text();
                    buddies &= label->buddy() != nullptr;
                }
                shortcutBuddies = buddies && captions == QStringList({QStringLiteral("&Use shortcut in:"), QStringLiteral("Shortcut &key:"), QStringLiteral("Shortcut key &currently used by:")});
                d->reject();
            }
        });
        dialog.findChild<QPushButton *>(QStringLiteral("shortcutAdd"))->click();
        check(title == QStringLiteral("Add Keyboard Shortcut"), "Add... opens the Add Keyboard Shortcut form");
        check(shortcutBuddies, "the shortcut form keeps native Alt+U/K/C focus targets");
        dialog.findChild<QPushButton *>(QStringLiteral("shortcutRemove"))->click();
        check(!dialog.options().shortcuts.value(QStringLiteral("File/Close Tab")).contains(QStringLiteral("Ctrl+W")) && shortcuts->count() == 1, "Remove takes the shortcut off");
        filter->clear();
    }
}

void section15(WindowTestContext &ctx) {
    [[maybe_unused]] const QString &socket = ctx.socket;
    [[maybe_unused]] QTemporaryDir &settingsDir = ctx.settingsDir;
    [[maybe_unused]] int &failures = ctx.failures;
    [[maybe_unused]] const auto &check = ctx.check;
    [[maybe_unused]] MainWindow &window = ctx.window;
    [[maybe_unused]] QString &error = ctx.error;
    [[maybe_unused]] const auto &settle = ctx.settle;
    [[maybe_unused]] QTableView *view = ctx.view;
    [[maybe_unused]] ResultModel *model = ctx.model;
    [[maybe_unused]] const int total = ctx.total;
    {
        // Options > Indexes and its pages in E0's layout: the service's state, and the actions that exist.
        QTemporaryDir area;
        QFile conf(area.filePath(QStringLiteral("everywhered.conf")));
        check(conf.open(QIODevice::WriteOnly), "a configuration file to read");
        conf.write("# comment\nexclude-folder = /skip\nexclude-folder=/other # why\nexclude-folder = /C#\nexclude-files = *.log;Thumbs.db\ninclude-only-files = *.txt\nexclude-hidden = yes\nseconds = 7\n");
        conf.close();
        const IndexPages::ExcludeSettings ex = IndexPages::readExcludeSettings(conf.fileName());
        check(ex.readable && ex.hidden && ex.folders == QStringList({QStringLiteral("/skip"), QStringLiteral("/other"), QStringLiteral("/C#")}) && ex.excludeFiles == QStringLiteral("*.log;Thumbs.db") && ex.includeOnlyFiles == QStringLiteral("*.txt"),
              "the Exclude page reads the service's exclude settings");
        check(!IndexPages::readExcludeSettings(area.filePath(QStringLiteral("none.conf"))).readable, "and says when it cannot");
        check(!IndexPages::mountedVolumes(QString()).isEmpty() && IndexPages::mountedVolumes(QStringLiteral("refs")).isEmpty(), "the Folders page lists the mounted file systems");
        {
            // Remember last search sits under Focus search on activate, is off by default, and is the Home search choice.
            auto boxOf = [](OptionsDialog &d) {
                QCheckBox *found = nullptr;
                for (QCheckBox *b : d.findChildren<QCheckBox *>()) if (QString(b->text()).remove(QLatin1Char('&')) == QLatin1String("Remember last search")) found = b;
                return found;
            };
            OptionsDialog off(Options(), socket);
            QCheckBox *titleOption = nullptr;
            for (QCheckBox *b : off.findChildren<QCheckBox *>()) if (QString(b->text()).remove(QLatin1Char('&')) == QLatin1String("Menu bar in the title bar (experimental)")) titleOption = b;
            check(!Options().menuBarInTitleBar && titleOption && !titleOption->isChecked() && !off.options().menuBarInTitleBar, "Options > Appearance has Menu bar in the title bar (experimental), off by default");
            QCheckBox *remember = boxOf(off);
            QCheckBox *activate = nullptr;
            for (QCheckBox *b : off.findChildren<QCheckBox *>()) if (QString(b->text()).remove(QLatin1Char('&')) == QLatin1String("Focus search on activate")) activate = b;
            const auto *form = remember && activate ? qobject_cast<QFormLayout *>(remember->parentWidget()->layout()) : nullptr;
            check(remember && !remember->isChecked() && !off.options().homeSearchLast, "Remember last search is off by default");
            check(form && form->rowCount() > 1 && [&] {
                for (int row = 0; row + 1 < form->rowCount(); ++row)
                    if (form->itemAt(row, QFormLayout::SpanningRole) && form->itemAt(row, QFormLayout::SpanningRole)->widget() == activate)
                        return form->itemAt(row + 1, QFormLayout::SpanningRole) && form->itemAt(row + 1, QFormLayout::SpanningRole)->widget() == remember;
                return false;
            }(), "and sits directly under Focus search on activate");
            remember->setChecked(true);
            auto *mode = off.findChild<QComboBox *>(QStringLiteral("homeSearchMode"));
            check(off.options().homeSearchLast && mode && mode->currentIndex() == 0, "checking it chooses (Use last value) for the Home search");
            mode->setCurrentIndex(1);
            check(!remember->isChecked() && !off.options().homeSearchLast, "and choosing a custom Home search unchecks it");
            Options saved;
            saved.homeSearchLast = true;
            OptionsDialog on(saved, socket);
            check(boxOf(on) && boxOf(on)->isChecked() && on.options().homeSearchLast, "a saved choice shows checked");
            check(remember->property("canonicalTooltip").toBool() && remember->toolTip() == QStringLiteral("A new window and a new tab start with the last search."),
                  "its tooltip goes through the canonical tooltip controller, which wraps the lines, and has no Off: sentence");
        }
        OptionsDialog dialog(Options(), socket);
        int rebuilds = 0, editors = 0;
        dialog.showPage(10);
        QWidget *root = dialog.findChild<QStackedWidget *>()->currentWidget();
        const QList<int> fastIds = {1195, 1197, 1199, 1201, 1203, 1206};
        int unavailableFast = 0;
        QCheckBox *journalEnabled = nullptr, *createdFast = nullptr, *accessedFast = nullptr, *attributesFast = nullptr;
        QLineEdit *journalSize = nullptr;
        for (QWidget *widget : root->findChildren<QWidget *>()) {
            const int id = widget->property("canonicalTooltipSourceId").toInt();
            if (auto *box = qobject_cast<QCheckBox *>(widget)) {
                // Chosen here: without a fast-sort line size and date modified on Windows, all of them for the Linux service.
                const bool editable = WindowsStandalone::enabled || !QStandardPaths::findExecutable(QStringLiteral("pkexec")).isEmpty();
                if (fastIds.contains(id) && box->isChecked() == (!WindowsStandalone::enabled || box->objectName() == QLatin1String("fast:size") || box->objectName() == QLatin1String("fast:date-modified")) && box->isEnabled() == editable) ++unavailableFast;
                if (id == 1539) journalEnabled = box;
                if (id == 1197) createdFast = box;
                if (id == 1201) accessedFast = box;
                if (id == 1203) attributesFast = box;
            }
            if (id == 1541) journalSize = qobject_cast<QLineEdit *>(widget);
        }
        check(unavailableFast == 6, "Indexes shows the six fast sorts, chosen here: size and date modified at first on Windows, all kept by the Linux service");
        // On Windows the journal is the window's backend's; on Linux the service's, which an administrator may set.
        const bool journalEditable = WindowsStandalone::enabled || !QStandardPaths::findExecutable(QStringLiteral("pkexec")).isEmpty();
        check(journalEnabled && journalEnabled->isChecked() && journalEnabled->isEnabled() == journalEditable && journalSize &&
                  journalSize->isEnabled() == journalEditable && journalSize->text() == QStringLiteral("65536"),
              "Indexes shows the journal and its 64 MB limit, which can be changed on Windows and by an administrator on Linux");
        check(createdFast && accessedFast && attributesFast && QKeySequence::mnemonic(createdFast->text()).isEmpty() &&
                  QKeySequence::mnemonic(accessedFast->text()).isEmpty() && QKeySequence::mnemonic(attributesFast->text()) == QKeySequence(Qt::ALT | Qt::Key_U),
                  "the missing fast-sort controls retain native declared and absent access letters");
        QObject::connect(&dialog, &OptionsDialog::rebuildRequested, [&] { ++rebuilds; });
        QObject::connect(&dialog, &OptionsDialog::fileListEditorRequested, [&] { ++editors; });
        for (QPushButton *b : dialog.findChildren<QPushButton *>()) {
            const QString text = QString(b->text()).remove(QLatin1Char('&'));
            if ((text == QLatin1String("Force Rebuild") || text == QLatin1String("Rescan All Now") ||
                 text == QLatin1String("Rescan Current Index") || text == QLatin1String("File List Editor")) && b->isEnabled()) b->click();
        }
        check(rebuilds >= 2 && editors == 1, "Force Rebuild, Rescan All Now and File List Editor ask the window");
        QStringList disabled;
        for (QPushButton *b : dialog.findChildren<QPushButton *>()) {
            const QString text = QString(b->text()).remove(QLatin1Char('&'));
            if ((text == QLatin1String("Add Folder...") || text == QLatin1String("Add Filter...") || text == QLatin1String("Add Custom...")) && !b->isEnabled()) disabled << text;
        }
#ifdef Q_OS_WIN
        {
            // On Windows every Add Folder and Add Filter is the backend's own settings now (Exclude, Folders, Network
            // Indexes), so they work; the Exclude page's are counted.
            QWidget *excludePage = dialog.findChild<QWidget *>(QStringLiteral("excludePage"));
            int fixed = 0, editable = 0;
            for (QPushButton *b : dialog.findChildren<QPushButton *>()) {
                const QString text = QString(b->text()).remove(QLatin1Char('&'));
                if (text != QLatin1String("Add Folder...") && text != QLatin1String("Add Filter...")) continue;
                if (excludePage && excludePage->isAncestorOf(b)) editable += b->isEnabled();
                else fixed += !b->isEnabled();
            }
            check(fixed == 0 && editable == 2, "the Exclude page's Add Folder and Add Filter work, and no Add Folder is left disabled");
        }
        {
            // Everything's window messages: the window answers a version call, a second one cannot take its name, and stopping removes it.
            const QString instance = QStringLiteral("everywhere-test-%1").arg(QCoreApplication::applicationPid());
            EverythingIpc first(socket), second(socket);
            QString ipcError;
            check(first.start(instance, &ipcError), "the Everything window starts under a free name");
            check(EverythingIpc::askWindow(instance, 0) == 1 && EverythingIpc::askWindow(instance, 1) == 4, "it answers the version calls");
            ipcError.clear();
            // The name is this program's own, so the refusal is quiet: a new window does not warn about its first one.
            check(!second.start(instance, &ipcError) && ipcError.isEmpty(), "a second window will not take a name that is in use");
            first.stop();
            check(EverythingIpc::askWindow(instance, 0) == -1, "stopping it removes the window");
            // The sign-in entry, written under a scratch key rather than the user's Run key.
            const QString scratchName = QStringLiteral("Software\\EverywhereWindowTest%1").arg(QCoreApplication::applicationPid());
            const QString scratchKey = QStringLiteral("HKEY_CURRENT_USER\\") + scratchName;
            const QString command = Behavior::signInCommand(QStringLiteral("C:/Program Files/Everywhere/everywhere.exe"));
            const bool written = Behavior::setRunEntry(scratchKey, QStringLiteral("Everywhere"), command, true);
            const QString stored = QSettings(scratchKey, QSettings::NativeFormat).value(QStringLiteral("Everywhere")).toString();
            const bool removed = Behavior::setRunEntry(scratchKey, QStringLiteral("Everywhere"), command, false);
            const bool gone = !QSettings(scratchKey, QSettings::NativeFormat).contains(QStringLiteral("Everywhere"));
            EverythingIpc::removeUserKey(scratchName);
            check(command == QStringLiteral("\"C:\\Program Files\\Everywhere\\everywhere.exe\" --startup") && written && stored == command && removed && gone,
                  "the sign-in entry holds the quoted command with --startup and can be removed");
        }
        OptionsDialog volumeOptions(Options(), QStringLiteral("everywhere-standalone-volume-test"));
        QString chosenRoot;
        QObject::connect(&volumeOptions, &OptionsDialog::indexVolumeRequested, [&](const QString &root) { chosenRoot = root; });
        for (int page : {14, 15}) {
            volumeOptions.showPage(page);
            auto *current = volumeOptions.findChild<QStackedWidget *>()->currentWidget();
            auto *list = current->findChild<QListWidget *>();
            QPushButton *select = nullptr;
            for (auto *button : current->findChildren<QPushButton *>())
                if (button->text() == QLatin1String("&Index Selected Volume")) select = button;
            QStringList expectedRoots, shownRoots;
            for (const QStorageInfo &volume : QStorageInfo::mountedVolumes()) {
                if (!volume.device().startsWith(R"(\\?\Volume{)")) continue;
                const auto type = volume.fileSystemType().toLower();
                const bool expected = page == 14 ? type == "fat" || type == "fat32" || type == "exfat" : type == "ntfs";
                if (expected && volume.isValid() && volume.isReady()) expectedRoots << volume.rootPath();
            }
            if (list) for (int row = 0; row < list->count(); ++row)
                shownRoots << list->item(row)->data(Qt::UserRole).toString();
            check(list && select && !select->isEnabled() && shownRoots == expectedRoots,
                  "Windows Options lists the ready volumes for each filesystem and requires a selection");
            if (list && list->count() > 0 && select) {
                list->setCurrentRow(0);
                select->click();
                check(chosenRoot == shownRoots.first(), "Windows Options requests indexing of the selected root");
            }
            if (page == 15) {
                auto *journal = current->findChild<QCheckBox *>(QStringLiteral("usnEnable:ntfs"));
                check(journal && journal->text().contains(QLatin1String("USN Journal")) && current->findChild<QSpinBox *>(QStringLiteral("usnMax:ntfs")) &&
                          current->findChild<QSpinBox *>(QStringLiteral("usnDelta:ntfs")) && current->findChild<QCheckBox *>(QStringLiteral("usnRecent:ntfs")),
                      "Windows NTFS Options has the USN journal's settings for the selected volume");
            }
        }
#else
        // The Exclude page is editable (through polkit, #113) when pkexec is there; the other pages' lists are the
        // service's own and stay disabled.
        QWidget *excludePage = dialog.findChild<QWidget *>(QStringLiteral("excludePage"));
        int otherDisabled = 0, excludeEnabled = 0;
        for (QPushButton *b : dialog.findChildren<QPushButton *>()) {
            const QString text = QString(b->text()).remove(QLatin1Char('&'));
            if (text != QLatin1String("Add Folder...") && text != QLatin1String("Add Filter...")) continue;
            if (excludePage && excludePage->isAncestorOf(b)) excludeEnabled += b->isEnabled();
            else otherDisabled += !b->isEnabled();
        }
        const bool polkit = !QStandardPaths::findExecutable(QStringLiteral("pkexec")).isEmpty();
        check(otherDisabled >= 1 && (excludeEnabled == 2) == polkit, "what the window cannot change is disabled");
        for (int page : {14, 15, 16, 17}) {
            dialog.showPage(page);
            QWidget *current = dialog.findChild<QStackedWidget *>()->currentWidget();
            QStringList labels, radios, boxes;
            bool disabledBuddy = false;
            for (QLabel *label : current->findChildren<QLabel *>()) {
                labels << label->text();
                if (label->text().startsWith(QLatin1String("Inclu"))) disabledBuddy = label->buddy() && !label->buddy()->isEnabled();
            }
            for (QRadioButton *radio : current->findChildren<QRadioButton *>()) radios << radio->text();
            for (QCheckBox *box : current->findChildren<QCheckBox *>()) boxes << box->text();
            check(labels.contains(page == 15 || page == 16 ? QStringLiteral("Include &only:") : QStringLiteral("Inclu&de only:")) && disabledBuddy &&
                      ((page == 15 || page == 16) || radios.contains(QStringLiteral("Never re&scan"))) && (page != 17 || boxes.contains(QStringLiteral("&Fast rescan"))),
                  "volume pages preserve native disabled Include only and rescan access letters");
        }
#endif
    }
}

void section16(WindowTestContext &ctx) {
    [[maybe_unused]] const QString &socket = ctx.socket;
    [[maybe_unused]] QTemporaryDir &settingsDir = ctx.settingsDir;
    [[maybe_unused]] int &failures = ctx.failures;
    [[maybe_unused]] const auto &check = ctx.check;
    [[maybe_unused]] MainWindow &window = ctx.window;
    [[maybe_unused]] QString &error = ctx.error;
    [[maybe_unused]] const auto &settle = ctx.settle;
    [[maybe_unused]] QTableView *view = ctx.view;
    [[maybe_unused]] ResultModel *model = ctx.model;
    [[maybe_unused]] const int total = ctx.total;
    {
        // Linux filesystem pages stage the same CLI assignments without changing user or system settings.
        IndexPages::FilesystemSettings settings;
        for (const QString &kind : {QStringLiteral("btrfs"), QStringLiteral("ext4"), QStringLiteral("xfs"), QStringLiteral("zfs")})
            settings.values.insert(kind, QJsonObject{{QStringLiteral("include"), true}, {QStringLiteral("monitor"), true}, {QStringLiteral("scan-method"), QStringLiteral("auto")}, {QStringLiteral("rescan-seconds"), kind == QLatin1String("zfs") ? 300 : 0}});
        settings.values.insert(QStringLiteral("volumes"), QJsonObject{{QStringLiteral("/fixture/pool"), QJsonObject{{QStringLiteral("monitor"), false}, {QStringLiteral("rescan-seconds"), 7}}}});
        settings.mounts.insert(QStringLiteral("zfs"), {QStringLiteral("/fixture/pool"), QStringLiteral("/fixture/child")});
        QWidget host;
        QStringList rescanned;
        IndexPages::Actions actions; actions.rescanMount = [&](const QString &point) { rescanned << point; };
        QWidget *page = IndexPages::linuxFilesystem(QStringLiteral("zfs"), actions, settings); page->setParent(&host);
        auto *volumes = page->findChild<QListWidget *>(QStringLiteral("filesystemVolumes-zfs"));
        auto *include = page->findChild<QComboBox *>(QStringLiteral("volumeInclude"));
        auto *monitor = page->findChild<QComboBox *>(QStringLiteral("volumeMonitor"));
        auto *seconds = page->findChild<QSpinBox *>(QStringLiteral("volumeSeconds"));
        check(IndexPages::filesystemChanges(&host).isEmpty() && volumes && volumes->count() == 2 && monitor && monitor->currentData().toString() == QLatin1String("false") && seconds && seconds->value() == 7,
              "filesystem pages load defaults, mount inventory and explicit overrides without staging changes");
        include->setCurrentIndex(include->findData(QStringLiteral("false"))); seconds->setValue(19);
        check(IndexPages::filesystemChanges(&host).contains(QStringLiteral("volume:/fixture/pool:include=false")) && IndexPages::filesystemChanges(&host).contains(QStringLiteral("volume:/fixture/pool:rescan-seconds=19")),
              "per-volume controls produce the administrator CLI's exact assignments");
        const QStringList pendingBeforeRefresh = IndexPages::filesystemChanges(&host);
        IndexPages::refreshFilesystemVolumes(&host);
        check(IndexPages::filesystemChanges(&host) == pendingBeforeRefresh && seconds->value() == 19,
              "refreshing volumes after a restart preserves staged edits");
        volumes->setCurrentRow(1); monitor->setCurrentIndex(monitor->findData(QStringLiteral("false"))); volumes->setCurrentRow(0);
        check(include->currentData().toString() == QLatin1String("false") && seconds->value() == 19 && IndexPages::filesystemChanges(&host).contains(QStringLiteral("volume:/fixture/child:monitor=false")),
              "switching volumes preserves independent staged overrides");
        for (QPushButton *button : page->findChildren<QPushButton *>()) if (button->text() == QLatin1String("Rescan N&ow")) button->click();
        check(rescanned == QStringList{QStringLiteral("/fixture/pool")}, "Rescan Now targets the selected configured volume");
        IndexPages::acceptFilesystemChanges(&host);
        check(IndexPages::filesystemChanges(&host).isEmpty(), "successful application establishes a new filesystem baseline");
        bool rescanDisabled = false;
        for (QPushButton *button : page->findChildren<QPushButton *>()) if (button->text() == QLatin1String("Rescan N&ow")) rescanDisabled = !button->isEnabled();
        check(rescanDisabled, "an applied excluded volume cannot be rescanned");
        check(IndexPages::resetFilesystemPage(page) && IndexPages::filesystemChanges(&host).contains(QStringLiteral("volume:/fixture/pool:include=default")) &&
                  IndexPages::filesystemChanges(&host).contains(QStringLiteral("volume:/fixture/child:monitor=default")), "Restore Defaults clears overrides for the page's mounted volumes");
        IndexPages::FilesystemSettings unavailable; unavailable.error = QStringLiteral("unavailable");
        QWidget missingHost; QWidget *missing = IndexPages::linuxFilesystem(QStringLiteral("zfs"), actions, unavailable); missing->setParent(&missingHost);
        check(!missing->findChild<QCheckBox *>(QStringLiteral("filesystemInclude"))->isEnabled() && IndexPages::filesystemChanges(&missingHost).isEmpty(),
              "unreadable filesystem settings disable edits rather than substituting writable defaults");
        IndexPages::FilesystemSettings special = settings;
        special.mounts[QStringLiteral("zfs")] = {QStringLiteral("/fixture/a&volume")};
        QWidget specialHost;
        QWidget *specialPage = IndexPages::linuxFilesystem(QStringLiteral("zfs"), actions, special); specialPage->setParent(&specialHost);
        bool literalTitle = false;
        for (QGroupBox *group : specialPage->findChildren<QGroupBox *>()) if (group->title().startsWith(QLatin1String("Settings for /fixture/")))
            literalTitle = group->title().contains(QStringLiteral("a&&volume")) && QKeySequence::mnemonic(group->title()).isEmpty();
        specialPage->findChild<QComboBox *>(QStringLiteral("volumeMonitor"))->setCurrentIndex(2);
        check(literalTitle && IndexPages::filesystemChanges(&specialHost).contains(QStringLiteral("volume:/fixture/a&volume:monitor=false")),
              "mount ampersands stay literal in titles without becoming access keys or changing CLI paths");
        // Network Drives: a drive is indexed once it is named here, under the same administrator command.
        IndexPages::FilesystemSettings nets = settings;
        nets.mounts.insert(QStringLiteral("network"), {QStringLiteral("/mnt/nas"), QStringLiteral("/mnt/media")});
        nets.values.insert(QStringLiteral("volumes"), QJsonObject{{QStringLiteral("/mnt/media"), QJsonObject{{QStringLiteral("include"), true}, {QStringLiteral("rescan-seconds"), 7200}}},
                                                                 {QStringLiteral("/mnt/away"), QJsonObject{{QStringLiteral("include"), true}, {QStringLiteral("read-as"), QStringLiteral("alice")}}}});
        QWidget netHost; rescanned.clear();
        IndexPages::linuxNetwork(actions, nets)->setParent(&netHost);
        auto *drives = netHost.findChild<QListWidget *>(QStringLiteral("networkVolumes"));
        auto *named = netHost.findChild<QCheckBox *>(QStringLiteral("networkInclude"));
        auto *readAs = netHost.findChild<QLineEdit *>(QStringLiteral("networkReadAs"));
        auto *minutes = netHost.findChild<QSpinBox *>(QStringLiteral("networkMinutes"));
        auto press = [&](const char *text) { for (QPushButton *button : netHost.findChildren<QPushButton *>()) if (button->text() == QLatin1String(text)) button->click(); };
        const bool fresh = drives->count() == 3 && !named->isChecked() && readAs->text().isEmpty() && minutes->value() == 60 && IndexPages::filesystemChanges(&netHost).isEmpty();
        press("Rescan N&ow");
        drives->setCurrentRow(1);
        const bool kept = named->isChecked() && minutes->value() == 120; press("Rescan N&ow");
        drives->setCurrentRow(2);
        const bool away = named->isChecked() && readAs->text() == QLatin1String("alice"); press("Rescan N&ow");
        check(fresh && kept && away && rescanned == QStringList{QStringLiteral("/mnt/media")} && IndexPages::filesystemChanges(&netHost).isEmpty(),
              "Network Drives lists the drives mounted and those named before, left out until included, and rescans only one that is indexed");
        press("&Remove"); drives->setCurrentRow(0);
        named->setChecked(true); readAs->setText(QStringLiteral(" bob ")); minutes->setValue(15);
        check(IndexPages::filesystemChanges(&netHost) == QStringList({QStringLiteral("volume:/mnt/away:include=default"), QStringLiteral("volume:/mnt/away:read-as=default"),
                  QStringLiteral("volume:/mnt/nas:include=true"), QStringLiteral("volume:/mnt/nas:read-as=bob"), QStringLiteral("volume:/mnt/nas:rescan-seconds=900")}),
              "Network Drives stages including a drive, its account and its interval, and Remove takes a drive's settings out");
        IndexPages::acceptFilesystemChanges(&netHost);
        const bool applied_ = IndexPages::filesystemChanges(&netHost).isEmpty() && drives->count() == 2;
        IndexPages::resetFilesystemPage(&netHost);
        check(applied_ && IndexPages::filesystemChanges(&netHost).size() == 5 && !named->isChecked() && minutes->value() == 60,
              "applied Network Drives settings are the new baseline, and Restore Defaults leaves every drive out");
#ifdef Q_OS_LINUX
        bool authorize = false; int attempts = 0, applied = 0; QStringList requested;
        Options start;
        OptionsDialog dialog(start, QStringLiteral("/run/everywhere/everywhere.sock"), nullptr, [&](const QStringList &changes, QWidget *) { ++attempts; requested = changes; return authorize; });
        QObject::connect(&dialog, &OptionsDialog::applied, [&](const Options &) { ++applied; });
        dialog.showPage(28);
        QWidget *zfs = dialog.findChild<QStackedWidget *>()->currentWidget();
        auto *included = zfs->findChild<QCheckBox *>(QStringLiteral("filesystemInclude"));
        const bool before = included->isChecked(); included->setChecked(!before); QApplication::processEvents();
        int restarts = 0;
        QObject::connect(&dialog, &OptionsDialog::restartServiceRequested, [&] { ++restarts; });
        const QStringList pendingBeforeRestart = IndexPages::filesystemChanges(&dialog);
        const auto restartButtons = dialog.findChildren<QPushButton *>(QStringLiteral("restartService"));
        for (QPushButton *button : restartButtons) if (button->isEnabled()) button->click();
        check(restartButtons.size() == 5 && restarts == 5 && attempts == 0 && IndexPages::filesystemChanges(&dialog) == pendingBeforeRestart,
              "Indexes and every Linux filesystem page restart independently without applying pending settings");
        QPushButton *apply = nullptr; for (QPushButton *button : dialog.findChildren<QPushButton *>()) if (button->text() == QLatin1String("&Apply")) apply = button;
        check(apply && apply->isEnabled() && dialog.options() == start, "filesystem edits mark Apply dirty without entering user preferences");
        if (apply) apply->click();
        check(attempts == 1 && applied == 0 && apply && apply->isEnabled() && requested.contains(before ? QStringLiteral("zfs.include=false") : QStringLiteral("zfs.include=true")),
              "denied administrator application retains pending filesystem edits and blocks the settings commit");
        authorize = true; if (apply) apply->click();
        check(attempts == 2 && applied == 1 && apply && !apply->isEnabled(), "successful administrator application commits once and clears dirty state");
        included->setChecked(before); dialog.reject();
        check(attempts == 2, "Cancel never invokes the administrator command");
        OptionsDialog custom(start, QStringLiteral("/tmp/other-everywhere.sock"));
        custom.showPage(28);
        QWidget *customZfs = custom.findChild<QStackedWidget *>()->currentWidget();
        check(!customZfs->findChild<QCheckBox *>(QStringLiteral("filesystemInclude"))->isEnabled() && IndexPages::filesystemChanges(&custom).isEmpty(),
              "a custom service connection cannot change the system service's filesystem settings");
        bool restartDisabled = true;
        for (QPushButton *button : custom.findChildren<QPushButton *>(QStringLiteral("restartService"))) restartDisabled &= !button->isEnabled();
        check(restartDisabled, "a custom service connection cannot restart the system service");
#endif
    }
}

void section17(WindowTestContext &ctx) {
    [[maybe_unused]] const QString &socket = ctx.socket;
    [[maybe_unused]] QTemporaryDir &settingsDir = ctx.settingsDir;
    [[maybe_unused]] int &failures = ctx.failures;
    [[maybe_unused]] const auto &check = ctx.check;
    [[maybe_unused]] MainWindow &window = ctx.window;
    [[maybe_unused]] QString &error = ctx.error;
    [[maybe_unused]] const auto &settle = ctx.settle;
    [[maybe_unused]] QTableView *view = ctx.view;
    [[maybe_unused]] ResultModel *model = ctx.model;
    [[maybe_unused]] const int total = ctx.total;
    {
        // The commands E0 lists that E1 had no place for.
        QStringList ids;
        for (const CommandInfo &c : window.commands()) ids << c.id;
        bool all = true;
        const QStringList wanted = {QStringLiteral("Edit/Find and Select..."), QStringLiteral("File/Decrement Run Count"), QStringLiteral("File/Edit"), QStringLiteral("File/Increment Run Count"),
                                    QStringLiteral("File/Null"), QStringLiteral("File/Open Last Run"), QStringLiteral("File/Open Most Run"), QStringLiteral("File/Open New"), QStringLiteral("File/Print To"),
                                    QStringLiteral("File/Run As"), QStringLiteral("File/Set File List Slot 0"), QStringLiteral("File/Set File List Slot 9"), QStringLiteral("Index/Pause Property Indexing"),
                                    QStringLiteral("Index/Update Indexed Properties"), QStringLiteral("Result List/Add Columns..."), QStringLiteral("Result List/Focus Highest Run Count Result"),
                                    QStringLiteral("Result List/Focus Last Run Result"), QStringLiteral("Result List/Organize Columns..."), QStringLiteral("Result List/Toggle File List Filename Column"),
                                    QStringLiteral("Search Edit/Auto Complete Search"), QStringLiteral("Search Edit/Complete Word"), QStringLiteral("Search Edit/Paste literal space"),
                                    QStringLiteral("View/Sort By/File List Name"), QStringLiteral("Window/Next Window"), QStringLiteral("Window/Previous Window")};
        for (const QString &w : wanted) all &= ids.contains(w);
        check(all, "every command E0 has is in the list of commands");
        // Completing what is typed from the searches made before, and the literal space.
        window.setQuery(QStringLiteral("alphabet beta"));
        QMetaObject::invokeMethod(window.searchBox(), "returnPressed");
        window.setQuery(QStringLiteral("alp"));
        window.runCommand(QStringLiteral("Search Edit/Auto Complete Search"));
        check(window.searchText() == QStringLiteral("alphabet beta") && window.searchBox()->selectedText() == QStringLiteral("habet beta"), "Auto Complete Search finishes the search from the history");
        window.setQuery(QStringLiteral("zzz bet"));
        window.runCommand(QStringLiteral("Search Edit/Complete Word"));
        check(window.searchText() == QStringLiteral("zzz beta"), "Complete Word finishes the last word");
        window.setQuery(QStringLiteral("a"));
        window.searchBox()->setCursorPosition(1);
        window.runCommand(QStringLiteral("Search Edit/Paste literal space"));
        check(window.searchText() == QStringLiteral("a&sp:"), "Paste literal space puts the entity for a space in the search");
        window.setQuery(QString());
        // The File List Filename column.
        const bool had = window.shownColumns().contains(ResultModel::FileListFilename);
        window.runCommand(QStringLiteral("Result List/Toggle File List Filename Column"));
        const bool now = window.shownColumns().contains(ResultModel::FileListFilename);
        window.runCommand(QStringLiteral("Result List/Toggle File List Filename Column"));
        check(now != had && window.shownColumns().contains(ResultModel::FileListFilename) == had, "Toggle File List Filename Column shows and hides the column");
        // Run counts, against the live service, on a file that is put back as it was.
        window.setQuery(QStringLiteral("ext:toml"));
        settle([&] { window.runSearch(); });
        window.selectOnly(0);
        const ev::Row *first = window.model()->waitForRow(0);
        QString runError;
        auto countOf = [&](const QByteArray &path) {
            QList<RunHistoryDialog::Entry> list;
            RunHistoryDialog::load(socket, &list, &runError);
            for (const RunHistoryDialog::Entry &e : list)
                if (e.path == path) return static_cast<int>(e.count);
            return 0;
        };
        if (first) {
            const QByteArray path = first->path;
            const int before = countOf(path);
            window.runCommand(QStringLiteral("File/Increment Run Count"));
            const int up = countOf(path);
            window.runCommand(QStringLiteral("File/Decrement Run Count"));
            const int down = countOf(path);
            check(up == before + 1 && down == before, "Increment and Decrement Run Count change the count by one");
            // Right-click > Set Run Count...: the dialog takes a new count.
            QTimer::singleShot(300, [&] {
                if (auto *d = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
                    if (auto *spin = d->findChild<QSpinBox *>()) spin->setValue(before + 7);
                    view->selectionModel()->clearSelection();  // the file the dialog was opened for counts (#347)
                    d->accept();
                }
            });
            window.setRunCountDialog();
            check(countOf(path) == before + 7, "Set Run Count... sets the count that is entered");
            ev::Client::setRunCount(socket, path, static_cast<quint32>(before), &runError);
        }
        // Find and Select selects the results that contain the text.
        int expected = 0;
        for (int i = 0; i < window.model()->rowCount() && i < 20000; ++i)
            if (const ev::Row *r = window.model()->waitForRow(i); r && QString::fromUtf8(r->name()).contains(QStringLiteral("cargo"), Qt::CaseInsensitive)) ++expected;
        QTimer::singleShot(300, [&] {
            if (auto *d = qobject_cast<QInputDialog *>(QApplication::activeModalWidget())) {
                d->setTextValue(QStringLiteral("cargo"));
                d->accept();
            }
        });
        window.runCommand(QStringLiteral("Edit/Find and Select..."));
        check(expected > 0 && window.selectedCount() == expected, "Find and Select selects the results containing the text");
        window.setQuery(QString());
    }
}

void section18(WindowTestContext &ctx) {
    [[maybe_unused]] const QString &socket = ctx.socket;
    [[maybe_unused]] QTemporaryDir &settingsDir = ctx.settingsDir;
    [[maybe_unused]] int &failures = ctx.failures;
    [[maybe_unused]] const auto &check = ctx.check;
    [[maybe_unused]] MainWindow &window = ctx.window;
    [[maybe_unused]] QString &error = ctx.error;
    [[maybe_unused]] const auto &settle = ctx.settle;
    [[maybe_unused]] QTableView *view = ctx.view;
    [[maybe_unused]] ResultModel *model = ctx.model;
    [[maybe_unused]] const int total = ctx.total;
    {
        // Index > Rescan lists the mounted volumes, and one volume can be read again without the others.
        QMenu *rescanMenu = window.rescanMenu();
        QStringList before;
        for (QAction *a : rescanMenu->actions()) before << a->text();
        QMetaObject::invokeMethod(rescanMenu, "aboutToShow");
        QStringList shown;
        for (QAction *a : rescanMenu->actions()) shown << (a->isSeparator() ? QString() : a->text());
        if (WindowsStandalone::ownsSocket(socket)) {
            // The Windows backend rescans what it indexes as a whole: the menu has only Rescan All.
            check(before == QStringList({QStringLiteral("Rescan All")}) && shown == before, "Rescan lists the mounted volumes, a line, then Rescan All");
        } else
        check(before == QStringList({QStringLiteral("Rescan All")}) && shown.size() >= 3 && shown.last() == QStringLiteral("Rescan All") && shown[shown.size() - 2].isEmpty() &&
                  shown.first() == IndexPages::mountPoints().first(),
              "Rescan lists the mounted volumes, a line, then Rescan All");
        const QStringList points = IndexPages::mountPoints();
        const QString small = points.contains(QStringLiteral("/boot")) ? QStringLiteral("/boot") : QString();
        if (!small.isEmpty()) {
            ev::Client client(socket);
            quint64 entries = 0, version = 0;
            QString why;
            const bool known = client.status(&entries, &version, &why);
            QString error;
            const bool asked = ev::Client::rescanMount(socket, QFile::encodeName(small), &error);
            quint64 now = version;
            for (int i = 0; i < 600 && known && asked && now == version; ++i) {
                QThread::msleep(100);
                client.status(&entries, &now, &why);
            }
            check(known && asked && now != version, "the service reads that one mount again and swaps it in");
            QString refused;
            check(!ev::Client::rescanMount(socket, QByteArray("/no/such/mount"), &refused) && !refused.isEmpty(), "and refuses a mount it does not index");
        }
    }
}
