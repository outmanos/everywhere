# Build target/gui first and do not rebuild it while linking this integration test.
QT = widgets network
CONFIG += console c++20
CONFIG -= app_bundle
TARGET = status-smoke
INCLUDEPATH += ../src
SOURCES += status_smoke.cpp
GUI_BUILD = $$clean_path($$PWD/../../target/gui)
LIBS += $$files($$GUI_BUILD/*.o)
LIBS -= $$GUI_BUILD/main.o
