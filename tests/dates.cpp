// Edge-case coverage for the Planner agenda/date logic: month and year rollovers,
// Monday-based weeks, DST transitions, empty or malformed inputs, and recurrence
// anchors that land on different days depending on the month length.
#include "planner.h"

#include <QDate>
#include <QDateTime>
#include <QSignalSpy>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QTimeZone>
#include <QtTest>

namespace {
QVariantMap findRow(const QVariantList &rows, const QString &key, const QVariant &value)
{
    for (const auto &entry : rows) {
        const auto row = entry.toMap();
        if (row.value(key) == value)
            return row;
    }
    return {};
}

bool execute(const QString &path, const QString &statement)
{
    static int counter = 0;
    const auto name = QStringLiteral("fixture-%1").arg(++counter);
    bool success;
    {
        auto db = QSqlDatabase::addDatabase("QSQLITE", name);
        db.setDatabaseName(path);
        success = db.open() && QSqlQuery(db).exec(statement);
    }
    QSqlDatabase::removeDatabase(name);
    return success;
}
}

class Dates : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir directory;

private slots:    void initTestCase();
    void shiftDay_data();
    void shiftDay();
    void weekStartAlwaysMonday_data();
    void weekStartAlwaysMonday();
    void dayLabelFormatting();
    void invalidDatabasePath();
    void timeZoneSelection();
    void todayFollowsDisplayTimeZone();
    void localMinuteAcrossDst_data();
    void localMinuteAcrossDst();
    void saveTimeRejectsNonexistentDstTime();
    void saveTimeAcceptsAmbiguousFallBackTime();
    void timeEntriesSpanWholeDstDay();
    void invalidQueriesReturnEmpty();
    void reviewClampsSessionsToWeek();
    void taskCompletionsWindow();
    void dailyGoalTimeSplitsMidnight();
    void dailyGoalTimeFlagsOverlap();
    void monthlyRepeatLandsOnLastDayEachMonth();
    void monthlyFirstMondayRepeat();
    void weeklyPatternCrossesMonthBoundary();
    void scheduleRepeatsRejectsPastThrough_data();
    void scheduleRepeatsRejectsPastThrough();
    void saveTaskValidation_data();
    void saveTaskValidation();
    void completingPastTaskMovesItToToday();
    void pastTimeUsesMondayCutoff();
    void scheduledBlocksAcrossDst();
    void scheduledBookingAcrossDst();
};

void Dates::initTestCase()
{
    QVERIFY(directory.isValid());
    QLocale::setDefault(QLocale(QLocale::English, QLocale::UnitedStates));
}

void Dates::shiftDay_data()
{
    QTest::addColumn<QString>("day");
    QTest::addColumn<int>("offset");
    QTest::addColumn<QString>("expected");

    QTest::newRow("same day") << "2024-01-15" << 0 << "2024-01-15";
    QTest::newRow("mid month") << "2024-01-15" << 10 << "2024-01-25";
    QTest::newRow("into February leap year") << "2024-01-31" << 1 << "2024-02-01";
    QTest::newRow("leap day minus one") << "2024-03-01" << -1 << "2024-02-29";
    QTest::newRow("non-leap February end") << "2023-03-01" << -1 << "2023-02-28";
    QTest::newRow("cross into leap day") << "2024-02-28" << 1 << "2024-02-29";
    QTest::newRow("year rollover forward") << "2024-12-31" << 1 << "2025-01-01";
    QTest::newRow("year rollover backward") << "2025-01-01" << -1 << "2024-12-31";
    QTest::newRow("full leap year back") << "2025-01-01" << -366 << "2024-01-01";
    QTest::newRow("crosses month backward") << "2024-05-01" << -30 << "2024-04-01";
    // Malformed input must degrade to an empty string, never crash.
    QTest::newRow("empty input") << "" << 5 << QString();
    QTest::newRow("garbage input") << "not-a-date" << 1 << QString();
    QTest::newRow("impossible date") << "2024-02-30" << 1 << QString();
}

void Dates::shiftDay()
{
    QFETCH(QString, day);
    QFETCH(int, offset);
    QFETCH(QString, expected);
    Planner planner(directory.filePath("shiftday.sqlite3"));
    QVERIFY(planner.ready());
    QCOMPARE(planner.shiftDay(day, offset), expected);
}

