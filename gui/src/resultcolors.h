// Text colors for columns and for results by their name, as Everything's `column_colors` and `color_filters`. Both are
// kept as the JSON lists Everything writes, so they can be copied from an Everything.ini and back.
#pragma once

#include <QColor>
#include <QDialog>
#include <QHash>
#include <QList>
#include <QRegularExpression>
#include <QString>

class QTableWidget;

namespace ResultColors {

struct ColumnColor {
    QString name;         // a column's title; one that is not known here is kept
    QString light, dark;  // #rrggbb, or empty for the usual color
    int bold = -1;        // -1 as the rest, 0 never, 1 always
};

struct Filter {
    // Wildcards, or a regular expression after `regex:`, for the whole name; for the whole path when it has a separator.
    // `/folder/*` is what is directly in the folder and `/folder/**` everything below it.
    QString pattern;
    bool files = true, folders = false;
    QString light, dark;
};

QList<ColumnColor> columnsFrom(const QString &json);
QString toJson(const QList<ColumnColor> &colors);
QList<Filter> filtersFrom(const QString &json);
QString toJson(const QList<Filter> &filters);
// The four lists Everything kept before 1.5.0.1384a: patterns, colors, dark colors and types, separated by semicolons.
QList<Filter> filtersFromLists(const QString &patterns, const QString &light, const QString &dark, const QString &types);
// The column of a name, spaces or dashes between its words and in any case; -1 when there is none.
int columnOf(const QString &name);

// The files named in `files` (wildcards) and everything below the folders in `folders`, both separated by semicolons, as
// filters for a Matcher whose color is valid for them.
QList<Filter> filtersForNames(const QString &files, const QString &folders);

// The filters made ready for one theme.
class Matcher {
public:
    Matcher() = default;
    Matcher(const QList<Filter> &filters, bool dark);
    bool isEmpty() const { return m_rules.isEmpty(); }
    // The color of the first filter that matches, with `/` between the folders of `path`; invalid when none does.
    QColor color(const QString &path, bool folder) const;

private:
    struct Rule {
        QRegularExpression pattern;
        bool wholePath, files, folders;
        QColor color;
    };
    QList<Rule> m_rules;
    mutable QHash<QString, QColor> m_known;
};

// The table both lists are edited in.
class Editor : public QDialog {
public:
    enum Kind { Columns, Filters };
    Editor(Kind kind, const QString &json, QWidget *parent);
    QString json() const;
    QTableWidget *table() const { return m_table; }

private:
    void addRow(int at);
    void move(int by);
    void chooseColor();
    void showColor(int row, int column);
    Kind m_kind;
    QTableWidget *m_table;
};

}  // namespace ResultColors
