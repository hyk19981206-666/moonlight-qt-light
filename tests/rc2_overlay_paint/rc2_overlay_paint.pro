QT = core gui svg testlib
CONFIG += console c++17 testcase
CONFIG -= app_bundle
TEMPLATE = app
TARGET = rc2_overlay_paint

INCLUDEPATH += ../../app
win32:LIBS += user32.lib

SOURCES += main.cpp \
    ../../app/streaming/bandwidth.cpp \
    ../../app/streaming/video/streamcontrolbarwindow.cpp \
    ../../app/streaming/video/streamnetworkmetrics.cpp \
    ../../app/streaming/video/streamnetworkoverlaywindow.cpp \
    ../../app/streaming/video/streamviewportgeometry.cpp
HEADERS += ../../app/streaming/video/overlayrasterwindow.h \
    ../../app/streaming/video/streamcontrolbarwindow.h \
    ../../app/streaming/video/streamnetworkoverlaywindow.h
