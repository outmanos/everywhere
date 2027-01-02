// The commands of the window, each run by its name and looked at for what it does (#433).
#include "windowtest_p.h"

#include "../serviceworker.h"
#include "indexpages.h"
#include "windowsproperties.h"
#include "../thumbnails.h"
#include "tooltips.h"
#include "../files.h"
#include "../previewpane.h"
#include "advancedsearch.h"
#include "settingsfile.h"
#include "bookmarkeditor.h"
#include "bookmarksdialog.h"
#include "choices.h"
#include "editdialogs.h"
#include "filtereditor.h"
#include "i18n.h"
#include "filtersdialog.h"
#include "historydialog.h"
#include "importdialog.h"
#include "importer.h"
#include "look.h"
#include "mainwindow.h"
#include "splitview.h"
#include "omissionsdialog.h"
#include "optionsdialog.h"
#include "protocol.h"
#include "resultcolors.h"
#include "resultmodel.h"
#include "resultsexport.h"
#include "shellmenu.h"
#include "../windowsstandalone.h"
#include "toolsdialogs.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDesktopServices>
#include <QCheckBox>
#include <QComboBox>
#include <QDockWidget>
#include <QToolButton>
#include <QPushButton>
#include <QDialog>
#include <QStandardPaths>
#include <QDir>
#include <QElapsedTimer>
#include <QDockWidget>
#include <QFileSystemModel>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QTreeView>
#include <QFile>
#include <QFileInfo>
#include <QHeaderView>
#include <QInputDialog>
#include <QLineEdit>
#include <QListView>
#include <QListWidget>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QScrollBar>
#include <QStatusBar>
#include <QTableView>
#include <QTemporaryDir>
#include <QScopeGuard>
#include <QThread>
#include <QTimer>
#include <QTreeWidget>

namespace {

class UrlsAsked : public QObject {
    Q_OBJECT
public:
    QList<QUrl> urls;
public slots:
    void open(const QUrl &url) { urls << url; }
};

// Commands whose work is not done here, and why. Everything else the window has must be run by the section below.
const QHash<QString, QString> &notRunHere() {
    static const QHash<QString, QString> list = {
        {QStringLiteral("File/Exit"), QStringLiteral("ends the test; section 33 looks at what it saves")},
        {QStringLiteral("File/Run As"), QStringLiteral("asks for the administrator's password")},
        {QStringLiteral("Indexes/Rescan/Rescan All"), QStringLiteral("has the service read every drive")},
        {QStringLiteral("Index/Force Rebuild"), QStringLiteral("has the service read every drive")},
        {QStringLiteral("Tools/Disconnect from ETP Server"), QStringLiteral("needs a server; the test of the connection calls what it calls")},
    };
    return list;
}

}  // namespace

