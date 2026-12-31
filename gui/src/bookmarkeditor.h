// The New Bookmark and Edit Bookmark dialog. A bookmark saves a search and, for each setting, either "(No change)" or a
// value that is put in the window when the bookmark is opened.
#pragma once

#include <QDialog>

#include "appsettings.h"

class QComboBox;
class QLabel;
class QLineEdit;
class QKeySequenceEdit;
class QPushButton;

class BookmarkEditor : public QDialog {
    Q_OBJECT
public:
    // `start` has the values to show (a new one made from the window, or the one being edited); `filters` are the
    // filter names to choose from; `columns` the columns the window shows now, for the "current columns" choice.
    BookmarkEditor(const Bookmark &start, const QStringList &filters, const QList<int> &columns, QWidget *parent = nullptr);
    Bookmark bookmark() const;
    // The Folder/Name the name field holds is split by the caller.
    QString nameText() const;
    void setNameText(const QString &text);
    // For tests.
    QComboBox *modeBox(int index) const { return m_modes[index]; }
    bool okEnabled() const;

private:
    void updateOk();
    void chooseColumns();
    void chooseIcon();
    void setIcon(const QString &icon);
    QLineEdit *m_name, *m_search, *m_macro, *m_fileList, *m_etpHost;
    QComboBox *m_modes[9], *m_searchKind, *m_filter, *m_columns, *m_sort, *m_order, *m_view, *m_index, *m_linkType;
    QKeySequenceEdit *m_key;
    QLabel *m_iconLabel;
    QPushButton *m_ok, *m_browse;
    QString m_icon;
    QList<int> m_columnList;
    Bookmark m_start;
};
