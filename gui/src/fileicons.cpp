#include "fileicons.h"

#include <QGuiApplication>
#include <QIconEngine>
#include <QPainter>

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
    if (!picture.isNull()) m_pictures.insert(key, new QPixmap(picture), 1 + picture.width() * picture.height() / 256);
    return picture;
}
