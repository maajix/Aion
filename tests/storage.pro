QT += quick sql testlib
CONFIG += c++17 testcase
TARGET = aion-storage
INCLUDEPATH += ../src
SOURCES += storage.cpp ../src/appdata.cpp ../src/planner.cpp
HEADERS += ../src/appdata.h ../src/planner.h ../src/localizer.h ../src/folderopener.h
# Absolute source dir for tests that read repository files (works from any
# working directory, including mull-runner's).
DEFINES += AION_SOURCE_ROOT=\\\"$$PWD\\\"
