#include "fileicons.h"

#include <QGuiApplication>
#include <QIconEngine>
#include <QMutex>
#include <QPainter>
#include <QPointer>
#ifdef Q_OS_WIN
#include <QDir>
#include <qt_windows.h>
#include <commctrl.h>
#include <commoncontrols.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#endif

namespace {
QMutex g_readLock;  // a read can still be under way when a test ends
std::function<QImage(const QString &, int)> g_read;

#ifdef Q_OS_WIN
QImage fromList(int which, const SHFILEINFOW &info) {
    QImage image;
    IImageList *list = nullptr;
    if (FAILED(SHGetImageList(which, IID_PPV_ARGS(&list)))) return image;
    HICON icon = nullptr;
    if (SUCCEEDED(list->GetIcon(info.iIcon & 0xffffff, ILD_TRANSPARENT | INDEXTOOVERLAYMASK(info.iIcon >> 24), &icon)) && icon) {
        image = QImage::fromHICON(icon);
        DestroyIcon(icon);
    }
    list->Release();
    return image;
}

// Whether there is nothing but a small icon in the corner of a big picture, as Windows gives it when a file has no big one.
bool onlyCorner(const QImage &image) {
    constexpr int Corner = 48;
    for (int y = 0; y < image.height(); ++y)
        for (int x = y < Corner ? Corner : 0; x < image.width(); ++x)
            if (qAlpha(image.pixel(x, y))) return false;
    return true;
}

// The icon as Qt's QFileIconProvider picks it, without Qt: that has one thread for all, which a slow drive would keep.
QImage fromShell(const QString &path, int px) {
    const bool small = px <= GetSystemMetrics(SM_CXSMICON), large = !small && px <= GetSystemMetrics(SM_CXICON);
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    const QString native = QDir::toNativeSeparators(path);
    SHFILEINFOW info = {};
    // Of two threads that ask for the first icon of the program at once, Windows gives one nothing: that one is asked for
    // alone, of no disk.
    [[maybe_unused]] static const bool first = [] {
        SHFILEINFOW unknown = {};
        if (SHGetFileInfoW(L"a", FILE_ATTRIBUTE_NORMAL, &unknown, sizeof unknown, SHGFI_USEFILEATTRIBUTES | SHGFI_ICON) && unknown.hIcon) DestroyIcon(unknown.hIcon);
        return true;
    }();
    QImage image;
    // Only a name: the icon of its type is meant, and there is no such file to look for.
    const bool type = QDir::isRelativePath(path);
    if (SHGetFileInfoW(reinterpret_cast<const wchar_t *>(native.utf16()), type ? FILE_ATTRIBUTE_NORMAL : 0, &info, sizeof info,
                       (type ? SHGFI_USEFILEATTRIBUTES : 0) | SHGFI_ICON | SHGFI_SYSICONINDEX | SHGFI_ADDOVERLAYS | SHGFI_OVERLAYINDEX | (small ? SHGFI_SMALLICON : SHGFI_LARGEICON)) && info.hIcon) {
        if (!small && !large) {
            image = fromList(SHIL_JUMBO, info);
            if (px <= GetSystemMetrics(SM_CXICON) * 3 / 2 || onlyCorner(image)) image = fromList(SHIL_EXTRALARGE, info);
        }
        if (image.isNull()) image = QImage::fromHICON(info.hIcon);
        DestroyIcon(info.hIcon);
    }
    if (SUCCEEDED(com)) CoUninitialize();
    return image;
}
#endif

QImage readOwn(const QString &path, int px) {
    std::function<QImage(const QString &, int)> read;
    {
        const QMutexLocker lock(&g_readLock);
        read = g_read;
    }
    if (read) return read(path, px);
#ifdef Q_OS_WIN
    return fromShell(path, px);
#else
    return {};
#endif
}
}  // namespace

class KeptIcon : public QIconEngine {
public:
    KeptIcon(std::shared_ptr<FileIcons> icons, QString name, QIcon icon) : m_icons(std::move(icons)), m_name(std::move(name)), m_icon(std::move(icon)) {}
    void paint(QPainter *painter, const QRect &rect, QIcon::Mode, QIcon::State) override {
        const qreal scale = painter->device() ? painter->device()->devicePixelRatio() : qApp->devicePixelRatio();
        painter->drawPixmap(rect, m_icons->picture(m_name, m_icon, rect.size(), scale));
    }
    QPixmap pixmap(const QSize &size, QIcon::Mode mode, QIcon::State state) override { return scaledPixmap(size, mode, state, 1); }
    QPixmap scaledPixmap(const QSize &size, QIcon::Mode, QIcon::State, qreal scale) override { return m_icons->picture(m_name, m_icon, size, scale); }
    // Both QIcon and its engine go by the screen's scale here: what the icon itself says is turned back into pixels.
    QSize actualSize(const QSize &size, QIcon::Mode mode, QIcon::State state) override {
        const qreal scale = qMax<qreal>(1, qApp->devicePixelRatio());
        return m_icon.actualSize((QSizeF(size) / scale).toSize(), mode, state) * scale;
    }
    QList<QSize> availableSizes(QIcon::Mode mode, QIcon::State state) override { return m_icon.availableSizes(mode, state); }
    bool isNull() override { return m_icon.isNull(); }
    QString key() const override { return QStringLiteral("KeptIcon"); }
    QIconEngine *clone() const override { return new KeptIcon(*this); }

private:
    std::shared_ptr<FileIcons> m_icons;
    QString m_name;
    QIcon m_icon;
};

