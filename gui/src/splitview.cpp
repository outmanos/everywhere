#include "splitview.h"
#include "i18n.h"
#include "behavior.h"
#include "resultmodel.h"
#include "resultsaccessible.h"
#include "spoken.h"
#include <QApplication>
#include <QCursor>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QCommonStyle>
#include <QSettings>
#include <QStandardPaths>
#include <QStyleOption>
#include <QElapsedTimer>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QProxyStyle>
#include <QStyleFactory>
#include <QStyleOptionTab>
#include <QTableView>
#include <QTimer>
#include <QVBoxLayout>
#include <QWindow>
#include <algorithm>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

const char *const kTabMime = "application/x-everywhere-tab";

#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
using DragPoint = QPointF;
#else
using DragPoint = QPoint;
#endif

namespace {
#ifdef Q_OS_WIN
constexpr int TabHeight = 30;  // the style draws the tab 2 units in at the top and almost none at the bottom: about 28 high, with the close button (24) 2 units inside
constexpr int TabInkShift = 1;  // ... so the button is a unit below the middle of the tab rect
#endif
class TabLabelStyle final : public QProxyStyle {
public:
    explicit TabLabelStyle(QStyle *base) : QProxyStyle(base) {}
    void drawItemText(QPainter *painter, const QRect &rect, int flags, const QPalette &palette,
                      bool enabled, const QString &text, QPalette::ColorRole role) const override {
        QProxyStyle::drawItemText(painter, rect, (flags & ~Qt::AlignHorizontal_Mask) | Qt::AlignLeft, palette, enabled, text, role);
    }
#ifdef Q_OS_WIN
    // Windows: taller tabs, and the close button near the right edge of its tab (a few pixels in, as the search box's buttons are, a little
    // less tight).
    QSize sizeFromContents(ContentsType type, const QStyleOption *option, const QSize &size, const QWidget *widget) const override {
        QSize result = QProxyStyle::sizeFromContents(type, option, size, widget);
        if (type == CT_TabBarTab) result.setHeight(TabHeight);
        return result;
    }
    QRect subElementRect(SubElement element, const QStyleOption *option, const QWidget *widget) const override {
        QRect rect = QProxyStyle::subElementRect(element, option, widget);
        // The close button: as far from the tab's edge as the new-tab button stands from the tab row.
        if (element == SE_TabBarTabRightButton && option) {
            rect.moveRight(option->rect.right() - 8);
            rect.moveTop(option->rect.y() + (option->rect.height() - rect.height()) / 2 + TabInkShift);
        }
        return rect;
    }
    void drawPrimitive(PrimitiveElement element, const QStyleOption *option, QPainter *painter, const QWidget *widget) const override {
#ifdef Q_OS_WIN
        // No line along the top of the tab strip; the tabs sit on the search box, and the selected tab's
        // own light border is the only line above it.
        if (element == PE_FrameTabBarBase) return;
#endif
        QProxyStyle::drawPrimitive(element, option, painter, widget);
    }
    int pixelMetric(PixelMetric metric, const QStyleOption *option, const QWidget *widget) const override {
        // No strip under the tabs: they sit on the search box.
        if (metric == PM_TabBarBaseHeight || metric == PM_TabBarBaseOverlap) return 0;
        return QProxyStyle::pixelMetric(metric, option, widget);
    }
#endif
};
}

