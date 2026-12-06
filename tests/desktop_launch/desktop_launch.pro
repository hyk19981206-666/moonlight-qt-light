QT = core testlib
CONFIG += console c++17 testcase
CONFIG -= app_bundle
TEMPLATE = app
TARGET = desktop_launch

INCLUDEPATH += ../../app
SOURCES += main.cpp \
    ../../app/backend/desktopresolver.cpp \
    ../../app/gui/desktoplaunchcontroller.cpp
HEADERS += ../../app/backend/desktopresolver.h \
    ../../app/gui/desktoplaunchcontroller.h
