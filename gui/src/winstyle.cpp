#include "winstyle.h"
#ifdef Q_OS_WIN
#include "glyphs.h"
#endif

#include <QApplication>
#include <QLineEdit>
#include <QPainter>
#include <QProxyStyle>
#include <QSettings>
#include <QStyle>
#include <QStyleFactory>
#include <QStyleOption>
#include <QAbstractButton>
#include <QChildEvent>
#include <QTimer>
#include <algorithm>
#include <QComboBox>
#include <QLayout>
#include <QMenuBar>

namespace WinStyle {
namespace {

#ifdef Q_OS_WIN
QString g_applied;

// The one look of every small icon button of the window (the search box's buttons, the tabs' close buttons, the new-tab button, the view
// buttons of the status bar): a rounded square the size of the button, filled with the text color at 13 percent under the mouse and at 22
// percent while pressed or checked, with the icon (20 units, 1.8 stroke on a 24 grid) centered in it. The squares are 24 units (in the
// search box and on the tabs and for the new-tab button, which stand in the tab's drawn height) and 22 in the status bar, and stand 2 units
// from the edge of what holds them.
namespace IconButtons {
constexpr qreal Radius = 5.0;
constexpr qreal HoverFill = 0.13;
constexpr qreal DownFill = 0.22;
constexpr int Side = 24;     // in the search box (its 28 units of height, 2 above and below; Everything's is about as tall)
constexpr int TabSide = 24;  // on a tab or beside the tabs (the tab's 28 units of drawn height, 2 above and below)
constexpr int Icon = 20;

void paintBackground(QPainter *painter, const QRectF &rect, const QColor &text, bool hover, bool down) {
    if (!hover && !down) return;
    QColor fill = text;
    fill.setAlphaF(down ? DownFill : HoverFill);
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);
    painter->setPen(Qt::NoPen);
    painter->setBrush(fill);
    painter->drawRoundedRect(rect, Radius, Radius);
    painter->restore();
}
}  // namespace IconButtons

// The ink of the quiet controls (a tab's close cross, the status bar's view toggles): on a light theme the
// platform's disabled text grey, which is the weight of the native small icons, not pure black.
QColor secondaryInk(const QPalette &palette) {
    if (palette.color(QPalette::Window).lightness() > 128)
        return palette.color(QPalette::Disabled, QPalette::Text);
    return palette.color(QPalette::Text);
}

// The buttons Qt puts at the end of a text field (the search and clear buttons) draw only their icon. This paints the square behind it
// before the button paints the icon.
class IconButtonBackground final : public QObject {
public:
    explicit IconButtonBackground(QWidget *button) : QObject(button) {}

protected:
    bool eventFilter(QObject *object, QEvent *event) override {
        if (event->type() != QEvent::Paint) return false;
        auto *button = qobject_cast<QAbstractButton *>(object);
        if (!button || !button->isEnabled() || button->property("indicator").toBool() || button->property("nativeHover").toBool()) return false;
        QPainter painter(button);
        IconButtons::paintBackground(&painter, QRectF(button->rect()), button->palette().color(QPalette::Text), button->underMouse(), button->isDown());
        return false;
    }
};

// Puts the buttons at the end of the search box as squares, one pixel from the box's edges and one pixel from each
// other. Qt sizes and places them itself (wider than tall, with a margin of its own), and does so again whenever the box changes, so this
// runs after it each time.
class SquareButtons final : public QObject {
public:
    explicit SquareButtons(QLineEdit *edit) : QObject(edit), m_edit(edit) {
        edit->installEventFilter(this);
        for (QWidget *child : edit->findChildren<QWidget *>(QString(), Qt::FindDirectChildrenOnly)) watch(child);
        schedule();
    }

protected:
    bool eventFilter(QObject *object, QEvent *event) override {
        switch (event->type()) {
        case QEvent::Resize:
        case QEvent::Move:
            if (object != m_edit && m_placing) break;
            schedule();
            break;
        case QEvent::Show:
        case QEvent::LayoutRequest:
        case QEvent::StyleChange:
            if (object == m_edit) schedule();
            break;
        case QEvent::ChildAdded:
        case QEvent::ChildPolished:
            if (object == m_edit) {
                if (auto *child = qobject_cast<QWidget *>(static_cast<QChildEvent *>(event)->child())) watch(child);
                schedule();
            }
            break;
        default: break;
        }
        return false;
    }

private:
    static bool isIconButton(const QObject *object) { return qstrcmp(object->metaObject()->className(), "QLineEditIconButton") == 0; }
    void watch(QWidget *child) {
        if (isIconButton(child) && !child->property("squareWatched").toBool()) {
            child->setProperty("squareWatched", true);
            child->installEventFilter(this);
        }
    }
    void schedule() {
        if (m_pending) return;
        m_pending = true;
        QTimer::singleShot(0, this, [this] {
            m_pending = false;
            place();
        });
    }
    void place() {
        QList<QWidget *> buttons;
        for (QWidget *child : m_edit->findChildren<QWidget *>(QString(), Qt::FindDirectChildrenOnly))
            if (isIconButton(child) && !child->isHidden()) buttons.append(child);
        if (buttons.isEmpty()) return;
        // The right-most first.
        std::sort(buttons.begin(), buttons.end(), [](const QWidget *a, const QWidget *b) { return a->x() > b->x(); });
        const int inset = 2;  // the box's own one pixel border and the one pixel left free
        const int side = qMax(12, m_edit->height() - 2 * inset);
        int x = m_edit->width() - inset - side;
        m_placing = true;
        int qtWidth = 0;
        for (QWidget *button : buttons) {
            qtWidth += button->sizeHint().width();
            button->setGeometry(x, inset, side, side);
            x -= side + 1;
        }
        m_placing = false;
        // The text must not run under them: Qt reserved the room it thinks they take, and the rest is added to the margin.
        const int ours = static_cast<int>(buttons.size()) * (side + 1) + inset;
        m_edit->setTextMargins(0, 0, qMax(0, ours - qtWidth - 4), 0);
    }

