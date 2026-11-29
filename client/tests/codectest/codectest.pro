TEMPLATE = app
TARGET = tst_codectest
QT += core
CONFIG += console c++17
CONFIG -= app_bundle

# The per-host codec test's rule, plan and store (app/backend/codectest.cpp).
INCLUDEPATH += $$PWD/../../app/backend \
    $$PWD/../../moonlight-common-c/moonlight-common-c/src
SOURCES += $$PWD/tst_codectest.cpp \
    $$PWD/../../app/backend/codectest.cpp
HEADERS += $$PWD/../../app/backend/codectest.h
