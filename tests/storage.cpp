// Tests that Aion's own data on disk is never readable by other local accounts
// (GitHub issues #5 and #81). Derived from the acceptance criteria, not from an
// implementation: after any start the AppData directory must be 0700 and every
// file inside it — planner.sqlite3 with its -wal/-shm sidecars, desktop.lock,
// preferences.ini, backups — must be 0600. A fresh start must get this right
// regardless of the shell's umask, and a start onto an installation whose files
// a wrong umask (or an older version) left world-readable must repair them, on
// every start, so a one-time mistake never persists.

#include "appdata.h"
#include "planner.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QUuid>
#include <QtTest>

#include <sys/stat.h>

namespace {

// The modes the criteria demand, as raw POSIX bits read straight from stat(2):
// 0600 for files, 0700 for directories. QFileInfo::permissions() must not be
// compared against literals here — Qt's Permission flags encode owner and user
// as separate bit sets, so a real 0700 reads back as 0x7700 (the same trap is
// documented in tests/backup.cpp).
constexpr int kOwnerOnlyFileMode = 0600;
constexpr int kOwnerOnlyDirMode = 0700;

int posixMode(const QString &path)
{
    struct stat info;
    if (::stat(QFile::encodeName(path), &info) != 0)
        return -1;
    return int(info.st_mode & 07777);
}

// RAII: the dangerous default from issue #5 — a shell at umask 002, under which
// freshly created files come out group-writable and world-readable.
class DangerousUmask
{
public:
    DangerousUmask() : previous(::umask(002)) {}
    ~DangerousUmask() { ::umask(previous); }
    DangerousUmask(const DangerousUmask &) = delete;
    DangerousUmask &operator=(const DangerousUmask &) = delete;

private:
    const mode_t previous;
};

// Opens a second connection in WAL mode and keeps it open, so real -wal and
// -shm sidecars sit on disk while the next "start" runs — exactly the state
// the repair has to catch, since SQLite only creates them on write access.
class WalConnection
{
public:
    explicit WalConnection(const QString &path) : name(QUuid::createUuid().toString())
    {
        auto db = QSqlDatabase::addDatabase("QSQLITE", name);
        db.setDatabaseName(path);
        ok = db.open();
        // PRAGMA journal_mode reports the effective mode in a result row and
        // succeeds even when it could not switch, so read the row back.
        QSqlQuery query(db);
        ok = ok && query.exec("PRAGMA journal_mode=WAL")
            && query.exec("PRAGMA journal_mode") && query.next()
            && query.value(0).toString() == QLatin1String("wal")
            && query.exec(
                   "INSERT OR REPLACE INTO sync_meta(key, value) VALUES ('storage-test', 'wal')");
    }
    ~WalConnection() { QSqlDatabase::removeDatabase(name); }
    bool isValid() const { return ok; }

private:
    const QString name;
    bool ok = false;
};

// Brings an installation back to the broken state issue #81 reports: directory
// 775, files 664 — set explicitly so the fixture is deterministic no matter
// which umask the test process itself runs under.
void breakModes(const QStringList &files, const QStringList &directories)
{
    for (const QString &file : files)
        QVERIFY2(QFile::setPermissions(file, QFileDevice::ReadOwner | QFileDevice::WriteOwner
                                            | QFileDevice::ReadGroup | QFileDevice::WriteGroup
                                            | QFileDevice::ReadOther),
                 qPrintable(QStringLiteral("could not open up %1").arg(file)));
    for (const QString &directory : directories)
        QVERIFY2(QFile::setPermissions(directory, QFileDevice::ReadOwner | QFileDevice::WriteOwner
                                            | QFileDevice::ExeOwner | QFileDevice::ReadGroup
                                            | QFileDevice::WriteGroup | QFileDevice::ExeGroup
                                            | QFileDevice::ReadOther | QFileDevice::ExeOther),
                 qPrintable(QStringLiteral("could not open up %1").arg(directory)));
}

}

class StorageTests : public QObject
{
    Q_OBJECT

private slots:
    void startRepairsWorldReadableData();
    void repairRunsOnEveryStart();
    void ownerOnlyUmaskMakesFilesBornPrivate();
    void hardenTightensTreeWithoutDatabase();
    void hardenNeverFollowsSymlinks();
    void hardenReportsMissingDirectory();
};

void StorageTests::startRepairsWorldReadableData()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString appData = root.path() + "/aion";
    const QString dbPath = appData + "/planner.sqlite3";
    const QString walPath = dbPath + "-wal";
    const QString shmPath = dbPath + "-shm";
    const QString lockPath = appData + "/desktop.lock";
    const QString prefsPath = appData + "/preferences.ini";
    const QString backupsDir = appData + "/backups";
    const QString backupFile = backupsDir + "/planner-2026-12-21_1200-v8.sqlite3";

    DangerousUmask dangerous; // the shell from issue #5: umask 002

    // An installation as it exists today: a real database, a lock file,
    // preferences and an old backup — all left open by earlier starts.
    QVERIFY(QDir().mkpath(appData));
    { Planner planner(dbPath); QVERIFY(planner.ready()); }
    WalConnection wal(dbPath);
    QVERIFY(wal.isValid());
    QVERIFY2(QFile::exists(walPath), "fixture: WAL did not create the -wal sidecar");
    QVERIFY2(QFile::exists(shmPath), "fixture: WAL did not create the -shm sidecar");
    for (const QString &path : {lockPath, prefsPath}) {
        QFile file(path);
        QVERIFY(file.open(QFile::WriteOnly));
        file.write("1\n");
        file.close();
    }
    QVERIFY(QDir().mkpath(backupsDir));
    QVERIFY(QFile::copy(dbPath, backupFile));
    breakModes({dbPath, walPath, shmPath, lockPath, prefsPath, backupFile},
               {appData, backupsDir});

    // A start onto that state — GUI or CLI, both open the database first.
    { Planner planner(dbPath); QVERIFY(planner.ready()); }

    QCOMPARE(posixMode(appData), kOwnerOnlyDirMode);
    QCOMPARE(posixMode(backupsDir), kOwnerOnlyDirMode);
    for (const QString &path : {dbPath, walPath, shmPath, lockPath, prefsPath, backupFile})
        QCOMPARE(posixMode(path), kOwnerOnlyFileMode);
}

