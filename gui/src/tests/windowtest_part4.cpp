#include "../settingsfile.h"
#include "i18n.h"
#include "files.h"
#include <atomic>
#include <thread>
#include <chrono>
#include <QAccessible>
#include <QDirIterator>
#include <QRandomGenerator>
#include <QStandardPaths>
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
#include <QCryptographicHash>
#include <QImage>
#include <QDateTimeEdit>
#include <QStackedWidget>
#include <QLabel>
#include <QCommandLineParser>
#include <QElapsedTimer>
#include <QDir>
#include <QSaveFile>
#include <QEventLoop>
#include <QIcon>
#include <QGuiApplication>
#include <QStyleHints>
#include <QPalette>
#include <QKeyEvent>
#include <QMimeData>
#include <QComboBox>
#include <QLocale>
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
#include <QProgressDialog>
#include <QThread>
#include <QInputDialog>
#include <QTimer>
#include <QSemaphore>
#include <QStorageInfo>
#include "longaction.h"
#include "slowreads.h"
#include <cstdio>
#include <sys/stat.h>
#ifdef Q_OS_LINUX
#include <fcntl.h>
#include <sys/xattr.h>
#include <unistd.h>
#endif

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
#include <QFileSystemModel>
#include <QTreeView>
#include <QImage>
#include <QLocalServer>
#include <QLocalSocket>
#include <QPointer>
#include <QDate>
#include <QProcess>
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
#include <QTemporaryDir>

#include <sys/stat.h>

#include "behavior.h"
#include "tooltips.h"
#include "choices.h"
#include "commandline.h"
#include "editdialogs.h"
#ifdef Q_OS_WIN
#include "windowshotkeys.h"
#endif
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
#ifdef Q_OS_WIN
#include "windowsclipboard.h"
#endif

void section51(WindowTestContext &ctx) {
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
        window.setQuery(QStringLiteral("alpha beta"));
        QLineEdit *box = window.searchBox();
        box->setFocus();
        box->setCursorPosition(box->text().size());
        QKeyEvent down(QEvent::KeyPress, Qt::Key_Backspace, Qt::ControlModifier);
        QApplication::sendEvent(box, &down);
        check(box->text() == QStringLiteral("alpha "), "Ctrl+Backspace deletes the previous word");
        window.setQuery(QString());
    }
}

void section52(WindowTestContext &ctx) {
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
        Options fmt;
        fmt.statusFormat = QStringLiteral("$o items, all $y!");
        fmt.statusSelectionFormat = QStringLiteral("$x of $o ($z) $$");
        fmt.statusItemFormat = QStringLiteral("name=$n|ext=$e|path=$p|full=$f|size=$s|type=$t|run=$r|v=$v");
        fmt.titleFormat = QStringLiteral("$s?{$s - }Everywhere$i?{ ($i)} v$v $o");
        OptionsDialog dialog(fmt, socket);
        check(dialog.options() == fmt && dialog.options().statusItemFormat == fmt.statusItemFormat, "the status bar formats are kept by the dialog");
        window.applyOptions(fmt);
        window.setQuery(QStringLiteral("ext:toml"));
        settle([&] { window.runSearch(); });
        check(window.statusText().contains(QStringLiteral(" items, all ")) && window.statusText().endsWith(QLatin1Char('!')), "the status bar follows its format with nothing selected");
        check(window.windowTitle().startsWith(QStringLiteral("ext:toml - Everywhere v")) && !window.windowTitle().contains(QStringLiteral("()")), "the window title has the version and no empty instance");
        window.selectOnly(0);
        const QString one = window.statusText();
        // A path starts at the root: "/" here, a drive ("C:\") on Windows.
        const QRegularExpression rooted(QStringLiteral("\\|ext=toml\\|path=(/|[A-Za-z]:).*\\|full=(/|[A-Za-z]:)"));
        check(one.startsWith(QStringLiteral("name=")) && rooted.match(one).hasMatch() &&
                  one.contains(QStringLiteral("|type=")) && !one.contains(QStringLiteral("|type=|")) && one.contains(QStringLiteral("|v=")),
              "one selected item fills in its fields");
        if (model->rowCount() > 1) {
            view->selectionModel()->select(QItemSelection(model->index(0, 0), model->index(1, ResultModel::ColumnCount - 1)), QItemSelectionModel::ClearAndSelect);
            check(window.statusText().startsWith(QStringLiteral("2 of ")) && window.statusText().endsWith(QStringLiteral(" $")), "several selected items follow their format");
        }
        // Each field of one selected item as its column shows it; in the title, the totals, the version and the selection.
        {
            Options fields;
            fields.statusItemFormat = QStringLiteral("n=$n|m=$m|c=$c|a=$a|b=$b|d=$d|r=$r|u=$u");
            fields.titleFormat = QStringLiteral("$o|$y|$v|$x|$z");
            window.applyOptions(fields);
            const ev::Row *first = model->rowCount() > 0 ? model->waitForRow(0) : nullptr;
            for (int i = 0; i < model->rowCount(); ++i) model->waitForRow(i);  // $y needs every row
            window.selectOnly(0);
            auto cell = [&](int column) { return model->data(model->index(0, column), Qt::DisplayRole).toString(); };
            const QString want = QStringLiteral("n=%1|m=%2|c=%3|a=%4|b=%5|d=%6|r=%7|u=%8")
                                     .arg(cell(ResultModel::Name), cell(ResultModel::Modified), cell(ResultModel::Created), cell(ResultModel::Accessed),
                                          cell(ResultModel::Attributes), cell(ResultModel::RecentlyChanged), cell(ResultModel::RunCount), cell(ResultModel::DateRun));
            if (window.statusText() != want) std::printf("  item: %s\n  want: %s\n", qPrintable(window.statusText()), qPrintable(want));
            check(first && window.statusText() == want && !cell(ResultModel::Name).isEmpty() && !cell(ResultModel::Modified).isEmpty(),
                  "one selected item's name, dates, attributes and run history follow their format");
            const QStringList title = window.windowTitle().split(QLatin1Char('|'));
            const QString version = QCoreApplication::applicationVersion().isEmpty() ? QStringLiteral("0.0.0") : QCoreApplication::applicationVersion();
            if (title.size() != 5 || title[0] != QLocale().toString(model->rowCount()) || title[1].isEmpty() || title[2] != version || title[3] != QStringLiteral("1") ||
                (first && title[4] != ResultModel::formatSize(first->size)))
                std::printf("  title: %s (rows %d)\n", qPrintable(window.windowTitle()), model->rowCount());
            check(first && title.size() == 5 && title[0] == QLocale().toString(model->rowCount()) && !title[1].isEmpty() && title[2] == version && title[3] == QStringLiteral("1") &&
                      title[4] == ResultModel::formatSize(first->size),
                  "the window title's result count and size, version, and selection count and size");
            // $i is the name given with -instance, and empty for the default instance.
            Options named;
            named.titleFormat = QStringLiteral("$t$i?{ ($i)}");
            qApp->setProperty("everywhereInstance", QStringLiteral("work"));
            window.applyOptions(named);
            const QString withName = window.windowTitle();
            qApp->setProperty("everywhereInstance", QVariant());
            window.applyOptions(named);
            check(withName == QStringLiteral("Everywhere (work)") && window.windowTitle() == QStringLiteral("Everywhere"), "the window title's $i is the -instance name, and nothing without one");
            window.applyOptions(fmt);
        }
        Options hover;
        hover.rowMouseover = true;
        window.applyOptions(hover);
        check(view->hasMouseTracking() && view->styleSheet().contains(QStringLiteral("hover")), "the row under the mouse is highlighted when asked to");
        window.applyOptions(Options());
        check(!view->hasMouseTracking(), "and not otherwise");
    }
}

void section53(WindowTestContext &ctx) {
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
        Options home;
        home.homeRules = {1, 0, 2, 1, 0, 1, 0, 0, 0};  // case on, path off, regex on, prefix on
        home.homeFilter = QStringLiteral("Audio");
        home.homeFilterLast = false;
        home.switchToNewTabs = false;
        OptionsDialog dialog(home, socket);
        check(dialog.options() == home && dialog.options().homeRules == home.homeRules && dialog.options().homeFilter == QStringLiteral("Audio"),
              "the Home page keeps its choices");
        window.applyOptions(home);
        const int before = window.tabCount(), was = window.currentTab();
        settle([&] { window.newTab(); });
        const QString text = window.optionsText();
        check(text.contains(QStringLiteral("Case")) && text.contains(QStringLiteral("Regex")) && text.contains(QStringLiteral("Prefix")) &&
                  !text.contains(QStringLiteral("Path")) && window.filterList()->count() > 0,
              "a new tab starts with the Home rules");
        window.closeTab(window.currentTab());
        CommandLine launch;
        launch.hasSearch = true;
        launch.search = QStringLiteral("ext:toml");
        launch.newTab = true;
        settle([&] { window.applyCommandLine(launch); });
        check(window.tabCount() == before + 1 && window.currentTab() == was, "a launch tab opens in the background when asked to");
        home.switchToNewTabs = true;
        window.applyOptions(home);
        settle([&] { window.applyCommandLine(launch); });
        check(window.currentTab() == window.tabCount() - 1, "and in front by default");
        while (window.tabCount() > before) window.closeTab(window.tabCount() - 1);
        window.applyOptions(Options());
    }
}

void section54(WindowTestContext &ctx) {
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
        window.clearSearchHistory();
        check(window.history().isEmpty(), "clearing the search history empties it");
        for (const char *q : {"ext:toml", "ext:rs"}) {
            window.setQuery(QString::fromLatin1(q));
            window.rememberSearch();
        }
        window.setQuery(QStringLiteral("ext:md"));  // typed, not entered yet
        window.searchBack();
        check(window.query() == QStringLiteral("ext:rs"), "Back returns to the search before");
        window.searchBack();
        check(window.query() == QStringLiteral("ext:toml"), "Back again goes further");
        window.searchBack();
        check(window.query().isEmpty(), "Back from the first search empties the box");
        window.searchBack();
        check(window.query().isEmpty(), "and stops there");
        window.searchForward();
        check(window.query() == QStringLiteral("ext:toml"), "Forward brings the first search back");
        window.searchForward();
        window.searchForward();
        check(window.query() == QStringLiteral("ext:md"), "Forward comes back to what was typed when Back was used");
        window.searchHome();
        check(window.query().isEmpty() && window.navigationAt() >= 0, "Home empties the search");
        window.searchBack();
        check(window.query() == QStringLiteral("ext:md"), "Back from Home returns to the last search");
        // The key itself, after the first thing typed in a window, never entered.
        window.clearSearchHistory();
        window.setQuery(QString());
        const auto historyAction = [&](const QString &name) -> QAction * {
            for (QAction *a : window.findChildren<QAction *>()) if (a->text().remove(QLatin1Char('&')) == name && !a->shortcuts().isEmpty()) return a;
            return nullptr;
        };
        QAction *back = historyAction(QStringLiteral("Back")), *forward = historyAction(QStringLiteral("Forward"));
        check(back && forward && !back->isEnabled(), "with nothing searched yet there is no way back");
        window.setQuery(QStringLiteral("ext:md"));
        check(back && back->isEnabled(), "something typed can be gone back from");
        if (back) back->trigger();
        check(window.query().isEmpty() && forward && forward->isEnabled(), "Back clears the box after the first search");
        if (forward) forward->trigger();
        check(window.query() == QStringLiteral("ext:md"), "and Forward has what was typed");
        for (const char *q : {"ext:toml", "ext:rs"}) {
            window.setQuery(QString::fromLatin1(q));
            window.rememberSearch();
        }
        window.setQuery(QString());
        check(window.history().contains(QStringLiteral("ext:rs")) && !window.history().contains(QStringLiteral("ext:md")),
              "only searches that were entered are suggested");
        window.setQuery(QString());

        window.resizePreset(1);
        check(window.size() == QSize(512, 398), "Alt+1 makes the window 512 by 398");
        window.resizePreset(3);
        check(window.size() == QSize(768, 597), "Alt+3 makes the window 768 by 597");
        window.resizePreset(4);
        check(window.width() >= 640 && window.height() >= 400, "Alt+4 sizes the window to its contents");

        QStringList wanted = {"File/Properties:[Result List]Alt+Return", "File/New Window:Ctrl+N", "Edit/Cut:[Result List]Ctrl+X", "Edit/Paste:[Result List]Ctrl+V,[Result List]Shift+Ins",
                              "History/Back:Alt+Left,Back", "History/Forward:Alt+Right,Forward", "History/Home:Alt+Home,Home Page", "History/Search Suggestions:Ctrl+Space",
                              "Search Edit/Show All Search History:[Search Edit]Alt+Up,[Search Edit]Alt+Down", "History/Find Search History...:Ctrl+H", "History/Organize Search History...:Ctrl+Shift+H",
                              "Help/Everywhere Help:F1", "View/Window Size/Small:Alt+1", "View/Window Size/Auto Fit:Alt+4"};
        bool allThere = true;
        for (const QString &w : wanted) {
            const QString id = w.section(QLatin1Char(':'), 0, 0), keys = w.section(QLatin1Char(':'), 1);
            bool found = false;
            for (const CommandInfo &c : window.commands()) found |= c.id == id && c.defaults.join(QLatin1Char(',')) == keys;
            if (!found) std::printf("  missing command %s\n", qPrintable(w));
            allThere &= found;
        }
        check(allThere, "the history, window and file shortcuts are commands with Everything's keys");

        QTemporaryDir area;
        QDir(area.path()).mkpath(QStringLiteral("src/inner"));
        QDir(area.path()).mkpath(QStringLiteral("dest"));
        QFile one(area.path() + QStringLiteral("/src/a.txt"));
        if (one.open(QIODevice::WriteOnly)) one.write("alpha");
        one.close();
        QFile two(area.path() + QStringLiteral("/src/inner/b.txt"));
        if (two.open(QIODevice::WriteOnly)) two.write("beta");
        two.close();
        const QString dest = area.path() + QStringLiteral("/dest");
        auto pasted = Behavior::pasteInto(dest, {area.path() + QStringLiteral("/src/a.txt"), area.path() + QStringLiteral("/src/inner")}, false);
        check(pasted.done == 2 && QFile::exists(dest + QStringLiteral("/a.txt")) && QFile::exists(dest + QStringLiteral("/inner/b.txt")) &&
                  QFile::exists(area.path() + QStringLiteral("/src/a.txt")),
              "paste copies files and folders and keeps the originals");
        pasted = Behavior::pasteInto(dest, {area.path() + QStringLiteral("/src/a.txt")}, false);
        check(pasted.done == 0 && pasted.skipped.size() == 1, "paste never overwrites");
        pasted = Behavior::pasteInto(area.path() + QStringLiteral("/src/inner"), {area.path() + QStringLiteral("/src")}, true);
        check(pasted.done == 0 && pasted.skipped.size() == 1, "a folder is not pasted into itself");
        QFile::remove(dest + QStringLiteral("/a.txt"));
        pasted = Behavior::pasteInto(dest, {area.path() + QStringLiteral("/src/a.txt")}, true);
        check(pasted.done == 1 && QFile::exists(dest + QStringLiteral("/a.txt")) && !QFile::exists(area.path() + QStringLiteral("/src/a.txt")),
              "paste after cut moves the file");
        pasted = Behavior::pasteInto(dest, {area.path() + QStringLiteral("/src/gone.txt")}, false);
        check(pasted.done == 0 && pasted.skipped.size() == 1, "something that is gone is skipped, not an error");
        // A folder and a file in it, in either order: the file goes with the folder, and nothing is said to be gone (#381).
        bool along = true;
        QStringList both{area.path() + QStringLiteral("/src/pair"), area.path() + QStringLiteral("/src/pair/in.txt")};
        for (int turn = 0; turn < 2; ++turn) {
            const QString folder = area.path() + QStringLiteral("/dest%1").arg(turn);
            QDir().mkpath(folder);
            QDir().mkpath(area.path() + QStringLiteral("/src/pair"));
            QFile in(area.path() + QStringLiteral("/src/pair/in.txt"));
            along = along && in.open(QIODevice::WriteOnly);
            in.close();
            pasted = Behavior::pasteInto(folder, both, true);
            along = along && pasted.done == 1 && pasted.skipped.isEmpty() && QFile::exists(folder + QStringLiteral("/pair/in.txt")) &&
                    !QFile::exists(folder + QStringLiteral("/in.txt")) && !QFile::exists(area.path() + QStringLiteral("/src/pair"));
            std::reverse(both.begin(), both.end());
        }
        check(along, "a file inside a folder that is moved goes with it");

        window.setQuery(QStringLiteral("ext:toml"));
        settle([&] { window.runSearch(); });
        window.selectOnly(0);
        window.cutFilesToClipboard();
        const QMimeData *clip = QApplication::clipboard()->mimeData();
#ifdef Q_OS_WIN
        // On a screen it is the clipboard of Windows, with Explorer's move drop effect; without one it is the window's own.
        if (QGuiApplication::platformName() == QLatin1String("windows")) check(WindowsClipboard::isCutSelection(), "cut puts the files on the clipboard marked to be moved");
        else
#endif
        check(clip && clip->hasUrls() && clip->data(QStringLiteral("application/x-kde-cutselection")) == "1" &&
                  clip->data(QStringLiteral("x-special/gnome-copied-files")).startsWith("cut\n"),
              "cut puts the files on the clipboard marked to be moved");
        QApplication::clipboard()->clear();
        window.setQuery(QString());
    }
}

void section55(WindowTestContext &ctx) {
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
        QTemporaryDir area;
        const QString base = area.path();
        for (const char *n : {"x1.txt", "x2.txt", "x3.txt"}) {
            QFile f(base + QLatin1Char('/') + QString::fromLatin1(n));
            if (f.open(QIODevice::WriteOnly)) f.write("data");
        }
        QString why;
        const int renamed = window.renameMany({base + QStringLiteral("/x1.txt"), base + QStringLiteral("/x2.txt"), base + QStringLiteral("/x3.txt")},
                                              {QStringLiteral("a.txt"), QStringLiteral("x2.txt"), QStringLiteral("c.txt")}, &why);
        check(renamed == 2 && QFile::exists(base + QStringLiteral("/a.txt")) && QFile::exists(base + QStringLiteral("/x2.txt")) &&
                  QFile::exists(base + QStringLiteral("/c.txt")) && window.undoCount() >= 1,
              "renaming many files renames the ones that changed");
        const int before = window.undoCount();
        QString clash;
        const int none = window.renameMany({base + QStringLiteral("/a.txt")}, {QStringLiteral("c.txt")}, &clash);
        check(none == 0 && !clash.isEmpty() && window.undoCount() == before, "a rename onto an existing name is refused and not undoable");
        check(window.undo() && QFile::exists(base + QStringLiteral("/x1.txt")) && QFile::exists(base + QStringLiteral("/x3.txt")) &&
                  !QFile::exists(base + QStringLiteral("/a.txt")),
              "undo puts renamed files back");
#ifndef Q_OS_WIN
        // Names that the others give up, also in a circle; one that fails does not keep the rest (#358, #359).
        {
            QTemporaryDir names;
            const auto put = [&](const QString &name) { QFile f(names.filePath(name)); if (f.open(QIODevice::WriteOnly)) f.write(name.toUtf8()); };
            const auto has = [&](const QString &name) { QFile f(names.filePath(name)); return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QStringLiteral("-"); };
            QDir().mkdir(names.filePath(QStringLiteral("d")));
            for (const char *n : {"1", "2", "3", "a", "b", "c", "taken", "e", "f", "d/x", "d/y"}) put(QString::fromLatin1(n));
            const auto rename = [&](const QStringList &from, const QStringList &to, QString *said) {
                QStringList paths;
                for (const QString &name : from) paths << names.filePath(name);
                return window.renameMany(paths, to, said);
            };
            QString said;
            const int shifted = rename({QStringLiteral("1"), QStringLiteral("2"), QStringLiteral("3")}, {QStringLiteral("2"), QStringLiteral("3"), QStringLiteral("4")}, &said);
            check(shifted == 3 && said.isEmpty() && has(QStringLiteral("2")) == QLatin1String("1") && has(QStringLiteral("3")) == QLatin1String("2") && has(QStringLiteral("4")) == QLatin1String("3"),
                  "files take the names that others of them give up");
            const int turned = rename({QStringLiteral("a"), QStringLiteral("b"), QStringLiteral("c"), QStringLiteral("d/x"), QStringLiteral("d/y"), QStringLiteral("d")},
                                      {QStringLiteral("b"), QStringLiteral("c"), QStringLiteral("a"), QStringLiteral("y"), QStringLiteral("x"), QStringLiteral("dd")}, &said);
            const bool round = has(QStringLiteral("b")) == QLatin1String("a") && has(QStringLiteral("c")) == QLatin1String("b") && has(QStringLiteral("a")) == QLatin1String("c") &&
                               has(QStringLiteral("dd/y")) == QLatin1String("d/x") && has(QStringLiteral("dd/x")) == QLatin1String("d/y");
            check(turned == 6 && said.isEmpty() && round && QDir(names.path()).entryList({QStringLiteral(".everywhere*")}, QDir::AllEntries | QDir::Hidden).isEmpty(),
                  "files exchange their names in a circle, in a folder that is renamed with them too");
            check(window.undo() && has(QStringLiteral("a")) == QLatin1String("a") && has(QStringLiteral("b")) == QLatin1String("b") && has(QStringLiteral("d/x")) == QLatin1String("d/x"),
                  "and undo gives them their own back");
            const int others = rename({QStringLiteral("e"), QStringLiteral("a"), QStringLiteral("f")}, {QStringLiteral("taken"), QStringLiteral("e"), QStringLiteral("g")}, &said);
            check(others == 1 && has(QStringLiteral("e")) == QLatin1String("e") && has(QStringLiteral("a")) == QLatin1String("a") && has(QStringLiteral("g")) == QLatin1String("f") &&
                      has(QStringLiteral("taken")) == QLatin1String("taken") && said.contains(QLatin1String("2 / 3")),
                  "one that cannot be renamed keeps its name, the others are renamed, and it is said how many are not");
            const int twice = rename({QStringLiteral("b"), QStringLiteral("c"), QStringLiteral("b")}, {QStringLiteral("c"), QStringLiteral("b"), QStringLiteral("c")}, &said);
            check(twice == 2 && has(QStringLiteral("b")) == QLatin1String("c") && has(QStringLiteral("c")) == QLatin1String("b"), "a file that is in the list twice is renamed once");
            const int odd = rename({QStringLiteral("b"), QStringLiteral("c")}, {QStringLiteral("c"), QStringLiteral("x/y")}, &said);
            check(odd == 0 && has(QStringLiteral("b")) == QLatin1String("c") && has(QStringLiteral("c")) == QLatin1String("b") && said.contains(QLatin1String("2 / 2")), "nor does it wait for one whose new name is none");
            // A folder nothing can be taken out of.
            const QByteArray shut = QFile::encodeName(names.filePath(QStringLiteral("d")));
            ::chmod(shut.constData(), 0500);
            said.clear();
            const int deleted = MainWindow::deleteFiles({names.filePath(QStringLiteral("d/x")), names.filePath(QStringLiteral("g")), names.filePath(QStringLiteral("d/y")), names.filePath(QStringLiteral("a"))}, true, &said);
            const bool gone = !QFile::exists(names.filePath(QStringLiteral("g"))) && !QFile::exists(names.filePath(QStringLiteral("a")));
            check(::geteuid() == 0 || (deleted == 2 && gone && said.contains(QLatin1String("2 / 4"))), "files that cannot be deleted do not keep the others from it, and it is said how many stay");
            QString swap;
            const int none = rename({QStringLiteral("d/x"), QStringLiteral("d/y")}, {QStringLiteral("y"), QStringLiteral("x")}, &swap);
            check(::geteuid() == 0 || (none == 0 && has(QStringLiteral("d/x")) == QLatin1String("d/x") && has(QStringLiteral("d/y")) == QLatin1String("d/y") && !swap.isEmpty()), "names that cannot be exchanged stay as they were");
            ::chmod(shut.constData(), 0700);
        }
#endif
        QString trashError;
        QList<QPair<QString, QString>> trashed;
        MainWindow::deleteFiles({base + QStringLiteral("/x2.txt")}, false, &trashError, &trashed);
        if (trashed.isEmpty()) {
            std::printf("  (no trash on this machine: %s)\n", qPrintable(trashError));
        } else {
            window.pushUndo(QStringLiteral("move to the trash"), true, trashed);
            check(!QFile::exists(base + QStringLiteral("/x2.txt")) && window.undo() && QFile::exists(base + QStringLiteral("/x2.txt")),
                  "undo takes a file back out of the trash");
        }
        QDir(base).mkpath(QStringLiteral("to"));
        const auto copied = Behavior::pasteInto(base + QStringLiteral("/to"), {base + QStringLiteral("/x1.txt")}, false);
        window.pushUndo(QStringLiteral("copy"), false, copied.made);
        check(QFile::exists(base + QStringLiteral("/to/x1.txt")) && window.undo() && !QFile::exists(base + QStringLiteral("/to/x1.txt")) &&
                  QFile::exists(base + QStringLiteral("/x1.txt")),
              "undo removes what a paste copied and keeps the original");
        const auto moved = Behavior::pasteInto(base + QStringLiteral("/to"), {base + QStringLiteral("/x3.txt")}, true);
        window.pushUndo(QStringLiteral("move"), true, moved.made);
        check(!QFile::exists(base + QStringLiteral("/x3.txt")) && window.undo() && QFile::exists(base + QStringLiteral("/x3.txt")),
              "undo moves a pasted file back");
        check(window.redoAction()->isEnabled() && window.redo() && !QFile::exists(base + QStringLiteral("/x3.txt")) && QFile::exists(base + QStringLiteral("/to/x3.txt")), "redo does the undone move again");
        check(window.undo() && QFile::exists(base + QStringLiteral("/x3.txt")) && !QFile::exists(base + QStringLiteral("/to/x3.txt")), "and it can be undone again");
        const auto write = [](const QString &path, const char *text) {
            QFile f(path);
            if (f.open(QIODevice::WriteOnly)) f.write(text);
        };
        const auto read = [](const QString &path) {
            QFile f(path);
            return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
        };
        {
            // What came to the old place meanwhile stays, and so does what was moved.
            QDir(base).mkpath(QStringLiteral("other"));
            write(base + QStringLiteral("/back.txt"), "moved");
            auto step = Behavior::pasteInto(base + QStringLiteral("/other"), {base + QStringLiteral("/back.txt")}, true);
            window.pushUndo(QStringLiteral("move"), true, step.made);
            write(base + QStringLiteral("/back.txt"), "new");
            window.undo();
            check(read(base + QStringLiteral("/back.txt")) == "new" && read(base + QStringLiteral("/other/back.txt")) == "moved", "undo overwrites nothing that took the place meanwhile");
#ifndef Q_OS_WIN
            QFile::remove(base + QStringLiteral("/back.txt"));
            QFile::link(QStringLiteral("nowhere"), base + QStringLiteral("/back.txt"));
            window.pushUndo(QStringLiteral("move"), true, step.made);
            window.undo();
            check(QFileInfo(base + QStringLiteral("/back.txt")).isSymLink() && !QFile::exists(base + QStringLiteral("/nowhere")) && read(base + QStringLiteral("/other/back.txt")) == "moved", "nor a link that leads nowhere");
            QFile::remove(base + QStringLiteral("/back.txt"));
#endif
            // A copy that was worked on since goes to the trash.
            step = Behavior::pasteInto(base + QStringLiteral("/other"), {base + QStringLiteral("/x1.txt")}, false);
            window.pushUndo(QStringLiteral("copy"), false, step.made);
            check(!Files::changedSince(base + QStringLiteral("/other/x1.txt"), QDateTime::currentDateTime()) && !Files::changedSince(base + QStringLiteral("/other"), QDateTime::currentDateTime()), "a copy just made counts as unchanged");
            QThread::msleep(30);
            const QDateTime before = QDateTime::currentDateTime();
            QThread::msleep(30);
            write(base + QStringLiteral("/other/x1.txt"), "worked on");
            check(Files::changedSince(base + QStringLiteral("/other/x1.txt"), before) && Files::changedSince(base + QStringLiteral("/other"), before), "one that was written since as changed, also in a folder");
#ifndef Q_OS_WIN
            // A copy that was written while the others were still being copied.
            {
                QTemporaryDir own;
                QDir(own.path()).mkpath(QStringLiteral("from"));
                write(own.filePath(QStringLiteral("from/one")), "one");
                write(own.filePath(QStringLiteral("from/two")), "two");
                QThread::msleep(30);
                const QDateTime began = QDateTime::currentDateTime();
                const bool made = Files::copy(own.filePath(QStringLiteral("from")), own.filePath(QStringLiteral("to")));
                QThread::msleep(30);
                const bool same = !Files::changedSince(own.filePath(QStringLiteral("to")), QDateTime::currentDateTime(), began);
                write(own.filePath(QStringLiteral("to/one")), "written");
                QThread::msleep(30);
                const QDateTime ended = QDateTime::currentDateTime();
                check(made && same && Files::changedSince(own.filePath(QStringLiteral("to")), ended, began) && Files::changedSince(own.filePath(QStringLiteral("to/one")), ended, began) &&
                          !Files::changedSince(own.filePath(QStringLiteral("to/two")), ended, began),
                      "a copy written while the others were still being copied counts as changed, one nobody wrote does not");
            }
            // A copy that is cancelled after somebody wrote to one of the files it made, on the same file system too.
            for (const QString &where : {QDir::tempPath(), QDir::homePath()}) {
                QTemporaryDir own(where + QStringLiteral("/everywhere-cancel-XXXXXX"));
                QDir(own.path()).mkpath(QStringLiteral("from"));
                for (int i = 0; i < 6; ++i) write(own.filePath(QStringLiteral("from/%1").arg(i)), "as it was");
                QThread::msleep(30);
                int asked = 0;
                QString work;
                Files::Transfer how;
                how.step = [&](const QString &, qint64, qint64) {
                    const QStringList there = QDir(own.filePath(QStringLiteral("to"))).entryList(QDir::Files, QDir::Name);
                    if (++asked < 1000 && there.size() < 4) return true;
                    // (The newest is the one being made.)
                    for (const QString &name : there)
                        if (work.isEmpty() && read(own.filePath(QStringLiteral("to/")) + name) == "as it was") work = name;
                    write(own.filePath(QStringLiteral("to/")) + work, "worked on");
                    return false;
                };
                const bool made = Files::copy(own.filePath(QStringLiteral("from")), own.filePath(QStringLiteral("to")), &how);
                const QStringList left = QDir(own.filePath(QStringLiteral("to"))).entryList(QDir::Files);
                std::printf("  cancelled after %d questions, %d left\n", asked, static_cast<int>(left.size()));
                check(!made && how.cancelled && !work.isEmpty() && left == QStringList(work) && read(own.filePath(QStringLiteral("to/")) + work) == "worked on",
                      "a cancelled copy is taken away, but not the file in it that somebody wrote to");
            }
            // At random: somebody writes to copies and originals while files are copied, moved to another file system, cancelled
            // and undone. The last that was written to a file is somewhere afterwards. EVERYWHERE_RACES=5000 for longer (#395).
            {
                const int rounds = qEnvironmentVariableIntValue("EVERYWHERE_RACES") > 0 ? qEnvironmentVariableIntValue("EVERYWHERE_RACES") : 40;
                const quint32 seed = qEnvironmentVariableIsSet("EVERYWHERE_RACES_SEED") ? qEnvironmentVariable("EVERYWHERE_RACES_SEED").toUInt() : QRandomGenerator::global()->generate();
                QRandomGenerator any(seed);
                int written = 0, cancelled = 0, trashed = 0, undone = 0, moves = 0;
                QString lost;
                const QByteArray data = qgetenv("XDG_DATA_HOME");
                for (int round = 0; round < rounds && lost.isEmpty(); ++round) {
                    QTemporaryDir one(QDir::homePath() + QStringLiteral("/everywhere-race-XXXXXX")), two;
                    // (With a trash of its own, on the same file system.)
                    qputenv("XDG_DATA_HOME", QFile::encodeName(one.filePath(QStringLiteral("data"))));
                    const QString from = one.filePath(QStringLiteral("from"));
                    const bool other = any.bounded(2), move = other && any.bounded(2);
                    const QString to = (other ? two : one).filePath(QStringLiteral("to"));
                    QDir().mkpath(from + QStringLiteral("/deep"));
                    const int files = 20 + any.bounded(60);
                    const auto name = [](int i) { return i % 3 ? QString::number(i) : QStringLiteral("deep/%1").arg(i); };
                    const timespec old[2] = {{1000000000, 0}, {1000000000, 0}};
                    for (int i = 0; i < files; ++i) {
                        const QString path = from + QLatin1Char('/') + name(i);
                        write(path, QByteArray(10 + any.bounded(200000), 'o'));
                        ::utimensat(AT_FDCWD, QFile::encodeName(path).constData(), old, 0);
                    }
                    QThread::msleep(10);
                    std::atomic<bool> ends = false;
                    QHash<QString, QByteArray> work;
                    std::thread somebody([&, own = any.generate()] {
                        QRandomGenerator which(own);
                        for (int n = 0; !ends && n < 60; ++n) {
                            const bool anew = !which.bounded(8);
                            const QString path = (which.bounded(4) ? to : from) + QLatin1Char('/') + name(anew ? files + n : which.bounded(files));
                            const QByteArray text = "work " + QByteArray::number(round) + ' ' + QByteArray::number(n) + ';';
                            // A copy that is still being made has no date of its original yet: nobody could keep what is written then.
                            int file = ::open(QFile::encodeName(path).constData(), O_WRONLY | (anew ? O_CREAT | O_EXCL : 0), 0600);
                            struct stat now;
                            if (file >= 0 && !anew && !work.contains(path) && (::fstat(file, &now) != 0 || now.st_mtim.tv_sec != 1000000000)) {
                                ::close(file);
                                file = -1;
                            }
                            if (file >= 0 && ::ftruncate(file, 0) != 0) std::printf("  not shortened\n");
                            if (file >= 0) {
                                if (::write(file, text.constData(), size_t(text.size())) == text.size()) work.insert(path, text);
                                ::close(file);
                            }
                            std::this_thread::sleep_for(std::chrono::microseconds(which.bounded(300)));
                        }
                    });
                    // It ends before anything is removed: what is written between a look at a file and its removal is lost with any program.
                    const auto quiet = [&] {
                        ends = true;
                        if (somebody.joinable()) somebody.join();
                        QThread::msleep(5);
                    };
                    int left = any.bounded(3) ? -1 : any.bounded(files);
                    Files::Transfer how;
                    how.step = [&](const QString &, qint64, qint64) {
                        if (left < 0 || left-- > 0) return true;
                        quiet();
                        return false;
                    };
                    const QDateTime began = QDateTime::currentDateTime();
                    Files::Originals originals;
                    how.originals = &originals;
                    const bool made = move ? Files::move(from, to, &how) : Files::copy(from, to, &how);
                    quiet();
                    if (move && made) {
                        Files::Transfer ending;
                        originals.remove(ending);
                        ++moves;
                    } else if (made) {
                        window.pushUndo(QStringLiteral("copy"), false, {{from, to}}, false, began);
                        if (!other && any.bounded(4)) window.undo(), ++undone;
                    }
                    cancelled += how.cancelled;
                    // Where it can be: in both places, and in the trash.
                    QSet<QByteArray> there;
                    const auto look = [&](const QString &folder) {
                        for (QDirIterator it(folder, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories); it.hasNext();) {
                            const QByteArray text = read(it.next());
                            if (text.startsWith("work ")) there << text.left(text.indexOf(';') + 1);
                        }
                    };
                    look(one.filePath(QStringLiteral("data")));
                    const QSet<QByteArray> thrown = there;
                    look(one.path());
                    look(two.path());
                    for (auto it = work.cbegin(); it != work.cend(); ++it) {
                        ++written;
                        if (!there.contains(it.value())) lost = QStringLiteral("round %1, %2%3%4: %5 in %6").arg(round).arg(move ? QStringLiteral("move") : QStringLiteral("copy"), other ? QStringLiteral(" to another drive") : QString(), how.cancelled ? QStringLiteral(", cancelled") : QString(), QString::fromUtf8(it.value()), it.key());
                        else if (thrown.contains(it.value())) ++trashed;
                    }
                }
                data.isEmpty() ? qunsetenv("XDG_DATA_HOME") : qputenv("XDG_DATA_HOME", data);
                std::printf("  seed %u: %d files written meanwhile, %d in the trash; %d moves, %d cancelled, %d undone %s\n", seed, written, trashed, moves, cancelled, undone, qPrintable(lost));
                check(lost.isEmpty() && written > 0, "nothing is lost that somebody writes while files are copied, moved, cancelled and undone");
            }
            // Another file, with an old date, that was put in the place of a copy.
            {
                QTemporaryDir own;
                const QString there = own.filePath(QStringLiteral("copy")), old = own.filePath(QStringLiteral("old"));
                write(there, "copy");
                write(old, "old");
                QFile dated(old);
                if (dated.open(QIODevice::ReadWrite)) dated.setFileTime(QDateTime::fromSecsSinceEpoch(1000000000), QFileDevice::FileModificationTime);
                dated.close();
                QThread::msleep(30);
                const QDateTime made = QDateTime::currentDateTime();
                const bool same = !Files::changedSince(there, made);
                QThread::msleep(30);
                ::rename(QFile::encodeName(old).constData(), QFile::encodeName(there).constData());
                check(same && Files::changedSince(there, made), "another file with an old date in the place of a copy counts as changed: undo does not delete it for good");
            }
#endif
            QFile::remove(base + QStringLiteral("/other/x1.txt"));
            window.undo();
        }
#ifdef Q_OS_LINUX
        // A folder moved to another file system, which Qt does not move back.
        if (QTemporaryDir other(QStringLiteral("/dev/shm/everywhere-XXXXXX")); other.isValid()) {
            QDir(base).mkpath(QStringLiteral("far/inside"));
            write(base + QStringLiteral("/far/inside/deep.txt"), "deep");
            const auto step = Behavior::pasteInto(other.path(), {base + QStringLiteral("/far")}, true);
            window.pushUndo(QStringLiteral("move"), true, step.made);
            const bool away = !QFile::exists(base + QStringLiteral("/far"));
            window.undo();
            check(away && read(base + QStringLiteral("/far/inside/deep.txt")) == "deep" && !QFile::exists(other.filePath(QStringLiteral("far"))), "undo brings a folder back from another file system");

            // A folder with a bit of everything, there and back.
            const QByteArray all = QFile::encodeName(base + QStringLiteral("/all"));
            const auto at = [&all](const char *name) { return QByteArray(all + '/' + name); };
            QDir(base).mkpath(QStringLiteral("all/closed"));
            write(QFile::decodeName(at("plain")), "plain");
            write(QFile::decodeName(at("closed/in")), "in");
            ::link(at("plain").constData(), at("second").constData());
            ::symlink("nowhere", at("link").constData());
            ::mkfifo(at("pipe").constData(), 0640);
            const int holes = ::open(at("holes").constData(), O_WRONLY | O_CREAT, 0600);
            const bool made = ::pwrite(holes, "a", 1, 1 << 20) == 1 && ::ftruncate(holes, 64 << 20) == 0;
            ::close(holes);
            const bool tagged = ::setxattr(at("plain").constData(), "user.xdg.tags", "red", 3, 0) == 0;
            ::chmod(at("plain").constData(), 0751);
            const timespec old[2] = {{1000000000, 0}, {1000000000, 5000}};
            for (const char *name : {"plain", "link", "pipe", "holes", "closed"}) ::utimensat(AT_FDCWD, at(name).constData(), old, AT_SYMLINK_NOFOLLOW);
            ::chmod(at("closed").constData(), 0500);
            const auto same = [&](const QString &folder) {
                const QByteArray top = QFile::encodeName(folder) + '/';
                struct stat plain, second, link, pipe, sparse, closed;
                char tag[8] = {};
                if (::lstat((top + "plain").constData(), &plain) || ::lstat((top + "second").constData(), &second) || ::lstat((top + "link").constData(), &link) ||
                    ::lstat((top + "pipe").constData(), &pipe) || ::lstat((top + "holes").constData(), &sparse) || ::lstat((top + "closed").constData(), &closed))
                    return false;
                ::getxattr((top + "plain").constData(), "user.xdg.tags", tag, 7);
                for (const struct stat &one : {plain, link, pipe, sparse, closed})
                    if (one.st_mtim.tv_sec != 1000000000 || one.st_mtim.tv_nsec != 5000) return false;
                return (plain.st_mode & 07777) == 0751 && plain.st_ino == second.st_ino && S_ISLNK(link.st_mode) && S_ISFIFO(pipe.st_mode) && sparse.st_size == 64 << 20 &&
                       sparse.st_blocks < 4096 && (closed.st_mode & 07777) == 0500 && read(folder + QStringLiteral("/closed/in")) == "in" && (!tagged || QByteArray(tag) == "red");
            };
            Files::Transfer how;
            const QString twin = other.filePath(QStringLiteral("twin"));
            check(made && same(base + QStringLiteral("/all")) && Files::copy(base + QStringLiteral("/all"), twin, &how) && how.leftOut.isEmpty() && same(twin), "a copy keeps dates, permissions, tags, links, holes, second names and pipes");
            // One that cannot be read: the copy says so, and a move leaves everything where it was.
            ::chmod(at("plain").constData(), 0);
            const QString partly = other.filePath(QStringLiteral("partly"));
            how = {};
            check(Files::copy(base + QStringLiteral("/all"), partly, &how) && how.leftOut.size() == 2 && QFile::exists(partly + QStringLiteral("/holes")), "a copy goes on after a file that cannot be read, and names it");
            const QString gone = other.filePath(QStringLiteral("gone"));
            how = {};
            check(!Files::move(base + QStringLiteral("/all"), gone, &how) && !how.error.isEmpty() && !QFile::exists(gone) && QFile::exists(base + QStringLiteral("/all/holes")), "a move that cannot take everything takes nothing");
            ::chmod(at("plain").constData(), 0751);
            // The original goes when the other drive has the copy, not before.
            {
                const QString one = base + QStringLiteral("/one"), moved = other.filePath(QStringLiteral("one"));
                write(one, "one");
                Files::Originals originals;
                how = {};
                how.originals = &originals;
                const bool both = Files::move(one, moved, &how) && QFile::exists(one) && read(moved) == "one";
                const QStringList stayed = originals.remove({});
                check(both && stayed.isEmpty() && !QFile::exists(one) && read(moved) == "one" && originals.remove({}).isEmpty(), "a move to another drive removes the original when the drive has written the copy");
            }
            // Cancelled in the middle of a file.
            write(base + QStringLiteral("/long"), QByteArray(24 << 20, 'x').constData());
            how = {};
            how.step = [](const QString &, qint64 done, qint64) { return done < 8 << 20; };
            check(!Files::copy(base + QStringLiteral("/long"), gone, &how) && how.cancelled && !QFile::exists(gone), "a copy cancelled inside a file leaves nothing of it");
            // The session ends in the middle of a file.
            {
                LongAction progress(&window, QStringLiteral("Copying..."), 1);
                how = {};
                how.step = [&progress](const QString &name, qint64 done, qint64 size) {
                    if (done > 8 << 20) LongAction::endAll();
                    return progress.within(name, done, size);
                };
                const bool copied = Files::copy(base + QStringLiteral("/long"), gone, &how), counted = LongAction::running();
                LongAction::endAll(false);
                check(!copied && counted && how.cancelled && !QFile::exists(gone), "the end of the session cancels a copy, which leaves nothing of it");
            }
            if (QStorageInfo(other.path()).bytesTotal() < 16 << 20) {
                how = {};
                check(!Files::move(base + QStringLiteral("/long"), gone, &how) && !how.error.isEmpty() && !QFile::exists(gone) && QFileInfo(base + QStringLiteral("/long")).size() == 24 << 20, "a full disk ends a move, which leaves the original and no half file");
            }
            ::chmod(at("closed").constData(), 0700);
            ::chmod(QFile::encodeName(twin + QStringLiteral("/closed")).constData(), 0700);
            ::chmod(QFile::encodeName(partly + QStringLiteral("/closed")).constData(), 0700);
        }
#endif
        if (!trashed.isEmpty()) {
            // Out of the trash, into it again, and out: the desktop's note of it goes and comes with it.
            [[maybe_unused]] const auto note = [](QString place) { return place.replace(place.lastIndexOf(QStringLiteral("/files/")), 7, QStringLiteral("/info/")) + QStringLiteral(".trashinfo"); };
            trashed.clear();
            MainWindow::deleteFiles({base + QStringLiteral("/x2.txt")}, false, &trashError, &trashed);
            window.pushUndo(QStringLiteral("move to the trash"), true, trashed, true);
#ifndef Q_OS_WIN
            const QString info = note(trashed.value(0).second);
            const bool noted = QFile::exists(info);
            window.undo();
            check(noted && !QFile::exists(info), "what undo takes out of the trash is not listed there any more");
            window.redo();
            check(!QFile::exists(base + QStringLiteral("/x2.txt")) && QFile::exists(info), "and redo puts it there again as the desktop does");
#endif
            window.undo();
            check(QFile::exists(base + QStringLiteral("/x2.txt")), "from where undo takes it back");
#ifndef Q_OS_WIN
            // Of two copies the one that was worked on since goes to the trash.
            const QString own = QStringLiteral("everywhere-undo-%1.txt").arg(QCoreApplication::applicationPid());
            QDir(base).mkpath(QStringLiteral("copies"));
            write(base + QLatin1Char('/') + own, "data");
            const auto copies = Behavior::pasteInto(base + QStringLiteral("/copies"), {base + QLatin1Char('/') + own, base + QStringLiteral("/x1.txt")}, false);
            window.pushUndo(QStringLiteral("copy"), false, copies.made);
            QThread::msleep(30);
            write(base + QStringLiteral("/copies/") + own, "worked on");
            window.undo();
            const QString kept = QFileInfo(trashed.value(0).second).absolutePath() + QLatin1Char('/') + own;
            check(QDir(base + QStringLiteral("/copies")).isEmpty() && read(kept) == "worked on" && !QFile::exists(kept + QStringLiteral(".2")), "undo of a copy keeps in the trash what was worked on since");
            QFile::remove(kept);
            Files::forgetTrashed(kept);
#endif
        }
        {
            // As many as a large selection has, cancelled in the middle.
            constexpr int many = 60000;
            QDir(base).mkpath(QStringLiteral("many"));
            QStringList paths, names;
            for (int i = 0; i < many; ++i) {
                paths << base + QStringLiteral("/many/a%1").arg(i);
                names << QStringLiteral("b%1").arg(i);
                write(paths.last(), "");
            }
            const auto left = [&](const char *kind) { return static_cast<int>(QDir(base + QStringLiteral("/many")).entryList({QLatin1String(kind)}, QDir::Files).size()); };
            QString why;
            check(window.renameMany(paths, names, &why) == many && left("b*") == many, "60,000 files are renamed");
            // (The window that shows it comes after half a second.)
            QTimer cancel;
            QObject::connect(&cancel, &QTimer::timeout, &window, [] {
                for (QWidget *w : QApplication::topLevelWidgets())
                    if (auto *shown = qobject_cast<QProgressDialog *>(w); shown && shown->isVisible()) shown->cancel();
            });
            cancel.start(0);
            QElapsedTimer clock;
            clock.start();
            const int steps = window.undoCount();
            window.undo();
            const int done = left("a*");
            const int back = window.undoCount();
            std::printf("  (undo was cancelled after %d files and %lld ms)\n", done, static_cast<long long>(clock.elapsed()));
            check(done > 0 && done + left("b*") == many && (done < many) == (back == steps), "undo of them can be cancelled, and the rest can still be undone");
            window.redo();
            window.redo();
            window.redo();
            cancel.stop();
            while (window.redoAction()->isEnabled()) window.redo();
            check(left("b*") == many, "redo does again what was undone, also when it is cancelled in between");
            while (left("a*") < many && window.undo()) {}
            check(left("a*") == many && left("b*") == 0, "and undo puts every one of them back");
            for (int i = 0; i < 6; ++i) window.pushUndo(QStringLiteral("rename"), true, QList<QPair<QString, QString>>(many));
            check(window.undoCount() == 3, "of very long actions only the last ones are kept");
        }
        {
            UndoHistoryDialog history({{0, QDateTime::currentDateTime(), QStringLiteral("Rename"), QStringLiteral("a.txt"), QStringLiteral("/d"), QStringLiteral("b.txt"), QStringLiteral("/d")},
                                       {1, QDateTime::currentDateTime(), QStringLiteral("Move"), QStringLiteral("c.txt"), QStringLiteral("/d"), QStringLiteral("c.txt"), QStringLiteral("/e")}});
            check(history.rowCount() == 2 && history.table()->item(0, 1)->text() == QStringLiteral("Move") && !history.undoButton()->isEnabled(), "Undo History lists the actions, newest first, with Undo off until one is selected");
            history.setActionFilter(QStringLiteral("Rename"));
            check(history.rowCount() == 1, "its action box narrows them");
            history.table()->selectRow(0);
            history.undoButton()->click();
            check(history.chosenSteps() == QList<int>({0}), "and Undo gives the action chosen");
        }
        while (window.undo()) {}
        check(!window.undo() && !window.undoAction()->isEnabled(), "nothing to undo when the list is empty, and Undo is off");

        window.setMatchOptionBits(2 | 4 | 16);
        check(window.optionsText().contains(QStringLiteral("Prefix, Suffix, Ignore white-space")), "the status bar names the options in use");
        window.setMatchOptionBits(0);
        check(!window.optionsText().contains(QStringLiteral("Prefix")), "and none when they are off");

        Options o = Options();
#ifdef Q_OS_WIN
        o.externalFileManager = QStringLiteral("cmd /c type nul > $path/opened.marker");
#else
        o.externalFileManager = QStringLiteral("touch $path/opened.marker");
#endif
        window.applyOptions(o);
        window.openFolder(base);
        for (int i = 0; i < 300 && !QFile::exists(base + QStringLiteral("/opened.marker")); ++i) {
            QEventLoop pause;
            QTimer::singleShot(100, &pause, &QEventLoop::quit);
            pause.exec();
        }
        check(QFile::exists(base + QStringLiteral("/opened.marker")), "folders open with the file manager the options name");
        window.applyOptions(Options());

        // Tab leaves the search box for the list and back.
        window.setQuery(QStringLiteral("ext:toml"));
        settle([&] { window.runSearch(); });
        window.show();
        window.searchBox()->setFocus();
        QKeyEvent tab(QEvent::KeyPress, Qt::Key_Tab, Qt::NoModifier);
        QCoreApplication::sendEvent(window.searchBox(), &tab);
        check(window.focusWidget() == window.view(), "Tab goes from the search box to the list");
        QKeyEvent back(QEvent::KeyPress, Qt::Key_Backtab, Qt::ShiftModifier);
        QCoreApplication::sendEvent(window.view(), &back);
        check(window.focusWidget() == window.searchBox(), "Shift+Tab goes back to the search box");
        window.hide();
        window.setQuery(QString());
    }
}

