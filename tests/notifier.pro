QT += sql testlib dbus quick widgets
CONFIG += c++17 testcase
TARGET = aion-notifier
INCLUDEPATH += ../src
SOURCES += nobus.cpp ../src/appdata.cpp ../src/planner.cpp ../src/notifier.cpp ../src/reminders.cpp
HEADERS += ../src/appdata.h ../src/planner.h ../src/devicepreferences.h ../src/notifier.h ../src/reminders.h
