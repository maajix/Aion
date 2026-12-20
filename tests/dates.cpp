// Edge-case coverage for the Planner agenda/date logic: month and year rollovers,
// Monday-based weeks, DST transitions, empty or malformed inputs, and recurrence
// anchors that land on different days depending on the month length.
#include "planner.h"

#include <algorithm>

#include <QDate>
#include <QDateTime>
#include <QLocale>
#include <QSignalSpy>
#include <QSqlQuery>
#include <QSqlRecord>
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

QVariantList rawRows(const QString &path, const QString &sql)
{
    static int counter = 0;
    const auto name = QStringLiteral("rows-%1").arg(++counter);
    QVariantList items;
    {
        auto db = QSqlDatabase::addDatabase("QSQLITE", name);
        db.setDatabaseName(path);
        if (db.open()) {
            QSqlQuery result(db);
            if (result.exec(sql)) {
                const auto record = result.record();
                while (result.next()) {
                    QVariantMap row;
                    for (int i = 0; i < record.count(); ++i)
                        row.insert(record.fieldName(i), result.value(i));
                    items.append(row);
                }
            }
        }
    }
    QSqlDatabase::removeDatabase(name);
    return items;
}

void tickIntervals(Planner &planner)
{
    QVERIFY2(QMetaObject::invokeMethod(&planner, "checkFocusInterval"),
             "Planner has no focus-interval tick slot to drive the state machine");
}

QVariantList intervalSessions(const QString &path, int taskId)
{
    return rawRows(path, QStringLiteral(
        "SELECT id, started, ended FROM sessions WHERE task=%1 ORDER BY id").arg(taskId));
}

qint64 sessionSpanSeconds(const QString &path, int taskId)
{
    qint64 total = 0;
    for (const auto &entry : intervalSessions(path, taskId)) {
        const auto row = entry.toMap();
        if (row.value("ended").isNull())
            continue;
        total += row.value("ended").toLongLong() - row.value("started").toLongLong();
    }
    return total;
}

// Fixed reference instants, independent of the machine's own zone.
qint64 berlinInstant(int year, int month, int day, int hour, int minute)
{
    return QDateTime(QDate(year, month, day), QTime(hour, minute),
                     QTimeZone("Europe/Berlin")).toSecsSinceEpoch();
}

QString berlinDay(qint64 epoch)
{
    return QDateTime::fromSecsSinceEpoch(epoch, QTimeZone("Europe/Berlin")).toString("yyyy-MM-dd");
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

    void focusIntervalsBookEachWorkInterval();
    void focusIntervalsLongBreakAfterFour();
    void focusIntervalsSumMatchesManualSessions();
    void focusIntervalsSurviveRestart();
    void focusIntervalsEarlyStopBooksPartialTime();
    void focusIntervalsPauseResumeWithinInterval();
    void focusIntervalsMidnightSplitAcrossDays();
    void focusIntervalsSleepKeepsTargetTimestamps();
    void focusIntervalsSettingsApplyNextIntervalOnly();
    void focusIntervalsDstBerlinSpringClock();
    void focusIntervalsDstBerlinAutumnClock();

    // Bulk actions on a multi-selection (issue #77). Every bulk call must bundle its
    // single operations into ONE transaction and ONE undo entry carrying the count.
    void bulkSetDoneMixedSelectionUndoesToExactMix();
    void bulkSetDoneLabelsCarryCount();
    void bulkSetDoneEmptyListIsNoOp();
    void bulkSetDoneInvalidIdRollsBackEverything();
    void bulkSetDoneRehomesPastTasksAndUndoRestoresDay();
    void bulkMoveToDayAppendsAtEndOfTargetDay();
    void bulkMoveToDayUnplannedMovesBehindInboxPeers();
    void bulkMoveToDayRejectsInvalidDateAndEmptyListStaysNoOp();
    void bulkMoveToDayPastTargetChecksOffAndUndoRestoresState();
    void bulkRemoveSoftDeletesAndUndoRestoresSessions();
    void bulkRemoveInvalidIdRollsBackEverything();
    void bulkActionsTouchOnlyTheVisibleSeriesOccurrence();

    // Issue #82: overdue recognition ("day < today, open, not a live series"),
    // the week-carry count, and the batch/undo rules the "Nach heute" actions rely on.
    void overdueBoundaries_data();
    void overdueBoundaries();
    void overdueFixedDateEdgesAndMissingFields();
    void openTaskIdsBeforeCountsWeekCarryExactly();
    void openTaskIdsBeforeRejectsInvalidDay();
    void seriesOccurrencesAreNeverOverdue();
    void moveToTodayClearsOverdueAndUndoRestoresExactDay();
    void weekCarryBatchesMoveAllWithOneUndoEach();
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
// ---- Issue #74: optional Pomodoro focus intervals ------------------------
// Mull runs only the dates and backup suites over src/planner.cpp, so the
// interval engine's behavioural tests live here (docs/testing.md). They
// drive the clock through Planner::setClockOverride and step the state
// machine by invoking its tick slot directly.

// Acceptance 2 and the issue contract: each work interval closes its own row,
// the next one opens a fresh row on the same task, and breaks book nothing.
void Dates::focusIntervalsBookEachWorkInterval()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("planner.sqlite3");
    Planner planner(path);
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("Europe/Berlin"));
    QVERIFY(planner.saveTask(0, {{"title", "Write release notes"}, {"day", planner.today()}}));
    const int task = findRow(planner.tasks(), "title", "Write release notes").value("id").toInt();

    // Defaults named in the issue: 25 work / 5 short / 15 long, long after four.
    const auto defaults = planner.focusIntervalSettings();
    QCOMPARE(defaults.value("workMinutes").toInt(), 25);
    QCOMPARE(defaults.value("shortBreakMinutes").toInt(), 5);
    QCOMPARE(defaults.value("longBreakMinutes").toInt(), 15);
    QCOMPARE(defaults.value("longBreakEvery").toInt(), 4);
    QVERIFY(!defaults.value("askBetweenIntervals").toBool());

    const qint64 t0 = berlinInstant(2026, 2, 2, 9, 0);
    planner.setClockOverride(t0);
    QVERIFY(planner.startFocusIntervals(task));

    auto state = planner.focusIntervals();
    QVERIFY(state.value("active").toBool());
    QCOMPARE(state.value("phase").toString(), QStringLiteral("work"));
    QCOMPARE(state.value("taskId").toInt(), task);
    QCOMPARE(state.value("phaseEndsAt").toLongLong(), t0 + 25 * 60);
    QCOMPARE(state.value("completedWork").toInt(), 0);
    QVERIFY(!planner.active().isEmpty());

    // The first interval ends: exactly one closed 25-minute row, and the break
    // that follows books nothing at all.
    planner.setClockOverride(t0 + 25 * 60);
    tickIntervals(planner);
    state = planner.focusIntervals();
    QCOMPARE(state.value("phase").toString(), QStringLiteral("shortBreak"));
    QCOMPARE(state.value("completedWork").toInt(), 1);
    QCOMPARE(state.value("phaseEndsAt").toLongLong(), t0 + 30 * 60);
    QVERIFY(planner.active().isEmpty());

    auto sessions = intervalSessions(path, task);
    QCOMPARE(sessions.size(), 1);
    QCOMPARE(sessions.at(0).toMap().value("started").toLongLong(), t0);
    QCOMPARE(sessions.at(0).toMap().value("ended").toLongLong(), t0 + 25 * 60);

    // Halfway through the break still books nothing; when it ends, a new row opens.
    planner.setClockOverride(t0 + 27 * 60);
    tickIntervals(planner);
    QCOMPARE(intervalSessions(path, task).size(), 1);
    QVERIFY(planner.active().isEmpty());

    planner.setClockOverride(t0 + 30 * 60);
    tickIntervals(planner);
    state = planner.focusIntervals();
    QCOMPARE(state.value("phase").toString(), QStringLiteral("work"));
    QCOMPARE(state.value("completedWork").toInt(), 1);
    QVERIFY(!planner.active().isEmpty());

    sessions = intervalSessions(path, task);
    QCOMPARE(sessions.size(), 2);
    QCOMPARE(sessions.at(1).toMap().value("started").toLongLong(), t0 + 30 * 60);
    QVERIFY(sessions.at(1).toMap().value("ended").isNull());

    planner.clearClockOverride();
}