void section56(WindowTestContext &ctx) {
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
        window.setQuery(QStringLiteral("ext:rs"));
        settle([&] { window.runSearch(); });
        settle([&] { window.sortBy(ResultModel::Name); });
        // The index changes under a running window: wait until the list it shows has stopped moving,
        // then find the first match again for the list as it is now.
        auto steady = [&] {
            quint64 version = model->version();
            QElapsedTimer quiet;
            quiet.start();
            while (quiet.elapsed() < 2000) {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
                QThread::msleep(20);
                if (model->isSearching() || model->version() != version) {
                    version = model->version();
                    quiet.restart();
                } else if (quiet.elapsed() >= 300) {
                    return;
                }
            }
        };
        QString want;
        int firstAt = -1;
        auto firstMatching = [&] {
            want.clear();
            firstAt = -1;
            const int n = model->rowCount();
            const ev::Row *middle = model->waitForRow(n / 2);
            if (!middle) return;
            want = QString::fromUtf8(middle->name()).left(2).toLower();
            if (want.size() != 2) return;
            for (int i = 0; i < n && firstAt < 0; ++i) {
                const ev::Row *r = model->waitForRow(i);
                if (r && QString::fromUtf8(r->name()).startsWith(want, Qt::CaseInsensitive)) firstAt = i;
            }
        };
        bool jumped = false;
        for (int attempt = 0; attempt < 5 && !jumped; ++attempt) {
            steady();
            firstMatching();
            if (firstAt < 0) continue;
            jumped = window.jumpTo(want) == firstAt && view->currentIndex().row() == firstAt;
            if (!jumped) {
                QEventLoop pause;
                QTimer::singleShot(100, &pause, &QEventLoop::quit);
                pause.exec();
            }
        }
        check(want.size() == 2 && firstAt >= 0, "a name to jump to was found");
        check(jumped, "jumping lands on the first name that starts with the text");
        check(window.jumpTo(QStringLiteral("zzzzqq")) == -1, "no name starting with the text is no jump");
        // Keys: characters add to the text, Backspace takes one off, a space starts nothing.
        auto press = [&](int key, const QString &text) {
            QKeyEvent e(QEvent::KeyPress, key, Qt::NoModifier, text);
            QCoreApplication::sendEvent(view, &e);
        };
        bool typed = false;
        for (int attempt = 0; attempt < 5 && !typed; ++attempt) {
            steady();
            firstMatching();
            if (firstAt < 0) continue;
            while (!window.jumpText().isEmpty()) window.typeToJump(QString(), true);
            view->setFocus();
            window.selectOnly(0);
            press(want[0].unicode() - 'a' + Qt::Key_A, want.left(1));
            press(want[1].unicode() - 'a' + Qt::Key_A, want.mid(1, 1));
            QCoreApplication::processEvents();
            typed = window.jumpText() == want && view->currentIndex().row() == firstAt;
            if (!typed) {
                QEventLoop pause;
                QTimer::singleShot(100, &pause, &QEventLoop::quit);
                pause.exec();
            }
        }
        check(typed, "typing in the list jumps");
        press(Qt::Key_Backspace, QString());
        check(window.jumpText() == want.left(1), "Backspace removes the last character of the jump text");
        // Reversed order: the first from the other end.
        settle([&] { window.sortBy(ResultModel::Name); });
        bool descending = false;
        for (int attempt = 0; attempt < 5 && !descending; ++attempt) {
            steady();
            descending = window.jumpTo(want) >= 0;
        }
        check(descending, "a descending list jumps too");
        settle([&] { window.sortBy(ResultModel::Name); });
        // Space with nothing typed selects the current row.
        window.typeToJump(QString(), true);
        window.typeToJump(QString(), true);
        window.selectOnly(3);
        view->selectionModel()->clearSelection();
        view->setCurrentIndex(model->index(3, 0));
        press(Qt::Key_Space, QStringLiteral(" "));
        check(window.jumpText().isEmpty() && view->selectionModel()->isRowSelected(3, QModelIndex()), "Space selects the current row");
        window.setQuery(QString());
    }
}

void section57(WindowTestContext &ctx) {
    // A list of what tools/workloads.py does in a folder: says, until the file "done" is beside it, when and for how long
    // the window did not come back to its events.
    if (const QString folder = qEnvironmentVariable("EVERYWHERE_BUSY_FOLDER"); !folder.isEmpty()) {
        const QString how = qEnvironmentVariable("EVERYWHERE_BUSY_VIEW");
        ctx.window.sortBy(how == QLatin1String("size") ? ResultModel::Size : how == QLatin1String("path") ? ResultModel::Path : ResultModel::Modified);
        if (how == QLatin1String("thumbnails")) ctx.window.runCommand(QStringLiteral("View/Large Thumbnails"));
        if (how == QLatin1String("split")) ctx.window.runCommand(QStringLiteral("Split View/Split Right"));
        if (how == QLatin1String("preview")) ctx.window.runCommand(QStringLiteral("View/Preview"));
        ctx.window.setQuery(QStringLiteral("path:\"%1/\"").arg(folder));
        ctx.window.runSearch();
        std::printf("beats begin\n");
        qint64 rounds = 0;
        QElapsedTimer beat;
        beat.start();
        while (!QFile::exists(folder + QStringLiteral(".done"))) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
            if (const qint64 took = beat.restart(); took >= 50) std::printf("beat %lld %lld\n", QDateTime::currentMSecsSinceEpoch(), took);
            std::fflush(stdout);
            QThread::msleep(2);
            // About once a second somebody does something with it.
            if (++rounds % 50 || !ctx.model->rowCount() || ctx.model->isLoading()) continue;
            if (how == QLatin1String("selected")) ctx.view->selectAll();
            if (how == QLatin1String("preview") && !ctx.view->selectionModel()->hasSelection()) ctx.window.selectOnly(0);
            if (how == QLatin1String("export") && rounds % 200 == 0) {
                // Of a list that changes under it: no row twice, or it says that it could not.
                QString problem;
                QFile out(folder + QStringLiteral(".efu"));
                const bool written = ctx.window.exportResults(out.fileName(), &problem, ResultsExport::Format::Efu, false);
                QSet<QByteArray> rows;
                int twice = 0, all = 0;
                if (written && out.open(QIODevice::ReadOnly))
                    for (out.readLine(); !out.atEnd(); ++all) {
                        const QByteArray name = out.readLine().split('"').value(1);
                        if (rows.contains(name)) ++twice;
                        rows.insert(name);
                    }
                std::printf("export %d %d %s\n", all, twice, qPrintable(problem));
                out.remove();
                beat.restart();
            }
        }
        // What it says of itself, so that a way that was not taken is noticed.
        const MainWindow &w = ctx.window;
        std::printf("beats end with %d rows: sorted by %d, %d panes, grid %d, preview %d, selected %d\n", ctx.model->rowCount(), w.sortColumn(), w.paneCount(),
                    int(ctx.window.grid()->isVisible()), int(w.options().showPreview), int(ctx.view->selectionModel()->hasSelection()));
        std::fflush(stdout);
        return;
    }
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
        QTemporaryDir area;
        const QString picture = area.path() + QStringLiteral("/wide.png");
        QImage wide(300, 100, QImage::Format_RGB32);
        wide.fill(Qt::red);
        check(wide.save(picture), "a test picture was written");
        Thumbnails thumbs;
        QEventLoop waiting;
        QObject::connect(&thumbs, &Thumbnails::ready, &waiting, &QEventLoop::quit);
        QTimer::singleShot(10000, &waiting, &QEventLoop::quit);
        check(thumbs.lookup(picture, 1, 64).isNull(), "a thumbnail is not there at first");
        waiting.exec();
        const QPixmap got = thumbs.lookup(picture, 1, 64);
        check(!got.isNull() && got.width() == 64 && got.height() == 21, "the thumbnail keeps the picture's shape within the size asked");
        check(thumbs.lookup(picture, 2, 64).isNull(), "a changed file gets a new thumbnail");
        // Another size is there at once, without the file, also larger and on a finer screen; one smaller than asked stays so.
        {
            QFile::rename(picture, picture + QStringLiteral(".away"));
            const QPixmap large = thumbs.lookup(picture, 1, 256), small = thumbs.lookup(picture, 1, 32), fine = thumbs.lookup(picture, 1, 64, 1.5);
            QFile::rename(picture + QStringLiteral(".away"), picture);
            check(large.size() == QSize(256, 85) && small.size() == QSize(32, 10), "every other size of a thumbnail is there at once");
            check(fine.size() == QSize(96, 31) && fine.devicePixelRatio() == 1.5, "a thumbnail is as sharp as the screen");
        }
        // The finished picture is kept on disk, and a new program run gets it from there.
        {
            const QStringList kept = QDir(Thumbnails::cacheFolder()).entryList({QStringLiteral("*.png")}, QDir::Files);
            check(!kept.isEmpty(), "a finished thumbnail is kept in the cache folder");
            Thumbnails second;
            QEventLoop again;
            QObject::connect(&second, &Thumbnails::ready, &again, &QEventLoop::quit);
            QTimer::singleShot(10000, &again, &QEventLoop::quit);
            check(second.lookup(picture, 1, 64).isNull(), "a new run does not have it in memory");
            again.exec();
            const QPixmap fromDisk = second.lookup(picture, 1, 64);
            check(!fromDisk.isNull() && fromDisk.width() == 64 && fromDisk.height() == 21, "but gets it from the cache folder");
        }
        check(thumbs.lookup(area.path() + QStringLiteral("/notes.txt"), 1, 64).isNull() && !Thumbnails::canRead(QStringLiteral("notes.txt")) &&
                  Thumbnails::canRead(QStringLiteral("a.PNG")),
              "only image names are tried");
#ifdef Q_OS_LINUX
        // A read that never comes back, as from a drive whose server is gone: opening a pipe nobody writes to.
        {
            const QString path = area.path() + QStringLiteral("/stuck.png");
            const QString pipe = Thumbnails::cacheFolder() + QLatin1Char('/') +
                                 QString::fromLatin1(QCryptographicHash::hash(QStringLiteral("256|1|%1").arg(path).toUtf8(), QCryptographicHash::Sha1).toHex()) + QStringLiteral(".png");
            ::mkfifo(QFile::encodeName(pipe).constData(), 0600);
            QElapsedTimer clock;
            clock.start();
            {
                Thumbnails kept;
                kept.lookup(path, 1, 64);
                QThread::msleep(100);
            }
            check(clock.elapsed() < 2000 && !SlowReads::allDone(100), "a picture that is never read holds up nobody, also when its window closes");
            ::close(::open(QFile::encodeName(pipe).constData(), O_WRONLY));
            check(SlowReads::allDone(5000), "and its thread ends when the drive answers again");
            QFile::remove(pipe);
            // Two drives, one of which does not answer.
            QSemaphore server;
            SlowReads::pretend("1 0 0:1 / / rw - ext4 /dev/a rw\n2 1 0:2 / /mnt/dead\\040one rw - fuse.sshfs host: rw\n3 1 0:3 / /mnt/live rw - nfs4 host:/ rw\n",
                               [&server](const QString &asked) { if (asked.startsWith(QLatin1String("/mnt/dead"))) server.acquire(); });
            check(SlowReads::silent({QStringLiteral("/home/a"), QStringLiteral("/mnt/live/b"), QStringLiteral("/mnt/dead one beside/c")}).isEmpty(), "drives that answer are no trouble");
            clock.restart();
            const QString silent = SlowReads::silent({QStringLiteral("/home/a"), QStringLiteral("/mnt/dead one/b"), QStringLiteral("/mnt/dead one/c/d")});
            const qint64 waited = clock.restart();
            const bool again = !SlowReads::silent({QStringLiteral("/mnt/dead one/e")}).isEmpty();
            check(silent == QStringLiteral("/mnt/dead one") && waited < 5000 && again && clock.elapsed() < 500, "one that does not answer is named after three seconds, and at once the next time");
            server.release(10);
            check(SlowReads::allDone(5000) && SlowReads::silent({QStringLiteral("/mnt/dead one/b")}).isEmpty(), "and asked again when it answers");
            SlowReads::pretend({}, {});
        }
        // A real drive that never answers, from tools/window-silent-drive.sh.
        if (const QString drive = qEnvironmentVariable("EVERYWHERE_SILENT_DRIVE"); !drive.isEmpty()) {
            const QString efu = area.path() + QStringLiteral("/silent.efu");
            {
                QFile list(efu);
                QByteArray text = "Filename,Size,Date Modified,Date Created,Attributes\r\n";
                for (int i = 0; i < 300; ++i) text += QStringLiteral("\"%1/%2.%3\",4,133000000000000000,,%4\r\n").arg(drive).arg(i).arg(i % 3 ? QStringLiteral("png") : QStringLiteral("txt")).arg(i % 10 ? 32 : 16).toUtf8();
                if (list.open(QIODevice::WriteOnly)) list.write(text);
            }
            // The longest the window did not come back to its events, by what was done.
            QElapsedTimer beat;
            const auto longest = [&](const std::function<void()> &act) {
                qint64 most = 0;
                beat.start();
                act();
                QElapsedTimer all;
                all.start();
                while (all.elapsed() < 1500) {
                    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
                    most = qMax(most, beat.restart());
                }
                return most;
            };
            const Options saved = window.options();
            const auto paneOf = [&](bool on) {
                Options o = window.options();
                o.showPreview = o.fileListPreview = o.fileListIcons = o.fileListThumbnails = on;
                window.applyOptions(o);
            };
            window.setQuery(QString());
            const qint64 opened = longest([&] { paneOf(true); window.openFileList(efu); });
            QElapsedTimer until;
            until.start();
            while (until.elapsed() < 20000 && window.model()->rowCount() != 300) QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
            const qint64 pictures = longest([&] { window.setThumbnailSize(96); });
            const qint64 selecting = longest([&] {
                auto *urls = new QMimeData;
                urls->setUrls({QUrl::fromLocalFile(area.path() + QStringLiteral("/wide.png"))});
                QApplication::clipboard()->setMimeData(urls);
                for (int i = 0; i < 40; ++i) window.selectOnly(i);
            });
            const qint64 scrolling = longest([&] { for (int i = 0; i < 300; i += 20) { window.selectOnly(i); QCoreApplication::processEvents(); } });
            const qint64 details = longest([&] { window.setThumbnailSize(0); });
            const qint64 searching = longest([&] { window.setQuery(QStringLiteral("ext:png")); });
            std::printf("a silent drive: opened %lld, pictures %lld, selecting %lld, scrolling %lld, details %lld, searching %lld ms\n", opened, pictures, selecting, scrolling, details, searching);
            check(window.model()->rowCount() > 0 && qMax(opened, qMax(pictures, qMax(selecting, qMax(scrolling, qMax(details, searching))))) < 1000, "a drive that never answers can be listed, scrolled, selected and searched");
            window.selectOnly(1);
            const auto enter = [&] {
                for (QAction *action : window.menuBar()->actions()[0]->menu()->actions())
                    if (QString(action->text()).remove(QLatin1Char('&')) == QStringLiteral("Open")) return action->trigger();
            };
            const qint64 opening = longest(enter);
            const qint64 second = longest(enter);
            std::printf("a silent drive: opening %lld, again %lld ms; %s\n", opening, second, qPrintable(window.statusText()));
            check(opening < 5000 && second < 1000 && window.statusText().contains(QStringLiteral("does not answer")), "opening a file of it says that the drive does not answer instead of waiting for it");
            // Whatever is done to such a file, with every dialog that opens closed again.
            QTimer closer;
            QObject::connect(&closer, &QTimer::timeout, [] {
                if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) dialog->reject();
                if (QWidget *popup = QApplication::activePopupWidget()) popup->close();
            });
            closer.start(50);
            const QString image = area.path() + QStringLiteral("/wide.png"), there = drive + QStringLiteral("/1.png");
            QString why;
            QStringList held;
            const auto tryIt = [&](const QString &what, const std::function<void()> &act) {
                const qint64 took = longest(act);
                std::printf("a silent drive: %s %lld ms\n", qPrintable(what), took);
                if (took > 3500) held << what;
            };
            tryIt(QStringLiteral("rename"), [&] { MainWindow::renameFile(there, QStringLiteral("other.png"), &why); });
            check(why.contains(QStringLiteral("does not answer")), "renaming a file of it says so");
            tryIt(QStringLiteral("drop from it"), [&] { window.dropFiles({there}, area.path(), false); });
            tryIt(QStringLiteral("drop into it"), [&] { window.dropFiles({image}, drive, false); });
            for (const CommandInfo &command : window.commands()) {
                if (!command.id.startsWith(QLatin1String("File/")) && !command.id.startsWith(QLatin1String("Edit/")) && !command.id.startsWith(QLatin1String("Results/"))) continue;
                static const QStringList not_these = {QStringLiteral("Exit"), QStringLiteral("Close"), QStringLiteral("New Window"), QStringLiteral("Run"), QStringLiteral("Quit"), QStringLiteral("Restart")};
                if (std::ranges::any_of(not_these, [&command](const QString &part) { return command.id.contains(part); })) continue;
                if (!window.model()->isFileList()) {
                    window.openFileList(efu);
                    longest([] {});
                }
                window.selectOnly(1);
                tryIt(command.id, [&] { window.runCommand(command.id); });
            }
            closer.stop();
            check(held.isEmpty(), qPrintable(QStringLiteral("no command of the File and Edit menus waits for it longer than three seconds (%1)").arg(held.join(QStringLiteral(", ")))));
            const qint64 closing = longest([&] { MainWindow other(socket); other.show(); other.openFileList(efu); QCoreApplication::processEvents(QEventLoop::AllEvents, 300); });
            check(closing < 3000, "a window that shows it closes");
            window.applyOptions(saved);
            window.openFileList(QString());
        }
