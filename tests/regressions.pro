QT += quick quickcontrols2 sql testlib
CONFIG += c++17 testcase
TARGET = aion-regressions
INCLUDEPATH += ../src
SOURCES += regressions.cpp ../src/planner.cpp
HEADERS += ../src/planner.h ../src/devicepreferences.h ../src/localizer.h
RESOURCES += ../src/resources.qrc
