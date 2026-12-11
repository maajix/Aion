#pragma once

#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QString>
#include <QUrl>

#include <functional>
#include <memory>

// Decision logic behind the backup section's "Open folder" button (issue #6
// follow-up). Qt.openUrlExternally — which wraps QDesktopServices::openUrl —
// signals a missing handler by returning false, and on systems without a MIME
// association for inode/directory URLs (typical on fresh Arch installs) the
// click simply went nowhere. So the return value gets checked and a plain
// `xdg-open <directory>` fallback runs against the folder itself, bypassing
// scheme-handler registration entirely; inside a Flatpak sandbox xdg-open is
// the runtime's own and reaches the desktop through a portal where one exists.
// Both steps can still fail, which is why the caller shows feedback instead
// of staying silent. The two launch steps are injectable so tests exercise
// the decision without ever starting a real file manager.
class FolderOpener
{
public:
    enum class Status { Opened, InvalidPath, Failed };

    // Both handlers receive the cleaned absolute directory path. Tests inject
    // stubs here; production passes nothing and gets the defaults below.
    using Launch = std::function<bool(const QString &directory)>;

    explicit FolderOpener(Launch viaDesktopServices = {}, Launch viaXdgOpen = {})
        : viaDesktopServices(viaDesktopServices), viaXdgOpen(viaXdgOpen)
    {
    }

    Status open(const QString &rawPath) const
    {
        const QString trimmed = rawPath.trimmed();
        if (trimmed.isEmpty() || !QFileInfo(trimmed).isDir())
            return Status::InvalidPath;
        const QString directory = QFileInfo(QDir::cleanPath(trimmed)).absoluteFilePath();

        const bool openedViaServices = viaDesktopServices
            ? viaDesktopServices(directory)
            : QDesktopServices::openUrl(QUrl::fromLocalFile(directory));
        if (openedViaServices)
            return Status::Opened;

        // Failing both steps ends in user feedback, never in the silent
        // no-op of issue #6.
        const bool openedViaXdgOpen = viaXdgOpen ? viaXdgOpen(directory) : launchXdgOpen(directory);
        return openedViaXdgOpen ? Status::Opened : Status::Failed;
    }

private:
    // QProcess::startDetached would only prove that xdg-open *started*: on a
    // box without any handler for inode/directory it exits with code 3 and
    // nothing opens (verified on Ubuntu), which is the very silent failure
    // this change is about. So run it non-detached with bounded waits — on a
    // working desktop xdg-open hands off and exits within milliseconds, while
    // a quick non-zero exit means there is no handler and the caller can say
    // so. A process still alive after the wait was handed to something slow:
    // treat it as opened and let go of it (QtWidgets' detach() is not built
    // on here) instead of killing a possible mid-handoff file manager; it
    // deletes itself once it finishes.
    static bool launchXdgOpen(const QString &directory)
    {
        auto process = std::make_unique<QProcess>();
        process->start("xdg-open", {directory});
        if (!process->waitForStarted(500))
            return false; // xdg-open is not installed at all
        if (!process->waitForFinished(2000)) {
            QObject::connect(process.get(), &QProcess::finished,
                             process.get(), &QObject::deleteLater);
            process.release();
            return true;
        }
        return process->exitStatus() == QProcess::NormalExit && process->exitCode() == 0;
    }

    Launch viaDesktopServices;
    Launch viaXdgOpen;
};