#endif
#ifdef Q_OS_WIN
        // Of a file that is not a picture the thumbnail Windows makes is shown: every Windows has one of a font.
        {
            const QString font = area.path() + QStringLiteral("/a font.ttf");
            QFile::copy(qEnvironmentVariable("SystemRoot") + QStringLiteral("/Fonts/arial.ttf"), font);
            QElapsedTimer clock;
            clock.start();
            while (thumbs.lookup(font, 5, 128).isNull() && clock.elapsed() < 10000) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
            const QSize size = thumbs.lookup(font, 5, 128).size();
            if (qMax(size.width(), size.height()) != 128) std::printf("  the font's is %dx%d after %lld ms\n", size.width(), size.height(), static_cast<long long>(clock.elapsed()));
            check(qMax(size.width(), size.height()) == 128, "a font shows the thumbnail Windows makes of it");
        }
#else
        // Of a file that is not a picture the desktop's own thumbnail is shown, when it is of the file as it is now.
        {
            const QString desktopBefore = Thumbnails::desktopFolder();
            const QString desktop = area.path() + QStringLiteral("/desktop");
            QDir().mkpath(desktop + QStringLiteral("/large"));
            Thumbnails::setDesktopFolder(desktop);
            const QDateTime written = QDateTime::fromSecsSinceEpoch(1700000000);
            // Spaces, brackets and an accent are written differently by different programs.
            auto prepare = [&](const QString &name, const QByteArray &address, qint64 seconds) {
                const QString path = area.path() + QLatin1Char('/') + name;
                QFile file(path);
                if (file.open(QIODevice::ReadWrite)) file.write("not a picture"), file.flush(), file.setFileTime(written, QFileDevice::FileModificationTime);
                file.close();
                if (address.isEmpty()) return path;
                QImage made(256, 144, QImage::Format_RGB32);
                made.fill(Qt::blue);
                made.setText(QStringLiteral("Thumb::URI"), QString::fromLatin1(address));
                made.setText(QStringLiteral("Thumb::MTime"), QString::number(seconds));
                made.save(desktop + QStringLiteral("/large/") + QString::fromLatin1(QCryptographicHash::hash(address, QCryptographicHash::Md5).toHex()) + QStringLiteral(".png"));
                return path;
            };
            const QByteArray base = "file://" + area.path().toUtf8() + '/';
            const QString video = prepare(QStringLiteral("a film (é).mkv"), base + "a%20film%20(%C3%A9).mkv", 1700000000);
            const QString glib = prepare(QStringLiteral("b;[1].pdf"), base + "b%3B%5B1%5D.pdf", 1700000000);
            const QString stale = prepare(QStringLiteral("old.mp4"), base + "old.mp4", 1600000000);
            const QString none = prepare(QStringLiteral("none.mp4"), {}, 0);
            auto shown = [&](const QString &path) {
                thumbs.lookup(path, 5, 128);
                QElapsedTimer clock;
                clock.start();
                while (thumbs.lookup(path, 5, 128).isNull() && clock.elapsed() < 1500) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
                return thumbs.lookup(path, 5, 128).size();
            };
            const QSize ofVideo = shown(video), ofDocument = shown(glib);
            if (ofVideo != ofDocument || ofVideo.isEmpty()) std::printf("video %dx%d, document %dx%d\n", ofVideo.width(), ofVideo.height(), ofDocument.width(), ofDocument.height());
            check(ofVideo == QSize(128, 72) && ofDocument == QSize(128, 72), "a video and a document show the thumbnail the desktop has made");
            check(shown(stale).isEmpty() && shown(none).isEmpty(), "one made of an older file is not shown, and a file without one has its icon");
            Thumbnails::setDesktopFolder(desktopBefore);
        }
#endif
        // A file that is not a picture, called one, stays without a thumbnail and does not break anything.
        const QString broken = area.path() + QStringLiteral("/broken.png");
        QFile bad(broken);
        if (bad.open(QIODevice::WriteOnly)) bad.write("not a png");
        bad.close();
        QEventLoop again;
        QTimer::singleShot(600, &again, &QEventLoop::quit);
        thumbs.lookup(broken, 1, 64);
        again.exec();
        check(thumbs.lookup(broken, 1, 64).isNull(), "a damaged picture has no thumbnail");

        // The window: modes change the row height and the icon size, and come back.
        const int normalRow = view->verticalHeader()->defaultSectionSize();
        window.setViewMode(2);
        check(model->thumbnailSize() == 128 && window.grid()->iconSize() == QSize(128, 128) && !window.grid()->isHidden() && view->isHidden(),
              "large thumbnails swap the table for a grid of big pictures");
        window.toggleViewMode(2);
        check(window.viewMode() == 0 && model->thumbnailSize() == 0 && window.grid()->isHidden() && !view->isHidden() &&
                  view->verticalHeader()->defaultSectionSize() == normalRow,
              "the same key again goes back to details");
        // Scrolling far in the grid shows rows that have not arrived: their cells must be as big as any other.
        window.setQuery(QString());
        settle([&] { window.runSearch(); });
        window.setThumbnailSize(128);
        window.show();
        QApplication::processEvents();
        QListView *g = window.grid();
        const QRect first = g->visualRect(model->index(0, ResultModel::Name));
        g->scrollTo(model->index(model->rowCount() / 2, ResultModel::Name), QAbstractItemView::PositionAtTop);
        QApplication::processEvents();
        const QRect far = g->visualRect(model->index(model->rowCount() / 2, ResultModel::Name));
        const QSize hint = g->itemDelegate()->sizeHint(QStyleOptionViewItem(), model->index(model->rowCount() / 2, ResultModel::Name));
        // Rows and pictures arriving must not lay the grid out again (that made it flicker).
        const int layoutsBefore = window.gridLayouts();
        emit model->dataChanged(model->index(0, 0), model->index(model->rowCount() - 1, ResultModel::ColumnCount - 1));
        emit model->thumbnails()->ready();
        QApplication::processEvents();
        check(window.gridLayouts() == layoutsBefore, "data arriving repaints the grid without laying it out again");
        check(far.isValid() && far.width() >= 128 && far.height() >= 128 && hint.width() >= 128 && hint.height() >= 128, "grid cells of rows that have not arrived are as big as the others");
        (void)first;
        // Every file of this computer: a step of the size, a notch of the wheel and a click do not depend on how many.
        {
            const QString before = window.query();
            window.setQuery(QString());
            settle([&] { window.runSearch(); });
            const auto took = [&](const std::function<void()> &act) {
                QElapsedTimer timer;
                timer.start();
                act();
                g->viewport()->repaint();
                return timer.nsecsElapsed() / 1e6;
            };
            QScrollBar *bar = g->verticalScrollBar();
            bar->setValue(bar->maximum() / 2);
            QApplication::processEvents();
            const int top = g->indexAt(QPoint(40, 40)).row();
            double zoom = 0, scroll = 0, click = 0;
            for (int step = 0; step < 4; ++step) {
                zoom = qMax(zoom, took([&] { window.setThumbnailSize(step % 2 ? 128 : 144); QApplication::processEvents(); }));
                scroll = qMax(scroll, took([&] { bar->setValue(bar->value() + bar->singleStep()); }));
                click = qMax(click, took([&] { window.selectOnly(g->indexAt(QPoint(40, 40)).row()); }));
            }
            std::printf("  thumbnails of %d files: %.1f ms a step of the size, %.1f ms a step of scrolling, %.1f ms a click\n", model->rowCount(), zoom, scroll, click);
            const int now = g->indexAt(QPoint(40, 40)).row();
            std::printf("  first file: %d, then %d\n", top, now);
            check(top > 0 && qAbs(now - top) < 200, "the files on the screen stay there while the pictures get larger and smaller");
            // Generous, for a busy computer: laying out a million cells took many times that.
            check(zoom < 250 && scroll < 250 && click < 250, "the size, the wheel and a click are quick in a grid of every file");
            g->scrollTo(model->index(model->rowCount() - 1, ResultModel::Name));
            check(g->viewport()->rect().contains(g->visualRect(model->index(model->rowCount() - 1, ResultModel::Name))), "and its last file can be scrolled to");
            window.setQuery(before);
            settle([&] { window.runSearch(); });
        }
        // A refresh waits while the list is being scrolled, so that the pages scrolling asks for are not held up by it.
        {
            QScrollBar *bar = g->verticalScrollBar();
            bar->setValue(bar->value() + 50);
            check(window.scrollingNow(), "a list that was just scrolled counts as being scrolled");
            QEventLoop pause;
            QTimer::singleShot(900, &pause, &QEventLoop::quit);
            pause.exec();
            check(!window.scrollingNow(), "and does not a moment later");
        }
        // Dragging the scroll bar far: the first paint of the new place already has every visible row.
        {
            // The pause above lets the refresh timer start a search. Synchronous paging deliberately waits
            // during a search; this check measures the first paint of an already completed result list.
            QScrollBar *bar = g->verticalScrollBar();
            int empty = 0, seen = 0;
            // The window waits for a page a moment only, and after a slow one not at all for 2 seconds: on a busy
            // computer once in a few times is enough.
            for (int attempt = 0; attempt < 10 && (seen <= 20 || empty > 0); ++attempt) {
                if (attempt > 0) {
                    QEventLoop pause;
                    QTimer::singleShot(2200, &pause, &QEventLoop::quit);
                    pause.exec();
                }
                settle([&] { window.runSearch(); });
                empty = seen = 0;
                for (int jump : {7, 2, 9, 4}) {
                    bar->setValue(bar->maximum() * jump / 10);
                    g->viewport()->grab();  // one paint, no event loop
                    for (int y = 20; y < g->viewport()->height(); y += 100)
                        for (int x = 20; x < g->viewport()->width(); x += 100) {
                            const QModelIndex at = g->indexAt(QPoint(x, y));
                            if (!at.isValid()) continue;
                            ++seen;
                            if (!model->loadedRow(at.row())) ++empty;
                        }
                }
            }
            check(seen > 20 && empty == 0, qPrintable(QStringLiteral("after dragging the scroll bar far, the first paint has every row that shows (seen %1, empty %2)").arg(seen).arg(empty)));
        }
        window.setThumbnailSize(0);
        // A click in the rows leaves the hidden grid alone, also while a program listens for accessibility (Qt would lay
        // out every cell), and asks the service for nothing the status bar does not show.
        {
            const bool listening = QAccessible::isActive();
            QAccessible::setActive(true);
            const int layouts = window.gridLayouts();
            int asked = 0;
            const auto hashes = QObject::connect(model, &ResultModel::requestHashes, [&] { ++asked; });
            window.selectOnly(1);
            QApplication::processEvents();
            window.selectOnly(0);
            QApplication::processEvents();
            QObject::disconnect(hashes);
            QAccessible::setActive(listening);
            check(window.gridLayouts() == layouts && asked == 0,
                  qPrintable(QStringLiteral("selecting a row does not lay out the hidden grid and asks for no run counts (%1 layouts, %2 asked)").arg(window.gridLayouts() - layouts).arg(asked)));
        }
        // The size is free, 32 to 256: a step is 16 pixels, and details come back below the smallest.
        window.setThumbnailSize(0);
        window.stepViewMode(1);
        const int resumed = window.thumbnailSize();
        check(resumed == 128, "going up from details returns to the size last used");
        window.stepViewMode(1);
        check(window.thumbnailSize() == 144 && window.grid()->iconSize() == QSize(144, 144) && model->thumbnailSize() == 144, "a step grows the pictures by 16 pixels");
        window.setThumbnailSize(100);
        check(window.thumbnailSize() == 100 && window.grid()->iconSize() == QSize(100, 100) && window.viewMode() == 2 && !window.grid()->isHidden(), "any size between is allowed");
        window.setThumbnailSize(5);
        check(window.thumbnailSize() == 32, "and the smallest is 32");
        window.setThumbnailSize(999);
        check(window.thumbnailSize() == 256, "and the largest 256");
        window.stepViewMode(1);
        check(window.thumbnailSize() == 256, "growing stops there");
        for (int i = 0; i < 20; ++i) window.stepViewMode(-1);
        check(window.thumbnailSize() == 0 && window.viewMode() == 0 && window.grid()->isHidden(), "and shrinking past 32 goes back to details");
        // A real image in the list gets its thumbnail.
        window.setQuery(QStringLiteral("ext:png path:/gui"));
        settle([&] { window.runSearch(); });
        window.setViewMode(1);
        bool shown = false;
        for (int tries = 0; tries < 50 && !shown && model->rowCount() > 0; ++tries) {
            for (int i = 0; i < qMin(5, model->rowCount()); ++i) {
                const QVariant d = model->data(model->index(i, ResultModel::Name), Qt::DecorationRole);
                shown |= d.metaType().id() == QMetaType::QPixmap && d.value<QPixmap>().width() <= 64;
            }
            QEventLoop pause;
            QTimer::singleShot(100, &pause, &QEventLoop::quit);
            pause.exec();
        }
        check(model->rowCount() == 0 || shown, "an image in the list shows its picture");
        // The grid selects whole rows, like the table, through the same selection.
        window.show();
        window.setViewMode(1);
        QApplication::processEvents();
        if (model->rowCount() > 0) {
            QListView *grid = window.grid();
            grid->scrollToTop();  // it may be where an earlier list was scrolled to
            const QRect cell = grid->visualRect(model->index(0, ResultModel::Name));
            check(grid->isVisible() && cell.isValid() && !cell.isEmpty() && cell.width() >= 64, "the grid lays the first row out as a cell");
            QMouseEvent press(QEvent::MouseButtonPress, QPointF(cell.center()), grid->viewport()->mapToGlobal(QPointF(cell.center())),
                              Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QMouseEvent release(QEvent::MouseButtonRelease, QPointF(cell.center()), grid->viewport()->mapToGlobal(QPointF(cell.center())),
                                Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(grid->viewport(), &press);
            QApplication::sendEvent(grid->viewport(), &release);
            check(window.selectedCount() == 1 && grid->currentIndex().row() == 0,
                  "clicking a picture selects that row");
            if (const ev::Row *row = model->waitForRow(0)) window.jumpTo(QString::fromUtf8(row->name()).left(1));
            check(window.selectedCount() == 1, "type to jump works in the grid");
        }
        window.setViewMode(0);
        // The launch options -thumbnails, -thumbnail-size and -details.
        CommandLine look;
        look.view = 1;
        window.applyCommandLine(look);
        check(window.thumbnailSize() > 0, "-thumbnails shows thumbnails");
        look.view = -1;
        look.thumbnailSize = 256;
        window.applyCommandLine(look);
        check(window.thumbnailSize() == 256, "-thumbnail-size sets the size when thumbnails are on");
        look.view = 0;
        look.thumbnailSize = 0;
        window.applyCommandLine(look);
        check(window.viewMode() == 0, "-details goes back to the list");
        look.view = -1;
        look.thumbnailSize = 128;
        window.applyCommandLine(look);
        check(window.viewMode() == 0, "-thumbnail-size alone leaves a detailed list alone");
        CommandLine round;
        look.view = 1;
        check(CommandLine::fromBytes(look.toBytes(), &round) && round.view == 1 && round.thumbnailSize == 128, "the view options survive the trip");
        // Window and search switches.
        CommandLine sw;
        sw.actions = {QStringLiteral("no-menu"), QStringLiteral("no-status-bar"), QStringLiteral("no-filter-bar"), QStringLiteral("width=700"),
                      QStringLiteral("height=500"), QStringLiteral("prefix"), QStringLiteral("ignore-punctuation"), QStringLiteral("filters-sidebar"),
                      QStringLiteral("sort-descending")};
        check(!sw.isEmpty() && CommandLine::fromBytes(sw.toBytes(), &round) && round.actions == sw.actions, "the switches survive the trip");
        window.setQuery(QStringLiteral("ext:png"));
        window.applyCommandLine(sw);
        check(window.menuBar()->isHidden() && window.statusBar()->isHidden() && window.findChild<QComboBox *>()->isHidden(), "-no-menu, -no-status-bar, -no-filter-bar hide them");
        check(window.width() == 700 && window.height() == 500, "-width and -height size the window");
        check(window.optionsText().contains(QStringLiteral("Prefix")) && window.optionsText().contains(QStringLiteral("punctuation")), "-prefix and -ignore-punctuation turn the options on");
        check(window.filtersDock()->isVisibleTo(&window), "-filters-sidebar shows the sidebar");
        CommandLine back;
        back.actions = {QStringLiteral("menu"), QStringLiteral("status-bar"), QStringLiteral("filter-bar"), QStringLiteral("no-prefix"),
                        QStringLiteral("no-ignore-punctuation"), QStringLiteral("no-filters-sidebar"), QStringLiteral("select-bottom-result")};
        settle([&] { window.applyCommandLine(back); });
        check(!window.menuBar()->isHidden() && !window.statusBar()->isHidden() && !window.findChild<QComboBox *>()->isHidden(), "-menu, -status-bar, -filter-bar show them again");
        check(!window.optionsText().contains(QStringLiteral("Prefix")), "-no-prefix turns it off");
        if (model->rowCount() > 1) check(window.view()->selectionModel()->hasSelection() && window.view()->currentIndex().row() == model->rowCount() - 1, "-select-bottom-result selects the last row");
        {
            CommandLine named;
            const ev::Row *first = model->rowCount() > 0 ? model->waitForRow(0) : nullptr;
            named.actions = {QStringLiteral("select=") + (first ? QString::fromUtf8(first->name()) : QString())};
            settle([&] { window.applyCommandLine(named); });
            check(window.view()->currentIndex().row() == 0 || model->rowCount() == 0, "-select <name> selects the result with that name");
            CommandLine state;
            state.actions = {QStringLiteral("maximize")};
            window.applyCommandLine(state);
            const bool maximized = window.windowState() & Qt::WindowMaximized;
            state.actions = {QStringLiteral("no-maximize"), QStringLiteral("fullscreen")};
            window.applyCommandLine(state);
            const bool full = window.windowState() & Qt::WindowFullScreen && !(window.windowState() & Qt::WindowMaximized);
            state.actions = {QStringLiteral("no-fullscreen"), QStringLiteral("minimize")};
            window.applyCommandLine(state);
            const bool minimized = window.windowState() & Qt::WindowMinimized;
            state.actions = {QStringLiteral("unminimize"), QStringLiteral("on-top")};
            window.applyCommandLine(state);
            const bool top = window.windowFlags() & Qt::WindowStaysOnTopHint && !(window.windowState() & Qt::WindowMinimized);
            state.actions = {QStringLiteral("no-on-top"), QStringLiteral("no-fullscreen")};
            window.applyCommandLine(state);
            check(maximized && full && minimized && top && !(window.windowFlags() & Qt::WindowStaysOnTopHint),
                  "-maximize, -fullscreen, -minimize, -unminimize, -on-top and their opposites set the window state");
            {
                // Hidden in the tray, or minimized, a maximized window comes back as it was, and the next start knows it.
                const QSize normal = window.size();
                window.showMaximized();
                window.hide();
                window.hotkeyPressed(1);
                const bool fromTray = window.isVisible() && window.isMaximized();
                window.showMinimized();
                window.hotkeyPressed(1);
                check(fromTray && window.isMaximized() && !window.isMinimized(), "a maximized window comes back from the tray and the taskbar maximized");
                AppSettings kept;
                const QVariant sizeBefore = kept.value(QStringLiteral("size")), stateBefore = kept.value(QStringLiteral("maximized"));
                window.keepSize(kept);
                check(kept.value(QStringLiteral("maximized")).toBool() && kept.value(QStringLiteral("size")).toSize() == normal, "and is kept with the size it has when it is not");
                window.showNormal();
                window.keepSize(kept);
                check(!kept.value(QStringLiteral("maximized")).toBool() && window.size() == normal, "restored it has that size again");
                sizeBefore.isValid() ? kept.setValue(QStringLiteral("size"), sizeBefore) : kept.remove(QStringLiteral("size"));
                stateBefore.isValid() ? kept.setValue(QStringLiteral("maximized"), stateBefore) : kept.remove(QStringLiteral("maximized"));
            }
            state.actions = {QStringLiteral("focus-results")};
            window.applyCommandLine(state);
            const bool inList = window.focusWidget() == window.view();
            state.actions = {QStringLiteral("focus-search")};
            window.applyCommandLine(state);
            check(inList && window.focusWidget() == window.searchBox(), "-focus-results and -focus-search move the focus");
            window.setQuery(QStringLiteral("ext:rs"));
            state.actions = {QStringLiteral("home")};
            window.applyCommandLine(state);
            check(window.query().isEmpty(), "-home goes to the home search");
            // -bookmark opens the bookmark with that name; -close closes a window.
            QList<Bookmark> keep = loadBookmarks();
            Bookmark mark;
            mark.name = QStringLiteral("launch test");
            mark.state.query = QStringLiteral("ext:toml");
            saveBookmarks(keep + QList<Bookmark>{mark});
            state.actions = {QStringLiteral("bookmark=Launch Test")};
            settle([&] { window.applyCommandLine(state); });
            check(window.query() == QStringLiteral("ext:toml"), "-bookmark opens the bookmark with that name");
            saveBookmarks(keep);
            MainWindow other(socket);
            other.show();
            state.actions = {QStringLiteral("close")};
            other.applyCommandLine(state);
            check(!other.isVisible(), "-close closes the window");
            other.show();
            // (The window in front is the one that is closed, and other sections may leave one there.)
            other.activateWindow();
            QCoreApplication::processEvents();
            other.takeRequest(state);
            check(!other.isVisible(), "-close given to the program already running closes the window and does not show it again");
        }
        CommandLine top;
        top.actions = {QStringLiteral("select-top-result")};
        settle([&] { window.applyCommandLine(top); });
        if (model->rowCount() > 0) check(window.view()->currentIndex().row() == 0, "-select-top-result selects the first row");
        window.setQuery(QString());
    }
}

void section58(WindowTestContext &ctx) {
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
        QTemporaryDir out;
        QString exportError;
        const int rows = model->rowCount();
        const QString efu = out.filePath(QStringLiteral("list.efu")), txt = out.filePath(QStringLiteral("list.txt"));
        check(window.exportResults(efu, &exportError) && window.exportResults(txt, &exportError), "results are exported");
        QFile e(efu), t(txt);
        const bool opened = e.open(QIODevice::ReadOnly) && t.open(QIODevice::ReadOnly);
        const QList<QByteArray> efuLines = e.readAll().split('\n'), txtLines = t.readAll().trimmed().split('\n');
        check(opened && efuLines.value(0).startsWith("Filename,Size,Date Modified,Date Created,Attributes") && efuLines.size() - 2 == rows && txtLines.size() == rows,
              "an .efu has its header and a row for each result, a .txt a path for each");
        check(window.exportResults(QStringLiteral("/nonexistent-folder/x.efu"), &exportError) == false && !exportError.isEmpty(), "an export that cannot be written says so");
        // Renaming and deleting: as the user, with the checks that keep a mistake from doing harm.
        auto touch = [](const QString &name, const QByteArray &data) {
            QFile f(name);
            return f.open(QIODevice::WriteOnly) && f.write(data) == data.size();
        };
        QFile a(out.filePath(QStringLiteral("a.txt"))), b(out.filePath(QStringLiteral("b.txt")));
        check(touch(a.fileName(), "x") && touch(b.fileName(), QByteArray()), "files for the rename and delete checks are made");
        QString why;
        check(!MainWindow::renameFile(a.fileName(), QStringLiteral("b.txt"), &why) && why.contains(QStringLiteral("exists")), "a rename onto an existing file is refused");
        check(!MainWindow::renameFile(a.fileName(), QStringLiteral("../x"), &why) && !MainWindow::renameFile(a.fileName(), QString(), &why), "and so is a name that is not one");
        check(MainWindow::renameFile(a.fileName(), QStringLiteral("c.txt"), &why) && QFile::exists(out.filePath(QStringLiteral("c.txt"))) && !a.exists(), "a file is renamed");
        QDir().mkpath(out.filePath(QStringLiteral("dir/inner")));
        check(touch(out.filePath(QStringLiteral("dir/inner/f.txt")), "y"), "and a folder with something in it");
        const int gone = MainWindow::deleteFiles({out.filePath(QStringLiteral("c.txt")), out.filePath(QStringLiteral("dir"))}, true, &why);
        check(gone == 2 && !QFile::exists(out.filePath(QStringLiteral("c.txt"))) && !QDir(out.filePath(QStringLiteral("dir"))).exists() && QFile::exists(b.fileName()),
              "files and folders are deleted for good, and only those asked for");
    }
}

void section59(WindowTestContext &ctx) {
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
        const auto catalogs = I18n::catalogs();
        const auto languages = I18n::languages(catalogs);
        check(I18n::defaultLanguage(languages, {QStringLiteral("en-Latn-GB")}) == QLatin1String("en_GB") &&
              I18n::defaultLanguage(languages, {QStringLiteral("en-AU")}) == QLatin1String("en_AU") &&
              I18n::defaultLanguage(languages, {QStringLiteral("C")}) == QLatin1String("en_US"),
              "User Default resolves UK and AU English and falls back to US English");
        window.show();
        window.showOptionsPage(0);
        auto visibleOptions = [&]() -> OptionsDialog * {
            for (auto *dialog : window.findChildren<OptionsDialog *>())
                if (dialog->isVisible()) return dialog;
            return nullptr;
        };
        auto *dialog = visibleOptions();
        auto *combo = dialog ? dialog->findChild<QComboBox *>(QStringLiteral("generalLanguage")) : nullptr;
        check(combo && combo->itemText(0) == QLatin1String("User Default") &&
              combo->itemText(combo->findData(I18n::defaultLanguage(languages))).endsWith(QLatin1String(" (User Default)")) &&
              combo->findData(QStringLiteral("en_AU")) < combo->findData(QStringLiteral("en_GB")) &&
              combo->findData(QStringLiteral("en_AU")) > 0,
              "language choices follow E0's English order and annotate the effective system language");
        auto choose = [&](const QString &language) {
            auto *visible = visibleOptions();
            if (!visible) return false;
            auto *picker = visible->findChild<QComboBox *>(QStringLiteral("generalLanguage"));
            auto *buttons = visible->findChild<QDialogButtonBox *>();
            if (!picker || !buttons || !buttons->button(QDialogButtonBox::Apply)) return false;
            picker->setCurrentIndex(picker->findData(language));
            QCoreApplication::processEvents();
            buttons->button(QDialogButtonBox::Apply)->click();
            QCoreApplication::processEvents();
            QCoreApplication::processEvents();
            return Options::load().language == language;
        };
        if (catalogs.contains(QStringLiteral("fr_FR"))) {
            const QString query = window.query();
            // A new search would move the results; files that change meanwhile only update them.
            int searches = 0;
            const auto counted = QObject::connect(model, &ResultModel::searchFinished, &window, [&] { ++searches; });
            const QPoint position = window.pos();
            check(choose(QStringLiteral("fr_FR")) && visibleOptions() &&
                  visibleOptions()->windowTitle() == I18n::text("Options") &&
                  window.menuBar()->actions().first()->text() == QLatin1String("&Fichier") &&
                  model->headerData(ResultModel::Name, Qt::Horizontal, Qt::DisplayRole).toString() == QLatin1String("Nom") &&
                  window.query() == query && searches == 0 && window.pos() == position,
                  "Apply updates Options, menus and headers in place and preserves the search and window position");
            QObject::disconnect(counted);
            check(choose(QStringLiteral("en_US")) && window.menuBar()->actions().first()->text() == QLatin1String("&File"),
                  "returning to English replaces the active catalog");
        }
        if (catalogs.contains(QStringLiteral("es_ES"))) {
            const bool applied = choose(QStringLiteral("es_ES"));
            auto *visible = visibleOptions();
            bool startupTranslated = false;
            if (visible) for (auto *checkbox : visible->findChildren<QCheckBox *>())
                if (checkbox->text() == QLatin1String("&Iniciar Everywhere al iniciar el sistema"))
                    startupTranslated = checkbox->toolTip().startsWith(QLatin1String("Inicia Everywhere"));
            check(applied && startupTranslated && window.searchBox()->placeholderText() == QLatin1String("Buscar"),
                  "Spanish applies to the startup checkbox, its tooltip and the search placeholder");
            const QTabBar *tabs = window.tabBar();
            const auto *pages = visible ? visible->findChild<QTreeWidget *>() : nullptr;
            check(applied && tabs && tabs->accessibleName() == QString::fromUtf8("Pesta\xc3\xb1" "as") && pages && pages->accessibleName() == QString::fromUtf8("P\xc3\xa1ginas"),
                  "what only a screen reader says is in the language too");
            // A pane worked in again after another has a mirror from before the language came.
            choose(QStringLiteral("en_US"));
            settle([&] { window.runCommand(QStringLiteral("Split View/Split Right")); });
            if (MirrorPane *mirror = window.paneMirror(1 - window.hostPaneIndex())) settle([&] { QMetaObject::invokeMethod(mirror, "resultsActivateRequested", Qt::DirectConnection); });
            while (window.paneCount() > 1) settle([&] { window.runCommand(QStringLiteral("Split View/Close Pane")); });
            choose(QStringLiteral("es_ES"));
            const int panes = window.paneCount();
            settle([&] { window.runCommand(QStringLiteral("Split View/Split Right")); });
            const auto said = [&] {
                const MirrorPane *mirror = window.paneMirror(1 - window.hostPaneIndex());
                return mirror ? QStringList{mirror->tabs()->accessibleName(), mirror->query()->accessibleName(), mirror->view()->accessibleName()} : QStringList();
            };
            const QStringList spanish = said();
            choose(QStringLiteral("en_US"));
            const QStringList english = said();
            std::printf("  a pane beside says: %s; then %s\n", qPrintable(spanish.join(QStringLiteral(", "))), qPrintable(english.join(QStringLiteral(", "))));
            check(panes == 1 && spanish.value(0) == QString::fromUtf8("Pesta\xc3\xb1" "as") && spanish.value(1) == QLatin1String("Buscar") && !spanish.value(2).isEmpty() &&
                      english == QStringList{QStringLiteral("Tabs"), QStringLiteral("Search"), QStringLiteral("Results")},
                  "the tabs, search box and list of a pane beside the one worked in have names for a screen reader, in the language");
            while (window.paneCount() > 1) settle([&] { window.runCommand(QStringLiteral("Split View/Close Pane")); });
            choose(QStringLiteral("en_US"));  // the sections after this one read the interface in English
        }
        if (auto *visible = visibleOptions()) visible->close();
    }
}