// The long break arrives after the configured number of work intervals, and all
// four lengths come from the settings rather than being hard-wired.
void Dates::focusIntervalsLongBreakAfterFour()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("planner.sqlite3");
    Planner planner(path);
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("Europe/Berlin"));
    QVERIFY(planner.saveTask(0, {{"title", "Chase the flake"}, {"day", planner.today()}}));
    const int task = findRow(planner.tasks(), "title", "Chase the flake").value("id").toInt();

    QVERIFY(planner.setFocusIntervalSettings(10, 2, 7, 3, false));
    const auto settings = planner.focusIntervalSettings();
    QCOMPARE(settings.value("workMinutes").toInt(), 10);
    QCOMPARE(settings.value("shortBreakMinutes").toInt(), 2);
    QCOMPARE(settings.value("longBreakMinutes").toInt(), 7);
    QCOMPARE(settings.value("longBreakEvery").toInt(), 3);

    const qint64 t0 = berlinInstant(2026, 2, 3, 8, 0);
    planner.setClockOverride(t0);
    QVERIFY(planner.startFocusIntervals(task));
    QCOMPARE(planner.focusIntervals().value("phaseEndsAt").toLongLong(), t0 + 10 * 60);

    // Walk the cycle: work, short, work, short, work — then the long break.
    qint64 at = t0;
    for (int i = 1; i <= 3; ++i) {
        at += 10 * 60;
        planner.setClockOverride(at);
        tickIntervals(planner);
        QCOMPARE(planner.focusIntervals().value("completedWork").toInt(), i);
        if (i < 3) {
            QCOMPARE(planner.focusIntervals().value("phase").toString(), QStringLiteral("shortBreak"));
            QCOMPARE(planner.focusIntervals().value("phaseEndsAt").toLongLong(), at + 2 * 60);
            QCOMPARE(planner.focusIntervals().value("cycleDone").toInt(), i);
            at += 2 * 60;
            planner.setClockOverride(at);
            tickIntervals(planner);
            QCOMPARE(planner.focusIntervals().value("phase").toString(), QStringLiteral("work"));
        }
    }

    auto state = planner.focusIntervals();
    QCOMPARE(state.value("phase").toString(), QStringLiteral("longBreak"));
    QCOMPARE(state.value("phaseEndsAt").toLongLong(), at + 7 * 60);
    // The cycle readout is full during the long break: ●●● out of three.
    QCOMPARE(state.value("cycleDone").toInt(), 3);
    QCOMPARE(state.value("cycleTotal").toInt(), 3);

    // After the long break the count starts again from zero.
    at += 7 * 60;
    planner.setClockOverride(at);
    tickIntervals(planner);
    state = planner.focusIntervals();
    QCOMPARE(state.value("phase").toString(), QStringLiteral("work"));
    QCOMPARE(state.value("cycleDone").toInt(), 0);
    QCOMPARE(state.value("completedWork").toInt(), 3);

    // Breaks never appear in the time book: three closed work rows of ten minutes,
    // plus the fourth interval that has just started.
    int bookedRows = 0;
    for (const auto &entry : intervalSessions(path, task))
        if (!entry.toMap().value("ended").isNull())
            ++bookedRows;
    QCOMPARE(bookedRows, 3);
    QCOMPARE(sessionSpanSeconds(path, task), 3 * 10 * 60);
    QVERIFY(!planner.active().isEmpty());

    planner.clearClockOverride();
}

// Acceptance 3: the rows an interval run books add up to exactly what one
// manually logged session of the same length would show in Review.
void Dates::focusIntervalsSumMatchesManualSessions()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("planner.sqlite3");
    Planner planner(path);
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("Europe/Berlin"));
    QVERIFY(planner.saveTask(0, {{"title", "Triage the queue"}, {"day", planner.today()}}));
    const int task = findRow(planner.tasks(), "title", "Triage the queue").value("id").toInt();

    QVERIFY(planner.setFocusIntervalSettings(20, 5, 15, 4, false));
    const qint64 t0 = berlinInstant(2026, 2, 4, 9, 0);
    planner.setClockOverride(t0);
    QVERIFY(planner.startFocusIntervals(task));

    // Two full intervals and a third stopped after ten minutes: 20 + 20 + 10.
    qint64 at = t0;
    for (int i = 0; i < 2; ++i) {
        at += 20 * 60;
        planner.setClockOverride(at);
        tickIntervals(planner);
        at += 5 * 60;
        planner.setClockOverride(at);
        tickIntervals(planner);
    }
    QVERIFY(!planner.active().isEmpty());
    const qint64 stopAt = at + 10 * 60;
    planner.setClockOverride(stopAt);
    QVERIFY(planner.stopFocus(false));
    planner.clearClockOverride();

    QCOMPARE(sessionSpanSeconds(path, task), 50 * 60LL);

    const QString day = berlinDay(t0);
    qint64 reviewTotal = 0;
    for (const auto &entry : planner.timeEntries(day))
        reviewTotal += entry.toMap().value("seconds").toLongLong();
    QCOMPARE(reviewTotal, 50 * 60LL);

    // The same fifty minutes as a single hand-written entry.
    QTemporaryDir other;
    Planner manual(other.filePath("planner.sqlite3"));
    QVERIFY(manual.ready());
    QVERIFY(manual.setDisplayTimeZone("Europe/Berlin"));
    QVERIFY(manual.saveTask(0, {{"title", "Triage the queue"}, {"day", day}}));
    const int manualTask = findRow(manual.tasks(), "title", "Triage the queue").value("id").toInt();
    QVERIFY(manual.saveTime(0, manualTask, {}, day, "13:00", 50));
    qint64 manualTotal = 0;
    for (const auto &entry : manual.timeEntries(day))
        manualTotal += entry.toMap().value("seconds").toLongLong();
    QCOMPARE(manualTotal, reviewTotal);
}

// Acceptance 4: quitting and starting Aion again mid-interval keeps the cycle
// position, the remaining time and the already booked intervals.
void Dates::focusIntervalsSurviveRestart()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("planner.sqlite3");
    const qint64 t0 = berlinInstant(2026, 2, 5, 9, 0);
    int task = 0;
    QVariantMap beforeQuit;
    int openSession = 0;

    {
        Planner planner(path);
        QVERIFY(planner.ready());
        QVERIFY(planner.setDisplayTimeZone("Europe/Berlin"));
        QVERIFY(planner.saveTask(0, {{"title", "Refactor the sync layer"}, {"day", planner.today()}}));
        task = findRow(planner.tasks(), "title", "Refactor the sync layer").value("id").toInt();

        planner.setClockOverride(t0);
        QVERIFY(planner.startFocusIntervals(task));
        planner.setClockOverride(t0 + 25 * 60);
        tickIntervals(planner);
        planner.setClockOverride(t0 + 30 * 60);
        tickIntervals(planner);
        planner.setClockOverride(t0 + 35 * 60);   // five minutes into the second interval
        tickIntervals(planner);

        beforeQuit = planner.focusIntervals();
        openSession = planner.active().value("sessionId").toInt();
        QVERIFY(openSession);
    }   // the window closes here

    {
        Planner reopened(path);
        QVERIFY(reopened.ready());
        QVERIFY(reopened.setDisplayTimeZone("Europe/Berlin"));
        reopened.setClockOverride(t0 + 35 * 60);

        const auto state = reopened.focusIntervals();
        QVERIFY(state.value("active").toBool());
        QCOMPARE(state.value("taskId").toInt(), task);
        QCOMPARE(state.value("phase").toString(), beforeQuit.value("phase").toString());
        QCOMPARE(state.value("completedWork").toInt(), 1);
        QCOMPARE(state.value("cycleDone").toInt(), 1);
        // The clock target survived — the interval is not started from scratch.
        QCOMPARE(state.value("phaseEndsAt").toLongLong(), beforeQuit.value("phaseEndsAt").toLongLong());
        QCOMPARE(state.value("phaseEndsAt").toLongLong(), t0 + 55 * 60);
        QCOMPARE(state.value("accumulated").toLongLong(), 25 * 60);
        QCOMPARE(reopened.active().value("sessionId").toInt(), openSession);

        // ...and the reopened engine carries on from there.
        reopened.setClockOverride(t0 + 55 * 60);
        tickIntervals(reopened);
        QCOMPARE(reopened.focusIntervals().value("completedWork").toInt(), 2);
        QCOMPARE(sessionSpanSeconds(path, task), 50 * 60LL);
        reopened.clearClockOverride();
    }
}

