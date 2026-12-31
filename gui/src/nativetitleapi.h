#pragma once
#include <QAbstractButton>
#include <QPoint>
// Optional desktop module. Keeping it dynamically loaded avoids a KDE runtime dependency for the GUI.
struct NativeTitleApi {
    unsigned version;
    QObject *(*create)(QWidget *window, QObject *parent, void (*menu)(void *, const QPoint &), void *context);
    QAbstractButton *(*button)(QObject *session, int kind, QWidget *parent);
};
using NativeTitleEntry = const NativeTitleApi *(*)();