// Everything's keyboard shortcuts (the matrix's keyboard_shortcuts rows), each pressed as the keyboard does: through
// Qt's shortcut map, from the result list or the search box. Whatever a key opens (a dialog, a menu, a window) is noted
// and closed. A key whose command would change files or leave the program (delete, rename, open, exit, a native file
// dialog) is not pressed: the check is that it runs that command there; the commands have tests of their own.
void section60(WindowTestContext &ctx) {
    [[maybe_unused]] const auto &check = ctx.check;
    [[maybe_unused]] MainWindow &window = ctx.window;
    [[maybe_unused]] const auto &settle = ctx.settle;
    [[maybe_unused]] QTableView *view = ctx.view;
    [[maybe_unused]] ResultModel *model = ctx.model;
    window.show();
    window.setQuery(QStringLiteral("ext:toml"));
    settle([&] { window.runSearch(); });
    QWidget *box = window.searchBox();
    QStringList opened;
    // Presses `key` in `where`: as a shortcut if one has it, else as a key the widget itself takes.
    auto press = [&](QWidget *where, QKeyCombination key) {
        window.activateWindow();
        QApplication::setActiveWindow(&window);
        where->setFocus();
        QCoreApplication::processEvents();
        opened.clear();
        QTimer closer;
        closer.setInterval(30);
        QObject::connect(&closer, &QTimer::timeout, [&] {
            if (QWidget *modal = QApplication::activeModalWidget()) {
                opened << modal->windowTitle();
                if (auto *dialog = qobject_cast<QDialog *>(modal)) dialog->reject();
                else modal->close();
            }
            if (QWidget *popup = QApplication::activePopupWidget()) {
                opened << QString::fromLatin1(popup->metaObject()->className());
                popup->close();
            }
        });
        QSet<QWidget *> before;
        for (QWidget *w : QApplication::topLevelWidgets())
            if (w->isVisible()) before.insert(w);
        closer.start();
        if (!qt_sendShortcutOverrideEvent(where, 0, key.key(), key.keyboardModifiers(), QString(), false, 1)) {
            QKeyEvent down(QEvent::KeyPress, key.key(), key.keyboardModifiers());
            QCoreApplication::sendEvent(where, &down);
        }
        for (int i = 0; i < 5; ++i) QCoreApplication::processEvents();
        closer.stop();
        for (QWidget *w : QApplication::topLevelWidgets())
            if (w->isVisible() && !before.contains(w) && w != &window) {
                opened << w->windowTitle();
                w->close();
            }
        QCoreApplication::processEvents();
    };
    auto runs = [&](const QString &keys, QWidget *where, const QString &command) {
        return window.commandForKey(QKeySequence::fromString(keys, QKeySequence::PortableText), where) == command;
    };
    auto openedOne = [&](const QString &part) {
        for (const QString &title : opened)
            if (title.contains(part, Qt::CaseInsensitive)) return true;
        return false;
    };

    // Sorting.
    const struct { Qt::Key key; int column; const char *line; } sorts[] = {
        {Qt::Key_1, ResultModel::Name, "Ctrl+1 sorts by name"},
        {Qt::Key_2, ResultModel::Path, "Ctrl+2 sorts by path"},
        {Qt::Key_3, ResultModel::Size, "Ctrl+3 sorts by size"},
        {Qt::Key_4, ResultModel::Extension, "Ctrl+4 sorts by extension"},
        {Qt::Key_5, ResultModel::Type, "Ctrl+5 sorts by type"},
        {Qt::Key_6, ResultModel::Modified, "Ctrl+6 sorts by date modified"},
        {Qt::Key_7, ResultModel::Created, "Ctrl+7 sorts by date created"},
        {Qt::Key_8, ResultModel::Attributes, "Ctrl+8 sorts by attributes"},
        {Qt::Key_9, ResultModel::RecentlyChanged, "Ctrl+9 sorts by date recently changed"},
    };
    for (const auto &sort : sorts) {
        press(view, QKeyCombination(Qt::ControlModifier, sort.key));
        settle([] {});
        check(window.sortColumn() == sort.column, sort.line);
    }
    press(view, QKeyCombination(Qt::ControlModifier, Qt::Key_1));
    settle([] {});

    // The window and the view.
    const bool preview = window.options().showPreview;
    press(view, QKeyCombination(Qt::AltModifier, Qt::Key_P));
    const bool flipped = window.options().showPreview != preview;
    press(view, QKeyCombination(Qt::AltModifier, Qt::Key_P));
    check(flipped && window.options().showPreview == preview, "Alt+P shows the preview pane and hides it again");
    const bool full = window.isFullScreen();
    press(box, QKeyCombination(Qt::NoModifier, Qt::Key_F11));
    const bool fullFlipped = window.isFullScreen() != full;
    press(view, QKeyCombination(Qt::NoModifier, Qt::Key_F11));
    check(fullFlipped && window.isFullScreen() == full, "F11 makes the window full screen and back, from the search box or the list");
    const QSize size = window.size();
    press(view, QKeyCombination(Qt::AltModifier, Qt::Key_2));
    check(window.size() == QSize(640, 497), "Alt+2 makes the window 640 by 497");
    press(view, QKeyCombination(Qt::AltModifier, Qt::Key_3));
    check(window.size() == QSize(768, 597), "Alt+3 makes the window 768 by 597");
    window.resize(size);
    const struct { Qt::Key key; const char *line; } views[] = {
        {Qt::Key_1, "Ctrl+Shift+1 shows extra large thumbnails"},
        {Qt::Key_2, "Ctrl+Shift+2 shows large thumbnails"},
        {Qt::Key_3, "Ctrl+Shift+3 shows medium thumbnails"},
    };
    int previous = -1;
    for (const auto &v : views) {
        press(view, QKeyCombination(Qt::ControlModifier | Qt::ShiftModifier, v.key));
        check(window.thumbnailSize() > 0 && window.thumbnailSize() != previous, v.line);
        previous = window.thumbnailSize();
    }
    press(window.focusWidget() ? window.focusWidget() : view, QKeyCombination(Qt::ControlModifier | Qt::AltModifier, Qt::Key_Plus));
    const int bigger = window.thumbnailSize();
    check(bigger > previous, "Ctrl+Alt+Plus makes the thumbnails larger");
    press(window.focusWidget() ? window.focusWidget() : view, QKeyCombination(Qt::ControlModifier | Qt::AltModifier, Qt::Key_Minus));
    check(window.thumbnailSize() > 0 && window.thumbnailSize() < bigger, "Ctrl+Alt+Minus makes them smaller");
    press(window.focusWidget() ? window.focusWidget() : view, QKeyCombination(Qt::ControlModifier | Qt::ShiftModifier, Qt::Key_6));
    check(window.thumbnailSize() == 0, "Ctrl+Shift+6 goes back to details");
    // Ctrl and the mouse wheel step the view, as in Everything.
    {
        view->setFocus();
        QWheelEvent wheel(QPointF(20, 20), view->viewport()->mapToGlobal(QPointF(20, 20)), QPoint(), QPoint(0, 120), Qt::NoButton,
                          Qt::ControlModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(view->viewport(), &wheel);
        QCoreApplication::processEvents();
        const bool stepped = window.thumbnailSize() > 0;
        press(window.focusWidget() ? window.focusWidget() : view, QKeyCombination(Qt::ControlModifier | Qt::ShiftModifier, Qt::Key_6));
        check(stepped && window.thumbnailSize() == 0, "Ctrl and the mouse wheel change the view");
    }
    view->setFocus();
    const qreal text = view->font().pointSizeF();
    press(view, QKeyCombination(Qt::ControlModifier, Qt::Key_Minus));
    const qreal smaller = view->font().pointSizeF();
    press(view, QKeyCombination(Qt::ControlModifier, Qt::Key_0));
    check(smaller < text && qFuzzyCompare(view->font().pointSizeF(), text), "Ctrl+Minus makes the text smaller and Ctrl+0 puts it back");
    {
        const int column = ResultModel::Path;
        const bool hidden = view->isColumnHidden(column);
        view->setColumnHidden(column, false);
        view->setColumnWidth(column, 12);
        press(view, QKeyCombination(Qt::ControlModifier | Qt::KeypadModifier, Qt::Key_Plus));
        check(view->columnWidth(column) > 12, "Ctrl and the keypad's Plus size every column to fit");
        view->setColumnHidden(column, hidden);
    }

    // Dialogs and windows the keys open.
    press(view, QKeyCombination(Qt::ControlModifier, Qt::Key_P));
    check(openedOne(QStringLiteral("Options")), "Ctrl+P opens Options");
    press(view, QKeyCombination(Qt::ControlModifier, Qt::Key_F1));
    check(openedOne(QStringLiteral("About")), "Ctrl+F1 opens About");
    press(view, QKeyCombination(Qt::ControlModifier, Qt::Key_D));
    check(!opened.isEmpty() && runs(QStringLiteral("Ctrl+D"), view, QStringLiteral("Bookmarks/Add to Bookmarks...")),
          "Ctrl+D adds the search to the bookmarks");
    press(view, QKeyCombination(Qt::ControlModifier | Qt::ShiftModifier, Qt::Key_B));
    check(!opened.isEmpty() && runs(QStringLiteral("Ctrl+Shift+B"), view, QStringLiteral("Bookmarks/Organize Bookmarks...")),
          "Ctrl+Shift+B organizes the bookmarks");
    press(view, QKeyCombination(Qt::ControlModifier, Qt::Key_H));
    const bool find = !opened.isEmpty();
    press(view, QKeyCombination(Qt::ControlModifier | Qt::ShiftModifier, Qt::Key_H));
    check(find && !opened.isEmpty(), "Ctrl+H finds a search in the history and Ctrl+Shift+H organizes it");
    press(view, QKeyCombination(Qt::ControlModifier, Qt::Key_N));
    check(!opened.isEmpty(), "Ctrl+N opens a new search window");

    // Searching again, going back and forward, home.
    {
        int ran = 0;
        const QMetaObject::Connection counting = QObject::connect(model, &ResultModel::searchFinished, [&] { ++ran; });
        press(view, QKeyCombination(Qt::NoModifier, Qt::Key_F5));
        settle([] {});
        QObject::disconnect(counting);
        check(ran > 0, "F5 reloads the results");
    }
    check(runs(QStringLiteral("Alt+Home"), view, QStringLiteral("History/Home")) && runs(QStringLiteral("Alt+Left"), view, QStringLiteral("History/Back")) &&
              runs(QStringLiteral("Alt+Right"), view, QStringLiteral("History/Forward")),
          "Alt+Home, Alt+Left and Alt+Right go home, back and forward");

    // Selecting, focus and scrolling.
    press(view, QKeyCombination(Qt::ControlModifier, Qt::Key_A));
    check(model->rowCount() > 0 && window.selectedCount() == model->rowCount(), "Ctrl+A in the list selects every result");
    window.setQuery(QStringLiteral("ext:toml"));
    press(box, QKeyCombination(Qt::ControlModifier, Qt::Key_A));
    check(window.searchBox()->selectedText() == QStringLiteral("ext:toml"), "Ctrl+A in the search box selects its text");
    check(runs(QStringLiteral("Ctrl+Space"), box, QStringLiteral("Search Edit/Complete Word")), "Ctrl+Space in the search box completes the search");
    {
        const int column = ResultModel::Path;
        const bool hidden = view->isColumnHidden(column);
        const int width = view->columnWidth(column);
        view->setColumnHidden(column, false);
        view->setColumnWidth(column, 4000);
        QScrollBar *across = view->horizontalScrollBar();
        across->setValue(across->maximum() / 2);
        const int middle = across->value();
        press(view, QKeyCombination(Qt::NoModifier, Qt::Key_Right));
        const int right = across->value();
        press(view, QKeyCombination(Qt::NoModifier, Qt::Key_Left));
        const int left = across->value();
        check(right > middle && left < right, "Left and Right scroll the list sideways");
        across->setValue(middle);
        press(view, QKeyCombination(Qt::ControlModifier, Qt::Key_Right));
        const int pageRight = across->value();
        press(view, QKeyCombination(Qt::ControlModifier, Qt::Key_Left));
        // (This list scrolls sideways by whole columns, so a page can be one step.)
        check(pageRight - middle >= right - middle && pageRight > middle && across->value() < pageRight, "Ctrl+Left and Ctrl+Right scroll a page sideways");
        view->setColumnWidth(column, width);
        view->setColumnHidden(column, hidden);
    }

    // Keys whose commands change files or leave: what they run, and where.
    check(runs(QStringLiteral("F2"), view, QStringLiteral("File/Rename")), "F2 in the list renames the focused result");
    check(runs(QStringLiteral("Del"), view, QStringLiteral("File/Delete")), "Delete in the list moves the selection to the Recycle Bin");
    check(runs(QStringLiteral("Shift+Del"), view, QStringLiteral("File/Delete (Permanently)")), "Shift+Delete in the list deletes the selection for good");
    check(runs(QStringLiteral("Ctrl+Return"), view, QStringLiteral("File/Open Path")), "Ctrl+Enter in the list opens the path of the selection");
    check(runs(QStringLiteral("Alt+Return"), view, QStringLiteral("File/Properties")), "Alt+Enter in the list shows the properties of the selection");
    check(runs(QStringLiteral("Ctrl+X"), view, QStringLiteral("Edit/Cut")), "Ctrl+X in the list cuts the selection");
    check(runs(QStringLiteral("Ctrl+C"), view, QStringLiteral("Edit/Copy")) && runs(QStringLiteral("Ctrl+Ins"), view, QStringLiteral("Edit/Copy")),
          "Ctrl+C and Ctrl+Insert in the list copy the selection");
    check(runs(QStringLiteral("Ctrl+V"), view, QStringLiteral("Edit/Paste")) && runs(QStringLiteral("Shift+Ins"), view, QStringLiteral("Edit/Paste")),
          "Ctrl+V and Shift+Insert in the list paste into the selected folder");
    check(runs(QStringLiteral("Ctrl+Shift+C"), view, QStringLiteral("File/Copy Full Path")), "Ctrl+Shift+C in the list copies the full path of the selection");
    check(runs(QStringLiteral("Shift+F10"), view, QStringLiteral("Result List/Context Menu")), "Shift+F10 in the list shows the context menu of the selection");
    check(runs(QStringLiteral("Ctrl+O"), view, QStringLiteral("File/Open File List...")), "Ctrl+O opens a file list");
    check(runs(QStringLiteral("Ctrl+S"), view, QStringLiteral("File/Export...")), "Ctrl+S exports the results");
    check(runs(QStringLiteral("Ctrl+Q"), view, QStringLiteral("File/Exit")), "Ctrl+Q exits");
    check(runs(QStringLiteral("F1"), view, QStringLiteral("Help/Everywhere Help")), "F1 shows the help");

    // Keys Everything 1.5 gave other commands than the 1.4 keyboard page says (the owner follows 1.5): what each does now.
    {
        const int tabs = window.tabCount();
        press(view, QKeyCombination(Qt::ControlModifier, Qt::Key_T));
        const bool added = window.tabCount() == tabs + 1;
        const int now = window.currentTab();
        press(view, QKeyCombination(Qt::ControlModifier, Qt::Key_Tab));
        const int next = window.currentTab();
        press(view, QKeyCombination(Qt::ControlModifier | Qt::ShiftModifier, Qt::Key_Backtab));
        const bool around = next != now && window.currentTab() == now;
        check(added, "Ctrl+T opens a new tab (Everything 1.5)");
        check(around, "Ctrl+Tab and Ctrl+Shift+Tab go to the next and previous tab (1.5)");
        press(view, QKeyCombination(Qt::ControlModifier, Qt::Key_W));
        const bool closed = window.tabCount() == tabs;
        Options o = window.options();
        const bool escapeCloses = o.escapeCloses;
        o.escapeCloses = true;
        window.applyOptions(o);
        window.setQuery(QString());
        // (The empty search runs first: Escape while it runs would stop it instead, as in Everything.)
        settle([&] { window.runSearch(); });
        press(box, QKeyCombination(Qt::NoModifier, Qt::Key_Escape));
        const bool escaped = !window.isVisible();
        window.show();
        o.escapeCloses = escapeCloses;
        window.applyOptions(o);
        check(closed && escaped, "Ctrl+W closes the tab (1.5), and Escape in an empty search box closes the window when the option says so");
    }
    press(view, QKeyCombination(Qt::ControlModifier, Qt::Key_B));
    check(!opened.isEmpty() && runs(QStringLiteral("Ctrl+B"), view, QStringLiteral("Bookmarks/Find Bookmark...")), "Ctrl+B finds a bookmark (1.5)");
    {
        window.setQuery(QStringLiteral("ext:toml"));
        press(view, QKeyCombination(Qt::ControlModifier, Qt::Key_E));
        const bool ctrlE = box->hasFocus() && window.searchBox()->selectedText() == QStringLiteral("ext:toml");
        press(view, QKeyCombination(Qt::AltModifier, Qt::Key_D));
        const bool altD = box->hasFocus() && window.searchBox()->selectedText() == QStringLiteral("ext:toml");
        check(ctrlE && altD && runs(QStringLiteral("Ctrl+Shift+E"), view, QStringLiteral("File/Read Extended Information")),
              "Ctrl+E and Alt+D put the focus in the search box with its text selected, and Ctrl+Shift+E reads extended information (1.5)");
        press(view, QKeyCombination(Qt::ControlModifier, Qt::Key_F));
        const bool find = window.findBar() && window.findBar()->isVisible();
        if (window.findBar()) window.findBar()->hide();
        check(find && runs(QStringLiteral("F3"), view, QStringLiteral("Edit/Find Next")) && altD,
              "F3 finds the next, Ctrl+F opens the find bar and Alt+D focuses the search box (1.5)");
    }
    press(view, QKeyCombination(Qt::ControlModifier | Qt::ShiftModifier, Qt::Key_K));
    check(openedOne(QStringLiteral("Filters")) && window.commandForKey(QKeySequence(QStringLiteral("Ctrl+Shift+F")), view).isEmpty() &&
              window.commandForKey(QKeySequence(QStringLiteral("Ctrl+Shift+F")), box).isEmpty(),
          "Ctrl+Shift+K organizes the filters, and Ctrl+Shift+F has no key (1.5)");
    {
        bool none = true;
        for (const char *key : {"Ctrl+I", "Ctrl+M", "Ctrl+R", "Ctrl+U"})
            for (QWidget *where : {static_cast<QWidget *>(view), box})
                none = none && window.commandForKey(QKeySequence(QString::fromLatin1(key)), where).isEmpty();
        press(view, QKeyCombination(Qt::ControlModifier | Qt::ShiftModifier, Qt::Key_I));
        check(none && openedOne(QStringLiteral("Journal")), "Ctrl+I, Ctrl+M, Ctrl+R and Ctrl+U have no key, and Ctrl+Shift+I opens the Index Journal (1.5)");
    }
    press(view, QKeyCombination(Qt::ControlModifier, Qt::Key_QuoteLeft));
    check(!opened.isEmpty() && runs(QStringLiteral("Ctrl+`"), view, QStringLiteral("Tools/Debug/Console")), "Ctrl+` shows the debug console");
    {
        window.setQuery(QStringLiteral("ext:toml"));
        settle([&] { window.runSearch(); });
        view->clearSelection();
        view->setCurrentIndex(QModelIndex());
        press(box, QKeyCombination(Qt::NoModifier, Qt::Key_Return));
        QCoreApplication::processEvents();
        check(model->rowCount() == 0 || (view->hasFocus() && window.selectedCount() == 1 && view->currentIndex().row() == 0),
              "Enter in the search box goes to the list and selects the first result");
    }
    {
        window.setQuery(QStringLiteral("alpha beta"));
        box->setFocus();
        // A point inside "beta": past the box's margin and the text before it.
        const QPoint at(window.searchBox()->contentsRect().left() + window.searchBox()->textMargins().left() + 2 +
                            box->fontMetrics().horizontalAdvance(QStringLiteral("alpha be")),
                        box->height() / 2);
        QMouseEvent press1(QEvent::MouseButtonPress, at, box->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QMouseEvent release1(QEvent::MouseButtonRelease, at, box->mapToGlobal(at), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QMouseEvent twice(QEvent::MouseButtonDblClick, at, box->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(box, &press1);
        QCoreApplication::sendEvent(box, &release1);
        QCoreApplication::sendEvent(box, &twice);
        QCoreApplication::sendEvent(box, &release1);
        const QString word = window.searchBox()->selectedText();
        QMouseEvent thrice(QEvent::MouseButtonPress, at, box->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(box, &thrice);
        QCoreApplication::sendEvent(box, &release1);
        check(word.trimmed() == QStringLiteral("beta"), "a double click in the search box selects a word");
        check(window.searchBox()->selectedText() == QStringLiteral("alpha beta"), "a triple click selects all of it");
        window.setQuery(QString());
    }

    // Escape while a search is out stops it, and does nothing else.
    {
        window.setQuery(QStringLiteral("ext:toml"));
        const int before = model->cancelRequests();
        window.runSearch();
        const bool out = model->isSearching();
        QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
        QCoreApplication::sendEvent(window.searchBox(), &escape);
        const bool asked = model->cancelRequests() == before + 1;
        settle([] {});
        check(out && asked && window.isVisible() && window.query() == QStringLiteral("ext:toml"), "Escape while a search runs cancels it, and does nothing else");
    }
#ifdef Q_OS_WIN
    // The window hotkeys, pressed as the keyboard does for the whole desktop; Windows tells the program wherever the
    // focus is. Keys no keyboard has (F13 to F15), so nothing else takes them.
    {
        const Options kept = window.options();
        Options o = kept;
        o.globalHotkey = QStringLiteral("Ctrl+Alt+Shift+F13");
        o.hotkeyNewWindow = QStringLiteral("Ctrl+Alt+Shift+F14");
        o.hotkeyToggle = QStringLiteral("Ctrl+Alt+Shift+F15");
        window.applyOptions(o);
        auto waitFor = [](const std::function<bool()> &done) {
            for (int i = 0; i < 100 && !done(); ++i) {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
                QThread::msleep(20);
            }
            return done();
        };
        window.hide();
        const bool shown = WindowsHotkeys::type(o.globalHotkey) && waitFor([&] { return window.isVisible(); });
        check(shown, "the Show window hotkey brings the window up from any program");
        QApplication::setActiveWindow(&window);
        window.activateWindow();
        QCoreApplication::processEvents();
        const bool hidden = WindowsHotkeys::type(o.hotkeyToggle) && waitFor([&] { return !window.isVisible(); });
        const bool back = WindowsHotkeys::type(o.hotkeyToggle) && waitFor([&] { return window.isVisible(); });
        check(hidden && back, "the Toggle window hotkey hides the window in front and brings it back");
        auto windows = [] {
            QList<QWidget *> out;
            for (QWidget *w : QApplication::topLevelWidgets())
                if (qobject_cast<MainWindow *>(w) && w->isVisible()) out << w;
            return out;
        };
        const QList<QWidget *> before = windows();
        const bool another = WindowsHotkeys::type(o.hotkeyNewWindow) && waitFor([&] { return windows().size() > before.size(); });
        for (QWidget *w : windows())
            if (!before.contains(w)) w->close();
        check(another, "the New window hotkey opens a new search window");
        window.applyOptions(kept);
        window.show();
    }
    // OK and Apply carry Windows' shield only when they will ask for elevation.
    {
        OptionsDialog dialog(window.options(), ctx.socket);
        auto *buttons = dialog.findChild<QDialogButtonBox *>();
        QPushButton *ok = buttons ? buttons->button(QDialogButtonBox::Ok) : nullptr;
        QPushButton *apply = buttons ? buttons->button(QDialogButtonBox::Apply) : nullptr;
        QCheckBox *other = nullptr;
        for (QCheckBox *box : dialog.findChildren<QCheckBox *>()) {
            const QString name = box->objectName();
            if (box->isEnabled() && !box->text().isEmpty() && name != QStringLiteral("generalService") && name != QStringLiteral("generalAdminIndexing") &&
                name != QStringLiteral("generalRunAdmin") && name != QStringLiteral("generalStoreData") && !name.startsWith(QLatin1String("exclude")) &&
                // The backend's own settings (servers, folders, fast sorts, journal) would change the test backend's file.
                !name.startsWith(QLatin1String("http")) && !name.startsWith(QLatin1String("etp")) && !name.startsWith(QLatin1String("extra")) &&
                !name.startsWith(QLatin1String("fast:")) && !name.startsWith(QLatin1String("index:")) && name != QStringLiteral("enableJournal") && name != QStringLiteral("multiUserDatabase") &&
                name != QStringLiteral("indexRecentChanges")) {
                other = box;
                box->click();
                QCoreApplication::processEvents();  // the dialog sees a change on its next turn
                if (apply && apply->isEnabled()) break;
                box->click();
                QCoreApplication::processEvents();
                other = nullptr;
            }
        }
        check(ok && apply && other && apply->isEnabled() && ok->icon().isNull() && apply->icon().isNull(),
              "changing a setting other than the indexing mode puts no shield on OK and Apply");
        // Nor does Apply then touch the mode or the service, whatever their state on this machine (a service left
        // installed beside a Manual window was removed by such an Apply).
        int modeChanges = 0;
        QObject::connect(&dialog, &OptionsDialog::indexingModeChosen, [&] { ++modeChanges; });
        if (apply && apply->isEnabled()) apply->click();
        check(apply && modeChanges == 0, "and Apply leaves the indexing mode and the service alone");
        if (auto *helper = dialog.findChild<QCheckBox *>(QStringLiteral("generalAdminIndexing"))) {
            helper->click();
            const QIcon shield = OptionsDialog::elevationIcon();
            const QImage want = shield.pixmap(16).toImage();
            check(!shield.isNull() && ok && ok->icon().pixmap(16).toImage() == want && apply->icon().pixmap(16).toImage() == want &&
                      want != QIcon(QStringLiteral(":/icons/resources/glyphs/shield.svg")).pixmap(16).toImage(),
                  "choosing to index as administrator puts Windows' own shield on OK and Apply");
        }
    }
#endif

    // Where a key works: one for the whole window from anywhere, one of the result list only there.
    check(runs(QStringLiteral("F5"), box, QStringLiteral("View/Refresh")) && runs(QStringLiteral("F5"), view, QStringLiteral("View/Refresh")),
          "a Global key works in the search box and in the list");
    check(runs(QStringLiteral("Del"), view, QStringLiteral("File/Delete")) && !runs(QStringLiteral("Del"), box, QStringLiteral("File/Delete")),
          "a Result List key works only in the list");
    window.setQuery(QString());
    settle([&] { window.runSearch(); });
}

// Everything's command line options (the matrix's command_line_options rows), read from real arguments by the parser a
// launch uses (CommandLine::options and fromParser) and given to the window as a launch hands them over.
void section61(WindowTestContext &ctx) {
    [[maybe_unused]] const auto &check = ctx.check;
    [[maybe_unused]] MainWindow &window = ctx.window;
    [[maybe_unused]] const auto &settle = ctx.settle;
    [[maybe_unused]] QTableView *view = ctx.view;
    [[maybe_unused]] ResultModel *model = ctx.model;
    window.show();
    auto read = [](const QStringList &args) {
        QCommandLineParser parser;
        parser.setSingleDashWordOptionMode(QCommandLineParser::ParseAsLongOptions);
        parser.addOptions(CommandLine::options());
        parser.parse(QStringList{QStringLiteral("everywhere")} + args);
        return CommandLine::fromParser(parser);
    };
    auto launch = [&](const QStringList &args) {
        const CommandLine request = read(args);
        settle([&] { window.applyCommandLine(request); });
        return request;
    };

    // -rename, -copyto, -moveto and their -list forms open the Advanced dialogs with the files named; each on files of
    // its own. The dialog is answered by a timer: formats set, then OK.
    {
        QTemporaryDir ops;
        const QString dir = QDir::cleanPath(ops.path());
        auto make = [&](const QString &name) {
            QFile f(dir + QLatin1Char('/') + name);
            return f.open(QIODevice::WriteOnly) && f.write("x") == 1;
        };
        auto list = [&](const QString &name, const QStringList &lines) {
            QFile f(dir + QLatin1Char('/') + name);
            if (f.open(QIODevice::WriteOnly)) f.write(lines.join(QLatin1Char('\n')).toUtf8() + "\n\n");
            return dir + QLatin1Char('/') + name;
        };
        bool made = true;
        for (const char *name : {"r1.txt", "r2.txt", "c1.txt", "m1.txt", "lr1.txt", "lc1.txt", "lm1.txt", "lm2.txt"}) made = made && make(QString::fromLatin1(name));
        auto answer = [&](const QStringList &args, const QString &oldFormat, const QString &newFormat, QString *title, int *count, bool regex = false) {
            QTimer timer;
            timer.setInterval(20);
            QObject::connect(&timer, &QTimer::timeout, [&] {
                auto *dialog = qobject_cast<AdvancedRenameDialog *>(QApplication::activeModalWidget());
                if (!dialog) return;
                timer.stop();
                *title = dialog->windowTitle();
                dialog->regexBox()->setChecked(regex);
                dialog->setFormats(oldFormat, newFormat);
                *count = static_cast<int>(dialog->newNames().size());
                dialog->accept();
            });
            timer.start();
            launch(args);
        };
        auto exists = [&](const QString &name) { return QFileInfo::exists(dir + QLatin1Char('/') + name); };
        QString title;
        int count = 0;
        answer({QStringLiteral("-rename"), dir + QStringLiteral("/r1.txt"), dir + QStringLiteral("/r2.txt")}, QStringLiteral("%1.txt"), QStringLiteral("%1-new.txt"), &title, &count);
        check(made && title.startsWith(QLatin1String("Rename")) && count == 2 && exists(QStringLiteral("r1-new.txt")) && exists(QStringLiteral("r2-new.txt")) && !exists(QStringLiteral("r1.txt")),
              "-rename opens Advanced Rename with the files named, and renames them");
        title.clear();
        count = 0;
        answer({QStringLiteral("-copyto"), dir + QStringLiteral("/c1.txt")}, dir + QStringLiteral("/%1.txt"), dir + QStringLiteral("/copies/%1.txt"), &title, &count);
        check(title.startsWith(QLatin1String("Copy To")) && count == 1 && exists(QStringLiteral("copies/c1.txt")) && exists(QStringLiteral("c1.txt")),
              "-copyto opens Advanced Copy To with the files named, and copies them");
        title.clear();
        count = 0;
        answer({QStringLiteral("-moveto"), dir + QStringLiteral("/m1.txt")}, dir + QStringLiteral("/%1.txt"), dir + QStringLiteral("/moved/%1.txt"), &title, &count);
        check(title.startsWith(QLatin1String("Move To")) && count == 1 && exists(QStringLiteral("moved/m1.txt")) && !exists(QStringLiteral("m1.txt")),
              "-moveto opens Advanced Move To with the files named, and moves them");
        // A folder and a file in it, where one rule sends both: the folder goes with all that is in it, and comes back (#381).
        QDir().mkpath(dir + QStringLiteral("/pair"));
        const bool pair = make(QStringLiteral("pair/in.txt")) && make(QStringLiteral("pair/other.txt"));
        answer({QStringLiteral("-moveto"), dir + QStringLiteral("/pair"), dir + QStringLiteral("/pair/in.txt")}, dir + QStringLiteral("/%1"), dir + QStringLiteral("/moved/%1"), &title, &count);
        const bool went = exists(QStringLiteral("moved/pair/in.txt")) && exists(QStringLiteral("moved/pair/other.txt")) && !exists(QStringLiteral("pair"));
        settle([&] { window.undo(); });
        check(pair && went && exists(QStringLiteral("pair/in.txt")) && exists(QStringLiteral("pair/other.txt")) && !exists(QStringLiteral("moved/pair")), "a folder and a file in it are moved together, and come back");
        // And where the file gets another name: it has that in the folder's new place.
        QDir().mkpath(dir + QStringLiteral("/Q"));
        const bool own = make(QStringLiteral("Q/a.txt"));
        answer({QStringLiteral("-moveto"), dir + QStringLiteral("/Q"), dir + QStringLiteral("/Q/a.txt")}, QStringLiteral("^(.*/)([^/]*)$"), QStringLiteral("\\1new-\\2"), &title, &count, true);
        const bool named = exists(QStringLiteral("new-Q/new-a.txt")) && !exists(QStringLiteral("Q"));
        std::printf("  %s; %s\n", qPrintable(QDir(dir + QStringLiteral("/new-Q")).entryList(QDir::Files).join(QStringLiteral(", "))), qPrintable(window.statusText()));
        settle([&] { window.undo(); });
        check(own && named && exists(QStringLiteral("Q/a.txt")) && !exists(QStringLiteral("new-Q")), "a file in a folder that is moved too can have a new name of its own, and both come back");
        // The list forms: one path a line, a relative one taken from the list's folder, quotes dropped, blank lines skipped.
        title.clear();
        count = 0;
        answer({QStringLiteral("-rename-list"), list(QStringLiteral("rename.txt"), {QStringLiteral("lr1.txt")})}, QStringLiteral("%1.txt"), QStringLiteral("%1-new.txt"), &title, &count);
        check(title.startsWith(QLatin1String("Rename")) && count == 1 && exists(QStringLiteral("lr1-new.txt")),
              "-rename-list opens Advanced Rename with the files the text file lists");
        title.clear();
        count = 0;
        answer({QStringLiteral("-copy-to-list"), list(QStringLiteral("copy.txt"), {QLatin1Char('"') + dir + QStringLiteral("/lc1.txt\"")})}, dir + QStringLiteral("/%1.txt"),
               dir + QStringLiteral("/copies/%1.txt"), &title, &count);
        check(title.startsWith(QLatin1String("Copy To")) && count == 1 && exists(QStringLiteral("copies/lc1.txt")) && exists(QStringLiteral("lc1.txt")),
              "-copy-to-list opens Advanced Copy To with the files the text file lists");
        title.clear();
        count = 0;
        answer({QStringLiteral("-move-to-list"), list(QStringLiteral("move.txt"), {QStringLiteral("lm1.txt"), QString(), QStringLiteral("lm2.txt")})}, dir + QStringLiteral("/%1.txt"),
               dir + QStringLiteral("/moved/%1.txt"), &title, &count);
        check(title.startsWith(QLatin1String("Move To")) && count == 2 && exists(QStringLiteral("moved/lm1.txt")) && exists(QStringLiteral("moved/lm2.txt")) && !exists(QStringLiteral("lm1.txt")),
              "-move-to-list opens Advanced Move To with the files the text file lists");
    }

    // -explore-sub-folders and -folders-sidebar-subfolders: the folder the sidebar shows is searched with its subfolders
    // (infolder:); their no- forms, only what is directly in it (parent:). The folder shown is searched again.
    {
        const QString folder = QDir::toNativeSeparators(QDir::tempPath());
        window.showFolderContents(folder);
        auto searchAfter = [&](const QString &name) {
            launch({QLatin1Char('-') + name});
            return window.searchBox()->text();
        };
        const QString with = QStringLiteral("infolder:\"") + folder + QLatin1Char('"'), without = QStringLiteral("parent:\"") + folder + QLatin1Char('"');
        const QString a = searchAfter(QStringLiteral("explore-sub-folders")), b = searchAfter(QStringLiteral("no-explore-sub-folders"));
        const QString c = searchAfter(QStringLiteral("folders-sidebar-subfolders")), d = searchAfter(QStringLiteral("no-folders-sidebar-subfolders"));
        if (a != with || b != without || c != with || d != without) std::printf("  subfolder switches: '%s' '%s' '%s' '%s'\n", qPrintable(a), qPrintable(b), qPrintable(c), qPrintable(d));
        check(a == with && b == without, "-explore-sub-folders and -no-explore-sub-folders search the sidebar's folder with or without its subfolders");
        check(c == with && d == without, "-folders-sidebar-subfolders and -no-folders-sidebar-subfolders search the sidebar's folder with or without its subfolders");
        window.setQuery(QString());
    }

    // The search, and the searches a path or a name stands for.
    bool searches = true;
    for (const QString &name : {QStringLiteral("-search"), QStringLiteral("-s"), QStringLiteral("-search-star"), QStringLiteral("-s-star")}) {
        launch({name, QStringLiteral("ext:toml")});
        searches = searches && window.query() == QStringLiteral("ext:toml");
        window.setQuery(QString());
    }
    check(searches, "-search, -s, -search-star and -s-star set the search");
    QTemporaryDir place;
    const QString folder = QDir::cleanPath(place.path());
    const QString file = folder + QStringLiteral("/notes.part.txt");
    QFile(file).open(QIODevice::WriteOnly);
    auto searchOf = [&](const QStringList &args) { return read(args).search; };
    check(searchOf({QStringLiteral("-filename"), file}) == QStringLiteral("path:\"%1\"").arg(file) &&
              searchOf({QStringLiteral("-filename"), folder}) == QStringLiteral("path:\"%1/\"").arg(folder),
          "-filename searches for that file, or inside that folder");
    {
        // A file or folder on its own is -filename; a file list on its own opens; after -- a name may start with a dash.
        const QString efu = folder + QStringLiteral("/list.efu");
        QFile(efu).open(QIODevice::WriteOnly);
        QFile(folder + QStringLiteral("/-dash.txt")).open(QIODevice::WriteOnly);
        const CommandLine list = read({efu});
        check(searchOf({file}) == QStringLiteral("path:\"%1\"").arg(file) && searchOf({folder}) == QStringLiteral("path:\"%1/\"").arg(folder) &&
                  list.actions == QStringList{QStringLiteral("filelist=") + efu} && !list.hasSearch,
              "a file or folder given on its own is looked for, and a file list given on its own opens");
        const QString was = QDir::currentPath();
        QDir::setCurrent(folder);
        const CommandLine dashed = read({QStringLiteral("--"), QStringLiteral("-dash.txt")});
        const CommandLine undashed = read({QStringLiteral("-dash.txt")});
        QDir::setCurrent(was);
        check(dashed.search == QStringLiteral("path:\"%1/-dash.txt\"").arg(folder) && undashed.search != dashed.search,
              "-- ends the switches: what follows is a file name even when it starts with a dash");
    }
    {
        // -restore-session: the tabs of Everything's Session.json, in place of a lone blank tab.
        const QString session = folder + QStringLiteral("/Session.json");
        QFile f(session);
        if (f.open(QIODevice::WriteOnly))
            f.write("[{\"tab_cursel\":1,\"tabs\":[{\"is_closed\":0,\"search\":\"alpha\",\"match_case\":1},{\"is_closed\":0,\"search\":\"beta\"},"
                    "{\"is_closed\":1,\"search\":\"gone\"}]}]");
        f.close();
        while (window.tabCount() > 1) window.closeTab(window.tabCount() - 1);
        window.setQuery(QString());
        settle([&] { window.runSearch(); });
        const CommandLine restore = launch({QStringLiteral("-restore-session"), session});
        const bool two = window.tabCount() == 2 && window.query() == QStringLiteral("beta");
        window.setCurrentTab(0);
        const bool first = window.query() == QStringLiteral("alpha");
        check(restore.actions == QStringList{QStringLiteral("restore-session=") + session} && two && first,
              "-restore-session opens the tabs of that session file in place of a blank tab");
        while (window.tabCount() > 1) window.closeTab(window.tabCount() - 1);
        window.setQuery(QString());
        settle([&] { window.runSearch(); });
    }
    {
        // -command runs a command by our id; -is-relaunch-command shows the window.
        const int before = window.tabCount();
        const CommandLine command = launch({QStringLiteral("-command"), QStringLiteral("File/New Tab")});
        const bool opened = window.tabCount() == before + 1;
        while (window.tabCount() > before) window.closeTab(window.tabCount() - 1);
        window.showMinimized();
        const CommandLine relaunch = read({QStringLiteral("-is-relaunch-command")});
        settle([&] { window.takeRequest(relaunch); });
        check(command.actions == QStringList{QStringLiteral("command=File/New Tab")} && opened, "-command runs the command with that id");
        check(relaunch.actions == QStringList{QStringLiteral("is-relaunch-command")} && !relaunch.isEmpty() && window.isVisible() && !window.isMinimized(),
              "-is-relaunch-command shows the window as a click on the taskbar button does");
        window.showNormal();
    }
    {
        // -command with Everything's numeric ids (#87), one check per range of its SDK's table.
        const bool caseBefore = window.commandChecked(QStringLiteral("Search/Match Case"));
        launch({QStringLiteral("-command"), QStringLiteral("40060")});
        const bool toggled = window.commandChecked(QStringLiteral("Search/Match Case")) != caseBefore;
        launch({QStringLiteral("-command"), QStringLiteral("40106")});
        launch({QStringLiteral("-command"), QStringLiteral("40106")});
        const bool on = window.commandChecked(QStringLiteral("Search/Match Case"));
        launch({QStringLiteral("-command"), QStringLiteral("40111")});
        const bool off = !window.commandChecked(QStringLiteral("Search/Match Case"));
        check(toggled && on && off, "-command 40060 toggles Match Case, 40106 turns it on (twice stays on) and 40111 turns it off");
        launch({QStringLiteral("-command"), QStringLiteral("40117")});
        const bool audio = window.filterBox()->currentText() == QStringLiteral("Audio");
        launch({QStringLiteral("-command"), QStringLiteral("40117")});
        const bool back = window.filterBox()->currentIndex() == 0;
        launch({QStringLiteral("-command"), QStringLiteral("40124")});
        launch({QStringLiteral("-command"), QStringLiteral("40124")});
        const bool stays = window.filterBox()->currentText() == QStringLiteral("Audio");
        launch({QStringLiteral("-command"), QStringLiteral("45002")});
        const bool second = window.filterBox()->currentIndex() == 2;
        window.setFilter(0);
        check(audio && back && stays && second && !window.runNativeCommand(45999),
              "-command 40117 toggles the Audio filter, 40124 only selects it, 45000 and up select a filter by its place");
        launch({QStringLiteral("-command"), QStringLiteral("41302")});
        const bool bySize = window.sortColumn() == ResultModel::Size;
        launch({QStringLiteral("-command"), QStringLiteral("41300")});
        check(bySize && window.sortColumn() == ResultModel::Name, "-command 41302 sorts by size and 41300 by name");
        QList<Bookmark> saved = loadBookmarks();
        Bookmark mark; mark.name = QStringLiteral("numeric-command-mark"); mark.state.query = QStringLiteral("numeric-command-search");
        QList<Bookmark> with = saved; with.append(mark); saveBookmarks(with);
        int place = -1;
        for (const Bookmark &b : with) if (b.kind == 0) ++place;
        launch({QStringLiteral("-command"), QString::number(44000 + place)});
        const bool opened = window.query() == QStringLiteral("numeric-command-search");
        saveBookmarks(saved);
        window.setQuery(QString());
        settle([&] { window.runSearch(); });
        check(opened, "-command 44000 and up opens a bookmark by its place");
        check(MainWindow::nativeCommandId(42000) == QStringLiteral("Search Edit/Focus Search Edit") &&
                  MainWindow::nativeCommandId(41500) == QStringLiteral("File/Custom Verb 1") && MainWindow::nativeCommandId(40051) == QStringLiteral("View/Details") &&
                  MainWindow::nativeCommandId(10001).isEmpty() && !window.runNativeCommand(12345),
              "Everything's numeric ids name our commands; an id with none does nothing");
    }
    check(Behavior::startsHidden(true, true, true, true) && !Behavior::startsHidden(false, true, true, true) && !Behavior::startsHidden(true, false, true, true) &&
              !Behavior::startsHidden(true, true, false, true) && !Behavior::startsHidden(true, true, true, false),
          "-startup keeps the window hidden only when the tray icon can bring it back");
    {
        // -safe-mode: plain file and folder icons, the shell not asked for each type's. Files of several types, from a
        // file list.
        const QString typed = folder + QStringLiteral("/typed.efu");
        QFile list(typed);
        if (list.open(QIODevice::WriteOnly)) {
            QByteArray text = "Filename,Size,Date Modified,Date Created,Attributes\r\n";
            for (const char *name : {"a.txt", "b.png", "c.zip", "d.html", "e.bat", "f.mp3", "g.pdf", "h.ini"})
                text += "\"C:\\Typed\\" + QByteArray(name) + "\",1,,,0\r\n";
            text += "\"C:\\Typed\\folder\",0,,,16\r\n";
            list.write(text);
        }
        list.close();
        window.setQuery(QString());
        window.openFileList(typed);
        for (int i = 0; i < 600 && !(window.fileListPath() == typed && model->rowCount() == 9); ++i) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
            QThread::msleep(50);
        }
        auto distinctIcons = [&] {
            QList<QImage> seen;
            for (int r = 0; r < qMin(model->rowCount(), 400); ++r) {
                const QImage image = model->data(model->index(r, 0), Qt::DecorationRole).value<QIcon>().pixmap(16).toImage();
                if (!seen.contains(image)) seen << image;
            }
            return seen.size();
        };
        const int listed = model->rowCount();
        qApp->setProperty("everywhereSafeMode", true);
        settle([&] { window.runSearch(); });
        const int safe = distinctIcons();
        qApp->setProperty("everywhereSafeMode", QVariant());
        window.openFileList(QString());
        for (int i = 0; i < 600 && !window.fileListPath().isEmpty(); ++i) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
            QThread::msleep(50);
        }
        settle([&] { window.runSearch(); });
        if (listed != 9 || safe != 2) std::printf("  -safe-mode: %d icons for %d rows\n", safe, listed);
        check(listed == 9 && safe == 2, "-safe-mode shows plain file and folder icons in the result list");
    }
    check(searchOf({QStringLiteral("-path"), folder}) == QStringLiteral("path:\"%1\"").arg(folder), "-path searches in that location");
#ifdef Q_OS_WIN
    check(searchOf({QStringLiteral("-path"), QStringLiteral("C:\"")}) == QStringLiteral("path:\"C:/\""), "-path with the drive the folder menu gives searches that drive");
    check(searchOf({QStringLiteral("-path"), QStringLiteral("::{645FF040-5081-101B-9F08-00AA002F954E}")}) == QStringLiteral("path:\"$Recycle.Bin\""), "-path with the Recycle Bin searches the files in it");
    check(searchOf({QStringLiteral("-path"), QStringLiteral("::{20D04FE0-3AEA-1069-A2D8-08002B30309D}")}).isEmpty(), "-path with This PC shows everything");
    check(CommandLine::searchIn({QStringLiteral("C:/a b"), QStringLiteral("D:/c")}) == QStringLiteral("<path:\"C:/a b\"|path:\"D:/c\">") && CommandLine::searchIn({QStringLiteral("C:/a b")}) == QStringLiteral("path:\"C:/a b\""),
          "a library with two folders is searched as a group, so that words typed after it narrow both");
#endif
    check(searchOf({QStringLiteral("-p"), folder}) == QStringLiteral("path:\"%1\"").arg(folder) && read({QStringLiteral("-p"), folder}).matchPath == 0,
          "-p is -path, not match path (Everything 1.5)");
    check(searchOf({QStringLiteral("-parent-path"), file}) == QStringLiteral("path:\"%1\"").arg(folder), "-parent-path searches in the parent of that location");
    check(searchOf({QStringLiteral("-parent"), folder}) == QStringLiteral("parent:\"%1\"").arg(folder), "-parent searches directly in that location");
    check(searchOf({QStringLiteral("-name-part"), file}) == QStringLiteral("stem:\"notes.part\""), "-name-part searches for the name part of that file name");
    check(searchOf({QStringLiteral("-stem"), file}) == QStringLiteral("stem:\"notes.part\""), "-stem searches for files with that stem");
    check(searchOf({QStringLiteral("-extension"), file}) == QStringLiteral("ext:txt"), "-extension searches for files with that extension");
    launch({QStringLiteral("-extension"), file});
    check(window.query() == QStringLiteral("ext:txt"), "and the window searches for it");

    // Matching.
    auto flagOn = [&](quint8 flag) { return (window.flagsInUse() & flag) != 0; };
    auto optionOn = [&](int bit) { return (window.matchOptions() & bit) != 0; };
    launch({QStringLiteral("-case")});
    const bool caseOn = flagOn(ev::MatchCase);
    launch({QStringLiteral("-no-case")});
    check(caseOn && !flagOn(ev::MatchCase), "-case and -no-case turn case matching on and off");
    launch({QStringLiteral("-whole-words")});
    const bool words = flagOn(ev::WholeWord);
    launch({QStringLiteral("-no-whole-words")});
    const bool noWords = !flagOn(ev::WholeWord);
    launch({QStringLiteral("-ww")});
    const bool ww = flagOn(ev::WholeWord);
    launch({QStringLiteral("-no-ww")});
    check(words && noWords && ww && !flagOn(ev::WholeWord), "-whole-words, -ww and their -no- forms turn whole word matching on and off");
    launch({QStringLiteral("-match-path")});
    const bool path = flagOn(ev::MatchPath);
    launch({QStringLiteral("-no-match-path")});
    check(path && !flagOn(ev::MatchPath), "-match-path and -no-match-path turn full path matching on and off");
    launch({QStringLiteral("-regex")});
    const bool regex = flagOn(ev::Regex);
    launch({QStringLiteral("-no-regex")});
    check(regex && !flagOn(ev::Regex), "-regex and -no-regex turn regular expressions on and off");
    launch({QStringLiteral("-diacritics")});
    const bool marks = optionOn(1);
    launch({QStringLiteral("-no-diacritics")});
    check(marks && !optionOn(1), "-diacritics and -no-diacritics turn diacritics matching on and off");
    launch({QStringLiteral("-suffix")});
    const bool suffix = optionOn(4);
    launch({QStringLiteral("-no-suffix")});
    check(suffix && !optionOn(4), "-suffix and -no-suffix turn matching the end of words on and off");
    launch({QStringLiteral("-ignore-punctuation")});
    const bool punctuation = optionOn(8);
    launch({QStringLiteral("-no-ignore-punctuation")});
    check(punctuation && !optionOn(8), "-no-ignore-punctuation turns ignoring punctuation off");
    launch({QStringLiteral("-ignore-whitespace")});
    const bool space = optionOn(16);
    launch({QStringLiteral("-no-ignore-whitespace")});
    check(space && !optionOn(16), "-ignore-whitespace and -no-ignore-whitespace turn ignoring white-space on and off");
    window.setMatchOptionBits(0);

    // Filter, order, columns.
    launch({QStringLiteral("-filter"), QStringLiteral("Audio")});
    const bool audio = window.filterBox()->currentText() == QStringLiteral("Audio");
    launch({QStringLiteral("-filter"), QStringLiteral("Everything")});
    check(audio && window.filterBox()->currentIndex() == 0, "-filter picks the filter with that name");
    window.setQuery(QStringLiteral("ext:toml"));
    launch({QStringLiteral("-sort"), QStringLiteral("size"), QStringLiteral("-sort-ascending")});
    const bool ascending = view->horizontalHeader()->sortIndicatorSection() == ResultModel::Size && view->horizontalHeader()->sortIndicatorOrder() == Qt::AscendingOrder;
    launch({QStringLiteral("-sort"), QStringLiteral("size"), QStringLiteral("-sort-descending")});
    check(ascending && view->horizontalHeader()->sortIndicatorOrder() == Qt::DescendingOrder, "-sort-ascending and -sort-descending set the order");
    launch({QStringLiteral("-sort"), QStringLiteral("name"), QStringLiteral("-sort-ascending")});
    const QList<int> columns = window.shownColumns();
    launch({QStringLiteral("-columns"), QStringLiteral("name,size")});
    const QList<int> set = window.shownColumns();
    launch({QStringLiteral("-add-columns"), QStringLiteral("path")});
    const bool added = window.shownColumns().contains(ResultModel::Path);
    launch({QStringLiteral("-remove-columns"), QStringLiteral("size")});
    check(set.contains(ResultModel::Name) && set.contains(ResultModel::Size) && !set.contains(ResultModel::Modified) && added &&
              !window.shownColumns().contains(ResultModel::Size),
          "-columns, -add-columns and -remove-columns set, add and remove result columns");
    window.showColumns(columns, true);

    // Results, tabs, the window and its panes.
    window.setQuery(QStringLiteral("ext:toml"));
    settle([&] { window.runSearch(); });
    launch({QStringLiteral("-select-random-result")});
    check(model->rowCount() == 0 || window.selectedCount() == 1, "-select-random-result selects a result");
    const int tabs = window.tabCount();
    launch({QStringLiteral("-new-tab"), QStringLiteral("-s"), QStringLiteral("ext:md")});
    const bool newTab = window.tabCount() == tabs + 1 && window.query() == QStringLiteral("ext:md");
    launch({QStringLiteral("-no-new-tab"), QStringLiteral("-s"), QStringLiteral("ext:toml")});
    check(newTab && window.tabCount() == tabs + 1 && window.query() == QStringLiteral("ext:toml"), "-new-tab opens the search in a new tab and -no-new-tab in the current one");
    launch({QStringLiteral("-new-tab"), QStringLiteral("-new-tab-position"), QStringLiteral("0"), QStringLiteral("-s"), QStringLiteral("ext:rs")});
    check(window.tabCount() == tabs + 2 && window.currentTab() == 0, "-new-tab-position puts the new tab at that place");
    while (window.tabCount() > tabs) window.closeTab(window.currentTab());
    const QPoint at = window.pos() + QPoint(17, 11);
    launch({QStringLiteral("-x"), QString::number(at.x()), QStringLiteral("-y"), QString::number(at.y())});
    check(window.pos() == at, "-x and -y place the window");
    launch({QStringLiteral("-bookmarks-sidebar")});
    const bool bookmarks = !window.bookmarksDock()->isHidden();
    launch({QStringLiteral("-no-bookmarks-sidebar")});
    check(bookmarks && window.bookmarksDock()->isHidden(), "-bookmarks-sidebar and -no-bookmarks-sidebar show and hide the bookmarks sidebar");
    launch({QStringLiteral("-filters-sidebar")});
    const bool filters = !window.filtersDock()->isHidden();
    launch({QStringLiteral("-no-filters-sidebar")});
    check(filters && window.filtersDock()->isHidden(), "-no-filters-sidebar hides the filters sidebar");
    const bool preview = window.options().showPreview;
    if (!preview) window.runCommand(QStringLiteral("View/Preview"));
    const bool shown = window.options().showPreview;
    launch({QStringLiteral("-no-preview")});
    check(shown && !window.options().showPreview, "-no-preview hides the preview pane");
    if (preview) window.runCommand(QStringLiteral("View/Preview"));
    // Files and folders mixed or apart; the second and third sort keys and their orders.
    window.setQuery(QStringLiteral("ext:toml"));
    launch({QStringLiteral("-sort-mix")});
    const bool mixed = window.mixFiles();
    launch({QStringLiteral("-no-sort-mix")});
    check(mixed && !window.mixFiles(), "-sort-mix and -no-sort-mix mix files and folders or keep them apart");
    launch({QStringLiteral("-secondary-sort"), QStringLiteral("size"), QStringLiteral("-tertiary-sort"), QStringLiteral("name")});
    const auto keys = window.thenSort();
    check(keys.size() == 2 && keys[0].first == ResultModel::Size && keys[1].first == ResultModel::Name, "-secondary-sort and -tertiary-sort set the second and third sort keys");
    launch({QStringLiteral("-secondary-sort-ascending"), QStringLiteral("-tertiary-sort-descending")});
    const auto ordered = window.thenSort();
    launch({QStringLiteral("-secondary-sort-descending"), QStringLiteral("-tertiary-sort-ascending")});
    const auto flipped = window.thenSort();
    check(ordered.size() == 2 && !ordered[0].second && ordered[1].second && flipped.size() == 2 && flipped[0].second && !flipped[1].second,
          "-secondary-sort-ascending/-descending and -tertiary-sort-ascending/-descending set each key's order");
    settle([&] { window.sortBy(ResultModel::Name); });  // a sort from the menu replaces them
    // The menu in full screen.
    launch({QStringLiteral("-fullscreen"), QStringLiteral("-no-fullscreen-menu")});
    const bool menuHidden = window.isFullScreen() && !window.menuBar()->isVisible();
    launch({QStringLiteral("-fullscreen-menu")});
    const bool menuShown = window.menuBar()->isVisible();
    launch({QStringLiteral("-no-fullscreen")});
    check(menuHidden && menuShown && !window.isFullScreen(), "-fullscreen-menu and -no-fullscreen-menu show and hide the menu in full screen");
    // -preview shows the pane with the first result in it.
    {
        const bool previewBefore = window.options().showPreview;
        launch({QStringLiteral("-preview"), QStringLiteral("-s"), QStringLiteral("ext:toml")});
        check(window.options().showPreview && model->rowCount() > 0 && view->currentIndex().row() == 0, "-preview shows the preview pane with the first result");
        if (!previewBefore) launch({QStringLiteral("-no-preview")});
    }
    // The result opened most often, and the one opened last.
    {
        QTemporaryDir runs(QDir::fromNativeSeparators(qEnvironmentVariable("EVERYWHERE_TEST_FOLDER", QDir::homePath())) + QStringLiteral("/run-test-XXXXXX"));
        const QString rp = QFileInfo(runs.path()).fileName(), often = rp + QStringLiteral("-often.txt"), latest = rp + QStringLiteral("-latest.txt");
        for (const QString &name : {often, latest}) {
            QFile file(runs.filePath(name));
            if (file.open(QIODevice::WriteOnly)) file.write("x");
        }
        const QString runQuery = QLatin1Char('"') + rp + QStringLiteral("-\"");
        auto rowNamed = [&](const QString &name) {
            for (int r = 0; r < model->rowCount(); ++r)
                if (const ev::Row *row = model->waitForRow(r); row && QFileInfo(ev::decodePath(row->path)).fileName() == name) return r;
            return -1;
        };
        for (int i = 0; i < 300 && model->rowCount() != 2; ++i) {
            if (i) QThread::msleep(100);
            window.setQuery(runQuery);
            settle([&] { window.runSearch(); });
        }
        const int oftenRow = rowNamed(often);
        if (oftenRow >= 0) {
            model->recordRuns(ev::Ranges{{quint32(oftenRow), quint32(oftenRow)}});
            QThread::msleep(30);
            model->recordRuns(ev::Ranges{{quint32(oftenRow), quint32(oftenRow)}});
            QThread::msleep(30);
        }
        const int latestRow = rowNamed(latest);
        if (latestRow >= 0) model->recordRuns(ev::Ranges{{quint32(latestRow), quint32(latestRow)}});
        auto selectedName = [&] {
            const QModelIndex at = view->currentIndex();
            const ev::Row *row = at.isValid() ? model->waitForRow(at.row()) : nullptr;
            return row ? QFileInfo(ev::decodePath(row->path)).fileName() : QString();
        };
        QString most, last;
        for (int i = 0; i < 40 && (most != often || last != latest); ++i) {
            if (i) QThread::msleep(100);
            settle([&] { window.runSearch(); });
            view->clearSelection();
            launch({QStringLiteral("-select-most-run-result")});
            most = selectedName();
            view->clearSelection();
            launch({QStringLiteral("-select-last-run-result")});
            last = selectedName();
        }
        if (most != often || last != latest)
            std::printf("  run results: most \"%s\", last \"%s\" (rows %d, status \"%s\")\n", qPrintable(most), qPrintable(last), model->rowCount(), qPrintable(window.statusText()));
        check(most == often, "-select-most-run-result selects the result opened most often");
        check(last == latest, "-select-last-run-result selects the result opened last");
        window.setQuery(QString());
        settle([&] { window.runSearch(); });
    }
    // A request handed to the running program: -new-window, -no-new-window, -toggle-window.
    {
        auto visibleWindows = [] {
            QList<MainWindow *> out;
            for (QWidget *top : QApplication::topLevelWidgets())
                if (auto *w = qobject_cast<MainWindow *>(top); w && w->isVisible()) out << w;
            return out;
        };
        const int before = visibleWindows().size();
        CommandLine inNew = read({QStringLiteral("-s"), QStringLiteral("ext:toml")});
        inNew.actions.prepend(QStringLiteral("new-window"));  // as a launch with -new-window hands it over
        window.takeRequest(inNew);
        QCoreApplication::processEvents();
        MainWindow *made = nullptr;
        for (MainWindow *w : visibleWindows())
            if (w != &window && w->query() == QStringLiteral("ext:toml")) made = w;
        check(visibleWindows().size() == before + 1 && made, "-new-window opens a window of its own for the request");
        if (made) made->close();
        QCoreApplication::processEvents();
        settle([&] { window.takeRequest(read({QStringLiteral("-no-new-window"), QStringLiteral("-s"), QStringLiteral("ext:rs")})); });
        check(visibleWindows().size() == before && window.query() == QStringLiteral("ext:rs"), "-no-new-window gives the request to the open window");
        window.show();
        window.raise();
        window.activateWindow();
        QApplication::setActiveWindow(&window);
        for (int i = 0; i < 20 && !window.isActiveWindow(); ++i) QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        const bool front = window.isActiveWindow();
        window.takeRequest(read({QStringLiteral("-toggle-window")}));
        const bool hidden = !window.isVisible();
        window.takeRequest(read({QStringLiteral("-toggle-window")}));
        QCoreApplication::processEvents();
        if (!front || !hidden || !window.isVisible()) std::printf("  toggle: in front %d, hidden %d, shown again %d\n", front, hidden, window.isVisible());
        check(front && hidden && window.isVisible(), "-toggle-window hides the window in front and shows it when it is not");
        // Every window of the program at once.
        MainWindow *second = window.createWindow();
        QCoreApplication::processEvents();
        launch({QStringLiteral("-minimize-all")});
        const bool down = window.isMinimized() && second->isMinimized();
        launch({QStringLiteral("-unminimize-all")});
        const bool up = !window.isMinimized() && !second->isMinimized();
        second->close();
        QCoreApplication::processEvents();
        check(down && up, "-minimize-all and -unminimize-all minimize and restore every window");
        {
            // -close-all: every window is asked to close. The test window's close is caught here, so the test goes on.
            struct CloseCatcher : QObject {
                bool closed = false;
                bool eventFilter(QObject *, QEvent *e) override {
                    if (e->type() != QEvent::Close) return false;
                    closed = true;
                    e->ignore();
                    return true;
                }
            } catcher;
            QPointer<MainWindow> other = window.createWindow();
            QCoreApplication::processEvents();
            window.installEventFilter(&catcher);
            launch({QStringLiteral("-close-all")});
            window.removeEventFilter(&catcher);
            QCoreApplication::processEvents();
            const bool otherClosed = !other || !other->isVisible();
            if (other) other->deleteLater();
            check(catcher.closed && otherClosed && window.isVisible(), "-close-all closes every search window");
        }
        {
            // One of them closed while a dialog of its own is up: the dialog ends first, then the window goes.
            QPointer<MainWindow> other = window.createWindow();
            bool ended = false;
            // Inside a loop, as in the program itself.
            QEventLoop loop;
            QTimer::singleShot(0, &loop, [&] {
                QTimer::singleShot(100, other, [&] { other->close(); });
                QDialog dialog(other);
                QTimer::singleShot(5000, &dialog, [&dialog] { dialog.done(7); });
                ended = dialog.exec() == QDialog::Rejected && other;
                QTimer::singleShot(200, &loop, &QEventLoop::quit);
            });
            loop.exec();
            check(ended && !other, "a second window closed while its dialog is open goes once the dialog has ended");
        }
        {
            // One closed while it waits for rows of its list, as the Find bar does: what waits ends first.
            QPointer<MainWindow> other = window.createWindow();
            QEventLoop loop;
            bool waited = false, there = false;
            QTimer::singleShot(0, &loop, [&] {
                other->setQuery(QStringLiteral("file:"));
                QString text;
                other->model()->searchAndWait(QStringLiteral("file:"), 0, 0, &text);
                other->runSearch();
                bool waiting = true;
                QTimer::singleShot(0, &loop, [&] { if (other) other->close(); waited = waiting; });
                QTimer::singleShot(10, &loop, [&] { there = other; });
                other->goToResult(other->model()->rowCount(), 2);
                waiting = false;
                there = there && other;
                QTimer::singleShot(300, &loop, &QEventLoop::quit);
            });
            loop.exec();
            check(waited && there && !other, "a second window closed while it waits for rows goes once that has ended");
        }
        window.setQuery(QString());
        settle([&] { window.runSearch(); });
    }
    // The folders sidebar: shown and hidden, a folder chosen in it (or the one a path is in), and expanded.
    {
        launch({QStringLiteral("-folders-sidebar")});
        const bool shown = !window.foldersDock()->isHidden();
        launch({QStringLiteral("-no-folders-sidebar")});
        check(shown && window.foldersDock()->isHidden(), "-folders-sidebar and -no-folders-sidebar show and hide the folders sidebar");
        QTemporaryDir place(QDir::fromNativeSeparators(qEnvironmentVariable("EVERYWHERE_TEST_FOLDER", QDir::homePath())) + QStringLiteral("/explore-test-XXXXXX"));
        const QString root = place.path();
        QDir(root).mkpath(QStringLiteral("inner/deeper"));
        auto *tree = qobject_cast<QTreeView *>(window.foldersDock()->widget());
        auto *folders = tree ? qobject_cast<QFileSystemModel *>(tree->model()) : nullptr;
        auto chosen = [&] { return folders && tree->currentIndex().isValid() ? folders->filePath(tree->currentIndex()) : QString(); };
        const auto same = [](const QString &a, const QString &b) { return QDir::cleanPath(a).compare(QDir::cleanPath(b), Qt::CaseInsensitive) == 0; };
        launch({QStringLiteral("-explore"), root + QStringLiteral("/inner")});
        const QString explored = chosen(), exploreQuery = window.query();
        if (!same(explored, root + QStringLiteral("/inner")) || !exploreQuery.contains(QStringLiteral("inner")))
            std::printf("  -explore: chose \"%s\", search \"%s\"\n", qPrintable(explored), qPrintable(exploreQuery));
        check(same(explored, root + QStringLiteral("/inner")) && exploreQuery.contains(QStringLiteral("inner")),
              "-explore selects the folder in the folders sidebar and shows what is in it");
        launch({QStringLiteral("-explore-expand")});
        const bool expanded = tree && tree->isExpanded(tree->currentIndex());
        check(expanded, "-explore-expand expands the folder selected in the folders sidebar");
        launch({QStringLiteral("-explore-parent"), root + QStringLiteral("/inner/deeper")});
        check(same(chosen(), root + QStringLiteral("/inner")), "-explore-parent selects the folder the path is in");
        window.setQuery(QString());
        settle([&] { window.runSearch(); });
    }
    // The file list editor, empty or with a list in it.
    {
        auto editors = [] {
            QList<FileListEditor *> out;
            for (QWidget *top : QApplication::topLevelWidgets())
                if (auto *e = qobject_cast<FileListEditor *>(top); e && e->isVisible()) out << e;
            return out;
        };
        const int before = editors().size();
        launch({QStringLiteral("-filelist-editor")});
        const auto opened = editors();
        check(opened.size() == before + 1 && opened.last()->table()->rowCount() == 0, "-filelist-editor shows the file list editor");
        for (FileListEditor *e : opened) e->close();
        QTemporaryDir lists;
        QFile efu(lists.filePath(QStringLiteral("edit.efu")));
        if (efu.open(QIODevice::WriteOnly))
            efu.write(QStringLiteral("Filename,Size,Date Modified,Date Created,Attributes\r\n\"%1\",3,,,0\r\n\"%2\",4,,,0\r\n")
                          .arg(lists.filePath(QStringLiteral("one.txt")), lists.filePath(QStringLiteral("two.txt"))).toUtf8());
        efu.close();
        launch({QStringLiteral("-edit"), efu.fileName()});
        const auto editing = editors();
        check(editing.size() == before + 1 && editing.last()->table()->rowCount() == 2, "-edit opens that file list in the file list editor");
        for (FileListEditor *e : editing) e->close();
        QCoreApplication::processEvents();
    }
    // The tabs of the last run.
    {
        const int tabsBefore = window.tabCount();
        TabState one, two;
        one.query = QStringLiteral("sessionswitch one");
        two.query = QStringLiteral("sessionswitch two");
        window.setPreviousSession({one, two});
        launch({QStringLiteral("-restore-previous-session")});
        bool restored = false;
        for (int i = 0; i < window.tabCount(); ++i) {
            window.setCurrentTab(i);
            if (window.query() == QStringLiteral("sessionswitch two")) restored = true;
        }
        check(restored && window.tabCount() >= tabsBefore + 1 && !window.restoreSessionAction()->isEnabled(), "-restore-previous-session restores the tabs of the last run");
        while (window.tabCount() > tabsBefore) window.closeTab(window.tabCount() - 1);
        window.setQuery(QString());
        settle([&] { window.runSearch(); });
    }
    // Debugging: the console, verbose messages, the log file.
    {
        auto consoles = [] {
            int n = 0;
            for (QWidget *top : QApplication::topLevelWidgets())
                if (qobject_cast<DebugConsole *>(top) && top->isVisible()) ++n;
            return n;
        };
        const int before = consoles();
        launch({QStringLiteral("-debug")});
        const int after = consoles();
        for (QWidget *top : QApplication::topLevelWidgets())
            if (qobject_cast<DebugConsole *>(top)) top->close();
        check(after == before + 1, "-debug shows the debug console");
        const bool wasVerbose = DebugLog::verbose();
        DebugLog::setVerbose(false);
        launch({QStringLiteral("-verbose")});
        check(DebugLog::verbose(), "-verbose keeps the debug messages too");
        DebugLog::setVerbose(wasVerbose);
        launch({QStringLiteral("-debug-log")});
        const QString log = DebugLog::logPath();
        const bool logging = DebugLog::logging() && log.endsWith(QStringLiteral("Everywhere Debug Log.txt")) && QFile::exists(log);
        DebugLog::stopLogging();
        QFile::remove(log);
        check(logging, "-debug-log writes the debug messages to Everywhere Debug Log.txt");
    }
    // Updating the results: paused, stopped, and on again.
    {
        launch({QStringLiteral("-monitor-pause")});
        const int paused = window.updateMode();
        launch({QStringLiteral("-monitor-resume")});
        const int resumed = window.updateMode();
        launch({QStringLiteral("-monitor-stop")});
        const int stopped = window.updateMode();
        launch({QStringLiteral("-monitor-start")});
        const int started = window.updateMode();
        check(paused == 1 && resumed == 0, "-monitor-pause and -monitor-resume pause and resume updating the results");
        check(stopped == 2 && started == 0, "-monitor-stop and -monitor-start stop and start updating the results");
    }
#ifdef Q_OS_WIN
    // The index lists: each switch changes the test backend's own everywhered.conf (under its own LOCALAPPDATA) and asks
    // for one restart of the backend; the file is put back after.
    {
        const QString config = IndexPages::excludeConfigPath();
        const bool own = QDir::cleanPath(config).startsWith(QDir::cleanPath(QDir::tempPath()), Qt::CaseInsensitive) && QFile::exists(config);
        check(own, "the index list switches use the test backend's own config file");
        QByteArray original;
        if (QFile file(config); own && file.open(QIODevice::ReadOnly)) original = file.readAll();
        int restarts = 0;
        const auto counter = QObject::connect(&window, &MainWindow::backendRestartRequested, [&] { ++restarts; });
        auto values = [&](const QString &key) {
            QStringList out;
            QFile file(config);
            if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) return out;
            for (const QString &line : QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'))) {
                const int eq = line.indexOf(QLatin1Char('='));
                if (eq > 0 && line.left(eq).trimmed() == key) out << line.mid(eq + 1).trimmed();
            }
            return out;
        };
        // Each switch alone; whether it asked for a restart.
        auto run = [&](const QStringList &args) {
            const int before = restarts;
            if (own) window.applyCommandLine(read(args));
            return restarts == before + 1;
        };
        QTemporaryDir lists;
        const QString a = QDir::toNativeSeparators(lists.filePath(QStringLiteral("a"))), b = QDir::toNativeSeparators(lists.filePath(QStringLiteral("b")));
        QDir().mkpath(a);
        QDir().mkpath(b);
        const QStringList folders0 = values(QStringLiteral("folder")), excludes0 = values(QStringLiteral("exclude-folder"));
        const bool added = run({QStringLiteral("-add-folder"), a});
        const bool again = !run({QStringLiteral("-add-folder"), a.toUpper()});
        check(own && added && again && values(QStringLiteral("folder")) == folders0 + QStringList{a}, "-add-folder adds a folder to the index, once");
        // The indexed properties: -properties sets the list, -add-property adds to it once; a name that is not one is refused.
        {
            const QStringList props0 = values(QStringLiteral("indexed-properties"));
            const QString want = QStringLiteral("Width; Album Artist; Title; Audio Sample Rate");
            const bool setProps = run({QStringLiteral("-properties"), QStringLiteral("width;album-artist;Title")});
            const bool addProp = run({QStringLiteral("-add-property"), QStringLiteral("audio sample rate;WIDTH")});
            const bool addAgain = !run({QStringLiteral("-add-property"), QStringLiteral("Width")});
            const bool wrong = !run({QStringLiteral("-properties"), QStringLiteral("no such thing")});
            const QStringList now = values(QStringLiteral("indexed-properties"));
            if (now != QStringList{want}) std::printf("  indexed-properties: %s\n", qPrintable(now.join(QLatin1Char('|'))));
            check(own && setProps && wrong, "-properties sets the indexed properties, by any spelling of their names");
            check(own && addProp && addAgain && now == QStringList{want}, "-add-property adds to the indexed properties, once");
            IndexPages::writeConfigLines({QStringLiteral("indexed-properties")}, props0.isEmpty() ? QString() : QStringLiteral("indexed-properties = %1\n").arg(props0.last()), nullptr);
        }
        // A folder kept by -folders keeps its settings.
        const QString b2 = b + QStringLiteral(" | no-monitor");
        IndexPages::writeConfigLines({QStringLiteral("folder")}, QStringLiteral("folder = %1\nfolder = %2\n").arg(a, b2), nullptr);
        const bool set = run({QStringLiteral("-folders"), b + QLatin1Char(';') + lists.path()});
        check(set && values(QStringLiteral("folder")) == QStringList({b2, QDir::toNativeSeparators(lists.path())}), "-folders sets the indexed folders");
        const QString efu = QDir::toNativeSeparators(lists.filePath(QStringLiteral("x.efu"))), efu2 = QDir::toNativeSeparators(lists.filePath(QStringLiteral("y.efu")));
        const bool listAdded = run({QStringLiteral("-add-filelist"), efu});
        check(listAdded && values(QStringLiteral("file-list")).contains(efu), "-add-filelist adds a file list to the index");
        const bool listsSet = run({QStringLiteral("-filelists"), efu2 + QLatin1Char(';') + efu});
        check(listsSet && values(QStringLiteral("file-list")) == QStringList({efu2, efu}), "-filelists sets the indexed file lists");
        const bool netAdded = run({QStringLiteral("-add-network-index"), QStringLiteral("ann:secret@server.test:2121")});
        check(netAdded && values(QStringLiteral("network-index")).contains(QStringLiteral("server.test:2121 | user ann | password secret")),
              "-add-network-index adds a network index, with its login");
        const bool netSet = run({QStringLiteral("-network-indexes"), QStringLiteral("one.test;server.test:2121")});
        const bool netBad = !run({QStringLiteral("-network-indexes"), QStringLiteral("a | b")}) && window.statusText().contains(QStringLiteral("cannot be used"));
        check(netSet && netBad && values(QStringLiteral("network-index")) == QStringList({QStringLiteral("one.test"), QStringLiteral("server.test:2121 | user ann | password secret")}),
              "-network-indexes sets the network indexes, and refuses what would break the file");
        const bool exAdded = run({QStringLiteral("-add-exclude-folder"), a});
        check(exAdded && values(QStringLiteral("exclude-folder")) == excludes0 + QStringList{a}, "-add-exclude-folder keeps a folder out of the index");
        const bool exSet = run({QStringLiteral("-exclude-folders"), QStringLiteral("*\\node_modules;") + b});
        check(exSet && values(QStringLiteral("exclude-folder")) == QStringList({QStringLiteral("*\\node_modules"), b}), "-exclude-folders sets the folders kept out of the index");
        const bool fatOn = run({QStringLiteral("-enable-auto-index-fat-volumes")});
        const bool fatIn = values(QStringLiteral("auto-include-fixed")).join(QString()).contains(QStringLiteral("fat")) &&
                           values(QStringLiteral("auto-include-removable")).join(QString()).contains(QStringLiteral("fat"));
        const bool fatOff = run({QStringLiteral("-disable-auto-index-fat-volumes")});
        const bool fatOut = !values(QStringLiteral("auto-include-fixed")).join(QString()).contains(QStringLiteral("fat")) &&
                            !values(QStringLiteral("auto-include-removable")).join(QString()).contains(QStringLiteral("fat"));
        check(fatOn && fatIn, "-enable-auto-index-fat-volumes indexes FAT volumes as they appear");
        check(fatOff && fatOut, "-disable-auto-index-fat-volumes stops indexing FAT volumes as they appear");
        // The volume switches: the volumes indexed now become `volume` lines, and automatic inclusion is turned off.
        // Q:, R: and S: stand for volumes that need not exist; the system drive is a fixed NTFS one, included on its own.
        {
            const QString system = qEnvironmentVariable("SystemDrive", QStringLiteral("C:")).toUpper();
            auto automatic = [&](const QString &volumeLines) {
                IndexPages::writeConfigLines({QStringLiteral("volume"), QStringLiteral("auto-include-ntfs"), QStringLiteral("auto-include-fixed"),
                                              QStringLiteral("auto-include-removable"), QStringLiteral("auto-include-network")},
                                             volumeLines + QStringLiteral("auto-include-removable = fat\n"), nullptr);
            };
            auto autoOff = [&] {
                return values(QStringLiteral("auto-include-ntfs")) == QStringList{QStringLiteral("no")} && values(QStringLiteral("auto-include-fixed")).isEmpty() &&
                       values(QStringLiteral("auto-include-removable")).isEmpty() && values(QStringLiteral("auto-include-network")).isEmpty();
            };
            automatic(QStringLiteral("volume = R: | exclude\nvolume = S: | no-monitor\n"));
            const bool volAdded = run({QStringLiteral("-add-volume"), QStringLiteral("q:")});
            const QStringList afterAdd = values(QStringLiteral("volume"));
            const bool volAgain = !run({QStringLiteral("-add-volume"), QStringLiteral("Q:\\")});
            if (!(afterAdd.contains(system) && autoOff())) std::printf("  -add-volume: %s\n", qPrintable(afterAdd.join(QStringLiteral(", "))));
            check(volAdded && volAgain && autoOff() && afterAdd.contains(QStringLiteral("Q:")) && afterAdd.contains(system) &&
                      afterAdd.contains(QStringLiteral("R: | exclude")) && afterAdd.contains(QStringLiteral("S: | no-monitor")),
                  "-add-volume adds a volume and keeps the ones indexed now, with new volumes no longer added on their own");
            const bool volSet = run({QStringLiteral("-volumes"), QStringLiteral("Q:;r;S:\\")});
            const bool volBad = !run({QStringLiteral("-volumes"), QStringLiteral("Q:;nope")}) && window.statusText().contains(QStringLiteral("is not a volume"));
            check(volSet && volBad && autoOff() && values(QStringLiteral("volume")) == QStringList({QStringLiteral("Q:"), QStringLiteral("R:"), QStringLiteral("S: | no-monitor")}),
                  "-volumes sets the indexed volumes, with new volumes no longer added on their own");
            for (const QString &name : {QStringLiteral("-no-auto-index"), QStringLiteral("-choose-volumes")}) {
                automatic(QString());
                const bool off = run({name});
                check(off && autoOff() && values(QStringLiteral("volume")).contains(system), qPrintable(name + QStringLiteral(" stops adding new volumes on their own, keeping the ones indexed now")));
            }
            // The NTFS page shows the list: the box off, the system drive included by its line, and Apply keeps both.
            run({QStringLiteral("-volumes"), system});
            QWidget *page = IndexPages::volumes(QStringLiteral("ntfs"), {});
            auto *box = page->findChild<QCheckBox *>(QStringLiteral("autoFixed:ntfs"));
            auto *list = page->findChild<QListWidget *>(QStringLiteral("volumes:ntfs"));
            auto *include = page->findChild<QCheckBox *>(QStringLiteral("volumeInclude:ntfs"));
            bool systemIncluded = false, otherIncluded = false;
            for (int i = 0; list && include && i < list->count(); ++i) {
                list->setCurrentRow(i);
                const bool isSystem = list->item(i)->data(Qt::UserRole).toString().left(2).compare(system, Qt::CaseInsensitive) == 0;
                (isSystem ? systemIncluded : otherIncluded) |= include->isChecked();
            }
            QString why;
            const bool applied = IndexPages::applyExtraChanges(page, &why);
            check(box && box->isEnabled() && !box->isChecked() && systemIncluded && !otherIncluded && applied && autoOff() && values(QStringLiteral("volume")) == QStringList{system},
                  "the NTFS page shows the volume list the switches made, and Apply keeps it");
            delete page;
        }
        // The USN journal: the backend as administrator, here a stand-in that keeps what it was asked.
        QStringList asked;
        window.setElevatedRunner([&](const QStringList &arguments, QString *) {
            asked = arguments;
            return true;
        });
        const CommandLine create = read({QStringLiteral("-create-usn-journal"), QStringLiteral("Q:"), QStringLiteral("33554432"), QStringLiteral("8388608")});
        const bool created = run({QStringLiteral("-create-usn-journal"), QStringLiteral("Q:"), QStringLiteral("33554432"), QStringLiteral("8388608")});
        check(create.actions == QStringList{QStringLiteral("create-usn-journal=Q: 33554432 8388608")} && created &&
                  asked == QStringList({QStringLiteral("--usn-journal"), QStringLiteral("Q:"), QStringLiteral("enable"), QStringLiteral("32768"), QStringLiteral("8192")}) &&
                  values(QStringLiteral("usn")).contains(QStringLiteral("Q: | max 32768 | delta 8192")),
              "-create-usn-journal creates a USN journal of that size on the volume, as administrator");
        asked.clear();
        const bool deleted = run({QStringLiteral("-delete-usn-journal"), QStringLiteral("Q:")});
        check(deleted && asked == QStringList({QStringLiteral("--usn-journal"), QStringLiteral("Q:"), QStringLiteral("disable")}) &&
                  !values(QStringLiteral("usn")).join(QString()).contains(QStringLiteral("Q:")),
              "-delete-usn-journal deletes the USN journal of the volume, as administrator");
        window.setElevatedRunner(nullptr);
        QObject::disconnect(counter);
        if (QSaveFile file(config); own && file.open(QIODevice::WriteOnly)) {
            file.write(original);
            file.commit();
        }
        // A notice that is only information (the index restarted, a newer release) is not shown as a problem.
        window.showMessage(QStringLiteral("The index restarted with the new settings."), false);
        const bool plain = !window.statusIsProblem();
        window.showMessage(QStringLiteral("Something failed."));
        check(plain && window.statusIsProblem(), "a notice that is only information is not red in the status line; a problem still is");
        for (const QString &save : {QStringLiteral("-save-db"), QStringLiteral("-save-db-now")}) {
            window.showMessage(QString());
            window.applyCommandLine(read({save}));
            check(window.statusText() == QStringLiteral("The index was saved"), qPrintable(save + QStringLiteral(" saves what the index keeps in memory to disk")));
        }
    }
#else
    // The exclusion list on Linux: the service's file is root's, so the switches run `es -set-exclude-settings` through
    // pkexec. A program of the test's own stands in for pkexec and records the command and the lines it was given.
    {
        QTemporaryDir scratch;
        const QString log = scratch.filePath(QStringLiteral("admin.log")), runner = scratch.filePath(QStringLiteral("admin.sh"));
        QFile script(runner);
        if (script.open(QIODevice::WriteOnly)) {
            script.write(QStringLiteral("#!/bin/sh\nshift\n{ echo \"$@\"; cat; } > '%1'\n").arg(log).toUtf8());
            script.close();
            script.setPermissions(script.permissions() | QFileDevice::ExeUser);
        }
        qputenv("EVERYWHERE_TEST_ADMIN_COMMAND", runner.toUtf8());
        auto asked = [&](const QStringList &args) {
            QFile::remove(log);
            window.applyCommandLine(read(args));
            QFile file(log);
            return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
        };
        const QString folder = scratch.filePath(QStringLiteral("skipped"));
        const QString added = asked({QStringLiteral("-add-exclude-folder"), folder});
        check(added.startsWith(QStringLiteral("-set-exclude-settings ")) && added.contains(QStringLiteral("exclude-folder = ") + folder),
              "-add-exclude-folder keeps a folder out of the index");
        const QString set = asked({QStringLiteral("-exclude-folders"), QStringLiteral("*/node_modules;") + folder});
        check(set.contains(QStringLiteral("exclude-folder = */node_modules\n")) && set.contains(QStringLiteral("exclude-folder = ") + folder + QLatin1Char('\n')),
              "-exclude-folders sets the folders kept out of the index");
        // The properties kept, through `es -set-store-settings`. Every one is kept until a list is set, so adding one asks nothing.
        const QString properties = asked({QStringLiteral("-properties"), QStringLiteral("title;album artist")});
        check(properties == QStringLiteral("-set-store-settings indexed-properties\nindexed-properties = Title; Album Artist\n") &&
                  asked({QStringLiteral("-add-property"), QStringLiteral("width")}).isEmpty(),
              "-properties sets the properties the Linux service keeps, and -add-property changes nothing while it keeps all");
        // The file lists in the index, the same way. The service's file has none here, so each asks for what it is given.
        const QString efu = scratch.filePath(QStringLiteral("a list.efu")), efu2 = scratch.filePath(QStringLiteral("two.txt"));
        check(asked({QStringLiteral("-add-filelist"), efu}) == QStringLiteral("-set-store-settings file-list\nfile-list = %1\n").arg(efu) &&
                  asked({QStringLiteral("-filelists"), efu2 + QLatin1Char(';') + efu}) == QStringLiteral("-set-store-settings file-list\nfile-list = %1\nfile-list = %2\n").arg(efu2, efu),
              "-add-filelist and -filelists set the file lists in the Linux service's index");
        // What is not an exclusion is the administrator's own file: nothing is run, and the status says so.
        const QString other = asked({QStringLiteral("-add-folder"), folder});
        check(other.isEmpty() && window.statusText().contains(QStringLiteral("every mounted file system")), "the service's other index lists are not set from the window");
        check(asked({QStringLiteral("-add-exclude-folder"), QStringLiteral("/tmp/a|b")}).isEmpty() && window.statusText().contains(QStringLiteral("cannot be used")),
              "a folder name that would break the file is refused before anything is run");
        // Closed with its own button while the command runs, the window that says so comes back: the one behind it, which it
        // belongs to, must not be closed under it.
        if (script.open(QIODevice::WriteOnly)) {
            script.write("#!/bin/sh\nsleep 1.5\n");
            script.close();
        }
        {
            QWidget behind;
            behind.show();
            const auto shown = [&] { auto *progress = behind.findChild<QProgressDialog *>(); return progress && progress->isVisible() ? progress : nullptr; };
            bool closed = false, back = false;
            QTimer::singleShot(400, &behind, [&] {
                if (QProgressDialog *progress = shown()) closed = progress->close();
            });
            QTimer::singleShot(800, &behind, [&] { back = shown(); });
            const bool ran = IndexPages::restartService(&behind);
            check(ran && closed && back, "the window that waits for an administrator command comes back when it is closed");
        }
        qunsetenv("EVERYWHERE_TEST_ADMIN_COMMAND");
    }
#endif
    // A rescan of every index, asked of the backend; -rescan rescans the one with that path, which here is all of them.
    for (const QStringList &rescan : {QStringList{QStringLiteral("-rescan-all")}, QStringList{QStringLiteral("-reindex")},
                                      QStringList{QStringLiteral("-rescan"), QDir::tempPath()}}) {
        window.applyCommandLine(read(rescan));
        const QString said = window.statusText();
#ifdef Q_OS_WIN
        const bool asked = said.contains(QStringLiteral("Rescanning"));
#else
        // The Linux service starts a full rescan at most every 30 seconds and says so: its answer shows it was asked.
        const bool asked = said.contains(QStringLiteral("Rescanning")) || said.contains(QStringLiteral("a rescan was asked for a moment ago"));
#endif
        if (!asked) std::printf("  %s: status \"%s\"\n", qPrintable(rescan[0]), qPrintable(said));
        check(asked,
              qPrintable(rescan[0] + (rescan.size() > 1 ? QStringLiteral(" asks the backend to rescan the index with that path") : QStringLiteral(" asks the backend to rescan every index"))));
        settle([] {});
        for (int i = 0; i < 50; ++i) QThread::msleep(100);  // the rescan of the test folder
        settle([&] { window.runSearch(); });
    }
    // -filelist opens a file list; a name relative to where it was typed is that folder's file.
    {
        QTemporaryDir lists;
        const QString alpha = lists.filePath(QStringLiteral("alpha.txt")), beta = lists.filePath(QStringLiteral("beta.txt"));
        QFile efu(lists.filePath(QStringLiteral("launch.efu")));
        if (efu.open(QIODevice::WriteOnly))
            efu.write(QStringLiteral("Filename,Size,Date Modified,Date Created,Attributes\r\n\"%1\",3,,,0\r\n\"%2\",4,,,0\r\n").arg(alpha, beta).toUtf8());
        efu.close();
        window.setQuery(QString());
        const QString before = QDir::currentPath();
        QDir::setCurrent(lists.path());
        const CommandLine request = read({QStringLiteral("-filelist"), QStringLiteral("launch.efu")});
        QDir::setCurrent(before);
        window.applyCommandLine(request);
        for (int i = 0; i < 600 && !(window.fileListPath() == efu.fileName() && model->rowCount() == 2); ++i) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
            QThread::msleep(50);
        }
        if (window.fileListPath() != efu.fileName() || model->rowCount() != 2)
            std::printf("  -filelist: list \"%s\", rows %d\n", qPrintable(window.fileListPath()), model->rowCount());
        check(window.fileListPath() == efu.fileName() && model->rowCount() == 2, "-filelist opens a file list");
        // The title's $l is the open file list's name.
        const Options kept = window.options();
        Options listed = kept;
        listed.titleFormat = QStringLiteral("$t$l?{ [$l]}");
        window.applyOptions(listed);
        const QString titled = window.windowTitle();
        window.applyOptions(kept);
        if (!titled.startsWith(QStringLiteral("Everywhere [launch.efu]"))) std::printf("  title with a file list: %s\n", qPrintable(titled));
        check(titled.startsWith(QStringLiteral("Everywhere [launch.efu]")), "the window title's $l is the open file list's name");
        // -local goes back to the local index.
        const CommandLine local = read({QStringLiteral("-local")});
        window.applyCommandLine(local);
        for (int i = 0; i < 600 && !window.fileListPath().isEmpty(); ++i) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
            QThread::msleep(50);
        }
        check(local.actions == QStringList{QStringLiteral("local")} && window.fileListPath().isEmpty(), "-local leaves the file list for the local index");
    }
    window.setQuery(QString());
    settle([&] { window.runSearch(); });
}

