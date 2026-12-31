#include "menustatus.h"
#include "resultmodel.h"
#include <QAction>
#include <QApplication>
#include <QDialog>
#include <QMainWindow>
#include <QMap>
#include <QMenu>
#include <QMenuBar>
#include <QMouseEvent>
#include <QPointer>
#include <QStatusBar>
#include <QTimer>

namespace MenuStatus {
namespace {
QString plain(QString text) {
    text = text.section(QLatin1Char('\t'), 0, 0);
    text.replace(QStringLiteral("&&"), QString(QChar(0x1f)));
    text.remove(QLatin1Char('&')); text.replace(QChar(0x1f), QLatin1Char('&'));
    if (text.endsWith(QStringLiteral("..."))) text.chop(3);
    if (text.endsWith(QChar(0x2026))) text.chop(1);
    return text;
}
class Controller final : public QObject {
public:
    Controller(QMainWindow *window, std::function<bool()> enabled) : QObject(window), m_window(window), m_enabled(std::move(enabled)) {
        qApp->installEventFilter(this);
        for (auto *action : window->menuBar()->actions()) {
            if (action->statusTip().isEmpty()) action->setStatusTip(description(action->text()));
            if (auto *menu = action->menu()) prepare(menu);
        }
        connect(window->menuBar(), &QMenuBar::hovered, this, [this](QAction *action) { show(action); });
    }
protected:
    bool eventFilter(QObject *watched, QEvent *event) override {
        if (auto *menu = qobject_cast<QMenu *>(watched); menu && belongs(menu)) {
            if (event->type() == QEvent::Show) prepare(menu);
            else if (event->type() == QEvent::MouseMove) {
                // Disabled actions need help too; Qt does not consistently emit hovered for them.
                const QPointer<QMenu> popup(menu);
                const QPointer<QAction> action(menu->actionAt(static_cast<QMouseEvent *>(event)->position().toPoint()));
                QTimer::singleShot(0, this, [this, popup, action] { if (popup && popup->isVisible()) show(action); });
            }
        }
        return false;
    }
private:
    bool belongs(QObject *object) const {
        for (auto *parent = object; parent; parent = parent->parent()) {
            if (parent == m_window) return true;
            if (qobject_cast<QDialog *>(parent)) return false;
        }
        return false;
    }
    void show(QAction *action) {
        if (!m_window) return;
        if (!m_enabled() || !action || action->isSeparator()) m_window->statusBar()->clearMessage();
        else m_window->statusBar()->showMessage(action->statusTip());
    }
    void prepare(QMenu *menu) {
        for (auto *action : menu->actions()) {
            if (!action->isSeparator() && action->statusTip().isEmpty()) action->setStatusTip(description(action->text(), menu->title().isEmpty() ? menu->objectName() : menu->title()));
            if (auto *sub = action->menu()) prepare(sub);
        }
        if (menu->property("statusHelpConnected").toBool()) return;
        menu->setProperty("statusHelpConnected", true);
        connect(menu, &QMenu::hovered, this, [this](QAction *action) { show(action); });
        connect(menu, &QMenu::aboutToHide, this, [this] {
            QTimer::singleShot(0, this, [this] { if (m_window && !belongs(QApplication::activePopupWidget())) m_window->statusBar()->clearMessage(); });
        });
    }
    QPointer<QMainWindow> m_window;
    std::function<bool()> m_enabled;
};
}
QString description(const QString &caption, const QString &context) {
    const QString key = plain(caption), group = plain(context);
    if (key.isEmpty()) return {};
    if (group.contains(QStringLiteral("Filter"), Qt::CaseInsensitive) && key == QLatin1String("Edit")) return QStringLiteral("Change the active filter.");
    if (group.contains(QStringLiteral("searchEdit"), Qt::CaseInsensitive)) {
        if (key == QLatin1String("Undo")) return QStringLiteral("Undo the most recent search-text edit.");
        if (key == QLatin1String("Redo")) return QStringLiteral("Redo the most recently undone search-text edit.");
        if (key == QLatin1String("Cut")) return QStringLiteral("Cut the selected search text to the clipboard.");
        if (key == QLatin1String("Copy")) return QStringLiteral("Copy the selected search text to the clipboard.");
        if (key == QLatin1String("Paste")) return QStringLiteral("Insert clipboard text into the search field.");
        if (key == QLatin1String("Delete")) return QStringLiteral("Delete the selected search text.");
        if (key == QLatin1String("Select All")) return QStringLiteral("Select all text in the search field.");
    }
    for (int column = 0; column < ResultModel::ColumnCount; ++column) if (key == ResultModel::columnTitle(column)) {
        if (group.contains(QStringLiteral("Copy"), Qt::CaseInsensitive)) return QStringLiteral("Copy the %1 property of the selected results.").arg(key);
        if (group.contains(QStringLiteral("Column"), Qt::CaseInsensitive)) return QStringLiteral("Show or hide the %1 column.").arg(key);
        return QStringLiteral("Order results by %1.").arg(key);
    }
    static const QMap<QString, QString> hints = {
#include "menuhints.inc"
    };
    if (hints.contains(key)) return hints.value(key);
    if (group.contains(QStringLiteral("Open With"), Qt::CaseInsensitive)) return QStringLiteral("Open the selected items with %1.").arg(key);
    if (group.contains(QStringLiteral("Recent"), Qt::CaseInsensitive)) return QStringLiteral("Reopen this recent entry.");
    if (group.contains(QStringLiteral("Bookmark"), Qt::CaseInsensitive)) return QStringLiteral("Apply this saved bookmark.");
    if (group.contains(QStringLiteral("Filter"), Qt::CaseInsensitive)) return QStringLiteral("Apply the %1 filter.").arg(key);
    if (group.contains(QStringLiteral("Sort"), Qt::CaseInsensitive)) return QStringLiteral("Order results by %1.").arg(key);
    if (group.contains(QStringLiteral("Operator"), Qt::CaseInsensitive)) return QStringLiteral("Insert the %1 search operator.").arg(key);
    if (group.contains(QStringLiteral("Function"), Qt::CaseInsensitive)) return QStringLiteral("Insert the %1 search function.").arg(key);
    if (group.contains(QStringLiteral("Modifier"), Qt::CaseInsensitive)) return QStringLiteral("Insert the %1 search modifier.").arg(key);
    if (key.contains(QStringLiteral("Thumbnail"))) return QStringLiteral("Use this thumbnail display size.");
    return QStringLiteral("Use the %1 command.").arg(key);
}
void install(QMainWindow *window, std::function<bool()> enabled) { new Controller(window, std::move(enabled)); }
}
