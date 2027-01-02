#include "sidebar.h"

#include <QAbstractItemView>
#include <QApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QMainWindow>
#include <QMouseEvent>
#include <QPainter>
#include <QStyledItemDelegate>
#include <QToolButton>

#include <algorithm>

namespace {
// A cross in the color of the text, on a rounded square under the mouse: the same under every style.
class CloseButton final : public QToolButton {
public:
    explicit CloseButton(QWidget *parent) : QToolButton(parent) {
        setObjectName(QStringLiteral("sidebarClose"));
        setAttribute(Qt::WA_Hover);
        setFocusPolicy(Qt::TabFocus);
        setFixedSize(24, 24);
    }

protected:
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        QColor ink = palette().color(QPalette::WindowText);
        if (underMouse() || isDown()) {
            QColor back = ink;
            back.setAlphaF(isDown() ? 0.28 : 0.18);
            painter.setPen(Qt::NoPen);
            painter.setBrush(back);
            painter.drawRoundedRect(QRectF(rect()).adjusted(1, 1, -1, -1), 4, 4);
        } else {
            ink.setAlphaF(0.75);
        }
        if (hasFocus()) {
            painter.setPen(palette().color(QPalette::Highlight));
            painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(QRectF(rect()).adjusted(1.5, 1.5, -1.5, -1.5), 4, 4);
        }
        painter.setPen(QPen(ink, 1.2, Qt::SolidLine, Qt::RoundCap));
        const QPointF middle = QRectF(rect()).center();
        painter.drawLine(middle - QPointF(4, 4), middle + QPointF(4, 4));
        painter.drawLine(middle - QPointF(4, -4), middle + QPointF(4, -4));
    }
};

class RoomyRows final : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override {
        const QSize size = QStyledItemDelegate::sizeHint(option, index);
        return {size.width(), qMax(size.height(), option.fontMetrics.height() + 6)};
    }
};
}  // namespace

Sidebar::Sidebar(const QString &name, QWidget *parent) : QDockWidget(parent) {
    setObjectName(name);
    setAllowedAreas(Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea);
    setFeatures(DockWidgetClosable);  // (Qt's own way to move one makes it a window meanwhile)
    auto *bar = new QWidget(this);
    bar->setObjectName(QStringLiteral("sidebarTitle"));
    m_title = new QLabel(bar);
    m_title->setTextFormat(Qt::PlainText);
    m_close = new CloseButton(bar);
    auto *row = new QHBoxLayout(bar);
    row->setContentsMargins(8, 2, 3, 2);
    row->setSpacing(4);
    row->addWidget(m_title, 1);
    row->addWidget(m_close);
    setTitleBarWidget(bar);
    bar->installEventFilter(this);
    connect(m_close, &QToolButton::clicked, this, &QWidget::hide);
}

bool Sidebar::eventFilter(QObject *watched, QEvent *event) {
    if (watched != titleBarWidget()) return QDockWidget::eventFilter(watched, event);
    const auto type = event->type();
    if (type == QEvent::MouseButtonPress || type == QEvent::MouseMove || type == QEvent::MouseButtonRelease) {
        const auto *mouse = static_cast<QMouseEvent *>(event);
        const QPoint at = mouse->globalPosition().toPoint();
        if (type == QEvent::MouseButtonPress && mouse->button() == Qt::LeftButton) {
            m_pressed = at;
            m_held = true;
            m_moving = false;
        } else if (type == QEvent::MouseMove && m_held) {
            m_moving = m_moving || (at - m_pressed).manhattanLength() >= QApplication::startDragDistance();
            if (m_moving) moveTo(at);
        } else if (type == QEvent::MouseButtonRelease) {
            m_held = m_moving = false;
        }
        return mouse->button() == Qt::LeftButton || type == QEvent::MouseMove;
    }
    return QDockWidget::eventFilter(watched, event);
}

// The side changes where the pointer passes the middle of what is between the sides, the order where it passes the
// middle of another sidebar.
void Sidebar::moveTo(const QPoint &global) {
    auto *window = qobject_cast<QMainWindow *>(parentWidget());
    if (!window || !window->centralWidget()) return;
    const QRect middle = window->centralWidget()->geometry();
    const QPoint at = window->mapFromGlobal(global);
    const Qt::DockWidgetArea side = at.x() < middle.center().x() ? Qt::LeftDockWidgetArea : Qt::RightDockWidgetArea;
    QList<QDockWidget *> others;
    for (QDockWidget *dock : window->findChildren<QDockWidget *>(Qt::FindDirectChildrenOnly))
        if (dock != this && dock->isVisible() && window->dockWidgetArea(dock) == side) others << dock;
    std::sort(others.begin(), others.end(), [](const QDockWidget *a, const QDockWidget *b) { return a->y() < b->y(); });
    const bool here = window->dockWidgetArea(this) == side;
    // Where it belongs among them: above the first one whose middle is below the pointer. Beside a taller one the pointer
    // must be where the sidebar itself would be then, or it would jump back and forth.
    qsizetype place = 0, now = 0;
    for (const QDockWidget *dock : std::as_const(others)) {
        if (here && dock->y() < y()) ++now;
        const int edge = !here ? dock->geometry().center().y() : dock->y() < y() ? dock->y() + qMin(height(), dock->height()) : dock->geometry().bottom() - qMin(height(), dock->height());
        if (at.y() > edge) ++place;
    }
    if (here && place == now) return;
    const int width = this->width();
    others.insert(place, this);
    for (QDockWidget *dock : std::as_const(others)) window->addDockWidget(side, dock, Qt::Vertical);
    if (!here) window->resizeDocks({this}, {width}, Qt::Horizontal);
}

void Sidebar::spaceRows(QAbstractItemView *list) { list->setItemDelegate(new RoomyRows(list)); }

void Sidebar::setTitle(const QString &title, const QString &close) {
    setWindowTitle(title);
    m_title->setText(title);
    m_close->setToolTip(close);
    m_close->setAccessibleName(close);
}
