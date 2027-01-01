// Small pictures of files for the result list. They are read here, in the program, as the user: the service never opens a
// file for this. Decoding happens on a few worker threads, newest request first. Pictures are made here; of any other file
// (a video, a document) the one the desktop has made is shown, if it has; Windows is asked to make it.
#pragma once

#include "slowreads.h"

#include <QCache>
#include <QElapsedTimer>
#include <QHash>
#include <QImage>
#include <QObject>
#include <QPixmap>
#include <QSet>
#include <QTimer>

class Thumbnails : public QObject {
    Q_OBJECT
public:
    explicit Thumbnails(QObject *parent = nullptr);
    // True when the name ends in an extension an installed image plugin reads.
    static bool canRead(const QString &name);
    // The thumbnail, at most `px` wide and tall on a screen with `ratio` pixels to one of ours, if it is ready; otherwise a
    // null pixmap and the picture is asked for (ready() is sent when something has arrived). It is read once, as large as
    // thumbnails get, and made smaller here: a file that has shown one shows it in every other size at once. Files that cannot be read stay null; of one that is not a
    // picture the desktop may make a thumbnail later, so that is looked for again after a while.
    QPixmap lookup(const QString &path, qint64 stamp, int px, qreal ratio = 1);
    // Whether it is being read.
    bool isPending(const QString &path, qint64 stamp) const { return m_pending.contains(key(path, stamp)); }
    static constexpr int Largest = 256;  // what is read, before the ratio
    // Where the finished thumbnails are kept between runs (a small PNG for each, named from the file's path, size
    // and time); empty turns that off. The default is a folder in the user's cache. A cache bigger than 400 MB is
    // cut back to 300 MB, oldest first, when the program starts.
    static void setCacheFolder(const QString &folder);
    static QString cacheFolder();
    // The folder of the thumbnails file managers share (freedesktop.org's standard); empty when there is none. A test
    // gives one of its own.
    static void setDesktopFolder(const QString &folder);
    static QString desktopFolder();

signals:
    // At least one thumbnail has arrived since the last time; sent at most about ten times a second.
    void ready();

private:
    // As read, at most `px` wide and tall.
    struct Source { QImage image; int px; };
    // As last shown, at `px`. `whole`: the picture is no larger than that. `rough`: made larger, until the file is read again.
    struct Shown { QPixmap pixmap; int px; bool whole, rough; };
    static QString key(const QString &path, qint64 stamp) { return QString::number(stamp) + QLatin1Char('|') + path; }
    static QImage read(const QString &key, const QString &path, int px);
    void arrived(const QString &key, const QImage &image, int px);
    void ask(const QString &key, const QString &path, int px);
    QCache<QString, Source> m_sources{64 << 10};  // in KB
    QCache<QString, Shown> m_shown{48 << 10};
    QSet<QString> m_pending;
    QHash<QString, qint64> m_failed;  // when it did, in milliseconds since the start
    QElapsedTimer m_clock;
    SlowReads m_reads;
    QTimer m_notify;
    int m_priority = 0;
};
