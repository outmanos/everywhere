QT = core network
CONFIG += console c++20
CONFIG -= app_bundle
TARGET = local-cancel-smoke
INCLUDEPATH += ../src
SOURCES += local_cancel_smoke.cpp ../src/protocol.cpp ../src/etpclient.cpp
