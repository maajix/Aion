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
    Q_PROPERTY(bool windowsPlatform READ isWindowsPlatform CONSTANT)

public:
    explicit ReleaseUpdates(const QString &version);
    QString status() const { return state; }
    QString availableTag() const { return tag; }
    QUrl releaseUrl() const;
    bool canInstall() const { return !packageUrl.isEmpty(); }
    bool securityUpdate() const { return security; }
    Q_INVOKABLE void check(bool experimental);
    Q_INVOKABLE bool installUpdate();
    bool isWindowsPlatform() const { return windowsPlatform; }

    static QString selectUpdate(const QJsonArray &releases, const QString &installedVersion, bool experimental);
    static bool isSecurityRelease(const QJsonArray &releases, const QString &tag);
    static QUrl signedPackageUrl(const QJsonArray &releases, const QString &tag,
                                 const QString &operatingSystem, const QString &architecture);
    static bool requiresTrustedSignatures(const QByteArray &pacmanPolicy);

signals:
    void changed();

private:
    bool beginWindowsInstall();

    const QString installedVersion;
    const bool archInstallerAvailable;
    const bool windowsPlatform;
    QNetworkAccessManager network;
    QPointer<QNetworkReply> pending;
    QPointer<QNetworkReply> windowsDownload;
    std::unique_ptr<QTemporaryDir> installResult;
    std::unique_ptr<QTemporaryDir> windowsTemp;
    QFileSystemWatcher installWatcher;
    QString state;
    QString tag;
    QUrl packageUrl;
    bool security = false;
};
