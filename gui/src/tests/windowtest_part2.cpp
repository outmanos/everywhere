#include "files.h"
#include "settingsfile.h"
#ifndef Q_OS_WIN
#include <unistd.h>
#endif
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
#include <QLocalServer>
#include <QLocalSocket>
#include <QMutex>
#include <QSemaphore>
#include <memory>
#include <QtEndian>
#include <QTimer>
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

void section19(WindowTestContext &ctx) {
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
        MainWindow again(socket);
        check(again.tabCount() == 2 && again.currentTab() == 1 && again.query() == QStringLiteral("ext:md") &&
                  again.tabText(0) == QStringLiteral("ext:rs"),
              "the tabs are restored");
    }
}

void section21(WindowTestContext &ctx) {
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
        {
        // The global hotkey: the key in the desktop's words, and the commands that tell it (not run here).
        check(Hotkey::desktopBinding(QStringLiteral("Ctrl+Alt+E")) == QStringLiteral("<Control><Alt>e") &&
                  Hotkey::desktopBinding(QStringLiteral("Meta+Shift+Space")) == QStringLiteral("<Shift><Super>space") &&
                  Hotkey::desktopBinding(QStringLiteral("Ctrl+Alt+F5")) == QStringLiteral("<Control><Alt>f5") &&
                  Hotkey::desktopBinding(QStringLiteral("Ctrl+A, Ctrl+B")).isEmpty() && Hotkey::desktopBinding(QString()).isEmpty(),
              "a key is written the way desktops write it");
        const QString cmd = QStringLiteral("/usr/local/bin/everywhere");
        const QString schema = QStringLiteral("org.gnome.settings-daemon.plugins.media-keys.custom-keybinding:/org/gnome/settings-daemon/plugins/media-keys/custom-keybindings/everywhere/");
        const auto gnome = Hotkey::registerSteps(QStringLiteral("gnome"), QStringLiteral("Ctrl+Alt+E"), cmd, QStringLiteral("@as []"));
        check(gnome.size() == 4 && gnome[1] == Hotkey::Step{QStringLiteral("gsettings"), {QStringLiteral("set"), schema, QStringLiteral("command"), cmd}} &&
                  gnome[2].arguments.last() == QStringLiteral("<Control><Alt>e") &&
                  gnome[3].arguments.last() == QStringLiteral("['/org/gnome/settings-daemon/plugins/media-keys/custom-keybindings/everywhere/']"),
              "GNOME is told with gsettings, as a custom shortcut");
        const auto kept = Hotkey::registerSteps(QStringLiteral("gnome"), QStringLiteral("Ctrl+Alt+E"), cmd, QStringLiteral("['/a/custom0/', '/b/']"));
        check(kept.size() == 4 && kept[3].arguments.last().startsWith(QStringLiteral("['/a/custom0/', '/b/', '/org/gnome")), "the shortcuts that were there stay");
        const auto again = Hotkey::registerSteps(QStringLiteral("gnome"), QStringLiteral("Ctrl+Alt+E"), cmd, QStringLiteral("['/org/gnome/settings-daemon/plugins/media-keys/custom-keybindings/everywhere/']"));
        check(again[3].arguments.last().count(QStringLiteral("everywhere/")) == 1, "registering twice does not list it twice");
        const auto second = Hotkey::registerSteps(QStringLiteral("gnome"), QStringLiteral("Ctrl+Alt+N"), cmd + QStringLiteral(" --new-window"), QStringLiteral("['/org/gnome/settings-daemon/plugins/media-keys/custom-keybindings/everywhere/']"), QStringLiteral("new-window"));
        check(second.size() == 4 && second[0].arguments.contains(QStringLiteral("Everywhere (new-window)")) && second[0].arguments[1].endsWith(QStringLiteral("/everywhere-new-window/")) &&
                  second[3].arguments.last().contains(QStringLiteral("/everywhere/")) && second[3].arguments.last().contains(QStringLiteral("/everywhere-new-window/")),
              "a second key gets a shortcut of its own beside the first");
        const auto xfce = Hotkey::registerSteps(QStringLiteral("xfce"), QStringLiteral("Ctrl+Alt+E"), cmd, QString());
        check(xfce.size() == 1 && xfce[0].program == QStringLiteral("xfconf-query") && xfce[0].arguments.contains(QStringLiteral("/commands/custom/<Primary><Alt>e")),
              "XFCE is told with xfconf-query");
        const auto kde = Hotkey::registerSteps(QStringLiteral("kde"), QStringLiteral("Ctrl+Alt+N"), cmd, QString(), QStringLiteral("new-window"));
        check(kde.size() == 2 && kde[1].program == QStringLiteral("busctl") &&
                  kde[1].arguments.mid(5) == QStringList{QStringLiteral("setForeignShortcutKeys"), QStringLiteral("asa(ai)"), QStringLiteral("4"), QStringLiteral("everywhere.desktop"),
                                                         QStringLiteral("new-window"), QStringLiteral("Everywhere"), QStringLiteral("new-window"), QStringLiteral("1"), QStringLiteral("4"),
                                                         QStringLiteral("201326670"), QStringLiteral("0"), QStringLiteral("0"), QStringLiteral("0")} &&
                  Hotkey::registerSteps(QStringLiteral("kde"), QStringLiteral("Ctrl+Alt+E"), cmd, QString())[0].arguments.contains(QStringLiteral("_launch")),
              "Plasma's shortcut service is told which action of the desktop file gets the key");
        const auto holder = Hotkey::plasmaHolder(QStringLiteral("a(ssssssaiai) 1 \"Window Close\" \"Close \\\"it\\\"\" \"kwin\" \"KWin\" \"default\" \"Default Context\" 1 5 0"));
        check(holder.component == QStringLiteral("kwin") && holder.action == QStringLiteral("Window Close") && holder.name.startsWith(QStringLiteral("KWin: Close")) &&
                  Hotkey::plasmaHolder(QStringLiteral("a(ssssssaiai) 0")).component.isEmpty(),
              "and says who has a key already");
        check(Hotkey::registerSteps(QStringLiteral("lxqt"), QStringLiteral("Ctrl+Alt+E"), cmd, QString()).isEmpty() &&
                  Hotkey::registerSteps(QStringLiteral("gnome"), QStringLiteral("nonsense"), cmd, QString()).isEmpty(),
              "a desktop that cannot be told, or a bad key, gives no commands");
        check(Hotkey::settingsCommand(QStringLiteral("kde")) == Hotkey::Step{QStringLiteral("systemsettings"), {QStringLiteral("kcm_keys")}} &&
                  Hotkey::settingsCommand(QStringLiteral("nothing")).program.isEmpty(),
              "each desktop's keyboard settings are known");
    }
    // Keys: a command can be given another key, or none, and gets its own back when the change is dropped.
        Options keys;
        keys.shortcuts.insert(QStringLiteral("File/New Tab"), QStringLiteral("Ctrl+Shift+N"));
        keys.shortcuts.insert(QStringLiteral("File/Close Tab"), QString());
        window.applyOptions(keys);
        check(window.shortcutOf(QStringLiteral("File/New Tab")) == QKeySequence(QStringLiteral("Ctrl+Shift+N")) &&
                  window.shortcutOf(QStringLiteral("File/Close Tab")).isEmpty(),
              "a command takes the key it was given, or none");
        keys.save();
        check(Options::load().shortcuts == keys.shortcuts, "changed keys are saved and loaded");
        OptionsDialog dialog(keys, socket);
        dialog.setCommands(window.commands());
        check(window.commands().size() > 15 && dialog.options().shortcuts == keys.shortcuts, "the Keys page lists the commands and keeps the changes");
        window.applyOptions(Options());
        check(window.shortcutOf(QStringLiteral("File/New Tab")) == QKeySequence(Qt::CTRL | Qt::Key_T) &&
                  window.shortcutOf(QStringLiteral("File/Close Tab")) == QKeySequence(Qt::CTRL | Qt::Key_W),
              "and gets its own key back when the change is dropped");
        Options().save();
        // Scopes: Ctrl+A selects the rows only in the result list, so the search box keeps it for its text.
        {
            KeyBinding b = KeyBinding::parse(QStringLiteral("[Search Edit]Ctrl+Space"));
            check(b.scope == KeyScope::SearchEdit && b.key == QKeySequence(Qt::CTRL | Qt::Key_Space) && b.text() == QStringLiteral("[Search Edit]Ctrl+Space") &&
                      KeyBinding::parse(QStringLiteral("Ctrl+W")).scope == KeyScope::Global && KeyBinding::parse(QStringLiteral("Ctrl+W")).text() == QStringLiteral("Ctrl+W"),
                  "a key is written with its scope, unless it works anywhere");
            check(window.shortcutOf(QStringLiteral("Edit/Select All")).isEmpty() && window.scopeKeys(KeyScope::ResultList).contains(QKeySequence(Qt::CTRL | Qt::Key_A)) &&
                      !window.scopeKeys(KeyScope::SearchEdit).contains(QKeySequence(Qt::CTRL | Qt::Key_A)) && window.scopeKeys(KeyScope::SearchEdit).contains(QKeySequence(Qt::Key_F2)),
                  "Select All and Rename work in the result list, Advanced Search in the search box");
            Options moved;
            moved.shortcuts.insert(QStringLiteral("Edit/Select All"), QStringLiteral("[Search Edit]Ctrl+Alt+A;Ctrl+Shift+A"));
            window.applyOptions(moved);
            check(window.shortcutOf(QStringLiteral("Edit/Select All")) == QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_A) && window.scopeKeys(KeyScope::SearchEdit).contains(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_A)) &&
                      !window.scopeKeys(KeyScope::ResultList).contains(QKeySequence(Qt::CTRL | Qt::Key_A)),
                  "a command can have a key in each scope, and a changed key leaves the old one");
            window.applyOptions(Options());
            // And through the keyboard: a key for the search box does nothing in the list.
            Options clearKey;
            clearKey.shortcuts.insert(QStringLiteral("Search Edit/Clear"), QStringLiteral("[Search Edit]Ctrl+Alt+K"));
            window.applyOptions(clearKey);
            // To the front, also when no section before this one brought it there.
            window.show();
            window.activateWindow();
            QT_WARNING_PUSH
            QT_WARNING_DISABLE_DEPRECATED
            QApplication::setActiveWindow(&window);
            QT_WARNING_POP
            window.searchBox()->setFocus();
            QCoreApplication::processEvents();
            window.setQuery(QStringLiteral("alpha beta"));
            const bool inBox = qt_sendShortcutOverrideEvent(window.searchBox(), 0, Qt::Key_K, Qt::ControlModifier | Qt::AltModifier, QString(), false, 1);
            check(inBox && window.query().isEmpty(), "a key of the search box runs its command there");
            window.setQuery(QStringLiteral("alpha beta"));
            window.focusResultList();
            QCoreApplication::processEvents();
            QWidget *inList = QApplication::focusWidget();
            if (inList) qt_sendShortcutOverrideEvent(inList, 0, Qt::Key_K, Qt::ControlModifier | Qt::AltModifier, QString(), false, 1);
            check(inList && window.query() == QStringLiteral("alpha beta"), "and does nothing while the list has the focus");
            window.setQuery(QString());
            window.applyOptions(Options());
        }
    }
}

void section22(WindowTestContext &ctx) {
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
        window.setQuery(QStringLiteral("ext:txt;log;md;conf"));
        window.setAdvancedSort({{ResultModel::Extension, false}, {ResultModel::Size, true}});
        settle([&] { window.runSearch(); });
        bool ordered = model->rowCount() > 20;
        for (int r = 1; r < qMin(model->rowCount(), 400) && ordered; ++r) {
            const ev::Row *a = model->row(r - 1), *b = model->row(r);
            if (!a || !b) break;
            const QString ea = QFileInfo(QString::fromUtf8(a->name())).suffix().toLower(), eb = QFileInfo(QString::fromUtf8(b->name())).suffix().toLower();
            ordered = ea < eb || (ea == eb && a->size >= b->size);
        }
        check(ordered, "Advanced Sort: by extension, then by size with the largest first");
        window.sortBy(ResultModel::Name);
        // A folder of its own, whose names put a folder between two files: what a disk holds can fill thousands of
        // rows with one kind (a whole drive has a .cargo-ok file in every crate of the cargo registry).
        QTemporaryDir mixPlace(QDir::fromNativeSeparators(qEnvironmentVariable("EVERYWHERE_TEST_FOLDER", QDir::homePath())) + QStringLiteral("/mix-test-XXXXXX"));
        const QString mixName = QFileInfo(mixPlace.path()).fileName();
        QFile(mixPlace.filePath(mixName + QStringLiteral("-a.txt"))).open(QIODevice::WriteOnly);
        QDir(mixPlace.path()).mkdir(mixName + QStringLiteral("-b"));
        QFile(mixPlace.filePath(mixName + QStringLiteral("-c.txt"))).open(QIODevice::WriteOnly);
        window.setQuery(mixName);
        for (int i = 0; i < 300; ++i) {  // the folder, its two files and the folder in it, once the index has them
            settle([&] { window.runSearch(); });
            if (model->rowCount() == 4) break;
            QThread::msleep(100);
        }
        auto foldersAfterFiles = [&] {
            bool seenFile = false;
            int late = 0;
            for (int r = 0; r < model->rowCount(); ++r) {
                const ev::Row *row = model->waitForRow(r);
                if (!row) break;
                if (!row->isDir()) seenFile = true;
                else if (seenFile) ++late;
            }
            return late;
        };
        const int before = foldersAfterFiles();
        window.setMixFiles(true);
        settle([&] { window.runSearch(); });
        const int mixed = foldersAfterFiles();
        window.setMixFiles(false);
        settle([&] { window.runSearch(); });
        const int again = foldersAfterFiles();
        if (!(before == 0 && mixed > 0 && again == 0))
            std::printf("folders after files: before %d, mixed %d, again %d (rows %d)\n", before, mixed, again, model->rowCount());
        check(model->rowCount() == 4 && before == 0 && mixed > 0 && again == 0, "Mix Files and Folders puts folders among the files, and turning it off puts them first again");
        window.setQuery(QString());
        settle([&] { window.runSearch(); });
        AdvancedSortDialog sortDialog({{ResultModel::Name, QStringLiteral("Name")}, {ResultModel::Size, QStringLiteral("Size")}}, {}, nullptr);
        check(!sortDialog.okButton()->isEnabled() && !sortDialog.combo(1)->isEnabled() && sortDialog.keys().isEmpty(), "the Advanced Sort window needs a first key, and a key opens the next");
        sortDialog.combo(0)->setCurrentIndex(2);
        sortDialog.combo(1)->setCurrentIndex(1);
        sortDialog.descending(1)->setChecked(true);
        check(sortDialog.okButton()->isEnabled() && sortDialog.keys() == QList<QPair<int, bool>>({{ResultModel::Size, false}, {ResultModel::Name, true}}), "and gives the keys in order");
    }
}

