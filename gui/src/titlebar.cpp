#include "titlebar.h"
#include "nativetitleapi.h"
#include <QFileSystemWatcher>
#include <QLibrary>
#include <QLocalSocket>
#include <QTimer>
#include <utility>
#include <QStylePainter>
#include <QStyleOptionToolButton>
#include <QApplication>
#include <QCoreApplication>
#include <QEvent>
#include <QFile>
#ifdef Q_OS_WIN
#include <QFontDatabase>
#endif
#include <QFontMetrics>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QProcess>
#include <QResizeEvent>
#include <QSettings>
#include <QStandardPaths>
#include <QStyle>
#include <QWindow>

#ifdef EVERYWHERE_WAYLAND_MENU
#include <qpa/qplatformnativeinterface.h>
#include <QtWaylandClient/private/qwaylanddisplay_p.h>
#include <QtWaylandClient/private/qwaylandinputdevice_p.h>
#include <QtWaylandClient/private/wayland-xdg-shell-client-protocol.h>
#include <QtWaylandClient/private/qwaylandshellsurface_p.h>
#include <QtWaylandClient/private/qwaylandwindow_p.h>
#endif

namespace {
// What a handle at these edges looks like under the pointer.
Qt::CursorShape cursorFor(Qt::Edges edges) {
    const bool horizontal = edges & (Qt::LeftEdge | Qt::RightEdge), vertical = edges & (Qt::TopEdge | Qt::BottomEdge);
    if (horizontal && vertical)
        return ((edges & Qt::LeftEdge) && (edges & Qt::TopEdge)) || ((edges & Qt::RightEdge) && (edges & Qt::BottomEdge)) ? Qt::SizeFDiagCursor : Qt::SizeBDiagCursor;
    return horizontal ? Qt::SizeHorCursor : Qt::SizeVerCursor;
}

class Grip final : public QWidget {
public:
    Grip(QWidget *window, Qt::Edges edges) : QWidget(window), m_edges(edges) {
        setCursor(cursorFor(edges));
        setObjectName(QStringLiteral("resizeGrip"));
        setProperty("edges", static_cast<int>(edges));
        hide();
    }
protected:
    void mousePressEvent(QMouseEvent *event) override {
        if (event->button() == Qt::LeftButton && window() && window()->windowHandle()) window()->windowHandle()->startSystemResize(m_edges);
    }
private:
    Qt::Edges m_edges;
};

// "r,g,b" as KDE writes colors.
QColor kdeColor(const QSettings &settings, const QString &key) {
    const QVariant value = settings.value(key);
    QStringList parts = value.toStringList();
    if (parts.size() == 1) parts = parts.first().split(QLatin1Char(','));
    if (parts.size() != 3) return {};
    bool a = false, b = false, c = false;
    const int r = parts[0].trimmed().toInt(&a), g = parts[1].trimmed().toInt(&b), bl = parts[2].trimmed().toInt(&c);
    return a && b && c ? QColor(r, g, bl) : QColor();
}

// The optional module uses the installed KDE decoration plugin, without linking the GUI to KDE.
const NativeTitleApi *nativeTitleApi() {
#ifdef Q_OS_LINUX
    static const NativeTitleApi *api = []() -> const NativeTitleApi * {
        const QString address = qEnvironmentVariable("DBUS_SESSION_BUS_ADDRESS");
        if (address.startsWith(QStringLiteral("unix:path="))) {
            QLocalSocket bus;
            bus.connectToServer(address.mid(10).section(QLatin1Char(','), 0, 0));
            if (!bus.waitForConnected(100)) return nullptr;
        }
        const QString root = QCoreApplication::applicationDirPath();
        for (const QString &path : {root + QStringLiteral("/native-decoration/libeverywhere-native-title.so"),
                                   root + QStringLiteral("/../lib/everywhere/libeverywhere-native-title.so"),
                                   root + QStringLiteral("/../gui/native-decoration/libeverywhere-native-title.so")}) {
            QLibrary module(path);
            module.setLoadHints(QLibrary::PreventUnloadHint);
            const auto entry = reinterpret_cast<NativeTitleEntry>(module.resolve("everywhere_native_title_api"));
            if (entry && (entry()->version == 1 || entry()->version == 2)) return entry();
        }
        return nullptr;
    }();
    return api;
#else
    return nullptr;
#endif
}

// Opens the desktop's own window menu where the compositor offers one (Wayland's xdg-shell does, through Qt's client).
bool nativeWindowMenu(QWindow *window, const QPoint &global) {
#ifdef EVERYWHERE_WAYLAND_MENU
    if (QGuiApplication::platformName() != QLatin1String("wayland") || !window || !window->handle()) return false;
    auto *surface = static_cast<QtWaylandClient::QWaylandWindow *>(window->handle());
    QtWaylandClient::QWaylandShellSurface *shell = surface->shellSurface();
    QtWaylandClient::QWaylandInputDevice *seat = surface->display() ? surface->display()->lastInputDevice() : nullptr;
    if (!shell || !seat) return false;
    auto *toplevel = static_cast<xdg_toplevel *>(QGuiApplication::platformNativeInterface()->nativeResourceForWindow("xdg_toplevel", window));
    if (!toplevel) return shell->showWindowMenu(seat);
    // A tooltip can clear Qt's cached pointer position before the decoration delivers its menu request.
    const QPoint point = window->mapFromGlobal(global);
    xdg_toplevel_show_window_menu(toplevel, seat->wl_seat(), seat->serial(), point.x(), point.y());
    return true;
#else
    Q_UNUSED(window);
    Q_UNUSED(global);
    return false;
#endif
}
}

