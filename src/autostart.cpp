#include "autostart.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTextStream>

namespace {
// Written into every entry Aion creates and looked for before deleting: the file
// is only ever removed when it is demonstrably ours (issue #88).
constexpr auto kManagedMarker = "X-Aion-Managed=true";

QString quoted(const QString &path)
{
    return path.contains(QLatin1Char(' ')) || path.contains(QLatin1Char('"'))
        ? QLatin1Char('"') + path + QLatin1Char('"')
        : path;
}
}

Autostart::Autostart(QObject *parent) : QObject(parent) {}

QString Autostart::filePath()
{
    // Read from the environment on every call: QStandardPaths caches, and a test
    // (or a session that sets XDG_CONFIG_HOME late) must not see a stale home.
    const auto config = qEnvironmentVariable("XDG_CONFIG_HOME");
    const auto home = qEnvironmentVariable("HOME");
    if (home.isEmpty() && config.isEmpty())
        return QString();
    const auto base = !config.isEmpty() ? config : home + QLatin1String("/.config");
    return base + QLatin1String("/autostart/aion.desktop");
}

bool Autostart::supported() const
{
#if defined(Q_OS_WIN)
    // Windows has no XDG autostart directory; the registry is not ours to touch.
    return false;
#else
    return !filePath().isEmpty();
#endif
}

bool Autostart::enabled() const
{
    if (!supported())
        return false;
    QFile file(filePath());
    if (!file.open(QIODevice::ReadOnly))
        return false;
    return QString::fromUtf8(file.readAll()).contains(QLatin1String(kManagedMarker));
}

bool Autostart::setEnabled(bool on)
{
    if (!supported())
        return false;
    const auto path = filePath();
    const bool exists = QFileInfo::exists(path);

    if (exists) {
        // Never overwrite or delete a file Aion did not write: answer "no" and let
        // the interface say so instead.
        QFile current(path);
        if (!current.open(QIODevice::ReadOnly)
            || !QString::fromUtf8(current.readAll()).contains(QLatin1String(kManagedMarker)))
            return false;
    }

    if (!on) {
        const bool removed = !exists || QFile::remove(path);
        if (removed)
            emit changed();
        return removed;
    }

    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    QTextStream out(&file);
    out << "[Desktop Entry]\n"
        << "Type=Application\n"
        << "Name=Aion\n"
        << "Comment=Your day, planned\n"
        << "Exec=" << quoted(QCoreApplication::applicationFilePath()) << "\n"
        << "Terminal=false\n"
        << "X-GNOME-Autostart-enabled=true\n"
        << kManagedMarker << "\n";
    out.flush();
    const bool written = file.error() == QFile::NoError;
    file.close();
    if (written) {
        // An autostart entry is a file the session reads on login: keep it private
        // to the user, like the rest of Aion's data.
        file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
        emit changed();
    }
    return written;
}
