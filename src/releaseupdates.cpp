#include "releaseupdates.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QProcess>
#include <QRegularExpression>
#include <QSysInfo>
#include <QVersionNumber>
#include <limits>
#include <optional>
#include <utility>

namespace {
using Version = std::pair<QVersionNumber, int>;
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
        R"(^v?([0-9]{1,9}\.[0-9]{1,9}\.[0-9]{1,9})(?:-experimental\.([1-9][0-9]{0,8}))?\z)");
    const auto match = pattern.match(tag);
    if (!match.hasMatch())
        return std::nullopt;
    const int sequence = match.captured(2).isEmpty()
        ? std::numeric_limits<int>::max() : match.captured(2).toInt();
    return Version{QVersionNumber::fromString(match.captured(1)), sequence};
}
}

ReleaseUpdates::ReleaseUpdates(const QString &version)
    : installedVersion(version),
      archInstallerAvailable(QFileInfo("/usr/bin/xdg-terminal-exec").isExecutable()
          && QFileInfo("/usr/bin/sudo").isExecutable()
          && requiresTrustedRemotePackages())
{
    connect(&installWatcher, &QFileSystemWatcher::directoryChanged, this, [this](const QString &directory) {
        if (!QFileInfo::exists(directory + "/installed"))
            return;
        installWatcher.removePath(directory);
        if (pending) {
            auto *reply = pending.data();
            pending.clear();
            reply->abort();
        }
        tag.clear();
        packageUrl.clear();
        state = "installed";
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
        const bool prerelease = version->second != std::numeric_limits<int>::max();
        if (release.value("prerelease") != QJsonValue(prerelease) || (prerelease && !experimental))
            continue;
        latest = version;
        result = candidate;
    }
    return result;
}

QUrl ReleaseUpdates::signedPackageUrl(const QJsonArray &releases, const QString &tag, const QString &architecture)
{
    const bool arm64 = architecture == "arm64" || architecture == "aarch64";
    if (!tag.startsWith('v') || !parseVersion(tag) || (architecture != "x86_64" && !arm64))
        return {};
    const QString package = arm64 ? "aion-aarch64.pkg.tar.zst" : "aion-x86_64.pkg.tar.zst";
    for (const auto &entry : releases) {
        const auto release = entry.toObject();
        if (release.value("tag_name").toString() != tag)
            continue;
        const auto assets = release.value("assets").toArray();
        bool hasPackage = false;
        bool hasSignature = false;
        for (const auto &item : assets) {
            const auto asset = item.toObject();
            if (asset.value("state").toString() != "uploaded" || asset.value("size").toDouble() <= 0)
                continue;
            const auto name = asset.value("name").toString();
            hasPackage |= name == package;
            hasSignature |= name == package + ".sig";
        }
        if (hasPackage && hasSignature)
            return QUrl(releaseBase + "download/" + tag + "/" + package);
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
    if (!canInstall() || !requiresTrustedRemotePackages())
        return false;
    if (!installResult) {
        auto result = std::make_unique<QTemporaryDir>();
        if (!result->isValid() || !installWatcher.addPath(result->path()))
            return false;
        installResult = std::move(result);
    }

    // Pacman can exit successfully when the user declines. Require a replaced executable too.
    return QProcess::startDetached("/usr/bin/xdg-terminal-exec",
        {"--title=Aion Update", "--hold", "--", "/usr/bin/sh", "-c",
         "if /usr/bin/sudo /usr/bin/pacman -U -- \"$1\" && [ -x \"$2\" ] && ! [ \"$2\" -ef \"$3\" ]; then"
         " : > \"$4\"; fi",
         "aion-update", packageUrl.toString(QUrl::FullyEncoded), QCoreApplication::applicationFilePath(),
         QString("/proc/%1/exe").arg(QCoreApplication::applicationPid()), installResult->filePath("installed")});
}

void ReleaseUpdates::check(bool experimental)
{
    if (state == "installed")
        return;
    if (pending) {
        auto *previous = pending.data();
        pending.clear();
        previous->abort();
    }
    tag.clear();
    packageUrl.clear();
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
            if (archInstallerAvailable)
                packageUrl = signedPackageUrl(releases, tag, QSysInfo::buildCpuArchitecture());
        }
        const auto statusCode = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        state = valid ? "ready" : statusCode == 404 ? "unavailable" : "error";
        emit changed();
    });
}
