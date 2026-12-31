#include "appicon.h"

#include <QApplication>
#include <QGuiApplication>
#include <QPalette>
#include <QStyleHints>

bool isDarkTheme() {
    const Qt::ColorScheme scheme = QGuiApplication::styleHints()->colorScheme();
    if (scheme != Qt::ColorScheme::Unknown) return scheme == Qt::ColorScheme::Dark;
    return QApplication::palette().color(QPalette::Window).lightness() < 128;
}

QIcon appIcon(bool dark) {
    const QIcon scalable(dark ? QStringLiteral(":/icons/resources/everywhere-gradient.svg")
                              : QStringLiteral(":/icons/resources/everywhere-white.svg"));
    // The decoration theme chooses its own icon size. Render the vector at that size and device scale.
    if (!scalable.pixmap(QSize(16, 16)).isNull()) return scalable;

    // The PNGs keep the window icon available on installations without Qt's SVG icon engine.
    QIcon icon;
    const QString kind = dark ? QStringLiteral("dark") : QStringLiteral("light");
    for (const int size : {16, 24, 32, 48, 64, 128, 256})
        icon.addFile(QStringLiteral(":/icons/resources/%1-%2.png").arg(kind).arg(size), QSize(size, size));
    return icon;
}