// es, the command line client, run against this window's own backend: the switches whose effect is in what the
// backend answers (matching, paths, limits, totals) and the columns and formats the output checks cannot reach.
void section62(WindowTestContext &ctx) {
    [[maybe_unused]] const auto &check = ctx.check;
    [[maybe_unused]] MainWindow &window = ctx.window;
    [[maybe_unused]] const auto &settle = ctx.settle;
    [[maybe_unused]] ResultModel *model = ctx.model;
#ifdef Q_OS_WIN
    const QString es = QCoreApplication::applicationDirPath() + QStringLiteral("/es.exe");
#else
    const QString es = QCoreApplication::applicationDirPath() + QStringLiteral("/es");
#endif
    if (!QFile::exists(es)) {
#ifdef Q_OS_WIN
        check(false, "es is beside the program");
#else
        std::printf("  (no es beside the program: the es checks were not run)\n");
#endif
        return;
    }
    // A folder of its own in the indexed tree, with names that tell the matching rules apart and known sizes.
    QTemporaryDir place(QDir::fromNativeSeparators(qEnvironmentVariable("EVERYWHERE_TEST_FOLDER", QDir::homePath())) + QStringLiteral("/es-test-XXXXXX"));
    const QString root = place.path(), p = QFileInfo(root).fileName();
    const QList<QPair<QString, int>> files = {{p + QStringLiteral("-Report final.txt"), 10}, {p + QStringLiteral("-report-final.txt"), 20},
                                              {p + QStringLiteral("-reportfinal.txt"), 30}, {p + QStringLiteral("-café.txt"), 40},
                                              {p + QStringLiteral("-cafe.txt"), 50}, {p + QStringLiteral("-flag-ww.txt"), 60}};
    for (const auto &f : files) {
        QFile file(root + QLatin1Char('/') + f.first);
        if (file.open(QIODevice::WriteOnly)) file.write(QByteArray(f.second, 'x'));
    }
    const QString sub = p + QStringLiteral("-sub"), inner = p + QStringLiteral("-inner.txt");
    QDir(root).mkdir(sub);
    {
        QFile file(root + QLatin1Char('/') + sub + QLatin1Char('/') + inner);
        if (file.open(QIODevice::WriteOnly)) file.write(QByteArray(70, 'x'));
    }
    auto run = [&](const QStringList &args, int *exitCode = nullptr) {
        QProcess process;
        process.start(es, QStringList{QStringLiteral("-socket"), ctx.socket} + args);
        process.waitForFinished(20000);
        if (exitCode) *exitCode = process.exitStatus() == QProcess::NormalExit ? process.exitCode() : -1;
        return QString::fromUtf8(process.readAllStandardOutput());
    };
    auto lines = [](const QString &text) {
        QStringList out;
        for (QString line : text.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
            line = line.trimmed();
            while (line.endsWith(QLatin1Char('/')) || line.endsWith(QLatin1Char('\\'))) line.chop(1);
            if (!line.isEmpty()) out << line;
        }
        return out;
    };
    // Names found inside the folder, sorted, without the folder's own prefix.
    auto names = [&](const QStringList &args) {
        QStringList out;
        for (const QString &name : lines(run(QStringList{QStringLiteral("-path"), root, QStringLiteral("-name")} + args)))
            out << (name.startsWith(p) ? name.mid(p.size()) : name);
        out.sort();
        return out;
    };
    QStringList all;
    for (int i = 0; i < 300; ++i) {  // until the backend has the folder
        all = names({});
        if (all.size() == 8) break;
        QThread::msleep(100);
    }
    if (all.size() != 8) std::printf("es in the folder: %s\n", qPrintable(all.join(QStringLiteral(" | "))));
    check(all.size() == 8, "es finds what is in a folder through the window's backend");
    auto shows = [&](const QStringList &args, const QStringList &expected, const char *what) {
        QStringList want = expected;
        want.sort();
        const QStringList got = names(args);
        if (got != want) std::printf("  es %s: %s\n", qPrintable(args.join(QLatin1Char(' '))), qPrintable(got.join(QStringLiteral(" | "))));
        check(got == want, what);
    };
    const QString both = QStringLiteral("-Report final.txt"), dashed = QStringLiteral("-report-final.txt"), joined = QStringLiteral("-reportfinal.txt");
    shows({QStringLiteral("final")}, {both, dashed, joined}, "es: a word is found inside names");
    shows({QStringLiteral("-ww"), QStringLiteral("final")}, {both, dashed}, "es -ww matches whole words only");
    shows({QStringLiteral("-whole-word"), QStringLiteral("final")}, {both, dashed}, "es -whole-word matches whole words only");
    shows({QStringLiteral("-prefix"), QStringLiteral("final")}, {both, dashed}, "es -prefix matches at the start of words");
    shows({QStringLiteral("-suffix"), QStringLiteral("report")}, {both, dashed}, "es -suffix matches at the end of words");
    shows({QStringLiteral("reportfinal")}, {joined}, "es: without the ignore switches punctuation and spaces count");
    shows({QStringLiteral("-ignore-punctuation"), QStringLiteral("reportfinal")}, {dashed, joined}, "es -ignore-punctuation takes punctuation out");
    shows({QStringLiteral("-ignore-whitespace"), QStringLiteral("reportfinal")}, {both, joined}, "es -ignore-whitespace takes white space out");
    shows({QStringLiteral("café")}, {QStringLiteral("-café.txt"), QStringLiteral("-cafe.txt")}, "es ignores accents by default");
    shows({QStringLiteral("-a"), QStringLiteral("café")}, {QStringLiteral("-café.txt")}, "es -a matches accents");
    shows({QStringLiteral("-diacritics"), QStringLiteral("café")}, {QStringLiteral("-café.txt")}, "es -diacritics matches accents");
    shows({sub}, {QStringLiteral("-sub")}, "es: a name is matched against names");
    shows({QStringLiteral("-p"), sub}, {QStringLiteral("-sub"), QStringLiteral("-inner.txt")}, "es -p matches the whole path");
    shows({QStringLiteral("-match-path"), sub}, {QStringLiteral("-sub"), QStringLiteral("-inner.txt")}, "es -match-path matches the whole path");
    shows({QStringLiteral("--"), QStringLiteral("-ww")}, {QStringLiteral("-flag-ww.txt")}, "es -- makes what follows search text");
    shows({QStringLiteral("-whole-words"), QStringLiteral("final")}, {both, dashed}, "es -whole-words matches whole words only");
    {
        // -parent: what is directly in the folder; -parent-path: what is in the folder the path is in.
        QStringList direct, inParent;
        for (const QString &name : lines(run({QStringLiteral("-parent"), root, QStringLiteral("-name")}))) direct << name;
        check(direct.size() == 7 && !direct.contains(inner), "es -parent lists only what is directly in the folder");
        for (const QString &name : lines(run({QStringLiteral("-parent-path"), root + QLatin1Char('/') + p + QStringLiteral("-cafe.txt"), QStringLiteral("-name")})))
            inParent << name;
        check(inParent.size() == 8 && inParent.contains(inner), "es -parent-path lists what is in the folder the path is in");
    }
    // DIR's attribute switches: folders, files, and a hidden file found and left out.
    shows({QStringLiteral("/ad")}, {QStringLiteral("-sub")}, "es /ad finds folders only");
    {
        const QStringList files = names({QStringLiteral("/a-d")});
        check(files.size() == 7 && !files.contains(QStringLiteral("-sub")), "es /a-d finds files only");
        const QString hidden = QDir::toNativeSeparators(root + QLatin1Char('/') + p + QStringLiteral("-cafe.txt"));
#ifdef Q_OS_WIN
        const QStringList hiddenName = {QStringLiteral("-cafe.txt")};
        QProcess::execute(QStringLiteral("attrib"), {QStringLiteral("+h"), hidden});
#else
        // Elsewhere a hidden file is one whose name starts with a dot.
        const QString dotted = root + QStringLiteral("/.") + p + QStringLiteral("-cafe.txt");
        const QStringList hiddenName = {QStringLiteral(".") + p + QStringLiteral("-cafe.txt")};
        QFile::rename(hidden, dotted);
#endif
        QStringList withH, withoutH;
        for (int i = 0; i < 300; ++i) {  // until the backend has seen the change
            withH = names({QStringLiteral("/ah")});
            withoutH = names({QStringLiteral("/a-h")});
            if (withH == hiddenName && withoutH.size() == 7) break;
            QThread::msleep(100);
        }
#ifdef Q_OS_WIN
        QProcess::execute(QStringLiteral("attrib"), {QStringLiteral("-h"), hidden});
#else
        QFile::rename(dotted, hidden);
        for (int i = 0; i < 300 && !names({}).contains(QStringLiteral("-cafe.txt")); ++i) QThread::msleep(100);  // back as it was
#endif
        if (withH != hiddenName || withoutH.size() != 7)
            std::printf("  es /ah: %s; /a-h: %lld\n", qPrintable(withH.join(QStringLiteral(" | "))), static_cast<long long>(withoutH.size()));
        check(withH == hiddenName, "es /ah finds the hidden file");
        check(withoutH.size() == 7 && !withoutH.contains(QStringLiteral("-cafe.txt")), "es /a-h leaves the hidden file out");
    }
    // Limits, offsets, counts and sizes.
    const QStringList sorted = lines(run({QStringLiteral("-path"), root, QStringLiteral("-name"), QStringLiteral("-sort"), QStringLiteral("name")}));
    auto slice = [&](const QStringList &args) { return lines(run(QStringList{QStringLiteral("-path"), root, QStringLiteral("-name"), QStringLiteral("-sort"), QStringLiteral("name")} + args)); };
    check(sorted.size() == 8 && slice({QStringLiteral("-count"), QStringLiteral("2")}) == sorted.mid(0, 2), "es -count gives the first so many");
    check(slice({QStringLiteral("-max-results"), QStringLiteral("3")}) == sorted.mid(0, 3), "es -max-results gives the first so many");
    check(slice({QStringLiteral("-o"), QStringLiteral("2")}) == sorted.mid(2), "es -o skips the first results");
    check(slice({QStringLiteral("-offset"), QStringLiteral("2")}) == sorted.mid(2), "es -offset skips the first results");
    // As voidtools' es does (tools/es-diff, #85): the offset counts against the most results, so offset 1 with 3 shows 2.
    check(slice({QStringLiteral("-viewport-offset"), QStringLiteral("1"), QStringLiteral("-viewport-count"), QStringLiteral("3")}) == sorted.mid(1, 2),
          "es -viewport-offset and -viewport-count give a window of the results");
    const QString count = run({QStringLiteral("-path"), root, QStringLiteral("-get-result-count")}).trimmed();
    check(count == QStringLiteral("8"), "es -get-result-count prints how many there are");
    const QString total = run({QStringLiteral("-path"), root, QStringLiteral("-get-total-size"), QStringLiteral("file:")}).trimmed();
    const QString folder = run({QStringLiteral("-get-folder-size"), root}).trimmed();
    if (total != QStringLiteral("280") || folder != QStringLiteral("280")) std::printf("  es total %s, folder %s\n", qPrintable(total), qPrintable(folder));
    check(total == QStringLiteral("280"), "es -get-total-size prints the total size of the results");
    check(folder == QStringLiteral("280"), "es -get-folder-size prints the size of a folder");
    int code = -1;
    const QString version = run({QStringLiteral("-version")}, &code).trimmed();
    check(code == 0 && !version.isEmpty() && version.at(0).isDigit(), "es -version prints the version");
    // Formats.
    const QStringList txt = lines(run({QStringLiteral("-path"), root, QStringLiteral("-txt")}));
    check(txt.size() == 8 && txt == lines(run({QStringLiteral("-path"), root})), "es -txt is the plain list of paths");
    const QStringList m3u8 = lines(run({QStringLiteral("-path"), root, QStringLiteral("-m3u8")}));
    // As voidtools' es writes it (tools/es-diff case 21): the paths, no #EXTM3U line.
    check(m3u8.size() == 8 && m3u8 == txt, "es -m3u8 writes a playlist");
    const QString exported = root + QStringLiteral("/../") + p + QStringLiteral(".efu");
    run({QStringLiteral("-path"), root, QStringLiteral("-export-efu"), exported});
    {
        QFile efu(exported);
        const QStringList rows = efu.open(QIODevice::ReadOnly) ? lines(QString::fromUtf8(efu.readAll())) : QStringList();
        efu.remove();
        check(rows.size() == 9 && rows.first().startsWith(QStringLiteral("Filename,Size,Date Modified,")), "es -export-efu writes the results to an EFU file");
    }
    // The other exports, each to a file in its format; a byte order mark when asked.
    {
        auto exportTo = [&](const QString &switchName, bool bom) {
            const QString file = root + QStringLiteral("/../") + p + QStringLiteral("-export.out");
            QStringList args{QStringLiteral("-path"), root, QStringLiteral("-name"), switchName, file};
            if (bom) args << QStringLiteral("-utf8-bom");
            run(args);
            QFile out(file);
            const QByteArray bytes = out.open(QIODevice::ReadOnly) ? out.readAll() : QByteArray();
            out.close();
            out.remove();
            return bytes;
        };
        const QByteArray csv = exportTo(QStringLiteral("-export-csv"), true);
        check(csv.startsWith("\xEF\xBB\xBF") && csv.mid(3).startsWith("Name") && lines(QString::fromUtf8(csv)).size() == 9, "es -export-csv writes CSV, -utf8-bom starts it with a byte order mark");
        const QByteArray tsv = exportTo(QStringLiteral("-export-tsv"), false);
        check(tsv.startsWith("Name") && lines(QString::fromUtf8(tsv)).size() == 9, "es -export-tsv writes TSV");
        const QByteArray json = exportTo(QStringLiteral("-export-json"), false);
        check(json.trimmed().startsWith('[') && json.contains("\"name\""), "es -export-json writes JSON");
        const QByteArray txt = exportTo(QStringLiteral("-export-txt"), false);
        check(lines(QString::fromUtf8(txt)).size() == 8 && txt.contains(p.toUtf8() + "-cafe.txt"), "es -export-txt writes text");
        for (const QString &m3u : {QStringLiteral("-export-m3u"), QStringLiteral("-export-m3u8")}) {
            const QByteArray list = exportTo(m3u, false);
            check(!list.startsWith("#EXTM3U") && lines(QString::fromUtf8(list)).size() == 8, qPrintable(QStringLiteral("es %1 writes a playlist").arg(m3u)));
        }
    }
    // DIR's order switches, as the sort switches they stand for.
    {
        auto order = [&](const QStringList &args) { return lines(run(QStringList{QStringLiteral("-path"), root, QStringLiteral("-name")} + args)); };
        const QStringList bySize = order({QStringLiteral("/a-d"), QStringLiteral("/os")}), bySizeDown = order({QStringLiteral("/a-d"), QStringLiteral("/o-s")});
        check(!bySize.isEmpty() && bySize.first() == p + QStringLiteral("-Report final.txt") && !bySizeDown.isEmpty() && bySizeDown.first() == inner,
              "es /os and /o-s sort by size, smallest or largest first");
        bool same = true;
        for (const auto &[dir, sort] : QList<QPair<QString, QString>>{{QStringLiteral("/on"), QStringLiteral("name-ascending")}, {QStringLiteral("/o-n"), QStringLiteral("name-descending")},
                                                                     {QStringLiteral("/oe"), QStringLiteral("extension-ascending")}, {QStringLiteral("/o-e"), QStringLiteral("extension-descending")},
                                                                     {QStringLiteral("/od"), QStringLiteral("date-modified-ascending")}, {QStringLiteral("/o-d"), QStringLiteral("date-modified-descending")}}) {
            if (order({dir}) != order({QStringLiteral("-sort"), sort})) {
                std::printf("  es %s differs from -sort %s\n", qPrintable(dir), qPrintable(sort));
                same = false;
            }
        }
        check(same, "es /on /o-n /oe /o-e /od /o-d sort by name, extension and date modified both ways");
    }
    // -add-columns, -search* and the IPC versions.
    {
        const QStringList head = lines(run({QStringLiteral("-path"), root, QStringLiteral("-csv"), QStringLiteral("-add-columns"), QStringLiteral("size;name")}));
        check(!head.isEmpty() && head.first() == QStringLiteral("Size,Name"), "es -add-columns adds the named columns");
        shows({QStringLiteral("-search*"), QStringLiteral("final")}, {both, dashed, joined}, "es -search* takes the rest of the line as the search");
        shows({QStringLiteral("-ipc2"), QStringLiteral("final")}, {both, dashed, joined}, "es -ipc1, -ipc2 and -ipc3 are accepted");
    }
    // Exit codes: no results with -no-result-error, an unknown switch, a missing parameter, no backend, no export file.
    {
        int status = -1;
        run({QStringLiteral("-path"), root, QStringLiteral("-no-result-error"), QStringLiteral("nothing-is-called-this")}, &status);
        int found = -1;
        run({QStringLiteral("-path"), root, QStringLiteral("-no-result-error")}, &found);
        check(status == 9 && found == 0, "es -no-result-error exits with 9 when nothing is found");
        int unknown = -1, missing = -1, unreachable = -1, waited = -1, noFile = -1;
        run({QStringLiteral("-no-such-switch")}, &unknown);
        run({QStringLiteral("-n")}, &missing);
        run({QStringLiteral("-socket"), QStringLiteral("everywhere-no-such-pipe"), QStringLiteral("x")}, &unreachable);
        QElapsedTimer clock;
        clock.start();
        run({QStringLiteral("-socket"), QStringLiteral("everywhere-no-such-pipe"), QStringLiteral("-timeout"), QStringLiteral("600"), QStringLiteral("x")}, &waited);
        const qint64 took = clock.elapsed();
        run({QStringLiteral("-path"), root, QStringLiteral("-export-csv"), root + QStringLiteral("/no-such-folder/out.csv")}, &noFile);
        if (unknown != 6 || missing != 4 || unreachable != 8 || waited != 8 || took < 600 || noFile != 5)
            std::printf("  es exit codes: unknown %d, missing %d, unreachable %d, waited %d after %lld ms, no file %d\n", unknown, missing, unreachable, waited, static_cast<long long>(took), noFile);
        check(unknown == 6 && missing == 4, "es exits with 6 for an unknown switch and 4 for a missing parameter");
        check(unreachable == 8, "es exits with 8 when there is no backend to reach");
        check(waited == 8 && took >= 600, "es -timeout keeps trying to reach the backend for that long");
        check(noFile == 5, "es exits with 5 when the export file cannot be made");
    }
    // The run history by file name, and the requests that are not searches.
    {
        const QString file = root + QLatin1Char('/') + p + QStringLiteral("-cafe.txt");
        int set = -1, inc = -1;
        run({QStringLiteral("-set-run-count"), file, QStringLiteral("3")}, &set);
        const QString afterSet = run({QStringLiteral("-get-run-count"), file}).trimmed();
        run({QStringLiteral("-inc-run-count"), file}, &inc);
        const QString afterInc = run({QStringLiteral("-get-run-count"), file}).trimmed();
        run({QStringLiteral("-set-run-count"), file, QStringLiteral("0")});
        if (afterSet != QStringLiteral("3") || afterInc != QStringLiteral("4")) std::printf("  es run counts: %s then %s\n", qPrintable(afterSet), qPrintable(afterInc));
        check(set == 0 && afterSet == QStringLiteral("3"), "es -set-run-count and -get-run-count set and show a file's run count");
        check(inc == 0 && afterInc == QStringLiteral("4"), "es -inc-run-count adds one to it");
        int saved = -1, reindexed = -1;
        run({QStringLiteral("-save-db")}, &saved);
        run({QStringLiteral("-reindex")}, &reindexed);
        // An earlier section may have asked for a rescan: the service takes one a minute at most.
        for (int i = 0; i < 13 && reindexed == 7; ++i) {
            QThread::sleep(5);
            run({QStringLiteral("-reindex")}, &reindexed);
        }
#ifdef Q_OS_WIN
        check(saved == 0, "es -save-db has the backend write what it keeps");
#else
        check(saved == 7, "es -save-db is refused to a user who is not root or the service's account");
#endif
        check(reindexed == 0, "es -reindex has the backend scan again");
        for (int i = 0; i < 300 && names({}).size() != 8; ++i) QThread::msleep(100);  // the rescan of the folder
    }
    // Column colors and widths, the file list column, the user's date format, the Everything version.
    {
#ifdef Q_OS_WIN
        const QString colored = run({QStringLiteral("-path"), root, QStringLiteral("-name"), QStringLiteral("-name-color"), QStringLiteral("0x0d")});
#else
        QString colored;
        {
            QProcess console;
            const QString command = QStringList{es, QStringLiteral("-socket"), ctx.socket, QStringLiteral("-path"), root, QStringLiteral("-name"), QStringLiteral("-name-color"), QStringLiteral("0x0d")}
                                        .replaceInStrings(QStringLiteral("'"), QStringLiteral("'\\''"))
                                        .join(QStringLiteral("' '"));
            console.start(QStringLiteral("script"), {QStringLiteral("-qec"), QLatin1Char('\'') + command + QLatin1Char('\''), QStringLiteral("/dev/null")});
            console.waitForFinished(20000);
            colored = QString::fromUtf8(console.readAllStandardOutput());
        }
#endif
#ifdef Q_OS_WIN
        // As Everything's es: colors only on a console, which a test's pipe is not.
        check(!colored.isEmpty() && !colored.contains(QLatin1Char('\x1b')), "es -name-color leaves the colors out of a pipe");
#else
        check(colored.startsWith(QStringLiteral("\x1b[38;5;13m")) && colored.contains(QStringLiteral("\x1b[0m")), "es -name-color colors the column in the console");
#endif
        const QStringList wide = run({QStringLiteral("-path"), root, QStringLiteral("-name"), QStringLiteral("-size"), QStringLiteral("-name-width"), QStringLiteral("60")}).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        bool padded = wide.size() == 8;
        for (const QString &line : wide) padded = padded && line.left(60).trimmed().size() < 60 && line.size() > 60 && line.at(59).isSpace();
        check(padded, "es -name-width pads the column to that width");
        const QString efu = root + QStringLiteral("/../") + p + QStringLiteral("-list.efu");
        run({QStringLiteral("-path"), root, QStringLiteral("-export-efu"), efu});
        const QStringList fromList = lines(run({QStringLiteral("-filelist"), efu, QStringLiteral("-filelist-filename")}));
        QFile::remove(efu);
        check(fromList.size() == 8 && fromList.first().startsWith(QDir::toNativeSeparators(efu) + QLatin1Char(' ')), "es -filelist-filename shows the file list a result comes from");
        const QStringList iso = lines(run({QStringLiteral("-path"), root, QStringLiteral("-csv"), QStringLiteral("-no-header"), QStringLiteral("-date-modified"), QStringLiteral("-date-format"), QStringLiteral("1")}));
        const QStringList local = lines(run({QStringLiteral("-path"), root, QStringLiteral("-csv"), QStringLiteral("-no-header"), QStringLiteral("-date-modified"), QStringLiteral("-date-format"), QStringLiteral("4")}));
        if (local.isEmpty() || iso.isEmpty() || local.first() == iso.first()) std::printf("  es -date-format 4: %s (ISO %s)\n", qPrintable(local.value(0)), qPrintable(iso.value(0)));
        check(!local.isEmpty() && !iso.isEmpty() && local.first() != iso.first() && local.first().size() > 6, "es -date-format 4 writes dates the way the user's locale does");
        check(run({QStringLiteral("-get-everything-version")}).trimmed() == QStringLiteral("1.4.1.1032"), "es -get-everything-version prints the Everything version Everywhere answers as");
    }
    // Saved settings, in a settings folder of the test's own.
    {
        QTemporaryDir appData;
        auto runIn = [&](const QStringList &args) {
            QProcess process;
            QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
            env.insert(QStringLiteral("APPDATA"), QDir::toNativeSeparators(appData.path()));
            env.insert(QStringLiteral("XDG_CONFIG_HOME"), appData.path());
            process.setProcessEnvironment(env);
            process.start(es, QStringList{QStringLiteral("-socket"), ctx.socket} + args);
            process.waitForFinished(20000);
            return QString::fromUtf8(process.readAllStandardOutput());
        };
        runIn({QStringLiteral("-save-settings"), QStringLiteral("-n"), QStringLiteral("2")});
#ifdef Q_OS_WIN
        const bool kept = QFile::exists(appData.filePath(QStringLiteral("Everywhere/es-settings.txt")));
#else
        const bool kept = QFile::exists(appData.filePath(QStringLiteral("everywhere/es-settings.txt")));
#endif
        const int limited = lines(runIn({QStringLiteral("-path"), root, QStringLiteral("-name")})).size();
        runIn({QStringLiteral("-clear-settings")});
        const int all = lines(runIn({QStringLiteral("-path"), root, QStringLiteral("-name")})).size();
        if (!kept || limited != 2 || all != 8) std::printf("  es settings: kept %d, with them %d rows, after clearing %d\n", kept, limited, all);
        check(kept && limited == 2, "es -save-settings keeps the switches for the next runs");
        check(all == 8 && !QFile::exists(appData.filePath(QStringLiteral("Everywhere/es-settings.txt"))), "es -clear-settings forgets them");
    }
    // -pause: a prompt after each page, Enter to go on.
    {
        QProcess process;
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert(QStringLiteral("LINES"), QStringLiteral("4"));
        process.setProcessEnvironment(env);
        process.start(es, {QStringLiteral("-socket"), ctx.socket, QStringLiteral("-path"), root, QStringLiteral("-name"), QStringLiteral("-pause")});
        process.write("\n\n\n\n\n");
        process.closeWriteChannel();
        process.waitForFinished(20000);
        const QString out = QString::fromUtf8(process.readAllStandardOutput()), err = QString::fromUtf8(process.readAllStandardError());
        check(lines(out).size() == 8 && err.count(QStringLiteral("More")) == 2, "es -pause and -more wait after each page");
    }
    // Exit code 7: a pipe that hangs up instead of answering.
    {
        QLocalServer bad;
        const QString name = QStringLiteral("everywhere-wt-hangup-%1").arg(QCoreApplication::applicationPid());
        bad.listen(name);
        QObject::connect(&bad, &QLocalServer::newConnection, [&] {
            while (QLocalSocket *socket = bad.nextPendingConnection()) {
                socket->readAll();
                socket->abort();
                socket->deleteLater();
            }
        });
        QProcess process;
        QEventLoop loop;
        QObject::connect(&process, &QProcess::finished, &loop, &QEventLoop::quit);
        QTimer::singleShot(20000, &loop, &QEventLoop::quit);
#ifdef Q_OS_WIN
        process.start(es, {QStringLiteral("-socket"), name, QStringLiteral("x")});
#else
        process.start(es, {QStringLiteral("-socket"), bad.fullServerName(), QStringLiteral("x")});
#endif
        loop.exec();
        const int code = process.state() == QProcess::NotRunning ? process.exitCode() : -1;
        if (process.state() != QProcess::NotRunning) process.kill();
        if (code != 7) std::printf("  es against a pipe that hangs up: exit %d\n", code);
        check(code == 7, "es exits with 7 when the query fails");
    }
    // The Index Journal: a file made and removed in the folder, as es sees it.
    {
        const QString made = p + QStringLiteral("-journal.txt");
        QProcess watch;
        watch.start(es, {QStringLiteral("-socket"), ctx.socket, QStringLiteral("-journal"), QStringLiteral("-watch"), QStringLiteral("-timeout"), QStringLiteral("20000"), made});
        watch.waitForStarted();
        // Made again until es sees it: how soon es begins to watch depends on how busy the computer is.
        for (int i = 0; i < 6 && watch.state() != QProcess::NotRunning; ++i) {
            QFile::remove(root + QLatin1Char('/') + made);
            QThread::msleep(700);
            QFile file(root + QLatin1Char('/') + made);
            if (file.open(QIODevice::WriteOnly)) file.write("x");
            file.close();
            watch.waitForFinished(3000);
        }
        const bool watched = (watch.state() == QProcess::NotRunning || watch.waitForFinished(25000)) && watch.exitCode() == 0;
        const QString position = QString::fromUtf8(watch.readAllStandardOutput()).trimmed();
        check(watched && position.startsWith(QStringLiteral("1 ")), "es -watch waits for a matching change and prints its position");
        QFile::remove(root + QLatin1Char('/') + made);
        auto journal = [&](const QStringList &more) { return lines(run(QStringList{QStringLiteral("-journal"), made} + more)); };
        QStringList both;
        for (int i = 0; i < 300; ++i) {
            both = journal({});
            if (both.size() >= 2 && both.last().contains(QStringLiteral(" Delete "))) break;
            QThread::msleep(100);
        }
        const bool listed = both.size() >= 2 && both.first().contains(QStringLiteral(" Create ")) && both.last().contains(QStringLiteral(" Delete ")) &&
                            both.last().endsWith(made);
        if (!listed) std::printf("  es -journal: %s\n", qPrintable(both.join(QStringLiteral(" | "))));
        check(listed, "es -journal lists the changes to matching names, oldest first");
        auto idOf = [](const QString &line) { return line.section(QLatin1Char(' '), 0, 0); };
        const QString createId = idOf(both.value(0)), deleteId = idOf(both.value(both.size() - 1));
        auto only = [&](const QStringList &more, const QString &action) {
            const QStringList got = journal(more);
            bool ok = !got.isEmpty();
            for (const QString &line : got) ok = ok && line.contains(QLatin1Char(' ') + action + QLatin1Char(' '));
            return ok;
        };
        check(only({QStringLiteral("-action-filter"), QStringLiteral("file-delete")}, QStringLiteral("Delete")) &&
                  only({QStringLiteral("-action-filter"), QStringLiteral("file-create")}, QStringLiteral("Create")),
              "es -action-filter shows only those actions");
        check(only({QStringLiteral("-added-filename-only")}, QStringLiteral("Create")) && only({QStringLiteral("-removed-filename-only")}, QStringLiteral("Delete")),
              "es -added-filename-only and -removed-filename-only match created or removed names");
        const QString pos = run({QStringLiteral("-get-journal-pos")}).trimmed();
        check(pos.startsWith(QStringLiteral("1 ")) && pos.section(QLatin1Char(' '), 1).toULongLong() > deleteId.toULongLong(), "es -get-journal-pos prints the journal's id and the next change's id");
        check(run({QStringLiteral("-get-journal-id")}).trimmed() == QStringLiteral("1"), "es -get-journal-id prints the journal's id");
        const int n = static_cast<int>(both.size());
        auto count = [&](const QStringList &more) { return static_cast<int>(journal(more).size()); };
        check(count({QStringLiteral("-from-change-id"), deleteId}) == 1 && count({QStringLiteral("-to-change-id"), deleteId}) == n - 1, "es -from-change-id and -to-change-id bound the changes");
        check(count({QStringLiteral("-from-journal-pos"), QStringLiteral("1"), deleteId}) == 1 && count({QStringLiteral("-to-journal-pos"), QStringLiteral("1"), deleteId}) == n - 1 &&
                  count({QStringLiteral("-after-journal-pos"), QStringLiteral("1"), createId}) == n - 1,
              "es -from-journal-pos, -to-journal-pos and -after-journal-pos bound the changes");
        check(count({QStringLiteral("-from-journal-id"), QStringLiteral("1")}) == n && count({QStringLiteral("-from-journal-id"), QStringLiteral("2")}) == 0 &&
                  count({QStringLiteral("-to-journal-id"), QStringLiteral("1")}) == 0 && count({QStringLiteral("-to-journal-id"), QStringLiteral("2")}) == n,
              "es -from-journal-id and -to-journal-id: one journal, id 1");
        const QString today = QDate::currentDate().toString(Qt::ISODate), tomorrow = QDate::currentDate().addDays(1).toString(Qt::ISODate);
        check(count({QStringLiteral("-from-date"), today}) == n && count({QStringLiteral("-to-date"), today}) == 0 && count({QStringLiteral("-to-date"), tomorrow}) == n,
              "es -from-date and -to-date bound the changes by local date");
        check(count({QStringLiteral("-from-today")}) == n && count({QStringLiteral("-from-yesterday")}) == n && count({QStringLiteral("-to-today")}) == 0 &&
                  count({QStringLiteral("-to-tomorrow")}) == n,
              "es -from-today, -from-yesterday, -to-today and -to-tomorrow bound the changes by day");
        check(count({QStringLiteral("-from-now")}) == 0 && count({QStringLiteral("-to-now")}) == n, "es -from-now and -to-now bound the changes at this moment");
        check(count({QStringLiteral("-changed-today")}) == n && count({QStringLiteral("-changed-yesterday")}) == 0, "es -changed-today and -changed-yesterday");
        check(count({QStringLiteral("-j")}) == n, "es -j is -journal");
        if (const QStringList now = journal({}); now != both) std::printf("  es -journal had: %s\n  and now: %s\n", qPrintable(both.join(QStringLiteral(" | "))), qPrintable(now.join(QStringLiteral(" | "))));
    }
    // Columns, by their headers and values in CSV: one row, the file in the subfolder.
    auto csvRow = [&](const QStringList &columns, QStringList *head) {
        QProcess process;
        process.start(es, QStringList{QStringLiteral("-socket"), ctx.socket, QStringLiteral("-path"), root, QStringLiteral("-csv")} + columns + QStringList{inner});
        process.waitForFinished(20000);
        const QStringList csv = lines(QString::fromUtf8(process.readAllStandardOutput()));
        QStringList row;
        if (csv.size() == 2) {
            *head = csv[0].split(QLatin1Char(','));
            for (QString cell : csv[1].split(QLatin1Char(','))) row << cell.remove(QLatin1Char('"'));
        } else {
            std::printf("  es csv %s: %s; %s\n", qPrintable(columns.join(QLatin1Char(' '))), qPrintable(csv.join(QStringLiteral(" | "))),
                        process.readAllStandardError().trimmed().constData());
            // What the backend has of the folder, and whether the file is still on disk.
            std::printf("  in the folder: %s; inner on disk %d\n", qPrintable(lines(run({QStringLiteral("-path"), root, QStringLiteral("-name")})).join(QStringLiteral(", "))),
                        int(QFile::exists(root + QLatin1Char('/') + sub + QLatin1Char('/') + inner)));
        }
        return row;
    };
    QStringList head;
    const QStringList row = csvRow({QStringLiteral("-name"), QStringLiteral("-path-column"), QStringLiteral("-full-path"), QStringLiteral("-date-created"),
                                    QStringLiteral("-date-accessed"), QStringLiteral("-attributes"), QStringLiteral("-date-recently-changed")},
                                   &head);
    const QString folderPath = QDir::fromNativeSeparators(row.value(1)), fullPath = QDir::fromNativeSeparators(row.value(2));
    check(head == QStringList({QStringLiteral("Name"), QStringLiteral("Path"), QStringLiteral("Filename"), QStringLiteral("Date Created"), QStringLiteral("Date Accessed"),
                               QStringLiteral("Attributes"), QStringLiteral("Date Recently Changed")}) && row.size() == 7,
          "es column switches add their columns in order");
    check(row.value(0) == inner && folderPath.endsWith(QLatin1Char('/') + sub) && fullPath.endsWith(sub + QLatin1Char('/') + inner),
          "es -path-column and -full-path give the folder and the whole path");
    check(!row.value(3).isEmpty() && !row.value(4).isEmpty() && !row.value(5).isEmpty(), "es -date-created, -date-accessed and -attributes have values");
    // The run history's columns, after the file was opened once from the window.
    window.setQuery(QStringLiteral("wfn:\"%1\"").arg(inner));
    settle([&] { window.runSearch(); });
    if (model->rowCount() != 1) std::printf("  run history: %d rows for \"%s\", status \"%s\"\n", model->rowCount(), qPrintable(window.query()), qPrintable(window.statusText()));
    if (model->rowCount() == 1) model->recordRuns(ev::Ranges{{0, 0}});
    QStringList runHead, runs;
    for (int i = 0; i < 300; ++i) {  // the run is recorded by the window's worker
        runs = csvRow({QStringLiteral("-name"), QStringLiteral("-run-count"), QStringLiteral("-date-run")}, &runHead);
        if (runs.value(1) == QStringLiteral("1")) break;
        QThread::msleep(100);
    }
    if (runs.value(1) != QStringLiteral("1") || runs.value(2).isEmpty())
        std::printf("  es run columns: %s / %s (window rows %d)\n", qPrintable(runHead.join(QLatin1Char(','))), qPrintable(runs.join(QLatin1Char(','))), model->rowCount());
    check(runHead == QStringList({QStringLiteral("Name"), QStringLiteral("Run Count"), QStringLiteral("Date Run")}) && runs.value(0) == inner &&
              runs.value(1) == QStringLiteral("1") && !runs.value(2).isEmpty(),
          "es -run-count and -date-run give the run history's columns");
    // Sizes in text output with the locale's thousands separator, as voidtools' es writes them; -no-digit-grouping
    // without; CSV plain either way. A file of 1,234 bytes, found once the backend has it.
    {
        const QString grouped = p + QStringLiteral("-grouped.bin");
        {
            QFile file(root + QLatin1Char('/') + grouped);
            if (file.open(QIODevice::WriteOnly)) file.write(QByteArray(1234, 'x'));
        }
        QString text;
        for (int i = 0; i < 300 && (!text.contains(grouped) || !text.contains(QStringLiteral("234"))); ++i) {
            text = run({QStringLiteral("-path"), root, QStringLiteral("-size"), QStringLiteral("-name"), grouped});
            if (!text.contains(QStringLiteral("234"))) QThread::msleep(100);
        }
        const QString plain = run({QStringLiteral("-path"), root, QStringLiteral("-size"), QStringLiteral("-name"), QStringLiteral("-no-digit-grouping"), grouped});
        const QString csv = run({QStringLiteral("-path"), root, QStringLiteral("-csv"), QStringLiteral("-size"), QStringLiteral("-no-header"), grouped});
        const QString separator = QLocale::system().groupSeparator();
        if (!text.contains(QStringLiteral("1") + separator + QStringLiteral("234")) || !plain.contains(QStringLiteral("1234")) || !csv.trimmed().endsWith(QStringLiteral(",1234")))
            std::printf("  es digit grouping ('%s'): [%s] [%s] [%s]\n", qPrintable(separator), qPrintable(text.trimmed()), qPrintable(plain.trimmed()), qPrintable(csv.trimmed()));
        check(text.contains(QStringLiteral("1") + separator + QStringLiteral("234") + QLatin1Char(' ')) && plain.contains(QStringLiteral("1234 ")) && csv.trimmed().endsWith(QStringLiteral(",1234")),  // the filename first, as voidtools' es
              "es groups the digits of sizes in text output with the locale's separator; -no-digit-grouping does not, nor do exports");
        // Switches and search text in any order; -search adds to the search text.
        const QStringList mixed = lines(run({p + QStringLiteral("-grouped"), QStringLiteral("-path"), root, QStringLiteral("-name"), QStringLiteral("ext:bin")}));
        const QStringList added = lines(run({QStringLiteral("-path"), root, QStringLiteral("-name"), QStringLiteral("-search"), QStringLiteral("ext:bin")}));
        check(mixed == QStringList({grouped}), "es takes switches and search text in any order, the text in Everything's search syntax");
        check(added == QStringList({grouped}), "es -search adds its text to the search");
    }
    // -exit asks the window -instance names to exit, and returns once it is gone: a listener of the test's own stands for
    // the window, and stops listening when it gets the request. With no window under the name, exit code 8.
    {
        const QString name = QStringLiteral("es-exit-test-%1").arg(QCoreApplication::applicationPid());
        auto *listener = new SingleInstance;
        bool asked = false;
        QObject::connect(listener, &SingleInstance::received, listener, [&](const CommandLine &request) {
            asked = request.actions.contains(QStringLiteral("exit"));
            if (asked) listener->deleteLater();
        });
        const bool listening = listener->listen(name);
        QProcess process;
        process.start(es, {QStringLiteral("-instance"), name, QStringLiteral("-exit")});
        QElapsedTimer clock;
        clock.start();
        while (process.state() != QProcess::NotRunning && clock.elapsed() < 20000) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
            process.waitForFinished(50);
        }
        const int code = process.exitStatus() == QProcess::NormalExit ? process.exitCode() : -1;
        if (!asked) delete listener;
        int none = 0;
        run({QStringLiteral("-instance"), name + QStringLiteral("-none"), QStringLiteral("-exit")}, &none);
        if (!listening || !asked || code != 0 || none != 8)
            std::printf("  es -exit: listening %d, asked %d, exit %d, none %d: %s\n", listening, asked, code, none, qPrintable(QString::fromUtf8(process.readAllStandardError())));
        check(listening && asked && code == 0, "es -exit asks the window to exit and returns once it is gone");
        check(asked && none == 8, "es -instance names the window -exit closes; none under that name is exit code 8");
    }
    // A search that finds nothing because a part of it is not what it looks like says so, in the window and in es (#186).
    {
        // The hint follows the answer; where none is wanted, half a second is waited for one.
        auto status = [&](const QString &query, bool hinted = true) {
            window.setQuery(query);
            settle([&] { window.runSearch(); });
            QElapsedTimer clock;
            clock.start();
            while (clock.elapsed() < (hinted ? 30000 : 500) && !window.statusText().contains(QStringLiteral("  -  "))) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
            return window.statusText();
        };
        const QString unknown = status(QStringLiteral("fuzzy:no-such-name-anywhere"));
        const QString slip = status(QStringLiteral("siez:no-such-name-anywhere"));
        const QString order = status(QStringLiteral("name:regex:no-such-name-anywhere"));
        const QString plain = status(QStringLiteral("http://no-such-name-anywhere"), false);
        const QString some = status(QStringLiteral("ext:rs"), false);
        if (!unknown.contains(QStringLiteral("fuzzy:"))) std::printf("  hint: %s\n", qPrintable(unknown));
        check(unknown.endsWith(QStringLiteral("There is no function fuzzy:, so it was searched for as text.")) &&
                  slip.endsWith(QStringLiteral("so it was searched for as text. Did you mean size:?")) &&
                  order.endsWith(QStringLiteral("Did you mean regex:name:?")),
              "a search that finds nothing because of a mistyped or misplaced function says so in the status bar");
        check(!plain.contains(QLatin1Char('-')) && !some.contains(QStringLiteral("function")), "plain text with a colon that finds nothing, and a search that finds something, get no such message");
        auto said = [&](const QStringList &args) {
            QProcess process;
            process.start(es, QStringList{QStringLiteral("-socket"), ctx.socket} + args);
            process.waitForFinished(20000);
            return QStringLiteral("%1|%2|%3").arg(process.exitCode()).arg(QString::fromUtf8(process.readAllStandardOutput()), QString::fromUtf8(process.readAllStandardError()));
        };
        const QString mistyped = said({QStringLiteral("siez:no-such-name-anywhere")}), text = said({QStringLiteral("http://no-such-name-anywhere")});
        if (!mistyped.contains(QStringLiteral("size:"))) std::printf("  es: %s\n", qPrintable(mistyped));
        check(mistyped == QStringLiteral("0||es: there is no function `siez:`, so it was searched for as text. Did you mean `size:`?\n") && text == QStringLiteral("0||"),
              "es says so on the error output, with the exit code and the output as before");
    }
    window.setQuery(QString());
    settle([&] { window.runSearch(); });
}

