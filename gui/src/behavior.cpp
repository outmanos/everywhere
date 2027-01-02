#include "behavior.h"
#include "files.h"
#include "protocol.h"
#include "editdialogs.h"
#include "resultmodel.h"
#include "resultsaccessible.h"

#include <cmath>
#include <filesystem>

#include <QFontMetricsF>
#include <QApplication>
#include <QAbstractItemView>
#include <QProxyStyle>
#include <QStyleFactory>
#include <QStyleOptionViewItem>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QLocale>
#include <QPainter>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <QStyle>
#include <QTextLayout>
#include <QTextOption>

#include <algorithm>
#include <cerrno>
#include <cstring>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#endif

namespace Behavior {
namespace {
QColor mixed(const QColor &a, const QColor &b, qreal part) {
    return QColor::fromRgbF(a.redF() * (1 - part) + b.redF() * part, a.greenF() * (1 - part) + b.greenF() * part,
                            a.blueF() * (1 - part) + b.blueF() * part);
}

// The result list's two row colors in a dark theme: the lighter is what the darker used to be, and the darker is one shade below it, so
// the list sits a shade darker than the window around it.
constexpr QRgb DarkRow = 0x1e1e1e, DarkAltRow = 0x2d2d2d;
bool darkTheme(const QPalette &palette) { return palette.color(QPalette::Window).lightness() < 128; }

// How bright a color looks, from 0 to 1 (WCAG's relative luminance).
qreal luminance(const QColor &color) {
    const auto part = [](qreal c) { return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4); };
    return 0.2126 * part(color.redF()) + 0.7152 * part(color.greenF()) + 0.0722 * part(color.blueF());
}

class ResultStyle final : public QProxyStyle {
public:
    explicit ResultStyle(QStyle *base) : QProxyStyle(base) {
        setObjectName(QStringLiteral("resultPolicyStyle"));
        // Qt's two Windows styles draw each cell's selection as its own rounded box with gaps between the columns.
        const QString name = base ? base->objectName() : QString();
        m_flat = name.compare(QLatin1String("windows11"), Qt::CaseInsensitive) == 0 || name.compare(QLatin1String("windowsvista"), Qt::CaseInsensitive) == 0;
    }
    // The row backgrounds of a dark theme (the light theme keeps the style's own).
    void drawPrimitive(PrimitiveElement element, const QStyleOption *option, QPainter *painter, const QWidget *widget) const override {
        if (m_flat && element == PE_PanelItemViewRow && darkTheme(option->palette) && !(widget && widget->styleSheet().contains(QLatin1String("background")))) {
            const auto *item = qstyleoption_cast<const QStyleOptionViewItem *>(option);
            painter->fillRect(option->rect, QColor(item && (item->features & QStyleOptionViewItem::Alternate) ? DarkAltRow : DarkRow));
            return;
        }
        QProxyStyle::drawPrimitive(element, option, painter, widget);
    }
    // One flat band across the row, in a tint of the accent color, with the text left as it is (as Explorer does).
    void drawControl(ControlElement element, const QStyleOption *option, QPainter *painter, const QWidget *widget) const override {
        const auto *item = qstyleoption_cast<const QStyleOptionViewItem *>(option);
        if (m_flat && element == CE_ItemViewItem && item && (item->state & (State_Selected | State_MouseOver)) &&
            !(widget && widget->styleSheet().contains(QLatin1String("selection-background-color")))) {
            const QPalette::ColorGroup group = (item->state & State_Active) ? QPalette::Active : QPalette::Inactive;
            // The palette's alternate color is not the one these styles draw (it is white in their dark theme), so it is made from the base.
            QColor base = item->palette.color(group, QPalette::Base);
            const QColor text = item->palette.color(group, QPalette::Text);
            const bool dark = darkTheme(item->palette);
            const bool alternate = item->features & QStyleOptionViewItem::Alternate;
            if (dark) base = QColor(alternate ? DarkAltRow : DarkRow);
            else if (alternate) base = mixed(base, text, 0.05);
            QColor fill = base;
            if (item->state & State_Selected) {
                const QColor accent = item->palette.color(QPalette::Active, QPalette::Highlight);
                fill = (item->state & State_Active) ? (dark ? visibleSelection(mixed(base, accent, 0.9), QColor(DarkAltRow)) : mixed(base, accent, 0.25))
                                                    : mixed(base, text, 0.14);
                if (item->state & State_MouseOver) fill = mixed(fill, text, 0.06);
            } else {
                fill = mixed(base, text, 0.08);
            }
            QStyleOptionViewItem plain(*item);
            plain.state &= ~(State_Selected | State_MouseOver | State_HasFocus);
            plain.features &= ~QStyleOptionViewItem::Alternate;
            plain.backgroundBrush = QBrush(fill);
            painter->fillRect(item->rect, fill);
            QProxyStyle::drawControl(element, &plain, painter, widget);
            return;
        }
        // A background of the row's own fills the cell as well, not a rounded box in it.
        if (m_flat && element == CE_ItemViewItem && item && item->backgroundBrush.style() != Qt::NoBrush) painter->fillRect(item->rect, item->backgroundBrush);
        QProxyStyle::drawControl(element, option, painter, widget);
    }
    int styleHint(StyleHint hint, const QStyleOption *option, const QWidget *widget, QStyleHintReturn *data) const override {
        if (hint == SH_ItemView_ActivateItemOnSingleClick && widget) {
            const int mode = widget->property("resultClickMode").toInt();
            if (mode == 1) return 1;
            if (mode == 2) return 0;
        }
        return QProxyStyle::styleHint(hint, option, widget, data);
    }

