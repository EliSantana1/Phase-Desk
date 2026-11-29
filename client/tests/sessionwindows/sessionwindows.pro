TEMPLATE = app
TARGET = tst_sessionwindows
QT += core gui network
CONFIG += console c++17
CONFIG -= app_bundle

# The main window's watch over its session windows (app/gui/sessionwindows.cpp), driven by
# fake session windows: this binary starts itself as each one ("stream" argument).
INCLUDEPATH += $$PWD/../../app/gui
SOURCES += $$PWD/tst_sessionwindows.cpp \
    $$PWD/../../app/gui/sessionwindows.cpp
HEADERS += $$PWD/../../app/gui/sessionwindows.h
