// Tests for automatic data backup and restore (GitHub issue #6).
//
// Every case is derived from the issue and the idea concept, not from an
// implementation: snapshots must come out of the live connection with all
// committed rows (the WAL trap), files must be 600/700 regardless of umask,
// rotation keeps exactly 10 automatic + 5 manual/pre-restore copies, restore
// validates integrity and schema version before swapping, and a migration is
// only allowed to run after its pre-migration backup exists.

#include "planner.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QtTest>

#include <fcntl.h>
#include <sys/stat.h>
#include <ctime>

namespace {

const QRegularExpression backupNamePattern(
    QStringLiteral("^planner-\\d{4}-\\d{2}-\\d{2}_\\d{4}-v\\d+(-\\d+)?\\.sqlite3$"));

int rawConnectionId = 0;

// Opens the file on its own connection, runs a block against it, then closes
// and removes the connection again.
template <class Run>
bool withRaw(const QString &path, Run &&run, bool readOnly = false)
{
    const auto name = QStringLiteral("raw%1").arg(++rawConnectionId);
    bool opened;
    {
        auto db = QSqlDatabase::addDatabase("QSQLITE", name);
        db.setDatabaseName(path);
        if (readOnly)
            db.setConnectOptions("QSQLITE_OPEN_READONLY");
        opened = db.open();
        if (opened)
            run(QSqlDatabase::database(name, false));
    }
    QSqlDatabase::removeDatabase(name);
    return opened;
}

long long countRows(const QString &path, const QString &table)
{
    long long count = -1;
    withRaw(path, [&](const QSqlDatabase &db) {
        QSqlQuery result(db);
        if (result.exec("SELECT COUNT(*) FROM " + table) && result.next())
            count = result.value(0).toLongLong();
    });
    return count;
}

int schemaVersion(const QString &path)
{
    int version = -1;
    withRaw(path, [&](const QSqlDatabase &db) {
        QSqlQuery result(db);
        if (result.exec("PRAGMA user_version") && result.next())
            version = result.value(0).toInt();
    });
    return version;
}

QStringList backupFiles(const QString &dir)
{
    QDir backups(dir);
    QStringList names;
    const auto entries = backups.entryInfoList(QDir::Files, QDir::Time); // newest first
    for (const auto &entry : entries)
        if (backupNamePattern.match(entry.fileName()).hasMatch())
            names.append(entry.fileName());
    return names;
}

int backupCount(const QString &dir) { return backupFiles(dir).size(); }

bool touchModified(const QString &path, const QDateTime &when)
{
    timespec times[2]; // NOLINT(misc-redundant-expression): pair for utimensat
    times[0].tv_sec = when.toSecsSinceEpoch();
    times[0].tv_nsec = 0;
    times[1] = times[0];
    return utimensat(AT_FDCWD, path.toLocal8Bit().constData(), times, 0) == 0;
}

QString backupsDirOf(const QTemporaryDir &directory)
{
    return directory.path() + "/backups";
}

// Plants a file in the backup folder by hand so restore can be pointed at
// files the app never wrote (new schema versions, garbage content).
QString plantFile(const QString &dir, const QString &name, const QByteArray &content = {})
{
    QDir().mkpath(dir);
    const auto path = dir + "/" + name;
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return {};
    file.write(content);
    file.close();
    return path;
}

QVariantMap backupEntry(const Planner &planner, const QString &id)
{
    for (const auto &value : planner.backups()) {
        const auto entry = value.toMap();
        if (entry.value("id").toString() == id)
            return entry;
    }
    return {};
}

QString firstOfKind(const Planner &planner, const QString &kind)
{
    for (const auto &value : planner.backups()) {
        const auto entry = value.toMap();
        if (entry.value("kind").toString() == kind)
            return entry.value("id").toString();
    }
    return {};
}

} // namespace

