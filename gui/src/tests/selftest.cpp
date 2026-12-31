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

int selfTest(const QString &socket) {
    int failures = 0;
    auto check = [&](bool ok, const char *what) {
        std::printf("%s: %s\n", ok ? "ok" : "FAIL", what);
        if (!ok) ++failures;
    };
    QString error;
    ResultModel model(socket);

    // Ask the service how it is, and wait for the answer.
    bool answered = false, healthy = false;
    {
        QEventLoop loop;
        QObject::connect(&model, &ResultModel::statusPolled, &loop, [&](bool ok, const QString &, quint64 version) {
            answered = true;
            healthy = ok;
            loop.quit();
        });
        model.pollStatus();
        QTimer::singleShot(10000, &loop, &QEventLoop::quit);
        loop.exec();
    }
    check(answered && healthy, "the service answers");

    check(model.searchAndWait(QStringLiteral("ext:rs"), 0, ev::SortName, &error), "a search runs");
    const int total = model.rowCount();
    check(total > 300, "there are enough results to span pages");
    const ev::Row *first = model.waitForRow(0);
    check(first && !first->isDir() && first->name().endsWith(".rs"), "the first row is a .rs file");
    const ev::Row *across = model.waitForRow(256);
    check(across && first && across->path != first->path, "a row on the second page is a different file");
    check(model.waitForRow(total - 1) != nullptr && model.row(total) == nullptr, "the last row exists and the next does not");
    check(model.row(0) != nullptr && model.data(model.index(0, ResultModel::Name), Qt::DisplayRole).toString().endsWith(QStringLiteral(".rs")),
          "the model gives out names");
    check(!model.data(model.index(0, ResultModel::Name), Qt::DecorationRole).value<QIcon>().isNull(), "a file has an icon");
    {
        bool titled = true;
        // A Windows property slot has a title once a property is put in it.
        for (int c = 0; c < ResultModel::ColumnCount; ++c) titled &= ResultModel::isWindowsPropertyColumn(c) || !ResultModel::columnTitle(c).isEmpty();
        check(titled && ResultModel::isMediaColumn(ResultModel::Authors) && ResultModel::columnTitle(ResultModel::LineCount) == QStringLiteral("Line Count"),
              "every column has a title, and the new property columns ask for properties");
    }
    {
        const QImage light = appIcon(false).pixmap(64, 64).toImage(), dark = appIcon(true).pixmap(64, 64).toImage();
        check(!light.isNull() && !dark.isNull() && light != dark && light.pixelColor(32, 32) != dark.pixelColor(2, 2),
              "the program has an icon for a light theme and another for a dark one");
    }

    // A fast scroll touches many pages in a burst; the page left on screen must arrive without waiting for the rest.
    // The quickest of three: one can wait for whatever else the computer does just then (#350).
    qint64 landing = -1;
    for (int round = 0; round < 3 && (landing < 0 || landing >= 1500); ++round) {
        if (!model.searchAndWait(QString(), 0, ev::SortName, &error) || model.rowCount() <= 256 * 120) break;
        for (int page = 1; page <= 100; ++page) model.row(page * 256);
        QElapsedTimer timer;
        timer.start();
        const bool arrived = model.waitForRow(110 * 256) != nullptr;
        landing = arrived ? timer.elapsed() : 60000;
    }
    if (landing >= 0) check(landing < 1500, "after a burst of page requests the last page shown arrives quickly");

    check(model.searchAndWait(QStringLiteral("ext:rs"), ev::Descending, ev::SortSize, &error), "a search sorted by size runs");
    bool descending = true;
    quint64 previous = UINT64_MAX;
    for (int i = 0; i < 600 && i < model.rowCount(); ++i) {
        const ev::Row *r = model.waitForRow(i);
        if (!r || r->size > previous) descending = false;
        if (r) previous = r->size;
    }
    check(descending, "sizes never increase down the list, across a page boundary");

    check(model.searchAndWait(QStringLiteral("^lib.*\\.so$"), ev::Regex, ev::SortName, &error) && model.rowCount() > 0,
          "a regular expression search runs");
    const QRegularExpression pattern(QStringLiteral("^lib.*\\.so$"), QRegularExpression::CaseInsensitiveOption);
    bool allMatch = true;
    for (int i = 0; i < 300 && i < model.rowCount(); ++i)
        if (const ev::Row *r = model.waitForRow(i)) allMatch &= pattern.match(QString::fromUtf8(r->name())).hasMatch();
    check(allMatch, "every result matches the expression");

    const int before = model.rowCount();
    check(!model.searchAndWait(QStringLiteral("dupe:crc65"), 0, ev::SortName, &error) && error.contains(QStringLiteral("not supported yet")),
          "an unsupported search is refused with a reason");
    check(model.rowCount() == before, "a refused search leaves the results alone");

    // Many searches in a row, as typing makes: only the last one counts, and the list ends up as that search.
    for (const char *q : {"a", "ab", "abc", "abcd"}) model.search(QString::fromLatin1(q), 0, ev::SortName);
    check(model.searchAndWait(QStringLiteral("readme"), 0, ev::SortName, &error), "the newest of several quick searches finishes");
    const ev::Row *newest = model.waitForRow(0);
    check(newest && newest->name().toLower().contains("readme"), "and its results are the ones shown");

    // The selection is kept by entry: select some rows, sort differently, and they must be found again.
    check(model.searchAndWait(QStringLiteral("ext:rs"), 0, ev::SortName, &error), "a list to select from");
    QVector<QByteArray> chosen;
    for (int row : {2, 3, 4, 300}) {
        const ev::Row *r = model.waitForRow(row);
        if (r) chosen.append(r->path);
    }
    check(chosen.size() == 4, "the rows to select are there");
    model.setSelection({{2, 4}, {300, 300}});
    ev::Ranges carried;
    QObject::connect(&model, &ResultModel::selectionRestored, &model, [&](const ev::Ranges &r) { carried = r; });
    check(model.searchAndWait(QStringLiteral("ext:rs"), ev::Descending | ev::KeepSelection, ev::SortSize, &error),
          "the same search in another order, keeping the selection");
    int selectedCount = 0;
    bool right = true;
    for (const auto &range : carried)
        for (quint32 p = range.first; p <= range.second; ++p) {
            ++selectedCount;
            const ev::Row *r = model.waitForRow(static_cast<int>(p));
            right &= r && chosen.contains(r->path);
        }
    check(selectedCount == 4 && right, "the same four entries are reported selected in their new places");
    carried.clear();
    check(model.searchAndWait(QStringLiteral("ext:rs"), ev::KeepSelection, ev::SortName, &error) && !carried.isEmpty(),
          "the selection is still held for the next search");
    // A search that does not ask to keep it drops it.
    check(model.searchAndWait(QStringLiteral("ext:rs"), 0, ev::SortName, &error), "a search that does not keep the selection");
    carried.clear();
    check(model.searchAndWait(QStringLiteral("ext:rs"), ev::KeepSelection, ev::SortName, &error) && carried.isEmpty(),
          "and the selection is gone afterwards");

    check(model.searchAndWait(QString(), 0, ev::SortNone, &error) && model.rowCount() > 1000, "the empty search lists everything");
    check(model.searchAndWait(QStringLiteral("folder:"), 0, ev::SortName, &error) && model.waitForRow(0) && model.waitForRow(0)->isDir(),
          "a folder filter lists folders");
    check(ResultModel::formatSize(1536) == QStringLiteral("2 KB") && ResultModel::formatSize(0) == QStringLiteral("0 KB"),
          "sizes are shown in whole kilobytes");
    check(ResultModel::formatTime(0).isEmpty() && ResultModel::formatTime(134387810427426435LL).startsWith(QStringLiteral("2026-")),
          "dates are shown, and an unknown date is blank");
    check(ResultModel::formatAttributes(0x23) == QStringLiteral("RHA") && ResultModel::formatAttributes(0x10) == QStringLiteral("D"),
          "attributes are shown as letters");
    // The new columns come from the service: dates created and accessed, attributes, and sorting by them.
    check(model.searchAndWait(QStringLiteral("ext:rs file:"), 0, ev::SortRandom, &error) && model.rowCount() > 100 && model.waitForRow(0), "the random order is served");
    check(model.searchAndWait(QStringLiteral("ext:rs file:"), ev::Descending, ResultModel::sortKeyOf(ResultModel::Created), &error) &&
              model.waitForRow(0) && model.waitForRow(1),
          "a search sorted by date created runs");
    if (const ev::Row *a = model.row(0)) {
        const ev::Row *b = model.row(1);
        check(a->created > 0 && b && a->created >= b->created, "newest created first when descending");
        check(!model.data(model.index(0, ResultModel::Created), Qt::DisplayRole).toString().isEmpty() &&
                  !model.data(model.index(0, ResultModel::Attributes), Qt::DisplayRole).toString().isEmpty() &&
                  model.data(model.index(0, ResultModel::Extension), Qt::DisplayRole).toString() == QStringLiteral("rs"),
              "created, attributes and extension are shown");
    }
    check(model.searchAndWait(QStringLiteral("attrib:d"), 0, ev::SortName, &error) && model.waitForRow(0) && model.waitForRow(0)->isDir(),
          "an attribute search finds folders");
    // Recently changed is ordered within our own fixture, independent of desktop background writes.
    {
        QTemporaryDir fixture(QStringLiteral("/var/tmp/ev-selftest-rc-XXXXXX"));
        const QString older = fixture.filePath(QStringLiteral("older.txt")), file = fixture.filePath(QStringLiteral("newer.txt"));
        const QString query = QStringLiteral("rc:>=2000 file: \"%1/\"").arg(fixture.path());
        QFile old(older);
        bool ready = fixture.isValid() && old.open(QIODevice::WriteOnly) && old.write("old") == 3;
        old.close();
        qint64 original = 0;
        for (int i = 0; ready && i < 60 && original == 0; ++i) {
            QEventLoop pause; QTimer::singleShot(100, &pause, &QEventLoop::quit); pause.exec();
            if (model.searchAndWait(query, ev::Descending, ResultModel::sortKeyOf(ResultModel::RecentlyChanged), &error) && model.waitForRow(0))
                original = model.waitForRow(0)->recent;
        }
        // The index records recent changes at whole-second resolution. Avoid a tied sort key.
        QEventLoop nextSecond;
        QTimer::singleShot(1100, &nextSecond, &QEventLoop::quit);
        nextSecond.exec();
        QFile f(file);
        ready = ready && original > 0 && f.open(QIODevice::WriteOnly) && f.write("new") == 3;
        f.close();
        bool newest = false, shown = false;
        for (int i = 0; ready && i < 60 && !newest; ++i) {
            QEventLoop pause;
            QTimer::singleShot(100, &pause, &QEventLoop::quit);
            pause.exec();
            if (model.searchAndWait(query, ev::Descending, ResultModel::sortKeyOf(ResultModel::RecentlyChanged), &error) && model.rowCount() == 2 &&
                model.waitForRow(0) && QFile::decodeName(model.waitForRow(0)->path) == file && model.waitForRow(0)->recent > original) {
                newest = true;
                shown = !model.data(model.index(0, ResultModel::RecentlyChanged), Qt::DisplayRole).toString().isEmpty();
            }
        }
        check(newest, "the newer fixture is first when sorted by recently changed");
        check(shown, "and its date shows");
    }
    // Folder sizes and hashes: a folder holds the size of its files, and a hash column fills in once the service has read the file.
    {
        const QString pid = QString::number(QCoreApplication::applicationPid());
        const QString dir = QStringLiteral("/var/tmp/ev-selftest-dir-") + pid;
        QDir().mkpath(dir);
        for (const auto &[name, text] : {std::pair{"a.txt", "abc"}, {"b.txt", "wxyz"}}) {
            QFile f(dir + QLatin1Char('/') + QLatin1String(name));
            if (f.open(QIODevice::WriteOnly)) f.write(text);
        }
        bool folderFound = false, hashShown = false, hashMatches = false;
        const QString sha = QStringLiteral("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
        for (int i = 0; i < 60 && !folderFound; ++i) {
            QEventLoop pause;
            QTimer::singleShot(100, &pause, &QEventLoop::quit);
            pause.exec();
            folderFound = model.searchAndWait(QStringLiteral("folder: size:7 ev-selftest-dir-") + pid, 0, ev::SortName, &error) &&
                          model.waitForRow(0) && model.rowCount() == 1;
        }
        check(folderFound, "a folder is found by the total size of its files");
        if (folderFound) check(!model.data(model.index(0, ResultModel::Size), Qt::DisplayRole).toString().isEmpty(), "and its size shows");
        if (model.searchAndWait(QStringLiteral("sha256:") + sha + QStringLiteral(" path:ev-selftest-dir-") + pid, 0, ev::SortName, &error) &&
            model.waitForRow(0) && model.rowCount() == 1) {
            for (int i = 0; i < 100 && !hashMatches; ++i) {
                const QString cell = model.data(model.index(0, ResultModel::Sha256), Qt::DisplayRole).toString();
                hashShown = hashShown || !cell.isEmpty();
                hashMatches = cell == sha;
                QEventLoop pause;
                QTimer::singleShot(100, &pause, &QEventLoop::quit);
                pause.exec();
            }
        }
        check(hashShown && hashMatches, "a file is found by its SHA-256 and the hash column shows it");
#ifdef Q_OS_UNIX
        // Size on disk is what the file system allocated (whole blocks), not the length.
        struct stat st {};
        if (::stat(QFile::encodeName(dir + QStringLiteral("/a.txt")).constData(), &st) == 0) {
            const QString want = QString::number(static_cast<qint64>(st.st_blocks) * 512);
            check(model.searchAndWait(QStringLiteral("path:ev-selftest-dir-") + pid + QStringLiteral(" a.txt size-on-disk:") + want, 0, ev::SortName, &error) &&
                      model.waitForRow(0) && model.rowCount() == 1,
                  "a file is found by its size on disk");
            // The column fills in once the service has looked the size up.
            bool diskShown = false;
            for (int i = 0; i < 100 && !diskShown; ++i) {
                diskShown = model.data(model.index(0, ResultModel::SizeOnDisk), Qt::DisplayRole).toString() ==
                            ResultModel::formatSize(static_cast<quint64>(want.toLongLong()));
                QEventLoop pause;
                QTimer::singleShot(100, &pause, &QEventLoop::quit);
                pause.exec();
            }
            check(diskShown, "and the Size on Disk column shows it");
            // File ID and link count come the same way.
            bool idShown = false, linksShown = false;
            const QString wantId = QString::number(static_cast<qulonglong>(st.st_ino));
            for (int i = 0; i < 100 && !(idShown && linksShown); ++i) {
                idShown = model.data(model.index(0, ResultModel::FileId), Qt::DisplayRole).toString() == wantId;
                linksShown = model.data(model.index(0, ResultModel::HardLinkCount), Qt::DisplayRole).toString() ==
                             QString::number(static_cast<qulonglong>(st.st_nlink));
                QEventLoop pause;
                QTimer::singleShot(100, &pause, &QEventLoop::quit);
                pause.exec();
            }
            check(idShown, "the File ID column shows the inode");
            check(linksShown, "the Hard Link Count column shows the link count");
            struct stat parentStat {};
            bool parentShown = false;
            if (::stat(QFile::encodeName(dir).constData(), &parentStat) == 0) {
                const QString parentId = QString::number(static_cast<qulonglong>(parentStat.st_ino));
                const QString parentQuery = QStringLiteral("path:ev-selftest-dir-") + pid +
                                            QStringLiteral(" a.txt parent-file-id:") + parentId;
                if (model.searchAndWait(parentQuery, 0, ResultModel::sortKeyOf(ResultModel::ParentFileId), &error) &&
                    model.waitForRow(0) && model.rowCount() == 1) {
                    for (int i = 0; i < 100 && !parentShown; ++i) {
                        parentShown = model.data(model.index(0, ResultModel::ParentFileId), Qt::DisplayRole).toString() == parentId;
                        QEventLoop pause;
                        QTimer::singleShot(25, &pause, &QEventLoop::quit);
                        pause.exec();
                    }
                }
            }
            check(parentShown, "Parent File ID search and column agree with the parent directory's inode");
        }
#endif
        // File lists: a list sent to the service is searched instead of the machine, and never read from disk.
    {
        const QString listPath = QStringLiteral("/var/tmp/ev-selftest-list-") + QString::number(QCoreApplication::applicationPid()) + QStringLiteral(".efu");
        QFile list(listPath);
        if (list.open(QIODevice::WriteOnly)) {
            list.write("Filename,Size,Date Modified,Date Created,Attributes\r\n\"/lists/alpha one.txt\",1500,,,32\r\n\"/lists/beta.rs\",20,,,32\r\n\"/etc/shadow\",9,,,32\r\n");
            list.close();
        }
        model.useFileList(listPath);
        const bool found = model.searchAndWait(QStringLiteral("alpha"), 0, ev::SortName, &error) && model.waitForRow(0) && model.rowCount() == 1 &&
                           QFile::decodeName(model.waitForRow(0)->path) == QStringLiteral("/lists/alpha one.txt");
        check(found, "a file list is searched instead of the machine");
        const ev::Row *row = model.rowCount() == 1 ? model.waitForRow(0) : nullptr;
        check(row && row->size == 1500, "with the sizes it lists");
        check(!model.searchAndWait(QStringLiteral("content:root"), 0, ev::SortName, &error) && error.contains(QStringLiteral("not available")),
              "and its files are never read");
        model.useFileList(QString());
        check(model.searchAndWait(QStringLiteral("ext:rs"), 0, ev::SortName, &error) && model.rowCount() > 100, "leaving the list goes back to the machine");
        QFile::remove(listPath);
    }
    // Run history: opening a file is noted by the service, and then found by run-count and shown in the column.
        if (model.searchAndWait(QStringLiteral("path:ev-selftest-dir-") + pid + QStringLiteral(" a.txt"), 0, ev::SortName, &error) && model.waitForRow(0)) {
            model.recordRuns({{0, 0}});
            bool found = model.searchAndWait(QStringLiteral("run-count:>=1 path:ev-selftest-dir-") + pid, 0, ev::SortName, &error) &&
                         model.waitForRow(0) && model.rowCount() == 1;
            check(found, "a file that was opened is found by run-count");
            bool shown = false;
            for (int i = 0; i < 100 && found && !shown; ++i) {
                shown = model.data(model.index(0, ResultModel::RunCount), Qt::DisplayRole).toString() == QStringLiteral("1") &&
                        model.data(model.index(0, ResultModel::DateRun), Qt::DisplayRole).toString().size() >= 10;
                QEventLoop pause;
                QTimer::singleShot(100, &pause, &QEventLoop::quit);
                pause.exec();
            }
            check(shown, "and the Run Count and Date Run columns show it");
            check(model.searchAndWait(QStringLiteral("date-run:today path:ev-selftest-dir-") + pid, 0, ev::SortName, &error) && model.rowCount() == 1,
                  "and by date-run");
            // Set Run Count replaces the count, and 0 forgets the file.
            // (The row is only valid until the next search, so its path is copied.)
            const ev::Row *ranRow = model.searchAndWait(QStringLiteral("path:ev-selftest-dir-") + pid + QStringLiteral(" a.txt"), 0, ev::SortName, &error) ? model.waitForRow(0) : nullptr;
            const QByteArray ranPath = ranRow ? ranRow->path : QByteArray();
            QString setError;
            const bool set = !ranPath.isEmpty() && ev::Client::setRunCount(socket, ranPath, 5, &setError);
            check(set && model.searchAndWait(QStringLiteral("run-count:5 path:ev-selftest-dir-") + pid, 0, ev::SortName, &error) && model.rowCount() == 1, "setting the run count replaces it");
            check(!ranPath.isEmpty() && ev::Client::setRunCount(socket, ranPath, 0, &setError) && model.searchAndWait(QStringLiteral("run-count:>=1 path:ev-selftest-dir-") + pid, 0, ev::SortName, &error) &&
                      model.rowCount() == 0,
                  "and 0 forgets the file");
        }
        QDir(dir).removeRecursively();
    }
    // Read limits: a search that would read more than it is allowed to stops with a message; the default lets it go on.
    {
        const QString unique = QStringLiteral("zq") + QString::number(QCoreApplication::applicationPid()) + QStringLiteral("x");
        ev::Client::setLimits(1, 0, 0, 0);
        const bool stopped = !model.searchAndWait(QStringLiteral("ext:rs content:") + unique, 0, ev::SortName, &error) &&
                             error.contains(QStringLiteral("MiB"));
        ev::Client::setLimits(0, 0, 0, 0);
        check(stopped, "a search that reads more than its limit stops with a message");
        check(model.searchAndWait(QStringLiteral("ext:rs content:") + unique + QStringLiteral(" size:<1"), 0, ev::SortName, &error),
              "and with the default limit a search that reads little goes on");
    }
    // Media properties: sent with the rows only when asked for, and shown in their columns.
    model.setWantProps(true);
    check(model.searchAndWait(QStringLiteral("length:>0 ext:mp3;ogg;wav;flac;m4a;opus"), ev::Descending, ResultModel::sortKeyOf(ResultModel::Length), &error) &&
              model.rowCount() > 0 && model.waitForRow(0),
          "a search by length runs");
    if (const ev::Row *a = model.row(0)) {
        const ev::Row *b = model.row(1);
        check(a->hasProps && a->props.lengthMs > 0 && (!b || b->props.lengthMs <= a->props.lengthMs), "longest first, with its length");
        check(!model.data(model.index(0, ResultModel::Length), Qt::DisplayRole).toString().isEmpty(), "the length column shows it");
    }
    check(ResultModel::formatLength(207000) == QStringLiteral("3:27") && ResultModel::formatLength(3723000) == QStringLiteral("1:02:03") &&
              ResultModel::formatLength(0).isEmpty(),
          "lengths are shown as m:ss and h:mm:ss");
    model.setWantProps(false);
    check(model.searchAndWait(QStringLiteral("length:>0 ext:mp3;ogg;wav;flac;m4a;opus"), 0, ev::SortName, &error) && model.waitForRow(0) &&
              !model.waitForRow(0)->hasProps,
          "properties are not sent unless asked for");
    std::printf("%d failed\n", failures);
    return failures == 0 ? 0 : 1;
}