    bool flat() const { return m_flat; }

private:
    bool m_flat = false;
};

// Whether a selected row keeps the color of its text, as ResultStyle draws it.
bool keepsTextColor(const QWidget *view) {
    if (!view || view->styleSheet().contains(QLatin1String("selection-background-color"))) return false;
    const auto *style = dynamic_cast<const ResultStyle *>(view->findChild<QProxyStyle *>(QStringLiteral("resultPolicyStyle"), Qt::FindDirectChildrenOnly));
    return style && style->flat();
}
}
QColor visibleSelection(QColor selection, const QColor &background) {
    // The accent color is the user's choice, and a dark one can hardly be told from a dark background.
    constexpr qreal least = 2.5;
    for (int i = 0; i < 50 && (luminance(selection) + 0.05) / (luminance(background) + 0.05) < least; ++i)
        selection = mixed(selection, QColor(Qt::white), 0.04);
    return selection;
}
void configureResultView(QAbstractItemView *view, int clickMode, int underlineMode, bool fullRow, bool rowMouseover) {
    const QString base = QApplication::style()->objectName();
    auto *previous = view->findChild<QProxyStyle *>(QStringLiteral("resultPolicyStyle"), Qt::FindDirectChildrenOnly);
    if (!previous || previous->property("baseStyleName").toString() != base) {
        QStyle *ownedBase = QStyleFactory::create(base);
        if (!ownedBase) ownedBase = QStyleFactory::create(QStringLiteral("Fusion"));
        auto *style = new ResultStyle(ownedBase);
        style->setProperty("baseStyleName", base); style->setParent(view); view->setStyle(style);
        // A child with a style sheet of its own (the header, from Fonts and Colors) keeps the style-sheet style it was given,
        // which draws through the previous style: it gets the new one before the previous is deleted (once a crash when the
        // theme changed between light and dark).
        for (QWidget *child : view->findChildren<QWidget *>())
            if (!child->styleSheet().isEmpty()) child->setStyle(style);
        if (previous) { previous->setObjectName(QString()); previous->deleteLater(); }
    }
    // In a dark theme with Windows' style the empty part of the list is the darker row color too.
    if (const auto *resultStyle = dynamic_cast<const ResultStyle *>(view->style()); resultStyle && resultStyle->flat() && darkTheme(QApplication::palette())) {
        QPalette dark = QApplication::palette();
        dark.setColor(QPalette::Base, QColor(DarkRow));
        view->setPalette(dark);
    } else {
        view->setPalette(QPalette());
    }
    for (QWidget *widget : {static_cast<QWidget *>(view), view->viewport()}) {
        widget->setProperty("resultClickMode", clickMode);
        widget->setProperty("resultUnderlineMode", underlineMode);
        widget->setProperty("resultFullRow", fullRow);
    }
    view->setMouseTracking(rowMouseover || singleClickEnabled(view)); view->viewport()->setMouseTracking(true); view->viewport()->update();
}
bool singleClickEnabled(const QAbstractItemView *view) {
    return view->style()->styleHint(QStyle::SH_ItemView_ActivateItemOnSingleClick, nullptr, view) != 0;
}
void prepareResultOption(QStyleOptionViewItem *option) {
    const QWidget *view = option->widget;
    if (!view || !view->property("resultClickMode").isValid()) return;
    if (option->index.column() != 0) {
        if (!view->property("resultFullRow").toBool()) option->state &= ~(QStyle::State_Selected | QStyle::State_HasFocus);
        return;
    }
    const bool single = view->style()->styleHint(QStyle::SH_ItemView_ActivateItemOnSingleClick, nullptr, view) != 0;
    const int mode = view->property("resultUnderlineMode").toInt();
    option->font.setUnderline(single && (mode == 1 || ((mode == 0 || mode == 3) && (option->state & QStyle::State_MouseOver))));
}
void ResultDelegate::initStyleOption(QStyleOptionViewItem *option, const QModelIndex &index) const {
    QStyledItemDelegate::initStyleOption(option, index); prepareResultOption(option);
    using ResultsAccessible::Table;
    const auto *table = dynamic_cast<const Table *>(option->widget);
    const Table::DropMark mark = table ? table->dropMark(index) : Table::DropMark::None;
    if (mark == Table::DropMark::None) return;
    option->state.setFlag(QStyle::State_Selected, mark == Table::DropMark::Target);
    option->state &= ~(QStyle::State_MouseOver | QStyle::State_HasFocus);
    option->state |= QStyle::State_Active;  // the window files come from is the one in front
    option->palette.setCurrentColorGroup(QPalette::Active);
    const QColor base = option->palette.color(QPalette::Base), text = option->palette.color(QPalette::Text);
    option->backgroundBrush = mark == Table::DropMark::Row ? QBrush(mixed(base, text, base.lightness() < 128 ? 0.19 : 0.1)) : QBrush();
}
void ResultDelegate::paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const {
    QStyledItemDelegate::paint(painter, option, index);
    drawDupeLine(painter, option, index);
}
void drawDupeLine(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) {
    if (!index.data(ResultModel::DupeStartRole).toBool()) return;
    QColor color = option.palette.color(QPalette::Text);
    color.setAlphaF(0.45f);
    painter->save();
    painter->setPen(QPen(color, 0));
    painter->drawLine(option.rect.topLeft(), option.rect.topRight());
    painter->restore();
}


