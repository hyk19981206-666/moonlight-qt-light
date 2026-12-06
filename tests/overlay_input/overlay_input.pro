QT = core testlib
CONFIG += console c++17 testcase
CONFIG -= app_bundle
TEMPLATE = app
TARGET = overlay_input

INCLUDEPATH += ../../app
SOURCES += main.cpp \
    ../../app/streaming/video/streamviewportgeometry.cpp \
    ../../app/streaming/input/streamoverlayinputcontroller.cpp
HEADERS += ../../app/streaming/video/streamviewportgeometry.h \
    ../../app/streaming/input/streamoverlayinputcontroller.h