#ifndef Q_OS_WIN
namespace {
// The red of the desktop's colors for closing and for what went wrong.
QColor closingRed() {
    static qint64 of = -1;
    static QColor red;
    if (of != QApplication::palette().cacheKey()) {
        of = QApplication::palette().cacheKey();
        red = QColor(218, 68, 83);  // Breeze's, in dark and in light
        const QSettings colors(QStandardPaths::locate(QStandardPaths::GenericConfigLocation, QStringLiteral("kdeglobals")), QSettings::IniFormat);
        const QStringList rgb = colors.value(QStringLiteral("Colors:Window/ForegroundNegative")).toStringList();
        if (rgb.size() >= 3) red = QColor(qBound(0, rgb[0].toInt(), 255), qBound(0, rgb[1].toInt(), 255), qBound(0, rgb[2].toInt(), 255));
    }
    return red;
}

// The close button of a tab. Breeze draws it half transparent, where the close button of its windows has the full colors;
// Fusion, which Qt falls back to where the desktop has no style for it (GNOME), draws an orange box. Both get a cross in the
// color of the text here, on a disc under the mouse: red as on KDE's windows, or gray as on GNOME's tabs. Any other
// style draws its own.
class TabCloseStyle final : public QCommonStyle {
public:
    int pixelMetric(PixelMetric metric, const QStyleOption *option, const QWidget *widget) const override { return QApplication::style()->pixelMetric(metric, option, widget); }
    int styleHint(StyleHint hint, const QStyleOption *option, const QWidget *widget, QStyleHintReturn *data) const override { return QApplication::style()->styleHint(hint, option, widget, data); }
    void drawPrimitive(PrimitiveElement element, const QStyleOption *option, QPainter *painter, const QWidget *widget) const override {
        const QString style = QApplication::style()->name();
        const bool breeze = style.compare(QLatin1String("breeze"), Qt::CaseInsensitive) == 0;
        if (element != PE_IndicatorTabClose || (!breeze && style.compare(QLatin1String("fusion"), Qt::CaseInsensitive) != 0)) {
            QApplication::style()->drawPrimitive(element, option, painter, widget);
            return;
        }
        const bool down = option->state & State_Sunken;
        const bool hover = down || (option->state & (State_Raised | State_MouseOver));
        const qreal side = qMin(option->rect.width(), option->rect.height());
        const QPointF middle = QRectF(option->rect).center();
        QColor ink = option->palette.color(QPalette::WindowText);
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        if (hover) {
            QColor disc = breeze ? closingRed() : ink;
            if (breeze && down) disc = disc.darker(130);
            if (!breeze) disc.setAlphaF(down ? 0.28 : 0.16);
            painter->setPen(Qt::NoPen);
            painter->setBrush(disc);
            painter->drawEllipse(middle, side / 2, side / 2);
            if (breeze) ink = option->palette.color(QPalette::Window);
        } else if (!(option->state & State_Selected)) {
            ink.setAlphaF(0.75);  // of a tab that is not the current one
        }
        const qreal cross = qMin<qreal>(side, 16);
        painter->setPen(QPen(ink, cross * 0.08, Qt::SolidLine, Qt::RoundCap));
        const qreal arm = cross * 0.25;
        painter->drawLine(middle - QPointF(arm, arm), middle + QPointF(arm, arm));
        painter->drawLine(middle - QPointF(arm, -arm), middle + QPointF(arm, -arm));
        painter->restore();
    }
};
}  // namespace
#endif

void PaneTabBar::tabInserted(int index) {
    QTabBar::tabInserted(index);
#ifndef Q_OS_WIN
    static auto *const look = [] {
        auto *style = new TabCloseStyle;
        style->setParent(qApp);
        return style;
    }();
    for (const ButtonPosition side : {LeftSide, RightSide})
        if (QWidget *button = tabButton(index, side); button && qstrcmp(button->metaObject()->className(), "CloseButton") == 0) button->setStyle(look);
#endif
}

PaneTabBar::PaneTabBar(QWidget *parent) : QTabBar(parent) {
    QStyle *base = QStyleFactory::create(QApplication::style()->objectName());
    if (!base) base = QStyleFactory::create(QStringLiteral("Fusion"));
    auto *labels = new TabLabelStyle(base);
    labels->setParent(this);
    setStyle(labels);
    connect(this, &QTabBar::tabMoved, this, [this](int from, int to) {
        if (m_pressTab == from) m_pressTab = to;
        else if (from < m_pressTab && m_pressTab <= to) --m_pressTab;
        else if (to <= m_pressTab && m_pressTab < from) ++m_pressTab;
    });
}

