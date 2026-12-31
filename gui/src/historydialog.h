// Find Search History (Select Search History: pick one) and Organize Search History (open, delete, import and export):
// the searches with how many times each was made and when last.
#pragma once

#include <QDialog>

#include "appsettings.h"

class QLineEdit;
class QTableWidget;

class HistoryDialog : public QDialog {
    Q_OBJECT
public:
    // `history` is newest first. Sort modes follow Options: date (0), count (1), text (2).
    // `organize` adds the Open, Delete, Import, Export and Delete All buttons.
    HistoryDialog(const QStringList &history, const SearchStats &stats, bool organize, QWidget *parent = nullptr, int sortMode = 0);
    // What is left after the deletions and imports, in the order it was.
    QStringList history() const { return m_history; }
    SearchStats stats() const { return m_stats; }
    // The search picked with OK or Open (empty if none).
    QString chosen() const { return m_chosen; }

    // Rows as shown, and the controls, for tests.
    int rowCount() const;
    QString searchAt(int row) const;
    QLineEdit *filterBox() const { return m_filter; }
    void selectRow(int row);
    void deleteSelected();
    void deleteAll();
    // E0's Search History.csv: Search,Search Count,Last Search Date (a FILETIME).
    QByteArray exportCsv() const;
    int importCsv(const QByteArray &bytes);
    bool organizing() const { return m_organize; }
    void accept() override;

private:
    void fill();
    void applyFilter();
    void open();

    bool m_organize;
    QStringList m_history;
    SearchStats m_stats;
    QString m_chosen;
    QLineEdit *m_filter;
    QTableWidget *m_table;
};
