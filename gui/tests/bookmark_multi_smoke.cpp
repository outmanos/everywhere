#include "bookmarksdialog.h"
#include <QApplication>
#include <QClipboard>
#include <QTreeWidget>
#include <QMenu>
#include <QTimer>
#include <QKeyEvent>
#include <QSettings>
#include <QTemporaryDir>
#include <cstdio>
int main(int argc, char **argv) {
    QApplication app(argc, argv); QTemporaryDir state; app.setOrganizationName("BookmarkMultiSmoke"); app.setApplicationName("Disposable");
    QSettings::setDefaultFormat(QSettings::IniFormat); QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, state.path());
    int failures = 0;
    auto check = [&](bool ok, const char *message) { std::printf("%s: %s\n", ok ? "ok" : "FAIL", message); failures += !ok; };
    auto select = [](BookmarksDialog &dialog, const QList<int> &rows) { dialog.table()->clearSelection(); if (rows.isEmpty()) return; dialog.table()->setCurrentItem(dialog.table()->topLevelItem(rows.last()), 0, QItemSelectionModel::NoUpdate); for (int row : rows) dialog.table()->topLevelItem(row)->setSelected(true); };
    auto action = [&](BookmarksDialog &dialog, int index, bool inspect = false, bool blank = false) {
        QTimer::singleShot(0, &dialog, [&dialog, index, inspect, &check] {
            auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget()); if (!menu) { check(false, "multi-selection menu opens"); return; }
            const auto actions = menu->actions();
            if (inspect) {
                QStringList labels; for (auto *entry : actions) labels << (entry->isSeparator() ? QStringLiteral("-") : entry->text());
                check(labels == QStringList({"&Edit...", "-", "&Open All Bookmarks", "-", "Mo&ve Up", "&Move Down", "-", "Cu&t", "&Copy", "&Paste", "-", "&Delete", "&Rename", "-", "New &Bookmark...", "New &Folder...", "New &Separator"}), "multi-selection uses the distinct measured native menu and Alt keys");
                check(!actions[0]->isEnabled() && !actions[12]->isEnabled() && actions[4]->isEnabled() && !actions[5]->isEnabled(), "Edit/Rename and lower movement boundary match native multi-selection gates");
            }
            if (index < 0) { menu->close(); return; }
            menu->setActiveAction(actions[index]); QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier); QApplication::sendEvent(menu, &enter);
        });
        dialog.listMenuAt(QPoint(20, 20), blank); QCoreApplication::processEvents(); QCoreApplication::processEvents();
    };
    QList<Bookmark> original;
    for (const QString &name : {QStringLiteral("A"), QStringLiteral("B"), QStringLiteral("C"), QStringLiteral("D")}) { Bookmark b; b.name = name; b.state.query = name; original.append(b); }
    original[2].modes[0] = 1; original[2].key = QStringLiteral("Ctrl+Alt+C");
    BookmarksDialog dialog(original); dialog.setEditor([](Bookmark *) { return false; });
    QList<Bookmark> opened; dialog.setOpener([&](const QList<Bookmark> &rows) { opened = rows; });
    auto names = [](const QList<Bookmark> &rows) { QStringList out; for (const Bookmark &b : rows) out << b.name; return out; };
    QApplication::clipboard()->clear(); select(dialog, {2, 3}); action(dialog, -1, true); action(dialog, 2);
    check(names(opened) == QStringList({"C", "D"}), "Open All receives the selected records in display order");
    action(dialog, 4); check(names(dialog.bookmarks()) == QStringList({"A", "C", "D", "B"}) && dialog.table()->selectedItems().size() == 2, "Move Up preserves the selected block and selection");
    action(dialog, 5); check(names(dialog.bookmarks()) == QStringList({"A", "B", "C", "D"}), "Move Down restores the selected block");
    dialog.table()->setCurrentItem(dialog.table()->topLevelItem(2), 0, QItemSelectionModel::NoUpdate);
    action(dialog, 8); action(dialog, 9);
    check(names(dialog.bookmarks()) == QStringList({"A", "B", "C", "D", "C", "D"}) && dialog.bookmarks()[4].modes[0] == 1 && dialog.bookmarks()[4].key == original[2].key && dialog.table()->selectedItems().size() == 2, "group Copy/Paste retains order, metadata and exact duplicate names");
    action(dialog, 7); check(dialog.bookmarks().size() == 4, "group Cut removes only selected records");
    select(dialog, {0, 1}); action(dialog, 9); check(dialog.bookmarks().size() == 6, "group Paste inserts after the last selected row");
    action(dialog, 11); check(names(dialog.bookmarks()) == names(original), "group Delete keeps unselected records unchanged");
    select(dialog, {1, 3}); action(dialog, 4); check(names(dialog.bookmarks()) == QStringList({"B", "A", "D", "C"}), "disjoint selected records each move one visible position");
    Bookmark folder; folder.name = QStringLiteral("F"); folder.kind = 1;
    Bookmark child; child.name = QStringLiteral("X"); child.folder = QStringLiteral("F");
    Bookmark nested; nested.name = QStringLiteral("N"); nested.folder = QStringLiteral("F"); nested.kind = 1;
    Bookmark deep; deep.name = QStringLiteral("Y"); deep.folder = QStringLiteral("F/N");
    Bookmark other; other.name = QStringLiteral("Z");
    BookmarksDialog mixed({folder, child, nested, deep, other}); select(mixed, {0, 4}); action(mixed, 8); action(mixed, 9);
    int rebased = 0; for (const Bookmark &b : mixed.bookmarks()) rebased += b.folder == QLatin1String("F (2)/N");
    check(mixed.bookmarks().size() == 10 && rebased == 1, "mixed folder/search Paste uniquely names copied folders and rebases all descendants");
    action(mixed, 11); check(mixed.bookmarks().size() == 5, "mixed group deletion removes pasted subtrees without touching originals");
    select(mixed, {0, 1, 4}); action(mixed, 7); check(mixed.bookmarks().isEmpty(), "overlapping folder/child selection is cut once with its descendants");
    action(mixed, 0, false, true); check(mixed.bookmarks().size() == 5, "blank-space Paste restores the mixed selection without duplicated descendants");
    BookmarksDialog noCurrent(original); int openedWithoutFocus = 0; noCurrent.setOpener([&](const QList<Bookmark> &rows) { openedWithoutFocus = rows.size(); });
    noCurrent.table()->setCurrentItem(nullptr, 0, QItemSelectionModel::NoUpdate); noCurrent.table()->selectAll(); action(noCurrent, 2);
    check(openedWithoutFocus == 4, "Select All without a current row opens the group safely");
    return failures;
}