void section23(WindowTestContext &ctx) {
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
        using Entry = RunHistoryDialog::Entry;
        RunHistoryDialog offline(QString(), {Entry{"/a/old.txt", 1, 133000000000000000}, Entry{"/a/new.txt", 5, 134000000000000000}, Entry{"/b/other.log", 2, 133500000000000000}});
        check(offline.rowCount() == 3 && offline.pathAt(0) == QStringLiteral("/a/new.txt") && offline.pathAt(2) == QStringLiteral("/a/old.txt"), "Run History lists the files with the last run first");
        offline.filterBox()->setText(QStringLiteral("other"));
        check(offline.rowCount() == 1 && offline.pathAt(0) == QStringLiteral("/b/other.log"), "and the search box narrows them");
        offline.filterBox()->clear();
        offline.selectRow(0);
        offline.removeSelected();
        check(offline.rowCount() == 2 && offline.removed() == QList<QByteArray>({"/a/new.txt"}), "Remove takes the file out and remembers to forget it");
        const QByteArray csv = offline.exportCsv();
        check(csv.startsWith("Filename,Run Count,Last Run Date\r\n") && csv.contains("\"/b/other.log\",2,133500000000000000") && !csv.contains("new.txt"), "Export writes Run History.csv without what was removed");
        check(offline.importCsv("Filename,Run Count,Last Run Date\r\n\"/c/x.bin\",4,134100000000000000\r\n") == 1 && offline.rowCount() == 3 && offline.pathAt(0) == QStringLiteral("/c/x.bin"), "Import adds the files of a Run History.csv");
        offline.removeAll();
        check(offline.rowCount() == 0, "Remove All empties it");

        // A file of the list that is not in the history yet (the test puts it there and takes it out again).
        QList<Entry> loaded;
        RunHistoryDialog::load(socket, &loaded, &error);
        QByteArray fake;
        window.setQuery(QStringLiteral("file:"));
        settle([&] { window.runSearch(); });
        for (int r = 0; r < qMin(model->rowCount(), 200) && fake.isEmpty(); ++r) {
            const ev::Row *row = model->row(r);
            if (row && !row->isDir() && !row->path.contains('\n') && std::none_of(loaded.begin(), loaded.end(), [&](const Entry &e) { return e.path == row->path; })) fake = row->path;
        }
        if (!fake.isEmpty()) {
            ev::Client::importRuns(socket, {{fake, 3, 134000000000000000}}, &error);
            loaded.clear();
            check(RunHistoryDialog::load(socket, &loaded, &error) && std::any_of(loaded.begin(), loaded.end(), [&](const Entry &e) { return e.path == fake && e.count == 3 && e.filetime == 134000000000000000; }), "the service's run history is read with counts and dates");
            RunHistoryDialog live(socket, loaded);
            live.filterBox()->setText(QFileInfo(QString::fromUtf8(fake)).fileName());
            for (int r = 0; r < live.rowCount(); ++r)
                if (live.pathAt(r) == QString::fromUtf8(fake)) live.selectRow(r);
            live.removeSelected();
            live.accept();
            loaded.clear();
            check(RunHistoryDialog::load(socket, &loaded, &error) && std::none_of(loaded.begin(), loaded.end(), [&](const Entry &e) { return e.path == fake; }), "OK forgets what was removed in the service");
        }
    // A file that is gone is still listed, gray, and can be taken out. (The test puts it there itself.)
    {
        using Entry = RunHistoryDialog::Entry;
        const QByteArray gone = "/no-such-folder/run-history-test-" + QByteArray::number(QCoreApplication::applicationPid());
        QList<Entry> loaded;
        ev::Client::importRuns(socket, {{gone, 3, 134000000000000000}}, &error);
        const bool listed = RunHistoryDialog::load(socket, &loaded, &error);
        const auto it = std::find_if(loaded.cbegin(), loaded.cend(), [&](const Entry &e) { return e.path == gone; });
        check(listed && it != loaded.cend() && it->count == 3 && !it->found, "the run history lists a file that is gone");
        RunHistoryDialog live(socket, loaded);
        live.filterBox()->setText(QString::fromUtf8(gone));
        check(live.rowCount() == 1 && live.isGray(0), "Run History shows it gray");
        if (live.rowCount() == 1) {
            live.selectRow(0);
            live.removeSelected();
        }
        live.accept();
        check(RunHistoryDialog::load(socket, &loaded, &error) && std::none_of(loaded.cbegin(), loaded.cend(), [&](const Entry &e) { return e.path == gone; }),
              "and Remove forgets it");
    }
    // Clearing the whole run history, also of a file that is gone. A stand-in with a history of its own answers here:
    // the service would forget what the person running the test has opened. It takes one request a connection.
    {
        QMap<QByteArray, quint32> kept;
        QStringList asked;
        QMutex guard;
        QTemporaryDir area;
#ifdef Q_OS_WIN
        const QString name = QStringLiteral("everywhere-run-history-%1").arg(QCoreApplication::applicationPid());
#else
        const QString name = area.filePath(QStringLiteral("history.sock"));
#endif
        QSemaphore ready;
        QThread *standIn = QThread::create([&] {
            QLocalServer server;
            server.listen(name);
            ready.release();
            while (!QThread::currentThread()->isInterruptionRequested()) {
                if (!server.waitForNewConnection(50)) continue;
                std::unique_ptr<QLocalSocket> client(server.nextPendingConnection());
                QByteArray got;
                while (got.size() < 4 || got.size() < 4 + int(qFromLittleEndian<quint32>(got.constData()))) {
                    if (!client->bytesAvailable() && !client->waitForReadyRead(3000)) break;
                    got += client->readAll();
                }
                // The frame's length, SetRunCount (11), the path with its length, the count.
                const int path = got.size() >= 13 && got[4] == char(11) ? int(qFromLittleEndian<quint32>(got.constData() + 5)) : -1;
                {
                    QMutexLocker lock(&guard);
                    if (path < 0 || got.size() != 13 + path) asked << QStringLiteral("something else");
                    else {
                        const QByteArray file = got.mid(9, path);
                        const quint32 count = qFromLittleEndian<quint32>(got.constData() + 9 + path);
                        asked << QStringLiteral("%1=%2").arg(QString::fromUtf8(file)).arg(count);
                        if (file.isEmpty() && count == 0) kept.clear();
                        else if (count == 0) kept.remove(file);
                    }
                }
                client->write(QByteArray("\1\0\0\0\4", 5));
                client->waitForBytesWritten(2000);
                if (client->state() == QLocalSocket::ConnectedState) client->waitForDisconnected(2000);
            }
        });
        standIn->start();
        ready.acquire();
        using Entry = RunHistoryDialog::Entry;
        // The list the dialogs get here leaves the file that is gone out, as if it came in after they opened.
        const QList<Entry> listed = {Entry{"/a/here.txt", 2, 133000000000000000}, Entry{"/a/other.txt", 1, 133000000000000000}};
        auto fillHistory = [&] {
            QMutexLocker lock(&guard);
            kept = {{"/a/here.txt", 2}, {"/a/other.txt", 1}, {"/a/gone.txt", 4}};
            asked.clear();
        };
        auto left = [&] {
            QMutexLocker lock(&guard);
            return kept.keys();
        };
        QString clearError;
        fillHistory();
        const bool cleared = RunHistoryDialog::forgetAll(name, &clearError);
        if (!cleared || !left().isEmpty()) std::printf("  clear run history: %d, asked %s (%s)\n", cleared, qPrintable(asked.join(QLatin1Char(' '))), qPrintable(clearError));
        check(cleared && left().isEmpty(), "Clear Run History forgets a deleted file's count too");
        fillHistory();
        RunHistoryDialog all(name, listed);
        all.removeAll();
        all.accept();
        check(left().isEmpty(), "Remove All and OK in Run History forget a deleted file's count too");
        fillHistory();
        RunHistoryDialog one(name, listed);
        one.selectRow(0);
        one.removeSelected();
        one.accept();
        check(left().size() == 2 && left().contains("/a/gone.txt"), "and Remove forgets only the files that were selected");
        RunHistoryDialog again(name, listed);
        again.removeAll();
        again.importCsv("Filename,Run Count,Last Run Date\r\n\"/a/here.txt\",4,134100000000000000\r\n");
        check(again.rowCount() == 1, "A file imported after Remove All is listed once");
        standIn->requestInterruption();
        standIn->wait();
        delete standIn;
        check(!RunHistoryDialog::forgetAll(name, &clearError) && !clearError.isEmpty(), "Clear Run History says when the service cannot be reached");
    }
    // Index Journal: a file made and removed in the owner's home shows up as Created and then Deleted.
    {
        // In the indexed folder when the test indexes one (EVERYWHERE_TEST_FOLDER, main.cpp), else in the home folder.
        QTemporaryDir area(QDir::fromNativeSeparators(qEnvironmentVariable("EVERYWHERE_TEST_FOLDER", QDir::homePath())) + QStringLiteral("/journal-test-XXXXXX"));
        const QString name = QFileInfo(area.path()).fileName();
        const QString file = area.path() + QStringLiteral("/made.txt");
        IndexJournalDialog journal(socket);
        const QMap<QString, int> journalHelp = {{QStringLiteral("openPath"), 1007}, {QStringLiteral("undo"), 1008},
                                                 {QStringLiteral("delete"), 1009}, {QStringLiteral("export"), 1011}};
        for (auto it = journalHelp.cbegin(); it != journalHelp.cend(); ++it) {
            QWidget *bound = nullptr;
            for (QWidget *widget : journal.findChildren<QWidget *>())
                if (widget->property("canonicalTooltipKey").toString() == QStringLiteral("indexJournal/") + it.key()) bound = widget;
            check(bound && bound->property("canonicalTooltipSourceId").toInt() == it.value() && !bound->toolTip().isEmpty() &&
                      bound->property("tooltipInitialMs").toInt() == 500 && bound->property("tooltipReshowMs").toInt() == 100 && bound->toolTipDuration() == 32767,
                  qPrintable(QStringLiteral("Index Journal native help binding: ") + it.key()));
        }
        QPushButton *openPath = nullptr;
        for (QPushButton *button : journal.findChildren<QPushButton *>())
            if (button->property("canonicalTooltipSourceId").toInt() == 1007) openPath = button;
        check(openPath && QKeySequence::mnemonic(openPath->text()) == QKeySequence(Qt::ALT | Qt::Key_O), "Index Journal Open Path keeps the native Alt+O access key");
        check(journal.searchBox()->property("canonicalTooltip").toBool() && journal.searchBox()->property("canonicalTooltipSourceId").toInt() == 0,
              "the Journal search field has original help without borrowing the absent native search-icon ID");
        journal.searchBox()->setText(name);
        auto waitFor = [&](const QString &action) {
            for (int tries = 0; tries < 240; ++tries) {
                journal.reload();
                for (int row = 0; row < journal.rowCount(); ++row)
                    // The dialog shows paths as the window does (backslashes on Windows).
                    if (QDir::fromNativeSeparators(journal.pathAt(row)) == file && journal.actionAt(row) == action) return true;
                QEventLoop pause;
                QTimer::singleShot(250, &pause, &QEventLoop::quit);
                pause.exec();
            }
            // What the journal held instead, for the failure that follows.
            std::printf("journal for %s (%s): %d rows, status \"%s\"\n", qPrintable(file), qPrintable(action), journal.rowCount(), qPrintable(journal.statusText()));
            for (int row = 0; row < qMin(journal.rowCount(), 5); ++row) std::printf("  %s %s\n", qPrintable(journal.actionAt(row)), qPrintable(journal.pathAt(row)));
            return false;
        };
        QFile made(file);
        const bool wrote = area.isValid() && made.open(QIODevice::WriteOnly) && made.write("x") == 1;
        made.close();
        check(wrote && waitFor(QStringLiteral("Created")), "Index Journal lists a file that was made");
        QFile::remove(file);
        check(waitFor(QStringLiteral("Deleted")), "and the removal of it");
        journal.actionBox()->setCurrentIndex(3);
        bool onlyDeleted = journal.rowCount() > 0;
        for (int row = 0; row < journal.rowCount(); ++row) onlyDeleted &= journal.actionAt(row) == QStringLiteral("Deleted");
        check(onlyDeleted && journal.statusText() == QStringLiteral("%1 items").arg(journal.rowCount()) && !journal.undoButton()->isEnabled(), "the action box narrows it, and the count is said");
        const QByteArray csv = journal.exportCsv();
        check(csv.startsWith("ID,Date,Action,Name\r\n") && csv.contains(ResultModel::displayPath(file).toUtf8()), "Export writes the rows as CSV");
        // A rename and a move made outside the program: one entry each, with where the file was, and Undo puts it back.
        journal.actionBox()->setCurrentIndex(0);
        const QString first = area.path() + QStringLiteral("/first.txt"), second = area.path() + QStringLiteral("/second.txt");
        const QString inner = area.path() + QStringLiteral("/inner"), moved = inner + QStringLiteral("/second.txt");
        auto rowOf = [&](const QString &path, const QString &action) {
            for (int tries = 0; tries < 240; ++tries) {
                journal.reload();
                for (int row = 0; row < journal.rowCount(); ++row)
                    if (QDir::fromNativeSeparators(journal.pathAt(row)) == path && journal.actionAt(row) == action) return row;
                QEventLoop pause;
                QTimer::singleShot(250, &pause, &QEventLoop::quit);
                pause.exec();
            }
            std::printf("journal for %s (%s): %d rows\n", qPrintable(path), qPrintable(action), journal.rowCount());
            for (int row = 0; row < qMin(journal.rowCount(), 6); ++row)
                std::printf("  %s %s (from %s)\n", qPrintable(journal.actionAt(row)), qPrintable(journal.pathAt(row)), qPrintable(journal.oldPathAt(row)));
            return -1;
        };
        QFile one(first);
        const bool wroteOne = one.open(QIODevice::WriteOnly) && one.write("x") == 1;
        one.close();
        rowOf(first, QStringLiteral("Created"));
        const bool renamed = wroteOne && QFile::rename(first, second);
        int row = renamed ? rowOf(second, QStringLiteral("Renamed")) : -1;
        check(row >= 0 && QDir::fromNativeSeparators(journal.oldPathAt(row)) == first, "Index Journal lists a rename once, with the old name");
        const bool madeInner = QDir().mkdir(inner);
        if (madeInner) rowOf(inner, QStringLiteral("Created"));
        const bool wentIn = madeInner && QFile::rename(second, moved);
        row = wentIn ? rowOf(moved, QStringLiteral("Moved")) : -1;
        check(row >= 0 && QDir::fromNativeSeparators(journal.oldPathAt(row)) == second, "and a move to another folder, with where it was");
        journal.table()->clearSelection();
        check(!journal.undoButton()->isEnabled(), "Undo waits for a selection");
        if (row >= 0) journal.table()->selectionModel()->select(journal.table()->model()->index(row, 0), QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
        const bool canUndo = journal.undoButton()->isEnabled();
        if (canUndo) journal.undoButton()->click();
        check(canUndo && QFileInfo::exists(second) && !QFileInfo::exists(moved), "Undo moves the file back where it was");
        row = rowOf(first, QStringLiteral("Created"));
        if (row >= 0) journal.table()->selectionModel()->select(journal.table()->model()->index(row, 0), QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
        check(row >= 0 && !journal.undoButton()->isEnabled(), "and is off for a change that is not a rename or move");
        // Delete, as Everything's: the selected item's file goes (to the Recycle Bin), and the journal records that.
        const QString doomed = area.path() + QStringLiteral("/doomed.txt");
        QFile three(doomed);
        const bool wroteThree = three.open(QIODevice::WriteOnly) && three.write("x") == 1;
        three.close();
        row = wroteThree ? rowOf(doomed, QStringLiteral("Created")) : -1;
        QPushButton *deleteButton = nullptr;
        for (QPushButton *button : journal.findChildren<QPushButton *>())
            if (button->property("canonicalTooltipSourceId").toInt() == 1009) deleteButton = button;
        if (row >= 0) journal.table()->selectionModel()->select(journal.table()->model()->index(row, 0), QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
        const bool canDelete = deleteButton && deleteButton->isEnabled();
        const int deleted = canDelete ? journal.deleteSelected() : 0;
        bool recorded = false;
#ifdef Q_OS_WIN
        // The Recycle Bin is a folder of the same drive: the entry is a move, listed by where the file is now.
        const QString narrowed = journal.searchBox()->text();
        journal.searchBox()->clear();
#endif
        for (int tries = 0; deleted == 1 && tries < 240 && !recorded; ++tries) {
            journal.reload();
            for (int r = 0; r < journal.rowCount(); ++r)
                recorded |= (journal.actionAt(r) == QStringLiteral("Moved") && QDir::fromNativeSeparators(journal.oldPathAt(r)) == doomed) ||
                            (QDir::fromNativeSeparators(journal.pathAt(r)) == doomed && (journal.actionAt(r) == QStringLiteral("Deleted") || journal.actionAt(r) == QStringLiteral("Moved")));
            if (!recorded) QThread::msleep(250);
        }
        if (!canDelete || deleted != 1 || QFileInfo::exists(doomed) || !recorded)
            std::printf("  row %d, can delete %d, deleted %d, still there %d, recorded %d\n", row, canDelete, deleted, QFileInfo::exists(doomed), recorded);
        for (int r = 0; !recorded && r < qMin(journal.rowCount(), 8); ++r)
            std::printf("  %s %s (from %s)\n", qPrintable(journal.actionAt(r)), qPrintable(journal.pathAt(r)), qPrintable(journal.oldPathAt(r)));
        check(canDelete && deleted == 1 && !QFileInfo::exists(doomed) && recorded, "Index Journal Delete removes the selected item's file, and the journal records it");
#ifdef Q_OS_WIN
        journal.searchBox()->setText(narrowed);
        journal.reload();
#endif
        const QStringList stats = IndexJournalDialog::statistics(socket);
        auto statOf = [&](const QString &label) {
            for (const QString &line : stats)
                if (line.startsWith(label + QLatin1Char(':'))) return line.section(QLatin1Char('\t'), 1).toLongLong();
            return -1LL;
        };
        check(statOf(QStringLiteral("Changes kept")) > 0 && statOf(QStringLiteral("Created")) > 0 && statOf(QStringLiteral("Renamed")) > 0 && statOf(QStringLiteral("Moved")) > 0 &&
                  stats.join(QLatin1Char('\n')).contains(QStringLiteral("Newest change:")),
              "Statistics shows the Index Journal's changes by kind, with the oldest and newest");
    }
    // A file made while the list shows: the list follows it in place, as Everything's does (ResultModel::update). It is
    // not searched again (no reset), the new row is there, and the selected file stays selected.
    {
        QTemporaryDir area(QDir::fromNativeSeparators(qEnvironmentVariable("EVERYWHERE_TEST_FOLDER", QDir::homePath())) + QStringLiteral("/update-test-XXXXXX"));
        const QString name = QFileInfo(area.path()).fileName();
        auto make = [&](const QString &suffix) {
            QFile f(area.path() + QLatin1Char('/') + name + suffix);
            return f.open(QIODevice::WriteOnly) && f.write("x") == 1;
        };
        auto waitRows = [&](int want) {
            for (int i = 0; i < 1200 && model->rowCount() != want; ++i) {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
                QThread::msleep(50);
            }
            return model->rowCount() == want;
        };
        const bool made = area.isValid() && make(QStringLiteral("-b.txt")) && make(QStringLiteral("-d.txt"));
        window.setQuery(name + QStringLiteral(" file:"));
        bool listed = false;
        for (int i = 0; i < 300 && made && !listed; ++i) {
            settle([&] { window.runSearch(); });
            listed = model->rowCount() == 2;
            if (!listed) QThread::msleep(100);
        }
        int selectedRow = -1;
        for (int row = 0; listed && row < model->rowCount(); ++row)
            if (const ev::Row *r = model->waitForRow(row); r && r->path.endsWith("-d.txt")) selectedRow = row;
        window.selectOnly(selectedRow);
        auto selectedPath = [&]() -> QByteArray {
            const QModelIndexList rows = view->selectionModel()->selectedRows();
            const ev::Row *r = rows.size() == 1 ? model->waitForRow(rows[0].row()) : nullptr;
            return r ? r->path : QByteArray();
        };
        int resets = 0;
        const QMetaObject::Connection counting = QObject::connect(model, &QAbstractItemModel::modelAboutToBeReset, [&] { ++resets; });
        const bool followed = selectedRow >= 0 && make(QStringLiteral("-c.txt")) && waitRows(3);
        check(followed && resets == 0, "a file made while the list shows comes into it in place, without a new search");
        check(followed && selectedPath().endsWith("-d.txt"), "and the selected file is still the one selected");
        // Shift and a click select from that file, which is a row further down now.
        const QPoint top = view->visualRect(model->index(0, 0)).center();
        for (const auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
            QMouseEvent e(type, QPointF(top), view->viewport()->mapToGlobal(QPointF(top)), Qt::LeftButton, type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::ShiftModifier);
            QCoreApplication::sendEvent(view->viewport(), &e);
        }
        check(followed && view->selectionModel()->selectedRows().size() == 3, "Shift and a click select from it, where it is now");
        window.selectOnly(2);
        QFile::remove(area.path() + QLatin1Char('/') + name + QStringLiteral("-b.txt"));
        check(followed && waitRows(2) && resets == 0 && selectedPath().endsWith("-d.txt"), "a removed file leaves the list the same way");
        QObject::disconnect(counting);
        // A selected file that is written to goes to another place of a list in the order of dates, and stays selected.
        const bool three = followed && make(QStringLiteral("-e.txt")) && waitRows(3);
        window.sortBy(ResultModel::Modified);
        settle([&] { window.setSortOrder(Qt::AscendingOrder); });
        window.selectOnly(0);
        const bool oldest = three && selectedPath().endsWith("-d.txt") && make(QStringLiteral("-d.txt"));
        for (int i = 0; i < 600 && oldest; ++i) {
            const ev::Row *last = model->loadedRow(2);
            if (last && last->path.endsWith("-d.txt") && !model->isSearching()) break;
            QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
            QThread::msleep(20);
        }
        check(oldest && view->selectionModel()->selectedRows().value(0).row() == 2 && selectedPath().endsWith("-d.txt"), "a selected file that moves in the list stays selected");
        // One that is deleted leaves nothing selected, not the file that takes its row.
        window.setUpdateMode(1);
        window.selectOnly(0);
        const QByteArray doomed = selectedPath();
        const bool gone = oldest && doomed.endsWith("-c.txt") && QFile::remove(QFile::decodeName(doomed));
        for (int i = 0; i < 100 && gone && model->rowCount() != 2; ++i) {
            QThread::msleep(100);
            settle([&] { window.refreshKeepingSelection(); });
        }
        check(gone && model->rowCount() == 2 && !view->selectionModel()->hasSelection(), "a refresh without the selected file selects no other");
        window.setUpdateMode(0);
        // A new search starts with nothing selected, also one made while a refresh is out.
        window.selectOnly(0);
        settle([&] {
            window.refreshKeepingSelection();
            window.setQuery(name);
            window.runSearch();
        });
        check(gone && model->rowCount() == 3 && !view->selectionModel()->hasSelection(), "a search made during a refresh does not keep the selection of the one before");
        settle([&] { window.sortBy(ResultModel::Name); });
    }
        window.setQuery(QString());
        settle([&] { window.runSearch(); });
    }
}

void section26(WindowTestContext &ctx) {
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
        const QStringList want = {QStringLiteral("Ctrl+Alt+E"), QStringLiteral("Ctrl+Alt+A"), QStringLiteral("Ctrl+Alt+C"), QStringLiteral("Ctrl+Alt+D"),
                                  QStringLiteral("Ctrl+Alt+X"), QStringLiteral("Ctrl+Alt+F"), QStringLiteral("Ctrl+Alt+I"), QStringLiteral("Ctrl+Alt+V")};
        bool keys = window.filterCount() == want.size();
        for (int i = 0; keys && i < want.size(); ++i) keys &= window.filterKey(i) == QKeySequence(want[i]);
        check(keys, "the default filters have Ctrl+Alt keys: E, A, C, D, X, F, P, V");
        check(!window.filterBoxIsLeft(), "the filter list is right of the search box by default");
        // The Filters sidebar lists them, follows the one in use, and picks one when clicked.
        window.filtersDock()->show();
        check(window.filterList()->count() == want.size() && window.filterList()->currentRow() == 0, "the Filters sidebar lists the filters");
        settle([&] { window.filterList()->setCurrentRow(2); });
        check(window.filterAction(2)->isChecked() && window.filterList()->currentRow() == 2, "picking a filter in the sidebar picks it everywhere");
        settle([&] { window.filterAction(3)->trigger(); });
        check(window.filterList()->currentRow() == 3, "and the sidebar follows a filter picked by its key");
        window.filtersDock()->hide();
        // Choosing a filter from its menu entry (what its key does).
        settle([&] { window.filterAction(1)->trigger(); });
        check(window.filterAction(1)->isChecked() && !window.filterAction(0)->isChecked(), "a filter's menu entry picks it and shows it checked");
        settle([&] { window.filterAction(0)->trigger(); });
        // The list can move to the left, and back.
        Options left;
        left.filterBoxLeft = true;
        window.applyOptions(left);
        check(window.filterBoxIsLeft(), "the Options can put the filter list left of the search box");
        window.applyOptions(Options());
        check(!window.filterBoxIsLeft(), "and back");
        // A filter whose search has menu-separator: is a line in the filter menus.
        {
            Options separated;
            separated.filters = {Filter(QStringLiteral("Everything"), QString(), QString()), Filter(QStringLiteral("Line"), QStringLiteral("menu-separator:"), QString()),
                                 Filter(QStringLiteral("Audio"), QStringLiteral("ext:mp3 menuseparator-word"), QString())};
            window.applyOptions(separated);
            check(window.filterAction(1)->isSeparator() && !window.filterAction(0)->isSeparator() && !window.filterAction(2)->isSeparator(),
                  "a filter with menu-separator: in its search shows as a separator in the filter menu");
            window.applyOptions(Options());
        }
        // and-filter: and or-filter: filters are turned on beside the chosen one: the or-filter ones ORed together, the
        // and-filter ones each ANDed, as Everything does with several filters selected.
        {
            Options several;
            several.filters = {Filter(QStringLiteral("Everything"), QString(), QString()), Filter(QStringLiteral("Files"), QStringLiteral("file:"), QString()),
                               Filter(QStringLiteral("MP3"), QStringLiteral("or-filter: ext:mp3"), QString()), Filter(QStringLiteral("FLAC"), QStringLiteral("or-filter: ext:flac"), QString()),
                               Filter(QStringLiteral("Big"), QStringLiteral("and-filter: size:>1mb"), QString())};
            window.applyOptions(several);
            window.setFilter(1);
            window.filterAction(2)->trigger();
            window.filterAction(3)->trigger();
            const QString two = window.filterText();
            check(two == QStringLiteral("file: <<or-filter: ext:mp3> | <or-filter: ext:flac>>") && window.filterAction(1)->isChecked() &&
                      window.filterAction(2)->isChecked() && window.filterAction(3)->isChecked(),
                  "or-filter: filters turned on beside the chosen one are ORed together");
            window.filterAction(4)->trigger();
            check(window.filterText() == QStringLiteral("file: <and-filter: size:>1mb> <<or-filter: ext:mp3> | <or-filter: ext:flac>>") && window.filterAction(4)->isChecked(),
                  "and an and-filter: filter is ANDed with them");
            window.filterAction(2)->trigger();
            window.filterAction(4)->trigger();
            check(window.filterText() == QStringLiteral("file: <or-filter: ext:flac>") && !window.filterAction(2)->isChecked() && window.filterAction(1)->isChecked(),
                  "each turns off again by itself, leaving the chosen filter");
            window.filterAction(3)->trigger();
            window.setFilter(0);
            window.applyOptions(Options());
        }
        // A filter can force search options on or off; the rest follow the Search menu.
        Options forcing;
        Filter plain(QStringLiteral("Everything"), QString(), QStringLiteral("Ctrl+Alt+E"));
        Filter regexy(QStringLiteral("Regex"), QStringLiteral("x"), QStringLiteral("Ctrl+Alt+R"));
        regexy.regex = 1;
        regexy.matchCase = 0;
        forcing.filters = {plain, regexy};
        window.applyOptions(forcing);
        const quint8 before = window.flagsInUse();
        window.setFilter(1);
        const quint8 forced = window.flagsInUse();
        check((forced & ev::Regex) && !(forced & ev::MatchCase) && !(before & ev::Regex), "a filter can force the regular expression option on and case off");
        // Two filters with one key: only the first keeps it.
        Options clash;
        clash.filters = {Filter(QStringLiteral("One"), QString(), QStringLiteral("Ctrl+Alt+Q")), Filter(QStringLiteral("Two"), QStringLiteral("x"), QStringLiteral("Ctrl+Alt+Q"))};
        window.applyOptions(clash);
        check(window.filterKey(0) == QKeySequence(QStringLiteral("Ctrl+Alt+Q")) && window.filterKey(1).isEmpty(), "of two filters with the same key only the first keeps it");
        // The Options page edits keys and options and keeps them.
        OptionsDialog dialog(forcing, socket);
        check(dialog.options().filters == forcing.filters, "the Options dialog carries the filters with their keys and options");
        forcing.save();
        check(Options::load().filters == forcing.filters, "filter keys and options are saved and loaded");
        window.applyOptions(Options());
        Options().save();
        // Filters saved before they had keys get the default keys back, and others get none.
        {
            QSettings old;
            old.beginGroup(QStringLiteral("options"));
            old.remove(QStringLiteral("filters"));  // what an older version saved had no keys at all
            old.beginWriteArray(QStringLiteral("filters"), 2);
            old.setArrayIndex(0);
            old.setValue(QStringLiteral("name"), QStringLiteral("Audio"));
            old.setValue(QStringLiteral("query"), QStringLiteral("audio:"));
            old.setArrayIndex(1);
            old.setValue(QStringLiteral("name"), QStringLiteral("Mine"));
            old.setValue(QStringLiteral("query"), QStringLiteral("ext:xyz"));
            old.endArray();
            old.endGroup();
            const Options loaded = Options::load();
            check(loaded.filters.size() == 2 && loaded.filters[0].key == QStringLiteral("Ctrl+Alt+A") && loaded.filters[1].key.isEmpty(),
                  "filters saved without keys get the default key when they are a default filter");
            check(loaded.filters[0].macro == QStringLiteral("audio") && loaded.filters[0].query.startsWith(QStringLiteral("ext:aac;")) && loaded.filters[1].macro.isEmpty(),
                  "and a default filter saved as audio: becomes Everything's, with the extensions and the macro");
            Options().save();
        }
        settle([&] { window.setFilter(0); });
    }
}

void section27(WindowTestContext &ctx) {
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
        // Folders: a bookmark named Folder/Name sits in a submenu.
        window.addBookmarkNamed(QStringLiteral("Work/Deep/ Notes "));
        window.addBookmarkNamed(QStringLiteral("Work/Other"));
        window.addBookmarkNamed(QStringLiteral("//Odd//"));
        const QList<Bookmark> all = loadBookmarks();
        check(all.size() == 4 && all[1].folder == QStringLiteral("Work/Deep") && all[1].name == QStringLiteral("Notes") && all[2].folder == QStringLiteral("Work") &&
                  all[3].folder.isEmpty() && all[3].name == QStringLiteral("Odd"),
              "bookmark names are split into folder and name");
        emit window.bookmarkMenu()->aboutToShow();
        QMenu *work = nullptr, *deep = nullptr;
        for (QAction *a : window.bookmarkMenu()->actions())
            if (a->menu() && a->text() == QStringLiteral("Work")) work = a->menu();
        if (work)
            for (QAction *a : work->actions())
                if (a->menu() && a->text() == QStringLiteral("Deep")) deep = a->menu();
        check(work && deep && deep->actions().size() == 1 && deep->actions()[0]->text() == QStringLiteral("Notes") && work->actions().size() == 2,
              "the menu has the folders as submenus");
        // The Bookmarks sidebar has the same folders as a tree.
        QTreeWidgetItem *workItem = nullptr;
        for (int i = 0; i < window.bookmarkTree()->topLevelItemCount(); ++i)
            if (window.bookmarkTree()->topLevelItem(i)->text(0) == QStringLiteral("Work")) workItem = window.bookmarkTree()->topLevelItem(i);
        check(workItem && workItem->childCount() == 2 && workItem->child(0)->text(0) == QStringLiteral("Deep") && workItem->child(0)->childCount() == 1 &&
                  workItem->child(0)->child(0)->text(0) == QStringLiteral("Notes") && window.bookmarkTree()->topLevelItemCount() == 3,
              "the Bookmarks sidebar shows the folders as a tree");
        const auto shownIn = [&] {
            QStringList names;
            const std::function<void(QTreeWidgetItem *)> look = [&](QTreeWidgetItem *item) {
                if (item->isHidden()) return;
                names << item->text(0);
                for (int i = 0; i < item->childCount(); ++i) look(item->child(i));
            };
            for (int i = 0; i < window.bookmarkTree()->topLevelItemCount(); ++i) look(window.bookmarkTree()->topLevelItem(i));
            return names;
        };
        window.bookmarkSearch()->setText(QStringLiteral("notes"));
        const QStringList narrowed = shownIn();
        window.bookmarkSearch()->setText(QStringLiteral("work"));
        const QStringList folder = shownIn();
        window.bookmarkSearch()->clear();
        if (narrowed.size() != 3 || folder.size() != 4) std::printf("  sidebar: \"%s\", \"%s\"\n", qPrintable(narrowed.join(QLatin1Char('|'))), qPrintable(folder.join(QLatin1Char('|'))));
        check(narrowed == QStringList({QStringLiteral("Work"), QStringLiteral("Deep"), QStringLiteral("Notes")}) && folder.size() == 4 && folder.first() == QStringLiteral("Work") &&
                  shownIn().size() == 6,
              "the box above the bookmarks leaves what has the typed text, with its folders");
        // The menus of the two sidebars.
        const auto menuOf = [&](QWidget *tree, const QPoint &at, const QString &press) {
            QStringList texts;
            QTimer::singleShot(0, &window, [&] {
                auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
                if (!menu) return;
                texts << menu->objectName();
                QAction *chosen = nullptr;
                for (QAction *a : menu->actions()) {
                    if (!a->isSeparator()) texts << a->text();
                    if (a->text() == press) chosen = a;
                }
                menu->close();
                if (chosen) chosen->trigger();
            });
            QMetaObject::invokeMethod(tree, "customContextMenuRequested", Qt::DirectConnection, Q_ARG(QPoint, at));
            return texts;
        };
        const bool dockShown = window.bookmarksDock()->isVisible(), foldersShown = window.foldersDock()->isVisible(), windowShown = window.isVisible();
        const QString queryBefore = window.query();
        window.show();
        window.bookmarksDock()->show();
        window.foldersDock()->show();
        QCoreApplication::processEvents();
        const QStringList common{QStringLiteral("Add to Bookmarks..."), QStringLiteral("Find Bookmark..."), QStringLiteral("Organize Bookmarks...")};
        const QString opened = all.size() > 1 ? all[1].state.query : QString();
        const QStringList onOne = workItem ? menuOf(window.bookmarkTree(), window.bookmarkTree()->visualItemRect(workItem->child(0)->child(0)).center(), QStringLiteral("&Open")) : QStringList();
        const bool wentThere = window.query() == opened;
        const QStringList beside = menuOf(window.bookmarkTree(), QPoint(5, window.bookmarkTree()->viewport()->height() - 2), QString());
        check(onOne == QStringList{QStringLiteral("bookmarkSidebarMenu"), QStringLiteral("&Open"), QStringLiteral("&Edit...")} + common && wentThere &&
                  beside == QStringList{QStringLiteral("bookmarkSidebarMenu")} + common,
              "a right click in the Bookmarks sidebar opens or edits a bookmark, and has the commands of the Bookmarks menu");
        // The tree reads the disk in a thread of its own.
        for (int i = 0; i < 200 && !window.folderTree()->indexAt(QPoint(30, 5)).isValid(); ++i) {
            QThread::msleep(20);
            QCoreApplication::processEvents();
        }
        const QModelIndex one = window.folderTree()->indexAt(QPoint(30, 5));
        const QPoint at = window.folderTree()->visualRect(one).center();
        const QStringList onFolder = menuOf(window.folderTree(), at, QStringLiteral("Search in Everywhere"));
        const QString below = window.searchQuery();
        menuOf(window.folderTree(), at, QStringLiteral("Explore in Everywhere"));
        const QString directly = window.searchQuery();
        if (!below.contains(QStringLiteral("infolder:")) || !directly.contains(QStringLiteral("parent:")) || onFolder.size() != 5)
            std::printf("  folder menu: \"%s\", \"%s\", \"%s\"\n", qPrintable(onFolder.join(QLatin1Char('|'))), qPrintable(below), qPrintable(directly));
        check(onFolder.size() == 5 && onFolder.first() == QStringLiteral("folderSidebarMenu") && onFolder.last() == QStringLiteral("P&roperties") &&
                  below.contains(QStringLiteral("infolder:")) && directly.contains(QStringLiteral("parent:")) && window.query() == opened,
              "a right click on a folder of the Folders sidebar searches or explores it, and has its Properties");
        window.folderTree()->clearSelection();
        window.bookmarksDock()->setVisible(dockShown);
        window.foldersDock()->setVisible(foldersShown);
        window.setVisible(windowShown);
        window.setQuery(queryBefore);
        // Put back what the rest of the test expects.
        if (!all.isEmpty()) saveBookmarks({all[0]});
    }
}