// Acceptance 5: stopping early books the part actually worked and leaves no
// interval state behind, so the next focus starts a clean cycle.
void Dates::focusIntervalsEarlyStopBooksPartialTime()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("planner.sqlite3");
    Planner planner(path);
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("Europe/Berlin"));
    QVERIFY(planner.saveTask(0, {{"title", "Review the pull request"}, {"day", planner.today()}}));
    const int task = findRow(planner.tasks(), "title", "Review the pull request").value("id").toInt();

    const qint64 t0 = berlinInstant(2026, 2, 6, 9, 0);
    planner.setClockOverride(t0);
    QVERIFY(planner.startFocusIntervals(task));
    planner.setClockOverride(t0 + 25 * 60);
    tickIntervals(planner);
    planner.setClockOverride(t0 + 30 * 60);
    tickIntervals(planner);

    // Eight minutes into the second interval the user presses Stop.
    planner.setClockOverride(t0 + 38 * 60);
    QVERIFY(planner.stopFocus(false));
    planner.clearClockOverride();

    QVERIFY(planner.active().isEmpty());
    QVERIFY(!planner.focusIntervals().value("active").toBool());

    auto sessions = intervalSessions(path, task);
    QCOMPARE(sessions.size(), 2);
    QVERIFY(!sessions.at(1).toMap().value("ended").isNull());
    QCOMPARE(sessions.at(1).toMap().value("ended").toLongLong() - sessions.at(1).toMap().value("started").toLongLong(),
             8 * 60LL);
    QCOMPARE(sessionSpanSeconds(path, task), 33 * 60LL);

    // Nothing is waiting to be continued after a stop.
    QVERIFY(!planner.continueFocusInterval());
    QVERIFY(!planner.skipFocusIntervalBreak());

    // Starting intervals again opens a fresh cycle rather than resuming the old one.
    planner.setClockOverride(t0 + 60 * 60);
    QVERIFY(planner.startFocusIntervals(task));
    const auto state = planner.focusIntervals();
    QCOMPARE(state.value("completedWork").toInt(), 0);
    QCOMPARE(state.value("cycleDone").toInt(), 0);
    QCOMPARE(state.value("accumulated").toLongLong(), 0LL);
    QVERIFY(planner.stopFocus(false));
    planner.clearClockOverride();
}

// Pausing inside an interval keeps the remainder of that interval; resuming
// carries on where it left off, exactly like the free timer does.
void Dates::focusIntervalsPauseResumeWithinInterval()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("planner.sqlite3");
    Planner planner(path);
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("Europe/Berlin"));
    QVERIFY(planner.saveTask(0, {{"title", "Draft the changelog"}, {"day", planner.today()}}));
    const int task = findRow(planner.tasks(), "title", "Draft the changelog").value("id").toInt();

    const qint64 t0 = berlinInstant(2026, 2, 7, 9, 0);
    planner.setClockOverride(t0);
    QVERIFY(planner.startFocusIntervals(task));
    const int firstSession = planner.active().value("sessionId").toInt();

    // Pause ten minutes in.
    planner.setClockOverride(t0 + 10 * 60);
    QVERIFY(planner.stopCurrentFocus(firstSession));
    auto state = planner.focusIntervals();
    QVERIFY(state.value("active").toBool());
    QCOMPARE(state.value("phase").toString(), QStringLiteral("work"));
    QVERIFY(state.value("paused").toBool());
    QCOMPARE(state.value("remaining").toInt(), 15 * 60);
    QVERIFY(planner.active().isEmpty());

    // The pause must not advance the cycle, even if the app sits around past
    // the original target timestamp.
    planner.setClockOverride(t0 + 90 * 60);
    tickIntervals(planner);
    state = planner.focusIntervals();
    QVERIFY(state.value("paused").toBool());
    QCOMPARE(state.value("completedWork").toInt(), 0);
    QCOMPARE(state.value("phase").toString(), QStringLiteral("work"));

    // Resuming through the same entry point the timer window uses keeps the
    // fifteen minutes that were left.
    planner.setClockOverride(t0 + 100 * 60);
    QVERIFY(planner.startFocus(task));
    state = planner.focusIntervals();
    QVERIFY(!state.value("paused").toBool());
    QCOMPARE(state.value("phaseEndsAt").toLongLong(), t0 + 115 * 60);
    QVERIFY(!planner.active().isEmpty());

    planner.setClockOverride(t0 + 115 * 60);
    tickIntervals(planner);
    state = planner.focusIntervals();
    QCOMPARE(state.value("completedWork").toInt(), 1);
    QCOMPARE(state.value("phase").toString(), QStringLiteral("shortBreak"));
    // One interval, split across the pause: still exactly twenty-five minutes.
    QCOMPARE(sessionSpanSeconds(path, task), 25 * 60LL);

    planner.clearClockOverride();
}

// An interval that runs across midnight lands in both days' Review lists, just
// like a free session does, while the cycle keeps its whole duration.
void Dates::focusIntervalsMidnightSplitAcrossDays()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("planner.sqlite3");
    Planner planner(path);
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("Europe/Berlin"));
    QVERIFY(planner.saveTask(0, {{"title", "Finish the migration"}, {"day", planner.today()}}));
    const int task = findRow(planner.tasks(), "title", "Finish the migration").value("id").toInt();

    QVERIFY(planner.setFocusIntervalSettings(25, 5, 15, 4, false));
    const qint64 t0 = berlinInstant(2026, 2, 8, 23, 50);
    planner.setClockOverride(t0);
    QVERIFY(planner.startFocusIntervals(task));

    planner.setClockOverride(t0 + 25 * 60);
    tickIntervals(planner);
    planner.clearClockOverride();

    auto sessions = intervalSessions(path, task);
    QCOMPARE(sessions.size(), 1);
    QCOMPARE(sessions.at(0).toMap().value("ended").toLongLong()
                 - sessions.at(0).toMap().value("started").toLongLong(), 25 * 60LL);

    qint64 firstDay = 0;
    for (const auto &entry : planner.timeEntries(QStringLiteral("2026-02-08")))
        firstDay += entry.toMap().value("seconds").toLongLong();
    qint64 secondDay = 0;
    for (const auto &entry : planner.timeEntries(QStringLiteral("2026-02-09")))
        secondDay += entry.toMap().value("seconds").toLongLong();

    QCOMPARE(firstDay, 10 * 60LL);
    QCOMPARE(secondDay, 15 * 60LL);
    // The cycle still counts the whole interval, not one of the two halves.
    QCOMPARE(planner.focusIntervals().value("accumulated").toLongLong(), 25 * 60LL);
}