void StorageTests::repairRunsOnEveryStart()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString appData = root.path() + "/aion";
    const QString dbPath = appData + "/planner.sqlite3";
    const QString lockPath = appData + "/desktop.lock";

    DangerousUmask dangerous;
    QVERIFY(QDir().mkpath(appData));
    QFile lock(lockPath);
    QVERIFY(lock.open(QFile::WriteOnly));
    lock.write("1\n");
    lock.close();

    // First start repairs...
    { Planner planner(dbPath); QVERIFY(planner.ready()); }
    QCOMPARE(posixMode(appData), kOwnerOnlyDirMode);
    QCOMPARE(posixMode(dbPath), kOwnerOnlyFileMode);
    QCOMPARE(posixMode(lockPath), kOwnerOnlyFileMode);

    // ...and if something opens the files up again, the next start repairs
    // again: a one-time mistake must never persist.
    breakModes({dbPath, lockPath}, {appData});
    { Planner planner(dbPath); QVERIFY(planner.ready()); }
    QCOMPARE(posixMode(appData), kOwnerOnlyDirMode);
    QCOMPARE(posixMode(dbPath), kOwnerOnlyFileMode);
    QCOMPARE(posixMode(lockPath), kOwnerOnlyFileMode);
}

void StorageTests::ownerOnlyUmaskMakesFilesBornPrivate()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());

    // A file created under the process' own umask, as reference for what the
    // guard changed and what restoring must give back.
    QFile before(root.path() + "/before");
    QVERIFY(before.open(QFile::WriteOnly));
    before.write("1");
    before.close();

    {
        const OwnerOnlyUmask guard;
        QFile file(root.path() + "/new-file");
        QVERIFY(file.open(QFile::WriteOnly));
        file.write("1");
        file.close();
        QVERIFY(QDir().mkpath(root.path() + "/sub/created"));
        QCOMPARE(posixMode(root.path() + "/new-file"), kOwnerOnlyFileMode);
        QCOMPARE(posixMode(root.path() + "/sub"), kOwnerOnlyDirMode);
        QCOMPARE(posixMode(root.path() + "/sub/created"), kOwnerOnlyDirMode);
    }

    // Once the guard is gone, creation behaves exactly as before it.
    QFile after(root.path() + "/after");
    QVERIFY(after.open(QFile::WriteOnly));
    after.write("1");
    after.close();
    QCOMPARE(posixMode(after.fileName()), posixMode(before.fileName()));
}

void StorageTests::hardenTightensTreeWithoutDatabase()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString appData = root.path() + "/aion";
    QVERIFY(QDir().mkpath(appData + "/backups/nested"));
    const QStringList files = {appData + "/planner.sqlite3",
                               appData + "/planner.sqlite3-wal",
                               appData + "/planner.sqlite3-shm",
                               appData + "/planner.sqlite3-journal",
                               appData + "/desktop.lock",
                               appData + "/preferences.ini",
                               appData + "/backups/nested/old.sqlite3"};
    for (const QString &path : files) {
        QFile file(path);
        QVERIFY(file.open(QFile::WriteOnly));
        file.write("x");
        file.close();
    }
    const QStringList directories = {appData, appData + "/backups", appData + "/backups/nested"};
    breakModes(files, directories);

    QStringList failed;
    QVERIFY(hardenAppData(appData, &failed));
    QVERIFY(failed.isEmpty());

    for (const QString &directory : directories)
        QCOMPARE(posixMode(directory), kOwnerOnlyDirMode);
    for (const QString &file : files)
        QCOMPARE(posixMode(file), kOwnerOnlyFileMode);
}

void StorageTests::hardenNeverFollowsSymlinks()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString appData = root.path() + "/aion";
    QVERIFY(QDir().mkpath(appData));

    // A file that does not belong to Aion, reachable through a link planted in
    // the data directory: chmod-ing through links would silently rewrite
    // foreign files — and turn this repair into its own vulnerability.
    const QString outsidePath = root.path() + "/kept-open-on-purpose";
    QFile outside(outsidePath);
    QVERIFY(outside.open(QFile::WriteOnly));
    outside.write("not aion data");
    outside.close();
    QVERIFY(QFile::setPermissions(outsidePath, QFileDevice::ReadOwner | QFileDevice::WriteOwner
                                        | QFileDevice::ReadGroup | QFileDevice::ReadOther));
    QVERIFY(QFile::link(outsidePath, appData + "/planner.sqlite3"));

    QStringList failed;
    QVERIFY(hardenAppData(appData, &failed));
    QVERIFY(failed.isEmpty());
    QCOMPARE(posixMode(appData), kOwnerOnlyDirMode);
    QCOMPARE(posixMode(outsidePath), 0644); // untouched: the link was not followed
}

void StorageTests::hardenReportsMissingDirectory()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    QStringList failed;
    QVERIFY(!hardenAppData(root.path() + "/never-created", &failed));
    QCOMPARE(failed.size(), 1);
    QCOMPARE(failed.first(), root.path() + "/never-created");
}

QTEST_GUILESS_MAIN(StorageTests)
#include "storage.moc"
