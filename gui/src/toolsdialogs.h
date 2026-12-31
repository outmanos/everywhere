// The Tools menu's windows: the debug console and log, Statistics, Import and Export Settings and the File List Editor.
#pragma once

#include <QDialog>
#include <QMap>
#include "protocol.h"
#include "resultsexport.h"
#include <QMainWindow>
#include <QSet>
#include <QStringList>

class QCloseEvent;
class QAction;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QTimer;
class QPlainTextEdit;
class QTableWidget;
class QRadioButton;
class QStackedWidget;

// What the program says to itself (Qt's messages), kept for Tools > Debug > Console and the debug log.
namespace DebugLog {
void install();                       // takes over Qt's message handler (the messages still go to stderr)
QStringList lines();                  // the last ones, oldest first
void add(const QString &line);       // for tests and for the program's own notes
void setVerbose(bool on);             // debug-level messages are kept only when on
bool verbose();
// Writes what is said from now on to a file (and what was kept so far); stopping closes it. False if it cannot.
bool startLogging(const QString &path);
void stopLogging();
bool logging();
QString logPath();
}  // namespace DebugLog

// Tools > Debug > Console: the kept messages, kept up to date while it is open.
class DebugConsole : public QDialog {
    Q_OBJECT
public:
    explicit DebugConsole(QWidget *parent = nullptr);
    QPlainTextEdit *text() const { return m_text; }

private:
    QPlainTextEdit *m_text;
};

// Tools > Debug > Statistics: facts about the index and this window, as text.
class StatisticsDialog : public QDialog {
    Q_OBJECT
public:
    explicit StatisticsDialog(const QString &text, QWidget *parent = nullptr);
};

// Tools > Import and Export Settings: export, import or reset the settings (not the history, filters or bookmarks).
class SettingsTransferDialog : public QDialog {
    Q_OBJECT
public:
    enum Action { Export = 0, Import = 1, Reset = 2, ImportEverything = 3 };
    explicit SettingsTransferDialog(QWidget *parent = nullptr);
    Action action() const;
    void setAction(Action a);
    QString selectedPath() const;
    // The settings that belong to "settings": every key except those of the history, filters, bookmarks and the window's tabs.
    static bool isSetting(const QString &key);
    // Copies the settings into an ini file, or from one into the settings; resets them. Return how many keys.
    static int exportTo(const QString &path);
    static int importFrom(const QString &path);
    static int reset();

private:
    void next();
    QRadioButton *m_export, *m_import, *m_reset, *m_everything;
    QStackedWidget *m_pages;
    QLineEdit *m_path;
    QLabel *m_title, *m_fileLabel, *m_resetNotice;
    QWidget *m_pathPanel;
    QPushButton *m_back, *m_next;
    QString m_exportPath, m_importPath;
};

// Tools > File List Editor: a window to make and change file lists (.efu).
class FileListEditor : public QMainWindow {
    Q_OBJECT
public:
    explicit FileListEditor(QWidget *parent = nullptr);
    QString text() const;
    void setText(const QString &text);
    // Adds a line for a file or folder (with its size, dates and attributes) to the list.
    void addPath(const QString &path);
    bool open(const QString &path);
    bool save(const QString &path);
    QTableWidget *table() const { return m_table; }
    static QString header();
    bool importText(const QByteArray &bytes, bool replace = false);
    bool exportTo(const QString &path, ResultsExport::Format format, bool selectedOnly, QString *error) const;
    void addFolder(const QString &path);
    void copyEntries(bool cut);
    void pasteEntries();
    void removeEntries();
    void readInformation(bool all = false);
    void updateList();
    void removeDuplicates();
    void calculateFolderSizes();
    // Tools > Change Drive Letter: the entries on drive `from` (D, D: or d) move to drive `to`. The number changed, or
    // -1 when either is not a drive letter.
    int changeDriveLetter(const QString &from, const QString &to);
    bool isModified() const { return m_modified; }
protected:
    void closeEvent(QCloseEvent *event) override;
private:
    QList<int> selectedEntries() const;
    QString textFor(const QList<int> &rows) const;
    void rebuild();
    void updateTitle();
    bool maybeSave();
    bool saveCurrent(bool newPath);
    QString m_path;
    QStringList m_fields;
    QList<QMap<QString, QString>> m_entries;
    QTableWidget *m_table;
    QAction *m_paste;
    bool m_modified = false;
};