bool updateWaylandWindowFlag(QWidget *widget, Qt::WindowType flag, bool enabled) {
#if defined(EVERYWHERE_WAYLAND_MENU) && QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
    if (!widget->isVisible() || !QGuiApplication::platformName().startsWith(QLatin1String("wayland"))) return false;
    auto *window = widget->windowHandle();
    if (!window || !window->handle()) return false;
    if (flag == Qt::FramelessWindowHint) {
        auto *native = static_cast<QtWaylandClient::QWaylandWindow *>(window->handle());
        bool canRestoreDecoration = false;
        for (const auto &global : native->display()->globals()) {
            if (global.interface == QLatin1String("zxdg_decoration_manager_v1")) {
                canRestoreDecoration = global.version >= 2;
                break;
            }
        }
        if (!canRestoreDecoration) return false;
    } else if (flag != Qt::WindowStaysOnTopHint) {
        return false;
    }
    const Qt::WindowFlags flags = widget->windowFlags().setFlag(flag, enabled);
    // QWidget::setWindowFlag hides the toplevel. Apply the same flags to the live QWindow instead.
    widget->overrideWindowFlags(flags);
    window->setFlags(flags);
    return true;
#else
    Q_UNUSED(widget);
    Q_UNUSED(flag);
    Q_UNUSED(enabled);
    return false;
#endif
}

// ---- the desktop's title bar ------------------------------------------------------------------------------------

TitleTheme TitleTheme::kde(const QString &kwinrc, const QString &kdeglobals) {
    TitleTheme t;
    t.kind = Kde;
    auto letters = [](const QString &text) {
        QStringList out;
        for (const QChar c : text) {
            switch (c.toLatin1()) {
            case 'M': out << QStringLiteral("menu"); break;
            case 'I': out << QStringLiteral("minimize"); break;
            case 'A': out << QStringLiteral("maximize"); break;
            case 'X': out << QStringLiteral("close"); break;
            default: break;  // help, keep above and the rest have no button here
            }
        }
        return out;
    };
    QString left = QStringLiteral("M"), right = QStringLiteral("HIAX");
    if (!kwinrc.isEmpty() && QFile::exists(kwinrc)) {
        const QSettings rc(kwinrc, QSettings::IniFormat);
        left = rc.value(QStringLiteral("org.kde.kdecoration2/ButtonsOnLeft"), left).toString();
        right = rc.value(QStringLiteral("org.kde.kdecoration2/ButtonsOnRight"), right).toString();
    }
    t.left = letters(left);
    t.right = letters(right);
    if (!kdeglobals.isEmpty() && QFile::exists(kdeglobals)) {
        const QSettings g(kdeglobals, QSettings::IniFormat);
        t.activeBackground = kdeColor(g, QStringLiteral("WM/activeBackground"));
        t.activeForeground = kdeColor(g, QStringLiteral("WM/activeForeground"));
        t.inactiveBackground = kdeColor(g, QStringLiteral("WM/inactiveBackground"));
        t.inactiveForeground = kdeColor(g, QStringLiteral("WM/inactiveForeground"));
    }
    return t;
}