// A sleeping machine must not swallow minutes: the engine chases its own target
// timestamps, so one tick after a long jump books every interval at full length
// and keeps the targets chained from the original start.
void Dates::focusIntervalsSleepKeepsTargetTimestamps()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("planner.sqlite3");
    Planner planner(path);
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("Europe/Berlin"));
    QVERIFY(planner.saveTask(0, {{"title", "Investigate the crash"}, {"day", planner.today()}}));
    const int task = findRow(planner.tasks(), "title", "Investigate the crash").value("id").toInt();

    QVERIFY(planner.setFocusIntervalSettings(25, 5, 15, 4, false));
    const qint64 t0 = berlinInstant(2026, 2, 9, 9, 0);
    planner.setClockOverride(t0);
    QVERIFY(planner.startFocusIntervals(task));

    // The lid closes five minutes in and opens after two intervals and a break.
    planner.setClockOverride(t0 + (5 + 20 + 5 + 25) * 60);
    tickIntervals(planner);

    auto state = planner.focusIntervals();
    QCOMPARE(state.value("completedWork").toInt(), 2);
    QCOMPARE(state.value("phase").toString(), QStringLiteral("shortBreak"));
    // Targets are derived from the start, never from the moment of processing.
    QCOMPARE(state.value("phaseEndsAt").toLongLong(), t0 + (25 + 5 + 25 + 5) * 60);
    QCOMPARE(state.value("accumulated").toLongLong(), 50 * 60LL);

    auto sessions = intervalSessions(path, task);
    QCOMPARE(sessions.size(), 2);
    for (const auto &entry : sessions) {
        const auto row = entry.toMap();
        QVERIFY2(!row.value("ended").isNull(), "an elapsed interval must be closed");
        QCOMPARE(row.value("ended").toLongLong() - row.value("started").toLongLong(), 25 * 60LL);
    }
    QCOMPARE(sessions.at(1).toMap().value("started").toLongLong(), t0 + 30 * 60);

    planner.clearClockOverride();
}

// Changing the lengths while an interval runs applies from the next phase on —
// never to the countdown that is already showing.
void Dates::focusIntervalsSettingsApplyNextIntervalOnly()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("planner.sqlite3");
    Planner planner(path);
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("Europe/Berlin"));
    QVERIFY(planner.saveTask(0, {{"title", "Polish the settings page"}, {"day", planner.today()}}));
    const int task = findRow(planner.tasks(), "title", "Polish the settings page").value("id").toInt();

    QVERIFY(planner.setFocusIntervalSettings(25, 5, 15, 4, false));
    const qint64 t0 = berlinInstant(2026, 2, 10, 9, 0);
    planner.setClockOverride(t0);
    QVERIFY(planner.startFocusIntervals(task));

    planner.setClockOverride(t0 + 5 * 60);
    QVERIFY(planner.setFocusIntervalSettings(30, 8, 20, 4, false));
    QCOMPARE(planner.focusIntervalSettings().value("workMinutes").toInt(), 30);

    // The running interval keeps the length it started with.
    auto state = planner.focusIntervals();
    QCOMPARE(state.value("phaseEndsAt").toLongLong(), t0 + 25 * 60);
    planner.setClockOverride(t0 + 20 * 60);
    tickIntervals(planner);
    QVERIFY(!planner.focusIntervals().value("paused").toBool());
    QCOMPARE(planner.focusIntervals().value("completedWork").toInt(), 0);

    // The break and the next work interval use the new numbers.
    planner.setClockOverride(t0 + 25 * 60);
    tickIntervals(planner);
    state = planner.focusIntervals();
    QCOMPARE(state.value("phase").toString(), QStringLiteral("shortBreak"));
    QCOMPARE(state.value("phaseEndsAt").toLongLong(), t0 + 33 * 60);

    planner.setClockOverride(t0 + 33 * 60);
    tickIntervals(planner);
    state = planner.focusIntervals();
    QCOMPARE(state.value("phase").toString(), QStringLiteral("work"));
    QCOMPARE(state.value("phaseEndsAt").toLongLong(), t0 + 63 * 60);

    // Settings survive a restart too.
    planner.clearClockOverride();
    QVERIFY(planner.stopFocus(false));
    Planner reopened(path);
    QVERIFY(reopened.ready());
    QCOMPARE(reopened.focusIntervalSettings().value("workMinutes").toInt(), 30);
    QCOMPARE(reopened.focusIntervalSettings().value("shortBreakMinutes").toInt(), 8);
}

// Edge case #57, spring: the Berlin gap hour. A target that falls into the gap
// still measures exactly its configured minutes and stays on its own day.
void Dates::focusIntervalsDstBerlinSpringClock()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("planner.sqlite3");
    Planner planner(path);
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("Europe/Berlin"));
    QVERIFY(planner.saveTask(0, {{"title", "Watch the clock change"}, {"day", planner.today()}}));
    const int task = findRow(planner.tasks(), "title", "Watch the clock change").value("id").toInt();

    QVERIFY(planner.setFocusIntervalSettings(45, 5, 15, 4, false));
    // 01:45 CET on 2026-03-29; the interval would end at a wall time that never exists.
    const qint64 t0 = berlinInstant(2026, 3, 29, 1, 45);
    planner.setClockOverride(t0);
    QVERIFY(planner.startFocusIntervals(task));

    planner.setClockOverride(t0 + 45 * 60);
    tickIntervals(planner);
    auto state = planner.focusIntervals();
    QCOMPARE(state.value("completedWork").toInt(), 1);
    QCOMPARE(state.value("phase").toString(), QStringLiteral("shortBreak"));
    QCOMPARE(state.value("accumulated").toLongLong(), 45 * 60LL);

    auto sessions = intervalSessions(path, task);
    QCOMPARE(sessions.size(), 1);
    QCOMPARE(sessions.at(0).toMap().value("ended").toLongLong()
                 - sessions.at(0).toMap().value("started").toLongLong(), 45 * 60LL);

    qint64 onTheDay = 0;
    for (const auto &entry : planner.timeEntries(QStringLiteral("2026-03-29")))
        onTheDay += entry.toMap().value("seconds").toLongLong();
    QCOMPARE(onTheDay, 45 * 60LL);

    planner.clearClockOverride();
    QVERIFY(planner.stopFocus(false));
}

// Edge case #57, autumn: the repeated Berlin hour. Two intervals around the
// change keep their exact lengths and are neither lost nor double-counted.
void Dates::focusIntervalsDstBerlinAutumnClock()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("planner.sqlite3");
    Planner planner(path);
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("Europe/Berlin"));
    QVERIFY(planner.saveTask(0, {{"title", "Book the extra hour"}, {"day", planner.today()}}));
    const int task = findRow(planner.tasks(), "title", "Book the extra hour").value("id").toInt();

    QVERIFY(planner.setFocusIntervalSettings(25, 5, 15, 4, false));
    // Clocks jump back at 03:00 CEST → 02:00 CET, i.e. 01:00 UTC on 2026-10-25.
    const qint64 change = QDateTime(QDate(2026, 10, 25), QTime(1, 0), QTimeZone::utc()).toSecsSinceEpoch();
    const qint64 t0 = change - 30 * 60;   // 02:30 CEST, the first occurrence
    planner.setClockOverride(t0);
    QVERIFY(planner.startFocusIntervals(task));

    planner.setClockOverride(t0 + 25 * 60);
    tickIntervals(planner);
    planner.setClockOverride(t0 + 30 * 60);   // exactly the moment of the change
    tickIntervals(planner);
    planner.setClockOverride(t0 + 55 * 60);   // deep inside the repeated hour
    tickIntervals(planner);

    auto state = planner.focusIntervals();
    QCOMPARE(state.value("completedWork").toInt(), 2);
    QCOMPARE(state.value("accumulated").toLongLong(), 50 * 60LL);

    auto sessions = intervalSessions(path, task);
    QCOMPARE(sessions.size(), 2);
    for (const auto &entry : sessions) {
        const auto row = entry.toMap();
        QVERIFY(!row.value("ended").isNull());
        QCOMPARE(row.value("ended").toLongLong() - row.value("started").toLongLong(), 25 * 60LL);
    }

    qint64 onTheDay = 0;
    for (const auto &entry : planner.timeEntries(QStringLiteral("2026-10-25")))
        onTheDay += entry.toMap().value("seconds").toLongLong();
    QCOMPARE(onTheDay, 50 * 60LL);

    // Nothing leaked into the neighbouring days.
    for (const auto &day : {QStringLiteral("2026-10-24"), QStringLiteral("2026-10-26")}) {
        qint64 stray = 0;
        for (const auto &entry : planner.timeEntries(day))
            stray += entry.toMap().value("seconds").toLongLong();
        QCOMPARE(stray, 0LL);
    }

    planner.clearClockOverride();
    QVERIFY(planner.stopFocus(false));
}

