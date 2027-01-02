// The window test, part 5: the Options that change what the window does, each checked against the window with the option
// the other way.
#include <QProcessEnvironment>
#include <QProcess>
#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QDesktopServices>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QGuiApplication>
#include <QStyleHints>
#include <QHeaderView>
#include <QInputDialog>
#include <QLineEdit>
#include <QMessageBox>
#include <QMouseEvent>
#include <QSystemTrayIcon>
#include <QTableView>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrl>
#include <cstdio>

#include <QCheckBox>
#include <QListWidget>
#include <QPushButton>
#include <algorithm>
#include <functional>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

#include "appsettings.h"
#include "behavior.h"
#include "commandline.h"
#include "indexpages.h"
#include "look.h"
#include "mainwindow.h"
#include "optionsdialog.h"
#include "protocol.h"
#include "resultmodel.h"
#include "toolsdialogs.h"
#include "windowtest_p.h"

namespace {

// What the window asks the desktop to open, kept instead of opened.
class OpenedUrls : public QObject {
    Q_OBJECT
public:
    QList<QUrl> urls;
public slots:
    void open(const QUrl &url) { urls << url; }
};

void pause(int ms) {
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

}  // namespace

void section66(WindowTestContext &ctx) {
    [[maybe_unused]] const QString &socket = ctx.socket;
    [[maybe_unused]] const auto &check = ctx.check;
    [[maybe_unused]] MainWindow &window = ctx.window;
    [[maybe_unused]] const auto &settle = ctx.settle;
    [[maybe_unused]] QTableView *view = ctx.view;
    [[maybe_unused]] ResultModel *model = ctx.model;
    OpenedUrls opened;
    QDesktopServices::setUrlHandler(QStringLiteral("file"), &opened, "open");
    window.applyOptions(Options());
    window.show();
    window.setQuery(QStringLiteral("ext:toml"));
    settle([&] { window.runSearch(); });
    settle([&] { window.sortBy(ResultModel::Name); });
    const int toml = model->rowCount();
    const ev::Row *firstRow = model->waitForRow(0);
    const QByteArray firstPath = firstRow ? firstRow->path : QByteArray();
    const QString firstFile = firstRow ? ev::decodePath(firstRow->path) : QString(), firstFolder = firstRow ? ev::decodePath(firstRow->parent()) : QString();
    const QString firstName = firstRow ? QString::fromUtf8(firstRow->name()) : QString();
    check(toml > 1 && firstRow, "there are results to try the options on");
    if (toml <= 1 || !firstRow) {
        QDesktopServices::unsetUrlHandler(QStringLiteral("file"));
        return;
    }

    // Search delay: typing searches only once the delay has passed.
    {
        Options slow;
        slow.searchDelayMs = 1500;
        window.applyOptions(slow);
        window.searchBox()->setText(QStringLiteral("ext:rs"));  // as typed: setQuery runs no search of its own
        pause(500);
        const bool waited = model->rowCount() == toml && !model->isSearching();
        for (int i = 0; i < 300 && (model->rowCount() == toml || model->isSearching()); ++i) pause(100);
        const bool searched = model->rowCount() != toml;
        window.applyOptions(Options());
        window.searchBox()->setText(QStringLiteral("ext:toml"));
        // By default it starts within 600 ms; its answer may take longer on a busy computer.
        for (int i = 0; i < 6 && model->rowCount() != toml && !model->isSearching(); ++i) pause(100);
        const bool started = model->rowCount() == toml || model->isSearching();
        for (int i = 0; i < 300 && model->isSearching(); ++i) pause(100);
        const bool quick = started && model->rowCount() == toml;
        if (!waited || !searched || !quick) std::printf("  search delay: waited %d, searched %d, quick by default %d\n", waited, searched, quick);
        check(waited && searched && quick, "a search waits the Search delay after typing");
        settle([&] { window.runSearch(); });
    }

    // Select search on mouse click: a click into the search box from elsewhere takes all of its text.
    {
        auto clickSearch = [&](bool selectOnClick) {
            Options o;
            o.selectSearchOnClick = selectOnClick;
            window.applyOptions(o);
            window.activateWindow();
            view->setFocus();
            QCoreApplication::processEvents();
            QLineEdit *box = window.searchBox();
            box->deselect();
            const QPointF at(box->width() / 2, box->height() / 2);
            for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
                QMouseEvent event(type, at, box->mapToGlobal(at), Qt::LeftButton, type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
                QCoreApplication::sendEvent(box, &event);
            }
            QCoreApplication::processEvents();
            return box->selectedText();
        };
        const QString on = clickSearch(true), off = clickSearch(false);
        if (on != QStringLiteral("ext:toml") || !off.isEmpty()) std::printf("  select on click: on '%s', off '%s'\n", qPrintable(on), qPrintable(off));
        check(on == QStringLiteral("ext:toml") && off.isEmpty(), "Select search on mouse click selects the search when the box is clicked into");
        window.applyOptions(Options());
    }

    // Focus search on activate: the search box takes the focus when the window comes back to the front.
    {
        auto activate = [&](bool focusSearch) {
            Options o;
            o.focusSearchOnActivate = focusSearch;
            window.applyOptions(o);
            view->setFocus();
            QEvent event(QEvent::WindowActivate);
            QCoreApplication::sendEvent(&window, &event);
            return window.focusWidget();
        };
        const QWidget *on = activate(true), *off = activate(false);
        check(on == window.searchBox() && off == view, "Focus search on activate puts the focus in the search box when the window is activated");
        window.applyOptions(Options());
    }

    // Close window on execute: opening an item closes the window (which stays in the background).
    {
        auto openFirst = [&](bool closeOnOpen) {
            Options o;
            o.closeWindowOnOpen = closeOnOpen;
            o.runInBackground = true;
            o.keepRunHistory = false;
            o.homeSearchLast = true;  // the search the next checks use stays when the window closes
            window.applyOptions(o);
            window.show();
            QCoreApplication::processEvents();
            window.selectOnly(0);
            opened.urls.clear();
            const bool ran = window.runCommand(QStringLiteral("File/Open"));
            QCoreApplication::processEvents();
            return ran && opened.urls == QList<QUrl>({QUrl::fromLocalFile(firstFile)}) ? (window.isVisible() ? 1 : 0) : -1;
        };
        const int closing = openFirst(true), staying = openFirst(false);
        window.show();
        if (closing != 0 || staying != 1) std::printf("  close on execute: with %d, without %d (1 shown, 0 closed, -1 not opened)\n", closing, staying);
        check(closing == 0 && staying == 1, "Close window on execute closes the window after an item is opened");
        window.applyOptions(Options());
    }

    // Run history: opening an item counts a run only when it is on.
    {
        QString runError;
        auto countOf = [&] {
            QList<RunHistoryDialog::Entry> list;
            RunHistoryDialog::load(socket, &list, &runError);
            for (const RunHistoryDialog::Entry &e : list)
                if (e.path == firstPath) return static_cast<int>(e.count);
            return 0;
        };
        auto openCounting = [&](bool remember) {
            Options o;
            o.keepRunHistory = remember;
            window.applyOptions(o);
            const int before = countOf();
            // The list is the service's of now: a run of a row of the one before is not counted.
            for (int i = 0; i < 600 && (model->isSearching() || model->isUpdating() || !model->loadedRow(0) || model->loadedRow(0)->path != firstPath); ++i) pause(50);
            window.selectOnly(0);
            window.runCommand(QStringLiteral("File/Open"));
            for (int i = 0; i < (remember ? 600 : 20) && countOf() == before; ++i) pause(50);
            return countOf() - before;
        };
        const int before = countOf();
        const int off = openCounting(false), on = openCounting(true);
        ev::Client::setRunCount(socket, firstPath, static_cast<quint32>(before), &runError);
        if (off != 0 || on != 1) std::printf("  run history: %d run counted without, %d with (%s)\n", off, on, qPrintable(runError));
        check(off == 0 && on == 1, "Enable run history counts what is opened, and nothing without it");
        window.applyOptions(Options());
    }

    // Open path with double click in the path column: the folder opens instead of the file.
    {
        auto activatePath = [&](bool openPath) {
            Options o;
            o.openPathOnPathClick = openPath;
            o.keepRunHistory = false;
            window.applyOptions(o);
            window.selectOnly(0);
            opened.urls.clear();
            emit view->activated(model->index(0, ResultModel::Path));
            return opened.urls.value(0).toLocalFile();
        };
        const QString on = activatePath(true), off = activatePath(false);
        if (QDir::cleanPath(on) != QDir::cleanPath(firstFolder) || QDir::cleanPath(off) != QDir::cleanPath(firstFile))
            std::printf("  path column: with '%s', without '%s'\n", qPrintable(on), qPrintable(off));
        check(QDir::cleanPath(on) == QDir::cleanPath(firstFolder) && QDir::cleanPath(off) == QDir::cleanPath(firstFile),
              "Open path with double click in the path column opens the folder from the Path column");
        window.applyOptions(Options());
    }

    // Do not select the extension when renaming.
    {
        auto renameSelection = [&](bool selectExtension) {
            Options o;
            o.selectExtensionWhenRenaming = selectExtension;
            window.applyOptions(o);
            window.selectOnly(0);
            view->setCurrentIndex(model->index(0, ResultModel::Name));
            QString selected = QStringLiteral("(no dialog)");
            QTimer poll;
            QObject::connect(&poll, &QTimer::timeout, [&] {
                QDialog *dialog = nullptr;
                for (QWidget *w : QApplication::topLevelWidgets())
                    if (auto *d = qobject_cast<QDialog *>(w); d && d->isVisible()) dialog = d;
                if (!dialog) return;
                if (qobject_cast<QInputDialog *>(dialog)) {
                    if (auto *edit = dialog->findChild<QLineEdit *>()) selected = edit->selectedText();
                } else {
                    selected = QStringLiteral("(%1: %2)").arg(QString::fromLatin1(dialog->metaObject()->className()), dialog->windowTitle());
                }
                poll.stop();
                dialog->reject();
            });
            poll.start(50);
            if (!window.runCommand(QStringLiteral("File/Rename"))) selected = QStringLiteral("(no command)");
            poll.stop();
            return selected;
        };
        const QString plain = renameSelection(false), whole = renameSelection(true);
        const QString stem = firstName.left(firstName.lastIndexOf(QLatin1Char('.')));
        if (plain != stem || whole != firstName) std::printf("  rename: without the extension '%s', with it '%s'\n", qPrintable(plain), qPrintable(whole));
        check(plain == stem && whole == firstName, "Do not select extension when renaming selects only the name before the extension");
        window.applyOptions(Options());
    }

    // Sort date descending first.
    {
        auto firstOrder = [&](bool newestFirst) {
            Options o;
            o.dateNewestFirst = newestFirst;
            window.applyOptions(o);
            settle([&] { window.sortBy(ResultModel::Name); });
            settle([&] { window.sortBy(ResultModel::Modified); });
            return view->horizontalHeader()->sortIndicatorOrder();
        };
        const Qt::SortOrder newest = firstOrder(true), oldest = firstOrder(false);
        check(newest == Qt::DescendingOrder && oldest == Qt::AscendingOrder, "sorting by a date starts with the newest when asked to, the oldest otherwise");
        window.applyOptions(Options());
        settle([&] { window.sortBy(ResultModel::Name); });
    }

    // Highlighted search terms, KB sizes, full row select and automatic scrolling.
    {
        auto *names = dynamic_cast<Behavior::HighlightDelegate *>(view->itemDelegateForColumn(ResultModel::Name));
        Options plain;
        plain.highlightTerms = false;
        plain.autoScrollDrag = false;
        plain.fullRowSelect = false;
        window.applyOptions(plain);
        const bool noHighlight = names && !names->enabled(), noScroll = !view->hasAutoScroll();
        // A click in another column than Name selects nothing without full row select.
        auto clickPath = [&](int row) {
            view->clearSelection();
            QCoreApplication::processEvents();
            const QPoint at = view->visualRect(model->index(row, ResultModel::Path)).center();
            for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
                QMouseEvent event(type, QPointF(at), view->viewport()->mapToGlobal(QPointF(at)), Qt::LeftButton, type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
                QCoreApplication::sendEvent(view->viewport(), &event);
            }
            QCoreApplication::processEvents();
            for (const QModelIndex &index : view->selectionModel()->selectedIndexes())
                if (index.row() == row) return true;
            return false;
        };
        const bool pathAlone = clickPath(1);
        window.applyOptions(Options());
        const bool pathFull = clickPath(1);
        check(noHighlight && names && names->enabled(), "Show highlighted search terms turns the highlighting of the matched words on and off");
        check(noScroll && view->hasAutoScroll(), "Automatically scroll view scrolls the list while dragging past its edge only when on");
        if (pathAlone || !pathFull) std::printf("  full row select: a Path click selected %d without, %d with\n", pathAlone, pathFull);
        check(!pathAlone && pathFull, "Full row select lets a click anywhere in the row select it");
        check(ResultModel::formatSize(1536) == QStringLiteral("2 KB") && ResultModel::formatSize(1) == QStringLiteral("1 KB"), "the KB size format shows sizes in whole kilobytes, rounded up");
        window.selectOnly(0);
    }

    // Home: the matching rules and filter of a new tab, and the columns, view and index of a new window.
    {
        Options home;
        home.homeRules = {0, 1, 0, 0, 1, 0, 1, 0, 1};  // whole word, diacritics, suffix, ignore white-space
        home.homeFilterLast = false;
        home.homeFilter = QStringLiteral("Audio");
        window.applyOptions(home);
        settle([&] { window.newTab(); });
        const QString rules = window.optionsText();
        const QString filter = window.filterBox()->currentText();
        window.closeTab(window.currentTab());
        if (!rules.contains(QStringLiteral("Whole word")) || filter != QStringLiteral("Audio")) std::printf("  home: rules '%s', filter '%s'\n", qPrintable(rules), qPrintable(filter));
        check(rules.contains(QStringLiteral("Whole word")) && rules.contains(QStringLiteral("Diacritics")) && rules.contains(QStringLiteral("Suffix")) &&
                  rules.contains(QStringLiteral("Ignore white-space")) && !rules.contains(QStringLiteral("Prefix")),
              "a new tab matches whole words, diacritics, suffixes and ignores white-space as Home says");
        check(filter == QStringLiteral("Audio"), "a new tab starts with the Home filter");
        window.applyOptions(Options());

        QTemporaryDir lists;
        const QString list = lists.filePath(QStringLiteral("home.efu"));
        {
            QFile efu(list);
            if (efu.open(QIODevice::WriteOnly)) efu.write("Filename,Size\r\n\"C:\\home-list\\one.txt\",1\r\n");
        }
        auto newWindow = [&](const Options &o) {
            o.save();
            MainWindow *other = window.createWindow();
            pause(300);
            for (int i = 0; i < 300 && o.homeIndex == 1 && other->fileListPath().isEmpty(); ++i) pause(100);
            struct Seen {
                QList<int> columns;
                int thumbnail;
                QString fileList;
            } seen{other->shownColumns(), other->thumbnailSize(), other->fileListPath()};
            other->close();
            QCoreApplication::processEvents();
            return seen;
        };
        Options shaped;
        shaped.homeColumnsLast = false;
        shaped.homeColumns = {ResultModel::Name, ResultModel::Size};
        shaped.homeView = 128;
        shaped.homeIndex = 1;
        shaped.homeFileList = list;
        const auto withHome = newWindow(shaped);
        shaped.homeView = 0;
        shaped.homeIndex = 0;
        const auto details = newWindow(shaped);
        Options().save();
        if (!withHome.columns.contains(ResultModel::Size) || withHome.columns.contains(ResultModel::Path) || withHome.thumbnail != 128 || withHome.fileList != list || details.thumbnail != 0 ||
            !details.fileList.isEmpty())
            std::printf("  new window: %lld columns, path %d, thumbnails %d then %d, file list '%s' then '%s'\n", static_cast<long long>(withHome.columns.size()),
                        int(withHome.columns.contains(ResultModel::Path)), withHome.thumbnail, details.thumbnail, qPrintable(withHome.fileList), qPrintable(details.fileList));
        check(withHome.columns.contains(ResultModel::Name) && withHome.columns.contains(ResultModel::Size) && !withHome.columns.contains(ResultModel::Path),
              "a new window shows the Home columns");
        check(withHome.thumbnail == 128 && details.thumbnail == 0, "a new window shows thumbnails or details as Home says");
        check(withHome.fileList == list && details.fileList.isEmpty(), "a new window searches the Home index: a file list, or the database");
    }

    // Search history: remembered only when on, and forgotten after the days kept.
    {
        Options off;
        off.historyEnabled = false;
        window.applyOptions(off);
        window.setQuery(QStringLiteral("history-off-probe"));
        window.rememberSearch(false);
        window.applyOptions(Options());
        window.setQuery(QStringLiteral("history-on-probe"));
        window.rememberSearch(false);
        check(!window.history().contains(QStringLiteral("history-off-probe")) && window.history().contains(QStringLiteral("history-on-probe")),
              "Enable search history remembers searches, and nothing without it");
        const QStringList history = window.history();
        const SearchStats stats = window.searchStats();
        const qint64 now = QDateTime::currentSecsSinceEpoch();
        saveHistory({QStringLiteral("new-probe"), QStringLiteral("old-probe")});
        saveSearchStats({{QStringLiteral("new-probe"), {1, now}}, {QStringLiteral("old-probe"), {1, now - 100 * 86400}}});
        Options keep;
        keep.historyDaysOn = true;
        keep.historyDays = 30;
        keep.save();
        QStringList kept;
        {
            MainWindow other(socket);
            kept = other.history();
        }
        Options().save();
        saveHistory(history);
        saveSearchStats(stats);
        window.applyOptions(Options());
        check(kept.contains(QStringLiteral("new-probe")) && !kept.contains(QStringLiteral("old-probe")), "Keep search history forgets the searches made longer ago than its days");
        window.setQuery(QStringLiteral("ext:toml"));
        settle([&] { window.runSearch(); });
    }

    // Open searches in tabs: a launch with a search opens a tab of its own.
    {
        const int before = window.tabCount();
        CommandLine launch;
        launch.hasSearch = true;
        launch.search = QStringLiteral("ext:toml");
        Options tabs;
        tabs.openSearchesInTabs = true;
        window.applyOptions(tabs);
        settle([&] { window.takeRequest(launch); });
        const int withTabs = window.tabCount();
        while (window.tabCount() > before) window.closeTab(window.tabCount() - 1);
        window.applyOptions(Options());
        settle([&] { window.takeRequest(launch); });
        const int without = window.tabCount();
        while (window.tabCount() > before) window.closeTab(window.tabCount() - 1);
        check(withTabs == before + 1 && without == before, "Open searches in tabs opens a launch's search in a new tab");
    }

    // Run in background: closing the window leaves the program running; without it the last window ends it.
    {
        Options background;
        background.runInBackground = true;
        window.applyOptions(background);
        window.show();
        const bool closed = window.close();
        const bool stays = !closed && !window.isVisible() && !QApplication::quitOnLastWindowClosed();
        Options foreground;
        foreground.runInBackground = false;
        window.applyOptions(foreground);
        const bool ends = QApplication::quitOnLastWindowClosed();
        window.applyOptions(Options());
        window.show();
        check(stays && ends, "Run in background keeps the program running when its window is closed");
    }
    // As in Everything: closing the window to the tray starts it again (one tab, no search, the order of the Options)
    // with the search box ready for typing; History > Recently Closed Windows (Ctrl+Shift+N) brings the search and
    // order back in the same window; Remember last search keeps them instead.
    {
        Options background;
        background.runInBackground = true;
        window.applyOptions(background);
        window.show();
        window.setQuery(QStringLiteral("close-reset-one"));
        settle([&] { window.runSearch(); });
        window.newTab();
        window.setQuery(QStringLiteral("ext:rs"));
        settle([&] { window.sortBy(ResultModel::Size); });
        window.newTab();
        window.setQuery(QStringLiteral("close-reset-three"));
        settle([&] { window.runSearch(); });
        settle([&] { window.setCurrentTab(1); });
        const int sorted = window.sortColumn();
        window.selectOnly(2);
        const QString selectedName = model->index(2, ResultModel::Name).data().toString();
        window.view()->setFocus();
        window.close();
        const bool focused = window.focusWidget() == window.searchBox();
        // Shown again as the tray or a second launch shows it, after what was waiting has run.
        settle([&] { QCoreApplication::processEvents(); });
        settle([&] { window.takeRequest(CommandLine()); });
        const bool reset = window.tabCount() == 1 && window.query().isEmpty() && window.sortColumn() == background.sortColumn && sorted == ResultModel::Size;
        if (!reset) std::printf("  closed: %d tabs, search \"%s\", sort %d\n", window.tabCount(), qPrintable(window.query()), window.sortColumn());
        const int windows = int(QApplication::topLevelWidgets().size());
        settle([&] { window.runCommand(QStringLiteral("History/Restore Recently Closed Window")); });
        const bool back = window.tabCount() == 3 && window.query() == QStringLiteral("ext:rs") && window.sortColumn() == ResultModel::Size &&
                          int(QApplication::topLevelWidgets().size()) == windows;
        const bool row = !selectedName.isEmpty() && window.view()->selectionModel()->selectedRows().size() == 1 &&
                         window.view()->selectionModel()->isRowSelected(2, QModelIndex()) && model->index(2, ResultModel::Name).data().toString() == selectedName;
        window.setCurrentTab(0);
        const bool first = window.query() == QStringLiteral("close-reset-one");
        if (!back || !first) std::printf("  restored: %d tabs, search \"%s\", sort %d\n", window.tabCount(), qPrintable(window.query()), window.sortColumn());
        check(reset && focused, "closing the window to the tray leaves one tab with no search and the usual order, the search box focused");
        check(back && first, "and Restore Recently Closed Window brings its tabs, searches, order and the tab in front back in the same window");
        check(row, "and the row that was selected is selected again");
        background.homeSearchLast = true;
        window.applyOptions(background);
        window.close();
        const bool kept = window.tabCount() == 3 && window.query() == QStringLiteral("close-reset-one");
        check(kept, "with Remember last search the window keeps its tabs and search when closed");
        window.applyOptions(Options());
        window.show();
        while (window.tabCount() > 1) window.closeTab(window.tabCount() - 1);
        window.setQuery(QString());
        settle([&] { window.sortBy(ResultModel::Name); });
        settle([&] { window.runSearch(); });
    }

    // The tray icon: one click or two, the window or a new one.
    {
        auto otherWindows = [&] {
            QList<MainWindow *> out;
            for (QWidget *w : QApplication::topLevelWidgets())
                if (auto *m = qobject_cast<MainWindow *>(w); m && m != &window && m->isVisible()) out << m;
            return out;
        };
        auto clickTray = [&](bool singleClick, int reason) {
            Options o;
            o.singleClickTray = singleClick;
            window.applyOptions(o);
            window.hide();
            window.trayActivated(reason);
            QCoreApplication::processEvents();
            return window.isVisible();
        };
        const bool oneWithout = clickTray(false, QSystemTrayIcon::Trigger), twoWithout = clickTray(false, QSystemTrayIcon::DoubleClick),
                   oneWith = clickTray(true, QSystemTrayIcon::Trigger);
        check(!oneWithout && twoWithout && oneWith, "Single click tray opens the window with one click on the tray icon, two without it");
        const int before = static_cast<int>(otherWindows().size());
        Options fresh;
        fresh.newWindowFromTray = true;
        window.applyOptions(fresh);
        window.trayActivated(QSystemTrayIcon::Trigger);
        QCoreApplication::processEvents();
        const QList<MainWindow *> made = otherWindows();
        for (MainWindow *w : made) w->close();
        QCoreApplication::processEvents();
        check(made.size() == before + 1, "Create a new window from the system tray opens a window of its own from the tray icon");
        window.applyOptions(Options());
        window.show();
        if (QSystemTrayIcon::isSystemTrayAvailable()) {
            Options hidden;
            hidden.showTrayIcon = false;
            window.applyOptions(hidden);
            const bool gone = window.trayIcon() == nullptr;
            Options shown;
            shown.showTrayIcon = true;
            window.applyOptions(shown);
            check(gone && window.trayIcon() && window.trayIcon()->isVisible(), "Show tray icon puts the icon in the system tray, and takes it away");
            window.applyOptions(Options());
        } else {
            // The offscreen platform has no tray: a copy of the program, on the desktop's own platform, with settings of its
            // own, turns the icon on and off and says what the tray did.
            QTemporaryDir place;
            QProcess copy;
            QProcessEnvironment real = QProcessEnvironment::systemEnvironment();
            real.remove(QStringLiteral("QT_QPA_PLATFORM"));
            real.insert(QStringLiteral("XDG_CONFIG_HOME"), place.path());
            real.insert(QStringLiteral("XDG_DATA_HOME"), place.path());
            copy.setProcessEnvironment(real);
            if (real.contains(QStringLiteral("WAYLAND_DISPLAY")) || real.contains(QStringLiteral("DISPLAY"))) {
                copy.start(QCoreApplication::applicationFilePath(), {QStringLiteral("--dump-tray"), place.filePath(QStringLiteral("tray.txt"))});
                if (!copy.waitForFinished(30000)) copy.kill();
            }
            QFile out(place.filePath(QStringLiteral("tray.txt")));
            const QString said = out.open(QIODevice::ReadOnly) ? QString::fromUtf8(out.readAll()).trimmed() : QString();
            if (said.isEmpty() || said.startsWith(QLatin1String("available=0"))) {
                std::printf("  (no system tray here: Show tray icon was not checked)\n");
            } else {
                if (said != QStringLiteral("available=1 shown=1 gone=1")) std::printf("  tray: %s\n", qPrintable(said));
                check(said == QStringLiteral("available=1 shown=1 gone=1"), "Show tray icon puts the icon in the system tray, and takes it away");
            }
        }
    }

    // Fonts and colors: the font face of an item, and the Standard (light) theme.
    {
        Options look;
        look.colorScheme = Options::SchemeLight;
        look.look.insert(Look::key(QStringLiteral("light"), QStringLiteral("list"), QStringLiteral("font"), QStringLiteral("face")), QStringLiteral("Courier New|14"));
        window.applyOptions(look);
        check(view->font().family() == QStringLiteral("Courier New") && view->font().pointSize() == 14, "the font chosen for an item is that part's font and size");
        // Standard is the light scheme: the list takes the light colors of Fonts and Colors, Dark the dark ones. (The
        // offscreen test platform keeps one palette whatever the scheme, so the colors set here are what tells them apart.)
        Options themed;
        themed.look.insert(Look::key(QStringLiteral("light"), QStringLiteral("list"), QStringLiteral("normal"), QStringLiteral("bg")), QStringLiteral("#fafaf0"));
        themed.look.insert(Look::key(QStringLiteral("dark"), QStringLiteral("list"), QStringLiteral("normal"), QStringLiteral("bg")), QStringLiteral("#10100a"));
        themed.colorScheme = Options::SchemeLight;
        window.applyOptions(themed);
        const QString standardSheet = view->styleSheet();
        const auto standardScheme = QGuiApplication::styleHints()->colorScheme();
        themed.colorScheme = Options::SchemeDark;
        window.applyOptions(themed);
        const QString darkSheet = view->styleSheet();
        window.applyOptions(Options());
        check(standardSheet.contains(QStringLiteral("#fafaf0")) && !standardSheet.contains(QStringLiteral("#10100a")) && darkSheet.contains(QStringLiteral("#10100a")) &&
                  standardScheme != Qt::ColorScheme::Dark,
              "the Standard theme is the light scheme, with the light colors");
    }

#ifdef Q_OS_WIN
    // Options > Indexes > Exclude on Windows: saved in the backend's everywhered.conf (the test backend's own, under its
    // own LOCALAPPDATA, main.cpp), and the index read again without what it names; live changes meet the same rules.
    {
        const QString config = IndexPages::excludeConfigPath();
        const bool own = QDir::cleanPath(config).startsWith(QDir::cleanPath(QDir::tempPath()), Qt::CaseInsensitive) && QFile::exists(config);
        check(own, "the Exclude page uses the test backend's own config file");
        QTemporaryDir area(QDir::fromNativeSeparators(qEnvironmentVariable("EVERYWHERE_TEST_FOLDER", QDir::homePath())) + QStringLiteral("/exclude-test-XXXXXX"));
        const QString name = QFileInfo(area.path()).fileName();
        const QString base = area.path() + QLatin1Char('/') + name;
        // A file made with its attributes from the start, as the watch then sees it.
        auto make = [](const QString &path, DWORD attributes) {
            HANDLE h = CreateFileW(reinterpret_cast<const wchar_t *>(QDir::toNativeSeparators(path).utf16()), GENERIC_WRITE, 0, nullptr, CREATE_NEW, attributes, nullptr);
            if (h == INVALID_HANDLE_VALUE) return false;
            DWORD wrote = 0;
            const bool ok = WriteFile(h, "x", 1, &wrote, nullptr) && wrote == 1;
            CloseHandle(h);
            return ok;
        };
        // The names the window finds for the test's own name, searched again until `done` says they are as wanted.
        QStringList names;
        auto waitFor = [&](const std::function<bool(const QStringList &)> &done) {
            // A scan of whole drives takes over half a minute while other windows make theirs.
            for (int tries = 0; tries < 600; ++tries) {
                window.setQuery(name);
                settle([&] { window.runSearch(); });
                names.clear();
                for (int row = 0; row < model->rowCount(); ++row)
                    if (const ev::Row *r = model->waitForRow(row)) names << QString::fromUtf8(r->name());
                names.sort();
                if (done(names)) return true;
                pause(250);
            }
            std::printf("  exclude: found %s\n", qPrintable(names.join(QStringLiteral(", "))));
            return false;
        };
        auto apply = [&](const std::function<void(QWidget *)> &set) {
            window.showOptionsPage(22);
            // The one just shown: a closed one waits for deletion until the event loop comes round.
            OptionsDialog *dialog = nullptr;
            for (OptionsDialog *d : window.findChildren<OptionsDialog *>())
                if (d->isVisible()) dialog = d;
            QWidget *page = dialog ? dialog->findChild<QWidget *>(QStringLiteral("excludePage")) : nullptr;
            QPushButton *applyButton = nullptr;
            if (dialog)
                for (QPushButton *b : dialog->findChildren<QPushButton *>())
                    if (b->text() == QStringLiteral("&Apply")) applyButton = b;
            if (!page || !applyButton) {
                if (dialog) dialog->close();
                return false;
            }
            set(page);
            QCoreApplication::processEvents();
            const bool dirty = applyButton->isEnabled();
            applyButton->click();
            const bool saved = !applyButton->isEnabled();
            dialog->close();
            QCoreApplication::processEvents();
            return dirty && saved;
        };
        const QString n = name;
        const bool made = own && area.isValid() && QDir().mkdir(base + QStringLiteral("-skip")) && make(base + QStringLiteral("-keep.txt"), FILE_ATTRIBUTE_NORMAL) &&
                          make(base + QStringLiteral("-skip/") + n + QStringLiteral("-inside.txt"), FILE_ATTRIBUTE_NORMAL) && make(base + QStringLiteral("-noise.log"), FILE_ATTRIBUTE_NORMAL) &&
                          make(base + QStringLiteral("-veiled.txt"), FILE_ATTRIBUTE_HIDDEN) && make(base + QStringLiteral("-sys.txt"), FILE_ATTRIBUTE_SYSTEM);
        const QStringList all = {n, n + QStringLiteral("-inside.txt"), n + QStringLiteral("-keep.txt"), n + QStringLiteral("-noise.log"), n + QStringLiteral("-skip"), n + QStringLiteral("-sys.txt"), n + QStringLiteral("-veiled.txt")};
        const bool ready = made && waitFor([&](const QStringList &found) { return found == all; });
        check(ready, "the files to exclude are in the index");
        if (ready) {
            // Every rule at once; the folder in other letters.
            const bool applied = apply([&](QWidget *page) {
                page->findChild<QCheckBox *>(QStringLiteral("excludeHidden"))->setChecked(true);
                page->findChild<QCheckBox *>(QStringLiteral("excludeSystem"))->setChecked(true);
                page->findChild<QListWidget *>(QStringLiteral("excludeFolders"))->addItem(QDir::toNativeSeparators(base + QStringLiteral("-skip")).toUpper());
                page->findChild<QLineEdit *>(QStringLiteral("excludeFiles"))->setText(QStringLiteral("*.log"));
            });
            const IndexPages::ExcludeSettings saved = IndexPages::readExcludeSettings(config);
            // Read and closed at once: an open file cannot be replaced by the next Apply on Windows.
            const bool keptOther = [&] {
                QFile file(config);
                return file.open(QIODevice::ReadOnly) && file.readAll().contains("etp-port");
            }();
            check(applied && saved.hidden && saved.system && saved.folders.size() == 1 && saved.excludeFiles == QStringLiteral("*.log") && keptOther,
                  "Apply on the Exclude page saves the exclude lines and keeps the others");
            const bool rescanned = waitFor([&](const QStringList &found) { return found == QStringList({n, n + QStringLiteral("-keep.txt")}); });
            // What arrives later: kept, or kept out by each rule.
            const bool liveMade = make(base + QStringLiteral("-later.txt"), FILE_ATTRIBUTE_NORMAL) && make(base + QStringLiteral("-later.log"), FILE_ATTRIBUTE_NORMAL) &&
                                  make(base + QStringLiteral("-skip/") + n + QStringLiteral("-later2.txt"), FILE_ATTRIBUTE_NORMAL) &&
                                  make(base + QStringLiteral("-later-hidden.txt"), FILE_ATTRIBUTE_HIDDEN) && make(base + QStringLiteral("-later-sys.txt"), FILE_ATTRIBUTE_SYSTEM);
            const bool live = liveMade && waitFor([&](const QStringList &found) { return found.contains(n + QStringLiteral("-later.txt")); }) &&
                              names == QStringList({n, n + QStringLiteral("-keep.txt"), n + QStringLiteral("-later.txt")});
            const auto has = [&](const QString &suffix) { return names.contains(n + suffix); };
            check(rescanned && live && !has(QStringLiteral("-veiled.txt")) && !has(QStringLiteral("-later-hidden.txt")),
                  "Exclude hidden files and folders keeps files with the hidden attribute out of the index");
            check(rescanned && live && !has(QStringLiteral("-sys.txt")) && !has(QStringLiteral("-later-sys.txt")),
                  "Exclude system files and folders keeps files with the system attribute out of the index");
            check(rescanned && live && !has(QStringLiteral("-skip")) && !has(QStringLiteral("-inside.txt")) && !has(QStringLiteral("-later2.txt")),
                  "Exclude folders keeps a folder and what is in it out of the index, in any letters");
            check(rescanned && live && !has(QStringLiteral("-noise.log")) && !has(QStringLiteral("-later.log")),
                  "Exclude files keeps matching files out of the index");
            // Enable exclude list off: the folders and file patterns stay in the file but keep nothing out; hidden and
            // system still do.
            const bool listOff = apply([&](QWidget *page) { page->findChild<QCheckBox *>(QStringLiteral("excludeListEnabled"))->setChecked(false); });
            const IndexPages::ExcludeSettings offSaved = IndexPages::readExcludeSettings(config);
            const bool listBack = listOff && waitFor([&](const QStringList &found) {
                                      return found.contains(n + QStringLiteral("-inside.txt")) && found.contains(n + QStringLiteral("-noise.log"));
                                  });
            if (!listBack) std::printf("  exclude list off: %s\n", qPrintable(names.join(QLatin1Char(' '))));
            check(listBack && !offSaved.listEnabled && offSaved.folders.size() == 1 && offSaved.excludeFiles == QStringLiteral("*.log") && has(QStringLiteral("-skip")) &&
                      has(QStringLiteral("-later2.txt")) && has(QStringLiteral("-later.log")) && !has(QStringLiteral("-veiled.txt")) && !has(QStringLiteral("-sys.txt")),
                  "Enable exclude list off keeps the excluded folders and files in the index, and hidden and system still out");
            // Include only files: only matching files, and every folder.
            const bool onlyApplied = apply([&](QWidget *page) {
                page->findChild<QCheckBox *>(QStringLiteral("excludeListEnabled"))->setChecked(true);
                page->findChild<QCheckBox *>(QStringLiteral("excludeHidden"))->setChecked(false);
                page->findChild<QCheckBox *>(QStringLiteral("excludeSystem"))->setChecked(false);
                page->findChild<QListWidget *>(QStringLiteral("excludeFolders"))->clear();
                page->findChild<QLineEdit *>(QStringLiteral("excludeFiles"))->clear();
                page->findChild<QLineEdit *>(QStringLiteral("excludeIncludeFiles"))->setText(QStringLiteral("*.log"));
            });
            const QStringList logs = {n, n + QStringLiteral("-later.log"), n + QStringLiteral("-noise.log"), n + QStringLiteral("-skip")};
            check(onlyApplied && waitFor([&](const QStringList &found) { return found == logs; }), "Include only files keeps only matching files, and the folders, in the index");
            // Cleared, everything is back.
            const bool cleared = apply([&](QWidget *page) { page->findChild<QLineEdit *>(QStringLiteral("excludeIncludeFiles"))->clear(); });
            check(cleared && waitFor([&](const QStringList &found) { return found.size() == all.size() + 5; }) && IndexPages::readExcludeSettings(config).includeOnlyFiles.isEmpty(),
                  "with the Exclude page cleared, the next scan has everything again");
            // Result omissions moved to the exclude list: one file by its path, and one folder; the other files of that kind stay.
            window.setOmitting(true);
            saveOmissions({{Omission::FilePath, base + QStringLiteral("-keep.txt")}, {Omission::FolderPath, base + QStringLiteral("-skip")}, {Omission::Filter, QStringLiteral("size:>1tb"), Omission::Files}});
            QTimer answer;
            QObject::connect(&answer, &QTimer::timeout, [] { if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) box->button(QMessageBox::Yes)->click(); });
            answer.start(20);
            window.moveOmissionsToExcludes();
            answer.stop();
            const QList<Omission> left = loadOmissions();
            const bool moved = waitFor([&](const QStringList &found) { return !found.contains(n + QStringLiteral("-keep.txt")) && !found.contains(n + QStringLiteral("-inside.txt")) && !found.contains(n + QStringLiteral("-skip")) && found.contains(n + QStringLiteral("-later.txt")); });
            const IndexPages::ExcludeSettings after = IndexPages::readExcludeSettings(config);
            check(moved && left.size() == 1 && left[0].kind == Omission::Filter && after.folders.size() == 1 && after.excludeFiles.endsWith(QStringLiteral("-keep.txt")),
                  "Add Result Omissions to the Index Exclude List keeps the omitted file and folder out of the index, and leaves a search it cannot say");
            saveOmissions({});
            window.setOmitting(false);
            const bool again = apply([&](QWidget *page) {
                page->findChild<QListWidget *>(QStringLiteral("excludeFolders"))->clear();
                page->findChild<QLineEdit *>(QStringLiteral("excludeFiles"))->clear();
            });
            check(again && waitFor([&](const QStringList &found) { return found.size() == all.size() + 5; }), "and they are back once the exclude list is empty");
        }
        window.setQuery(QString());
        settle([&] { window.runSearch(); });
    }
#endif

