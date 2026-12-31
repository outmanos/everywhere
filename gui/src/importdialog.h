// File > Import Everything Settings: choose the files Everything keeps (or the folder that has them), say how its
// Windows drives become folders here, see what was found, and choose what to bring over.
#pragma once

#include <QDialog>

#include "importer.h"

class QCheckBox;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;

class ImportDialog : public QDialog {
    Q_OBJECT
public:
    ImportDialog(const Options &current, const QList<CommandInfo> &commands, QWidget *parent = nullptr);
    void addPath(const QString &path);
    const Importer::Plan &plan() const { return m_plan; }
    // What is ticked.
    bool wantSettings() const;
    bool wantKeys() const;
    bool wantFilters() const;
    bool wantBookmarks() const;
    bool wantHistory() const;
    bool wantRuns() const;
    bool wantTabs() const;
    void setPathMap(const QString &text);

private:
    void replan();
    Options m_current;
    QList<CommandInfo> m_commands;
    QListWidget *m_files;
    QLineEdit *m_drives;
    QPlainTextEdit *m_report;
    QCheckBox *m_settings, *m_keys, *m_filters, *m_bookmarks, *m_history, *m_runs, *m_tabs;
    Importer::Plan m_plan;
};
