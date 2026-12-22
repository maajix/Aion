#pragma once

#include <QFile>
#include <QDate>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QObject>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

// Issue #92: the bundled release notes. One data source feeds both views — the
// update-notes modal after a real version change, and the "What's New & History"
// timeline in the app menu. The file is read once at startup; entries are newest
// first there and stay that way on the way out. Points arrive already translated:
// the caller names the language, so no qsTr ever sees dynamic text.
class Changelog : public QObject
{
    Q_OBJECT
public:
    explicit Changelog(QObject *parent = nullptr) : QObject(parent)
    {
        QFile file(QStringLiteral(":/changelog.json"));
        if (!file.open(QIODevice::ReadOnly))
            return;
        const auto document = QJsonDocument::fromJson(file.readAll());
        if (!document.isObject())
            return;
        for (const auto &value : document.object().value(QStringLiteral("releases")).toArray()) {
            const auto entry = value.toObject();
            if (entry.value(QStringLiteral("version")).toString().isEmpty())
                continue;
            m_entries.append(entry);
        }
    }

    // Newest first, points in the requested language ("de"/"en"; empty asks the
    // system locale, and a release without that language falls back to English).
    Q_INVOKABLE QVariantList releases(const QString &language = QString()) const
    {
        const auto wanted = preferredLanguage(language);
        QVariantList out;
        for (const auto value : m_entries)
            out.append(shape(value.toObject(), wanted));
        return out;
    }

    // One release by exact version, or null when the app version has no entry —
    // which is exactly what tells Main.qml to stay quiet after an update.
    Q_INVOKABLE QVariant entryFor(const QString &version, const QString &language = QString()) const
    {
        const auto wanted = preferredLanguage(language);
        for (const auto value : m_entries) {
            const auto entry = value.toObject();
            if (entry.value(QStringLiteral("version")).toString() == version)
                return shape(entry, wanted);
        }
        return QVariant();
    }

private:
    static QString preferredLanguage(const QString &language)
    {
        if (language == QLatin1String("de"))
            return QStringLiteral("de");
        if (!language.isEmpty())
            return QStringLiteral("en");
        return QLocale::system().language() == QLocale::German ? QStringLiteral("de") : QStringLiteral("en");
    }

    QVariantMap shape(const QJsonObject &entry, const QString &language) const
    {
        const auto items = entry.value(QStringLiteral("items")).toObject();
        auto points = items.value(language).toArray();
        if (points.isEmpty())
            points = items.value(QStringLiteral("en")).toArray();
        QVariantMap row;
        row.insert(QStringLiteral("version"), entry.value(QStringLiteral("version")).toString());
        row.insert(QStringLiteral("date"), entry.value(QStringLiteral("date")).toString());
        // Dates leave as text: Qt.formatDate's named formats follow the *system*
        // locale, not the app's language setting, so formatting had to happen here
        // against an explicit QLocale (ui-guidelines).
        const auto date = QDate::fromString(entry.value(QStringLiteral("date")).toString(), Qt::ISODate);
        const auto locale = localeFor(language);
        row.insert(QStringLiteral("dateText"), locale.toString(date, QLocale::LongFormat));
        row.insert(QStringLiteral("dateShort"), locale.toString(date, QLocale::ShortFormat));
        row.insert(QStringLiteral("prerelease"), entry.value(QStringLiteral("prerelease")).toBool());
        row.insert(QStringLiteral("points"), points.toVariantList());
        return row;
    }

    static QLocale localeFor(const QString &language)
    {
        return language == QLatin1String("de") ? QLocale(QLocale::German) : QLocale(QLocale::English);
    }

    QJsonArray m_entries;
};
