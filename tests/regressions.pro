QT += quick quickcontrols2 sql testlib network
CONFIG += c++17 testcase
TARGET = aion-regressions
INCLUDEPATH += ../src
SOURCES += regressions.cpp ../src/planner.cpp ../src/releaseupdates.cpp
HEADERS += ../src/planner.h ../src/devicepreferences.h ../src/localizer.h ../src/releaseupdates.h ../src/folderopener.h
RESOURCES += ../src/resources.qrc
