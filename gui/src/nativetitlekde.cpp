#include "nativetitleapi.h"
#include <KDecoration3/Decoration>
#include <KDecoration3/DecorationButton>
#include <KDecoration3/DecorationButtonGroup>
#include <KDecoration3/DecorationSettings>
#include <KDecoration3/DecorationShadow>
#include <KDecoration3/DecoratedWindow>
#include <kdecoration3/private/decorationbridge.h>
#include <kdecoration3/private/decoratedwindowprivate.h>
#include <kdecoration3/private/decorationsettingsprivate.h>
#include <KColorScheme>
#include <KPluginFactory>
#include <KPluginMetaData>
#include <QApplication>
#include <QCursor>
#include <QHoverEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPlatformSurfaceEvent>
#include <QTimer>
#include <QWindow>
#ifdef EVERYWHERE_KDE_SHADOW
#include <KWindowShadow>
#endif
#include <QPointer>
#include <QScreen>
#include <QSettings>
#include <QStandardPaths>
#include <QToolTip>
#include <memory>
using namespace KDecoration3;
namespace {
class WindowClient final : public DecoratedWindowPrivate {
public:
    WindowClient(DecoratedWindow *client, Decoration *decoration, QWidget *window, void (*menu)(void *, const QPoint &), void *context)
        : DecoratedWindowPrivate(client, decoration), w(window), menu(menu), context(context) {}
    bool isActive() const override { return w->isActiveWindow(); }
    QString caption() const override { return w->windowTitle(); }
    bool isOnAllDesktops() const override { return false; }
    bool isShaded() const override { return false; }
    QIcon icon() const override { return w->windowIcon(); }
    bool isMaximized() const override { return w->isMaximized(); }
    // Embedded controls have their own hit targets. Keep the theme from stretching them to screen edges.
    bool isMaximizedHorizontally() const override { return false; }
    bool isMaximizedVertically() const override { return false; }
    bool isKeepAbove() const override { return w->windowFlags().testFlag(Qt::WindowStaysOnTopHint); }
    bool isKeepBelow() const override { return w->windowFlags().testFlag(Qt::WindowStaysOnBottomHint); }
    bool isCloseable() const override { return true; }
    bool isMaximizeable() const override { return true; }
    bool isMinimizeable() const override { return true; }
    bool providesContextHelp() const override { return false; }
    bool isModal() const override { return w->isModal(); }
    bool isShadeable() const override { return false; }
    bool isMoveable() const override { return !w->isMaximized(); }
    bool isResizeable() const override { return !w->isMaximized(); }
    qreal width() const override { return w->width(); }
    qreal height() const override { return w->height(); }
    QSizeF size() const override { return w->size(); }
    QPalette palette() const override { return w->palette(); }
    Qt::Edges adjacentScreenEdges() const override { return {}; }
    qreal scale() const override { return w->devicePixelRatioF(); }
    qreal nextScale() const override { return scale(); }
    void requestShowToolTip(const QString &text) override { QToolTip::showText(QCursor::pos(), text.isEmpty() ? text : text.toHtmlEscaped(), w); }
    void requestHideToolTip() override { QToolTip::hideText(); }
    void requestClose() override { w->close(); }
    void requestToggleMaximization(Qt::MouseButtons) override { w->isMaximized() ? w->showNormal() : w->showMaximized(); }
    void requestMinimize() override { w->showMinimized(); }
    void requestContextHelp() override {}
    void requestToggleOnAllDesktops() override {}
    void requestToggleShade() override {}
    void requestToggleKeepAbove() override { w->setWindowFlag(Qt::WindowStaysOnTopHint, !isKeepAbove()); w->show(); }
    void requestToggleKeepBelow() override { w->setWindowFlag(Qt::WindowStaysOnBottomHint, !isKeepBelow()); w->show(); }
    void requestShowWindowMenu(const QRect &) override {
        menu(context, menuPosition);
    }
    QColor color(ColorGroup group, ColorRole role) const override {
        if (group == ColorGroup::Warning) return role == ColorRole::Foreground ? KColorScheme(QPalette::Active, KColorScheme::Window).foreground(KColorScheme::NegativeText).color() : QColor();
        const bool active = group == ColorGroup::Active;
        const QString key = QStringLiteral("WM/") + (active ? QStringLiteral("active") : QStringLiteral("inactive")) +
            (role == ColorRole::Foreground ? QStringLiteral("Foreground") : QStringLiteral("Background"));
        QSettings config(QStandardPaths::writableLocation(QStandardPaths::ConfigLocation) + QStringLiteral("/kdeglobals"), QSettings::IniFormat);
        QStringList rgb = config.value(key).toStringList();
        if (rgb.size() == 1) rgb = rgb.first().split(QLatin1Char(','));
        if (rgb.size() == 3) return QColor(rgb[0].toInt(), rgb[1].toInt(), rgb[2].toInt());
        return palette().color(active ? QPalette::Active : QPalette::Inactive, role == ColorRole::Foreground ? QPalette::WindowText : QPalette::Window);
    }
    QPoint menuPosition;
    QString windowClass() const override { return QStringLiteral("everywhere"); }
    bool hasApplicationMenu() const override { return false; }
    bool isApplicationMenuActive() const override { return false; }
    void showApplicationMenu(int) override {}
    void requestShowApplicationMenu(const QRect &, int) override {}
private:
    QPointer<QWidget> w;
    void (*menu)(void *, const QPoint &);
    void *context;
};
class DesktopSettings final : public DecorationSettingsPrivate {
public:
    explicit DesktopSettings(DecorationSettings *parent) : DecorationSettingsPrivate(parent) {
        setGridUnit(QFontMetrics(QApplication::font()).height()); setSmallSpacing(qMax(2, gridUnit() / 4)); setLargeSpacing(qMax(4, gridUnit()));
    }
    bool isOnAllDesktopsAvailable() const override { return false; }
    bool isAlphaChannelSupported() const override { return true; }
    bool isCloseOnDoubleClickOnMenu() const override {
        QSettings config(settings().fileName(), QSettings::IniFormat); config.beginGroup(QStringLiteral("org.kde.kdecoration2"));
        return config.value(QStringLiteral("CloseOnDoubleClickOnMenu"), false).toBool();
    }
    QList<DecorationButtonType> decorationButtonsLeft() const override { return buttons(QStringLiteral("ButtonsOnLeft"), QStringLiteral("M")); }
    QList<DecorationButtonType> decorationButtonsRight() const override { return buttons(QStringLiteral("ButtonsOnRight"), QStringLiteral("IAX")); }
    BorderSize borderSize() const override { return BorderSize::None; }
    QFont font() const override { return QApplication::font(); }
private:
    static QSettings settings() { return QSettings(QStandardPaths::writableLocation(QStandardPaths::ConfigLocation) + QStringLiteral("/kwinrc"), QSettings::IniFormat); }
    static QList<DecorationButtonType> buttons(const QString &key, const QString &fallback) {
        QSettings config(settings().fileName(), QSettings::IniFormat); config.beginGroup(QStringLiteral("org.kde.kdecoration2"));
        QList<DecorationButtonType> out;
        for (QChar c : config.value(key, fallback).toString()) {
            if (c == QLatin1Char('M')) out << DecorationButtonType::Menu;
            if (c == QLatin1Char('I')) out << DecorationButtonType::Minimize;
            if (c == QLatin1Char('A')) out << DecorationButtonType::Maximize;
            if (c == QLatin1Char('X')) out << DecorationButtonType::Close;
        }
        return out;
    }
};
// Paint above the menu and status bar, so the same frame clips every corner of the window.
class FrameOverlay final : public QWidget {
public:
    explicit FrameOverlay(QWidget *window) : QWidget(window) {
        setAttribute(Qt::WA_NoSystemBackground);
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setFocusPolicy(Qt::NoFocus);
    }

