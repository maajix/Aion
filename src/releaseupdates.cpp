#include "releaseupdates.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QVersionNumber>
#include <limits>
#include <optional>
#include <utility>

namespace {
using Version = std::pair<QVersionNumber, int>;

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
    : installedVersion(version)
{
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

QUrl ReleaseUpdates::releaseUrl() const
{
    if (tag.isEmpty())
        return {};
    return QUrl("https://github.com/maajix/Aion/releases/tag/" + tag);
}

void ReleaseUpdates::check(bool experimental)
{
    if (pending) {
        auto *previous = pending.data();
        pending.clear();
        previous->abort();
    }
    tag.clear();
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
        if (valid)
            tag = selectUpdate(experimental ? document.array() : QJsonArray{document.object()}, installedVersion, experimental);
        state = valid ? "ready" : "error";
        emit changed();
    });
}
