#include "mainwindow.h"
#include "resultmodel.h"
#include <QApplication>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QProcess>
#include <QSettings>
#include <QTemporaryDir>
#include <cstdio>
static void refresh(MainWindow &window) {
    for (auto *action : window.menuBar()->actions()) if (QString(action->text()).remove('&') == QLatin1String("History")) action->menu()->aboutToShow();
}
int main(int argc, char **argv) {
    QApplication app(argc, argv); app.setProperty("isolatedGuiTest", true);
    QTemporaryDir temporary;
    app.setOrganizationName("RecentlyClosedSmoke"); app.setApplicationName("Disposable");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, argc == 3 ? QString::fromLocal8Bit(argv[2]) : temporary.path());
    const QString socket = QStringLiteral("/run/everywhere/everywhere.sock");
    if (argc == 3 && QByteArray(argv[1]) == "--seed") {
        Options options; options.runInBackground = false; options.restoreTabs = false; options.save();
        MainWindow seed(socket);
        seed.newTab(); seed.setQuery(QStringLiteral("closed-persistence-probe")); seed.sortBy(ResultModel::Size);
        seed.runCommand(QStringLiteral("Search/Match Case")); seed.closeTab(seed.currentTab());
        return 0;
    }
    int failures = 0;
    auto check = [&](bool ok, const char *text) { std::printf("%s: %s\n", ok ? "ok" : "FAIL", text); failures += !ok; };
    QProcess seed; seed.start(QCoreApplication::applicationFilePath(), {QStringLiteral("--seed"), temporary.path()});
    check(seed.waitForFinished(10000) && seed.exitCode() == 0, "a separate process records a closed tab");
    MainWindow first(socket); refresh(first);
    check(first.closedTabsMenu()->isEnabled() && first.closedTabsMenu()->actions().first()->text() == QLatin1String("closed-persistence-probe"), "closed tabs survive process exit and a new window");
    first.closedTabsMenu()->actions().first()->trigger();
    check(first.searchBox()->text() == QLatin1String("closed-persistence-probe") && first.sortColumn() == ResultModel::Size && (first.flagsInUse() & ev::MatchCase), "reopening restores the query, sort and matching options");
    MainWindow second(socket); refresh(second);
    check(!second.closedTabsMenu()->isEnabled(), "a reopened tab is removed from persisted history");
    first.newTab(); first.setQuery(QString()); first.closeTab(first.currentTab()); refresh(second);
    check(second.closedTabsMenu()->isEnabled() && second.closedTabsMenu()->actions().first()->text() == QLatin1String("(Empty)"), "empty closed tabs are remembered across existing windows");
    second.closedTabsMenu()->actions().first()->trigger();
    refresh(first); check(!first.closedTabsMenu()->isEnabled(), "consuming a recent tab refreshes other windows");
    for (int i = 0; i < 12; ++i) { first.newTab(); first.setQuery(QStringLiteral("recent-%1").arg(i)); first.closeTab(first.currentTab()); }
    refresh(second);
    check(second.closedTabsMenu()->actions().size() == 12 && second.closedTabsMenu()->actions().first()->text() == QLatin1String("recent-11"), "the ten newest closed tabs are retained in order");
    MainWindow empty(socket); empty.setQuery(QString()); empty.close();
    QSettings settings; settings.sync(); const int windows = settings.beginReadArray(QStringLiteral("closedWindows")); settings.setArrayIndex(0);
    check(windows > 0 && settings.value(QStringLiteral("tabs")).toStringList() == QStringList{QString()}, "a genuinely closed empty window is persisted"); settings.endArray();
    return failures;
}
