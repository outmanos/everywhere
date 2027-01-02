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
#include <QRegularExpression>
#include <QThread>
#include <QInputDialog>
#include <QTimer>
#include <QDateTime>
#include <cstdio>
#include <sys/stat.h>

#include "mainwindow.h"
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
#ifdef Q_OS_UNIX
#include <unistd.h>
#endif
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
#include <QTemporaryDir>

#include <sys/stat.h>

#include "behavior.h"
#include "tooltips.h"
#include "choices.h"
#include "commandline.h"
#include "hotkey.h"
#include "indexpages.h"
#include <thread>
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

#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <shellapi.h>
#endif

void viewTermsTest(const std::function<void(bool, const char *)> &check);  // viewtermstest.cpp

namespace {
// The files on the clipboard as local paths. On Windows the window puts files on the system clipboard as Explorer
// does, which the test's offscreen platform does not read, so they are read from Windows' own file list there.
QStringList clipboardFiles() {
    QStringList files;
#ifdef Q_OS_WIN
    if (QGuiApplication::platformName() == QLatin1String("windows") && OpenClipboard(nullptr)) {
        if (HANDLE data = GetClipboardData(CF_HDROP)) {
            if (auto drop = static_cast<HDROP>(GlobalLock(data))) {
                const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
                for (UINT i = 0; i < count; ++i) {
                    wchar_t path[32768];
                    if (DragQueryFileW(drop, i, path, static_cast<UINT>(std::size(path)))) files << QDir::fromNativeSeparators(QString::fromWCharArray(path));
                }
                GlobalUnlock(data);
            }
        }
        CloseClipboard();
    }
    if (!files.isEmpty()) return files;
#endif
    if (const QMimeData *mime = QApplication::clipboard()->mimeData())
        for (const QUrl &url : mime->urls()) files << url.toLocalFile();
    return files;
}
}  // namespace

// Checks the GUI's pieces against a running service, without a window. Exit status 0 means all passed.
// The window as a user has it: scatter a selection over the list, let the index change, refresh the way the
// periodic check does, and see whether the same files are still selected.
int windowTest(const QString &socket) {
    // Each line goes out at once, so a crash still shows the last check that ran.
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    qApp->setProperty("isolatedGuiTest", true);
    // The machine's light or dark does not reach the test (the theme that follows the system takes it from here);
    // EVERYWHERE_SYSTEM_DARK=1 runs it as on a dark system.
    if (!qEnvironmentVariableIsSet("EVERYWHERE_SYSTEM_DARK")) qputenv("EVERYWHERE_SYSTEM_DARK", "0");
    // The test keeps its own settings: it must neither read nor change the user's.
    QTemporaryDir settingsDir;
    if (!settingsDir.isValid()) {
        // Without it every setting would go to a folder named from an empty path (C:\Everywhere on Windows).
        std::printf("FAIL: no temporary folder for the test's settings in %s: %s\n", qPrintable(QDir::tempPath()), qPrintable(settingsDir.errorString()));
        return 1;
    }
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDir.path());
    qputenv("XDG_CACHE_HOME", QFile::encodeName(settingsDir.filePath(QStringLiteral("cache"))));
    Thumbnails::setCacheFolder(settingsDir.path() + QStringLiteral("/thumbnails"));  // not the user's cache
    // Shortcuts and registrations (Options > General) go to a registry key and a folder of the test's own.
    qApp->setProperty("everywhereRegistryRoot", QStringLiteral("Software\\Everywhere-test-%1").arg(QCoreApplication::applicationPid()));
    qApp->setProperty("everywhereShortcutRoot", settingsDir.filePath(QStringLiteral("shell")));
    // And Store settings in %APPDATA% moves a settings folder of the test's own.
    qApp->setProperty("everywhereProgramFolder", settingsDir.filePath(QStringLiteral("program")));
    qApp->setProperty("everywhereAppData", settingsDir.filePath(QStringLiteral("appdata")));
    qApp->setProperty("everywhereLocalAppData", settingsDir.filePath(QStringLiteral("localappdata")));
    QDir().mkpath(settingsDir.filePath(QStringLiteral("program")));
    // A message box left waiting for a person for 5 seconds is a check that went wrong: its text is printed as a failure
    // and it is closed, so the run goes on instead of hanging. (Checks that expect a box answer it at once.)
    QTimer boxWatch;
    int stuckBoxes = 0;
    QObject::connect(&boxWatch, &QTimer::timeout, [&stuckBoxes] {
        for (QWidget *w : QApplication::topLevelWidgets()) {
            auto *box = qobject_cast<QMessageBox *>(w);
            if (!box || !box->isVisible()) continue;
            const qint64 now = QDateTime::currentMSecsSinceEpoch(), seen = box->property("watchSeen").toLongLong();
            if (!seen) box->setProperty("watchSeen", now);
            else if (now - seen > 5000) {
                std::printf("FAIL: a message box waited for a person: %s: %s\n", qPrintable(box->windowTitle()), qPrintable(box->text()));
                ++stuckBoxes;
                box->reject();
            }
        }
    });
    boxWatch.start(500);
    int failures = 0;
    auto sectionCheck = [&](bool ok, const char *what) {
        std::printf("%s: %s\n", ok ? "ok" : "FAIL", what);
        if (!ok) ++failures;
    };
    // The log says where each section begins and where the checks between sections go on, with the time since the
    // start: tools/window-test.sh joins the logs of several windows by these lines.
    QElapsedTimer sinceStart;
    sinceStart.start();
    int section = 0;
    bool inSection = false;
    auto mark = [&](bool in) {
        inSection = in;
        std::printf("%ssection %02d: %lld ms\n", in ? "" : "after ", section, static_cast<long long>(sinceStart.elapsed()));
    };
    auto check = [&](bool ok, const char *what) {
        if (inSection) mark(false);
        sectionCheck(ok, what);
    };
    MainWindow window(socket);
    // A prompt that would wait for a person answers "OK" here.
    window.setCancelAsker([](bool) { return true; });
    window.setQuery(QStringLiteral("ext:rs"));
    QString error;
    ResultModel *model = window.model();
    // Runs `start` and waits for the answer to the search it makes (the model drops answers to earlier ones). On a busy
    // computer the service can be too slow for the window, or another program of this account may have asked it to stop
    // its searches: the list is then still the one before, so the search is made again. A mistake in the search is an
    // answer. What starts no search is over when none is under way after two seconds (one that is typed starts later).
    bool keepSelection = false;  // a search made again is a refresh too
    auto settle = [&](const std::function<void()> &start) {
        QElapsedTimer waited;
        waited.start();
        for (bool again = false;; again = true) {
            QEventLoop loop;
            bool answered = false;
            QString why;
            const auto c = QObject::connect(window.model(), &ResultModel::searchFinished, &loop, [&](bool ok, const QString &error, qint64) {
                answered = true;
                why = ok ? QString() : error;
                loop.quit();
            });
            QTimer idle;
            QObject::connect(&idle, &QTimer::timeout, &loop, [&] {
                if (!model->isSearching() && !model->isUpdating()) loop.quit();
            });
            idle.start(2000);
            if (!again) start();
            else if (keepSelection) window.refreshKeepingSelection();
            else window.runSearch();
            do {
                QTimer::singleShot(30000, &loop, &QEventLoop::quit);
                loop.exec();
            } while (!answered && model->isSearching() && waited.elapsed() < 180000);
            QObject::disconnect(c);
            const bool late = why == QLatin1String(ev::CancelledError) || why.startsWith(QLatin1String("cannot reach the")) || why.endsWith(QLatin1String("did not answer"));
            if (answered && late && waited.elapsed() < 180000) {
                std::printf("  searched again after \"%s\"\n", qPrintable(why));
                QThread::msleep(200);
                continue;
            }
            if (late || (!answered && model->isSearching())) std::printf("  no answer to a search in %lld s: %s\n", static_cast<long long>(waited.elapsed() / 1000), qPrintable(why));
            break;
        }
        QCoreApplication::processEvents();
    };
#ifdef Q_OS_WIN
    // A backend of the test's own reads its folder first, seconds for a whole drive: until what it has hardly grows.
    if (qEnvironmentVariableIsSet("EVERYWHERE_TEST_FOLDER")) {
        quint64 before = 0;
        for (int i = 0; i < 90; ++i) {
            ev::Client direct(socket);
            ev::Results found;
            QString why;
            const quint64 now = direct.search(QString(), ev::Fresh, 0, 0, 0, 0, &found, &why) ? found.total : 0;
            if (now > 0 && now <= before + before / 100) break;
            before = now;
            QThread::sleep(1);
        }
    }
#endif
    settle([&] { window.runSearch(); });
    QTableView *view = window.view();
    const int total = model->rowCount();
#ifdef Q_OS_WIN
    constexpr int manyRustFiles = 100;  // a Windows machine has fewer than a Linux system with its sources
#else
    constexpr int manyRustFiles = 1000;