void section28(WindowTestContext &ctx) {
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
        // Behavior: what matched, the title, the launcher, units and dates.
        using namespace Behavior;
        {
            const auto marked = [](const QString &search, const QString &path, int options) {
                const int name = static_cast<int>(path.lastIndexOf(QLatin1Char('/'))) + 1;
                QString out = path.mid(name);
                const auto ranges = Marks::inName(path, name, Marks::of(search, options));
                for (auto r = ranges.crbegin(); r != ranges.crend(); ++r) out.insert(r->first + r->second, QLatin1Char('*')).insert(r->first, QLatin1Char('*'));
                return out;
            };
            QStringList wrong;
            int rows = 0;
            QFile table(QStringLiteral(":/tests/marks.tsv"));
            const bool open = table.open(QIODevice::ReadOnly);
            for (const QString &line : QString::fromUtf8(table.readAll()).remove(QLatin1Char('\r')).split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
                const QStringList row = line.split(QLatin1Char('\t'));
                if (line.startsWith(QLatin1Char('#')) || row.size() != 3) continue;
                ++rows;
                if (const QString got = marked(row[0], row[1], 0); got != row[2]) wrong << line + QStringLiteral(" -> ") + got;
            }
            for (const QString &line : std::as_const(wrong)) std::printf("  marks: %s\n", qPrintable(line));
            check(open && rows > 50 && wrong.isEmpty(), "what is marked in names is what Everything marks");
            using namespace Marks;
            check(marked(QStringLiteral("Notes"), QStringLiteral("notes Notes"), MatchCase) == QStringLiteral("notes *Notes*") &&
                      marked(QStringLiteral("^n|t$"), QStringLiteral("notes.txt"), Regex) == QStringLiteral("*n*otes.tx*t*") &&
                      marked(QStringLiteral("sub notes"), QStringLiteral("/sub/notes.txt"), MatchPath) == QStringLiteral("*notes*.txt") &&
                      marked(QStringLiteral("cafe"), QStringLiteral("caf\u00e9 cafe"), Diacritics) == QStringLiteral("caf\u00e9 *cafe*") &&
                      marked(QStringLiteral("note"), QStringLiteral("notes note"), WholeWord) == QStringLiteral("notes *note*"),
                  "and the options of the Search menu count");
            // A search that would take for ever gives up, whatever it marked.
            QElapsedTimer timer;
            timer.start();
            marked(QStringLiteral("regex:(a+)+$"), QString(200, QLatin1Char('a')) + QLatin1Char('b'), 0);
            marked(QStringLiteral("*a*a*a*a*a*a*a*a*b"), QString(250, QLatin1Char('a')), 0);
            check(timer.elapsed() < 1000, "an expression that would take long is given up");
        }
        QMap<QChar, QString> v = {{QLatin1Char('s'), QStringLiteral("cat")}, {QLatin1Char('t'), QStringLiteral("Everywhere")}, {QLatin1Char('x'), QString()}, {QLatin1Char('o'), QStringLiteral("12")}};
        check(formatTitle(QStringLiteral("$s?{$s - }$t"), v) == QStringLiteral("cat - Everywhere") && formatTitle(QStringLiteral("$x?{($x) }$o items $$5 $q"), v) == QStringLiteral("12 items $5 $q"),
              "the window title follows its format");
        v[QLatin1Char('s')].clear();
        check(formatTitle(QStringLiteral("$s?{$s - }$t"), v) == QStringLiteral("Everywhere"), "and drops what is empty");
        {
            // The delegate draws the matched part in bold: the picture differs from the one without it.
            QStandardItemModel list(1, 1);
            list.setItem(0, 0, new QStandardItem(QStringLiteral("main report.txt")));
            QTableView table;
            table.setModel(&list);
            table.horizontalHeader()->hide();
            table.verticalHeader()->hide();
            table.setColumnWidth(0, 220);
            table.resize(224, 40);
            auto *delegate = new HighlightDelegate(&table);
            table.setItemDelegateForColumn(0, delegate);
            table.show();
            const QImage plainPicture = table.grab().toImage();
            delegate->setMarks(Marks::of(QStringLiteral("report"), 0));
            const QImage boldPicture = table.grab().toImage();
            delegate->setEnabled(false);
            const QImage offPicture = table.grab().toImage();
            check(plainPicture != boldPicture && offPicture == plainPicture, "matched words are drawn in bold, and not when it is switched off");
        }
        // The General and Plug-ins pages follow E0's controls and letters; launchers are written and removed.
        {
            Options start;
            start.startMenuShortcut = true;
            OptionsDialog dialog(start, socket);
            auto pageOf = [&](int number) { dialog.showPage(number); return dialog.findChild<QStackedWidget *>()->currentWidget(); };
            auto letters = [](QWidget *page) {
                QStringList used;
                for (QWidget *widget : page->findChildren<QWidget *>()) {
                    QString text;
                    if (auto *box = qobject_cast<QAbstractButton *>(widget)) text = box->text();
                    else if (auto *label = qobject_cast<QLabel *>(widget)) text = label->text();
                    const int at = text.indexOf(QLatin1Char('&'));
                    if (at >= 0 && at + 1 < text.size()) used << text.mid(at + 1, 1).toLower();
                }
                return used;
            };
            QWidget *general = pageOf(0);
            auto box = [&](QWidget *page, const QString &name) { return page->findChild<QWidget *>(name); };
            auto text = [](QWidget *w) { auto *b = qobject_cast<QAbstractButton *>(w); return b ? b->text() : QString(); };
            const QStringList generalLetters = letters(general);
            check(QSet<QString>(generalLetters.begin(), generalLetters.end()).size() == generalLetters.size(), "no Alt letter is used twice on the General page");
            check(box(general, QStringLiteral("generalLanguage")) && box(general, QStringLiteral("generalLanguage"))->isEnabled() && text(box(general, QStringLiteral("generalDownload"))) == QLatin1String("&Download...") &&
                      text(box(general, QStringLiteral("generalUpdates"))) == QLatin1String("Check for &updates on startup") && text(box(general, QStringLiteral("generalService"))) == QLatin1String("Everywhere Ser&vice") &&
                      text(box(general, QStringLiteral("generalContextMenu"))).contains(QLatin1String("&menu")) && text(box(general, QStringLiteral("generalUrl"))) == QLatin1String("es: URL &protocol") &&
                      text(box(general, QStringLiteral("generalEfu"))) == QLatin1String("EFU &file association"), "General has E0's Language, Download, updates, service, folder menu, URL and EFU controls with E0's letters");
            check(generalLetters.contains(QStringLiteral("s")) && generalLetters.contains(QStringLiteral("t")) && generalLetters.contains(QStringLiteral("e")) && generalLetters.contains(QStringLiteral("l")), "and its start, Start menu and Desktop shortcut letters");
            check(dialog.options().startMenuShortcut && !dialog.options().desktopShortcut, "the shortcut choices round trip through the page");
            QWidget *plugins = pageOf(23);
            const QStringList pluginLetters = letters(plugins);
            check(QSet<QString>(pluginLetters.begin(), pluginLetters.end()) == QSet<QString>({QStringLiteral("e"), QStringLiteral("p"), QStringLiteral("r"), QStringLiteral("d"), QStringLiteral("o"), QStringLiteral("v"), QStringLiteral("l"), QStringLiteral("n"), QStringLiteral("f")}) &&
                      pluginLetters.size() == 9, "Plug-ins has E0's nine letters, once each");
            bool allOff = true;
            for (QWidget *widget : plugins->findChildren<QWidget *>(QString(), Qt::FindDirectChildrenOnly)) if (widget->isEnabled() && (qobject_cast<QAbstractButton *>(widget) || qobject_cast<QListWidget *>(widget))) allOff = false;
#ifdef Q_OS_WIN
            // Plug-ins run in a host process of their own: the page's switch is live.
            Q_UNUSED(allOff);
            check(box(plugins, QStringLiteral("pluginsEnable")) && box(plugins, QStringLiteral("pluginsEnable"))->isEnabled(), "the Plug-ins page can turn plug-ins on");
#else
            check(allOff, "every Plug-ins control is disabled, as Everywhere has no plug-ins on this platform");
#endif
        }
        QTemporaryDir shortcuts;
        const QString menuDir = shortcuts.filePath(QStringLiteral("applications"));
        const bool written = setLauncher(menuDir, QStringLiteral("/usr/local/bin/everywhere"), true);
#ifdef Q_OS_WIN
        const bool executable = true;  // Windows has no executable bit; a .desktop file is never "executable" there
#else
        const bool executable = QFileInfo(menuDir + QStringLiteral("/everywhere.desktop")).isExecutable();
#endif
        check(written && QFile::exists(menuDir + QStringLiteral("/everywhere.desktop")) && executable, "a menu or desktop launcher is written");
        // Read, then close before removing: Windows does not delete a file that is open.
        const auto contents = [](const QString &path) {
            QFile file(path);
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        };
        check(contents(menuDir + QStringLiteral("/everywhere.desktop")).contains("Exec=/usr/local/bin/everywhere") && setLauncher(menuDir, QString(), false) && !QFile::exists(menuDir + QStringLiteral("/everywhere.desktop")) && setLauncher(menuDir, QString(), false), "with the program in it, and removed again, twice without trouble");
        QTemporaryDir login;
        const QString dir = login.filePath(QStringLiteral("autostart"));
        check(setAutostart(dir, QStringLiteral("/usr/local/bin/everywhere"), true) && QFile::exists(dir + QStringLiteral("/everywhere.desktop")), "a launcher is written for login");
        check(contents(dir + QStringLiteral("/everywhere.desktop")).contains("Exec=/usr/local/bin/everywhere") && setAutostart(dir, QString(), false) && !QFile::exists(dir + QStringLiteral("/everywhere.desktop")), "with the program in it, and removed again");
        {
            // Everything's date letters, on a Monday morning and evening in local time with a fraction of a second.
            const auto fileTimeOf = [](const QDateTime &local, int ticks) { return (local.toSecsSinceEpoch() + 11644473600LL) * 10000000LL + ticks; };
            const qint64 morning = fileTimeOf(QDateTime(QDate(2005, 3, 7), QTime(9, 5, 4)), 1234567);
            const qint64 evening = fileTimeOf(QDateTime(QDate(2005, 3, 7), QTime(21, 5, 4)), 70);
            const QLocale locale;
            const QString shortMonth = locale.monthName(3, QLocale::ShortFormat);
            const QString days = formatDate(morning, QStringLiteral("d dd ddd dddd")), months = formatDate(morning, QStringLiteral("M MM MMM MMMM"));
            const QString years = formatDate(morning, QStringLiteral("y yy yyyy"));
            if (days != QStringLiteral("7 07 %1 %2").arg(locale.dayName(1, QLocale::ShortFormat), locale.dayName(1, QLocale::LongFormat)) ||
                months != QStringLiteral("3 03 %1 %2").arg(shortMonth, locale.monthName(3, QLocale::LongFormat)) || years != QStringLiteral("5 05 2005"))
                std::printf("  dates: %s / %s / %s\n", qPrintable(days), qPrintable(months), qPrintable(years));
            check(days == QStringLiteral("7 07 %1 %2").arg(locale.dayName(1, QLocale::ShortFormat), locale.dayName(1, QLocale::LongFormat)) &&
                      months == QStringLiteral("3 03 %1 %2").arg(shortMonth, locale.monthName(3, QLocale::LongFormat)) && years == QStringLiteral("5 05 2005"),
                  "Everything's day, month and year letters");
            const QString clock = formatDate(morning, QStringLiteral("h hh H HH m mm s ss")), late = formatDate(evening, QStringLiteral("h hh H HH"));
            if (clock != QStringLiteral("9 09 9 09 5 05 4 04") || late != QStringLiteral("9 09 21 21")) std::printf("  times: %s / %s\n", qPrintable(clock), qPrintable(late));
            check(clock == QStringLiteral("9 09 9 09 5 05 4 04") && late == QStringLiteral("9 09 21 21"),
                  "Everything's hour, minute and second letters, h and hh on a 12-hour clock without tt");
            const QString markers = formatDate(morning, QStringLiteral("t tt")) + QLatin1Char('|') + formatDate(evening, QStringLiteral("tt"));
            const QString fractions = formatDate(morning, QStringLiteral("SSS SSSSSSS")) + QLatin1Char('|') + formatDate(evening, QStringLiteral("SSSSSSS"));
            const QString era = formatDate(morning, QStringLiteral("gg")), quoted = formatDate(morning, QStringLiteral("'d at' ''yy"));
            if (fractions != QStringLiteral("123 1234567|0000070") || quoted != QStringLiteral("d at '05") || era.isEmpty())
                std::printf("  markers: %s, fractions: %s, era: %s, quoted: %s\n", qPrintable(markers), qPrintable(fractions), qPrintable(era), qPrintable(quoted));
            check(markers == locale.amText().left(1) + QLatin1Char(' ') + locale.amText() + QLatin1Char('|') + locale.pmText() && fractions == QStringLiteral("123 1234567|0000070") &&
                      !era.isEmpty() && !era.contains(QLatin1Char('g')) && quoted == QStringLiteral("d at '05"),
                  "the AM/PM letters, the era, fractions of a second to the tick and quoted text");
            check(formatDate(morning, QStringLiteral("dd MMM yyyy h:mm tt")) == QStringLiteral("07 %1 2005 9:05 %2").arg(shortMonth, locale.amText()) &&
                      formatDate(0, QStringLiteral("yyyy")).isEmpty(),
                  "dates follow Everything's letters");
            {
                // Settings of 1.0.0 have its defaults in them; what is chosen since stays.
                QTemporaryDir folder;
                QSettings old(folder.filePath(QStringLiteral("old.conf")), QSettings::IniFormat);
                old.setValue(QStringLiteral("options/dateFormat"), 0);
                old.setValue(QStringLiteral("options/dragAction"), 0);
                old.setValue(QStringLiteral("options/selectExtensionWhenRenaming"), true);
                Options o = Options::loadFrom(old);
                const bool moved = !o.selectExtensionWhenRenaming && o.dateFormat == Options().dateFormat && o.dragAction == Options().dragAction;
                o.dateFormat = 0;
                o.dragAction = 0;
                o.selectExtensionWhenRenaming = true;
                o.saveTo(old);
                const Options kept = Options::loadFrom(old);
                old.remove(QStringLiteral("options/systemDefaults"));
                old.setValue(QStringLiteral("options/dateFormat"), 2);
                old.setValue(QStringLiteral("options/dragAction"), 1);
                const Options chosen = Options::loadFrom(old);
                check(moved && kept.selectExtensionWhenRenaming && kept.dateFormat == 0 && kept.dragAction == 0 && chosen.dateFormat == 2 && chosen.dragAction == 1,
                      "saved defaults of 1.0.0 become the system's way once, and what was chosen stays");
            }
            {
                // Dates and numbers are as the system writes them, until an option says otherwise.
                const QLocale before;
                const Options fresh;
                const qint64 moment = (QDateTime(QDate(2027, 1, 2), QTime(15, 4, 5)).toSecsSinceEpoch() + 11644473600LL) * 10000000;
                const auto written = [&](const char *name) {
                    QLocale::setDefault(QLocale(QString::fromLatin1(name)));
                    ResultModel::setStandards(0, QString());
                    ResultModel::setDisplay(Options::SizeBytes, fresh.dateFormat, fresh.thousands);
                    QString text = ResultModel::formatTime(moment) + QLatin1Char('|') + ResultModel::formatSize(1234567);
                    // French and English put narrow and no-break spaces there.
                    for (const char16_t space : {u'\u00a0', u'\u202f'}) text.replace(QChar(space), QLatin1Char(' '));
                    return text;
                };
                const QStringList got{written("fr_FR"), written("en_US"), written("de_DE"), written("sv_SE")};
                const QStringList want{QStringLiteral("02/01/2027 15:04|1 234 567"), QStringLiteral("1/2/2027 3:04 PM|1,234,567"), QStringLiteral("02.01.2027 15:04|1.234.567"),
                                       QStringLiteral("2027-01-02 15:04|1 234 567")};
#ifdef Q_OS_WIN
                // (A name of a locale gets Qt's own formats there, whose years have two digits.)
                const bool same = got[0] == want[0] && got[3] == want[3];
#else
                const bool same = got == want;
#endif
                if (!same) std::printf("  written: %s\n", qPrintable(got.join(QStringLiteral(" ; "))));
                check(same, "dates and numbers are written as the system writes them");
                QLocale::setDefault(before);
                ResultModel::setDisplay(window.options().sizeFormat, window.options().dateFormat, window.options().thousands);
            }
            ResultModel::setStandards(0, QStringLiteral("yyyy-MM-dd HH:mm:ss.SSSSSSS"));
            const QString column = ResultModel::formatTime(morning);
            ResultModel::setStandards(0, QString());
            if (column != QStringLiteral("2005-03-07 09:05:04.1234567")) std::printf("  date column: %s\n", qPrintable(column));
            check(column == QStringLiteral("2005-03-07 09:05:04.1234567"), "the date columns use the custom date format, to the 100 ns tick");
        }
        ResultModel::setDisplay(1, 0, false);
        ResultModel::setStandards(2, QString());
        const QString metric = ResultModel::formatSize(1500);
        ResultModel::setStandards(1, QString());
        const QString iec = ResultModel::formatSize(1536);
        ResultModel::setStandards(0, QString());
        check(metric.endsWith(QStringLiteral(" kB")) && metric.startsWith(QLatin1Char('1')) && iec.endsWith(QStringLiteral("KiB")) && ResultModel::formatSize(1536).endsWith(QStringLiteral("KB")), "sizes follow the unit standard");
        ResultModel::setDisplay(0, 0, true);
    }
}

void section29(WindowTestContext &ctx) {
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
        Options behaving;
        behaving.hideResultsWhenEmpty = true;
        behaving.titleFormat = QStringLiteral("$o objects - $t");
        behaving.sizeLargestFirst = false;
        behaving.quoteCopiedPaths = true;
        OptionsDialog dialog(behaving, socket);
        check(dialog.options() == behaving, "the new Options are kept by the dialog");
        window.applyOptions(behaving);
        window.setQuery(QString());
        settle([&] { window.runSearch(); });
        check(model->rowCount() == 0, "an empty search shows nothing when asked to");
        check(window.titleText().endsWith(QStringLiteral(" objects - Everywhere")), "the window title uses the format");
        window.setQuery(QStringLiteral("ext:toml"));
        settle([&] { window.runSearch(); });
        settle([&] { window.sortBy(ResultModel::Size); });
        check(view->horizontalHeader()->sortIndicatorOrder() == Qt::AscendingOrder, "sorting by size starts with the smallest when asked to");
        window.selectOnly(0);
        window.copyPaths(false);
        check(QApplication::clipboard()->text().startsWith(QLatin1Char('"')) && QApplication::clipboard()->text().endsWith(QLatin1Char('"')), "copied paths are quoted when asked to");
        window.applyOptions(Options());
        settle([&] { window.sortBy(ResultModel::Name); });
    }
}