    // Using Everything: an empty search lists everything, a click on a column header sorts by it, and the Search
    // menu's options apply to the next search.
    {
        window.applyOptions(Options());
        // (Other programs make files meanwhile: the two are asked again when they differ.)
        int everything = 0, filesAndFolders = -1;
        for (int i = 0; i < 5 && everything != filesAndFolders; ++i) {
            window.setQuery(QString());
            settle([&] { window.runSearch(); });
            everything = model->rowCount();
            window.setQuery(QStringLiteral("file: | folder:"));
            settle([&] { window.runSearch(); });
            filesAndFolders = model->rowCount();
        }
        if (everything != filesAndFolders) std::printf("  empty search: %d rows, every file and folder: %d\n", everything, filesAndFolders);
        check(everything > toml && everything == filesAndFolders, "an empty search lists every file and folder");

        window.setQuery(QStringLiteral("ext:toml"));
        settle([&] { window.runSearch(); });
        settle([&] { window.sortBy(ResultModel::Name); });
        settle([&] { emit view->horizontalHeader()->sectionClicked(ResultModel::Path); });
        auto paths = [&] {
            QStringList out;
            for (int i = 0; i < model->rowCount(); ++i)
                if (const ev::Row *row = model->waitForRow(i)) out << ev::decodePath(row->parent());
            return out;
        };
        const QStringList ascending = paths();
        const int pathColumn = window.sortColumn();
        settle([&] { emit view->horizontalHeader()->sectionClicked(ResultModel::Path); });
        const QStringList descending = paths();
        QStringList reversed = descending;
        std::reverse(reversed.begin(), reversed.end());
        // The folders in order: the first click puts them one way, the second the other way round.
        const bool sorted = ascending.size() == toml && ascending.first() != ascending.last() && ascending == reversed;
        if (pathColumn != ResultModel::Path || !sorted)
            std::printf("  header click: column %d, %lld rows, first %s, last %s\n", pathColumn, static_cast<long long>(ascending.size()),
                        qPrintable(ascending.value(0)), qPrintable(ascending.value(ascending.size() - 1)));
        check(pathColumn == ResultModel::Path && window.sortColumn() == ResultModel::Path && sorted,
              "a click on a column header sorts by it, and a second click reverses it");
        {
            QHeaderView *header = view->horizontalHeader();
            const auto twice = [&](int x) {
                const QPointF at(x, header->height() / 2);
                for (const auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease, QEvent::MouseButtonDblClick, QEvent::MouseButtonRelease}) {
                    QMouseEvent event(type, at, header->viewport()->mapToGlobal(at), Qt::LeftButton, type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
                    QApplication::sendEvent(header->viewport(), &event);
                }
            };
            const int left = header->sectionViewportPosition(ResultModel::Name), width = header->sectionSize(ResultModel::Name);
            settle([&] { window.sortBy(ResultModel::Path); });
            settle([&] { twice(left + width / 2); });
            const bool both = window.sortColumn() == ResultModel::Name && header->sortIndicatorOrder() == Qt::DescendingOrder;
            twice(left + width - 1);
            QCoreApplication::processEvents();
            check(both && window.sortColumn() == ResultModel::Name && header->sortIndicatorOrder() == Qt::DescendingOrder,
                  "a double click on a column header is two clicks, and on the line beside it none");
            header->resizeSection(ResultModel::Name, width);
            settle([&] { window.sortBy(ResultModel::Path); });
        }
        // With Shift, the second order: among files of one folder the largest first, then the smallest, and gone with a plain click.
        settle([&] { window.headerClicked(ResultModel::Extension, false); });
        settle([&] { window.headerClicked(ResultModel::Size, true); });
        const auto sizes = [&] {
            QList<quint64> out;
            for (int i = 0; i < model->rowCount(); ++i)
                if (const ev::Row *row = model->waitForRow(i)) out << row->size;
            return out;
        };
        const QList<quint64> large = sizes();
        settle([&] { window.headerClicked(ResultModel::Extension, true); });
        const bool kept = window.thenSort() == QList<QPair<int, bool>>{{ResultModel::Size, true}} && window.sortColumn() == ResultModel::Extension;
        settle([&] { window.headerClicked(ResultModel::Size, true); });
        const QList<quint64> small = sizes();
        check(large.size() == toml && large.first() > large.last() && std::is_sorted(large.rbegin(), large.rend()) && std::is_sorted(small.begin(), small.end()) && kept,
              "Shift and a click on another header sorts by it what the first leaves equal, a second one reverses that");
        settle([&] { window.headerClicked(ResultModel::Path, false); });
        check(window.thenSort().isEmpty() && window.sortColumn() == ResultModel::Path, "a plain click on a header ends the second sort");
        settle([&] { window.sortBy(ResultModel::Name); });
        window.setSortOrder(Qt::AscendingOrder);

        QString otherCase = firstName.toUpper();
        if (otherCase == firstName) otherCase = firstName.toLower();
        window.setQuery(QStringLiteral("\"%1\"").arg(otherCase));
        if (window.matchCaseAction()->isChecked()) settle([&] { window.matchCaseAction()->trigger(); });
        settle([&] { window.runSearch(); });
        const bool foundAnyCase = model->rowCount() > 0;
        settle([&] { window.matchCaseAction()->trigger(); });
        const bool caseOn = window.matchCaseAction()->isChecked(), noneWithCase = model->rowCount() == 0;
        settle([&] { window.matchCaseAction()->trigger(); });
        if (!foundAnyCase || !caseOn || !noneWithCase) std::printf("  Search > Match Case: found %d, on %d, none with case %d\n", foundAnyCase, caseOn, noneWithCase);
        check(foundAnyCase && caseOn && noneWithCase && model->rowCount() > 0, "Search > Match Case applies to the search at once, and off again");
    }