class BackupTests : public QObject
{
    Q_OBJECT

private slots:
    void freshStartCreatesAutoBackupAndKeepsRecentOne();
    void staleBackupTriggersNewAutoBackup();
    void backupNowSnapshotsLiveDataIncludingWal();
    void backupFilesIgnoreTheShellUmask();
    void rotationKeepsTenAutoBackups();
    void rotationKeepsFiveManualBackups();
    void failedBackupReportsAndKeepsExistingOnes();
    void migrationOnlyRunsAfterItsPreBackupExists();
    void restoreRejectsUnknownPathNames();
    void restoreRejectsNewerSchemaVersion();
    void restoreRejectsCorruptedBackup();
    void restoreSwapsDataAndKeepsUndoCopy();
    void backupsListCarriesFullMetadata();
    void germanTranslationsCoverEveryNewString();

private:
    static QVariantMap waitForFinishedBackup(QSignalSpy &spy);
};

QVariantMap BackupTests::waitForFinishedBackup(QSignalSpy &spy)
{
    QVariantMap result;
    if (!spy.wait(5000)) { // no QVERIFY here: the macros must not return from a value function
        result.insert("ok", false);
        result.insert("message", QStringLiteral("backupFinished never fired within 5 s"));
        return result;
    }
    result.insert("ok", spy.at(0).at(0).toBool());
    result.insert("message", spy.at(0).at(1).toString());
    return result;
}

// Acceptance criterion 1 (auto part) + edge case "first start of a day":
// opening the app without any backup creates one right away, while a backup
// newer than 24 h suppresses another one on the next start.
void BackupTests::freshStartCreatesAutoBackupAndKeepsRecentOne()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto backups = backupsDirOf(directory);
    {
        Planner planner(directory.filePath("planner.sqlite3"));
        QVERIFY(planner.ready());
        // The version stamp in the name is the schema of the database being backed up,
        // read from the live file so this stays true across future schema bumps.
        const int head = schemaVersion(directory.filePath("planner.sqlite3"));
        QTRY_COMPARE_WITH_TIMEOUT(backupCount(backups), 1, 5000);
        const auto name = backupFiles(backups).first();
        QVERIFY2(backupNamePattern.match(name).hasMatch(), qUtf8Printable(name));
        QVERIFY2(name.contains(QStringLiteral("-v%1.").arg(head)), qUtf8Printable(name)); // schema version in the file name
        const auto entry = backupEntry(planner, name);
        QVERIFY(!entry.isEmpty());
        QCOMPARE(entry.value("kind").toString(), QString("auto"));
        QCOMPARE(entry.value("schemaVersion").toInt(), head);
    }
    {
        Planner restarted(directory.filePath("planner.sqlite3"));
        QVERIFY(restarted.ready());
        QTest::qWait(200); // any scheduled auto backup would fire within this window
        QCOMPARE(backupCount(backups), 1);
        for (const auto &value : restarted.backups())
            QVERIFY(value.toMap().value("kind").toString() != "pre-migration");
    }
}

// Acceptance criterion 1 / edge case "hasn't been opened in a long time":
// the first start after the newest backup grew older than 24 h backs up again.
void BackupTests::staleBackupTriggersNewAutoBackup()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto backups = backupsDirOf(directory);
    {
        Planner planner(directory.filePath("planner.sqlite3"));
        QVERIFY(planner.ready());
        QTRY_COMPARE_WITH_TIMEOUT(backupCount(backups), 1, 5000);
    }
    for (const auto &name : backupFiles(backups))
        QVERIFY(touchModified(backups + "/" + name, QDateTime::currentDateTime().addSecs(-25 * 3600)));
    {
        Planner restarted(directory.filePath("planner.sqlite3"));
        QVERIFY(restarted.ready());
        QTRY_COMPARE_WITH_TIMEOUT(backupCount(backups), 2, 5000);
    }
}

