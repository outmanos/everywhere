#include "optionsdialog.h"
#include <QApplication>
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSettings>
#include <QSignalSpy>
#include <QStackedWidget>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QTreeWidget>
#include <cstdio>
static int fail(int line) { std::fprintf(stderr, "failed at line %d\n", line); return 1; }
int main(int argc, char **argv) {
    QApplication app(argc, argv); app.setProperty("isolatedGuiTest", true); QTemporaryDir state;
    app.setOrganizationName("OptionsSearchSmoke"); app.setApplicationName("Disposable"); QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, state.path());
    Options original; original.save();
    OptionsDialog dialog(original, QStringLiteral("/tmp/options-search-unused.sock")); dialog.show(); QTest::qWait(20);
    auto *search = dialog.findChild<QLineEdit *>(QStringLiteral("optionsSearch"));
    auto *results = dialog.findChild<QListWidget *>(QStringLiteral("optionsSearchResults"));
    auto *note = dialog.findChild<QLabel *>(QStringLiteral("optionsSearchNote"));
    auto *stack = dialog.findChild<QStackedWidget *>();
    auto *buttons = dialog.findChild<QDialogButtonBox *>();
    if (!search || !results || !note || !stack || search->mapTo(&dialog, QPoint()).y() >= stack->mapTo(&dialog, QPoint()).y()) return fail(__LINE__);
    const QSize initialSize = dialog.size();
    QSignalSpy applied(&dialog, &OptionsDialog::applied);
    search->setFocus(); search->setText(QStringLiteral("TITLE BAR")); QTest::qWait(10);
    if (dialog.size() != initialSize) return fail(__LINE__);
    if (results->count() < 2 || note->text() != QStringLiteral("Matches in setting names")) return fail(__LINE__);
    for (int row = 0; row < results->count(); ++row) {
        const QString name = results->item(row)->text().section(QStringLiteral("  ("), 0, 0);
        if (!name.contains(QStringLiteral("title"), Qt::CaseInsensitive) || !name.contains(QStringLiteral("bar"), Qt::CaseInsensitive)) return fail(__LINE__);
    }
    auto *tree = dialog.findChild<QTreeWidget *>();
    QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier, tree->visualItemRect(tree->currentItem()).center());
    if (!stack->isVisible() || results->isVisible() || dialog.size() != initialSize) return fail(__LINE__);
    search->setFocus(); QTest::keyClick(search, Qt::Key_Down);
    if (!results->isVisible() || dialog.size() != initialSize) return fail(__LINE__);
    QTest::keyClick(search, Qt::Key_Return);
    if (!dialog.isVisible() || stack->currentIndex() != 1 || applied.count()) return fail(__LINE__);
    // A matching disabled dependency is still reachable on its page, without enabling it.
    for (int row = 0; row < results->count(); ++row) if (results->item(row)->text().startsWith(QStringLiteral("Show the window title"))) results->setCurrentRow(row);
    QTest::keyClick(search, Qt::Key_Return);
    QCheckBox *title = nullptr;
    for (auto *box : dialog.findChildren<QCheckBox *>()) if (box->text().contains(QStringLiteral("Show the window title"))) title = box;
    if (!title || !title->isVisible() || title->isEnabled()) return fail(__LINE__);
    search->setText(QStringLiteral("wildcard expression"));
    if (!results->count() || note->text() != QStringLiteral("Matches in descriptions")) return fail(__LINE__);
    QTest::keyClick(search, Qt::Key_Down);
    QTest::keyClick(results, Qt::Key_Return);
    if (stack->currentIndex() != 2 || !dialog.isVisible() || applied.count()) return fail(__LINE__);
    search->setText(QStringLiteral("uiScalePercent"));
    if (results->count() != 1) return fail(__LINE__);
    QTest::keyClick(search, Qt::Key_Return);
    if (stack->currentIndex() != 24) return fail(__LINE__);
    bool advancedSelected = false;
    for (auto *table : dialog.findChildren<QTableWidget *>())
        if (table->isVisible() && table->currentRow() >= 0 && table->item(table->currentRow(), 0)->text() == QStringLiteral("options/uiScalePercent")) advancedSelected = true;
    if (!advancedSelected) return fail(__LINE__);
    search->setText(QStringLiteral("no-setting-matches-this-92847"));
    if (results->count() || note->text() != QStringLiteral("No matching settings")) return fail(__LINE__);
    QTest::keyClick(search, Qt::Key_Return);
    if (!dialog.isVisible() || applied.count()) return fail(__LINE__);
    QTest::keyClick(search, Qt::Key_Escape); QTest::qWait(10);
    if (!search->text().isEmpty() || results->isVisible() || note->isVisible() || buttons->button(QDialogButtonBox::Apply)->isEnabled() || dialog.options() != original) return fail(__LINE__);
    QApplication::setActiveWindow(&dialog); buttons->button(QDialogButtonBox::Cancel)->setFocus(); QTest::keyClick(&dialog, Qt::Key_F, Qt::ControlModifier);
    if (!search->hasFocus()) return fail(__LINE__);
    search->setText(QStringLiteral("menu bar")); QTest::qWait(10);
    std::puts("ok: settings search names before descriptions, reaches disabled controls and Advanced keys, handles keyboard/no results, never applies or dirties settings");
}