bool hasModifier(const QString &query, const QString &name) {
    const QString want = QString(name).remove(QLatin1Char('-')).toLower() + QLatin1Char(':');
    QString current;
    bool quoted = false;
    for (const QChar c : query + QLatin1Char(' ')) {
        if (c == QLatin1Char('"')) {
            quoted = !quoted;
            current.append(c);
        } else if (c.isSpace() && !quoted) {
            if (current.remove(QLatin1Char('-')).toLower() == want) return true;
            current.clear();
        } else {
            current.append(c);
        }
    }
    return false;
}

QString formatTitle(const QString &format, const QMap<QChar, QString> &values) {
    QString out;
    for (int i = 0; i < format.size(); ++i) {
        const QChar c = format.at(i);
        if (c != QLatin1Char('$') || i + 1 >= format.size()) {
            out.append(c);
            continue;
        }
        const QChar letter = format.at(i + 1);
        if (letter == QLatin1Char('$')) {
            out.append(QLatin1Char('$'));
            ++i;
        } else if (values.contains(letter)) {
            // `$x?{text}`: the text, if $x is not empty. The text may hold other `$` letters.
            if (i + 3 < format.size() && format.at(i + 2) == QLatin1Char('?') && format.at(i + 3) == QLatin1Char('{')) {
                int depth = 1, j = i + 4;
                while (j < format.size() && depth > 0) {
                    if (format.at(j) == QLatin1Char('{')) ++depth;
                    else if (format.at(j) == QLatin1Char('}')) --depth;
                    ++j;
                }
                if (depth == 0) {
                    if (!values.value(letter).isEmpty()) out += formatTitle(format.mid(i + 4, j - 1 - (i + 4)), values);
                    i = j - 1;
                    continue;
                }
            }
            out += values.value(letter);
            ++i;
        } else {
            out.append(c);
        }
    }
    return out;
}