// Acceptance criterion 2 — the WAL trap. The database runs in WAL mode so
// fresh rows live only in planner.sqlite3-wal; a snapshot of the live
// connection must still contain them, and it must pass integrity_check.
void BackupTests::backupNowSnapshotsLiveDataIncludingWal()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto path = directory.filePath("planner.sqlite3");
    withRaw(path, [](const QSqlDatabase &db) { // WAL mode is persistent per file
        QSqlQuery(db).exec("PRAGMA journal_mode=WAL");
    });

    Planner planner(path);
    QVERIFY(planner.ready());
    QVERIFY(planner.saveTask(0, {{"title", "Snapshot task"}, {"day", planner.today()}}));
    QVERIFY(planner.saveTask(0, {{"title", "Timed task"}, {"day", planner.today()}}));
    const auto timed = planner.tasks().last().toMap().value("id").toInt();
    // Issue #23: saveTime refuses entries that end in the future (real app
    // behaviour), so a hard-coded "10:00 + 30 min" failed whenever the suite
    // ran before 10:30. Derive the entry from the current instant instead —
    // started two hours ago, thirty minutes long, so it always ends in the
    // past no matter where the wall clock stands. Day and clock time come
    // from the same QDateTime: across a midnight boundary they move together
    // and the passed day stays consistent with the time it carries.
    const auto timedStart = QDateTime::currentDateTime().addSecs(-2 * 3600);
    QVERIFY(planner.saveTime(0, timed, {}, timedStart.date().toString(Qt::ISODate),
                             QLocale::c().toString(timedStart.time(), "HH:mm"), 30));
    QVERIFY(QFile::exists(path + "-wal")); // the new rows really live in the WAL right now

    QSignalSpy finished(&planner, &Planner::backupFinished);
    planner.backupNow();
    const auto result = waitForFinishedBackup(finished);
    QVERIFY2(result.value("ok").toBool(), qUtf8Printable(result.value("message").toString()));

    // The first start already made its automatic snapshot; backupNow adds a
    // second one. The manual copy is the one produced through this call.
    QTRY_COMPARE_WITH_TIMEOUT(backupCount(backupsDirOf(directory)), 2, 5000);
    QString manualName;
    for (const auto &value : planner.backups()) {
        const auto item = value.toMap();
        if (item.value("kind").toString() == "manual")
            manualName = item.value("id").toString();
    }
    QVERIFY(!manualName.isEmpty());
    const auto snapshot = backupsDirOf(directory) + "/" + manualName;
    bool integrityOk = false; // integrity_check on the finished file, as the app must do
    withRaw(snapshot, [&](const QSqlDatabase &db) {
        QSqlQuery check(db);
        if (check.exec("PRAGMA integrity_check") && check.next())
            integrityOk = check.value(0).toString() == "ok";
    }, true);
    QVERIFY2(integrityOk, qUtf8Printable(snapshot));

    long long liveTasks = -1;
    long long liveSessions = -1;
    withRaw(path, [&](const QSqlDatabase &db) {
        QSqlQuery tasks(db);
        if (tasks.exec("SELECT COUNT(*) FROM tasks") && tasks.next())
            liveTasks = tasks.value(0).toLongLong();
        QSqlQuery sessions(db);
        if (sessions.exec("SELECT COUNT(*) FROM sessions") && sessions.next())
            liveSessions = sessions.value(0).toLongLong();
    });
    QVERIFY(liveTasks >= 2);
    QVERIFY(liveSessions >= 1);
    QCOMPARE(countRows(snapshot, "tasks"), liveTasks);
    QCOMPARE(countRows(snapshot, "sessions"), liveSessions);
}

// Blocking security checklist section B (issue #5 lesson): backups must be
// owner-only even when the shell umask would allow world access.
void BackupTests::backupFilesIgnoreTheShellUmask()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto backups = backupsDirOf(directory);
    const mode_t previousUmask = umask(002); // the dangerous default from issue #5
    {
        Planner planner(directory.filePath("planner.sqlite3"));
        QVERIFY(planner.ready());
        QSignalSpy finished(&planner, &Planner::backupFinished);
        planner.backupNow();
        const auto result = waitForFinishedBackup(finished);
        QVERIFY2(result.value("ok").toBool(), qUtf8Printable(result.value("message").toString()));
    }
    umask(previousUmask);
    // On Unix Qt reports every owner bit twice (Owner + User alias), so a
    // real 0600 reads back as ReadOwner|WriteOwner|ReadUser|WriteUser. What
    // matters is that no group or other bits are ever set.
    const auto ownerOnly = [](QFileDevice::Permissions permissions) {
        return (permissions & ~(QFileDevice::ReadOwner | QFileDevice::WriteOwner
                                | QFileDevice::ExeOwner | QFileDevice::ReadUser
                                | QFileDevice::WriteUser | QFileDevice::ExeUser)) == 0;
    };
    const auto files = backupFiles(backups);
    QVERIFY(!files.isEmpty());
    for (const auto &name : files) {
        const QFileInfo info(backups + "/" + name);
        QVERIFY2(ownerOnly(info.permissions()), qPrintable(name));
        QVERIFY(info.permissions() & QFileDevice::ReadOwner);
        QVERIFY(info.permissions() & QFileDevice::WriteOwner);
    }
    const QFileInfo dirInfo(backups);
    QVERIFY(dirInfo.exists());
    QVERIFY(ownerOnly(dirInfo.permissions()));
    QVERIFY(dirInfo.permissions() & QFileDevice::ExeOwner); // needed to list the folder
}

