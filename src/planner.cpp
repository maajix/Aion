#include "planner.h"

#include "appdata.h"
#include "folderopener.h"

#include <QColor>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <algorithm>
#include <QDateTime>
#include <QLocale>
#include <QQuickTextDocument>
#include <QSqlError>
#include <QSqlQuery>
#include <QSqlRecord>
#include <QTextBlock>
#include <QTextBoundaryFinder>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextListFormat>
#include <QTimer>
#include <QUuid>

#if !defined(Q_OS_WIN)
#include <sys/stat.h>
#endif

namespace {
// The schema this build migrates to; also stamped into every backup name.
constexpr int kSchemaVersion = 10;

// Focus interval defaults (issue #74). QML reads them through
// focusIntervalSettings(), so no minute value is written into the interface,
// and the two sync_meta keys are the only storage the feature needs.
constexpr int kFocusWorkMinutes = 25;
constexpr int kFocusShortBreakMinutes = 5;
constexpr int kFocusLongBreakMinutes = 15;
constexpr int kFocusLongBreakEvery = 4;
constexpr char kFocusIntervalState[] = "focus_interval_state";
constexpr char kFocusIntervalSettings[] = "focus_interval_settings";

// planner-YYYY-MM-DD_HHMM-v<version>.sqlite3, with an optional collision suffix.
const QRegularExpression &backupNameRegex()
{
    static const QRegularExpression pattern(
        QStringLiteral("^planner-\\d{4}-\\d{2}-\\d{2}_\\d{4}-v(\\d+)(-\\d+)?\\.sqlite3$"));
    return pattern;
}

bool validBackupId(const QString &id) { return backupNameRegex().match(id).hasMatch(); }

QString escapeSqlPath(const QString &path)
{
    auto escaped = path;
    escaped.replace("'", "''");
    return escaped;
}

#if !defined(Q_OS_WIN)
// Tightens the process umask to owner-only while backup files and folders are
// created, so they are 600/700 from the first instance regardless of the
// shell's umask (security checklist B, issue #5). Restores on scope exit.
class BackupUmask
{
public:
    BackupUmask() : previous(::umask(0077)) {}
    ~BackupUmask() { ::umask(previous); }
    BackupUmask(const BackupUmask &) = delete;
    BackupUmask &operator=(const BackupUmask &) = delete;

private:
    const mode_t previous;
};
#endif

bool validClock(const QString &clock)
{
    return QTime::fromString(clock, "HH:mm").toString("HH:mm") == clock;
}

// The first wall-clock minute at or after `minute` that actually exists on `date` in `zone`.
// Outside a DST gap this is the identity; inside a spring-forward gap it walks forward onto
// the gap's edge, so a snapped drag target can never name a time that never existed (#68).
int existingMinuteOnDay(const QDate &date, int minute, const QTimeZone &zone)
{
    for (int candidate = qBound(0, minute, 1439); candidate < 1440; ++candidate) {
        const QTime time(candidate / 60, candidate % 60);
        const auto when = QDateTime(date, time, zone);
        if (when.isValid() && when.time() == time)
            return candidate;
    }
    return qBound(0, minute, 1439); // unreachable: every real zone's gap ends before midnight
}

bool validRepeatSchedule(const QJsonObject &schedule, const QString &unit)
{
    if (!schedule.value("0").isObject() || schedule.value("0").toObject().size() != 2)
        return false;
    for (auto day = schedule.begin(); day != schedule.end(); ++day) {
        if (day.key() != "0" && (!unit.startsWith("week:") || day.key().size() != 1
                               || !unit.mid(5).contains(day.key())))
            return false;
        const auto timing = day.value().toObject();
        if (timing.isEmpty())
            return false;
        for (auto field = timing.begin(); field != timing.end(); ++field) {
            if (field.key() == "clock" && field.value().isString() && validClock(field.value().toString()))
                continue;
            if (field.key() == "estimate" && field.value().toInt(-1) >= 0 && field.value().toInt() <= 1440)
                continue;
            return false;
        }
    }
    return true;
}

QPair<QVariant, QVariant> occurrenceTiming(const QJsonObject &schedule, const QDate &date)
{
    const auto defaults = schedule.value("0").toObject().toVariantMap();
    const auto weekday = schedule.value(QString::number(date.dayOfWeek())).toObject().toVariantMap();
    return {weekday.value("clock", defaults.value("clock")), weekday.value("estimate", defaults.value("estimate"))};
}

QDate occurrenceDate(const QVariantMap &rule, int index)
{
    const auto anchor = QDate::fromString(rule.value("repeat_anchor").toString(), Qt::ISODate);
    const auto unit = rule.value("repeat_unit").toString();
    const int offset = (index - 1) * rule.value("repeat").toInt();
    if (unit.startsWith("week:")) {
        QList<int> days;
        for (const auto ch : unit.mid(5))
            if (ch >= '1' && ch <= '7' && !days.contains(ch.digitValue()))
                days.append(ch.digitValue());
        std::sort(days.begin(), days.end());
        if (days.isEmpty() || !anchor.isValid())
            return anchor.addDays(offset * 7);
        const auto monday = anchor.addDays(1 - anchor.dayOfWeek());
        QList<QDate> first;
        for (const int d : days)
            if (monday.addDays(d - 1) >= anchor)
                first.append(monday.addDays(d - 1));
        if (index <= first.size())
            return first.at(index - 1);
        const int j = index - first.size() - 1;
        const int step = rule.value("repeat").toInt();
        return monday.addDays(7 * step * (1 + j / days.size()) + days.at(j % days.size()) - 1);
    }
    if (unit == "week") return anchor.addDays(offset * 7);
    if (unit.startsWith("month:") && anchor.isValid()) {
        const auto base = anchor.addMonths(offset).addDays(1 - anchor.addMonths(offset).day());
        QDate date;
        if (unit == "month:last") {
            date = base.addDays(base.daysInMonth() - 1);
        } else {
            const auto parts = unit.split(':');
            const int weekday = parts.value(2).toInt();
            const int shift = (weekday - base.dayOfWeek() + 7) % 7;
            int day = 1 + shift + (parts.value(1) == "L" ? 28 : 7 * (parts.value(1).toInt() - 1));
            while (day > base.daysInMonth())
                day -= 7;
            date = base.addDays(day - 1);
        }
        return index == 1 && date < anchor ? anchor : date;
    }
    if (unit == "month") return anchor.addMonths(offset);
    if (unit == "year") return anchor.addYears(offset);
    return anchor.addDays(offset);
}

bool occurrenceAllowed(const QVariantMap &rule, const QDate &date, int index)
{
    const auto until = rule.value("repeat_until").toString();
    const auto limit = rule.value("repeat_limit").toInt();
    return date.isValid() && (!limit || index <= limit)
        && (until.isEmpty() || date.toString(Qt::ISODate) <= until);
}

QPair<QDate, int> nextOccurrence(const QVariantMap &rule, const QDate &earliest)
{
    int index = rule.value("repeat_index").toInt() + 1;
    auto date = occurrenceDate(rule, index);
    if (date.isValid() && date < earliest) {
        int last = index + static_cast<int>(date.daysTo(earliest));
        while (index < last) {
            const int middle = index + (last - index) / 2;
            if (occurrenceDate(rule, middle) < earliest) index = middle + 1;
            else last = middle;
        }
        date = occurrenceDate(rule, index);
    }
    return {date, index};
}

QSqlQuery query(const QSqlDatabase &db, const QString &sql, const QVariantList &values)
{
    QSqlQuery result(db);
    result.prepare(sql);
    for (const auto &value : values)
        result.addBindValue(value);
    result.exec();
    return result;
}
}

Planner::Planner(const QString &path)
    : db(QSqlDatabase::addDatabase("QSQLITE", QUuid::createUuid().toString())), databasePath(path)
{
    const bool fileExisted = QFileInfo::exists(path);
    db.setDatabaseName(path);
    db.setConnectOptions("QSQLITE_BUSY_TIMEOUT=5000");
    if (!db.open()) {
        fail(db.lastError().text());
        return;
    }
    const int version = rows("PRAGMA user_version").value(0).toMap().value("user_version").toInt();
    // An upgrade would rewrite the schema, so guarantee a snapshot of the
    // old state first. A brand-new or still-empty database has nothing to
    // protect and is skipped. VACUUM INTO cannot run inside a transaction,
    // hence this happens before BEGIN IMMEDIATE.
    const bool hasSchema = !rows("SELECT name FROM sqlite_master WHERE type='table' AND name IN ('tasks','goals')").isEmpty();
    QString preBackupError;
    if (fileExisted && hasSchema && version < kSchemaVersion
        && !createBackup("pre-migration", nullptr, &preBackupError)) {
        fail(tr("Could not back up before updating the database: %1").arg(preBackupError));
        return;
    }
    if (!write("PRAGMA foreign_keys = ON") || !write("BEGIN IMMEDIATE"))
        return;
    const bool schemaReady =
        write("CREATE TABLE IF NOT EXISTS goals (id INTEGER PRIMARY KEY, title TEXT NOT NULL, "
              "notes TEXT NOT NULL DEFAULT '', archived INTEGER NOT NULL DEFAULT 0)") &&
        write("CREATE TABLE IF NOT EXISTS tasks (id INTEGER PRIMARY KEY, title TEXT NOT NULL, "
              "notes TEXT NOT NULL, goal INTEGER REFERENCES goals(id), day TEXT, clock TEXT, "
              "estimate INTEGER NOT NULL, priority INTEGER NOT NULL, repeat INTEGER NOT NULL, "
              "done INTEGER NOT NULL DEFAULT 0, deleted INTEGER NOT NULL DEFAULT 0, "
              "previous INTEGER UNIQUE REFERENCES tasks(id))") &&
        write("CREATE TABLE IF NOT EXISTS sessions (id INTEGER PRIMARY KEY, task INTEGER NOT NULL "
              "REFERENCES tasks(id), goal INTEGER REFERENCES goals(id), started INTEGER NOT NULL, "
              "ended INTEGER, CHECK(ended IS NULL OR ended >= started))") &&
        write("CREATE TABLE IF NOT EXISTS focus_state (singleton INTEGER PRIMARY KEY CHECK(singleton=1), "
              "task INTEGER REFERENCES tasks(id))") &&
        write("CREATE TABLE IF NOT EXISTS color_tags (color TEXT PRIMARY KEY, name TEXT NOT NULL)") &&
        write("CREATE UNIQUE INDEX IF NOT EXISTS one_focus ON sessions ((1)) WHERE ended IS NULL");
    const bool layoutReady = schemaReady && (version >= 1 ||
        (write("ALTER TABLE tasks ADD COLUMN rank INTEGER NOT NULL DEFAULT 0") &&
         write("ALTER TABLE goals ADD COLUMN color TEXT NOT NULL DEFAULT '#80aaff'") &&
         write("PRAGMA user_version = 1")));
    const bool repeatReady = layoutReady && (version >= 2 ||
        (write("ALTER TABLE tasks ADD COLUMN repeat_unit TEXT NOT NULL DEFAULT 'day'") &&
         write("ALTER TABLE tasks ADD COLUMN repeat_until TEXT") &&
         write("ALTER TABLE tasks ADD COLUMN repeat_limit INTEGER NOT NULL DEFAULT 0") &&
         write("ALTER TABLE tasks ADD COLUMN repeat_index INTEGER NOT NULL DEFAULT 1") &&
         write("ALTER TABLE tasks ADD COLUMN repeat_anchor TEXT") &&
         write("ALTER TABLE tasks ADD COLUMN repeat_pin INTEGER NOT NULL DEFAULT 0") &&
         write("UPDATE tasks SET repeat=1, repeat_unit='week' WHERE repeat=7") &&
         write("UPDATE tasks SET repeat_anchor=day WHERE repeat>0") &&
         write("PRAGMA user_version = 2")));
    const bool iconReady = repeatReady && (version >= 3 ||
        (write("ALTER TABLE goals ADD COLUMN icon TEXT NOT NULL DEFAULT ''") &&
         write("PRAGMA user_version = 3")));
    const bool rankReady = iconReady && (version >= 4 ||
        (write("ALTER TABLE goals ADD COLUMN rank INTEGER NOT NULL DEFAULT 0") &&
         write("UPDATE goals SET rank=id") &&
         write("PRAGMA user_version = 4")));
    const bool completionReady = rankReady && (version >= 5 ||
        (write("ALTER TABLE tasks ADD COLUMN completed_at INTEGER") &&
         write("PRAGMA user_version = 5")));
    const bool scheduleReady = completionReady && (version >= 6 ||
        (write("ALTER TABLE tasks ADD COLUMN repeat_schedule TEXT NOT NULL DEFAULT ''") &&
         write("PRAGMA user_version = 6")));
    // Issue #34 (sync phase 1): HLC stamps, an explicit per-table id counter and a
    // tombstone ledger, so the follow-up sync never touches this schema again.
    const auto migrationMs = QDateTime::currentMSecsSinceEpoch();
    const bool hlcReady = scheduleReady && (version >= 7 ||
        (write("ALTER TABLE tasks ADD COLUMN updated_at INTEGER") &&
         write("ALTER TABLE goals ADD COLUMN updated_at INTEGER") &&
         write("ALTER TABLE sessions ADD COLUMN updated_at INTEGER") &&
         // Fractional order key replacing the dense per-day rank rewrites; seeded
         // from rank so the visible task order does not move on upgrade.
         write("ALTER TABLE tasks ADD COLUMN sort_key REAL NOT NULL DEFAULT 0") &&
         write("UPDATE tasks SET sort_key=CAST(rank AS REAL)") &&
         write("CREATE TABLE IF NOT EXISTS sync_meta (key TEXT PRIMARY KEY, value TEXT NOT NULL)") &&
         write("CREATE TABLE IF NOT EXISTS tombstones (tbl TEXT NOT NULL, id TEXT NOT NULL, "
               "deleted_hlc INTEGER NOT NULL, PRIMARY KEY (tbl, id))") &&
         // Every existing row carries the migration instant as its HLC.
         write(QStringLiteral("UPDATE tasks SET updated_at=%1").arg(migrationMs)) &&
         write(QStringLiteral("UPDATE goals SET updated_at=%1").arg(migrationMs)) &&
         write(QStringLiteral("UPDATE sessions SET updated_at=%1").arg(migrationMs)) &&
         // Per-table id counters start above the highest row already present; the
         // HLC seed keeps stamps monotonic across a restart.
         write("INSERT OR IGNORE INTO sync_meta(key,value) "
               "SELECT 'next_id:tasks', CAST(COALESCE(MAX(id),0)+1 AS TEXT) FROM tasks") &&
         write("INSERT OR IGNORE INTO sync_meta(key,value) "
               "SELECT 'next_id:goals', CAST(COALESCE(MAX(id),0)+1 AS TEXT) FROM goals") &&
         write("INSERT OR IGNORE INTO sync_meta(key,value) "
               "SELECT 'next_id:sessions', CAST(COALESCE(MAX(id),0)+1 AS TEXT) FROM sessions") &&
         write(QStringLiteral("INSERT OR IGNORE INTO sync_meta(key,value) VALUES ('hlc','%1')").arg(migrationMs)) &&
         write("PRAGMA user_version = 7")));
    // Issue #35 phase 2 (M3): colour tags join the sync path. Without a stamp,
    // a rename could never be told apart from an untouched tag by sync. The
    // ALTER is guarded: a database that already carries the column (a rewind
    // test, or an app downgrade followed by an upgrade) must not fail open.
    bool tagStamped = false;
    for (const QVariant &column : rows("PRAGMA table_info(color_tags)")) {
        if (column.toMap().value("name").toString() == QLatin1String("updated_at")) {
            tagStamped = true;
            break;
        }
    }
    // Version 8 is the colour-tag stamp above. Its target version stays a literal
    // so the step below can build on it: a database that arrives here at 7 or
    // lower always passes through 8 before moving on.
    const bool tagReady = hlcReady && (version >= 8 ||
        ((tagStamped || write("ALTER TABLE color_tags ADD COLUMN updated_at INTEGER")) &&
         write(QStringLiteral("UPDATE color_tags SET updated_at=%1 WHERE updated_at IS NULL").arg(migrationMs)) &&
         write("PRAGMA user_version = 8")));
    // Issue #88: notification de-duplication. One row per kind and task, so a
    // start reminder or a focus report can never be sent twice for the same
    // event; `day` lets the service forget yesterday's start reminders while a
    // focus run keeps its claim until the next phase re-arms it. Version 9 is
    // that table — its target version stays a literal so the step below can
    // build on it: a database arriving here at 8 or lower always passes
    // through 9 before moving on.
    const bool notifiedReady = tagReady && (version >= 9 ||
        (write("CREATE TABLE IF NOT EXISTS notified (kind TEXT NOT NULL, task INTEGER NOT NULL, "
               "day TEXT NOT NULL, PRIMARY KEY (kind, task))") &&
         write("PRAGMA user_version = 9")));
    // Issue #90: subtasks — one level of parent/child rows. `parent` is a plain
    // self-reference; NULL means top-level, so no backfill is needed and every
    // pre-existing row keeps its meaning. The named index keeps child lookups
    // and cascade deletes cheap as the task table grows. The ALTER is guarded like
    // the colour-tag stamp above: a rewind or a downgrade-then-upgrade may leave
    // the column in place while user_version sits lower.
    bool parentStamped = false;
    for (const QVariant &column : rows("PRAGMA table_info(tasks)")) {
        if (column.toMap().value("name").toString() == QLatin1String("parent")) {
            parentStamped = true;
            break;
        }
    }
    const bool parentReady = notifiedReady && (version >= kSchemaVersion ||
        ((parentStamped || write("ALTER TABLE tasks ADD COLUMN parent INTEGER REFERENCES tasks(id)")) &&
         write("CREATE INDEX IF NOT EXISTS task_parent ON tasks(parent)") &&
         write("PRAGMA user_version = 10")));
    initialized = finish(parentReady);
    if (initialized)
        lastHlc = rows("SELECT value AS v FROM sync_meta WHERE key='hlc'").value(0).toMap().value("v").toLongLong();
    if (initialized) // first start of a day: back up when the newest snapshot aged out
        QTimer::singleShot(0, this, [this] { ensureDailyBackup(); });

    // Issues #5 and #81: no other local account may read task, goal or focus
    // data. Tighten the whole data directory on every open — now that this
    // connection has written for the first time, SQLite's -wal/-shm sidecars
    // exist too, so a one-time wrong umask never persists. A stray file that
    // cannot be made private is reported, but must never cost access to the
    // data itself.
    QStringList unfixable;
    if (!hardenAppData(QFileInfo(databasePath).absolutePath(), &unfixable)) {
        for (const QString &path : unfixable)
            qWarning("Aion could not tighten the permissions of %s", qPrintable(path));
    }

    auto *clock = new QTimer(this);
    connect(clock, &QTimer::timeout, this, &Planner::checkDayRollover);
    // The interval engine reads absolute target timestamps, so reusing this
    // clock costs nothing and keeps late wake-ups honest (issue #74).
    connect(clock, &QTimer::timeout, this, &Planner::checkFocusInterval);
    clock->start(1000);
}

