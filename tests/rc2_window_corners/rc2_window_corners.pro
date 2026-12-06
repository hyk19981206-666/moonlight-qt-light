QT = core gui quick svg testlib
CONFIG += console c++17 testcase
CONFIG -= app_bundle
TEMPLATE = app
TARGET = rc2_window_corners

INCLUDEPATH += ../../app
win32:LIBS += user32.lib dwmapi.lib
RESOURCES += ../../app/resources.qrc

SOURCES += main.cpp \
    ../../app/gui/windowswindowchrome.cpp \
    ../../app/streaming/video/streamcontrolbarwindow.cpp \
    ../../app/streaming/video/streamviewportgeometry.cpp
HEADERS += ../../app/gui/windowswindowchrome.h \
    ../../app/streaming/video/overlayrasterwindow.h \
    ../../app/streaming/video/streamcontrolbarwindow.h
