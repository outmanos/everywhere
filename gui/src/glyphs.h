#pragma once

#include <QBuffer>
#include <QColor>
#include <QFile>
#include <QIcon>
#include <QIconEngine>
#include <QImage>
#include <QImageReader>
#include <QPainter>
#include <QPixmap>

// Windows: the small icons of the search box and the status bar, drawn as vectors at whatever size they are asked for (so they
// stay crisp at any scale and weigh the same in every box), and used for the clear button of text fields and nothing from the
// theme: Qt answers `edit-find` and `edit-clear` there with glyphs from a system icon font that come out stretched.
namespace Glyphs {

enum class Glyph { Search, Clear, History, Details, Thumbnails, Plus };

class GlyphEngine final : public QIconEngine {
public:
    GlyphEngine(Glyph glyph, const QColor &color) : m_glyph(glyph), m_color(color) {}
    void paint(QPainter *painter, const QRect &rect, QIcon::Mode mode, QIcon::State) override {
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        QColor color = m_color;
        if (mode == QIcon::Disabled) color.setAlphaF(color.alphaF() * 0.4);
        // The search box's three are drawn on a 24 unit grid with one stroke weight and one size for what they hold (the lens, the
        // cross and the chevron are each about 12 units across, centered), so they look like one set; the two view icons on a 16 unit one.
        const bool large = m_glyph == Glyph::Search || m_glyph == Glyph::Clear || m_glyph == Glyph::History || m_glyph == Glyph::Plus;
        const qreal grid = large ? 24.0 : 16.0;
        const qreal scale = qMin(rect.width(), rect.height()) / grid;
        painter->translate(rect.x() + (rect.width() - grid * scale) / 2.0, rect.y() + (rect.height() - grid * scale) / 2.0);
        painter->scale(scale, scale);
        painter->setPen(QPen(color, large ? 1.8 : 1.75, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        switch (m_glyph) {
        case Glyph::Search:
            painter->drawEllipse(QRectF(7.6, 4.6, 11.6, 11.6));
            painter->drawLine(QPointF(17.5, 14.5), QPointF(22.0, 19.0));
            break;
        case Glyph::Clear:
            painter->drawLine(QPointF(7.2, 7.2), QPointF(16.8, 16.8));
            painter->drawLine(QPointF(7.2, 16.8), QPointF(16.8, 7.2));
            break;
        case Glyph::History:
            painter->drawPolyline(QPolygonF({QPointF(6.5, 9.5), QPointF(12, 15), QPointF(17.5, 9.5)}));
            break;
        case Glyph::Plus:
            painter->drawLine(QPointF(12, 6), QPointF(12, 18));
            painter->drawLine(QPointF(6, 12), QPointF(18, 12));
            break;
        case Glyph::Details:
            for (int y : {4, 8, 12}) {
                painter->drawPoint(QPointF(2.5, y));
                painter->drawLine(QPointF(5.5, y), QPointF(13.5, y));
            }
            break;
        case Glyph::Thumbnails:
            for (int x : {2, 9})
                for (int y : {2, 9})
                    painter->drawRect(QRectF(x, y, 5, 5));
            break;
        }
        painter->restore();
    }
    QPixmap pixmap(const QSize &size, QIcon::Mode mode, QIcon::State state) override {
        QPixmap result(size);
        result.fill(Qt::transparent);
        QPainter painter(&result);
        paint(&painter, QRect(QPoint(0, 0), size), mode, state);
        return result;
    }
    QPixmap scaledPixmap(const QSize &size, QIcon::Mode mode, QIcon::State state, qreal scale) override {
        const QSize physical(qMax(1, qRound(size.width() * scale)), qMax(1, qRound(size.height() * scale)));
        QPixmap result(physical);
        result.setDevicePixelRatio(scale);
        result.fill(Qt::transparent);
        QPainter painter(&result);
        paint(&painter, QRect(QPoint(0, 0), size), mode, state);
        return result;
    }
    QIconEngine *clone() const override { return new GlyphEngine(*this); }

private:
    Glyph m_glyph;
    QColor m_color;
};

// The same icons from SVG files (`gui/resources/glyphs`): the file's `currentColor` is replaced by the color asked for and the picture is
// made at the size asked for, through Qt's SVG image plugin (so Qt's SVG library is not linked, as it is not for the program's own icon).
// Where the plugin is missing the icons are painted by `GlyphEngine` as before.
class SvgGlyphEngine final : public QIconEngine {
public:
    SvgGlyphEngine(Glyph glyph, const QColor &color) : m_glyph(glyph), m_color(color) {}
    static bool available() {
        static const bool yes = QImageReader::supportedImageFormats().contains("svg");
        return yes;
    }
    void paint(QPainter *painter, const QRect &rect, QIcon::Mode mode, QIcon::State) override {
        const qreal ratio = painter->device()->devicePixelRatioF();
        QImage image = render(rect.size() * ratio, mode);
        image.setDevicePixelRatio(ratio);
        painter->drawImage(rect.topLeft(), image);
    }
    QPixmap pixmap(const QSize &size, QIcon::Mode mode, QIcon::State) override { return QPixmap::fromImage(render(size, mode)); }
    QPixmap scaledPixmap(const QSize &size, QIcon::Mode mode, QIcon::State, qreal scale) override {
        QImage image = render(QSize(qMax(1, qRound(size.width() * scale)), qMax(1, qRound(size.height() * scale))), mode);
        image.setDevicePixelRatio(scale);
        return QPixmap::fromImage(image);
    }
    QIconEngine *clone() const override { return new SvgGlyphEngine(*this); }

private:
    static const char *file(Glyph glyph) {
        switch (glyph) {
        case Glyph::Search: return "search";
        case Glyph::Clear: return "clear";
        case Glyph::History: return "chevron-down";
        case Glyph::Details: return "view-details";
        case Glyph::Thumbnails: return "view-thumbnails";
        case Glyph::Plus: return "plus";
        }
        return "";
    }
    QImage render(const QSize &size, QIcon::Mode mode) const {
        QFile source(QStringLiteral(":/icons/resources/glyphs/%1.svg").arg(QLatin1String(file(m_glyph))));
        QByteArray svg = source.open(QIODevice::ReadOnly) ? source.readAll() : QByteArray();
        QColor ink = m_color;
        const qreal alpha = ink.alphaF() * (mode == QIcon::Disabled ? 0.4 : 1.0);
        ink.setAlpha(255);
        svg.replace("currentColor", ink.name(QColor::HexRgb).toLatin1());
        QBuffer buffer(&svg);
        buffer.open(QIODevice::ReadOnly);
        QImageReader reader(&buffer, "svg");
        reader.setScaledSize(size);
        QImage image = reader.read();
        if (image.isNull()) return QImage(size, QImage::Format_ARGB32_Premultiplied);
        image = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        if (alpha < 1.0) {
            QPainter painter(&image);
            painter.setCompositionMode(QPainter::CompositionMode_DestinationIn);
            painter.fillRect(image.rect(), QColor::fromRgbF(0, 0, 0, alpha));
        }
        return image;
    }

    Glyph m_glyph;
    QColor m_color;
};

inline QIcon icon(Glyph glyph, const QColor &color) {
    if (SvgGlyphEngine::available()) return QIcon(new SvgGlyphEngine(glyph, color));
    return QIcon(new GlyphEngine(glyph, color));
}

}  // namespace Glyphs
