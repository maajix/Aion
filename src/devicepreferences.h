#pragma once

#include <QObject>
#include <QSettings>

class DevicePreferences : public QObject
{
    Q_OBJECT
public:
    explicit DevicePreferences(const QString &path) : path(path) {}

    Q_INVOKABLE QVariant value(const QString &key, const QVariant &fallback) const
    {
        QSettings settings(path, QSettings::IniFormat);
        auto stored = settings.value("Planner/" + key, fallback);
        return stored.convert(fallback.metaType()) ? stored : fallback;
    }

    Q_INVOKABLE bool save(const QString &key, const QVariant &value) const
    {
        QSettings settings(path, QSettings::IniFormat);
        const auto name = "Planner/" + key;
        settings.sync();
        if (settings.status() != QSettings::NoError)
            return false;
        const auto previous = settings.value(name);
        settings.setValue(name, value);
        settings.sync();
        if (settings.status() == QSettings::NoError)
            return true;
        if (previous.isValid())
            settings.setValue(name, previous);
        else
            settings.remove(name);
        return false;
    }

private:
    QString path;
};