bool startsHidden(bool startup, bool trayIcon, bool runInBackground, bool trayAvailable) {
    return startup && trayIcon && runInBackground && trayAvailable;
}

bool setAutostart(const QString &autostartDir, const QString &command, bool on) {
    const QString path = QDir(autostartDir).filePath(QStringLiteral("everywhere.desktop"));
    if (!on) return !QFile::exists(path) || QFile::remove(path);
    if (!QDir().mkpath(autostartDir)) return false;
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly)) return false;
    f.write(QStringLiteral("[Desktop Entry]\nType=Application\nName=Everywhere\nComment=Find files and folders by name instantly\nExec=%1\nTerminal=false\nX-GNOME-Autostart-enabled=true\n")
                .arg(command)
                .toUtf8());
    return f.commit();
}

#ifdef Q_OS_WIN
bool setRunEntry(const QString &key, const QString &name, const QString &command, bool on) {
    QSettings run(key, QSettings::NativeFormat);
    if (on) run.setValue(name, command);
    else run.remove(name);
    run.sync();
    return run.status() == QSettings::NoError;
}

QString signInCommand(const QString &executable) {
    return QLatin1Char('"') + QDir::toNativeSeparators(executable) + QStringLiteral("\" --startup");
}
#endif

bool setLauncher(const QString &dir, const QString &command, bool on) {
    const QString path = QDir(dir).filePath(QStringLiteral("everywhere.desktop"));
    if (!on) return !QFile::exists(path) || QFile::remove(path);
    if (!QDir().mkpath(dir)) return false;
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly)) return false;
    f.write(QStringLiteral("[Desktop Entry]\nType=Application\nName=Everywhere\nGenericName=File Search\nComment=Find files and folders by name instantly\nExec=%1\nIcon=everywhere\nTerminal=false\nCategories=Utility;FileTools;\n")
                .arg(command)
                .toUtf8());
    if (!f.commit()) return false;
    QFile::setPermissions(path, QFile::permissions(path) | QFileDevice::ExeOwner);
    return true;
}

QString systemDateFormat() {
    QString format = QLocale().dateFormat(QLocale::ShortFormat);
#ifndef Q_OS_WIN
    // (On Windows it is what the user set there, two digits included.)
    if (!format.contains(QLatin1String("yyyy"))) format.replace(QLatin1String("yy"), QLatin1String("yyyy"));
#endif
    return format;
}

QString systemDateTimeFormat(bool seconds) {
    QString time = QLocale().timeFormat(QLocale::ShortFormat);
    if (seconds && !time.contains(QLatin1Char('s'))) time.replace(QLatin1String("mm"), QLatin1String("mm:ss"));
    return systemDateFormat() + QLatin1Char(' ') + time;
}