TitleTheme TitleTheme::gnome(const QString &layout) {
    TitleTheme t;
    t.kind = Gnome;
    const QString text = layout.isEmpty() ? QStringLiteral("appmenu:close") : layout;
    const QStringList sides = text.split(QLatin1Char(':'));
    auto names = [](const QString &side) {
        QStringList out;
        for (const QString &name : side.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
            const QString n = name.trimmed();
            // The app menu of GNOME is not a window icon: it has no button here.
            if (n == QLatin1String("minimize") || n == QLatin1String("maximize") || n == QLatin1String("close")) out << n;
        }
        return out;
    };
    t.left = names(sides.value(0));
    t.right = names(sides.value(1));
    return t;
}

TitleTheme TitleTheme::detect() {
    const QString desktop = qEnvironmentVariable("XDG_CURRENT_DESKTOP").toLower();
    if (desktop.contains(QLatin1String("kde")))
        return kde(QStandardPaths::locate(QStandardPaths::GenericConfigLocation, QStringLiteral("kwinrc")), QStandardPaths::locate(QStandardPaths::GenericConfigLocation, QStringLiteral("kdeglobals")));
    if (desktop.contains(QLatin1String("gnome")) || desktop.contains(QLatin1String("unity")) || desktop.contains(QLatin1String("budgie"))) {
        QProcess gsettings;
        gsettings.start(QStringLiteral("gsettings"), {QStringLiteral("get"), QStringLiteral("org.gnome.desktop.wm.preferences"), QStringLiteral("button-layout")});
        QString layout;
        if (gsettings.waitForFinished(1000) && gsettings.exitCode() == 0) layout = QString::fromUtf8(gsettings.readAllStandardOutput()).trimmed().remove(QLatin1Char('\''));
        return gnome(layout);
    }
    TitleTheme t;
    t.left = {QStringLiteral("menu")};
    t.right = {QStringLiteral("minimize"), QStringLiteral("maximize"), QStringLiteral("close")};
    return t;
}

// ---- the buttons ---------------------------------------------------------------------------------------------------

TitleButton::TitleButton(Kind kind, const TitleTheme *theme, QWidget *parent) : QAbstractButton(parent), m_kind(kind), m_theme(theme) {
    setFocusPolicy(Qt::NoFocus);
    setCursor(Qt::ArrowCursor);
    setKind(kind);
}

void TitleButton::setKind(Kind kind) {
    m_kind = kind;
    setObjectName(kind == Menu ? QStringLiteral("titleIcon") : kind == Minimize ? QStringLiteral("titleMinimize") : kind == Close ? QStringLiteral("titleClose") : QStringLiteral("titleMaximize"));
    setToolTip(kind == Menu ? QString() : kind == Minimize ? tr("Minimize") : kind == Maximize ? tr("Maximize") : kind == Restore ? tr("Restore") : tr("Close"));
    update();
}

QSize TitleButton::sizeHint() const {
    if (m_nativeControl) return m_nativeControl->sizeHint();
#ifdef Q_OS_WIN
    // Windows 11 caption buttons: 46 units wide, as tall as the bar.
    if (m_kind != Menu) {
        // The buttons sit in a corner container of the menu bar; the bar's height is the one to fill.
        const QWidget *bar = parentWidget();
        for (const QWidget *w = parentWidget(); w; w = w->parentWidget())
            if (qobject_cast<const QMenuBar *>(w)) { bar = w; break; }
        return QSize(46, bar && bar->height() > 0 ? bar->height() : 32);
    }
#endif
    const int icon = style()->pixelMetric(QStyle::PM_SmallIconSize, nullptr, this);
    return QSize(icon + 8, icon + 8);
}

