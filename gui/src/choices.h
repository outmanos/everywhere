// The lists of choices that the filter and bookmark dialogs share, as Everything has them: sorts, views, and the
// columns to show.
#pragma once

#include <QList>
#include <QPair>
#include <QString>

class QComboBox;
class QWidget;

namespace Choices {

// (No change), Name, Path, Size, Extension, Type, Date Modified, Date Created, Date Accessed, Attributes,
// Date Recently Changed, Run Count and Other...; the data is the ResultModel column, -1 for (No change), -2 for Other....
void fillSort(QComboBox *box);
QList<QPair<QString, QString>> propertyRows();
// Column by Category of the column headings: each category with its columns. A column can be in several, as in Everything.
QList<QPair<QString, QList<int>>> columnCategories();
// The column behind a choice of the sort box, asking for one when it is Other... (-1 if that is cancelled).
int sortColumnOf(QWidget *parent, QComboBox *box);
// Makes sure the box has this column (for a column that is not in the list), and selects it.
void selectSort(QComboBox *box, int column);

// (No change) -1, Details 0, and Thumbnails (32 x 32) to (256 x 256) in steps of 16, the data being the size in pixels;
// 64, 128 and 256 are called Medium, Large and Extra Large.
void fillView(QComboBox *box);

// Edits the selected column list through recursive property pickers. Empty when cancelled.
QList<int> pickColumns(QWidget *parent, const QList<int> &current, const QString &title = QStringLiteral("Select Columns"), bool *accepted = nullptr);
// The columns as "Name;Size;Path".
QString columnsText(const QList<int> &columns);

}  // namespace Choices