QSize PaneTabBar::tabSizeHint(int index) const {
    QSize size = QTabBar::tabSizeHint(index);
    size.setWidth(qMax(224, minimumTabSizeHint(index).width()));
    return size;
}

QSize PaneTabBar::minimumTabSizeHint(int index) const {
    // Qt's minimumTabSizeHint calls the virtual tabSizeHint, so compute the elided width directly.
    QSize size = QTabBar::tabSizeHint(index);
    size.setWidth(qMax(76, size.width() - fontMetrics().horizontalAdvance(tabText(index)) + fontMetrics().horizontalAdvance(QStringLiteral("..."))));
    return size;
}

void PaneTabBar::mousePressEvent(QMouseEvent *event) {    m_press = event->pos();
    m_pressTab = event->button() == Qt::LeftButton ? tabAt(event->pos()) : -1;
    if (m_pressTab >= 0) m_pressOffset = m_press - tabRect(m_pressTab).topLeft();
    QTabBar::mousePressEvent(event);
}

void PaneTabBar::mouseMoveEvent(QMouseEvent *event) {
    // Past the bar's own room (sideways or up and down), the tab is carried to another pane instead of moved in this one.
    if ((event->buttons() & Qt::LeftButton) && m_pressTab >= 0 && m_pressTab < count() &&
        (event->pos() - m_press).manhattanLength() >= QApplication::startDragDistance() &&
        !rect().adjusted(-60, -20, 60, 20).contains(event->pos())) {
        const int tab = m_pressTab;
        m_pressTab = -1;
        QMouseEvent release(QEvent::MouseButtonRelease, event->position(), event->globalPosition(), Qt::LeftButton, Qt::NoButton, event->modifiers());
        QTabBar::mouseReleaseEvent(&release);
        startPaneDrag(tab);
        return;
    }
    QTabBar::mouseMoveEvent(event);
}

void PaneTabBar::mouseReleaseEvent(QMouseEvent *event) {
    const int tab = event->button() == Qt::LeftButton ? m_pressTab : -1;
    m_pressTab = -1;
    QTabBar::mouseReleaseEvent(event);
    if (tab >= 0 && tab < count()) QTimer::singleShot(0, this, [this, tab] { emit tabReleased(tab); });
}

namespace {
// How a drag of a tab ends: a drag nobody took does not say whether it was let go or taken back with Esc.
class DragWatch final : public QObject {
public:
    explicit DragWatch(QWidget *window) : m_window(window) {
        // After the drag's own filter, so that this one sees the keys first.
        QTimer::singleShot(0, this, [this] { qApp->installEventFilter(this); });
    }
    bool takenBack() const {
#ifdef Q_OS_WIN
        // Esc ends the drag with the button still held.
        return (GetAsyncKeyState(GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON) & 0x8000) || (GetAsyncKeyState(VK_ESCAPE) & 0x8000);
#else
        return m_escape;
#endif
    }
    // Under Wayland nobody tells where the mouse is outside the window: what counts is whether the drag had left it.
    bool overWindow() const { return m_over || (m_left.isValid() && m_left.elapsed() < 100); }
protected:
    bool eventFilter(QObject *watched, QEvent *event) override {
        if (event->type() == QEvent::KeyPress && static_cast<QKeyEvent *>(event)->key() == Qt::Key_Escape) m_escape = true;
        if (m_window && watched == static_cast<QObject *>(m_window->windowHandle())) {
            if (event->type() == QEvent::DragEnter || event->type() == QEvent::DragMove) m_over = true;
            else if (event->type() == QEvent::DragLeave) { m_over = false; m_left.start(); }
        }
        return false;
    }
private:
    QPointer<QWidget> m_window;
    QElapsedTimer m_left;
    bool m_escape = false, m_over = true;
};
}

