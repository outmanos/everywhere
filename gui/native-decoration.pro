TEMPLATE = lib
CONFIG += plugin c++20 release warn_on
QT += widgets
TARGET = everywhere-native-title
INCLUDEPATH += /usr/include/KF6 /usr/include/KDecoration3 /usr/include/KF6/KCoreAddons /usr/include/KF6/KColorScheme /usr/include/KF6/KConfigCore /usr/include/KF6/KConfig
LIBS += -lkdecorations3 -lkdecorations3private -lKF6CoreAddons -lKF6ColorScheme -lKF6ConfigCore
SOURCES += src/nativetitlekde.cpp
HEADERS += src/nativetitleapi.h

# KWindowShadow is optional even when the decoration renderer is available.
exists(/usr/include/KF6/KWindowSystem/KWindowShadow) {
    DEFINES += EVERYWHERE_KDE_SHADOW
    INCLUDEPATH += /usr/include/KF6/KWindowSystem
    LIBS += -lKF6WindowSystem
}