void TitleButton::paintEvent(QPaintEvent *) {
    if (m_nativeControl) return;
#ifdef Q_OS_WIN
    // Windows 11 caption buttons: a glyph from the Fluent icon font on a flat hover or press fill.
    if (m_kind != Menu) {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setRenderHint(QPainter::TextAntialiasing, true);
        const QColor windowText = palette().color(QPalette::WindowText);
        const bool down = isDown() || m_ncDown;
        const bool hover = underMouse() || m_ncHover;
        QColor background;
        QColor glyphColor = windowText;
        if (!m_active) glyphColor.setAlphaF(0.36);
        bool filled = false;
        if (m_kind == Close) {
            if (down) {
                background = QColor(0xC4, 0x2B, 0x1C);
                background.setAlphaF(0.90);
                glyphColor = Qt::white;
                glyphColor.setAlphaF(0.70);
                filled = true;
            } else if (hover) {
                background = QColor(0xC4, 0x2B, 0x1C);
                glyphColor = Qt::white;
                filled = true;
            }
        } else if (down) {
            background = windowText;
            background.setAlphaF(0.04);
            filled = true;
        } else if (hover) {
            background = windowText;
            background.setAlphaF(0.06);
            filled = true;
        }
        if (filled) painter.fillRect(rect(), background);
        static const QString family = [] {
            const QStringList families = QFontDatabase::families();
            return families.contains(QStringLiteral("Segoe Fluent Icons")) ? QStringLiteral("Segoe Fluent Icons") : QStringLiteral("Segoe MDL2 Assets");
        }();
        QFont font(family);
        font.setPixelSize(10);
        painter.setFont(font);
        painter.setPen(glyphColor);
        ushort code = 0;
        switch (m_kind) {
        case Minimize: code = 0xE921; break;
        case Maximize: code = 0xE922; break;
        case Restore: code = 0xE923; break;
        case Close: code = 0xE8BB; break;
        case Menu: break;
        }
        painter.drawText(rect(), Qt::AlignCenter, QString(QChar(code)));
        return;
    }
#endif
    QStylePainter painter(this);
    QStyleOptionToolButton option;
    option.initFrom(this);
    option.state |= QStyle::State_Enabled | QStyle::State_AutoRaise;
    if (isDown()) option.state |= QStyle::State_Sunken;
    if (underMouse() || isDown()) painter.drawPrimitive(QStyle::PE_PanelButtonTool, option);
    const QStyle::StandardPixmap glyph = m_kind == Minimize ? QStyle::SP_TitleBarMinButton :
        m_kind == Maximize ? QStyle::SP_TitleBarMaxButton : m_kind == Restore ? QStyle::SP_TitleBarNormalButton : QStyle::SP_TitleBarCloseButton;
    const QIcon icon = m_kind == Menu ? window()->windowIcon() : style()->standardIcon(glyph, &option, this);
    const int size = style()->pixelMetric(QStyle::PM_SmallIconSize, &option, this);
    icon.paint(&painter, QRect((width() - size) / 2, (height() - size) / 2, size, size), Qt::AlignCenter, QIcon::Normal);
}

void TitleButton::setNativeControl(QAbstractButton *control) {
    m_nativeControl = control;
    if (!control) return;
    control->setGeometry(rect());
    control->show();
    setProperty("nativeDecorationControl", true);
}

#ifdef Q_OS_WIN
void TitleButton::setNonClientState(bool hover, bool down) {
    if (hover == m_ncHover && down == m_ncDown) return;
    m_ncHover = hover;
    m_ncDown = down;
    update();
}
#endif

bool TitleButton::event(QEvent *event) {
    if (event->type() == QEvent::LayoutRequest && m_nativeControl) setFixedSize(m_nativeControl->sizeHint());
    return QAbstractButton::event(event);
}

void TitleButton::resizeEvent(QResizeEvent *event) {
    QAbstractButton::resizeEvent(event);
    if (m_nativeControl) m_nativeControl->setGeometry(rect());
}

// ---- the bar ---------------------------------------------------------------------------------------------------------

