QT += quick quickcontrols2 sql widgets network dbus
CONFIG += c++17
# Qt headers do #include <version> (the C++ standard header). qmake adds the project root to
# -I by default, and on case-insensitive Windows filesystems that makes GCC open this repo's
# VERSION file instead of libstdc++'s. no_include_pwd drops the project root from the include
# path; all source includes are quoted-relative and keep resolving through their own directory.
win32: CONFIG += no_include_pwd
TARGET = aion
DEFINES += AION_VERSION=\\\"$$cat($$PWD/VERSION)\\\"
contains(CONFIG, aion_arch_package): DEFINES += AION_ARCH_PACKAGE
SOURCES += src/main.cpp src/appdata.cpp src/planner.cpp src/releaseupdates.cpp src/syncengine.cpp src/controlchannel.cpp src/notifier.cpp src/reminders.cpp src/autostart.cpp
HEADERS += src/appdata.h src/planner.h src/localizer.h src/devicepreferences.h src/releaseupdates.h src/folderopener.h src/syncengine.h src/controlchannel.h src/notifier.h src/reminders.h src/autostart.h src/changelog.h
RESOURCES += src/resources.qrc
