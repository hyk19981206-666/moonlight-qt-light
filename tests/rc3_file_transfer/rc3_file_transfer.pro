QT = core gui gui-private network quick quickcontrols2 svg testlib
CONFIG += console c++17 testcase
CONFIG -= app_bundle
TEMPLATE = app
TARGET = rc3_file_transfer

DEFINES += MOONLIGHT_FILE_TRANSFER_NO_PRODUCTION_DEFAULTS
DEFINES += MOONLIGHT_APP_SRC_DIR=\\\"$$PWD/../../app\\\"
DEFINES += MOONLIGHT_SCREENSHOT_DIR=\\\"$$OUT_PWD/screenshots\\\"

INCLUDEPATH += ../../app \
    ../../file-mapping \
    ../../moonlight-common-c/moonlight-common-c/src

RESOURCES += ../../app/resources.qrc

SOURCES += main.cpp \
    ../../app/gui/filetransfercontroller.cpp \
    ../../app/backend/nvaddress.cpp \
    ../../app/streaming/uploadcompanion/companionhostsettings.cpp \
    ../../app/streaming/uploadcompanion/uploadcompanionclient.cpp \
    ../../app/streaming/uploadcompanion/uploadqueueengine.cpp \
    ../../app/streaming/uploadcompanion/fakeuploadcompanionclient.cpp \
    ../../file-mapping/protocol/file_mapping_client.cpp

HEADERS += \
    ../../app/gui/filetransfercontroller.h \
    ../../app/backend/nvcomputer.h \
    ../../app/backend/nvaddress.h \
    ../../app/streaming/uploadcompanion/companionhostsettings.h \
    ../../app/streaming/uploadcompanion/uploadcompanionclient.h \
    ../../app/streaming/uploadcompanion/uploadqueueengine.h \
    ../../app/streaming/uploadcompanion/fakeuploadcompanionclient.h \
    ../../file-mapping/protocol/file_mapping_client.h \
    ../../file-mapping/protocol/file_mapping_messages.h \
    ../../file-mapping/protocol/file_mapping_errors.h