// The window's ETP client against Everywhere's own ETP server: the test's backend runs one (main.cpp writes its config).
void section63(WindowTestContext &ctx) {
    [[maybe_unused]] const auto &check = ctx.check;
    [[maybe_unused]] MainWindow &window = ctx.window;
    [[maybe_unused]] const auto &settle = ctx.settle;
    [[maybe_unused]] ResultModel *model = ctx.model;
    const int port = qEnvironmentVariableIntValue("EVERYWHERE_TEST_ETP_PORT");
    if (port == 0) {
        std::printf("  (no ETP server beside the test's backend: the ETP client checks were not run)\n");
        return;
    }
    QTemporaryDir place(QDir::fromNativeSeparators(qEnvironmentVariable("EVERYWHERE_TEST_FOLDER", QDir::homePath())) + QStringLiteral("/etp-test-XXXXXX"));
    const QString root = place.path(), p = QFileInfo(root).fileName();
    for (const auto &[name, size] : QList<QPair<QString, int>>{{p + QStringLiteral("-alpha.txt"), 10}, {p + QStringLiteral("-beta.txt"), 20}}) {
        QFile file(root + QLatin1Char('/') + name);
        if (file.open(QIODevice::WriteOnly)) file.write(QByteArray(size, 'x'));
    }
    QDir(root).mkdir(p + QStringLiteral("-sub"));
    QAction *connectAction = nullptr, *disconnectAction = nullptr;
    for (QAction *action : window.findChildren<QAction *>()) {
        if (action->text() == QLatin1String("&Connect to ETP Server...")) connectAction = action;
        if (action->text() == QLatin1String("&Disconnect from ETP Server")) disconnectAction = action;
    }
    if (!connectAction || !disconnectAction) {
        check(false, "the window's ETP client connects to Everywhere's ETP server");
        return;
    }
    // Fills the Connect to ETP Server form as a user would and waits for the answer.
    auto connectWith = [&](const QString &password, QString *error) {
        QTimer::singleShot(0, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog || dialog->objectName() != QLatin1String("connectEtpDialog")) return;
            dialog->findChild<QLineEdit *>(QStringLiteral("etpHost"))->setText(QStringLiteral("127.0.0.1"));
            dialog->findChild<QSpinBox *>(QStringLiteral("etpPort"))->setValue(port);
            dialog->findChild<QLineEdit *>(QStringLiteral("etpUser"))->setText(QStringLiteral("etp-test"));
            dialog->findChild<QLineEdit *>(QStringLiteral("etpPassword"))->setText(password);
            dialog->accept();
        });
        bool ok = false;
        QEventLoop loop;
        const auto c = QObject::connect(model, &ResultModel::remoteChanged, &loop, [&](bool done, const QString &why, const QString &) {
            ok = done;
            *error = why;
            loop.quit();
        });
        QTimer::singleShot(20000, &loop, &QEventLoop::quit);
        connectAction->trigger();
        loop.exec();
        QObject::disconnect(c);
        QCoreApplication::processEvents();
        return ok;
    };
    QString error;
    const bool refused = !connectWith(QStringLiteral("wrong"), &error);
    if (!refused || model->isRemote()) std::printf("  ETP with a wrong password: %s\n", qPrintable(error));
    check(refused && !model->isRemote() && !error.isEmpty(), "the window's ETP client is refused by Everywhere's ETP server with a wrong password");
    const bool connected = connectWith(QStringLiteral("etp-test"), &error);
    if (!connected) std::printf("  ETP connection: %s\n", qPrintable(error));
    check(connected && model->isRemote() && disconnectAction->isEnabled(), "the window's ETP client connects to Everywhere's ETP server");
    if (!connected) return;
    // What the server finds in the folder, as the window shows it: names, sizes, a folder, FTP links to the files.
    struct Seen { QString name; quint64 size = 0; bool folder = false; QUrl url; };
    QList<Seen> seen;
    for (int i = 0; i < 300 && seen.size() != 3; ++i) {  // until the backend has the folder
        if (i) QThread::msleep(100);
        window.setQuery(QLatin1Char('"') + p + QStringLiteral("-\""));
        settle([&] { window.runSearch(); });
        seen.clear();
        for (int row = 0; row < model->rowCount(); ++row) {
            const ev::Row *r = model->waitForRow(row);
            if (!r) continue;
            const QUrl url = QUrl::fromEncoded(r->path);
            seen.append({url.fileName(), r->size, r->isDir(), url});
        }
    }
    QStringList shown;
    for (const Seen &s : seen) shown << QStringLiteral("%1 %2 %3 %4").arg(s.name).arg(s.size).arg(s.folder).arg(s.url.toString());
    const auto find = [&](const QString &suffix) {
        for (const Seen &s : seen) if (s.name == p + suffix) return s;
        return Seen{};
    };
    const Seen alpha = find(QStringLiteral("-alpha.txt")), beta = find(QStringLiteral("-beta.txt")), sub = find(QStringLiteral("-sub"));
    const bool found = seen.size() == 3 && alpha.size == 10 && !alpha.folder && beta.size == 20 && sub.folder;
    // The link names the server, its port and the file's own path there (C:/Users/... for C:\Users\...).
    const QString folder = QDir::fromNativeSeparators(root);
    const bool linked = alpha.url.scheme() == QLatin1String("ftp") && alpha.url.host() == QLatin1String("127.0.0.1") && alpha.url.port() == port &&
                        alpha.url.path().compare(QLatin1Char('/') + folder + QLatin1Char('/') + alpha.name, Qt::CaseInsensitive) == 0;
    if (!found || !linked) std::printf("  ETP results: %s\n", qPrintable(shown.join(QStringLiteral(" | "))));
    check(found, "the window searches Everywhere's ETP server: names, sizes and a folder");
    check(linked, "ETP results link to the server's own path for each file");
    // Sorted by size both ways, each asked of the server: the largest file first in one only.
    auto topSize = [&] {
        const ev::Row *r = model->rowCount() == 3 ? model->waitForRow(0) : nullptr;
        return r ? qint64(r->size) : qint64(-1);
    };
    settle([&] { window.sortBy(ResultModel::Size); });
    settle([&] { window.setSortOrder(Qt::DescendingOrder); });
    const qint64 firstOrder = topSize();
    settle([&] { window.setSortOrder(Qt::AscendingOrder); });
    const qint64 secondOrder = topSize();
    const bool sorted = firstOrder >= 0 && secondOrder >= 0 && (firstOrder == 20) != (secondOrder == 20);
    if (!sorted) std::printf("  ETP sorted by size, first row: %lld then %lld\n", static_cast<long long>(firstOrder), static_cast<long long>(secondOrder));
    check(sorted, "sorting by size asks Everywhere's ETP server for both orders");
    bool back = false;
    {
        QEventLoop loop;
        const auto c = QObject::connect(model, &ResultModel::remoteChanged, &loop, [&](bool, const QString &, const QString &) { loop.quit(); });
        QTimer::singleShot(10000, &loop, &QEventLoop::quit);
        disconnectAction->trigger();
        loop.exec();
        QObject::disconnect(c);
        back = !model->isRemote();
    }
    check(back, "Disconnect from ETP Server returns the window to its own index");
    // The same connection from the command line: -connect user:password@host:port, with FTP links.
    {
        QCommandLineParser parser;
        parser.setSingleDashWordOptionMode(QCommandLineParser::ParseAsLongOptions);
        parser.addOptions(CommandLine::options());
        parser.parse({QStringLiteral("everywhere"), QStringLiteral("-connect"), QStringLiteral("etp-test:etp-test@127.0.0.1:%1").arg(port), QStringLiteral("-ftp-links")});
        const CommandLine request = CommandLine::fromParser(parser);
        bool ok = false;
        QString why;
        QEventLoop loop;
        const auto c = QObject::connect(model, &ResultModel::remoteChanged, &loop, [&](bool done, const QString &error, const QString &) {
            ok = done;
            why = error;
            loop.quit();
        });
        QTimer::singleShot(20000, &loop, &QEventLoop::quit);
        window.applyCommandLine(request);
        loop.exec();
        QObject::disconnect(c);
        if (!ok) std::printf("  -connect: %s\n", qPrintable(why));
        check(ok && model->isRemote() && model->remoteSettings().host == QStringLiteral("127.0.0.1") && model->remoteSettings().port == port &&
                  model->remoteSettings().user == QStringLiteral("etp-test"),
              "-connect connects to the ETP server with its user name, password and port");
        window.setQuery(QLatin1Char('"') + p + QStringLiteral("-alpha\""));
        settle([&] { window.runSearch(); });
        const ev::Row *r = model->rowCount() == 1 ? model->waitForRow(0) : nullptr;
        check(r && QUrl::fromEncoded(r->path).scheme() == QLatin1String("ftp"), "-ftp-links: the results are FTP links");
        QEventLoop off;
        const auto d = QObject::connect(model, &ResultModel::remoteChanged, &off, [&](bool, const QString &, const QString &) { off.quit(); });
        QTimer::singleShot(10000, &off, &QEventLoop::quit);
        disconnectAction->trigger();
        off.exec();
        QObject::disconnect(d);
    }
    window.setQuery(QString());
    settle([&] { window.runSearch(); });
}

