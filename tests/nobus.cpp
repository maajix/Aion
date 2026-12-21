// Issue #88: the notification channel on a machine with no session bus and no
// notification daemon — exactly what a headless CI runner, a plain X11 session
// without a daemon, or a systemd-free desktop looks like. It is its own binary
// because Qt caches one session-bus connection per process: proving the real
// Notifier behaves here means starting a process that never had a bus address.
#include <QApplication>
#include <QDBusConnection>
#include <QDate>
#include <QDateTime>
#include <QTemporaryDir>
#include <QTest>
#include <QTimeZone>

#include "devicepreferences.h"
#include "notifier.h"
#include "planner.h"
#include "reminders.h"

class NotifierNoBus : public QObject {
    Q_OBJECT

private slots:
    void initTestCase()
    {
        QVERIFY2(qEnvironmentVariable("DBUS_SESSION_BUS_ADDRESS").isEmpty(),
                 "the suite must start without a session bus address");
        // libdbus falls back to $XDG_RUNTIME_DIR/bus, so the proof only holds if
        // even that fallback leaves us disconnected.
        QVERIFY2(!QDBusConnection::sessionBus().isConnected(),
                 "a session bus was reachable anyway — this binary would prove nothing");
    }

    // Twenty-five messages into the void: no crash, nothing delivered, and the
    // availability answer Settings shows. A single attempt per message at most —
    // the channel does not go looking for a daemon again during the run.
    void staysUnavailableWithoutASessionBus()
    {
        Notifier notifier;
        QVERIFY2(!notifier.available(), "a bus-less process must report notifications as unavailable");
        QCOMPARE(notifier.channel(), Notifier::Unavailable);
        for (int i = 0; i < 25; ++i)
            QCOMPARE(notifier.notify(QStringLiteral("key-%1").arg(i),
                                     QStringLiteral("Summary %1").arg(i),
                                     QStringLiteral("Body %1").arg(i), {"open"}), 0);
        QVERIFY(!notifier.statusText().isEmpty());
    }

    // The trigger logic running its whole minute ticker against a planner full of
    // timed tasks must not crash and must not produce output either — no message
    // spam in a terminal, no half-started dialogs (issue #88 criterion 6).
    void remindersStaySilentWithoutAChannel()
    {
        QTemporaryDir directory;
        Planner planner(directory.filePath("planner.sqlite3"));
        QVERIFY(planner.ready());
        QVERIFY(planner.setDisplayTimeZone("Europe/Berlin"));
        for (int hour = 0; hour < 24; ++hour)
            QVERIFY(planner.saveTask(0, {{"title", QStringLiteral("Block %1").arg(hour)},
                                         {"day", planner.today()},
                                         {"clock", QStringLiteral("%1:30").arg(hour, 2, 10, QLatin1Char('0'))},
                                         {"estimate", 45}}));

        DevicePreferences preferences(directory.filePath("preferences.ini"));
        Notifier notifier;
        Reminders reminders(&planner, &notifier, &preferences);
        qint64 now = QDateTime(QDate::fromString(planner.today(), Qt::ISODate), QTime(0, 0),
                               QTimeZone("Europe/Berlin")).toSecsSinceEpoch();
        reminders.setNowSource([&now] { return now; });
        for (int tick = 0; tick < 24 * 60; ++tick) {
            now += 60;
            reminders.scan();
        }
        QVERIFY(!notifier.available());
    }
};

int main(int argc, char *argv[])
{
    // A session without a bus: both variables are gone before Qt or libdbus can
    // look at them — libdbus would otherwise autolaunch through XDG_RUNTIME_DIR.
    qunsetenv("DBUS_SESSION_BUS_ADDRESS");
    qunsetenv("XDG_RUNTIME_DIR");
    QApplication app(argc, argv);   // QApplication: the tray leg must answer honestly
    NotifierNoBus suite;
    return QTest::qExec(&suite, argc, argv);
}

#include "nobus.moc"