void PaneTabBar::startPaneDrag(int tab) {
    auto *mime = new QMimeData;
    mime->setData(QString::fromLatin1(kTabMime), QByteArray::number(m_paneId) + ',' + QByteArray::number(tab) + ',' + QByteArray::number(count()) + ',' +
                                                     QByteArray::number(QCoreApplication::applicationPid()) + ',' + QByteArray::number(quint64(quintptr(window()))));
    QPointer<QDrag> drag = new QDrag(this);
    drag->setMimeData(mime);
    drag->setPixmap(grab(tabRect(tab)));
    drag->setHotSpot(QPoint(qBound(0, m_pressOffset.x(), qMax(0, tabRect(tab).width() - 1)),
                            qBound(0, m_pressOffset.y(), qMax(0, tabRect(tab).height() - 1))));
    const QPointer<PaneTabBar> self(this);
    DragWatch watch(window());
    const Qt::DropAction taken = drag->exec(Qt::MoveAction);
    const bool back = watch.takenBack();
    if (drag) drag->deleteLater();
    if (!self || taken != Qt::IgnoreAction) return;
    if (QGuiApplication::platformName().startsWith(QLatin1String("wayland"))) {
        if (!back && !watch.overWindow()) emit tabDraggedOut(tab, QCursor::pos(), m_pressOffset);
        return;
    }
    dragEnded(tab, QCursor::pos(), back);
}

void PaneTabBar::dragEnded(int tab, const QPoint &global, bool takenBack) {
    if (takenBack || tab < 0 || tab >= count() || QApplication::topLevelAt(global) == window()) return;
    emit tabDraggedOut(tab, global, m_pressOffset);
}

namespace {
// The tab that is being dragged, if the drag carries one of this window.
bool tabFrom(const QWidget *at, const QMimeData *mime, int *pane, int *tab, int *tabs) {
    if (!mime || !mime->hasFormat(QString::fromLatin1(kTabMime))) return false;
    const QList<QByteArray> parts = mime->data(QString::fromLatin1(kTabMime)).split(',');
    if (parts.size() != 5 || parts[3].toLongLong() != QCoreApplication::applicationPid() || parts[4].toULongLong() != quint64(quintptr(at->window()))) return false;
    bool a = false, b = false, c = false;
    *pane = parts[0].toInt(&a);
    *tab = parts[1].toInt(&b);
    *tabs = parts[2].toInt(&c);
    return a && b && c;
}

class Overlay final : public QWidget {
public:
    explicit Overlay(QWidget *parent) : QWidget(parent) {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_NoSystemBackground);
        hide();
    }
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        QColor fill = palette().color(QPalette::Highlight);
        fill.setAlpha(70);
        p.fillRect(rect(), fill);
        p.setPen(QPen(palette().color(QPalette::Highlight), 2));
        p.drawRect(rect().adjusted(1, 1, -1, -1));
    }
};
}

QWidget *draggedTabWindow(const QMimeData *mime, int *pane, int *tab) {
    int tabs = 0;
    for (QWidget *top : QApplication::topLevelWidgets())
        if (tabFrom(top, mime, pane, tab, &tabs)) return top;
    return nullptr;
}

PaneSlot::PaneSlot(int paneId, QWidget *parent) : QWidget(parent), m_paneId(paneId) {
    setObjectName(QStringLiteral("paneSlot"));
    setAcceptDrops(true);
    m_overlay = new Overlay(this);
}