// Switches that act on the program itself, checked on copies of it started with settings, data and an instance name of
// their own (on Windows, where settings follow %APPDATA%).
void section64(WindowTestContext &ctx) {
    [[maybe_unused]] const auto &check = ctx.check;
    const QString exe = QCoreApplication::applicationFilePath();
    QTemporaryDir home;
    const QString roaming = home.filePath(QStringLiteral("Roaming")), local = home.filePath(QStringLiteral("Local"));
    QDir().mkpath(roaming);
    QDir().mkpath(local);
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("APPDATA"), QDir::toNativeSeparators(roaming));
    env.insert(QStringLiteral("LOCALAPPDATA"), QDir::toNativeSeparators(local));
#ifdef Q_OS_WIN
    const QString ini = roaming + QStringLiteral("/Everywhere/Everywhere.ini");
#else
    // The copies' settings: $XDG_CONFIG_HOME/Everywhere/Everywhere.conf, never the user's own.
    env.insert(QStringLiteral("XDG_CONFIG_HOME"), roaming);
    const QString ini = roaming + QStringLiteral("/Everywhere/Everywhere.conf");
#endif
    env.insert(QStringLiteral("QT_COMMAND_LINE_PARSER_NO_GUI_MESSAGE_BOXES"), QStringLiteral("1"));
    env.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("offscreen"));
    env.remove(QStringLiteral("QT_SCALE_FACTOR"));
    const QString name = QStringLiteral("everywhere-wt-%1").arg(QCoreApplication::applicationPid());
    auto run = [&](const QStringList &args, int ms, QString *output = nullptr) {
        QProcess p;
        p.setProcessEnvironment(env);
        p.setWorkingDirectory(home.path());
        p.setProcessChannelMode(QProcess::MergedChannels);
        p.start(exe, args);
        if (!p.waitForFinished(ms)) {
            p.kill();
            p.waitForFinished(5000);
            return -2;
        }
        if (output) *output = QString::fromLocal8Bit(p.readAll());
        return p.exitStatus() == QProcess::NormalExit ? p.exitCode() : -1;
    };
    auto running = [&] {
        QLocalSocket probe;
        probe.connectToServer(SingleInstance::address(name));
        return probe.waitForConnected(300);
    };
    const int nothing = run({QStringLiteral("-instance"), name, QStringLiteral("-no-first-instance")}, 30000);
    check(nothing == 0 && !running(), "-no-first-instance does nothing when the program is not running");
    check(run({QStringLiteral("-instance"), name, QStringLiteral("-exit")}, 30000) == 0 && !running(), "-exit opens no window when the program is not running");
    QProcess first;
    first.setProcessEnvironment(env);
    first.start(exe, {QStringLiteral("-instance"), name});
    first.waitForStarted();  // on Linux the state stays Starting until this (or the event loop) sees it start
    for (int i = 0; i < 150 && !running(); ++i) QThread::msleep(200);
    const bool up = running();
    check(up, "-instance starts the program under a name of its own");