// Tools > Run History: the files this user opened from the program, with how often and when last. Remove, Remove
// All and Import act when OK is pressed; Open and Open Path act at once.
class RunHistoryDialog : public QDialog {
    Q_OBJECT
public:
    using Entry = ev::RunEntry;
    RunHistoryDialog(const QString &socketPath, const QList<Entry> &entries, QWidget *parent = nullptr);
    // Every file with a run count, newest first, read from the service. Also those that are gone (shown gray).
    static bool load(const QString &socketPath, QList<Entry> *out, QString *error);
    // Forgets everything.
    static bool forgetAll(const QString &socketPath, QString *error);
    // Forgets what was run before `olderThan` (a FILETIME). How many entries went; -1 if the list could not be read.
    static int forget(const QString &socketPath, qint64 olderThan, QString *error);

    int rowCount() const;       // rows shown
    QString pathAt(int row) const;
    bool isGray(int row) const;  // the file is not in the index any more
    void selectRow(int row);
    void removeSelected();
    void removeAll();
    // E0's Run History.csv: Filename,Run Count,Last Run Date.
    QByteArray exportCsv() const;
    int importCsv(const QByteArray &bytes);
    QLineEdit *filterBox() const { return m_filter; }
    // What OK will do, for tests: paths to forget, and how many items to add.
    QList<QByteArray> removed() const { return m_removed.values(); }
    int importedCount() const { return static_cast<int>(m_imported.size()); }
    void accept() override;

private:
    void fill();
    void openSelected(bool folder);

    QString m_socket;
    QList<Entry> m_entries;
    QSet<QByteArray> m_removed;
    bool m_allRemoved = false;  // Remove All was used: OK forgets the whole history, not only what is listed
    QList<Entry> m_imported;
    QLineEdit *m_filter;
    QTableWidget *m_table;
};

// Index > Index Journal: the changes the backend saw in the file system (created, modified, deleted, renamed, moved),
// newest first. Undo puts a renamed or moved item back where it was, as Everything's does; Delete is off.
class IndexJournalDialog : public QDialog {
    Q_OBJECT
public:
    IndexJournalDialog(const QString &socketPath, QWidget *parent = nullptr);
    // Reads the journal again with the action and search that are set (the newest entries).
    bool reload(QString *error = nullptr);
    // The next older ones, after the last that is shown.
    bool loadMore(QString *error = nullptr);

    int rowCount() const;
    QString pathAt(int row) const;
    QString actionAt(int row) const;
    // Where a renamed or moved item was (empty for the other actions).
    QString oldPathAt(int row) const;
    QTableWidget *table() const { return m_table; }
    // Undo: each selected rename or move put back, newest first; how many were, and what failed in `failed`.
    int undoSelected(QStringList *failed = nullptr);
    // Delete, as Everything's: the selected items' files go to the Recycle Bin (they are not taken out of the journal,
    // which records the deletion). Returns how many went.
    int deleteSelected(QStringList *failed = nullptr);
    // Tools > Debug > Statistics: the journal's changes counted by kind, with the oldest and newest kept.
    static QStringList statistics(const QString &socketPath);
    QComboBox *actionBox() const { return m_action; }
    QLineEdit *searchBox() const { return m_search; }
    QByteArray exportCsv() const;
    QString statusText() const;
    QPushButton *undoButton() const { return m_undo; }
    QPushButton *deleteButton() const { return m_delete; }

private:
    void fill(bool append);
    bool fetch(quint64 before, QString *error);

    QString m_socket;
    QComboBox *m_action;
    QLineEdit *m_search;
    QTableWidget *m_table;
    QLabel *m_status;
    QPushButton *m_open, *m_undo, *m_delete;
    QTimer *m_refresh;
    QTimer *m_typing;
    quint64 m_last = 0;  // the id of the oldest entry shown
    bool m_more = false;  // there may be older entries than the ones shown
};