TitleMenuBar::TitleMenuBar(QWidget *window) : QMenuBar(window), m_window(window) {
    setObjectName(QStringLiteral("titleMenuBar"));
    setContextMenuPolicy(Qt::CustomContextMenu);
    m_theme = TitleTheme::detect();
    m_left = new QWidget(this);
    auto *left = new QHBoxLayout(m_left);
    left->setContentsMargins(4, 0, 2, 0);
    left->setSpacing(0);
    m_right = new QWidget(this);
    auto *right = new QHBoxLayout(m_right);
    right->setContentsMargins(0, 0, 4, 0);
    right->setSpacing(0);
    m_left->hide();
    m_right->hide();
    auto *watcher = new QFileSystemWatcher(this);
    auto *reload = new QTimer(this);
    reload->setSingleShot(true); reload->setInterval(150);
    const QString config = QStandardPaths::writableLocation(QStandardPaths::ConfigLocation);
    auto watchFiles = [watcher, config] {
        bool added = false;
        for (const QString &name : {QStringLiteral("kwinrc"), QStringLiteral("kdeglobals"), QStringLiteral("breezerc")}) {
            const QString path = config + QLatin1Char('/') + name;
            if (QFile::exists(path) && !watcher->files().contains(path)) { watcher->addPath(path); added = true; }
        }
        return added;
    };
    watchFiles();
    watcher->addPath(config);
    connect(watcher, &QFileSystemWatcher::fileChanged, reload, qOverload<>(&QTimer::start));
    connect(watcher, &QFileSystemWatcher::directoryChanged, this, [watchFiles, reload] { if (watchFiles()) reload->start(); });
    connect(reload, &QTimer::timeout, this, [this, watchFiles] { watchFiles(); setTheme(TitleTheme::detect()); });
}

bool TitleMenuBar::supportsThemedFrame() const {
    return m_theme.kind == TitleTheme::Kde && nativeTitleApi() && nativeTitleApi()->version >= 2;
}

bool TitleMenuBar::hasThemedFrame() const {
    return m_nativeSession && m_nativeSession->property("nativeFrame").toBool();
}

void TitleMenuBar::setTheme(const TitleTheme &theme) {
    m_theme = theme;
    buildButtons();
    applyColors();
    update();
}

// The buttons the desktop's layout asks for, on the sides it puts them.
void TitleMenuBar::buildButtons() {
    // The sides leave the bar while they are filled again, as they came in the first time: the bar places them on entry.
    setCornerWidget(nullptr, Qt::TopLeftCorner);
    setCornerWidget(nullptr, Qt::TopRightCorner);
    m_left->hide();
    m_right->hide();
    qDeleteAll(std::exchange(m_buttons, {}));
    delete m_nativeSession;
    m_nativeSession = nullptr;
    if (m_integrated && m_theme.kind == TitleTheme::Kde)
        if (const auto *api = nativeTitleApi()) m_nativeSession = api->create(m_window, this, [](void *context, const QPoint &global) {
            static_cast<TitleMenuBar *>(context)->showWindowMenu(global);
        }, this);
    const int spacing = m_nativeSession ? m_nativeSession->property("nativeButtonSpacing").toInt() : 0;
    for (auto *side : {m_left, m_right}) {
        auto *layout = static_cast<QHBoxLayout *>(side->layout());
        layout->setSpacing(spacing);
    }
    auto fill = [this](QWidget *side, const QStringList &names) {
        auto *layout = static_cast<QHBoxLayout *>(side->layout());
        for (const QString &name : names) {
            TitleButton::Kind kind = name == QLatin1String("menu") ? TitleButton::Menu : name == QLatin1String("minimize") ? TitleButton::Minimize : name == QLatin1String("maximize") ? TitleButton::Maximize : TitleButton::Close;
            auto *button = new TitleButton(kind, &m_theme, side);
            if (m_nativeSession) button->setNativeControl(nativeTitleApi()->button(m_nativeSession, static_cast<int>(kind), button));
            button->setFixedSize(button->sizeHint());
            layout->addWidget(button, 0, Qt::AlignVCenter);
            if (kind == TitleButton::Menu) {
                button->setContextMenuPolicy(Qt::CustomContextMenu);
                connect(button, &QWidget::customContextMenuRequested, this, [this, button](const QPoint &point) { showWindowMenu(button->mapToGlobal(point)); });
            }
            m_buttons << button;
            switch (kind) {
            case TitleButton::Menu: connect(button, &QAbstractButton::clicked, this, [this, button] { showWindowMenu(button->mapToGlobal(QPoint(0, button->height()))); }); break;
            case TitleButton::Minimize: connect(button, &QAbstractButton::clicked, this, [this] { m_window->showMinimized(); }); break;
            case TitleButton::Maximize: connect(button, &QAbstractButton::clicked, this, [this] { toggleMaximized(); }); break;
            case TitleButton::Close: connect(button, &QAbstractButton::clicked, this, [this] { m_window->close(); }); break;
            case TitleButton::Restore: break;
            }
        }
    };
    fill(m_left, m_theme.left);
    fill(m_right, m_theme.right);
    for (TitleButton *b : std::as_const(m_buttons)) b->setActiveLook(m_active);
    syncWindowState();
    if (m_integrated) {
        // The sides were filled again: they take their new size before the bar places them.
        for (QWidget *side : {m_left, m_right}) {
            side->layout()->activate();
            side->adjustSize();
        }
        setCornerWidget(m_left->layout()->count() > 0 ? m_left : nullptr, Qt::TopLeftCorner);
        setCornerWidget(m_right->layout()->count() > 0 ? m_right : nullptr, Qt::TopRightCorner);
        m_left->setVisible(m_left->layout()->count() > 0);
        m_right->setVisible(m_right->layout()->count() > 0);
        updateGeometry();
    }
}