#endif
    check(total > manyRustFiles, "the window lists the .rs files");
    WindowTestContext context{socket, settingsDir, failures, sectionCheck, window, error, settle, view, model, total};
    // EVERYWHERE_WINDOWTEST_SECTIONS=66,67 runs only those sections (the checks between sections still run): for working
    // on a few without the whole run.
    QSet<int> onlySections;  // "5" and "05" are the same section; what is no number runs nothing
    for (const QString &one : qEnvironmentVariable("EVERYWHERE_WINDOWTEST_SECTIONS").split(QLatin1Char(','), Qt::SkipEmptyParts)) onlySections.insert(one.toInt());
    auto wanted = [&](const char *number) {
        section = QByteArray(number).toInt();
        mark(onlySections.isEmpty() || onlySections.contains(section));
        return inSection;
    };

    // Whether the list has as many rows as a search for `query` finds now: other programs make and delete files meanwhile.
    const auto findsWhat = [&](const QString &query) {
        ev::Client direct(socket);
        for (int i = 0; i < 20; ++i) {
            ev::Results now;
            QString why;
            if (direct.search(query, window.flagsInUse() | ev::Fresh, ev::SortName, 0, 0, 0, &now, &why) && now.total == quint64(model->rowCount())) return true;
            settle([&] { window.runSearch(); });
        }
        return false;
    };

    // The UI functions read out of a search (sort:, columns:, layout: ...): the reading alone (viewtermstest.cpp).
    viewTermsTest(check);
    // And what they do to the window while they are in the search, and that all of it comes back without them.
    {
        const QList<int> columnsBefore = window.shownColumns();
        const Options optionsBefore = window.options();
        const bool mixBefore = window.mixFiles();
        const quint8 sortBefore = window.sortKey();
        const bool filtersBefore = !window.filtersDock()->isHidden();
        const QVariant savedMix = QSettings().value(QStringLiteral("mixFiles"));
        window.setQuery(QStringLiteral("ext:rs sort:size-descending sort-mix: columns:name;size;date-modified remove-columns:size add-column:path:1 "
                                       "thumbnails:128 alternate-row-color: layout:menu;statusbar;header no-filters-sidebar:"));
        settle([&] { window.runSearch(); });
        check(findsWhat(QStringLiteral("ext:rs")), "UI functions in the search change the window, not what is found");
        check(window.sortKey() == ev::SortSize && view->horizontalHeader()->sortIndicatorOrder() == Qt::DescendingOrder && window.mixFiles(),
              "sort: with an order and sort-mix: set the sort");
        check(window.shownColumns() == QList<int>({ResultModel::Name, ResultModel::Path, ResultModel::Modified}),
              "columns:, remove-columns: and add-column: with a position set the columns");
        check(window.options().thumbnailSize == 128 && window.options().alternateRows, "thumbnails: with a size and alternate-row-color: set the view");
        check(!window.options().showPreview && window.options().showStatusBar && window.filtersDock()->isHidden(),
              "layout: shows only what it names, and a single switch hides a sidebar");
        check(QSettings().value(QStringLiteral("mixFiles")) == savedMix, "nothing a UI function does is saved");
        window.setQuery(QStringLiteral("ext:rs"));
        settle([&] { window.runSearch(); });
        check(window.shownColumns() == columnsBefore && window.sortKey() == sortBefore && window.mixFiles() == mixBefore &&
                  window.options().thumbnailSize == optionsBefore.thumbnailSize && window.options().alternateRows == optionsBefore.alternateRows &&
                  window.options().showPreview == optionsBefore.showPreview && window.options().showStatusBar == optionsBefore.showStatusBar &&
                  !window.filtersDock()->isHidden() == filtersBefore,
              "and without them the window is as it was");
        // The other switches: the order alone, details:, preview:, on-top:, the sidebars, and adding and removing layout items.
        const bool headerBefore = !view->horizontalHeader()->isHidden(), bookmarksBefore = !window.bookmarksDock()->isHidden();
        const bool onTopBefore = window.windowFlags().testFlag(Qt::WindowStaysOnTopHint);
        window.setQuery(QStringLiteral("ext:rs sort:name sort-descending: details: preview: on-top: bookmarks-sidebar: add-layout:filterbar remove-layout:header"));
        settle([&] { window.runSearch(); });
        check(window.sortKey() == ev::SortName && view->horizontalHeader()->sortIndicatorOrder() == Qt::DescendingOrder,
              "sort-descending: turns the order of sort:");
        check(window.options().thumbnailSize == 0 && window.options().showPreview && window.options().showFilterBar, "details:, preview: and add-layout: set the view");
        check(window.windowFlags().testFlag(Qt::WindowStaysOnTopHint) && !window.bookmarksDock()->isHidden() && view->horizontalHeader()->isHidden(),
              "on-top:, bookmarks-sidebar: and remove-layout: set the window");
        window.setQuery(QStringLiteral("ext:rs no-preview: no-on-top: no-bookmarks-sidebar:"));
        settle([&] { window.runSearch(); });
        check(!window.options().showPreview && !window.windowFlags().testFlag(Qt::WindowStaysOnTopHint) && window.bookmarksDock()->isHidden(),
              "no-preview:, no-on-top: and no-bookmarks-sidebar: turn them off");
        const bool foldersBefore = !window.foldersDock()->isHidden();
        window.setQuery(QStringLiteral("ext:rs sort:size sort-ascending: no-sort-mix: no-alternate-row-color: folders-sidebar: filters-sidebar:"));
        settle([&] { window.runSearch(); });
        check(window.sortKey() == ev::SortSize && view->horizontalHeader()->sortIndicatorOrder() == Qt::AscendingOrder && !window.mixFiles() &&
                  !window.options().alternateRows && !window.foldersDock()->isHidden() && !window.filtersDock()->isHidden(),
              "sort-ascending:, no-sort-mix:, no-alternate-row-color:, folders-sidebar: and filters-sidebar: set the window");
        window.setQuery(QStringLiteral("ext:rs no-folders-sidebar:"));
        settle([&] { window.runSearch(); });
        check(window.foldersDock()->isHidden(), "no-folders-sidebar: hides the Folders sidebar");
        window.setQuery(QStringLiteral("ext:rs"));
        settle([&] { window.runSearch(); });
        check(!window.foldersDock()->isHidden() == foldersBefore, "and it comes back as it was");
        window.setQuery(QStringLiteral("ext:rs"));
        settle([&] { window.runSearch(); });
        check(window.options().showPreview == optionsBefore.showPreview && window.options().showFilterBar == optionsBefore.showFilterBar &&
                  window.windowFlags().testFlag(Qt::WindowStaysOnTopHint) == onTopBefore && !window.bookmarksDock()->isHidden() == bookmarksBefore &&
                  !view->horizontalHeader()->isHidden() == headerBefore && window.sortKey() == sortBefore,
              "and they too are put back");
    }

    // Split view: panes with tabs of their own; the working window sits in one, the others show their tab.
    if (wanted("01")) section01(context);

    // The menu bar as the title bar is experimental and off: the window keeps its system frame until it is asked.
    if (wanted("02")) section02(context);

    // A hidden menu remains reachable without changing the saved visibility choice.
    if (wanted("03")) section03(context);

    // Sidebar context clicks must target a filter without activating or rebuilding the list mid-event.
    if (wanted("04")) section04(context);

    // Header context is compact; the property catalog belongs in the nested picker.
    if (wanted("05")) section05(context);

    // E0's notification menu has its own labels and order, without the main menu's shortcuts.
    if (wanted("06")) section06(context);

    // Select rows far apart, as a long scrolling selection does: one block, a single row, a second block.
    // Far apart in a long list; a shorter one (a Windows machine has fewer .rs files) gets the same shape spread over it.
    const QVector<QPair<int, int>> blocks = total > 941 ? QVector<QPair<int, int>>{{5, 9}, {400, 400}, {900, 940}}
                                                        : QVector<QPair<int, int>>{{5, 9}, {total / 2, total / 2}, {total - 50, total - 10}};
    // The list does not follow the drive meanwhile (Index > Stop updating): on a whole drive files come and go all the
    // time, and rows that moved while they were being read would make the record of what was selected wrong. The
    // refreshes below are what is checked.
    window.setUpdateMode(2);
    settle([&] { window.runSearch(); });
    QItemSelection selection;
    QSet<QByteArray> chosen;
    for (const auto &b : blocks) {
        selection.select(model->index(b.first, 0), model->index(b.second, ResultModel::ColumnCount - 1));
        for (int row = b.first; row <= b.second; ++row)
            if (const ev::Row *r = model->waitForRow(row)) chosen.insert(r->path);
    }
    view->selectionModel()->select(selection, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    if (view->selectionModel()->selectedRows().size() != chosen.size() || chosen.size() != 47)
        std::printf("selected rows %lld, files %lld, rows %d, total at start %d\n", static_cast<long long>(view->selectionModel()->selectedRows().size()),
                    static_cast<long long>(chosen.size()), model->rowCount(), total);
    check(view->selectionModel()->selectedRows().size() == chosen.size() && chosen.size() == 5 + 1 + 41, "rows are selected in three places");

    // The index changes: a new matching file appears, which shifts everything after it.
#ifdef Q_OS_WIN
    // In the folder the test backend indexes when it has one (EVERYWHERE_TEST_FOLDER, main.cpp); temp is not in it. In a
    // folder of its own: at the top of a drive only an administrator may make a file.
    const QTemporaryDir fileFolder(indexedTestFolder() + QStringLiteral("/ev-windowtest-XXXXXX"));
    const QString file = fileFolder.filePath(QStringLiteral("ev-windowtest-%1.rs").arg(QCoreApplication::applicationPid()));
#else
    const QString file = QStringLiteral("/var/tmp/ev-windowtest-%1.rs").arg(QCoreApplication::applicationPid());
#endif
    const int listed = model->rowCount();
    const QByteArray added = QFileInfo(file).fileName().toUtf8();
    QFile f(file);
    if (f.open(QIODevice::WriteOnly)) f.write("x");
    f.close();
    bool appeared = false;
    keepSelection = true;
    // Up to 30 s: the backend starts from the saved index and reads the drive again (under the service, a fetch of
    // seconds, longer when the service is still reading for another backend); what changes meanwhile is applied when
    // that scan is done.
    for (int i = 0; i < 300 && !appeared; ++i) {
        QEventLoop pause;
        QTimer::singleShot(100, &pause, &QEventLoop::quit);
        pause.exec();
        settle([&] { window.refreshKeepingSelection(); });
        // (Other files may come and go meanwhile, so counting the rows does not tell.)
        for (int row = 0; row < model->rowCount() && !appeared; ++row) {
            const ev::Row *r = model->waitForRow(row);
            appeared = r && r->path.endsWith(added);
        }
    }
    if (!appeared) {
        ev::Client direct(socket);
        ev::Results found;
        QString why;
        const bool asked = direct.search(QFileInfo(file).fileName(), ev::Fresh, 0, 0, 0, 5, &found, &why);
        std::printf("rows %d, before the file %d; the backend itself has %s (scan %llu)\n", model->rowCount(), listed,
                    asked ? qPrintable(QString::number(found.total)) : qPrintable(why), static_cast<unsigned long long>(found.version >> 40));
    }
    QFile::remove(file);
    check(appeared, "the service saw the new file and the refresh found it");

    // After the refresh, the same files (not the same row numbers) are selected.
    QSet<QByteArray> after;
    for (const QModelIndex &index : view->selectionModel()->selectedRows())
        if (const ev::Row *r = model->waitForRow(index.row())) after.insert(r->path);
    auto showSelection = [&] {
        // One that another program deleted meanwhile is rightly gone.
        chosen.removeIf([&](const QByteArray &p) { return !after.contains(p) && !QFileInfo::exists(QFile::decodeName(p)); });
        if (after == chosen) return;
        std::printf("selected %lld, chosen %lld\n", static_cast<long long>(after.size()), static_cast<long long>(chosen.size()));
        int shown = 0;
        for (const QByteArray &p : chosen) if (!after.contains(p) && shown++ < 3) std::printf("  lost %s\n", p.constData());
        shown = 0;
        for (const QByteArray &p : after) if (!chosen.contains(p) && shown++ < 3) std::printf("  gained %s\n", p.constData());
    };
    showSelection();
    check(after == chosen, "the same files are still selected after the list changed under them");

    // And again after sorting a different way.
    settle([&] { window.refreshKeepingSelection(); });
    after.clear();
    for (const QModelIndex &index : view->selectionModel()->selectedRows())
        if (const ev::Row *r = model->waitForRow(index.row())) after.insert(r->path);
    showSelection();
    check(after == chosen, "and after another refresh");
    keepSelection = false;
#ifndef Q_OS_WIN
    {
        // Three files, sorted by size: the keyboard focus goes with its file, and a click while a refresh is out counts.
        const QString before = window.query(), stem = QStringLiteral("ev-focus-%1").arg(QCoreApplication::applicationPid());
        const auto pathOf = [&](int n) { return QStringLiteral("/var/tmp/%1-%2.txt").arg(stem).arg(n); };
        const auto make = [&](int n, int size) {
            QFile file(pathOf(n));
            if (file.open(QIODevice::WriteOnly)) file.write(QByteArray(size, 'x'));
        };
        // Whether the service has files of these sizes, the smallest first.
        ev::Client direct(socket);
        const auto known = [&](const QVector<quint64> &sizes) {
            QVector<quint64> now;
            for (int i = 0; i < 300; ++i, QThread::msleep(100)) {
                ev::Results found;
                QString why;
                if (!direct.search(stem, ev::Fresh, ev::SortSize, 0, 0, 10, &found, &why)) {
                    std::printf("%s\n", qPrintable(why));
                    continue;
                }
                now.clear();
                for (const ev::Row &r : std::as_const(found.rows)) now << r.size;
                std::sort(now.begin(), now.end());
                if (now == sizes) return true;
            }
            std::printf("the service has %lld of the files\n", static_cast<long long>(now.size()));
            return false;
        };
        const auto fileAt = [&](int row) {
            const ev::Row *r = row < 0 ? nullptr : model->waitForRow(row);
            return r ? QString::fromUtf8(r->path) : QString();
        };
        const auto selectedFile = [&] {
            const QModelIndexList rows = view->selectionModel()->selectedRows();
            return rows.size() == 1 ? fileAt(rows[0].row()) : QStringLiteral("%1 rows").arg(rows.size());
        };
        make(1, 10), make(2, 20), make(3, 30);
        const bool there = known({10, 20, 30});
        window.setQuery(stem);
        settle([&] { window.runSearch(); });
        settle([&] { window.sortBy(ResultModel::Size); });
        settle([&] { window.setSortOrder(Qt::AscendingOrder); });
        check(there && model->rowCount() == 3 && fileAt(0) == pathOf(1), "three files are sorted by size");
        window.selectOnly(0);
        make(1, 40);
        bool grown = known({20, 30, 40});
        window.setUpdateMode(0);
        for (int i = 0; i < 300 && fileAt(2) != pathOf(1); ++i) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
            QThread::msleep(50);
        }
        check(grown && fileAt(2) == pathOf(1) && selectedFile() == pathOf(1) && fileAt(view->currentIndex().row()) == pathOf(1),
              "a file that grows moves down the list with the selection and the focus");
        window.setUpdateMode(2);
        make(4, 5);
        grown = known({5, 20, 30, 40});
        settle([&] {
            window.refreshKeepingSelection();
            window.selectOnly(0);  // file 2, whose row another file has when the refresh comes
        });
        check(grown && fileAt(0) == pathOf(4) && selectedFile() == pathOf(2) && fileAt(view->currentIndex().row()) == pathOf(2),
              "a click during a refresh selects the file that was clicked");
        for (int n = 1; n <= 4; ++n) QFile::remove(pathOf(n));
        {
            // Far down a long list, with more than one file selected: a new order takes the focus along.
            window.setQuery(QStringLiteral("ext:rs"));
            settle([&] { window.runSearch(); });
            settle([&] { window.sortBy(ResultModel::Name); });
            const int row = qMin(2000, model->rowCount() - 5);
            const QString file = fileAt(row);
            window.selectOnly(row);
            view->selectionModel()->select(QItemSelection(model->index(row - 3, 0), model->index(row - 3, ResultModel::ColumnCount - 1)), QItemSelectionModel::Select);
            settle([&] { window.sortBy(ResultModel::Size); });
            for (int i = 0; i < 100 && fileAt(view->currentIndex().row()) != file; ++i) {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
                QThread::msleep(20);
            }
            check(view->selectionModel()->selectedRows().size() == 2 && !file.isEmpty() && fileAt(view->currentIndex().row()) == file, "a new order keeps the focus on its file among several selected");
        }
        settle([&] { window.sortBy(ResultModel::Name); });
        window.setQuery(before);
        settle([&] { window.runSearch(); });
    }