QString formatDuration(quint64 ms, const QString &format) {
    // d h m s are what is left after the larger unit, padded to their number; [h] is all of it, and SSS the thousandths.
    const auto pad = [](quint64 value, int width) { return QStringLiteral("%1").arg(value, width, 10, QLatin1Char('0')); };
    QString out;
    for (int i = 0; i < format.size();) {
        const bool all = format.at(i) == QLatin1Char('[');
        const int from = all ? i + 1 : i;
        const QChar c = from < format.size() ? format.at(from) : QChar();
        int n = 0;
        while (from + n < format.size() && format.at(from + n) == c) ++n;
        const int end = from + n;
        const quint64 unit = c == QLatin1Char('d') ? 86400000 : c == QLatin1Char('h') ? 3600000 : c == QLatin1Char('m') ? 60000 : c == QLatin1Char('s') ? 1000 : 0;
        const quint64 larger = c == QLatin1Char('h') ? 24 : c == QLatin1Char('d') ? 0 : 60;
        if (unit && (!all || (end < format.size() && format.at(end) == QLatin1Char(']')))) {
            const quint64 value = ms / unit;
            out += pad(all || !larger ? value : value % larger, qMin(n, 9));
            i = all ? end + 1 : end;
        } else if (!all && c == QLatin1Char('S')) {
            out += pad(ms % 1000, 3).left(n);
            i = end;
        } else {
            out += format.at(i++);
        }
    }
    return out;
}
QString formatDate(qint64 fileTime, const QString &format) {
    if (fileTime <= 0) return {};
    // 100-nanosecond ticks since 1970; the time of day in local time, the fraction from the ticks themselves.
    constexpr qint64 epoch = 116444736000000000LL, second = 10000000;
    const qint64 ticks = fileTime - epoch;
    const qint64 seconds = ticks >= 0 ? ticks / second : -((-ticks + second - 1) / second);
    const int fraction = static_cast<int>(ticks - seconds * second);
    const QDateTime when = QDateTime::fromSecsSinceEpoch(seconds);
    const QDate date = when.date();
    const QTime time = when.time();
    const QLocale locale;
    const auto pad = [](qint64 value, int width) { return QStringLiteral("%1").arg(value, width, 10, QLatin1Char('0')); };
    QString out;
    for (int i = 0; i < format.size();) {
        const QChar c = format.at(i);
        // 'text' is written as it is; '' is a quote.
        if (c == QLatin1Char('\'')) {
            if (i + 1 < format.size() && format.at(i + 1) == QLatin1Char('\'')) {
                out += QLatin1Char('\'');
                i += 2;
                continue;
            }
            int j = i + 1;
            while (j < format.size() && format.at(j) != QLatin1Char('\'')) out += format.at(j++);
            i = j + 1;
            continue;
        }
        int n = 1;
        while (i + n < format.size() && format.at(i + n) == c) ++n;
        const int hour12 = time.hour() % 12 == 0 ? 12 : time.hour() % 12;
        switch (c.unicode()) {
        case 'd':
            out += n == 1 ? QString::number(date.day()) : n == 2 ? pad(date.day(), 2)
                 : locale.dayName(date.dayOfWeek(), n == 3 ? QLocale::ShortFormat : QLocale::LongFormat);
            break;
        case 'M':
            out += n == 1 ? QString::number(date.month()) : n == 2 ? pad(date.month(), 2)
                 : locale.monthName(date.month(), n == 3 ? QLocale::ShortFormat : QLocale::LongFormat);
            break;
        case 'y':
            out += n == 1 ? QString::number(date.year() % 100) : n == 2 ? pad(date.year() % 100, 2) : pad(date.year(), 4);
            break;
        case 'g': {
            QString era = date.year() > 0 ? QStringLiteral("A.D.") : QStringLiteral("B.C.");
#ifdef Q_OS_WIN
            // The user's own calendar's era, as Windows writes it.
            SYSTEMTIME st{};
            st.wYear = static_cast<WORD>(date.year());
            st.wMonth = static_cast<WORD>(date.month());
            st.wDay = static_cast<WORD>(date.day());
            wchar_t buffer[64];
            if (date.year() > 0 && GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &st, L"gg", buffer, 64, nullptr) > 1)
                era = QString::fromWCharArray(buffer);
#endif
            out += era;
            break;
        }
        case 'h':
            out += n == 1 ? QString::number(hour12) : pad(hour12, 2);
            break;
        case 'H':
            out += n == 1 ? QString::number(time.hour()) : pad(time.hour(), 2);
            break;
        case 'm':
            out += n == 1 ? QString::number(time.minute()) : pad(time.minute(), 2);
            break;
        case 's':
            out += n == 1 ? QString::number(time.second()) : pad(time.second(), 2);
            break;
        case 't': {
            const QString marker = time.hour() < 12 ? locale.amText() : locale.pmText();
            out += n == 1 ? marker.left(1) : marker;
            break;
        }
        case 'S':
            out += pad(fraction, 7).left(qMin(n, 7));
            break;
        default:
            out += QString(n, c);
        }
        i += n;
    }
    return out;
}

