QT = core gui gui-private network quick quickcontrols2 svg testlib
CONFIG += console c++17 testcase no_batch
CONFIG -= app_bundle
TEMPLATE = app
TARGET = rc3_cover_and_bg

INCLUDEPATH += ../../app
DEFINES += MOONLIGHT_APP_SRC_DIR=\\\"$$PWD/../../app\\\"
DEFINES += MOONLIGHT_EVIDENCE_DIR=\\\"$$OUT_PWD\\\"

RESOURCES += ../../app/resources.qrc \
    rc3_cover_icons.qrc

SOURCES += main.cpp \
    ../../app/imageutils.cpp \
    ../../app/pipwbackground.cpp

HEADERS += \
    ../../app/imageutils.h \
    ../../app/pipwbackground.h
