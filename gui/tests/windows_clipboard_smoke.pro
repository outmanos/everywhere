QT = core gui widgets
CONFIG += console c++20
CONFIG -= app_bundle
TARGET = windows-clipboard-smoke
INCLUDEPATH += ../src
SOURCES += windows_clipboard_smoke.cpp ../src/windowsclipboard.cpp
win32: LIBS += -luuid -lole32 -lshell32