TitleButton *TitleMenuBar::button(TitleButton::Kind kind) const {
    for (TitleButton *b : m_buttons) {
        if (b->kind() == kind) return b;
        if (kind == TitleButton::Maximize && b->kind() == TitleButton::Restore) return b;
    }
    return nullptr;
}

QAbstractButton *TitleMenuBar::maximizeButton() const { return button(TitleButton::Maximize); }

void TitleMenuBar::setIntegrated(bool on) {
    if (on == m_integrated && !m_buttons.isEmpty() == on) return;
    m_integrated = on;
    if (on) {
        buildButtons();
    } else {
        setCornerWidget(nullptr, Qt::TopLeftCorner);
        setCornerWidget(nullptr, Qt::TopRightCorner);
        m_left->hide();
        m_right->hide();
        qDeleteAll(std::exchange(m_buttons, {}));
        delete m_nativeSession;
        m_nativeSession = nullptr;
    }
    applyColors();
    updateGeometry();
    update();
}

void TitleMenuBar::syncWindowState() {
    const bool maximized = m_window->isMaximized();
    const int themeTop = m_nativeSession ? m_nativeSession->property("nativeButtonTop").toInt() : 0;
    const int top = maximized ? 2 : qMax(2, themeTop);
    for (auto *side : {m_left, m_right}) {
        auto *layout = side->layout();
        const QMargins margins = layout->contentsMargins();
        layout->setContentsMargins(margins.left(), top, margins.right(), 2);
    }
    if (TitleButton *b = button(TitleButton::Maximize)) b->setKind(maximized ? TitleButton::Restore : TitleButton::Maximize);
}

void TitleMenuBar::setWindowActive(bool active) {
    if (active == m_active) return;
    m_active = active;
    for (TitleButton *b : std::as_const(m_buttons)) b->setActiveLook(active);
    applyColors();
    update();
}

// KDE's own title bar colors (active and not) while this bar is the title bar.
void TitleMenuBar::applyColors() {
    const QColor bg = m_active ? m_theme.activeBackground : m_theme.inactiveBackground;
    const QColor fg = m_active ? m_theme.activeForeground : m_theme.inactiveForeground;
    if (!m_integrated || m_theme.kind != TitleTheme::Kde || !bg.isValid() || !fg.isValid()) {
        setPalette(QPalette());
        setAutoFillBackground(false);
        return;
    }
    QPalette pal = QApplication::palette();
    for (QPalette::ColorGroup group : {QPalette::Active, QPalette::Inactive, QPalette::Disabled}) {
        pal.setColor(group, QPalette::Window, bg);
        pal.setColor(group, QPalette::Button, bg);
        pal.setColor(group, QPalette::Base, bg);
        pal.setColor(group, QPalette::WindowText, fg);
        pal.setColor(group, QPalette::ButtonText, fg);
        pal.setColor(group, QPalette::Text, fg);
    }
    setPalette(pal);
    setAutoFillBackground(true);
}

