#include "menuhints.h"
#include "menustatus.h"
#include <QAction>
#include <QMenu>
#include <QMenuBar>

namespace {
QString caption(QAction *action) { return action->text().section(QLatin1Char('\t'), 0, 0).remove(QLatin1Char('&')); }
// What a command does, by the menu it is in: entries that are names (volumes, lists, searches) here, commands as everywhere.
QString description(const QString &path, const QString &name) {
    if (path.endsWith(QLatin1String("/Rescan")) && name != QLatin1String("Rescan All")) return QStringLiteral("Rescan the volume %1.").arg(name);
    if (path.endsWith(QLatin1String("/Recent File Lists")) && !name.startsWith(QLatin1String("Clear"))) return QStringLiteral("Open the file list %1.").arg(name);
    if (path.contains(QLatin1String("Recently Closed")) && !name.startsWith(QLatin1String("Reopen All"))) return QStringLiteral("Restore %1.").arg(name);
    return MenuStatus::description(name, path.section(QLatin1Char('/'), -1));
}
void refresh(QMenu *menu, const QString &path) {
    for (QAction *action : menu->actions()) {
        if (action->isSeparator()) continue;
        const QString name = caption(action);
        if (name.isEmpty() || name == QLatin1String("(Empty)") || name == QLatin1String("(None)")) continue;
        action->setStatusTip(description(path, name));
        if (QMenu *child = action->menu()) {
            const QString childPath = path + QLatin1Char('/') + name;
            refresh(child, childPath);
            if (!child->property("menuHintsInstalled").toBool()) {
                child->setProperty("menuHintsInstalled", true);
                QObject::connect(child, &QMenu::aboutToShow, child, [child, childPath] { refresh(child, childPath); });
            }
        }
    }
}
}
void installMenuHints(QMenuBar *bar) {
    for (QAction *action : bar->actions()) if (QMenu *menu = action->menu()) {
        const QString name = caption(action);
        action->setStatusTip(QStringLiteral("Choose %1 commands.").arg(name.toLower()));
        refresh(menu, name);
        if (!menu->property("menuHintsInstalled").toBool()) {
            menu->setProperty("menuHintsInstalled", true);
            QObject::connect(menu, &QMenu::aboutToShow, menu, [menu, name] { refresh(menu, name); });
        }
    }
}
