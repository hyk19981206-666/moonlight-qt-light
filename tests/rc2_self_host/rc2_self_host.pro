QT += network quick concurrent testlib
CONFIG += console c++17 testcase
CONFIG -= app_bundle
TEMPLATE = app
TARGET = rc2_self_host
DEFINES += SDL_MAIN_HANDLED

APP = $$PWD/../../app
MDNS = $$PWD/../../qmdnsengine/qmdnsengine/src
INCLUDEPATH += $$APP $$MDNS/include $$PWD/../../qmdnsengine \
    $$PWD/../../moonlight-common-c/moonlight-common-c/src
win32: INCLUDEPATH += $$PWD/../../libs/windows/include $$PWD/../../libs/windows/include/x64 \
    $$PWD/../../libs/windows/include/x64/SDL2

SOURCES += main.cpp testservices.cpp \
    $$APP/backend/computermanager.cpp $$APP/backend/nvcomputer.cpp \
    $$APP/backend/nvapp.cpp $$APP/backend/nvaddress.cpp $$APP/backend/desktopresolver.cpp \
    $$APP/gui/computermodel.cpp $$APP/gui/appmodel.cpp \
    $$APP/gui/desktoplaunchcontroller.cpp $$APP/gui/desktoplaunchbackend.cpp \
    $$APP/streaming/bandwidth.cpp \
    $$APP/streaming/input/streamoverlayinputcontroller.cpp \
    $$APP/streaming/video/streamnetworkmetrics.cpp $$APP/streaming/video/streamviewportgeometry.cpp \
    $$files($$MDNS/src/*.cpp)

HEADERS += testservices.h \
    $$APP/backend/computermanager.h $$APP/backend/nvhttp.h $$APP/backend/boxartmanager.h \
    $$APP/settings/compatfetcher.h $$APP/settings/streamingpreferences.h $$APP/streaming/session.h \
    $$APP/gui/computermodel.h $$APP/gui/appmodel.h $$APP/gui/desktoplaunchcontroller.h \
    $$files($$MDNS/include/qmdnsengine/*.h) $$files($$MDNS/src/*_p.h)

RESOURCES += fixtures.qrc