Planner::~Planner()
{
    const auto name = db.connectionName();
    db = {};
    QSqlDatabase::removeDatabase(name);
}

bool Planner::write(const QString &sql, const QVariantList &values)
{
    const auto result = query(db, sql, values);
    return result.isActive() || fail(result.lastError().text());
}

QVariantList Planner::rows(const QString &sql, const QVariantList &values) const
{
    auto result = query(db, sql, values);
    const auto record = result.record();
    QVariantList items;
    while (result.next()) {
        QVariantMap item;
        for (int i = 0; i < record.count(); ++i)
            item.insert(record.fieldName(i), result.value(i));
        items.append(item);
    }
    return items;
}

bool Planner::fail(const QString &message)
{
    lastError = message;
    emit errorChanged();
    return false;
}

void Planner::clearError()
{
    if (lastError.isEmpty())
        return;
    lastError.clear();
    emit errorChanged();
}

bool Planner::finish(bool success)
{
    if (!success || !write("COMMIT")) {
        query(db, "ROLLBACK", {});
        return false;
    }
    clearError();
    emit changed();
    return true;
}

bool Planner::change(const QString &sql, const QVariantList &values)
{
    if (!write(sql, values))
        return false;
    clearError();
    emit changed();
    return true;
}

// Hybrid logical clock (issue #34): wall clock as long as it advances, strictly
// past the last seen stamp when it does not — so stamps stay unique and ordered
// even for writes inside the same millisecond or after a peer pushed a future one.
qint64 Planner::bumpHlc()
{
    lastHlc = qMax(QDateTime::currentMSecsSinceEpoch(), lastHlc + 1);
    write("INSERT INTO sync_meta(key,value) VALUES ('hlc',?) "
          "ON CONFLICT(key) DO UPDATE SET value=excluded.value", {QString::number(lastHlc)});
    return lastHlc;
}

// Explicit id from the per-table counter (issue #34): SQLite's rowid may not hand
// out ids anymore, because rows of other devices make max(rowid)+1 drift into
// their range. The counter starts at 1 on a fresh database, exactly where the
// old implicit rowids started, so single-device behaviour is unchanged.
int Planner::allocateId(const QString &table)
{
    const auto key = QStringLiteral("next_id:%1").arg(table);
    // Defensive against rows that arrived without going through the counter (raw
    // imports, or — once devices sync — foreign ids): never hand out an id that is
    // already taken on this device. All callers run inside a transaction or a single
    // autocommitted statement, so no other writer can slip in between the reads.
    const qint64 id = std::max<qint64>({rows(QStringLiteral("SELECT value AS v FROM sync_meta WHERE key=?"), {key})
                                       .value(0).toMap().value("v").toLongLong(),
                                    rows(QStringLiteral("SELECT COALESCE(MAX(id),0)+1 AS v FROM %1").arg(table))
                                        .value(0).toMap().value("v").toLongLong(),
                                    1LL});
    write("INSERT INTO sync_meta(key,value) VALUES (?,?) ON CONFLICT(key) DO UPDATE SET value=excluded.value",
          {key, QString::number(id + 1)});
    return static_cast<int>(id);
}

// Records a hard delete of a synchronised row so a future sync can see "deleted
// at HLC x" after the row itself is gone (issue #34).
bool Planner::tombstone(const QString &table, const QVariant &id, qint64 hlc)
{
    return write("INSERT INTO tombstones(tbl,id,deleted_hlc) VALUES (?,?,?) "
                 "ON CONFLICT(tbl,id) DO UPDATE SET deleted_hlc=excluded.deleted_hlc",
                 {table, id.toString(), hlc});
}

QVariantList Planner::tasks() const
{
    auto tasks = rows("WITH RECURSIVE series(id,root) AS (SELECT id,id FROM tasks WHERE previous IS NULL "
                "UNION ALL SELECT t.id,s.root FROM tasks t JOIN series s ON t.previous=s.id) "
                "SELECT t.*, series.root AS seriesId, g.title AS goalTitle, g.color AS goalColor, "
                "COALESCE((SELECT SUM(ended - started) FROM sessions WHERE task = t.id), 0) AS seconds "
                "FROM tasks t LEFT JOIN series ON series.id=t.id LEFT JOIN goals g ON g.id = t.goal WHERE t.deleted = 0 "
                "ORDER BY t.done, t.day, t.repeat_pin, t.sort_key, t.clock IS NULL, t.clock, t.priority DESC, t.id");
    for (auto &entry : tasks) {
        auto task = entry.toMap();
        const int next = task.value("repeat_index").toInt() + 1;
        task.insert("hasNextOccurrence", task.value("repeat").toInt() > 0 &&
                    occurrenceAllowed(task, occurrenceDate(task, next), next));
        entry = task;
    }
    return tasks;
}

QVariantList Planner::goals() const
{
    const auto monday = currentDay.addDays(1 - currentDay.dayOfWeek());
    const auto from = monday.startOfDay(displayZone).toSecsSinceEpoch();
    const auto to = monday.addDays(7).startOfDay(displayZone).toSecsSinceEpoch();
    auto goals = rows("WITH spans AS (SELECT goal,started,COALESCE(ended,?) AS ended FROM sessions) "
                "SELECT g.*, COALESCE(SUM(MAX(0,s.ended-s.started)),0) AS seconds, "
                "COALESCE(SUM(MAX(0,MIN(s.ended,?)-MAX(s.started,?))),0) AS weekSeconds FROM goals g "
                "LEFT JOIN spans s ON s.goal=g.id GROUP BY g.id ORDER BY g.archived,g.rank,g.id",
                {QDateTime::currentSecsSinceEpoch(), to, from});
    for (auto &item : goals) {
        auto goal = item.toMap();
        QTextDocument doc;
        doc.setHtml(noteHtml(goal.value("notes").toString()));
        goal.insert("noteSummary", doc.toPlainText().simplified());
        item = goal;
    }
    return goals;
}

QVariantMap Planner::active() const
{
    return rows("SELECT s.id AS sessionId, s.started, s.task, t.title, g.title AS goalTitle FROM sessions s "
                "JOIN tasks t ON t.id = s.task LEFT JOIN goals g ON g.id = s.goal "
                "WHERE s.ended IS NULL").value(0).toMap();
}

int Planner::focusTask() const
{
    return rows("SELECT t.id FROM focus_state f JOIN tasks t ON t.id = f.task "
                "WHERE t.done=0 AND t.deleted=0").value(0).toMap().value("id").toInt();
}

QVariantMap Planner::exportData() const
{
    return {{"version", 1}, {"goals", rows("SELECT * FROM goals ORDER BY id")},
            {"tasks", rows("SELECT * FROM tasks ORDER BY id")},
            {"sessions", rows("SELECT * FROM sessions ORDER BY id")}};
}

QString Planner::shiftDay(const QString &day, int offset) const
{
    return QDate::fromString(day, Qt::ISODate).addDays(offset).toString(Qt::ISODate);
}

bool Planner::hasPastTime(int taskId, int scope) const
{
    const auto cutoff = currentDay.addDays(1 - currentDay.dayOfWeek()).startOfDay(displayZone).toSecsSinceEpoch();
    for (const auto &task : scopedTasks(taskId, scope)) {
        if (!rows("SELECT 1 FROM sessions WHERE task=? AND started<? LIMIT 1",
                  {task.toMap().value("id"), cutoff}).isEmpty())
            return true;
    }
    return false;
}

QString Planner::weekStart(const QString &day) const
{
    const auto date = QDate::fromString(day, Qt::ISODate);
    return date.addDays(1 - date.dayOfWeek()).toString(Qt::ISODate);
}

QStringList Planner::timeZones() const
{
    QStringList zones;
    for (const auto &id : QTimeZone::availableTimeZoneIds())
        zones.append(QString::fromUtf8(id));
    return zones;
}

bool Planner::setDisplayTimeZone(const QString &zone)
{
    const QTimeZone next = zone.isEmpty() ? QTimeZone::systemTimeZone() : QTimeZone(zone.toUtf8());
    if (!next.isValid())
        return fail(tr("Choose a valid display timezone."));
    if (next == displayZone)
        return true;
    displayZone = next;
    const auto day = QDateTime::currentDateTimeUtc().toTimeZone(displayZone).date();
    const bool dayMoved = day != currentDay;
    currentDay = day;
    emit timeZoneChanged();
    if (dayMoved)
        emit dayChanged();
    emit changed();
    return true;
}

int Planner::localMinute(qint64 seconds) const
{
    return QDateTime::fromSecsSinceEpoch(seconds, displayZone).time().msecsSinceStartOfDay() / 60000;
}

QString Planner::dayLabel(const QString &day, const QString &format) const
{
    return QLocale().toString(QDate::fromString(day, Qt::ISODate), format);
}

QVariantList Planner::review(const QString &week) const
{
    const auto day = QDate::fromString(week, Qt::ISODate);
    if (!day.isValid())
        return {};
    const auto from = day.startOfDay(displayZone).toSecsSinceEpoch();
    const auto to = day.addDays(7).startOfDay(displayZone).toSecsSinceEpoch();
    return rows("WITH spans AS (SELECT goal, started, COALESCE(ended, ?) AS ended FROM sessions) "
                "SELECT COALESCE(g.title, '') AS title, s.goal, g.color, "
                "SUM(MIN(s.ended, ?) - MAX(s.started, ?)) AS seconds "
                "FROM spans s LEFT JOIN goals g ON g.id = s.goal "
                "WHERE s.ended > s.started AND s.ended > ? AND s.started < ? "
                "GROUP BY s.goal ORDER BY seconds DESC",
                {QDateTime::currentSecsSinceEpoch(), to, from, from, to});
}

QVariantList Planner::timeEntries(const QString &day) const
{
    const auto date = QDate::fromString(day, Qt::ISODate);
    if (!date.isValid())
        return {};
    const auto from = date.startOfDay(displayZone).toSecsSinceEpoch();
    const auto to = date.addDays(1).startOfDay(displayZone).toSecsSinceEpoch();
    auto entries = rows("WITH spans AS (SELECT *, COALESCE(ended, ?) AS endTime FROM sessions) "
                        "SELECT s.id, s.task, s.started, s.ended, t.title, s.goal, g.title AS goalTitle, g.color AS goalColor, "
                        "MAX(s.started, ?) AS startTime, "
                        "MIN(s.endTime, ?) AS endTime FROM spans s JOIN tasks t ON t.id = s.task "
                        "LEFT JOIN goals g ON g.id = s.goal WHERE s.endTime > s.started "
                        "AND s.endTime > ? AND s.started < ? ORDER BY s.started",
                        {QDateTime::currentSecsSinceEpoch(), from, to, from, to});
    for (auto &entry : entries) {
        auto row = entry.toMap();
        const auto start = row.value("startTime").toLongLong();
        const auto end = row.value("endTime").toLongLong();
        const auto started = QDateTime::fromSecsSinceEpoch(row.value("started").toLongLong(), displayZone);
        const auto ended = row.value("ended").isNull() ? QDateTime() :
            QDateTime::fromSecsSinceEpoch(row.value("ended").toLongLong(), displayZone);
        const auto visibleStart = QDateTime::fromSecsSinceEpoch(start, displayZone).time();
        const auto visibleEnd = QDateTime::fromSecsSinceEpoch(end, displayZone).time();
        row.insert("startLabel", QLocale().toString(visibleStart, QLocale::ShortFormat));
        row.insert("startMinute", visibleStart.msecsSinceStartOfDay() / 60000.0);
        row.insert("endMinute", end == to ? 1440 : visibleEnd.msecsSinceStartOfDay() / 60000.0);
        row.insert("seconds", end - start);
        row.insert("entryDay", started.date().toString(Qt::ISODate));
        row.insert("entryClock", started.time().toString("HH:mm"));
        row.insert("entryEnd", ended.time().toString("HH:mm"));
        row.insert("endsNextDay", ended.isValid() && ended.date() > started.date());
        entry = row;
    }
    return entries;
}

QVariantList Planner::taskCompletions(const QString &firstDay, int days) const
{
    const auto first = QDate::fromString(firstDay, Qt::ISODate);
    const auto end = first.addDays(days);
    if (days < 1 || !first.isValid() || !end.isValid())
        return {};
    const auto from = first.startOfDay(displayZone).toSecsSinceEpoch();
    const auto to = end.startOfDay(displayZone).toSecsSinceEpoch();
    auto completions = rows("SELECT t.id AS taskId, t.title, t.day, t.completed_at, g.color AS goalColor "
                            "FROM tasks t LEFT JOIN goals g ON g.id=t.goal "
                            "WHERE t.done=1 AND t.deleted=0 AND "
                            "((t.completed_at>=? AND t.completed_at<?) OR "
                            "(t.completed_at IS NULL AND t.day>=? AND t.day<?)) "
                            "ORDER BY t.completed_at, t.id",
                            {from, to, firstDay, end.toString(Qt::ISODate)});
    for (auto &entry : completions) {
        auto row = entry.toMap();
        const auto timestamp = row.value("completed_at");
        if (timestamp.isNull())
            continue;
        const auto completed = QDateTime::fromSecsSinceEpoch(timestamp.toLongLong(), displayZone);
        row.insert("day", completed.date().toString(Qt::ISODate));
        row.insert("minute", completed.time().msecsSinceStartOfDay() / 60000.0);
        row.insert("timeLabel", QLocale().toString(completed.time(), QLocale::ShortFormat));
        entry = row;
    }
    return completions;
}

// Issue #27: every non-deleted dated task with a clock is a planned block from its start
// time to start plus estimate (30 minutes when no estimate is set). Read-only, so the
// calendar can draw it apart from measured sessions. Repeat series appear on their own
// because each occurrence is a real task row.
QVariantList Planner::scheduledBlocks(const QString &firstDay, int days) const
{
    const auto first = QDate::fromString(firstDay, Qt::ISODate);
    const auto end = first.addDays(days);
    if (days < 1 || !first.isValid() || !end.isValid())
        return {};
    const auto tasks = rows("SELECT t.id AS taskId, t.title, t.day, t.clock, t.estimate, t.done, t.repeat,"
                            "g.title AS goalTitle, g.color AS goalColor FROM tasks t LEFT JOIN goals g ON g.id=t.goal "
                            "WHERE t.deleted=0 AND t.clock IS NOT NULL AND t.day>=? AND t.day<? "
                            "ORDER BY t.day, t.clock, t.id",
                            {firstDay, end.toString(Qt::ISODate)});
    QVariantList blocks;
    for (const auto &item : tasks) {
        auto block = item.toMap();
        const auto date = QDate::fromString(block.value("day").toString(), Qt::ISODate);
        const auto clock = QTime::fromString(block.value("clock").toString(), "HH:mm");
        // Blocks sit on the display zone's wall clock, like time entries: a time that never
        // existed (the spring-forward gap) drops out instead of being guessed at.
        const auto from = QDateTime(date, clock, displayZone);
        if (!date.isValid() || !clock.isValid() || !from.isValid() || from.time() != clock)
            continue;
        const int minutes = block.value("estimate").toInt() > 0 ? block.value("estimate").toInt() : 30;
        const auto to = from.addSecs(60 * minutes);
        // The grid is a wall-clock axis, so the end is where the clock reads after that much
        // real time — 01:30 plus 90 minutes on a spring-forward day ends at 04:00. A block
        // running past midnight stops at the bottom of its column.
        const double startMinute = clock.msecsSinceStartOfDay() / 60000.0;
        const bool endsNextDay = to.date() > date;
        double endMinute = endsNextDay ? 1440.0 : to.time().msecsSinceStartOfDay() / 60000.0;
        // A block must never run backwards in a single-day column: at the fall-back hour the
        // repeated hour cannot be drawn twice, so it keeps its planned length instead.
        if (endMinute < startMinute)
            endMinute = qMin(1440.0, startMinute + minutes);
        block.insert("startMinute", startMinute);
        block.insert("endMinute", endMinute);
        // Issue #88: the same instant on the real timeline, so a reminder can ask
        // "has this start been reached" without repeating the zone arithmetic;
        // `endClock` is the wall clock the block runs to, for the message text.
        block.insert("startsAt", from.toSecsSinceEpoch());
        block.insert("endClock", to.time().toString("HH:mm"));
        // Issue #68: the calendar's drag guards — a recurring occurrence must not be moved in
        // v1 (dragging one materialised row would silently split its series), and neither may
        // a block running past midnight, mirroring the session rule `movable && !endsNextDay`.
        block.insert("endsNextDay", endsNextDay);
        blocks.append(block);
    }
    return blocks;
}

