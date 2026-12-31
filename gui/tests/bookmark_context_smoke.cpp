#include "bookmarksdialog.h"
#include "mainwindow.h"
#include <QApplication>
#include <QClipboard>
#include <QMenu>
#include <QKeyEvent>
#include <QSettings>
#include <QTemporaryDir>
#include <QTimer>
#include <QDir>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <cstdio>
int main(int argc, char **argv) {
    QApplication app(argc, argv); app.setProperty("isolatedGuiTest", true);
    QTemporaryDir state; app.setOrganizationName("BookmarkContextSmoke"); app.setApplicationName("Disposable");
    QSettings::setDefaultFormat(QSettings::IniFormat); QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, state.path());
    int failures = 0;
    auto check = [&](bool ok, const char *message) { std::printf("%s: %s\n", ok ? "ok" : "FAIL", message); failures += !ok; };
    Bookmark folder; folder.name = QStringLiteral("Work"); folder.kind = 1; folder.icon = QStringLiteral("folder");
    Bookmark a; a.name = QStringLiteral("Zebra"); a.state.query = QStringLiteral("ext:rs");
    Bookmark b; b.name = QStringLiteral("Alpha"); b.folder = QStringLiteral("Work"); b.state.query = QStringLiteral("ext:cpp");
    Bookmark separator; separator.kind = 2; separator.name = QStringLiteral("(Separator)"); separator.folder = QStringLiteral("Work");
    const QList<Bookmark> original{folder, a, b, separator}; saveBookmarks(original);
    BookmarksDialog dialog(original); dialog.setEditor([](Bookmark *entry) { entry->name = QStringLiteral("Created"); entry->state.query = QStringLiteral("ext:txt"); return true; });
    int opened = 0; dialog.setOpener([&](const QList<Bookmark> &list) { opened += list.size(); });
    QApplication::clipboard()->clear();
    auto select = [&](BookmarksDialog &d, const QString &path) {
        for (QTreeWidgetItemIterator it(d.folderTree()); *it; ++it)
            if ((*it)->data(0, Qt::UserRole).toString() == path) { d.folderTree()->setCurrentItem(*it); return true; }
        return false;
    };
    auto action = [&](BookmarksDialog &d, int index, bool inspect = false, bool rows = false, bool blank = false) {
        QTimer::singleShot(0, &d, [&d, index, inspect, rows, blank, &check] {
            auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
            if (!menu) { check(false, "folder context opens"); return; }
            const auto actions = menu->actions();
            if (inspect) {
                const QString captures = qEnvironmentVariable("EVERYWHERE_GUI_CAPTURE_DIR");
                if (!captures.isEmpty()) { QDir().mkpath(captures); menu->grab().save(captures + (rows ? (blank ? QStringLiteral("/list-blank-menu.png") : QStringLiteral("/list-row-menu.png")) : QStringLiteral("/folder-root-menu.png"))); d.grab().save(captures + QStringLiteral("/organizer.png")); }
                QStringList captions; for (auto *a : actions) captions << (a->isSeparator() ? QStringLiteral("-") : a->text());
                if (rows) {
                    const QStringList expected = blank ? QStringList({"&Paste", "-", "New &Bookmark...", "New &Folder...", "New &Separator"}) : QStringList({"&Edit...", "-", "&Open", "Open in a Ne&w Tab", "Open in a &New Window", "&Append to Search", "-", "Mo&ve Up", "&Move Down", "-", "Cu&t", "&Copy", "&Paste", "-", "&Delete", "&Rename", "-", "New &Bookmark...", "New &Folder...", "New &Separator"});
                    check(captions == expected, "list row/blank menus retain native order, separators and access letters");
                } else {
                    check(captions == QStringList({"Coll&apse", "Open A&ll Bookmarks", "-", "Cu&t", "&Copy", "&Paste", "-", "&Delete", "&Rename", "Sort by &Name", "-", "New &Bookmark...", "New &Folder...", "New &Separator"}), "folder menu matches all native positions and access letters");
                    check(!actions[3]->isEnabled() && !actions[5]->isEnabled() && !actions[7]->isEnabled() && !actions[8]->isEnabled() && menu->defaultAction() == actions[0], "root action gates and default Collapse are retained");
                }
            }
            if (index < 0) { menu->close(); return; }
            menu->setActiveAction(actions[index]);
            QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier); QApplication::sendEvent(menu, &enter);
        });
        if (rows) d.listMenuAt(QPoint(20, 20), blank); else d.folderMenuAt(QPoint(20, 20)); QCoreApplication::processEvents(); QCoreApplication::processEvents();
    };
    action(dialog, -1, true);
    action(dialog, 0);
    QTimer::singleShot(0, &dialog, [&] { auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget()); check(menu && menu->actions().first()->text() == QLatin1String("Exp&and"), "collapsed folders retain the native Expand caption and Alt+A"); if (menu) menu->close(); });
    dialog.folderMenuAt(QPoint(20, 20)); action(dialog, 0);
    action(dialog, 1); check(opened == 2, "Open All includes searches and excludes folder/separator records");
    action(dialog, 4); action(dialog, 5); action(dialog, 5);
    int roots = 0; for (const Bookmark &entry : dialog.bookmarks()) roots += entry.kind == 1 && entry.folder.isEmpty() && (entry.name == QLatin1String("Bookmarks") || entry.name == QLatin1String("Bookmarks (2)"));
    check(dialog.bookmarks().size() == 14 && roots == 2, "root Copy/Paste preserves the tree and adds the native collision suffix");
    check(select(dialog, QStringLiteral("Work")), "original folder remains navigable");
    action(dialog, 3); check(dialog.bookmarks().size() == 11, "Cut immediately removes only the staged subtree");
    select(dialog, QString()); action(dialog, 5); check(dialog.bookmarks().size() == 14 && select(dialog, QStringLiteral("Work")), "Paste restores the cut subtree without duplicating descendants");
    bool icon = false; for (const Bookmark &entry : dialog.bookmarks()) icon |= entry.kind == 1 && entry.name == QLatin1String("Work") && entry.folder.isEmpty() && entry.icon == QLatin1String("folder");
    check(icon, "folder Cut/Paste preserves explicit folder metadata");
    dialog.folderTree()->currentItem()->setText(0, QStringLiteral("Renamed")); QCoreApplication::processEvents(); QCoreApplication::processEvents();
    check(select(dialog, QStringLiteral("Renamed")), "inline folder rename rebuilds the tree with the new path");
    action(dialog, 7); check(dialog.bookmarks().size() == 11 && !select(dialog, QStringLiteral("Renamed")), "Delete removes the selected subtree and keeps its copied siblings");
    select(dialog, QString()); action(dialog, 12);
    auto *created = dialog.folderTree()->currentItem(); created->setText(0, QStringLiteral("Empty")); QCoreApplication::processEvents(); QCoreApplication::processEvents();
    check(select(dialog, QStringLiteral("Empty")), "New Folder creates an inline-editable empty folder");
    action(dialog, 13); action(dialog, 11);
    bool child = false, sep = false;
    for (const Bookmark &entry : dialog.bookmarks()) { child |= entry.name == QLatin1String("Created") && entry.folder == QLatin1String("Empty"); sep |= entry.kind == 2 && entry.folder == QLatin1String("Empty"); }
    check(child && sep, "New Bookmark and New Separator use the selected folder");
    QStringList outsideBefore, outsideAfter;
    for (const Bookmark &entry : dialog.bookmarks()) if (entry.folder != QLatin1String("Empty")) outsideBefore << entry.folder + QLatin1Char('/') + entry.name;
    action(dialog, 9);
    QString previous; bool sorted = true;
    for (const Bookmark &entry : dialog.bookmarks()) {
        if (entry.folder != QLatin1String("Empty")) outsideAfter << entry.folder + QLatin1Char('/') + entry.name;
        else { sorted &= previous.isEmpty() || QString::localeAwareCompare(previous, entry.name) <= 0; previous = entry.name; }
    }
    check(sorted && outsideBefore == outsideAfter, "Sort by Name affects the selected folder and preserves other record order");
    dialog.reject(); check(loadBookmarks().size() == original.size(), "Cancel leaves saved bookmark records unchanged");
    BookmarksDialog rows(original); rows.setEditor([](Bookmark *) { return false; });
    QList<int> modes; rows.setRowOpener([&](const Bookmark &entry, int mode) { if (entry.name == QLatin1String("Zebra")) modes.append(mode); });
    rows.table()->setCurrentItem(rows.table()->topLevelItem(1)); rows.table()->topLevelItem(1)->setSelected(true);
    check(rows.table()->columnCount() == 4 && rows.table()->headerItem()->text(3) == QLatin1String("Key"), "organizer includes the measured fourth Key column");
    action(rows, -1, true, true); for (int index : {2, 3, 4, 5}) action(rows, index, false, true);
    check(modes == QList<int>({0, 1, 2, 3}), "Open, New Tab, New Window and Append routes retain the complete record");
    action(rows, 11, false, true); action(rows, 12, false, true);
    check(rows.bookmarks().size() == 5 && rows.bookmarks()[1].name == QLatin1String("Zebra") && rows.bookmarks()[2].name == QLatin1String("Zebra"), "row Paste inserts an exact duplicate after the selected row as E0 does");
    action(rows, 10, false, true); check(rows.bookmarks().size() == 4, "row Cut removes only the selected staged record");
    select(rows, QStringLiteral("Work")); action(rows, 5);
    check(rows.bookmarks().size() == 5 && rows.bookmarks().last().folder == QLatin1String("Work") && rows.bookmarks().last().name == QLatin1String("Zebra"), "folder Paste accepts copied search rows and rebases their folder");
    action(rows, -1, true, true, true); rows.reject();
    MainWindow window(QStringLiteral("/run/everywhere/everywhere.sock")); const int before = window.tabCount(); window.runCommand(QStringLiteral("Bookmarks/Organize Bookmarks..."));
    BookmarksDialog *owned = nullptr; for (auto *widget : QApplication::topLevelWidgets()) if (auto *candidate = qobject_cast<BookmarksDialog *>(widget)) if (candidate != &dialog && candidate->parentWidget() == &window) owned = candidate;
    check(owned != nullptr, "main window opens the organizer");
    if (owned) {
        action(*owned, 1); check(window.tabCount() == before + 2, "actual Open All creates one tab per local bookmark");
        owned->table()->setCurrentItem(owned->table()->topLevelItem(1)); owned->table()->topLevelItem(1)->setSelected(true);
        action(*owned, 2, false, true); check(window.query() == a.state.query, "actual row Open applies the bookmark");
        const int tabs = window.tabCount(); action(*owned, 3, false, true); check(window.tabCount() == tabs + 1 && window.query() == a.state.query, "actual row New Tab opens and applies the record");
        action(*owned, 5, false, true); check(window.query() == a.state.query + QLatin1Char(' ') + a.state.query, "actual Append to Search keeps existing search text");
        action(*owned, 4, false, true); MainWindow *other = nullptr;
        for (auto *widget : QApplication::topLevelWidgets()) if (auto *candidate = qobject_cast<MainWindow *>(widget)) if (candidate != &window) other = candidate;
        check(other && other->query() == a.state.query, "actual New Window applies the staged bookmark in another window"); if (other) other->close();
        owned->reject();
    }
    return failures;
}
