#include "releaseupdates.h"

#include <QCoreApplication>
#include <QDesktopServices>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QProcess>
#include <QRegularExpression>
#include <QSet>
#include <QSysInfo>
#include <QTimer>
#include <QVersionNumber>
#include <optional>
#include <utility>

namespace {
struct Version
{
    // Ordering inside one base: Final > ReleaseCandidate > Experimental, numerically per stage.
    enum Stage { Experimental = 0, ReleaseCandidate = 1, Final = 2 };
    QVersionNumber base;
    Stage stage;
    int sequence;
    friend bool operator<(const Version &lhs, const Version &rhs)
    {
        if (const int order = QVersionNumber::compare(lhs.base, rhs.base); order != 0)
            return order < 0;
        if (lhs.stage != rhs.stage)
            return lhs.stage < rhs.stage;
        return lhs.sequence < rhs.sequence;
    }
};
const QString releaseBase = "https://github.com/maajix/Aion/releases/";

bool requiresTrustedRemotePackages()
{
#ifdef AION_ARCH_PACKAGE
    QProcess config;
    config.start("/usr/bin/pacman-conf", {"--verbose", "RemoteFileSigLevel", "SigLevel"});
    if (!config.waitForFinished(1000) || config.exitStatus() != QProcess::NormalExit || config.exitCode() != 0)
        return false;
    return ReleaseUpdates::requiresTrustedSignatures(config.readAllStandardOutput());
#else
    return false;
#endif
}

std::optional<Version> parseVersion(const QString &tag)
{
    static const QRegularExpression pattern(
        R"(^v?([0-9]{1,9}\.[0-9]{1,9}\.[0-9]{1,9})(?:-(?:experimental\.([1-9][0-9]{0,8})|rc([1-9][0-9]{0,8})))?\z)");
    const auto match = pattern.match(tag);
    if (!match.hasMatch())
        return std::nullopt;
    Version version{QVersionNumber::fromString(match.captured(1)), Version::Final, 0};
    if (!match.captured(2).isEmpty()) {
        version.stage = Version::Experimental;
        version.sequence = match.captured(2).toInt();
    } else if (!match.captured(3).isEmpty()) {
        version.stage = Version::ReleaseCandidate;
        version.sequence = match.captured(3).toInt();
    }
    return version;
}
}

ReleaseUpdates::ReleaseUpdates(const QString &version)
    : installedVersion(version),
      archInstallerAvailable(QFileInfo("/usr/bin/xdg-terminal-exec").isExecutable()
          && QFileInfo("/usr/bin/sudo").isExecutable()
          && requiresTrustedRemotePackages()),
      windowsPlatform(QSysInfo::kernelType() == QLatin1String("winnt"))
{
    connect(&installWatcher, &QFileSystemWatcher::directoryChanged, this, [this](const QString &directory) {
        const bool installed = QFileInfo::exists(directory + "/installed");
        if (!installed && !QFileInfo::exists(directory + "/incomplete"))
            return;
        installWatcher.removePath(directory);
        installResult.reset();
        if (installed) {
            tag.clear();
            packageUrl.clear();
            security = false;
        }
        state = installed ? "installed" : "install-incomplete";
        emit changed();
    });
}

bool ReleaseUpdates::requiresTrustedSignatures(const QByteArray &pacmanPolicy)
{
    const QByteArray remote = "RemoteFileSigLevel = ";
    const QByteArray prefix = pacmanPolicy.contains(remote) ? remote : QByteArray("SigLevel = ");
    const auto lines = pacmanPolicy.split('\n');
    return lines.contains(prefix + "PackageRequired") && lines.contains(prefix + "PackageTrustedOnly");
}

QString ReleaseUpdates::selectUpdate(const QJsonArray &releases, const QString &installed, bool experimental)
{
    auto latest = parseVersion(installed);
    if (!latest)
        return {};
    QString result;
    for (const auto &entry : releases) {
        const auto release = entry.toObject();
        const auto candidate = release.value("tag_name").toString();
        const auto version = parseVersion(candidate);
        if (!candidate.startsWith('v') || !version || !(*latest < *version)
                || release.value("draft") != QJsonValue(false))
            continue;
        const bool prerelease = version->stage != Version::Final;
        if (release.value("prerelease") != QJsonValue(prerelease) || (prerelease && !experimental))
            continue;
        latest = version;
        result = candidate;
    }
    return result;
}

bool ReleaseUpdates::isSecurityRelease(const QJsonArray &releases, const QString &tag)
{
    for (const auto &entry : releases) {
        const auto release = entry.toObject();
        if (release.value("tag_name").toString() == tag)
            return release.value("name").toString().contains("security", Qt::CaseInsensitive);
    }
    return false;
}

