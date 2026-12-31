#pragma once

#include <QFileDialog>
#include <QIODevice>
#include <QVariant>
class QCheckBox;

namespace ResultsExport {
enum class Format { Auto = -1, Csv, Efu, Html, Json, M3u, M3u8, Tsv, Text };
Format formatForPath(const QString &path);
QStringList filters();

class Dialog : public QFileDialog {
public:
    Dialog(QWidget *parent, const QString &title, bool hasSelection, Format initial = Format::Efu);
    Format format() const;
    bool selectionOnly() const;
    // Asks for the file: with Windows' own save dialog there, with this one elsewhere. Empty when it is cancelled.
    QString ask();
private:
    QCheckBox *m_selection;
#ifdef Q_OS_WIN
    bool m_native = false, m_nativeSelection = false;
    int m_nativeFilter = 0;
#endif
};

// Streams rows without retaining a second copy of a large result set. Dates are raw FILETIMEs.
class Writer {
public:
    Writer(QIODevice &device, Format format, const QStringList &columns);
    bool row(const QString &filename, bool folder, const QList<QVariant> &values);
    bool finish();
    // Exported folders end in a separator.
    void setFolderSlash(bool on) { m_folderSlash = on; }
private:
    bool put(const QByteArray &bytes);
    QString cell(const QVariant &value, int column) const;
    QIODevice &m_device;
    Format m_format;
    QStringList m_columns;
    bool m_ok = true, m_first = true, m_finished = false, m_folderSlash = false;
};
}
