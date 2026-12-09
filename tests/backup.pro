QT += quick sql testlib
CONFIG += c++17 testcase
TARGET = aion-backup
INCLUDEPATH += ../src
SOURCES += backup.cpp ../src/planner.cpp
HEADERS += ../src/planner.h ../src/localizer.h