void Dates::weekStartAlwaysMonday_data()
{
    QTest::addColumn<QString>("day");
    QTest::addColumn<QString>("expected");

    // 2024-01-01 was a Monday: every weekday of that week maps back to it.
    QTest::newRow("monday") << "2024-01-01" << "2024-01-01";
    QTest::newRow("tuesday") << "2024-01-02" << "2024-01-01";
    QTest::newRow("wednesday") << "2024-01-03" << "2024-01-01";
    QTest::newRow("thursday") << "2024-01-04" << "2024-01-01";
    QTest::newRow("friday") << "2024-01-05" << "2024-01-01";
    QTest::newRow("saturday") << "2024-01-06" << "2024-01-01";
    // Sunday belongs to the week that starts on the previous Monday.
    QTest::newRow("sunday") << "2024-01-07" << "2024-01-01";
    QTest::newRow("week spans new year") << "2025-01-01" << "2024-12-30";
    QTest::newRow("week spans month start") << "2024-02-01" << "2024-01-29";
    QTest::newRow("empty input") << "" << QString();
    QTest::newRow("garbage input") << "yesterday" << QString();
}

void Dates::weekStartAlwaysMonday()
{
    QFETCH(QString, day);
    QFETCH(QString, expected);
    Planner planner(directory.filePath("weekstart.sqlite3"));
    QVERIFY(planner.ready());
    const auto monday = planner.weekStart(day);
    QCOMPARE(monday, expected);
    if (!expected.isEmpty())
        QCOMPARE(QDate::fromString(monday, Qt::ISODate).dayOfWeek(), 1);
}

void Dates::dayLabelFormatting()
{
    Planner planner(directory.filePath("daylabel.sqlite3"));
    QVERIFY(planner.ready());
    QCOMPARE(planner.dayLabel("2024-03-05", "dddd"), QString("Tuesday"));
    QCOMPARE(planner.dayLabel("2024-03-05", "MMM d, yyyy"), QString("Mar 5, 2024"));
    QCOMPARE(planner.dayLabel("2024-12-31", "yyyy-MM-dd"), QString("2024-12-31"));
    QVERIFY(planner.dayLabel("", "dddd").isEmpty());
    QVERIFY(planner.dayLabel("2024-13-01", "dddd").isEmpty());
}

void Dates::invalidDatabasePath()
{
    Planner planner("/aion-definitely-missing-directory/planner.sqlite3");
    QVERIFY(!planner.ready());
    QVERIFY(!planner.error().isEmpty());
}