    QLineEdit *m_edit;
    bool m_pending = false;
    bool m_placing = false;
};

// The sizes are in device-independent pixels; Qt scales them to the screen.
class Tweaks final : public QProxyStyle {
public:
    explicit Tweaks(QStyle *base) : QProxyStyle(base) {}

    static bool inDropDown(const QWidget *widget) {
        return widget && qstrcmp(widget->metaObject()->className(), "QComboBoxListView") == 0;
    }

    QSize sizeFromContents(ContentsType type, const QStyleOption *option, const QSize &size, const QWidget *widget) const override {
        QSize result = QProxyStyle::sizeFromContents(type, option, size, widget);
        switch (type) {
        case CT_PushButton: {
            const auto *button = qstyleoption_cast<const QStyleOptionButton *>(option);
            const bool text = button && button->text.size() > 2;
            result.setWidth(qMax(result.width() + 12, text ? 84 : 0));
            result.setHeight(qMax(result.height() + 4, 28));
            break;
        }
        case CT_ToolButton: result += QSize(4, 4); break;
        case CT_ItemViewItem:
            // The items of a drop-down's list get room above and below their text.
            if (inDropDown(widget)) result += QSize(8, 8);
            break;
        case CT_ComboBox:
            // Wider by what the items of its list take for their own padding, so the names in it are not cut short.
            result.setWidth(result.width() + 16);
            result.setHeight(qMax(result.height() + 4, 28));
            break;
        case CT_LineEdit:
            // The search box: a line of text and 8, as Everything's, and at least 28 so its 24-unit buttons stand 2 units from its
            // edges. Other fields: at least 28.
            if (widget && widget->property("searchBox").toBool())
                result.setHeight(qMax(widget->fontMetrics().height() + 8, 28));
            else
                result.setHeight(qMax(result.height() + 4, 28));
            break;
        case CT_MenuBarItem:
            if (const auto *item = qstyleoption_cast<const QStyleOptionMenuItem *>(option)) {
                QString text = item->text;
                text.remove(QLatin1Char('&'));
                // 6 units on each side of the text, as far apart as Everything's menus.
                result = QSize(item->fontMetrics.horizontalAdvance(text) + 12, item->fontMetrics.height() + 8);
                // As the title bar, the bar holds the window icon and buttons in its corners and Qt puts the items at the same top
                // as them: the items are as tall as they are, so the text stands in the middle of the buttons' row.
                if (const auto *bar = qobject_cast<const QMenuBar *>(widget))
                    for (Qt::Corner side : {Qt::TopLeftCorner, Qt::TopRightCorner})
                        if (const QWidget *corner = bar->cornerWidget(side); corner && !corner->isHidden())
                            result.setHeight(qMax(result.height(), corner->sizeHint().height()));
            }
            break;
        default: break;
        }
        return result;
    }

