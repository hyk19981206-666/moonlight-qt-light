QT = core gui network qml svg testlib
CONFIG += console c++17 testcase
# nmake's batch inference sees both sibling test directories' main.cpp.
win32-msvc*:CONFIG += no_batch
CONFIG -= app_bundle
TEMPLATE = app
TARGET = rc4_integration

APP = $$PWD/../../app
MDNS = $$PWD/../../qmdnsengine/qmdnsengine/src
POWER_FIXTURES = $$PWD/../rc3_power_command
INCLUDEPATH += $$APP $$MDNS/include $$PWD/../../qmdnsengine \
    $$PWD/../../moonlight-common-c/moonlight-common-c/src
RESOURCES += $$APP/resources.qrc

win32:LIBS += user32.lib

SOURCES += \
    main.cpp \
    $$POWER_FIXTURES/teststubs.cpp \
    $$APP/backend/nvaddress.cpp \
    $$APP/backend/nvapp.cpp \
    $$APP/backend/desktopresolver.cpp \
    $$APP/backend/powercommandresolver.cpp \
    $$APP/gui/desktoplaunchcontroller.cpp \
    $$APP/gui/hostpowercontroller.cpp \
    $$APP/streaming/bandwidth.cpp \
    $$APP/streaming/input/streamoverlayinputcontroller.cpp \
    $$APP/streaming/video/streamcontrolbarwindow.cpp \
    $$APP/streaming/video/streamnetworkmetrics.cpp \
    $$APP/streaming/video/streamnetworkoverlaywindow.cpp \
    $$APP/streaming/video/streamviewportgeometry.cpp \
    $$files($$MDNS/src/*.cpp)

HEADERS += \
    $$POWER_FIXTURES/teststubs.h \
    $$APP/backend/computermanager.h \
    $$APP/backend/nvhttp.h \
    $$APP/settings/compatfetcher.h \
    $$APP/gui/desktoplaunchcontroller.h \
    $$APP/gui/hostpowercontroller.h \
    $$APP/gui/powerdisconnectintent.h \
    $$APP/streaming/video/compactnetworkcadence.h \
    $$APP/streaming/video/overlayrasterwindow.h \
    $$APP/streaming/video/streamcontrolbarwindow.h \
    $$APP/streaming/video/streamnetworkoverlaywindow.h \
    $$files($$MDNS/include/qmdnsengine/*.h) \
    $$files($$MDNS/src/*_p.h)