// Acceptance criterion 3 (automatic bucket): exactly the ten newest automatic
// backups survive, and since rotation only runs after a backup succeeded the
// three oldest must be gone while all ten survivors are the ten newest.
void BackupTests::rotationKeepsTenAutoBackups()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto path = directory.filePath("planner.sqlite3");
    const auto backups = backupsDirOf(directory);
    QDateTime stamp = QDateTime::currentDateTime().addSecs(-40 * 3600);
    for (int round = 0; round < 13; ++round) {
        stamp = stamp.addSecs(60); // strictly increasing, always older than 24 h
        const QStringList prior = backupFiles(backups);
        auto newestArrival = [&prior, &backups] {
            for (const auto &name : backupFiles(backups))
                if (!prior.contains(name))
                    return name;
            return QString();
        };
        {
            Planner planner(path);
            QVERIFY(planner.ready());
            QTRY_VERIFY_WITH_TIMEOUT(!newestArrival().isEmpty(), 5000);
        }
        QVERIFY(touchModified(backups + "/" + newestArrival(), stamp));
    }
    QCOMPARE(backupCount(backups), 10);
    QDateTime oldest = QDateTime::currentDateTime().addYears(1);
    for (const auto &name : backupFiles(backups))
        oldest = qMin(oldest, QFileInfo(backups + "/" + name).lastModified());
    // the three dropped files were the oldest stamps: -40h+60s .. -40h+180s
    QVERIFY2(qAbs(oldest.secsTo(stamp.addSecs(-9 * 60))) <= 2, qPrintable(oldest.toString()));
}

// Acceptance criterion 3 (manual bucket): manual snapshots keep their own
// quota of five and never eat into the automatic ones.
void BackupTests::rotationKeepsFiveManualBackups()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    const auto backups = backupsDirOf(directory);
    QTRY_COMPARE_WITH_TIMEOUT(backupCount(backups), 1, 5000); // one automatic from startup
    for (int round = 0; round < 7; ++round) {
        QSignalSpy finished(&planner, &Planner::backupFinished);
        planner.backupNow();
        const auto result = waitForFinishedBackup(finished);
        QVERIFY2(result.value("ok").toBool(), qUtf8Printable(result.value("message").toString()));
    }
    int manual = 0;
    int automatic = 0;
    for (const auto &value : planner.backups()) {
        const auto kind = value.toMap().value("kind").toString();
        if (kind == "manual") ++manual;
        else if (kind == "auto") ++automatic;
    }
    QCOMPARE(manual, 5);
    QCOMPARE(automatic, 1);
}

