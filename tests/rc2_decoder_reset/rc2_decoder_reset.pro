QT = core gui qml svg testlib
CONFIG += console c++17 testcase
CONFIG -= app_bundle
TEMPLATE = app
TARGET = rc2_decoder_reset

INCLUDEPATH += ../../app ../../moonlight-common-c/moonlight-common-c/src
DEFINES += SDL_MAIN_HANDLED
win32 {
    INCLUDEPATH += ../../libs/windows/include/x64/SDL2
    LIBS += user32.lib
}

SOURCES += main.cpp \
    ../../app/streaming/video/streamcontrolbarwindow.cpp \
    ../../app/streaming/video/streamviewportgeometry.cpp
HEADERS += ../../app/streaming/video/overlayrasterwindow.h \
    ../../app/streaming/video/streamcontrolbarwindow.h \
    ../../app/streaming/video/streamdecoderreset.h
