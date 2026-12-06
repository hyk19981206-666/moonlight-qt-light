QT = core gui gui-private quick quickcontrols2 svg testlib
CONFIG += console c++17 testcase
CONFIG -= app_bundle
TEMPLATE = app
TARGET = rc3_light_dialogs

INCLUDEPATH += ../../app
DEFINES += MOONLIGHT_APP_SRC_DIR=\\\"$$PWD/../../app\\\"
DEFINES += MOONLIGHT_EVIDENCE_DIR=\\\"$$PWD/../../../evidence/rc3_screenshots\\\"
RESOURCES += ../../app/resources.qrc

SOURCES += main.cpp
