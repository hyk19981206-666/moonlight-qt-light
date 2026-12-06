QT = core gui testlib
CONFIG += console c++17 testcase
CONFIG -= app_bundle
TEMPLATE = app
TARGET = stream_ui

INCLUDEPATH += ../../app
SOURCES += main.cpp \
    ../../app/streaming/bandwidth.cpp \
    ../../app/streaming/streamruntimecontrollers.cpp \
    ../../app/streaming/video/cascademenulayout.cpp \
    ../../app/streaming/video/streamnetworkmetrics.cpp
HEADERS += \
    ../../app/streaming/bandwidth.h \
    ../../app/streaming/streamruntimecontrollers.h \
    ../../app/streaming/video/cascademenulayout.h \
    ../../app/streaming/video/streamnetworkmetrics.h
