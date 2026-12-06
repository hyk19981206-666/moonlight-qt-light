QT = core network qml testlib
CONFIG += console c++17 testcase
CONFIG -= app_bundle
TEMPLATE = app
TARGET = rc3_power_command

APP = $$PWD/../../app
MDNS = $$PWD/../../qmdnsengine/qmdnsengine/src
INCLUDEPATH += $$APP $$MDNS/include $$PWD/../../qmdnsengine \
    $$PWD/../../moonlight-common-c/moonlight-common-c/src

SOURCES += \
    main.cpp \
    teststubs.cpp \
    $$APP/backend/nvaddress.cpp \
    $$APP/backend/nvapp.cpp \
    $$APP/backend/desktopresolver.cpp \
    $$APP/backend/powercommandresolver.cpp \
    $$APP/gui/desktoplaunchcontroller.cpp \
    $$APP/gui/hostpowercontroller.cpp \
    $$files($$MDNS/src/*.cpp)

HEADERS += \
    teststubs.h \
    $$APP/backend/computermanager.h \
    $$APP/backend/nvhttp.h \
    $$APP/settings/compatfetcher.h \
    $$APP/backend/desktopresolver.h \
    $$APP/backend/powercommandresolver.h \
    $$APP/gui/desktoplaunchcontroller.h \
    $$APP/gui/powerdisconnectintent.h \
    $$APP/gui/hostpowercontroller.h \
    $$files($$MDNS/include/qmdnsengine/*.h) \
    $$files($$MDNS/src/*_p.h)
