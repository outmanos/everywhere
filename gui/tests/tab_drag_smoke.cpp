#include "splitview.h"
#include "mainwindow.h"
#include <QApplication>
#include <QHBoxLayout>
#include <QMouseEvent>
#include <QSignalSpy>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>
#include <QToolButton>
#include <cstdio>
class DragProbe : public PaneTabBar {
public:
    int dragged = -1;
    QString draggedTitle;
protected:
    void startPaneDrag(int index) override { dragged = index; draggedTitle = tabText(index); }
};
static void moveMouse(QWidget *widget, const QPoint &point) {
    QMouseEvent move(QEvent::MouseMove, point, widget->mapToGlobal(point), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(widget, &move);
    QCoreApplication::processEvents();
}
int main(int argc, char **argv) {
    QApplication app(argc, argv); app.setProperty("isolatedGuiTest", true);
    QTemporaryDir settings; app.setOrganizationName("TabDragSmoke"); app.setApplicationName("Disposable");
    QSettings::setDefaultFormat(QSettings::IniFormat); QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    int failures = 0;
    auto check = [&](bool ok, const char *message) { std::printf("%s: %s\n", ok ? "ok" : "FAIL", message); failures += !ok; };
    QWidget container; auto *layout = new QHBoxLayout(&container); layout->setSpacing(2);
    auto *bar = new DragProbe; bar->setMovable(true); bar->setExpanding(true); bar->setTabsClosable(true); bar->setElideMode(Qt::ElideRight);
    for (const auto &title : {"A", "B", "C"}) bar->addTab(QString::fromLatin1(title));
    auto *plus = new QToolButton; plus->setText("+"); layout->addWidget(bar); layout->addWidget(plus); layout->addStretch(1);
    container.resize(1100, 100); container.show(); QCoreApplication::processEvents();
    QPalette labels = bar->palette(); labels.setColor(QPalette::WindowText, QColor(200, 0, 200)); labels.setColor(QPalette::ButtonText, QColor(200, 0, 200)); bar->setPalette(labels);
    const QImage image = bar->grab().toImage(); int textLeft = 224;
    for (int y = 0; y < image.height(); ++y) for (int x = 0; x < qMin(224, image.width()); ++x) {
        const QColor color = image.pixelColor(x, y);
        if (color.red() > 120 && color.blue() > 120 && color.green() < 60) textLeft = qMin(textLeft, x);
    }
    check(textLeft < 32, "rendered tab titles are left-aligned");
    bar->setStyleSheet(QStringLiteral("QTabBar::tab { color: rgb(200, 0, 200); background: white; }"));
    const QImage styled = bar->grab().toImage(); int styledLeft = 224;
    for (int y = 0; y < styled.height(); ++y) for (int x = 0; x < qMin(224, styled.width()); ++x) {
        const QColor color = styled.pixelColor(x, y);
        if (color.red() > 120 && color.blue() > 120 && color.green() < 60) styledLeft = qMin(styledLeft, x);
    }
    check(styledLeft < 32, "custom tab colors retain left-aligned titles");
    bar->setStyleSheet(QString());
    check(bar->tabRect(0).width() == 224 && bar->tabRect(2).width() == 224, "short tabs use E0's preferred width when space permits");
    check(plus->geometry().left() - bar->geometry().right() <= 4, "the plus button stays adjacent to the tabs");
    container.resize(500, 100); QCoreApplication::processEvents(); const int narrow = bar->tabRect(0).width();
    check(narrow >= 76 && narrow < 224, "tabs share constrained space before overflowing");
    container.resize(1100, 100); QCoreApplication::processEvents();
    check(bar->tabRect(0).width() > narrow, "tabs grow again as space becomes available");
    const QPoint from = bar->tabRect(0).center(), to = bar->tabRect(2).center();
    QTest::mousePress(bar, Qt::LeftButton, Qt::NoModifier, from);
    for (int step = 1; step <= 10; ++step) { moveMouse(bar, from + (to - from) * step / 10); QTest::qWait(15); }
    check(bar->tabText(2) == QLatin1String("A"), "real tab mouse movement reorders within the bar");
    moveMouse(bar, QPoint(bar->width() + 100, bar->height() + 100));
    check(bar->dragged == 2 && bar->draggedTitle == QLatin1String("A"), "detaching after reordering carries the originally pressed tab");
    QTest::mouseRelease(bar, Qt::LeftButton, Qt::NoModifier, QPoint(10, 10));
    bar->dragged = -1; moveMouse(bar, QPoint(bar->width() + 100, bar->height() + 100));
    check(bar->dragged == -1, "a completed drag cannot restart from a stale press");
    MirrorPane mirror(QStringLiteral("/run/everywhere/everywhere.sock"), 1);
    mirror.setTabs({QStringLiteral("first"), QStringLiteral("second")}, {}, 0); mirror.resize(700, 400); mirror.show(); QCoreApplication::processEvents();
    QSignalSpy activation(&mirror, &MirrorPane::activateRequested); auto *tabs = mirror.tabs();
    QTest::mousePress(tabs, Qt::LeftButton, Qt::NoModifier, tabs->tabRect(1).center());
    check(activation.isEmpty(), "pressing an inactive pane's tab does not swap out the drag source");
    QTest::mouseRelease(tabs, Qt::LeftButton, Qt::NoModifier, tabs->tabRect(1).center()); QCoreApplication::processEvents();
    check(activation.size() == 1 && activation.first().first().toInt() == 1, "an inactive tab activates after the completed release");
    MainWindow window(QStringLiteral("/run/everywhere/everywhere.sock")); window.show();
    window.setQuery(QStringLiteral("first")); window.newTab(); window.setQuery(QStringLiteral("second")); window.newTab(); window.setQuery(QStringLiteral("third"));
    PaneTabBar *active = nullptr; for (auto *candidate : window.findChildren<PaneTabBar *>()) if (candidate->isVisible() && candidate->count() == 3) active = candidate;
    check(active != nullptr, "the active pane has the shared tab bar");
    if (active) {
        active->moveTab(2, 0); window.setCurrentTab(1); check(window.searchText() == QLatin1String("first"), "reordering preserves the first tab's search identity");
        window.setCurrentTab(0); check(window.searchText() == QLatin1String("third"), "the moved tab retains its search identity");
    }
    return failures;
}
