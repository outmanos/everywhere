// The preview pane: what the selected entry is. Always its details (and tags, when the service sent
// them), and below them the picture, or the start of the text, or a note saying why there is
// nothing to show. Files are read here, as the user, on a worker thread, so only what the user can
// open is ever shown and a slow disk does not stop the window.
#pragma once

#include "slowreads.h"

#include <QImage>
#include <QWidget>

#include "protocol.h"

class QCheckBox;
class QLabel;
class QPlainTextEdit;
class QToolButton;
class QProcess;
class QStackedWidget;

class PreviewPane : public QWidget {
    Q_OBJECT
public:
    explicit PreviewPane(QWidget *parent = nullptr);

    // Shows `row`, or nothing for a null row. The details appear at once, the contents when read.
    void preview(const ev::Row *row, const QString &query = {}, quint8 flags = 0, quint8 matchOptions = 0);
    // Whether `row` is the entry shown and changed since, and not being read just now (`loaded` says when it was).
    bool isOutdated(const ev::Row &row) const;
    // Off: details only, the file is not read (file list items with previews off).
    void setReadFiles(bool read) { m_readFiles = read; }
    // The most of a text file shown, in bytes.
    void setTextLimit(int bytes) { m_textLimit = bytes; }

    // Content searches: the whole file (up to 8 MiB) with each matching line marked, instead of the excerpts, and
    // stepping through the matches (#66).
    void setWholeFile(bool whole);
    bool wholeFile() const;
    void nextMatch();
    void previousMatch();
    QList<int> matchLines() const { return m_matchLines; }
    int currentLine() const;  // 1-based line of the cursor in the whole-file view
    QString matchText() const;
    QString note() const;

    // What is shown, for tests.
    QString details() const;
    QString contentText() const;
    bool showsImage() const { return !m_original.isNull(); }
    QSize imageSize() const { return m_original.size(); }

signals:
    // The contents of the entry shown now have arrived (or turned out to be none).
    void loaded();

protected:
    void resizeEvent(QResizeEvent *event) override;

private:
    struct Result {
        quint64 generation = 0;
        QImage image;
        QSize fullSize;  // the picture's size in the file, which may be more than `image`
        QString text;
        QString note;
    };
    static Result read(quint64 generation, const QString &path, bool isDir, quint64 size, int textLimit);
    void deliver(const Result &result);
    void fitImage();
    void previewMatches(const QString &path, const QString &query, quint8 flags, quint8 matchOptions);
    void showWholeFile(const QString &path, const QList<int> &lines);
    void goToMatch(int index);

    QLabel *m_details;
    QStackedWidget *m_stack;
    QLabel *m_image;
    QPlainTextEdit *m_text;
    QLabel *m_note;
    QImage m_original;
    quint64 m_generation = 0;
    QString m_path;        // of the entry shown
    qint64 m_changed = 0;  // its date changed then
    bool m_again = false;  // it is read again, not for the first time
    bool m_reading = false;
    SlowReads m_reads{2};
    int m_textLimit = 64 * 1024;
    bool m_readFiles = true;
    QProcess *m_contentProcess = nullptr;
    // The content search being shown, to show it again when the view changes.
    QWidget *m_matchBar;
    QCheckBox *m_wholeFile;
    QToolButton *m_previous, *m_next;
    QLabel *m_matchLabel;
    QString m_contentPath, m_contentQuery;
    quint8 m_contentFlags = 0, m_contentOptions = 0;
    QList<int> m_matchLines;
    int m_currentMatch = -1;
};