// Issue #27: checking off a scheduled task books the time it was planned for, so the goal's
// total reflects the intention that was carried out. It runs inside the caller's transaction
// and only when nothing else was logged for the task on its day — a real focus session or a
// saved entry always wins over the automatic booking.
void Planner::bookScheduledTime(const QVariantMap &task)
{
    bookedSessionId = 0;
    const auto date = QDate::fromString(task.value("day").toString(), Qt::ISODate);
    const auto clock = QTime::fromString(task.value("clock").toString(), "HH:mm");
    const auto from = QDateTime(date, clock, displayZone);
    if (!date.isValid() || !clock.isValid() || !from.isValid() || from.time() != clock)
        return;  // no clock, or a wall clock time that never existed on that day
    const int minutes = task.value("estimate").toInt() > 0 ? task.value("estimate").toInt() : 30;
    const qint64 start = from.toSecsSinceEpoch();
    const qint64 end = from.addSecs(60 * minutes).toSecsSinceEpoch();
    const qint64 dayStart = date.startOfDay(displayZone).toSecsSinceEpoch();
    const qint64 nextDay = date.addDays(1).startOfDay(displayZone).toSecsSinceEpoch();
    if (!rows("SELECT id FROM sessions WHERE task=? AND started<? AND COALESCE(ended,?)>?",
              {task.value("id"), nextDay, QDateTime::currentSecsSinceEpoch(), dayStart}).isEmpty())
        return;  // the day already holds a session for this task: nothing to add
    const int sessionId = allocateId("sessions");
    if (!write("INSERT INTO sessions(id,task,goal,started,ended,updated_at) VALUES (?,?,?,?,?,?)",
               {sessionId, task.value("id"), task.value("goal"), start, end, bumpHlc()}))
        return;
    bookedSessionId = sessionId;
}

// Undoing a check-off removes the booked session again, along with the repeat occurrence the
// same action materialised, and puts the task back on its old day at its old position.
void Planner::pushBookingUndo(int taskId)
{
    const int sessionId = bookedSessionId;
    const int occurrenceId = appendedOccurrenceId;
    const QVariant day = checkedTaskState.value("day");
    const QVariant rank = checkedTaskState.value("rank");
    const QVariant sortKey = checkedTaskState.value("sort_key");
    pushUndo(tr("Scheduled time booked"), [this, taskId, sessionId, occurrenceId, day, rank, sortKey] {
        if (!write("BEGIN IMMEDIATE"))
            return false;
        const auto hlc = bumpHlc();
        bool restored = tombstone("sessions", sessionId, hlc)
            && write("DELETE FROM sessions WHERE id=?", {sessionId})
            && write("UPDATE tasks SET done=0,completed_at=NULL,day=?,rank=?,sort_key=?,updated_at=? WHERE id=?",
                     {day, rank, sortKey, hlc, taskId});
        if (occurrenceId > 0)
            restored = write("UPDATE tasks SET deleted=1,updated_at=? WHERE id=?", {hlc, occurrenceId}) && restored;
        return finish(restored);
    });
}

QVariantList Planner::dailyGoalTime(const QString &week, int goalId) const
{
    const auto monday = QDate::fromString(week, Qt::ISODate);
    if (!monday.isValid())
        return {};
    QVariantList days;
    for (int index = 0; index < 7; ++index) {
        const auto date = monday.addDays(index);
        const auto start = date.startOfDay(displayZone).toSecsSinceEpoch();
        const auto end = date.addDays(1).startOfDay(displayZone).toSecsSinceEpoch();
        const auto matches = rows("WITH spans AS (SELECT started, COALESCE(ended, ?) AS ended "
                                  "FROM sessions WHERE goal IS NOT NULL AND (?=0 OR goal=?)) "
                                  "SELECT COALESCE(SUM(MIN(ended, ?) - MAX(started, ?)),0) AS seconds "
                                  "FROM spans WHERE ended > started AND ended > ? AND started < ?",
                                  {QDateTime::currentSecsSinceEpoch(), goalId, goalId, end, start, start, end});
        const auto now = QDateTime::currentSecsSinceEpoch();
        const auto overlap = rows("SELECT 1 FROM sessions a JOIN sessions b ON a.id<b.id "
                                  "AND a.started<COALESCE(b.ended,?) AND b.started<COALESCE(a.ended,?) "
                                  "WHERE a.started<? AND COALESCE(a.ended,?)>? AND b.started<? "
                                  "AND COALESCE(b.ended,?)>? LIMIT 1",
                                  {now, now, end, now, start, end, now, start});
        days.append(QVariantMap{{"day", date.toString(Qt::ISODate)},
                                {"seconds", matches.value(0).toMap().value("seconds")},
                                {"overlap", !overlap.isEmpty()}});
    }
    return days;
}

QVariantList Planner::loggedSessions(int taskId) const
{
    auto entries = rows("SELECT started, ended FROM sessions WHERE task=? AND ended IS NOT NULL "
                        "ORDER BY started DESC", {taskId});
    for (auto &entry : entries) {
        auto row = entry.toMap();
        const auto from = QDateTime::fromSecsSinceEpoch(row.value("started").toLongLong(), displayZone);
        const auto to = QDateTime::fromSecsSinceEpoch(row.value("ended").toLongLong(), displayZone);
        row.insert("day", QLocale().toString(from.date(), "MMM d, yyyy"));
        row.insert("label", from.time().toString("HH:mm:ss") + " – " + to.time().toString("HH:mm:ss"));
        entry = row;
    }
    return entries;
}

bool Planner::saveTask(int id, const QVariantMap &task)
{
    const auto title = task.value("title").toString().trimmed();
    const auto day = task.value("day").toString().trimmed();
    const auto clock = task.value("clock").toString().trimmed();
    const int estimate = task.value("estimate").toInt();
    const int goal = task.value("goal").toInt();
    const int repeat = task.value("repeat").toInt();
    const auto repeatUnit = task.value("repeat_unit", "day").toString();
    const auto repeatUntil = task.value("repeat_until").toString();
    const int repeatLimit = task.value("repeat_limit").toInt();
    const int repeatPin = task.value("repeat_pin").toInt();
    const auto rawSchedule = task.value("repeat_schedule").toByteArray();
    const bool editSchedule = repeat && !rawSchedule.isEmpty();
    const bool replaceFuture = task.value("replace_future").toBool();
    if (title.isEmpty())
        return fail(tr("Enter a task title."));
    if (!day.isEmpty() && QDate::fromString(day, Qt::ISODate).toString(Qt::ISODate) != day)
        return fail(tr("Enter a date in YYYY-MM-DD format."));
    if (!clock.isEmpty() && (day.isEmpty() || !validClock(clock)))
        return fail(tr("Enter a date and a start time in HH:MM format."));
    if (repeat < 0 || repeat > 365 || (repeat && day.isEmpty()))
        return fail(tr("Choose a date and a repeat interval between 1 and 365."));
    static const QRegularExpression weekdays("^(week:[1-7]{1,7}|month:last|month:([1-5]|L):[1-7])$");
    if (repeat && (!(QStringList{"day", "week", "month", "year"}.contains(repeatUnit)
                     || weekdays.match(repeatUnit).hasMatch()) ||
                   repeatLimit < 0 || repeatLimit > 3650 || qAbs(repeatPin) > 1))
        return fail(tr("Choose a valid repeat schedule."));
    if (repeat && !repeatUntil.isEmpty() &&
        (QDate::fromString(repeatUntil, Qt::ISODate).toString(Qt::ISODate) != repeatUntil || repeatUntil < day))
        return fail(tr("The repeat end date must be on or after the first date."));
    if (estimate < 0 || estimate > 1440)
        return fail(tr("An estimate must be between 0 and 1440 minutes."));
    const int detailScope = task.value("detail_scope").toInt();
    if (id > 0 && (detailScope < 0 || detailScope > 2))
        return fail(tr("Choose which occurrences to update."));
    const auto schedule = QJsonDocument::fromJson(rawSchedule).object();
    if (editSchedule && !validRepeatSchedule(schedule, repeatUnit))
        return fail(tr("Choose a valid repeat schedule."));
    // Issue #90: "steps" replaces the task's child rows inside this very
    // transaction. Entries are titles only — planned values on a step would strand
    // invisible in the calendar — and steps belong to non-repeating rows alone.
    const bool hasSteps = task.contains("steps");
    const QVariantList rawSteps = hasSteps ? task.value("steps").toList() : QVariantList();
    if (hasSteps && repeat)
        return fail(tr("Steps are only possible on tasks without repetition."));
    for (const auto &item : rawSteps) {
        const auto step = item.toMap();
        if (step.value("title").toString().trimmed().isEmpty())
            return fail(tr("Enter a title for every step."));
        if (!step.value("day").toString().trimmed().isEmpty() || !step.value("clock").toString().trimmed().isEmpty()
            || step.value("estimate").toInt() > 0 || step.value("priority").toBool())
            return fail(tr("A step carries no date, time, estimate or priority."));
    }

    if (!write("BEGIN IMMEDIATE"))
        return false;
    const auto original = id > 0 ? rows("SELECT * FROM tasks WHERE id=? AND deleted=0", {id}).value(0).toMap()
                                 : QVariantMap();
    if (id > 0 && original.isEmpty())
        return finish(fail(tr("This task is unavailable.")));
    // Issue #90: children are one level deep — a step row is a leaf. The target of a
    // steps save must be top-level itself, and editing a step directly cannot give
    // it a plan (day/clock/estimate/priority stay NULL on step rows).
    const bool stepRow = !original.value("parent").isNull();
    if (hasSteps && id > 0 && stepRow)
        return finish(fail(tr("Steps are only possible on tasks that have no steps themselves.")));
    if (hasSteps && original.value("repeat").toInt() > 0)
        return finish(fail(tr("Steps are only possible on tasks without repetition.")));
    if (id > 0 && stepRow && (!day.isEmpty() || !clock.isEmpty() || estimate > 0 || task.value("priority").toBool()))
        return finish(fail(tr("A step carries no date, time, estimate or priority.")));
    // Turning a task with live steps into a series would strand the rows inside the
    // series machinery — refuse until the steps are gone.
    if (id > 0 && repeat > 0 && original.value("repeat").toInt() == 0
        && !rows("SELECT id FROM tasks WHERE parent=? AND deleted=0", {id}).isEmpty())
        return finish(fail(tr("Remove the steps before turning this task into a series.")));
    const bool startsSeries = !original.value("repeat").toInt() || replaceFuture;
    const auto savedSchedule = !repeat ? QStringLiteral("") : editSchedule
        ? QString::fromUtf8(QJsonDocument(schedule).toJson(QJsonDocument::Compact))
        : original.value("repeat_schedule", QStringLiteral("")).toString();
    const bool timingChanged = editSchedule && savedSchedule != original.value("repeat_schedule").toString();
    auto date = QDate::fromString(day, Qt::ISODate);
    if (editSchedule && startsSeries && repeatUnit.startsWith("week:")) {
        date = occurrenceDate({{"repeat_anchor", day}, {"repeat", repeat}, {"repeat_unit", repeatUnit}}, 1);
        if (!date.isValid() || (!repeatUntil.isEmpty() && date.toString(Qt::ISODate) > repeatUntil))
            return finish(fail(tr("The repeat end date must be on or after the first date.")));
    }
    const auto [scheduledClock, scheduledEstimate] = editSchedule && (timingChanged || startsSeries)
        ? occurrenceTiming(schedule, date) : QPair<QVariant, QVariant>();
    const auto start = scheduledClock.isValid() ? scheduledClock.toString() : clock;
    const QVariant scheduledDay = date.isValid() ? QVariant(date.toString(Qt::ISODate)) : QVariant();
    const QVariant anchor = day.isEmpty() ? QVariant() : QVariant(day);

    QVariantList values{title, task.value("notes", "").toString(),
                        goal > 0 ? QVariant(goal) : QVariant(), scheduledDay,
                        start.isEmpty() ? QVariant() : QVariant(start),
                        scheduledEstimate.isValid() ? scheduledEstimate.toInt() : estimate,
                        task.value("priority").toBool(), repeat, repeatUnit,
                        repeatUntil.isEmpty() ? QVariant() : QVariant(repeatUntil),
                        repeatLimit, repeatPin, savedSchedule};
    if (id <= 0) {
        const bool first = task.value("first").toBool();
        const int newId = allocateId("tasks");
        values.prepend(newId);
        values << anchor << scheduledDay << (first ? -1 : 1)
               << scheduledDay << (first ? -1 : 1) << bumpHlc();
        bool saved = write(QString(
            "INSERT INTO tasks (id,title,notes,goal,day,clock,estimate,priority,repeat,repeat_unit,repeat_until,"
            "repeat_limit,repeat_pin,repeat_schedule,repeat_anchor,rank,sort_key,updated_at) "
            "VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?,?, (SELECT COALESCE(%1(rank),0) FROM tasks WHERE day IS ?) + ?, "
            "(SELECT COALESCE(%1(sort_key),0) FROM tasks WHERE day IS ?) + ?, ?)")
            .arg(first ? "MIN" : "MAX"), values);
        // Issue #90: the children are written in this same transaction, so a failed
        // step insert rolls the parent back too — never half a tree.
        QVariantList createdSteps;
        if (saved && hasSteps) {
            saved = applySteps(newId, rawSteps);
            if (saved)
                for (const auto &entry : rows("SELECT id FROM tasks WHERE parent=? AND deleted=0", {newId}))
                    createdSteps << entry.toMap().value("id");
        }
        saved = finish(saved);
        if (saved && repeat)
            scheduleRepeats(currentDay.addDays(14).toString(Qt::ISODate));
        // Quick capture passes "undo": the new task lands in the existing undo log so
        // the feedback toast's "Undo" removes it without a trace. The full editor omits
        // the flag and keeps its old behaviour — except with steps, where one undo
        // step has to cover the whole tree (issue #90).
        if (saved && hasSteps) {
            pushUndo(tr("Task added"), [this, newId, createdSteps] {
                if (!write("BEGIN IMMEDIATE"))
                    return false;
                bool removed = write("UPDATE tasks SET deleted=1,updated_at=? WHERE id=?", {bumpHlc(), newId});
                for (const QVariant &child : createdSteps) {
                    const int childId = child.toInt();
                    removed = removed && write("UPDATE tasks SET deleted=1,updated_at=? WHERE id=?",
                                                {bumpHlc(), childId})
                        && removeSessionsOf(childId);
                }
                return finish(removed);
            });
        } else if (saved && !repeat && task.value("undo").toBool()) {
            pushUndo(tr("Task added"), [this, newId] {
                if (!write("BEGIN IMMEDIATE"))
                    return false;
                const bool removed = write("UPDATE tasks SET deleted=1,updated_at=? WHERE id=?", {bumpHlc(), newId})
                    && removeSessionsOf(newId);
                return finish(removed);
            });
        }
        return saved;
    }
    values << replaceFuture << scheduledDay << anchor << replaceFuture << bumpHlc() << id;
    const QString update = "UPDATE tasks SET title=?,notes=?,goal=?,day=?,clock=?,estimate=?,"
        "priority=?,repeat=?,repeat_unit=?,repeat_until=?,repeat_limit=?,repeat_pin=?,repeat_schedule=?,"
        "repeat_anchor=CASE WHEN ? OR repeat=0 OR (repeat_index=1 AND day IS NOT ?) THEN ? ELSE repeat_anchor END,"
        "repeat_index=CASE WHEN ? THEN 1 ELSE repeat_index END,updated_at=? WHERE id=? AND deleted=0";
    QVariantMap details;
    if (title != original.value("title").toString())
        details.insert("title", title);
    if (goal != original.value("goal").toInt())
        details.insert("goal", goal);
    if ((!details.isEmpty() && !replaceFuture && !prepareTaskDetailEdit(id, detailScope)) || !write(update, values))
        return finish(false);
    if (replaceFuture &&
            (!write("WITH RECURSIVE successors(id) AS (SELECT id FROM tasks WHERE previous=? "
                    "UNION ALL SELECT t.id FROM tasks t JOIN successors s ON t.previous=s.id) "
                    "UPDATE tasks SET repeat=0,deleted=CASE WHEN done=0 AND "
                    "NOT EXISTS(SELECT 1 FROM sessions s WHERE s.task=tasks.id) THEN 1 ELSE deleted END,"
                    "updated_at=? WHERE id IN(SELECT id FROM successors)", {id, bumpHlc()}) ||
             !write("UPDATE tasks SET previous=NULL,updated_at=? WHERE previous=?", {bumpHlc(), id})))
        return finish(false);
    if (timingChanged && !replaceFuture) {
        const auto successors = rows("WITH RECURSIVE successors(id) AS (SELECT id FROM tasks WHERE previous=? "
            "UNION ALL SELECT t.id FROM tasks t JOIN successors s ON t.previous=s.id) "
            "SELECT id,day,done,deleted FROM tasks WHERE repeat>0 AND id IN(SELECT id FROM successors)", {id});
        const auto hlc = bumpHlc();
        for (const auto &entry : successors) {
            const auto row = entry.toMap();
            const auto day = QDate::fromString(row.value("day").toString(), Qt::ISODate);
            const auto [start, minutes] = occurrenceTiming(schedule, day);
            const bool updateTime = day >= currentDay && !row.value("done").toBool() && !row.value("deleted").toBool();
            if (!write("UPDATE tasks SET repeat_schedule=?,clock=CASE WHEN ? THEN NULLIF(?,'') ELSE clock END,"
                       "estimate=CASE WHEN ? THEN ? ELSE estimate END,updated_at=? WHERE id=?",
                       {savedSchedule, updateTime, start, updateTime, minutes, hlc, row.value("id")}))
                return finish(false);
        }
    }
    // Issue #27: editing a checked-off scheduled task moves or resizes the time it booked
    // instead of stacking a second session beside it. Only a session whose window matches the
    // old plan exactly can be that booking, so real logs are never touched.
    if (!repeat && original.value("done").toBool() && !original.value("clock").isNull()) {
        const auto oldDay = QDate::fromString(original.value("day").toString(), Qt::ISODate);
        const auto oldClock = QTime::fromString(original.value("clock").toString(), "HH:mm");
        const int oldMinutes = original.value("estimate").toInt() > 0 ? original.value("estimate").toInt() : 30;
        const auto newDay = date.isValid() ? date : oldDay;
        const auto newClock = QTime::fromString(start, "HH:mm");
        // The same 30-minute floor bookScheduledTime applies: clearing the estimate resizes
        // the booking to the default length instead of collapsing it to zero.
        const int requestedMinutes = scheduledEstimate.isValid() ? scheduledEstimate.toInt() : estimate;
        const int newMinutes = requestedMinutes > 0 ? requestedMinutes : 30;
        const auto from = QDateTime(oldDay, oldClock, displayZone);
        const auto to = QDateTime(newDay, newClock, displayZone);
        if (!start.isEmpty() && from.isValid() && from.time() == oldClock &&
            to.isValid() && to.time() == newClock) {
            const qint64 oldStart = from.toSecsSinceEpoch();
            const qint64 oldEnd = from.addSecs(60 * oldMinutes).toSecsSinceEpoch();
            const auto booking = rows("SELECT id FROM sessions WHERE task=? AND started=? AND ended=?",
                                      {id, oldStart, oldEnd}).value(0).toMap();
            const qint64 newStart = to.toSecsSinceEpoch();
            const qint64 newEnd = to.addSecs(60 * newMinutes).toSecsSinceEpoch();
            if (!booking.isEmpty() && (newStart != oldStart || newEnd != oldEnd) &&
                !write("UPDATE sessions SET started=?,ended=?,updated_at=? WHERE id=?",
                       {newStart, newEnd, bumpHlc(), booking.value("id")}))
                return finish(false);
        }
    }
    // Issue #90: replace the child rows inside this same transaction, remembering
    // the previous set so one undo can restore titles, order and ids exactly.
    QVariantList previousSteps;
    bool stepsChanged = false;
    if (hasSteps) {
        previousSteps = rows("SELECT id,title,rank,sort_key FROM tasks WHERE parent=? AND deleted=0 "
                             "ORDER BY sort_key,id", {id});
        QStringList beforeTitles, afterTitles;
        QSet<int> previousIds;
        for (const auto &entry : previousSteps) {
            beforeTitles << entry.toMap().value("title").toString();
            previousIds.insert(entry.toMap().value("id").toInt());
        }
        for (const auto &item : rawSteps) {
            const auto step = item.toMap();
            afterTitles << step.value("title").toString().trimmed();
            if (!previousIds.contains(step.value("id").toInt()))
                stepsChanged = true;
        }
        if (beforeTitles != afterTitles)
            stepsChanged = true;
        if (stepsChanged && !applySteps(id, rawSteps))
            return finish(false);
    }
    const bool saved = finish(details.isEmpty() || writeTaskDetails(scopedTasks(id, detailScope), details));
    if (saved && repeat)
        scheduleRepeats(currentDay.addDays(14).toString(Qt::ISODate));
    if (saved && hasSteps && stepsChanged)
        pushUndo(tr("Steps updated"), [this, id, previousSteps] {
            if (!write("BEGIN IMMEDIATE"))
                return false;
            // The children this edit added go away again; everything that was there
            // before comes back with its title, order and existence.
            QSet<int> previousIds;
            for (const auto &entry : previousSteps)
                previousIds.insert(entry.toMap().value("id").toInt());
            const auto hlc = bumpHlc();
            bool ok = true;
            for (const auto &entry : rows("SELECT id FROM tasks WHERE parent=?", {id})) {
                const int childId = entry.toMap().value("id").toInt();
                if (!previousIds.contains(childId))
                    ok = ok && write("UPDATE tasks SET deleted=1,updated_at=? WHERE id=?", {hlc, childId});
            }
            for (const auto &entry : previousSteps) {
                const auto step = entry.toMap();
                ok = ok && write("UPDATE tasks SET title=?,rank=?,sort_key=?,deleted=0,updated_at=? WHERE id=?",
                                 {step.value("title"), step.value("rank"), step.value("sort_key"), hlc,
                                  step.value("id")});
            }
            return finish(ok);
        });
    return saved;
}

