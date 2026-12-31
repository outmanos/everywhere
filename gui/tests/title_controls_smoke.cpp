#include "mainwindow.h"
#include "titlebar.h"
#include <QApplication>
#include <QContextMenuEvent>
#include <QFile>
#include <QMenu>
#include <QProxyStyle>
#include <QSettings>
#include <QStyleFactory>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QTabBar>
#include <cstdio>
class IconProbe : public QProxyStyle {
public:
    IconProbe() : QProxyStyle(QStyleFactory::create(QStringLiteral("Fusion"))) {}
    mutable int titleIcons = 0;
    QIcon standardIcon(StandardPixmap pixmap, const QStyleOption *option, const QWidget *widget) const override {
        if (pixmap == SP_TitleBarCloseButton || pixmap == SP_TitleBarMinButton || pixmap == SP_TitleBarMaxButton || pixmap == SP_TitleBarNormalButton) ++titleIcons;
        return QProxyStyle::standardIcon(pixmap, option, widget);
    }
};
int main(int argc, char **argv) {
    QApplication app(argc, argv); app.setProperty("isolatedGuiTest", true); QTemporaryDir state;
    app.setOrganizationName("TitleControlsSmoke"); app.setApplicationName("Disposable"); QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, state.path());
    MainWindow window(QStringLiteral("/run/everywhere/everywhere.sock")); window.show(); QTest::qWait(30);
    QStringList tabActions;
    auto capture = [](QMenu *menu) { QStringList actions; if (menu) for (auto *action : menu->actions()) actions << action->text(); return actions; };
    auto *tabs = window.findChild<QTabBar *>();
    if (!tabs) return 1;
    QTimer::singleShot(0, &window, [&] { auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget()); tabActions = capture(menu); if (menu) menu->close(); });
    const QPoint tabPoint = tabs->tabRect(tabs->currentIndex()).center();
    QContextMenuEvent tabEvent(QContextMenuEvent::Mouse, tabPoint, tabs->mapToGlobal(tabPoint));
    QApplication::sendEvent(tabs, &tabEvent);
    if (tabActions.isEmpty()) return 1;
    for (bool integrated : {false, true, false}) {
        Options options = Options::load(); options.menuBarInTitleBar = integrated; window.applyOptions(options); QTest::qWait(30);
        auto *bar = window.titleBar();
        if (window.windowFlags().testFlag(Qt::FramelessWindowHint) != integrated) return 1;
        if (integrated && qEnvironmentVariable("XDG_CURRENT_DESKTOP").contains(QStringLiteral("KDE")) && QFile::exists(QCoreApplication::applicationDirPath() + QStringLiteral("/../gui/native-decoration/libeverywhere-native-title.so"))) {
            if (!bar->closeButton() || !bar->closeButton()->property("nativeDecorationControl").toBool() ||
                bar->closeButton()->mapTo(bar, QPoint()).y() < 2 || !bar->hasThemedFrame()) return 1;
            auto *frame = window.findChild<QWidget *>(QStringLiteral("nativeFrameOverlay"));
            if (!frame || !frame->isVisible() || frame->geometry() != window.rect()) return 1;
            auto *maximize = bar->maximizeButton();
            maximize->click(); QTest::qWait(20);
            if (!window.isMaximized() || frame->isVisible()) return 1;
            auto centered = [bar] {
                auto *close = bar->closeButton();
                if (!close) return false;
                const int y = close->mapTo(bar, QPoint()).y();
                return qAbs(2 * y + close->height() - bar->height()) <= 2;
            };
            if (!centered()) return 1;
            // Recreating the controls while already maximized must keep the inset too.
            bar->setTheme(bar->theme());
            QTest::qWait(20);
            frame = window.findChild<QWidget *>(QStringLiteral("nativeFrameOverlay"));
            maximize = bar->maximizeButton();
            if (!frame || frame->isVisible() || !maximize || !centered()) return 1;
            for (auto *control : bar->findChildren<QAbstractButton *>())
                if (control->parentWidget() == maximize && control->property("nativeDecorationControl").toBool() && maximize->size() != control->sizeHint()) return 1;
            maximize->click(); QTest::qWait(20);
            if (window.isMaximized() || !frame->isVisible()) return 1;
        }
        if (!integrated && window.findChild<QWidget *>(QStringLiteral("nativeFrameOverlay"))) return 1;
        for (QPoint point : {QPoint(bar->width() / 2, bar->height() / 2), bar->actionGeometry(bar->actions().first()).center()}) {
            bool found = false;
            QTimer::singleShot(0, &window, [&] {
                auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
                if (!menu) return;
                found = capture(menu) == tabActions;
                menu->close();
            });
            QContextMenuEvent event(QContextMenuEvent::Mouse, point, bar->mapToGlobal(point));
            QApplication::sendEvent(bar, &event);
            if (!found) return 1;
        }
    }
    for (int pass = 0; pass < 2; ++pass) {
        auto *style = new IconProbe; app.setStyle(style);
        TitleTheme theme;
        QWidget parent;
        for (auto kind : {TitleButton::Minimize, TitleButton::Maximize, TitleButton::Restore, TitleButton::Close}) {
            TitleButton button(kind, &theme, &parent); button.resize(button.sizeHint()); button.grab();
        }
        if (style->titleIcons < 4) return 1;
    }
    std::puts("ok: native frame toggles, both menu bar areas match the tab header context menu, and integrated KDE controls use the installed theme and Qt fallback icons follow the current style");
}
