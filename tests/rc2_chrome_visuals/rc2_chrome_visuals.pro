QT = core gui gui-private quick quickcontrols2 svg testlib
CONFIG += console c++17 testcase
CONFIG -= app_bundle
TEMPLATE = app
TARGET = rc2_chrome_visuals

INCLUDEPATH += ../../app
DEFINES += MOONLIGHT_APP_SRC_DIR=\\\"$$PWD/../../app\\\"
DEFINES += MOONLIGHT_ARTIFACT_DIR=\\\"$$OUT_PWD/screenshots\\\"
win32:LIBS += user32.lib dwmapi.lib
RESOURCES += ../../app/resources.qrc

SOURCES += main.cpp \
    ../../app/streaming/video/streamcontrolbarwindow.cpp \
    ../../app/streaming/video/streamviewportgeometry.cpp
HEADERS += \
    ../../app/streaming/video/overlayrasterwindow.h \
    ../../app/streaming/video/streamcontrolbarwindow.h \
    ../../app/streaming/video/uuiconrenderer.h