    // The close button of a tab: the same cross as the search box's clear button on the same square (Qt's own is a raised grey box with a
    // cross in it, and red when the tab is the current one).
    void drawPrimitive(PrimitiveElement element, const QStyleOption *option, QPainter *painter, const QWidget *widget) const override {
        if (element != PE_IndicatorTabClose) {
            QProxyStyle::drawPrimitive(element, option, painter, widget);
            return;
        }
        const bool down = option->state & State_Sunken;
        const bool hover = down || (option->state & (State_Raised | State_MouseOver));
        const QColor ink = secondaryInk(option->palette);
        IconButtons::paintBackground(painter, QRectF(option->rect), ink, hover && !down, down);
        // Centered by arithmetic: QRect::center() of an even width leans left and up by a pixel.
        const QRect box(option->rect.x() + (option->rect.width() - IconButtons::Icon) / 2, option->rect.y() + (option->rect.height() - IconButtons::Icon) / 2,
                        IconButtons::Icon, IconButtons::Icon);
        Glyphs::icon(Glyphs::Glyph::Clear, ink).paint(painter, box);
    }

    // The tool buttons marked as icon buttons (the new-tab button, the status bar's view buttons) get the same square.
    void drawComplexControl(ComplexControl control, const QStyleOptionComplex *option, QPainter *painter, const QWidget *widget) const override {
        // A scroll bar marked fullScrollBar: on Windows 11 a bar not under the mouse is a hairline (the system theme's in
        // light, the windows11 style's one-pixel slider in dark); this one is always drawn as it is under the mouse.
        if (control == CC_ScrollBar && widget && widget->property("fullScrollBar").toBool()) {
            if (const auto *bar = qstyleoption_cast<const QStyleOptionSlider *>(option)) {
                QStyleOptionSlider full(*bar);
                full.state |= State_MouseOver;
                QProxyStyle::drawComplexControl(control, &full, painter, widget);
                return;
            }
        }
        const auto *tool = control == CC_ToolButton ? qstyleoption_cast<const QStyleOptionToolButton *>(option) : nullptr;
        if (!tool || !widget || !widget->property("iconButton").toBool()) {
            QProxyStyle::drawComplexControl(control, option, painter, widget);
            return;
        }
        const bool down = (tool->state & State_Sunken) || (tool->state & State_On);
        const bool hover = tool->state & State_MouseOver;
        IconButtons::paintBackground(painter, QRectF(tool->rect), tool->palette.color(QPalette::Text), hover && !down, down);
        QStyleOptionToolButton label = *tool;
        label.state &= ~(State_Sunken | State_On | State_MouseOver | State_Raised);
        label.state |= State_AutoRaise;
        drawControl(CE_ToolButtonLabel, &label, painter, widget);
    }

    // The clear button of a text field (Qt's is a white cross in a grey disc).
    QIcon standardIcon(StandardPixmap pixmap, const QStyleOption *option, const QWidget *widget) const override {
        if (pixmap == SP_LineEditClearButton) {
            const QPalette &palette = option ? option->palette : QApplication::palette();
            QColor ink = palette.color(QPalette::Text);
            ink.setAlphaF(0.75);
            return Glyphs::icon(Glyphs::Glyph::Clear, ink);
        }
        return QProxyStyle::standardIcon(pixmap, option, widget);
    }