void TitleMenuBar::toggleMaximized() {
    if (m_window->isMaximized()) m_window->showNormal(); else m_window->showMaximized();
}

void TitleMenuBar::showWindowMenu(const QPoint &global) {
    if (nativeWindowMenu(m_window->windowHandle(), global)) return;
    QMenu menu(this);
    const bool maximized = m_window->isMaximized();
    QAction *restore = menu.addAction(tr("&Restore"), this, [this] { m_window->showNormal(); });
    restore->setEnabled(maximized || m_window->isMinimized());
    QAction *move = menu.addAction(tr("&Move"), this, [this] { if (m_window->windowHandle()) m_window->windowHandle()->startSystemMove(); });
    move->setEnabled(!maximized);
    QAction *size = menu.addAction(tr("&Size"), this, [this] { if (m_window->windowHandle()) m_window->windowHandle()->startSystemResize(Qt::BottomEdge | Qt::RightEdge); });
    size->setEnabled(!maximized);
    menu.addAction(tr("Mi&nimize"), this, [this] { m_window->showMinimized(); });
    QAction *maximize = menu.addAction(tr("Ma&ximize"), this, [this] { m_window->showMaximized(); });
    maximize->setEnabled(!maximized);
    menu.addSeparator();
    menu.addAction(tr("&Close"), QKeySequence(Qt::ALT | Qt::Key_F4), this, [this] { m_window->close(); });
    menu.exec(global);
}

void TitleMenuBar::mousePressEvent(QMouseEvent *event) {
    // QWidget delivers the bar visibility menu through customContextMenuRequested.
    if (event->button() == Qt::RightButton) { event->accept(); return; }
    const QPoint at = event->position().toPoint();
    if (!m_integrated || actionAt(at) || (event->button() != Qt::LeftButton && event->button() != Qt::RightButton)) {
        QMenuBar::mousePressEvent(event);
        return;
    }
    // Two presses close together are a double-click; the system takes over the second press for a move, so ask here.
    const bool second = m_lastPress.isValid() && m_lastPress.msecsTo(QTime::currentTime()) >= 0 && m_lastPress.msecsTo(QTime::currentTime()) <= QApplication::doubleClickInterval() &&
                        (at - m_lastPressAt).manhattanLength() <= QApplication::startDragDistance();
    m_lastPress = second ? QTime() : QTime::currentTime();
    m_lastPressAt = at;
    if (second) {
        toggleMaximized();
        return;
    }
    if (m_window->windowHandle() && !m_window->isFullScreen()) m_window->windowHandle()->startSystemMove();
}

void TitleMenuBar::paintEvent(QPaintEvent *event) {
    // The bar's own background, as the style draws its empty area, drawn into a picture (the native Windows styles
    // paint a theme part over their whole rectangle whatever the painter's clip).
    QStyleOptionMenuItem empty;
    empty.initFrom(this);
    empty.menuItemType = QStyleOptionMenuItem::EmptyArea;
    empty.checkType = QStyleOptionMenuItem::NotCheckable;
    empty.rect = rect();
    QPixmap background(size() * devicePixelRatioF());
    background.setDevicePixelRatio(devicePixelRatioF());
    background.fill(Qt::transparent);
    {
        QPainter onto(&background);
        style()->drawControl(QStyle::CE_MenuBarEmptyArea, &empty, &onto, this);
    }
    // Under all of the bar first: when the bar is taller than its items (a larger font, the fixed bar height on
    // Windows), the rows below the items were left unpainted and the window's lines showed through them.
    {
        QPainter under(this);
        under.drawPixmap(0, 0, background);
    }
    QMenuBar::paintEvent(event);
    // The platform style draws a one-pixel separator between two menus in some places. It belongs to no
    // action and the bar has no separators, so the narrow gaps between the items get the bar's background again.
    {
        QPainter gaps(this);
        QAction *previous = nullptr;
        for (QAction *action : actions()) {
            if (!action->isVisible() || action->isSeparator()) continue;
            if (previous) {
                const QRect left = actionGeometry(previous), right = actionGeometry(action);
                if (right.left() > left.right()) {
                    const QRect gap(left.right(), 0, right.left() - left.right(), height());
                    gaps.drawPixmap(gap, background, QRectF(gap.topLeft() * devicePixelRatioF(), gap.size() * devicePixelRatioF()));
                }
            }
            previous = action;
        }
    }
    if (!m_integrated || !m_showTitle) return;
    // The window's title in the free space between the menus and the buttons.
    int from = 0;
    for (QAction *a : actions())
        if (a->isVisible()) from = qMax(from, actionGeometry(a).right());
    from += 16;
    const int to = (m_right && m_right->isVisible() ? m_right->geometry().left() : width()) - 16;
    if (to - from < 60) return;
    QPainter p(this);
    QColor color = palette().color(QPalette::WindowText);
    color.setAlphaF(0.6);
    p.setPen(color);
    const QString text = QFontMetrics(font()).elidedText(m_window->windowTitle(), Qt::ElideRight, to - from);
    p.drawText(QRect(from, 0, to - from, height()), Qt::AlignCenter, text);
}

