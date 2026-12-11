QT += quick sql testlib
CONFIG += c++17 testcase
TARGET = aion-dates
INCLUDEPATH += ../src
SOURCES += dates.cpp ../src/planner.cpp
HEADERS += ../src/planner.h ../src/localizer.h ../src/folderopener.h
