#pragma once

#include <QFileSystemWatcher>
#include <QJsonArray>
#include <QNetworkAccessManager>
#include <QPointer>
#include <QTemporaryDir>
#include <QUrl>
#include <memory>

class QNetworkReply;

class ReleaseUpdates : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(QString availableTag READ availableTag NOTIFY changed)
    Q_PROPERTY(QUrl releaseUrl READ releaseUrl NOTIFY changed)
    Q_PROPERTY(bool canInstall READ canInstall NOTIFY changed)
    Q_PROPERTY(bool securityUpdate READ securityUpdate NOTIFY changed)

public:
    explicit ReleaseUpdates(const QString &version);
    QString status() const { return state; }
    QString availableTag() const { return tag; }
    QUrl releaseUrl() const;
    bool canInstall() const { return !packageUrl.isEmpty(); }
    bool securityUpdate() const { return security; }
    Q_INVOKABLE void check(bool experimental);
    Q_INVOKABLE bool installUpdate();

    static QString selectUpdate(const QJsonArray &releases, const QString &installedVersion, bool experimental);
    static bool isSecurityRelease(const QJsonArray &releases, const QString &tag);
    static QUrl signedPackageUrl(const QJsonArray &releases, const QString &tag,
                                 const QString &operatingSystem, const QString &architecture);
    static bool requiresTrustedSignatures(const QByteArray &pacmanPolicy);

signals:
    void changed();

private:
    const QString installedVersion;
    const bool archInstallerAvailable;
    QNetworkAccessManager network;
    QPointer<QNetworkReply> pending;
    std::unique_ptr<QTemporaryDir> installResult;
    QFileSystemWatcher installWatcher;
    QString state;
    QString tag;
    QUrl packageUrl;
    bool security = false;
};
