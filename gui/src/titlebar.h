#pragma once
#include <QAbstractButton>
#include <QColor>
#include <QMenuBar>
#include <QPointer>
#include <QStringList>
#include <QTime>

class QWidget;

// Update a mapped Wayland toplevel in place when the shell supports it.
bool updateWaylandWindowFlag(QWidget *widget, Qt::WindowType flag, bool enabled);

// How the desktop dresses a title bar: which buttons are where, and (on KDE) the colors of the bar. Read from the
// desktop's own settings, so the bar this window draws for itself looks like the ones the desktop draws.
struct TitleTheme {
    enum Kind { Other, Kde, Gnome };
    Kind kind = Other;
    // "menu" (the window's icon, which opens the window menu), "minimize", "maximize" and "close", in order.
    QStringList left, right;
    // KDE's title bar colors, active and not; invalid ones are left to the palette.
    QColor activeBackground, activeForeground, inactiveBackground, inactiveForeground;

    static TitleTheme detect();
    // From KDE's kwinrc and kdeglobals (the files' paths are given so a test can use its own).
    static TitleTheme kde(const QString &kwinrc, const QString &kdeglobals);
    // From GNOME's button-layout setting ("appmenu:minimize,maximize,close").
    static TitleTheme gnome(const QString &layout);
};

// An integrated title button rendered with the current Qt widget style. Native frames use system buttons.
class TitleButton final : public QAbstractButton {
    Q_OBJECT
public:
    enum Kind { Menu, Minimize, Maximize, Restore, Close };
    TitleButton(Kind kind, const TitleTheme *theme, QWidget *parent);
    Kind kind() const { return m_kind; }
    void setKind(Kind kind);
    void setActiveLook(bool active) { m_active = active; update(); }
    QSize sizeHint() const override;
    void setNativeControl(QAbstractButton *control);
#ifdef Q_OS_WIN
    // The hover and pressed look the window's non-client hit test gives the button (Windows 11 Snap Layouts).
    void setNonClientState(bool hover, bool down);
#endif
protected:
    bool event(QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void enterEvent(QEnterEvent *event) override { QAbstractButton::enterEvent(event); update(); }
    void leaveEvent(QEvent *event) override { QAbstractButton::leaveEvent(event); update(); }
private:
    QPointer<QAbstractButton> m_nativeControl;
    Kind m_kind;
    const TitleTheme *m_theme;
    bool m_active = true;
#ifdef Q_OS_WIN
    bool m_ncHover = false;
    bool m_ncDown = false;
#endif
};

// The window's menu bar. In "title bar" mode it also is the window's title bar: the window's icon and buttons where the
// desktop puts them, the title in the free space if asked, a drag to move, a double-click to maximize and a right-click
// for the bar visibility menu. The icon opens the window menu. ResizeGrips supply the frameless edges.
class TitleMenuBar final : public QMenuBar {
    Q_OBJECT
public:
    explicit TitleMenuBar(QWidget *window);
    // Whether this bar is standing in for the title bar.
    void setIntegrated(bool on);
    bool integrated() const { return m_integrated; }
    // The bar's fixed height on Windows (not as the title bar): its items (the text and 8, winstyle.cpp) stand 1 unit from the top
    // and the bar ends 1 unit below them, so the text has 5 units above and below it, as Everything's menu bar at 100 percent.
    // (A bar that ends less than 1 unit below its items puts every menu in its overflow arrow.)
    static int fixedHeightFor(const QFontMetrics &metrics) { return metrics.height() + 10; }
    bool supportsThemedFrame() const;
    bool hasThemedFrame() const;
    // The window title in the free space (off by default).
    void setShowTitle(bool on) { m_showTitle = on; update(); }
    bool showsTitle() const { return m_showTitle; }
    // Maximized or not: the middle button's glyph and tip follow.
    void syncWindowState();
    // The window is the active one (or not): the bar's colors follow.
    void setWindowActive(bool active);
    // The desktop's way of dressing the bar (tests give their own).
    void setTheme(const TitleTheme &theme);
    const TitleTheme &theme() const { return m_theme; }
    // The button of a kind, if the desktop's layout has one (a maximized window's Maximize button is the Restore one).
    TitleButton *button(TitleButton::Kind kind) const;
    QAbstractButton *minimizeButton() const { return button(TitleButton::Minimize); }
    QAbstractButton *maximizeButton() const;
    QAbstractButton *closeButton() const { return button(TitleButton::Close); }
    QAbstractButton *iconButton() const { return button(TitleButton::Menu); }
    // The window menu (Restore, Move, Size, Minimize, Maximize, Close): the desktop's own where Wayland offers it.
    void showWindowMenu(const QPoint &global);
    // Maximize, or restore a maximized window.
    void toggleMaximized();
protected:
    void mousePressEvent(QMouseEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void changeEvent(QEvent *event) override;
private:
    void buildButtons();
    void applyColors();
    QObject *m_nativeSession = nullptr;
    QWidget *m_window;
    QWidget *m_left = nullptr, *m_right = nullptr;
    QList<TitleButton *> m_buttons;
    TitleTheme m_theme;
    bool m_integrated = false;
    bool m_showTitle = false;
    bool m_active = true;
    QTime m_lastPress;
    QPoint m_lastPressAt;
};

// Eight thin handles along a frameless window's edges and corners, each starting the system's own resize.
class ResizeGrips final : public QObject {
public:
    explicit ResizeGrips(QWidget *window);
    // Shown while the window has no frame of its own and is neither maximized nor full screen.
    void setActive(bool on);
    int thickness() const { return 5; }
    QWidget *grip(Qt::Edges edges) const;
protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
private:
    void place();
    QWidget *m_window;
    QList<QPointer<QWidget>> m_grips;
    bool m_active = false;
};
