#pragma once

#include <QJsonArray>
#include <QNetworkAccessManager>
#include <QPointer>
#include <QUrl>

class QNetworkReply;

class ReleaseUpdates : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(QString availableTag READ availableTag NOTIFY changed)
    Q_PROPERTY(QUrl releaseUrl READ releaseUrl NOTIFY changed)

public:
    explicit ReleaseUpdates(const QString &version);
    QString status() const { return state; }
    QString availableTag() const { return tag; }
    QUrl releaseUrl() const;
    Q_INVOKABLE void check(bool experimental);

    static QString selectUpdate(const QJsonArray &releases, const QString &installedVersion, bool experimental);

signals:
    void changed();

private:
    const QString installedVersion;
    QNetworkAccessManager network;
    QPointer<QNetworkReply> pending;
    QString state;
    QString tag;
};