#endif
    window.setUpdateMode(0);

    // A new search clears the selection.
    window.setQuery(QStringLiteral("ext:toml"));
    settle([&] { window.runSearch(); });
    check(view->selectionModel()->selectedRows().isEmpty(), "a different search starts with nothing selected");
    // The right of the status bar: the size of the results (of the selection once there is one) and the time.
    for (int waited = 0; window.sizeText().isEmpty() && waited < 30000; waited += 50) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        QThread::msleep(50);
    }
    check(!window.sizeText().isEmpty() && window.timingText().endsWith(QStringLiteral(" ms")), "the status bar shows a size and a time");
    check(window.sizeTip().endsWith(QStringLiteral(" bytes")) && window.sizeText() == ResultModel::formatSizeAuto(window.sizeTip().remove(QRegularExpression(QStringLiteral("[^0-9]"))).toULongLong()),
          "the size cell has the exact bytes as its tooltip");
    if (wanted("07")) section07(context);
    if (wanted("08")) section08(context);

    // Click the first row, scroll to the bottom, shift-click the last row: everything between is selected.
    // The list must not refresh meanwhile: files appear and vanish on this machine all the time, and a refresh
    // would add rows after the selection was made.
    if (wanted("09")) section09(context);
    window.setUpdateMode(2);  // Index > Stop updating, as above
    window.setQuery(QString());
    settle([&] { window.runSearch(); });
    window.resize(900, 600);
    window.show();
    QCoreApplication::processEvents();
    const int everything = model->rowCount();
    auto click = [&](int row, Qt::KeyboardModifiers modifiers) {
        const QPoint at = view->visualRect(model->index(row, 0)).center();
        for (const auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
            QMouseEvent e(type, QPointF(at), view->viewport()->mapToGlobal(QPointF(at)), Qt::LeftButton,
                          type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, modifiers);
            QCoreApplication::sendEvent(view->viewport(), &e);
        }
    };
    click(0, Qt::NoModifier);
    view->scrollToBottom();
    for (int i = 0; i < 20; ++i) {
        QEventLoop pause;
        QTimer::singleShot(100, &pause, &QEventLoop::quit);
        pause.exec();
    }
    click(everything - 1, Qt::ShiftModifier);
    QCoreApplication::processEvents();
    const int picked = view->selectionModel()->selectedRows().size();
    check(picked == everything, "shift-click from the first row to the last selects every row");

    // The keyboard reaches as far: click the first row, Ctrl+Shift+End.
    click(0, Qt::NoModifier);
    view->setFocus();
    for (const auto type : {QEvent::KeyPress, QEvent::KeyRelease}) {
        QKeyEvent e(type, Qt::Key_End, Qt::ShiftModifier | Qt::ControlModifier);
        QCoreApplication::sendEvent(view, &e);
    }
    QCoreApplication::processEvents();
    check(view->selectionModel()->selectedRows().size() == everything, "Ctrl+Shift+End from the first row selects every row");
    window.setUpdateMode(0);
    window.applyOptions(Options());

    // Tabs: each keeps its own search; switching shows that tab's results again.
    window.setQuery(QStringLiteral("ext:rs"));
    settle([&] { window.runSearch(); });
    const int rsRows = model->rowCount();
    check(window.tabCount() == 1 && window.tabText(0) == QStringLiteral("ext:rs"), "one tab, named after its search");
    settle([&] { window.newTab(); });
    check(window.tabCount() == 2 && window.currentTab() == 1 && window.query().isEmpty(), "a new tab starts empty");
    check(window.tabText(1) == QStringLiteral("New Tab"), "an empty tab is called New Tab");
    window.setQuery(QStringLiteral("ext:toml"));
    settle([&] { window.runSearch(); });
    const int tomlRows = model->rowCount();
    check(tomlRows > 0 && tomlRows != rsRows && window.tabText(1) == QStringLiteral("ext:toml"), "the second tab searches for something else");
    settle([&] { window.setCurrentTab(0); });
    check(window.query() == QStringLiteral("ext:rs") && model->rowCount() != tomlRows && findsWhat(QStringLiteral("ext:rs")), "back on the first tab: its search and results");
    settle([&] { window.setCurrentTab(1); });
    check(window.query() == QStringLiteral("ext:toml") && model->rowCount() == tomlRows, "and the second again");
    // So do the place in the list and what is selected.
    settle([&] { window.setCurrentTab(0); });
    window.selectOnly(5);
    const ev::Row *statusRow = model->waitForRow(5);
    const QString selectedStatus = statusRow ? QStringLiteral("%1 items   |   Size: %2   |   Date Modified: %3   |   Path: %4")
        .arg(QLocale().toString(model->rowCount()), ResultModel::formatSizeAuto(statusRow->size), model->data(model->index(5, ResultModel::Modified), Qt::DisplayRole).toString(), ResultModel::displayPath(QString::fromUtf8(statusRow->parent()))) : QString();
    check(statusRow && window.statusText() == selectedStatus,
          "the status bar retains the result count and selected item's size, date and parent folder");
    const QByteArray selectedFile = statusRow ? statusRow->path : QByteArray();
    view->verticalScrollBar()->setValue(40);
    const int scrolled = view->verticalScrollBar()->value();
    settle([&] { window.setCurrentTab(1); });
    check(window.selectedCount() == 0 && view->verticalScrollBar()->value() == 0, "another tab starts at the top with nothing selected");
    settle([&] { window.setCurrentTab(0); });
    // (The file, which has another row when files came or went on the drive meanwhile.)
    const ev::Row *backRow = model->loadedRow(view->currentIndex().row());
    check(window.selectedCount() == 1 && backRow && backRow->path == selectedFile && view->verticalScrollBar()->value() == scrolled && scrolled > 0,
          "the first tab comes back scrolled and selected as it was left");
    // Search options and order belong to the tab.
    settle([&] { window.setCurrentTab(0); });
    check(view->horizontalHeader()->sortIndicatorSection() == ResultModel::Name, "the first tab is sorted by name");
    window.setQuery(QString());
    settle([&] { window.newTab(); });
    window.setQuery(QStringLiteral("ext:rs"));
    settle([&] { window.runSearch(); });
    settle([&] { window.closeTab(2); });
    check(window.tabCount() == 2 && window.currentTab() == 1, "closing a tab leaves the others");
    settle([&] { window.closeTab(1); });
    check(window.tabCount() == 1 && window.currentTab() == 0, "down to one tab");
    settle([&] { window.closeTab(0); });
    check(window.tabCount() == 1 && window.query().isEmpty() && window.tabText(0) == QStringLiteral("New Tab"),
          "closing the last tab clears it");
    if (wanted("10")) section10(context);
    if (wanted("11")) section11(context);
    if (wanted("12")) section12(context);
    if (wanted("13")) section13(context);
    if (wanted("14")) section14(context);
    if (wanted("15")) section15(context);
    if (wanted("16")) section16(context);
    if (wanted("17")) section17(context);
    if (wanted("18")) section18(context);
    // The open tabs come back after a restart.
    window.setQuery(QStringLiteral("ext:rs"));
    settle([&] { window.runSearch(); });
    settle([&] { window.newTab(); });
    window.setQuery(QStringLiteral("ext:md"));
    {
        // Closed to the tray, the window starts again unless Remember last search is on; a restart keeps what it had.
        Options keep = window.options();
        const bool remembered = keep.homeSearchLast;
        keep.homeSearchLast = true;
        window.applyOptions(keep);
        window.close();
        keep.homeSearchLast = remembered;
        window.applyOptions(keep);
    }
    if (wanted("19")) section19(context);

    // Options: what the dialog shows is what it gives back, and applying them changes the window.
    Options opts;
    opts.rowHeight = 30;
    opts.showGrid = true;
    opts.alternateRows = false;
    opts.sizeFormat = Options::SizeBytes;
    opts.dateFormat = 1;
    opts.thousands = false;
    opts.fontOffset = 2;
    opts.searchDelayMs = 120;
    opts.refreshSeconds = 3;
    opts.readBudgetMb = 512;
    opts.readSeconds = 30;
    opts.readFileMb = 8;
    opts.readPatternMb = 4;
    opts.columns = {ResultModel::Name, ResultModel::Created, ResultModel::Size};
    opts.sortColumn = ResultModel::Size;
    opts.sortOrder = 1;
    {
        OptionsDialog dialog(opts, socket);
        check(dialog.options() == opts, "the Options dialog gives back what it was given");
        Options changed = opts;
        changed.rowHeight = 18;
        OptionsDialog second(changed, socket);
        check(second.options().rowHeight == 18 && !(second.options() == opts), "and a changed value shows");
    }
    window.applyOptions(opts);
    check(view->verticalHeader()->defaultSectionSize() == 30 && view->showGrid() && !view->alternatingRowColors(),
          "options change the list's look");
    {
        // Higher rows and larger text in a long list, at once (Windows: the row height follows the text).
        const QString query = window.query();
        window.setQuery(QString());
        settle([&] { window.runSearch(); });
        Options larger = opts;
        larger.rowHeight = 60;
        larger.fontOffset = 10;
        QElapsedTimer clock;
        clock.start();
        window.applyOptions(larger);
        const qint64 took = clock.elapsed();
        if (took >= 5000) std::printf("  %lld ms for %d rows\n", static_cast<long long>(took), model->rowCount());
        check(took < 5000 && view->verticalHeader()->defaultSectionSize() >= 60, "higher rows and larger text apply at once to a long list");
        window.applyOptions(opts);
        window.setQuery(query);
        settle([&] { window.runSearch(); });
    }
    check(ResultModel::formatSize(1536) == QStringLiteral("1536") && ResultModel::formatTime(134387810427426435LL).size() == 19,
          "sizes and dates follow the options");
    opts.sizeFormat = Options::SizeAuto;
    opts.thousands = true;
    window.applyOptions(opts);
    check(ResultModel::formatSize(1536) == QLocale().toString(1.5, 'f', 2) + QStringLiteral(" KB") && ResultModel::formatSize(12) == QStringLiteral("12 B"),
          "automatic size units");
    check(!view->isColumnHidden(ResultModel::Created) && view->isColumnHidden(ResultModel::Path) && !view->isColumnHidden(ResultModel::Name),
          "options choose the columns");
    window.applyOptions(Options());
    // (Windows: 22, or what a line of this desktop's text needs.)
