QT += core gui widgets

TEMPLATE = lib
TARGET = ChemiXARGBPlugin
CONFIG += plugin c++17
CONFIG -= app_bundle

DEFINES += UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN

OPENRGB_ROOT = $$clean_path($$PWD/../third_party/OpenRGB)

INCLUDEPATH += \
    $$OPENRGB_ROOT \
    $$OPENRGB_ROOT/RGBController \
    $$OPENRGB_ROOT/i2c_smbus

SOURCES += \
    ChemiXARGBController.cpp \
    ChemiXARGBPlugin.cpp \
    HttpClient.cpp \
    $$OPENRGB_ROOT/RGBController/RGBController.cpp

HEADERS += \
    ChemiXARGBController.h \
    ChemiXARGBPlugin.h \
    HttpClient.h \
    $$OPENRGB_ROOT/OpenRGBPluginInterface.h \
    $$OPENRGB_ROOT/ResourceManagerInterface.h \
    $$OPENRGB_ROOT/RGBController/RGBController.h

win32-msvc* {
    LIBS += winhttp.lib
    QMAKE_CXXFLAGS += /utf-8
}

DESTDIR = $$PWD/../build/ChemiXARGBPlugin
OBJECTS_DIR = $$PWD/../build/ChemiXARGBPlugin/obj
MOC_DIR = $$PWD/../build/ChemiXARGBPlugin/moc
RCC_DIR = $$PWD/../build/ChemiXARGBPlugin/rcc
UI_DIR = $$PWD/../build/ChemiXARGBPlugin/ui
