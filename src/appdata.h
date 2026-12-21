#pragma once

#include <QString>
#include <QStringList>
#if !defined(Q_OS_WIN)
#include <sys/stat.h>
#endif

// Aion keeps tasks, goals and focus data in its AppData directory; no other
// local account may ever read them (issues #5 and #81). QFile's permission
// model cannot express NTFS ACLs, so on Windows both helpers below are
// deliberate no-ops and the platform's own access control applies.

// RAII: while alive, every file or directory this process creates comes out
// owner-only from birth (umask 077), whatever the shell handed over.
class OwnerOnlyUmask
{
public:
    OwnerOnlyUmask();
    ~OwnerOnlyUmask();
    OwnerOnlyUmask(const OwnerOnlyUmask &) = delete;
    OwnerOnlyUmask &operator=(const OwnerOnlyUmask &) = delete;

#if !defined(Q_OS_WIN)
private:
    const mode_t previous;
#endif
};

// Tightens `directory` and everything below it to owner-only access: 0700 for
// directories, 0600 for regular files — planner.sqlite3 with its -wal/-shm
// sidecars, desktop.lock, preferences.ini and backups alike. Symlinks are
// never followed or touched. Entries that already qualify are left alone, so
// a start onto an installation some umask once opened up repairs it; running
// on every start is what keeps a one-time mistake from persisting. Returns
// false if any entry could not be tightened, naming them in `failedPaths`.
bool hardenAppData(const QString &directory, QStringList *failedPaths = nullptr);