QRect ResultDelegate::contentRect(QStyleOptionViewItem option, const QModelIndex &index, bool icon) const {
    initStyleOption(&option, index);
    QStyle *style = option.widget ? option.widget->style() : QApplication::style();
    QRect rect = style->subElementRect(icon ? QStyle::SE_ItemViewItemDecoration : QStyle::SE_ItemViewItemText, &option, option.widget);
    if (!icon) rect = QStyle::alignedRect(option.direction, option.displayAlignment, QSize(qMin(rect.width(), option.fontMetrics.horizontalAdvance(option.text)), qMin(rect.height(), option.fontMetrics.height())), rect);
    return rect;
}

void HighlightDelegate::paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const {
    paintText(painter, option, index);
    drawDupeLine(painter, option, index);
}

void HighlightDelegate::paintText(QPainter *painter, const QStyleOptionViewItem &given, const QModelIndex &index) const {
    // A name too long for the column ends in an ellipsis, as in Everything (the other columns cut paths in the middle).
    QStyleOptionViewItem option = given;
    option.textElideMode = Qt::ElideRight;
    const QString text = index.data(Qt::DisplayRole).toString();
    const auto found = m_find.isEmpty() || text.isEmpty() ? QList<QPair<int, int>>() : EditDialogs::findRanges(text, m_find, m_findCase, m_findDiacritics, m_findWords);
    if ((!m_enabled || m_marks.isEmpty() || text.isEmpty()) && found.isEmpty()) {
        QStyledItemDelegate::paint(painter, option, index);
        return;
    }
    // What a search in paths found is looked for in the whole path, of which this is the end.
    QString folder;
    if (const auto *model = qobject_cast<const ResultModel *>(index.model())) {
        const ev::Row *row = model->row(index.row());
        const QString path = row ? ev::decodePath(row->path) : QString();
        if (path.endsWith(text)) folder = path.left(path.size() - text.size());
    }
    const auto ranges = m_enabled && !m_marks.isEmpty() ? Marks::inName(folder + text, static_cast<int>(folder.size()), m_marks) : QList<QPair<int, int>>();
    if (ranges.isEmpty() && found.isEmpty()) {
        QStyledItemDelegate::paint(painter, option, index);
        return;
    }
    QStyleOptionViewItem opt = option;
    initStyleOption(&opt, index);
    opt.text.clear();
    QStyle *style = opt.widget ? opt.widget->style() : QApplication::style();
    style->drawControl(QStyle::CE_ItemViewItem, &opt, painter, opt.widget);
    const QRect box = style->subElementRect(QStyle::SE_ItemViewItemText, &opt, opt.widget).adjusted(2, 0, -2, 0);
    QTextLayout layout(text, opt.font);
    QList<QTextLayout::FormatRange> formats;
    for (const auto &r : ranges) {
        QTextLayout::FormatRange f;
        f.start = r.first;
        f.length = r.second;
        f.format.setFontWeight(m_termBold == 0 ? QFont::Normal : QFont::Bold);
        if (m_termFg.isValid()) f.format.setForeground(m_termFg);
        if (m_termBg.isValid()) f.format.setBackground(m_termBg);
        formats.append(f);
    }
    // What the Find bar found goes over the matched words: a yellow background and dark text.
    for (const auto &r : found) {
        QTextLayout::FormatRange f;
        f.start = r.first;
        f.length = r.second;
        f.format.setBackground(QColor(255, 224, 80));
        f.format.setForeground(QColor(20, 20, 20));
        formats.append(f);
    }
    layout.setFormats(formats);
    QTextOption textOption;
    textOption.setWrapMode(QTextOption::NoWrap);
    layout.setTextOption(textOption);
    layout.beginLayout();
    QTextLine line = layout.createLine();
    line.setLineWidth(1 << 20);
    layout.endLayout();
    painter->save();
    const bool highlighted = opt.state & QStyle::State_Selected && !keepsTextColor(opt.widget);
    painter->setPen(opt.palette.color(highlighted ? QPalette::HighlightedText : QPalette::Text));
    const QPointF at(box.left(), box.top() + (box.height() - line.height()) / 2);
    QRectF clip(box);
    const QString ellipsis(QChar(0x2026));
    const qreal ellipsisWidth = QFontMetricsF(opt.font).horizontalAdvance(ellipsis);
    const bool cut = line.naturalTextWidth() > box.width();
    m_lastCut = cut;
    if (cut) {
        // Up to the last whole character that leaves room for the ellipsis.
        const qreal room = qMax<qreal>(0, box.width() - ellipsisWidth);
        int end = line.xToCursor(room, QTextLine::CursorBetweenCharacters);
        while (end > 0 && line.cursorToX(end) > room) --end;
        clip.setRight(box.left() + line.cursorToX(end));
    }
    painter->setClipRect(clip);
    layout.draw(painter, at);
    painter->setClipping(false);
    painter->setFont(opt.font);
    if (cut) painter->drawText(QPointF(clip.right(), at.y() + line.ascent()), ellipsis);
    painter->restore();
}