// Issue #90: replace the live child rows of `parentId` with `steps`, in list order.
// Entries were validated by saveTask; a kept id keeps its row (and its done state),
// new titles are inserted as plan-less rows, and children that dropped out of the
// list go with it — a step has no life outside its parent. Runs inside the caller's
// transaction so a failure rolls back the whole save.
bool Planner::applySteps(int parentId, const QVariantList &steps)
{
    QSet<int> keep;
    int position = 0;
    for (const auto &item : steps) {
        const auto step = item.toMap();
        const QString title = step.value("title").toString().trimmed();
        const int childId = step.value("id").toInt();
        ++position;
        if (childId > 0) {
            keep.insert(childId);
            if (!write("UPDATE tasks SET title=?,rank=?,sort_key=?,updated_at=? WHERE id=? AND parent=?",
                       {title, position, static_cast<double>(position), bumpHlc(), childId, parentId}))
                return false;
        } else {
            const int newChild = allocateId("tasks");
            keep.insert(newChild);   // freshly written rows must survive the sweep below
            if (!write("INSERT INTO tasks (id,title,notes,estimate,priority,repeat,parent,rank,sort_key,updated_at) "
                       "VALUES (?,?,'',0,0,0,?,?,?,?)",
                       {newChild, title, parentId, position, static_cast<double>(position), bumpHlc()}))
                return false;
        }
    }
    for (const auto &entry : rows("SELECT id FROM tasks WHERE parent=? AND deleted=0", {parentId})) {
        const int childId = entry.toMap().value("id").toInt();
        if (keep.contains(childId))
            continue;
        if (!write("UPDATE tasks SET deleted=1,updated_at=? WHERE id=?", {bumpHlc(), childId})
                || !removeSessionsOf(childId))
            return false;
    }
    return true;
}

// Issue #68: dragging a planned block in the calendar writes the plan's start time and
// nothing else — one transaction, exactly one undo step. A target inside the display zone's
// spring-forward gap is pushed forward onto the gap's edge, so the calendar can never store
// a wall-clock time that does not exist; the clamped value lands in the model right away and
// the block visibly snaps there instead of being refused silently. Checked-off plans live on
// the session they booked (#27) and recurring occurrences would drag one row of a running
// series — both are rejected here, and the calendar keeps them static to begin with.
bool Planner::setTaskClock(int id, const QString &clock)
{
    if (!validClock(clock))
        return fail(tr("Enter a date and a start time in HH:MM format."));
    if (!write("BEGIN IMMEDIATE"))
        return false;
    const auto original = rows("SELECT day,clock,done,repeat FROM tasks WHERE id=? AND deleted=0",
                               {id}).value(0).toMap();
    if (original.isEmpty())
        return finish(fail(tr("This task is unavailable.")));
    if (original.value("done").toBool())
        return finish(fail(tr("Only open plans can be changed here.")));
    if (original.value("repeat").toInt() > 0)
        return finish(fail(tr("Change recurring times in the task")));
    if (original.value("day").isNull())
        return finish(fail(tr("Enter a date and a start time in HH:MM format.")));   // clock only with day, as in saveTask
    const auto date = QDate::fromString(original.value("day").toString(), Qt::ISODate);
    const int minute = existingMinuteOnDay(date, clock.left(2).toInt() * 60 + clock.right(2).toInt(), displayZone);
    const QString resolved = QStringLiteral("%1:%2")
        .arg(minute / 60, 2, 10, QLatin1Char('0')).arg(minute % 60, 2, 10, QLatin1Char('0'));
    if (resolved == original.value("clock").toString())   // a drag back onto the start is no edit at all
        return finish(true);
    if (!write("UPDATE tasks SET clock=?,updated_at=? WHERE id=?", {resolved, bumpHlc(), id}))
        return finish(false);
    if (!finish(true))
        return false;
    pushUndo(tr("Start time moved"), [this, id, previous = original.value("clock")] {
        if (!write("BEGIN IMMEDIATE"))
            return false;
        return finish(write("UPDATE tasks SET clock=?,updated_at=? WHERE id=?", {previous, bumpHlc(), id}));
    });
    return true;
}

// Issue #68: the bottom handle of a planned block writes its estimate — one transaction,
// one undo step, and the clock stays put. Checking off afterwards books the resized window
// through the untouched clock→clock+estimate path (#27). Guards as in setTaskClock.
bool Planner::setTaskEstimate(int id, int estimate)
{
    if (estimate < 0 || estimate > 1440)
        return fail(tr("An estimate must be between 0 and 1440 minutes."));
    if (!write("BEGIN IMMEDIATE"))
        return false;
    const auto original = rows("SELECT estimate,done,repeat FROM tasks WHERE id=? AND deleted=0",
                               {id}).value(0).toMap();
    if (original.isEmpty())
        return finish(fail(tr("This task is unavailable.")));
    if (original.value("done").toBool())
        return finish(fail(tr("Only open plans can be changed here.")));
    if (original.value("repeat").toInt() > 0)
        return finish(fail(tr("Change recurring times in the task")));
    if (original.value("estimate").toInt() == estimate)   // a handle pushed back to its own length is no edit
        return finish(true);
    if (!write("UPDATE tasks SET estimate=?,updated_at=? WHERE id=?", {estimate, bumpHlc(), id}))
        return finish(false);
    if (!finish(true))
        return false;
    pushUndo(tr("Estimate changed"), [this, id, previous = original.value("estimate")] {
        if (!write("BEGIN IMMEDIATE"))
            return false;
        return finish(write("UPDATE tasks SET estimate=?,updated_at=? WHERE id=?", {previous, bumpHlc(), id}));
    });
    return true;
}

// Issue #68: maps a snapped drag minute on the day column's wall-clock axis onto the first
// existing wall-clock minute at or after it — inside a spring-forward gap the preview lands
// on the gap's edge (and snaps there visibly), everywhere else it is the identity. Pure and
// side-effect-free so the QML preview can call it on every move.
int Planner::snapClockMinute(const QString &day, int minute) const
{
    const auto date = QDate::fromString(day, Qt::ISODate);
    if (!date.isValid())
        return qBound(0, minute, 1439);
    return existingMinuteOnDay(date, minute, displayZone);
}

bool Planner::setDone(int id, bool done)
{
    if (!write("BEGIN IMMEDIATE"))
        return false;
    bookedSessionId = 0;
    appendedOccurrenceId = 0;
    // Issue #90: a step row toggles as its own small Done action — unlike an undated
    // top-level task it always lands exactly one undo entry, and it never books time.
    const auto row = rows("SELECT parent,done,completed_at FROM tasks WHERE id=? AND deleted=0",
                          {id}).value(0).toMap();
    const bool stepRow = !row.isEmpty() && !row.value("parent").isNull();
    const QVariant previousDone = row.value("done");
    const QVariant previousCompletedAt = row.value("completed_at");
    const bool saved = finish(updateDone(id, done));
    if (saved && bookedSessionId > 0)
        pushBookingUndo(id);
    else if (saved && stepRow && previousDone.toBool() != done)
        pushUndo(tr("Step updated"), [this, id, previousDone, previousCompletedAt] {
            if (!write("BEGIN IMMEDIATE"))
                return false;
            const bool restored = write("UPDATE tasks SET done=?,completed_at=?,updated_at=? WHERE id=?",
                                        {previousDone, previousCompletedAt, bumpHlc(), id});
            return finish(restored);
        });
    return saved;
}

bool Planner::updateDone(int id, bool done, bool rehome)
{
    const auto task = rows("SELECT id,repeat,done,day,rank,sort_key,clock,estimate,goal,repeat_unit,repeat_until,"
                           "repeat_limit,repeat_index,repeat_anchor,repeat_schedule FROM tasks "
                           "WHERE id=? AND deleted=0", {id}).value(0).toMap();
    if (task.isEmpty())
        return fail(tr("This task is unavailable."));
    if (task.value("done").toBool() == done)
        return true;
    bookedSessionId = 0;
    appendedOccurrenceId = 0;
    checkedTaskState = {{QStringLiteral("day"), task.value("day")},
                        {QStringLiteral("rank"), task.value("rank")},
                        {QStringLiteral("sort_key"), task.value("sort_key")}};
    if (done && active().value("task").toInt() == id && !closeFocus())
        return false;
    const int index = task.value("repeat_index").toInt() + 1;
    const auto next = occurrenceDate(task, index);
    if (done && task.value("repeat").toInt() && next >= currentDay && occurrenceAllowed(task, next, index)) {
        // A successor already linked to this occurrence means the series was materialised
        // before, so undoing the check-off must not remove it again.
        const bool hadSuccessor = rows("SELECT id FROM tasks WHERE previous=?", {id}).value(0).toMap()
                                      .value("id").isValid();
        if (!appendOccurrence(task, next, index))
            return false;
        if (!hadSuccessor)
            appendedOccurrenceId = rows("SELECT id FROM tasks WHERE previous=?", {id}).value(0).toMap()
                                       .value("id").toInt();
    }
    const QString today = currentDay.toString(Qt::ISODate);
    const QString day = task.value("day").toString();
    const bool moveToToday = rehome && !day.isEmpty() && day != today && (done || day < today);
    const QVariant completedAt = done ? QVariant(QDateTime::currentSecsSinceEpoch()) : QVariant();
    const auto hlc = bumpHlc();
    const bool updated = moveToToday
        ? write("UPDATE tasks SET done=?,completed_at=?,day=?,rank=(SELECT COALESCE(MAX(rank),0)+1 FROM tasks "
                "WHERE day=? AND deleted=0),sort_key=(SELECT COALESCE(MAX(sort_key),0)+1 FROM tasks "
                "WHERE day=? AND deleted=0),updated_at=? WHERE id=?",
                {done, completedAt, today, today, today, hlc, id})
        : write("UPDATE tasks SET done=?,completed_at=?,updated_at=? WHERE id=?", {done, completedAt, hlc, id});
    if (!updated)
        return false;
    // Issue #27: the planned window becomes a logged session. Done after closing focus so a
    // session that just ended counts as the real thing and is not booked twice.
    if (done)
        bookScheduledTime(task);
    return true;
}

bool Planner::removeSessionsOf(int taskId)
{
    const auto ids = rows("SELECT id FROM sessions WHERE task=?", {taskId});
    if (ids.isEmpty())
        return write("DELETE FROM sessions WHERE task=?", {taskId});
    const auto hlc = bumpHlc();
    for (const auto &item : ids) {
        const QVariant id = item.toMap().value("id");
        if (!tombstone("sessions", id, hlc) || !write("DELETE FROM sessions WHERE id=?", {id}))
            return false;
    }
    return true;
}

bool Planner::appendOccurrence(const QVariantMap &source, const QDate &date, int index, int *newId)
{
    const auto schedule = QJsonDocument::fromJson(source.value("repeat_schedule").toByteArray()).object();
    const auto [clock, estimate] = occurrenceTiming(schedule, date);
    const int id = allocateId("tasks");
    if (newId)
        *newId = id;
    return write("INSERT INTO tasks(id,title,notes,goal,day,clock,estimate,priority,repeat,previous,"
                 "repeat_unit,repeat_until,repeat_limit,repeat_pin,repeat_index,repeat_anchor,repeat_schedule,updated_at) "
                 "SELECT ?,title,notes,goal,?,NULLIF(COALESCE(?,clock),''),COALESCE(?,estimate),"
                 "priority,repeat,id,repeat_unit,repeat_until,repeat_limit,repeat_pin,?,repeat_anchor,repeat_schedule,? FROM tasks WHERE id=? "
                 "ON CONFLICT(previous) DO NOTHING",
                 {id, date.toString(Qt::ISODate), clock, estimate, index, bumpHlc(), source.value("id")});
}

bool Planner::scheduleRepeats(const QString &through)
{
    const auto end = qMin(QDate::fromString(through, Qt::ISODate), currentDay.addDays(366));
    if (!end.isValid() || end < currentDay)
        return true;
    if (!write("BEGIN IMMEDIATE"))
        return false;
    auto tails = rows("SELECT t.* FROM tasks t WHERE t.repeat>0 AND NOT EXISTS "
                      "(SELECT 1 FROM tasks future WHERE future.previous=t.id)");
    bool writing = false;
    for (auto item : tails) {
        auto tail = item.toMap();
        auto [next, index] = nextOccurrence(tail, currentDay);
        while (occurrenceAllowed(tail, next, index) && next <= end) {
            writing = true;
            int addedId = 0;
            if (!appendOccurrence(tail, next, index, &addedId))
                return finish(false);
            tail["id"] = addedId;
            next = occurrenceDate(tail, ++index);
        }
    }
    return writing ? finish(true) : write("COMMIT");
}

bool Planner::removeTask(int id, int scope)
{
    if (!write("BEGIN IMMEDIATE"))
        return false;
    const auto affected = scopedTasks(id, scope);
    if (affected.isEmpty())
        return finish(fail(tr("This task is unavailable.")));
    const auto activeId = active().value("task").toInt();
    QVariantList removedSessions;
    // Issue #90: deleting a parent takes its step rows along — one action, one undo.
    QList<int> cascadedSteps;
    for (const auto &item : affected) {
        const int taskId = item.toMap().value("id").toInt();
        if (taskId == activeId && !closeFocus())
            return finish(false);
        if (!scope) {
            removedSessions = rows("SELECT id,task,goal,started,ended FROM sessions WHERE task=?", {id});
            for (const auto &child : rows("SELECT id FROM tasks WHERE parent=? AND deleted=0", {taskId}))
                cascadedSteps << child.toMap().value("id").toInt();
        }
        if (!write(scope ? "UPDATE tasks SET deleted=1,repeat=0,updated_at=? WHERE id=?"
                         : "UPDATE tasks SET deleted=1,updated_at=? WHERE id=?", {bumpHlc(), taskId})
                || !removeSessionsOf(taskId))
            return finish(false);
        for (const int childId : cascadedSteps)
            if (!write("UPDATE tasks SET deleted=1,updated_at=? WHERE id=?", {bumpHlc(), childId})
                    || !removeSessionsOf(childId))
                return finish(false);
    }
    const bool deleted = finish(true);
    if (deleted && !scope)
        pushUndo(tr("Task deleted"), [this, id, removedSessions, cascadedSteps] {
            if (!write("BEGIN IMMEDIATE"))
                return false;
            auto hlc = bumpHlc();
            if (!write("UPDATE tasks SET deleted=0,updated_at=? WHERE id=?", {hlc, id}))
                return finish(false);
            // The step rows come back under their original ids too (issue #90).
            for (const int childId : cascadedSteps)
                if (!write("UPDATE tasks SET deleted=0,updated_at=? WHERE id=?", {hlc, childId}))
                    return finish(false);
            for (const auto &item : removedSessions) {
                const auto s = item.toMap();
                // The rows come back under their original ids, so a future sync sees
                // the delete-and-restore pair as the no-op it is.
                if (!write("INSERT INTO sessions(id,task,goal,started,ended,updated_at) VALUES(?,?,?,?,?,?)",
                           {s.value("id"), s.value("task"), s.value("goal"), s.value("started"), s.value("ended"), hlc})
                        || !write("DELETE FROM tombstones WHERE tbl='sessions' AND id=?",
                                  {s.value("id").toString()}))
                    return finish(false);
            }
            return finish(true);
        });
    return deleted;
}

