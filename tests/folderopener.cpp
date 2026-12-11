// Tests for the "Open folder" decision logic behind the backup section
// (GitHub issue #6 follow-up: the button clicked into nothing because
// Qt.openUrlExternally silently returns false when no file:// / inode/directory
// handler is registered). What is under test is which launch path runs with
// which argument — never a live file manager, so both steps are stubbed.

#include "folderopener.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

class FolderOpenerTests : public QObject
{
    Q_OBJECT

private slots:
    void desktopServicesSuccessNeedsNoFallback();
    void failedDesktopServicesFallsBackToXdgOpen();
    void bothPathsFailingReportsFailure();
    void blankPathIsRejectedWithoutLaunching();
    void missingOrUnusableDirectoryIsRejectedWithoutLaunching();
    void pathsArePassedAsAbsoluteCleanedLocations();
};

// Case 1: the primary path (desktop services, what Qt.openUrlExternally
// wraps) succeeds — no fallback may run.
void FolderOpenerTests::desktopServicesSuccessNeedsNoFallback()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    int desktopCalls = 0;
    int fallbackCalls = 0;
    const FolderOpener opener([&](const QString &) { ++desktopCalls; return true; },
                              [&](const QString &) { ++fallbackCalls; return true; });
    QCOMPARE(static_cast<int>(opener.open(directory.path())),
             static_cast<int>(FolderOpener::Status::Opened));
    QCOMPARE(desktopCalls, 1);
    QCOMPARE(fallbackCalls, 0);
}

// Case 2: desktop services return false (the Arch state without a MIME
// handler) — the fallback must run against the very same directory.
void FolderOpenerTests::failedDesktopServicesFallsBackToXdgOpen()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QStringList desktopSeen;
    QStringList fallbackSeen;
    const FolderOpener opener([&](const QString &path) { desktopSeen << path; return false; },
                              [&](const QString &path) { fallbackSeen << path; return true; });
    QCOMPARE(static_cast<int>(opener.open(directory.path())),
             static_cast<int>(FolderOpener::Status::Opened));
    QCOMPARE(desktopSeen.size(), 1);
    QCOMPARE(fallbackSeen, desktopSeen); // same location handed to both paths
}

// Both attempts failing must surface as a failure the UI can report on —
// never as the silent no-op of issue #6.
void FolderOpenerTests::bothPathsFailingReportsFailure()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    int fallbackCalls = 0;
    const FolderOpener opener([](const QString &) { return false; },
                              [&](const QString &) { ++fallbackCalls; return false; });
    QCOMPARE(static_cast<int>(opener.open(directory.path())),
             static_cast<int>(FolderOpener::Status::Failed));
    QCOMPARE(fallbackCalls, 1); // the fallback really was attempted before giving up
}

// Case 4: empty and whitespace-only input is refused at the helper without
// launching anything.
void FolderOpenerTests::blankPathIsRejectedWithoutLaunching()
{
    int calls = 0;
    const FolderOpener opener([&](const QString &) { ++calls; return true; },
                              [&](const QString &) { ++calls; return true; });
    for (const auto &path : {QString(), QStringLiteral("   "), QStringLiteral("\t\n")}) {
        QCOMPARE(static_cast<int>(opener.open(path)),
                 static_cast<int>(FolderOpener::Status::InvalidPath));
    }
    QCOMPARE(calls, 0);
}

// Case 3: a path that does not exist — or names a file instead of a folder —
// is refused the same defined way, without launching anything and without
// crashing.
void FolderOpenerTests::missingOrUnusableDirectoryIsRejectedWithoutLaunching()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto filePath = directory.filePath("not-a-folder.txt");
    QFile file(filePath);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("x");
    file.close();

    int calls = 0;
    const FolderOpener opener([&](const QString &) { ++calls; return true; },
                              [&](const QString &) { ++calls; return true; });
    QCOMPARE(static_cast<int>(opener.open(directory.filePath("does-not-exist"))),
             static_cast<int>(FolderOpener::Status::InvalidPath));
    QCOMPARE(static_cast<int>(opener.open(filePath)),
             static_cast<int>(FolderOpener::Status::InvalidPath));
    QCOMPARE(calls, 0);
}

// Both launch paths must receive the cleaned absolute location: a relative
// path is resolved against the current directory, and surrounding whitespace
// is harmless. (The xdg-open fallback only works on a real path.)
void FolderOpenerTests::pathsArePassedAsAbsoluteCleanedLocations()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto backups = directory.filePath("backups");
    QVERIFY(QDir().mkpath(backups));

    const QString previousCwd = QDir::currentPath();
    QVERIFY(QDir::setCurrent(directory.path()));
    QStringList desktopSeen;
    QStringList fallbackSeen;
    const FolderOpener opener([&](const QString &path) { desktopSeen << path; return false; },
                              [&](const QString &path) { fallbackSeen << path; return true; });
    QCOMPARE(static_cast<int>(opener.open(QStringLiteral("  backups/../backups \t"))),
             static_cast<int>(FolderOpener::Status::Opened));
    QDir::setCurrent(previousCwd);

    const QString expected = QFileInfo(backups).absoluteFilePath();
    QCOMPARE(desktopSeen, QStringList{expected});
    QCOMPARE(fallbackSeen, QStringList{expected});
}

QTEST_GUILESS_MAIN(FolderOpenerTests)
#include "folderopener.moc"