void section90(WindowTestContext &ctx) {
    MainWindow &window = ctx.window;
    QTableView *view = window.view();
    ResultModel *model = window.model();
    const Options was = Options::load();
    Options quiet;
    quiet.keepRunHistory = false;  // it is the user's own
    window.applyOptions(quiet);
    window.resize(1100, 600);
    window.show();
    window.activateWindow();
    const auto pump = [](int ms = 0) {
        QElapsedTimer t;
        t.start();
        do QCoreApplication::processEvents(QEventLoop::AllEvents, 5); while (t.elapsed() < ms);
    };
    const auto until = [&](const std::function<bool()> &done, int ms = 5000) {
        QElapsedTimer t;
        t.start();
        while (!done() && t.elapsed() < ms) pump(10);
        return done();
    };
    QTemporaryDir place(indexedTestFolder() + QStringLiteral("/ev-commands-XXXXXX"));
    const QString root = place.path(), dir = root + QStringLiteral("/list");
    // The folder as the window writes it.
    const QString shown = QDir::toNativeSeparators(dir);
    const QChar slash = QDir::separator();
#ifdef Q_OS_WIN
    // Nothing is started, printed or shown by Windows itself: what would be is kept here, and a copy is made at once.
    QList<QStringList> started;
    Files::standIn = [&](const QStringList &what) {
        started << what;
        return what.first() != QStringLiteral("/bin/cp") || QFile::copy(what.value(1), what.value(2));
    };
    const bool menusOff = std::exchange(ShellMenu::off, true);
    const auto real = qScopeGuard([&] {
        Files::standIn = nullptr;
        ShellMenu::off = menusOff;
    });
#endif
    QDir(root).mkpath(QStringLiteral("list/sub"));
    QDir(root).mkpath(QStringLiteral("bin"));
    const auto write = [](const QString &path, const QByteArray &bytes) {
        QFile file(path);
        if (file.open(QIODevice::WriteOnly)) file.write(bytes);
    };
    const auto name = [](int i) { return QStringLiteral("f%1.txt").arg(i, 3, 10, QLatin1Char('0')); };
    for (int i = 0; i < 100; ++i) write(dir + QLatin1Char('/') + name(i), QByteArray(i + 1, 'x'));

    QSet<QString> ran;
    QStringList wrong;
    const auto run = [&](const QString &id) {
        ran << id;
        window.enableCommand(id);
        if (!window.runCommand(id)) wrong << id + QStringLiteral(" (no such command)");
        pump();
    };
    // Runs one and says whether `done` holds then (after a while at most).
    const auto does = [&](const QString &id, const std::function<bool()> &done) {
        run(id);
        if (!until(done, 3000)) {
            QStringList rows;
            for (const QModelIndex &i : view->selectionModel()->selectedRows()) if (rows.size() < 12) rows << QString::number(i.row());
            wrong << QStringLiteral("%1: %2 selected (%3), at %4; query %5, clipboard %6, status %7").arg(id).arg(window.selectedCount()).arg(rows.join(QLatin1Char(' '))).arg(view->currentIndex().row()).arg(window.query(), QApplication::clipboard()->text().left(200).replace(QLatin1Char('\n'), QLatin1Char(' ')), window.statusText().left(200));
        }
    };
    const auto report = [&](const char *what) {
        for (const QString &id : std::as_const(wrong)) std::printf("  wrong: %s\n", qPrintable(id));
        ctx.check(wrong.isEmpty(), what);
        wrong.clear();
    };
    const auto selected = [&] {
        QList<int> rows;
        for (const QModelIndex &i : view->selectionModel()->selectedRows()) rows << i.row();
        std::sort(rows.begin(), rows.end());
        return rows;
    };
    const auto at = [&] { return view->currentIndex().row(); };
    const auto hover = [&](int row, int column = ResultModel::Name) {
        view->scrollTo(model->index(row, column));
        const QPointF over = view->visualRect(model->index(row, column)).center();
        QMouseEvent move(QEvent::MouseMove, over, view->viewport()->mapToGlobal(over), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(view->viewport(), &move);
    };
    const QString files = QStringLiteral("file:parent:\"%1\"").arg(dir);
    const auto show = [&](const QString &query, int rows) {
        window.setQuery(query);
        ctx.settle([&] { window.runSearch(); });
        for (int i = 0; i < 200 && model->rowCount() != rows; ++i) {
            pump(50);
            ctx.settle([&] { window.runSearch(); });
        }
        return model->rowCount() == rows;
    };
    const auto fresh = [&](int row = 10) {
        const bool ok = show(files, 100);
        window.setSortOrder(Qt::AscendingOrder);
        if (window.sortColumn() != ResultModel::Name) ctx.settle([&] { window.sortBy(ResultModel::Name); });
        model->waitForRow(99);
        window.selectOnly(row);
        pump();
        return ok;
    };
    const auto text = [] { return QApplication::clipboard()->text(); };
    // Answers the dialog a command opens and gives its title.
    const auto dialogOf = [&](const QString &id, const std::function<void(QDialog *)> &answer = {}) {
        QString title;
        QTimer poll;
        QObject::connect(&poll, &QTimer::timeout, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog) {
                for (QWidget *w : QApplication::topLevelWidgets())
                    if (!dialog && w->isVisible() && qobject_cast<QDialog *>(w)) dialog = static_cast<QDialog *>(w);
                // The editor of file lists is a window of its own.
                for (QWidget *w : QApplication::topLevelWidgets())
                    if (!dialog && title.isEmpty() && w->isVisible() && qobject_cast<QMainWindow *>(w) && !qobject_cast<MainWindow *>(w)) {
                        title = w->windowTitle();
                        w->close();
                    }
            }
            if (!dialog) return;
            if (title.isEmpty()) {
                title = dialog->windowTitle().isEmpty() ? QStringLiteral("(no title)") : dialog->windowTitle();
                if (answer) return answer(dialog);
            }
            dialog->reject();
            dialog->hide();
        });
        poll.start(20);
        run(id);
        until([&] { return !title.isEmpty(); }, 2000);
        poll.stop();
        for (QWidget *w : QApplication::topLevelWidgets()) if (qobject_cast<QDialog *>(w) && w->isVisible()) w->hide();
        window.activateWindow();  // without a window manager nothing gives the keyboard back to it
        return title;
    };

    if (!fresh()) {
        ctx.check(false, "the files for the commands are in the index");
        return;
    }
    const QString R = QStringLiteral("Result List/"), F = QStringLiteral("File/"), V = QStringLiteral("View/");

    // Moving about the list, from row 50: plain, with the selection, the focus alone, and both.
    {
        const struct { const char *plain; const char *focus; int to; } moves[] = {
            {"Item Up", "Focus Up", 49}, {"Item Down", "Focus Down", 51}, {"Next Item", "Focus Next Item", 51}, {"Previous Item", "Focus Previous Item", 49},
            {"Page Up", "Focus Page Up", -1}, {"Page Down", "Focus Page Down", -2}, {"Start of List", "Focus Start of List", 0}, {"End of List", "Focus End of List", 99}};
        for (const auto &m : moves) {
            const QString plain = QString::fromLatin1(m.plain), focus = QString::fromLatin1(m.focus);
            const auto there = [&, to = m.to] { return to >= 0 ? at() == to : to == -1 ? at() < 45 : at() > 55; };
            const auto between = [&] {
                QList<int> rows;
                for (int r = qMin(50, at()); r <= qMax(50, at()); ++r) rows << r;
                return rows;
            };
            const auto from = [&] { window.selectOnly(50); view->scrollTo(model->index(50, 0), QAbstractItemView::PositionAtCenter); pump(); };
            from();
            does(R + plain, [&] { return there() && selected() == QList<int>{at()}; });
            from();
            does(R + plain + QStringLiteral(" Extend"), [&] { return there() && selected() == between(); });
            from();
            does(R + focus, [&] { return there() && selected() == QList<int>{50}; });
            from();
            does(R + focus + QStringLiteral(" Extend"), [&] { return there() && selected() == between(); });
        }
        window.selectOnly(5);
        does(R + QStringLiteral("Focus Down"), [&] { return at() == 6; });
        does(R + QStringLiteral("Select Focus"), [&] { return selected() == QList<int>{6}; });
        run(R + QStringLiteral("Focus Down"));
        run(R + QStringLiteral("Focus Down"));
        does(R + QStringLiteral("Select Focus Extend"), [&] { return selected() == QList<int>({6, 7, 8}); });
        does(R + QStringLiteral("Toggle Focus Selection"), [&] { return selected() == QList<int>({6, 7}); });
        run(R + QStringLiteral("Focus Down"));
        run(R + QStringLiteral("Focus Down"));
        run(R + QStringLiteral("Toggle Focus Selection"));
        run(R + QStringLiteral("Focus Down"));
        does(R + QStringLiteral("Toggle Focus Selection Extend"), [&] { return selected() == QList<int>({6, 7, 10, 11}); });
        does(R + QStringLiteral("Focus next selected"), [&] { return at() == 6; });
        does(R + QStringLiteral("Focus next selected"), [&] { return at() == 7; });
        does(R + QStringLiteral("Focus previous selected"), [&] { return at() == 6; });
        does(QStringLiteral("Edit/Invert Selection"), [&] { return window.selectedCount() == 96; });
        does(QStringLiteral("Edit/Deselect All"), [&] { return window.selectedCount() == 0; });
        does(QStringLiteral("Edit/Select All"), [&] { return window.selectedCount() == 100; });
        window.selectOnly(5);
        bool moved = false;
        for (int i = 0; i < 10 && !moved; ++i) { run(R + QStringLiteral("Select Random Result")); moved = at() != 5 && window.selectedCount() == 1; }
        if (!moved) wrong << QStringLiteral("Select Random Result");
        window.searchBox()->setFocus();
        does(R + QStringLiteral("Focus Result List"), [&] { return QApplication::focusWidget() == view; });
        window.selectOnly(5);
        const QString went = dialogOf(QStringLiteral("Edit/Go To..."), [](QDialog *d) {
            if (auto *go = qobject_cast<GoToDialog *>(d)) go->numberBox()->setText(QStringLiteral("31"));
            d->accept();
        });
        if (went.isEmpty() || at() != 30) wrong << QStringLiteral("Edit/Go To...");
        does(R + QStringLiteral("Focus Next Column"), [&] { return view->currentIndex().column() != ResultModel::Name && at() == 30; });
        does(R + QStringLiteral("Focus Previous Column"), [&] { return view->currentIndex().column() == ResultModel::Name && at() == 30; });
        report("the commands that move in the list go where they say, with the selection or without it");
    }
    // Scrolling, and the same commands among pictures, where they move sideways.
    {
        window.resize(400, 400);
        pump();
        QScrollBar *down = view->verticalScrollBar(), *side = view->horizontalScrollBar();
        window.selectOnly(50);
        const struct { const char *more; const char *less; QScrollBar *bar; } ways[] = {
            {"Scroll Down", "Scroll Up", down}, {"Scroll Page Down", "Scroll Page Up", down}, {"Scroll Right", "Scroll Left", side}, {"Scroll Page Right", "Scroll Page Left", side},
            {"Scroll Right or Thumbnail Right", "Scroll Left or Thumbnail Left", side}, {"Scroll Page Right or Thumbnail Focus Right", "Scroll Page Left or Thumbnail Focus Left", side}};
        for (const auto &w : ways) {
            w.bar->setValue(0);
            int far = 0;
            does(R + QString::fromLatin1(w.more), [&] { return (far = w.bar->value()) > 0 && selected() == QList<int>{50}; });
            does(R + QString::fromLatin1(w.less), [&] { return w.bar->value() < far && selected() == QList<int>{50}; });
        }
        window.resize(1100, 600);
        does(V + QStringLiteral("Large Thumbnails"), [&] { return window.grid() && window.grid()->isVisible() && window.viewMode() == 2; });
        const auto from = [&] { window.selectOnly(50); window.grid()->scrollTo(window.grid()->currentIndex()); pump(); };
        const auto here = [&] { return window.grid()->currentIndex().row(); };
        const struct { const char *id; int to; int chosen; } steps[] = {{"Left Extend", 49, 2}, {"Right Extend", 51, 2}, {"Focus Left Extend", 49, 2}, {"Focus Right Extend", 51, 2},
            {"Scroll Left or Thumbnail Left", 49, 1}, {"Scroll Right or Thumbnail Right", 51, 1}, {"Next Item", 51, 1}, {"Previous Item", 49, 1}};
        for (const auto &s : steps) {
            from();
            does(R + QString::fromLatin1(s.id), [&] { return here() == s.to && window.selectedCount() == s.chosen; });
        }
        does(V + QStringLiteral("Extra Large Thumbnails"), [&] { return window.viewMode() == 3; });
        does(V + QStringLiteral("Medium Thumbnails"), [&] { return window.viewMode() == 1; });
        const int size = window.thumbnailSize();
        does(V + QStringLiteral("Increase Thumbnail Size"), [&] { return window.thumbnailSize() > size; });
        does(V + QStringLiteral("Decrease Thumbnail Size"), [&] { return window.thumbnailSize() == size; });
        does(V + QStringLiteral("Details"), [&] { return window.viewMode() == 0 && view->isVisible(); });
        report("the list scrolls by its commands, and among pictures they go sideways");
    }
    // Columns.
    {
        const QList<int> before = window.shownColumns();
        for (const CommandInfo &c : window.commands())
            if (c.id.startsWith(R + QStringLiteral("Toggle ")) && c.id.endsWith(QStringLiteral(" Column"))) {
                run(c.id);
                const QList<int> now = window.shownColumns();
                QSet<int> changed = QSet<int>(now.begin(), now.end()) - QSet<int>(before.begin(), before.end());
                changed += QSet<int>(before.begin(), before.end()) - QSet<int>(now.begin(), now.end());
                const QString title = c.id.mid(R.size() + 7).chopped(7);
                const bool right = changed.size() == 1 && ResultModel::columnTitle(*changed.begin()) == title && view->isColumnHidden(*changed.begin()) != now.contains(*changed.begin());
                run(c.id);
                const QList<int> back = window.shownColumns();
                if (!right || QSet<int>(back.begin(), back.end()) != QSet<int>(before.begin(), before.end())) wrong << c.id;
            }
        window.showColumns({ResultModel::Name, ResultModel::Size, ResultModel::Type}, true);
        does(R + QStringLiteral("Reset Columns"), [&] { return window.shownColumns() == Options().columns; });
        run(R + QStringLiteral("Toggle Size Column"));
        does(R + QStringLiteral("Restore Most Recently Remove Column"), [&] { return window.shownColumns().contains(ResultModel::Size); });
        for (const QString &id : {R + QStringLiteral("Size All Columns to Fit"), V + QStringLiteral("Auto Adjust Column Widths")}) {
            view->setColumnWidth(ResultModel::Name, 500);
            does(id, [&] { return view->columnWidth(ResultModel::Name) < 300; });
        }
        view->setColumnWidth(ResultModel::Name, 3000);
        does(R + QStringLiteral("Size All Columns to Fit Window"), [&] {
            int wide = 0;
            for (int c = 0; c < model->columnCount(); ++c) if (!view->isColumnHidden(c)) wide += view->columnWidth(c);
            return wide <= view->viewport()->width() + 24;
        });
        window.applyOptions(quiet);
        report("the commands of the columns show, hide, restore and fit them");
    }
    // Copying: of the selection, of the item under the mouse, and of the folders they are in.
    {
        fresh();
        run(R + QStringLiteral("Item Down Extend"));
        const QString a = dir + QLatin1Char('/') + name(10), b = dir + QLatin1Char('/') + name(11), c = dir + QLatin1Char('/') + name(20);
        const QString A = shown + slash + name(10), B = shown + slash + name(11), C = shown + slash + name(20);
        const auto quoted = [](const QString &t) { return QLatin1Char('"') + t + QLatin1Char('"'); };
        const auto lines = [](const QString &x, const QString &y) { return x + QLatin1Char('\n') + y; };
        does(F + QStringLiteral("Copy Name"), [&] { return text() == lines(name(10), name(11)); });
        does(F + QStringLiteral("Copy Path"), [&] { return text() == lines(shown, shown); });
        does(F + QStringLiteral("Copy Path With Quotes"), [&] { return text() == lines(quoted(shown), quoted(shown)); });
        does(F + QStringLiteral("Copy Full Path"), [&] { return text() == lines(A, B); });
        does(F + QStringLiteral("Copy Full Path With Quotes"), [&] { return text() == lines(quoted(A), quoted(B)); });
        does(F + QStringLiteral("Copy Full Path With Forward Slashes"), [&] { return text() == lines(a, b); });
        does(F + QStringLiteral("Copy as CSV"), [&] { return text().startsWith(quoted(name(10)) + QLatin1Char(',') + quoted(shown)) && text().count(QLatin1Char('\n')) == 1; });
        does(F + QStringLiteral("Copy as TSV"), [&] { return text().startsWith(name(10) + QLatin1Char('\t') + shown) && text().count(QLatin1Char('\n')) == 1; });
        window.selectOnly(10);
        does(F + QStringLiteral("Copy Column Value"), [&] { return text() == name(10); });
        hover(20, ResultModel::Path);
        does(F + QStringLiteral("Copy Hot Column Value"), [&] { return text() == shown; });
        const QString hot = R + QStringLiteral("Hot Item/");
        hover(20);
        does(hot + QStringLiteral("Copy Column Value"), [&] { return text() == name(20); });
        does(hot + QStringLiteral("Copy Name"), [&] { return text() == name(20); });
        does(hot + QStringLiteral("Copy Path"), [&] { return text() == shown; });
        does(hot + QStringLiteral("Copy Full Path"), [&] { return text() == C; });
        does(hot + QStringLiteral("Copy Path With Quotes"), [&] { return text() == quoted(shown); });
        does(hot + QStringLiteral("Copy Full Path With Quotes"), [&] { return text() == quoted(C); });
        does(hot + QStringLiteral("Select"), [&] { return selected() == QList<int>({10, 20}); });
        does(hot + QStringLiteral("Deselect"), [&] { return selected() == QList<int>{10}; });
        does(hot + QStringLiteral("Toggle Select"), [&] { return selected() == QList<int>({10, 20}); });
        run(hot + QStringLiteral("Toggle Select"));
        const auto clip = [] {
            QStringList out;
            for (const QUrl &u : QApplication::clipboard()->mimeData()->urls()) out << u.toLocalFile();
            return out;
        };
        const auto cut = [] { return QApplication::clipboard()->mimeData()->data(QStringLiteral("application/x-kde-cutselection")) == "1"; };
        const struct { QString id; QString what; bool cuts; } holds[] = {
            {QStringLiteral("Edit/Copy"), a, false}, {QStringLiteral("Edit/Cut"), a, true}, {hot + QStringLiteral("Copy"), c, false}, {hot + QStringLiteral("Cut"), c, true},
            {R + QStringLiteral("Parent/Copy"), dir, false}, {R + QStringLiteral("Parent/Cut"), dir, true},
            {R + QStringLiteral("Hot Item Parent/Copy"), dir, false}, {R + QStringLiteral("Hot Item Parent/Cut"), dir, true}};
        for (const auto &h : holds) {
            QApplication::clipboard()->clear();
            hover(20);
            does(h.id, [&] { return clip() == QStringList{h.what} && cut() == h.cuts; });
        }
        // Pasting goes into the folder of the item.
        write(root + QStringLiteral("/given.dat"), "given");
        for (const QString &id : {QStringLiteral("Edit/Paste"), hot + QStringLiteral("Paste"), R + QStringLiteral("Parent/Paste"), R + QStringLiteral("Hot Item Parent/Paste")}) {
            auto *mime = new QMimeData;
            mime->setUrls({QUrl::fromLocalFile(root + QStringLiteral("/given.dat"))});
            QApplication::clipboard()->setMimeData(mime);
            hover(20);
            does(id, [&] { return QFile::exists(dir + QStringLiteral("/given.dat")); });
            pump(50);
            QFile::remove(dir + QStringLiteral("/given.dat"));
        }
        report("the commands that copy, cut and paste take the selection, the item under the mouse or its folder");
    }
    // Opening, with a stand-in for the desktop, and for the programs that print.
    UrlsAsked opened;
    {
        QDesktopServices::setUrlHandler(QStringLiteral("file"), &opened, "open");
        fresh();
        hover(20);
        const QString a = dir + QLatin1Char('/') + name(10), c = dir + QLatin1Char('/') + name(20);
        const struct { QString id; QString what; } opens[] = {
            {F + QStringLiteral("Open"), a}, {F + QStringLiteral("Open New"), a}, {F + QStringLiteral("Play"), a}, {F + QStringLiteral("Open With Default Verb"), a}, {F + QStringLiteral("Open With Open Verb"), a},
            {F + QStringLiteral("Open Selection and do not Close Everywhere"), a}, {F + QStringLiteral("Open Path"), dir},
            {R + QStringLiteral("Hot Item/Open"), c}, {R + QStringLiteral("Hot Item/Open Path"), dir}, {R + QStringLiteral("Hot Item Parent/Open"), dir}, {R + QStringLiteral("Parent/Open"), dir}};
        for (const auto &o : opens) {
            window.selectOnly(10);
            hover(20);
            opened.urls.clear();
            does(o.id, [&] { return opened.urls.size() == 1 && opened.urls.first().toLocalFile() == o.what && window.isVisible(); });
        }
        opened.urls.clear();
        does(F + QStringLiteral("Open Selection and Close Everywhere"), [&] { return opened.urls.size() == 1 && !window.isVisible(); });
        window.show();
        window.activateWindow();
        fresh();  // (closing it can empty the search, and then the list has the user's own files)
#ifdef Q_OS_WIN
        const auto last = [&](const QStringList &what) { return started.size() == 1 && started.first() == what; };
        window.selectOnly(10);
        started.clear();
        does(F + QStringLiteral("Print"), [&] { return last({QStringLiteral("print"), a}); });
        started.clear();
        const QString printer = Files::defaultPrinter();
        does(F + QStringLiteral("Print To"), [&] { return last(printer.isEmpty() ? QStringList{QStringLiteral("print"), a} : QStringList{QStringLiteral("printto"), a, QLatin1Char('"') + printer + QLatin1Char('"')}); });
        started.clear();
        opened.urls.clear();
        does(F + QStringLiteral("Edit"), [&] { return last({QStringLiteral("edit"), a}) && opened.urls.isEmpty(); });
        {
            // Windows itself, asked for what it has nothing for: it says so, without a window.
            const auto stand = std::exchange(Files::standIn, nullptr);
            const QString odd = root + QStringLiteral("/nothing.evnosuchkind");
            write(odd, "x");
            if (Files::verb(QStringLiteral("edit"), odd) || Files::verb(QStringLiteral("print"), odd)) wrong << QStringLiteral("a verb for a kind of file that has none");
            Files::standIn = stand;
        }
        started.clear();
        does(F + QStringLiteral("Run As"), [&] { return started.isEmpty() && window.statusText() == I18n::text("Select a program first"); });
#else
        // Programs: each writes what it was given.
        const QByteArray path = qgetenv("PATH");
        for (const char *program : {"lp", "lpr", "gtk-launch"}) {
            const QString file = root + QStringLiteral("/bin/") + QString::fromLatin1(program);
            write(file, "#!/bin/sh\necho \"$@\" > '" + QFile::encodeName(root) + "/" + program + ".out'\n");
            QFile::setPermissions(file, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        }
        // What the desktop would edit text with: a name only the stand-in knows.
        write(root + QStringLiteral("/bin/xdg-mime"), "#!/bin/sh\necho stand-in.desktop\n");
        QFile::setPermissions(root + QStringLiteral("/bin/xdg-mime"), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        qputenv("PATH", QFile::encodeName(root) + "/bin:" + path);
        const auto given = [&](const QString &file) {
            QFile out(root + QLatin1Char('/') + file);
            return out.open(QIODevice::ReadOnly) ? QString::fromUtf8(out.readAll()).trimmed() : QString();
        };
        window.selectOnly(10);
        does(F + QStringLiteral("Print"), [&] { return given(QStringLiteral("lp.out")) == a; });
        does(F + QStringLiteral("Print To"), [&] { return given(QStringLiteral("lpr.out")) == a; });
        opened.urls.clear();
        if (QStandardPaths::findExecutable(QStringLiteral("gtk-launch")).startsWith(root)) does(F + QStringLiteral("Edit"), [&] { return given(QStringLiteral("gtk-launch.out")) == QStringLiteral("stand-in.desktop ") + a; });
        else wrong << F + QStringLiteral("Edit (the stand-in is not found, so it was not run)");
        qputenv("PATH", path);
#endif
        Options o = quiet;
        for (const char *kind : {"Open", "Verb"})
            for (int i = 1; i <= 12; ++i)
                o.customCommands.insert(QStringLiteral("Custom %1 %2").arg(QString::fromLatin1(kind)).arg(i), QStringLiteral("/bin/cp \"%1\" \"") + root + QStringLiteral("/custom-") + QString::fromLatin1(kind) + QLatin1Char('-') + QString::number(i) + QLatin1Char('"'));
        window.applyOptions(o);
        window.selectOnly(10);
        for (const char *kind : {"Open", "Verb"})
            for (int i = 1; i <= 12; ++i)
                does(F + QStringLiteral("Custom %1 %2").arg(QString::fromLatin1(kind)).arg(i), [&] { return QFileInfo(root + QStringLiteral("/custom-%1-%2").arg(QString::fromLatin1(kind)).arg(i)).size() == 11; });
        window.applyOptions(quiet);
        const QString with = dialogOf(F + QStringLiteral("Open With"), [&](QDialog *d) {
            if (auto *ask = qobject_cast<QInputDialog *>(d)) ask->setTextValue(QStringLiteral("/bin/cp %1 \"") + root + QStringLiteral("/with\""));
            d->accept();
        });
        if (with.isEmpty() || !until([&] { return QFile::exists(root + QStringLiteral("/with")); })) wrong << F + QStringLiteral("Open With");
        report("the commands that open, print and start a program do so with the right file");
    }
    // Tabs and windows.
    const auto windows = [] {
        QList<MainWindow *> all;
        for (QWidget *w : QApplication::topLevelWidgets()) if (auto *m = qobject_cast<MainWindow *>(w); m && m->isVisible()) all << m;
        return all;
    };
    const auto closeOthers = [&] {
        for (MainWindow *m : windows()) if (m != &window) m->close();
        pump(50);
        window.activateWindow();
    };
    const auto oneTab = [&] { while (window.tabCount() > 1) window.closeTab(window.tabCount() - 1); };
    {
        oneTab();
        window.applyOptions(quiet);
        fresh();
        for (int i = 2; i <= 10; ++i) does(F + QStringLiteral("New Tab"), [&] { return window.tabCount() == i; });
        for (int i = 1; i <= 10; ++i) does(F + QStringLiteral("Select Tab %1").arg(i), [&] { return window.currentTab() == i - 1; });
        does(F + QStringLiteral("Next Tab"), [&] { return window.currentTab() == 0; });
        does(F + QStringLiteral("Previous Tab"), [&] { return window.currentTab() == 9; });
        does(F + QStringLiteral("Close Tab"), [&] { return window.tabCount() == 9; });
        does(QStringLiteral("History/Restore Recently Closed Tab"), [&] { return window.tabCount() == 10; });
        run(F + QStringLiteral("Close Tab"));
        run(F + QStringLiteral("Close Tab"));
        does(QStringLiteral("History/Reopen All Tabs"), [&] { return window.tabCount() >= 10; });
        oneTab();
        window.setCurrentTab(0);
        fresh();
        does(F + QStringLiteral("Duplicate Tab"), [&] { return window.tabCount() == 2 && window.query() == files; });
        oneTab();
        window.newTab();
        does(F + QStringLiteral("Move Tab to New Window"), [&] { return windows().size() == 2 && window.tabCount() == 1; });
        closeOthers();
        does(F + QStringLiteral("New Window"), [&] { return windows().size() == 2; });
        const auto active = [&] { return qobject_cast<MainWindow *>(QApplication::activeWindow()); };
        window.activateWindow();
        pump();
        does(QStringLiteral("Window/Next Window"), [&] { return active() && active() != &window; });
        window.activateWindow();
        pump();
        does(QStringLiteral("Window/Previous Window"), [&] { return active() && active() != &window; });
        closeOthers();
        window.splitView(Qt::Horizontal);
        does(F + QStringLiteral("New Window with This Layout"), [&] { return windows().size() == 2 && windows()[windows()[0] == &window]->paneCount() == 2; });
        closeOthers();
        window.unsplit();
        oneTab();
        does(QStringLiteral("History/Restore Recently Closed Window"), [&] { return windows().size() == 2; });
        closeOthers();
        does(QStringLiteral("History/Reopen All Windows"), [&] { return windows().size() >= 2; });
        for (MainWindow *m : windows())
            if (m != &window) {
                ran << F + QStringLiteral("Close Window");
                m->runCommand(F + QStringLiteral("Close Window"));
                if (!until([&] { return !windows().contains(m); }, 2000)) wrong << F + QStringLiteral("Close Window");
                break;
            }
        closeOthers();
        TabState kept;
        kept.query = QStringLiteral("kept from before");
        window.setPreviousSession({kept, kept});
        does(QStringLiteral("History/Restore Previous Session"), [&] { return window.query() == kept.query || window.tabCount() >= 2; });
        oneTab();
        // Searches made from a result.
        const QString in = QLatin1Char('"') + shown + slash + QStringLiteral("\" "), directly = QStringLiteral("parent:\"%1\" ").arg(shown);
        for (const bool explore : {false, true})
            for (const bool path : {false, true})
                for (const int where : {0, 1, 2}) {
                    oneTab();
                    fresh();
                    // The one of the File menu is there for a folder only, and searches in that.
                    const bool folder = !explore && !path && where == 0;
                    if (folder) {
                        show(QStringLiteral("folder:parent:\"%1\"").arg(dir), 1);
                        window.selectOnly(0);
                        emit window.menuBar()->actions().first()->menu()->aboutToShow();
                    }
                    const QString id = F + QStringLiteral("%1 %2in Everywhere%3").arg(explore ? QStringLiteral("Explore") : QStringLiteral("Search"), path ? QStringLiteral("Path ") : QString(), where == 1 ? QStringLiteral(" (New Tab)") : where == 2 ? QStringLiteral(" (New Window)") : QString());
                    does(id, [&] {
                        const auto all = windows();
                        const MainWindow *w = where == 2 ? (all.size() == 2 ? all[all[0] == &window] : nullptr) : &window;
                        return w && w->query() == (folder ? QLatin1Char('"') + shown + slash + QStringLiteral("sub") + slash + QStringLiteral("\" ") : explore ? directly : in) && window.tabCount() == (where == 1 ? 2 : 1) && (where != 2 || window.query() == files);
                    });
                    closeOthers();
                }
        for (const char *group : {"Hot Item/", "Hot Item Parent/", "Parent/"})
            for (const bool explore : {false, true}) {
                fresh();
                hover(20);
                does(R + QString::fromLatin1(group) + (explore ? QStringLiteral("Explore in Everywhere") : QStringLiteral("Search in Everywhere")), [&] { return window.query() == (explore ? directly : in); });
            }
        oneTab();
        report("the commands of tabs and windows open, choose, close and restore them, and search from a result");
    }
    // Omissions.
    {
        const auto none = [&] {
            saveOmissions({});
            window.clearTemporaryOmissions();
            window.setOmitting(false);
            window.setOmittingTemporarily(false);
            fresh();
            hover(20);
        };
        const struct { const char *group; QString what; } groups[] = {{"File/", dir + QLatin1Char('/') + name(10)}, {"Result List/Hot Item/", dir + QLatin1Char('/') + name(20)}, {"Result List/Hot Item Parent/", dir}, {"Result List/Parent/", dir}};
        for (const auto &g : groups) {
            const QString id = QString::fromLatin1(g.group);
            none();
            does(id + QStringLiteral("Omit"), [&] { const auto l = loadOmissions(); return l.size() == 1 && l[0].text == g.what && window.temporaryOmissions().isEmpty(); });
            none();
            does(id + QStringLiteral("Temporarily Omit"), [&] { const auto l = window.temporaryOmissions(); return l.size() == 1 && l[0].text == g.what && loadOmissions().isEmpty(); });
            if (g.what == dir) continue;
            none();
            does(id + QStringLiteral("Omit Extension"), [&] { const auto l = loadOmissions(); return l.size() == 1 && l[0].kind == Omission::Extension && l[0].text == QStringLiteral("txt"); });
            none();
            does(id + QStringLiteral("Temporarily Omit Extension"), [&] { const auto l = window.temporaryOmissions(); return l.size() == 1 && l[0].kind == Omission::Extension; });
        }
        does(QStringLiteral("Index/Clear Temporary Result Omissions"), [&] { return window.temporaryOmissions().isEmpty(); });
        none();
        run(F + QStringLiteral("Omit"));
        window.setOmitting(false);
        fresh();
        does(F + QStringLiteral("Remove Result Omission"), [&] { return loadOmissions().isEmpty(); });
        run(F + QStringLiteral("Omit"));
        const bool on = window.omitting();
        does(QStringLiteral("Index/Enable Result Omissions"), [&] { return window.omitting() != on; });
        const bool temporary = window.omittingTemporarily();
        does(QStringLiteral("Index/Enable Temporary Result Omissions"), [&] { return window.omittingTemporarily() != temporary; });
        window.setOmitting(true);
        const QString cleared = dialogOf(QStringLiteral("Index/Clear Result Omissions"), [](QDialog *d) { if (auto *box = qobject_cast<QMessageBox *>(d)) box->button(QMessageBox::Yes)->click(); });
        if (cleared.isEmpty() || !loadOmissions().isEmpty()) wrong << QStringLiteral("Index/Clear Result Omissions");
        // These two ask, and are off while nothing is omitted.
        if (dialogOf(QStringLiteral("Index/Add Omit Result Filter...")).isEmpty() || !loadOmissions().isEmpty()) wrong << QStringLiteral("Index/Add Omit Result Filter...");
        fresh();
        run(F + QStringLiteral("Omit"));
        if (dialogOf(QStringLiteral("Index/Add Result Omissions to the Index Exclude List")).isEmpty() || loadOmissions().size() != 1) wrong << QStringLiteral("Index/Add Result Omissions to the Index Exclude List");
        none();
        report("the commands that omit a result, an extension or a folder do, and those that clear it");
    }
    // Switches: on, off again, and what they are for.
    {
        const auto turns = [&](const QString &id, const std::function<int()> &state) {
            const int before = state();
            does(id, [&] { return state() != before; });
            does(id, [&] { return state() == before; });
        };
        for (const char *option : {"Match Case", "Match Diacritics", "Match Whole Words", "Match Path", "Match Prefix", "Match Suffix", "Ignore Punctuation", "Ignore White-space", "Regular Expressions"})
            turns(QStringLiteral("Search/") + QString::fromLatin1(option), [&] { return window.matchOptions() << 8 | (window.flagsInUse() & (ev::MatchCase | ev::MatchPath | ev::Regex | ev::WholeWord)); });
        turns(V + QStringLiteral("Menu Bar"), [&] { return int(window.menuBar()->isVisible() && window.menuBar()->height() > 0); });
        turns(V + QStringLiteral("Filter Bar"), [&] { return int(window.filterBox()->isVisible()); });
        turns(V + QStringLiteral("Status Bar"), [&] { return int(window.statusBar()->isVisible()); });
        turns(V + QStringLiteral("Folders"), [&] { return int(window.foldersDock()->isVisible()); });
        turns(V + QStringLiteral("Filters"), [&] { return int(window.filtersDock()->isVisible()); });
        turns(V + QStringLiteral("Bookmarks"), [&] { return int(window.bookmarksDock()->isVisible()); });
        turns(V + QStringLiteral("Preview"), [&] { return int(window.options().showPreview); });
        turns(V + QStringLiteral("Header"), [&] { return int(view->horizontalHeader()->isVisible()); });
        turns(V + QStringLiteral("Fullscreen"), [&] { return int(window.windowState().testFlag(Qt::WindowFullScreen)); });
        turns(V + QStringLiteral("Toggle LTR/RTL direction"), [] { return int(QApplication::layoutDirection()); });
        turns(V + QStringLiteral("Sort By/Mix Files and Folders"), [&] { return int(window.mixFiles()); });
        turns(QStringLiteral("Tools/Debug/Verbose"), [] { return int(DebugLog::verbose()); });
        if (window.filterBox()->isVisible()) run(V + QStringLiteral("Filter Bar"));
        does(V + QStringLiteral("Show Filter Bar"), [&] { return window.filterBox()->isVisible(); });
        does(V + QStringLiteral("Move Filter Bar to Left"), [&] { return window.filterBoxIsLeft(); });
        does(V + QStringLiteral("Move Filter Bar to Right"), [&] { return !window.filterBoxIsLeft(); });
        for (QDockWidget *d : {window.foldersDock(), window.filtersDock(), window.bookmarksDock()}) d->hide();
        does(V + QStringLiteral("Show Folders"), [&] { return window.foldersDock()->isVisible(); });
        does(V + QStringLiteral("Show Filters"), [&] { return window.filtersDock()->isVisible(); });
        does(V + QStringLiteral("Show Bookmarks"), [&] { return window.bookmarksDock()->isVisible(); });
        does(V + QStringLiteral("Show Preview"), [&] { return window.options().showPreview; });
        pump(50);
        window.activateWindow();  // (a hidden window on Windows is not the active one any more after full screen)
        pump(50);
        does(QStringLiteral("Preview/Focus Preview"), [&] { const QWidget *w = QApplication::focusWidget(); return w && w != view && w != window.searchBox(); });
        // Round the parts of the window and back.
        window.searchBox()->setFocus();
        QList<QWidget *> round;
        for (int i = 0; i < 6; ++i) {
            run(QStringLiteral("Window/Next Frame"));
            round << QApplication::focusWidget();
        }
        if (round.value(0) != view || round.value(5) != window.searchBox() || QSet<QWidget *>(round.begin(), round.end()).size() != 6) wrong << QStringLiteral("Window/Next Frame");
        does(QStringLiteral("Window/Previous Frame"), [&] { return QApplication::focusWidget() == round[4]; });
        window.bookmarkTree()->setFocus();
        does(V + QStringLiteral("Close Pane"), [&] { return !window.bookmarksDock()->isVisible() && window.foldersDock()->isVisible(); });
        while (window.options().showPreview || window.foldersDock()->isVisible() || window.filtersDock()->isVisible()) run(V + QStringLiteral("Close Pane"));
        const struct { const char *id; int wide, high; } sizes[] = {{"Small", 512, 398}, {"Medium", 640, 497}, {"Large", 768, 597}};
        for (const auto &s : sizes) does(V + QStringLiteral("Window Size/") + QString::fromLatin1(s.id), [&] { return window.width() == qMax(s.wide, window.minimumSizeHint().width()) && window.height() == s.high; });
        does(V + QStringLiteral("Window Size/Auto Fit"), [&] { return window.size() == QSize(qMax(window.sizeHint().width(), 640), qMax(window.sizeHint().height(), 400)); });
        window.resize(1100, 600);
        const qreal letters = view->font().pointSizeF();
        does(V + QStringLiteral("Zoom/Zoom In"), [&] { return view->font().pointSizeF() > letters; });
        does(V + QStringLiteral("Zoom/Zoom Out"), [&] { return view->font().pointSizeF() == letters; });
        run(V + QStringLiteral("Zoom/Zoom In"));
        run(V + QStringLiteral("Zoom/Zoom In"));
        does(V + QStringLiteral("Zoom/Reset"), [&] { return view->font().pointSizeF() == letters; });
        does(V + QStringLiteral("Theme/Dark"), [&] { return window.options().colorScheme == Options::SchemeDark; });
        does(V + QStringLiteral("Theme/Standard"), [&] { return window.options().colorScheme == Options::SchemeLight; });
        does(V + QStringLiteral("Theme/User Default"), [&] { return window.options().colorScheme == Options::SchemeSystem; });
        const auto top = [&] { return window.windowFlags().testFlag(Qt::WindowStaysOnTopHint); };
        does(V + QStringLiteral("On Top/Always"), top);
        does(V + QStringLiteral("On Top/While Searching"), [&] { return !top() && window.commandChecked(V + QStringLiteral("On Top/While Searching")); });
        does(V + QStringLiteral("On Top/Never"), [&] { return !top() && window.commandChecked(V + QStringLiteral("On Top/Never")); });
        window.show();
        report("the switches turn on and off, and the parts, size, theme and zoom of the window follow their commands");
    }
    // Sorting.
    {
        fresh();
        const struct { const char *id; int column; } sorts[] = {{"Path", ResultModel::Path}, {"Size", ResultModel::Size}, {"Extension", ResultModel::Extension}, {"Type", ResultModel::Type}, {"Date Modified", ResultModel::Modified},
            {"Date Created", ResultModel::Created}, {"Date Accessed", ResultModel::Accessed}, {"Attributes", ResultModel::Attributes}, {"Run Count", ResultModel::RunCount}, {"Date Recently Changed", ResultModel::RecentlyChanged},
            {"Date Run", ResultModel::DateRun}, {"File List Name", ResultModel::FileListFilename}, {"Name", ResultModel::Name}};
        const QString S = V + QStringLiteral("Sort By/");
        for (const auto &s : sorts) does(S + QString::fromLatin1(s.id), [&] { return window.sortColumn() == s.column; });
        const auto firstName = [&] { const ev::Row *r = model->waitForRow(0); return r ? QString::fromUtf8(r->name()) : QString(); };
        does(S + QStringLiteral("Descending"), [&] { return firstName() == name(99); });
        does(S + QStringLiteral("Ascending"), [&] { return firstName() == name(0); });
        does(S + QStringLiteral("Toggle Ascending"), [&] { return firstName() == name(99); });
        run(S + QStringLiteral("Ascending"));
        does(S + QStringLiteral("Randomize"), [&] {
            model->waitForRow(99);
            for (int i = 0; i < 100; ++i) if (const ev::Row *r = model->loadedRow(i); r && QString::fromUtf8(r->name()) != name(i)) return true;
            return false;
        });
        for (const char *id : {"Other...", "Advanced Sort..."}) if (dialogOf(S + QString::fromLatin1(id)).isEmpty()) wrong << S + QString::fromLatin1(id);
        window.sortBy(ResultModel::Name);
        report("each command of Sort By sorts by it");
    }
    // The search box, its history, the filters and the bookmarks.
    {
        QLineEdit *box = window.searchBox();
        const QString E = QStringLiteral("Search Edit/");
        window.activateWindow();
        view->setFocus();
        pump(50);
        does(E + QStringLiteral("Focus Search Edit"), [&] { return QApplication::focusWidget() == box && box->selectedText() == box->text(); });
        does(E + QStringLiteral("Clear"), [&] { return box->text().isEmpty(); });
        box->setText(QStringLiteral("one two three"));
        does(E + QStringLiteral("Delete Previous Word"), [&] { return box->text() == QStringLiteral("one two "); });
        box->setCursorPosition(0);
        does(E + QStringLiteral("Delete Next Word"), [&] { return box->text().trimmed() == QStringLiteral("two"); });
        box->clear();
        QApplication::clipboard()->setText(QStringLiteral("a-b, (c)!"));
        does(E + QStringLiteral("Paste Without Punctuation"), [&] { return box->text() == QStringLiteral("a b c"); });
        box->clear();
        QApplication::clipboard()->setText(QStringLiteral("first\nsecond"));
        does(E + QStringLiteral("Paste with OR newlines"), [&] { return box->text() == QStringLiteral("first|second") || box->text() == QStringLiteral("first | second"); });
        box->clear();
        does(E + QStringLiteral("Paste literal space"), [&] { return box->text() == QStringLiteral("&sp:"); });
        const QString H = QStringLiteral("History/");
        const auto search = [&](const QString &q) {
            window.setQuery(q);
            ctx.settle([&] { window.runSearch(); });
            window.rememberSearch();
        };
        run(H + QStringLiteral("Clear Search History"));
        if (!window.history().isEmpty()) wrong << H + QStringLiteral("Clear Search History");
        search(QStringLiteral("evfirstword"));
        search(QStringLiteral("evsecondword other"));
        does(H + QStringLiteral("Back"), [&] { return window.query() == QStringLiteral("evfirstword"); });
        does(H + QStringLiteral("Forward"), [&] { return window.query() == QStringLiteral("evsecondword other"); });
        does(H + QStringLiteral("Home"), [&] { return window.query().isEmpty(); });
        box->setText(QStringLiteral("evsec"));
        does(E + QStringLiteral("Complete Word"), [&] { return box->text() == QStringLiteral("evsecondword"); });
        box->setText(QStringLiteral("evsec"));
        does(E + QStringLiteral("Auto Complete Search"), [&] { return box->text() == QStringLiteral("evsecondword other"); });
        for (const char *id : {"Search Edit/Show Search History", "Search Edit/Show All Search History", "History/Search History", "History/Search Suggestions"}) {
            box->clear();
            const auto list = [&]() -> QWidget * {
                if (QWidget *w = QApplication::activePopupWidget()) return w;
                for (QWidget *w : QApplication::topLevelWidgets()) if (w->isVisible() && w->windowFlags().testFlag(Qt::Popup)) return w;
                return nullptr;
            };
            does(QString::fromLatin1(id), [&] { return list() != nullptr; });
            if (QWidget *w = list()) w->hide();
            pump(50);
        }
        const int filter = window.filterBox()->currentIndex();
        does(QStringLiteral("Search/Next Filter"), [&] { return window.filterBox()->currentIndex() == filter + 1; });
        does(QStringLiteral("Search/Previous Filter"), [&] { return window.filterBox()->currentIndex() == filter; });
        const QList<Bookmark> marks = loadBookmarks();
        Bookmark one, two;
        one.name = QStringLiteral("one");
        one.state.query = QStringLiteral("bookmark one");
        two.name = QStringLiteral("two");
        two.state.query = QStringLiteral("bookmark two");
        saveBookmarks({one, two});
        run(QStringLiteral("Bookmarks/Next Bookmark"));
        const QString first = window.query();
        does(QStringLiteral("Bookmarks/Next Bookmark"), [&] { return window.query().startsWith(QStringLiteral("bookmark ")) && window.query() != first && first.startsWith(QStringLiteral("bookmark ")); });
        does(QStringLiteral("Bookmarks/Previous Bookmark"), [&] { return window.query() == first; });
        saveBookmarks(marks);
        report("the search box, its history, the filters and the bookmarks follow their commands");
    }
    // The search for duplicates, and the menu of the selected file.
    {
        fresh();
        does(V + QStringLiteral("Find Name Duplicates"), [&] { return window.findDuplicateProperty() == QStringLiteral("name"); });
        does(V + QStringLiteral("Find Size Duplicates"), [&] { return window.findDuplicateProperty() == QStringLiteral("size"); });
        does(V + QStringLiteral("Clear Find Duplicates"), [&] { return window.findDuplicateProperty().isEmpty(); });
        fresh();
        QStringList entries;
        QTimer poll;
        QObject::connect(&poll, &QTimer::timeout, [&] {
            if (auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget())) {
                for (QAction *a : menu->actions()) entries << a->text();
                menu->close();
            }
        });
        poll.start(20);
        run(R + QStringLiteral("Context Menu"));
        poll.stop();
        if (!entries.contains(I18n::text("Rena&me"))) wrong << R + QStringLiteral("Context Menu");
        report("duplicates are looked for by name or size, and the menu of the selected file opens");
    }
    // Renaming in the list itself.
    {
        fresh();
        window.activateWindow();
        QApplication::setActiveWindow(&window);
        const auto field = [&] { return window.findChild<QLineEdit *>(QStringLiteral("renameField")); };
        const auto open = [&] { return field() && !field()->isReadOnly(); };
        const auto key = [&](int code) {
            QKeyEvent press(QEvent::KeyPress, code, Qt::NoModifier);
            if (QWidget *to = field()) QCoreApplication::sendEvent(to, &press);
            pump();
        };
        const auto onDisk = [&](const QString &what) { return QFile::exists(dir + QLatin1Char('/') + what); };
        const auto listed = [&](int row, const QString &what) { return until([&] { const ev::Row *r = model->loadedRow(row); return r && ev::decodePath(r->name()) == what; }); };
        run(F + QStringLiteral("Rename"));
        ctx.check(open() && field()->hasFocus() && field()->text() == name(10) && field()->selectedText() == QStringLiteral("f010") && view->visualRect(model->index(10, 0)).contains(field()->geometry().center()) && !QApplication::activeModalWidget(),
                  "Rename puts a field over the name in the list, with the name selected and the extension not");
        QKeyEvent forCommands(QEvent::ShortcutOverride, Qt::Key_Delete, Qt::NoModifier);
        forCommands.ignore();
        if (open()) QCoreApplication::sendEvent(field(), &forCommands);
        ctx.check(forCommands.isAccepted(), "no key is a command of the window while a name is typed");
        if (open()) field()->setText(QStringLiteral("f010 new.txt"));
        key(Qt::Key_Escape);
        ctx.check(!open() && onDisk(name(10)) && view->hasFocus(), "Escape leaves the name as it was");
        Options filePart = quiet;
        filePart.selectExtensionWhenRenaming = true;
        window.applyOptions(filePart);
        run(F + QStringLiteral("Rename"));
        ctx.check(open() && field()->selectedText() == name(10), "without the option for it the extension is selected too");
        key(Qt::Key_Escape);
        window.applyOptions(quiet);
        run(F + QStringLiteral("Rename"));
        if (open()) field()->setText(QStringLiteral("f010 new.txt"));
        const int steps = window.undoCount();
        key(Qt::Key_Return);
        ctx.check(onDisk(QStringLiteral("f010 new.txt")) && !onDisk(name(10)) && !open() && window.undoCount() == steps + 1, "Enter renames the file");
        ctx.check(listed(10, QStringLiteral("f010 new.txt")) && until([&] { return !field() && selected() == QList<int>{10}; }), "the list has the new name, and the file is still selected");
        window.undo();
        ctx.check(onDisk(name(10)) && listed(10, name(10)), "and Undo gives the old one back");
        // Tab goes on with the next file, and F2 changes what is selected.
        window.selectOnly(20);
        run(F + QStringLiteral("Rename"));
        QStringList parts{open() ? field()->selectedText() : QString()};
        for (int i = 0; i < 3; ++i) key(Qt::Key_F2), parts << (open() ? field()->selectedText() : QString());
        ctx.check(parts == QStringList({QStringLiteral("f020"), QStringLiteral("txt"), name(20), QStringLiteral("f020")}), "F2 selects the name, the extension or both");
        if (open()) field()->setText(QStringLiteral("f020 a.txt"));
        key(Qt::Key_Tab);
        const bool second = open() && field()->text() == name(21) && selected() == QList<int>{21};
        key(Qt::Key_Backtab);
        ctx.check(second && onDisk(QStringLiteral("f020 a.txt")) && open() && selected() == QList<int>{20}, "Tab renames and goes on with the next file, Shift+Tab with the one before");
        key(Qt::Key_Escape);
        window.undo();
        listed(20, name(20));
        // The list is read again and scrolls by itself while a name is typed; only the user's scrolling ends it.
        window.selectOnly(30);
        run(F + QStringLiteral("Rename"));
        if (open()) field()->setText(QStringLiteral("f030 b.txt"));
        write(dir + QStringLiteral("/a new one.dat"), "x");
        until([&] { return model->rowCount() == 101; });
        window.refreshKeepingSelection();
        until([&] { return !model->isSearching(); });
        pump(50);
        view->verticalScrollBar()->setValue(view->verticalScrollBar()->value() + 1);
        pump(50);
        const QPoint on = open() ? field()->geometry().center() : QPoint();
        const ev::Row *under = model->loadedRow(view->indexAt(on).row());
        ctx.check(open() && field()->text() == QStringLiteral("f030 b.txt") && under && ev::decodePath(under->name()) == name(30), "the field stays with its file when the list changes and moves");
        QWheelEvent wheel(QPointF(on), view->viewport()->mapToGlobal(QPointF(on)), QPoint(), QPoint(0, -120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(view->viewport(), &wheel);
        pump(50);
        ctx.check(!open() && onDisk(QStringLiteral("f030 b.txt")), "scrolling away keeps what was typed");
        window.undo();
        QFile::remove(dir + QStringLiteral("/a new one.dat"));
        until([&] { return model->rowCount() == 100; });
        listed(30, name(30));
        // A name that is taken: it is said, and what was typed can be put right.
        window.selectOnly(10);
        run(F + QStringLiteral("Rename"));
        if (open()) field()->setText(name(11));
        bool said = false;
        QTimer poll;
        QObject::connect(&poll, &QTimer::timeout, [&] { if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) { said = true; box->accept(); } });
        poll.start(20);
        key(Qt::Key_Return);
        until([&] { return said && open(); });
        poll.stop();
        ctx.check(said && open() && field()->text() == name(11) && onDisk(name(10)), "a name that is taken is said, and the field comes back with what was typed");
        key(Qt::Key_Escape);
        // The mouse. (The first click gives the list the keyboard.)
        const auto press = [&](QAbstractItemView *in, QPoint on, QEvent::Type type) {
            QMouseEvent event(type, QPointF(on), in->viewport()->mapToGlobal(QPointF(on)), Qt::LeftButton, type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
            QCoreApplication::sendEvent(in->viewport(), &event);
        };
        const auto click = [&](QAbstractItemView *in, QPoint on) { press(in, on, QEvent::MouseButtonPress), press(in, on, QEvent::MouseButtonRelease); };
        const int wait = QApplication::doubleClickInterval() + 200;
        const auto text = [&](int row) { const QRect cell = view->visualRect(model->index(row, 0)); return QPoint(cell.left() + 34, cell.center().y()); };
        window.activateWindow();
        QApplication::setActiveWindow(&window);
        view->setFocus();
        pump(200);
        window.selectOnly(10);
        click(view, text(12));
        pump(wait);
        const bool first = open();
        click(view, text(12));
        const bool atOnce = open();
        pump(wait);
        ctx.check(!first && !atOnce && open() && field()->text() == name(12), "a click on the name of the file that is selected renames it, and the one that selects it does not");
        if (open()) field()->setText(QStringLiteral("f012 left.txt"));
        click(view, text(14));
        ctx.check(!open() && onDisk(QStringLiteral("f012 left.txt")), "a click elsewhere keeps what was typed");
        window.undo();
        listed(12, name(12));
        window.selectOnly(14);
        pump(200);
        click(view, text(14));
        QKeyEvent down(QEvent::KeyPress, Qt::Key_Down, Qt::NoModifier);
        QCoreApplication::sendEvent(view, &down);
        pump(wait);
        const bool byKey = open();
        window.selectOnly(14);
        const QRect cell = view->visualRect(model->index(14, 0));
        click(view, QPoint(cell.right() - 4, cell.center().y()));
        pump(wait);
        ctx.check(!byKey && !open(), "a key after the click, or a click beside the name, renames nothing");
        // Among the thumbnails.
        window.setThumbnailSize(96);
        pump(100);
        window.selectOnly(10);
        run(F + QStringLiteral("Rename"));
        ctx.check(open() && field()->parentWidget() == window.grid()->viewport() && window.grid()->visualRect(model->index(10, 0)).contains(field()->geometry()), "among the thumbnails the field is under the picture");
        key(Qt::Key_Escape);
        window.setThumbnailSize(0);
        pump();
    }
    // Dialogs: each opens one, with a title of its own.
    {
        fresh();
        hover(20);
        QHash<QString, QString> titles;
        const QString open[] = {F + QStringLiteral("Open File List..."), F + QStringLiteral("Export..."), F + QStringLiteral("Properties"), F + QStringLiteral("Set Run Count..."),
            R + QStringLiteral("Hot Item/Rename"), R + QStringLiteral("Hot Item/Properties"), R + QStringLiteral("Parent/Rename"), R + QStringLiteral("Parent/Properties"), R + QStringLiteral("Hot Item Parent/Rename"),
            R + QStringLiteral("Hot Item Parent/Properties"), QStringLiteral("Edit/Undo History..."), QStringLiteral("Edit/Copy to Folder..."), QStringLiteral("Edit/Move to Folder..."), QStringLiteral("Edit/Find and Select..."),
            QStringLiteral("Edit/Advanced Copy to Folder..."), QStringLiteral("Edit/Advanced Move to Folder..."), QStringLiteral("Edit/Advanced Rename..."), QStringLiteral("Edit/Set File Time..."), QStringLiteral("History/Find Search History..."),
            QStringLiteral("History/Organize Search History..."), QStringLiteral("Index/Index Journal..."), QStringLiteral("Index/Organize Result Omissions..."), QStringLiteral("Search/Advanced Search..."), QStringLiteral("Search/Add to Filters..."),
            QStringLiteral("Search/Find Filter..."), QStringLiteral("Search/Organize Filters..."), QStringLiteral("Bookmarks/Add to Bookmarks..."), QStringLiteral("Bookmarks/Find Bookmark..."), QStringLiteral("Bookmarks/Organize Bookmarks..."),
            QStringLiteral("Tools/Run History..."), QStringLiteral("Tools/Connect to ETP Server..."), QStringLiteral("Tools/File List Editor..."), QStringLiteral("Tools/Import and Export Settings..."), QStringLiteral("Tools/Options..."),
            QStringLiteral("Tools/Debug/Console"), QStringLiteral("Tools/Debug/Statistics"), QStringLiteral("Help/Everywhere Help"), QStringLiteral("Help/Search Syntax"), QStringLiteral("Help/Regular Expression Syntax"),
            QStringLiteral("Help/Command Line Options"), QStringLiteral("Help/Troubleshooting Information"), QStringLiteral("Help/About Everywhere"), R + QStringLiteral("Add Columns..."), R + QStringLiteral("Organize Columns...")};
        for (const QString &id : open) {
            window.selectOnly(10);
            hover(20);
            opened.urls.clear();
#ifdef Q_OS_WIN
            // The sheet of Windows, which is asked for and not shown here.
            if (id.endsWith(QStringLiteral("/Properties"))) {
                ShellMenu::asked.clear();
                run(id);
                const QString of = QDir::fromNativeSeparators(ShellMenu::asked.value(0));
                if (ShellMenu::asked.size() != 1 || of != (id.contains(QStringLiteral("Parent")) ? dir : dir + QLatin1Char('/') + name(id.contains(QStringLiteral("Hot")) ? 20 : 10))) wrong << id + QStringLiteral(": of ") + of;
                continue;
            }
#endif
            const QString title = dialogOf(id);
            if (title.isEmpty() || title == QStringLiteral("(no title)")) wrong << QStringLiteral("%1: \"%2\"%3").arg(id, title, opened.urls.isEmpty() ? QString() : QStringLiteral(", opened ") + opened.urls.first().toString());
            titles.insert(id, title);
        }
        std::printf("  %d dialogs, %d titles\n", static_cast<int>(titles.size()), static_cast<int>(QSet<QString>(titles.cbegin(), titles.cend()).size()));
        report("each command with a dialog opens it");
        QDesktopServices::setUrlHandler(QStringLiteral("https"), &opened, "open");
        for (const char *id : {"Help/Bug Report...", "Help/Everywhere Website", "Help/Check for Updates...", "Help/Donate"}) {
            opened.urls.clear();
            does(QString::fromLatin1(id), [&] { return opened.urls.size() == 1 && opened.urls.first().scheme() == QStringLiteral("https"); });
        }
        QDesktopServices::unsetUrlHandler(QStringLiteral("https"));
        opened.urls.clear();
        does(QStringLiteral("Tools/Debug/Config"), [&] { return opened.urls.size() == 1 && opened.urls.first().toLocalFile() == AppSettings().fileName(); });
        const QByteArray cache = qgetenv("XDG_CACHE_HOME");
        qputenv("XDG_CACHE_HOME", QFile::encodeName(root) + "/cache");
        does(QStringLiteral("Tools/Debug/Start Debug Logging"), [&] { return !DebugLog::logPath().isEmpty() && QFile::exists(DebugLog::logPath()) && window.statusText().contains(QStringLiteral("debug log")); });
        does(QStringLiteral("Tools/Debug/Stop Debug Logging"), [&] { return DebugLog::logPath().isEmpty() || !DebugLog::logging(); });
        if (cache.isEmpty()) qunsetenv("XDG_CACHE_HOME");
        else qputenv("XDG_CACHE_HOME", cache);
        report("Help opens the pages of the project, and Debug its log and its settings file");
    }
    // Finding, updating, run counts and file lists.
    {
        fresh(0);
        run(QStringLiteral("Edit/Find..."));
        if (!window.findBar()->isVisible()) wrong << QStringLiteral("Edit/Find...");
        window.findBar()->setText(QStringLiteral("f05"));
        pump(50);
        view->setFocus();
        window.selectOnly(52);
        does(QStringLiteral("Edit/Find Next"), [&] { return at() == 53; });
        does(QStringLiteral("Edit/Find Previous"), [&] { return at() == 52; });
        window.hideFindBar();
        const QString extra = dir + QStringLiteral("/later.txt");
        does(QStringLiteral("Index/Pause Updates"), [&] { return window.updateMode() == 1; });
        does(QStringLiteral("Index/Stop Updating"), [&] { return window.updateMode() == 2; });
        write(extra, "later");
        pump(1500);
        if (model->rowCount() != 100) wrong << QStringLiteral("Index/Stop Updating (the list changed)");
        does(V + QStringLiteral("Refresh"), [&] { return model->rowCount() == 101; });
        QFile::remove(extra);
        does(QStringLiteral("Index/Update Indexes"), [&] { return window.updateMode() == 0 && model->rowCount() == 100; });
        until([&] { return !model->isSearching() && !model->isUpdating(); });  // its end says how many items there are
        pump(50);
        does(QStringLiteral("Index/Pause Property Indexing"), [&] { return window.statusText().contains(QStringLiteral("there is no index of them")); });
        does(QStringLiteral("Index/Update Indexed Properties"), [&] { return window.statusText().contains(QStringLiteral("there is no index of them")); });
        fresh();
        for (const char *id : {"Read Extended Information", "Reindex Properties"}) {
            window.showMessage(QStringLiteral("before"), false);
            does(F + QString::fromLatin1(id), [&] { return window.statusText().contains(QStringLiteral("Information read: 1")); });
        }
        const QByteArray a = QFile::encodeName(dir + QLatin1Char('/') + name(10)), b = QFile::encodeName(dir + QLatin1Char('/') + name(30));
        const auto count = [&](const QByteArray &path) {
            QList<RunHistoryDialog::Entry> list;
            QString error;
            RunHistoryDialog::load(ctx.socket, &list, &error);
            for (const RunHistoryDialog::Entry &e : std::as_const(list)) if (e.path == path) return static_cast<int>(e.count);
            return 0;
        };
        does(F + QStringLiteral("Increment Run Count"), [&] { return count(a) == 1; });
        does(F + QStringLiteral("Increment Run Count"), [&] { return count(a) == 2; });
        does(F + QStringLiteral("Decrement Run Count"), [&] { return count(a) == 1; });
        QString error;
        ev::Client::setRunCount(ctx.socket, b, 4000000000u, &error);
        pump(50);
        window.selectOnly(0);
        does(R + QStringLiteral("Focus Highest Run Count Result"), [&] { return at() == 30; });
        opened.urls.clear();
        does(F + QStringLiteral("Open Most Run"), [&] { return opened.urls.size() == 1 && opened.urls.first().toLocalFile() == QFile::decodeName(b); });
        model->recordRuns({{10u, 10u}});  // as opening it does
        until([&] { return count(a) == 2; });
        window.selectOnly(0);
        does(R + QStringLiteral("Focus Last Run Result"), [&] { return at() == 10; });
        opened.urls.clear();
        does(F + QStringLiteral("Open Last Run"), [&] { return opened.urls.size() == 1 && opened.urls.first().toLocalFile() == QFile::decodeName(a); });
        window.selectOnly(10);
        does(F + QStringLiteral("Clear Run Count"), [&] { return count(a) == 0; });
        window.selectOnly(30);
        run(F + QStringLiteral("Clear Run Count"));
        QStringList lists;
        for (int i = 0; i < 10; ++i) {
            lists << root + QStringLiteral("/slot%1.efu").arg(i);
            if (!window.exportResults(lists.last(), &error)) wrong << QStringLiteral("the file list could not be written: ") + error;
        }
        for (int i = 0; i < 10; ++i) {
            AppSettings().setValue(QStringLiteral("recentFileLists"), lists);
            does(F + QStringLiteral("Set File List Slot %1").arg(i), [&] { return window.fileListPath() == lists[i]; });
        }
        does(F + QStringLiteral("Close File List"), [&] { return window.fileListPath().isEmpty(); });
        does(F + QStringLiteral("Clear Recent File Lists"), [&] { return AppSettings().value(QStringLiteral("recentFileLists")).toStringList().isEmpty(); });
        run(F + QStringLiteral("Null"));
        report("finding, updating, run counts and file lists follow their commands");
    }
    // The Folders sidebar.
    {
        window.foldersDock()->show();
        auto *tree = window.foldersDock()->findChild<QTreeView *>();
        auto *folders = static_cast<QFileSystemModel *>(tree->model());
        const QModelIndex sub = folders->index(dir + QStringLiteral("/sub"));
        until([&] { return folders->canFetchMore(sub.parent()) || folders->rowCount(sub.parent()) > 0; }, 1000);
        tree->setCurrentIndex(sub);
        does(QStringLiteral("Folders/Up One Dir"), [&] { return folders->filePath(tree->currentIndex()) == dir && window.searchQuery().contains(shown); });
        const QString before = window.searchQuery();
        does(QStringLiteral("Folders/Toggle Subfolders"), [&] { return window.searchQuery() != before; });
        does(QStringLiteral("Folders/Toggle Subfolders"), [&] { return window.searchQuery() == before; });
        dialogOf(QStringLiteral("Folders/New Folder"), [](QDialog *d) {
            if (auto *ask = qobject_cast<QInputDialog *>(d)) ask->setTextValue(QStringLiteral("made here"));
            d->accept();
        });
        if (!QFileInfo(dir + QStringLiteral("/made here")).isDir()) wrong << QStringLiteral("Folders/New Folder");
        does(QStringLiteral("Folders/Clear Selection"), [&] { return !tree->currentIndex().isValid() && !tree->selectionModel()->hasSelection(); });
        report("the commands of the Folders sidebar go up, take subfolders in, make a folder and let go of it");
        // What is chosen narrows the search, which keeps its text; every tab has its own folders.
        const QAbstractItemModel *list = model;
        write(dir + QStringLiteral("/sub/below.txt"), "x");
        window.setQuery(QStringLiteral("file:"));
        tree->setCurrentIndex(folders->index(dir + QStringLiteral("/sub")));  // (`sub` is from before a folder was made beside it)
        auto *box = window.foldersDock()->findChild<QCheckBox *>(QStringLiteral("includeSubfolders"));
        const auto named = [&] { QStringList names; for (int r = 0; r < list->rowCount() && r < 50; ++r) names << list->index(r, ResultModel::Name).data().toString(); return names; };
        const bool inside = until([&] { return named().contains(QStringLiteral("below.txt")); });
        tree->setCurrentIndex(folders->index(dir));
        const bool below = box && box->isChecked() && until([&] { return named().contains(QStringLiteral("below.txt")) && named().contains(name(20)); });
        if (box) box->click();
        const bool direct = until([&] { return named().contains(name(20)) && !named().contains(QStringLiteral("below.txt")); });
        if (!inside || !below || !direct) std::printf("  folders: %d %d %d, %s, %d rows: %s\n", inside, below, direct, qPrintable(window.searchQuery()), list->rowCount(), qPrintable(named().join(QLatin1Char(' ')).left(300)));
        ctx.check(inside && below && direct && window.query() == QLatin1String("file:"), "a folder chosen in the sidebar narrows the search, with or without its subfolders, and the search box stays");
        if (box) box->click();
        window.newTab();
        const bool fresh = !tree->selectionModel()->hasSelection() && !window.searchQuery().contains(shown);
        window.closeTab(window.tabCount() - 1);
        ctx.check(fresh && folders->filePath(tree->currentIndex()) == dir && window.searchQuery().contains(shown), "every tab has its own folders");
        window.foldersDock()->hide();
        const bool nothing = !window.searchQuery().contains(shown);
        window.foldersDock()->show();
        ctx.check(nothing && window.searchQuery().contains(shown), "folders narrow the search only while the sidebar shows");
        tree->clearSelection();
        // The panes: one title, one close button, and never a window of their own.
        bool same = true;
        for (QDockWidget *dock : {window.foldersDock(), window.bookmarksDock(), window.filtersDock()}) {
            dock->show();
            auto *close = dock->findChild<QToolButton *>(QStringLiteral("sidebarClose"));
            same = same && close && !(dock->features() & QDockWidget::DockWidgetFloatable) && !dock->isFloating();
            if (close) close->click();
            same = same && dock->isHidden();
        }
        ctx.check(same, "a sidebar is closed by its button and is no window of its own");
        QDockWidget *upper = window.foldersDock(), *lower = window.filtersDock();
        const QByteArray layout = window.saveState();
        upper->show();
        lower->show();
        pump(50);
        QWidget *title = upper->titleBarWidget();
        const auto mouse = [&](QEvent::Type type, const QPoint &global) {
            QMouseEvent e(type, QPointF(title->mapFromGlobal(global)), QPointF(global), type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton, type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
            QCoreApplication::sendEvent(title, &e);
            pump(30);
        };
        const int before2 = upper->y() - lower->y();
        mouse(QEvent::MouseButtonPress, title->mapToGlobal(QPoint(20, 10)));
        mouse(QEvent::MouseMove, lower->mapToGlobal(QPoint(20, lower->height() - 3)));
        const int after2 = upper->y() - lower->y();
        const bool stays = window.dockWidgetArea(upper) == Qt::LeftDockWidgetArea;
        mouse(QEvent::MouseMove, window.mapToGlobal(QPoint(window.width() - 10, window.height() / 2)));
        const bool right = window.dockWidgetArea(upper) == Qt::RightDockWidgetArea && window.dockWidgetArea(lower) == Qt::LeftDockWidgetArea;
        mouse(QEvent::MouseMove, window.mapToGlobal(QPoint(window.width() + 300, window.height() / 2)));
        const bool attached = !upper->isFloating() && window.dockWidgetArea(upper) == Qt::RightDockWidgetArea;
        mouse(QEvent::MouseButtonRelease, window.mapToGlobal(QPoint(window.width() + 300, window.height() / 2)));
        if (before2 >= 0 || after2 <= 0 || !stays || !right || !attached) std::printf("  sidebars: %d, %d, %d, %d, %d\n", before2, after2, stays, right, attached);
        ctx.check(before2 < 0 && after2 > 0 && stays && right && attached, "a sidebar dragged by its title changes places with another, goes to the other side and stays in the window");
        window.restoreState(layout);
        upper->hide();
        lower->hide();
    }
    // The split view.
    {
        const QString P = QStringLiteral("Split View/");
        Options two = quiet;
        two.splitColumns = two.splitRows = 2;
        window.applyOptions(two);
        window.setQuery(QStringLiteral("the tab"));
        window.resize(1400, 1000);
        pump(50);
        const auto pane = [&] { return window.hostPaneIndex(); };
        does(P + QStringLiteral("Split Right"), [&] { return window.columnPaneCounts() == QList<int>({1, 1}); });
        const int right = pane();
        does(P + QStringLiteral("Focus Pane Left"), [&] { return pane() != right; });
        const int left = pane();
        does(P + QStringLiteral("Focus Pane Right"), [&] { return pane() == right; });
        does(P + QStringLiteral("Next Pane"), [&] { return pane() == left; });
        does(P + QStringLiteral("Previous Pane"), [&] { return pane() == right; });
        window.newTab();
        window.newTab();
        const auto shown = [&] { return window.paneTabCount(window.hostPaneIndex()); };
        const int tabs = shown();
        does(P + QStringLiteral("Move Tab Left"), [&] { return window.currentTab() == tabs - 2; });
        does(P + QStringLiteral("Move Tab Right"), [&] { return window.currentTab() == tabs - 1; });
        does(P + QStringLiteral("Move Tab to Pane Left"), [&] { return pane() == left && window.paneTabCount(right) == tabs - 1; });
        does(P + QStringLiteral("Move Tab to Pane Right"), [&] { return pane() == right && shown() == tabs; });
        does(P + QStringLiteral("Move Tab to Next Pane"), [&] { return pane() == left && window.paneTabCount(right) == tabs - 1; });
        does(P + QStringLiteral("Move Tab to Previous Pane"), [&] { return pane() == right && shown() == tabs; });
        does(P + QStringLiteral("Split Down"), [&] { return window.paneCount() == 3; });
        const int below = pane();
        does(P + QStringLiteral("Focus Pane Up"), [&] { return pane() != below; });
        const int above = pane(), many = shown();
        does(P + QStringLiteral("Focus Pane Down"), [&] { return pane() == below; });
        does(P + QStringLiteral("Focus Pane Up"), [&] { return pane() == above; });
        does(P + QStringLiteral("Move Tab to Pane Down"), [&] { return pane() == below && window.paneTabCount(above) == many - 1; });
        does(P + QStringLiteral("Move Tab to Pane Up"), [&] { return pane() == above && shown() == many; });
        does(P + QStringLiteral("Close Pane"), [&] { return window.paneCount() == 2; });
        does(P + QStringLiteral("Merge All Panes"), [&] { return window.paneCount() == 1; });
        oneTab();
        report("the commands of the split view split, go, carry tabs and merge");
    }
    // What changes files, last: in the folder made for this, with a trash of its own.
    {
        const QByteArray data = qgetenv("XDG_DATA_HOME");
        qputenv("XDG_DATA_HOME", QFile::encodeName(root) + "/data");
        const auto yes = [](QDialog *d) {
            if (auto *box = qobject_cast<QMessageBox *>(d); box && box->button(QMessageBox::Yes)) box->button(QMessageBox::Yes)->click();
            else d->reject();
        };
        // What went to the trash comes out of it: on Windows it is the user's own.
        const auto takeBack = [&](const QString &file) {
            run(QStringLiteral("Edit/Undo"));
            if (!until([&] { return QFileInfo::exists(file); })) wrong << QStringLiteral("Edit/Undo of ") + file;
        };
        fresh();
        const QString shortcut = dir + QLatin1Char('/') + name(10) + QStringLiteral(" - Shortcut") + (WindowsStandalone::enabled ? QStringLiteral(".lnk") : QString());
        does(F + QStringLiteral("Create Shortcut"), [&] { return QFile::symLinkTarget(shortcut) == dir + QLatin1Char('/') + name(10); });
        QFile::remove(shortcut);
        // Nothing is deleted while the list, for whatever reason, has other files than those made here.
        const auto mine = [&](const QString &id, int hot) {
            const QString top = QDir::toNativeSeparators(root) + slash;
            const auto within = [&](int row) { const ev::Row *r = model->waitForRow(row); return r && QDir::toNativeSeparators(QString::fromUtf8(r->path)).startsWith(top); };
            const QList<int> rows = selected();
            const bool ok = rows.size() == 1 && within(rows.first()) && within(hot);
            if (!ok) wrong << id + QStringLiteral(" (not run: the list has other files)");
            return ok;
        };
        const auto gone = [&](const QString &id, int row, const QString &file) {
            window.selectOnly(row);
            hover(20);
            if (!mine(id, 20)) return;
            // Only what cannot come back is asked about.
            const bool asked = !dialogOf(id, yes).isEmpty();
            if (asked != id.contains(QStringLiteral("Permanently")) || !until([&] { return !QFileInfo::exists(file); })) wrong << id;
        };
        fresh();
        const QString tenth = dir + QLatin1Char('/') + name(10);
        gone(F + QStringLiteral("Delete"), 10, tenth);
        does(QStringLiteral("Edit/Undo"), [&] { return QFile::exists(tenth); });
        does(QStringLiteral("Edit/Redo"), [&] { return !QFile::exists(tenth); });
        run(QStringLiteral("Edit/Undo"));
        fresh();
        gone(R + QStringLiteral("Hot Item/Delete"), 10, dir + QLatin1Char('/') + name(20));
        if (!QFile::exists(tenth)) wrong << QStringLiteral("Hot Item/Delete took the selected file");
        takeBack(dir + QLatin1Char('/') + name(20));
        for (const QString &id : {F + QStringLiteral("Delete Permanently"), F + QStringLiteral("Delete (Permanently)")}) {
            fresh();
            gone(id, 10, tenth);
            write(tenth, QByteArray(11, 'x'));
        }
        // The folder an item is in, each time one of its own.
        for (const QString &id : {R + QStringLiteral("Parent/Delete"), R + QStringLiteral("Hot Item Parent/Delete")}) {
            const QString victim = root + (id.contains(QStringLiteral("Hot")) ? QStringLiteral("/hot") : QStringLiteral("/parent"));
            QDir().mkpath(victim);
            write(victim + QStringLiteral("/inside.txt"), "x");
            if (!show(QStringLiteral("file:parent:\"%1\"").arg(victim), 1)) wrong << id + QStringLiteral(" (its file is not in the index)");
            window.selectOnly(0);
            hover(0);
            if (!mine(id, 0)) continue;
            if (!dialogOf(id, yes).isEmpty() || !until([&] { return !QFileInfo::exists(victim); }) || !QFileInfo::exists(dir)) wrong << id;
            takeBack(victim);
        }
        if (data.isEmpty()) qunsetenv("XDG_DATA_HOME");
        else qputenv("XDG_DATA_HOME", data);
        report("the commands that delete, undo and make a shortcut change the file or folder they are for, and no other");
    }
#ifdef Q_OS_WIN
    // The entries of a window with a service of its own only ask the program, which is not there in the test.
    {
        int folder = 0, drives = 0, service = 0;
        QObject asked;
        QObject::connect(&window, &MainWindow::indexFolderRequested, &asked, [&] { ++folder; });
        QObject::connect(&window, &MainWindow::indexFixedDrivesRequested, &asked, [&] { ++drives; });
        QObject::connect(&window, &MainWindow::serviceInstallRequested, &asked, [&] { ++service; });
        does(QStringLiteral("Index/Choose Indexed Folder..."), [&] { return folder == 1 && drives == 0; });
        does(QStringLiteral("Index/Index Fixed NTFS Drives"), [&] { return drives == 1 && service == 0; });
        does(QStringLiteral("Index/Install or Update Windows Service..."), [&] { return service == 1 && folder == 1; });
        report("the entries for the indexed folder, the drives and the service of Windows ask for what they say");
    }
#endif
    // What was run here goes out of the run history, and nothing else.
    {
        QList<RunHistoryDialog::Entry> list;
        QString error;
        RunHistoryDialog::load(ctx.socket, &list, &error);
        const QByteArray mine = QFile::encodeName(indexedTestFolder()) + "/ev-commands-";
        int taken = 0;
        for (const RunHistoryDialog::Entry &e : std::as_const(list))
            if (e.path.startsWith(mine)) taken += ev::Client::setRunCount(ctx.socket, e.path, 0, &error);
        std::printf("  %d of %d entries of the run history were of these files\n", taken, static_cast<int>(list.size()));
        RunHistoryDialog::load(ctx.socket, &list, &error);
        ctx.check(std::none_of(list.cbegin(), list.cend(), [&](const RunHistoryDialog::Entry &e) { return e.path.startsWith(mine); }), "none of these files stays in the run history");
    }
    std::printf("  %d commands run\n", static_cast<int>(ran.size()));
    QDesktopServices::unsetUrlHandler(QStringLiteral("file"));

    QStringList left;
    for (const CommandInfo &c : window.commands())
        if (!ran.contains(c.id) && !notRunHere().contains(c.id)) left << c.id;
    for (const QString &id : std::as_const(left)) std::printf("  not run by any check: %s\n", qPrintable(id));
    ctx.check(left.isEmpty(), "every command the window has is run by a check, or has a reason why not");
    window.applyOptions(was);
    window.setQuery(QString());
    ctx.settle([&] { window.runSearch(); });
}

#include "windowtest_part8.moc"

// A tab becomes a window of its own, or goes into another window.
void section94(WindowTestContext &ctx) {
    const auto &check = ctx.check;
    MainWindow &window = ctx.window;
    const auto until = [](const std::function<bool()> &done, int ms = 20000) {
        QElapsedTimer t;
        t.start();
        while (!done() && t.elapsed() < ms) QCoreApplication::processEvents(QEventLoop::AllEvents | QEventLoop::WaitForMoreEvents, 20);
        return done();
    };
    const auto others = [&] {
        QList<MainWindow *> all;
        for (QWidget *top : QApplication::topLevelWidgets())
            if (auto *m = qobject_cast<MainWindow *>(top); m && m != &window && m->isVisible()) all << m;
        return all;
    };
    const auto listed = [](const QString &query) {
        AppSettings settings;
        bool found = false;
        const int n = settings.beginReadArray(QStringLiteral("closedTabs"));
        for (int i = 0; i < n; ++i) {
            settings.setArrayIndex(i);
            found |= settings.value(QStringLiteral("query")).toString() == query;
        }
        settings.endArray();
        return found;
    };
    const auto searched = [&](MainWindow *m) { return until([&] { return m->model()->rowCount() > 0 && !m->model()->isSearching(); }); };
    const auto picks = [](const QTableView *v) {
        QStringList files;
        if (v)
            for (const QModelIndex &row : v->selectionModel()->selectedRows(ResultModel::Name)) files << row.data().toString() + QLatin1Char('|') + row.siblingAtColumn(ResultModel::Path).data().toString();
        return files;
    };
    window.unsplit();
    PaneTabBar *bar = nullptr;
    for (PaneTabBar *b : window.findChildren<PaneTabBar *>()) {
        const QWidget *up = b;
        while (up && !qobject_cast<const MirrorPane *>(up)) up = up->parentWidget();
        if (!up) bar = b;
    }
    while (window.tabCount() > 1) window.closeTab(window.tabCount() - 1);
    window.newTab();
    window.setQuery(QStringLiteral("a closed tab"));
    window.closeTab(1);
    window.show();
    window.resize(900, 500);
    window.setQuery(QStringLiteral("ext:rs"));
    window.runSearch();
    searched(&window);

    check(!window.moveTabToNewWindow(window.paneIdAt(0), 0) && others().isEmpty() && window.query() == QStringLiteral("ext:rs"), "the only tab of a window stays in it");

    // A tab with a search, options, an order, a column, a selected file and a place in the list.
    window.newTab();
    window.setQuery(QStringLiteral("ext:rs s"));
    window.sortBy(ResultModel::Size);
    window.runSearch();
    searched(&window);
    const QList<int> columns = {ResultModel::Name, ResultModel::Size, ResultModel::Path};
    const QList<int> before = window.shownColumns();
    window.showColumns(columns, false);
    window.selectOnly(7);
    auto *list = window.findChild<QTableView *>(QStringLiteral("results"));
    if (!list) list = ctx.view;
    const int scroll = qMin(5, list->verticalScrollBar()->maximum());
    list->verticalScrollBar()->setValue(scroll);
    const QStringList picked = picks(list);
    window.moveTabToNewWindow(window.paneIdAt(0), 1);
    check(until([&] { return others().size() == 1; }) && window.tabCount() == 1 && window.query() == QStringLiteral("ext:rs"), "Move Tab to New Window takes the tab out of its window");
    if (others().size() != 1) return;
    MainWindow *out = others().first();
    searched(out);
    auto *outList = out->findChild<QTableView *>(QStringLiteral("results"));
    if (!outList)
        for (QTableView *v : out->findChildren<QTableView *>())
            if (v->model() == out->model()) outList = v;
    check(out->tabCount() == 1 && out->query() == QStringLiteral("ext:rs s") && out->sortColumn() == ResultModel::Size && out->shownColumns() == columns, "the new window has its search, its order and the columns");
    check(until([&] { return !picked.isEmpty() && picks(outList) == picked; }, 5000) && outList && outList->verticalScrollBar()->value() == scroll, "and the same file is selected, at the same place of the list");
    check(listed(QStringLiteral("a closed tab")) && !listed(QStringLiteral("ext:rs s")), "a tab that was moved is not among the recently closed tabs");
    window.showColumns(before, false);

    // The ends of a drag.
    window.newTab();
    window.setQuery(QStringLiteral("dragged"));
    out->hide();  // (it may lie over this one)
    window.raise();
    const QPoint inside = window.mapToGlobal(QPoint(100, window.height() - 20));
    until([&] { return QApplication::topLevelAt(inside) == &window; }, 2000);
    const QPoint outside = window.mapToGlobal(QPoint(window.width() + 300, window.height() + 300));
    bar->dragEnded(1, outside, true);
    check(window.tabCount() == 2 && others().isEmpty(), "a drag taken back with Esc leaves the tab where it was");
    bar->dragEnded(1, inside, false);
    check(window.tabCount() == 2 && others().isEmpty(), "a tab let go on its own window stays");
    bar->dragEnded(1, outside, false);
    check(until([&] { return others().size() == 1; }) && window.tabCount() == 1, "a tab let go outside becomes a window");
    out->show();
    for (MainWindow *m : others())
        if (m != out) m->close();
    until([&] { return others().size() == 1; }, 3000);

    // Along the row, the tabs change places as before.
    window.newTab();
    window.setQuery(QStringLiteral("second"));
    until([&] { return bar->isVisible() && bar->count() == 2; }, 1000);
    {
        const QPointF from = bar->tabRect(1).center(), to = QPointF(bar->tabRect(0).left() + 4, from.y());
        const auto send = [&](QEvent::Type type, const QPointF &at, Qt::MouseButton button, Qt::MouseButtons held) {
            QMouseEvent e(type, at, bar->mapToGlobal(at), button, held, Qt::NoModifier);
            QApplication::sendEvent(bar, &e);
        };
        send(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
        for (int i = 1; i <= 10; ++i) send(QEvent::MouseMove, from + (to - from) * i / 10, Qt::NoButton, Qt::LeftButton);
        send(QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
        until([] { return false; }, 400);
    }
    check(window.tabCount() == 2 && window.currentTab() == 0 && window.query() == QStringLiteral("second") && others().size() == 1, "a tab dragged along its row changes places and stays in the window");

    // Into the other window, before its first tab.
    check(window.moveTabToWindow(window.paneIdAt(0), 0, out, 0) && window.tabCount() == 1 && out->tabCount() == 2 && out->currentTab() == 0 && out->query() == QStringLiteral("second"), "a tab goes into another window, where it is dropped");
    check(!window.moveTabToWindow(window.paneIdAt(0), 0, out) && window.tabCount() == 1, "but not the only one");

    // Out of a split view: the pane left without tabs goes.
    window.splitView(Qt::Horizontal);
    window.setQuery(QStringLiteral("pane"));
    window.moveTabToNewWindow(window.paneIdAt(1), 0);
    check(until([&] { return others().size() == 2; }) && window.paneCount() == 1 && window.query() == QStringLiteral("ext:rs"), "the only tab of a pane becomes a window, and the pane goes");
    for (MainWindow *m : others()) m->close();
    until([&] { return others().isEmpty(); }, 3000);
}
