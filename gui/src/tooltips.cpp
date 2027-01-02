#include "tooltips.h"
#include "i18n.h"
#include "look.h"
#include <QPalette>
#include <QApplication>
#include <QHelpEvent>
#include <QMouseEvent>
#include <QPointer>
#include <QRegularExpression>
#include <QTimer>
#include <QToolTip>
#include <QWidget>
#include <QMap>
#include <QLabel>
#include <QScreen>
#include <QTextDocument>
#include <QtMath>
#include <optional>

namespace Tooltips {
namespace {
QString html(const QString &plain) {
    QString text = plain.toHtmlEscaped();
    text.replace(QLatin1Char('\n'), QStringLiteral("<br>"));
    return QStringLiteral("<qt>%1</qt>").arg(text);
}
class Controller final : public QObject {
public:
    explicit Controller(QObject *parent) : QObject(parent), m_systemPalette(QApplication::palette()) {
        qApp->installEventFilter(this); m_timer.setSingleShot(true);
        connect(&m_timer, &QTimer::timeout, this, [this] { show(); });
    }
    void provider(QWidget *widget, std::function<QString(const QPoint &)> text) {
        m_providers.insert(widget, std::move(text));
        connect(widget, &QObject::destroyed, this, [this, widget] { m_providers.remove(widget); });
    }
    void dismiss(QWidget *widget) { if (m_widget == widget) clear(); }
    void refresh(QWidget *widget) {
        if (m_widget != widget) return;
        const QString text = textFor(widget, m_position);
        if (text.isEmpty()) { clear(); return; }
        if (text == m_text) return;
        m_text = text;
        if (m_shown && QToolTip::isVisible()) show();
    }
    void configure(Preferences preferences) {
        clear(); m_preferences = preferences;
        QFont font = QApplication::font();
        if (!preferences.fontFamily.isEmpty()) font.setFamily(preferences.fontFamily);
        if (preferences.fontPixels > 0) font.setPixelSize(preferences.fontPixels);
        QToolTip::setFont(font);
        // Set on each popup as well: Windows' popup keeps the font it was made with.
        m_font = !preferences.fontFamily.isEmpty() || preferences.fontPixels > 0 ? std::optional<QFont>(font) : std::nullopt;
    }
private:
    void colors(QLabel *label) {
        if (m_preferences.theme == 2) {
            label->setStyleSheet(QString()); label->setPalette(m_systemPalette); label->adjustSize(); return;
        }
        const QPalette application = m_widget ? m_widget->window()->palette() : QApplication::palette();
        QPalette palette = QToolTip::palette();
        if (m_preferences.theme == 1) {
            palette.setColor(QPalette::ToolTipBase, application.color(QPalette::Window));
            palette.setColor(QPalette::ToolTipText, application.color(QPalette::WindowText));
        }
        label->setPalette(palette);
        const bool dark = application.color(QPalette::Window).lightness() < 128;
        const QString border = Look::hexColorText(dark ? m_preferences.borderDarkColor : m_preferences.borderColor);
        const QString background = Look::hexColorText(dark ? m_preferences.backgroundDarkColor : m_preferences.backgroundColor);
        const QString foreground = Look::hexColorText(dark ? m_preferences.foregroundDarkColor : m_preferences.foregroundColor);
        QString style;
        if (!border.isEmpty()) style += QStringLiteral("border: 1px solid %1; ").arg(border);
        if (!background.isEmpty()) style += QStringLiteral("background-color: %1; ").arg(background);
        if (!foreground.isEmpty()) style += QStringLiteral("color: %1; ").arg(foreground);
        label->setStyleSheet(style);
        label->adjustSize();
    }
    void resultLayout(QLabel *label) {
        QScreen *screen = QGuiApplication::screenAt(m_position);
        if (!screen) screen = QGuiApplication::primaryScreen();
        if (!screen) return;
        const QRect area = screen->availableGeometry();
        const int primaryWidth = QGuiApplication::primaryScreen() ? QGuiApplication::primaryScreen()->geometry().width() : area.width();
        const int limit = qMax(1, qMin(area.width(), m_preferences.maxResultWidth > 0 ? m_preferences.maxResultWidth : primaryWidth));
        const QMargins margins = label->contentsMargins();
        const int horizontal = margins.left() + margins.right() + 2 * label->margin();
        const int vertical = margins.top() + margins.bottom() + 2 * label->margin();
        QTextDocument document; document.setDefaultFont(label->font()); document.setDocumentMargin(0);
        document.setHtml(label->text()); document.setTextWidth(-1);
        const int width = qMin(limit, qCeil(document.idealWidth()) + horizontal);
        document.setTextWidth(qMax(1, width - horizontal));
        label->setWordWrap(true);
        label->setFixedSize(width, qMin(area.height(), qCeil(document.size().height()) + vertical));
        label->move(qBound(area.left(), label->x(), area.right() - label->width() + 1), qBound(area.top(), label->y(), area.bottom() - label->height() + 1));
    }
    bool allowed(QWidget *widget) const {
        const QString key = widget->property("canonicalTooltipKey").toString();
        return (!key.startsWith(QLatin1String("results/")) || m_preferences.results) &&
               (!key.startsWith(QLatin1String("options/")) || m_preferences.options);
    }
    int initial(QWidget *widget) const {
        const QString key = widget->property("canonicalTooltipKey").toString();
        int delay = m_preferences.initial;
        if (key.startsWith(QLatin1String("results/"))) {
            const QVariant detailed = widget->property("tooltipDetailed");
            const bool detail = detailed.isValid() ? detailed.toBool() : key == QLatin1String("results/thumbnails") && m_preferences.detailed;
            const int resultDelay = detail ? m_preferences.detailedInitial : m_preferences.resultInitial;
            if (resultDelay > 0) delay = resultDelay;
        }
        return delay > 0 ? delay : widget->property("tooltipInitialMs").toInt();
    }
    QString textFor(QWidget *widget, const QPoint &position) const {
        const auto found = m_providers.constFind(widget);
        return found == m_providers.cend() ? widget->toolTip() : (*found)(widget->mapFromGlobal(position));
    }
    QWidget *target(QWidget *widget) const {
        while (widget) {
            if (widget->property("canonicalTooltip").toBool()) return widget;
            if (widget->isWindow()) break;
            widget = widget->parentWidget();
        }
        return nullptr;
    }
    void clear(bool preserveReshow = false) {
        const bool warm = preserveReshow && (m_shown || m_reshow);
        m_timer.stop(); if (m_shown) {
            QToolTip::hideText();
            if (m_popup) { m_popup->hide(); m_popup->setStyleSheet(QString()); m_popup->setMinimumSize(0, 0); m_popup->setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX); }
        }
        m_popup.clear();
        m_widget.clear(); m_text.clear(); m_shown = false; m_reshow = warm;
    }
    void hover(QWidget *widget, const QPoint &position) {
        if (!widget || !widget->isEnabled() || !allowed(widget)) { clear(); return; }
        const QString text = textFor(widget, position);
        if (text.isEmpty()) { clear(); return; }
        if (widget != m_widget || text != m_text) {
            const bool reshow = (m_shown && QToolTip::isVisible()) || m_reshow;
            clear(); m_widget = widget; m_text = text;
            m_delay = reshow ? (m_preferences.reshow > 0 ? m_preferences.reshow : widget->property("tooltipReshowMs").toInt()) : initial(widget);
        }
        m_position = position;
        // A hand is never quite still: only a real move on the same item starts the wait again.
        if (!m_shown && (!m_timer.isActive() || (position - m_from).manhattanLength() > 4)) {
            m_from = position;
            m_timer.start(m_delay);
        }
    }
    void show() {
        if (!m_widget || !m_widget->isVisible() || !m_widget->isEnabled() || !allowed(m_widget)) { clear(); return; }
        m_text = textFor(m_widget, m_position);
        if (m_text.isEmpty()) { clear(); return; }
        const bool result = m_widget->property("canonicalTooltipKey").toString().startsWith(QLatin1String("results/"));
        const QString formatted = html(result ? breakable(m_text) : m_text);
        QToolTip::showText(m_position, formatted, m_widget, m_widget->rect(), m_preferences.duration > 0 ? m_preferences.duration : m_widget->toolTipDuration());
        // Keep a guarded public QWidget handle so input cancellation has no delayed-hide grace period.
        // The popup with this text, which may not be visible yet while Windows fades it in.
        for (QWidget *window : QApplication::topLevelWidgets())
            if (window->windowType() == Qt::ToolTip)
                if (auto *label = qobject_cast<QLabel *>(window); label && label->text() == formatted) {
                    m_popup = window;
                    label->setFont(m_font.value_or(QFont()));
                    colors(label);
                    if (result) resultLayout(label);
                    break;
                }
        m_shown = true;
    }
    bool eventFilter(QObject *watched, QEvent *event) override {
        if (event->type() == QEvent::ApplicationPaletteChange) {
            const QPalette current = QApplication::palette();
            if (current != m_systemPalette) { m_systemPalette = current; clear(); }
            return false;
        }
        auto *widget = qobject_cast<QWidget *>(watched);
        if (!widget) return false;
        if (event->type() == QEvent::MouseMove) {
            auto *mouse = static_cast<QMouseEvent *>(event);
            if (mouse->buttons() != Qt::NoButton) { clear(); return false; }
            // A mouse move may bubble to an unmanaged parent after the control sees it.
            QWidget *child = widget->childAt(mouse->position().toPoint());
            hover(target(child ? child : widget), mouse->globalPosition().toPoint());
        } else if (event->type() == QEvent::ToolTip) {
            if (!m_preferences.options && widget->window()->property("optionsTooltipScope").toBool()) { event->accept(); return true; }
            if (QWidget *tip = target(widget)) {
                auto *help = static_cast<QHelpEvent *>(event);
                // A scheduled native delay owns display; suppress Qt's separate wake timer.
                if (m_widget != tip) hover(tip, help->globalPos());
                event->accept(); return true;
            }
        } else if (event->type() == QEvent::EnabledChange && m_widget == widget && !widget->isEnabled()) {
            clear();
        } else if (event->type() == QEvent::ToolTipChange && m_widget == widget) {
            if (textFor(widget, m_position).isEmpty()) clear(); else if (m_shown) show();
        } else if (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonDblClick ||
                   event->type() == QEvent::Wheel || event->type() == QEvent::KeyPress) {
            clear();
        } else if (event->type() == QEvent::WindowDeactivate && m_widget && widget == m_widget->window()) {
            clear();
        } else if ((event->type() == QEvent::Leave || event->type() == QEvent::Hide || event->type() == QEvent::Close) &&
                   m_widget && (widget == m_widget || widget == m_widget->window())) {
            clear(event->type() == QEvent::Leave && widget == m_widget);
        }
        return false;
    }
    QPalette m_systemPalette;
    QPointer<QWidget> m_widget, m_popup;
    QTimer m_timer;
    QPoint m_position, m_from;  // the pointer, and where it was when the wait began
    QString m_text;
    QMap<QWidget *, std::function<QString(const QPoint &)>> m_providers;
    Preferences m_preferences;
    std::optional<QFont> m_font;
    int m_delay = 500;
    bool m_shown = false, m_reshow = false;
};
struct Tip { int id; const char *text; };
const QMap<QString, Tip> &options() {
    static const QMap<QString, Tip> tips = {
#include "optiontips.inc"
    };
    return tips;
}
Controller *controller() {
    auto *existing = qApp->findChild<QObject *>(QStringLiteral("canonicalTooltipController"));
    if (existing) return static_cast<Controller *>(existing);
    auto *created = new Controller(qApp); created->setObjectName(QStringLiteral("canonicalTooltipController"));
    return created;
}
}
QString plain(const QString &text) { return Qt::mightBeRichText(text) ? html(text) : text; }
void set(QWidget *widget, const QString &text, const QString &key, int nativeControlId, Profile profile) {
    controller();
    // Mouse tracking starts the native dwell immediately, including over editable combo children.
    widget->setMouseTracking(true);
    for (QWidget *child : widget->findChildren<QWidget *>()) child->setMouseTracking(true);
    widget->setToolTip(text); widget->setToolTipDuration(profile.duration);
    widget->setProperty("canonicalTooltip", true); widget->setProperty("canonicalTooltipKey", key);
    widget->setProperty("canonicalTooltipSourceId", nativeControlId);
    widget->setProperty("tooltipInitialMs", profile.initial); widget->setProperty("tooltipReshowMs", profile.reshow);
}
void dynamic(QWidget *widget, std::function<QString(const QPoint &)> text, const QString &key, Profile profile) {
    set(widget, {}, key, 0, profile);
    controller()->provider(widget, std::move(text));
}
void dismiss(QWidget *widget) { controller()->dismiss(widget); }
void refresh(QWidget *widget) { controller()->refresh(widget); }
QString breakable(const QString &text) {
    static const QRegularExpression path(QStringLiteral("^(?:[^/\\\\]*: )?(?:/|([A-Za-z]:)?[\\\\/]|\\\\\\\\)"));
    QStringList lines = text.split(QLatin1Char('\n'));
    for (QString &line : lines) {
        const auto match = path.match(line);
        if (!match.hasMatch()) continue;
        const bool windows = line.at(match.capturedEnd() - 1) == QLatin1Char('\\') || !match.captured(1).isEmpty();
        QString out;
        for (qsizetype i = 0; i < line.size(); ++i) {
            const QChar c = line.at(i);
            out += c;
            if (i + 1 == match.capturedEnd(1)) out += QChar(0x2060);  // no break after the drive
            const bool separator = c == QLatin1Char('/') || (windows && c == QLatin1Char('\\'));
            if (separator && i + 1 < line.size() && i + 1 > match.capturedEnd()) out += QChar(0x200b);  // one may be here
        }
        line = out;
    }
    return lines.join(QLatin1Char('\n'));
}
void configure(Preferences preferences) { controller()->configure(preferences); }
bool detailedAt(int mode, bool thumbnails, bool icon, bool text, bool nameColumn) {
    if (mode <= 0 || mode > 4) return false;
    return thumbnails || (mode == 1 ? icon : mode == 2 ? icon || text : mode == 3 ? nameColumn : true);
}
void option(QWidget *widget, const QString &key) {
    const auto found = options().constFind(key);
    if (found != options().cend()) set(widget, I18n::text(found->text), QStringLiteral("options/") + key, found->id);
}
}
