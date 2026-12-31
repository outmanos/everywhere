#include "mainwindow.h"
#include "menustatus.h"
#include "optionsdialog.h"
#include <QApplication>
#include <QMenu>
#include <QMenuBar>
#include <QMouseEvent>
#include <QStatusBar>
#include <QTableView>
#include <QEventLoop>
#include <QTimer>
#include <QFile>
#include <QSettings>
#include <QTemporaryDir>
#include <QDir>
#include <QLocale>
#include <cstdio>
int main(int argc, char **argv) {
    QApplication app(argc, argv); app.setProperty("isolatedGuiTest", true); QLocale::setDefault(QLocale::c());
    QTemporaryDir state; app.setOrganizationName("StatusSmoke"); app.setApplicationName("Disposable");
    QSettings::setDefaultFormat(QSettings::IniFormat); QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, state.path());
    int failures = 0;
    auto check = [&](bool ok, const char *message) { std::printf("%s: %s\n", ok ? "ok" : "FAIL", message); failures += !ok; };
    const Options defaults;
    QSettings settings; settings.beginGroup("options"); settings.setValue("statusSelectionFormat", "$x of $o items selected$z?{, $z}"); settings.setValue("statusItemFormat", "$f  -  $s  -  $m");
    const Options migrated = Options::load();
    check(migrated.statusSelectionFormat == defaults.statusSelectionFormat && migrated.statusItemFormat == defaults.statusItemFormat, "legacy default status templates migrate to native count/selection layouts");
    settings.setValue("statusItemFormat", "custom $n"); settings.setValue("menuHelpInStatusBar", false);
    check(Options::load().statusItemFormat == QLatin1String("custom $n") && !Options::load().menuHelpInStatusBar, "custom templates and the menu-help preference remain intact");
    settings.endGroup(); settings.clear(); defaults.save();
    const QString captures = qEnvironmentVariable("EVERYWHERE_GUI_CAPTURE_DIR");
    MainWindow window(QStringLiteral("/run/everywhere/everywhere.sock")); window.show();
    bool described = true; int actions = 0;
    std::function<void(QMenu *)> inspect = [&](QMenu *menu) { for (auto *action : menu->actions()) if (!action->isSeparator()) { ++actions; described &= !action->statusTip().isEmpty(); if (action->statusTip().startsWith("Use the ") && action->statusTip().endsWith(" command.")) std::printf("unmapped: %s\n", qPrintable(action->text())); if (action->menu()) inspect(action->menu()); } };
    for (auto *action : window.menuBar()->actions()) if (action->menu()) inspect(action->menu());
    check(described && actions > 100, "all persistent menu actions have status descriptions");
    const QString efu = state.path() + QStringLiteral("/fixture.efu"); QFile file(efu); if (!file.open(QIODevice::WriteOnly)) return 2;
    file.write("Filename,Size,Date Modified,Attributes\n/tmp/everywhere-status-fixture/status-folder,0,134390000000000000,16\n/tmp/everywhere-status-fixture/status-file.txt,1234,134390000000000000,32\n"); file.close();
    QEventLoop loaded; auto changed = QObject::connect(window.model(), &ResultModel::fileListChanged, &loaded, &QEventLoop::quit);
    QTimer::singleShot(10000, &loaded, &QEventLoop::quit); window.openFileList(efu); loaded.exec(); QObject::disconnect(changed);
    QString error; const bool ok = window.model()->searchAndWait(QString(), ev::Fresh, ev::SortName, &error);
    check(ok && window.model()->rowCount() == 2, "isolated file list supplies exactly two explicit results");
    int fileRow = -1, folderRow = -1;
    for (int row = 0; row < window.model()->rowCount(); ++row) if (auto *entry = window.model()->waitForRow(row)) { if (entry->isDir()) folderRow = row; else fileRow = row; }
    check(fileRow >= 0 && folderRow >= 0, "file and folder fixtures are available");
    window.view()->clearSelection(); QCoreApplication::processEvents(); check(window.statusText() == QLatin1String("2 items"), "no selection shows the result count");
    if (fileRow >= 0) window.selectOnly(fileRow);
    check(window.statusText() == QLatin1String("2 items   |   Size: 1.20 KB   |   Path: /tmp/everywhere-status-fixture"), "selected file matches the native count, size and parent-path format");
    if (!captures.isEmpty()) { QDir().mkpath(captures); window.grab().save(captures + QStringLiteral("/selected-file.png")); }
    if (folderRow >= 0) window.selectOnly(folderRow);
    check(window.statusText() == QLatin1String("2 items   |   Size: 0 bytes   |   Path: /tmp/everywhere-status-fixture"), "selected folder uses its size instead of the redundant full item path");
    if (!captures.isEmpty()) window.grab().save(captures + QStringLiteral("/selected-folder.png"));
    check(!window.searchInAction()->icon().isNull() && window.searchInAction()->isIconVisibleInMenu(), "File Search in Everywhere has the packaged application icon");
    if (!captures.isEmpty()) {
        QDir().mkpath(captures); auto *fileMenu = window.menuBar()->actions().first()->menu(); fileMenu->popup(window.mapToGlobal(QPoint(10, 20))); QCoreApplication::processEvents(); fileMenu->grab().save(captures + QStringLiteral("/file-search-icon.png")); fileMenu->close(); QCoreApplication::processEvents();
        OptionsDialog options(window.options(), QStringLiteral("/run/everywhere/everywhere.sock")); options.show(); QCoreApplication::processEvents(); options.grab().save(captures + QStringLiteral("/options-defaults-placement.png")); options.reject();
    }
    window.view()->selectAll(); check(window.statusText() == QLatin1String("2 items   |   2 items selected"), "multiple selection retains the total count and selected count");
    if (!captures.isEmpty()) window.grab().save(captures + QStringLiteral("/selected-multiple.png"));
    auto hoverFilter = [&](bool enabled, bool disabled = false) {
        bool shown = false;
        QTimer::singleShot(0, &window, [&] {
            auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget()); if (!menu) return;
            for (auto *action : menu->actions()) if (QString(action->text()).remove('&').startsWith("Add to Filters")) {
                if (disabled) {
                    action->setEnabled(false); const QPoint point = menu->actionGeometry(action).center();
                    QMouseEvent hover(QEvent::MouseMove, QPointF(point), QPointF(menu->mapToGlobal(point)), Qt::NoButton, Qt::NoButton, Qt::NoModifier); QApplication::sendEvent(menu, &hover);
                } else menu->setActiveAction(action);
                QCoreApplication::processEvents();
                shown = !action->statusTip().isEmpty() && (enabled ? window.statusBar()->currentMessage() == action->statusTip() : window.statusBar()->currentMessage().isEmpty());
                const QString captures = qEnvironmentVariable("EVERYWHERE_GUI_CAPTURE_DIR"); if (enabled && !captures.isEmpty()) { QDir().mkpath(captures); window.grab().save(captures + (disabled ? QStringLiteral("/filter-hover-disabled.png") : QStringLiteral("/filter-hover.png"))); }
            }
            menu->close();
        });
        window.filterMenuAt(window.mapToGlobal(QPoint(20, 20))); QCoreApplication::processEvents(); check(shown, enabled ? "actual filter-menu hover displays its description in the status bar" : "disabled menu-help preference suppresses the hover description");
        check(window.statusBar()->currentMessage().isEmpty() && window.statusText() == QLatin1String("2 items   |   2 items selected"), "menu dismissal restores selection status");
    };
    hoverFilter(true); hoverFilter(true, true); Options quiet = window.options(); quiet.menuHelpInStatusBar = false; window.applyOptions(quiet); hoverFilter(false);
    QFile ini(state.path() + QStringLiteral("/Everything.ini")); if (!ini.open(QIODevice::WriteOnly)) return 2; ini.write("[Everything]\nwindow_wide=800\nstatusbar_menu_help=0\nstatusbar_format=\nstatusbar_selection_format=\nstatusbar_selected_item_format=\n"); ini.close();
    Options custom = defaults; custom.statusFormat = QStringLiteral("custom"); custom.statusSelectionFormat = QStringLiteral("custom"); custom.statusItemFormat = QStringLiteral("custom");
    const auto plan = Importer::plan({ini.fileName()}, {}, custom, window.commands());
    check(!plan.options.menuHelpInStatusBar && plan.options.statusFormat == defaults.statusFormat && plan.options.statusItemFormat == defaults.statusItemFormat && plan.options.statusSelectionFormat == defaults.statusSelectionFormat, "native empty format defaults and menu-help preference import correctly");
    return failures;
}