// ---- bulk actions on a multi-selection (issue #77) -------------------------
//
// Every bulk call bundles its single operations into one transaction and exactly
// ONE undo entry whose label carries the count. Undo restores each task's exact
// prior state — including the mixed done/open mix of the selection itself.

void Dates::bulkSetDoneMixedSelectionUndoesToExactMix()
{
    Planner planner(directory.filePath("bulkmix.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.saveTask(0, {{"title", "Open one"}}));
    const int openOne = findRow(planner.tasks(), "title", "Open one").value("id").toInt();
    QVERIFY(planner.saveTask(0, {{"title", "Already done"}, {"day", planner.today()}}));
    const int alreadyDone = findRow(planner.tasks(), "title", "Already done").value("id").toInt();
    QVERIFY(planner.setDone(alreadyDone, true));
    const QString originalStamp = rawRows(directory.filePath("bulkmix.sqlite3"),
        QStringLiteral("SELECT completed_at AS v FROM tasks WHERE id=%1").arg(alreadyDone))
        .value(0).toMap().value("v").toString();
    QVERIFY(!originalStamp.isEmpty());
    QVERIFY(planner.saveTask(0, {{"title", "Open two"}, {"day", planner.today()}}));
    const int openTwo = findRow(planner.tasks(), "title", "Open two").value("id").toInt();

    QVERIFY(planner.bulkSetDone({openOne, alreadyDone, openTwo}, true));
    for (const int id : {openOne, alreadyDone, openTwo})
        QVERIFY2(findRow(planner.tasks(), "id", id).value("done").toBool(),
                 qPrintable(QStringLiteral("task %1 should be done").arg(id)));
    QCOMPARE(planner.undoLabel(), QStringLiteral("3 tasks completed"));

    // One undo step reverts the whole action to the exact prior mix.
    QVERIFY(planner.undo());
    QVERIFY(!planner.canUndo());
    const auto backOpenOne = findRow(planner.tasks(), "id", openOne);
    QVERIFY(!backOpenOne.value("done").toBool());
    QVERIFY(backOpenOne.value("completed_at").isNull());
    const auto backDone = findRow(planner.tasks(), "id", alreadyDone);
    QVERIFY2(backDone.value("done").toBool(), "the task that was done before stays done");
    QCOMPARE(rawRows(directory.filePath("bulkmix.sqlite3"),
                     QStringLiteral("SELECT completed_at AS v FROM tasks WHERE id=%1").arg(alreadyDone))
                 .value(0).toMap().value("v").toString(), originalStamp);
    QVERIFY(!findRow(planner.tasks(), "id", openTwo).value("done").toBool());
}

void Dates::bulkSetDoneLabelsCarryCount()
{
    Planner planner(directory.filePath("bulklabel.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.saveTask(0, {{"title", "One"}, {"day", planner.today()}}));
    const int one = findRow(planner.tasks(), "title", "One").value("id").toInt();
    QVERIFY(planner.saveTask(0, {{"title", "Two"}, {"day", planner.today()}}));
    const int two = findRow(planner.tasks(), "title", "Two").value("id").toInt();

    QVERIFY(planner.bulkSetDone({one}, true));
    QCOMPARE(planner.undoLabel(), QStringLiteral("1 task completed"));
    QVERIFY(planner.undo());
    QVERIFY(!planner.canUndo());

    QVERIFY(planner.bulkSetDone({one, two}, true));
    QCOMPARE(planner.undoLabel(), QStringLiteral("2 tasks completed"));
    QVERIFY(planner.bulkSetDone({one, two}, false));
    QCOMPARE(planner.undoLabel(), QStringLiteral("2 tasks reopened"));
    QVERIFY(!findRow(planner.tasks(), "id", one).value("done").toBool());
    QVERIFY(!findRow(planner.tasks(), "id", two).value("done").toBool());

    // Undoing the reopen brings both back done, with their completion stamps.
    QVERIFY(planner.undo());
    QVERIFY(findRow(planner.tasks(), "id", one).value("done").toBool());
    QVERIFY(findRow(planner.tasks(), "id", two).value("done").toBool());
    QVERIFY(!rawRows(directory.filePath("bulklabel.sqlite3"),
                     QStringLiteral("SELECT completed_at AS v FROM tasks WHERE id=%1").arg(one))
                 .value(0).toMap().value("v").isNull());
}

void Dates::bulkSetDoneEmptyListIsNoOp()
{
    Planner planner(directory.filePath("bulkempty.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.saveTask(0, {{"title", "Untouched"}, {"day", planner.today()}}));
    const int id = findRow(planner.tasks(), "title", "Untouched").value("id").toInt();
    QVERIFY(planner.bulkSetDone({}, true));
    QVERIFY(!planner.canUndo());
    QVERIFY(!findRow(planner.tasks(), "id", id).value("done").toBool());
}

void Dates::bulkSetDoneInvalidIdRollsBackEverything()
{
    Planner planner(directory.filePath("bulkrollback.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.saveTask(0, {{"title", "Valid"}, {"day", planner.today()}}));
    const int valid = findRow(planner.tasks(), "title", "Valid").value("id").toInt();

    QVERIFY(!planner.bulkSetDone({valid, 9999}, true));
    QVERIFY2(!findRow(planner.tasks(), "id", valid).value("done").toBool(),
             "the valid task must not have been touched");
    QVERIFY(!planner.canUndo());
    QVERIFY(!planner.error().isEmpty());
}

void Dates::bulkSetDoneRehomesPastTasksAndUndoRestoresDay()
{
    Planner planner(directory.filePath("bulkrehome.sqlite3"));
    QVERIFY(planner.ready());
    const auto past1 = planner.shiftDay(planner.today(), -3);
    const auto past2 = planner.shiftDay(planner.today(), -2);
    QVERIFY(planner.saveTask(0, {{"title", "Late one"}, {"day", past1}, {"clock", "09:00"}, {"estimate", 30}}));
    const int lateOne = findRow(planner.tasks(), "title", "Late one").value("id").toInt();
    QVERIFY(planner.saveTask(0, {{"title", "Late two"}, {"day", past2}}));
    const int lateTwo = findRow(planner.tasks(), "title", "Late two").value("id").toInt();

    QVERIFY(planner.bulkSetDone({lateOne, lateTwo}, true));
    // Same rehome rule as setDone: checking off a task that lives on another day
    // lands it today, so the completed list and the undo stay honest.
    QCOMPARE(findRow(planner.tasks(), "id", lateOne).value("day").toString(), planner.today());
    QCOMPARE(findRow(planner.tasks(), "id", lateTwo).value("day").toString(), planner.today());

    QVERIFY(planner.undo());
    QVERIFY(!planner.canUndo());
    QCOMPARE(findRow(planner.tasks(), "id", lateOne).value("day").toString(), past1);
    QCOMPARE(findRow(planner.tasks(), "id", lateTwo).value("day").toString(), past2);
    QVERIFY(!findRow(planner.tasks(), "id", lateOne).value("done").toBool());
}

void Dates::bulkMoveToDayAppendsAtEndOfTargetDay()
{
    Planner planner(directory.filePath("bulkmove.sqlite3"));
    QVERIFY(planner.ready());
    const auto target = planner.shiftDay(planner.today(), 2);
    QVERIFY(planner.saveTask(0, {{"title", "Anchor"}, {"day", target}}));
    const int anchor = findRow(planner.tasks(), "title", "Anchor").value("id").toInt();
    QVERIFY(planner.saveTask(0, {{"title", "Mover one"}}));
    const int moverOne = findRow(planner.tasks(), "title", "Mover one").value("id").toInt();
    QVERIFY(planner.saveTask(0, {{"title", "Mover two"}}));
    const int moverTwo = findRow(planner.tasks(), "title", "Mover two").value("id").toInt();
    auto sortKeys = [this] {
        QVariantMap keys;
        for (const auto &row : rawRows(directory.filePath("bulkmove.sqlite3"),
                                       "SELECT id,sort_key FROM tasks WHERE title LIKE 'Mover%'"))
            keys.insert(row.toMap().value("id").toString(), row.toMap().value("sort_key"));
        return keys;
    };
    const auto keysBefore = sortKeys();

    QVERIFY(planner.bulkMoveToDay({moverOne, moverTwo}, target));
    QCOMPARE(findRow(planner.tasks(), "id", moverOne).value("day").toString(), target);
    QCOMPARE(findRow(planner.tasks(), "id", moverTwo).value("day").toString(), target);
    // Both land behind the anchor: the order on the target day is anchor, one, two.
    const auto rows = rawRows(directory.filePath("bulkmove.sqlite3"),
        QStringLiteral("SELECT title FROM tasks WHERE day='%1' AND done=0 ORDER BY sort_key")
            .arg(target));
    QStringList titles;
    for (const auto &row : rows)
        titles << row.toMap().value("title").toString();
    QCOMPARE(titles, QStringList({"Anchor", "Mover one", "Mover two"}));
    // The label follows the single move's style: a localized date with the count.
    QCOMPARE(planner.undoLabel(),
             QStringLiteral("%1 tasks moved to %2").arg(2)
                 .arg(QLocale().toString(QDate::fromString(target, Qt::ISODate), "MMM d")));

    QVERIFY(planner.undo());
    QVERIFY(!planner.canUndo());
    QVERIFY(findRow(planner.tasks(), "id", moverOne).value("day").isNull());
    QVERIFY(findRow(planner.tasks(), "id", moverTwo).value("day").isNull());
    // Undo restores the original unplanned ordering, not just the day.
    QCOMPARE(sortKeys(), keysBefore);
}

void Dates::bulkMoveToDayUnplannedMovesBehindInboxPeers()
{
    Planner planner(directory.filePath("bulkunplan.sqlite3"));
    QVERIFY(planner.ready());
    const auto day = planner.shiftDay(planner.today(), 1);
    QVERIFY(planner.saveTask(0, {{"title", "Inbox peer"}}));
    const int peer = findRow(planner.tasks(), "title", "Inbox peer").value("id").toInt();
    QVERIFY(planner.saveTask(0, {{"title", "Scheduled"}, {"day", day}}));
    const int scheduled = findRow(planner.tasks(), "title", "Scheduled").value("id").toInt();

    // An empty day means "back to the Inbox"; the task lands behind its unplanned peers.
    QVERIFY(planner.bulkMoveToDay({scheduled}, QString()));
    const auto moved = findRow(planner.tasks(), "id", scheduled);
    QVERIFY2(moved.value("day").isNull(), "moving to '' must clear the day");
    const auto rows = rawRows(directory.filePath("bulkunplan.sqlite3"),
        "SELECT title FROM tasks WHERE day IS NULL AND done=0 ORDER BY sort_key");
    QStringList titles;
    for (const auto &row : rows)
        titles << row.toMap().value("title").toString();
    QCOMPARE(titles, QStringList({"Inbox peer", "Scheduled"}));
    QCOMPARE(planner.undoLabel(), QStringLiteral("1 task moved to Inbox"));

    QVERIFY(planner.undo());
    QCOMPARE(findRow(planner.tasks(), "id", scheduled).value("day").toString(), day);
}

void Dates::bulkMoveToDayRejectsInvalidDateAndEmptyListStaysNoOp()
{
    Planner planner(directory.filePath("bulkmovebad.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.saveTask(0, {{"title", "Keep"}, {"day", planner.today()}}));
    const int keep = findRow(planner.tasks(), "title", "Keep").value("id").toInt();

    QVERIFY(!planner.bulkMoveToDay({keep}, QStringLiteral("not-a-date")));
    QCOMPARE(findRow(planner.tasks(), "id", keep).value("day").toString(), planner.today());
    QVERIFY(!planner.canUndo());
    QVERIFY(!planner.error().isEmpty());

    planner.clearError();
    QVERIFY(planner.bulkMoveToDay({}, planner.shiftDay(planner.today(), 5)));
    QVERIFY(!planner.canUndo());
    QVERIFY(planner.error().isEmpty());
}

void Dates::bulkMoveToDayPastTargetChecksOffAndUndoRestoresState()
{
    Planner planner(directory.filePath("bulkmovepast.sqlite3"));
    QVERIFY(planner.ready());
    const auto past = planner.shiftDay(planner.today(), -2);
    QVERIFY(planner.saveTask(0, {{"title", "Future task"}, {"day", planner.shiftDay(planner.today(), 4)}}));
    const int task = findRow(planner.tasks(), "title", "Future task").value("id").toInt();

    // Same rule as the single move: dragging a task into the past counts it done.
    QVERIFY(planner.bulkMoveToDay({task}, past));
    const auto moved = findRow(planner.tasks(), "id", task);
    QCOMPARE(moved.value("day").toString(), past);
    QVERIFY2(moved.value("done").toBool(), "a task moved into the past is completed");

    QVERIFY(planner.undo());
    QVERIFY(!planner.canUndo());
    const auto back = findRow(planner.tasks(), "id", task);
    QCOMPARE(back.value("day").toString(), planner.shiftDay(planner.today(), 4));
    QVERIFY(!back.value("done").toBool());
}

void Dates::bulkRemoveSoftDeletesAndUndoRestoresSessions()
{
    const auto path = directory.filePath("bulkremove.sqlite3");
    Planner planner(path);
    QVERIFY(planner.ready());
    QVERIFY(planner.saveTask(0, {{"title", "Drop one"}, {"day", planner.today()}}));
    const int dropOne = findRow(planner.tasks(), "title", "Drop one").value("id").toInt();
    QVERIFY(planner.saveTask(0, {{"title", "Drop two"}, {"day", planner.today()}}));
    const int dropTwo = findRow(planner.tasks(), "title", "Drop two").value("id").toInt();
    QVERIFY(execute(path, QStringLiteral("INSERT INTO sessions(id,task,started,ended) VALUES "
                                         "(501,%1,100,200)").arg(dropOne)));

    QVERIFY(planner.bulkRemove({dropOne, dropTwo}));
    QVERIFY(findRow(planner.tasks(), "id", dropOne).isEmpty());
    QVERIFY(findRow(planner.tasks(), "id", dropTwo).isEmpty());
    QCOMPARE(planner.undoLabel(), QStringLiteral("2 tasks deleted"));
    // The session is gone from the table but tombstoned, mirroring removeTask.
    QCOMPARE(rawRows(path, "SELECT id FROM sessions WHERE id=501").size(), 0);
    QCOMPARE(rawRows(path, "SELECT id FROM tombstones WHERE tbl='sessions' AND id='501'").size(), 1);

    QVERIFY(planner.undo());
    QVERIFY(!planner.canUndo());
    QVERIFY(!findRow(planner.tasks(), "id", dropOne).isEmpty());
    QVERIFY(!findRow(planner.tasks(), "id", dropTwo).isEmpty());
    const auto restored = rawRows(path, "SELECT task,started,ended FROM sessions WHERE id=501");
    QCOMPARE(restored.size(), 1);
    QCOMPARE(restored.value(0).toMap().value("task").toInt(), dropOne);
    QCOMPARE(restored.value(0).toMap().value("started").toInt(), 100);
    QVERIFY(rawRows(path, "SELECT id FROM tombstones WHERE tbl='sessions' AND id='501'").isEmpty());
}

void Dates::bulkRemoveInvalidIdRollsBackEverything()
{
    Planner planner(directory.filePath("bulkremovebad.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.saveTask(0, {{"title", "Keep me"}, {"day", planner.today()}}));
    const int keep = findRow(planner.tasks(), "title", "Keep me").value("id").toInt();

    QVERIFY(!planner.bulkRemove({keep, 9999}));
    QVERIFY2(!findRow(planner.tasks(), "id", keep).isEmpty(), "the valid task must survive");
    QVERIFY(!planner.canUndo());
    QVERIFY(!planner.error().isEmpty());
}

void Dates::bulkActionsTouchOnlyTheVisibleSeriesOccurrence()
{
    Planner planner(directory.filePath("bulkseries.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.saveTask(0, {{"title", "Standup"}, {"day", planner.today()}, {"repeat", 1}}));
    const int today = findRow(planner.tasks(), "title", "Standup").value("id").toInt();
    QVERIFY(planner.scheduleRepeats(planner.shiftDay(planner.today(), 3)));

    QStringList chain;
    for (const auto &task : planner.tasks()) {
        const auto row = task.toMap();
        if (row.value("title").toString() == QStringLiteral("Standup"))
            chain << QString::number(row.value("id").toInt());
    }
    QVERIFY2(chain.size() >= 3, QByteArray("expected a materialised chain, got ") +
                                       QByteArray::number(chain.size()));

    // Check off only the visible occurrence: its successors stay open and no new
    // row is appended (the successor already exists), so the chain size holds.
    // tasks() orders done last, so compare membership independent of position.
    QVERIFY(planner.bulkSetDone({today}, true));
    QVERIFY(findRow(planner.tasks(), "id", today).value("done").toBool());
    QStringList after;
    for (const auto &task : planner.tasks()) {
        const auto row = task.toMap();
        if (row.value("title").toString() == QStringLiteral("Standup"))
            after << QString::number(row.value("id").toInt());
    }
    std::sort(chain.begin(), chain.end());
    std::sort(after.begin(), after.end());
    QCOMPARE(after, chain);

    QVERIFY(planner.undo());
    QVERIFY(!findRow(planner.tasks(), "id", today).value("done").toBool());

    // Deleting one occurrence likewise leaves the rest of the series alone.
    const int successor = after.value(1).toInt();
    QVERIFY(planner.bulkRemove({successor}));
    QCOMPARE(planner.undoLabel(), QStringLiteral("1 task deleted"));
    QStringList remaining;
    for (const auto &task : planner.tasks()) {
        const auto row = task.toMap();
        if (row.value("title").toString() == QStringLiteral("Standup"))
            remaining << QString::number(row.value("id").toInt());
    }
    after.removeOne(QString::number(successor));
    std::sort(remaining.begin(), remaining.end());
    QCOMPARE(remaining, after);

    QVERIFY(planner.undo());
    QVERIFY(!findRow(planner.tasks(), "id", successor).isEmpty());
}

// ---- Issue #82: overdue recognition, week carry, and the move rules -------

void Dates::overdueBoundaries_data()
{
    QTest::addColumn<int>("offset");   // day = planner.today() + offset
    QTest::addColumn<bool>("done");
    QTest::addColumn<int>("repeat");   // >0 marks the row as a live-series occurrence
    QTest::addColumn<bool>("expected");

    // Boundary: yesterday is overdue, today is not — "<" must stay strict.
    QTest::newRow("yesterday") << -1 << false << 0 << true;
    QTest::newRow("day before yesterday") << -2 << false << 0 << true;
    QTest::newRow("today") << 0 << false << 0 << false;
    QTest::newRow("tomorrow") << 1 << false << 0 << false;
    // A done task is never overdue, however far back it sits.
    QTest::newRow("yesterday done") << -1 << true << 0 << false;
    QTest::newRow("future done") << 5 << true << 0 << false;
    // Live repeat series are exempt: a missed occurrence shows no marker (#77 note).
    QTest::newRow("series occurrence yesterday") << -1 << false << 1 << false;
    QTest::newRow("series occurrence today") << 0 << false << 1 << false;
}

void Dates::overdueBoundaries()
{
    QFETCH(int, offset);
    QFETCH(bool, done);
    QFETCH(int, repeat);
    QFETCH(bool, expected);
    const auto path = directory.filePath(QStringLiteral("overdue-%1-%2-%3.sqlite3").arg(offset).arg(done).arg(repeat));
    Planner planner(path);
    QVERIFY(planner.ready());
    const auto day = planner.shiftDay(planner.today(), offset);
    QVERIFY(planner.saveTask(0, {{"title", "Boundary"}, {"day", day}}));
    const int id = findRow(planner.tasks(), "title", "Boundary").value("id").toInt();
    if (done || repeat)
        QVERIFY(execute(path, QStringLiteral("UPDATE tasks SET done=%1,repeat=%2,repeat_unit='day',repeat_anchor='%3' "
                                             "WHERE id=%4")
                             .arg(done ? 1 : 0).arg(repeat).arg(day).arg(id)));

    const auto task = findRow(planner.tasks(), "id", id);
    QVERIFY(!task.isEmpty());
    QVERIFY2(planner.isOverdue(task) == expected,
             qPrintable(QStringLiteral("offset %1 done %2 repeat %3 expected %4")
                            .arg(offset).arg(done).arg(repeat).arg(expected)));
}

void Dates::overdueFixedDateEdgesAndMissingFields()
{
    Planner planner(directory.filePath("overdue-fixed.sqlite3"));
    QVERIFY(planner.ready());

    // Month- and year-end strings far from "today": pure ISO comparison must
    // classify them regardless of the run-time date.
    QVERIFY(planner.isOverdue({{"day", QStringLiteral("2000-01-31")}}));
    QVERIFY(!planner.isOverdue({{"day", QStringLiteral("2999-12-31")}}));
    // The day equals today exactly — strict "<" keeps it not overdue.
    QVERIFY(!planner.isOverdue({{"day", planner.today()}}));
    // Missing or NULL days are Inbox items, never overdue ("'' < today" would lie).
    QVERIFY(!planner.isOverdue(QVariantMap{}));
    QVERIFY(!planner.isOverdue({{"day", QVariant()}}));
    QVERIFY(!planner.isOverdue({{"day", QStringLiteral("")}}));
    // A completed task far in the past stays not overdue however old it is.
    QVERIFY(!planner.isOverdue({{"day", QStringLiteral("2000-01-31")}, {"done", true}}));
}

void Dates::openTaskIdsBeforeCountsWeekCarryExactly()
{
    const auto path = directory.filePath("weekcarry-count.sqlite3");
    Planner planner(path);
    QVERIFY(planner.ready());
    const auto weekStart = planner.weekStart(planner.today());

    // Three open tasks before the week begins — last week's carry.
    QStringList carried;
    for (int back = 1; back <= 3; ++back) {
        QVERIFY(planner.saveTask(0, {{"title", QStringLiteral("Carry %1").arg(back)},
                                     {"day", planner.shiftDay(weekStart, -back)}}));
        carried << QString::number(findRow(planner.tasks(), "title", QStringLiteral("Carry %1").arg(back)).value("id").toInt());
    }
    // None of these may join the count: done before the week start, a task ON
    // the boundary day itself (strict "<"), today, the future, an undated Inbox
    // item, and an open live-series occurrence from last week.
    QVERIFY(planner.saveTask(0, {{"title", "Done old"}, {"day", planner.shiftDay(weekStart, -2)}}));
    const int doneOld = findRow(planner.tasks(), "title", "Done old").value("id").toInt();
    QVERIFY(execute(path, QStringLiteral("UPDATE tasks SET done=1 WHERE id=%1").arg(doneOld)));
    QVERIFY(planner.saveTask(0, {{"title", "On week start"}, {"day", weekStart}}));
    const int onWeekStart = findRow(planner.tasks(), "title", "On week start").value("id").toInt();
    QVERIFY(planner.saveTask(0, {{"title", "Today"}, {"day", planner.today()}}));
    QVERIFY(planner.saveTask(0, {{"title", "Future"}, {"day", planner.shiftDay(planner.today(), 9)}}));
    QVERIFY(planner.saveTask(0, {{"title", "Undated"}}));
    QVERIFY(planner.saveTask(0, {{"title", "Series last week"}, {"day", planner.shiftDay(weekStart, -1)},
                                 {"repeat", 7}, {"repeat_unit", QStringLiteral("week")}}));
    const int seriesOld = findRow(planner.tasks(), "title", "Series last week").value("id").toInt();

    const auto ids = planner.openTaskIdsBefore(weekStart);
    QStringList got;
    for (const auto &entry : ids)
        got << QString::number(entry.toInt());
    std::sort(got.begin(), got.end());
    std::sort(carried.begin(), carried.end());
    QCOMPARE(got, carried);

    // A soft-deleted carry drops out of the count immediately.
    QVERIFY(planner.saveTask(0, {{"title", "Deleted carry"}, {"day", planner.shiftDay(weekStart, -1)}}));
    const int deletedCarry = findRow(planner.tasks(), "title", "Deleted carry").value("id").toInt();
    QVERIFY(execute(path, QStringLiteral("UPDATE tasks SET deleted=1 WHERE id=%1").arg(deletedCarry)));
    QCOMPARE(planner.openTaskIdsBefore(weekStart).size(), 3);
    // Sanity on the fixtures the exclusions above depend on.
    QVERIFY(!findRow(planner.tasks(), "id", onWeekStart).isEmpty());
    QVERIFY(!findRow(planner.tasks(), "id", seriesOld).isEmpty());
}

void Dates::openTaskIdsBeforeRejectsInvalidDay()
{
    Planner planner(directory.filePath("weekcarry-invalid.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.saveTask(0, {{"title", "Long past"}, {"day", QStringLiteral("2001-05-06")}}));

    // Error path: a malformed or empty boundary is a silent empty result, never
    // a full-table scan and never an exception.
    QVERIFY(planner.openTaskIdsBefore(QStringLiteral("not-a-date")).isEmpty());
    QVERIFY(planner.openTaskIdsBefore(QString()).isEmpty());
    QVERIFY(planner.openTaskIdsBefore(QStringLiteral("2001-13-99")).isEmpty());
}

void Dates::seriesOccurrencesAreNeverOverdue()
{
    const auto path = directory.filePath("overdue-series.sqlite3");
    Planner planner(path);
    QVERIFY(planner.ready());
    const auto yesterday = planner.shiftDay(planner.today(), -1);

    // An open occurrence row of a live series sitting in the past: exactly what
    // the Home filter already hides — the badge must stay off it too.
    QVERIFY(execute(path, QStringLiteral(
        "INSERT INTO tasks(id,title,notes,day,estimate,priority,repeat,repeat_anchor,repeat_index) "
        "VALUES (901,'Missed standup','','%1',0,0,1,'%1',3)").arg(yesterday)));
    auto occurrence = findRow(planner.tasks(), "id", 901);
    QVERIFY(!occurrence.isEmpty());
    QVERIFY(!planner.isOverdue(occurrence));
    for (const auto &id : planner.openTaskIdsBefore(planner.today()))
        QVERIFY(id.toInt() != 901);

    // Detaching the same row from its series (repeat back to 0, as editing an
    // occurrence into a one-off does) makes it a normal task with the badge.
    QVERIFY(execute(path, "UPDATE tasks SET repeat=0 WHERE id=901"));
    occurrence = findRow(planner.tasks(), "id", 901);
    QVERIFY(planner.isOverdue(occurrence));
    const auto detached = planner.openTaskIdsBefore(planner.today());
    QCOMPARE(detached.size(), 1);
    QCOMPARE(detached.first().toInt(), 901);
}

void Dates::moveToTodayClearsOverdueAndUndoRestoresExactDay()
{
    Planner planner(directory.filePath("movetotoday.sqlite3"));
    QVERIFY(planner.ready());
    const auto yesterday = planner.shiftDay(planner.today(), -1);
    QVERIFY(planner.saveTask(0, {{"title", "Carry"}, {"day", yesterday}}));
    const int id = findRow(planner.tasks(), "title", "Carry").value("id").toInt();
    QVERIFY(planner.isOverdue(findRow(planner.tasks(), "id", id)));

    // The direct action is ONE moveTask call onto planner.today.
    QVERIFY(planner.moveTask(id, planner.today()));
    const auto moved = findRow(planner.tasks(), "id", id);
    QCOMPARE(moved.value("day").toString(), planner.today());
    QVERIFY(!moved.value("done").toBool()); // today is not the past: it stays open
    QVERIFY(!planner.isOverdue(moved));

    // One undo entry restores exactly the old day — and nothing else waits.
    QVERIFY(planner.undo());
    QVERIFY(!planner.canUndo());
    const auto back = findRow(planner.tasks(), "id", id);
    QCOMPARE(back.value("day").toString(), yesterday);
    QVERIFY(!back.value("done").toBool());
    QVERIFY(planner.isOverdue(back));
}

void Dates::weekCarryBatchesMoveAllWithOneUndoEach()
{
    const auto path = directory.filePath("weekcarry-batch.sqlite3");
    Planner planner(path);
    QVERIFY(planner.ready());
    QVERIFY(!planner.canUndo());
    const auto weekStart = planner.weekStart(planner.today());

    QVariantList carried;
    QStringList days;
    for (int back = 1; back <= 3; ++back) {
        const auto title = QStringLiteral("Old %1").arg(back);
        const auto day = planner.shiftDay(weekStart, -back);
        QVERIFY(planner.saveTask(0, {{"title", title}, {"day", day}}));
        carried << findRow(planner.tasks(), "title", title).value("id");
        days << day;
    }

    // "Alle nach heute": every named task lands on planner.today in one action.
    QVERIFY(planner.bulkMoveToDay(carried, planner.today()));
    for (const auto &id : carried) {
        const auto row = findRow(planner.tasks(), "id", id);
        QCOMPARE(row.value("day").toString(), planner.today());
        QVERIFY(!row.value("done").toBool());
        QVERIFY(!planner.isOverdue(row));
    }
    QCOMPARE(planner.undoLabel(), QStringLiteral("3 tasks moved to %1")
                                        .arg(QLocale().toString(QDate::fromString(planner.today(), Qt::ISODate), "MMM d")));
    // Exactly ONE undo entry: one undo restores all three exact prior days, and
    // the stack is empty again.
    QVERIFY(planner.undo());
    QVERIFY(!planner.canUndo());
    for (int index = 0; index < carried.size(); ++index) {
        const auto row = findRow(planner.tasks(), "id", carried.at(index));
        QCOMPARE(row.value("day").toString(), days.at(index));
        QVERIFY(planner.isOverdue(row));
    }

    // "In die Inbox": the same ids, day cleared — still one undo entry.
    const auto again = planner.openTaskIdsBefore(weekStart);
    QCOMPARE(again.size(), 3);
    QVERIFY(planner.bulkMoveToDay(again, QString()));
    for (const auto &id : carried) {
        const auto row = findRow(planner.tasks(), "id", id);
        QVERIFY2(row.value("day").isNull(), "the Inbox move clears the day");
        QVERIFY(!planner.isOverdue(row)); // undated is never overdue
    }
    QVERIFY(planner.undo());
    QVERIFY(!planner.canUndo());
    for (int index = 0; index < carried.size(); ++index)
        QCOMPARE(findRow(planner.tasks(), "id", carried.at(index)).value("day").toString(), days.at(index));
}

#include "dates.moc"