int Planner::seriesRoot(int id) const
{
    return rows("WITH RECURSIVE parents(id,previous) AS (SELECT id,previous FROM tasks WHERE id=? "
                "UNION ALL SELECT t.id,t.previous FROM tasks t JOIN parents p ON t.id=p.previous) "
                "SELECT id FROM parents WHERE previous IS NULL", {id}).value(0).toMap().value("id").toInt();
}

QVariantList Planner::scopedTasks(int id, int scope) const
{
    if (scope == 0)
        return rows("SELECT id FROM tasks WHERE id=? AND deleted=0", {id});
    if (scope < 1 || scope > 2)
        return {};
    const int first = scope == 2 ? seriesRoot(id) : id;
    return rows("WITH RECURSIVE successors(id) AS (SELECT id FROM tasks WHERE id=? "
                "UNION ALL SELECT t.id FROM tasks t JOIN successors s ON t.previous=s.id) "
                "SELECT id FROM tasks WHERE id IN(SELECT id FROM successors) AND deleted=0", {first});
}

QVariantMap Planner::seriesTail(int id) const
{
    return rows("WITH RECURSIVE successors(id) AS (SELECT id FROM tasks WHERE id=? "
                "UNION ALL SELECT t.id FROM tasks t JOIN successors s ON t.previous=s.id) "
                "SELECT t.* FROM tasks t WHERE t.id IN(SELECT id FROM successors) "
                "AND NOT EXISTS(SELECT 1 FROM tasks later WHERE later.previous=t.id)", {id}).value(0).toMap();
}

QVariantMap Planner::taskEditScopes(int id) const
{
    const auto future = scopedTasks(id, 1).size();
    const auto all = scopedTasks(id, 2).size();
    const auto tail = seriesTail(id);
    const auto [date, index] = nextOccurrence(tail, currentDay);
    const bool scheduled = tail.value("repeat").toInt() > 0 && occurrenceAllowed(tail, date, index);
    return {{"future", future > 1 || scheduled}, {"all", all > 1 || scheduled}};
}

bool Planner::prepareTaskDetailEdit(int id, int scope)
{
    const auto tail = seriesTail(id);
    // Materialize an occurrence when editing the row the scheduler would copy, or a deleted template.
    if (tail.value("repeat").toInt() <= 0 ||
        (scope ? !tail.value("deleted").toBool() : tail.value("id").toInt() != id))
        return true;
    const auto [date, index] = nextOccurrence(tail, currentDay);
    return !occurrenceAllowed(tail, date, index) || appendOccurrence(tail, date, index);
}

bool Planner::stopRepeating(int id)
{
    return change("WITH RECURSIVE successors(id) AS (SELECT id FROM tasks WHERE id=? "
                  "UNION ALL SELECT t.id FROM tasks t JOIN successors s ON t.previous=s.id) "
                  "UPDATE tasks SET repeat=0,repeat_schedule='',deleted=CASE WHEN id<>? AND done=0 AND "
                  "NOT EXISTS(SELECT 1 FROM sessions s WHERE s.task=tasks.id) THEN 1 ELSE deleted END,"
                  "updated_at=? WHERE id IN(SELECT id FROM successors)", {id, id, bumpHlc()});
}

bool Planner::moveTask(int id, const QString &day, int anchor, bool after)
{
    if (QDate::fromString(day, Qt::ISODate).toString(Qt::ISODate) != day || day.isEmpty())
        return fail(tr("Choose a valid date."));
    if (!write("BEGIN IMMEDIATE"))
        return false;
    const auto original = rows("SELECT day,done,completed_at,sort_key,repeat_pin FROM tasks WHERE id=?", {id}).value(0).toMap();
    auto ordered = rows("SELECT id,done,repeat_pin,sort_key FROM tasks WHERE day=? AND deleted=0 AND id<>? "
                        "ORDER BY done, repeat_pin, sort_key, clock IS NULL, clock, priority DESC, id",
                        {day, id});
    int position = ordered.size();
    for (int index = 0; index < ordered.size(); ++index)
        if (ordered[index].toMap().value("id").toInt() == anchor) {
            position = index + (after ? 1 : 0);
            break;
        }
    // Issue #34: instead of renumbering the whole day, the moved task takes a fractional
    // key between its new neighbours inside its own done/pinned section — only its row is
    // written. Sections are ordered by sort_key exactly like the display, so the visible
    // result matches the old dense-rank behaviour: among its section peers the task lands
    // after everything shown above the drop point and before everything below it.
    const bool movedDone = original.value("done").toBool();
    const int movedPin = original.value("repeat_pin").toInt();
    auto neighbours = [&ordered, position, movedDone, movedPin] {
        double lower = 0.0, upper = 0.0;
        bool hasLower = false, hasUpper = false;
        for (int index = position - 1; index >= 0; --index) {
            const auto row = ordered[index].toMap();
            if (row.value("done").toBool() == movedDone && row.value("repeat_pin").toInt() == movedPin) {
                lower = row.value("sort_key").toDouble();
                hasLower = true;
                break;
            }
        }
        for (int index = position; index < ordered.size(); ++index) {
            const auto row = ordered[index].toMap();
            if (row.value("done").toBool() == movedDone && row.value("repeat_pin").toInt() == movedPin) {
                upper = row.value("sort_key").toDouble();
                hasUpper = true;
                break;
            }
        }
        return std::tuple<double, double, bool, bool>(lower, upper, hasLower, hasUpper);
    };
    auto [lower, upper, hasLower, hasUpper] = neighbours();
    double key;
    if (hasLower && hasUpper)
        key = (lower + upper) / 2.0;
    else if (hasLower)
        key = lower + 1.0;
    else if (hasUpper)
        key = upper - 1.0;
    else
        key = original.value("sort_key").toDouble(); // alone in its section — stay where it is
    const auto hlc = bumpHlc();
    if (hasLower && hasUpper && (key == lower || key == upper)) {
        // Doubles ran out of room after many half-steps: renumber the section densely,
        // then the gap between any two peers is at least 1 and a midpoint always fits.
        int dense = 0;
        for (const auto &entry : ordered) {
            const auto row = entry.toMap();
            if (row.value("done").toBool() != movedDone || row.value("repeat_pin").toInt() != movedPin)
                continue;
            if (!write("UPDATE tasks SET sort_key=?,updated_at=? WHERE id=?", {++dense, hlc, row.value("id")}))
                return finish(false);
        }
        ordered = rows("SELECT id,done,repeat_pin,sort_key FROM tasks WHERE day=? AND deleted=0 AND id<>? "
                       "ORDER BY done, repeat_pin, sort_key, clock IS NULL, clock, priority DESC, id",
                       {day, id});
        std::tie(lower, upper, hasLower, hasUpper) = neighbours();
        key = (lower + upper) / 2.0;
    }
    if (!write("UPDATE tasks SET day=?,sort_key=?,updated_at=? WHERE id=?", {day, key, hlc, id}))
        return finish(false);
    const QString today = currentDay.toString(Qt::ISODate);
    // Issue #27 review: a move onto a past day checks the task off, which may book its planned
    // window; that booking belongs to this move and rides its undo. Reset first — updateDone
    // returns early for an already-done task without clearing an earlier booking's id.
    bookedSessionId = 0;
    if (day < today && !updateDone(id, true, false))
        return finish(false);
    if (day > today && !updateDone(id, false, false))
        return finish(false);
    const int bookedByMove = bookedSessionId;
    const bool moved = finish(true);
    if (moved && !original.isEmpty())
        pushUndo(tr("Moved to %1").arg(QLocale().toString(QDate::fromString(day, Qt::ISODate), tr("MMM d"))),
                 [this, id, day, original, bookedByMove] {
            if (!write("BEGIN IMMEDIATE"))
                return false;
            const auto hlc = bumpHlc();
            // Undo is symmetric: the session this move booked goes with it; when the move
            // booked nothing (no clock, or the day already held a real session) nothing goes.
            if (bookedByMove > 0 && (!tombstone("sessions", bookedByMove, hlc) ||
                                     !write("DELETE FROM sessions WHERE id=?", {bookedByMove})))
                return finish(false);
            // Fractional keys left every peer untouched — undo only restores the moved row.
            return finish(write("UPDATE tasks SET day=?,done=?,completed_at=?,sort_key=?,updated_at=? WHERE id=?",
                                {original.value("day"), original.value("done"), original.value("completed_at"),
                                 original.value("sort_key"), hlc, id}));
        });
    return moved;
}

// Issue #82: an unfinished task dated before today is overdue. The comparison is
// pure ISO-string ordering (the day column stores ISO dates), "today" itself is
// never overdue, and undated Inbox items cannot be — "" compares below every
// real date, so the empty guard is load-bearing. Live series occurrences
// (repeat > 0) stay exempt exactly like the Home filter already hides them; a
// detached occurrence has repeat 0 and reads as a normal task.
bool Planner::isOverdue(const QVariantMap &task) const
{
    if (task.value("done").toBool() || task.value("repeat").toInt() > 0)
        return false;
    const QString day = task.value("day").toString();
    return !day.isEmpty() && day < currentDay.toString(Qt::ISODate);
}

QVariantList Planner::openTaskIdsBefore(const QString &day) const
{
    if (QDate::fromString(day, Qt::ISODate).toString(Qt::ISODate) != day)
        return {};
    QVariantList ids;
    for (const auto &entry : rows("SELECT id FROM tasks WHERE deleted=0 AND done=0 AND repeat<=0 "
                                  "AND day IS NOT NULL AND day<>'' AND day<? ORDER BY day, sort_key", {day}))
        ids.append(entry.toMap().value("id"));
    return ids;
}

// Issue #77: check off or reopen a whole multi-selection. Every single operation is the
// same updateDone the card checkbox uses — repeat successors and booked windows included —
// but all of them share one transaction and one undo entry that restores each task's exact
// prior state, so an undo never leaves half a selection flipped.
bool Planner::bulkSetDone(const QVariantList &ids, bool done)
{
    if (ids.isEmpty())
        return true;
    if (!write("BEGIN IMMEDIATE"))
        return false;
    struct Prior { int id; QVariant day, rank, sortKey, wasDone, completedAt; };
    QList<Prior> prior;
    for (const auto &item : ids) {
        const int id = item.toInt();
        const auto task = rows("SELECT done,completed_at,day,rank,sort_key FROM tasks WHERE id=? AND deleted=0",
                               {id}).value(0).toMap();
        if (task.isEmpty())
            return finish(fail(tr("This task is unavailable.")));
        prior.append({id, task.value("day"), task.value("rank"), task.value("sort_key"),
                      task.value("done"), task.value("completed_at")});
    }
    QList<int> booked;
    QList<int> appended;
    for (const auto &entry : prior) {
        // updateDone returns early for a task that is already in the target state without
        // clearing the ids of an earlier call's side effects — reset before every call.
        bookedSessionId = 0;
        appendedOccurrenceId = 0;
        if (!updateDone(entry.id, done))
            return finish(false);
        if (bookedSessionId > 0)
            booked << bookedSessionId;
        if (appendedOccurrenceId > 0)
            appended << appendedOccurrenceId;
    }
    const int count = prior.size();
    const bool saved = finish(true);
    if (saved) {
        pushUndo(done ? (count == 1 ? tr("1 task completed") : tr("%1 tasks completed").arg(count))
                      : (count == 1 ? tr("1 task reopened") : tr("%1 tasks reopened").arg(count)),
                 [this, prior, booked, appended] {
            if (!write("BEGIN IMMEDIATE"))
                return false;
            const auto hlc = bumpHlc();
            // Side effects of the check-offs go first: sessions this action booked are
            // tombstoned away and repeat successors it appended are deleted again.
            for (int sessionId : booked)
                if (!tombstone("sessions", sessionId, hlc) ||
                    !write("DELETE FROM sessions WHERE id=?", {sessionId}))
                    return finish(false);
            for (int occurrenceId : appended)
                if (!write("UPDATE tasks SET deleted=1,updated_at=? WHERE id=?", {hlc, occurrenceId}))
                    return finish(false);
            for (const auto &entry : prior)
                if (!write("UPDATE tasks SET done=?,completed_at=?,day=?,rank=?,sort_key=?,updated_at=? WHERE id=?",
                           {entry.wasDone, entry.completedAt, entry.day, entry.rank, entry.sortKey, hlc, entry.id}))
                    return finish(false);
            return finish(true);
        });
    }
    return saved;
}

// Issue #77: move a multi-selection to one day — or to the Inbox when day is empty.
// Tasks land at the end of their own done/pinned section on the target, in selection
// order, with the same fractional-key scheme as the single drag-move (#34). A target
// in the past checks the tasks off exactly like moveTask does.
bool Planner::bulkMoveToDay(const QVariantList &ids, const QString &day)
{
    if (ids.isEmpty())
        return true;
    const bool toInbox = day.isEmpty();
    if (!toInbox && QDate::fromString(day, Qt::ISODate).toString(Qt::ISODate) != day)
        return fail(tr("Choose a valid date."));
    if (!write("BEGIN IMMEDIATE"))
        return false;
    struct Prior { int id; QVariant day, done, completedAt, sortKey; };
    QList<Prior> prior;
    for (const auto &item : ids) {
        const int id = item.toInt();
        const auto task = rows("SELECT day,done,completed_at,sort_key FROM tasks WHERE id=? AND deleted=0",
                               {id}).value(0).toMap();
        if (task.isEmpty())
            return finish(fail(tr("This task is unavailable.")));
        prior.append({id, task.value("day"), task.value("done"), task.value("completed_at"),
                      task.value("sort_key")});
    }
    QList<int> booked;
    for (const auto &entry : prior) {
        const int pin = rows("SELECT repeat_pin FROM tasks WHERE id=?", {entry.id}).value(0).toMap()
                            .value("repeat_pin").toInt();
        // Append behind the peers already on the target day, in this task's own
        // done/pinned section; processing sequentially keeps the selection's order.
        const auto movedDone = entry.done.toBool();
        const double lastKey = rows(toInbox
                                        ? "SELECT COALESCE(MAX(sort_key),0) AS k FROM tasks WHERE day IS NULL "
                                          "AND deleted=0 AND done=? AND repeat_pin=? AND id<>?"
                                        : "SELECT COALESCE(MAX(sort_key),0) AS k FROM tasks WHERE day=? "
                                          "AND deleted=0 AND done=? AND repeat_pin=? AND id<>?",
                                    toInbox ? QVariantList{movedDone, pin, entry.id}
                                            : QVariantList{day, movedDone, pin, entry.id})
                            .value(0).toMap().value("k").toDouble();
        const auto hlc = bumpHlc();
        if (!write(toInbox ? "UPDATE tasks SET day=NULL,sort_key=?,updated_at=? WHERE id=?"
                           : "UPDATE tasks SET day=?,sort_key=?,updated_at=? WHERE id=?",
                   toInbox ? QVariantList{lastKey + 1.0, hlc, entry.id}
                           : QVariantList{day, lastKey + 1.0, hlc, entry.id}))
            return finish(false);
        // Same rule as the single move: onto a past day counts as done and books the
        // planned window; that booking rides this action's undo.
        bookedSessionId = 0;
        if (!toInbox && day < currentDay.toString(Qt::ISODate) && !updateDone(entry.id, true, false))
            return finish(false);
        if (bookedSessionId > 0)
            booked << bookedSessionId;
    }
    const int count = prior.size();
    const bool moved = finish(true);
    if (moved) {
        const QString place = toInbox ? tr("Inbox")
                                      : QLocale().toString(QDate::fromString(day, Qt::ISODate), tr("MMM d"));
        pushUndo(count == 1 ? tr("1 task moved to %1").arg(place)
                            : tr("%1 tasks moved to %2").arg(count).arg(place),
                 [this, prior, booked] {
            if (!write("BEGIN IMMEDIATE"))
                return false;
            const auto hlc = bumpHlc();
            for (int sessionId : booked)
                if (!tombstone("sessions", sessionId, hlc) ||
                    !write("DELETE FROM sessions WHERE id=?", {sessionId}))
                    return finish(false);
            for (const auto &entry : prior)
                if (!write("UPDATE tasks SET day=?,done=?,completed_at=?,sort_key=?,updated_at=? WHERE id=?",
                           {entry.day, entry.done, entry.completedAt, entry.sortKey, hlc, entry.id}))
                    return finish(false);
            return finish(true);
        });
    }
    return moved;
}

