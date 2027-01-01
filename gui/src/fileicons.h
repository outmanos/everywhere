// The icons of files as Windows gives them, kept. Qt asks the shell for one again at every paint, which takes milliseconds
// for each row on screen. Those of types, drives and files that have their own (a program, a shortcut) are read in
// threads: a drive may sleep, and the shell may take long.
#pragma once

#include "slowreads.h"

#include <QCache>
#include <QHash>
#include <QIcon>
#include <QObject>
#include <QPixmap>
#include <QSet>
#include <QTimer>
#include <memory>

class FileIcons : public QObject {
    Q_OBJECT
public:
    FileIcons();
    // One for all windows and tabs, for as long as any of them is there.
    static std::shared_ptr<FileIcons> shared();
    // `icon`, asked for its picture once for each size and scale it is drawn at. The least used pictures go first when
    // there are many. `name` tells it from the others.
    static QIcon kept(const std::shared_ptr<FileIcons> &icons, const QString &name, const QIcon &icon);

    // The icon the file at `path` has of its own, and `type`, a kept one, until it is read or when there is none. `stamp`
    // is the file's date: a newer file is read again.
    static QIcon own(const std::shared_ptr<FileIcons> &icons, const QString &path, qint64 stamp, const QIcon &type);

    // The icon of the files whose names end in `suffix`, and `plain`, a kept one, until it is read.
    static QIcon ofType(const std::shared_ptr<FileIcons> &icons, const QString &suffix, const QIcon &plain);

    // For tests: how an own icon is read, in a thread, `px` pixels wide; empty for the usual way.
    static void pretend(std::function<QImage(const QString &path, int px)> read);
    // For tests: how often an icon was asked for a picture.
    int asked() const { return m_asked; }

    // What the system shows for folders and for files of no known type, once the first list has asked for them: asking
    // takes long, and each window and pane has a list.
    QIcon folder, file;

signals:
    // Own icons have arrived since the last time.
    void ready();

private:
    friend class KeptIcon;
    friend class OwnIcon;
    static constexpr int MostKilobytes = 48 << 10;
    QPixmap picture(const QString &name, const QIcon &icon, const QSize &size, qreal scale);
    // Null while it is not there.
    QPixmap ownPicture(const QString &path, qint64 stamp, int px);
    void keep(const QString &key, const QPixmap &picture);
    QCache<QString, QPixmap> m_pictures{MostKilobytes};
    QSet<QString> m_pending;
    QSet<QString> m_none;  // files without an icon of their own
    SlowReads m_reads{3};
    QTimer m_notify;
    int m_priority = 0;
    int m_asked = 0;
};
