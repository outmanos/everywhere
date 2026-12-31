#include "mainwindow.h"
#include "splitview.h"
#include <QApplication>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <cstdio>
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
using DragPoint = QPointF;
#else
using DragPoint = QPoint;
#endif
static PaneSlot *slotFor(MainWindow &window, int id) {
    for (auto *slot : window.findChildren<PaneSlot *>()) if (slot->paneId() == id) return slot;
    return nullptr;
}
static bool drop(QWidget *target, const QPoint &at, int pane, int tab, int tabs) {
    QMimeData mime; mime.setData(QString::fromLatin1(kTabMime), QByteArray::number(pane) + ',' + QByteArray::number(tab) + ',' + QByteArray::number(tabs));
    QDragEnterEvent enter(DragPoint(at), Qt::MoveAction, &mime, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(target, &enter);
    if (!enter.isAccepted()) return false;
    QDropEvent event(at, Qt::MoveAction, &mime, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(target, &event);
    QCoreApplication::processEvents(); return event.isAccepted();
}
static int tabs(MainWindow &window) { int count = 0; for (int i = 0; i < window.paneCount(); ++i) count += window.paneTabCount(i); return count; }
static void twoPanes(MainWindow &window) {
    window.resize(1300, 700); window.show(); window.setUpdateMode(2);
    window.setQuery(QStringLiteral("one")); window.newTab(); window.setQuery(QStringLiteral("two"));
    window.dropTab(0, window.paneIdAt(0), 1, static_cast<int>(DropZone::Right)); QCoreApplication::processEvents();
}
int main(int argc, char **argv) {
    QApplication app(argc, argv); app.setProperty("isolatedGuiTest", true); QTemporaryDir state;
    app.setOrganizationName("SplitDropSmoke"); app.setApplicationName("Disposable"); QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, state.path());
    Options options; options.splitColumns = 3; options.splitRows = 2; options.restoreTabs = false; options.save();
    int failures = 0;
    auto check = [&](bool ok, const char *text) { std::printf("%s: %s\n", ok ? "ok" : "FAIL", text); failures += !ok; };
    MainWindow first(QStringLiteral("/run/everywhere/everywhere.sock")); twoPanes(first);
    check(first.paneCount() == 2 && tabs(first) == 2, "two tabs occupy two vertical panes");
    auto *left = slotFor(first, first.paneIdAt(0)); const int source = first.paneIdAt(1);
    const QPoint side(left->width() - 2, left->height() / 2);
    check(left->zoneAt(side, source, 1) == DropZone::None, "a same-position move of a sole tab does not advertise a third column");
    check(!drop(left, side, source, 0, 1) && first.paneCount() == 2 && tabs(first) == 2, "the unavailable edge neither drops nor merges tabs");
    first.newTab(); first.setQuery(QStringLiteral("three"));
    check(left->zoneAt(side, source, 1) == DropZone::Right, "adding a third tab immediately enables the side edge using live tab counts");
    check(drop(left, side, source, 1, 2) && first.paneCount() == 3 && first.columnPaneCounts() == QList<int>({1, 1, 1}) && tabs(first) == 3 && first.searchText() == QLatin1String("three"), "the advertised third column actually receives the dragged third tab");
    first.newTab(); first.setQuery(QStringLiteral("four"));
    const int cappedSource = first.paneIdAt(first.hostPaneIndex());
    check(left->zoneAt(side, cappedSource, 2) == DropZone::None && !drop(left, side, cappedSource, 1, 2) && tabs(first) == 4 && first.paneCount() == 3, "a full column layout rejects edge drops without falling back to a merge");
    MainWindow second(QStringLiteral("/run/everywhere/everywhere.sock")); twoPanes(second);
    auto *target = slotFor(second, second.paneIdAt(0)); const int from = second.paneIdAt(1);
    check(target->zoneAt(QPoint(target->width() - 1, target->height() - 1), from, 1) == DropZone::Bottom, "bottom-corner targeting offers the valid horizontal row");
    auto *root = second.findChild<QSplitter *>(QStringLiteral("paneRoot"));
    const QPoint bottomCenter(root->handle(1)->geometry().center().x(), root->height() - 2);
    QSignalSpy routed(target, &PaneSlot::tabDropped);
    check(drop(root, bottomCenter, from, 0, 1), "the bottom-center divider accepts a tab instead of being a dead strip");
    check(!routed.isEmpty() && routed.first()[2].value<DropZone>() == DropZone::Bottom && second.columnPaneCounts() == QList<int>({2}) && tabs(second) == 2, "bottom-center preview and actual drop both produce a horizontal split");
    return failures;
}