// Asset selection per platform (issue #33): Linux keeps the pacman package, Windows prefers
// the Inno setup and falls back to the portable zip. Every candidate must be present next to
// its detached GPG signature (.sig), uploaded and non-empty — otherwise it is not offered.
// Unknown platforms or architectures never receive a foreign asset: an empty URL is the
// clear "nothing for this system" answer, which the UI reports as download-on-GitHub.
QUrl ReleaseUpdates::signedPackageUrl(const QJsonArray &releases, const QString &tag,
                                      const QString &operatingSystem, const QString &architecture)
{
    if (!tag.startsWith('v') || !parseVersion(tag))
        return {};
    QStringList candidates;
    if (operatingSystem == QLatin1String("linux")) {
        const bool arm64 = architecture == "arm64" || architecture == "aarch64";
        if (architecture != "x86_64" && !arm64)
            return {};
        candidates << (arm64 ? "aion-aarch64.pkg.tar.zst" : "aion-x86_64.pkg.tar.zst");
    } else if (operatingSystem == QLatin1String("windows")) {
        if (architecture != "x86_64")  // v1 ships x86_64 only; ARM64 stays out of scope.
            return {};
        candidates << "Aion-Setup-windows-x86_64.exe" << "aion-windows-x86_64.zip";
    } else {
        return {};
    }
    for (const auto &entry : releases) {
        const auto release = entry.toObject();
        if (release.value("tag_name").toString() != tag)
            continue;
        QSet<QString> uploaded;
        for (const auto &item : release.value("assets").toArray()) {
            const auto asset = item.toObject();
            if (asset.value("state").toString() == "uploaded" && asset.value("size").toDouble() > 0)
                uploaded.insert(asset.value("name").toString());
        }
        for (const auto &candidate : candidates)
            if (uploaded.contains(candidate) && uploaded.contains(candidate + ".sig"))
                return QUrl(releaseBase + "download/" + tag + "/" + candidate);
    }
    return {};
}

QUrl ReleaseUpdates::releaseUrl() const
{
    if (tag.isEmpty())
        return {};
    return QUrl(releaseBase + "tag/" + tag);
}

bool ReleaseUpdates::installUpdate()
{
    if (state == "installing")
        return true;
    if (!canInstall())
        return false;
    // Windows has no pacman path (issue #33): download the signed setup and open it, then quit.
    if (windowsPlatform)
        return beginWindowsInstall();
    const auto failToLaunch = [this] {
        state = "install-incomplete";
        emit changed();
        return false;
    };
    if (!requiresTrustedRemotePackages())
        return failToLaunch();
    auto result = std::make_unique<QTemporaryDir>();
    if (!result->isValid() || !installWatcher.addPath(result->path()))
        return failToLaunch();

    // Pacman reuses cached downloads by filename, and each release has the same asset name.
    const auto cacheDirectory = "/var/cache/pacman/pkg/aion-" + tag;
    const auto directory = result->path();
    const bool launched = QProcess::startDetached("/usr/bin/xdg-terminal-exec",
        {"--title=Aion Update", "--", "/usr/bin/sh", "-c", QStringLiteral(R"SH(
            : > "$4/started" || exit 1
            trap ': > "$4/incomplete"' EXIT
            trap 'exit 1' HUP INT TERM
            if ! /usr/bin/sudo /usr/bin/sh -c '
                /usr/bin/install -d -- "$1" &&
                exec /usr/bin/pacman --cachedir "$1" -U --needed -- "$2"
            ' aion-pacman "$5" "$1"; then
                trap - EXIT
                : > "$4/incomplete"
                printf '\n%s\n' "$6"
                read -r response
            elif [ -x "$2" ] && ! [ "$2" -ef "$3" ]; then
                trap - EXIT
                : > "$4/installed"
            fi
         )SH"),
         "aion-update", packageUrl.toString(QUrl::FullyEncoded), QCoreApplication::applicationFilePath(),
         QString("/proc/%1/exe").arg(QCoreApplication::applicationPid()), directory,
         cacheDirectory, tr("Press Enter to close this terminal.")});
    if (!launched) {
        installWatcher.removePath(directory);
        return failToLaunch();
    }

    installResult = std::move(result);
    state = "installing";
    emit changed();
    QTimer::singleShot(10000, this, [this, directory] {
        if (!installResult || installResult->path() != directory || QFileInfo::exists(directory + "/started"))
            return;
        installWatcher.removePath(directory);
        installResult.reset();
        state = "install-incomplete";
        emit changed();
    });
    return true;
}

