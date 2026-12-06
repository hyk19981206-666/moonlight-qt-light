QT = core gui gui-private quick quickcontrols2 svg testlib
CONFIG += console c++17 testcase
CONFIG -= app_bundle
TEMPLATE = app
TARGET = rc3_more_tools

INCLUDEPATH += ../../app ../../app/gui
DEFINES += MOONLIGHT_APP_SRC_DIR=\\\"$$PWD/../../app\\\"
DEFINES += MOONLIGHT_EVIDENCE_DIR=\\\"$$PWD/../../../evidence/rc3_screenshots\\\"

RESOURCES += rc3_more_tools_icons.qrc

HEADERS += ../../app/gui/devicetoolbarorderstore.h
SOURCES += ../../app/gui/devicetoolbarorderstore.cpp \
           main.cpp