DropZone PaneSlot::zoneAt(const QPoint &at, int sourcePane, int sourceTabs) const {
    if (width() <= 0 || height() <= 0) return DropZone::None;
    const double x = double(at.x()) / width(), y = double(at.y()) / height();
    auto allowed = [&](DropZone zone) { return !m_policy || m_policy(zone, sourcePane, sourceTabs); };
    // At the bottom/top of a vertical divider, target a row rather than the adjacent column edge.
    if ((at.x() < 0 || at.x() >= width()) && y > 0.75 && allowed(DropZone::Bottom)) return DropZone::Bottom;
    if ((at.x() < 0 || at.x() >= width()) && y < 0.25 && at.y() > 44 && allowed(DropZone::Top)) return DropZone::Top;
    QList<QPair<int, DropZone>> edges;
    if (y > 0.75) edges.append({height() - 1 - at.y(), DropZone::Bottom});
    if (y < 0.25 && at.y() > 44) edges.append({at.y(), DropZone::Top});
    if (x < 0.25) edges.append({at.x(), DropZone::Left});
    if (x > 0.75) edges.append({width() - 1 - at.x(), DropZone::Right});
    std::stable_sort(edges.begin(), edges.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
    for (const auto &edge : edges) if (allowed(edge.second)) return edge.second;
    if (!edges.isEmpty()) return DropZone::None;
    return allowed(DropZone::Center) ? DropZone::Center : DropZone::None;
}

void PaneSlot::showZone(DropZone zone) {
    QRect r = rect();
    switch (zone) {
    case DropZone::Left: r.setWidth(r.width() / 2); break;
    case DropZone::Right: r.setLeft(r.left() + r.width() / 2); break;
    case DropZone::Top: r.setHeight(r.height() / 2); break;
    case DropZone::Bottom: r.setTop(r.top() + r.height() / 2); break;
    case DropZone::Center: break;
    case DropZone::None: m_overlay->hide(); return;
    }
    m_overlay->setGeometry(r);
    m_overlay->show();
    m_overlay->raise();
}

void PaneSlot::dragEnterEvent(QDragEnterEvent *event) {
    int pane = 0, tab = 0, tabs = 0;
    if (!tabFrom(this, event->mimeData(), &pane, &tab, &tabs)) return;
    const DropZone zone = zoneAt(event->position().toPoint(), pane, tabs);
    if (zone != DropZone::None) event->acceptProposedAction(); else event->ignore();
    showZone(zone);
}

void PaneSlot::dragMoveEvent(QDragMoveEvent *event) {
    int pane = 0, tab = 0, tabs = 0;
    if (!tabFrom(this, event->mimeData(), &pane, &tab, &tabs)) return;
    const DropZone zone = zoneAt(event->position().toPoint(), pane, tabs);
    if (zone != DropZone::None) event->acceptProposedAction(); else event->ignore();
    showZone(zone);
}

void PaneSlot::dragLeaveEvent(QDragLeaveEvent *event) {
    showZone(DropZone::None);
    QWidget::dragLeaveEvent(event);
}

void PaneSlot::dropEvent(QDropEvent *event) {
    int pane = 0, tab = 0, tabs = 0;
    showZone(DropZone::None);
    if (!tabFrom(this, event->mimeData(), &pane, &tab, &tabs)) return;
    const DropZone zone = zoneAt(event->position().toPoint(), pane, tabs);
    if (zone == DropZone::None) { event->ignore(); return; }
    event->acceptProposedAction();
    emit tabDropped(pane, tab, zone);
}

void PaneSlot::resizeEvent(QResizeEvent *event) {
    QWidget::resizeEvent(event);
    m_overlay->hide();
}

PaneSplitter::PaneSplitter(Qt::Orientation orientation, QWidget *parent) : QSplitter(orientation, parent) { setAcceptDrops(true); }

static bool paneAcceptsTab(PaneSlot *slot, const QPoint &at, const QMimeData *mime) {
    int pane = 0, tab = 0, tabs = 0;
    return slot && tabFrom(slot, mime, &pane, &tab, &tabs) && tab >= 0 && tab < tabs &&
        slot->zoneAt(at, pane, tabs) != DropZone::None;
}

PaneSlot *PaneSplitter::targetAt(const QPoint &point) const {
    PaneSlot *nearest = nullptr;
    int distance = INT_MAX;
    for (PaneSlot *slot : findChildren<PaneSlot *>()) {
        if (!slot->isVisible()) continue;
        const QRect r(slot->mapTo(this, QPoint()), slot->size());
        const int d = qMax(0, qMax(r.left() - point.x(), point.x() - r.right())) + qMax(0, qMax(r.top() - point.y(), point.y() - r.bottom()));
        if (d < distance) { distance = d; nearest = slot; }
    }
    return nearest;
}

void PaneSplitter::clearTarget() {
    const QPointer<PaneSlot> previous = m_dropTarget;
    m_dropTarget.clear();
    if (previous) { QDragLeaveEvent leave; previous->dragLeaveEvent(&leave); }
}

void PaneSplitter::dragEnterEvent(QDragEnterEvent *event) {
    if (!event->mimeData()->hasFormat(QString::fromLatin1(kTabMime))) { event->ignore(); return; }
    clearTarget(); m_dropTarget = targetAt(event->position().toPoint());
    if (!m_dropTarget) { event->ignore(); return; }
    if (!paneAcceptsTab(m_dropTarget, m_dropTarget->mapFrom(this, event->position().toPoint()), event->mimeData())) { clearTarget(); event->ignore(); return; }
    QDragEnterEvent enter(DragPoint(m_dropTarget->mapFrom(this, event->position().toPoint())), event->possibleActions(), event->mimeData(), event->buttons(), event->modifiers());
    m_dropTarget->dragEnterEvent(&enter);
    if (enter.isAccepted()) event->acceptProposedAction(); else event->ignore();
}

void PaneSplitter::dragMoveEvent(QDragMoveEvent *event) {
    if (!event->mimeData()->hasFormat(QString::fromLatin1(kTabMime))) { event->ignore(); return; }
    PaneSlot *target = targetAt(event->position().toPoint());
    if (target != m_dropTarget) {
        clearTarget();
        QDragEnterEvent enter(DragPoint(event->position().toPoint()), event->possibleActions(), event->mimeData(), event->buttons(), event->modifiers());
        dragEnterEvent(&enter);
    }
    if (!m_dropTarget) { event->ignore(); return; }
    if (!paneAcceptsTab(m_dropTarget, m_dropTarget->mapFrom(this, event->position().toPoint()), event->mimeData())) { clearTarget(); event->ignore(); return; }
    QDragMoveEvent move(DragPoint(m_dropTarget->mapFrom(this, event->position().toPoint())), event->possibleActions(), event->mimeData(), event->buttons(), event->modifiers());
    m_dropTarget->dragMoveEvent(&move);
    if (move.isAccepted()) event->acceptProposedAction(); else event->ignore();
}

void PaneSplitter::dragLeaveEvent(QDragLeaveEvent *event) { clearTarget(); event->accept(); }

void PaneSplitter::dropEvent(QDropEvent *event) {
    if (!event->mimeData()->hasFormat(QString::fromLatin1(kTabMime))) { event->ignore(); return; }
    PaneSlot *target = targetAt(event->position().toPoint());
    clearTarget();
    if (!target) { event->ignore(); return; }
    if (!paneAcceptsTab(target, target->mapFrom(this, event->position().toPoint()), event->mimeData())) { event->ignore(); return; }
    QDropEvent drop(target->mapFrom(this, event->position().toPoint()), event->possibleActions(), event->mimeData(), event->buttons(), event->modifiers());
    target->dropEvent(&drop);
    if (drop.isAccepted()) event->acceptProposedAction(); else event->ignore();
}

MirrorPane::MirrorPane(const QString &socketPath, int paneId, QWidget *parent) : QWidget(parent) {
    setObjectName(QStringLiteral("mirrorPane"));
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 0);
    layout->setSpacing(4);
    m_tabs = new PaneTabBar;
    m_tabs->setFocusPolicy(Qt::NoFocus);
    m_tabs->setPaneId(paneId);
    m_tabs->setMovable(true);
    m_tabs->setTabsClosable(true);
    m_tabs->setExpanding(true);
    m_tabs->setDrawBase(true);
    m_tabs->setElideMode(Qt::ElideRight);
    auto *tabRow = new QHBoxLayout;
    tabRow->addWidget(m_tabs);
    tabRow->addStretch(1);
    layout->addLayout(tabRow);
    m_query = new QLineEdit;
    m_query->setFocusPolicy(Qt::NoFocus);
    m_query->setReadOnly(true);
    layout->addWidget(m_query);
    m_model = new ResultModel(socketPath, this);
    m_view = new ResultsAccessible::Table;
    ResultsAccessible::describe(m_view);
    // The mirror relays clicks to the working view; focusing both produces a border-animation pulse.
    m_view->setFocusPolicy(Qt::NoFocus);
    m_view->setModel(m_model);
    m_view->setItemDelegate(new Behavior::ResultDelegate(m_view));
    m_view->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_view->setSelectionMode(QAbstractItemView::ExtendedSelection);
    // Files can be dragged from and dropped on this list as on the working one.
    m_view->setDragEnabled(true);
    m_view->setAcceptDrops(true);
    m_view->setDropIndicatorShown(true);
    m_view->setDragDropMode(QAbstractItemView::DragDrop);
    m_view->setDefaultDropAction(Qt::MoveAction);
    m_view->setAlternatingRowColors(true);
    m_view->setShowGrid(false);
    m_view->setWordWrap(false);
    m_view->setTextElideMode(Qt::ElideMiddle);
    m_view->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_view->verticalHeader()->hide();
    m_view->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    m_view->horizontalHeader()->setSectionsClickable(false);
    m_view->horizontalHeader()->setHighlightSections(false);
    m_view->horizontalHeader()->setStretchLastSection(false);
    layout->addWidget(m_view, 1);
    // A click on the search or the header makes the pane the one that is worked in; a click in the list selects first
    // and does so when the button comes up (a drag out of the list starts a file drag instead).
    for (QWidget *w : {static_cast<QWidget *>(m_query), static_cast<QWidget *>(m_view->horizontalHeader()), static_cast<QWidget *>(m_view->horizontalHeader()->viewport())})
        w->installEventFilter(this);
    m_view->viewport()->installEventFilter(this);
    connect(m_tabs, &PaneTabBar::tabReleased, this, [this](int i) { if (!m_settingTabs) emit activateRequested(i); });
    connect(m_tabs, &QTabBar::tabCloseRequested, this, &MirrorPane::tabCloseRequested);
    connect(m_tabs, &QTabBar::tabMoved, this, [this](int from, int to) { if (!m_settingTabs) emit tabMoved(from, to); });
    retranslate();
}

