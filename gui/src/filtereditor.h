// The Add to Filters and Edit Filter dialog, laid out as Everything's: a name, the search options the filter turns on,
// the search it adds, and columns, sort and view it sets while it is the filter in use, a macro and a key.
#pragma once

#include <QDialog>

#include "appsettings.h"

class QCheckBox;
class QComboBox;
class QKeySequenceEdit;
class QLineEdit;
class QPushButton;

class FilterEditor : public QDialog {
    Q_OBJECT
public:
    explicit FilterEditor(const Filter &start, QWidget *parent = nullptr);
    Filter filter() const;
    void setNameText(const QString &text);
    bool okEnabled() const;
    QCheckBox *optionBox(int index) const { return m_options[index]; }
    QComboBox *columnsBox() const { return m_columns; }
    QComboBox *sortBox() const { return m_sort; }
    QComboBox *orderBox() const { return m_order; }
    QComboBox *viewBox() const { return m_view; }
    QPushButton *selectColumnsButton() const { return m_select; }

private:
    QLineEdit *m_name, *m_search, *m_macro;
    QKeySequenceEdit *m_key;
    QCheckBox *m_options[9];
    QComboBox *m_columns, *m_sort, *m_order, *m_view;
    QPushButton *m_ok, *m_select;
    QList<int> m_columnList;
};
