QT += core network sql testlib
CONFIG += c++17 testcase
CONFIG -= gui
TARGET = aion-syncserver-tests
SOURCES += syncserver.cpp ../src/syncserver/relayserver.cpp
HEADERS += ../src/syncserver/relayserver.h