// Edge case "disk full / IO error": the failure is reported through the
// signal, existing backups stay untouched, nothing crashes.
void BackupTests::failedBackupReportsAndKeepsExistingOnes()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    const auto dir = backupsDirOf(directory);
    QTRY_COMPARE_WITH_TIMEOUT(backupCount(dir), 1, 5000);

    QVERIFY(QFile::setPermissions(dir, QFileDevice::ReadOwner | QFileDevice::ExeOwner));
    QSignalSpy finished(&planner, &Planner::backupFinished);
    planner.backupNow();
    const auto result = waitForFinishedBackup(finished);
    QVERIFY(!result.value("ok").toBool());
    QVERIFY(!result.value("message").toString().isEmpty());
    QCOMPARE(backupCount(dir), 1); // old backups survive a failed attempt

    QVERIFY(QFile::setPermissions(dir,
        QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
    QSignalSpy retry(&planner, &Planner::backupFinished);
    planner.backupNow();
    const auto recovered = waitForFinishedBackup(retry);
    QVERIFY2(recovered.value("ok").toBool(), qUtf8Printable(recovered.value("message").toString()));
    QCOMPARE(backupCount(dir), 2);
}

// Acceptance criterion 1 (migration part): opening a v5 database must create
// the pre-migration backup first — with the old version in its name — and
// only then upgrade to v6. A fresh database never produces one.
void BackupTests::migrationOnlyRunsAfterItsPreBackupExists()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto path = directory.filePath("planner.sqlite3");
    const auto backups = backupsDirOf(directory);
    {
        Planner planner(path);
        QVERIFY(planner.ready());
        QVERIFY(planner.saveTask(0, {{"title", "Legacy task"}, {"day", planner.today()}}));
        QTRY_COMPARE_WITH_TIMEOUT(backupCount(backups), 1, 5000); // startup backup before rewinding
    }
    const int baseline = backupCount(backups);
    { // rewind the schema to v5 exactly like a pre-upgrade installation
        bool dropped = false;
        withRaw(path, [&](const QSqlDatabase &db) {
            QSqlQuery drop(db);
            // Drop everything that arrived after v5 — including issue #34's columns —
            // so the ladder really replays the v6 and v7 ALTER steps.
            dropped = drop.exec("ALTER TABLE tasks DROP COLUMN repeat_schedule")
                && drop.exec("ALTER TABLE tasks DROP COLUMN sort_key")
                && drop.exec("ALTER TABLE tasks DROP COLUMN updated_at")
                && drop.exec("ALTER TABLE goals DROP COLUMN updated_at")
                && drop.exec("ALTER TABLE sessions DROP COLUMN updated_at")
                && drop.exec("ALTER TABLE color_tags DROP COLUMN updated_at");
            QSqlQuery version(db);
            dropped = dropped && version.exec("PRAGMA user_version=5");
        });
        QVERIFY(dropped);
    }
    QCOMPARE(schemaVersion(path), 5);

    Planner upgraded(path);
    QVERIFY(upgraded.ready());
    // Upgraded to the head of the ladder — derived, not hardcoded, so a future
    // bump keeps proving "the migration lands on the current version".
    int head = -1;
    {
        QTemporaryDir fresh;
        Planner freshPlanner(fresh.filePath("planner.sqlite3"));
        QVERIFY(freshPlanner.ready());
        head = schemaVersion(fresh.filePath("planner.sqlite3"));
    }
    QVERIFY(head >= 6);
    QCOMPARE(schemaVersion(path), head);

    const auto preMigrationId = firstOfKind(upgraded, "pre-migration");
    QVERIFY2(!preMigrationId.isEmpty(), "a pre-migration backup must exist");
    QVERIFY2(preMigrationId.contains("-v5."), qUtf8Printable(preMigrationId));
    QCOMPARE(countRows(backups + "/" + preMigrationId, "tasks"), 1LL);
    QCOMPARE(backupCount(backups), baseline + 1); // no extra backups from the upgrade
    QCOMPARE(countRows(path, "tasks"), 1LL);      // live data survived the migration
}

void BackupTests::restoreRejectsUnknownPathNames()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.saveTask(0, {{"title", "Alpha"}, {"day", planner.today()}}));
    QVERIFY(!planner.restoreBackup("does-not-exist.sqlite3"));
    QVERIFY(!planner.restoreBackup("../planner.sqlite3"));
    QVERIFY(!planner.restoreBackup("/tmp/evil.sqlite3"));
    QVERIFY(!planner.restoreBackup("sub/../x.sqlite3"));
    QCOMPARE(countRows(directory.filePath("planner.sqlite3"), "tasks"), 1LL);
}