    void setFrame(const BorderRadius &radius, const BorderOutline &outline) {
        m_radius = radius;
        m_outline = outline;
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override {
        const QRectF area(rect());
        const qreal width = m_outline.isNull() ? 0 : m_outline.thickness();
        const QPainterPath outer = framePath(area, 0);
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        if (width > 0 && area.width() > width * 2 && area.height() > width * 2) {
            QPainterPath stroke = outer;
            stroke.setFillRule(Qt::OddEvenFill);
            stroke.addPath(framePath(area.adjusted(width, width, -width, -width), width));
            painter.fillPath(stroke, m_outline.color());
        }
        QPainterPath corners;
        corners.addRect(area);
        corners.addPath(outer);
        painter.setCompositionMode(QPainter::CompositionMode_Clear);
        painter.fillPath(corners, Qt::transparent);
    }

private:
    QPainterPath framePath(const QRectF &r, qreal inset) const {
        const auto clamp = [&](qreal radius) {
            return qBound(0.0, radius - inset, qMin(r.width(), r.height()) / 2);
        };
        const qreal tl = clamp(m_radius.topLeft()), tr = clamp(m_radius.topRight());
        const qreal br = clamp(m_radius.bottomRight()), bl = clamp(m_radius.bottomLeft());
        QPainterPath path;
        path.moveTo(r.left() + tl, r.top());
        path.lineTo(r.right() - tr, r.top());
        if (tr > 0) path.arcTo(r.right() - 2 * tr, r.top(), 2 * tr, 2 * tr, 90, -90);
        path.lineTo(r.right(), r.bottom() - br);
        if (br > 0) path.arcTo(r.right() - 2 * br, r.bottom() - 2 * br, 2 * br, 2 * br, 0, -90);
        path.lineTo(r.left() + bl, r.bottom());
        if (bl > 0) path.arcTo(r.left(), r.bottom() - 2 * bl, 2 * bl, 2 * bl, 270, -90);
        path.lineTo(r.left(), r.top() + tl);
        if (tl > 0) path.arcTo(r.left(), r.top(), 2 * tl, 2 * tl, 180, -90);
        path.closeSubpath();
        return path;
    }

    BorderRadius m_radius;
    BorderOutline m_outline;
};

class Session final : public DecorationBridge {
public:
    Session(QWidget *window, QObject *parent, void (*menu)(void *, const QPoint &), void *context)
        : DecorationBridge(parent), w(window), menu(menu), context(context) { w->installEventFilter(this); }
    ~Session() override { delete frame.data(); }
    std::unique_ptr<DecoratedWindowPrivate> createClient(DecoratedWindow *client, Decoration *decoration) override {
        auto adapter = std::make_unique<WindowClient>(client, decoration, w, menu, context);
        windowClient = adapter.get();
        return adapter;
    }
    std::unique_ptr<DecorationSettingsPrivate> settings(DecorationSettings *parent) override { return std::make_unique<DesktopSettings>(parent); }
    bool start() {
        QSettings config(QStandardPaths::writableLocation(QStandardPaths::ConfigLocation) + QStringLiteral("/kwinrc"), QSettings::IniFormat);
        config.beginGroup(QStringLiteral("org.kde.kdecoration2"));
        const QString plugin = config.value(QStringLiteral("library"), QStringLiteral("org.kde.breeze")).toString();
        const auto data = KPluginMetaData::findPluginById(QStringLiteral("org.kde.kdecoration3"), plugin);
        const QVariantMap args{{QStringLiteral("bridge"), QVariant::fromValue<DecorationBridge *>(this)}, {QStringLiteral("theme"), config.value(QStringLiteral("theme"))}};
        auto result = KPluginFactory::instantiatePlugin<Decoration>(data, this, {args});
        decoration = result.plugin;
        if (!decoration) return false;
        decoration->setSettings(std::make_shared<DecorationSettings>(this));
        connect(decoration, &Decoration::nextStateChanged, decoration, [decoration = decoration](const std::shared_ptr<DecorationState> &state) { decoration->apply(state); }, Qt::QueuedConnection);
        decoration->create();
        if (!decoration->init()) return false;
        decoration->apply(decoration->nextState());
        setProperty("nativeDecorationTheme", plugin);
        for (auto *group : decoration->findChildren<DecorationButtonGroup *>()) {
            if (group->buttons().size() > 1) setProperty("nativeButtonSpacing", qRound(group->spacing()));
            if (!group->buttons().isEmpty())
                setProperty("nativeButtonTop", qMax(property("nativeButtonTop").toInt(), qRound(group->pos().y())));
        }
        if (w->testAttribute(Qt::WA_TranslucentBackground)) {
            frame = new FrameOverlay(w);
            frame->setObjectName(QStringLiteral("nativeFrameOverlay"));
            setProperty("nativeFrame", true);
            connect(decoration, &Decoration::currentStateChanged, this, &Session::updateFrame);
            connect(decoration, &Decoration::shadowChanged, this, [this] { queueShadow(); });
            updateFrame();
            queueShadow();
        }
        return true;
    }
    Decoration *decoration = nullptr;
    WindowClient *windowClient = nullptr;
protected:
    bool eventFilter(QObject *watched, QEvent *event) override {
        if (watched == w && decoration) {
            auto *client = decoration->window();
            switch (event->type()) {
            case QEvent::ActivationChange: Q_EMIT client->activeChanged(w->isActiveWindow()); break;
            case QEvent::WindowTitleChange: Q_EMIT client->captionChanged(w->windowTitle()); break;
            case QEvent::WindowIconChange: Q_EMIT client->iconChanged(w->windowIcon()); break;
            case QEvent::Resize:
                Q_EMIT client->widthChanged(w->width());
                Q_EMIT client->heightChanged(w->height());
                updateFrame();
                break;
            case QEvent::Show:
            case QEvent::WinIdChange:
                queueShadow();
                break;
            case QEvent::DevicePixelRatioChange:
                Q_EMIT client->scaleChanged();
                Q_EMIT client->nextScaleChanged();
                queueShadow();
                break;
            case QEvent::WindowStateChange:
                Q_EMIT client->maximizedChanged(w->isMaximized());
                updateFrame();
                queueShadow();
                break;
            default: break;
            }
        }
#ifdef EVERYWHERE_KDE_SHADOW
        if (watched == shadowWindow && event->type() == QEvent::PlatformSurface) {
            const auto *surface = static_cast<QPlatformSurfaceEvent *>(event);
            if (surface->surfaceEventType() == QPlatformSurfaceEvent::SurfaceAboutToBeDestroyed) shadow.destroy();
            else queueShadow();
        }
#endif
        return DecorationBridge::eventFilter(watched, event);
    }
private:
    void updateFrame() {
        if (!frame || !w) return;
        const bool visible = !w->isMaximized() && !w->isFullScreen();
        const auto outline = decoration->borderOutline();
        frame->setFrame(outline.isNull() ? decoration->borderRadius() : outline.radius(), outline);
        frame->setGeometry(w->rect());
        frame->setVisible(visible);
        if (visible) frame->raise();
    }

