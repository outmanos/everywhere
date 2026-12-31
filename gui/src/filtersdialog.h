// Organize Filters: the filters in a list, with New, Edit, Move Up, Move Down, Delete, Import, Export (E0's Filters.csv) and Reset.
#pragma once

#include <QDialog>

#include "appsettings.h"

class QTableWidget;

class FiltersDialog : public QDialog {
    Q_OBJECT
public:
    explicit FiltersDialog(const QList<Filter> &filters, QWidget *parent = nullptr);
    QList<Filter> filters() const { return m_filters; }
    QTableWidget *table() const { return m_table; }
    void add(const Filter &f);
    void moveSelected(int by);
    void deleteSelected();
    void reset();
    // E0's Filters.csv: Name,Case,Whole Word,Path,Diacritics,Prefix,Suffix,Ignore Punctuation,Ignore Whitespace,Regex,Search,Columns,Sort,Descending,View,Macro,Key.
    QByteArray exportCsv(QString *error = nullptr) const;
    int importCsv(const QByteArray &bytes);

private:
    void fill();
    QList<Filter> m_filters;
    QTableWidget *m_table;
};