void TitleMenuBar::changeEvent(QEvent *event) {
    QMenuBar::changeEvent(event);
#ifdef Q_OS_WIN
    // The window fixes the bar's height from its font (fitTopMargin), but a new application font reaches the bar later, as its own
    // event: started with a larger text size, the bar kept the old height and Qt put every menu in the overflow arrow until the
    // next zoom. The fixed height follows the font here.
    if (event->type() == QEvent::FontChange && !m_integrated && minimumHeight() == maximumHeight())
        setFixedHeight(fixedHeightFor(fontMetrics()));
#endif
    if (event->type() == QEvent::StyleChange || event->type() == QEvent::ApplicationPaletteChange) {
        // Later, not now: QApplication::setStyle sends this while it walks every widget, and rebuilding deletes the buttons it is
        // about to reach (the window crashed at start with the menu bar in the title bar on Windows, where the style is set then).
        QTimer::singleShot(0, this, [this] {
            m_theme = TitleTheme::detect();
            if (m_integrated) buildButtons();
            applyColors();
            update();
        });
    }
    if (event->type() == QEvent::WindowIconChange || event->type() == QEvent::WindowTitleChange) update();
    if (event->type() == QEvent::WindowIconChange)
        if (TitleButton *b = button(TitleButton::Menu)) b->update();
}

// ---- the edges -----------------------------------------------------------------------------------------------------

ResizeGrips::ResizeGrips(QWidget *window) : QObject(window), m_window(window) {
    const Qt::Edges all[] = {Qt::TopEdge | Qt::LeftEdge, Qt::TopEdge, Qt::TopEdge | Qt::RightEdge, Qt::LeftEdge, Qt::RightEdge,
                             Qt::BottomEdge | Qt::LeftEdge, Qt::BottomEdge, Qt::BottomEdge | Qt::RightEdge};
    for (Qt::Edges edges : all) m_grips << new Grip(window, edges);
    window->installEventFilter(this);
}

QWidget *ResizeGrips::grip(Qt::Edges edges) const {
    for (const auto &g : m_grips)
        if (g && g->property("edges").toInt() == static_cast<int>(edges)) return g;
    return nullptr;
}

void ResizeGrips::setActive(bool on) {
    m_active = on;
    place();
}

bool ResizeGrips::eventFilter(QObject *watched, QEvent *event) {
    if (watched == m_window && (event->type() == QEvent::Resize || event->type() == QEvent::WindowStateChange || event->type() == QEvent::Show)) place();
    return false;
}

void ResizeGrips::place() {
    const bool show = m_active && !m_window->isMaximized() && !m_window->isFullScreen();
    const int t = thickness(), w = m_window->width(), h = m_window->height();
    const QRect rects[] = {QRect(0, 0, t, t), QRect(t, 0, w - 2 * t, t), QRect(w - t, 0, t, t), QRect(0, t, t, h - 2 * t),
                           QRect(w - t, t, t, h - 2 * t), QRect(0, h - t, t, t), QRect(t, h - t, w - 2 * t, t), QRect(w - t, h - t, t, t)};
    for (int i = 0; i < m_grips.size(); ++i) {
        QWidget *g = m_grips[i];
        if (!g) continue;
        g->setGeometry(rects[i]);
        g->setVisible(show);
        if (show) g->raise();
    }
}