void section30(WindowTestContext &ctx) {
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
        std::vector<std::tuple<quint64, quint64, int>> seen;
        // The connection ends with the loop, on every way out of here: left on, it wrote into `seen` after its end (#107).
        QEventLoop loop;
        const auto connection = QObject::connect(model, &ResultModel::searchProgress, &loop, [&](quint64 done, quint64 total, int phase) { seen.emplace_back(done, total, phase); });
        // A needle nobody searched for before: what was read is cached, and a cached search is quick.
#ifdef Q_OS_WIN
        // Small files: of large ones that are in memory the most a search may read (2 GiB) is read in a second.
        const QString sizes = QStringLiteral("size:1..8kb");
#else
        const QString sizes = QStringLiteral("size:>100kb");
#endif
        window.setQuery(sizes + QStringLiteral(" content:zq%1x").arg(QDateTime::currentMSecsSinceEpoch()));
        bool finished = false, cancelled = false;
        QString why;
        const auto done = QObject::connect(model, &ResultModel::searchFinished, &loop, [&](bool ok, const QString &error, qint64) {
            if (std::exchange(finished, true)) return;  // the search that waited runs at once, and can end before the loop does
            cancelled = !ok && error == QStringLiteral("cancelled");
            why = error;
            loop.quit();
        });
        window.runSearch();
        // Wait for a progress frame with a total, up to ten seconds.
        QTimer poll;
        QElapsedTimer waited;
        waited.start();
        QObject::connect(&poll, &QTimer::timeout, &loop, [&] {
            bool total = false;
            for (const auto &[d, t, p] : seen) total |= t > 0;
            if ((total && window.progressBar()->isVisible()) || finished || waited.elapsed() > 10000) loop.quit();
        });
        poll.start(50);
        loop.exec();
        poll.stop();
        bool total = false, grew = false;
        quint64 first = 0;
        for (const auto &[d, t, p] : seen) {
            if (t > 0 && !total) first = d;
            total |= t > 0;
            grew |= total && d > first;
        }
        if (finished) {
            // The files are in the cache and the search was quick: there was nothing slow to watch.
            std::printf("ok: (the search finished in under a second here, so progress and cancel were not tried)\n");
        } else {
            check(!seen.empty() && total, "a slow search reports progress with a total");
            check(window.progressBar()->isVisible(), "and the status bar shows the progress bar");
            check(window.statusText() == QStringLiteral("Querying..."), "with Querying... in the status bar");
            // Another window of the same user cancels its own search, which stops this one too.
            QString why;
            QEventLoop meanwhile;
            QTimer::singleShot(300, &meanwhile, &QEventLoop::quit);
            const bool sent = ev::Client::cancelSearches(ctx.socket, &why);
            meanwhile.exec();
            check(sent && !finished && model->isSearching(), "a cancel for all of the user does not end a search that this window did not cancel");
            // Replacing it after a second asks; "Wait" keeps the new search for afterwards, "OK" cancels.
            int asked = 0;
            window.setCancelAsker([&](bool) {
                ++asked;
                return false;
            });
            QEventLoop pause;
            QTimer::singleShot(1200, &pause, &QEventLoop::quit);
            pause.exec();
            // A click on a heading, and another one, is the same search in another order.
            if (!finished) {
                window.headerClicked(ResultModel::Size, false);
                window.headerClicked(ResultModel::Size, false);
                check(asked == 0 && model->isSearching(), "the same search in another order takes its place without a question");
                QEventLoop ordered;
                QTimer::singleShot(600, &ordered, &QEventLoop::quit);
                ordered.exec();
            }
            window.setQuery(QStringLiteral("ext:rs"));
            window.runSearch();
            if (finished) {
                // It ended before the second was up: the prompt and the cancel were not reached.
                std::printf("ok: (the search ended within a second, so the prompt and cancel were not tried)\n");
                window.setCancelAsker([](bool) { return true; });
                QObject::disconnect(done);
                QObject::disconnect(connection);
            } else {
            check(asked == 1 && !finished, "replacing a search that has run a second asks, and Wait lets it go on");
            window.setCancelAsker([](bool) { return true; });
            waited.restart();
            window.cancelQuery();
            if (!finished) loop.exec();
            if (!finished || !cancelled) std::fprintf(stderr, "cancel diagnostic: finished=%d error=%s elapsed=%lldms searching=%d\n", finished, qPrintable(why), static_cast<long long>(waited.elapsed()), model->isSearching());
            check(finished && cancelled, "cancelling stops it with the error cancelled");
            QObject::disconnect(done);
            QObject::disconnect(connection);
            // The search that was waiting runs after it.
            QEventLoop after;
            bool ran = false;
            const auto c2 = QObject::connect(model, &ResultModel::searchFinished, &after, [&](bool ok, const QString &, qint64) {
                if (ok) {
                    ran = true;
                    after.quit();
                }
            });
            QTimer::singleShot(20000, &after, &QEventLoop::quit);
            if (!model->isSearching() || true) after.exec();
            QObject::disconnect(c2);
            check(ran && window.query() == QStringLiteral("ext:rs") && !window.progressBar()->isVisible(), "and the search that waited runs afterwards");
            (void)grew;
            // Someone who goes on typing is not asked: the new text takes the place of the slow search.
            asked = 0;
            window.setCancelAsker([&](bool) {
                ++asked;
                return false;
            });
            window.setQuery(sizes + QStringLiteral(" content:zr%1x").arg(QDateTime::currentMSecsSinceEpoch()));
            window.runSearch();
            waited.restart();
            while (waited.elapsed() < 1300 && model->isSearching()) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
            const bool slow = model->isSearching();
            window.searchBox()->setText(QStringLiteral("ext:toml"));
            waited.restart();
            while (waited.elapsed() < 5000 && (model->isSearching() || model->rowCount() == 0 || !model->index(0, ResultModel::Name).data().toString().endsWith(QLatin1String(".toml"))))
                QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
            if (!slow) std::printf("ok: (the second slow search ended within a second, so typing over it was not tried)\n");
            else check(asked == 0 && waited.elapsed() < 3000, "typing on takes the place of a slow search without a question");
            window.setCancelAsker([](bool) { return true; });
            }
        }
        window.setQuery(QString());
        settle([&] { window.sortBy(ResultModel::Name); });
        // The question goes away by itself when the search it is about ends.
        {
            window.setCancelAsker({});
            QElapsedTimer open;
            open.start();
            QTimer::singleShot(300, model, [&] { emit model->searchFinished(true, QString(), 1); });
            QTimer::singleShot(5000, &window, [] {
                if (QWidget *box = QApplication::activeModalWidget()) box->close();
            });
            check(window.confirmCancelQuery() && open.elapsed() < 4000, "the question to cancel a search goes away when that has ended");
            window.setCancelAsker([](bool) { return true; });
        }
        // The other way around is the same files: they stay on screen until the new order is there.
        const int rows = model->rowCount();
        window.headerClicked(ResultModel::Name, false);
        QElapsedTimer slowly;
        slowly.start();
        while (model->searchingFor() < 400 && slowly.elapsed() < 500 && model->isSearching()) QThread::msleep(10);
        if (model->isSearching()) emit model->searchProgress(0, 0, 1);
        check(rows > 0 && model->rowCount() == rows, "and the files stay on screen while their order is turned around");
        settle([&] { window.sortBy(ResultModel::Name); });
    }
}

void section31(WindowTestContext &ctx) {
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
        window.setQuery(QStringLiteral("ext:h"));
        settle([&] { window.runSearch(); });
        int resets = 0;
        const auto c = QObject::connect(model, &QAbstractItemModel::modelReset, [&] { ++resets; });
        const QString name = model->loadedRow(0) ? QString::fromUtf8(model->loadedRow(0)->name()) : QString();  // none without a service
        settle([&] { window.refreshKeepingSelection(); });
        check(resets == 0 && model->rowCount() > 0 && model->loadedRow(0) && QString::fromUtf8(model->loadedRow(0)->name()) == name, "a refresh puts the new rows in place without emptying the list");
        window.setQuery(QStringLiteral("ext:rs"));
        settle([&] { window.runSearch(); });
        check(resets == 1, "while a different search replaces it");
        QObject::disconnect(c);
        window.setQuery(QString());
        settle([&] { window.runSearch(); });
        model->waitForRow(300);  // the second page
        for (int i = 0; i < 300 && !(model->loadedRow(100) && model->loadedRow(300) && model->loadedRow(600)); ++i) {
            QEventLoop pause;
            QTimer::singleShot(100, &pause, &QEventLoop::quit);
            pause.exec();
            model->data(model->index(300, ResultModel::Name), Qt::DisplayRole);  // asks again, as a repaint would
        }
        check(model->loadedRow(100) && model->loadedRow(300) && model->loadedRow(600), "asking for a page also fetches the ones either side");
        // A row about to be painted is there at once: no empty frame first, as when the list is dragged far.
        // (The window waits for it a moment only, and after a slow one not at all for 2 seconds: on a busy computer once in
        // a few times is enough.)
        bool there = false;
        for (int attempt = 0; attempt < 10 && !there; ++attempt) {
            if (attempt > 0) {
                QEventLoop pause;
                QTimer::singleShot(2200, &pause, &QEventLoop::quit);
                pause.exec();
                settle([&] { window.runSearch(); });
            }
            const int far = model->rowCount() * 3 / 4;
            there = !model->data(model->index(far, ResultModel::Name), Qt::DisplayRole).toString().isEmpty() && !model->data(model->index(far, ResultModel::Path), Qt::DisplayRole).toString().isEmpty();
        }
        check(there, "a row far down the list is there the moment it is asked for");
    }
}

void section32(WindowTestContext &ctx) {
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
#ifndef Q_OS_WIN
    // Settings that cannot be written: said, and what is in the file stays.
    if (::getuid() != 0) {
        QTemporaryDir place;
        const QString path = place.filePath(QStringLiteral("Everywhere.conf")), before = AppSettings::file();
        QFile file(path);
        const bool made = file.open(QIODevice::WriteOnly) && file.write("[General]\nkept=1\n") > 0;
        file.close();
        AppSettings::file() = path;
        window.showMessage(QString(), false);
        window.checkSettingsFile();
        const bool quiet = !window.statusBar()->findChild<QLabel *>(QString(), Qt::FindDirectChildrenOnly)->text().contains(path);
        file.setPermissions(QFile::ReadOwner);
        window.checkSettingsFile();
        bool said = false;
        for (const QLabel *label : window.statusBar()->findChildren<QLabel *>()) said |= label->text().contains(path);
        AppSettings().setValue(QStringLiteral("kept"), 2);
        AppSettings::file() = before;
        const bool kept = file.open(QIODevice::ReadOnly) && file.readAll().contains("kept=1");
        check(made && quiet && said && kept, "a settings file that cannot be written is said and left as it is");
    }
#endif
    // What a dialog exports takes the place of the old file when it is whole, and a failure is said.
    {
        QTemporaryDir place;
        const QString path = place.filePath(QStringLiteral("a.csv"));
        const bool saved = Files::save(&window, QStringLiteral("Export"), path, "one") && Files::save(&window, QStringLiteral("Export"), path, "two");
        QFile file(path);
        const bool whole = file.open(QIODevice::ReadOnly) && file.readAll() == "two";
        bool told = false;
        QTimer::singleShot(100, &window, [&told] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            told = box && !box->text().isEmpty();
            if (box) box->reject();
        });
        const bool refused = !Files::save(&window, QStringLiteral("Export"), place.filePath(QStringLiteral("none/a.csv")), "three");
        check(saved && whole && refused && told, "an export that cannot be written says so");
    }
    // The first start of the service: how many drives it has read, until it has them all.
    {
        auto *drives = window.findChild<QLabel *>(QStringLiteral("drivesLabel"));
        emit window.model()->drivesRead(1, 3);
        const bool said = drives && !drives->isHidden() && drives->text() == QStringLiteral("Indexing drives: 1 of 3");
        emit window.model()->drivesRead(0, 0);
        check(said && drives->isHidden(), "the status bar says how many drives are read while the service reads them for the first time");
    }
    {
        for (int i = 0; i < 600 && model->isLoading(); ++i) {  // what the checks before asked for
            QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
            QThread::msleep(50);
        }
        bool seen = false;
        const auto connection = QObject::connect(model, &ResultModel::loadingChanged, [&](bool on) { seen |= on; });
        window.setQuery(QStringLiteral("ext:rs"));
        bool during = false;
        settle([&] {
            window.runSearch();
            during = model->isLoading();
        });
        check(during, "the model is loading while a search is out");
        for (int i = 0; i < 600 && model->isLoading(); ++i) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
            QThread::msleep(50);
        }
        check(seen && !model->isLoading(), "and is not once its rows have come");
        QObject::disconnect(connection);
        window.setQuery(QString());
    }
}