void MirrorPane::retranslate() {
    m_query->setPlaceholderText(I18n::text("Search"));
    setSpokenName(m_query, QStringLiteral("Search"));
    setSpokenName(m_tabs, QStringLiteral("Tabs"));
    setSpokenName(m_view, QStringLiteral("Results"));
}

void MirrorPane::setTabs(const QStringList &titles, const QStringList &tips, int current) {
    m_settingTabs = true;
    while (m_tabs->count() > titles.size()) m_tabs->removeTab(m_tabs->count() - 1);
    while (m_tabs->count() < titles.size()) m_tabs->addTab(QString());
    for (int i = 0; i < titles.size(); ++i) {
        m_tabs->setTabText(i, titles[i]);
        m_tabs->setTabToolTip(i, tips.value(i));
    }
    if (current >= 0 && current < m_tabs->count()) m_tabs->setCurrentIndex(current);
    m_settingTabs = false;
}

bool MirrorPane::eventFilter(QObject *watched, QEvent *event) {
    const bool list = watched == m_view->viewport();
    if (event->type() == QEvent::MouseButtonPress && static_cast<QMouseEvent *>(event)->button() == Qt::LeftButton) {
        if (list) {
            m_pressAt = static_cast<QMouseEvent *>(event)->pos();
            m_model->setDragColumn(m_view->indexAt(m_pressAt).column());
            return false;
        }
        if (watched == m_query) emit activateRequested(-1);
        else emit resultsActivateRequested();
        return true;
    }
    if (list && event->type() == QEvent::MouseButtonRelease && static_cast<QMouseEvent *>(event)->button() == Qt::LeftButton &&
        (static_cast<QMouseEvent *>(event)->pos() - m_pressAt).manhattanLength() < QApplication::startDragDistance()) {
        // After the view has taken the click: a moment later, since the pane is about to be swapped for the working window.
        QTimer::singleShot(0, this, [this] { emit resultsActivateRequested(); });
        return false;
    }
    return QWidget::eventFilter(watched, event);
}