// Acceptance criterion 5: a backup from a newer schema is refused with a
// clear message, and refusing must not touch any data.
void BackupTests::restoreRejectsNewerSchemaVersion()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto path = directory.filePath("planner.sqlite3");
    Planner planner(path);
    QVERIFY(planner.ready());
    QVERIFY(planner.saveTask(0, {{"title", "Alpha"}, {"day", planner.today()}}));
    QSignalSpy finished(&planner, &Planner::backupFinished);
    planner.backupNow();
    QVERIFY(waitForFinishedBackup(finished).value("ok").toBool());

    // One schema above this build — derived, so the refusal keeps being proven
    // after future version bumps.
    const int futureVersion = schemaVersion(path) + 1;
    const auto futureName = QStringLiteral("planner-2030-01-01_1200-v%1.sqlite3").arg(futureVersion);
    const auto future = plantFile(backupsDirOf(directory), futureName);
    QVERIFY(!future.isEmpty());
    withRaw(future, [&](const QSqlDatabase &db) { QSqlQuery(db).exec(QStringLiteral("PRAGMA user_version=%1").arg(futureVersion)); });

    const int before = backupCount(backupsDirOf(directory));
    QVERIFY(!planner.restoreBackup(futureName));
    QVERIFY(planner.error().contains("newer", Qt::CaseInsensitive));
    QCOMPARE(backupCount(backupsDirOf(directory)), before); // no pre-restore copy was made
    QCOMPARE(countRows(path, "tasks"), 1LL);
    QVERIFY(QFile::remove(future));
}

// A snapshot that fails integrity_check must never be swapped in.
void BackupTests::restoreRejectsCorruptedBackup()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto path = directory.filePath("planner.sqlite3");
    Planner planner(path);
    QVERIFY(planner.ready());
    QVERIFY(planner.saveTask(0, {{"title", "Alpha"}, {"day", planner.today()}}));
    plantFile(backupsDirOf(directory), "planner-2025-01-01_1200-v6.sqlite3",
              QByteArray("this is not a database at all, really"));
    QVERIFY(!planner.restoreBackup("planner-2025-01-01_1200-v6.sqlite3"));
    QCOMPARE(countRows(path, "tasks"), 1LL);
}

// Acceptance criterion 4 end-to-end (minus the window close, which the
// regression suite covers): restore swaps in the snapshot, keeps the previous
// state as a pre-restore backup, removes -wal/-shm, asks for a restart, and
// the undo copy restores forward again.
void BackupTests::restoreSwapsDataAndKeepsUndoCopy()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto path = directory.filePath("planner.sqlite3");
    withRaw(path, [](const QSqlDatabase &db) { // WAL mode so -wal must be cleaned up
        QSqlQuery(db).exec("PRAGMA journal_mode=WAL");
    });
    Planner planner(path);
    QVERIFY(planner.ready());
    QVERIFY(planner.saveTask(0, {{"title", "Alpha"}, {"day", planner.today()}}));
    QSignalSpy backupDone(&planner, &Planner::backupFinished);
    planner.backupNow();
    QVERIFY(waitForFinishedBackup(backupDone).value("ok").toBool());
    const auto snapshotId = backupFiles(backupsDirOf(directory)).first();

    QVERIFY(planner.saveTask(0, {{"title", "Beta"}, {"day", planner.today()}}));
    QVERIFY(QFile::exists(path + "-wal"));

    QSignalSpy restartRequested(&planner, &Planner::restartRequested);
    QVERIFY(planner.restoreBackup(snapshotId));
    QCOMPARE(restartRequested.count(), 1);

    QCOMPARE(countRows(path, "tasks"), 1LL); // only Alpha is live again
    QVERIFY(!QFile::exists(path + "-wal"));
    QVERIFY(!QFile::exists(path + "-shm"));

    const auto preRestoreId = firstOfKind(planner, "pre-restore");
    QVERIFY2(!preRestoreId.isEmpty(), "the previous state must be kept as a pre-restore backup");
    QCOMPARE(countRows(backupsDirOf(directory) + "/" + preRestoreId, "tasks"), 2LL);

    // the undo copy restores forward: Beta is back
    QSignalSpy restartAgain(&planner, &Planner::restartRequested);
    QVERIFY(planner.restoreBackup(preRestoreId));
    QCOMPARE(restartAgain.count(), 1);
    QCOMPARE(countRows(path, "tasks"), 2LL);

    // after the simulated restart the app offers a one-shot notice
    Planner restarted(path);
    QVERIFY(restarted.ready());
    const auto notice = restarted.takeRestoreNotice();
    QCOMPARE(notice.value("id").toString(), preRestoreId);
    QVERIFY(!notice.value("label").toString().isEmpty());
    QVERIFY(restarted.takeRestoreNotice().isEmpty()); // shown exactly once
}