    // The popup of a drop-down gets a margin inside its frame, so the list does not touch the edge.
    void polish(QWidget *widget) override {
        QProxyStyle::polish(widget);
        if (auto *edit = qobject_cast<QLineEdit *>(widget); edit && edit->property("searchBox").toBool() && !edit->property("squareButtons").toBool()) {
            edit->setProperty("squareButtons", true);
            new SquareButtons(edit);
        }
        if (qstrcmp(widget->metaObject()->className(), "QLineEditIconButton") == 0 && !widget->property("hoverBackground").toBool()) {
            widget->setProperty("hoverBackground", true);
            widget->setAttribute(Qt::WA_Hover);
            widget->installEventFilter(new IconButtonBackground(widget));
        }
        if (qstrcmp(widget->metaObject()->className(), "QComboBoxPrivateContainer") == 0) widget->setContentsMargins(4, 4, 4, 4);
    }

    int pixelMetric(PixelMetric metric, const QStyleOption *option, const QWidget *widget) const override {
        switch (metric) {
        // The text of a drop-down's items stands in from their edge.
        case PM_FocusFrameHMargin:
            if (inDropDown(widget)) return 8;
            return QProxyStyle::pixelMetric(metric, option, widget);
        // The close button of a tab is the same square as the other icon buttons.
        case PM_TabCloseIndicatorWidth:
        case PM_TabCloseIndicatorHeight: return IconButtons::TabSide;
        // A pressed or checked button does not move its icon or text down and to the right: the icon stays centered in what is drawn behind it.
        case PM_ButtonShiftHorizontal:
        case PM_ButtonShiftVertical: return 0;
        // The buttons at the end of the search box are larger, so there is more to click.
        case PM_SmallIconSize:
        case PM_LineEditIconSize:
            if (qobject_cast<const QLineEdit *>(widget) && widget->property("searchBox").toBool()) return 20;
            return QProxyStyle::pixelMetric(metric, option, widget);
        // ... and they stand close together and close to the edges of the box.
        case PM_LineEditIconMargin:
            if (qobject_cast<const QLineEdit *>(widget) && widget->property("searchBox").toBool()) return 1;
            return QProxyStyle::pixelMetric(metric, option, widget);
        // The first item's left edge is near the search box's (4 units in), so the text of File starts where the search box's text does
        // (Qt starts the items some units further in than this margin says). The items stand 1 unit from the top of the bar, and
        // TitleMenuBar::fixedHeightFor ends the bar 1 unit below them: the text has as much room below it, up to the tabs or the search box,
        // as above it, and the highlight (which Qt clips to the item's own rectangle) is not cut.
        case PM_MenuBarHMargin: return -2;
        case PM_MenuBarVMargin: return 1;
        case PM_MenuBarItemSpacing: return 2;
        default: return QProxyStyle::pixelMetric(metric, option, widget);
        }
    }
};
#endif

}  // namespace


bool systemDark() {
    // The window test sets this: what the machine's theme is must not change what it checks.
    if (qEnvironmentVariableIsSet("EVERYWHERE_SYSTEM_DARK")) return qEnvironmentVariableIntValue("EVERYWHERE_SYSTEM_DARK") != 0;
#ifdef Q_OS_WIN
    const QSettings personalize(QStringLiteral("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize"),
                                QSettings::NativeFormat);
    return personalize.value(QStringLiteral("AppsUseLightTheme"), 1).toInt() == 0;
#else
    return false;
#endif
}

void install(bool dark) {
#ifdef Q_OS_WIN
    // The native Windows platform style draws the menu bar, the menus and their Windows shadow the way
    // the system does, but only in light. Qt's "windows11" style is a Qt-drawn imitation whose dark popups
    // are nearly black with a solid shadow; it is used for dark (owner, 2026-11-26: by default the program
    // follows the system's theme, dark included).
    const QString name = dark && !QStyleFactory::keys().contains(QStringLiteral("windows11"), Qt::CaseInsensitive)
        ? QStringLiteral("windowsvista")
        : dark ? QStringLiteral("windows11")
               : QStringLiteral("windowsvista");
    if (g_applied == name) return;
    QStyle *base = QStyleFactory::create(name);
    if (!base && name != QLatin1String("windowsvista")) base = QStyleFactory::create(QStringLiteral("windowsvista"));
    if (!base) return;
    auto *style = new Tweaks(base);
    // Code that makes a second copy of the style (the result list does) finds the real one by this name.
    style->setObjectName(base->objectName());
    g_applied = name;
    QApplication::setStyle(style);
#endif
}

}  // namespace WinStyle