// Issue #77: delete a multi-selection. Each task goes the scope-0 route of removeTask —
// only the visible occurrence row is soft-deleted, its sessions are tombstoned — and one
// undo entry brings every row and session back under their original ids.
bool Planner::bulkRemove(const QVariantList &ids)
{
    if (ids.isEmpty())
        return true;
    if (!write("BEGIN IMMEDIATE"))
        return false;
    const auto activeId = active().value("task").toInt();
    QList<int> gone;
    QVariantList removedSessions;
    // Issue #90: a selected parent is one element but always takes its step rows
    // with it — the expanded set is what gets deleted and restored together.
    for (const auto &item : ids) {
        const int id = item.toInt();
        if (rows("SELECT id FROM tasks WHERE id=? AND deleted=0", {id}).isEmpty())
            return finish(fail(tr("This task is unavailable.")));
        QList<int> targets{id};
        for (const auto &child : rows("SELECT id FROM tasks WHERE parent=? AND deleted=0", {id})) {
            const int childId = child.toMap().value("id").toInt();
            if (!targets.contains(childId))
                targets << childId;
        }
        for (const int target : targets) {
            if (gone.contains(target))
                continue;
            if (target == activeId && !closeFocus())
                return finish(false);
            removedSessions << rows("SELECT id,task,goal,started,ended FROM sessions WHERE task=?", {target});
            if (!write("UPDATE tasks SET deleted=1,updated_at=? WHERE id=?", {bumpHlc(), target}) ||
                !removeSessionsOf(target))
                return finish(false);
            gone << target;
        }
    }
    const int count = gone.size();
    const bool deleted = finish(true);
    if (deleted)
        pushUndo(count == 1 ? tr("1 task deleted") : tr("%1 tasks deleted").arg(count),
                 [this, gone, removedSessions] {
            if (!write("BEGIN IMMEDIATE"))
                return false;
            auto hlc = bumpHlc();
            for (int id : gone)
                if (!write("UPDATE tasks SET deleted=0,updated_at=? WHERE id=?", {hlc, id}))
                    return finish(false);
            for (const auto &item : removedSessions) {
                const auto s = item.toMap();
                // Rows come back under their original ids, so sync sees the pair as a no-op.
                if (!write("INSERT INTO sessions(id,task,goal,started,ended,updated_at) VALUES(?,?,?,?,?,?)",
                           {s.value("id"), s.value("task"), s.value("goal"), s.value("started"),
                            s.value("ended"), hlc})
                    || !write("DELETE FROM tombstones WHERE tbl='sessions' AND id=?",
                              {s.value("id").toString()}))
                    return finish(false);
            }
            return finish(true);
        });
    return deleted;
}

bool Planner::writeTaskDetails(const QVariantList &tasks, const QVariantMap &details)
{
    const bool rename = details.contains("title");
    const bool reassign = details.contains("goal");
    const auto title = details.value("title").toString().trimmed();
    const int goal = details.value("goal").toInt();
    const QVariant assignedGoal = goal > 0 ? QVariant(goal) : QVariant();
    const auto hlc = bumpHlc();
    for (const auto &task : tasks) {
        const auto id = task.toMap().value("id");
        if (rename && !write("UPDATE tasks SET title=?,updated_at=? WHERE id=?", {title, hlc, id}))
            return false;
        if (reassign &&
            (!write("UPDATE tasks SET goal=?,updated_at=? WHERE id=?", {assignedGoal, hlc, id}) ||
             !write("UPDATE sessions SET goal=?,updated_at=? WHERE task=?", {assignedGoal, hlc, id})))
            return false;
    }
    return true;
}

bool Planner::updateTaskDetails(int id, const QVariantMap &details, int scope)
{
    if (details.contains("title") && details.value("title").toString().trimmed().isEmpty())
        return fail(tr("Enter a task title."));
    if (!write("BEGIN IMMEDIATE"))
        return false;
    const auto tasks = scopedTasks(id, scope);
    if (tasks.isEmpty() || scopedTasks(id, 0).isEmpty())
        return finish(fail(tr("This task is unavailable.")));
    if (!prepareTaskDetailEdit(id, scope))
        return finish(false);
    return finish(writeTaskDetails(scope ? scopedTasks(id, scope) : tasks, details));
}

bool Planner::setRepeatPin(int id, int pin)
{
    if (pin < -1 || pin > 1)
        return fail(tr("Choose a valid repeat schedule."));
    if (!write("BEGIN IMMEDIATE"))
        return false;
    const auto rule = rows("SELECT repeat_pin FROM tasks WHERE id=? AND repeat>0", {id}).value(0).toMap();
    if (rule.isEmpty())
        return finish(fail(tr("This recurring task is unavailable.")));
    const auto tail = seriesTail(id);
    const auto tailId = tail.value("id");
    const auto series = "WITH RECURSIVE successors(id) AS (SELECT id FROM tasks WHERE id=? "
                        "UNION ALL SELECT t.id FROM tasks t JOIN successors s ON t.previous=s.id) ";
    const auto affected = rows(QString(series) + "SELECT id,repeat_pin FROM tasks "
                               "WHERE id IN(SELECT id FROM successors) AND repeat>0 AND (id IN (?,?) OR done=0)",
                               {id, id, tailId});
    const auto hlc = bumpHlc();
    for (const auto &entry : affected)
        if (!write("UPDATE tasks SET repeat_pin=?,updated_at=? WHERE id=?", {pin, hlc, entry.toMap().value("id")}))
            return finish(false);
    if (!finish(true))
        return false;
    pushUndo(tr("Repeat pin changed"), [this, tailId, pin, affected, previous = tail.value("repeat_pin")] {
        if (!write("BEGIN IMMEDIATE"))
            return false;
        const auto hlc = bumpHlc();
        for (const auto &entry : affected) {
            const auto row = entry.toMap();
            if (!write("UPDATE tasks SET repeat_pin=?,updated_at=? WHERE id=? AND repeat_pin=?",
                       {row.value("repeat_pin"), hlc, row.value("id"), pin}))
                return finish(false);
        }
        return finish(write("WITH RECURSIVE successors(id) AS (SELECT id FROM tasks WHERE previous=? "
                            "UNION ALL SELECT t.id FROM tasks t JOIN successors s ON t.previous=s.id) "
                            "UPDATE tasks SET repeat_pin=?,updated_at=? WHERE id IN(SELECT id FROM successors) "
                            "AND repeat_pin=?", {tailId, previous, hlc, pin}));
    });
    return true;
}

bool Planner::applyOrderScope(int id, int scope, bool unpin)
{
    const auto self = rows("SELECT day,repeat_pin FROM tasks WHERE id=? AND deleted=0", {id}).value(0).toMap();
    if (self.isEmpty())
        return false;
    if (!write("BEGIN IMMEDIATE"))
        return false;
    const auto hlc = bumpHlc();
    if (unpin && !write("UPDATE tasks SET repeat_pin=0,updated_at=? WHERE id=?", {hlc, id}))
        return finish(false);
    if (scope > 0) {
        const auto day = self.value("day").toString();
        const auto peers = rows("SELECT id FROM tasks WHERE day=? AND deleted=0 ORDER BY done, repeat_pin, sort_key, id", {day});
        int index = 0;
        for (int i = 0; i < peers.size(); ++i)
            if (peers[i].toMap().value("id").toInt() == id)
                index = i;
        const int root = scope == 2 ? seriesRoot(id) : id;
        const auto members = rows("WITH RECURSIVE s(id) AS (SELECT id FROM tasks WHERE id=? "
                                  "UNION ALL SELECT t.id FROM tasks t JOIN s ON t.previous=s.id) "
                                  "SELECT t.id,t.day FROM tasks t WHERE t.id IN (SELECT id FROM s) "
                                  "AND t.id<>? AND t.deleted=0 AND t.done=0 AND t.day>=?", {root, id, day});
        for (const auto &entry : members) {
            const auto member = entry.toMap();
            if (unpin && !write("UPDATE tasks SET repeat_pin=0,updated_at=? WHERE id=?", {hlc, member.value("id")}))
                return finish(false);
            auto ordered = rows("SELECT id FROM tasks WHERE day=? AND deleted=0 AND id<>? "
                                "ORDER BY done, repeat_pin, sort_key, id", {member.value("day"), member.value("id")});
            ordered.insert(qMin<int>(index, ordered.size()), QVariantMap{{"id", member.value("id")}});
            for (int i = 0; i < ordered.size(); ++i)
                if (!write("UPDATE tasks SET sort_key=?,updated_at=? WHERE id=?", {i, hlc, ordered[i].toMap().value("id")}))
                    return finish(false);
        }
    }
    return finish(true);
}

bool Planner::moveGoal(int id, int before)
{
    if (!write("BEGIN IMMEDIATE"))
        return false;
    auto ordered = rows("SELECT id FROM goals WHERE archived=0 AND id<>? ORDER BY rank,id", {id});
    int position = ordered.size();
    for (int index = 0; index < ordered.size(); ++index)
        if (ordered[index].toMap().value("id").toInt() == before) {
            position = index;
            break;
        }
    ordered.insert(position, QVariantMap{{"id", id}});
    const auto hlc = bumpHlc();
    for (int index = 0; index < ordered.size(); ++index)
        if (!write("UPDATE goals SET rank=?,updated_at=? WHERE id=?",
                   {index + 1, hlc, ordered[index].toMap().value("id")}))
            return finish(false);
    return finish(true);
}

bool Planner::saveGoal(int id, const QString &title, const QString &notes, const QString &color,
                       const QString &icon)
{
    if (title.trimmed().isEmpty())
        return fail(tr("Enter a goal name."));
    if (!QColor::isValidColorName(color))
        return fail(tr("Choose a valid goal color."));
    if (id <= 0) {
        const int newId = allocateId("goals");
        return change("INSERT INTO goals (id,title,notes,color,icon,updated_at) VALUES (?,?,?,?,?,?)",
                      {newId, title.trimmed(), notes, color, icon, bumpHlc()});
    }
    return change("UPDATE goals SET title=?, notes=?, color=?, icon=?, updated_at=? WHERE id=?",
                  {title.trimmed(), notes, color, icon, bumpHlc(), id});
}

QVariantMap Planner::colorTags() const
{
    QVariantMap tags;
    for (const auto &row : rows("SELECT color,name FROM color_tags"))
        tags.insert(row.toMap().value("color").toString().toLower(), row.toMap().value("name"));
    return tags;
}

bool Planner::setColorTag(const QString &color, const QString &name)
{
    const QString key = color.toLower();
    const QString clean = name.trimmed();
    if (!QColor::isValidColorName(key))
        return fail(tr("Choose a valid goal color."));
    if (clean.isEmpty()) {
        // Hard delete of a synchronised row — record "deleted at HLC x" first (issue #34).
        const auto hlc = bumpHlc();
        if (!tombstone("color_tags", key, hlc))
            return false;
        return change("DELETE FROM color_tags WHERE color=?", {key});
    }
    if (clean.size() > 40 || clean.contains('\n'))
        return fail(tr("Use a name with 1–40 characters and no line breaks."));
    // Issue #35 phase 2 (M3): the rename must be visible to sync — bump the HLC
    // and stamp the row, like every other synchronised write path.
    const auto hlc = bumpHlc();
    return change("INSERT INTO color_tags (color,name,updated_at) VALUES (?,?,?) "
                  "ON CONFLICT(color) DO UPDATE SET name=excluded.name, updated_at=excluded.updated_at",
                  {key, clean, hlc});
}

bool Planner::archiveGoal(int id, bool archived)
{
    if (!change("UPDATE goals SET archived=?,updated_at=? WHERE id=?", {archived, bumpHlc(), id}))
        return false;
    if (archived)
        pushUndo(tr("Goal completed"), [this, id] {
            return change("UPDATE goals SET archived=0,updated_at=? WHERE id=?", {bumpHlc(), id});
        });
    return true;
}

bool Planner::removeGoal(int id, int destination, bool updatePastWeeks)
{
    if (destination == id)
        return fail(tr("Choose another goal."));
    if (destination > 0 && rows("SELECT id FROM goals WHERE id=? AND archived=0", {destination}).isEmpty())
        return fail(tr("That destination is no longer active. Choose another goal or leave tasks unassigned."));
    if (!write("BEGIN IMMEDIATE"))
        return false;
    const auto weekStartDay = currentDay.addDays(1 - currentDay.dayOfWeek());
    const auto weekStartSecs = weekStartDay.startOfDay(displayZone).toSecsSinceEpoch();
    const QVariant target = destination > 0 ? QVariant(destination) : QVariant();
    const auto hlc = bumpHlc();
    // The goal row itself goes away — leave a tombstone behind (issue #34).
    return finish(write("UPDATE tasks SET goal=?,updated_at=? WHERE goal=?", {target, hlc, id}) &&
                  write("UPDATE sessions SET goal=?,updated_at=? WHERE goal=? AND (? OR started >= ?)",
                        {target, hlc, id, updatePastWeeks, weekStartSecs}) &&
                  write("UPDATE sessions SET goal=NULL,updated_at=? WHERE goal=?", {hlc, id}) &&
                  tombstone("goals", id, hlc) &&
                  write("DELETE FROM goals WHERE id=?", {id}));
}

int Planner::pastWeekSeconds(int id) const
{
    const auto weekStartDay = currentDay.addDays(1 - currentDay.dayOfWeek());
    const auto weekStartSecs = weekStartDay.startOfDay(displayZone).toSecsSinceEpoch();
    return rows("SELECT COALESCE(SUM(MIN(COALESCE(ended, ?), ?) - started), 0) AS seconds FROM sessions "
                "WHERE goal=? AND started < ?",
                {QDateTime::currentSecsSinceEpoch(), weekStartSecs, id, weekStartSecs})
        .value(0).toMap().value("seconds").toInt();
}

QString Planner::noteHtml(const QString &notes) const
{
    if (notes.startsWith("<!DOCTYPE HTML") || notes.startsWith("<html"))
        return notes;
    return notes.toHtmlEscaped().replace('\n', "<br>");
}

QString Planner::lastIconGrapheme(const QString &input) const
{
    const auto text = input.trimmed();
    QTextBoundaryFinder boundary(QTextBoundaryFinder::Grapheme, text);
    boundary.toEnd();
    return text.mid(qMax(0, boundary.toPreviousBoundary()));
}

void Planner::formatNote(QObject *document, int start, int end, const QString &style)
{
    auto *quick = qobject_cast<QQuickTextDocument *>(document);
    if (!quick || !quick->textDocument())
        return;
    auto *doc = quick->textDocument();
    QTextCursor cursor(doc);
    cursor.setPosition(qBound(0, start, doc->characterCount() - 1));
    cursor.setPosition(qBound(0, end, doc->characterCount() - 1), QTextCursor::KeepAnchor);
    if (style == "divider") {
        cursor.setPosition(qBound(0, end, doc->characterCount() - 1));
        cursor.insertHtml(QStringLiteral("<hr/>"));
        return;
    }
    if (style == "checklist") {
        const int first = doc->findBlock(cursor.selectionStart()).blockNumber();
        const int last = doc->findBlock(cursor.selectionEnd()).blockNumber();
        cursor.beginEditBlock();
        for (int number = first; number <= last; ++number) {
            const auto block = doc->findBlockByNumber(number);
            const auto text = block.text();
            if (text.startsWith(QChar(0x2610)) || text.startsWith(QChar(0x2611)))
                continue;
            QTextCursor line(block);
            line.insertText(QString(QChar(0x2610)) + QLatin1Char(' '));
        }
        cursor.endEditBlock();
        return;
    }
    if (style.startsWith("link:")) {
        if (!cursor.hasSelection())
            cursor.select(QTextCursor::WordUnderCursor);
        QTextCharFormat anchor;
        anchor.setAnchor(true);
        anchor.setAnchorHref(style.mid(5));
        anchor.setFontUnderline(true);
        anchor.setForeground(QColor("#7ea6f0"));
        cursor.mergeCharFormat(anchor);
        return;
    }
    if (style == "bullets" || style == "numbers") {
        QTextListFormat list;
        list.setStyle(style == "bullets" ? QTextListFormat::ListDisc : QTextListFormat::ListDecimal);
        cursor.createList(list);
        return;
    }
    if (!cursor.hasSelection())
        cursor.select(QTextCursor::WordUnderCursor);
    const auto current = cursor.charFormat();
    QTextCharFormat format;
    if (style == "bold")
        format.setFontWeight(current.fontWeight() == QFont::Bold ? QFont::Normal : QFont::Bold);
    else if (style == "italic")
        format.setFontItalic(!current.fontItalic());
    else if (style == "strike")
        format.setFontStrikeOut(!current.fontStrikeOut());
    else if (style == "mono")
        format.setFontFamilies({"monospace"});
    else
        return;
    cursor.mergeCharFormat(format);
}

void Planner::toggleCheck(QObject *document, int position)
{
    auto *quick = qobject_cast<QQuickTextDocument *>(document);
    if (!quick || !quick->textDocument())
        return;
    auto *doc = quick->textDocument();
    const auto block = doc->findBlock(qBound(0, position, doc->characterCount() - 1));
    const auto text = block.text();
    if (position > block.position() + 1 || (!text.startsWith(QChar(0x2610)) && !text.startsWith(QChar(0x2611))))
        return;
    QTextCursor cursor(block);
    cursor.setPosition(block.position() + 1, QTextCursor::KeepAnchor);
    cursor.insertText(QString(text.startsWith(QChar(0x2610)) ? QChar(0x2611) : QChar(0x2610)));
}

bool Planner::closeFocus(qint64 at)
{
    const auto ended = at >= 0 ? at : QDateTime::currentSecsSinceEpoch();
    return write("UPDATE sessions SET ended=MAX(started,?),updated_at=? WHERE ended IS NULL",
                 {ended, bumpHlc()});
}

bool Planner::canFocusTask(int id) const
{
    return !rows("SELECT id FROM tasks WHERE id=? AND done=0 AND deleted=0", {id}).isEmpty();
}

bool Planner::startFocus(int id)
{
    const auto intervals = focusIntervalRow(QLatin1String(kFocusIntervalState));
    if (intervals.value("active").toBool() && intervals.value("taskId").toInt() == id)
        return startFocusIntervals(id);   // the interval run owns this task's timer

    if (!write("BEGIN IMMEDIATE"))
        return false;
    if (rows("SELECT id FROM tasks WHERE id=? AND done=0 AND deleted=0", {id}).isEmpty())
        return finish(fail(tr("Choose an open task to focus on.")));
    const auto current = active();
    if (current.value("task").toInt() == id)
        return finish(true);
    // Focusing another task ends a running interval cycle; its booked intervals stay.
    const bool endingIntervals = intervals.value("active").toBool();
    if (endingIntervals && !clearFocusIntervalState())
        return finish(false);
    const auto hlc = bumpHlc();
    const int sessionId = allocateId("sessions");
    const bool saved = finish(closeFocus() &&
                              write("UPDATE tasks SET day=?, clock=CASE WHEN day=? THEN clock ELSE NULL END,updated_at=? "
                                    "WHERE id=?", {today(), today(), hlc, id}) &&
                              write("INSERT INTO sessions (id,task,goal,started,updated_at) SELECT ?,id,goal,?,? FROM tasks WHERE id=?",
                                    {sessionId, QDateTime::currentSecsSinceEpoch(), hlc, id}) &&
                              write("INSERT INTO focus_state VALUES (1,?) "
                                    "ON CONFLICT(singleton) DO UPDATE SET task=excluded.task", {id}));
    if (saved && endingIntervals)
        emit focusIntervalChanged();
    return saved;
}

