# aion-syncserver — ephemeral LAN sync relay (issue #35, phase 2).
# Deliberately tiny: Qt Network + SQL only, no GUI dependencies. The app links
# nothing from here; the test suite builds the same sources via tests/syncserver.pro.
QT += core network sql
CONFIG += c++17 console
CONFIG -= gui
TARGET = aion-syncserver
DEFINES += AION_VERSION=\\\"$$cat($$PWD/../VERSION)\\\"
SOURCES += src/syncserver/main.cpp src/syncserver/relayserver.cpp
HEADERS += src/syncserver/relayserver.h
