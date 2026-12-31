// Organize Bookmarks: rename (a name like Folder/Name puts it in a folder), reorder (drag, or the buttons) and delete.
#pragma once

#include <QDialog>
#include <functional>

#include "appsettings.h"

class BookmarkTable;
class QTreeWidget;
class QLineEdit;
class QPushButton;

class BookmarksDialog : public QDialog {
    Q_OBJECT
public:
    explicit BookmarksDialog(const QList<Bookmark> &bookmarks, QWidget *parent = nullptr);
    // The list as it is now: in order, with the names as edited, without the deleted.
    QList<Bookmark> bookmarks() const;
    // Called with a bookmark to edit in place (the New Bookmark dialog); returns false if it was cancelled.
    void setEditor(std::function<bool(Bookmark *)> editor);
    void newBookmark();
    void newFolder();
    void newSeparator();
    void folderMenuAt(const QPoint &global);
    void listMenuAt(const QPoint &global, bool blank = false);
    void setRowOpener(std::function<void(const Bookmark &, int)> opener) { m_rowOpener = std::move(opener); }
    void setOpener(std::function<void(const QList<Bookmark> &)> opener) { m_opener = std::move(opener); }
    int importCsv(const QByteArray &bytes, QString *error = nullptr, QStringList *notes = nullptr);
    // The list as Everything's Bookmarks.csv; empty with an error when a shortcut has no native key code.
    QByteArray exportCsv(QString *error = nullptr) const;
    void editCurrent();
    QTreeWidget *table() const;
    QTreeWidget *folderTree() const { return m_folders; }

private:
    void updateActions();
    QList<int> selectedRecordRows() const;
    void moveSelected(int delta);
    void syncNames();
    void removeCurrent();
    void replaceRecords(const QList<Bookmark> &records);
    void renameFolder(const QString &old, const QString &renamed);
    void deleteFolder(const QString &path);
    bool copyFolder(bool cut);
    void pasteFolder(bool afterSelection = false);
    void copyCurrent(bool cut);
    void pasteCurrent(bool atEnd = false);
    void sortFolder(const QString &path);
    std::function<void(const Bookmark &, int)> m_rowOpener;
    void startFolderRename();
    bool m_batch = false;
    std::function<void(const QList<Bookmark> &)> m_opener;
    void filterBookmarks(bool rebuild = true);
    int adjacentVisibleRow(int delta) const;
    void appendBookmark(const Bookmark &bookmark);
    QLineEdit *m_search;
    BookmarkTable *m_list;
    QTreeWidget *m_folders;
    QString m_folder;
    void rebuildFolders();
    QPushButton *m_new, *m_edit, *m_remove, *m_up, *m_down, *m_rename;
    QList<Bookmark> m_original;
    std::function<bool(Bookmark *)> m_editor;
};