// Windows flow v1 (issue #33): download the signed setup (or portable zip as fallback) into a
// temporary directory, then open it — QDesktopServices uses ShellExecute, so an installer that
// demands elevation gets its UAC prompt. Aion quits right after: the running files must be free
// for the installer to replace them, and v1 does no silent self-reinvention — the user finishes
// in the setup wizard and starts the new version themselves. The .sig requirement was enforced
// during asset selection, exactly the gate Linux relies on before pacman verifies.
bool ReleaseUpdates::beginWindowsInstall()
{
    const auto failToLaunch = [this] {
        windowsTemp.reset();
        state = "install-incomplete";
        emit changed();
        return false;
    };
    windowsTemp = std::make_unique<QTemporaryDir>();
    if (!windowsTemp->isValid())
        return failToLaunch();
    const QString target = windowsTemp->path() + '/' + packageUrl.fileName();
    auto file = std::make_shared<QFile>(target);
    if (!file->open(QIODevice::WriteOnly | QIODevice::Truncate))
        return failToLaunch();

    QNetworkRequest request(packageUrl);
    // GitHub hands release files off to its CDN with a cross-origin redirect; follow those,
    // but never allow an https→http downgrade on the way.
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    // Generous ceiling for a tens-of-megabytes download on a home line; the idle timer alone
    // would already cut connections that stall.
    request.setTransferTimeout(600000);
    auto *reply = network.get(request);
    windowsDownload = reply;
    connect(reply, &QNetworkReply::readyRead, this, [file, reply] {
        file->write(reply->readAll());
        if (file->size() > 512LL * 1024 * 1024)  // sanity bound: never fill the disk with junk
            reply->abort();
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, file] {
        reply->deleteLater();
        if (windowsDownload != reply)
            return;
        windowsDownload.clear();
        const bool complete = reply->error() == QNetworkReply::NoError && file->size() > 0;
        file->close();
        if (!complete || !QDesktopServices::openUrl(QUrl::fromLocalFile(file->fileName()))) {
            windowsTemp.reset();
            state = "install-incomplete";
            emit changed();
            return;
        }
        // Setup launched (or the zip opened): release this instance so its files can be replaced.
        QCoreApplication::quit();
    });
    state = "installing";
    emit changed();
    return true;
}

void ReleaseUpdates::check(bool experimental)
{
    if (state == "installed" || state == "installing")
        return;
    if (pending) {
        auto *previous = pending.data();
        pending.clear();
        previous->abort();
    }
    tag.clear();
    packageUrl.clear();
    security = false;
    state = "checking";
    emit changed();

    // shortcut: scans the 30 most recent releases, paginate if older commits are released out of order.
    const QUrl endpoint(experimental
        ? "https://api.github.com/repos/maajix/Aion/releases?per_page=30"
        : "https://api.github.com/repos/maajix/Aion/releases/latest");
    QNetworkRequest request(endpoint);
    request.setRawHeader("Accept", "application/vnd.github+json");
    request.setRawHeader("User-Agent", "Aion/" + installedVersion.toLatin1());
    request.setTransferTimeout(8000);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::SameOriginRedirectPolicy);

    auto *reply = network.get(request);
    pending = reply;
    connect(reply, &QNetworkReply::readyRead, reply, [reply] {
        if (reply->bytesAvailable() > 4 * 1024 * 1024)
            reply->abort();
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, experimental] {
        reply->deleteLater();
        if (pending != reply)
            return;
        pending.clear();
        const auto document = reply->error() == QNetworkReply::NoError
            ? QJsonDocument::fromJson(reply->readAll()) : QJsonDocument();
        const bool valid = reply->error() == QNetworkReply::NoError
            && (experimental ? document.isArray() : document.isObject());
        if (valid) {
            const auto releases = experimental ? document.array() : QJsonArray{document.object()};
            tag = selectUpdate(releases, installedVersion, experimental);
            security = isSecurityRelease(releases, tag);
            // QSysInfo names Windows "winnt"; the asset table uses plain platform names.
            const QString operatingSystem = QSysInfo::kernelType() == QLatin1String("winnt")
                ? QStringLiteral("windows") : QSysInfo::kernelType();
            // On Windows a signed asset alone is enough to offer the installer; on Arch-style
            // installs the pacman terminal must exist and demand trusted packages first.
            if (archInstallerAvailable || windowsPlatform)
                packageUrl = signedPackageUrl(releases, tag, operatingSystem,
                    QSysInfo::buildCpuArchitecture());
        }
        const auto statusCode = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        state = valid ? "ready" : statusCode == 404 ? "unavailable" : "error";
        emit changed();
    });
}