#ifdef Q_OS_WIN
    const int rowsBack = qMax(22, view->fontMetrics().height() + 3);
#else
    const int rowsBack = 22;
#endif
    if (view->verticalHeader()->defaultSectionSize() != rowsBack || view->isColumnHidden(ResultModel::Path))
        std::printf("  rows %d, at least %d, path hidden %d, \"%s\"\n", view->verticalHeader()->defaultSectionSize(), view->verticalHeader()->minimumSectionSize(), view->isColumnHidden(ResultModel::Path),
                    qPrintable(ResultModel::formatSize(1536)));
    check(view->verticalHeader()->defaultSectionSize() == rowsBack && ResultModel::formatSize(1536) == QStringLiteral("2 KB") &&
              !view->isColumnHidden(ResultModel::Path),
          "default options put it all back");
    // Saved options read back the same.
    opts.save();
    check(Options::load() == opts, "options are saved and loaded");
    if (wanted("21")) section21(context);

    // The preview pane, against files made here.
    QTemporaryDir files;
    auto write = [&](const QString &name, const QByteArray &data) {
        const QString path = files.filePath(name);
        QFile f(path);
        if (f.open(QIODevice::WriteOnly)) f.write(data);
        return path;
    };
    auto rowFor = [&](const QString &path, bool dir = false) {
        ev::Row row;
        row.path = QFile::encodeName(path);
        row.size = QFileInfo(path).size();
        row.flags = dir ? ev::FlagDir : 0;
        row.mtime = 134387810427426435LL;
        return row;
    };
    PreviewPane pane;
    pane.resize(500, 400);
    pane.show();
    auto showAndWait = [&](const ev::Row &row) {
        QEventLoop loop;
        const auto c = QObject::connect(&pane, &PreviewPane::loaded, &loop, &QEventLoop::quit);
        QTimer::singleShot(10000, &loop, &QEventLoop::quit);
        pane.preview(&row);
        loop.exec();
        QObject::disconnect(c);
        QCoreApplication::processEvents();
    };
    showAndWait(rowFor(write(QStringLiteral("note.txt"), "hello\nworld\n")));
    check(pane.contentText() == QStringLiteral("hello\nworld\n") && pane.details().contains(QStringLiteral("note.txt")), "a text file is shown with its details");
#ifdef Q_OS_WIN
    check(pane.details().contains(QDir::toNativeSeparators(files.path())) && !pane.details().contains(files.path()),
          "the preview writes the file's folder with backslashes");