void Dates::timeZoneSelection()
{
    Planner planner(directory.filePath("zones.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.timeZones().contains("UTC"));

    // Leave the system zone deterministically, then exercise the transitions.
    QVERIFY(planner.setDisplayTimeZone("Asia/Tokyo"));
    const auto before = planner.displayTimeZone();
    QSignalSpy spy(&planner, &Planner::timeZoneChanged);
    QVERIFY(!planner.setDisplayTimeZone("Mars/Olympus_Mons"));
    QVERIFY(!planner.error().isEmpty());
    QCOMPARE(planner.displayTimeZone(), before);
    QCOMPARE(spy.size(), 0);

    QVERIFY(planner.setDisplayTimeZone("Europe/Berlin"));
    QCOMPARE(planner.displayTimeZone(), QString("Europe/Berlin"));
    QCOMPARE(spy.size(), 1);
    // Setting the same zone again succeeds but does not repeat the signal.
    QVERIFY(planner.setDisplayTimeZone("Europe/Berlin"));
    QCOMPARE(spy.size(), 1);
    // An empty zone falls back to the system timezone.
    QVERIFY(planner.setDisplayTimeZone(QString()));
    QCOMPARE(planner.displayTimeZone(), planner.systemTimeZone());
}

void Dates::todayFollowsDisplayTimeZone()
{
    Planner planner(directory.filePath("today.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("UTC"));
    const auto utcToday = QDate::fromString(planner.today(), Qt::ISODate);
    QCOMPARE(utcToday, QDateTime::currentDateTimeUtc().date());

    // Kiritimati (UTC+14) is never behind UTC; Niue (UTC-11) is never ahead.
    QVERIFY(planner.setDisplayTimeZone("Pacific/Kiritimati"));
    const auto ahead = QDate::fromString(planner.today(), Qt::ISODate);
    QVERIFY(ahead >= utcToday && ahead <= utcToday.addDays(1));
    QVERIFY(planner.setDisplayTimeZone("Pacific/Niue"));
    const auto behind = QDate::fromString(planner.today(), Qt::ISODate);
    QVERIFY(behind <= utcToday && behind >= utcToday.addDays(-1));
    QVERIFY(behind <= ahead);
}

void Dates::localMinuteAcrossDst_data()
{
    QTest::addColumn<QDateTime>("instant");
    QTest::addColumn<int>("expectedMinute");

    // New York: DST started 2024-03-10 (02:00 -> 03:00) and ended
    // 2024-11-03 (02:00 -> 01:00). Wall clock minutes must follow the zone.
    QTest::newRow("winter evening") << QDateTime(QDate(2024, 1, 15), QTime(17, 30), Qt::UTC) << 12 * 60 + 30;
    QTest::newRow("summer evening") << QDateTime(QDate(2024, 7, 15), QTime(17, 30), Qt::UTC) << 13 * 60 + 30;
    // The spring-forward hour skips 02:00-02:59 entirely.
    QTest::newRow("spring last EST minute") << QDateTime(QDate(2024, 3, 10), QTime(6, 59), Qt::UTC) << 119;
    QTest::newRow("spring first EDT minute") << QDateTime(QDate(2024, 3, 10), QTime(7, 0), Qt::UTC) << 180;
    // The fall-back hour happens twice on the wall clock: both instants read 01:30.
    QTest::newRow("fall first pass") << QDateTime(QDate(2024, 11, 3), QTime(5, 30), Qt::UTC) << 90;
    QTest::newRow("fall second pass") << QDateTime(QDate(2024, 11, 3), QTime(6, 30), Qt::UTC) << 90;
}

void Dates::localMinuteAcrossDst()
{
    QFETCH(QDateTime, instant);
    QFETCH(int, expectedMinute);
    Planner planner(directory.filePath("minute.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("America/New_York"));
    QCOMPARE(planner.localMinute(instant.toSecsSinceEpoch()), expectedMinute);
}

void Dates::saveTimeRejectsNonexistentDstTime()
{
    Planner planner(directory.filePath("dstsave.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("America/New_York"));
    QVERIFY(planner.saveTask(0, {{"title", "Spring task"}, {"day", "2024-03-01"}}));
    const auto task = planner.tasks().first().toMap().value("id").toInt();

    // 02:30 never existed on the spring-forward day.
    QVERIFY(!planner.saveTime(0, task, {}, "2024-03-10", "02:30", 30));
    QVERIFY(planner.error().contains("does not exist"));
    // Minutes right before and after the gap are valid.
    QVERIFY(planner.saveTime(0, task, {}, "2024-03-10", "01:59", 1));
    QVERIFY(planner.saveTime(0, task, {}, "2024-03-10", "03:01", 1));
    QCOMPARE(planner.timeEntries("2024-03-10").size(), 2);
}

void Dates::saveTimeAcceptsAmbiguousFallBackTime()
{
    Planner planner(directory.filePath("fallback.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("America/New_York"));
    QVERIFY(planner.saveTask(0, {{"title", "Fall task"}, {"day", "2024-11-01"}}));
    const auto task = planner.tasks().first().toMap().value("id").toInt();

    // 01:30 happens twice on the fall-back day; saving must pick one pass and stay consistent.
    QVERIFY(planner.saveTime(0, task, {}, "2024-11-03", "01:30", 30));
    const auto entries = planner.timeEntries("2024-11-03");
    QCOMPARE(entries.size(), 1);
    const auto entry = entries.first().toMap();
    QCOMPARE(entry.value("entryClock").toString(), QString("01:30"));
    QCOMPARE(entry.value("seconds").toLongLong(), 1800LL);
}

void Dates::timeEntriesSpanWholeDstDay()
{
    Planner planner(directory.filePath("dstday.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("America/New_York"));
    QVERIFY(planner.saveTask(0, {{"title", "Short day"}, {"day", "2024-03-01"}}));
    const auto task = planner.tasks().first().toMap().value("id").toInt();
    // The spring-forward day is 23 hours long; entries at both ends belong to it.
    QVERIFY(planner.saveTime(0, task, {}, "2024-03-10", "00:30", 1));
    QVERIFY(planner.saveTime(0, task, {}, "2024-03-10", "23:30", 1));
    const auto entries = planner.timeEntries("2024-03-10");
    QCOMPARE(entries.size(), 2);
    QCOMPARE(entries.first().toMap().value("entryDay").toString(), QString("2024-03-10"));
    QCOMPARE(entries.last().toMap().value("entryDay").toString(), QString("2024-03-10"));

    // A session that starts before midnight is clamped: the day shows only its share.
    QVERIFY(planner.saveTime(0, task, {}, "2024-03-09", "23:45", 30));
    const auto previousDay = planner.timeEntries("2024-03-09");
    QCOMPARE(previousDay.size(), 1);
    QCOMPARE(previousDay.first().toMap().value("seconds").toLongLong(), 900LL);
    // The remainder (15 minutes) is visible on the DST day as well.
    const auto dstDay = planner.timeEntries("2024-03-10");
    QCOMPARE(dstDay.size(), 3);
    QCOMPARE(findRow(dstDay, "entryDay", "2024-03-09").value("seconds").toLongLong(), 900LL);
}

void Dates::invalidQueriesReturnEmpty()
{
    Planner planner(directory.filePath("emptyqueries.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.timeEntries("").isEmpty());
    QVERIFY(planner.timeEntries("garbage").isEmpty());
    QVERIFY(planner.review("not-a-week").isEmpty());
    QVERIFY(planner.review(QString()).isEmpty());
    QVERIFY(planner.dailyGoalTime("nope").isEmpty());
    QVERIFY(planner.taskCompletions("", 7).isEmpty());
    QVERIFY(planner.taskCompletions("2024-01-01", 0).isEmpty());
    QVERIFY(planner.taskCompletions("2024-01-01", -5).isEmpty());
    QVERIFY(!planner.hasPastTime(9999));
    const auto scopes = planner.taskEditScopes(9999);
    QVERIFY(!scopes.value("all").toBool());
    QVERIFY(!scopes.value("future").toBool());
}

void Dates::reviewClampsSessionsToWeek()
{
    Planner planner(directory.filePath("review.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("UTC"));
    QVERIFY(planner.saveGoal(0, "Deep work", "", "#809950", ""));
    const auto goal = planner.goals().first().toMap().value("id").toInt();
    QVERIFY(planner.saveTask(0, {{"title", "Sunday stretch"}, {"day", "2024-03-10"}, {"goal", goal}}));
    const auto task = findRow(planner.tasks(), "title", "Sunday stretch").value("id").toInt();
    // Sunday 23:00 UTC for two hours: one hour lands in the week of Mon 2024-03-04,
    // the other in the week of Mon 2024-03-11.
    QVERIFY(planner.saveTime(0, task, {}, "2024-03-10", "23:00", 120, goal));

    const auto secondsIn = [&](const QString &week) {
        for (const auto &row : planner.review(week))
            if (row.toMap().value("goal").toInt() == goal)
                return row.toMap().value("seconds").toLongLong();
        return 0LL;
    };
    QCOMPARE(secondsIn("2024-03-04"), 3600LL);
    QCOMPARE(secondsIn("2024-03-11"), 3600LL);
    QCOMPARE(secondsIn("2024-03-18"), 0LL);
}

void Dates::taskCompletionsWindow()
{
    const auto path = directory.filePath("completions.sqlite3");
    Planner planner(path);
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("UTC"));

    const auto inside = QDateTime(QDate(2024, 3, 9), QTime(16, 0), Qt::UTC).toSecsSinceEpoch();
    const auto outside = QDateTime(QDate(2024, 1, 15), QTime(8, 0), Qt::UTC).toSecsSinceEpoch();
    // A completion with an explicit timestamp inside the window is listed, one outside is not.
    QVERIFY(execute(path, QString("INSERT INTO tasks(id,title,notes,estimate,priority,repeat,done,completed_at,day)"
                                  " VALUES (100,'Inside','',0,0,0,1,%1,'2024-03-09')").arg(inside)));
    QVERIFY(execute(path, QString("INSERT INTO tasks(id,title,notes,estimate,priority,repeat,done,completed_at,day)"
                                  " VALUES (101,'Outside','',0,0,0,1,%1,'2024-03-09')").arg(outside)));
    // Legacy rows without completed_at fall back to the task day.
    QVERIFY(execute(path, "INSERT INTO tasks(id,title,notes,estimate,priority,repeat,done,completed_at,day)"
                          " VALUES (102,'Legacy','',0,0,0,1,NULL,'2024-03-12')"));
    QVERIFY(execute(path, "INSERT INTO tasks(id,title,notes,estimate,priority,repeat,done,completed_at,day)"
                          " VALUES (103,'April legacy','',0,0,0,1,NULL,'2024-04-01')"));
    planner.refresh();

    const auto titles = [&](const QString &first, int days) {
        QStringList names;
        for (const auto &row : planner.taskCompletions(first, days))
            names << row.toMap().value("title").toString();
        return names;
    };
    QCOMPARE(titles("2024-03-09", 1), QStringList{"Inside"});
    QCOMPARE(titles("2024-03-12", 1), QStringList{"Legacy"});
    // A window crossing the month boundary picks up days on both sides.
    const auto crossing = titles("2024-03-31", 2);
    QVERIFY(crossing.contains("April legacy"));
    QVERIFY(!crossing.contains("Legacy"));
    QCOMPARE(titles("2024-03-31", 1), QStringList{});
    // A seven day window spans both March completions.
    QVERIFY(titles("2024-03-08", 7).contains("Inside"));
    QVERIFY(titles("2024-03-08", 7).contains("Legacy"));
    // Day-based fallback is exclusive at the end of the window.
    QVERIFY(!titles("2024-03-13", 1).contains("Legacy"));
}

void Dates::dailyGoalTimeSplitsMidnight()
{
    Planner planner(directory.filePath("goaltime.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("UTC"));
    QVERIFY(planner.saveGoal(0, "Practice", "", "#809950", ""));
    const auto goal = planner.goals().first().toMap().value("id").toInt();
    QVERIFY(planner.saveTask(0, {{"title", "Late"}, {"day", "2024-03-11"}}));
    const auto task = findRow(planner.tasks(), "title", "Late").value("id").toInt();
    // 23:30 for one hour crosses midnight and must split across the two days.
    QVERIFY(planner.saveTime(0, task, {}, "2024-03-11", "23:30", 60, goal));

    const auto week = planner.dailyGoalTime("2024-03-11", goal);
    QCOMPARE(week.size(), 7);
    QStringList days;
    for (const auto &day : week)
        days << day.toMap().value("day").toString();
    // The week runs Monday to Sunday even across a month boundary.
    QCOMPARE(days, (QStringList{"2024-03-11", "2024-03-12", "2024-03-13", "2024-03-14",
                                "2024-03-15", "2024-03-16", "2024-03-17"}));
    QCOMPARE(week[0].toMap().value("seconds").toLongLong(), 1800LL);
    QCOMPARE(week[1].toMap().value("seconds").toLongLong(), 1800LL);

    // A week that crosses the month boundary lists days on both sides.
    const auto crossing = planner.dailyGoalTime("2024-03-25", goal);
    QCOMPARE(crossing.first().toMap().value("day").toString(), QString("2024-03-25"));
    QCOMPARE(crossing.last().toMap().value("day").toString(), QString("2024-03-31"));
}

void Dates::dailyGoalTimeFlagsOverlap()
{
    const auto path = directory.filePath("overlap.sqlite3");
    Planner planner(path);
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("UTC"));
    QVERIFY(planner.saveGoal(0, "Two clocks", "", "#809950", ""));
    const auto goal = planner.goals().first().toMap().value("id").toInt();
    // Two sessions on 2024-03-11 that overlap by thirty minutes.
    const auto at = [](int hour) { return QDateTime(QDate(2024, 3, 11), QTime(hour, 0), Qt::UTC).toSecsSinceEpoch(); };
    QVERIFY(execute(path, "INSERT INTO tasks(id,title,notes,estimate,priority,repeat) VALUES (7,'Two','',0,0,0)"));
    QVERIFY(execute(path, QString("INSERT INTO sessions(task,goal,started,ended) VALUES"
                                  " (7,%1,%2,%3), (7,%1,%4,%5)")
                              .arg(goal).arg(at(10)).arg(at(13)).arg(at(12)).arg(at(14))));
    planner.refresh();

    const auto week = planner.dailyGoalTime("2024-03-11", goal);
    QCOMPARE(week[0].toMap().value("day").toString(), QString("2024-03-11"));
    QVERIFY(week[0].toMap().value("overlap").toBool());
    QVERIFY(!week[1].toMap().value("overlap").toBool());
}

void Dates::monthlyRepeatLandsOnLastDayEachMonth()
{
    Planner planner(directory.filePath("monthlast.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("UTC"));
    const auto today = planner.today();
    QVERIFY(planner.saveTask(0, {{"title", "Invoice"}, {"day", today},
                                 {"repeat", 1}, {"repeat_unit", "month:last"}}));
    const auto root = findRow(planner.tasks(), "title", "Invoice").value("id").toInt();
    QVERIFY(root > 0);
    const auto through = planner.shiftDay(today, 120);
    QVERIFY(planner.scheduleRepeats(through));

    int checked = 0;
    for (const auto &entry : planner.tasks()) {
        const auto task = entry.toMap();
        if (task.value("previous").toInt() != root)
            continue;
        // Walk the generated chain and require every occurrence to be a month end.
        QVariantMap current = task;
        while (!current.isEmpty()) {
            const auto date = QDate::fromString(current.value("day").toString(), Qt::ISODate);
            QVERIFY2(date.isValid(), qPrintable(current.value("day").toString()));
            QCOMPARE(date.day(), date.daysInMonth());
            ++checked;
            current = findRow(planner.tasks(), "previous", current.value("id"));
        }
    }
    QVERIFY2(checked >= 3, QByteArray("expected at least three generated occurrences, got ") + QByteArray::number(checked));
}

void Dates::monthlyFirstMondayRepeat()
{
    Planner planner(directory.filePath("firstmonday.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("UTC"));
    const auto today = planner.today();
    QVERIFY(planner.saveTask(0, {{"title", "Board call"}, {"day", today},
                                 {"repeat", 1}, {"repeat_unit", "month:1:1"}}));
    const auto root = findRow(planner.tasks(), "title", "Board call").value("id").toInt();
    QVERIFY(planner.scheduleRepeats(planner.shiftDay(today, 100)));

    int checked = 0;
    for (const auto &entry : planner.tasks()) {
        const auto task = entry.toMap();
        if (task.value("previous").toInt() != root)
            continue;
        QVariantMap current = task;
        while (!current.isEmpty()) {
            const auto date = QDate::fromString(current.value("day").toString(), Qt::ISODate);
            QVERIFY(date.isValid());
            QCOMPARE(date.dayOfWeek(), 1);      // always a Monday
            QVERIFY2(date.day() <= 7, qPrintable(date.toString())); // always the first one
            ++checked;
            current = findRow(planner.tasks(), "previous", current.value("id"));
        }
    }
    QVERIFY(checked >= 3);
}

void Dates::weeklyPatternCrossesMonthBoundary()
{
    Planner planner(directory.filePath("weekpattern.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("UTC"));
    const auto today = planner.weekStart(planner.today()); // anchor on a Monday
    // Mon/Wed/Fri pattern; occurrences must stay on those weekdays across month ends.
    QVERIFY(planner.saveTask(0, {{"title", "Standup"}, {"day", today},
                                 {"repeat", 1}, {"repeat_unit", "week:135"}}));
    const auto root = findRow(planner.tasks(), "title", "Standup").value("id").toInt();
    QVERIFY(planner.scheduleRepeats(planner.shiftDay(today, 70)));

    QStringList dates;
    QVariantMap current = findRow(planner.tasks(), "previous", root);
    while (!current.isEmpty()) {
        dates << current.value("day").toString();
        current = findRow(planner.tasks(), "previous", current.value("id"));
    }
    QVERIFY(dates.size() >= 9); // at least three weeks, so at least one month boundary
    QString previous;
    for (const auto &date : dates) {
        const QDate day = QDate::fromString(date, Qt::ISODate);
        QVERIFY(day.isValid());
        QVERIFY(day.dayOfWeek() == 1 || day.dayOfWeek() == 3 || day.dayOfWeek() == 5);
        if (!previous.isEmpty())
            QVERIFY(previous < date); // strictly increasing across the month boundary
        previous = date;
    }
}

void Dates::scheduleRepeatsRejectsPastThrough_data()
{
    QTest::addColumn<QString>("through");
    QTest::newRow("empty") << QString();
    QTest::newRow("garbage") << "not-a-date";
    QTest::newRow("yesterday") << QDate::currentDate().addDays(-1).toString(Qt::ISODate);
}

void Dates::scheduleRepeatsRejectsPastThrough()
{
    // A through date in the past is a no-op that must not fail or generate tasks.
    QFETCH(QString, through);
    Planner planner(directory.filePath("schedpast.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.saveTask(0, {{"title", "Daily"}, {"day", planner.today()}, {"repeat", 1}}));
    const auto before = planner.tasks().size();
    QVERIFY(planner.scheduleRepeats(through));
    QCOMPARE(planner.tasks().size(), before);
}

void Dates::saveTaskValidation_data()
{
    QTest::addColumn<QVariantMap>("task");
    QTest::addColumn<bool>("accepted");

    QVariantMap base{{"title", "Valid"}, {"day", "2024-06-10"}};
    QTest::newRow("minimal valid") << base << true;
    QTest::newRow("valid with clock") << QVariantMap{{"title", "Valid"}, {"day", "2024-06-10"}, {"clock", "09:30"}} << true;

    QTest::newRow("no title") << QVariantMap{{"day", "2024-06-10"}} << false;
    QTest::newRow("blank title") << QVariantMap{{"title", "   "}, {"day", "2024-06-10"}} << false;
    QTest::newRow("empty day allowed") << QVariantMap{{"title", "Someday"}} << true;
    QTest::newRow("malformed day") << QVariantMap{{"title", "X"}, {"day", "2024-1-5"}} << false;
    QTest::newRow("impossible day") << QVariantMap{{"title", "X"}, {"day", "2024-06-31"}} << false;
    QTest::newRow("textual day") << QVariantMap{{"title", "X"}, {"day", "tomorrow"}} << false;
    QTest::newRow("clock without day") << QVariantMap{{"title", "X"}, {"clock", "09:00"}} << false;
    QTest::newRow("unpadded clock") << QVariantMap{{"title", "X"}, {"day", "2024-06-10"}, {"clock", "9:00"}} << false;
    QTest::newRow("hour 24") << QVariantMap{{"title", "X"}, {"day", "2024-06-10"}, {"clock", "24:00"}} << false;
    QTest::newRow("minute 60") << QVariantMap{{"title", "X"}, {"day", "2024-06-10"}, {"clock", "09:60"}} << false;

    base.insert("repeat", 1);
    QTest::newRow("repeat valid day unit") << base << true;
    QTest::newRow("repeat without day") << QVariantMap{{"title", "X"}, {"repeat", 1}} << false;
    QTest::newRow("repeat zero is off") << QVariantMap{{"title", "X"}, {"day", "2024-06-10"}, {"repeat", 0}} << true;
    QTest::newRow("repeat negative") << QVariantMap{{"title", "X"}, {"day", "2024-06-10"}, {"repeat", -1}} << false;
    QTest::newRow("repeat too large") << QVariantMap{{"title", "X"}, {"day", "2024-06-10"}, {"repeat", 366}} << false;
    QTest::newRow("unknown repeat unit") << QVariantMap{{"title", "X"}, {"day", "2024-06-10"}, {"repeat", 1},
                                                        {"repeat_unit", "fortnight"}} << false;
    QTest::newRow("weekday out of range") << QVariantMap{{"title", "X"}, {"day", "2024-06-10"}, {"repeat", 1},
                                                         {"repeat_unit", "week:18"}} << false;
    QTest::newRow("valid weekday pattern") << QVariantMap{{"title", "X"}, {"day", "2024-06-10"}, {"repeat", 1},
                                                          {"repeat_unit", "week:135"}} << true;
    QTest::newRow("repeat until before start") << QVariantMap{{"title", "X"}, {"day", "2024-06-10"}, {"repeat", 1},
                                                              {"repeat_until", "2024-06-09"}} << false;
    QTest::newRow("estimate too large") << QVariantMap{{"title", "X"}, {"day", "2024-06-10"}, {"estimate", 1441}} << false;
    QTest::newRow("negative estimate") << QVariantMap{{"title", "X"}, {"day", "2024-06-10"}, {"estimate", -1}} << false;
}

void Dates::saveTaskValidation()
{
    QFETCH(QVariantMap, task);
    QFETCH(bool, accepted);
    Planner planner(directory.filePath("validate.sqlite3"));
    QVERIFY(planner.ready());
    const bool result = planner.saveTask(0, task);
    QCOMPARE(result, accepted);
    if (!accepted)
        QVERIFY(!planner.error().isEmpty());
}

void Dates::completingPastTaskMovesItToToday()
{
    Planner planner(directory.filePath("rehome.sqlite3"));
    QVERIFY(planner.ready());
    const auto old = planner.shiftDay(planner.today(), -3);
    QVERIFY(planner.saveTask(0, {{"title", "Overdue"}, {"day", old}}));
    const auto id = findRow(planner.tasks(), "title", "Overdue").value("id").toInt();
    QVERIFY(planner.setDone(id, true));
    const auto done = findRow(planner.tasks(), "id", id);
    QCOMPARE(done.value("day").toString(), planner.today());
    QVERIFY(!done.value("completed_at").isNull());
}

void Dates::pastTimeUsesMondayCutoff()
{
    const auto path = directory.filePath("pasttime.sqlite3");
    Planner planner(path);
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("UTC"));
    const auto monday = QDate::fromString(planner.weekStart(planner.today()), Qt::ISODate);
    QVERIFY(planner.saveTask(0, {{"title", "This week"}, {"day", planner.today()}}));
    QVERIFY(planner.saveTask(0, {{"title", "Last week"}, {"day", planner.today()}}));
    const auto thisWeek = findRow(planner.tasks(), "title", "This week").value("id").toInt();
    const auto lastWeek = findRow(planner.tasks(), "title", "Last week").value("id").toInt();

    // Sessions are inserted directly so the test does not depend on the wall clock time.
    // One starts before Monday 00:00 (the cutoff), the other inside the current week.
    const auto weekStartEpoch = monday.startOfDay(QTimeZone::UTC).toSecsSinceEpoch();
    QVERIFY(execute(path, QString("INSERT INTO sessions(task,started,ended) VALUES (%1,%2,%3)")
                            .arg(lastWeek).arg(weekStartEpoch - 79200).arg(weekStartEpoch - 75600))); // Sunday evening
    QVERIFY(execute(path, QString("INSERT INTO sessions(task,started,ended) VALUES (%1,%2,%3)")
                            .arg(thisWeek).arg(weekStartEpoch + 10800).arg(weekStartEpoch + 12600)));
    planner.refresh();

    QVERIFY(planner.hasPastTime(lastWeek));   // logged on the Sunday before the current Monday
    QVERIFY(!planner.hasPastTime(thisWeek));  // logged inside the current week
}

// Issue #27: scheduled blocks follow the wall clock of the display zone, like the
// saveTime tests do — nonexistent times drop out, ambiguous ones resolve to one pass.
void Dates::scheduledBlocksAcrossDst()
{
    Planner planner(directory.filePath("scheduleddst.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("America/New_York"));
    // New York springs forward on 2024-03-10: 02:00 jumps to 03:00.
    QVERIFY(planner.saveTask(0, {{"title", "Early call"}, {"day", "2024-03-10"},
                                 {"clock", "01:30"}, {"estimate", 90}}));
    // 02:30 never existed that day; its block is skipped rather than guessed.
    QVERIFY(planner.saveTask(0, {{"title", "Impossible call"}, {"day", "2024-03-10"},
                                 {"clock", "02:30"}, {"estimate", 30}}));
    const auto blocks = planner.scheduledBlocks("2024-03-10", 1);
    QCOMPARE(blocks.size(), 1);
    const auto block = blocks.first().toMap();
    QCOMPARE(block.value("title").toString(), QString("Early call"));
    // The grid is wall-clock based: real 90 minutes from 01:30 end at 04:00 EDT.
    QCOMPARE(block.value("startMinute").toDouble(), 90.0);
    QCOMPARE(block.value("endMinute").toDouble(), 240.0);

    // On the fall-back day (2024-11-03) 01:30 happens twice; the block renders once, and since
    // a single-day column cannot show the repeated hour twice it keeps its planned length.
    QVERIFY(planner.saveTask(0, {{"title", "Fall call"}, {"day", "2024-11-03"},
                                 {"clock", "01:30"}, {"estimate", 30}}));
    const auto fall = planner.scheduledBlocks("2024-11-03", 1);
    QCOMPARE(fall.size(), 1);
    QCOMPARE(fall.first().toMap().value("startMinute").toDouble(), 90.0);
    QCOMPARE(fall.first().toMap().value("endMinute").toDouble(), 120.0);
}

// Issue #27: checking off a scheduled task books the same instants saveTime would
// accept — and completes without residue when the wall clock time never existed.
void Dates::scheduledBookingAcrossDst()
{
    Planner planner(directory.filePath("scheduledbookingdst.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("America/New_York"));
    QVERIFY(planner.saveTask(0, {{"title", "Impossible call"}, {"day", "2024-03-10"},
                                 {"clock", "02:30"}, {"estimate", 30}}));
    const auto impossible = planner.tasks().first().toMap().value("id").toInt();
    QVERIFY(planner.setDone(impossible, true));
    QVERIFY(planner.loggedSessions(impossible).isEmpty());

    QVERIFY(planner.saveTask(0, {{"title", "Early call"}, {"day", "2024-03-10"},
                                 {"clock", "01:30"}, {"estimate", 90}}));
    const auto early = findRow(planner.tasks(), "title", "Early call").value("id").toInt();
    QVERIFY(planner.setDone(early, true));
    const auto entries = planner.timeEntries("2024-03-10");
    QCOMPARE(entries.size(), 1);
    // The booked session spans the real 90 minutes of the short day.
    QCOMPARE(entries.first().toMap().value("seconds").toLongLong(), 5400LL);
}

QTEST_GUILESS_MAIN(Dates)
#include "dates.moc"
