QT += quick quickcontrols2 sql testlib network dbus widgets
CONFIG += c++17 testcase
TARGET = aion-regressions
INCLUDEPATH += ../src
SOURCES += regressions.cpp ../src/appdata.cpp ../src/planner.cpp ../src/releaseupdates.cpp ../src/syncengine.cpp ../src/controlchannel.cpp ../src/syncserver/relayserver.cpp ../src/notifier.cpp ../src/reminders.cpp ../src/autostart.cpp
HEADERS += ../src/appdata.h ../src/planner.h ../src/devicepreferences.h ../src/localizer.h ../src/changelog.h ../src/releaseupdates.h ../src/folderopener.h ../src/syncengine.h ../src/syncserver/relayserver.h ../src/controlchannel.h ../src/notifier.h ../src/reminders.h ../src/autostart.h
RESOURCES += ../src/resources.qrc
# The translation-coverage slot reads src/de.json; __FILE__ alone breaks when
# the binary runs from another working directory (mull-runner does exactly that).
DEFINES += AION_SOURCE_ROOT=\\\"$$PWD\\\"
