#include "appdata.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>

namespace {

// The modes issues #5 and #81 demand: owner read/write (and enter), nobody else.
constexpr QFileDevice::Permissions kOwnerOnlyFile =
    QFileDevice::ReadOwner | QFileDevice::WriteOwner; // 0600
constexpr QFileDevice::Permissions kOwnerOnlyDir =
    kOwnerOnlyFile | QFileDevice::ExeOwner; // 0700

bool tighten(const QString &path, QFileDevice::Permissions mode, QStringList *failedPaths)
{
    if (QFileInfo(path).permissions() == mode) // already right: one syscall less
        return true;
    if (QFile::setPermissions(path, mode))
        return true;
    if (failedPaths)
        failedPaths->append(path);
    return false;
}

bool tightenTree(const QString &directory, QStringList *failedPaths)
{
    bool ok = tighten(directory, kOwnerOnlyDir, failedPaths);
    const QDir dir(directory);
    // Everything below Aion's data directory belongs to Aion — walk it all, so
    // future files (backups and friends) are covered on the next start too.
    const QFileInfoList entries = dir.entryInfoList(
        QDir::AllEntries | QDir::System | QDir::Hidden | QDir::NoDotAndDotDot, QDir::NoSort);
    for (const QFileInfo &entry : entries) {
        if (entry.isSymLink()) // never chmod through a link out of the data directory
            continue;
        if (entry.isDir())
            ok = tightenTree(entry.absoluteFilePath(), failedPaths) && ok;
        else if (entry.isFile())
            ok = tighten(entry.absoluteFilePath(), kOwnerOnlyFile, failedPaths) && ok;
    }
    return ok;
}

}

OwnerOnlyUmask::OwnerOnlyUmask()
#if !defined(Q_OS_WIN)
    : previous(::umask(0077))
#endif
{
}

OwnerOnlyUmask::~OwnerOnlyUmask()
{
#if !defined(Q_OS_WIN)
    ::umask(previous);
#endif
}

bool hardenAppData(const QString &directory, QStringList *failedPaths)
{
#if defined(Q_OS_WIN)
    Q_UNUSED(directory)
    Q_UNUSED(failedPaths)
    return true; // NTFS ACLs are not expressible through QFile::setPermissions
#else
    if (!QFileInfo::exists(directory)) {
        if (failedPaths)
            failedPaths->append(directory);
        return false;
    }
    return tightenTree(directory, failedPaths);
#endif
}
