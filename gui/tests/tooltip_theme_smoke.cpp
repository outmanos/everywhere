#include "tooltips.h"
#include <QApplication>
#include <QLabel>
#include <QPointer>
#include <QHelpEvent>
#include <QToolTip>
#include <QTest>
#include <cstdio>
int main(int argc, char **argv) {
    QApplication app(argc, argv); int failures = 0;
    auto check = [&](bool ok, const char *message) { std::printf("%s: %s\n", ok ? "ok" : "FAIL", message); failures += !ok; };
    QPalette system = app.palette(); system.setColor(QPalette::ToolTipBase, QColor("#fffade")); QApplication::setPalette(system);
    QLabel widget(QStringLiteral("theme fixture")); widget.resize(200, 80);
    QPalette application = widget.palette(); application.setColor(QPalette::Window, QColor("#123456")); widget.setPalette(application);
    Tooltips::set(&widget, QStringLiteral("Theme help"), QStringLiteral("options/theme-fixture"), 1); widget.show(); QCoreApplication::processEvents();
    auto hover = [&]() -> QLabel * {
        QHelpEvent event(QEvent::ToolTip, QPoint(10, 10), widget.mapToGlobal(QPoint(10, 10))); QApplication::sendEvent(&widget, &event); QTest::qWait(60);
        for (auto *window : QApplication::topLevelWidgets()) if (window->windowType() == Qt::ToolTip && window->isVisible()) return qobject_cast<QLabel *>(window);
        return nullptr;
    };
    Tooltips::Preferences preferences; preferences.theme = 2; preferences.initial = 1; preferences.backgroundColor = "#abcdef"; preferences.backgroundDarkColor = "#fedcba";
    Tooltips::configure(preferences); QPointer<QLabel> tip = hover();
    check(tip && tip->palette().color(QPalette::ToolTipBase) == QColor("#fffade") && tip->styleSheet().isEmpty(), "System mode uses the system tooltip palette independently of the widget theme");
    system.setColor(QPalette::ToolTipBase, QColor("#334455")); QApplication::setPalette(system); QCoreApplication::processEvents();
    check(!tip || !tip->isVisible(), "a system-palette change dismisses stale tooltip rendering");
    tip = hover(); check(tip && tip->palette().color(QPalette::ToolTipBase) == QColor("#334455"), "System mode follows live palette changes");
    preferences.theme = 1; preferences.backgroundColor.clear(); preferences.backgroundDarkColor.clear(); Tooltips::configure(preferences); tip = hover();
    check(tip && tip->palette().color(QPalette::ToolTipBase) == QColor("#123456"), "Application mode follows the owning window palette rather than the system palette");
    preferences.theme = 0; preferences.backgroundColor = "#abcdef"; preferences.backgroundDarkColor = "#fedcba"; Tooltips::configure(preferences); tip = hover();
    check(tip && tip->styleSheet().contains(QStringLiteral("#fedcba")), "custom dark tooltip colors follow a forced dark window theme");
    Tooltips::dismiss(&widget); return failures;
}
