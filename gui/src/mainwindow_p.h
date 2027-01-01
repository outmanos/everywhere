// Helpers shared by the files MainWindow is split into (mainwindow.cpp defines the functions). Not for other code.
#pragma once

#include <QColor>
#include <QFileSystemModel>
#include <QIcon>
#include <QIconEngine>
#include <QRegularExpression>
#include <QString>
#include <QStringList>
#include <QValidator>
#include <functional>
#include <utility>

#include "settingsfile.h"
#include "resultcolors.h"

class QMainWindow;
class QMimeData;
class QSettings;
struct TabState;

namespace mainwindow_detail {

#ifdef Q_OS_WIN
using ControlGlyph = Glyphs::Glyph;
#else
enum class ControlGlyph { Search, Clear, History, Details, Thumbnails, Plus };
#endif

QIcon controlIcon(const QString &themeName, ControlGlyph glyph, const QColor &color);
void fitTopMargin(QMainWindow *window);
QString droppedPathSearch(const QMimeData *mime, int maximum);
QString columnSearchProperty(int column);
QString duplicateProperty(int column);
int duplicateColumn(const QString &property);
QString typedDuplicateProperty(const QString &search);
bool validDuplicateProperty(const QString &property);

constexpr int RowHeight = 22;
constexpr int FilterBoxWidth = 150;  // at most

// The search box takes one line: lines pasted or dropped there become one search, for any of them or for all.
class PastedLines : public QValidator {
public:
    PastedLines(std::function<bool()> any, QObject *parent) : QValidator(parent), m_any(std::move(any)) {}
    static QString joined(const QString &text, bool any) {
        QStringList lines = text.split(QRegularExpression(QStringLiteral("[\\r\\n\\x{2028}\\x{2029}]+")), Qt::SkipEmptyParts);
        for (QString &line : lines) line = line.trimmed();
        lines.removeAll(QString());
        // Between | and |, a space would join only the words beside it: a name with spaces is quoted.
        if (any && lines.size() > 1)
            for (QString &line : lines)
                if (line.contains(QLatin1Char(' ')) && !line.contains(QLatin1Char('"'))) line = QLatin1Char('"') + line + QLatin1Char('"');
        return lines.join(any ? QLatin1Char('|') : QLatin1Char(' '));
    }
    State validate(QString &input, int &position) const override {
        static const QRegularExpression newLine(QStringLiteral("[\\r\\n\\x{2028}\\x{2029}]"));
        if (input.contains(newLine)) {
            // What was in the box before stays as it was: only what came between is put together.
            qsizetype start = 0, end = 0;
            while (start < qMin(input.size(), m_before.size()) && input[start] == m_before[start]) ++start;
            while (end < qMin(input.size(), m_before.size()) - start && input[input.size() - 1 - end] == m_before[m_before.size() - 1 - end]) ++end;
            const QString lines = joined(input.mid(start, input.size() - start - end), m_any());
            input = input.left(start) + lines + input.right(end);
            input.remove(newLine);
            position = static_cast<int>(qMin(start + lines.size(), input.size()));
        }
        m_before = input;
        return Acceptable;
    }

private:
    mutable QString m_before;
    std::function<bool()> m_any;
};

// The Folders sidebar's tree, with the color filters that are for folders.
class FolderTreeModel : public QFileSystemModel {
public:
    using QFileSystemModel::QFileSystemModel;
    void setColorFilters(const QString &json, bool dark) {
        if (json == m_json && dark == m_dark) return;
        m_json = json;
        m_dark = dark;
        m_filters = ResultColors::Matcher(ResultColors::filtersFrom(json), dark);
        emit layoutChanged();
    }
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override {
        if (role == Qt::ForegroundRole && !m_filters.isEmpty() && index.isValid()) {
            const QColor color = m_filters.color(filePath(index), true);
            if (color.isValid()) return QBrush(color);
        }
        return QFileSystemModel::data(index, role);
    }

private:
    QString m_json;
    bool m_dark = false;
    ResultColors::Matcher m_filters;
};

class CellDelegate : public Behavior::ResultDelegate {
public:
    using Behavior::ResultDelegate::ResultDelegate;
    void initStyleOption(QStyleOptionViewItem *option, const QModelIndex &index) const override {
        Behavior::ResultDelegate::initStyleOption(option, index);
        option->decorationSize = size;
        option->decorationAlignment = Qt::AlignHCenter | Qt::AlignVCenter;
    }
    // Every cell is the same, whatever the row holds: a row that has not arrived has no name and no picture, and
    // the view would make its cell tiny and stretch what it draws.
    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override { return QSize(size.width() + 20, size.height() + 44); }
    // Pictures in a grid have no rows to draw duplicate group lines between.
    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override {
        QStyledItemDelegate::paint(painter, option, index);
    }
    QSize size;
};

#ifdef Q_OS_WIN
// The search box's history arrow is the same glyph, at the same size and color, as the arrow of the filter
// dropdown: the Windows 11 style draws that arrow as U+E70D of Segoe Fluent Icons in the text color. Only the
// glyph is drawn: painting the whole combo for its arrow brought the dropdown's fill and frame edge along.
class ComboArrowIconEngine final : public QIconEngine {
public:
    explicit ComboArrowIconEngine(QComboBox *combo) : m_combo(combo) {}
    void paint(QPainter *painter, const QRect &rect, QIcon::Mode mode, QIcon::State) override {
        if (!m_combo) return;
        QFont font(QStringLiteral("Segoe Fluent Icons"));
        font.setFamilies({QStringLiteral("Segoe Fluent Icons"), QStringLiteral("Segoe MDL2 Assets")});
        font.setPointSizeF(m_combo->font().pointSizeF());
        const QPalette palette = m_combo->palette();
        painter->save();
        painter->setFont(font);
        painter->setPen(palette.color(mode == QIcon::Disabled ? QPalette::Disabled : QPalette::Active, QPalette::Text));
        painter->drawText(rect, Qt::AlignCenter, QString(QChar(0xE70D)));
        painter->restore();
    }
    QIconEngine *clone() const override { return new ComboArrowIconEngine(*this); }
    QPixmap pixmap(const QSize &size, QIcon::Mode mode, QIcon::State state) override {
        QPixmap result(size);
        result.fill(Qt::transparent);
        QPainter painter(&result);
        paint(&painter, QRect(QPoint(0, 0), size), mode, state);
        return result;
    }

private:
    QPointer<QComboBox> m_combo;
};
#endif

}  // namespace mainwindow_detail
using namespace mainwindow_detail;

void writeTab(QSettings &settings, const TabState &t);
QVector<TabState> readTabs(AppSettings &settings, const QString &array, int filterCount);
