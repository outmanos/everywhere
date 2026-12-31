#include "omissionsdialog.h"
#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QLineEdit>
#include <QMenu>
#include <QTimer>
#include <QTreeWidget>
#include <cstdio>
int main(int argc, char **argv) {
    QApplication app(argc, argv);
    int failures = 0;
    auto check = [&](bool ok, const char *text) { std::printf("%s: %s\n", ok ? "ok" : "FAIL", text); failures += !ok; };
    QApplication::clipboard()->clear();
    OmissionsDialog dialog({{Omission::FolderPath, QStringLiteral("/tmp/example"), Omission::FilesAndFolders, 1, true},
                            {Omission::Filter, QStringLiteral("ext:tmp"), Omission::Files, 2, false}});
    auto *list = dialog.findChild<QTreeWidget *>(); const auto actions = list->actions();
    QStringList labels; for (auto *a : actions) labels << (a->isSeparator() ? QStringLiteral("-") : a->text());
    check(labels == QStringList({"&Edit...", "E&nable", "D&isable", "-", "Cu&t", "&Copy", "&Paste", "-", "Remo&ve", "-", "Add &Folder...", "A&dd File(s)...", "Add Fi&lter..."}), "all thirteen native rows and access letters match");
    check(!actions[0]->isEnabled() && !actions[4]->isEnabled() && !actions[6]->isEnabled(), "empty selection and clipboard gate actions");
    list->selectAll();
    check(!actions[0]->isEnabled() && actions[1]->isEnabled() && actions[2]->isEnabled() && actions[4]->isEnabled(), "mixed multi-selection gates edit and enable/disable");
    actions[5]->trigger();
    check(actions[6]->isEnabled() && dialog.omissions().size() == 2, "Copy enables Paste without modifying staged rules");
    actions[4]->trigger(); check(dialog.omissions().isEmpty(), "Cut removes only selected rules");
    actions[6]->trigger();
    const auto pasted = dialog.omissions(); bool folder = false, filter = false;
    for (const auto &o : pasted) { folder |= o.kind == Omission::FolderPath && o.disabled; filter |= o.kind == Omission::Filter && o.scope == Omission::Files && !o.disabled; }
    check(pasted.size() == 2 && folder && filter, "Paste preserves kinds, scope and disabled state");
    actions[6]->trigger(); check(dialog.omissions().size() == 2, "repeated Paste deduplicates rules");
    list->selectAll(); auto *search = dialog.findChild<QLineEdit *>(QStringLiteral("omissionSearch")); search->setText(QStringLiteral("ext:tmp"));
    check(list->selectedItems().size() == 1 && actions[0]->isEnabled(), "filtering clears hidden selection and updates action gates");
    actions[8]->trigger(); check(dialog.omissions().size() == 1 && dialog.omissions().first().kind == Omission::FolderPath, "Remove cannot delete a hidden rule");
    search->clear(); dialog.show(); QCoreApplication::processEvents();
    QTimer::singleShot(0, &dialog, [&] { auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget()); check(menu && menu->defaultAction() == actions[0], "actual context popup uses Edit as its native default"); if (menu) menu->close(); });
    list->customContextMenuRequested(QPoint(10, 10));
    return failures;
}
