#include "mainwindow.h"
#include "resultmodel.h"
#include "splitview.h"
#include <QApplication>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFile>
#include <QLineEdit>
#include <QMimeData>
#include <QSettings>
#include <QSignalSpy>
#include <QTableView>
#include <QTest>
#include <QTemporaryDir>
#include <QUrl>
#include <cstdio>
#include <memory>
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
using DragPoint = QPointF;
#else
using DragPoint = QPoint;
#endif
static bool dropMime(QLineEdit *edit, const QMimeData *mime, Qt::DropActions actions = Qt::CopyAction | Qt::MoveAction) {
    const QPoint point = edit->rect().center();
    QDragEnterEvent enter(DragPoint(point), actions, mime, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(edit, &enter);
    if (!enter.isAccepted()) return false;
    QDropEvent event(point, actions, mime, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(edit, &event);
    return event.isAccepted() && event.dropAction() == Qt::CopyAction;
}
static bool drop(QLineEdit *edit, const QList<QUrl> &urls, Qt::DropActions actions = Qt::CopyAction | Qt::MoveAction) {
    QMimeData mime; mime.setUrls(urls); return dropMime(edit, &mime, actions);
}
int main(int argc, char **argv) {
    QApplication app(argc, argv); app.setProperty("isolatedGuiTest", true);
    QTemporaryDir state; app.setOrganizationName("SearchPathDropSmoke"); app.setApplicationName("Disposable");
    QSettings::setDefaultFormat(QSettings::IniFormat); QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, state.path());
    Options options; options.searchDelayMs = 1500; options.singleClickOpen = 2; options.save();
    QTemporaryDir files; const QString folder = files.filePath(QStringLiteral("folder space")); QDir().mkpath(folder);
    const QString path = files.filePath(QStringLiteral("a \"quoted\".txt")); QFile file(path); if (!file.open(QIODevice::WriteOnly)) return 1; file.write("fixture"); file.close();
    int failures = 0;
    auto check = [&](bool ok, const char *text) { std::printf("%s: %s\n", ok ? "ok" : "FAIL", text); failures += !ok; };
    MainWindow window(QStringLiteral("/run/everywhere/everywhere.sock")); window.show(); window.setUpdateMode(2);
    const QString expected = QStringLiteral("\"%1/a &quot:quoted&quot:.txt\"").arg(files.path());
    window.setQuery(QStringLiteral("previous search"));
    QSignalSpy searches(window.model(), &ResultModel::requestSearch);
    check(drop(window.searchBox(), {QUrl::fromLocalFile(path)}) && window.searchText() == expected, "a file drop replaces the search with its quoted filesystem path, not a file URL");
    check(searches.size() == 1 && searches.first()[1].toString().contains(QStringLiteral("a &quot:quoted&quot:.txt")), "dropping starts filtering synchronously despite the 1500 ms typing delay");
    check(window.searchBox()->isUndoAvailable(), "a path drop creates a line-edit undo step");
    QTest::keyClick(window.searchBox(), Qt::Key_Z, Qt::ControlModifier);
    check(window.searchText() == QStringLiteral("previous search"), "Ctrl+Z restores the search before the drop");
    QTest::keyClick(window.searchBox(), Qt::Key_Y, Qt::ControlModifier);
    check(window.searchText() == expected, "Ctrl+Y restores the dropped path");
    check(QFile::exists(path), "search-bar drops leave the source file intact");
    check(drop(window.searchBox(), {QUrl::fromLocalFile(folder)}) && window.searchText() == QLatin1Char('"') + folder + QStringLiteral("/\""), "a folder drop places its path and searches inside it");
    check(drop(window.searchBox(), {QUrl::fromLocalFile(path), QUrl::fromLocalFile(folder)}) && window.searchText() == QStringLiteral("filelist:") + expected + QLatin1Char(';') + QLatin1Char('"') + folder + QLatin1Char('"'), "multiple dropped items produce a native-shaped file-list search");
    const QString before = window.searchText();
    check(!drop(window.searchBox(), {QUrl(QStringLiteral("https://example.com/file"))}) && window.searchText() == before, "unsupported remote URLs do not replace the search");
    check(!drop(window.searchBox(), {QUrl::fromLocalFile(path)}, Qt::MoveAction) && window.searchText() == before && QFile::exists(path), "move-only drags are rejected instead of signaling a file move");
    window.setQuery(QStringLiteral("keep")); window.searchBox()->setMaxLength(16);
    check(!drop(window.searchBox(), {QUrl::fromLocalFile(path)}) && window.searchText() == QLatin1String("keep"), "oversized paths cannot be silently truncated into a different query");
    window.searchBox()->setMaxLength(32767);
    window.splitView(Qt::Horizontal); QCoreApplication::processEvents(); auto *mirror = window.paneMirror(0);
    const QString previousPaneQuery = mirror ? mirror->query()->text() : QString();
    searches.clear();
    const bool mirrored = mirror && drop(mirror->query(), {QUrl::fromLocalFile(path)});
    if (!mirrored || window.hostPaneIndex() != 0 || window.searchText() != expected || !window.searchBox()->hasFocus())
        std::printf("inactive drop: accepted=%d host=%d query=%s focus=%d\n", mirrored, window.hostPaneIndex(), qPrintable(window.searchText()), window.searchBox()->hasFocus());
    check(mirrored && window.hostPaneIndex() == 0 && window.searchText() == expected && window.searchBox()->hasFocus(), "dropping onto an inactive pane's search bar activates that pane and places the path");
    check(searches.size() == 1 && searches.first()[1].toString().contains(QStringLiteral("a &quot:quoted&quot:.txt")), "an inactive-pane drop starts only the final search, without first running its old query");
    QTest::keyClick(window.searchBox(), Qt::Key_Z, Qt::ControlModifier);
    check(window.searchText() == previousPaneQuery, "undo of an inactive-pane drop restores that pane's original search");
    QTest::keyClick(window.searchBox(), Qt::Key_Y, Qt::ControlModifier);
    check(window.searchText() == expected, "redo restores the path in the newly active pane");
    window.setQuery(QStringLiteral("file:"));
    QSignalSpy finished(window.model(), &ResultModel::searchFinished); window.runSearch();
    check(finished.wait(10000) && window.model()->rowCount() > 0, "a real file row is available for source-column checks");
    if (window.model()->rowCount() == 0) return failures + 1;
    const auto *row = window.model()->waitForRow(0); if (!row) return failures + 1;
    const QString original = QFile::decodeName(row->path);
    const auto press = [&](int column) {
        const QPoint at = window.view()->visualRect(window.model()->index(0, column)).intersected(window.view()->viewport()->rect()).center();
        QTest::mousePress(window.view()->viewport(), Qt::LeftButton, Qt::NoModifier, at);
        std::unique_ptr<QMimeData> mime(window.model()->mimeData(window.view()->selectionModel()->selectedIndexes()));
        QTest::mouseRelease(window.view()->viewport(), Qt::LeftButton, Qt::NoModifier, at);
        return mime;
    };
    auto nameMime = press(ResultModel::Name);
    check(nameMime && !nameMime->hasFormat(QString::fromLatin1(ResultModel::SearchParentMime)), "Name-cell drags keep ordinary item-path behavior");
    auto pathMime = press(ResultModel::Path);
    check(pathMime && pathMime->data(QString::fromLatin1(ResultModel::SearchParentMime)) == "1" && pathMime->urls().first().toLocalFile() == original, "Path-cell drags carry parent-search metadata while keeping the actual item URL for file operations");
    if (pathMime) {
        QString parent = QFileInfo(original).absolutePath(); if (!parent.endsWith(QLatin1Char('/'))) parent += QLatin1Char('/'); parent.replace(QLatin1Char('"'), QStringLiteral("&quot:"));
        searches.clear();
        check(dropMime(window.searchBox(), pathMime.get()) && window.searchText() == QLatin1Char('"') + parent + QLatin1Char('"') && searches.size() == 1, "dropping the Path cell inserts and immediately filters by the parent folder");
    }
    return failures;
}
