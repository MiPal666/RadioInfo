QT += core dbus testlib network
QT -= gui
CONFIG += console testcase c++11
CONFIG -= app_bundle
TARGET = maintenance-test
SOURCES += maintenance.cpp
HEADERS += ../src/networkinfo.h
