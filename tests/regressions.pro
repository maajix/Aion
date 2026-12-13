QT += quick quickcontrols2 sql testlib network
CONFIG += c++17 testcase
TARGET = aion-regressions
INCLUDEPATH += ../src
SOURCES += regressions.cpp ../src/planner.cpp ../src/releaseupdates.cpp
HEADERS += ../src/planner.h ../src/devicepreferences.h ../src/localizer.h ../src/releaseupdates.h ../src/folderopener.h
RESOURCES += ../src/resources.qrc
# The translation-coverage slot reads src/de.json; __FILE__ alone breaks when
# the binary runs from another working directory (mull-runner does exactly that).
DEFINES += AION_SOURCE_ROOT=\\\"$$PWD\\\"