#ifndef Q_OS_WIN
    const QFile::Permissions others = QFile::ReadGroup | QFile::WriteGroup | QFile::ExeGroup | QFile::ReadOther | QFile::WriteOther | QFile::ExeOther;
    const QFileInfo settings(roaming + QStringLiteral("/Everywhere"));
    check(up && settings.isDir() && !(settings.permissions() & others), "the folder of the settings is closed to other accounts");
#endif
    const int again = run({QStringLiteral("-instance"), name, QStringLiteral("-first-instance")}, 30000);
    check(up && again == 0 && first.state() == QProcess::Running && running(), "-first-instance starts no second copy when it is running");
    const int exited = run({QStringLiteral("-instance"), name, QStringLiteral("-exit"), QStringLiteral("-wait")}, 60000);
    const bool goneWhenReturned = !running();
    const bool ended = first.state() == QProcess::NotRunning || first.waitForFinished(15000);
    if (exited != 0 || !goneWhenReturned || !ended) std::printf("  -exit -wait: exit code %d, gone when it returned %d, ended %d\n", exited, goneWhenReturned, ended);
    check(up && exited == 0 && goneWhenReturned && ended, "-exit closes the running program and -wait returns once it is gone");
    if (first.state() != QProcess::NotRunning) {
        first.kill();
        first.waitForFinished(5000);
    }
    {
        // -restart: the running copy ends and a new one answers under the same name.
        QProcess before;
        before.setProcessEnvironment(env);
        before.start(exe, {QStringLiteral("-instance"), name});
        before.waitForStarted();
        for (int i = 0; i < 150 && !running(); ++i) QThread::msleep(200);
        const bool started = running();
        const int asked = run({QStringLiteral("-instance"), name, QStringLiteral("-restart")}, 30000);
        const bool ended = before.waitForFinished(30000);
        bool back = false;
        for (int i = 0; i < 150 && !(back = running()); ++i) QThread::msleep(200);
        if (!started || asked != 0 || !ended || !back) std::printf("  -restart: started %d, exit %d, ended %d, back %d\n", started, asked, ended, back);
        check(started && asked == 0 && ended && back, "-restart ends the running program and starts it again");
        if (back) run({QStringLiteral("-instance"), name, QStringLiteral("-exit"), QStringLiteral("-wait")}, 60000);
        if (before.state() != QProcess::NotRunning) {
            before.kill();
            before.waitForFinished(5000);
        }
    }
    // The command line help, under each of its names.
    for (const QString &help : {QStringLiteral("-help"), QStringLiteral("-h"), QStringLiteral("-question-mark")}) {
        QString text;
        const int code = run({help}, 30000, &text);
        if (code != 0 || !text.contains(QLatin1String("first-instance"))) std::printf("  %s: exit %d, %s\n", qPrintable(help), code, qPrintable(text.left(200)));
        check(code == 0 && text.contains(QLatin1String("first-instance")) && text.contains(QLatin1String("search")),
              qPrintable(help + QStringLiteral(" shows the command line help")));
    }
    // -language for this run only: the menus in German, the setting unchanged.
    if (!I18n::catalogs().contains(QStringLiteral("de_DE"))) {
        std::printf("  (no German catalog beside the program: -language was not checked)\n");
    } else {
        // The menus as written out, English and with the German catalog (which translates some of their entries).
        auto lines = [](const QString &file) {
            QFile in(file);
            return in.open(QIODevice::ReadOnly) ? QString::fromUtf8(in.readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts) : QStringList();
        };
        const QString plain = home.filePath(QStringLiteral("menus-en.json")), german = home.filePath(QStringLiteral("menus-de.json"));
        run({QStringLiteral("-dump-menus"), plain}, 60000);
        run({QStringLiteral("-language"), QStringLiteral("de_DE"), QStringLiteral("-dump-menus"), german}, 60000);
        const QStringList en = lines(plain), de = lines(german);
        QString changed;
        for (int i = 0; i < qMin(en.size(), de.size()) && changed.isEmpty(); ++i)
            if (en[i] != de[i]) changed = QStringLiteral("%1 -> %2").arg(en[i], de[i]);
        const QString saved = QSettings(ini, QSettings::IniFormat).value(QStringLiteral("options/language")).toString();
        std::printf("  -language: %lld menu entries, first translated: %s\n", static_cast<long long>(de.size()), qPrintable(changed));
        check(!en.isEmpty() && en.size() == de.size() && !changed.isEmpty() && saved != QLatin1String("de_DE"), "-language shows the program in that language for this run only");
    }
    // -zoom: the Options dialog drawn at 150 percent is half as large again. (The picture's name is relative: the
    // switch reads FILE:PAGE, so a drive letter's colon would be taken for the page.)
    run({QStringLiteral("--screenshot-options"), QStringLiteral("options-100.png")}, 60000);
    run({QStringLiteral("-zoom"), QStringLiteral("150"), QStringLiteral("--screenshot-options"), QStringLiteral("options-150.png")}, 60000);
    const QImage normal(home.filePath(QStringLiteral("options-100.png"))), zoomed(home.filePath(QStringLiteral("options-150.png")));
    const double ratio = normal.isNull() || zoomed.isNull() ? 0 : double(zoomed.width()) / normal.width();
    if (ratio < 1.4 || ratio > 1.6) std::printf("  -zoom: %dx%d at 100, %dx%d at 150\n", normal.width(), normal.height(), zoomed.width(), zoomed.height());
    check(ratio > 1.4 && ratio < 1.6, "-zoom sets the UI scale for this run");
    // What Options saved applies at the next start: the scale, the language, and a window of its own for each launch.
    auto save = [&](const QString &key, const QVariant &value) {
        QSettings saved(ini, QSettings::IniFormat);
        if (value.isValid()) saved.setValue(key, value);
        else saved.remove(key);
        saved.sync();
    };
    save(QStringLiteral("options/uiScalePercent"), 150);
    run({QStringLiteral("--screenshot-options"), QStringLiteral("options-saved-150.png")}, 60000);
    save(QStringLiteral("options/uiScalePercent"), QVariant());
    const QImage scaled(home.filePath(QStringLiteral("options-saved-150.png")));
    const double savedRatio = normal.isNull() || scaled.isNull() ? 0 : double(scaled.width()) / normal.width();
    if (savedRatio < 1.4 || savedRatio > 1.6) std::printf("  saved scale: %dx%d at 100, %dx%d at 150\n", normal.width(), normal.height(), scaled.width(), scaled.height());
    check(savedRatio > 1.4 && savedRatio < 1.6, "the scale chosen in Options sizes the program from its next start");
    if (I18n::catalogs().contains(QStringLiteral("de_DE"))) {
        auto text = [](const QString &file) {
            QFile in(file);
            return in.open(QIODevice::ReadOnly) ? in.readAll() : QByteArray();
        };
        save(QStringLiteral("options/language"), QStringLiteral("de_DE"));
        run({QStringLiteral("-dump-menus"), QStringLiteral("menus-saved.json")}, 60000);
        save(QStringLiteral("options/language"), QVariant());
        const QByteArray asked = text(home.filePath(QStringLiteral("menus-de.json"))), saved = text(home.filePath(QStringLiteral("menus-saved.json")));
        check(!saved.isEmpty() && saved == asked && saved != text(home.filePath(QStringLiteral("menus-en.json"))), "the language chosen in Options is the program's from its next start");
    }
    {
        SingleInstance listener;
        const QString listening = name + QStringLiteral("-run");
        QList<CommandLine> got;
        QObject::connect(&listener, &SingleInstance::received, [&](const CommandLine &r) { got << r; });
        const bool listens = listener.listen(listening);
        // A second launch hands its request to the one running (here, the listener) and says whether it wants a window.
        auto launch = [&](bool newWindow) {
            save(QStringLiteral("options/newWindowOnRun"), newWindow);
            const qsizetype before = got.size();
            QProcess p;
            p.setProcessEnvironment(env);
            p.setWorkingDirectory(home.path());
            QEventLoop loop;
            QObject::connect(&p, &QProcess::finished, &loop, &QEventLoop::quit);
            QTimer::singleShot(60000, &loop, &QEventLoop::quit);
            p.start(exe, {QStringLiteral("-instance"), listening, QStringLiteral("-search"), QStringLiteral("abc")});
            loop.exec();
            if (p.state() != QProcess::NotRunning) {
                p.kill();
                p.waitForFinished(5000);
            }
            for (int i = 0; i < 600 && got.size() == before; ++i) {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
                QThread::msleep(50);
            }
            return got.size() == before ? -1 : int(got.last().actions.contains(QStringLiteral("new-window")));
        };
        const int plain = launch(false), own = launch(true);
        save(QStringLiteral("options/newWindowOnRun"), QVariant());
        if (plain != 0 || own != 1) std::printf("  new window when running: listening %d, without %d, with %d\n", listens, plain, own);
        check(listens && plain == 0 && own == 1, "with Create a new window when running, a launch asks the running program for a window of its own");
    }
}

#ifdef Q_OS_WIN
// Everything 1.5's version 3 SDK against Everywhere's pipe: sdk3_check (tools/sdk3, built from the SDK's own C source)
// is run on a folder of its own and what it prints is compared with what Everything 1.5.0.1404a printed for the same
// folder. Needs EVERYWHERE_SDK3_CHECK, the program.
static void pipeChecks(WindowTestContext &ctx, EverythingIpc &ipc, const QString &instance) {
    const auto &check = ctx.check;
    check(ipc.pipeRunning(), "Everywhere serves Everything's version 3 pipe under the instance name");
    const QString program = qEnvironmentVariable("EVERYWHERE_SDK3_CHECK");
    if (program.isEmpty() || !QFile::exists(program)) {
        std::printf("  (no sdk3_check: build it with tools/sdk3/build.ps1 and set EVERYWHERE_SDK3_CHECK; the pipe was not checked)\n");
        return;
    }
    QTemporaryDir place(QDir::fromNativeSeparators(qEnvironmentVariable("EVERYWHERE_TEST_FOLDER", QDir::homePath())) + QStringLiteral("/sdk3-test-XXXXXX"));
    const QString root = place.path();
    for (const auto &[name, size] : QList<QPair<QString, int>>{{QStringLiteral("sdk3-alpha.txt"), 10}, {QStringLiteral("sdk3-beta.dat"), 2000}}) {
        QFile file(root + QLatin1Char('/') + name);
        if (file.open(QIODevice::WriteOnly)) file.write(QByteArray(size, 'x'));
    }
    QDir(root).mkdir(QStringLiteral("sdk3-sub"));
    bool settled = false;
    for (int tries = 0; tries < 300 && !settled; ++tries) {
        ev::Client probe(ctx.socket);
        ev::Results page;
        QString probeError;
        if (probe.search(QStringLiteral("\"%1\" sdk3").arg(QDir::toNativeSeparators(root) + QLatin1Char('\\')), ev::Fresh, 0, 0, 0, 10, &page, &probeError) &&
            page.total == 3) {
            int sized = 0;
            for (const ev::Row &row : page.rows) sized += (row.name().endsWith("-alpha.txt") && row.size == 10) + (row.name().endsWith("-beta.dat") && row.size == 2000);
            settled = sized == 2;
        }
        if (!settled) { QEventLoop pause; QTimer::singleShot(100, &pause, &QEventLoop::quit); pause.exec(); }
    }
    if (!settled) std::printf("  sdk3: the backend did not list the test files with their sizes within 30 s\n");
    // The pipe is served on a thread of its own, so the client may block this one.
    QProcess process;
    process.start(program, {instance, QDir::toNativeSeparators(root), QStringLiteral("write")});
    const bool finished = process.waitForFinished(120000);
    check(finished && process.exitCode() == 0, "sdk3_check connects to Everywhere's pipe and finishes");
    QMap<QString, QString> got;
    const QString printed = QString::fromUtf8(process.readAllStandardOutput());
    if (qEnvironmentVariableIsSet("EVERYWHERE_SDK3_PRINT")) std::printf("%s\n", qPrintable(printed));
    for (const QString &line : printed.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
        const qsizetype colon = line.indexOf(QLatin1String(": "));
        got.insert(colon < 0 ? line.trimmed() : line.left(colon), colon < 0 ? QString() : line.mid(colon + 2).trimmed());
    }
    const QString folder = QDir::toNativeSeparators(root);
    // What Everything 1.5.0.1404a printed for a folder like this one (target/tmp/sdk3-everything.txt when it was made).
    const QList<QPair<QString, QString>> expected = {
        {"ipc version", "1"}, {"major", "1"}, {"db loaded", "1"},
        {"find name", "0"}, {"find Name", "0"}, {"find size", "2"}, {"find date-modified", "5"}, {"find Date Modified", "5"}, {"find path", "1"},
        {"find full-path", "240"}, {"find ext", "3"}, {"find extension", "3"}, {"find attributes", "8"}, {"find run-count", "10"},
        {"find width", "13"}, {"find abc", "4294967295"},
        {"property 0 name", "Name"}, {"property 0 type", "3"}, {"property 0 width", "256"}, {"property 2 name", "Size"}, {"property 2 type", "2"},
        {"property 2 right-aligned", "1"}, {"property 2 sort-descending", "1"}, {"property 2 width", "96"}, {"property 5 name", "Date Modified"},
        {"property 5 sort-descending", "1"}, {"property 10 name", "Run Count"}, {"property 13 name", "Width"}, {"property 13 type", "1"},
        {"property 240 name", "Full Path"}, {"property 240 canonical", "Full Path"},
        {"indexed size", "1"}, {"fast sort name", "1"},
        {"by name count", "3"}, {"by name folders", "1"}, {"by name total size", "2010"}, {"by name viewport", "3"},
        {"by name value type 0", "10"}, {"by name value type 1", "14"}, {"by name value type 2", "5"}, {"by name value type 8", "3"}, {"by name value type 240", "15"},
        {"by name 0 folder", "1"}, {"by name 0 name", "sdk3-sub"}, {"by name 0 path", folder}, {"by name 0 full path", folder + "\\sdk3-sub"},
        {"by name 0 extension", ""}, {"by name 0 attributes", "16"}, {"by name 0 highlighted name", "*sdk3*-sub"},
        {"by name 1 name", "sdk3-alpha.txt"}, {"by name 1 extension", "txt"}, {"by name 1 size", "10"}, {"by name 1 formatted size", "10"},
        {"by name 1 run count", "0"}, {"by name 1 highlighted name", "*sdk3*-alpha.txt"},
        {"by name 2 name", "sdk3-beta.dat"}, {"by name 2 size", "2000"}, {"by name 2 formatted size", "2,000"},
        {"by size 0 name", "sdk3-beta.dat"}, {"by size 1 name", "sdk3-alpha.txt"}, {"by size 2 name", "sdk3-sub"}, {"by size 2 folder", "1"},
        {"second count", "3"}, {"second viewport", "1"}, {"second 0 name", "sdk3-alpha.txt"},
        {"folder size", "2010"}, {"missing attributes", "4294967295"}, {"run count", "0"},
        {"set run count", "1"}, {"run count after set", "5"}, {"inc run count", "6"},
        {"find sdk3-sub attributes", "16"}, {"find sdk3-alpha.txt size", "10"}, {"find sdk3-beta.dat size", "2000"},
        {"result list change", "0"}, {"journal info", "1"}};
    int wrong = 0;
    for (const auto &[key, value] : expected) {
        if (got.value(key, QStringLiteral("<missing>")) == value) continue;
        ++wrong;
        std::printf("  sdk3 %s: %s, Everything gives %s\n", qPrintable(key), qPrintable(got.value(key, QStringLiteral("<missing>"))), qPrintable(value));
    }
    check(wrong == 0, "Everything 1.5's version 3 SDK gets Everything's answers from Everywhere's pipe: versions, properties, searches, sorts, pages, sizes, run counts, find-first");

    // READ_JOURNAL (#23): a file made, then renamed, read back as Everything 1.5.0.1404a sends them (sdk3_check journal
    // against it gave type 6 with the item as the old path and name, then type 8 with the new name, both with size 5).
    // Everywhere's folder watch also logs the writes after the create as modifies (type 10), where Everything's journal
    // does not; and its journal keeps no sizes, so a size is read when the change is sent: a file already renamed by
    // then has an unknown size (UINT64_MAX) in its create.
    QProcess reader;
    reader.start(program, {instance, folder, QStringLiteral("journal")});
    const bool read = reader.waitForFinished(60000);
    const QString journalPrinted = QString::fromUtf8(reader.readAllStandardOutput());
    QMap<QString, QString> changes;
    for (const QString &line : journalPrinted.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
        const qsizetype colon = line.indexOf(QLatin1String(": "));
        if (colon > 0) changes.insert(line.left(colon), line.mid(colon + 2).trimmed());
    }
    const QString made = changes.value(QStringLiteral("change 0 old name"));
    const int count = changes.value(QStringLiteral("journal changes")).toInt();
    const QString last = QStringLiteral("change %1 ").arg(count - 1);
    QStringList between;
    for (int i = 1; i < count - 1; ++i) between << changes.value(QStringLiteral("change %1 type").arg(i));
    const bool journalOk = read && reader.exitCode() == 0 && count >= 2 && changes.value(QStringLiteral("change 0 type")) == QStringLiteral("6") &&
                           changes.value(QStringLiteral("change 0 old path")).compare(folder, Qt::CaseInsensitive) == 0 && made.startsWith(QStringLiteral("sdk3-journal-")) &&
                           (changes.value(QStringLiteral("change 0 size")) == QStringLiteral("5") || changes.value(QStringLiteral("change 0 size")) == QStringLiteral("18446744073709551615")) &&
                           changes.value(QStringLiteral("change 0 has id")) == QStringLiteral("1") &&
                           changes.value(last + QStringLiteral("type")) == QStringLiteral("8") && changes.value(last + QStringLiteral("old name")) == made &&
                           changes.value(last + QStringLiteral("new name")) == QString(made).replace(QStringLiteral(".txt"), QStringLiteral("-renamed.txt")) &&
                           changes.value(last + QStringLiteral("size")) == QStringLiteral("5") && changes.value(last + QStringLiteral("has time")) == QStringLiteral("1") &&
                           !between.contains(QStringLiteral("6")) && !between.contains(QStringLiteral("8"));
    if (!journalOk) std::printf("  sdk3 journal (exit %d):\n%s\n", reader.exitCode(), qPrintable(journalPrinted));
    check(journalOk, "READ_JOURNAL streams a file made and then renamed as Everything does: a create with its path, name and size, then a rename with the new name");

    // Run sdk3_check in a mode and read what it printed as key: value pairs.
    auto runMode = [&](const QString &mode, QString *printed) {
        QProcess p;
        p.start(program, {instance, folder, mode});
        const bool done = p.waitForFinished(60000);
        *printed = QString::fromUtf8(p.readAllStandardOutput());
        QMap<QString, QString> pairs;
        for (const QString &line : printed->split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
            const qsizetype colon = line.lastIndexOf(QLatin1String(": "));
            if (colon > 0) pairs.insert(line.left(colon), line.mid(colon + 2).trimmed());
        }
        if (!done || p.exitCode() != 0) pairs.insert(QStringLiteral("failed"), QStringLiteral("1"));
        return pairs;
    };
    // Windows Property System properties (#23): found by canonical name, as Everything finds them (its ids for them
    // change between sessions), described as property-system properties, and given in searches.
    // The file the journal check deleted is not to be among the files: its size is asked of the disk.
    for (int tries = 0; tries < 300; ++tries) {
        ev::Client probe(ctx.socket);
        ev::Results page;
        QString probeError;
        if (probe.search(QStringLiteral("\"%1\" sdk3 file:").arg(folder + QLatin1Char('\\')), ev::Fresh, 0, 0, 0, 10, &page, &probeError) && page.total == 2) break;
        QEventLoop pause;
        QTimer::singleShot(100, &pause, &QEventLoop::quit);
        pause.exec();
    }
    QString propsPrinted;
    const auto props = runMode(QStringLiteral("props"), &propsPrinted);
    const bool propsOk = !props.contains(QStringLiteral("failed")) && props.value(QStringLiteral("system size found")) == QStringLiteral("1") &&
                         props.value(QStringLiteral("same id with prefix")) == QStringLiteral("1") &&
                         props.value(QStringLiteral("system size canonical")) == QStringLiteral("Property-system:System.Size") &&
                         props.value(QStringLiteral("system size type")) == QStringLiteral("7") &&
                         props.value(QStringLiteral("System.Size values match the sizes")) == QStringLiteral("1");
    if (!propsOk) std::printf("  sdk3 props:\n%s\n", qPrintable(propsPrinted));
    check(propsOk, "the version 3 pipe finds Windows Property System properties by name (System.Size) and gives their values in searches");
    // More rows than one request to the service may name (#404).
    {
        QTemporaryDir many(QDir::fromNativeSeparators(qEnvironmentVariable("EVERYWHERE_TEST_FOLDER", QDir::homePath())) + QStringLiteral("/sdk3-pages-XXXXXX"));
        const auto file = [&](int i) { return many.path() + QStringLiteral("/sdk3many-%1.dat").arg(i, 3, 10, QLatin1Char('0')); };
        for (int i = 0; i < 300; ++i) {
            QFile made(file(i));
            if (made.open(QIODevice::WriteOnly)) made.write(QByteArray(i + 1, 'x'));
        }
        const QString native = QDir::toNativeSeparators(many.path());
        for (int tries = 0; tries < 300; ++tries) {
            ev::Client probe(ctx.socket);
            ev::Results page;
            QString probeError;
            if (probe.search(QStringLiteral("\"%1\" sdk3many file: size:>0").arg(native + QLatin1Char('\\')), ev::Fresh, 0, 0, 0, 10, &page, &probeError) && page.total == 300) break;
            QEventLoop pause;
            QTimer::singleShot(100, &pause, &QEventLoop::quit);
            pause.exec();
        }
        QString runError;
        const bool counted = ev::Client::setRunCount(ctx.socket, QDir::toNativeSeparators(file(5)).toUtf8(), 2, &runError) &&
                             ev::Client::setRunCount(ctx.socket, QDir::toNativeSeparators(file(290)).toUtf8(), 7, &runError);
        QProcess reader;
        reader.start(program, {instance, native, QStringLiteral("many")});
        const bool done = reader.waitForFinished(60000);
        const QString told = QString::fromUtf8(reader.readAllStandardOutput()).remove(QLatin1Char('\r'));
        const bool right = told == QStringLiteral("many: count: 300\nmany: runs of 5: 2\nmany: runs of 290: 7\nmany: right sizes: 300\nmany: right properties: 300\n");
        if (!counted || !right) std::printf("  sdk3 many (%s):\n%s\n", qPrintable(runError), qPrintable(told));
        check(done && counted && right, "the version 3 pipe gives run counts and Windows properties past row 256, each for its file");
    }
    // The result list's change: asked, then waited for, as a file appears in a searched folder.
    QString changePrinted;
    const auto change = runMode(QStringLiteral("change"), &changePrinted);
    const bool changeOk = !change.contains(QStringLiteral("failed")) && change.value(QStringLiteral("change: unchanged at first")) == QStringLiteral("1") &&
                          change.value(QStringLiteral("change: asked after a file was made")) == QStringLiteral("1") &&
                          change.value(QStringLiteral("change: count now")) == QStringLiteral("1") &&
                          change.value(QStringLiteral("change: waited for the next file")) == QStringLiteral("1 (after it was made)");
    if (!changeOk) std::printf("  sdk3 change:\n%s\n", qPrintable(changePrinted));
    check(changeOk, "the version 3 pipe says when a client's result list changed, asked or waited for");
}
#endif

// Everything's SDK against Everywhere: Everywhere answers Everything's IPC under an instance name of its own, on the
// test's backend, and sdk_check (tools/sdk, built from the SDK's own C source, its window lookup pointed at that name so
// a running Everything is left alone) calls every SDK function; each line it prints is a check here. Needs
// EVERYWHERE_SDK_CHECK, the program.
void section65(WindowTestContext &ctx) {
    [[maybe_unused]] const auto &check = ctx.check;
#ifndef Q_OS_WIN
    std::printf("  (Everything's SDK is checked on Windows)\n");
#else
    const QString program = qEnvironmentVariable("EVERYWHERE_SDK_CHECK");
    if (program.isEmpty() || !QFile::exists(program)) {
        std::printf("  (no sdk_check: build it with tools/sdk/build.ps1 and set EVERYWHERE_SDK_CHECK; the SDK was not checked)\n");
        return;
    }
    QString instance = QStringLiteral("everywhere-sdk-%1").arg(QCoreApplication::applicationPid());
    EverythingIpc ipc(ctx.socket);
    bool exitAsked = false;
    QObject::connect(&ipc, &EverythingIpc::exitRequested, [&] { exitAsked = true; });
    QString error;
    const bool started = ipc.start(instance, &error);
    check(started, "Everywhere answers Everything's IPC under an instance name");
    if (!started) {
        std::printf("  IPC: %s\n", qPrintable(error));
        return;
    }
    QTemporaryDir place(QDir::fromNativeSeparators(qEnvironmentVariable("EVERYWHERE_TEST_FOLDER", QDir::homePath())) + QStringLiteral("/sdk-test-XXXXXX"));
    const QString root = place.path(), p = QFileInfo(root).fileName();
    for (const auto &[name, size] : QList<QPair<QString, int>>{{p + QStringLiteral("-alpha.txt"), 10}, {p + QStringLiteral("-beta.dat"), 20}}) {
        QFile file(root + QLatin1Char('/') + name);
        if (file.open(QIODevice::WriteOnly)) file.write(QByteArray(size, 'x'));
    }
    QDir(root).mkdir(p + QStringLiteral("-sub"));
    // A new file can be listed before its size is (made, then written): sdk_check starts once the backend has both, as
    // its sort and field checks need them. On a busy whole drive that takes a moment.
    bool settled = false;
    for (int tries = 0; tries < 300 && !settled; ++tries) {
        ev::Client probe(ctx.socket);
        ev::Results page;
        QString probeError;
        if (probe.search(p, ev::Fresh, 0, 0, 0, 10, &page, &probeError) && page.total == 4) {  // the folder itself, both files and -sub
            int sized = 0;
            for (const ev::Row &row : page.rows) sized += (row.name().endsWith("-alpha.txt") && row.size == 10) + (row.name().endsWith("-beta.dat") && row.size == 20);
            settled = sized == 2;
        }
        if (!settled) { QEventLoop pause; QTimer::singleShot(100, &pause, &QEventLoop::quit); pause.exec(); }
    }
    if (!settled) std::printf("  sdk: the backend did not list the test files with their sizes within 30 s\n");
    // The program sends its calls to a window of this thread: the event loop runs while it does.
    auto run = [&](const QStringList &args) {
        QProcess process;
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert(QStringLiteral("EVERYWHERE_SDK_INSTANCE"), instance);
        process.setProcessEnvironment(env);
        QEventLoop loop;
        QObject::connect(&process, &QProcess::finished, &loop, &QEventLoop::quit);
        QTimer::singleShot(180000, &loop, &QEventLoop::quit);
        process.start(program, args);
        loop.exec();
        if (process.state() != QProcess::NotRunning) {
            process.kill();
            process.waitForFinished(5000);
            check(false, qPrintable(QStringLiteral("sdk_check %1 finished").arg(args.join(QLatin1Char(' ')))));
        }
        for (const QString &line : QString::fromLocal8Bit(process.readAllStandardOutput()).split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
            const QString text = line.trimmed();
            if (text.startsWith(QLatin1String("ok: "))) check(true, qPrintable(text.mid(4)));
            else if (text.startsWith(QLatin1String("FAIL: "))) check(false, qPrintable(text.mid(6)));
            else std::printf("  %s\n", qPrintable(text));
        }
        const QString errors = QString::fromLocal8Bit(process.readAllStandardError()).trimmed();
        if (!errors.isEmpty()) std::printf("  sdk_check: %s\n", qPrintable(errors));
    };
    run({QDir::toNativeSeparators(root), p});
    pipeChecks(ctx, ipc, instance);
    run({QStringLiteral("exit")});
    QCoreApplication::processEvents();
    check(exitAsked, "Everything_Exit reaches the program, which then exits as with -exit");
    ipc.stop();

    // A drive root is a volume result: a backend of its own whose index is a file list holding C:\ (its settings in a
    // temporary %LOCALAPPDATA%, so the user's are not touched), answered under a second instance name.
    QTemporaryDir local;
    QDir(local.path()).mkpath(QStringLiteral("Everywhere"));
    QDir(local.path()).mkpath(QStringLiteral("empty"));
    {
        QFile conf(local.path() + QStringLiteral("/Everywhere/everywhered.conf"));
        if (conf.open(QIODevice::WriteOnly))
            conf.write("file-list = " + QDir::toNativeSeparators(local.path() + QStringLiteral("/Everywhere/list.efu")).toUtf8() + "\n");
        QFile efu(local.path() + QStringLiteral("/Everywhere/list.efu"));
        if (efu.open(QIODevice::WriteOnly)) efu.write("Filename,Size,Date Modified,Date Created,Attributes\r\n\"C:\\\",0,0,0,16\r\n");
    }
    const QString volumeSocket = QStringLiteral("everywhere-sdk-volume-%1").arg(QCoreApplication::applicationPid());
    QProcess backend;
    QProcessEnvironment backendEnv = QProcessEnvironment::systemEnvironment();
    backendEnv.insert(QStringLiteral("LOCALAPPDATA"), QDir::toNativeSeparators(local.path()));
    backend.setProcessEnvironment(backendEnv);
    backend.start(QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("everywhered.exe")),
                  {QStringLiteral("--standalone"), volumeSocket, QDir::toNativeSeparators(local.path() + QStringLiteral("/empty"))});
    const bool ready = backend.waitForStarted(3000) && (backend.canReadLine() || backend.waitForReadyRead(10000)) && backend.readLine().trimmed() == "ready";
    if (!ready) std::printf("  volume backend: %s\n", qPrintable(QString::fromUtf8(backend.readAllStandardError()).trimmed()));
    EverythingIpc volumeIpc(volumeSocket);
    instance = QStringLiteral("everywhere-sdk-volume-%1").arg(QCoreApplication::applicationPid());
    if (ready && volumeIpc.start(instance, &error)) {
        run({QStringLiteral("volume")});
        volumeIpc.stop();
    } else {
        check(false, "Everything_IsVolumeResult is true for a drive root");
    }
    backend.closeWriteChannel();
    if (!backend.waitForFinished(3000)) backend.kill();
#endif
}