    void queueShadow() {
#ifdef EVERYWHERE_KDE_SHADOW
        if (!frame || shadowQueued) return;
        shadowQueued = true;
        QTimer::singleShot(0, this, [this] {
            shadowQueued = false;
            updateShadow();
        });
#endif
    }

#ifdef EVERYWHERE_KDE_SHADOW
    void updateShadow() {
        QWindow *window = w ? w->windowHandle() : nullptr;
        if (shadowWindow != window) {
            if (shadowWindow) shadowWindow->removeEventFilter(this);
            shadowWindow = window;
            if (window) window->installEventFilter(this);
        }
        const auto source = decoration->shadow();
        const bool usable = window && window->handle() && !w->isMaximized() && !w->isFullScreen() && source;
        if (usable && shadow.isCreated() && shadow.window() == window && appliedShadow == source) return;
        shadow.destroy();
        appliedShadow.reset();
        if (!usable) return;
        const QImage atlas = source->shadow();
        if (atlas.isNull()) return;
        // The decoration reports logical tile geometry, while the atlas is stored in pixels.
        const auto tile = [&](const QRectF &geometry) {
            const qreal scale = atlas.devicePixelRatio();
            const QRect pixels = QRectF(geometry.topLeft() * scale, geometry.size() * scale).toRect();
            if (pixels.isEmpty() || !atlas.rect().contains(pixels)) return KWindowShadowTile::Ptr();
            auto part = KWindowShadowTile::Ptr::create();
            part->setImage(atlas.copy(pixels));
            return part;
        };
        shadow.setWindow(window);
        shadow.setPadding(source->padding().toMargins());
        shadow.setTopTile(tile(source->topGeometry()));
        shadow.setTopRightTile(tile(source->topRightGeometry()));
        shadow.setRightTile(tile(source->rightGeometry()));
        shadow.setBottomRightTile(tile(source->bottomRightGeometry()));
        shadow.setBottomTile(tile(source->bottomGeometry()));
        shadow.setBottomLeftTile(tile(source->bottomLeftGeometry()));
        shadow.setLeftTile(tile(source->leftGeometry()));
        shadow.setTopLeftTile(tile(source->topLeftGeometry()));
        if (shadow.create()) appliedShadow = source;
    }