#endif
    showAndWait(rowFor(write(QStringLiteral("utf8.txt"), QStringLiteral("caf\u00e9 \u2713").toUtf8())));
    check(pane.contentText() == QStringLiteral("caf\u00e9 \u2713"), "UTF-8 text reads as text");
    showAndWait(rowFor(write(QStringLiteral("latin1.txt"), QByteArray("caf\xe9"))));
    check(pane.contentText() == QStringLiteral("caf\u00e9"), "text that is not UTF-8 reads as Latin-1");
    pane.setTextLimit(100);
    showAndWait(rowFor(write(QStringLiteral("long.txt"), QByteArray(5000, 'x'))));
    check(pane.contentText().startsWith(QByteArray(100, 'x')) && pane.contentText().contains(QStringLiteral("4900 more bytes")) &&
              pane.contentText().size() < 200,
          "a long text file is cut, and says so");
    showAndWait(rowFor(write(QStringLiteral("blob.bin"), QByteArray("ab\0cd", 5) + QByteArray(100, 'x'))));
    check(pane.contentText().isEmpty() && !pane.showsImage(), "a binary file is not shown as text");
    showAndWait(rowFor(write(QStringLiteral("empty.txt"), QByteArray())));
    check(pane.contentText().isEmpty(), "an empty file shows nothing");
    QImage picture(400, 300, QImage::Format_RGB32);
    picture.fill(Qt::red);
    const QString picturePath = files.filePath(QStringLiteral("picture.png"));
    picture.save(picturePath);
    showAndWait(rowFor(picturePath));
    check(pane.showsImage() && pane.imageSize() == QSize(400, 300) && pane.details().contains(QStringLiteral("400 x 300")), "a picture is shown with its size");
    showAndWait(rowFor(files.path(), true));
    check(!pane.showsImage() && pane.contentText().isEmpty(), "a folder shows its details only");
    showAndWait(rowFor(files.filePath(QStringLiteral("gone.txt"))));
    check(pane.contentText().isEmpty(), "a missing file is a note, not an error");
    // Content searches (#66): the matching lines, bounded to the first MiB; the whole file shows each matching line
    // marked, past that bound, and steps through them.
    {
        QByteArray big;
        for (int i = 1; i <= 50; ++i) big += (i % 10 == 0 ? QByteArray("a needle here\n") : QByteArray("plain line\n"));
        while (big.size() < (1 << 20) + 1000) big += QByteArray(100, 'x') + '\n';
        big += "the far needle\n";
        const int farLine = static_cast<int>(big.count('\n'));
        const ev::Row found = rowFor(write(QStringLiteral("needles.txt"), big));
        const auto showContent = [&] {
            QEventLoop loop;
            const auto c = QObject::connect(&pane, &PreviewPane::loaded, &loop, &QEventLoop::quit);
            QTimer::singleShot(20000, &loop, &QEventLoop::quit);
            pane.preview(&found, QStringLiteral("content:needle"));
            loop.exec();
            QObject::disconnect(c);
            QCoreApplication::processEvents();
        };
        pane.setWholeFile(false);
        showContent();
        const QString excerpts = pane.contentText();
        check(excerpts.startsWith(QStringLiteral("10:1: a needle here")) && excerpts.count(QLatin1Char('\n')) == 4 && !excerpts.contains(QStringLiteral("far")),
              "a content search previews the matching lines of the first MiB");
        QEventLoop loop;
        const auto c = QObject::connect(&pane, &PreviewPane::loaded, &loop, &QEventLoop::quit);
        QTimer::singleShot(20000, &loop, &QEventLoop::quit);
        pane.setWholeFile(true);
        loop.exec();
        QObject::disconnect(c);
        QCoreApplication::processEvents();
        const QList<int> want = {10, 20, 30, 40, 50, farLine};
        if (pane.matchLines() != want)
            std::printf("  whole file: %lld matches, text %lld chars, label %s\n", static_cast<long long>(pane.matchLines().size()),
                        static_cast<long long>(pane.contentText().size()), qPrintable(pane.matchText()));
        check(pane.matchLines() == want && pane.contentText().size() > (1 << 20) && pane.currentLine() == 10 &&
                  pane.matchText().contains(QStringLiteral("match 1 of 6")),
              "the whole file is shown past the first MiB with every matching line, at the first");
        pane.nextMatch();
        const int second = pane.currentLine();
        for (int i = 0; i < 4; ++i) pane.nextMatch();
        const int last = pane.currentLine();
        pane.nextMatch();
        const int stays = pane.currentLine();
        pane.previousMatch();
        check(second == 20 && last == farLine && stays == farLine && pane.currentLine() == 50,
              "Next and Previous step through the matches, and stop at the ends");
        pane.setWholeFile(false);
        pane.preview(nullptr);
    }
    // A named pipe would block a reader forever; it must not.
#ifdef Q_OS_UNIX
    const QString fifo = files.filePath(QStringLiteral("pipe.txt"));
    if (mkfifo(QFile::encodeName(fifo).constData(), 0600) == 0) {
        QElapsedTimer timer;
        timer.start();
        ev::Row pipe = rowFor(fifo);
        showAndWait(pipe);
        check(timer.elapsed() < 3000 && pane.contentText().isEmpty(), "a named pipe is not read");
    }
