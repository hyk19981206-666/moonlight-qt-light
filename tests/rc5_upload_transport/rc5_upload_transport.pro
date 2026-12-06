QT = core network testlib
CONFIG += console c++17 testcase
CONFIG -= app_bundle
TEMPLATE = app
TARGET = rc5_upload_transport

INCLUDEPATH += \
    $$PWD/../../app \
    $$PWD/../../app/streaming/uploadcompanion

win32 {
    contains(QT_ARCH, arm64) {
        RC5_ARCH = arm64
    } else {
        RC5_ARCH = x64
    }
    INCLUDEPATH += \
        $$PWD/../../libs/windows/include \
        $$PWD/../../libs/windows/include/$$RC5_ARCH
    LIBS += -L$$PWD/../../libs/windows/lib/$$RC5_ARCH -llibssl -llibcrypto -lws2_32
}

SOURCES += \
    main.cpp \
    ../../app/streaming/uploadcompanion/companionhostsettings.cpp \
    ../../app/streaming/uploadcompanion/uploadcompanionclient.cpp \
    ../../app/streaming/uploadcompanion/uploadqueueengine.cpp \
    ../../app/streaming/uploadcompanion/fakeuploadcompanionclient.cpp

HEADERS += \
    ../../app/backend/pairedcertificate.h \
    ../../app/streaming/uploadcompanion/companionhostsettings.h \
    ../../app/streaming/uploadcompanion/uploadcompanionclient.h \
    ../../app/streaming/uploadcompanion/uploadqueueengine.h \
    ../../app/streaming/uploadcompanion/fakeuploadcompanionclient.h
