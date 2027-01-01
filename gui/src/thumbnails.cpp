#include "thumbnails.h"
#include "drawing.h"
#include "files.h"
#include "protocol.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>
#include <QImageReader>
#include <QPointer>
#include <QThread>
#include <QFile>
#include <QUrl>
#include <QDateTime>
#include <algorithm>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <shlobj.h>
#include <shobjidl.h>
#endif

namespace {
constexpr qint64 LargestFile = 200LL << 20;  // bigger files are not decoded for a thumbnail
constexpr qint64 LookAgain = 30000;          // milliseconds until the desktop's cache is asked again for a file it had none of

QString g_cacheFolder;
bool g_cacheSet = false;  // setCacheFolder was called; until then the user's cache folder is used
QString g_desktopFolder;
bool g_desktopSet = false;

QString cacheFile(const QString &key) {
    const QString folder = Thumbnails::cacheFolder();
    if (folder.isEmpty()) return {};
    return folder + QLatin1Char('/') + QString::fromLatin1(QCryptographicHash::hash(key.toUtf8(), QCryptographicHash::Sha1).toHex()) + QStringLiteral(".png");
}

QSet<QString> readableExtensions() {
    QSet<QString> out;
    for (const QByteArray &f : QImageReader::supportedImageFormats()) out.insert(QString::fromLatin1(f).toLower());
    out.insert(QStringLiteral("jpg"));  // the jpeg plugin is listed as "jpeg"
    if (!out.contains(QStringLiteral("jpeg"))) out.remove(QStringLiteral("jpg"));
    return out;
}
// The file's address as a program may have written it: Qt's, or GLib's, which leaves other characters as they are.
QList<QByteArray> addresses(const QString &path) {
    QList<QByteArray> out{Files::url(path).toEncoded(QUrl::FullyEncoded)};
    const QByteArray glib = "file://" + ev::encodePath(path).toPercentEncoding("/!$&'()*+,:=@");
    if (glib != out.first()) out << glib;
    return out;
}

// The thumbnail the desktop has of the file, when it is of the file as it is now. The smallest that is big enough; without
// one, the biggest there is, unless `bigEnough` asks for no less.
QImage fromDesktop(const QString &path, int px, bool bigEnough) {
    const QString folder = Thumbnails::desktopFolder();
    if (folder.isEmpty()) return {};
    const QFileInfo file(Files::Readable(path).path());
    const QString written = QString::number(file.lastModified().toSecsSinceEpoch());
    const QDateTime changed = file.metadataChangeTime();
    struct Size { const char *name; int px; };
    static const Size sizes[] = {{"normal", 128}, {"large", 256}, {"x-large", 512}, {"xx-large", 1024}};
    QList<Size> order;
    for (const Size &size : sizes)
        if (size.px >= px) order << size;
    for (int i = 3; i >= 0 && !bigEnough; --i)
        if (sizes[i].px < px) order << sizes[i];
    for (const QByteArray &address : addresses(path)) {
        const QString name = QString::fromLatin1(QCryptographicHash::hash(address, QCryptographicHash::Md5).toHex()) + QStringLiteral(".png");
        for (const Size &size : std::as_const(order)) {
            const QString made = folder + QLatin1Char('/') + QLatin1String(size.name) + QLatin1Char('/') + name;
            // The file may be another one with the same date since. (Without `bigEnough` there would be no picture at all.)
            if (bigEnough && QFileInfo(made).lastModified() < changed) continue;
            QImageReader reader(made, "png");
            const QSize full = reader.size();
            if (!full.isValid() || full.width() > 2048 || full.height() > 2048) continue;
            QImage image = reader.read();
            // Asked of the image: the reader does not know a key with colons in it. Some programs write a fraction of the
            // second as well.
            if (image.isNull() || image.text(QStringLiteral("Thumb::MTime")).section(QLatin1Char('.'), 0, 0) != written) continue;
            if (image.width() > px || image.height() > px) image = image.scaled(px, px, Qt::KeepAspectRatio, Qt::SmoothTransformation);
            return image;
        }
    }
    return {};
}

#ifdef Q_OS_WIN
// The thumbnail Windows has of the file or makes now, as in Explorer: by whatever program is set up for its type.
QImage fromShell(const QString &path, int px) {
    const QString native = QDir::toNativeSeparators(path);
    const auto *name = reinterpret_cast<const wchar_t *>(native.utf16());
    const DWORD attributes = GetFileAttributesW(name);
    if (attributes == INVALID_FILE_ATTRIBUTES) return {};
    // A file that is only in the cloud is not fetched for a picture of it.
    constexpr DWORD away = 0x1000 | 0x40000 | 0x400000;  // OFFLINE, RECALL_ON_OPEN, RECALL_ON_DATA_ACCESS
    const int only = SIIGBF_THUMBNAILONLY | ((attributes & away) ? SIIGBF_INCACHEONLY : 0);
    QImage image;
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    IShellItemImageFactory *item = nullptr;
    if (SUCCEEDED(SHCreateItemFromParsingName(name, nullptr, IID_PPV_ARGS(&item)))) {
        HBITMAP bitmap = nullptr;
        if (SUCCEEDED(item->GetImage(SIZE{px, px}, static_cast<SIIGBF>(only), &bitmap)) && bitmap) {
            // Copied here, the top line first: QImage::fromHBITMAP makes what is transparent black.
            BITMAP about = {};
            if (GetObjectW(bitmap, sizeof about, &about) && about.bmBitsPixel == 32) {
                image = QImage(about.bmWidth, about.bmHeight, QImage::Format_ARGB32_Premultiplied);
                BITMAPINFO as = {};
                as.bmiHeader = {sizeof as.bmiHeader, about.bmWidth, -about.bmHeight, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
                const HDC screen = GetDC(nullptr);
                if (!image.isNull() && !GetDIBits(screen, bitmap, 0, static_cast<UINT>(about.bmHeight), image.bits(), &as, DIB_RGB_COLORS)) image = {};
                ReleaseDC(nullptr, screen);
            } else {
                image = QImage::fromHBITMAP(bitmap);
            }
            DeleteObject(bitmap);
        }
        item->Release();
    }
    if (SUCCEEDED(com)) CoUninitialize();
    // Some programs leave the opacity at zero, and mean a picture without any.
    if (image.format() == QImage::Format_ARGB32_Premultiplied || image.format() == QImage::Format_ARGB32) {
        bool seen = false;
        for (int y = 0; y < image.height() && !seen; ++y) {
            const auto *line = reinterpret_cast<const QRgb *>(image.constScanLine(y));
            seen = std::any_of(line, line + image.width(), [](QRgb pixel) { return qAlpha(pixel) != 0; });
        }
        if (!seen) image.reinterpretAsFormat(QImage::Format_RGB32);
    }
    if (image.width() > px || image.height() > px) image = image.scaled(px, px, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    return image;
}
#endif
}  // namespace

void Thumbnails::setDesktopFolder(const QString &folder) {
    g_desktopFolder = folder;
    g_desktopSet = true;
}

QString Thumbnails::desktopFolder() {
    if (g_desktopSet) return g_desktopFolder;
#ifdef Q_OS_WIN
    return {};
#else
    const QString base = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation);
    return base.isEmpty() ? QString() : base + QStringLiteral("/thumbnails");
#endif
}

void Thumbnails::setCacheFolder(const QString &folder) {
    g_cacheFolder = folder;
    g_cacheSet = true;
}

QString Thumbnails::cacheFolder() {
    if (g_cacheSet) return g_cacheFolder;
    const QString base = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    return base.isEmpty() ? QString() : base + QStringLiteral("/thumbnails");
}

Thumbnails::Thumbnails(QObject *parent) : QObject(parent), m_reads(qBound(3, QThread::idealThreadCount() / 2, 8)) {
    m_clock.start();
    // Cut the cache back if it has grown, without holding anything up.
    m_reads.start(cacheFolder(), [folder = cacheFolder()] {
        if (folder.isEmpty() || !QDir(folder).exists()) return;
        QFileInfoList files = QDir(folder).entryInfoList({QStringLiteral("*.png")}, QDir::Files, QDir::Time);  // newest first
        qint64 total = 0;
        for (const QFileInfo &f : files) total += f.size();
        if (total <= (400LL << 20)) return;
        for (int i = static_cast<int>(files.size()) - 1; i >= 0 && total > (300LL << 20); --i) {
            total -= files[i].size();
            QFile::remove(files[i].absoluteFilePath());
        }
    }, {}, -1000);
    m_notify.setSingleShot(true);
    m_notify.setInterval(30);
    connect(&m_notify, &QTimer::timeout, this, &Thumbnails::ready);
}

bool Thumbnails::canRead(const QString &name) {
    static const QSet<QString> known = readableExtensions();
    const int dot = name.lastIndexOf(QLatin1Char('.'));
    return dot > 0 && known.contains(name.mid(dot + 1).toLower());
}

QPixmap Thumbnails::lookup(const QString &path, qint64 stamp, int px, qreal ratio) {
    if (px <= 0) return {};
    const QString k = key(path, stamp);
    const int want = qRound(px * ratio);
    Shown *shown = m_shown.object(k);
    if (shown && shown->px == want && !shown->rough) return shown->pixmap;
    const auto show = [&](QImage image, bool whole, bool rough) {
        if (const int side = qMax(image.width(), image.height()); side > want || (rough && !whole)) {
            image = image.scaled(want, want, Qt::KeepAspectRatio, rough ? Qt::FastTransformation : Qt::SmoothTransformation);
            whole = false;
        }
        QPixmap pixmap = QPixmap::fromImage(image);
        // A small picture stays as small as it is.
        pixmap.setDevicePixelRatio(qBound<qreal>(1, qreal(qMax(image.width(), image.height())) / px, qMax<qreal>(1, ratio)));
        m_shown.insert(k, new Shown{pixmap, want, whole, rough}, 1 + static_cast<int>(image.sizeInBytes() >> 10));
        return pixmap;
    };
    if (const Source *source = m_sources.object(k); source && source->px >= want)
        return show(source->image, qMax(source->image.width(), source->image.height()) < source->px, false);
    if (shown && !shown->rough && (shown->whole || shown->px >= want)) return show(shown->pixmap.toImage(), shown->whole, false);
    ask(k, path, qMax(want, qRound(Largest * ratio)));
    // Larger than it was: stretched until the file has been read again.
    if (shown) return shown->px == want ? shown->pixmap : show(shown->pixmap.toImage(), shown->whole, true);
    return {};
}

void Thumbnails::ask(const QString &k, const QString &path, int px) {
    const bool picture = canRead(path);
#ifndef Q_OS_WIN
    if (!picture && desktopFolder().isEmpty()) return;
#endif
    if (m_pending.contains(k)) return;
    if (const auto failed = m_failed.constFind(k); failed != m_failed.constEnd() && (picture || m_clock.elapsed() - *failed < LookAgain)) return;
    // The newest request goes first: what is on screen now matters more than what was scrolled past.
    const auto image = std::make_shared<QImage>();
    const bool begun = m_reads.start(path, [image, k, path, px] { *image = read(QString::number(px) + QLatin1Char('|') + k, path, px); },
                                     [owner = QPointer<Thumbnails>(this), image, k, px](bool done) {
                                         if (owner && done) owner->arrived(k, *image, px);
                                         else if (owner) owner->m_pending.remove(k);
                                     }, ++m_priority);
    // Its drive does not answer now.
    if (begun) m_pending.insert(k);
}

// In a thread of its own.
QImage Thumbnails::read(const QString &key, const QString &path, int px) {
    QImage image;
    // A picture made before is read back: much quicker than decoding the original again.
    const bool picture = canRead(path);
    const QString cached = picture ? cacheFile(key) : QString();
    if (!cached.isEmpty() && QFile::exists(cached) && image.load(cached, "PNG") && !image.isNull()) return image;
#ifdef Q_OS_WIN
    if (!picture) return fromShell(path, px);
#endif
    image = fromDesktop(path, px, picture);
    if (!image.isNull() || !picture) return image;
    const Files::Readable readable(path);
    // (A pipe would wait for somebody to write into it, and a device may have no end.)
    if (const QFileInfo info(readable.path()); !info.isFile() || info.size() > LargestFile) return image;
    QImageReader reader(readable.path());
    reader.setAutoTransform(true);
    const bool drawing = Drawing::is(reader);
    const QSize size = drawing ? QSize() : reader.size();
    if (drawing) image = Drawing::read(readable.path(), {px, px});
    if (size.isValid() && !size.isEmpty()) {
        QSize scaled = size;
        if (size.width() > px || size.height() > px) scaled.scale(px, px, Qt::KeepAspectRatio);
        reader.setScaledSize(scaled);
        image = reader.read();
    }
    if (!image.isNull() && !cached.isEmpty()) {
        QDir().mkpath(cacheFolder());
        image.save(cached, "PNG", 1);  // quick to write, small enough
    }
    return image;
}

void Thumbnails::arrived(const QString &key, const QImage &image, int px) {
    m_pending.remove(key);
    if (image.isNull()) {
        // Many more than a window shows; those that come on screen again are tried again.
        if (m_failed.size() >= 5000) m_failed.clear();
        m_failed.insert(key, m_clock.elapsed());
        return;
    }
    m_failed.remove(key);
    m_sources.insert(key, new Source{image, px}, 1 + static_cast<int>(image.sizeInBytes() >> 10));
    if (!m_notify.isActive()) m_notify.start();
}
