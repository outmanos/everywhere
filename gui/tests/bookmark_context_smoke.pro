# Build target/gui first and do not rebuild it while linking this integration test.
QT = widgets network
CONFIG += console c++20
CONFIG -= app_bundle
TARGET = bookmark-context-smoke
INCLUDEPATH += ../src
SOURCES += bookmark_context_smoke.cpp
GUI_BUILD = $$clean_path($$PWD/../../target/gui)
LIBS += $$files($$GUI_BUILD/*.o)
LIBS -= $$GUI_BUILD/main.o