bool Planner::stopFocus(bool complete)
{
    if (!write("BEGIN IMMEDIATE"))
        return false;
    bookedSessionId = 0;
    appendedOccurrenceId = 0;
    const int id = active().value("task").toInt();
    // Stopping ends the interval run too (issue #74): whatever was worked is
    // booked, nothing is left waiting for an answer. A hand-stopped run is still
    // a run that ended, so it is reported once (issue #88) — unlike the free
    // timer, whose manual stop stays silent because nothing finished.
    const bool endingIntervals = focusIntervalRow(QLatin1String(kFocusIntervalState)).value("active").toBool();
    const auto intervalState = focusIntervalRow(QLatin1String(kFocusIntervalState));
    if (endingIntervals && !clearFocusIntervalState())
        return finish(false);
    const bool saved = finish(id && complete ? updateDone(id, true) : closeFocus(focusNow()));
    if (saved && bookedSessionId > 0)
        pushBookingUndo(id);
    if (saved && endingIntervals) {
        emit focusIntervalChanged();
        emit focusRunEnded(focusRunReport(intervalState));
    }
    return saved;
}

bool Planner::stopCurrentFocus(int sessionId)
{
    if (!write("BEGIN IMMEDIATE"))
        return false;
    const auto current = active();
    if (!sessionId || current.value("sessionId").toInt() != sessionId)
        return finish(fail(tr("The timer changed. Check the current timer and try again.")));
    const qint64 now = focusNow();
    const bool saved = finish(closeFocus(now));
    if (!saved)
        return false;

    // Pausing inside a work interval keeps its remainder, so resuming carries on
    // where it stopped instead of starting the phase over (issue #74).
    auto state = focusIntervalRow(QLatin1String(kFocusIntervalState));
    if (state.value("active").toBool() && state.value("phase").toString() == QLatin1String("work")) {
        const qint64 endsAt = state.value("phaseEndsAt").toLongLong();
        state.insert("paused", true);
        state.insert("remaining", static_cast<int>(qMax(qint64(0), endsAt - now)));
        state.insert("phaseEndsAt", 0);
        state.insert("sessionId", 0);
        if (writeFocusIntervalRow(QLatin1String(kFocusIntervalState), state)) {
            emit focusIntervalChanged();
            emit changed();
        }
    }
    return true;
}

// ---- Focus intervals (issue #74) ------------------------------------------
// An optional Pomodoro layer over the sessions table that already backs the
// free timer. Every work phase closes its own session row on the task; breaks
// book nothing, so the day's total is identical to logging the same time by
// hand. Phases are pinned to absolute target timestamps rather than a countdown,
// which is what keeps a sleeping machine from swallowing minutes: the engine
// chases its own targets and books each phase at exactly its configured length.
//
// State and settings live in two sync_meta key/value rows on purpose. focus_state
// has no column for any of this, and adding one would be a schema delta the issue
// explicitly rules out; sync_meta is local-only (never synced) and every reader
// addresses it by key, so new keys cannot disturb anything.

namespace {
bool focusPhaseLengthsPlausible(int work, int shortBreak, int longBreak, int every)
{
    const auto sane = [](int minutes) { return minutes >= 1 && minutes <= 240; };
    return sane(work) && sane(shortBreak) && sane(longBreak) && every >= 1 && every <= 12;
}
}

qint64 Planner::focusNow() const
{
    return clockOverride >= 0 ? clockOverride : QDateTime::currentSecsSinceEpoch();
}

void Planner::setClockOverride(qint64 epochSeconds)
{
    clockOverride = epochSeconds;
}

void Planner::clearClockOverride()
{
    clockOverride = -1;
}

QVariantMap Planner::focusIntervalRow(const QString &key) const
{
    const auto raw = rows("SELECT value AS v FROM sync_meta WHERE key=?", {key})
        .value(0).toMap().value("v").toString();
    if (raw.isEmpty())
        return {};
    const auto parsed = QJsonDocument::fromJson(raw.toUtf8());
    return parsed.isNull() || !parsed.isObject() ? QVariantMap() : parsed.object().toVariantMap();
}

bool Planner::writeFocusIntervalRow(const QString &key, const QVariantMap &value)
{
    const auto json = QString::fromUtf8(
        QJsonDocument(QJsonObject::fromVariantMap(value)).toJson(QJsonDocument::Compact));
    return write("INSERT INTO sync_meta(key,value) VALUES (?,?) "
                 "ON CONFLICT(key) DO UPDATE SET value=excluded.value", {key, json});
}

bool Planner::clearFocusIntervalState()
{
    return write("DELETE FROM sync_meta WHERE key=?", {QLatin1String(kFocusIntervalState)});
}

QVariantMap Planner::focusIntervalSettingsRow() const
{
    auto settings = focusIntervalRow(QLatin1String(kFocusIntervalSettings));
    const auto fallback = [&](const char *key, int value) {
        const int stored = settings.value(QLatin1String(key)).toInt();
        settings.insert(QLatin1String(key), stored >= 1 ? stored : value);
    };
    fallback("workMinutes", kFocusWorkMinutes);
    fallback("shortBreakMinutes", kFocusShortBreakMinutes);
    fallback("longBreakMinutes", kFocusLongBreakMinutes);
    fallback("longBreakEvery", kFocusLongBreakEvery);
    if (!settings.contains("askBetweenIntervals"))
        settings.insert("askBetweenIntervals", false);
    return settings;
}

QVariantMap Planner::focusIntervalSettings() const
{
    return focusIntervalSettingsRow();
}

bool Planner::setFocusIntervalSettings(int workMinutes, int shortBreakMinutes, int longBreakMinutes,
                                       int longBreakEvery, bool askBetweenIntervals)
{
    if (!focusPhaseLengthsPlausible(workMinutes, shortBreakMinutes, longBreakMinutes, longBreakEvery))
        return fail(tr("Use phase lengths between 1 and 240 minutes and a long break after 1 to 12 intervals."));
    QVariantMap settings;
    settings.insert("workMinutes", workMinutes);
    settings.insert("shortBreakMinutes", shortBreakMinutes);
    settings.insert("longBreakMinutes", longBreakMinutes);
    settings.insert("longBreakEvery", longBreakEvery);
    settings.insert("askBetweenIntervals", askBetweenIntervals);
    if (!writeFocusIntervalRow(QLatin1String(kFocusIntervalSettings), settings))
        return false;
    clearError();
    // A run in progress keeps the phase it is in; the new numbers take effect from
    // the next phase on, which is what startFocusPhase reads.
    emit focusIntervalChanged();
    emit changed();
    return true;
}

QVariantMap Planner::focusIntervals() const
{
    auto state = focusIntervalRow(QLatin1String(kFocusIntervalState));
    if (!state.value("active").toBool())
        return {};
    const auto settings = focusIntervalSettingsRow();
    const int every = settings.value("longBreakEvery").toInt();
    const int completed = state.value("completedWork").toInt();

    // The cycle readout: filled dots out of `every`. During a long break the row
    // is full, because that break is the reward for having completed it.
    const auto phase = state.value("phase").toString();
    state.insert("cycleTotal", every);
    state.insert("cycleDone", phase == QLatin1String("longBreak") ? every : completed % every);

    // Remaining time in the current phase: while paused the saved remainder,
    // otherwise what is left of the target timestamp.
    const qint64 endsAt = state.value("phaseEndsAt").toLongLong();
    const bool waiting = !state.value("pendingNext").toString().isEmpty();
    if (state.value("paused").toBool() || waiting || endsAt <= 0)
        state.insert("remaining", state.value("remaining").toInt());
    else
        state.insert("remaining", static_cast<int>(qMax(qint64(0), endsAt - focusNow())));

    // Focus time already booked by this run — closed rows only, so the number
    // always matches what Review shows for the same span.
    const auto total = rows("SELECT COALESCE(SUM(ended-started),0) AS v FROM sessions "
                            "WHERE task=? AND started>=? AND ended IS NOT NULL",
                            {state.value("taskId").toInt(), state.value("startedAt").toLongLong()})
                           .value(0).toMap().value("v").toLongLong();
    state.insert("accumulated", total);
    return state;
}

bool Planner::startFocusPhase(const QString &phase, qint64 at)
{
    const auto settings = focusIntervalSettingsRow();
    const int minutes = phase == QLatin1String("work") ? settings.value("workMinutes").toInt()
                      : phase == QLatin1String("longBreak") ? settings.value("longBreakMinutes").toInt()
                                                            : settings.value("shortBreakMinutes").toInt();
    auto state = focusIntervalRow(QLatin1String(kFocusIntervalState));
    if (!state.value("active").toBool())
        return fail(tr("No focus intervals are running."));

    int sessionId = 0;
    if (phase == QLatin1String("work")) {
        sessionId = allocateId("sessions");
        if (!write("INSERT INTO sessions (id,task,goal,started,updated_at) SELECT ?,id,goal,?,? FROM tasks WHERE id=?",
                   {sessionId, at, bumpHlc(), state.value("taskId").toInt()}))
            return false;
    }
    state.insert("phase", phase);
    state.insert("phaseEndsAt", at + static_cast<qint64>(minutes) * 60);
    state.insert("paused", false);
    state.insert("remaining", 0);
    state.insert("pendingNext", QString());
    state.insert("sessionId", sessionId);
    if (!writeFocusIntervalRow(QLatin1String(kFocusIntervalState), state))
        return false;
    emit focusIntervalChanged();
    return true;
}

void Planner::endFocusIntervals()
{
    const bool wasRunning = focusIntervalRow(QLatin1String(kFocusIntervalState)).value("active").toBool();
    clearFocusIntervalState();
    if (wasRunning)
        emit focusIntervalChanged();
}

// Issue #88: what a finished run is worth, in the words the message needs. Booked
// time counts closed sessions only — the same total Review shows — and rounds to
// the nearest minute, because "0 min" for a run that really happened reads as an
// error rather than as honesty.
QVariantMap Planner::focusRunReport(const QVariantMap &state) const
{
    const int taskId = state.value("taskId").toInt();
    const auto booked = rows("SELECT COALESCE(SUM(ended-started),0) AS v FROM sessions "
                             "WHERE task=? AND started>=? AND ended IS NOT NULL",
                             {taskId, state.value("startedAt").toLongLong()})
                            .value(0).toMap().value("v").toLongLong();
    QVariantMap report;
    report.insert("mode", QStringLiteral("intervals"));
    report.insert("taskId", taskId);
    report.insert("title", rows("SELECT title FROM tasks WHERE id=?", {taskId}).value(0).toMap()
                              .value("title").toString());
    report.insert("minutes", qMax(1, static_cast<int>((booked + 30) / 60)));
    return report;
}

// ---- Notification de-duplication (issue #88, schema 9) ---------------------
// The table answers one question only: has this kind of message already gone out
// for this task? INSERT OR IGNORE plus the affected-row count is the answer, so
// two ticks in the same minute cannot both claim it.
bool Planner::claimNotification(const QString &kind, int taskId, const QString &day)
{
    if (kind.isEmpty() || taskId <= 0)
        return false;
    QSqlQuery statement(db);
    if (!statement.prepare("INSERT OR IGNORE INTO notified(kind,task,day) VALUES (?,?,?)"))
        return false;
    statement.addBindValue(kind);
    statement.addBindValue(taskId);
    statement.addBindValue(day);
    if (!statement.exec()) {
        qWarning() << "Aion: could not record a notification claim:" << statement.lastError().text();
        return false;
    }
    return statement.numRowsAffected() == 1;
}

void Planner::releaseNotification(const QString &kind, int taskId)
{
    if (kind.isEmpty() || taskId <= 0)
        return;
    write("DELETE FROM notified WHERE kind=? AND task=?", {kind, taskId});
}

void Planner::forgetNotificationsBefore(const QString &day)
{
    if (day.isEmpty())
        return;
    write("DELETE FROM notified WHERE kind='start' AND day<?", {day});
}

bool Planner::startFocusIntervals(int id)
{
    const auto existing = focusIntervalRow(QLatin1String(kFocusIntervalState));
    const bool sameTask = existing.value("active").toBool() && existing.value("taskId").toInt() == id;

    // Play on a running or paused interval, or during its break: never start a
    // plain session beside it, which would double-book the same phase.
    if (sameTask) {
        const auto phase = existing.value("phase").toString();
        if (!existing.value("pendingNext").toString().isEmpty())
            return continueFocusInterval();
        if (phase != QLatin1String("work"))
            return skipFocusIntervalBreak();   // play during a break carries on with the next interval
        if (!existing.value("paused").toBool() && !active().isEmpty())
            return true;                       // already running, nothing to do

        const qint64 now = focusNow();
        if (!write("BEGIN IMMEDIATE"))
            return false;
        const int sessionId = allocateId("sessions");
        auto resumed = existing;
        resumed.insert("paused", false);
        resumed.insert("remaining", 0);
        resumed.insert("phaseEndsAt", now + qMax<qint64>(1, existing.value("remaining").toInt()));
        resumed.insert("sessionId", sessionId);
        const bool saved = finish(write("INSERT INTO sessions (id,task,goal,started,updated_at) "
                                        "SELECT ?,id,goal,?,? FROM tasks WHERE id=?",
                                        {sessionId, now, bumpHlc(), id}) &&
                                  write("INSERT INTO focus_state VALUES (1,?) "
                                        "ON CONFLICT(singleton) DO UPDATE SET task=excluded.task", {id}) &&
                                  writeFocusIntervalRow(QLatin1String(kFocusIntervalState), resumed));
        if (saved)
            emit focusIntervalChanged();
        return saved;
    }

    const qint64 now = focusNow();
    if (!write("BEGIN IMMEDIATE"))
        return false;
    if (rows("SELECT id FROM tasks WHERE id=? AND done=0 AND deleted=0", {id}).isEmpty())
        return finish(fail(tr("Choose an open task to focus on.")));

    // A leftover run (another task, or none at all): close whatever session is
    // open exactly as the free timer would, and start a clean cycle.
    auto state = focusIntervalRow(QLatin1String(kFocusIntervalState));
    const bool hadRun = state.value("active").toBool();
    if (!clearFocusIntervalState())
        return finish(false);
    state.clear();
    state.insert("active", true);
    state.insert("taskId", id);
    state.insert("startedAt", now);
    state.insert("completedWork", 0);

    const auto hlc = bumpHlc();
    const bool saved = finish(closeFocus(now) &&
                              write("UPDATE tasks SET day=?, clock=CASE WHEN day=? THEN clock ELSE NULL END,updated_at=? "
                                    "WHERE id=?", {today(), today(), hlc, id}) &&
                              write("INSERT INTO focus_state VALUES (1,?) "
                                    "ON CONFLICT(singleton) DO UPDATE SET task=excluded.task", {id}) &&
                              writeFocusIntervalRow(QLatin1String(kFocusIntervalState), state) &&
                              startFocusPhase(QStringLiteral("work"), now));
    if (saved && hadRun)
        emit focusIntervalChanged();
    return saved;
}

bool Planner::continueFocusInterval()
{
    const auto state = focusIntervalRow(QLatin1String(kFocusIntervalState));
    if (!state.value("active").toBool())
        return fail(tr("No focus intervals are running."));
    const auto pending = state.value("pendingNext").toString();
    if (pending.isEmpty())
        return fail(tr("Nothing is waiting to be continued."));

    const qint64 now = focusNow();
    if (!write("BEGIN IMMEDIATE"))
        return false;
    // Answering late does not book the time in between: the phase starts now.
    const bool saved = finish(startFocusPhase(pending, now));
    if (saved)
        emit changed();
    return saved;
}

bool Planner::skipFocusIntervalBreak()
{
    const auto state = focusIntervalRow(QLatin1String(kFocusIntervalState));
    if (!state.value("active").toBool())
        return fail(tr("No focus intervals are running."));
    if (state.value("paused").toBool() || !active().isEmpty())
        return fail(tr("An interval is already running."));

    const qint64 now = focusNow();
    if (!write("BEGIN IMMEDIATE"))
        return false;
    const bool saved = finish(startFocusPhase(QStringLiteral("work"), now));
    if (saved)
        emit changed();
    return saved;
}