    KWindowShadow shadow;
    std::shared_ptr<DecorationShadow> appliedShadow;
    QPointer<QWindow> shadowWindow;
    bool shadowQueued = false;
#endif
    QPointer<FrameOverlay> frame;
    QPointer<QWidget> w;
    void (*menu)(void *, const QPoint &);
    void *context;
};
class Control final : public QAbstractButton {
public:
    Control(DecorationButton *button, WindowClient *client, QWidget *parent) : QAbstractButton(parent), button(button), client(client) {
        setFocusPolicy(Qt::NoFocus); setMouseTracking(true); setAttribute(Qt::WA_Hover); setCursor(Qt::ArrowCursor);
        setProperty("nativeDecorationControl", true);
        connect(button->decoration(), &Decoration::damaged, this, qOverload<>(&QWidget::update));
        connect(button, &DecorationButton::geometryChanged, this, [this] { updateGeometry(); update(); });
        connect(this, &QAbstractButton::clicked, button, [this, button] {
            this->client->menuPosition = mapToGlobal(rect().center());
            Q_EMIT button->clicked(Qt::LeftButton);
        });
    }
    QSize sizeHint() const override { return button ? button->size().toSize() : QSize(24, 24); }
protected:
    void paintEvent(QPaintEvent *) override {
        if (!button) return;
        QPainter painter(this); painter.translate((width() - button->size().width()) / 2 - button->geometry().x(), (height() - button->size().height()) / 2 - button->geometry().y());
        button->paint(&painter, button->geometry());
    }
    bool event(QEvent *event) override {
        if (!button) return QAbstractButton::event(event);
        if (event->type() == QEvent::ContextMenu) { event->accept(); return true; }
        if (event->type() == QEvent::HoverEnter || event->type() == QEvent::HoverLeave || event->type() == QEvent::HoverMove) {
            auto *source = static_cast<QHoverEvent *>(event);
            QHoverEvent translated(event->type(), source->position() + button->geometry().topLeft(), source->globalPosition(), QPointF(source->oldPos()) + button->geometry().topLeft(), source->modifiers());
            QApplication::sendEvent(button, &translated); return true;
        }
        if (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonRelease || event->type() == QEvent::MouseButtonDblClick || event->type() == QEvent::MouseMove) {
            auto *source = static_cast<QMouseEvent *>(event);
            if (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonRelease)
                client->menuPosition = source->globalPosition().toPoint();
            if (event->type() == QEvent::MouseButtonPress && source->button() == Qt::RightButton && !button->acceptedButtons().testFlag(Qt::RightButton)) {
                button->decoration()->requestShowWindowMenu(button->geometry().toRect()); return true;
            }
            QMouseEvent translated(event->type(), source->position() + button->geometry().topLeft(), source->globalPosition(), source->button(), source->buttons(), source->modifiers());
            QApplication::sendEvent(button, &translated); return true;
        }
        return QAbstractButton::event(event);
    }
private:
    QPointer<DecorationButton> button;
    WindowClient *client;
};
QObject *create(QWidget *window, QObject *parent, void (*menu)(void *, const QPoint &), void *context) {
    auto session = std::make_unique<Session>(window, parent, menu, context);
    return session->start() ? session.release() : nullptr;
}
QAbstractButton *makeButton(QObject *object, int kind, QWidget *parent) {
    auto *session = static_cast<Session *>(object);
    const auto type = kind == 0 ? DecorationButtonType::Menu : kind == 1 ? DecorationButtonType::Minimize : kind == 4 ? DecorationButtonType::Close : DecorationButtonType::Maximize;
    for (auto *button : session->decoration->findChildren<DecorationButton *>()) if (button->type() == type) return new Control(button, session->windowClient, parent);
    return nullptr;
}
const NativeTitleApi api{2, create, makeButton};
}
extern "C" Q_DECL_EXPORT const NativeTitleApi *everywhere_native_title_api() { return &api; }