    // Run history: sorting by run count puts the most run first, from the counts the backend keeps.
    {
        window.setQuery(QStringLiteral("ext:toml"));
        settle([&] { window.runSearch(); });
        settle([&] { window.sortBy(ResultModel::Name); });
        const ev::Row *secondRow = model->waitForRow(1);
        const QByteArray secondPath = secondRow ? secondRow->path : QByteArray();
        QString runError;
        QList<RunHistoryDialog::Entry> before;
        RunHistoryDialog::load(socket, &before, &runError);
        auto countWas = [&](const QByteArray &path) {
            for (const RunHistoryDialog::Entry &e : before)
                if (e.path == path) return e.count;
            return quint32(0);
        };
        const quint32 firstWas = countWas(firstPath), secondWas = countWas(secondPath);
        const bool set = !secondPath.isEmpty() && ev::Client::setRunCount(socket, firstPath, 3, &runError) &&
                         ev::Client::setRunCount(socket, secondPath, 7, &runError);
        settle([&] { window.runSearch(); });
        settle([&] { window.sortBy(ResultModel::RunCount); });
        window.setSortOrder(Qt::DescendingOrder);
        settle([&] { window.runSearch(); });
        // The backend takes the new counts in a moment; search again until it has.
        auto isMostFirst = [&] {
            const ev::Row *top = model->waitForRow(0), *next = model->waitForRow(1);
            return top && next && top->path == secondPath && next->path == firstPath;
        };
        bool mostFirst = isMostFirst();
        for (int i = 0; i < 300 && set && !mostFirst; ++i) {
            pause(100);
            settle([&] { window.runSearch(); });
            mostFirst = isMostFirst();
        }
        if (!mostFirst)
            for (int i = 0; i < 3; ++i)
                if (const ev::Row *row = model->waitForRow(i)) std::printf("  row %d: %s\n", i, row->path.constData());
        if (!set || !mostFirst) std::printf("  run count sort: set %d, most run first %d (%s)\n", set, mostFirst, qPrintable(runError));
        check(set && mostFirst, "sorting by run count puts the most run first");
        ev::Client::setRunCount(socket, firstPath, firstWas, &runError);
        ev::Client::setRunCount(socket, secondPath, secondWas, &runError);
        settle([&] { window.sortBy(ResultModel::Name); });
        window.setSortOrder(Qt::AscendingOrder);
        settle([&] { window.runSearch(); });
    }

    QDesktopServices::unsetUrlHandler(QStringLiteral("file"));
    window.setQuery(QString());
}

#include "windowtest_part5.moc"
