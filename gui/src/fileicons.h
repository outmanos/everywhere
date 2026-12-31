// The icons of files as Windows gives them, kept. Qt asks the shell for one again at every paint, which takes milliseconds
// for each row on screen.
#pragma once

#include <QCache>
#include <QIcon>
#include <QPixmap>
#include <memory>

class FileIcons {
public:
    // One for all windows and tabs, for as long as any of them is there.
    static std::shared_ptr<FileIcons> shared();
    // `icon`, asked for its picture once for each size and scale it is drawn at. The least used pictures go first when
    // there are many. `name` tells it from the others.
    static QIcon kept(const std::shared_ptr<FileIcons> &icons, const QString &name, const QIcon &icon);

    // For tests: how often an icon was asked for a picture.
    int asked() const { return m_asked; }

private:
    friend class KeptIcon;
    static constexpr int MostKilobytes = 48 << 10;
    QPixmap picture(const QString &name, const QIcon &icon, const QSize &size, qreal scale);
    QCache<QString, QPixmap> m_pictures{MostKilobytes};
    int m_asked = 0;
};