void BackupTests::backupsListCarriesFullMetadata()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto dir = backupsDirOf(directory);
    const auto livePath = directory.filePath("planner.sqlite3");
    Planner planner(livePath);
    QVERIFY(planner.ready());
    QTRY_COMPARE_WITH_TIMEOUT(backupCount(dir), 1, 5000); // the startup automatic backup

    QSignalSpy finished(&planner, &Planner::backupFinished);
    planner.backupNow();
    QVERIFY(waitForFinishedBackup(finished).value("ok").toBool());
    const auto id = backupFiles(dir).first(); // the manual one is the newest file

    const auto entry = backupEntry(planner, id);
    QVERIFY(!entry.isEmpty());
    QCOMPARE(entry.value("id").toString(), id);
    QVERIFY(!entry.value("label").toString().isEmpty());
    QVERIFY(entry.value("label").toString().contains(QString::number(QDate::currentDate().year())));
    QVERIFY(entry.value("dateTime").toDateTime().isValid());
    QVERIFY(entry.value("dateTime").toDateTime().secsTo(QDateTime::currentDateTime()) < 300);
    QCOMPARE(entry.value("sizeBytes").toLongLong(), QFileInfo(dir + "/" + id).size());
    QCOMPARE(entry.value("schemaVersion").toInt(), schemaVersion(livePath)); // the live build's version, not a constant
    QCOMPARE(entry.value("kind").toString(), QString("manual"));

    // an older file sorts after the newest one
    QVERIFY(touchModified(dir + "/" + id, QDateTime::currentDateTime().addSecs(-3600)));
    QSignalSpy second(&planner, &Planner::backupFinished);
    planner.backupNow();
    QVERIFY(waitForFinishedBackup(second).value("ok").toBool());
    const auto list = planner.backups();
    QCOMPARE(list.size(), 3);
    QCOMPARE(list.last().toMap().value("id").toString(), id);
    QVERIFY(list.first().toMap().value("dateTime").toDateTime()
            > list.last().toMap().value("dateTime").toDateTime());
}

// Acceptance criterion 6 (de/en part): every user-facing string added with
// this feature has a German dictionary entry.
void BackupTests::germanTranslationsCoverEveryNewString()
{
    // AION_SOURCE_ROOT is set by backup.pro to this directory as an absolute
    // path; __FILE__ alone breaks when the binary runs from another working
    // directory (mull-runner does exactly that).
#ifdef AION_SOURCE_ROOT
    const QString dictionaryPath = QStringLiteral(AION_SOURCE_ROOT "/../src/de.json");
#else
    const QString dictionaryPath = QFileInfo(QStringLiteral(__FILE__)).absolutePath() + "/../src/de.json";
#endif
    QFile dictionary(dictionaryPath);
    QVERIFY2(dictionary.open(QIODevice::ReadOnly), qPrintable(dictionary.fileName()));
    const auto words = QJsonDocument::fromJson(dictionary.readAll()).object();
    const QStringList sources{
        "Data backup",
        "Aion keeps snapshots of all your plans on this device: automatically once a day and before every app update.",
        "Last backup: %1",
        "No backups yet — the next one is created automatically.",
        "Create backup now",
        "Backing up…",
        "Manage backups…",
        "Open folder",
        "Backup failed: %1",
        "Restore backup?",
        "Everything you planned after %1 will be lost. Aion saves the current state as a new backup first, so you can undo this.",
        "Restore",
        "Cancel",
        "Close",
        "Backups",
        "No backups yet — create one or wait for the next automatic snapshot.",
        "Automatic",
        "Manual",
        "Before update",
        "Before restore",
        "%1 · %2 MB",
        "Restored from %1 — the previous state is kept as a backup.",
        "Dismiss",
        "Could not back up before updating the database: %1",
        "Restore failed: %1",
        "Restore %1",
        "Could not open the backup folder.",
    };
    for (const auto &source : sources) {
        const auto translation = words.value(source).toString();
        QVERIFY2(!translation.isEmpty(), qUtf8Printable(QStringLiteral("missing German for: %1").arg(source)));
        QVERIFY2(translation != source || source.contains('%'),
                 qUtf8Printable(QStringLiteral("German equals English for: %1").arg(source)));
    }
}

QTEST_GUILESS_MAIN(BackupTests)
#include "backup.moc"
