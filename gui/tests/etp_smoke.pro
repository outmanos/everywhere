QT = core network
CONFIG += console c++20
CONFIG -= app_bundle
TARGET = etp-smoke
INCLUDEPATH += ../src
SOURCES += etp_smoke.cpp ../src/etpclient.cpp
