QT += quick quickcontrols2 sql widgets network
CONFIG += c++17
TARGET = aion
DEFINES += AION_VERSION=\\\"$$cat($$PWD/VERSION)\\\"
contains(CONFIG, aion_arch_package): DEFINES += AION_ARCH_PACKAGE
SOURCES += src/main.cpp src/planner.cpp src/releaseupdates.cpp src/syncengine.cpp
HEADERS += src/planner.h src/localizer.h src/devicepreferences.h src/releaseupdates.h src/folderopener.h src/syncengine.h
RESOURCES += src/resources.qrc
