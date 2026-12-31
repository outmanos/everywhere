// Organize Result Omissions: the files, folders, extensions and patterns that are left out of the results.
#pragma once

#include <QDialog>

#include "appsettings.h"

class QLineEdit;
class QTreeWidget;
class QTreeWidgetItem;

class OmissionsDialog : public QDialog {
    Q_OBJECT
public:
    explicit OmissionsDialog(const QList<Omission> &omissions, QWidget *parent = nullptr);
    QList<Omission> omissions() const;
    // What the list shows for one: its text, and its type.
    static QString label(const Omission &o);
    static QString typeName(const Omission &o);
    // The Add Omit Result Filter window: a search and what it leaves out. False if cancelled.
    static bool askFilter(QWidget *parent, Omission *o, const QString &title = QString());
    void add(const Omission &o);
    void removeAll();
    // Native Filename,Type,Date Added,Disabled CSV. Legacy E1 formats still import.
    // Import merges new rules, assigning their import date as E0 does.
    QByteArray exportCsv(QString *error = nullptr) const;
    int importCsv(const QByteArray &bytes, QString *error = nullptr);

private:
    void replace(QTreeWidgetItem *item, const Omission &o);
    QTreeWidget *m_list;
    QLineEdit *m_search;
};