// A path from the file system library as text: wide characters on Windows, bytes elsewhere.
static QString pathText(const std::filesystem::path &path) {
#ifdef Q_OS_WIN
    return QString::fromStdWString(path.native());
#else
    return ev::decodePath(path.c_str());
#endif
}

QString few(const QStringList &list, const QString &between) {
    constexpr qsizetype most = 10;
    return list.size() <= most ? list.join(between) : list.mid(0, most).join(between) + between + QStringLiteral("and %1 more").arg(list.size() - most);
}

PasteResult pasteInto(const QString &folder, const QStringList &sources, bool move, const std::function<bool()> &next, const Step &step) {
    namespace fs = std::filesystem;
    PasteResult out;
    std::error_code ec;
    const fs::path target = fs::weakly_canonical(fs::path(ev::encodePath(folder).toStdString()), ec);
    Files::Originals originals;
    const QSet<QString> together(sources.cbegin(), sources.cend());
    // What is in a folder that is moved goes with it, or stays with it.
    const auto goesAlong = [&](const QString &source) {
        for (qsizetype slash = source.lastIndexOf(QLatin1Char('/')); slash > 0; slash = source.lastIndexOf(QLatin1Char('/'), slash - 1))
            if (together.contains(source.first(slash))) return true;
        return false;
    };
    for (const QString &source : sources) {
        if (next && !next()) break;
        if (move && goesAlong(source)) continue;
        const fs::path from = fs::path(ev::encodePath(source).toStdString());
        const QString name = pathText(from.filename());
        const fs::path to = target / from.filename();
        auto skip = [&](const char *why) { out.skipped << QStringLiteral("%1: %2").arg(name, QString::fromLatin1(why)); };
        if (from.filename().empty() || !fs::exists(fs::symlink_status(from, ec))) {
            skip("it is gone");
            continue;
        }
        const fs::path real = fs::weakly_canonical(from, ec);
        // Into itself, or into something inside itself.
        if (real == target || (fs::is_directory(real, ec) && std::mismatch(real.begin(), real.end(), target.begin(), target.end()).first == real.end())) {
            skip("it cannot go into itself");
            continue;
        }
        if (fs::exists(fs::symlink_status(to, ec))) {
            skip("a file with that name is already there");
            continue;
        }
#ifdef Q_OS_WIN
        Q_UNUSED(step);
        if (move) {
            fs::rename(from, to, ec);
            if (ec) {  // another file system: copy, then remove
                fs::copy(from, to, fs::copy_options::recursive | fs::copy_options::copy_symlinks, ec);
                if (!ec) fs::remove_all(from, ec);
            }
        } else {
            fs::copy(from, to, fs::copy_options::recursive | fs::copy_options::copy_symlinks, ec);
        }
        if (ec) {
            out.skipped << QStringLiteral("%1: %2").arg(name, QString::fromStdString(ec.message()));
            continue;
        }
#else
        Files::Transfer how;
        how.step = step;
        how.originals = &originals;
        const bool ok = move ? Files::move(source, pathText(to), &how) : Files::copy(source, pathText(to), &how);
        out.skipped << how.leftOut;
        if (how.cancelled) break;
        if (!ok) {
            const int why = errno;
            if (!how.error.isEmpty()) out.skipped << how.error;
            else if (how.leftOut.isEmpty()) out.skipped << QStringLiteral("%1: %2").arg(name, QString::fromLocal8Bit(std::strerror(why)));
            continue;
        }
#endif
        ++out.done;
        out.made.append({source, pathText(to)});
    }
    Files::Transfer ending;
    ending.step = step;
    out.skipped << originals.remove(ending);
    return out;
}

