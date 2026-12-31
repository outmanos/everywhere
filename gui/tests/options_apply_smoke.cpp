#include "mainwindow.h"
#include "optionsdialog.h"
#include "titlebar.h"
#include <QApplication>
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QPointer>
#include <QLabel>
#include <QSpinBox>
#include <QMenu>
#include <QMenuBar>
#include <QPushButton>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>
#include <QWindow>
#include <cstdio>
class HideCounter : public QObject {
public:
    int count = 0;
    bool eventFilter(QObject *, QEvent *event) override {
        if (event->type() == QEvent::Hide) ++count;
        return false;
    }
};

int main(int argc, char **argv) {
    QApplication app(argc, argv); app.setProperty("isolatedGuiTest", true); QTemporaryDir state;
    app.setOrganizationName("OptionsApplySmoke"); app.setApplicationName("Disposable"); QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, state.path());
    Options options; if (argc > 1) { QSettings source(QString::fromLocal8Bit(argv[1]), QSettings::IniFormat); options = Options::loadFrom(source); } options.menuBarInTitleBar = true; options.save();
    Bookmark bookmark; bookmark.name = QStringLiteral("Disposable bookmark"); bookmark.state.query = QStringLiteral("test"); saveBookmarks({bookmark});
    MainWindow window(QStringLiteral("/run/everywhere/everywhere.sock")); window.show(); QTest::qWait(50);
    for (QAction *top : window.menuBar()->actions())
        if (top->text().contains(QStringLiteral("Bookmarks")) && top->menu())
            QMetaObject::invokeMethod(top->menu(), "aboutToShow", Qt::DirectConnection);
    window.runCommand(QStringLiteral("Tools/Options...")); QPointer<OptionsDialog> dialog = window.findChild<OptionsDialog *>(); if (!dialog) return 1;
    dialog->showPage(1); QTest::qWait(20);
    HideCounter hides;
    window.installEventFilter(&hides);
    dialog->installEventFilter(&hides);
    QCheckBox *title = nullptr, *showTitle = nullptr;
    for (auto *box : dialog->findChildren<QCheckBox *>()) {
        if (box->text().contains(QStringLiteral("Menu bar in the"))) title = box;
        if (box->text().contains(QStringLiteral("Show the window title"))) showTitle = box;
    }
    auto *buttons = dialog->findChild<QDialogButtonBox *>(); if (!title || !showTitle || !buttons) return 1;
    auto *apply = buttons->button(QDialogButtonBox::Apply);
    for (bool integrated : {false, true, false}) {
        title->setChecked(integrated);
        if (showTitle->isEnabled() != integrated || showTitle->mapTo(dialog, QPoint()).x() <= title->mapTo(dialog, QPoint()).x()) return 1;
        QTest::qWait(20);
        if (!apply->isEnabled()) return 1;
        apply->click(); QTest::qWait(50);
        if (!dialog || !dialog->isVisible() || window.titleBar()->integrated() != integrated ||
            Options::load().menuBarInTitleBar != integrated) return 1;
        std::printf("ok: real Options Apply keeps its dialog alive while title integration changes to %d\n", integrated); std::fflush(stdout);
    }
    for (int page : {0, 2, 3, 6, 11}) {
        dialog->showPage(page);
        QCheckBox *setting = nullptr;
        for (auto *box : dialog->findChildren<QCheckBox *>()) if (box->isVisible() && box->isEnabled()) { setting = box; break; }
        if (!setting) return 1;
        setting->toggle(); apply->click(); QTest::qWait(30);
        setting->toggle(); apply->click(); QTest::qWait(30);
        if (!dialog || !dialog->isVisible()) return 1;
    }
    std::puts("ok: Apply survives rebuilt bookmarks and changes across five other pages; title checkbox is nested and gated");
    dialog->showPage(1);
    QSpinBox *columns = nullptr, *rows = nullptr;
    for (auto *label : dialog->findChildren<QLabel *>()) {
        if (label->text() == QStringLiteral("Split view columns")) columns = qobject_cast<QSpinBox *>(label->buddy());
        if (label->text() == QStringLiteral("Split view rows")) rows = qobject_cast<QSpinBox *>(label->buddy());
    }
    if (!columns || !rows || columns->minimum() != 1 || columns->maximum() != 3 ||
        rows->minimum() != 1 || rows->maximum() != 2) return 1;
    columns->setValue(3);
    rows->setValue(2);
    window.setAlwaysOnTop(true);
    QTest::qWait(30);
    if (!dialog || !dialog->isVisible() || dialog->windowModality() != Qt::WindowModal ||
        dialog->windowHandle()->transientParent() != window.windowHandle() ||
        columns->value() != 3 || rows->value() != 2) return 1;
    window.setAlwaysOnTop(false);
    QTest::qWait(20);
    if (!apply->isEnabled()) return 1;
    apply->click();
    if (Options::load().splitColumns != 3 || Options::load().splitRows != 2) return 1;
    for (auto *button : dialog->findChildren<QPushButton *>())
        if (button->text() == QStringLiteral("&Restore Defaults")) button->click();
    if (columns->value() != Options().splitColumns || rows->value() != Options().splitRows ||
        !apply->isEnabled() || Options::load().splitColumns != 3) return 1;
    std::puts("ok: native split controls apply both limits and stage page defaults");
    if (qEnvironmentVariableIsSet("EVERYWHERE_EXPECT_MAPPED_OPTIONS")) {
        if (hides.count != 0) return 1;
        std::puts("ok: Apply and flag changes leave both Wayland windows mapped");
    }
    dialog->reject(); QTest::qWait(20);
    return 0;
}