#endif
    // The properties that came with the row are shown.
    ev::Row song = rowFor(write(QStringLiteral("song.mp3"), "not really"));
    song.hasProps = true;
    song.props.title = QStringLiteral("Blue <Monday>");
    song.props.artist = QStringLiteral("New Order");
    song.props.lengthMs = 449000;
    song.props.audioBitrate = 320;
    showAndWait(song);
    check(pane.details().contains(QStringLiteral("Blue &lt;Monday&gt;")) && pane.details().contains(QStringLiteral("7:29")) &&
              pane.details().contains(QStringLiteral("320 kbps")),
          "tags are shown, and escaped");
    // A row's properties as the backend writes them (pinned by props::store::tests::the_wire_layout_is_the_one_the_window_reads),
    // decoded to the end, and shown in the columns appended for them.
    {
        ev::Props wire;
        const bool decoded = ev::decodeProps(QByteArray::fromHex("a00f000000000000070000000000000004000000536f6e67ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff000000000000000000000000000000000000000000000000d007000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000ffffffffffffffffffffffffffffffffffffffffffffffff0000000000000000ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff0400000043616c6dffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff000000000000000000000000780000000000000000000000000000000000000000000000000000000000000000000000ffffffff03000000312e32ffffffffffffffff060000005369676e6572090000000000000000000000000000000b000000000000000000000000000000ffffffff03000000416e6e0d000000000000000000000000000000024b"), &wire);
        check(decoded && wire.title == QStringLiteral("Song") && wire.mood == QStringLiteral("Calm") && wire.beatsPerMinute == 120 &&
                  wire.productVersion == QStringLiteral("1.2") && wire.signatureName == QStringLiteral("Signer") && wire.signatureTime == 9 && wire.datePrinted == 11 && wire.to == QStringLiteral("Ann") && wire.dateSent == 13 && wire.subtitleTracks == 2 && wire.rating == 75,
              "the window reads a row's properties as the backend writes them, to the last field");
        ev::Row shown;
        shown.size = 4000;
        shown.hasProps = true;
        shown.props = wire;
        check(ResultModel::rowValue(shown, ResultModel::Mood).toString() == QStringLiteral("Calm") &&
                  ResultModel::rowValue(shown, ResultModel::BeatsPerMinute).toInt() == 120 &&
                  ResultModel::rowValue(shown, ResultModel::ProductVersion).toString() == QStringLiteral("1.2") &&
                  ResultModel::rowValue(shown, ResultModel::SignatureName).toString() == QStringLiteral("Signer") &&
                  ResultModel::rowValue(shown, ResultModel::Rating).toString() == QStringLiteral("★★★★") && ResultModel::sortKeyOf(ResultModel::Rating) == ev::SortRating &&
                  ResultModel::rowValue(shown, ResultModel::To).toString() == QStringLiteral("Ann") && ResultModel::sortKeyOf(ResultModel::To) == ev::SortTo &&
                  ResultModel::rowValue(shown, ResultModel::TotalBitrate).toString() == QStringLiteral("16 kbps") &&
                  ResultModel::columnTitle(ResultModel::FileVersion) == QStringLiteral("Version") && ResultModel::sortKeyOf(ResultModel::Mood) == ev::SortMood,
              "the reader's other properties have columns: Mood, Beats Per Minute, Product Version, Digital Signature Name, To, Total Bitrate...");
    }
    // In the window: showing the pane, then moving to a row.
    window.show();  // it was closed to test the saved tabs
    // A row selected the way the keyboard does it (only the visible columns) is still a selected row to the window.
    settle([&] { window.runSearch(); });
    view->setCurrentIndex(model->index(0, 0));
    view->setFocus();
    for (const auto type : {QEvent::KeyPress, QEvent::KeyRelease}) {
        QKeyEvent e(type, Qt::Key_Down, Qt::NoModifier);
        QCoreApplication::sendEvent(view, &e);
    }
    check(window.selectedCount() == 1 && view->currentIndex().row() == 1, "keyboard selection works with most columns hidden");
    // The movement commands, reached by their keys: in the list, and from the search box.
    if (model->rowCount() >= 6) {
        window.selectOnly(0);
        window.activateWindow();
        view->setFocus();
        QCoreApplication::processEvents();
        auto press = [&](int key, Qt::KeyboardModifiers mods) { QWidget *to = QApplication::focusWidget();
            return to && qt_sendShortcutOverrideEvent(to, 0, key, mods, QString(), false, 1);
        };
        press(Qt::Key_Down, Qt::NoModifier);
        check(window.selectedCount() == 1 && view->currentIndex().row() == 1, "Item Down moves the selection one row down");
        press(Qt::Key_Down, Qt::ShiftModifier);
        check(window.selectedCount() == 2 && view->currentIndex().row() == 2, "Item Down Extend adds the row");
        press(Qt::Key_Down, Qt::ControlModifier);
        check(window.selectedCount() == 2 && view->currentIndex().row() == 3, "Focus Down moves the focus and keeps the selection");
        press(Qt::Key_Space, Qt::ControlModifier);
        check(window.selectedCount() == 3, "Toggle Focus Selection adds the focused row");
        press(Qt::Key_Space, Qt::NoModifier);
        check(window.selectedCount() == 1 && view->currentIndex().row() == 3, "Select Focus selects only the focused row");
        press(Qt::Key_Home, Qt::NoModifier);
        check(view->currentIndex().row() == 0 && window.selectedCount() == 1, "Start of List goes to the first row");
        window.searchBox()->setFocus();
        QCoreApplication::processEvents();
        // As in Everything 1.5: Down in the search box goes to the results, so Ctrl+A and typing act on the list (#95).
        const bool shortcut = press(Qt::Key_Down, Qt::NoModifier);
        if (!shortcut) {
            QKeyEvent down(QEvent::KeyPress, Qt::Key_Down, Qt::NoModifier);
            QApplication::sendEvent(window.searchBox(), &down);
        }
        check(!shortcut && QApplication::focusWidget() == view && view->currentIndex().isValid() && window.selectedCount() == 1, "Down in the search box moves the focus to the results");
    }
    // Hot item, parent and the other targets.
    if (model->rowCount() >= 6) {
        window.selectOnly(0);
        const QPoint over = view->visualRect(model->index(3, 0)).center();
        QMouseEvent move(QEvent::MouseMove, QPointF(over), view->viewport()->mapToGlobal(QPointF(over)), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(view->viewport(), &move);
        const QString hotName = model->data(model->index(3, ResultModel::Name), Qt::DisplayRole).toString();
        const QString hotPath = QString::fromUtf8(model->row(3)->path);
        QApplication::clipboard()->clear();
        window.runCommand(QStringLiteral("Result List/Hot Item/Copy Name"));
        check(QApplication::clipboard()->text() == hotName && window.selectedCount() == 1, "Hot Item > Copy Name copies the name of the item under the mouse, not the selection");
        // Rename asks about the one it is for, not the current one (#347).
        const auto askedToRename = [&](const QString &command) {
            QString asked = QStringLiteral("(no dialog)");
            QTimer poll;
            QObject::connect(&poll, &QTimer::timeout, [&] {
                auto *dialog = qobject_cast<QInputDialog *>(QApplication::activeModalWidget());
                if (!dialog) return;
                poll.stop();
                asked = dialog->textValue();
                dialog->reject();
            });
            poll.start(50);
            window.runCommand(command);
            if (auto *field = window.findChild<QLineEdit *>(QStringLiteral("renameField"))) {
                asked = field->text();
                QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
                QCoreApplication::sendEvent(field, &escape);
            }
            return asked;
        };
        check(askedToRename(QStringLiteral("Result List/Hot Item/Rename")) == hotName, "Hot Item > Rename asks about the item under the mouse, not the current one");
        view->selectionModel()->setCurrentIndex(model->index(2, 0), QItemSelectionModel::NoUpdate);
        check(askedToRename(QStringLiteral("File/Rename")) == model->data(model->index(0, ResultModel::Name), Qt::DisplayRole).toString(),
              "Rename asks about the file that is selected when another one is the current one");
        window.selectOnly(0);
        // (On a real desktop the dialogs made the mouse leave the list.)
        QCoreApplication::processEvents();
        QCoreApplication::sendEvent(view->viewport(), &move);
        window.runCommand(QStringLiteral("Result List/Hot Item/Select"));
        check(window.selectedCount() == 2, "Hot Item > Select adds it");
        window.runCommand(QStringLiteral("Result List/Hot Item/Toggle Select"));
        check(window.selectedCount() == 1, "Hot Item > Toggle Select takes it away again");
        window.runCommand(QStringLiteral("Result List/Hot Item Parent/Copy"));
        const QStringList parentFiles = clipboardFiles();
        // The same folder whatever its slashes (Windows paths come back with backslashes, a URL's with slashes).
        const auto samePath = [](const QString &a, const QString &b) {
            return QDir::cleanPath(QDir::fromNativeSeparators(a)).compare(QDir::cleanPath(QDir::fromNativeSeparators(b)), Qt::CaseInsensitive) == 0;
        };
        check(parentFiles.size() == 1 && samePath(parentFiles.first(), QFileInfo(hotPath).absolutePath()), "Hot Item Parent > Copy copies the folder the hot item is in");
        window.runCommand(QStringLiteral("Result List/Parent/Copy"));
        const QStringList parents = clipboardFiles();
        check(parents.size() == 1 && samePath(parents.first(), QString::fromUtf8(model->row(0)->parent())), "Parent > Copy copies the folder the selected item is in");
        QEvent leave(QEvent::Leave);
        QCoreApplication::sendEvent(view->viewport(), &leave);
        window.runCommand(QStringLiteral("Result List/Hot Item/Copy Name"));
        check(QApplication::clipboard()->text() != hotName || window.selectedCount() == 1, "with the mouse away there is no hot item");
        window.selectOnly(0);
        window.runCommand(QStringLiteral("File/Explore Path in Everywhere"));
        check(window.query().startsWith(QStringLiteral("parent:\"")), "Explore Path searches for what is directly in the folder");
        window.setQuery(QStringLiteral("abc"));
        window.runCommand(QStringLiteral("View/Find Size Duplicates"));
        check(window.query() == QStringLiteral("abc") && window.findDuplicateProperty() == QStringLiteral("size"), "Find Size Duplicates preserves the visible query as native E0 does");
        window.runCommand(QStringLiteral("View/Find Name Duplicates"));
        check(window.query() == QStringLiteral("abc") && window.findDuplicateProperty() == QStringLiteral("name"), "Find Name Duplicates replaces the active duplicate mode");
        window.runCommand(QStringLiteral("View/Clear Find Duplicates"));
        check(window.query() == QStringLiteral("abc") && window.findDuplicateProperty().isEmpty(), "Clear Find Duplicates clears the mode without altering the query");

        // Find Size Duplicates sorts by size, so each group is together, and a line marks where a group starts
        // (Everything's dupe_lines); dupe_keep_sort keeps the sort, and then no lines are drawn.
        {
            QTemporaryDir dupes(indexedTestFolder() + QStringLiteral("/ev-dupes-XXXXXX"));
            const QString tag = QFileInfo(dupes.path()).fileName();
            for (const auto &[name, size] : QList<QPair<QString, int>>{{QStringLiteral("a"), 10}, {QStringLiteral("b"), 10}, {QStringLiteral("c"), 20}, {QStringLiteral("d"), 20}, {QStringLiteral("e"), 30}}) {
                QFile file(dupes.path() + QLatin1Char('/') + tag + QLatin1Char('-') + name + QStringLiteral(".txt"));
                if (file.open(QIODevice::WriteOnly)) file.write(QByteArray(size, 'x'));
            }
            const Options before = window.options();
            window.setQuery(tag + QStringLiteral(" ext:txt"));
            settle([&] { window.sortBy(ResultModel::Name); });
            for (int i = 0; i < 300 && model->rowCount() != 5; ++i) {
                QThread::msleep(100);
                settle([&] { window.runSearch(); });
            }
            settle([&] { window.runCommand(QStringLiteral("View/Find Size Duplicates")); });
            QList<quint64> sizes;
            QList<bool> starts;
            for (int r = 0; r < model->rowCount(); ++r) {
                const ev::Row *row = model->waitForRow(r);
                sizes << (row ? row->size : 0);
                starts << model->index(r, 0).data(ResultModel::DupeStartRole).toBool();
            }
            if (sizes.size() != 4 || starts != QList<bool>({false, false, true, false}))
                std::printf("  dupes: %lld rows, sort column %d\n", static_cast<long long>(sizes.size()), window.sortColumn());
            check(window.sortColumn() == ResultModel::Size && sizes.size() == 4 && sizes[0] == sizes[1] && sizes[2] == sizes[3] && sizes[1] != sizes[2],
                  "Find Size Duplicates sorts by size, so the files of each size are together");
            check(starts == QList<bool>({false, false, true, false}), "a line is drawn where one group of duplicates ends and the next begins");
            Options off = before;
            off.dupeLines = false;
            window.applyOptions(off);
            settle([&] { window.runSearch(); });
            check(model->rowCount() == 4 && !model->index(2, 0).data(ResultModel::DupeStartRole).toBool(), "with duplicate lines off, none is drawn");
            Options keep = before;
            keep.dupeKeepSort = true;
            window.applyOptions(keep);
            settle([&] { window.runCommand(QStringLiteral("View/Clear Find Duplicates")); });
            settle([&] { window.sortBy(ResultModel::Name); });
            settle([&] { window.runCommand(QStringLiteral("View/Find Size Duplicates")); });
            check(window.sortColumn() == ResultModel::Name && model->rowCount() == 4 && !model->index(2, 0).data(ResultModel::DupeStartRole).toBool(),
                  "with Keep sort the list stays sorted as it was, and no lines are drawn");
            window.applyOptions(before);
            settle([&] { window.runCommand(QStringLiteral("View/Clear Find Duplicates")); });
            // A dupe: typed in the search draws the same lines while the list is sorted by its property (#101).
            const auto typedStarts = [&] {
                QList<bool> list;
                for (int r = 0; r < model->rowCount(); ++r) {
                    model->waitForRow(r);
                    list << model->index(r, 0).data(ResultModel::DupeStartRole).toBool();
                }
                return list;
            };
            window.setQuery(tag + QStringLiteral(" ext:txt dupe:size"));
            settle([&] { window.sortBy(ResultModel::Size); });
            for (int i = 0; i < 100 && model->rowCount() != 4; ++i) {
                QThread::msleep(100);
                settle([&] { window.runSearch(); });
            }
            const QList<bool> bySize = typedStarts();
            check(bySize == QList<bool>({false, false, true, false}), "dupe:size typed in the search draws a line where each size group starts, sorted by size");
            settle([&] { window.sortBy(ResultModel::Name); });
            const QList<bool> byName = typedStarts();
            check(byName.size() == 4 && !byName.contains(true), "sorted by another column, a typed dupe: draws no lines");
            window.setQuery(tag + QStringLiteral(" ext:txt dupe:size;name"));
            settle([&] { window.sortBy(ResultModel::Size); });
            check(!typedStarts().contains(true), "a dupe: on several properties draws no lines");
            window.applyOptions(off);
            window.setQuery(tag + QStringLiteral(" ext:txt dupe:size"));
            settle([&] { window.runSearch(); });
            check(model->rowCount() == 4 && !typedStarts().contains(true), "with duplicate lines off, a typed dupe: draws none");
            window.applyOptions(before);
            if (bySize != QList<bool>({false, false, true, false}) || byName.contains(true))
                std::printf("  typed dupes: %lld rows, sort %d\n", static_cast<long long>(model->rowCount()), window.sortColumn());
            settle([&] { window.sortBy(ResultModel::Name); });
        }
        {
            // Both are on the Results page of the Options.
            OptionsDialog dialog(Options(), socket);
            QCheckBox *lines = nullptr, *keep = nullptr;
            for (QCheckBox *b : dialog.findChildren<QCheckBox *>()) {
                const QString text = QString(b->text()).remove(QLatin1Char('&'));
                if (text == QLatin1String("Show duplicate group lines")) lines = b;
                if (text == QLatin1String("Keep sort when finding duplicates")) keep = b;
            }
            const bool defaults = lines && keep && lines->isChecked() && !keep->isChecked();
            if (lines) lines->setChecked(false);
            if (keep) keep->setChecked(true);
            const Options chosen = dialog.options();
            check(defaults && !chosen.dupeLines && chosen.dupeKeepSort,
                  "the Options have Show duplicate group lines (on) and Keep sort when finding duplicates (off), and they set both");
        }
        window.setQuery(QString());
        settle([&] { window.runSearch(); });
    }
    // Custom Open: the command of Options > Context Menu, run for each selected item.
    if (model->rowCount() >= 1) {
        QTemporaryDir out;
        const QString written = out.path() + QStringLiteral("/path.txt");
        Options custom;
#ifdef Q_OS_WIN
        custom.customCommands.insert(QStringLiteral("Custom Open 2"), QStringLiteral("cmd /c \"echo %1>") + QDir::toNativeSeparators(written) + QStringLiteral("\""));
#else
        custom.customCommands.insert(QStringLiteral("Custom Open 2"), QStringLiteral("/bin/sh -c \"echo '%1' > '") + written + QStringLiteral("'\""));
#endif
        window.applyOptions(custom);
        window.selectOnly(0);
        check(window.runCommand(QStringLiteral("File/Custom Open 2")), "Custom Open 2 is a command");
        for (int wait = 0; wait < 600 && QFileInfo(written).size() == 0; ++wait) {
            QEventLoop pause;
            QTimer::singleShot(50, &pause, &QEventLoop::quit);
            pause.exec();
        }
        QFile result(written);
        check(result.open(QIODevice::ReadOnly) && QString::fromUtf8(result.readAll()).trimmed() == QString::fromUtf8(model->row(0)->path), "it runs the command with the path of the selected item");
        OptionsDialog contextDialog(custom, socket);
        check(contextDialog.options().customCommands == custom.customCommands, "the Context Menu page keeps the commands");
        window.applyOptions(Options());
    }
    // Advanced Sort: several keys, decided by the service; and mixing files and folders.
    if (wanted("22")) section22(context);
    // Run History: the window over the service's history.
    if (wanted("23")) section23(context);


    Options withPreview;
    withPreview.showPreview = true;
    window.applyOptions(withPreview);
    window.setQuery(QStringLiteral("ext:rs"));
    settle([&] { window.runSearch(); });
    for (const auto type : {QEvent::KeyPress, QEvent::KeyRelease}) {
        QKeyEvent e(type, Qt::Key_Down, Qt::NoModifier);
        QCoreApplication::sendEvent(view, &e);
    }
    for (int i = 0; i < 300 && !window.preview()->details().contains(QStringLiteral(".rs")); ++i) {
        QEventLoop pause;
        QTimer::singleShot(100, &pause, &QEventLoop::quit);
        pause.exec();
    }
    check(window.preview()->isVisible() && window.preview()->details().contains(QStringLiteral(".rs")),
          "the window shows the pane and fills it for the current row");
    window.applyOptions(Options());
    check(!window.preview()->isVisible(), "and hides it again");

    // The command line, in Everything's words.
    int column = -1, order = -1;
    check(CommandLine::sortFor(QStringLiteral("size-descending"), &column, &order) && column == ResultModel::Size && order == 1 &&
              CommandLine::sortFor(QStringLiteral("Date-Modified"), &column, &order) && column == ResultModel::Modified && order == -1 &&
              CommandLine::sortFor(QStringLiteral("name-ascending"), &column, &order) && order == 0 && !CommandLine::sortFor(QStringLiteral("colour"), &column, &order),
          "sort names are understood");
    CommandLine request;
    request.hasSearch = true;
    request.search = QStringLiteral("ext:rs");
    request.hasSort = true;
    request.sort = QStringLiteral("size-descending");
    request.matchCase = 1;
    request.newTab = true;
    request.activation = QStringLiteral("token-1");
    CommandLine copy;
    check(CommandLine::fromBytes(request.toBytes(), &copy) && copy.search == request.search && copy.sort == request.sort &&
              copy.matchCase == 1 && copy.newTab && copy.activation == request.activation && !CommandLine::fromBytes(request.toBytes() + "x", &copy) &&
              !CommandLine::fromBytes(QByteArray("garbage"), &copy),
          "a request survives the trip, and damaged ones are refused");
    const int tabsBeforeRequest = window.tabCount();
    QString why;
    settle([&] { window.applyCommandLine(request, &why); });
    check(window.tabCount() == tabsBeforeRequest + 1 && window.query() == QStringLiteral("ext:rs") && why.isEmpty() &&
              view->horizontalHeader()->sortIndicatorSection() == ResultModel::Size &&
              view->horizontalHeader()->sortIndicatorOrder() == Qt::DescendingOrder,
          "a request opens a tab with its search and order");
    CommandLine bad;
    bad.hasSort = true;
    bad.sort = QStringLiteral("colour");
    settle([&] { check(!window.applyCommandLine(bad, &why) && why.contains(QStringLiteral("colour")), "a sort we do not have is reported"); });
    // And between two instances.
    {
        SingleInstance server;
        const QString name = QStringLiteral("everywhere-gui-test-%1").arg(QCoreApplication::applicationPid());
        CommandLine got;
        bool received = false;
        QObject::connect(&server, &SingleInstance::received, &server, [&](const CommandLine &r) {
            got = r;
            received = true;
        });
        check(server.listen(name) && !SingleInstance().listen(name), "one instance listens, a second cannot");
#ifdef Q_OS_UNIX
        // Another account must not be able to take its place, or to ask.
        const QFileInfo socket(SingleInstance::address(name)), folder(socket.absolutePath());
        check(socket.exists() && folder.ownerId() == ::getuid() && !(folder.permissions() & (QFile::ReadGroup | QFile::WriteGroup | QFile::ExeGroup | QFile::ReadOther | QFile::WriteOther | QFile::ExeOther)),
              "the window listens in a folder only its account can enter");
#endif
        // Sent from another thread, as another process would: a Windows pipe takes its next client only once the
        // server's event loop has run, which a blocking send on this same thread would never let happen.
        // A Qt thread, not a bare std::thread: Qt adopts a foreign thread that uses a socket and tidies up after it as
        // the thread ends, which crashed now and then under load (2026-11-26).
        std::unique_ptr<QThread> sender(QThread::create([&] { SingleInstance::forward(name, request); }));
        sender->start();
        for (int i = 0; i < 600 && !received; ++i) {
            QEventLoop pause;
            QTimer::singleShot(50, &pause, &QEventLoop::quit);
            pause.exec();
        }
        sender->wait();
        check(received && got.search == QStringLiteral("ext:rs"), "a request reaches the running instance");
    }
    check(!SingleInstance::forward(QStringLiteral("everywhere-gui-nobody-home"), request), "no instance: nothing to hand it to");
    {
        // However quickly the window takes them and closes the connection, each one counts as taken.
        SingleInstance server;
        const QString name = QStringLiteral("everywhere-gui-quick-%1").arg(QCoreApplication::applicationPid());
        int taken = 0;
        QObject::connect(&server, &SingleInstance::received, &server, [&](const CommandLine &) { ++taken; });
        const bool listens = server.listen(name);
        std::atomic<int> handed{0};
        std::unique_ptr<QThread> sender(QThread::create([&] {
            for (int i = 0; i < 300; ++i) handed += SingleInstance::forward(name, request);
        }));
        QElapsedTimer since;
        since.start();
        sender->start();
        while ((!sender->isFinished() || taken < handed) && since.elapsed() < 20000) QApplication::processEvents(QEventLoop::AllEvents, 5);
        sender->wait();
        if (taken != 300 || handed != 300) std::printf("  taken %d, handed over %d\n", taken, handed.load());
        check(listens && taken == 300 && handed == 300, "and each of many requests in a row is taken by the running instance");
    }

    // Filters are the user's to define.
    Options filtered;
    filtered.filters = {{QStringLiteral("Everything"), QString()}, {QStringLiteral("Rust"), QStringLiteral("ext:rs")}};
    window.applyOptions(filtered);
    check(window.filterCount() == 2, "filters come from the options");
    window.setQuery(QString());
    // Counted again on both sides of it: a program being compiled on this machine makes and removes .rs files.
    auto countNow = [&] {
        ev::Client probe(socket);
        ev::Results page;
        QString error;
        return probe.search(QStringLiteral("ext:rs"), ev::Fresh, 0, 0, 0, 1, &page, &error) ? int(page.total) : -1;
    };
    const int rsBefore = countNow();
    settle([&] { window.setFilter(1); });
    const int rsAfter = countNow(), rsFound = model->rowCount();
    if (rsFound != rsBefore) std::printf("filter rows %d, .rs rows %d then %d, query \"%s\"\n", rsFound, rsBefore, rsAfter, qPrintable(window.query()));
    check(rsBefore > 0 && rsFound >= qMin(rsBefore, rsAfter) && rsFound <= qMax(rsBefore, rsAfter), "a filter adds its search");
    {
        OptionsDialog dialog(filtered, socket);
        check(dialog.options().filters == filtered.filters, "the Options dialog keeps the filters");
    }
    window.applyOptions(Options());
    settle([&] { window.setFilter(0); });

    // The default filters have keys: Ctrl+Alt and a letter, and the filter list is right of the search box.
    if (wanted("26")) section26(context);

    // Bookmarks: a search kept under a name, opened later in a tab of its own.
    window.setQuery(QStringLiteral("ext:toml"));
    window.addBookmarkNamed(QStringLiteral("Config files"));
    const QList<Bookmark> saved = loadBookmarks();
    check(saved.size() == 1 && saved[0].name == QStringLiteral("Config files") && saved[0].state.query == QStringLiteral("ext:toml"),
          "a bookmark is saved");
    settle([&] { window.newTab(); });
    if (!saved.isEmpty()) settle([&] { window.openBookmark(saved[0]); });
    check(window.query() == QStringLiteral("ext:toml") && findsWhat(QStringLiteral("ext:toml")), "and opens as the search it was");
    if (wanted("27")) section27(context);
    // History keeps what was searched for, newest first, without repeats.
    window.setQuery(QStringLiteral("ext:rs"));
    window.rememberSearch();
    window.setQuery(QStringLiteral("ext:toml"));
    window.rememberSearch();
    window.setQuery(QStringLiteral("ext:rs"));
    window.rememberSearch();
    check(window.history().value(0) == QStringLiteral("ext:rs") && window.history().value(1) == QStringLiteral("ext:toml") &&
              window.history().count(QStringLiteral("ext:rs")) == 1 && loadHistory().value(0) == QStringLiteral("ext:rs"),
          "searches are remembered");
    // Duplicating a tab.
    const int tabsBefore = window.tabCount();
    settle([&] { window.duplicateTab(window.currentTab()); });
    check(window.tabCount() == tabsBefore + 1 && window.query() == QStringLiteral("ext:rs"), "a tab can be duplicated");

    if (wanted("28")) section28(context);
    // Options that change what the window does.
    if (wanted("29")) section29(context);
    // A slow search: progress arrives, the bar shows, cancelling stops it, and replacing it asks first.
    if (wanted("30")) section30(context);
    // A refresh when the index changes updates the list where it is; a new search replaces it. Pages next to the one
    // wanted come with it.
    if (wanted("31")) section31(context);
    // "Loading...": the model says so while a search is out, and stops when the rows are there.
    if (wanted("32")) section32(context);
    // The History menu and the search box's icon.
    if (wanted("33")) section33(context);
    // The filter box: its menu, the filter bar and status bar switches, the filter editor and the keys that step through filters.
    if (wanted("34")) section34(context);
    // Access letters must focus the same fields as E0, not just paint an underline.
    if (wanted("35")) section35(context);
    // Canonical Options locations, access letters, and stored-value polarity.
    if (wanted("36")) section36(context);
    // Results click modes are behavior, not just saved checkbox values.
    if (wanted("37")) section37(context);
    // The native INI supplies virtual keys where Wine's displayed keyboard-layout names are misleading.
    if (wanted("38")) section38(context);
    // Native tooltip profiles and plain-text rendering remain independent of desktop style defaults.
    if (wanted("39")) section39(context);
    // Newly added Options controls inherit the measured tooltip controller and retain native source IDs.
    if (wanted("40")) section40(context);
    // Restore Defaults is available only on pages with editable settings and never applies policies itself.
    if (wanted("41")) section41(context);
    // Native Indexes help includes disabled legacy controls without making them editable.
    if (wanted("42")) section42(context);
    // Advanced edits and resets are transactions, including when Cancel closes the dialog.
    if (wanted("43")) section43(context);
    // Export formats preserve values rather than re-exporting rounded cells.
    if (wanted("44")) section44(context);
    // A fresh export connection must use the file list, not silently export the machine's index.
    if (wanted("45")) section45(context);
    // The New Bookmark dialog and what opening a bookmark does.
    if (wanted("46")) section46(context);
    // Importing what Everything keeps.
    if (wanted("47")) section47(context);
    // Fonts and colors.
    if (wanted("48")) section48(context);
    // Result omissions.
    if (wanted("49")) section49(context);
    // The Type column and Ctrl+5.
    if (wanted("50")) section50(context);
    // Keys in the search box: Ctrl+Backspace deletes the word before the cursor, a double click selects a word.
    if (wanted("51")) section51(context);
    // Status bar and title formats.
    if (wanted("52")) section52(context);
    // The Home options: what a new tab starts with, and how launches open tabs.
    if (wanted("53")) section53(context);
    // Matching rules beyond case: punctuation left out, start of names, and they belong to the tab. Match Case off for
    // them: the command line request above opened a tab with -case, and the window is still on it.
    const bool caseWas = window.matchCaseAction()->isChecked();
    window.matchCaseAction()->setChecked(false);
    window.setQuery(QStringLiteral("cargotoml"));
    settle([&] { window.runSearch(); });
    const int plain = model->rowCount();
    window.setMatchOptionBits(8);  // ignore punctuation
    settle([&] { window.runSearch(); });
    const int ignoring = model->rowCount();
    if (plain != 0 || ignoring == 0 || window.matchOptions() != 8)
        std::printf("  punctuation: plain %d, ignoring %d, options %d, sent \"%s\", status \"%s\"\n", plain, ignoring, window.matchOptions(),
                    qPrintable(window.searchQuery()), qPrintable(window.statusText()));
    check(plain == 0 && ignoring > 0 && window.matchOptions() == 8, "Ignore Punctuation finds Cargo.toml from cargotoml");
    window.setQuery(QStringLiteral("cargo"));
    window.setMatchOptionBits(2 | 4);  // prefix and suffix: a whole word
    settle([&] { window.runSearch(); });
    const bool wholeWordsOnly = model->rowCount() > 0 && model->rowCount() < ignoring + 100000;
    window.setMatchOptionBits(0);
    window.matchCaseAction()->setChecked(caseWas);
    window.setQuery(QString());
    check(wholeWordsOnly && window.matchOptions() == 0, "the matching rules are switched off again");

    // Back, forward and home through entered searches; the history of suggestions; window sizes; files cut and pasted.
    if (wanted("54")) section54(context);

    // Undo, renaming many files, the status bar's options, an external file manager, Tab between box and list.
    if (wanted("55")) section55(context);

    // Typing in the list jumps to a name.
    if (wanted("56")) section56(context);

    // Thumbnails: pictures made from image files, shown in place of the icon; view modes and their keys.
    if (wanted("57")) section57(context);

    // Sorting from the keyboard, exporting what is listed, and the file actions.
    window.setQuery(QStringLiteral("ext:toml"));
    settle([&] { window.runSearch(); });
    settle([&] { window.sortBy(ResultModel::Size); });
    check(view->horizontalHeader()->sortIndicatorSection() == ResultModel::Size && view->horizontalHeader()->sortIndicatorOrder() == Qt::DescendingOrder,
          "Sort By Size sorts by size, biggest first");
    settle([&] { window.sortBy(ResultModel::Name); });
    {
        // An export of more than one page (256 rows) asks to be tried again when anything indexed changed between two.
        window.setQuery(QStringLiteral("ext:toml count:300"));
        settle([&] { window.runSearch(); });
        QTemporaryDir out;
        QFile list(out.filePath(QStringLiteral("list.txt")));
        QString why;
        bool exported = false;
        for (int i = 0; i < 100 && !exported && (i == 0 || why.contains(QStringLiteral("retry"))); ++i) exported = window.exportResults(list.fileName(), &why);
        const int lines = list.open(QIODevice::ReadOnly) ? list.readAll().count('\n') : -1;
        if (!exported || lines != model->rowCount()) std::printf("  export: %d lines of %d (%s)\n", lines, model->rowCount(), qPrintable(why));
        check(exported && lines == model->rowCount(), "an export of two pages has every result");
        // One page for the section, which does not try again.
        window.setQuery(QStringLiteral("ext:toml count:200"));
        settle([&] { window.runSearch(); });
    }
    if (wanted("58")) section58(context);
    // The section counts searches, and a rescan (another window's, perhaps) makes a list that follows the drive search again.
    window.setUpdateMode(2);
    {
        // Section 55 deletes and renames files, and the window refreshes its list half a second after that.
        QEventLoop pause;
        QTimer::singleShot(1000, &pause, &QEventLoop::quit);
        pause.exec();
        settle([&] { window.runSearch(); });
    }
    if (wanted("59")) section59(context);
    settle([&] { window.setUpdateMode(0); });
    // Everything's keyboard shortcuts, pressed one by one.
    if (wanted("60")) section60(context);
    // Everything's command line options, from real arguments.
    if (wanted("61")) section61(context);
    // es, the command line client, against this window's backend.
    if (wanted("62")) section62(context);
    // The window's ETP client against Everywhere's own ETP server.
    if (wanted("63")) section63(context);
    // The switches that act on the program itself, on copies of it.
    if (wanted("64")) section64(context);
    // Everything's SDK, calling Everywhere's answer to Everything's IPC.
    if (wanted("65")) section65(context);
    // Options that change what the window does.
    if (wanted("66")) section66(context);
    // What Options > General adds to Windows, and the switches that add or remove it.
    if (wanted("67")) section67(context);
    // The HTTP and ETP servers' Options pages.
    if (wanted("68")) section68(context);
    // Everything plug-ins in the plug-in host.
    if (wanted("69")) section69(context);
    // Ctrl+A in the search box after the window comes back from the tray (#95).
    window.searchBox()->setFocus();  // where the focus was when the window went to the tray, whatever ran before
    if (wanted("70")) section70(context);
    // Windows Property System properties as result columns (#35).
    if (wanted("71")) section71(context);
    // Translations drafted with AI, and suggesting better wording (#64).
    if (wanted("72")) section72(context);
    // What a screen reader is told (#140).
    if (wanted("73")) section73(context);
    if (wanted("74")) section74(context);
    if (wanted("75")) section75(context);
    // Text colors by column and by name (#153).
    if (wanted("76")) section76(context);
    // Everything's hidden settings: what each one does (#147).
    if (wanted("77")) section77(context);
    if (wanted("78")) section78(context);
    if (wanted("79")) section79(context);
    if (wanted("80")) section80(context);
    if (wanted("81")) section81(context);
    if (wanted("82")) section82(context);
    if (wanted("83")) section83(context);
    if (wanted("84")) section84(context);
    if (wanted("85")) section85(context);
    // The split view by its keys, and at random.
    if (wanted("86")) section86(context);
    if (wanted("87")) section87(context);
    if (wanted("88")) section88(context);
    if (wanted("89")) section89(context);
    if (wanted("90")) section90(context);
    if (wanted("91")) section91(context);
    if (wanted("92")) section92(context);
    if (wanted("93")) section93(context);
    if (wanted("94")) section94(context);
    if (wanted("95")) section95(context);
    failures += stuckBoxes;
    mark(false);
    std::printf("%d failed\n", failures);
    return failures == 0 ? 0 : 1;
}