void section33(WindowTestContext &ctx) {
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
        QStringList names;
        for (QAction *top : window.menuBar()->actions()) names << QString(top->text()).remove(QLatin1Char('&'));
        const int at = names.indexOf(QStringLiteral("History"));
        check(at == names.indexOf(QStringLiteral("Index")) + 1 && at == names.indexOf(QStringLiteral("Bookmarks")) - 1, "the History menu sits between Index and Bookmarks");
        QStringList items;
        for (QAction *a : window.menuBar()->actions()[at]->menu()->actions()) items << QString(a->text()).remove(QLatin1Char('&'));
        {
            // The menu as E0 lays it out (separators are empty names); the trail of searches follows.
            const QStringList canonical = {QStringLiteral("Back"), QStringLiteral("Forward"), QStringLiteral("Home"), QString(), QStringLiteral("Find Search History..."),
                                           QStringLiteral("Organize Search History..."), QString(), QStringLiteral("Restore Previous Session"), QStringLiteral("Recently Closed Tabs"),
                                           QStringLiteral("Recently Closed Windows"), QString()};
            check(items.mid(0, canonical.size()) == canonical, "the History menu has E0's entries in E0's order");
        }
        QList<QAction *> inside = window.searchBox()->findChildren<QAction *>();
        window.setQuery(QString());
        const QString emptyTip = window.searchIconAction()->toolTip();
        window.setQuery(QStringLiteral("abc"));
        check(emptyTip == QStringLiteral("Search") && window.searchIconAction()->toolTip() == QStringLiteral("Clear the search") && !inside.isEmpty(), "the search box's icon is a magnifier, and an X while there is text");
        window.searchIconAction()->trigger();
        check(window.searchBox()->text().isEmpty(), "and clicking the X clears the search");
        window.setQuery(QString());
        check(items.contains(QStringLiteral("Restore Previous Session")) && items.contains(QStringLiteral("Recently Closed Tabs")), "History also has Restore Previous Session and Recently Closed Tabs");
        // Closed tabs come back from the menu; the previous session comes back once.
        const int tabsBefore = window.tabCount();
        window.newTab();
        window.setQuery(QStringLiteral("closedtabprobe"));
        window.closeTab(window.tabCount() - 1);
        check(window.tabCount() == tabsBefore, "closing a tab with a search in it");
        window.menuBar()->actions()[at]->menu()->aboutToShow();
        check(window.closedTabsMenu()->isEnabled() && !window.closedTabsMenu()->actions().isEmpty() && window.closedTabsMenu()->actions().first()->text() == QStringLiteral("closedtabprobe"),
              "puts it first in Recently Closed Tabs");
        window.closedTabsMenu()->actions().first()->trigger();
        check(window.tabCount() == tabsBefore + 1 && window.searchBox()->text() == QStringLiteral("closedtabprobe"), "and clicking it opens the tab again with its search");
        window.menuBar()->actions()[at]->menu()->aboutToShow();
        check(window.closedTabsMenu()->actions().isEmpty() || window.closedTabsMenu()->actions().first()->text() != QStringLiteral("closedtabprobe"), "a reopened tab leaves the list");
        window.closeTab(window.tabCount() - 1);
        window.setPreviousSession({});
        check(!window.restoreSessionAction()->isEnabled(), "Restore Previous Session is off with no session");
        TabState one, two;
        one.query = QStringLiteral("sessionprobe one");
        two.query = QStringLiteral("sessionprobe two");
        window.setPreviousSession({one, two});
        check(window.restoreSessionAction()->isEnabled(), "and on when the last run left tabs");
        window.restoreSessionAction()->trigger();
        check(window.tabCount() >= 2 && window.searchBox()->text() == QStringLiteral("sessionprobe one") && !window.restoreSessionAction()->isEnabled(),
              "restoring opens them and turns it off for this run");
        while (window.tabCount() > tabsBefore) window.closeTab(window.tabCount() - 1);
        window.setQuery(QString());
        QStringList topNames;
        for (QAction *top : window.menuBar()->actions()) topNames << QString(top->text()).remove(QLatin1Char('&'));
        check(topNames.last() == QStringLiteral("Help"), "Help is the last menu");
        QStringList helpItems;
        for (QAction *a : window.menuBar()->actions().last()->menu()->actions()) helpItems << QString(a->text()).remove(QLatin1Char('&'));
        check(helpItems == QStringList({QStringLiteral("Everywhere Help"), QStringLiteral("Search Syntax"), QStringLiteral("Regular Expression Syntax"), QStringLiteral("Command Line Options"), QString(),
                                        QStringLiteral("Troubleshooting Information"), QStringLiteral("Bug Report..."), QString(), QStringLiteral("Everywhere Website"), QStringLiteral("Check for Updates..."),
                                        QStringLiteral("Donate"), QString(), QStringLiteral("About Everywhere")}),
              "the Help menu has E0's entries in E0's order");
        check(MainWindow::projectUrl(QString()).toString() == QStringLiteral("https://github.com/outmanos/everywhere") && MainWindow::projectUrl(QStringLiteral("releases")).path().endsWith(QStringLiteral("/everywhere/releases")),
              "its website, updates, bug report and donate entries go to the project page on GitHub");
        check(helpItems.contains(QStringLiteral("Everywhere Help")) && helpItems.contains(QStringLiteral("Search Syntax")) && helpItems.contains(QStringLiteral("Regular Expression Syntax")) &&
                  helpItems.contains(QStringLiteral("Command Line Options")) && helpItems.contains(QStringLiteral("Troubleshooting Information")) && helpItems.contains(QStringLiteral("About Everywhere")),
              "with help, the two syntax pages, the command line options, troubleshooting information and About");
        // The File menu in E0's order (separators are empty names), Recent File Lists, Copy Property and the commands that left it.
        {
            QStringList file;
            for (QAction *a : window.menuBar()->actions()[0]->menu()->actions()) file << QString(a->text()).remove(QLatin1Char('&'));
            const QStringList canonical = {QStringLiteral("New Tab"), QStringLiteral("New Window"), QStringLiteral("New Window with This Layout"), QStringLiteral("Open File List..."), QStringLiteral("Recent File Lists"), QStringLiteral("Close File List"),
                                           QStringLiteral("Close Window"), QStringLiteral("Close Tab"), QString(), QStringLiteral("Export..."), QString(), QStringLiteral("Open"), QStringLiteral("Open Path"),
                                           QStringLiteral("Search in Everywhere"), QString(), QStringLiteral("Copy Property"), QStringLiteral("Copy Full Path"), QString(), QStringLiteral("Set Run Count..."), QString(),
                                           QStringLiteral("Create Shortcut"), QStringLiteral("Delete"), QStringLiteral("Rename"), QStringLiteral("Properties"), QString(), QStringLiteral("Read Extended Information"),
                                           QString(), QStringLiteral("Exit")};
            check(file == canonical, "the File menu has E0's entries in E0's order");
            QSettings s;
            s.setValue(QStringLiteral("recentFileLists"), QStringList({QStringLiteral("/a/one.efu"), QStringLiteral("/b/two.efu")}));
            window.recentFileListsMenu()->aboutToShow();
            QStringList recent;
            for (QAction *a : window.recentFileListsMenu()->actions()) recent << a->text();
            check(window.recentFileListsMenu()->isEnabled() && recent == QStringList({QStringLiteral("/a/one.efu"), QStringLiteral("/b/two.efu"), QString(), QStringLiteral("Clear Recent File Lists")}),
                  "Recent File Lists lists the lists opened, a line and Clear Recent File Lists");
            window.recentFileListsMenu()->actions().last()->trigger();
            check(!window.recentFileListsMenu()->isEnabled() && !QSettings().contains(QStringLiteral("recentFileLists")), "which empties it");
            window.setQuery(QStringLiteral("ext:rs"));
            settle([&] { window.runSearch(); });
            if (window.model()->rowCount() > 0 && window.model()->waitForRow(0)) {
                window.selectOnly(0);
                window.copyPropertyMenu()->aboutToShow();
                QStringList props;
                for (QAction *a : window.copyPropertyMenu()->actions()) props << QString(a->text()).remove(QLatin1Char('&'));
                check(props.value(0) == QStringLiteral("Name") && props.contains(QStringLiteral("Path")) && props.last() == QStringLiteral("Copy as TSV"), "Copy Property lists the shown columns and Copy as TSV");
                window.copyProperty(ResultModel::Name);
                const QString name = QApplication::clipboard()->text();
                check(!name.isEmpty() && name == window.model()->data(window.model()->index(0, ResultModel::Name), Qt::DisplayRole).toString(), "Copy Property > Name puts the name on the clipboard");
                window.copyProperty(-1);
                check(QApplication::clipboard()->text().startsWith(name + QLatin1Char('\t')), "and Copy as TSV puts the shown columns, tab separated");
            }
        }
        // The Edit menu in E0's order, and the rename formats, Go To, Invert Selection and the Find bar.
        {
            QStringList editNames;
            for (QAction *a : window.menuBar()->actions()[1]->menu()->actions()) editNames << QString(a->text()).remove(QLatin1Char('&'));
            const QStringList canonical = {QStringLiteral("Undo"), QStringLiteral("Redo"), QStringLiteral("Undo History..."), QString(), QStringLiteral("Cut"), QStringLiteral("Copy"), QStringLiteral("Paste"), QString(),
                                           QStringLiteral("Copy to Folder..."), QStringLiteral("Move to Folder..."), QString(), QStringLiteral("Select All"), QStringLiteral("Invert Selection"), QString(),
                                           QStringLiteral("Find..."), QStringLiteral("Find Next"), QStringLiteral("Go To..."), QString(), QStringLiteral("Advanced")};
            check(editNames.mid(0, canonical.size()) == canonical, "the Edit menu has E0's entries in E0's order");
            QStringList advanced;
            for (QAction *a : window.menuBar()->actions()[1]->menu()->actions())
                if (a->menu()) {
                    for (QAction *b : a->menu()->actions()) advanced << QString(b->text()).remove(QLatin1Char('&'));
                }
            check(advanced == QStringList({QStringLiteral("Advanced Copy to Folder..."), QStringLiteral("Advanced Move to Folder..."), QStringLiteral("Advanced Rename..."), QString(), QStringLiteral("Set File Time...")}),
                  "Advanced holds the advanced copy, move, rename and Set File Time");
            {
                // With nothing selected the three open all the same, with nothing to do; Set File Time waits.
                window.view()->clearSelection();
                QStringList opened;
                QMenu *edit = window.menuBar()->actions()[1]->menu();
                emit edit->aboutToShow();
                for (QAction *a : edit->actions())
                    if (a->menu())
                        for (QAction *b : a->menu()->actions()) {
                            if (b->isSeparator()) continue;
                            if (!a->isEnabled() || !b->isEnabled()) { opened << QStringLiteral("off"); continue; }
                            QTimer::singleShot(0, &window, [&] {
                                auto *dialog = qobject_cast<AdvancedRenameDialog *>(QApplication::activeModalWidget());
                                opened << (dialog && dialog->oldBox()->currentText() == QStringLiteral("%1") && dialog->newNames().isEmpty() && !dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->isEnabled() ? QStringLiteral("empty") : QStringLiteral("other"));
                                if (auto *any = qobject_cast<QDialog *>(QApplication::activeModalWidget())) any->reject();
                            });
                            b->trigger();
                        }
                check(opened == QStringList({QStringLiteral("empty"), QStringLiteral("empty"), QStringLiteral("empty"), QStringLiteral("off")}), "Advanced Copy, Move and Rename open with nothing selected, and OK is off then");
            }
            EditDialogs::RenameRules rules;
            rules.oldFormat = QStringLiteral("hello-%1.txt");
            rules.newFormat = QStringLiteral("bye-%1.md");
            check(EditDialogs::renamed(QStringLiteral("hello-world.txt"), rules) == QStringLiteral("bye-world.md"), "a rename with %1 uses what the variable matched");
            rules.newFormat = QStringLiteral("<uppercase:%1>-$number:of$count:-100%%");
            check(EditDialogs::renamed(QStringLiteral("hello-world.txt"), rules, 2, 5) == QStringLiteral("WORLD-2of5-100%"), "a new format can use the order, the count, case conversion and a percent sign");
            rules.oldFormat = QStringLiteral("(\\d+)-(\\w+)");
            rules.newFormat = QStringLiteral("\\2_\\1");
            rules.regex = true;
            rules.ignoreExtension = true;
            check(EditDialogs::renamed(QStringLiteral("2024-notes.txt"), rules) == QStringLiteral("notes_2024.txt"), "with regular expressions it uses the groups, and can leave the extension alone");
            rules.regex = false;
            rules.ignoreExtension = true;
            rules.oldFormat = QStringLiteral("CAFE");
            rules.newFormat = QStringLiteral("tea");
            rules.matchDiacritics = false;
            check(EditDialogs::renamed(QStringLiteral("caf\u00e9.txt"), rules) == QStringLiteral("tea.txt") && !EditDialogs::findRanges(QStringLiteral("Caf\u00e9"), QStringLiteral("cafe"), false, false).isEmpty() &&
                      EditDialogs::findRanges(QStringLiteral("Caf\u00e9"), QStringLiteral("cafe"), false, true).isEmpty(),
                  "case and accents are ignored unless asked for");
            window.setQuery(QStringLiteral("ext:rs"));
            settle([&] { window.runSearch(); });
            if (window.model()->rowCount() >= 5 && window.model()->waitForRow(0)) {
                const int total = window.model()->rowCount();
                window.selectOnly(0);
                window.invertSelection();
                check(window.view()->selectionModel()->selectedRows().size() == total - 1 && !window.view()->selectionModel()->isRowSelected(0) && window.view()->selectionModel()->isRowSelected(1), "Invert Selection selects what was not selected");
                window.goToResult(3);
                check(window.view()->currentIndex().row() == 2 && window.selectedCount() == 1, "Go To selects the result by its number");
                const QString name = window.model()->data(window.model()->index(4, ResultModel::Name), Qt::DisplayRole).toString();
                window.selectOnly(0);
                window.showFindBar();
                window.findBar()->setText(name.left(4));
                const int found = window.view()->currentIndex().row();
                const QString foundName = window.model()->data(window.model()->index(found, ResultModel::Name), Qt::DisplayRole).toString();
                check(window.findBar()->isVisible() && foundName.contains(name.left(4), Qt::CaseInsensitive), "the Find bar moves to the first result with its text in the name");
                window.findStep(true, false);
                const QString next = window.model()->data(window.model()->index(window.view()->currentIndex().row(), ResultModel::Name), Qt::DisplayRole).toString();
                check(next.contains(name.left(4), Qt::CaseInsensitive), "and Find Next goes on to the next one");
                window.hideFindBar();
                check(!window.findBar()->isVisible(), "Escape or the cross closes the bar");
            }
            window.setQuery(QString());
        }
        // Real files through a file list: Create Shortcut, Search in Everywhere, Go To by kind, Set File Time, formats for paths, presets.
        {
            QTemporaryDir area;
            const QString base = area.path();
            QDir().mkpath(base + QStringLiteral("/sub"));
            for (const QString &n : {QStringLiteral("/b.txt"), QStringLiteral("/sub/a.txt")}) {
                QFile f(base + n);
                if (f.open(QIODevice::WriteOnly)) f.write("data");
            }
            const QString efu = base + QStringLiteral("/list.efu");
            {
                QFile list(efu);
                if (list.open(QIODevice::WriteOnly))
                    list.write(QStringLiteral("Filename,Size,Date Modified,Date Created,Attributes\r\n\"%1/sub\",0,,,16\r\n\"%1/b.txt\",4,,,32\r\n\"%1/sub/a.txt\",4,,,32\r\n").arg(base).toUtf8());
            }
            window.setQuery(QString());
            window.openFileList(efu);
            QElapsedTimer waiting;
            waiting.start();
            while (waiting.elapsed() < 30000 && window.model()->rowCount() != 3) {
                QEventLoop pause;
                QTimer::singleShot(50, &pause, &QEventLoop::quit);
                pause.exec();
            }
            auto rowOf = [&](const QString &path) {
                for (int i = 0; i < window.model()->rowCount(); ++i)
                    if (const ev::Row *r = window.model()->waitForRow(i))
                        if (QFile::decodeName(r->path) == path) return i;
                return -1;
            };
            const int fileRow = rowOf(base + QStringLiteral("/b.txt")), folderRow = rowOf(base + QStringLiteral("/sub"));
            if (window.model()->rowCount() == 3 && fileRow >= 0 && folderRow >= 0) {
                window.selectOnly(fileRow);
#ifdef Q_OS_WIN
                // A shell shortcut, "name - Shortcut.lnk" as Everything and Explorer name it.
                const QString shortcut = base + QStringLiteral("/b.txt - Shortcut.lnk");
                check(window.createShortcuts() == 1 && QFileInfo(shortcut).isShortcut() &&
                          QFileInfo(QFile::symLinkTarget(shortcut)) == QFileInfo(base + QStringLiteral("/b.txt")),
                      "Create Shortcut makes a link beside the file");
#else
                check(window.createShortcuts() == 1 && QFileInfo(base + QStringLiteral("/b.txt - Shortcut")).isSymLink() && QFile::symLinkTarget(base + QStringLiteral("/b.txt - Shortcut")) == base + QStringLiteral("/b.txt"),
                      "Create Shortcut makes a link beside the file");
#endif
                window.selectOnly(folderRow);
                window.menuBar()->actions()[0]->menu()->aboutToShow();
                check(window.searchInAction()->isVisible(), "Search in Everywhere shows with a folder selected");
                window.selectOnly(fileRow);
                window.menuBar()->actions()[0]->menu()->aboutToShow();
                check(!window.searchInAction()->isVisible(), "and not with a file");
                // (The list now holds more than three: the shortcut is on disk but not in the list, so it is not.)
                const int files = [&] {
                    int n = 0;
                    for (int i = 0; i < window.model()->rowCount(); ++i)
                        if (const ev::Row *r = window.model()->waitForRow(i)) n += !r->isDir();
                    return n;
                }();
                check(window.goToResult(2, 1) && window.model()->rowCount() == 3 && files == 2, "Go To File numbers the files only");
                const int atSecondFile = window.view()->currentIndex().row();
                check(window.model()->waitForRow(atSecondFile) && !window.model()->waitForRow(atSecondFile)->isDir() && window.goToResult(1, 2) && window.model()->waitForRow(window.view()->currentIndex().row())->isDir() && !window.goToResult(2, 2),
                      "and Go To Folder numbers the folders, and says when there is no such one");
                // Set File Time: the date modified and accessed become the ones typed; nothing else changes.
                SetFileTimeDialog::Plan plan;
                plan.modified = SetFileTimeDialog::Custom;
                plan.customModified = QDateTime(QDate(2001, 2, 3), QTime(4, 5, 6));
                plan.accessed = SetFileTimeDialog::FromModified;
                QString why;
                const QString target = base + QStringLiteral("/b.txt");
                const QDateTime originalModified = QFileInfo(target).lastModified();
                check(SetFileTimeDialog::apply(target, plan, &why) && QFileInfo(target).lastModified() == plan.customModified && QFileInfo(target).lastRead() == originalModified,
                      "Set File Time sets the dates chosen");
                check(SetFileTimeDialog::apply(base + QStringLiteral("/sub"), plan, &why) && QFileInfo(base + QStringLiteral("/sub")).lastModified() == plan.customModified, "for folders too");
                {
                    SetFileTimeDialog::Plan old;
                    old.modified = SetFileTimeDialog::Custom;
                    old.customModified = QDateTime(QDate(1965, 2, 3), QTime(4, 5, 6, 789));
                    const bool taken = SetFileTimeDialog::apply(target, old, &why);
                    check(taken && QFileInfo(target).lastModified() == old.customModified, "and to a part of a second before 1970");
                    SetFileTimeDialog::apply(target, plan, &why);
                }
#ifdef Q_OS_WIN
                {
                    // Windows keeps a date created that can be set too.
                    SetFileTimeDialog::Plan born;
                    born.created = SetFileTimeDialog::Custom;
                    born.customCreated = QDateTime(QDate(1999, 12, 31), QTime(23, 58, 0));
                    check(SetFileTimeDialog::apply(target, born, &why) && QFileInfo(target).birthTime() == born.customCreated &&
                              QFileInfo(target).lastModified() == plan.customModified,
                          "Set File Time sets the date created on Windows, leaving the others");
                }
#endif
                if (!why.isEmpty()) std::printf("  Set File Time: %s\n", qPrintable(why));
                // Formats on whole paths, as Advanced Copy and Move use them.
                EditDialogs::RenameRules paths;
                paths.oldFormat = base + QStringLiteral("/%1.txt");
                paths.newFormat = base + QStringLiteral("/copies/%1-$number:.txt");
                check(EditDialogs::renamed(target, paths, 7, 9, target) == base + QStringLiteral("/copies/b-7.txt"), "a format on a whole path says where a copy goes");
                paths.oldFormat = QStringLiteral("%1");
                paths.newFormat = QStringLiteral("$size:-$name:.$extension:");
                check(EditDialogs::renamed(QStringLiteral("b.txt"), paths, 1, 1, target) == QStringLiteral("4-b.txt"), "properties of the file can be used in a new format");
            }
            {
                // Everything's filelist_* options: an opened file list's items get the Windows menu and previews
                // unless turned off, and are read for icons and thumbnails only when turned on.
                const Options saved = window.options();
                Options o = saved;
                check(window.model()->isFileList() && window.usesShellMenu() && window.previewsFiles() && !window.model()->readsRowFiles(false) &&
                          !window.model()->readsRowFiles(true),
                      "file list items: Windows menu and previews on, own icons and thumbnails off, by default");
                o.fileListShellMenu = o.fileListPreview = false;
                o.fileListIcons = o.fileListThumbnails = true;
                window.applyOptions(o);
                check(!window.usesShellMenu() && !window.previewsFiles() && window.model()->readsRowFiles(false) && window.model()->readsRowFiles(true),
                      "file list items: the options turn off the Windows menu and previews, and turn on own icons and thumbnails");
                PreviewPane pane;
                pane.setReadFiles(false);
                if (const ev::Row *r = window.model()->waitForRow(fileRow)) pane.preview(r, QString(), 0, 0);
                check(pane.note().contains(QLatin1String("Previews of file list items are off")), "a file list item's preview shows its details only when previews are off");
                window.applyOptions(saved);
                window.openFileList(QString());
                QElapsedTimer closing;
                closing.start();
                while (closing.elapsed() < 30000 && window.model()->isFileList()) QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
                o = window.options();
                o.fileListShellMenu = o.fileListPreview = false;
                window.applyOptions(o);
                check(window.usesShellMenu() && window.previewsFiles() && window.model()->readsRowFiles(false), "and they leave the index's own items alone");
                window.applyOptions(saved);
            }
            window.openFileList(QString());
            // Presets are kept by kind and can be organized.
            saveRenamePresets(QStringLiteral("test"), {{QStringLiteral("Lower"), {QStringLiteral("%1"), QStringLiteral("<lowercase:%1>"), false, false, false, true}}});
            const auto loaded = loadRenamePresets(QStringLiteral("test"));
            check(loaded.size() == 1 && loaded[0].name == QStringLiteral("Lower") && loaded[0].rules.newFormat == QStringLiteral("<lowercase:%1>") && loaded[0].rules.ignoreExtension, "rename presets are kept");
            PresetsDialog organize(loaded);
            organize.add({QStringLiteral("Two"), {QStringLiteral("a"), QStringLiteral("b"), true, false, true, false}});
            organize.table()->selectRow(1);
            organize.moveSelected(-1);
            check(organize.presets().value(0).name == QStringLiteral("Two") && organize.table()->item(0, 0)->text() == QStringLiteral("Two"), "Organize Presets adds and moves them");
            const QByteArray csv = organize.exportCsv();
            organize.deleteSelected();
            PresetsDialog again({});
            check(organize.presets().size() == 1 && again.importCsv(csv) == 2 && again.presets().value(0).rules.regex && again.presets().value(0).rules.matchCase, "and exports them as CSV and imports them back");
            AdvancedRenameDialog dialog({QStringLiteral("/tmp/hello-world.txt")}, false, QStringLiteral("Rename"), QStringLiteral("test"));
            dialog.regexBox()->setChecked(false);
            dialog.oldMenu()->actions()[0]->trigger();
            check(dialog.oldBox()->currentText().contains(QStringLiteral("%1")) && dialog.oldMenu()->actions().size() == 11, "the old format's menu inserts %1 to %9 and %% (11 entries with the line)");
            dialog.regexBox()->setChecked(true);
            check(dialog.oldMenu()->actions().size() == 17 && dialog.newMenu()->actions().size() == 19, "and E0's regular expression menus when they are on");
            dialog.show(); dialog.activateWindow(); QCoreApplication::processEvents();
            const QPair<QComboBox *, QMenu *> formatMenus[] = {{dialog.oldBox(), dialog.oldMenu()}, {dialog.newBox(), dialog.newMenu()}};
            for (const auto &entry : formatMenus) {
                entry.first->lineEdit()->setFocus(); QCoreApplication::processEvents();
                bool opened = false;
                QTimer::singleShot(30, entry.second, [&opened, menu = entry.second] { opened = menu->isVisible(); menu->hide(); });
                const bool handled = qt_sendShortcutOverrideEvent(entry.first->lineEdit(), 0, Qt::Key_Space, Qt::ControlModifier, QString(), false, 1);
                QEventLoop loop; QTimer::singleShot(60, &loop, &QEventLoop::quit); loop.exec();
                check(handled && opened, "Ctrl+Space opens the expression menu belonging to the focused rename format");
            }
            qt_sendShortcutOverrideEvent(dialog.newBox()->lineEdit(), 0, Qt::Key_Control, Qt::NoModifier, QString(), false, 1);
            dialog.hide(); window.activateWindow(); view->setFocus(); QCoreApplication::processEvents();
            dialog.presetsMenu()->aboutToShow();
            check(dialog.presetsMenu()->actions().size() == 4, "the Presets menu lists the presets, a line, Add to Presets and Organize Presets");
        }
        // The View menu in E0's order, with its submenus, the menu bar switch, the sort kinds, the theme, on top and the folders sidebar.
        {
            auto names = [](QMenu *menu) {
                QStringList out;
                for (QAction *a : menu->actions()) out << QString(a->text()).remove(QLatin1Char('&'));
                return out;
            };
            QMenu *view = window.menuBar()->actions()[2]->menu();
            check(names(view) == QStringList({QStringLiteral("Menu Bar"), QStringLiteral("Filter Bar"), QStringLiteral("Status Bar"), QString(), QStringLiteral("Folders"), QStringLiteral("Bookmarks"), QStringLiteral("Filters"),
                                              QStringLiteral("Preview"), QStringLiteral("Split View"), QString(), QStringLiteral("Extra Large Thumbnails"), QStringLiteral("Large Thumbnails"), QStringLiteral("Medium Thumbnails"),
                                              QStringLiteral("Details"), QString(), QStringLiteral("Window Size"), QStringLiteral("Zoom"), QString(), QStringLiteral("Sort By"), QStringLiteral("Refresh"), QString(),
                                              QStringLiteral("Theme"), QStringLiteral("On Top")}),
                  "the View menu has E0's entries in E0's order, with the split view after the panes");
            QMap<QString, QStringList> sub;
            for (QAction *a : view->actions())
                if (a->menu()) sub[QString(a->text()).remove(QLatin1Char('&'))] = names(a->menu());
            check(sub[QStringLiteral("Window Size")] == QStringList({QStringLiteral("Small"), QStringLiteral("Medium"), QStringLiteral("Large"), QStringLiteral("Auto Fit")}) &&
                      sub[QStringLiteral("Zoom")] == QStringList({QStringLiteral("Zoom In"), QStringLiteral("Zoom Out"), QString(), QStringLiteral("Reset")}) &&
                      sub[QStringLiteral("Theme")] == QStringList({QStringLiteral("User Default"), QStringLiteral("Standard"), QStringLiteral("Dark")}) &&
                      sub[QStringLiteral("On Top")] == QStringList({QStringLiteral("Never"), QStringLiteral("Always"), QStringLiteral("While Searching")}),
                  "its Window Size, Zoom, Theme and On Top submenus are E0's");
            check(sub[QStringLiteral("Sort By")] == QStringList({QStringLiteral("Name"), QStringLiteral("Path"), QStringLiteral("Size"), QStringLiteral("Extension"), QStringLiteral("Type"), QStringLiteral("Date Modified"),
                                                                 QStringLiteral("Date Created"), QStringLiteral("Date Accessed"), QStringLiteral("Attributes"), QStringLiteral("Run Count"), QString(), QStringLiteral("Randomize"),
                                                                 QStringLiteral("Other..."), QStringLiteral("Advanced Sort..."), QString(), QStringLiteral("Mix Files and Folders"), QString(), QStringLiteral("Ascending"),
                                                                 QStringLiteral("Descending")}),
                  "and Sort By has E0's entries");
            // The menu bar can be hidden (and brought back from the window's menu).
            QAction *menuBarAction = view->actions()[0];
            menuBarAction->trigger();
            check(window.menuBar()->isHidden(), "the Menu Bar entry hides the menu bar");
            menuBarAction->trigger();
            check(!window.menuBar()->isHidden(), "and shows it again");
            window.sortBy(ResultModel::Name);
            check(window.sortKey() == ev::SortName, "sorting by name asks the service for the name order");
            for (QAction *a : view->actions())
                if (a->menu() && QString(a->text()).remove(QLatin1Char('&')) == QStringLiteral("Sort By"))
                    for (QAction *b : a->menu()->actions())
                        if (b->text() == QStringLiteral("&Randomize")) b->trigger();
            check(window.sortKey() == ev::SortRandom, "Randomize asks for the random order");
            window.sortBy(ResultModel::Size);
            check(window.sortKey() == ev::SortSize, "and any other sort puts it back");
            for (QAction *a : view->actions())
                if (a->menu() && QString(a->text()).remove(QLatin1Char('&')) == QStringLiteral("Theme"))
                    for (QAction *b : a->menu()->actions())
                        if (b->text() == QStringLiteral("&Dark")) b->trigger();
            check(window.options().colorScheme == Options::SchemeDark, "the Theme submenu sets the color scheme");
            for (QAction *a : view->actions())
                if (a->menu() && QString(a->text()).remove(QLatin1Char('&')) == QStringLiteral("Theme"))
                    for (QAction *b : a->menu()->actions())
                        if (b->text() == QStringLiteral("&User Default")) b->trigger();
            check(window.options().colorScheme == Options::SchemeSystem, "and User Default sets it back");
#ifdef Q_OS_WIN
            const QString sidebarFolder = QStringLiteral("C:\\Windows");
#else
            const QString sidebarFolder = QStringLiteral("/usr");
#endif
            window.showFolderContents(sidebarFolder);
            check(window.searchBox()->text() == QStringLiteral("infolder:\"") + sidebarFolder + QLatin1Char('"'), "a folder shown without the Folders sidebar is searched with its subfolders");
            window.setQuery(QString());
        }
        // The first key is searched for without a wait; those after it wait for the moment a search is given, and the last
        // one's list is what stays.
        {
            const auto settled = [&](int least) {  // so many milliseconds at least, and until the list is there
                QElapsedTimer waited;
                waited.start();
                while (waited.elapsed() < least || (waited.elapsed() < 20000 && (window.searchWaits() || model->isSearching())))
                    QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
                return !window.searchWaits() && !model->isSearching();
            };
            const Options before = window.options();
            Options usual = before;
            usual.searchDelayMs = Options().searchDelayMs;
            usual.searchAsYouType = true;
            window.applyOptions(usual);
            settled(usual.searchDelayMs + 200);
            QElapsedTimer since;
            since.start();
            window.searchBox()->setText(QStringLiteral("l"));
            while (window.searchWaits() && since.elapsed() < 1000) QCoreApplication::processEvents();
            const qint64 first = since.elapsed();
            window.searchBox()->setText(QStringLiteral("li"));
            const bool waits = window.searchWaits();
            window.searchBox()->setText(QStringLiteral("libc.so"));
            check(first < 30, "the first key starts its search at once");
            check(waits && settled(100) && model->rowCount() > 0 &&
                      model->index(0, ResultModel::Name).data().toString().contains(QLatin1String("libc.so"), Qt::CaseInsensitive),
                  "the next keys wait a moment, and the last one's list stays");
            window.applyOptions(before);
            window.setQuery(QString());
        }
        // The Search menu in E0's order, and Advanced Search building queries.
        {
            QStringList names;
            for (QAction *a : window.menuBar()->actions()[3]->menu()->actions()) names << QString(a->text()).remove(QLatin1Char('&'));
            const QStringList head = {QStringLiteral("Match Case"), QStringLiteral("Match Diacritics"), QStringLiteral("Match Whole Words"), QStringLiteral("Match Path"), QString(), QStringLiteral("Match Prefix"),
                                      QStringLiteral("Match Suffix"), QStringLiteral("Ignore Punctuation"), QStringLiteral("Ignore White-space"), QString(), QStringLiteral("Regular Expressions"),
                                      QStringLiteral("Advanced Search..."), QString(), QStringLiteral("Add to Filters..."), QStringLiteral("Find Filter..."), QStringLiteral("Organize Filters..."), QString()};
            check(names.mid(0, head.size()) == head && names.mid(head.size()).value(0) == QStringLiteral("Everything") && names.mid(head.size()).value(6) == QStringLiteral("Image"),
                  "the Search menu has E0's entries in E0's order, with the filters at the end");
            // Exercise the actual search-edit popup, including selection and nested modal routes.
            auto context = [&](int command, const std::function<void()> &modal = {}) {
                bool found = false;
                QTimer::singleShot(0, &window, [&] {
                    auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
                    if (!menu) return;
                    std::function<QAction *(QMenu *)> find = [&](QMenu *parent) -> QAction * {
                        for (QAction *action : parent->actions()) {
                            if (action->data().toInt() == command) return action;
                            if (action->menu()) if (auto *child = find(action->menu())) return child;
                        }
                        return nullptr;
                    };
                    QAction *action = find(menu);
                    found = action && action->isEnabled();
                    menu->close();
                    if (found) {
                        if (modal) QTimer::singleShot(0, &window, modal);
                        action->trigger();
                    }
                });
                QMetaObject::invokeMethod(window.searchBox(), "customContextMenuRequested", Qt::DirectConnection, Q_ARG(QPoint, QPoint(0, 0)));
                return found;
            };
            struct InsertCase { int command; const char *selected; const char *cursor; int selectedCaret, caret; };
            const InsertCase inserts[] = {
                {41195, "abc  def", "ab c def", 4, 3}, {41196, "abc |  def", "ab | c def", 6, 5},
                {41197, "!abc def", "ab!c def", 4, 3}, {41198, "<abc> def", "ab<>c def", 4, 3},
                {41199, "\"abc\" def", "ab\"\"c def", 4, 3}, {41177, "case:abc def", "abcase:c def", 8, 7},
                {41192, "nopunc:abc def", "abnopunc:c def", 10, 9}, {41193, "nows:abc def", "abnows:c def", 8, 7},
                {41170, "content: def", "abcontent:c def", 8, 10}, {41172, "dm:< def", "abdm:<c def", 4, 6},
                {41174, "size:< def", "absize:<c def", 6, 8}};
            bool inserted = true;
            for (const auto &entry : inserts) for (bool selection : {false, true}) {
                window.searchBox()->setText(QStringLiteral("abc def"));
                if (selection) window.searchBox()->setSelection(0, 3); else window.searchBox()->setCursorPosition(2);
                inserted &= context(entry.command) && window.searchBox()->text() == QString::fromLatin1(selection ? entry.selected : entry.cursor)
                    && window.searchBox()->cursorPosition() == (selection ? entry.selectedCaret : entry.caret);
            }
            check(inserted, "search operators, modifiers and functions preserve native selection and caret behavior");
            window.searchBox()->setText(QStringLiteral("keep me"));
            bool property = false;
            check(context(41176, [&] {
                auto *dialog = qobject_cast<SelectPropertyDialog *>(QApplication::activeModalWidget());
                property = dialog && dialog->windowTitle() == QStringLiteral("Select Property");
                if (dialog) dialog->reject();
            }) && property && window.searchBox()->text() == QStringLiteral("keep me"), "Property Search opens the property picker and Cancel preserves the search");
            window.searchBox()->setSelection(0, 4);
            check(context(41176, [&] {
                auto *dialog = qobject_cast<SelectPropertyDialog *>(QApplication::activeModalWidget());
                if (!dialog) return;
                dialog->findChild<QLineEdit *>()->setText(QStringLiteral("Date Modified"));
                dialog->accept();
            }) && window.searchBox()->text() == QStringLiteral("date-modified: me"), "Property Search inserts the canonical prefix in place of the selection");
            bool advancedRoute = false;
            check(context(40069, [&] {
                auto *dialog = qobject_cast<AdvancedSearchDialog *>(QApplication::activeModalWidget());
                advancedRoute = dialog != nullptr;
                if (dialog) dialog->reject();
            }) && advancedRoute && window.searchBox()->text() == QStringLiteral("date-modified: me"), "search-edit Advanced Search opens the existing dialog and Cancel leaves the search alone");
            bool folderRoute = false;
            check(context(41171, [&] {
                auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
                folderRoute = dialog != nullptr;
                if (dialog) dialog->reject();
            }) && folderRoute, "Located in opens a cancellable folder chooser");
            AdvancedSearch::Fields f;
            f.allWords = {QStringLiteral("foo bar"), {true, false, false, false}};
            f.phrase = {QStringLiteral("two words"), {}};
            f.anyWords = {QStringLiteral("a b"), {}};
            f.noneWords = {QStringLiteral("x y"), {}};
            f.folder = QStringLiteral("/home/me");
            f.size = {1, 5};
            f.modified = {QDate(2026, 1, 2), QDate()};
            f.extension = {QStringLiteral(".rs .toml"), {}};
            f.attributes = QStringLiteral("HS");
            f.nameLength = {-1, 20};
            f.duplicated = {QStringLiteral("name"), QStringLiteral("size")};
            check(AdvancedSearch::build(f) == QStringLiteral("<case:foo bar> \"two words\" <a|b> !x !y \"/home/me/\" size:1mb..5mb dm:>=2026-01-02 ext:rs;toml attrib:HS len:<=20 dupe:name;size"),
                  "Advanced Search turns its fields into a search");
            AdvancedSearch::Fields g;
            g.content = {QStringLiteral("needle"), {false, false, true, false}};
            g.contentType = 1;
            g.folder = QStringLiteral("/tmp/");
            g.subfolders = false;
            g.regex = {QStringLiteral("a.*b"), {true, false, false, false}};
            check(AdvancedSearch::build(g) == QStringLiteral("<wholeword:utf8content:\"needle\"> parent:\"/tmp\" <case:regex:\"a.*b\">") && AdvancedSearch::build({}).isEmpty(),
                  "with content, a folder without its subfolders and a regular expression; no fields, no search");
            const QString structured = QStringLiteral("alpha ext:txt size:1mb..5mb content:\"needle phrase\" dm:2026-01-01..2026-02-01");
            const auto parsed = AdvancedSearch::parse(structured);
            check(parsed.allWords.text == QStringLiteral("alpha") && parsed.extension.text == QStringLiteral("txt") && parsed.size.from == 1 && parsed.size.to == 5 &&
                      parsed.sizeFromUnit == QStringLiteral("MB") && parsed.content.text == QStringLiteral("needle phrase") && parsed.additional == QStringLiteral("dm:2026-01-01..2026-02-01"),
                  "Advanced Search extracts native words, extension, sizes and content while preserving an unrepresented date expression");
            const auto grouped = AdvancedSearch::parse(QStringLiteral("<one|two> !three \"exact phrase\" parent:\"/tmp/docs\""));
            check(grouped.anyWords.text == QStringLiteral("one two") && grouped.noneWords.text == QStringLiteral("three") && grouped.phrase.text == QStringLiteral("exact phrase") &&
                      grouped.folder == QStringLiteral("/tmp/docs") && !grouped.subfolders, "Advanced Search restores native alternatives, exclusions, phrase and parent-folder scope");
            const auto scoped = AdvancedSearch::parse(QStringLiteral("case:hello regex:\"a.*b\" path:len:>=20 dupe:attrib"));
            check(scoped.allWords.text == QStringLiteral("hello") && scoped.allWords.mods.matchCase && scoped.regex.text == QStringLiteral("a.*b") &&
                      scoped.nameLength.from == 20 && scoped.nameLengthIncludePath && scoped.additional == QStringLiteral("dupe:attrib"),
                  "Advanced Search restores case, regex and path-length controls without discarding an unsupported duplicate property");
            for (const QString &query : {structured, QStringLiteral("  <one | two>  !three \"exact phrase\" "), QStringLiteral("case: foo | bar"),
                                         QStringLiteral("ext:\"a b\""), QStringLiteral("ext:.txt"), QStringLiteral("content:"), QStringLiteral("size:>9223372036854775807"),
                                         QStringLiteral("<unfinished"), QStringLiteral("\"unfinished"), QStringLiteral("nocase:foo len:>5"), QStringLiteral("one OR two")}) {
                AdvancedSearchDialog unchanged({QStringLiteral("Everything")}, 0, nullptr, query);
                check(unchanged.query() == query, "opening Advanced Search preserves the exact current expression until fields change");
            }
            const auto nested = AdvancedSearch::parse(QStringLiteral("<case:<one|two> foo bar>"));
            check(nested.allWords.text.isEmpty() && nested.additional == QStringLiteral("<case:<one|two> foo bar>"),
                  "a nested modifier group stays intact instead of moving words outside its scope");
            for (const QString &query : {QStringLiteral("ext:\"a b\""), QStringLiteral("ext:.txt"), QStringLiteral("content:"), QStringLiteral("parent:\"\""), QStringLiteral("regex:<foo>")}) {
                const auto kept = AdvancedSearch::parse(query);
                check(kept.extension.text.isEmpty() && kept.content.text.isEmpty() && kept.folder.isEmpty() && kept.regex.text.isEmpty() && !kept.additional.isEmpty(),
                      "an unrepresentable term remains available without sanitizing its meaning");
            }
            // Type: each choice is a search of its own, and is found again in one.
            {
                AdvancedSearchDialog typed({QStringLiteral("Everything")}, 0);
                QComboBox *type = nullptr;
                for (auto *box : typed.findChildren<QComboBox *>()) if (box->property("canonicalTooltipKey").toString() == QStringLiteral("advancedSearch/type")) type = box;
                QStringList made, read;
                for (int i = 0; type && i < type->count(); ++i) {
                    type->setCurrentIndex(i);
                    made << typed.query();
                    AdvancedSearchDialog again({QStringLiteral("Everything")}, 0, nullptr, made.last() + QStringLiteral(" size:>=5b"));
                    read << QString::number(again.fields().type) + again.fields().additional;
                }
                check(type && type->isEnabled() && made == QStringList({QString(), QStringLiteral("file:"), QStringLiteral("ext:"), QStringLiteral("folder:"), QStringLiteral("empty:"), QStringLiteral("root:")}) &&
                          read == QStringList({QStringLiteral("0"), QStringLiteral("1"), QStringLiteral("2"), QStringLiteral("3"), QStringLiteral("4"), QStringLiteral("5")}),
                      "Advanced Search > Type makes the search of each choice and shows the one of the search");
                AdvancedSearch::Fields both;
                both.type = 2;
                both.allWords.text = QStringLiteral("alpha");
                check(AdvancedSearch::build(both) == QStringLiteral("alpha ext:") && AdvancedSearch::parse(QStringLiteral("folder: file:")).additional == QStringLiteral("file:"),
                      "the type comes with the other fields, and a second one stays where it was typed");
            }
            AdvancedSearchDialog populated({QStringLiteral("Everything")}, 0, nullptr, structured);
            check(populated.allWordsBox()->selectedText() == QStringLiteral("alpha"), "Advanced Search initially selects the restored All words text as E0 does");
            populated.allWordsBox()->setText(QStringLiteral("changed"));
            check(populated.query().contains(QStringLiteral("changed")) && populated.query().contains(QStringLiteral("ext:txt")) && populated.query().contains(QStringLiteral("dm:2026-01-01..2026-02-01")),
                  "editing an initialized field preserves the other represented and unrepresented constraints");
            AdvancedSearchDialog opaque({QStringLiteral("Everything")}, 0, nullptr, QStringLiteral("one | two"));
            opaque.allWordsBox()->setText(QStringLiteral("required"));
            check(opaque.query() == QStringLiteral("required <one | two>"), "adding a field to an opaque OR search keeps the original expression grouped");
            AdvancedSearchDialog advanced({QStringLiteral("Everything"), QStringLiteral("Audio")}, 1);
            advanced.allWordsBox()->setText(QStringLiteral("hello"));
            advanced.folderBox()->setText(QStringLiteral("/srv"));
            check(advanced.query() == QStringLiteral("hello \"/srv/\"") && advanced.filterIndex() == 1, "the dialog gives the search its fields make, and the filter chosen");
            auto field = [&](const QString &key) -> QWidget * {
                for (auto *widget : advanced.findChildren<QWidget *>())
                    if (widget->property("canonicalTooltipKey").toString() == QStringLiteral("advancedSearch/") + key) return widget;
                return nullptr;
            };
            bool buddies = true;
            for (auto *label : advanced.findChildren<QLabel *>())
                if (!QKeySequence::mnemonic(label->text()).isEmpty()) buddies &= label->buddy() != nullptr;
            check(buddies, "every Advanced Search Alt label has a focus target, including nested ranges and headings");
            auto *namePath = qobject_cast<QCheckBox *>(field(QStringLiteral("nameLength/path")));
            auto *additional = qobject_cast<QLineEdit *>(field(QStringLiteral("additional")));
            auto *minimum = qobject_cast<QLineEdit *>(field(QStringLiteral("range0")));
            auto *sizeFrom = qobject_cast<QLineEdit *>(field(QStringLiteral("size/from")));
            check(namePath && additional && minimum && sizeFrom, "Advanced Search has native Include path and Additional search options");
            if (namePath && additional && minimum && sizeFrom) {
                namePath->setChecked(true); minimum->setText(QStringLiteral("10")); additional->setText(QStringLiteral("ext:txt")); sizeFrom->setText(QStringLiteral("5"));
                check(advanced.query().contains(QStringLiteral("path:len:>=10")) && advanced.query().endsWith(QStringLiteral("ext:txt")) && advanced.query().contains(QStringLiteral("size:>=5mb")), "Advanced Search retains sizes, path length and an additional expression");
                auto *okay = advanced.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok);
                minimum->setText(QStringLiteral("9223372036854775808")); check(!okay->isEnabled(), "an overflowing count cannot silently become zero");
                minimum->clear(); sizeFrom->setText(QStringLiteral("invalid")); check(!okay->isEnabled(), "invalid size input cannot silently become zero");
                sizeFrom->clear(); check(okay->isEnabled(), "clearing invalid numeric fields restores OK");
            }
            int unsupported = 0;
            for (const QString &key : {QStringLiteral("systemQuery")}) {
                auto *widget = field(key); unsupported += widget && !widget->isEnabled() && !widget->toolTip().isEmpty();
            }
            check(unsupported == 1, "unsupported Advanced Search routes retain their native controls and clear availability help");

        }
        {
            QTemporaryDir area;
            auto list = [&](const QString &name, const QByteArray &bytes) { QFile file(area.filePath(name)); if (file.open(QIODevice::WriteOnly)) file.write(bytes); return file.fileName(); };
            const QString txt = list(QStringLiteral("names.txt"), "main.rs\r\nspace name.txt\nsemi;colon.txt\nmain.rs\n");
            const QString csv = list(QStringLiteral("names.csv"), "Size,Filename\r\n1,\"a,b.txt\"\r\n2,main.rs\r\n");
            const QString empty = list(QStringLiteral("empty.txt"), {});
            QString out, error;
            check(SearchLists::expand(QStringLiteral("case:includefilelist:\"") + txt + QStringLiteral("\" ext:rs"), &out, &error) && out == QStringLiteral("case:filelist:\"main.rs\";\"space name.txt\";\"semi;colon.txt\" ext:rs"), "external TXT expansion preserves case, spaces, quoted semicolons and surrounding constraints while deduplicating names");
            check(SearchLists::expand(QStringLiteral("include-file-list:\"") + csv + QLatin1Char('"'), &out, &error) && out == QStringLiteral("filelist:\"a,b.txt\";\"main.rs\""), "external CSV reads the Filename column by header rather than position");
            check(SearchLists::expand(QStringLiteral("includefilelist:\"") + empty + QLatin1Char('"'), &out, &error) && out == QStringLiteral("size:<0"), "an empty external list matches nothing instead of everything");
            check(!SearchLists::expand(QStringLiteral("includefilelist:\"") + area.filePath(QStringLiteral("missing.txt")) + QLatin1Char('"'), &out, &error), "an unreadable external list reports an error rather than broadening the search");
            const QString invalid = list(QStringLiteral("bad.csv"), "Size\n12\n");
            check(!SearchLists::expand(QStringLiteral("includefilelist:\"") + invalid + QLatin1Char('"'), &out, &error), "external CSV without a Filename header is rejected");
            const QString quoted = QStringLiteral("\"includefilelist:literal.txt\"");
            check(SearchLists::expand(quoted, &out, &error) && out == quoted, "quoted literal function text does not read a file");
            AdvancedSearch::Fields f; f.includeFileList.text = txt; f.includeFileList.mods.matchCase = true;
            const QString query = AdvancedSearch::build(f);
            const auto parsed = AdvancedSearch::parse(query);
            check(parsed.includeFileList.text == txt && parsed.includeFileList.mods.matchCase, "Advanced Search restores external filename-list path and case from the current query");
        }
        // The Index menu in E0's order: update, pause and stop, and what each does to the results.
        {
            QMenu *index = window.menuBar()->actions()[4]->menu();
            QStringList names;
            for (QAction *a : index->actions()) names << QString(a->text()).remove(QLatin1Char('&'));
            // With the Windows backend the menu starts with what chooses the index, then a line, then E0's entries.
            const QStringList windowsFirst = {QStringLiteral("Choose Indexed Folder..."), QStringLiteral("Index Fixed NTFS Drives"), QStringLiteral("Install or Update Windows Service..."), QString()};
            const int at = names.mid(0, windowsFirst.size()) == windowsFirst ? int(windowsFirst.size()) : 0;
#ifdef Q_OS_WIN
            check(at > 0 || !WindowsStandalone::enabled, "with the Windows backend the Index menu starts with the indexing choices");
#endif
            names = names.mid(at);
            check(names == QStringList({QStringLiteral("Index Journal..."), QString(), QStringLiteral("Update Indexes"), QStringLiteral("Pause Updates"), QStringLiteral("Stop Updating"), QString(), QStringLiteral("Rescan"), QString(),
                                        QStringLiteral("Enable Result Omissions"), QStringLiteral("Clear Result Omissions"), QStringLiteral("Add Omit Result Filter..."),
                                        QStringLiteral("Add Result Omissions to the Index Exclude List"), QStringLiteral("Recently Added Result Omissions"),
                                        QStringLiteral("Organize Result Omissions..."), QString(), QStringLiteral("Enable Temporary Result Omissions"),
                                        QStringLiteral("Clear Temporary Result Omissions")}),
                  "the Index menu has E0's entries in E0's order");
            QStringList rescan;
            for (QAction *a : index->actions())
                if (a->menu() && rescan.isEmpty()) rescan = names.mid(0, 0) + [&] {
                    QStringList r;
                    for (QAction *b : a->menu()->actions()) r << b->text();
                    return r;
                }();
            check(!rescan.isEmpty() && rescan.last() == QStringLiteral("Rescan All"), "Rescan ends with Rescan All");
            check(window.updateMode() == 0 && !index->actions()[at + 9]->isEnabled() && !index->actions()[at + 10]->isEnabled() && !index->actions()[at + 13]->isEnabled(), "updates are on, and Organize Result Omissions waits until omissions are enabled");
            window.setUpdateMode(1);
            check(window.updateMode() == 1 && index->actions()[at + 3]->isChecked(), "Pause Updates is checked when chosen");
            window.setUpdateMode(2);
            check(window.updateMode() == 2 && index->actions()[at + 4]->isChecked(), "and so is Stop Updating");
            window.setUpdateMode(0);
            check(window.updateMode() == 0 && index->actions()[at + 2]->isChecked(), "Update Indexes puts it back");
            // While paused, a new file stays out of the list; Update Indexes brings it in.
            QTemporaryDir area(QDir::fromNativeSeparators(qEnvironmentVariable("EVERYWHERE_TEST_FOLDER", QDir::homePath())) + QStringLiteral("/pause-test-XXXXXX"));
            const QString name = QFileInfo(area.path()).fileName();
            auto make = [&](const QString &suffix) {
                QFile f(area.path() + QLatin1Char('/') + name + suffix);
                return f.open(QIODevice::WriteOnly) && f.write("x") == 1;
            };
            auto waitRows = [&](int want, int tries) {
                for (int i = 0; i < tries && model->rowCount() != want; ++i) {
                    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
                    QThread::msleep(50);
                }
                return model->rowCount() == want;
            };
            const bool made = area.isValid() && make(QStringLiteral("-a.txt"));
            window.setQuery(name + QStringLiteral(" file:"));
            bool listed = false;
            for (int i = 0; i < 300 && made && !listed; ++i) {
                settle([&] { window.runSearch(); });
                listed = model->rowCount() == 1;
                if (!listed) QThread::msleep(100);
            }
            window.setUpdateMode(1);
            const bool second = listed && make(QStringLiteral("-b.txt"));
            check(second && !waitRows(2, 80), "while updates are paused, a new file does not come into the list");
            window.setUpdateMode(0);
            check(second && waitRows(2, 1200), "Update Indexes shows the changes made while paused");
            // Hidden (in the tray), the window asks for no updates: each one makes the service run the search again.
            const bool shown = window.isVisible();
            window.hide();
            const bool third = second && make(QStringLiteral("-c.txt"));
            check(third && !waitRows(3, 80), "a window nobody can see does not follow the drive");
            window.show();
            check(third && waitRows(3, 1200), "and catches up when it is shown again");
            window.setVisible(shown);
            window.setQuery(QString());
        }
        // The Tools menu in E0's order, and the windows behind it.
        {
            auto names = [](QMenu *menu) {
                QStringList out;
                for (QAction *a : menu->actions()) out << QString(a->text()).remove(QLatin1Char('&'));
                return out;
            };
            QMenu *tools = window.menuBar()->actions()[7]->menu();
            check(names(tools) == QStringList({QStringLiteral("Run History..."), QStringLiteral("Connect to ETP Server..."), QStringLiteral("Disconnect from ETP Server"), QStringLiteral("File List Editor..."), QString(),
                                               QStringLiteral("Debug"), QString(), QStringLiteral("Import and Export Settings..."), QStringLiteral("Options...")}),
                  "the Tools menu has E0's entries in E0's order");
            QStringList debug;
            for (QAction *a : tools->actions())
                if (a->menu()) debug = names(a->menu());
            check(debug == QStringList({QStringLiteral("Console"), QStringLiteral("Verbose"), QStringLiteral("Start Debug Logging"), QStringLiteral("Stop Debug Logging"), QString(), QStringLiteral("Config"), QStringLiteral("Statistics")}),
                  "and Debug has E0's");
            // The debug log keeps what is said, and writes it to a file while logging.
            DebugLog::add(QStringLiteral("a note for the log"));
            QTemporaryDir area;
            const QString logFile = area.path() + QStringLiteral("/debug.txt");
            check(DebugLog::lines().last().endsWith(QStringLiteral("a note for the log")) && DebugLog::startLogging(logFile) && DebugLog::logging(), "the debug log keeps what is said and can write it to a file");
            DebugLog::add(QStringLiteral("and a second note"));
            DebugLog::stopLogging();
            QFile written(logFile);
            check(written.open(QIODevice::ReadOnly) && QString::fromUtf8(written.readAll()).contains(QStringLiteral("and a second note")) && !DebugLog::logging(), "with what was said while it ran");
            check(window.statisticsText().contains(QStringLiteral("Total item count:")) && window.statisticsText().contains(QStringLiteral("Settings:")), "Statistics names the index and this window");
            // Settings go to an ini file and back, without the history, filters and bookmarks.
            QSettings s;
            s.setValue(QStringLiteral("restoreTabs"), false);
            s.setValue(QStringLiteral("history"), QStringList({QStringLiteral("kept apart")}));
            const QString ini = area.path() + QStringLiteral("/settings.ini");
            const int exported = SettingsTransferDialog::exportTo(ini);
            QSettings read(ini, QSettings::IniFormat);
            check(exported > 0 && read.contains(QStringLiteral("restoreTabs")) && !read.contains(QStringLiteral("history")), "Export Settings writes the settings and not the history");
            s.setValue(QStringLiteral("restoreTabs"), true);
            check(SettingsTransferDialog::importFrom(ini) > 0 && QSettings().value(QStringLiteral("restoreTabs")).toBool() == false, "Import Settings brings them back");
            check(SettingsTransferDialog::reset() > 0 && !QSettings().contains(QStringLiteral("restoreTabs")) && QSettings().value(QStringLiteral("history")).toStringList().size() == 1, "Reset Settings forgets them and keeps the history");
            QSettings().remove(QStringLiteral("history"));
            SettingsTransferDialog transfer;
            transfer.setAction(SettingsTransferDialog::Reset);
            check(transfer.action() == SettingsTransferDialog::Reset, "the dialog offers export, import, reset and Everything's files");
            auto button = [](QWidget *owner, const QString &caption) -> QPushButton * {
                for (QPushButton *b : owner->findChildren<QPushButton *>()) if (b->text() == caption) return b;
                return nullptr;
            };
            SettingsTransferDialog wizard;
            QSettings().setValue(QStringLiteral("wizard-test-sentinel"), QStringLiteral("unchanged"));
            button(&wizard, QStringLiteral("&Next"))->click();
            check(wizard.findChild<QStackedWidget *>()->currentIndex() == 1 && !button(&wizard, QStringLiteral("&Export"))->isEnabled(),
                  "Export Settings first opens a path page and requires a filename");
            auto *path = wizard.findChild<QLineEdit *>(QStringLiteral("settingsTransferPath"));
            path->setText(area.filePath(QStringLiteral("wizard.ini")));
            check(button(&wizard, QStringLiteral("&Export"))->isEnabled() && !QFile::exists(path->text()), "typing an export path does not write the file");
            button(&wizard, QStringLiteral("&Back"))->click(); wizard.setAction(SettingsTransferDialog::Reset); button(&wizard, QStringLiteral("&Next"))->click();
            check(wizard.findChild<QStackedWidget *>()->currentIndex() == 1 && button(&wizard, QStringLiteral("&Reset"))->isEnabled() && QSettings().value(QStringLiteral("wizard-test-sentinel")).toString() == QLatin1String("unchanged"),
                  "Reset Settings has its own final action page without applying on navigation");
            wizard.reject();
            check(QSettings().value(QStringLiteral("wizard-test-sentinel")).toString() == QLatin1String("unchanged"), "Cancel on a settings detail page preserves settings");
            QSettings().remove(QStringLiteral("wizard-test-sentinel"));
            check(SettingsTransferDialog::exportTo(area.filePath(QStringLiteral("absent/settings.ini"))) < 0 && SettingsTransferDialog::importFrom(area.filePath(QStringLiteral("absent.ini"))) < 0,
                  "settings transfer reports unwritable destinations and missing imports");
            // The File List Editor makes a list that can be opened as a file list.
            FileListEditor editor;
            QFile sample(area.path() + QStringLiteral("/one.txt"));
            if (sample.open(QIODevice::WriteOnly)) sample.write("12345");
            sample.close();
            editor.addPath(sample.fileName());
            editor.addPath(area.path());
            const QString efu = area.path() + QStringLiteral("/made.efu");
            check(editor.text().startsWith(QStringLiteral("Filename,Size,Date Modified,Date Created,Attributes")) && editor.text().contains(QStringLiteral("one.txt\",5,")) && editor.text().contains(QStringLiteral(",16")) &&
                      editor.save(efu),
                  "the File List Editor lists files with size and attributes, and saves it");
            FileListEditor again;
            check(again.open(efu) && again.text().contains(QStringLiteral("one.txt")), "and opens it again");
        }
        // Organize Filters: the list, moving, deleting (the first filter stays), Reset, and E0's Filters.csv both ways.
        {
            FiltersDialog organize(defaultFilters());
            check(organize.table()->columnCount() == 4 && organize.table()->horizontalHeaderItem(2)->text() == QStringLiteral("Macro") && organize.table()->rowCount() == defaultFilters().size(),
                  "Organize Filters lists Name, Search, Macro and Key");
            Filter extra;
            extra.name = QStringLiteral("Rust");
            extra.query = QStringLiteral("ext:rs");
            extra.macro = QStringLiteral("rust");
            organize.add(extra);
            const int last = organize.filters().size() - 1;
            organize.moveSelected(-1);
            check(organize.filters()[last - 1].name == QStringLiteral("Rust"), "a filter moves up");
            organize.table()->selectRow(0);
            organize.deleteSelected();
            check(organize.filters().first().name == QStringLiteral("Everything") && organize.filters().size() == last + 1, "the first filter cannot be deleted");
            const QByteArray csv = organize.exportCsv();
            check(csv.startsWith("Name,Case,Whole Word,Path,Diacritics,Prefix,Suffix,Ignore Punctuation,Ignore Whitespace,Regex,Search,Columns,Sort,Descending,View,Macro,Key") && csv.contains("\"Rust\",0,0,0,0,0,0,0,0,0,\"ext:rs\""),
                  "Export writes E0's Filters.csv");
            organize.reset();
            check(organize.filters() == defaultFilters(), "Reset puts the default filters back");
            check(organize.importCsv(csv) == 1 && organize.filters().last().name == QStringLiteral("Rust") && organize.filters().last().macro == QStringLiteral("rust"), "and Import adds the filters it does not have");
        }
        {
            SelectPropertyDialog pick({{QStringLiteral("Name"), QStringLiteral("File")}, {QStringLiteral("Run Count"), QStringLiteral("Index")}, {QStringLiteral("Title"), QStringLiteral("Metadata")}}, 1);
            check(pick.selectedRow() == 1 && pick.table()->columnCount() == 3 && pick.table()->horizontalHeaderItem(1)->text() == QStringLiteral("Type"), "Select Property lists names with their kinds and starts on the current one");
            pick.searchBox()->setText(QStringLiteral("tit"));
            check(pick.table()->isRowHidden(0) && pick.table()->isRowHidden(1) && !pick.table()->isRowHidden(2), "and its search box narrows them");
        }
        {
            SelectPropertyDialog pick(Choices::propertyRows(), ResultModel::Name);
            auto *tree = pick.findChild<QTreeWidget *>();
            auto *advanced = pick.findChild<QCheckBox *>();
            int normalCategories = 0;
            for (int at = 0; at < tree->topLevelItem(0)->childCount(); ++at) normalCategories += !tree->topLevelItem(0)->child(at)->isHidden();
            check(tree && tree->topLevelItemCount() == 2 && normalCategories == 9 && tree->topLevelItem(1)->isDisabled(),
                  "Select Property exposes canonical categories and explains unavailable Windows handlers");
            for (int row = 0; row < tree->topLevelItem(0)->childCount(); ++row)
                if (tree->topLevelItem(0)->child(row)->text(0) == QLatin1String("Audio")) tree->setCurrentItem(tree->topLevelItem(0)->child(row));
            pick.searchBox()->setText(QStringLiteral("Title"));
            check(pick.selectedRow() == ResultModel::Title, "category and text filters compose while preserving the underlying property ID");
            tree->setCurrentItem(tree->topLevelItem(0)); pick.searchBox()->setText(QStringLiteral("Last Author"));
            check(pick.selectedRow() < 0, "advanced-only properties are hidden until requested");
            advanced->setChecked(true);
            check(pick.selectedRow() == ResultModel::LastAuthor, "Show advanced properties exposes the supported advanced field");
            pick.searchBox()->setText(QStringLiteral("no-property-with-this-name"));
            check(pick.selectedRow() < 0 && !pick.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->isEnabled(), "an empty property search cannot accept a hidden selection");
            pick.searchBox()->clear();
            check(pick.selectedRow() >= 0, "clearing an empty property search restores an available selection");
            SelectPropertyDialog rename;
            rename.searchBox()->setText(QStringLiteral("Size"));
            check(rename.property() == QLatin1String("$size:"), "the recursive picker preserves rename insertion tokens");
        }
        {
            bool columnsShown = false, nestedAdd = false, nestedEdit = false;
            auto button = [](QWidget *owner, const QString &caption) -> QPushButton * {
                for (QPushButton *b : owner->findChildren<QPushButton *>()) if (b->text() == caption) return b;
                return nullptr;
            };
            QTimer::singleShot(0, [&] {
                auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
                if (!dialog) return;
                auto *list = dialog->findChild<QListWidget *>();
                columnsShown = dialog->windowTitle() == QLatin1String("Select Columns") && list && list->count() == 2;
                if (!columnsShown) { dialog->reject(); return; }
                QTimer::singleShot(0, [&] {
                    auto *picker = qobject_cast<SelectPropertyDialog *>(QApplication::activeModalWidget());
                    if (!picker) return;
                    nestedAdd = true; picker->searchBox()->setText(QStringLiteral("Title")); picker->accept();
                });
                button(dialog, QStringLiteral("&Add..."))->click();
                QTimer::singleShot(0, [&] {
                    auto *picker = qobject_cast<SelectPropertyDialog *>(QApplication::activeModalWidget());
                    if (!picker) return;
                    nestedEdit = true; picker->searchBox()->setText(QStringLiteral("Size"));
                    for (int row = 0; row < picker->table()->rowCount(); ++row) if (picker->table()->item(row, 0)->text() == QLatin1String("Size")) { picker->table()->selectRow(row); break; }  // (Windows has another Size, System.Size, further down)
                    picker->accept();
                });
                button(dialog, QStringLiteral("&Edit..."))->click();
                button(dialog, QStringLiteral("Move &Up"))->click(); dialog->accept();
            });
            const QList<int> chosen = Choices::pickColumns(nullptr, {ResultModel::Name, ResultModel::Path});
            if (chosen != QList<int>({ResultModel::Name, ResultModel::Size, ResultModel::Path})) {
                std::printf("  Select Columns: shown %d, add %d, edit %d, chosen", columnsShown, nestedAdd, nestedEdit);
                for (int column : chosen) std::printf(" %d", column);
                std::printf("\n");
            }
            check(columnsShown && nestedAdd && nestedEdit && chosen == QList<int>({ResultModel::Name, ResultModel::Size, ResultModel::Path}),
                  "Select Columns Add and Edit open child property selectors and Move Up preserves column order");
        }
        // Search History dialogs: the list with counts and dates, newest first, filtered, deleted from, exported and imported.
        {
            SearchStats stats;
            stats[QStringLiteral("older")] = {1, 1000};
            stats[QStringLiteral("newer")] = {3, 2000};
            stats[QStringLiteral("odd thing")] = {2, 1500};
            HistoryDialog find(QStringList({QStringLiteral("older"), QStringLiteral("newer"), QStringLiteral("odd thing")}), stats, false);
            check(find.rowCount() == 3 && find.searchAt(0) == QStringLiteral("newer") && find.searchAt(2) == QStringLiteral("older"), "Find Search History lists the searches by last date, newest first");
            find.filterBox()->setText(QStringLiteral("od"));
            check(find.rowCount() == 1 && find.searchAt(0) == QStringLiteral("odd thing"), "its search box narrows the list");
            find.accept();
            check(find.chosen() == QStringLiteral("odd thing"), "and OK picks the selected search");
            HistoryDialog organize(QStringList({QStringLiteral("older"), QStringLiteral("newer"), QStringLiteral("odd thing")}), stats, true);
            organize.selectRow(0);
            organize.deleteSelected();
            check(organize.history() == QStringList({QStringLiteral("older"), QStringLiteral("odd thing")}) && !organize.stats().contains(QStringLiteral("newer")), "Organize Search History deletes the selected search");
            const QByteArray csv = organize.exportCsv();
            check(csv.startsWith("Search,Search Count,Last Search Date") && csv.contains("\"odd thing\",2,"), "it exports E0's Search History.csv");
            organize.deleteAll();
            check(organize.rowCount() == 0 && organize.importCsv(csv) == 2 && organize.stats().value(QStringLiteral("odd thing")).count == 2 && organize.stats().value(QStringLiteral("odd thing")).last == 1500,
                  "Delete All empties it and importing that file brings the searches, counts and dates back");
        }
        // Native CSV shortcut codes survive export instead of silently becoming an empty field.
        {
            const QMap<int, QString> nativeKeys = {{0x034B, QStringLiteral("Ctrl+Alt+K")}, {0x0C7B, QStringLiteral("Meta+Shift+F12")},
                                                  {0x01BD, QStringLiteral("Ctrl+-")}, {0x052E, QStringLiteral("Ctrl+Shift+Del")}};
            for (auto it = nativeKeys.cbegin(); it != nativeKeys.cend(); ++it)
                check(Importer::keyCode(it.value()) == it.key() && Importer::keyText(it.key()) == QKeySequence::fromString(it.value(), QKeySequence::PortableText).toString(QKeySequence::PortableText),
                      "native shortcut export codes preserve modifiers, function/navigation keys and main-keyboard punctuation");
            check(Importer::keyCode(QString()) == 0 && Importer::keyCode(QStringLiteral("Ctrl+K, Ctrl+C")) == 0 &&
                      Importer::keyCode(QStringLiteral("Ctrl+Media Play")) == 0 && Importer::keyCode(QStringLiteral("Ctrl+")) == 0, "unsupported or multi-step shortcuts have no misleading native code");
            Filter filter; filter.name = QStringLiteral("Keyed"); filter.key = QStringLiteral("Ctrl+Alt+K"); filter.query = QStringLiteral("ext:rs");
            FiltersDialog exported({filter}); QString error;
            const QByteArray csv = exported.exportCsv(&error);
            FiltersDialog imported({});
            check(error.isEmpty() && Importer::parseCsv(csv).value(1).value(16) == QLatin1String("843") && imported.importCsv(csv) == 1 && imported.filters().first().key == filter.key,
                  "Filters CSV exports the native Key value and imports the shortcut back intact");
            for (int view : {-1, 0, 64, 128, 256}) {
                filter.view = view;
                FiltersDialog source({filter}), restored({});
                const QByteArray bytes = source.exportCsv(&error);
                const QString field = Importer::parseCsv(bytes).value(1).value(14);
                check(error.isEmpty() && field == (view < 0 ? QString() : QString::number(view)) && restored.importCsv(bytes) == 1 && restored.filters().first().view == view,
                      "Filters CSV preserves No change, explicit Details and thumbnail sizes independently");
            }
            filter.key = QStringLiteral("Ctrl+K, Ctrl+C"); FiltersDialog unsupported({filter});
            check(unsupported.exportCsv(&error).isEmpty() && error.contains(filter.name), "unrepresentable filter shortcuts fail before a partial CSV can be saved");
        }
        // Native migration preserves keypad/browser identity and scope instead of borrowing E1 defaults.
        {
            const QMap<int, QString> codes = {{0x0130, QStringLiteral("Ctrl+0")}, {0x0160, QStringLiteral("Ctrl+Num+0")},
                {0x016B, QStringLiteral("Ctrl+Num++")}, {0x016D, QStringLiteral("Ctrl+Num+-")}, {0x00A6, QStringLiteral("Back")},
                {0x00A7, QStringLiteral("Forward")}, {0x00AC, QStringLiteral("Home Page")}, {0x2143, QStringLiteral("[Result List]Ctrl+C")},
                {0x1143, QStringLiteral("[Search Edit]Ctrl+C")}};
            for (auto it = codes.cbegin(); it != codes.cend(); ++it) {
                const KeyBinding expected = KeyBinding::parse(it.value());
                const QString body = expected.key.toString(QKeySequence::PortableText);
                check(Importer::keyText(it.key(), true) == expected.text() && Importer::keyText(it.key()) == body && Importer::keyCode(body) == (it.key() & ~0x3000),
                      "native code round trips preserve keypad/browser identity and optional scope");
            }
            for (int digit = 0; digit < 10; ++digit) {
                const QKeySequence expected(QKeyCombination(Qt::ControlModifier | Qt::KeypadModifier, static_cast<Qt::Key>(Qt::Key_0 + digit)));
                check(Importer::keyText(0x0160 + digit) == expected.toString(QKeySequence::PortableText) && Importer::keyCode(expected.toString(QKeySequence::PortableText)) == 0x0160 + digit,
                      "all ten native keypad digits remain distinct from the main keyboard");
            }
            check(Importer::keyText(-1, true).isEmpty() && Importer::keyText(0x3143, true).isEmpty() && Importer::keyText(0x4143, true).isEmpty() &&
                      Importer::keyCode(QStringLiteral("Ctrl+Num+Back")) == 0 && Importer::keyCode(QStringLiteral("Ctrl++")) == 0,
                  "invalid native scope/flags and unsupported keypad aliases cannot become misleading shortcuts");
            Filter pad; pad.name = QStringLiteral("Pad"); pad.key = QStringLiteral("Ctrl+Num+0");
            FiltersDialog exported({pad}), restored({}); QString error;
            check(restored.importCsv(exported.exportCsv(&error)) == 1 && error.isEmpty() && restored.filters().first().key == pad.key,
                  "filter CSV retains a keypad shortcut through export and import");
            QTemporaryDir fixture; QFile ini(fixture.filePath(QStringLiteral("Everything.ini")));
            check(ini.open(QIODevice::WriteOnly), "the isolated native scope fixture opens");
            ini.write("[Everything]\nwindow_wide=900\nview_zoom_reset_keys=304,352\nhistory_home_keys=548,172\nfile_delete_keys=46\nedit_copy_keys=4419\n"); ini.close();
            const Importer::Plan plan = Importer::plan({fixture.path()}, {}, Options(), window.commands());
            check(!plan.options.shortcuts.contains(QStringLiteral("View/Zoom/Reset")) && !plan.options.shortcuts.contains(QStringLiteral("History/Home")) &&
                      plan.options.shortcuts.value(QStringLiteral("File/Delete")) == QLatin1String("Del") &&
                      plan.options.shortcuts.value(QStringLiteral("Edit/Copy")) == QLatin1String("[Search Edit]Ctrl+C") && plan.keysChanged == 2,
                  "native INI keeps equivalent browser/numpad defaults and honors scope-only changes including explicit Global");
        }
        // Omissions adds several selected files in one transaction and keeps empty/selection gates current.
        {
            QTemporaryDir files;
            for (const QString &name : {QStringLiteral("one.txt"), QStringLiteral("two.txt")}) {
                QFile file(files.filePath(name)); check(file.open(QIODevice::WriteOnly), "the disposable omission files can be created");
            }
            const bool nativeDisabled = QCoreApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
            QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
            OmissionsDialog dialog({});
            auto source = [&](int id) -> QPushButton * {
                for (QPushButton *button : dialog.findChildren<QPushButton *>())
                    if (button->property("canonicalTooltipSourceId").toInt() == id) return button;
                return nullptr;
            };
            auto *add = source(1006), *remove = source(1012), *all = source(1013);
            check(add && remove && all && !remove->isEnabled() && !all->isEnabled(), "empty omissions disable selected and all removal");
            QTimer::singleShot(0, &dialog, [&] {
                for (QWidget *widget : QApplication::topLevelWidgets()) if (auto *picker = qobject_cast<QFileDialog *>(widget)) picker->reject();
            });
            add->click();
            check(dialog.omissions().isEmpty(), "canceling the omissions file chooser leaves staged rules unchanged");
            for (int repeat = 0; repeat < 2; ++repeat) {
                bool multiple = false;
                QTimer::singleShot(0, &dialog, [&] {
                    for (QWidget *widget : QApplication::topLevelWidgets()) if (auto *picker = qobject_cast<QFileDialog *>(widget)) {
                        multiple = picker->fileMode() == QFileDialog::ExistingFiles;
                        picker->setDirectory(files.path());
                        if (auto *names = picker->findChild<QLineEdit *>(QStringLiteral("fileNameEdit"))) names->setText(QStringLiteral("\"one.txt\" \"two.txt\""));
                        QMetaObject::invokeMethod(picker, "accept", Qt::QueuedConnection);
                    }
                });
                add->click();
                check(multiple && dialog.omissions().size() == 2 && all->isEnabled(), "one multi-file choice adds both omission paths without duplicates on repeat");
            }
            check(dialog.omissions().contains({Omission::FilePath, files.filePath(QStringLiteral("one.txt"))}) &&
                      dialog.omissions().contains({Omission::FilePath, files.filePath(QStringLiteral("two.txt"))}), "multi-file omission stores exact selected file paths");
            auto *list = dialog.findChild<QTreeWidget *>();
            list->setCurrentItem(list->topLevelItem(0)); check(remove->isEnabled(), "selecting an omission enables removal");
            list->clearSelection(); check(!remove->isEnabled(), "deselecting an omission disables removal despite a current row");
            list->topLevelItem(0)->setSelected(true); remove->click();
            check(dialog.omissions().size() == 1 && all->isEnabled(), "removing a selected omission keeps Remove All available for remaining rules");
            all->click();
            check(dialog.omissions().isEmpty() && !remove->isEnabled() && !all->isEnabled(), "removing all omissions restores empty-state gates");
            // Edit changes one selected rule, Export and Import carry the rules through a CSV.
            {
                auto button = [&](const QString &text) -> QPushButton * {
                    for (QPushButton *b : dialog.findChildren<QPushButton *>()) if (b->text() == text) return b;
                    return nullptr;
                };
                QPushButton *edit = button(QStringLiteral("&Edit...")), *exportButton = button(QStringLiteral("E&xport..."));
                check(edit && exportButton && !edit->isEnabled() && !exportButton->isEnabled(), "Edit and Export wait for a selected rule and for a rule");
                dialog.add({Omission::Path, QStringLiteral("/a b")}); dialog.add({Omission::Extension, QStringLiteral("tmp")}); dialog.add({Omission::Pattern, QStringLiteral("/x/*/\"q\"")});
                check(exportButton->isEnabled() && !edit->isEnabled(), "Export turns on with the first rule, Edit only with a selection");
                list->selectAll();
                check(!edit->isEnabled(), "Edit stays off while several rules are selected");
                list->clearSelection();
                for (int i = 0; i < list->topLevelItemCount(); ++i) if (list->topLevelItem(i)->data(0, Qt::UserRole).toString() == QLatin1String("tmp")) list->topLevelItem(i)->setSelected(true);
                check(edit->isEnabled(), "Edit turns on for exactly one selected rule");
                QTimer::singleShot(0, &dialog, [&] {
                    if (auto *input = qobject_cast<QInputDialog *>(QApplication::activeModalWidget())) { input->setTextValue(QStringLiteral("bak")); input->accept(); }
                });
                edit->click();
                check(dialog.omissions().contains({Omission::Extension, QStringLiteral("bak")}) && !dialog.omissions().contains({Omission::Extension, QStringLiteral("tmp")}) && dialog.omissions().size() == 3, "Edit rewrites the selected rule in place");
                dialog.add({Omission::Extension, QStringLiteral("zip")});
                QTimer::singleShot(0, &dialog, [&] {
                    if (auto *input = qobject_cast<QInputDialog *>(QApplication::activeModalWidget())) { input->setTextValue(QStringLiteral("zip")); input->accept(); }
                });
                edit->click();
                check(dialog.omissions().contains({Omission::Extension, QStringLiteral("bak")}) && dialog.omissions().size() == 4, "Edit onto a rule that is already listed changes nothing");
                dialog.removeAll(); dialog.add({Omission::FilePath, QStringLiteral("/a b")}); dialog.add({Omission::Filter, QStringLiteral("ext:bak")}); dialog.add({Omission::Filter, QStringLiteral("\"quoted, 日本語\""), Omission::Folders});
                const QList<Omission> kept = dialog.omissions();
                const QByteArray csv = dialog.exportCsv();
                OmissionsDialog other({{Omission::FilePath, QStringLiteral("/a b")}});
                QString error;
                check(csv.startsWith("Filename,Type") && other.importCsv(csv, &error) == 2 && error.isEmpty() && other.omissions().size() == 3 &&
                          other.omissions().contains(kept[0]) && other.omissions().contains(kept[1]) && other.omissions().contains(kept[2]), "native CSV retains file and scoped-filter rules, skipping a rule already listed");
                check(other.importCsv("Type\nPath\n", &error) == 0 && !error.isEmpty() && other.omissions().size() == 3, "a CSV without Filename adds nothing");
                check(other.importCsv("Filename\n\"open", &error) == 0 && !error.isEmpty() && other.omissions().size() == 3, "an unfinished quoted field adds nothing");
                check(other.importCsv("Filename\n/plain\n", &error) == 1 && other.omissions().contains({Omission::Path, QStringLiteral("/plain")}), "a Filename-only CSV adds paths");
                // The list has E0's three columns and a Search box that narrows it; Add Filter asks for a search and what it leaves out.
                auto *headers = list->headerItem();
                check(list->columnCount() == 3 && headers->text(0) == QLatin1String("Filename") && headers->text(1) == QLatin1String("Type") && headers->text(2) == QLatin1String("Date Added") &&
                          list->header()->sortIndicatorSection() == 0 && list->header()->sortIndicatorOrder() == Qt::AscendingOrder, "the list shows Filename, Type and Date Added, sorted by Filename");
                auto *search = dialog.findChild<QLineEdit *>(QStringLiteral("omissionSearch"));
                dialog.removeAll(); dialog.add({Omission::Path, QStringLiteral("/home/a")}); dialog.add({Omission::Extension, QStringLiteral("tmp")}); dialog.add({Omission::Path, QStringLiteral("/home/b")});
                auto shown = [&] { int n = 0; for (int i = 0; i < list->topLevelItemCount(); ++i) n += !list->topLevelItem(i)->isHidden(); return n; };
                search->setText(QStringLiteral("home")); check(shown() == 2, "Search narrows the list by what the rows show");
                search->setText(QStringLiteral("extension")); check(shown() == 1, "and by their type");
                dialog.add({Omission::Extension, QStringLiteral("log")}); check(shown() == 2, "a rule added while searching is shown only if it matches");
                search->clear(); check(shown() == 4 && dialog.omissions().size() == 4, "clearing Search shows every rule and hides none from the result");
                dialog.removeAll();
                auto drive = [&](const QString &text, const char *radio, bool accept) {
                    QTimer::singleShot(0, &dialog, [=] {
                        if (QWidget *widget = QApplication::activeModalWidget()) {
                            auto *field = widget->findChild<QLineEdit *>(QStringLiteral("omitFilter"));
                            auto *ok = widget->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok);
                            if (field) field->setText(text);
                            if (auto *r = widget->findChild<QRadioButton *>(QString::fromLatin1(radio))) r->setChecked(true);
                            if (accept && ok->isEnabled()) static_cast<QDialog *>(widget)->accept(); else static_cast<QDialog *>(widget)->reject();
                        }
                    });
                };
                QPushButton *addFilter = button(QStringLiteral("Add Fi&lter..."));
                drive(QString(), "omitFiles", false); addFilter->click();
                check(dialog.omissions().isEmpty(), "Cancel in Add Omit Result Filter adds nothing");
                drive(QString(), "omitFiles", true); addFilter->click();
                check(dialog.omissions().isEmpty(), "OK stays off while the filter is empty");
                drive(QStringLiteral("a<b"), "omitFiles", true); addFilter->click();
                check(dialog.omissions().isEmpty(), "OK stays off for a filter with a group mark");
                drive(QStringLiteral("ext:tmp"), "omitFolders", true); addFilter->click();
                drive(QStringLiteral("size:>1gb"), "omitBoth", true); addFilter->click();
                drive(QStringLiteral("ext:log"), "omitFiles", true); addFilter->click();
                const QList<Omission> filters = dialog.omissions();
                auto has = [&](const QString &text, int scope) { for (const Omission &o : filters) if (o.kind == Omission::Filter && o.text == text && o.scope == scope) return true; return false; };
                check(filters.size() == 3 && has(QStringLiteral("ext:tmp"), Omission::Folders) && has(QStringLiteral("size:>1gb"), Omission::FilesAndFolders) && has(QStringLiteral("ext:log"), Omission::Files),
                      "Add Omit Result Filter keeps the filter and what it omits");
                for (int i = 0; i < list->topLevelItemCount(); ++i) if (list->topLevelItem(i)->text(0) == QLatin1String("ext:log")) list->topLevelItem(i)->setSelected(true);
                for (int i = 0; i < list->topLevelItemCount(); ++i) if (list->topLevelItem(i)->text(0) != QLatin1String("ext:log")) list->topLevelItem(i)->setSelected(false);
                drive(QStringLiteral("ext:log"), "omitFolders", true); edit->click();
                check(dialog.omissions().contains({Omission::Filter, QStringLiteral("ext:log"), Omission::Folders}) && !dialog.omissions().contains({Omission::Filter, QStringLiteral("ext:log"), Omission::Files}), "Edit on a filter reopens the filter window with its scope");
                const QByteArray filterCsv = dialog.exportCsv();
                OmissionsDialog again({});
                check(again.importCsv(filterCsv, &error) == 3 && again.omissions() == dialog.omissions() && filterCsv.startsWith("Filename,Type,Date Added,Disabled"), "filters keep their scope through native Export and Import");
            }
            QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs, nativeDisabled);
        }
        // Measured native omission types, import dates, disabled state and legacy migration.
        {
            const qint64 started = QDateTime::currentSecsSinceEpoch();
            OmissionsDialog native({}); QString error;
            const QByteArray csv = "Filename,Type,Date Added,Disabled\r\n"
                                   "\"/folder\",1,134393332733265557,0\r\n"
                                   "\"/file with space \",2,134393332733265558,1\r\n"
                                   "\"ext:all\",3,134393332733265559,0\r\n"
                                   "\"ext:folders\",4,134393332733265560,0\r\n"
                                   "\"ext:files\",5,134393332733265561,1\r\n";
            check(native.importCsv(csv, &error) == 5 && error.isEmpty(), "native omission CSV imports all five measured types");
            const QList<Omission> imported = native.omissions();
            auto rule = [&](const QString &text) {
                for (const Omission &o : native.omissions()) if (o.text == text) return o;
                return Omission{};
            };
            check(rule(QStringLiteral("/folder")).kind == Omission::FolderPath && rule(QStringLiteral("/file with space ")).kind == Omission::FilePath &&
                      rule(QStringLiteral("ext:all")).scope == Omission::FilesAndFolders && rule(QStringLiteral("ext:folders")).scope == Omission::Folders &&
                      rule(QStringLiteral("ext:files")).scope == Omission::Files && rule(QStringLiteral("ext:files")).disabled && rule(QStringLiteral("ext:files")).term().isEmpty(),
                  "native numeric types retain path kinds, filter scopes and Disabled without trimming filenames");
            bool importDates = true;
            for (const Omission &o : imported) importDates &= o.added >= started && o.added <= QDateTime::currentSecsSinceEpoch();
            check(importDates, "native imports assign Date Added at import time as E0 does");
            const auto exported = Importer::parseCsv(native.exportCsv(&error));
            bool nativeDates = error.isEmpty();
            for (int i = 1; i < exported.size(); ++i) nativeDates &= Importer::unixOfFiletime(exported[i][2].toLongLong()) >= started;
            check(nativeDates && exported[0] == QStringList({QStringLiteral("Filename"), QStringLiteral("Type"), QStringLiteral("Date Added"), QStringLiteral("Disabled")}),
                  "omission exports use native headers and FILETIME units");
            auto *list = native.findChild<QTreeWidget *>();
            QTreeWidgetItem *file = nullptr;
            for (int i = 0; i < list->topLevelItemCount(); ++i) if (list->topLevelItem(i)->data(0, Qt::UserRole).toString() == QLatin1String("/file with space ")) file = list->topLevelItem(i);
            auto *enable = native.findChild<QAction *>(QStringLiteral("enableOmission"));
            auto *disable = native.findChild<QAction *>(QStringLiteral("disableOmission"));
            list->clearSelection();
            check(enable && disable && !enable->isEnabled() && !disable->isEnabled() && enable->text() == QLatin1String("E&nable") && disable->text() == QLatin1String("D&isable"),
                  "native Enable/Disable letters and selection gates are retained");
            if (file && enable && disable) {
                list->setCurrentItem(file);
                check(file->checkState(0) == Qt::Unchecked && enable->isEnabled() && !disable->isEnabled(), "unchecked imported omission is disabled and offers Enable");
                enable->trigger();
                check(!rule(QStringLiteral("/file with space ")).disabled && !enable->isEnabled() && disable->isEnabled(), "Enable activates a disabled rule without replacing it");
                QKeyEvent spacePress(QEvent::KeyPress, Qt::Key_Space, Qt::NoModifier);
                QKeyEvent spaceRelease(QEvent::KeyRelease, Qt::Key_Space, Qt::NoModifier);
                QApplication::sendEvent(list, &spacePress);
                QApplication::sendEvent(list, &spaceRelease);
                check(rule(QStringLiteral("/file with space ")).disabled, "Space toggles the native omission checkbox");
            }
            check(native.importCsv("Filename,Type,Disabled\nvalid,3,0\nfuture,99,0\n", &error) == 0 && !error.isEmpty() && native.omissions().size() == 5,
                  "an unsupported native type rejects the whole import before adding earlier rows");
            check(native.importCsv("Filename,Type,Disabled\nvalid,3,0\nbad,3,2\n", &error) == 0 && !error.isEmpty() && native.omissions().size() == 5,
                  "an invalid Disabled field cannot partially import rules");
            OmissionsDialog legacy({});
            check(legacy.importCsv("Filename,Type,Scope,Date Added\n/a,Path,All,1700000000\ntmp,Extension,All,1700000001\n/x/*,Pattern,All,1700000002\next:log,Filter,Folders,1700000003\n", &error) == 4 && error.isEmpty(),
                  "earlier E1 omission CSV kinds, scopes and Unix dates remain readable");
            bool legacyDates = true; for (const Omission &o : legacy.omissions()) legacyDates &= o.added >= 1700000000 && o.added <= 1700000003;
            const auto normalized = Importer::parseCsv(legacy.exportCsv(&error));
            check(legacyDates && error.isEmpty() && normalized.size() == 5 && normalized[1][1] == QLatin1String("3"),
                  "legacy dates remain and extra rule kinds export as native search filters");
            OmissionsDialog invalid({{Omission::Pattern, QStringLiteral("/x/\"quote\"")}});
            check(invalid.exportCsv(&error).isEmpty() && !error.isEmpty(), "unrepresentable extra rules fail export explicitly");
            OmissionsDialog zero({});
            check(zero.importCsv("Filename,Type,Disabled\next:old,0,1\n", &error) == 1 && zero.omissions()[0].kind == Omission::Filter && zero.omissions()[0].disabled,
                  "native import type zero normalizes to an all-results filter as measured in E0");
        }
        // Organizer imports stage complete modeled bookmark fields and reject malformed files atomically.
        {
            Bookmark existing; existing.name = QStringLiteral("Existing"); existing.folder = QStringLiteral("Work"); existing.state.query = QStringLiteral("kept");
            BookmarksDialog dialog({existing}); QString error; QStringList notes;
            const QByteArray csv = R"bookmarkcsv(Name,Type,Folder,Case,Whole Word,Path,Diacritic,Prefix,Suffix,Ignore Punctuation,Ignore Whitespace,Regex,Search,Filter,Columns,Sort,Descending,View,File List,Macro,Key,Icon,Index,Host,Link Type
Existing,0,Work,1,0,,1,,,,,0,ext:rs,Audio,Name;Path;Size,Date Modified,1,0,,rust,843,folder,,,
"Quoted ""name"",日本語",0,Work,1,0,,1,,,,,0,ext:rs,Audio,Name;Path;Size,Date Modified,1,0,,rust,843,folder,,,
"Quoted ""name"",日本語",0,Work,1,0,,1,,,,,0,ext:rs,Audio,Name;Path;Size,Date Modified,1,0,,rust,843,folder,,,
"Quoted ""name"",日本語",0,Other,1,0,,1,,,,,0,ext:rs,Audio,Name;Path;Size,Date Modified,1,0,,rust,843,folder,,,
Separator,2,Work,1,0,,1,,,,,0,ext:rs,Audio,Name;Path;Size,Date Modified,1,0,,rust,843,folder,,,
)bookmarkcsv";
            check(dialog.importCsv(csv, &error, &notes) == 3 && error.isEmpty() && notes.isEmpty(), "bookmark import merges unique searches and retains native separator records");
            const QList<Bookmark> imported = dialog.bookmarks();
            const Bookmark keyed = imported.value(1);
            check(imported.size() == 4 && imported.last().kind == 2 && imported.first().state.query == QLatin1String("kept") && keyed.name == QStringLiteral("Quoted \"name\",日本語") &&
                      keyed.folder == QLatin1String("Work") && imported.value(2).folder == QLatin1String("Other") && keyed.state.query == QLatin1String("ext:rs") &&
                      keyed.modes[0] == 1 && keyed.modes[1] == 0 && keyed.modes[2] == -1 && keyed.modes[3] == 0 && keyed.modes[4] == 1 &&
                      keyed.columns == QList<int>({ResultModel::Name, ResultModel::Path, ResultModel::Size}) && keyed.sortColumn == ResultModel::Modified &&
                      keyed.sortOrder == Qt::DescendingOrder && keyed.view == 0 && keyed.filterName == QLatin1String("Audio") && keyed.macro == QLatin1String("rust") &&
                      keyed.key == QLatin1String("Ctrl+Alt+K") && keyed.icon == QLatin1String("folder"),
                  "bookmark CSV retains quoted Unicode names, independent matching states, columns, sort, Details view, filter, macro, icon and shortcut");
            check(dialog.importCsv(csv, &error, &notes) == 0 && dialog.bookmarks().size() == 4, "repeated bookmark import does not duplicate existing folder/name pairs");
            dialog.table()->topLevelItem(0)->setText(0, QStringLiteral("Renamed"));
            check(dialog.importCsv(csv, &error, &notes) == 1 && dialog.bookmarks().size() == 5, "import deduplication follows staged names rather than original records");
            const int count = dialog.bookmarks().size();
            check(dialog.importCsv("Other,Columns\nwrong,data\n", &error) == 0 && !error.isEmpty() && dialog.bookmarks().size() == count,
                  "missing bookmark headers leave the staged list untouched");
            check(dialog.importCsv("Name,Search\n\"unfinished", &error) == 0 && !error.isEmpty() && dialog.bookmarks().size() == count,
                  "unfinished CSV quoting cannot import a partial bookmark list");
            check(dialog.importCsv(QByteArray(Importer::BookmarkCsvMaxBytes + 1, 'x'), &error) == 0 && error.contains(QLatin1String("4 MiB")) && dialog.bookmarks().size() == count,
                  "bookmark imports enforce their byte limit before parsing or staging");
            check(dialog.importCsv("Name,Search\n", &error) == 0 && error.isEmpty() && dialog.bookmarks().size() == count,
                  "a valid empty bookmark CSV does not clear existing entries");
            const auto contextual = Importer::bookmarksFromCsv("Name,Search,Index,Host,Link Type\nContext,abc,0,private-host.example,1\n", {}, &error, &notes);
            check(contextual.size() == 1 && error.isEmpty() && notes.join(QLatin1Char(' ')).contains(QLatin1String("index/server/link")) &&
                      !notes.join(QLatin1Char(' ')).contains(QLatin1String("private-host.example")), "unsupported native bookmark context is reported without exposing its values");
            // Export writes Everything's columns and reads back unchanged; a key it cannot encode stops the export.
            const auto records = Importer::bookmarksFromCsv("Name,Type,Folder,Search\nEmpty,1,Work,\n(Separator),2,Work,\n(Separator),2,Work,\n", {}, &error, &notes);
            check(records.size() == 3 && records[0].kind == 1 && records[1].kind == 2, "native empty folders and repeated separators are retained");
            BookmarksDialog kinds(records);
            const QByteArray kindCsv = kinds.exportCsv(&error);
            const auto kindBack = Importer::bookmarksFromCsv(kindCsv, {}, &error, &notes);
            check(error.isEmpty() && kindBack.size() == 3 && kindBack[0].kind == 1 && kindBack[2].kind == 2 && kinds.importCsv(kindCsv, &error, &notes) == 0,
                  "folder and separator CSV round trips preserve types, order and multiplicity without repeated-import duplication");
            kinds.importCsv("Name,Type,Folder,Search\nChild,0,Work/Empty,ext:rs\n", &error);
            kinds.table()->topLevelItem(0)->setText(0, QStringLiteral("Renamed"));
            check(kinds.bookmarks().last().folder == QLatin1String("Work/Renamed"), "renaming a staged bookmark folder moves its descendants");
            kinds.table()->setCurrentItem(kinds.table()->topLevelItem(0)); kinds.table()->topLevelItem(0)->setSelected(true);
            for (auto *button : kinds.findChildren<QPushButton *>()) if (button->text() == QLatin1String("&Delete")) button->click();
            check(kinds.bookmarks().size() == 2 && kinds.bookmarks().first().kind == 2, "deleting a staged bookmark folder removes its descendants and preserves siblings");
            saveBookmarks(records); const auto savedKinds = loadBookmarks();
            check(savedKinds.size() == 3 && savedKinds[0].kind == 1 && savedKinds[2].kind == 2, "bookmark settings preserve record types");
            saveBookmarks({});
            Bookmark full; full.name = QStringLiteral("Full, \"one\""); full.folder = QStringLiteral("A/B"); full.state.query = QStringLiteral("ext:rs \"x y\"");
            full.folder = QStringLiteral("Work & 100%/Child 日本語");
            full.modes = {1, 0, -1, 1, 0, 1, -1, 0, 1}; full.filterName = QStringLiteral("Audio"); full.columns = {ResultModel::Name, ResultModel::Size};
            full.sortColumn = ResultModel::Modified; full.sortOrder = Qt::DescendingOrder; full.view = 48; full.macro = QStringLiteral("m"); full.key = QStringLiteral("Ctrl+Alt+K"); full.icon = QStringLiteral("folder");
            Bookmark plain; plain.name = QStringLiteral("Plain"); plain.state.query = QStringLiteral("abc");
            BookmarksDialog source({full, plain}), target({});
            const QByteArray written = source.exportCsv(&error);
            const QList<Bookmark> back = (target.importCsv(written, &error, &notes), target.bookmarks());
            check(error.isEmpty() && written.startsWith("Name,Type,Folder,Case,") && back.size() == 2 && back[0].name == full.name && back[0].folder == full.folder && back[0].state.query == full.state.query &&
                      back[0].modes == full.modes && back[0].filterName == full.filterName && back[0].columns == full.columns && back[0].sortColumn == full.sortColumn &&
                      back[0].sortOrder == full.sortOrder && back[0].view == full.view && back[0].macro == full.macro && back[0].key == full.key && back[0].icon == full.icon &&
                      back[1].name == plain.name && back[1].sortColumn == -1 && back[1].view == -1 && back[1].columns.isEmpty() && back[1].key.isEmpty(),
                  "bookmark export round trips every modeled field, and unset ones stay unset");
            check(Importer::parseCsv(written)[1][2] == QLatin1String("Work%20%26%20100%25/Child%20%E6%97%A5%E6%9C%AC%E8%AA%9E"),
                  "native bookmark folder paths escape components and retain slash hierarchy separators");
            const auto nativeFolders = Importer::bookmarksFromCsv("Name,Search,Folder\nNested,abc,Hierarchy%20Root/Child%20日本語\nLiteral,abc,Back%5Cslash\nUnsupported,abc,Literal%2Fslash\n", {}, &error, &notes);
            check(nativeFolders.size() == 2 && nativeFolders[0].folder == QStringLiteral("Hierarchy Root/Child 日本語") && nativeFolders[1].folder == QLatin1String("Back\\slash") &&
                      notes.join(QLatin1Char(' ')).contains(QLatin1String("literal slash")),
                  "native folder imports decode names, preserve literal backslashes and report unrepresentable literal slashes");
            Bookmark odd = plain; odd.key = QStringLiteral("Ctrl+K, Ctrl+C");
            BookmarksDialog unsupported({odd});
            check(unsupported.exportCsv(&error).isEmpty() && error.contains(odd.name), "an unrepresentable bookmark shortcut stops the export");
            Bookmark local = plain; local.name = QStringLiteral("Local"); local.fileListLocal = true;
            Bookmark fileList = plain; fileList.name = QStringLiteral("File List"); fileList.fileList = QStringLiteral("Z:\\tmp\\fixture.efu");
            BookmarksDialog indexes({plain, local, fileList});
            const QByteArray indexCsv = indexes.exportCsv(&error);
            const QList<QStringList> indexRows = Importer::parseCsv(indexCsv);
            check(error.isEmpty() && indexRows[1][18].isEmpty() && indexRows[2][18] == QLatin1String("0") && indexRows[3][18] == QLatin1String("1") &&
                      indexRows[1][21] == QLatin1String("0") && indexRows[3][19] == fileList.fileList,
                  "bookmark export uses measured native No change, Local database and File List index codes and default link type");
            Importer::PathMap mapped; mapped.drives.insert(QStringLiteral("z"), QStringLiteral("/"));
            const auto indexBack = Importer::bookmarksFromCsv(indexCsv, mapped, &error, &notes);
            check(error.isEmpty() && notes.isEmpty() && indexBack.size() == 3 && !indexBack[0].fileListLocal && indexBack[0].fileList.isEmpty() &&
                      indexBack[1].fileListLocal && indexBack[1].fileList.isEmpty() && !indexBack[2].fileListLocal && indexBack[2].fileList == QLatin1String("/tmp/fixture.efu"),
                  "bookmark index choices survive import with explicit path mapping and no false server-context warning");
            const auto nativeDefaults = Importer::bookmarksFromCsv("Name,Search,Index,File List,Link Type\nNative,abc,,,0\nNormalized,abc,,,1\n", {}, &error, &notes);
            check(nativeDefaults.size() == 2 && notes.isEmpty(), "inactive native link-type defaults do not report unsupported bookmark context");
            const auto unused = Importer::bookmarksFromCsv("Name,Search,Index,File List\nUnused,abc,,Z:\\tmp\\unused.efu\n", mapped, &error, &notes);
            check(unused.size() == 1 && unused[0].fileList.isEmpty() && !notes.isEmpty(), "No change index does not silently become a file-list selection");
            const auto legacyList = Importer::bookmarksFromCsv("Name,Search,File List\nLegacy,abc,Z:\\tmp\\fixture.efu\n", mapped, &error, &notes);
            check(legacyList.size() == 1 && legacyList[0].fileList == QLatin1String("/tmp/fixture.efu"), "legacy bookmark CSVs without an Index column still select their file list");
        }
        // Organizer Search filters presentation without dropping staged records or acting on hidden selections.
        {
            Bookmark first; first.name = QStringLiteral("Match first"); first.folder = QStringLiteral("Work");
            Bookmark hidden; hidden.name = QStringLiteral("Other");
            Bookmark last; last.name = QStringLiteral("Match last");
            BookmarksDialog dialog({first, hidden, last});
            dialog.setEditor([](Bookmark *) { return true; });
            auto *search = dialog.findChild<QLineEdit *>(QStringLiteral("bookmarkSearch"));
            auto *list = dialog.table();
            auto button = [&](int id) -> QPushButton * {
                for (auto *b : dialog.findChildren<QPushButton *>())
                    if (b->property("canonicalTooltipSourceId").toInt() == id) return b;
                return nullptr;
            };
            auto *edit = button(1032), *remove = button(1033), *up = button(1034), *down = button(1035);
            dialog.layout()->activate();
            QList<int> order;
            for (int id : {1031, 1032, 1034, 1035, 1033, 1036, 1037}) order.append(button(id)->mapTo(&dialog, QPoint()).y());
            check(std::is_sorted(order.begin(), order.end()) && button(1037)->text() == QLatin1String("E&xport..."),
                  "bookmark actions and Export access letter follow the native organizer order");
            search->setText(QStringLiteral("MATCH"));
            check(!list->topLevelItem(0)->isHidden() && list->topLevelItem(1)->isHidden() && !list->topLevelItem(2)->isHidden() && dialog.bookmarks().size() == 3,
                  "bookmark Search ignores case and retains hidden records");
            list->setCurrentItem(list->topLevelItem(0));
            check(!up->isEnabled() && down->isEnabled(), "filtered move boundaries follow visible bookmarks");
            down->click();
            check(dialog.bookmarks()[2].name == first.name && !down->isEnabled() && up->isEnabled(), "moving a filtered bookmark skips hidden rows");
            search->setText(QStringLiteral("no match"));
            check(!edit->isEnabled() && !remove->isEnabled() && !up->isEnabled() && !down->isEnabled(), "a hidden bookmark cannot be edited, deleted or moved");
            QString error;
            check(dialog.exportCsv(&error).contains("Other") && error.isEmpty(), "bookmark export retains records hidden by Search");
            check(dialog.importCsv("Name,Search\nImported,abc\n", &error) == 1 && list->topLevelItem(3)->isHidden(), "import respects the current bookmark Search");
            search->clear();
            check(list->topLevelItemCount() == 4 && !list->topLevelItem(3)->isHidden() && list->dragDropMode() == QAbstractItemView::InternalMove,
                  "clearing bookmark Search restores all records and drag reordering");
            list->setCurrentItem(list->topLevelItem(0));
            search->setText(QStringLiteral("Other"));
            list->topLevelItem(0)->setText(0, QStringLiteral("Renamed"));
            check(list->topLevelItem(0)->isHidden() && !remove->isEnabled(), "renaming a bookmark refreshes Search and selection gates");
        }
        // New Bookmark in the organizer stages complete records and honors child cancellation.
        {
            BookmarksDialog dialog({});
            auto source = [&](int id) -> QPushButton * {
                for (QPushButton *button : dialog.findChildren<QPushButton *>())
                    if (button->property("canonicalTooltipSourceId").toInt() == id) return button;
                return nullptr;
            };
            QPushButton *add = source(1031), *edit = source(1032), *remove = source(1033), *up = source(1034), *down = source(1035);
            check(add && !add->isEnabled() && edit && !edit->isEnabled() && remove && !remove->isEnabled(), "empty bookmark organizer disables unavailable editor and selection actions");
            dialog.setEditor([](Bookmark *) { return false; });
            add->click();
            check(add->isEnabled() && dialog.bookmarks().isEmpty(), "canceling New Bookmark leaves the organizer unchanged");
            dialog.setEditor([](Bookmark *bookmark) {
                bookmark->name = QStringLiteral("New"); bookmark->folder = QStringLiteral("Work"); bookmark->state.query = QStringLiteral("ext:rs");
                bookmark->modes[0] = 1; bookmark->macro = QStringLiteral("newmacro"); return true;
            });
            add->click();
            const QList<Bookmark> added = dialog.bookmarks();
            check(added.size() == 1 && added.first().folder == QLatin1String("Work") && added.first().state.query == QLatin1String("ext:rs") && added.first().modes[0] == 1 &&
                      added.first().macro == QLatin1String("newmacro") && edit->isEnabled() && remove->isEnabled() && !up->isEnabled() && !down->isEnabled(),
                  "New Bookmark stages a full record, selects it, and updates action boundaries");
            add->click();
            check(dialog.bookmarks().size() == 2 && up->isEnabled() && !down->isEnabled(), "a second staged bookmark enables Move Up at the last row");
            auto *list = dialog.table();
            list->clearSelection();
            check(!edit->isEnabled() && !remove->isEnabled() && !up->isEnabled() && !down->isEnabled(), "deselecting a bookmark disables actions even if it remains current");
            list->topLevelItem(1)->setSelected(true);
            up->click();
            check(!up->isEnabled() && down->isEnabled(), "bookmark move boundaries update after reordering");
            remove->click(); remove->click();
            check(dialog.bookmarks().isEmpty() && !edit->isEnabled() && !remove->isEnabled() && !up->isEnabled() && !down->isEnabled(),
                  "deleting the last bookmark disables all selection actions again");
        }
        // Options History sorting reaches both dialogs and survives their list mutations.
        {
            const QStringList searches = {QStringLiteral("z-last"), QStringLiteral("Beta"), QStringLiteral("alpha")};
            const SearchStats stats = {{QStringLiteral("z-last"), {2, 3000}}, {QStringLiteral("Beta"), {12, 1000}}, {QStringLiteral("alpha"), {3, 2000}}};
            const QStringList first = {QStringLiteral("z-last"), QStringLiteral("Beta"), QStringLiteral("alpha")};
            for (bool organize : {false, true}) for (int mode = 0; mode < 3; ++mode) {
                HistoryDialog dialog(searches, stats, organize, nullptr, mode);
                check(dialog.searchAt(0) == first[mode] && dialog.history() == searches,
                      "both History dialogs honor date, numeric count and case-insensitive text defaults without reordering storage");
                dialog.filterBox()->setText(QStringLiteral("Beta"));
                check(dialog.rowCount() == 1 && dialog.searchAt(0) == QStringLiteral("Beta"), "History filtering keeps the configured sort usable");
                dialog.filterBox()->clear();
                auto *table = dialog.findChild<QTableWidget *>();
                table->sortByColumn(0, Qt::DescendingOrder);
                dialog.importCsv("Search,Search Count,Last Search Date\r\nmiddle,1,0\r\n");
                check(dialog.searchAt(0) == QStringLiteral("z-last"), "History import retains a manually chosen column sort");
                dialog.selectRow(0); dialog.deleteSelected();
                check(dialog.searchAt(0) == QStringLiteral("middle"), "History deletion retains a manually chosen column sort");
            }
            const Options saved = window.options();
            Options sorted = saved; sorted.historySort = 1; window.applyOptions(sorted);
            for (bool organize : {false, true}) {
                bool configured = false;
                QTimer::singleShot(0, &window, [&] {
                    for (QWidget *widget : QApplication::topLevelWidgets()) if (auto *dialog = qobject_cast<HistoryDialog *>(widget)) {
                        auto *table = dialog->findChild<QTableWidget *>();
                        configured = table && table->horizontalHeader()->sortIndicatorSection() == 1 && table->horizontalHeader()->sortIndicatorOrder() == Qt::DescendingOrder;
                        dialog->reject();
                    }
                });
                if (organize) window.organizeSearchHistory(); else window.findSearchHistory();
                check(configured, "MainWindow passes the History sort setting to Find and Organize");
            }
            window.applyOptions(saved);
            HistoryDialog extremes({QStringLiteral("very-new"), QStringLiteral("normal")},
                                   {{QStringLiteral("very-new"), {1, std::numeric_limits<qint64>::max()}}, {QStringLiteral("normal"), {1, 2000}}}, false);
            check(extremes.searchAt(0) == QStringLiteral("very-new"), "History date sorting does not overflow when imported dates are large");
        }
        // Closed windows (kept for all windows in the settings) and the trail of searches.
        {
            QSettings s;
            s.beginWriteArray(QStringLiteral("closedWindows"), 2);
            s.setArrayIndex(0);
            s.setValue(QStringLiteral("tabs"), QStringList({QStringLiteral("one"), QStringLiteral("two")}));
            s.setArrayIndex(1);
            s.setValue(QStringLiteral("tabs"), QStringList({QString()}));
            s.endArray();
            window.historyMenu()->aboutToShow();
            QStringList names;
            for (QAction *a : window.closedWindowsMenu()->actions()) names << QString(a->text()).remove(QLatin1Char('&'));
            check(window.closedWindowsMenu()->isEnabled() && names == QStringList({QStringLiteral("one (and 1 other tab)"), QStringLiteral("(Empty)"), QString(), QStringLiteral("Reopen All Windows")}),
                  "Recently Closed Windows lists each with how many other tabs it had, a line and Reopen All Windows");
            s.remove(QStringLiteral("closedWindows"));
            window.historyMenu()->aboutToShow();
            check(!window.closedWindowsMenu()->isEnabled(), "and is off with none");
            const int tail = static_cast<int>(window.historyMenu()->actions().size());
            bool marked = false;
            for (int i = 11; i < tail; ++i) marked = marked || window.historyMenu()->actions()[i]->isChecked();
            check(tail > 11 && marked, "the trail of searches ends the History menu, with a mark on the one shown");
        }
        check(window.troubleshootingText().contains(QStringLiteral("Service socket:")) && window.troubleshootingText().contains(QStringLiteral("Settings:")), "troubleshooting information names the socket and the settings file");
    }
}
