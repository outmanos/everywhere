# Build target/gui first and do not rebuild it while linking this integration test.
QT = widgets network
linux:qtHaveModule(waylandclient): QT += waylandclient
CONFIG += console c++20
CONFIG -= app_bundle
TARGET = property-catalog-smoke
INCLUDEPATH += ../src
SOURCES += property_catalog_smoke.cpp
GUI_BUILD = $$clean_path($$PWD/../../target/gui)
LIBS += $$files($$GUI_BUILD/*.o)
LIBS -= $$GUI_BUILD/main.o
PRE_TARGETDEPS += $$files($$GUI_BUILD/*.o)
PRE_TARGETDEPS -= $$GUI_BUILD/main.o