#ifdef Q_OS_WIN
namespace {
std::filesystem::path nativePath(const QString &path) { return std::filesystem::path(path.toStdWString()); }

QStringList directoryEntryNames(const std::filesystem::path &folder) {
    QStringList names;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
        names << pathText(it->path().filename());
    return names;
}
}  // namespace

PasteResult pasteClipboardInto(const QString &folder, const QStringList &sources, bool move, const std::function<bool()> &, const Step &) {
    namespace fs = std::filesystem;
    PasteResult out;
    std::error_code ec;
    const fs::path target = fs::weakly_canonical(nativePath(folder), ec);
    if (ec || !fs::is_directory(target, ec)) {
        out.skipped << QStringLiteral("%1: it is not a folder").arg(folder);
        return out;
    }
    QList<fs::path> valid;
    for (const QString &source : sources) {
        const fs::path from = nativePath(source);
        const QString name = pathText(from.filename());
        auto skip = [&](const char *why) { out.skipped << QStringLiteral("%1: %2").arg(name, QString::fromLatin1(why)); };
        if (from.filename().empty() || !fs::exists(fs::symlink_status(from, ec))) {
            skip("it is gone");
            continue;
        }
        const fs::path real = fs::weakly_canonical(from, ec);
        // Into itself, or into something inside itself.
        if (real == target || (fs::is_directory(real, ec) && std::mismatch(real.begin(), real.end(), target.begin(), target.end()).first == real.end())) {
            skip("it cannot go into itself");
            continue;
        }
        valid << from;
    }
    if (valid.isEmpty()) return out;
    const QStringList before = directoryEntryNames(target);
    std::wstring fromList;
    for (const fs::path &from : valid) {
        fromList += from.wstring();
        fromList.push_back(L'\0');
    }
    fromList.push_back(L'\0');
    std::wstring toList = target.wstring();
    toList.push_back(L'\0');
    toList.push_back(L'\0');
    SHFILEOPSTRUCTW operation{};
    operation.wFunc = move ? FO_MOVE : FO_COPY;
    operation.pFrom = fromList.c_str();
    operation.pTo = toList.c_str();
    operation.fFlags = FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI | FOF_RENAMEONCOLLISION | FOF_NOCONFIRMMKDIR;
    const int code = SHFileOperationW(&operation);
    if (code != 0 || operation.fAnyOperationsAborted) {
        out.skipped << (operation.fAnyOperationsAborted
                            ? QStringLiteral("Windows cancelled the paste")
                            : QStringLiteral("Windows could not paste the selection (error %1)").arg(code));
        return out;
    }
    // The shell picked the names; the ones that were not in the folder before are the results. Their
    // translated " - Copy" / " - Copy (2)" suffixes still start with the source's own name or stem.
    QStringList fresh;
    for (const QString &name : directoryEntryNames(target))
        if (!before.contains(name, Qt::CaseInsensitive)) fresh << name;
    QStringList used;
    for (const fs::path &from : valid) {
        const QString base = pathText(from.filename());
        QString stem = base;
        if (fs::is_regular_file(from, ec)) {
            const qsizetype dot = base.lastIndexOf(QLatin1Char('.'));
            if (dot > 0) stem = base.left(dot);
        }
        QString match;
        for (const QString &candidate : fresh) {
            if (used.contains(candidate, Qt::CaseInsensitive)) continue;
            if (candidate.compare(base, Qt::CaseInsensitive) == 0
                || candidate.startsWith(base + QLatin1Char(' '), Qt::CaseInsensitive)
                || candidate.startsWith(stem + QLatin1Char(' '), Qt::CaseInsensitive)) {
                match = candidate;
                break;
            }
        }
        if (match.isEmpty()) {
            out.skipped << QStringLiteral("%1: it was not pasted").arg(base);
            continue;
        }
        used << match;
        ++out.done;
        out.made.append({pathText(from), pathText(target / fs::path(match.toStdWString()))});
    }
    return out;
}
#else
PasteResult pasteClipboardInto(const QString &folder, const QStringList &sources, bool move, const std::function<bool()> &next, const Step &step) {
    return pasteInto(folder, sources, move, next, step);
}
#endif

}  // namespace Behavior