void Planner::checkFocusInterval()
{
    auto state = focusIntervalRow(QLatin1String(kFocusIntervalState));
    if (!state.value("active").toBool())
        return;
    const qint64 now = focusNow();
    // A paused or unanswered phase waits: nothing advances while the user decides.
    if (state.value("paused").toBool() || !state.value("pendingNext").toString().isEmpty())
        return;
    if (state.value("phaseEndsAt").toLongLong() <= 0 || now < state.value("phaseEndsAt").toLongLong()) {
        // A phase still running: the countdown is derived from the clock, so the UI
        // needs a signal every tick — without it the timer would sit on its start value.
        emit focusIntervalChanged();
        return;
    }

    if (!write("BEGIN IMMEDIATE"))
        return;
    const auto settings = focusIntervalSettingsRow();
    const int every = settings.value("longBreakEvery").toInt();
    const bool ask = settings.value("askBetweenIntervals").toBool();

    // Catch up phase by phase. Each one books against its own target timestamp,
    // so a long sleep still yields full-length intervals and targets that stay
    // chained from the original start instead of drifting to "now".
    int guard = 0;
    bool ok = true;
    bool cycleEnded = false;
    QVariantMap reportState;
    while (ok && ++guard < 64) {
        state = focusIntervalRow(QLatin1String(kFocusIntervalState));
        const auto phase = state.value("phase").toString();
        const qint64 endsAt = state.value("phaseEndsAt").toLongLong();
        if (endsAt <= 0 || now < endsAt)
            break;

        // Issue #88: the closing long break running out is the end of a cycle —
        // that, and not the last focus block, is the moment a Pomodoro run is
        // reported. A catch-up over several cycles reports once.
        if (phase == QLatin1String("longBreak")) {
            cycleEnded = true;
            reportState = state;
        }

        int completed = state.value("completedWork").toInt();
        if (phase == QLatin1String("work")) {
            const int sessionId = state.value("sessionId").toInt();
            ok = write("UPDATE sessions SET ended=MAX(started,?),updated_at=? WHERE id=? AND ended IS NULL",
                       {endsAt, bumpHlc(), sessionId});
            ++completed;
            if (!ok)
                break;
            state.insert("completedWork", completed);
            if (!writeFocusIntervalRow(QLatin1String(kFocusIntervalState), state)) { ok = false; break; }
        }

        const QString next = phase != QLatin1String("work") ? QStringLiteral("work")
                             : completed % every == 0 ? QStringLiteral("longBreak")
                                                      : QStringLiteral("shortBreak");
        if (ask) {
            // Ask mode leaves the decision to the interface: no new phase, and
            // the pending name is what makes the question appear.
            state.insert("pendingNext", next);
            state.insert("phaseEndsAt", 0);
            state.insert("remaining", 0);
            ok = writeFocusIntervalRow(QLatin1String(kFocusIntervalState), state) && ok;
            break;
        }
        ok = startFocusPhase(next, endsAt);
    }

    if (!finish(ok))
        return;
    emit focusIntervalChanged();
    if (cycleEnded)
        emit focusRunEnded(focusRunReport(reportState));
}

bool Planner::saveTime(int id, int taskId, const QString &newTitle, const QString &day,
                       const QString &start, int minutes, int goal, bool preserveTime, int goalScope)
{
    const auto date = QDate::fromString(day, Qt::ISODate);
    const auto time = QTime::fromString(start, "HH:mm");
    if (!date.isValid() || date > currentDay || !time.isValid() ||
        (!preserveTime && (minutes < 1 || minutes > 1440)))
        return fail(tr("Enter a date through today, a start time in HH:MM and 1–1440 minutes."));
    const QDateTime started(date, time, displayZone);
    if (!preserveTime && (!started.isValid() || started.time() != time))
        return fail(tr("That time does not exist on the selected date."));
    if (taskId <= 0 && newTitle.trimmed().isEmpty())
        return fail(tr("Choose a task or enter a title for a new one."));
    if (!write("BEGIN IMMEDIATE"))
        return false;
    const auto previous = rows("SELECT task,goal,started,ended FROM sessions WHERE id=? "
                               "AND ended IS NOT NULL", {id}).value(0).toMap();
    if ((id > 0 || preserveTime) && previous.isEmpty())
        return finish(fail(tr("This time entry is unavailable.")));
    if (taskId <= 0) {
        const int newTaskId = allocateId("tasks");
        if (!write("INSERT INTO tasks(id,title,notes,day,goal,estimate,priority,repeat,done,updated_at) "
                   "VALUES (?,?,'',?,?,0,0,0,1,?)",
                   {newTaskId, newTitle.trimmed(), day, goal > 0 ? QVariant(goal) : QVariant(), bumpHlc()}))
            return finish(false);
        taskId = newTaskId;
    }
    const auto task = rows("SELECT goal, deleted FROM tasks WHERE id=?", {taskId}).value(0).toMap();
    const bool sameTask = !previous.isEmpty() && taskId == previous.value("task").toInt();
    if (task.isEmpty() || (task.value("deleted").toBool() && !sameTask))
        return finish(fail(tr("This task is unavailable.")));
    const qint64 from = preserveTime ? previous.value("started").toLongLong() : started.toSecsSinceEpoch();
    const qint64 ended = preserveTime ? previous.value("ended").toLongLong() : from + minutes * 60;
    if (ended > QDateTime::currentSecsSinceEpoch())
        return finish(fail(tr("A time entry cannot end in the future.")));
    const QVariant assignedGoal = goal < 0 ? task.value("goal") : goal ? QVariant(goal) : QVariant();
    if (goal >= 0 && assignedGoal != task.value("goal")) {
        if (goalScope < 0 || goalScope > 2)
            return finish(fail(tr("Choose which occurrences to update.")));
        const bool deleted = task.value("deleted").toBool();
        if (!deleted && !prepareTaskDetailEdit(taskId, goalScope))
            return finish(false);
        const auto targets = deleted ? QVariantList{QVariantMap{{"id", taskId}}} : scopedTasks(taskId, goalScope);
        if (!writeTaskDetails(targets, {{"goal", goal}}))
            return finish(false);
    }
    const auto hlc = bumpHlc();
    if (id > 0)
        return finish(write("UPDATE sessions SET task=?,goal=?,started=?,ended=?,updated_at=? WHERE id=?",
                            {taskId, assignedGoal, from, ended, hlc, id}));
    const int sessionId = allocateId("sessions");
    return finish(write("INSERT INTO sessions(id,task,goal,started,ended,updated_at) VALUES(?,?,?,?,?,?)",
                        {sessionId, taskId, assignedGoal, from, ended, hlc}));
}

bool Planner::removeTime(int id)
{
    if (!write("BEGIN IMMEDIATE"))
        return false;
    const auto entry = rows("SELECT id,task,goal,started,ended FROM sessions WHERE id=? "
                            "AND ended IS NOT NULL", {id}).value(0).toMap();
    if (entry.isEmpty())
        return finish(fail(tr("This time entry is unavailable.")));
    // Hard delete of a synchronised row — leave a tombstone behind (issue #34).
    if (!finish(tombstone("sessions", id, bumpHlc()) && write("DELETE FROM sessions WHERE id=?", {id})))
        return false;
    if (deletedLogs.size() >= 20)
        deletedLogs.removeFirst();
    deletedLogs.append(entry);
    pushUndo(tr("Log deleted"), [this] { return undoLogDeletion(); });
    emit logDeleted();
    return true;
}

void Planner::pushUndo(const QString &label, std::function<bool()> run)
{
    if (undoStack.size() >= 20)
        undoStack.removeFirst();
    undoStack.append({label, std::move(run)});
    emit undoLogChanged();
    emit undoPushed();
}

bool Planner::undo()
{
    if (undoStack.isEmpty())
        return false;
    const auto entry = undoStack.takeLast();
    const bool restored = entry.second();
    if (!restored)
        undoStack.append(entry);
    emit undoLogChanged();
    return restored;
}

bool Planner::undoLogDeletion()
{
    if (deletedLogs.isEmpty())
        return false;
    const auto entry = deletedLogs.last();
    // The row comes back under its original id and the tombstone goes away, so a
    // future sync sees the delete-and-restore pair as the no-op it is (issue #34).
    if (!write("INSERT INTO sessions(id,task,goal,started,ended,updated_at) "
               "VALUES (?,?,(SELECT id FROM goals WHERE id=?),?,?,?)",
               {entry.value("id"), entry.value("task"), entry.value("goal"), entry.value("started"),
                entry.value("ended"), bumpHlc()}) ||
        !write("DELETE FROM tombstones WHERE tbl='sessions' AND id=?", {entry.value("id").toString()}))
        return false;
    clearError();
    emit changed();
    deletedLogs.removeLast();
    emit undoLogChanged();
    return true;
}

// --- backups (issue #6) -----------------------------------------------------

QString Planner::backupDirPath() const
{
    return QFileInfo(databasePath).absolutePath() + "/backups";
}

QVariantList Planner::listBackups() const
{
    QVariantList items;
    QDir dir(backupDirPath());
    const auto entries = dir.entryInfoList(QDir::Files, QDir::Time);
    for (const auto &entry : entries) {
        if (!validBackupId(entry.fileName()))
            continue;
        QString kind = "auto";
        QFile meta(entry.filePath() + ".meta");
        if (meta.open(QIODevice::ReadOnly)) {
            const QString value = QJsonDocument::fromJson(meta.readAll()).object()
                                      .value("kind").toString();
            if (!value.isEmpty())
                kind = value;
        }
        QVariantMap item;
        item.insert("id", entry.fileName());
        item.insert("dateTime", entry.lastModified());
        // Long date + short time: the combined QDateTime short format
        // abbreviates the year ("12/09/26"), which reads badly in a restore
        // list where age matters.
        const QLocale locale;
        item.insert("label", locale.toString(entry.lastModified().date(), QLocale::LongFormat)
                                 + " " + locale.toString(entry.lastModified().time(), QLocale::ShortFormat));
        item.insert("sizeBytes", static_cast<qlonglong>(entry.size()));
        const auto match = backupNameRegex().match(entry.fileName());
        item.insert("schemaVersion", match.captured(1).toInt());
        item.insert("kind", kind);
        items.append(item);
    }
    std::sort(items.begin(), items.end(), [](const QVariant &left, const QVariant &right) {
        const auto whenLeft = left.toMap().value("dateTime").toDateTime();
        const auto whenRight = right.toMap().value("dateTime").toDateTime();
        if (whenLeft != whenRight)
            return whenLeft > whenRight; // newest first
        return left.toMap().value("id").toString() > right.toMap().value("id").toString();
    });
    return items;
}

QVariantList Planner::backups() const
{
    return listBackups();
}

bool Planner::createBackup(const QString &kind, QString *fileName, QString *message)
{
    auto report = [message](const QString &text) { if (message) *message = text; };
    if (!db.isOpen() && !db.open()) {
        report(db.lastError().text());
        return false;
    }
#if !defined(Q_OS_WIN)
    const BackupUmask ownerOnly; // covers mkpath and VACUUM INTO alike
#endif
    const QDir dataDir(QFileInfo(databasePath).absolutePath());
    const QString dirPath = backupDirPath();
    if (!QFileInfo::exists(dirPath)) {
        if (!dataDir.mkpath("backups")) {
            report(tr("Could not create %1.").arg(dirPath));
            return false;
        }
        // Owner-only right after creation, regardless of the shell umask
        // (security checklist B, #5).
        if (!QFile::setPermissions(dirPath, QFileDevice::ReadOwner | QFileDevice::WriteOwner
                                               | QFileDevice::ExeOwner)) {
            report(tr("Could not restrict permissions on %1.").arg(dirPath));
            return false;
        }
    }

    const int version = rows("PRAGMA user_version").value(0).toMap().value("user_version").toInt();
    const QString base = QStringLiteral("planner-%1-v%2")
                             .arg(QDateTime::currentDateTime().toString("yyyy-MM-dd_HHmm"))
                             .arg(version);
    QString name = base + ".sqlite3";
    for (int suffix = 2; QFileInfo::exists(dirPath + "/" + name); ++suffix)
        name = base + "-" + QString::number(suffix) + ".sqlite3";
    const QString target = dirPath + "/" + name;

    // VACUUM INTO snapshots the live connection transactionally and folds the
    // WAL in, so the copy holds every committed row (the `cp` trap avoided).
    const auto vacuumed = query(db, QStringLiteral("VACUUM INTO '%1'").arg(escapeSqlPath(target)), {});
    if (!vacuumed.isActive()) {
        QFile::remove(target);
        report(vacuumed.lastError().text());
        return false;
    }
    QFile snapshot(target);
    snapshot.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);

    // Read the fresh file back: a snapshot that fails integrity_check is
    // deleted and reported — never counted as a backup.
    QString problem = QStringLiteral("the integrity check did not run"); // any non-"ok" value rejects
    {
        const auto checkName = QUuid::createUuid().toString();
        { // the handle must die before removeDatabase or Qt warns
            auto check = QSqlDatabase::addDatabase("QSQLITE", checkName);
            check.setDatabaseName(target);
            check.setConnectOptions("QSQLITE_OPEN_READONLY");
            if (check.open()) {
                QSqlQuery pragma(check);
                if (pragma.exec("PRAGMA integrity_check") && pragma.next())
                    problem = pragma.value(0).toString();
                check.close();
            } else {
                problem = check.lastError().text();
            }
        }
        QSqlDatabase::removeDatabase(checkName);
    }
    if (problem != "ok") {
        QFile::remove(target);
        report(tr("The new backup failed its integrity check: %1").arg(problem));
        return false;
    }

    QFile meta(target + ".meta");
    if (meta.open(QIODevice::WriteOnly)) {
        meta.write(QJsonDocument(QJsonObject{{"kind", kind}}).toJson(QJsonDocument::Compact));
        meta.close();
        meta.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    }

    rotateBackups(); // only reached on success: failed attempts never delete anything
    if (fileName)
        *fileName = name;
    emit backupsChanged();
    return true;
}

void Planner::rotateBackups() const
{
    int automatic = 0;
    int keptByUser = 0;
    for (const auto &value : listBackups()) { // newest first
        const auto item = value.toMap();
        const QString kind = item.value("kind").toString();
        const bool userMade = kind == "manual" || kind == "pre-restore";
        if (userMade ? ++keptByUser > 5 : ++automatic > 10) {
            QFile::remove(backupDirPath() + "/" + item.value("id").toString());
            QFile::remove(backupDirPath() + "/" + item.value("id").toString() + ".meta");
        }
    }
}

void Planner::backupNow()
{
    QTimer::singleShot(0, this, [this] {
        QString name;
        QString message;
        const bool ok = createBackup("manual", &name, &message);
        emit backupFinished(ok, message);
    });
}

void Planner::checkDayRollover()
{
    const QDate day = QDateTime::currentDateTimeUtc().toTimeZone(displayZone).date();
    if (day == currentDay)
        return;
    currentDay = day;
    emit dayChanged();
    ensureDailyBackup();
}

void Planner::ensureDailyBackup()
{
    if (!initialized)
        return;
    const auto newest = listBackups();
    if (!newest.isEmpty()) {
        const auto when = newest.first().toMap().value("dateTime").toDateTime();
        if (when.isValid() && when.secsTo(QDateTime::currentDateTime()) < 24 * 3600)
            return; // backed up within the last day
    }
    QString name;
    QString message;
    if (!createBackup("auto", &name, &message)) {
        fail(message);
        emit backupFinished(false, message);
    }
}

bool Planner::restoreBackup(const QString &id)
{
    // Only well-formed names from the backup folder — never a path.
    if (!validBackupId(id))
        return fail(tr("Unknown backup: %1").arg(id));
    const QString source = backupDirPath() + "/" + id;
    if (!QFile::exists(source))
        return fail(tr("Backup %1 is gone.").arg(id));
    if (!db.isOpen() && !db.open()) // a restore may follow one that closed the database
        return fail(db.lastError().text());

    // Validate the copy before touching anything: integrity and schema.
    QString problem = QStringLiteral("the integrity check did not run"); // any non-"ok" value rejects
    int version = -1;
    {
        const auto checkName = QUuid::createUuid().toString();
        { // the handle must die before removeDatabase or Qt warns
            auto check = QSqlDatabase::addDatabase("QSQLITE", checkName);
            check.setDatabaseName(source);
            check.setConnectOptions("QSQLITE_OPEN_READONLY");
            if (check.open()) {
                QSqlQuery pragma(check);
                if (pragma.exec("PRAGMA integrity_check") && pragma.next())
                    problem = pragma.value(0).toString();
                QSqlQuery schema(check);
                if (schema.exec("PRAGMA user_version") && schema.next())
                    version = schema.value(0).toInt();
                check.close();
            } else {
                problem = check.lastError().text();
            }
        }
        QSqlDatabase::removeDatabase(checkName);
    }
    if (problem != "ok" || version < 0)
        return fail(tr("That backup is damaged and cannot be restored: %1").arg(problem));
    const int currentVersion = rows("PRAGMA user_version").value(0).toMap().value("user_version").toInt();
    if (version > currentVersion)
        return fail(tr("This backup comes from a newer Aion version and cannot be restored."));

    // The state being replaced becomes the undo copy; no swap without it.
    QString preName;
    QString preMessage;
    if (!createBackup("pre-restore", &preName, &preMessage))
        return fail(preMessage);

    db.close();
    QFile::remove(databasePath + "-wal"); // a stale WAL beside a restored DB corrupts it
    QFile::remove(databasePath + "-shm");
    const QString staged = databasePath + ".restoring";
    QFile::remove(staged);
    if (!QFile::copy(source, staged)) {
        fail(tr("Could not stage the backup for restore."));
        db.open();
        return false;
    }
    QFile::setPermissions(staged, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    if (!QFile::remove(databasePath) || !QFile::rename(staged, databasePath)) {
        QFile::remove(staged);
        fail(tr("Could not replace the database while restoring."));
        db.open();
        return false;
    }

    QFile marker(backupDirPath() + "/.last-restore.json");
    if (marker.open(QIODevice::WriteOnly)) {
        marker.write(QJsonDocument(QJsonObject{
            {"id", id},
            {"at", QDateTime::currentDateTimeUtc().toString(Qt::ISODate)}}).toJson(QJsonDocument::Compact));
        marker.close();
        marker.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    }

    emit backupsChanged();
    emit restartRequested(); // main.cpp relaunches after the window closes (update path)
    return true;
}

QString Planner::backupDirectory() const
{
    const QString dirPath = backupDirPath();
    if (!QFileInfo::exists(dirPath)) {
        QDir(QFileInfo(databasePath).absolutePath()).mkpath("backups");
        QFile::setPermissions(dirPath, QFileDevice::ReadOwner | QFileDevice::WriteOwner
                                          | QFileDevice::ExeOwner);
    }
    return dirPath;
}

bool Planner::openBackupFolder()
{
    return FolderOpener().open(backupDirectory()) == FolderOpener::Status::Opened;
}

QVariantMap Planner::takeRestoreNotice()
{
    const QString marker = backupDirPath() + "/.last-restore.json";
    QFile file(marker);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    const auto object = QJsonDocument::fromJson(file.readAll()).object();
    file.close();
    QFile::remove(marker); // the banner is shown exactly once after the restart
    const QString id = object.value("id").toString();
    QVariantMap notice{{"id", id}};
    QString label;
    for (const auto &value : listBackups()) {
        const auto item = value.toMap();
        if (item.value("id").toString() == id)
            label = item.value("label").toString();
    }
    notice.insert("label", label.isEmpty() ? id : label);
    return notice;
}
