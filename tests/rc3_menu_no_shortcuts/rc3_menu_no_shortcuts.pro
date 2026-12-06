QT = core gui svg testlib
CONFIG += console c++17 testcase
CONFIG -= app_bundle
TEMPLATE = app
TARGET = rc3_menu_no_shortcuts

INCLUDEPATH += ../../app
RESOURCES += ../../app/resources.qrc

DEFINES += MOONLIGHT_RC3_SCREENSHOT_DIR=\\\"$$PWD/../../../evidence/rc3_screenshots\\\"

SOURCES += main.cpp \
    ../../app/streaming/streamruntimecontrollers.cpp \
    ../../app/streaming/video/cascademenulayout.cpp \
    ../../app/streaming/video/overlaymenupanel.cpp

HEADERS += \
    ../../app/streaming/streamruntimecontrollers.h \
    ../../app/streaming/video/cascademenulayout.h \
    ../../app/streaming/video/overlaymenupanel.h \
    ../../app/streaming/video/overlayrasterwindow.h \
    ../../app/streaming/video/overlaywindowpolicy.h \
    ../../app/streaming/video/uuiconrenderer.h