class OwnIcon : public QIconEngine {
public:
    OwnIcon(std::shared_ptr<FileIcons> icons, QString path, qint64 stamp, QIcon type) : m_icons(std::move(icons)), m_path(std::move(path)), m_stamp(stamp), m_type(std::move(type)) {}
    void paint(QPainter *painter, const QRect &rect, QIcon::Mode mode, QIcon::State state) override {
        painter->drawPixmap(rect, scaledPixmap(rect.size(), mode, state, painter->device() ? painter->device()->devicePixelRatio() : qApp->devicePixelRatio()));
    }
    QPixmap pixmap(const QSize &size, QIcon::Mode mode, QIcon::State state) override { return scaledPixmap(size, mode, state, 1); }
    QPixmap scaledPixmap(const QSize &size, QIcon::Mode mode, QIcon::State state, qreal scale) override {
        const QPixmap own = m_icons->ownPicture(m_path, m_stamp, qRound(qMax(size.width(), size.height()) * scale));
        return own.isNull() ? m_type.pixmap(size, scale, mode, state) : own;
    }
    QSize actualSize(const QSize &size, QIcon::Mode mode, QIcon::State state) override {
        const qreal scale = qMax<qreal>(1, qApp->devicePixelRatio());
        return m_type.actualSize((QSizeF(size) / scale).toSize(), mode, state) * scale;
    }
    QList<QSize> availableSizes(QIcon::Mode mode, QIcon::State state) override { return m_type.availableSizes(mode, state); }
    bool isNull() override { return m_type.isNull(); }
    QString key() const override { return QStringLiteral("OwnIcon"); }
    QIconEngine *clone() const override { return new OwnIcon(*this); }

private:
    std::shared_ptr<FileIcons> m_icons;
    QString m_path;
    qint64 m_stamp;
    QIcon m_type;
};

FileIcons::FileIcons() {
    m_notify.setSingleShot(true);
    m_notify.setInterval(30);
    connect(&m_notify, &QTimer::timeout, this, &FileIcons::ready);
}

void FileIcons::pretend(std::function<QImage(const QString &, int)> read) {
    const QMutexLocker lock(&g_readLock);
    g_read = std::move(read);
}

QIcon FileIcons::own(const std::shared_ptr<FileIcons> &icons, const QString &path, qint64 stamp, const QIcon &type) {
    return QIcon(new OwnIcon(icons, path, stamp, type));
}

QIcon FileIcons::ofType(const std::shared_ptr<FileIcons> &icons, const QString &suffix, const QIcon &plain) {
    return own(icons, QStringLiteral("shell-icon.") + suffix, 0, plain);
}

std::shared_ptr<FileIcons> FileIcons::shared() {
    static std::weak_ptr<FileIcons> all;
    auto icons = all.lock();
    if (!icons) all = icons = std::make_shared<FileIcons>();
    return icons;
}

QIcon FileIcons::kept(const std::shared_ptr<FileIcons> &icons, const QString &name, const QIcon &icon) {
    return icon.isNull() ? icon : QIcon(new KeptIcon(icons, name, icon));
}

QPixmap FileIcons::picture(const QString &name, const QIcon &icon, const QSize &size, qreal scale) {
    const QString key = QStringLiteral("%1x%2@%3|").arg(size.width()).arg(size.height()).arg(scale) + name;
    if (const QPixmap *hit = m_pictures.object(key)) return *hit;
    ++m_asked;
    const QPixmap picture = icon.pixmap(size, scale);
    if (!picture.isNull()) keep(key, picture);
    return picture;
}

void FileIcons::keep(const QString &key, const QPixmap &picture) {
    m_pictures.insert(key, new QPixmap(picture), 1 + picture.width() * picture.height() / 256);
}

QPixmap FileIcons::ownPicture(const QString &path, qint64 stamp, int px) {
    const QString key = QStringLiteral("own%1@%2|").arg(px).arg(stamp) + path;
    if (const QPixmap *hit = m_pictures.object(key)) return *hit;
    if (m_pending.contains(key) || m_none.contains(key)) return {};
    const auto image = std::make_shared<QImage>();
    // The newest request goes first: what is on screen now matters more than what was scrolled past.
    const bool begun = m_reads.start(path, [image, path, px] { *image = readOwn(path, px); },
                                     [icons = QPointer<FileIcons>(this), image, key](bool done) {
                                         if (!icons) return;
                                         icons->m_pending.remove(key);
                                         if (!done) return;
                                         if (image->isNull()) {
                                             if (icons->m_none.size() >= 5000) icons->m_none.clear();
                                             icons->m_none.insert(key);
                                             return;
                                         }
                                         icons->keep(key, QPixmap::fromImage(*image));
                                         if (!icons->m_notify.isActive()) icons->m_notify.start();
                                     }, ++m_priority);
    // Not when its drive does not answer now.
    if (begun) {
        ++m_asked;
        m_pending.insert(key);
    }
    return {};
}
